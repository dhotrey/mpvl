#include "menu.hpp"
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <mpv/client.h>
#include <mutex>
#include <set>
#include <thread>

namespace mpvl {
namespace {

using Clock = std::chrono::steady_clock;
using Action = std::function<void()>;
using Task = std::function<Action(Database&)>;

// The worker owns its SQLite connection. Writes and reads run in order and
// only the plugin thread runs callbacks that modify playback or menu state.
class Storage {
    mpv_handle* mpv;
    std::mutex lock;
    std::condition_variable cv;
    std::deque<Task> work;
    std::deque<Action> replies;
    bool stopping = false;
    std::thread thread;

    void run() {
        std::optional<Database> db;
        for (;;) {
            std::unique_lock guard(lock);
            cv.wait(guard, [&] { return stopping || !work.empty(); });
            if (work.empty()) return;
            auto task = std::move(work.front());
            work.pop_front();
            guard.unlock();
            Action reply;
            try {
                if (!db) db.emplace();
                reply = task(*db);
            } catch (const std::exception& e) {
                std::fprintf(stderr, "mpvl: %s\n", e.what());
                reply = [this] {
                    const char* args[]{"show-text", "mpvl: library unavailable. Run mpvl doctor.", "4000",
                                       nullptr};
                    mpv_command(mpv, args);
                };
            }
            if (reply) {
                std::lock_guard writer(lock);
                replies.push_back(std::move(reply));
                mpv_wakeup(mpv);
            }
        }
    }

  public:
    explicit Storage(mpv_handle* h) : mpv(h) {}
    ~Storage() {
        if (!thread.joinable()) return;
        {
            std::lock_guard guard(lock);
            stopping = true;
        }
        cv.notify_one();
        thread.join();
    }
    void submit(Task task) {
        if (!thread.joinable()) thread = std::thread([this] { run(); });
        {
            std::lock_guard guard(lock);
            work.push_back(std::move(task));
        }
        cv.notify_one();
    }
    void deliver() {
        std::deque<Action> ready;
        {
            std::lock_guard guard(lock);
            ready.swap(replies);
        }
        for (auto& reply : ready)
            reply();
    }
};

std::optional<Media> following(const std::vector<Media>& library, const Media& current) {
    const Media* result = nullptr;
    auto after = std::pair{current.season, std::max(current.episode, current.episode_end)};
    for (const auto& m : library) {
        if (m.kind != "episode" || m.title != current.title) continue;
        auto number = std::pair{m.season, m.episode};
        if (number > after && (!result || number < std::pair{result->season, result->episode})) result = &m;
    }
    return result ? std::optional(*result) : std::nullopt;
}

class Plugin {
    mpv_handle* mpv;
    Config cfg;
    Menu menu{cfg};
    bool visible = false, first_g = false, binding_search = false, paused_by_menu = false;
    bool launcher = false, own_idle = false, paused = false;
    string original_window;
    unsigned generation = 0, request = 0;
    std::optional<Media> playing;
    Clock::time_point last_tick, last_save;
    std::optional<double> last_position;
    Storage storage;

    bool command(std::initializer_list<const char*> args) {
        std::vector<const char*> argv(args);
        argv.push_back(nullptr);
        int status = mpv_command(mpv, argv.data());
        if (status < 0) std::fprintf(stderr, "mpvl: %s: %s\n", argv[0], mpv_error_string(status));
        return status >= 0;
    }
    string property(const string& name) {
        char* raw = mpv_get_property_string(mpv, name.c_str());
        string value = raw ? raw : "";
        mpv_free(raw);
        return value;
    }
    double number(const char* name, double fallback = 0) {
        double value;
        return mpv_get_property(mpv, name, MPV_FORMAT_DOUBLE, &value) >= 0 ? value : fallback;
    }
    void set(const char* name, const char* value) { mpv_set_property_string(mpv, name, value); }
    void bindings() {
        auto keys = cfg.keys;
        auto bind = [&](const string& key, const string& action) {
            if (key.empty() || key.find_first_of(" \r\n\t;#") != string::npos) return string{};
            bool repeat = action == "up" || action == "down" || action == "erase" || action == "page-up" ||
                          action == "page-down";
            return key + (repeat ? " repeatable " : " ") + "script-message-to " + mpv_client_name(mpv) +
                   " mpvl " + action + "\n";
        };
        // Global binding is weak. The temporary sections shadow normal mpv
        // bindings only while browsing, and closing restores the originals.
        command({"define-section", "mpvl-open", bind(keys.at("open"), "toggle").c_str(), "default"});
        command({"enable-section", "mpvl-open"});
        keys["toggle"] = keys.at("open");
        keys.erase("open");
        string browse;
        for (const auto& [action, key] : keys)
            browse += bind(key, action);
        for (const auto& [key, action] : std::map<string, string>{{"UP", "up"},
                                                                  {"DOWN", "down"},
                                                                  {"LEFT", "back"},
                                                                  {"RIGHT", "select"},
                                                                  {"ENTER", "select"},
                                                                  {"ESC", "back"},
                                                                  {"q", "close"},
                                                                  {"g", "g"},
                                                                  {"G", "last"},
                                                                  {"Ctrl+d", "page-down"},
                                                                  {"Ctrl+u", "page-up"},
                                                                  {"n", "next"},
                                                                  {"N", "prev"},
                                                                  {"w", "watched"},
                                                                  {"r", "resume"},
                                                                  {"R", "restart"}})
            browse += bind(key, action);
        command({"define-section", "mpvl-browse", browse.c_str(), "force"});
        string search = bind("ESC", "back") + bind("ENTER", "done") + bind("BS", "erase") +
                        bind(keys.at("toggle"), "toggle") + "ANY_UNICODE repeatable script-binding " +
                        mpv_client_name(mpv) + "/mpvl-text\n";
        command({"define-section", "mpvl-search", search.c_str(), "force"});
    }
    void draw() {
        if (!visible) {
            command({"enable-section", "mpvl-browse", "exclusive"});
            if (property("pause") == "no" && property("idle-active") == "no") {
                paused_by_menu = true;
                set("pause", "yes");
            }
            visible = true;
        }
        if (binding_search != menu.typing) {
            if (menu.typing)
                command({"enable-section", "mpvl-search", "exclusive"});
            else
                command({"disable-section", "mpvl-search"});
            binding_search = menu.typing;
        }
        command({"osd-overlay", "1", "ass-events", menu.draw().c_str(), "1280", "720", "2000"});
    }
    void hide() {
        ++request;
        if (!visible) return;
        command({"disable-section", "mpvl-search"});
        command({"disable-section", "mpvl-browse"});
        command({"osd-overlay", "1", "none", ""});
        if (paused_by_menu) set("pause", "no");
        visible = binding_search = first_g = paused_by_menu = false;
    }
    void close() {
        hide();
        if ((launcher || own_idle) && property("idle-active") == "yes") command({"quit"});
    }
    void save(const Media& m) {
        storage.submit([m](Database& db) -> Action {
            db.save_progress(m);
            return {};
        });
    }
    void sample(bool flush = false, bool discontinuity = false) {
        if (!playing) return;
        auto now = Clock::now();
        auto& m = *playing;
        double pos = number("time-pos", -1);
        if (pos >= 0) {
            double elapsed = std::chrono::duration<double>(now - last_tick).count();
            if (!discontinuity && last_position && pos > *last_position) {
                auto delta = (pos - *last_position) / std::max(0.01, number("speed", 1));
                m.watched_seconds += std::min(delta, elapsed);
            }
            last_tick = now;
            last_position = pos;
            m.position = pos;
            m.duration = number("duration", m.duration);
            if (m.duration > 0 && pos >= m.duration * cfg.watched_threshold) m.completed = true;
        }
        if (flush || now - last_save >= std::chrono::seconds(cfg.save_interval)) {
            save(m);
            last_save = now;
        }
    }
    void play(const Media& m, bool restart = false, bool force_resume = false) {
        std::error_code ec;
        if (!fs::is_regular_file(m.path, ec)) {
            menu.notice = "File unavailable. Run mpvl scan to refresh the library.";
            draw();
            return;
        }
        auto start =
            (!restart && (cfg.resume || force_resume) && !m.completed && m.position >= cfg.minimum_progress)
                ? std::max(0.0, m.position - cfg.resume_rewind)
                : 0.0;
        auto options = std::format("start={:.3f},resume-playback=no", start);
        if (command({"loadfile", m.path.c_str(), "replace", "-1", options.c_str()})) {
            hide();
            set("pause", "no");
        }
    }
    void open(string screen, std::optional<Media> finished = {}) {
        sample(true);
        storage.submit([this, screen, finished, id = ++request](Database& db) -> Action {
            return [this, screen, finished, id, files = db.all()]() mutable {
                if (id != request) return;
                auto next = finished ? following(files, *finished) : std::optional<Media>{};
                if (finished && !next && own_idle && !launcher) {
                    command({"quit"});
                    return;
                }
                string view = finished ? (next ? "next" : "home") : screen;
                if (view == "resume") view = "continue";
                menu.open(std::move(files), view, next);
                if (screen == "resume") {
                    if (auto m = menu.current().media) {
                        play(*m, false, true);
                        return;
                    }
                    menu.notice = "Nothing to resume. Press Esc to browse the library.";
                }
                if (finished && !next) menu.notice = "No more episodes available.";
                if (next) {
                    int expected = std::max(finished->episode, finished->episode_end) + 1;
                    if (next->season == finished->season && next->episode > expected)
                        menu.notice =
                            std::format("E{:02} unavailable. Showing the next local episode.", expected);
                    else if (next->season > finished->season &&
                             (next->season > finished->season + 1 || next->episode > 1))
                        menu.notice = "Gap in library. Showing the next local episode.";
                }
                draw();
            };
        });
    }
    void subtitles(const Media& m) {
        if (!cfg.discover_subtitles || m.subtitles.empty()) return;
        std::set<fs::path> loaded;
        auto count = int(number("track-list/count"));
        for (int i = 0; i < count; ++i) {
            auto s = property(std::format("track-list/{}/external-filename", i));
            if (!s.empty()) loaded.insert(fs::absolute(s).lexically_normal());
        }
        for (const auto& sub : m.subtitles)
            if (!loaded.contains(sub)) command({"sub-add", sub.c_str(), "auto"});
    }
    void loaded() {
        auto path = property("path");
        if (path.empty() || path.find("://") != string::npos) return;
        std::error_code ec;
        if (!fs::exists(database_path(), ec)) return;
        auto file = fs::absolute(path, ec).lexically_normal();
        if (ec) return;
        storage.submit([this, file, id = generation](Database& db) -> Action {
            auto m = db.find(file);
            if (!m || !m->available) return {};
            return [this, id, m = std::move(*m)] {
                if (id != generation) return;
                playing = m;
                // A fresh play of a completed file starts a new resumable run.
                playing->completed = false;
                paused = property("pause") == "yes";
                last_position.reset();
                last_save = last_tick = Clock::now();
                if (cfg.up_next && m.kind == "episode" && number("playlist-count") == 1 &&
                    property("idle") == "no") {
                    own_idle = true;
                    original_window = property("force-window");
                    set("idle", "yes");
                    set("force-window", "yes");
                }
                if (cfg.resume && !m.completed && m.position >= cfg.minimum_progress &&
                    property("resume-playback") != "no" && number("time-pos") < 1 &&
                    property("start") == "none") {
                    auto target = std::max(0.0, m.position - cfg.resume_rewind);
                    if (target > 0) command({"seek", std::to_string(target).c_str(), "absolute+exact"});
                }
                subtitles(m);
                mpv_observe_property(mpv, 1, "pause", MPV_FORMAT_FLAG);
                sample(false, true);
            };
        });
    }
    void ended(const mpv_event_end_file& event) {
        ++generation;
        mpv_unobserve_property(mpv, 1);
        bool single = number("playlist-count") <= 1;
        if (playing) {
            Media m = std::move(*playing);
            playing.reset();
            if (event.reason == MPV_END_FILE_REASON_EOF) {
                m.completed = true;
                m.position = m.duration;
                save(m);
                if (single && cfg.up_next && m.kind == "episode") {
                    open("next", m);
                    return;
                }
            } else
                save(m);
        }
        if (own_idle) {
            own_idle = false;
            set("idle", "no");
            set("force-window", original_window.c_str());
        }
        if (launcher && single &&
            (event.reason == MPV_END_FILE_REASON_EOF || event.reason == MPV_END_FILE_REASON_ERROR))
            open("restore");
    }
    void action(const string& key) {
        if (key == "toggle") {
            if (visible)
                close();
            else
                open("restore");
            return;
        }
        if (!visible) return;
        menu.notice.clear();
        if (key != "g") first_g = false;
        if (key == "close") {
            close();
            return;
        }
        if (key == "back") {
            if (!menu.back()) {
                close();
                return;
            }
        } else if (menu.typing)
            menu.input(key);
        else if (key == "help")
            menu.overlay_help();
        else if (menu.help)
            return;
        else if (key == "up")
            menu.move(-1);
        else if (key == "down")
            menu.move(1);
        else if (key == "page-up")
            menu.move(-5);
        else if (key == "page-down")
            menu.move(5);
        else if (key == "next")
            menu.move(1, true);
        else if (key == "prev")
            menu.move(-1, true);
        else if (key == "g") {
            if (first_g) menu.edge(false);
            first_g = !first_g;
        } else if (key == "last")
            menu.edge(true);
        else if (key == "search")
            menu.enter({"Search", "search"});
        else {
            auto row = menu.current();
            if (key == "watched" && row.action == "episodes") {
                auto change = menu.toggle_season(row);
                if (playing) change.apply(*playing);
                storage.submit([change](Database& db) -> Action {
                    db.set_season_watched(change);
                    return {};
                });
            } else if (row.media) {
                if (key == "watched") {
                    Media item = *row.media;
                    item.completed = !item.completed;
                    if (!item.completed) item.position = 0;
                    if (playing && playing->id == item.id) playing = item;
                    save(item);
                    menu.update(item);
                } else if (key == "select" || key == "resume" || key == "restart") {
                    play(*row.media, key == "restart", key == "resume");
                    return;
                }
            } else if (key == "select" && !row.action.empty()) {
                if (row.action == "quit") {
                    command({"quit"});
                    return;
                }
                menu.enter(row);
            }
        }
        draw();
    }
    void message(const mpv_event_client_message& msg) {
        auto a = msg.args;
        if (msg.num_args >= 2 && string(a[0]) == "mpvl")
            action(a[1]);
        else if (msg.num_args >= 5 && string(a[0]) == "key-binding" && string(a[1]) == "mpvl-text" &&
                 visible && menu.typing && a[2][0] != 'u' && a[4][0]) {
            menu.input(a[4]);
            draw();
        }
    }

  public:
    explicit Plugin(mpv_handle* h) : mpv(h), storage(h) {}
    void run() {
        try {
            cfg = load_config();
        } catch (const std::exception& e) {
            std::fprintf(stderr, "mpvl: %s, using defaults\n", e.what());
        }
        bindings();
        if (auto env = std::getenv("MPVL_VIEW")) {
            string view = env;
            if (view == "home" || view == "shows" || view == "movies" || view == "resume") {
                launcher = true;
                open(view);
            }
        }
        for (;;) {
            auto event = mpv_wait_event(mpv, playing && !paused ? 0.5 : -1);
            switch (event->event_id) {
            case MPV_EVENT_SHUTDOWN:
                if (playing) save(*playing);
                return;
            case MPV_EVENT_START_FILE:
                hide();
                break;
            case MPV_EVENT_FILE_LOADED:
                loaded();
                break;
            case MPV_EVENT_END_FILE:
                ended(*static_cast<mpv_event_end_file*>(event->data));
                break;
            case MPV_EVENT_CLIENT_MESSAGE:
                message(*static_cast<mpv_event_client_message*>(event->data));
                break;
            case MPV_EVENT_PLAYBACK_RESTART:
                sample(false, true);
                break;
            case MPV_EVENT_SEEK:
                last_position.reset();
                break;
            case MPV_EVENT_PROPERTY_CHANGE:
                if (event->reply_userdata == 1 && playing) {
                    paused = property("pause") == "yes";
                    if (paused)
                        sample(true);
                    else
                        last_tick = Clock::now();
                }
                break;
            default:
                break;
            }
            storage.deliver();
            if (playing && !paused && Clock::now() - last_tick >= std::chrono::milliseconds(450)) sample();
        }
    }
};
} // namespace
} // namespace mpvl

extern "C" __attribute__((visibility("default"))) int mpv_open_cplugin(mpv_handle* handle) {
    try {
        mpvl::Plugin(handle).run();
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "mpvl: %s\n", e.what());
    } catch (...) {
        std::fprintf(stderr, "mpvl: unexpected plugin error\n");
    }
    return -1;
}
