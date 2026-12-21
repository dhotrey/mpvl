#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

namespace mpvl {
namespace fs = std::filesystem;
using std::string;
struct Root {
    fs::path path;
    string type = "auto"; // shows, movies, auto
};
struct Config {
    std::vector<Root> roots;
    bool follow_symlinks = false, ignore_hidden = true;
    std::vector<string> extensions{"mkv", "mp4", "avi",  "m4v", "webm", "mov", "wmv",
                                   "ts",  "mpg", "mpeg", "flv", "m2ts", "ogv"};
    std::vector<string> exclude;
    bool resume = true, up_next = true, discover_subtitles = true;
    int resume_rewind = 5, minimum_progress = 30, save_interval = 15;
    double watched_threshold = 0.95;
    bool show_progress = true, show_duration = true, remember_selection = true;
    std::map<string, string> keys{{"open", "Alt+l"}, {"down", "j"},   {"up", "k"},  {"back", "h"},
                                  {"select", "l"},   {"search", "/"}, {"help", "?"}};
};
fs::path config_path();
fs::path database_path();
Config load_config();
string config_text(const Config&);
void write_roots(const Config&);
void ensure_config();

struct Media {
    std::int64_t id = 0;
    fs::path path;
    string kind = "other"; // episode, movie, other
    string title;          // show name for episodes
    int season = -1, episode = -1, episode_end = -1;
    std::int64_t size = 0, mtime = 0, device = 0, inode = 0;
    bool available = true;
    std::vector<fs::path> subtitles;
    double position = 0, duration = 0, watched_seconds = 0;
    bool completed = false;
    std::int64_t last_played = 0;
};

struct SeasonWatchChange {
    string title;
    int season;
    bool watched;

    void apply(Media& item) const {
        if (item.kind != "episode" || item.title != title || item.season != season) return;
        item.completed = watched;
        if (!watched) item.position = 0;
    }
};

struct ScanResult {
    int added = 0, updated = 0, unchanged = 0, unavailable = 0;
    std::vector<string> warnings;
};

class Database {
  public:
    explicit Database(const fs::path& path = database_path());
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    std::vector<Media> all(bool include_missing = false) const;
    std::optional<Media> find(const fs::path&) const;
    std::vector<Media> for_root(const Root&) const; // includes missing
    void apply_scan(const Root&, const std::vector<Media>& changed, const std::vector<std::int64_t>& missing);
    bool remove_root(const fs::path&); // mark unavailable
    void set_season_watched(const SeasonWatchChange& change);
    void save_progress(
        const Media&); // by id, write position,duration,completed,watched_seconds; last_played = now
  private:
    sqlite3* db_ = nullptr;
};
} // namespace mpvl
