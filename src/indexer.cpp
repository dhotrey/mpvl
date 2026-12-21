#include "indexer.hpp"

#include <algorithm>
#include <boost/algorithm/string/case_conv.hpp>
#include <boost/algorithm/string/trim.hpp>
#include <cerrno>
#include <regex>
#include <sys/stat.h>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace mpvl {
namespace {
using boost::algorithm::to_lower_copy;

string clean(string name) {
    for (char& c : name)
        if (c == '.' || c == '_' || c == '\r' || c == '\n' || c == '\t') c = ' ';
    boost::trim_if(name, [](char c) { return c == ' ' || c == '-'; });
    auto repeated_space = [](char a, char b) { return a == ' ' && b == ' '; };
    name.erase(std::unique(name.begin(), name.end(), repeated_space), name.end());
    return name;
}

// An explicit episode marker beats a possibly misleading directory name.
// Bare numbers need a season directory to avoid treating years as episodes.
bool parse_episode(Media& file, const Root& root) {
    static const std::regex full(
        R"((?:^|[ ._\[(\-])(?:s(?:eason)?[ ._-]*([0-9]{1,3})[ ._-]*e(?:p(?:isode)?)?[ ._-]*)"
        R"(|([0-9]{1,2})x)([0-9]{1,4})(?:[ ._-]*e([0-9]{1,4})|-([0-9]{1,3}))?(?=$|[^0-9]))",
        std::regex::icase);
    static const std::regex season_dir(R"((?:^|[ ._\[(\-])s(?:eason)?[ ._-]*([0-9]{1,3})(?:$|[ ._\])\-]))",
                                       std::regex::icase);
    static const std::regex episode_only(R"((?:^|[ ._-])e(?:p(?:isode)?)?[ ._-]*([0-9]{1,4})(?:$|[ ._-]))",
                                         std::regex::icase);
    static const std::regex number_only(R"(^([0-9]{1,3})(?:$|[ ._-]))");
    static const std::regex absolute(R"(^(.+) +[-] +([0-9]{1,3})(?:$| +[\[(]))");

    const auto stem = file.path.stem().string();
    const auto parent = file.path.parent_path();
    const auto folder = parent.filename().string();
    std::smatch marker, season;
    string title;
    int season_number, first, last = -1;
    bool in_season = std::regex_search(folder, season, season_dir);
    if (std::regex_search(stem, marker, full)) {
        title = clean(marker.prefix().str());
        season_number = std::stoi(marker[1].matched ? marker[1] : marker[2]);
        first = std::stoi(marker[3]);
        if (marker[4].matched || marker[5].matched) {
            int end = std::stoi(marker[4].matched ? marker[4] : marker[5]);
            if (end > first) last = end;
        }
    } else if ((in_season || root.type == "shows") && std::regex_search(stem, marker, episode_only)) {
        title = clean(marker.prefix().str());
        season_number = in_season ? std::stoi(season[1]) : 1;
        first = std::stoi(marker[1]);
    } else if (in_season && std::regex_search(stem, marker, number_only)) {
        season_number = std::stoi(season[1]);
        first = std::stoi(marker[1]);
    } else if (root.type == "shows" && std::regex_search(stem, marker, absolute)) {
        title = clean(marker[1]);
        season_number = in_season ? std::stoi(season[1]) : 1;
        first = std::stoi(marker[2]);
    } else {
        return false;
    }

    if (title.empty()) {
        title = in_season ? clean(season.prefix().str()) : clean(folder);
        if (title.empty() && parent != root.path) title = clean(parent.parent_path().filename().string());
    }
    if (title.empty()) return false;

    file.title = std::move(title);
    file.kind = "episode";
    file.season = season_number;
    file.episode = first;
    file.episode_end = last;
    return true;
}
} // namespace

Media parse_media(const fs::path& path, const Root& root) {
    Media file;
    file.path = path;
    file.title = clean(path.stem().string());
    if (file.title.empty()) file.title = path.filename().string();

    if (root.type != "movies" && parse_episode(file, root)) return file;

    static const std::regex year(R"([ (\[]((?:19|20)[0-9]{2})(?:$|[ )\]]))");
    std::smatch match;
    if (root.type == "movies") file.kind = "movie";
    if (root.type != "shows" && std::regex_search(file.title, match, year)) {
        string name = clean(match.prefix().str());
        if (!name.empty()) {
            file.title = name + " (" + match[1].str() + ")";
            file.kind = "movie";
        }
    }
    return file;
}

namespace {

bool subfolder(const fs::path& path) {
    const auto dir = to_lower_copy(path.filename().string());
    return dir == "subs" || dir == "subtitles" || dir == "sub";
}

// Match the longest complete stem first, so e.g. Movie.en.srt belongs to
// Movie.en.mkv in preference to Movie.mkv when both exist.
void associate_subtitles(std::vector<Media>& files, const std::vector<fs::path>& subs) {
    if (subs.empty()) return;
    std::unordered_map<fs::path, std::vector<Media*>> by_stem;
    for (auto& file : files)
        by_stem[file.path.parent_path() / to_lower_copy(file.path.stem().string())].push_back(&file);

    for (const auto& sub : subs) {
        auto dir = sub.parent_path();
        auto stem = to_lower_copy(sub.stem().string());
        if (subfolder(dir.parent_path())) { // Subs/<episode stem>/3_English.srt
            stem = to_lower_copy(dir.filename().string());
            dir = dir.parent_path().parent_path();
        } else if (subfolder(dir)) { // Subs/<episode stem>.en.srt
            dir = dir.parent_path();
        }
        while (!stem.empty()) {
            if (auto it = by_stem.find(dir / stem); it != by_stem.end()) {
                for (auto* file : it->second)
                    file->subtitles.push_back(sub);
                break;
            }
            auto dot = stem.rfind('.');
            if (dot == string::npos) break;
            stem.resize(dot);
        }
    }
    for (auto& file : files)
        std::sort(file.subtitles.begin(), file.subtitles.end());
}

struct Discovery {
    std::vector<fs::path> videos, subtitles;
    std::vector<string> warnings;

    void warn(const fs::path& path, const std::error_code& ec) {
        warnings.push_back(path.string() + ": " + ec.message());
    }
};

Discovery discover(const Root& root, const Config& config) {
    static const std::unordered_set<string> sub_extensions{"srt", "ass", "ssa", "vtt", "sub", "sup"};
    std::unordered_set<string> extensions, exclude;
    for (const auto& ext : config.extensions)
        extensions.insert(to_lower_copy(ext.starts_with('.') ? ext.substr(1) : ext));
    for (const auto& name : config.exclude)
        exclude.insert(to_lower_copy(name));

    Discovery found;
    std::vector<fs::path> pending{root.path};
    std::unordered_set<fs::path> visited;
    std::error_code ec;
    while (!pending.empty()) {
        auto dir = std::move(pending.back());
        pending.pop_back();
        if (config.follow_symlinks) {
            auto resolved = fs::canonical(dir, ec);
            if (ec) {
                if (dir == root.path) throw fs::filesystem_error("cannot scan directory", dir, ec);
                found.warn(dir, ec);
                continue;
            }
            if (!visited.insert(resolved).second) continue;
        }

        fs::directory_iterator it(dir, ec);
        if (ec) {
            if (dir == root.path) throw fs::filesystem_error("cannot scan directory", dir, ec);
            found.warn(dir, ec);
            continue;
        }
        for (; it != fs::directory_iterator{}; it.increment(ec)) {
            const auto& path = it->path();
            const auto name = path.filename().string();
            if ((config.ignore_hidden && name.starts_with('.')) ||
                (!exclude.empty() && exclude.contains(to_lower_copy(name))))
                continue;
            if (!config.follow_symlinks && it->is_symlink(ec)) continue;
            if (it->is_directory(ec)) {
                pending.push_back(path);
            } else if (!ec && it->is_regular_file(ec)) {
                const auto suffix = path.extension().string();
                if (suffix.empty()) continue;
                const auto ext = to_lower_copy(suffix.substr(1));
                if (extensions.contains(ext))
                    found.videos.push_back(path);
                else if (config.discover_subtitles && sub_extensions.contains(ext))
                    found.subtitles.push_back(path);
            }
            if (ec) found.warn(path, ec);
        }
        if (ec) found.warn(dir, ec);
    }
    return found;
}
} // namespace

ScanResult scan(Database& db, const Root& root, const Config& config) {
    auto found = discover(root, config);
    auto previous = db.for_root(root);
    std::unordered_map<fs::path, const Media*> existing;
    for (const auto& file : previous)
        existing.emplace(file.path, &file);

    std::vector<Media> files;
    files.reserve(found.videos.size());
    for (const auto& path : found.videos) {
        struct stat info{};
        if (::stat(path.c_str(), &info) != 0) {
            found.warn(path, {errno, std::generic_category()});
            continue;
        }
        auto mtime = std::int64_t(info.st_mtim.tv_sec) * 1000000000 + info.st_mtim.tv_nsec;
        auto it = existing.find(path);
        if (it != existing.end() && it->second->size == info.st_size && it->second->mtime == mtime) {
            files.push_back(*it->second);
            files.back().available = true;
            files.back().subtitles.clear();
        } else {
            files.push_back(parse_media(path, root));
            files.back().size = info.st_size;
            files.back().mtime = mtime;
        }
        files.back().device = info.st_dev;
        files.back().inode = info.st_ino;
    }
    associate_subtitles(files, found.subtitles);

    ScanResult result;
    std::vector<Media> changed;
    for (auto& file : files) {
        auto it = existing.find(file.path);
        if (it == existing.end()) {
            ++result.added;
        } else {
            const auto& old = *it->second;
            existing.erase(it);
            if (old.available && old.size == file.size && old.mtime == file.mtime &&
                old.device == file.device && old.inode == file.inode && old.subtitles == file.subtitles) {
                ++result.unchanged;
                continue;
            }
            file.id = old.id;
            ++result.updated;
        }
        changed.push_back(std::move(file));
    }

    // Never infer deletions or renames from an incomplete directory walk.
    std::vector<std::int64_t> missing;
    if (found.warnings.empty() && !existing.empty()) {
        auto identity = [](const Media& m) { return std::tuple{m.device, m.inode, m.size, m.mtime}; };
        std::map<decltype(identity(Media{})), const Media*> prior;
        for (const auto& [_, old] : existing) {
            auto [it, unique] = prior.emplace(identity(*old), old);
            if (!unique) it->second = nullptr;
        }
        for (auto& file : changed) {
            auto match = prior.find(identity(file));
            if (match == prior.end() || !match->second || file.id) continue;
            const auto& old = *match->second;
            std::error_code ec;
            if (fs::exists(old.path, ec) || ec || fs::hard_link_count(file.path, ec) != 1) continue;
            file.id = old.id;
            existing.erase(old.path);
            prior.erase(match);
        }
        for (const auto& [_, old] : existing)
            if (old->available) missing.push_back(old->id);
    }
    result.unavailable = static_cast<int>(missing.size());
    result.warnings = std::move(found.warnings);
    if (!changed.empty() || !missing.empty()) db.apply_scan(root, changed, missing);
    return result;
}
} // namespace mpvl
