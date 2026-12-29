// SPDX-License-Identifier: GPL-3.0-or-later
#include "catalog.h"
#include "json_fields.h"
#include "storage_io.h"

#include <cstdio>
#include <utility>

namespace Eden::Remote::Catalog {
namespace {
using Json = nlohmann::json;
using JsonFields::Text;

bool Flag(const Json& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_boolean() && it->get<bool>();
}

Json Encode(const Game& game) {
    Json entry = {{"id", game.id}, {"name", game.name}, {"file", game.file}, {"size", game.size},
                  {"cover", game.cover_source}, {"title_id", game.title_id}, {"ids", game.ids},
                  {"identified", game.identified}, {"parts", Json::array()}};
    auto& parts = entry["parts"].get_ref<Json::array_t&>();
    parts.reserve(game.parts.size());
    for (const auto& part : game.parts)
        parts.push_back({{"id", part.id}, {"name", part.name}, {"size", part.size}, {"update", part.update}});
    return entry;
}

bool Decode(const Json& item, const std::string& source, Game* game) {
    const auto parts = item.find("parts");
    if (parts == item.end() || !parts->is_array() || parts->empty()) return false;
    SourceGame saved;
    saved.id = Text(item, "id");
    saved.name = Text(item, "name");
    saved.cover = Text(item, "cover");
    saved.title_id = Text(item, "title_id");
    saved.identified = Flag(item, "identified");
    if (const auto ids = item.find("ids"); ids != item.end() && ids->is_object())
        for (const auto& [provider, id] : ids->items())
            if (id.is_string()) saved.ids[provider] = id.get<std::string>();
    saved.files.reserve(parts->size());
    for (const auto& entry : *parts) {
        const auto kind = Flag(entry, "update") ? FileKind::update : FileKind::game;
        SourceFile file{Text(entry, "id"), Text(entry, "name"), JsonFields::FileSize(entry, "size"), kind};
        if (file.id.empty() || !GameFileName(file.name)) return false;
        saved.files.push_back(std::move(file));
    }
    // Use the live source's rules for paths, identities, and the total size.
    // Old caches can contain a bare filename instead of a path in roms/.
    return AsGame(source, saved, game) && game->parts.size() == saved.files.size() &&
           BaseName(game->file) == BaseName(Text(item, "file"));
}
} // namespace

bool SaveCache(const std::string& path, const std::string& signature, const std::vector<Game>& games) {
    // Serialize one game at a time. Large sources used to need both an entire
    // second JSON object tree and the concatenated output string.
    return Storage::ReplaceWith(path, [&](std::FILE* file) {
        if (std::fprintf(file, "{\"signature\":%s,\"games\":[", Json(signature).dump().c_str()) < 0) return false;
        bool first = true;
        for (const auto& game : games) {
            if (!first && std::fputc(',', file) == EOF) return false;
            if (std::fputs(Encode(game).dump().c_str(), file) == EOF) return false;
            first = false;
        }
        return std::fputs("]}", file) != EOF;
    });
}

std::vector<Game> LoadCache(const std::string& path, const std::string& signature, const std::string& source) {
    const auto catalog = Json::parse(Storage::ReadOrEmpty(path), nullptr, false);
    if (!catalog.is_object() || Text(catalog, "signature") != signature) return {};
    const auto games = catalog.find("games");
    if (games == catalog.end() || !games->is_array()) return {};
    std::vector<Game> loaded;
    loaded.reserve(games->size());
    for (const auto& item : *games) {
        Game game;
        if (Decode(item, source, &game)) loaded.push_back(std::move(game));
    }
    return loaded;
}
} // namespace Eden::Remote::Catalog
