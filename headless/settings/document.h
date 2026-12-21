// SPDX-License-Identifier: GPL-3.0-or-later
// Everything the launcher remembers, in one JSON file (config/prosperoeden.json):
//
//   {
//     "version": 1,
//     "video": { "renderer": "vulkan", "fps_overlay": true, "resolution": "1x",
//                "upscaling_filter": "bilinear", "astc_textures": "compressed",
//                "refresh_rate": "60",
//                "output_resolution": "1080p", "frame_gen": false, "frame_gen_method": "lsfg",
//                "frame_gen_target": "auto", "frame_gen_multiplier": "2", "post_processing": "Cinematic" },
//     "audio": { "volume": 100, "mute": false, "menu_volume": 70 },
//     "controls": { "vibration": true, "vibration_strength": 100,
//                   "mapping": { "a": "cross", "b": "circle" } },
//     "system": { "language": "en-US", "update_notices": true },
//     "accessibility": { "large_text": false, "high_contrast": false, "reduce_motion": false },
//     "launcher": { "theme": "canopy", "menu_language": "zh-Hans" },
//     "diagnostics": { "detailed_logging": false, "immediate_logs": false },
//     "performance": { "block_list": false, "async_shaders": false, "fast_gpu": false,
//                      "unsafe_cpu": false, "unsafe_dma": false, "reactive_flushing": true,
//                      "skip_invalidation": false, "compact_memory": false, "memory_layout": "4Gb",
//                      "speed_limit": "100", "slow_speed": "50", "turbo_speed": "200" },
//     "game_files": "/mnt/ext1/eden",
//     "library": { "last_game": "Game [id].nsp", "recent": ["Game [id].nsp"] },
//     "games": { "0100000000010000": { "console_mode": "handheld", "renderer": "opengl",
//                                      "resolution": "0.75x", "upscaling_filter": "fsr",
//                                      "astc_textures": "full",
//                                      "refresh_rate": "120", "fps_overlay": false,
//                                      "frame_gen": true, "frame_gen_method": "mihawkgen",
//                                      "frame_gen_target": "120", "frame_gen_multiplier": "3",
//                                      "volume": 80, "mute": false, "vibration": false,
//                                      "language": "ja", "mapping": { "a": "cross" },
//                                      "controller": "handheld",
//                                      "mods": false, "cheats": false,
//                                      "mods_off": ["A mod's folder name"],
//                                      "cheats_on": ["A mod's folder name#A cheat's name"],
//                                      "cheats_off": ["A mod's folder name#Its one cheat's name"],
//                                      "custom_rtc": true, "rtc_offset_minutes": 1440,
//                                      "performance": { "fast_gpu": true } } }
//   }
//
// Missing or mistyped values read as their defaults. Writes replace the file atomically. The
// text files of earlier versions (settings.txt, last-game.txt, recent-games.txt, assets-dir.txt,
// game-<title>-mode.txt) are read once into the JSON file and left in place.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

#include "../file_names.h"
#include "../storage_paths.h"

namespace Eden {
inline std::string SettingsFile() { return ConfigFile("prosperoeden.json"); }

namespace Settings {
using Json = nlohmann::json;

inline std::string Folder(const std::string& file) {
    const auto slash = file.find_last_of('/');
    return slash == std::string::npos ? std::string{"."} : file.substr(0, slash);
}

// Only use the text if the entire file was read successfully.
inline bool ReadFile(const std::string& path, std::string& text) {
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    text.clear();
    char buffer[4096];
    for (std::size_t count; (count = std::fread(buffer, 1, sizeof(buffer), file)) > 0;) text.append(buffer, count);
    const bool ok = !std::ferror(file);
    std::fclose(file);
    return ok;
}

inline bool WriteFile(const std::string& path, std::string_view contents) {
    const std::string temporary = path + ".tmp";
    FILE* file = std::fopen(temporary.c_str(), "wb");
    if (!file) return false;
    bool ok = std::fwrite(contents.data(), 1, contents.size(), file) == contents.size();
    if (std::fflush(file) != 0) ok = false;
    if (std::fclose(file) != 0) ok = false;
    if (ok && std::rename(temporary.c_str(), path.c_str()) == 0) return true;
    std::remove(temporary.c_str());
    return false;
}

// The whole file, every profile's part included: for the code that keeps the profiles (profiles.h).
inline bool WriteWhole(const Json& document, const std::string& file) {
    return WriteFile(file, document.dump(2, ' ', false, Json::error_handler_t::replace) + "\n");
}

inline std::string TitleKey(uint64_t title_id) {
    return FileNames::TitleName(title_id);
}

// The earlier text files, when they are still in the settings folder.
inline Json Legacy(const std::string& folder) {
    Json document = Json::object();
    std::string text;
    if (ReadFile(folder + "/settings.txt", text)) {
        int version, hud, volume, mute, logging, backend = 1;
        char extra;
        std::istringstream input(text);
        if ((input >> version >> hud >> volume >> mute >> logging) &&
            (version == 1 || (version == 2 && (input >> backend))) && !(input >> extra) &&
            (backend == 0 || backend == 1) && (hud == 0 || hud == 1) && volume >= 0 && volume <= 100 &&
            (mute == 0 || mute == 1) && (logging == 0 || logging == 1)) {
            document["video"] = {{"renderer", backend ? "vulkan" : "opengl"}, {"fps_overlay", hud != 0}};
            document["audio"] = {{"volume", volume}, {"mute", mute != 0}};
            document["diagnostics"] = {{"detailed_logging", logging != 0}};
        }
    }
    if (ReadFile(folder + "/last-game.txt", text) && ValidRomPath(text))
        document["library"]["last_game"] = text;
    if (ReadFile(folder + "/recent-games.txt", text)) {
        Json recent = Json::array();
        std::istringstream lines(text);
        for (std::string line; std::getline(lines, line) && recent.size() < 4;)
            if (ValidRomPath(line)) recent.push_back(line);
        if (!recent.empty()) document["library"]["recent"] = recent;
    }
    if (ReadFile(folder + "/assets-dir.txt", text)) {
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
        if (ValidAssetsDir(text)) document["game_files"] = text;
    }
    return document;
}

// The whole settings file; the first read after an update builds it from the earlier text files.
inline Json LoadWhole(const std::string& file) {
    std::string text;
    if (ReadFile(file, text)) {
        Json document = Json::parse(text, nullptr, false);
        return document.is_object() ? document : Json::object();
    }
    Json document = Legacy(Folder(file));
    if (!document.empty()) {
        document["version"] = 1;
        (void)WriteWhole(document, file);
    }
    return document;
}

// Every profile has its own settings (profiles.h): the ones under Settings, each game's own, and
// the recently played games. The profile that was there before profiles could be chosen keeps
// them where they always were, at the top of the file; every other profile has the same layout
// under "profile_settings"/<its ID>. What belongs to the console and not to a person stays at the
// top for everyone: the game files folder and the profiles themselves.
inline constexpr const char* kSharedKeys[] = {"version", "game_files", "profiles", "profile_settings"};

// Where the chosen profile's settings are in the whole file; empty for the top of the file.
inline std::string ProfileAt(const Json& whole) {
    const Json::json_pointer current("/profiles/current"), first("/profiles/first");
    if (!whole.contains(current) || !whole.at(current).is_string()) return {};
    const std::string key = whole.at(current).get<std::string>();
    const std::string owner = whole.contains(first) && whole.at(first).is_string() ?
        whole.at(first).get<std::string>() : std::string{};
    const bool own = key.size() == 32 && key != owner &&
        std::all_of(key.begin(), key.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
    return own ? "/profile_settings/" + key : std::string{};
}

// The settings of the profile that is playing, as one document: what every reader and writer of
// settings below works on. For the first profile that is the file itself.
inline Json Load(const std::string& file) {
    Json whole = LoadWhole(file);
    const std::string at = ProfileAt(whole);
    if (at.empty()) return whole;
    const Json::json_pointer pointer(at);
    Json view = whole.contains(pointer) && whole.at(pointer).is_object() ? whole.at(pointer) : Json::object();
    for (const char* key : kSharedKeys)
        if (whole.contains(key)) view[key] = whole[key];
    return view;
}

inline Json LoadForWrite(const std::string& file) {
    Json document = Load(file);
    document["version"] = 1;
    return document;
}

inline Json& GameObject(Json& document, uint64_t title_id) {
    auto& game = document["games"][TitleKey(title_id)];
    if (!game.is_object()) game = Json::object();
    return game;
}

// Writes the playing profile's settings back into the file, and with them what is shared.
inline bool Write(const Json& document, const std::string& file) {
    Json whole = LoadWhole(file);
    const std::string at = ProfileAt(whole);
    if (at.empty()) {
        // The first profile's settings are the top of the file: the other profiles' parts, which
        // this document may be older than, are kept as the file has them.
        Json next = document;
        if (whole.contains("profile_settings")) next["profile_settings"] = whole["profile_settings"];
        return WriteWhole(next, file);
    }
    Json own = document;
    for (const char* key : kSharedKeys) own.erase(key);
    whole[Json::json_pointer(at)] = std::move(own);
    whole["version"] = 1;
    // The game files folder is the console's: a profile that changes it changes it for everyone.
    if (document.contains("game_files")) whole["game_files"] = document["game_files"];
    return WriteWhole(whole, file);
}

inline bool Bool(const Json& document, const Json::json_pointer& at, bool fallback) {
    return document.contains(at) && document.at(at).is_boolean() ? document.at(at).get<bool>() : fallback;
}
inline int Int(const Json& document, const Json::json_pointer& at, int fallback) {
    return document.contains(at) && document.at(at).is_number_integer() ? document.at(at).get<int>() : fallback;
}
inline std::string String(const Json& document, const Json::json_pointer& at) {
    return document.contains(at) && document.at(at).is_string() ? document.at(at).get<std::string>() : std::string{};
}
} // namespace Settings
} // namespace Eden
