#include "core.hpp"
#include "indexer.hpp"

#include <argtable3.h>
#include <boost/algorithm/string.hpp>
#include <boost/tokenizer.hpp>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace {
using namespace mpvl;
namespace fs = std::filesystem;

struct Command {
    std::string_view name;
    const char* syntax;
    const char* description;
    const char* operand = nullptr;
    bool required = false;
};

constexpr Command commands[] = {
    {"", "", "Open the library in mpv"},
    {"shows", "", "Browse TV shows"},
    {"movies", "", "Browse movies"},
    {"resume", "", "Resume the last unfinished video"},
    {"add", " <dir> [--shows | --movies]", "Remember and scan a directory", "<dir>", true},
    {"remove", " <dir>", "Remove a directory from the library without deleting files", "<dir>", true},
    {"scan", " [dir]", "Refresh all saved directories or scan one path once", "<dir>"},
    {"list", "", "List indexed videos"},
    {"search", " <query>", "Find a title or filename", "<query>", true},
    {"config", " [edit]", "Print settings or edit them in $EDITOR", "edit"},
    {"doctor", "", "Check the player, plugin, database and directories"},
    {"version", "", "Print the version"},
    {"help", " [command]", "Show general or command help", "<command>"},
};

void help() {
    std::cout << "mpvl — a local video library for mpv\n\n"
              << "Usage: mpvl [command] [options]\n\n";
    for (const auto& cmd : commands) {
        std::string usage = cmd.name.empty() ? "mpvl" : "  " + std::string(cmd.name) + cmd.syntax;
        std::printf("%-35s %s\n", usage.c_str(), cmd.description);
    }
    std::cout << "\nStart with 'mpvl add ~/media/shows --shows' or 'mpvl add ~/media/movies --movies'.\n"
              << "Run 'mpvl <command> --help' for details.\n";
}

void usage(const Command& cmd, std::ostream& out) { out << "Usage: mpvl " << cmd.name << cmd.syntax << '\n'; }

const Command* lookup(std::string_view name) {
    for (const auto& cmd : commands)
        if (name == cmd.name) return &cmd;
    return nullptr;
}

// A short edit distance catches transpositions such as "scna" without suggesting unrelated commands.
int unknown(std::string_view name) {
    std::cerr << "mpvl: unknown command '" << name << "'\n";
    std::string_view suggestion;
    int best = name.size() < 4 ? 2 : 3;
    for (const auto& cmd : commands) {
        if (cmd.name.empty() || name.size() > cmd.name.size() + 2) continue;
        std::vector<int> row(cmd.name.size() + 1);
        std::iota(row.begin(), row.end(), 0);
        for (char letter : name) {
            int previous = row[0]++;
            for (size_t j = 1; j < row.size(); ++j) {
                int value = std::min({previous + (letter != cmd.name[j - 1]), row[j] + 1, row[j - 1] + 1});
                previous = row[j];
                row[j] = value;
            }
        }
        if (row.back() < best) {
            best = row.back();
            suggestion = cmd.name;
        }
    }
    if (!suggestion.empty()) std::cerr << "Did you mean 'mpvl " << suggestion << "'?\n";
    std::cerr << "Usage: mpvl [command] [options]\nRun 'mpvl help' for available commands.\n";
    return 2;
}

struct Arguments {
    std::vector<void*> table;
    struct arg_lit* help = arg_lit0("h", "help", "Show this help");
    struct arg_lit* shows = nullptr;
    struct arg_lit* movies = nullptr;
    struct arg_str* value = nullptr;
    struct arg_end* end = arg_end(6);

    explicit Arguments(const Command& cmd) {
        table.push_back(help);
        if (cmd.name == "add") {
            shows = arg_lit0(nullptr, "shows", "Treat the directory as TV shows");
            movies = arg_lit0(nullptr, "movies", "Treat the directory as movies");
            table.push_back(shows);
            table.push_back(movies);
        }
        if (cmd.operand) {
            value = arg_strn(nullptr, nullptr, cmd.operand, cmd.required, 1, nullptr);
            table.push_back(value);
        }
        table.push_back(end);
    }
    ~Arguments() { arg_freetable(table.data(), table.size()); }
    Arguments(const Arguments&) = delete;
    Arguments& operator=(const Arguments&) = delete;

    void describe(const Command& cmd) {
        std::cout << cmd.description << "\n\n";
        usage(cmd, std::cout);
        arg_print_glossary(stdout, table.data(), "  %-18s %s\n");
    }
};

[[noreturn]] void execute(std::vector<std::string> argv) {
    std::vector<char*> args;
    for (auto& arg : argv)
        args.push_back(arg.data());
    args.push_back(nullptr);
    execvp(args[0], args.data());
    int error = errno;
    throw std::system_error(error, std::generic_category(), "could not start " + argv[0]);
}

[[noreturn]] void edit_config() {
    ensure_config(); // Deliberately allow editing malformed configuration.
    const char* editor = std::getenv("EDITOR");
    if (!editor || !*editor) editor = std::getenv("VISUAL");
    std::string spec = editor && *editor ? editor : "vi";
    using Separator = boost::escaped_list_separator<char>;
    boost::tokenizer<Separator> tokens(spec, Separator("\\", " \t", "\"'"));
    std::vector<std::string> args;
    for (const auto& token : tokens)
        if (!token.empty()) args.push_back(token);
    if (args.empty()) throw std::runtime_error("set $EDITOR to an editor such as vi");
    args.push_back(config_path().string());
    execute(std::move(args));
}

fs::path plugin_path() {
    if (auto home = std::getenv("MPV_HOME"); home && *home) return fs::path(home) / "scripts/mpvl.so";
    return config_path().parent_path().parent_path() / "mpv/scripts/mpvl.so";
}

bool installed() {
    auto plugin = plugin_path();
    if (fs::is_regular_file(plugin) && access(plugin.c_str(), R_OK) == 0) return true;
    std::cerr << "mpvl: missing or unreadable plugin at " << plugin
              << "\nInstall the mpvl plugin and try 'mpvl doctor'.\n";
    return false;
}

bool valid_directory(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_directory(path, ec)) {
        std::cerr << "mpvl: " << path << ": " << (ec ? ec.message() : "not a directory") << '\n';
        return false;
    }
    if (access(path.c_str(), R_OK | X_OK) != 0) {
        std::cerr << "mpvl: cannot read directory " << path << '\n';
        return false;
    }
    return true;
}

int doctor(const Config& config) {
    std::cout << "Configuration    " << config_path() << '\n'
              << "Database         " << database_path() << '\n'
              << "Plugin           " << plugin_path() << '\n';
    bool ok = installed();
    const char* path = std::getenv("PATH");
    std::vector<std::string> dirs;
    const std::string search_path = path ? path : "";
    boost::split(dirs, search_path, boost::is_any_of(":"));
    auto mpv = std::ranges::find_if(dirs, [](const fs::path& dir) {
        auto file = dir / "mpv";
        std::error_code ec;
        return fs::is_regular_file(file, ec) && access(file.c_str(), X_OK) == 0;
    });
    if (mpv == dirs.end()) {
        std::cerr << "mpvl: install mpv and make sure it's on your PATH.\n";
        ok = false;
    } else
        std::cout << "Player           " << fs::path(*mpv) / "mpv" << '\n';
    for (const auto& root : config.roots) {
        std::cout << "Directory        " << root.path << " (" << root.type << ")\n";
        if (!valid_directory(root.path)) ok = false;
    }
    Database db;
    std::cout << "Indexed videos   " << db.all().size() << '\n';
    if (config.roots.empty()) std::cout << "No saved directories. Use 'mpvl add <dir>' to add one.\n";
    return ok ? 0 : 1;
}

fs::path directory_path(const std::string& arg) {
    fs::path path = arg;
    if (arg == "~" || arg.starts_with("~/")) {
        const char* home = std::getenv("HOME");
        if (!home || !*home) throw std::runtime_error("set $HOME or supply an absolute path");
        path = home + arg.substr(1);
    }
    path = fs::absolute(path).lexically_normal();
    if (path != path.root_path() && path.filename().empty()) path = path.parent_path();
    return path;
}

int refresh(Config config, const Command& cmd, const Arguments& args, const std::string& dir) {
    auto roots = config.roots;
    if (!dir.empty()) {
        auto path = directory_path(dir);
        auto found = std::ranges::find(config.roots, path, &Root::path);
        if (cmd.name == "remove") {
            Database db;
            bool saved = found != config.roots.end();
            if (saved) {
                config.roots.erase(found);
                write_roots(config);
            }
            if (!db.remove_root(path) && !saved) {
                std::cerr << "mpvl: directory is not registered: " << path
                          << "\nUse 'mpvl config' to see saved directories.\n";
                return 1;
            }
            std::cout << "Removed " << path << " from the library. Files left in place.\n";
            return 0;
        }
        if (!valid_directory(path)) {
            usage(cmd, std::cerr);
            return 1;
        }
        Root root = found != config.roots.end() ? *found : Root{path};
        if (cmd.name == "add") {
            if (args.shows->count) root.type = "shows";
            if (args.movies->count) root.type = "movies";
            if (found == config.roots.end())
                config.roots.push_back(root);
            else
                *found = root;
            write_roots(config);
        }
        roots = {root};
    }
    if (roots.empty()) {
        std::cerr
            << "mpvl: no saved directories. Try 'mpvl add ~/media/shows --shows' or 'mpvl config edit'.\n";
        usage(cmd, std::cerr);
        return 1;
    }
    Database db;
    bool ok = true;
    for (const auto& root : roots) {
        std::cout << "Scanning " << root.path << '\n';
        if (!valid_directory(root.path)) {
            ok = false;
            continue;
        }
        ScanResult result;
        try {
            result = scan(db, root, config);
        } catch (const fs::filesystem_error& error) {
            std::cerr << "mpvl: " << error.what() << '\n';
            ok = false;
            continue;
        }
        std::cout << "  " << result.added << " added, " << result.updated << " updated, " << result.unchanged
                  << " unchanged, " << result.unavailable << " unavailable, " << result.warnings.size()
                  << " warnings\n";
        for (const auto& warning : result.warnings)
            std::cerr << "mpvl: warning: " << warning << '\n';
    }
    return ok ? 0 : 1;
}

void list(const std::string& query) {
    Database db;
    for (const auto& item : db.all()) {
        if (!query.empty() && !boost::icontains(item.title, query) &&
            !boost::icontains(item.path.filename().string(), query))
            continue;
        std::cout << item.kind << '\t' << item.title;
        if (item.kind == "episode") {
            std::printf(" S%02dE%02d", item.season, item.episode);
            if (item.episode_end > item.episode) std::printf("-E%02d", item.episode_end);
        }
        std::cout << '\t' << item.path << '\n';
    }
}

int run(int argc, char** argv) {
    std::string_view name = argc == 1 ? "" : argv[1];
    if (name == "--version" || name == "-V") name = "version";
    if (name == "--help" || name == "-h") name = "help";
    const Command* cmd = lookup(name);
    if (!cmd || (argc > 1 && name.empty())) return unknown(name);
    Arguments args(*cmd);
    if (arg_nullcheck(args.table.data())) throw std::bad_alloc();
    if (argc > 1) {
        int errors = arg_parse(argc - 1, argv + 1, args.table.data());
        if (args.help->count) {
            args.describe(*cmd);
            return 0;
        }
        if (errors) {
            arg_print_errors(stderr, args.end, ("mpvl " + std::string(name)).c_str());
            usage(*cmd, std::cerr);
            return 2;
        }
    }
    const std::string value = args.value && args.value->count ? args.value->sval[0] : "";
    if (args.value && args.value->count && boost::trim_copy(value).empty()) {
        std::cerr << "mpvl: " << cmd->operand << " cannot be empty\n";
        usage(*cmd, std::cerr);
        return 2;
    }
    if (name == "help") {
        if (value.empty())
            help();
        else if (auto target = lookup(value))
            Arguments(*target).describe(*target);
        else
            return unknown(value);
        return 0;
    }
    if (name == "version") {
        std::cout << "mpvl " << MPVL_VERSION << '\n';
        return 0;
    }
    if (name == "add" && args.shows->count && args.movies->count) {
        std::cerr << "mpvl: choose either --shows or --movies\n";
        usage(*cmd, std::cerr);
        return 2;
    }
    if (name == "config" && !value.empty()) {
        if (value == "edit") edit_config();
        std::cerr << "mpvl: unknown config action '" << value << "'\n";
        usage(*cmd, std::cerr);
        return 2;
    }
    auto config = load_config();
    if (name == "doctor") return doctor(config);
    if (name == "scan" || name == "add" || name == "remove") return refresh(config, *cmd, args, value);
    if (name == "config")
        std::cout << config_text(config);
    else if (name == "list" || name == "search")
        list(value);
    else {
        if (!installed()) return 1;
        if (setenv("MPVL_VIEW", name.empty() ? "home" : argv[1], 1))
            throw std::system_error(errno, std::generic_category(), "setting MPVL_VIEW");
        execute({"mpv", "--idle=yes", "--force-window=immediate"});
    }
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "mpvl: " << error.what() << '\n';
        return 1;
    }
}
