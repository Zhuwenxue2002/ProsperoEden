// SPDX-License-Identifier: GPL-3.0-or-later
#include "file_names.h"
#include "remote/catalog.h"
#include "storage_io.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace Eden::Remote {
namespace {
// The pre-index search is the reference for grouping and tie breaking.
std::vector<Title> GroupInOrder(const std::vector<Game>& games) {
    std::vector<Title> titles;
    for (const auto& game : games) {
        auto group = std::find_if(titles.begin(), titles.end(), [&](const Title& title) {
            return std::none_of(title.games.begin(), title.games.end(),
                                [&](const auto& other) { return other.source == game.source; }) &&
                   SameGame(title.games.front(), game);
        });
        if (group == titles.end()) {
            std::string key = TitleKey(game);
            for (int n = 2; std::any_of(titles.begin(), titles.end(),
                     [&](const auto& title) { return title.key == key; }); ++n)
                key = TitleKey(game) + "#" + std::to_string(n);
            titles.push_back({key, {game}});
        } else {
            group->games.push_back(game);
        }
    }
    return titles;
}
} // namespace

void CheckCatalog() {
    assert(NormalName("Café: Let's Go!") == "cafeletsgo");
    assert(GameFolder("[Game] Example [v1].nsp", "9") == "Example");
    std::vector<Game> games;
    for (int server = 0; server < 3; ++server) {
        for (int i = 0; i < 180; ++i) {
            SourceGame entry;
            entry.id = std::to_string(i);
            entry.name = (i % 2 == 0 ? "Café " : "Cafe ") + std::to_string(i % 60);
            entry.identified = (i + server) % 4 != 0;
            if ((i + server) % 3) entry.title_id = FileNames::TitleName(1 + i % 75);
            if (i % 3) entry.ids["igdb"] = std::to_string(i % 39);
            if (i % 5) entry.ids["other"] = std::to_string(i % 15);
            entry.files.push_back({"1", std::to_string(i % 43) + ".nsp", 25, FileKind::game});
            Game game;
            assert(AsGame(std::to_string(server), entry, &game));
            games.push_back(std::move(game));
        }
    }
    const std::string cache = "offline.json";
    const std::vector<Game> one_source(games.begin(), games.begin() + 180);
    assert(Catalog::SaveCache(cache, "first", one_source));
    assert(Catalog::LoadCache(cache, "first", "0") == one_source);
    assert(Catalog::LoadCache(cache, "other", "0").empty());
    assert(!Storage::ReplaceWith(cache, [](std::FILE* file) {
        std::fputs("{", file);
        return false;
    }));
    assert(!std::filesystem::exists(cache + ".tmp") && Catalog::LoadCache(cache, "first", "0") == one_source);
    assert(Storage::Replace("unrelated", "leave intact"));
    std::filesystem::create_symlink("unrelated", cache + ".tmp");
    assert(Catalog::SaveCache(cache, "first", one_source));
    assert(Storage::ReadOrEmpty("unrelated") == "leave intact");
    assert(!std::filesystem::is_symlink(cache) && Catalog::LoadCache(cache, "first", "0") == one_source);
    // The cached size used to be trusted independently of the parts. Restore
    // the legacy basename and recompute the total with the live source rules.
    assert(Storage::Replace(cache, R"({"signature":"old","games":[null,
        {"id":"7","file":"Base.nsp","size":1,"parts":[
          {"id":"a","name":"Base.nsp","size":10},{"id":"b","name":"More.nsp","size":5,"update":true}]},
        {"id":"8","file":"Unsafe.nsp","parts":[{"id":"c","name":"../Unsafe.nsp"}]}]})"));
    const auto legacy = Catalog::LoadCache(cache, "old", "one");
    assert(legacy.size() == 1 && legacy[0].file == "Base/Base.nsp" && legacy[0].size == 15);
    const auto expected = GroupInOrder(games);
    const Catalog::Index catalog(games, {{"0", "First"}});
    assert(catalog.Titles().size() == expected.size());
    assert(catalog.SourceName("0") == "First" && catalog.SourceName("other") == "other");
    assert(!catalog.ByKey("missing") && !catalog.BySource("0", "missing").second);
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto& title = catalog.Titles()[i];
        assert(title.key == expected[i].key && title.games == expected[i].games);
        assert(catalog.ByKey(title.key) == &title);
        for (const auto& game : title.games) {
            const auto [found, entry] = catalog.BySource(game.source, game.id);
            assert(found == &title && entry == &game);
        }
    }

    // Bare and nested files can match even with conflicting IDs. Entry order
    // is significant when several different keys select different candidates.
    for (int i = 0; i < 500; ++i) {
        const auto id = static_cast<std::uint64_t>(i % 99);
        const auto name = "CAFE-" + std::to_string(i % 80);
        const auto normal = NormalName(name);
        const auto file = (i % 3 ? "folder/" : "") + std::to_string(i % 64) + ".NSP";
        const auto first = std::find_if(expected.begin(), expected.end(), [&](const auto& title) {
            return std::any_of(title.games.begin(), title.games.end(), [&](const auto& game) {
                return SameAsLocal(game, id, normal, file);
            });
        });
        assert(catalog.Match(id, name, file) == static_cast<std::size_t>(first - expected.begin()));
    }
    std::printf("Catalog: %zu source games, %zu titles, 500 local matches agree with ordered search\n",
                games.size(), expected.size());
}
} // namespace Eden::Remote
