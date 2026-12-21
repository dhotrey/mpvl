#pragma once
#include "core.hpp"
#include <algorithm>
#include <boost/algorithm/string/predicate.hpp>
#include <format>
#include <set>

namespace mpvl {

inline string label(const Media& m) {
    auto result = m.title;
    if (m.kind == "episode") {
        result += std::format("   S{:02}E{:02}", m.season, m.episode);
        if (m.episode_end > m.episode) result += std::format("–{:02}", m.episode_end);
    }
    return result;
}

// File names must never be interpreted as ASS drawing or positioning commands.
inline string osd_text(const string& text, int limit) {
    string out;
    for (unsigned char c : text) {
        if ((c & 0xc0) != 0x80 && --limit < 0) return out + "…";
        if (c == '{')
            out += "｛";
        else if (c == '}')
            out += "｝";
        else if (c == '\\')
            out += "＼";
        else
            out += c < ' ' ? ' ' : char(c);
    }
    return out;
}

struct Row {
    string text, action;
    const Media* media = nullptr;
    string detail{};
    int season = -1;
    bool all_watched = false;
};

struct Page {
    string screen;
    string show{};
    int season = -1;
    int cursor = 0;
    string query{};
};

class Menu {
    const Config& cfg;
    string heading;
    std::vector<Row> rows;
    std::vector<Page> stack;
    std::vector<Media> library;
    std::optional<Media> next;
    static constexpr int visible = 10;

    string progress(const Media& m) const {
        auto clock = [](int t) {
            if (t >= 3600) return std::format("{}:{:02}:{:02}", t / 3600, t / 60 % 60, t % 60);
            return std::format("{}:{:02}", t / 60, t % 60);
        };
        string detail;
        if (cfg.show_progress && m.completed)
            detail = "Watched";
        else if (cfg.show_progress && m.position > 0) {
            if (m.duration > 0) detail = std::format("{:.0f}%   ", 100 * m.position / m.duration);
            detail += clock(int(m.position));
        }
        if (cfg.show_duration && m.duration > 0)
            detail += (detail.empty() ? "" : " / ") + clock(int(m.duration));
        return detail;
    }

    void build() {
        auto& p = stack.back();
        rows.clear();
        if (p.screen == "home") {
            heading = "Library";
            rows = {{"Continue watching", "continue"}, {"TV shows", "shows"},        {"Movies", "movies"},
                    {"Other videos", "other"},         {"Watch history", "history"}, {"Search", "search"}};
            std::set<std::string_view> shows;
            int watching = 0, movies = 0, other = 0;
            for (const auto& m : library) {
                if (m.kind == "episode")
                    shows.insert(m.title);
                else if (m.kind == "movie")
                    ++movies;
                else
                    ++other;
                if (m.last_played && !m.completed && m.position >= cfg.minimum_progress) ++watching;
            }
            rows[0].detail = std::to_string(watching);
            rows[1].detail = std::to_string(shows.size());
            rows[2].detail = std::to_string(movies);
            rows[3].detail = std::to_string(other);
        } else if (p.screen == "shows" || p.screen == "seasons") {
            bool shows = p.screen == "shows";
            heading = shows ? "TV shows" : p.show;
            std::map<std::pair<string, int>, std::pair<int, int>> groups;
            for (const auto& m : library) {
                if (m.kind != "episode" || (!shows && m.title != p.show)) continue;
                auto& [seen, total] = groups[{m.title, shows ? -1 : m.season}];
                ++total;
                seen += m.completed;
            }
            for (const auto& [group, count] : groups) {
                const auto& [name, season] = group;
                auto title = shows ? name : std::format("Season {}", season);
                rows.push_back(
                    {title, shows ? "seasons" : "episodes", nullptr,
                     cfg.show_progress ? std::format("{} / {} watched", count.first, count.second) : "",
                     season, count.first == count.second});
            }
        } else if (p.screen == "next") {
            heading = "Up next";
            if (next) rows.push_back({label(*next), "play", &*next});
            rows.push_back({"Return to library", "home"});
            rows.push_back({"Quit", "quit"});
        } else {
            bool recent = p.screen == "continue" || p.screen == "history";
            if (p.screen == "episodes")
                heading = std::format("{}   /   Season {}", p.show, p.season);
            else if (p.screen == "movies")
                heading = "Movies";
            else if (p.screen == "other")
                heading = "Other videos";
            else if (p.screen == "search")
                heading = "Search   /   " + p.query + (typing ? "_" : "");
            else
                heading = p.screen == "history" ? "Watch history" : "Continue watching";
            for (const auto& m : library) {
                if (p.screen == "episodes" &&
                    (m.kind != "episode" || m.title != p.show || m.season != p.season))
                    continue;
                if (p.screen == "movies" && m.kind != "movie") continue;
                if (p.screen == "other" && m.kind != "other") continue;
                if (recent && !m.last_played) continue;
                if (p.screen == "continue" && (m.completed || m.position < cfg.minimum_progress)) continue;
                if (p.screen == "search" && !boost::icontains(label(m), p.query) &&
                    !boost::icontains(m.path.filename().string(), p.query))
                    continue;
                rows.push_back({label(m), "play", &m, progress(m)});
            }
            if (recent)
                std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
                    return a.media->last_played > b.media->last_played;
                });
            else if (p.screen == "episodes")
                std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
                    return a.media->episode < b.media->episode;
                });
        }
        move(0);
    }

  public:
    bool typing = false, help = false;
    string notice;
    explicit Menu(const Config& c) : cfg(c) {}

    void open(std::vector<Media> files, const string& screen, std::optional<Media> upcoming = {}) {
        library = std::move(files);
        next = std::move(upcoming);
        help = typing = false;
        notice.clear();
        if (stack.empty() || screen != "restore" || !cfg.remember_selection ||
            stack.back().screen == "next") {
            stack = {{"home"}};
            if (screen != "home" && screen != "restore") stack.push_back({screen});
        }
        build();
    }
    void overlay_help() { help = !help; }
    bool back() {
        if (help)
            help = false;
        else if (stack.size() <= 1)
            return false;
        else {
            typing = false;
            stack.pop_back();
            build();
        }
        return true;
    }
    void enter(const Row& row) {
        if (row.action == "home")
            stack.resize(1);
        else if (row.action == "seasons")
            stack.push_back({"seasons", row.text});
        else if (row.action == "episodes")
            stack.push_back({"episodes", stack.back().show, row.season});
        else
            stack.push_back({row.action});
        typing = row.action == "search";
        build();
    }
    void input(const string& key) {
        auto& p = stack.back();
        if (key == "done")
            typing = false;
        else {
            if (key == "erase") {
                if (!p.query.empty()) {
                    auto i = p.query.size() - 1;
                    while (i && (p.query[i] & 0xc0) == 0x80)
                        --i;
                    p.query.resize(i);
                }
            } else if (p.query.size() < 256)
                p.query += key;
            p.cursor = 0;
        }
        build();
    }
    Row current() const { return rows.empty() ? Row{} : rows[stack.back().cursor]; }
    SeasonWatchChange toggle_season(const Row& row) {
        SeasonWatchChange change{stack.back().show, row.season, !row.all_watched};
        for (auto& item : library) change.apply(item);
        if (next) change.apply(*next);
        notice = row.text + (change.watched ? " marked watched" : " marked unwatched");
        build();
        return change;
    }
    void update(const Media& item) {
        for (auto& m : library)
            if (m.id == item.id) {
                m = item;
                break;
            }
        build();
    }
    void move(int step, bool cycle = false) {
        auto& pos = stack.back().cursor;
        int count = int(rows.size());
        if (cycle && count)
            pos = (pos + step + count) % count;
        else
            pos = std::clamp(pos + step, 0, std::max(0, count - 1));
    }
    void edge(bool last) { stack.back().cursor = last ? std::max(0, int(rows.size()) - 1) : 0; }

    string draw() const {
        const auto& keys = cfg.keys;
        string ass;
        auto box = [&](int x, int y, int w, int h, const char* bgr) {
            ass += std::format("{{\\an7\\pos({},{})\\bord0\\shad0\\1c&H{}&\\p1}}m 0 0 l {} 0 {} {} 0 {}\n", x,
                               y, bgr, w, w, h, h);
        };
        auto text = [&](int x, int y, int size, const char* bgr, const string& s, bool right = false) {
            ass += std::format("{{\\an{}\\pos({},{})\\q2\\fnDejaVu Sans\\fs{}\\bord0\\shad0\\1c&H{}&}}{}\n",
                               right ? 9 : 7, x, y, size, bgr, osd_text(s, size > 30 ? 46 : 62));
        };
        constexpr auto white = "F8F7F5", muted = "BBB1AA", accent = "C5E68A";
        box(60, 40, 1160, 640, "211B18");
        text(95, 67, 24, accent, "mpvl");
        text(1182, 67, 24, muted, help ? "Keyboard shortcuts" : keys.at("help") + "   Help", true);
        text(95, 104, 36, white, help ? "Help" : heading);
        if (help) {
            const std::vector<std::pair<string, string>> shortcuts{
                {keys.at("open"), "Toggle library"},
                {keys.at("down") + " / " + keys.at("up") + "   ↓ / ↑", "Move down / up"},
                {keys.at("select") + " / Enter / →", "Select or play"},
                {keys.at("back") + " / Esc / ←", "Back"},
                {"gg / G", "First / last item"},
                {"Ctrl+d / Ctrl+u", "Scroll half a page"},
                {keys.at("search"), "Search all files, then Enter to navigate"},
                {"n / N", "Next / previous result"},
                {"w", "Toggle watched for a video or season"},
                {"r / R", "Resume / restart"},
                {keys.at("help") + " / q", "Toggle help / close library"}};
            int y = 164;
            for (const auto& [key, description] : shortcuts) {
                text(98, y, 26, accent, key);
                text(480, y, 26, white, description);
                y += 39;
            }
        } else {
            int pos = stack.back().cursor;
            int top = std::clamp(pos - visible / 2, 0, std::max(0, int(rows.size()) - visible));
            if (rows.empty())
                text(98, 190, 26, muted,
                     library.empty() ? "No files indexed. Run mpvl add <directory>." : "No matching items.");
            for (int i = top; i < int(rows.size()) && i < top + visible; ++i) {
                const auto& item = rows[i];
                int y = 166 + (i - top) * 44;
                if (pos == i) {
                    box(90, y - 5, 1100, 42, "3E3931");
                    box(90, y - 5, 5, 42, accent);
                }
                bool bar = cfg.show_progress && item.media && !item.media->completed &&
                           item.media->position > 0 && item.media->duration > 0;
                auto title = osd_text(item.text, bar ? 33 : item.detail.empty() ? 60 : 44);
                text(110, y, 27, pos == i ? accent : white, title);
                if (bar) {
                    double progress = std::min(1.0, item.media->position / item.media->duration);
                    box(650, y + 12, 167, 5, "665D55");
                    box(650, y + 12, std::max(1, int(167 * progress)), 5, accent);
                }
                text(1170, y, 25, muted, item.detail, true);
            }
            if (!rows.empty()) text(1180, 628, 22, muted, std::format("{} / {}", pos + 1, rows.size()), true);
        }
        string hint = keys.at("down") + "/" + keys.at("up") +
                      "   Move      Enter   Select      Esc   Back      q   Close";
        if (typing) hint = "Type to filter       Enter   Browse results       Esc   Cancel";
        if (help) hint = "Esc   Return";
        text(98, 628, 22, muted, notice.empty() ? hint : notice);
        return ass;
    }
};

} // namespace mpvl
