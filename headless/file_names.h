// SPDX-License-Identifier: GPL-3.0-or-later
// Names used by the Library, its settings and the files kept for each game.
#pragma once

#include <cctype>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace Eden {
namespace FileNames {

inline std::string Lower(std::string_view text) {
    std::string result(text);
    for (char& c : result) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return result;
}

inline std::string Extension(std::string_view path) {
    const auto dot = path.find_last_of('.');
    if (dot == std::string_view::npos || dot + 1 == path.size()) return {};
    return Lower(path.substr(dot));
}

// Save folders, mods and per-game settings all use a 16-digit uppercase title ID.
inline std::string TitleName(std::uint64_t title_id) {
    char name[17];
    std::snprintf(name, sizeof(name), "%016" PRIX64, title_id);
    return name;
}

} // namespace FileNames

// A game's file as the Library names it: its path in the game files folder's roms/, either its
// name ("Game.nsp") or a game folder and its name ("Game/Game.nsp", the game's update and DLC
// beside it). Readable characters, one folder at most, never a hidden folder, "." or "..". The
// extensions are the containers Eden loads: NSP and XCI, and the block-compressed NSZ and XCZ.
inline bool ValidRomPath(std::string_view name) {
    if (name.size() < 5 || name.size() > 511) return false;
    for (unsigned char c : name)
        if (c < 32 || c == 127 || c == '\\') return false;
    if (const auto slash = name.find('/'); slash != std::string_view::npos) {
        if (slash == 0 || name[0] == '.' || name.find('/', slash + 1) != std::string_view::npos) return false;
        if (slash > 255 || name.size() - slash - 1 < 5 || name.size() - slash - 1 > 255) return false;
    } else if (name.size() > 255) {
        return false;
    }
    const auto extension = FileNames::Lower(name.substr(name.size() - 4));
    return extension == ".nsp" || extension == ".xci" || extension == ".nsz" || extension == ".xcz";
}

// A wallpaper's file name: the name alone (the image lives in the wallpapers folder), readable
// characters, at most 128 bytes. Empty means no wallpaper; "." and ".." are never a file.
inline bool ValidWallpaperName(std::string_view name) {
    if (name.empty()) return true;
    if (name.size() > 128 || name == "." || name == "..") return false;
    for (unsigned char c : name)
        if (c < 32 || c == 127 || c == '/' || c == '\\') return false;
    return true;
}

} // namespace Eden
