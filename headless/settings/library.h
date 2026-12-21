// SPDX-License-Identifier: GPL-3.0-or-later
// Library history, game files directory and per-title mod and cheat selections.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "document.h"

namespace Eden {
namespace Settings {
// Mod and cheat lists keep the first occurrence of each string, in file order.
inline std::vector<std::string> LoadGameList(uint64_t title_id, const char* key, const std::string& file) {
    std::vector<std::string> names;
    if (!title_id) return names;
    const Json document = Load(file);
    const Json::json_pointer at("/games/" + TitleKey(title_id) + "/" + key);
    if (!document.contains(at) || !document.at(at).is_array()) return names;
    for (const auto& entry : document.at(at)) {
        if (!entry.is_string()) continue;
        const auto& name = entry.get_ref<const std::string&>();
        if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    }
    return names;
}

inline bool SaveGameList(uint64_t title_id, const char* key, const std::vector<std::string>& names,
                         const std::string& file) {
    if (!title_id) return false;
    Json document = LoadForWrite(file);
    auto& game = GameObject(document, title_id);
    if (names.empty()) game.erase(key);
    else game[key] = names;
    return Write(document, file);
}

inline bool SetGameListEntry(uint64_t title_id, const char* key, std::string_view name, bool listed,
                             const std::string& file) {
    if (!title_id) return false;
    auto names = LoadGameList(title_id, key, file);
    std::erase(names, name);
    if (listed) names.emplace_back(name);
    return SaveGameList(title_id, key, names, file);
}

// A game's switch that is on unless the player turned it off (`key`: false).
inline bool LoadGameSwitch(uint64_t title_id, const char* key, const std::string& file) {
    if (!title_id) return true;
    return Bool(Load(file), Json::json_pointer("/games/" + TitleKey(title_id) + "/" + key), true);
}

inline bool SaveGameSwitch(uint64_t title_id, const char* key, bool enabled, const std::string& file) {
    if (!title_id) return false;
    Json document = LoadForWrite(file);
    auto& game = GameObject(document, title_id);
    if (enabled) game.erase(key);
    else game[key] = false;
    return Write(document, file);
}
} // namespace Settings

// A mod is on unless it is listed, so one added later is used without a visit to the launcher.
inline std::vector<std::string> LoadDisabledMods(uint64_t title_id, const std::string& file = SettingsFile()) {
    return Settings::LoadGameList(title_id, "mods_off", file);
}

inline bool SaveModEnabled(uint64_t title_id, std::string_view name, bool enabled,
                           const std::string& file = SettingsFile()) {
    if (name.empty() || name.size() > 255) return false;
    return Settings::SetGameListEntry(title_id, "mods_off", name, !enabled, file);
}

// The Library's Mods switch: one switch for all of a game's mods, on unless the player turned it
// off ("mods": false). The mods' own switches (mods_off) keep their state behind it.
inline bool LoadModsEnabled(uint64_t title_id, const std::string& file = SettingsFile()) {
    return Settings::LoadGameSwitch(title_id, "mods", file);
}

inline bool SaveModsEnabled(uint64_t title_id, bool enabled, const std::string& file = SettingsFile()) {
    return Settings::SaveGameSwitch(title_id, "mods", enabled, file);
}

// Game settings > Cheats: one switch for all of a game's cheats, apart from the Mods switch, on
// unless the player turned it off ("cheats": false). The cheats' own switches keep their state
// behind it.
inline bool LoadCheatsEnabled(uint64_t title_id, const std::string& file = SettingsFile()) {
    return Settings::LoadGameSwitch(title_id, "cheats", file);
}

inline bool SaveCheatsEnabled(uint64_t title_id, bool enabled, const std::string& file = SettingsFile()) {
    return Settings::SaveGameSwitch(title_id, "cheats", enabled, file);
}

// The cheats chosen for a game, each as "<mod>#<cheat>" (mods.h). A mod that lists several cheats
// has them chosen one by one, and none runs until it is chosen.
inline std::vector<std::string> LoadChosenCheats(uint64_t title_id, const std::string& file = SettingsFile()) {
    return Settings::LoadGameList(title_id, "cheats_on", file);
}

inline bool SaveChosenCheats(uint64_t title_id, const std::vector<std::string>& ids,
                             const std::string& file = SettingsFile()) {
    return Settings::SaveGameList(title_id, "cheats_on", ids, file);
}

// The single cheats of mods that also patch the code or replace files, switched off on their own
// in the Cheats list, each as "<mod>#<cheat>" (cheats.h). They run unless listed, as before the
// Cheats list had them.
inline std::vector<std::string> LoadCheatsOff(uint64_t title_id, const std::string& file = SettingsFile()) {
    return Settings::LoadGameList(title_id, "cheats_off", file);
}

inline bool SaveCheatOff(uint64_t title_id, std::string_view key, bool off, const std::string& file = SettingsFile()) {
    if (key.empty() || key.size() > 512) return false;
    return Settings::SetGameListEntry(title_id, "cheats_off", key, off, file);
}

inline std::string LoadLastGame(const std::string& file = SettingsFile()) {
    const Settings::Json document = Settings::Load(file);
    const std::string name = Settings::String(document, Settings::Json::json_pointer("/library/last_game"));
    return ValidRomPath(name) ? name : std::string{};
}

inline bool SaveLastGame(std::string_view name, const std::string& file = SettingsFile()) {
    if (!ValidRomPath(name)) return false;
    Settings::Json document = Settings::LoadForWrite(file);
    document["library"]["last_game"] = std::string(name);
    return Settings::Write(document, file);
}

inline std::vector<std::string> LoadRecentGames(const std::string& file = SettingsFile()) {
    using Settings::Json;
    const Json document = Settings::Load(file);
    const Json::json_pointer at("/library/recent");
    std::vector<std::string> recent;
    if (!document.contains(at) || !document.at(at).is_array()) return recent;
    for (const auto& entry : document.at(at)) {
        if (!entry.is_string()) continue;
        const std::string name = entry.get<std::string>();
        if (recent.size() < 8 && ValidRomPath(name) && std::find(recent.begin(), recent.end(), name) == recent.end())
            recent.push_back(name);
    }
    return recent;
}

inline bool SaveRecentGame(std::string_view name, const std::string& file = SettingsFile()) {
    if (!ValidRomPath(name)) return false;
    auto recent = LoadRecentGames(file);
    std::erase(recent, name);
    recent.insert(recent.begin(), std::string(name));
    if (recent.size() > 8) recent.resize(8);
    Settings::Json document = Settings::LoadForWrite(file);
    document["library"]["recent"] = recent;
    return Settings::Write(document, file);
}

// The saved game files folder, or empty when none is saved.
inline std::string LoadSavedAssetsDir(const std::string& file = SettingsFile()) {
    const std::string value = Settings::String(Settings::Load(file), Settings::Json::json_pointer("/game_files"));
    return ValidAssetsDir(value) ? value : std::string{};
}

inline bool SaveAssetsDir(std::string_view directory, const std::string& file = SettingsFile()) {
    if (!ValidAssetsDir(directory)) return false;
    Settings::Json document = Settings::LoadForWrite(file);
    document["game_files"] = std::string(directory);
    return Settings::Write(document, file);
}
} // namespace Eden
