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
//                      "skip_invalidation": false, "compact_memory": false, "static_compile": false, "memory_layout": "4Gb",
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
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

#include "../file_names.h"
#include "../storage_io.h"
#include "../storage_paths.h"

namespace Eden {
inline std::string SettingsFile() { return ConfigFile("prosperoeden.json"); }

namespace Settings {
using Json = nlohmann::json;

inline std::string Folder(const std::string& file) {
    const auto slash = file.find_last_of('/');
    return slash == std::string::npos ? std::string{"."} : file.substr(0, slash);
}

namespace Detail {
inline std::mutex document_mutex;

inline bool WriteWhole(const Json& document, const std::string& file) {
    return Storage::Replace(file, document.dump(2, ' ', false, Json::error_handler_t::replace) + "\n");
}

// The earlier text files, when they are still in the settings folder.
inline Json Legacy(const std::string& folder) {
    Json document = Json::object();
    std::string text;
    if (Storage::Read(folder + "/settings.txt", text) == Storage::ReadResult::Ok) {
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
    if (Storage::Read(folder + "/last-game.txt", text) == Storage::ReadResult::Ok && ValidRomPath(text))
        document["library"]["last_game"] = text;
    if (Storage::Read(folder + "/recent-games.txt", text) == Storage::ReadResult::Ok) {
        Json recent = Json::array();
        std::istringstream lines(text);
        for (std::string line; std::getline(lines, line) && recent.size() < 4;)
            if (ValidRomPath(line)) recent.push_back(line);
        if (!recent.empty()) document["library"]["recent"] = recent;
    }
    if (Storage::Read(folder + "/assets-dir.txt", text) == Storage::ReadResult::Ok) {
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
        if (ValidAssetsDir(text)) document["game_files"] = text;
    }
    return document;
}

// Only a missing file should trigger migration. An unreadable or invalid
// document may be read with defaults, but never replaced by those defaults.
inline Json ReadWhole(const std::string& file, bool persist_legacy) {
    std::string text;
    const auto result = Storage::Read(file, text);
    if (result == Storage::ReadResult::Error) return Json(Json::value_t::discarded);
    if (result == Storage::ReadResult::Ok) return Json::parse(text, nullptr, false);
    Json document = Legacy(Folder(file));
    if (persist_legacy && !document.empty()) {
        document["version"] = 1;
        (void)WriteWhole(document, file);
    }
    return document;
}
} // namespace Detail

inline Json LoadWhole(const std::string& file) {
    const std::lock_guard lock(Detail::document_mutex);
    Json document = Detail::ReadWhole(file, true);
    if (!document.is_object()) return Json::object();
    return document;
}

// Serialize the entire read/modify/replace operation. A callback returns false
// when no change is needed. It must only edit its argument, never reload the file.
inline bool UpdateWhole(const std::string& file, auto edit) {
    const std::lock_guard lock(Detail::document_mutex);
    Json whole = Detail::ReadWhole(file, false);
    if (!whole.is_object()) return false;
    try {
        if (!edit(whole)) return true;
        whole["version"] = 1;
        return Detail::WriteWhole(whole, file);
    } catch (const Json::exception&) {
        // A section with an unexpected type cannot be edited safely.
        return false;
    }
}

inline std::string TitleKey(uint64_t title_id) {
    return FileNames::TitleName(title_id);
}

// Every profile has its own settings (profiles.h): the ones under Settings, each game's own, and
// the recently played games. The profile that was there before profiles could be chosen keeps
// them where they always were, at the top of the file; every other profile has the same layout
// under "profile_settings"/<its ID>. What belongs to the console and not to a person stays at the
// top for everyone: the game files folder and the profiles themselves.
inline constexpr const char* kSharedKeys[] = {"version", "game_files", "profiles", "profile_settings"};

// Where the chosen profile's settings are in the whole file; empty for the top of the file.
inline std::string ProfileKey(const Json& whole) {
    const Json::json_pointer current("/profiles/current"), first("/profiles/first");
    if (!whole.contains(current) || !whole.at(current).is_string()) return {};
    const std::string key = whole.at(current).get<std::string>();
    const std::string owner = whole.contains(first) && whole.at(first).is_string() ?
        whole.at(first).get<std::string>() : std::string{};
    const bool own = key.size() == 32 && key != owner &&
        std::all_of(key.begin(), key.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
    return own ? key : std::string{};
}

// Ordinary settings readers need only the current profile. In particular,
// reading a secondary profile must not copy every other profile's games.
inline Json Load(const std::string& file) {
    Json whole = LoadWhole(file);
    const auto key = ProfileKey(whole);
    if (key.empty()) return whole;
    const Json::json_pointer at("/profile_settings/" + key);
    if (!whole.contains(at) || !whole.at(at).is_object()) return Json::object();
    return std::move(whole.at(at));
}

inline bool UpdateIfChanged(const std::string& file, auto edit) {
    return UpdateWhole(file, [&](Json& whole) {
        const auto key = ProfileKey(whole);
        auto& profile = key.empty() ? whole : whole["profile_settings"][key];
        if (profile.is_null()) profile = Json::object();
        return edit(profile);
    });
}

inline bool Update(const std::string& file, auto edit) {
    return UpdateIfChanged(file, [&](Json& profile) {
        edit(profile);
        return true;
    });
}

inline Json& GameObject(Json& document, uint64_t title_id) {
    auto& game = document["games"][TitleKey(title_id)];
    if (!game.is_object()) game = Json::object();
    return game;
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
