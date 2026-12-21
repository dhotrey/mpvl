#include "indexer.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace mpvl;
#define CHECK(expr)                                                                                          \
    do {                                                                                                     \
        if (!(expr)) throw std::runtime_error("failed: " #expr);                                             \
    } while (false)

namespace {
void parser_tests() {
    Root shows{"/shows", "shows"};
    auto episode = [&](const string& name, const string& title, int season, int number, int last = -1) {
        auto item = parse_media(shows.path / name, shows);
        if (item.kind != "episode" || item.title != title || item.season != season ||
            item.episode != number || item.episode_end != last)
            throw std::runtime_error("unexpected parse of " + name + ": " + item.title);
    };

    episode("Better.Call.Saul.S03E05.(2015).1080p.WEBRIP.mkv", "Better Call Saul", 3, 5);
    episode("The Wire - 1x03.MP4", "The Wire", 1, 3);
    episode("The_Wire/Season 1/03.mkv", "The Wire", 1, 3);
    episode("The Wire/S01/E03.mp4", "The Wire", 1, 3);
    episode("The Wire - Season 2/Episode 4.mkv", "The Wire", 2, 4);
    episode("The Wire/Season 2/The Wire - Episode 4.mkv", "The Wire", 2, 4);
    episode("A Show/EP08.mp4", "A Show", 1, 8);
    episode("The Wire/Season 2/05 - The Title.mkv", "The Wire", 2, 5);
    episode("進撃の巨人 - 12 [1080p].mkv", "進撃の巨人", 1, 12);
    episode("Shows/Ünicode.s00e01.mkv", "Ünicode", 0, 1);
    episode("Show.S01E01E02.mkv", "Show", 1, 1, 2);
    episode("Show.S01E05-07.mkv", "Show", 1, 5, 7);
    episode("Show.S03E04-1080p.mkv", "Show", 3, 4);
    episode("Show/Season 2/S03E04.mkv", "Show", 3, 4);

    Root mixed{"/media"};
    CHECK(parse_media("Se7en.1995.Remastered.1080p.mkv", mixed).title == "Se7en (1995)");
    CHECK(parse_media("Interstellar (2014).mp4", mixed).title == "Interstellar (2014)");
    CHECK(parse_media("avatar.mp4", {"/movies", "movies"}).kind == "movie");
    CHECK(parse_media("(1999).mp4", {"/movies", "movies"}).kind == "movie");
    CHECK(parse_media("random_video_2938.mkv", mixed).kind == "other");
    CHECK(parse_media("random_video_2938.mkv", shows).kind == "other");
    CHECK(parse_media("S000001E9999999999999.mp4", shows).kind == "other");
    CHECK(parse_media("1080p.WEBRip.mp4", mixed).kind == "other");
    CHECK(!parse_media("__.mp4", mixed).title.empty());
}

struct Sandbox {
    fs::path path;
    Sandbox() {
        char name[] = "/tmp/mpvl-indexer-XXXXXX";
        if (!mkdtemp(name)) throw std::runtime_error("cannot create test directory");
        path = name;
    }
    ~Sandbox() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void scan_tests() {
    Sandbox temp;
    Database db(temp.path / "test.db");
    Config config;
    config.exclude = {"samples"};
    Root root{temp.path / "media", "shows"};
    const auto folder = root.path / "Show" / "Season 1";
    const auto first = folder / "Show.S01E01.mkv";
    const auto second = folder / "Show.S01E02.mp4";
    const auto unidentified = root.path / "What is this?.AVi";
    const auto nested = folder / "Subs/Show.S01E01/3_English.srt";
    const auto adjacent = folder / "Show.S01E01.en.srt";
    fs::create_directories(nested.parent_path());
    fs::create_directories(folder / "Samples");
    for (const auto& path : {first, second, unidentified, nested, adjacent, folder / ".hidden.mp4",
                             folder / "Samples/test.mp4", folder / "Show.S01E010.srt", folder / "readme.txt"})
        std::ofstream(path) << "data";
    fs::create_directory_symlink(root.path, folder / "loop");
    auto result = scan(db, root, config);
    CHECK(result.added == 3);
    CHECK(result.warnings.empty());
    CHECK(db.find(first)->subtitles.size() == 2);
    CHECK(db.find(second)->subtitles.empty());
    CHECK(db.find(unidentified)->kind == "other");

    auto watched = db.find(first).value();
    watched.position = 234;
    watched.duration = 300;
    db.save_progress(watched);
    config.follow_symlinks = true;
    CHECK(scan(db, root, config).unchanged == 3);
    fs::remove(nested);
    CHECK(scan(db, root, config).updated == 1);
    CHECK(db.find(first)->subtitles == std::vector<fs::path>{adjacent});
    config.discover_subtitles = false;
    CHECK(scan(db, root, config).updated == 1);
    CHECK(db.find(first)->subtitles.empty());
    std::ofstream(first, std::ios::app) << "more data";
    CHECK(scan(db, root, config).updated == 1);
    CHECK(db.find(first)->position == 234);

    fs::remove(second);
    fs::create_symlink("missing", folder / "broken");
    auto partial = scan(db, root, config);
    CHECK(!partial.warnings.empty());
    CHECK(partial.unavailable == 0);
    CHECK(db.all().size() == 3);
    fs::remove(folder / "broken");
    CHECK(scan(db, root, config).unavailable == 1);
    CHECK(db.all().size() == 2);
    CHECK(db.all(true).size() == 3);

    auto renamed = folder / "Show.S01E01.NewName.mkv";
    fs::rename(first, renamed);
    scan(db, root, config);
    CHECK(!db.find(first));
    CHECK(db.find(renamed)->position == 234);
    Root nested_root{folder, "shows"};
    scan(db, nested_root, config);
    CHECK(db.remove_root(folder));
    CHECK(db.find(renamed)->id == watched.id);
    CHECK(scan(db, root, config).unchanged == 2);

    fs::rename(root.path, temp.path / "offline");
    bool failed = false;
    try {
        scan(db, root, config);
    } catch (const fs::filesystem_error&) {
        failed = true;
    }
    CHECK(failed);
    CHECK(db.all().size() == 2);
}
} // namespace

int main() try {
    parser_tests();
    scan_tests();
    std::cout << "Indexer tests passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
