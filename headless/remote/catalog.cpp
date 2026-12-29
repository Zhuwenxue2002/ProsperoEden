// SPDX-License-Identifier: GPL-3.0-or-later
#include "remote/catalog.h"
#include "file_names.h"

#include <algorithm>
#include <cctype>
#include <string_view>

namespace Eden::Remote {
using FileNames::Lower;

namespace Catalog {
// A file the console can use: an NSP or XCI with a plain name.
bool GameFileName(const std::string& name) {
    if (name.size() < 5 || name.size() > 240) return false;
    for (const unsigned char c : name)
        if (c < 32 || c == 127 || c == '/' || c == '\\') return false;
    const std::string extension = Lower(name.substr(name.size() - 4));
    return extension == ".nsp" || extension == ".xci";
}

// The last part of a path: a file's name without its folder.
std::string BaseName(const std::string& path) {
    const auto slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// A name as one part of a path: letters, digits, '-' and '_' stay, the rest is %XX.
std::string PathComponent(const std::string& name) {
    static const char hex[] = "0123456789ABCDEF";
    std::string safe;
    for (const unsigned char c : name) {
        if (std::isalnum(c) || c == '-' || c == '_') {
            safe += static_cast<char>(c);
        } else {
            safe += '%';
            safe += hex[c >> 4];
            safe += hex[c & 15];
        }
    }
    return safe;
}

// A title ID as 16 capital hex digits; empty when it is none.
std::string NormalTitleId(const std::string& text) {
    std::string id;
    for (const unsigned char c : text)
        if (std::isxdigit(c)) id += static_cast<char>(std::toupper(c));
        else if (c != ' ' && c != '-' && c != '[' && c != ']') return {};
    return id.size() == 16 && id != std::string(16, '0') ? id : std::string{};
}
} // namespace Catalog

using Catalog::BaseName;
using Catalog::GameFileName;
using Catalog::NormalTitleId;
using Catalog::PathComponent;

// A source's game as the console takes it: its game file (the larger one when it has an .nsp and
// an .xci) and its updates and DLC; files the console cannot use are left out, and a game without a
// game file (an update on its own) is no game.
bool AsGame(const std::string& source, const SourceGame& from, Game* game) {
    game->source = source;
    game->id = from.id;
    game->name = from.name;
    game->cover_source = from.cover;
    game->title_id = NormalTitleId(from.title_id);
    game->ids.clear();
    for (const auto& [provider, id] : from.ids)
        if (!provider.empty() && !id.empty()) game->ids[Lower(provider)] = id;
    game->identified = from.identified;
    game->parts.clear();
    const SourceFile* main = nullptr;
    for (const SourceFile& file : from.files)
        if (file.kind == FileKind::game && GameFileName(file.name) && (main == nullptr || file.size > main->size))
            main = &file;
    if (main == nullptr || from.id.empty()) return false;
    game->file = GameFolder(main->name, from.id) + "/" + main->name;
    game->parts.push_back({main->id, main->name, main->size, false});
    for (const SourceFile& file : from.files) {
        if (file.kind == FileKind::game || !GameFileName(file.name)) continue;
        // Two files may not end up with one name.
        if (std::any_of(game->parts.begin(), game->parts.end(), [&](const Part& p) { return p.name == file.name; }))
            continue;
        game->parts.push_back({file.id, file.name, file.size, true});
    }
    game->size = 0;
    for (const Part& part : game->parts) game->size += part.size;
    if (game->name.empty()) game->name = main->name;
    game->normal_name = NormalName(game->name);
    return true;
}

std::string GameFolder(const std::string& file, const std::string& id) {
    const std::string name = BaseName(file);
    const auto dot = name.rfind('.');
    const std::string stem = dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
    // As the Library's CleanTitle (eden_services.cpp) names a game by its file.
    std::string title = stem;
    if (title.rfind("[Game] ", 0) == 0) title.erase(0, 7);
    if (const auto tag = title.find_first_of("[("); tag != std::string::npos && tag > 0) title.erase(tag);
    while (!title.empty() && (title.back() == ' ' || title.back() == '_' || title.back() == '-')) title.pop_back();
    // Fit for a folder's name: no separators or control characters, no leading '.' (a hidden
    // folder, which the Library skips), no spaces or dots at its ends (a drive formatted exFAT drops
    // those, and the name would not be found again), and at most 255 bytes, cut between characters.
    const auto fit = [](const std::string& text) {
        std::string folder;
        for (const unsigned char c : text)
            if (c >= 32 && c != 127 && c != '/' && c != '\\') folder += static_cast<char>(c);
        const auto loose = [](char c) { return c == ' ' || c == '.'; };
        folder.erase(0, std::find_if_not(folder.begin(), folder.end(), loose) - folder.begin());
        if (folder.size() > 255) {
            std::size_t cut = 255;
            while (cut > 0 && (static_cast<unsigned char>(folder[cut]) & 0xC0) == 0x80) --cut;
            folder.resize(cut);
        }
        while (!folder.empty() && loose(folder.back())) folder.pop_back();
        return folder;
    };
    for (const std::string& candidate : {title, stem, PathComponent(id)})
        if (std::string folder = fit(candidate); !folder.empty()) return folder;
    return "game";
}

std::string NormalName(const std::string& name) {
    // Latin-1's letters (U+00C0-U+00FF) and Latin Extended-A (U+0100-U+017F) as plain letters;
    // '*' is a letter of two (Æ, Œ, ĳ...), '-' no letter (×, ÷).
    static constexpr std::string_view kLatin1 = "AAAAAA*CEEEEIIIIDNOOOOO-OUUUUY*saaaaaa*ceeeeiiiidnooooo-ouuuuy*y";
    static constexpr std::string_view kExtended =
        "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIi**JjKkkLlLlLlLlLlNnNnNnnNnOoOoOo**RrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
    static const std::map<std::uint32_t, std::string_view> kPairs = {
        {0xC6, "ae"}, {0xDE, "th"}, {0xDF, "ss"}, {0xE6, "ae"}, {0xFE, "th"},
        {0x132, "ij"}, {0x133, "ij"}, {0x152, "oe"}, {0x153, "oe"}};
    std::string normal;
    normal.reserve(name.size());
    for (std::size_t at = 0; at < name.size();) {
        // One UTF-8 character.
        const unsigned char first = static_cast<unsigned char>(name[at]);
        std::uint32_t code = first;
        std::size_t length = 1;
        if (first >= 0xF0) { code = first & 0x07; length = 4; }
        else if (first >= 0xE0) { code = first & 0x0F; length = 3; }
        else if (first >= 0xC0) { code = first & 0x1F; length = 2; }
        if (at + length > name.size()) break;
        for (std::size_t i = 1; i < length; ++i) code = (code << 6) | (static_cast<unsigned char>(name[at + i]) & 0x3F);
        const std::string_view bytes{name.data() + at, length};
        at += length;
        if (code < 0x80) {
            if (std::isalnum(static_cast<int>(code))) normal += static_cast<char>(std::tolower(static_cast<int>(code)));
        } else if (const auto pair = kPairs.find(code); pair != kPairs.end()) {
            normal += pair->second;
        } else if (code >= 0xC0 && code <= 0xFF && kLatin1[code - 0xC0] != '-') {
            normal += static_cast<char>(std::tolower(static_cast<unsigned char>(kLatin1[code - 0xC0])));
        } else if (code >= 0x100 && code <= 0x17F) {
            normal += static_cast<char>(std::tolower(static_cast<unsigned char>(kExtended[code - 0x100])));
        } else if (code >= 0x370 && !(code >= 0x2000 && code <= 0x2BFF) && !(code >= 0x3000 && code <= 0x303F) &&
                   !(code >= 0xFE00 && code <= 0xFE6F) && !(code >= 0xFF00 && code <= 0xFF0F)) {
            // Other scripts (Greek, Cyrillic, Japanese...) stay as they are; punctuation, symbols
            // (™ ®), marks and spaces go.
            normal += bytes;
        }
    }
    return normal;
}

bool SameGame(const Game& a, const Game& b) {
    if (!a.title_id.empty() && !b.title_id.empty()) return a.title_id == b.title_id;
    // An id at a metadata provider both have one of: the first one decides.
    for (const auto& [provider, id] : a.ids)
        if (const auto other = b.ids.find(provider); other != b.ids.end()) return id == other->second;
    if (a.identified && b.identified) {
        const std::string name = a.normal_name.empty() ? NormalName(a.name) : a.normal_name;
        return !name.empty() && name == (b.normal_name.empty() ? NormalName(b.name) : b.normal_name);
    }
    // The file names alone: the game folders could differ although the files are the same.
    return Lower(BaseName(a.file)) == Lower(BaseName(b.file));
}

bool SameAsLocal(const Game& game, std::uint64_t title_id, const std::string& normal_name, const std::string& file) {
    // The file it is downloaded as: whatever the title IDs say (a server's can be another than the
    // one the console reads from the file), it is this game, and not offered again. A game
    // downloaded before game folders, or copied to roms/ without a folder, is its file name alone.
    const bool loose = game.file.find('/') == std::string::npos || file.find('/') == std::string::npos;
    if (loose ? Lower(BaseName(game.file)) == Lower(BaseName(file)) : Lower(game.file) == Lower(file)) return true;
    if (!game.title_id.empty() && title_id != 0) return game.title_id == FileNames::TitleName(title_id);
    if (game.identified) {
        const std::string& normal = game.normal_name;
        if (!normal.empty() && normal == normal_name) return true;
    }
    return false;
}

std::string TitleKey(const Game& game) {
    if (!game.title_id.empty()) return "title:" + game.title_id;
    if (!game.ids.empty()) return game.ids.begin()->first + ":" + game.ids.begin()->second;
    if (game.identified) {
        const auto name = game.normal_name.empty() ? NormalName(game.name) : game.normal_name;
        if (!name.empty()) return "name:" + name;
    }
    return "file:" + Lower(BaseName(game.file));
}

} // namespace Eden::Remote
