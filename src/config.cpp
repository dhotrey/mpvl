#include "core.hpp"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <toml.hpp>
#include <type_traits>
#include <unistd.h>

namespace mpvl {
namespace {
fs::path home() {
    auto h = std::getenv("HOME");
    if (!h || !*h) throw std::runtime_error("cannot locate home directory: set HOME");
    return h;
}
fs::path xdg(const char* name, const char* fallback) {
    if (auto p = std::getenv(name); p && fs::path(p).is_absolute()) return p;
    return home() / fallback;
}
constexpr const char* types[] = {"shows", "movies", "auto"};

[[noreturn]] void invalid(const string& message) {
    throw std::runtime_error(config_path().string() + ": " + message + "\nRun 'mpvl config edit' to fix it.");
}
toml::table read_table(const string& contents) {
    try {
        return toml::parse(contents);
    } catch (const toml::parse_error& error) {
        invalid("line " + std::to_string(error.source().begin.line) + ": " + string(error.description()));
    }
}
string read_file() {
    auto path = config_path();
    if (!fs::exists(path)) return {};
    if (!fs::is_regular_file(path)) invalid("expected a regular configuration file");
    std::ifstream in(path);
    if (!in) invalid("cannot read configuration");
    return {std::istreambuf_iterator<char>(in), {}};
}
void save(const string& text) {
    auto path = config_path();
    if (fs::is_symlink(path)) path = fs::canonical(path);
    fs::create_directories(path.parent_path());
    string tmp = path.string() + ".XXXXXX";
    int fd = mkstemp(tmp.data());
    if (fd == -1) invalid("cannot create temporary configuration");
    auto bytes = write(fd, text.data(), text.size());
    if (close(fd) != 0 || bytes != static_cast<ssize_t>(text.size()) ||
        rename(tmp.c_str(), path.c_str()) != 0) {
        unlink(tmp.c_str());
        invalid("could not save configuration");
    }
}
template <class T> void get(const toml::table& t, const string& key, T& out) {
    auto node = t.at_path(key);
    if (!node) return;
    auto val = node.value<T>();
    if constexpr (std::is_same_v<T, bool>) {
        if (!node.is_boolean()) val.reset();
    }
    if constexpr (std::is_same_v<T, int>) {
        if (!node.is_integer()) val.reset();
    }
    if constexpr (std::is_same_v<T, double>) {
        if (!node.is_number()) val.reset();
    }
    if (!val) invalid("incorrect value type for " + key);
    out = *val;
}
std::vector<string> strings(const toml::table& t, const string& key,
                            const std::vector<string>& fallback = {}) {
    auto node = t.at_path(key);
    if (!node) return fallback;
    auto a = node.as_array();
    if (!a) invalid(key + " must be an array of strings");
    std::vector<string> result;
    for (auto& v : *a) {
        auto s = v.value<string>();
        if (!s || s->empty() || s->find('\0') != string::npos)
            invalid(key + " must contain nonempty strings");
        result.push_back(*s);
    }
    return result;
}
string array_text(const std::vector<string>& items) {
    toml::array a;
    for (const auto& item : items)
        a.push_back(item);
    std::ostringstream out;
    out << a;
    return out.str();
}
string roots_text(const Config& c, const string& type) {
    std::vector<string> paths;
    for (auto& r : c.roots)
        if (r.type == type) paths.push_back(r.path.string());
    return array_text(paths);
}
} // namespace

fs::path config_path() { return xdg("XDG_CONFIG_HOME", ".config") / "mpvl/config.toml"; }
fs::path database_path() { return xdg("XDG_DATA_HOME", ".local/share") / "mpvl/library.db"; }

Config load_config() {
    auto t = read_table(read_file());
    Config c;
    for (auto section : {"library", "playback", "ui", "subtitles", "indexer", "keybindings"})
        if (t.contains(section) && !t[section].is_table()) invalid(string(section) + " must be a table");
    std::set<fs::path> paths;
    for (auto type : types) {
        for (auto& p : strings(t, string("library.") + type)) {
            auto path = fs::path(p);
            if (p == "~" || p.starts_with("~/")) path = home().string() + p.substr(1);
            if (!path.is_absolute()) invalid("use an absolute or ~/ path for " + p);
            path = path.lexically_normal();
            if (path != path.root_path() && path.filename().empty()) path = path.parent_path();
            if (!paths.insert(path).second) invalid("duplicate directory: " + p);
            c.roots.push_back({path, type});
        }
    }
    get(t, "indexer.follow_symlinks", c.follow_symlinks);
    get(t, "indexer.ignore_hidden", c.ignore_hidden);
    c.extensions = strings(t, "indexer.extensions", c.extensions);
    c.exclude = strings(t, "indexer.exclude");
    get(t, "playback.resume", c.resume);
    get(t, "playback.up_next", c.up_next);
    get(t, "playback.resume_rewind", c.resume_rewind);
    get(t, "playback.minimum_progress", c.minimum_progress);
    get(t, "playback.save_interval", c.save_interval);
    get(t, "playback.watched_threshold", c.watched_threshold);
    if (c.resume_rewind < 0 || c.minimum_progress < 0 || c.save_interval < 1)
        invalid("playback times must be nonnegative, save_interval must be at least 1 second");
    if (!(c.watched_threshold > 0 && c.watched_threshold <= 1))
        invalid("playback.watched_threshold must be in (0.0, 1.0]");
    get(t, "subtitles.discover", c.discover_subtitles);
    get(t, "ui.show_progress", c.show_progress);
    get(t, "ui.show_duration", c.show_duration);
    get(t, "ui.remember_selection", c.remember_selection);
    std::set<string> used{"q", "g", "G", "Ctrl+d", "Ctrl+u", "n", "N", "w", "r", "R", "ESC", "ENTER", "BS"};
    for (auto& [name, key] : c.keys) {
        get(t, "keybindings." + name, key);
        if (key.empty() ||
            !std::ranges::all_of(key,
                                 [](unsigned char ch) {
                                     return ch > ' ' && ch != 127 && ch != '#' && ch != ';' && ch != '\\';
                                 }) ||
            !used.insert(key).second)
            invalid("invalid or duplicate key for keybindings." + name);
    }
    return c;
}

string config_text(const Config& c) {
    std::ostringstream out;
    out << std::boolalpha
        << "# Add directories with mpvl add, or edit these lists and run mpvl scan.\n[library]\n";
    for (auto type : types)
        out << type << " = " << roots_text(c, type) << '\n';
    out << "\n[indexer]\nfollow_symlinks = " << c.follow_symlinks << "\nignore_hidden = " << c.ignore_hidden
        << "\nextensions = " << array_text(c.extensions) << "\nexclude = " << array_text(c.exclude)
        << "\n\n[playback]\n# Times in seconds, watched_threshold is a fraction.\nresume = " << c.resume
        << "\nresume_rewind = " << c.resume_rewind << "\nminimum_progress = " << c.minimum_progress
        << "\nsave_interval = " << c.save_interval
        << "\nwatched_threshold = " << toml::value(c.watched_threshold) << "\nup_next = " << c.up_next
        << "\n\n[subtitles]\ndiscover = " << c.discover_subtitles
        << "\n\n[ui]\nshow_progress = " << c.show_progress << "\nshow_duration = " << c.show_duration
        << "\nremember_selection = " << c.remember_selection << "\n\n[keybindings]\n";
    for (auto& [name, key] : c.keys)
        out << name << " = " << toml::value(key) << '\n';
    return out.str();
}

void ensure_config() {
    if (!fs::exists(config_path())) save(config_text(Config{}));
}

// Replace only the managed arrays. Keep comments and custom settings elsewhere.
void write_roots(const Config& c) {
    auto text = read_file();
    if (text.empty()) return save(config_text(c));
    auto t = read_table(text);
    if (!t.contains("library")) {
        text += "\n[library]\n";
        for (auto type : types)
            text += string(type) + " = " + roots_text(c, type) + "\n";
    } else {
        auto lib = t["library"].as_table();
        if (!lib || lib->is_inline()) invalid("use a [library] section for mpvl add/remove");
        auto offset = [&](toml::source_position pos) {
            size_t byte = 0;
            for (unsigned line = 1; line < pos.line; ++line)
                byte = text.find('\n', byte) + 1;
            for (unsigned col = 1; col < pos.column && byte < text.size(); ++col) {
                ++byte;
                while (byte < text.size() && (text[byte] & 0xc0) == 0x80)
                    ++byte;
            }
            return byte;
        };
        struct Edit {
            size_t pos, length;
            string value;
        };
        std::vector<Edit> edits;
        string missing;
        for (auto type : types) {
            if (auto node = lib->get(type)) {
                auto region = node->source();
                auto begin = offset(region.begin);
                edits.push_back({begin, offset(region.end) - begin, roots_text(c, type)});
            } else
                missing += string(type) + " = " + roots_text(c, type) + "\n";
        }
        if (!missing.empty()) {
            auto header = offset(lib->source().begin);
            if (text.at(header) != '[') invalid("use a [library] section for mpvl add/remove");
            auto newline = text.find('\n', header);
            if (newline == string::npos)
                text += "\n" + missing;
            else
                edits.push_back({newline + 1, 0, missing});
        }
        std::ranges::sort(edits, std::greater{}, &Edit::pos);
        for (auto& e : edits)
            text.replace(e.pos, e.length, e.value);
    }
    read_table(text);
    save(text);
}
} // namespace mpvl
