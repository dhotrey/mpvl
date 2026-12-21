#include "core.hpp"
#include <sqlite3.h>
#include <stdexcept>
#include <string_view>

namespace mpvl {
namespace {
void check(sqlite3* db, int rc) {
    if (rc != SQLITE_OK) throw std::runtime_error("library database: " + string(sqlite3_errmsg(db)));
}
void execute(sqlite3* db, const char* sql) { check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr)); }
class Statement {
    sqlite3_stmt* stmt = nullptr;
    sqlite3* db;

  public:
    Statement(sqlite3* db, const string& sql) : db(db) {
        check(db, sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr));
    }
    ~Statement() { sqlite3_finalize(stmt); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    void bind(int i, std::string_view value) {
        check(db, sqlite3_bind_text(stmt, i, value.data(), value.size(), SQLITE_TRANSIENT));
    }
    void bind(int i, std::integral auto value) { check(db, sqlite3_bind_int64(stmt, i, value)); }
    void bind(int i, double value) { check(db, sqlite3_bind_double(stmt, i, value)); }
    bool row() {
        int rc = sqlite3_step(stmt);
        if (rc == SQLITE_ROW) return true;
        if (rc != SQLITE_DONE) check(db, rc);
        return false;
    }
    void run() {
        while (row()) {
        }
        check(db, sqlite3_reset(stmt));
    }
    string text(int i) const {
        auto data = reinterpret_cast<const char*>(sqlite3_column_text(stmt, i));
        return data ? string(data, sqlite3_column_bytes(stmt, i)) : string{};
    }
    std::int64_t integer(int i) const { return sqlite3_column_int64(stmt, i); }
    double number(int i) const { return sqlite3_column_double(stmt, i); }
};

const string columns = R"(
    SELECT id,path,kind,title,season,episode,episode_end,size,mtime,subtitles,
           position,duration,completed,watched_seconds,last_played,device,inode, )";
const string query = columns + R"(
           EXISTS(SELECT 1 FROM sources WHERE media_id=media.id AND present) AS available
    FROM media )";

Media read_media(const Statement& s) {
    Media m;
    m.id = s.integer(0);
    m.path = s.text(1);
    m.kind = s.text(2);
    m.title = s.text(3);
    m.season = s.integer(4);
    m.episode = s.integer(5);
    m.episode_end = s.integer(6);
    m.size = s.integer(7);
    m.mtime = s.integer(8);
    // NUL is the one byte that cannot appear in a Linux path.
    string subs = s.text(9);
    for (size_t start = 0; start < subs.size();) {
        auto end = subs.find('\0', start);
        m.subtitles.emplace_back(subs.substr(start, end - start));
        if (end == string::npos) break;
        start = end + 1;
    }
    m.position = s.number(10);
    m.duration = s.number(11);
    m.completed = s.integer(12);
    m.watched_seconds = s.number(13);
    m.last_played = s.integer(14);
    m.device = s.integer(15);
    m.inode = s.integer(16);
    m.available = s.integer(17);
    return m;
}

std::vector<Media> rows(Statement& s) {
    std::vector<Media> result;
    while (s.row())
        result.push_back(read_media(s));
    return result;
}
} // namespace

Database::Database(const fs::path& path) {
    if (!path.parent_path().empty()) fs::create_directories(path.parent_path());
    int rc = sqlite3_open_v2(path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    try {
        check(db_, rc);
        sqlite3_busy_timeout(db_, 2000);
        execute(db_, "PRAGMA foreign_keys=ON");
        int version;
        {
            Statement schema(db_, "PRAGMA user_version");
            schema.row();
            version = schema.integer(0);
        }
        if (version > 2) throw std::runtime_error("library created by a newer version of mpvl");
        if (version == 0)
            execute(db_, R"(
            PRAGMA journal_mode=WAL;
            BEGIN IMMEDIATE;
            CREATE TABLE IF NOT EXISTS media(
                id INTEGER PRIMARY KEY, path TEXT NOT NULL UNIQUE,
                kind TEXT NOT NULL, title TEXT NOT NULL, season INTEGER,
                episode INTEGER, episode_end INTEGER, size INTEGER, mtime INTEGER,
                subtitles TEXT NOT NULL, position REAL DEFAULT 0, duration REAL DEFAULT 0,
                completed INTEGER DEFAULT 0, watched_seconds REAL DEFAULT 0,
                last_played INTEGER DEFAULT 0, device INTEGER DEFAULT 0, inode INTEGER DEFAULT 0
            );
            CREATE TABLE IF NOT EXISTS sources(
                root TEXT NOT NULL, media_id INTEGER REFERENCES media(id),
                type TEXT NOT NULL, present INTEGER NOT NULL,
                PRIMARY KEY(root,media_id)
            ) WITHOUT ROWID;
            CREATE INDEX IF NOT EXISTS by_file ON sources(media_id, present);
            PRAGMA user_version=2;
            COMMIT;
        )");
        if (version == 1)
            execute(db_, R"(
            BEGIN IMMEDIATE;
            ALTER TABLE media ADD COLUMN device INTEGER DEFAULT 0;
            ALTER TABLE media ADD COLUMN inode INTEGER DEFAULT 0;
            PRAGMA user_version=2;
            COMMIT;
        )");
    } catch (...) {
        sqlite3_close(db_);
        throw;
    }
}

Database::~Database() { sqlite3_close(db_); }

std::vector<Media> Database::all(bool include_missing) const {
    Statement s(db_, query + (include_missing ? "" : "WHERE available ") +
                         "ORDER BY title COLLATE NOCASE, season, episode, path");
    return rows(s);
}

std::optional<Media> Database::find(const fs::path& path) const {
    Statement s(db_, query + "WHERE path=? AND available");
    s.bind(1, path.native());
    if (s.row()) return read_media(s);
    return std::nullopt;
}

std::vector<Media> Database::for_root(const Root& root) const {
    Statement s(db_,
                columns + "present,type FROM media JOIN sources ON media.id=sources.media_id WHERE root=?");
    s.bind(1, root.path.native());
    std::vector<Media> result;
    while (s.row()) {
        auto m = read_media(s);
        if (s.text(18) != root.type) m.size = -1; // Reparse if the user changed the directory type.
        result.push_back(std::move(m));
    }
    return result;
}

void Database::apply_scan(const Root& root, const std::vector<Media>& changed,
                          const std::vector<std::int64_t>& missing) {
    // No filesystem access under the writer lock. Scans never update watch data.
    execute(db_, "BEGIN IMMEDIATE");
    try {
        Statement move(db_, R"(
            UPDATE media SET path=?1 WHERE id=?2 AND path<>?1
            AND NOT EXISTS(SELECT 1 FROM media WHERE path=?1)
        )");
        Statement upsert(db_, R"(
            INSERT INTO media(path,kind,title,season,episode,episode_end,size,mtime,subtitles,device,inode)
            VALUES(?,?,?,?,?,?,?,?,?,?,?)
            ON CONFLICT(path) DO UPDATE SET
                kind=excluded.kind,title=excluded.title,season=excluded.season,
                episode=excluded.episode,episode_end=excluded.episode_end,
                size=excluded.size,mtime=excluded.mtime,subtitles=excluded.subtitles,
                device=excluded.device,inode=excluded.inode
        )");
        Statement source(db_, R"(
            INSERT INTO sources(root,media_id,type,present)
            VALUES(?,(SELECT id FROM media WHERE path=?),?,1)
            ON CONFLICT(root,media_id) DO UPDATE SET type=excluded.type,present=1
        )");
        for (const auto& m : changed) {
            if (m.id) {
                move.bind(1, m.path.native());
                move.bind(2, m.id);
                move.run();
            }
            string subs;
            for (const auto& sub : m.subtitles) {
                subs += sub.native();
                subs += '\0';
            }
            upsert.bind(1, m.path.native());
            upsert.bind(2, m.kind);
            upsert.bind(3, m.title);
            upsert.bind(4, m.season);
            upsert.bind(5, m.episode);
            upsert.bind(6, m.episode_end);
            upsert.bind(7, m.size);
            upsert.bind(8, m.mtime);
            upsert.bind(9, subs);
            upsert.bind(10, m.device);
            upsert.bind(11, m.inode);
            upsert.run();
            source.bind(1, root.path.native());
            source.bind(2, m.path.native());
            source.bind(3, root.type);
            source.run();
        }
        Statement absent(db_, "UPDATE sources SET present=0 WHERE root=? AND media_id=?");
        for (auto id : missing) {
            absent.bind(1, root.path.native());
            absent.bind(2, id);
            absent.run();
        }
        execute(db_, "COMMIT");
    } catch (...) {
        sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}

bool Database::remove_root(const fs::path& path) {
    Statement s(db_, "DELETE FROM sources WHERE root=?");
    s.bind(1, path.native());
    s.run();
    return sqlite3_changes(db_) > 0;
}

void Database::set_season_watched(const SeasonWatchChange& change) {
    // Marking a season doesn't represent playback or change watch history.
    Statement s(db_, R"(
        UPDATE media SET completed=?1, position=CASE WHEN ?1 THEN position ELSE 0 END
        WHERE kind='episode' AND title=?2 AND season=?3
          AND EXISTS(SELECT 1 FROM sources WHERE media_id=media.id AND present)
    )");
    s.bind(1, change.watched);
    s.bind(2, change.title);
    s.bind(3, change.season);
    s.run();
}

void Database::save_progress(const Media& m) {
    Statement s(db_, R"(
        UPDATE media SET position=?,duration=?,completed=?,watched_seconds=?,
            last_played=unixepoch() WHERE id=?
    )");
    s.bind(1, m.position);
    s.bind(2, m.duration);
    s.bind(3, m.completed);
    s.bind(4, m.watched_seconds);
    s.bind(5, m.id);
    s.run();
}
} // namespace mpvl
