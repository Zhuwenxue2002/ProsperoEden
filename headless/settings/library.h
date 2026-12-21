// SPDX-License-Identifier: GPL-3.0-or-later
// Library history, game files directory and per-title mod and cheat selections.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "document.h"

namespace Eden {
namespace Settings {
// Mod and cheat lists keep the first occurrence of each string, in file order.
inline std::vector<std::string> ReadGameList(const Json& game, const char* key) {
    std::vector<std::string> names;
    const auto list = game.find(key);
    if (list == game.end() || !list->is_array()) return names;
    for (const auto& entry : *list) {
        if (!entry.is_string()) continue;
        const auto& name = entry.get_ref<const std::string&>();
        if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    }
    return names;
}

inline bool EditGameList(uint64_t title_id, const char* key, const std::string& file, auto edit) {
    if (!title_id) return false;
    Json document = LoadForWrite(file);
    auto& game = GameObject(document, title_id);
    auto names = ReadGameList(game, key);
    edit(names);
    if (names.empty()) game.erase(key);
    else game[key] = std::move(names);
    return Write(document, file);
}

inline bool SetGameListEntry(uint64_t title_id, const char* key, std::string_view name, bool listed,
                             const std::string& file) {
    return EditGameList(title_id, key, file, [&](auto& names) {
        std::erase(names, name);
        if (listed) names.emplace_back(name);
    });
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

// Read a game's saved selections together. A caller that needs just the master
// switch need not build any lists. Switches never overwrite individual choices.
class ModSettings {
public:
    explicit ModSettings(uint64_t title_id, const std::string& file = SettingsFile()) {
        if (!title_id) return;
        auto document = Settings::Load(file);
        const Settings::Json::json_pointer at("/games/" + Settings::TitleKey(title_id));
        if (document.contains(at)) game = std::move(document.at(at));
    }

    bool ModsEnabled() const { return Settings::Bool(game, Settings::Json::json_pointer("/mods"), true); }
    bool CheatsEnabled() const { return Settings::Bool(game, Settings::Json::json_pointer("/cheats"), true); }

    // A new mod is enabled. Multi-cheat mods use opt-in IDs. A single cheat
    // packaged with other patches is enabled unless switched off individually.
    std::vector<std::string> DisabledMods() const { return Settings::ReadGameList(game, "mods_off"); }
    std::vector<std::string> ChosenCheats() const { return Settings::ReadGameList(game, "cheats_on"); }
    std::vector<std::string> DisabledCheats() const { return Settings::ReadGameList(game, "cheats_off"); }

private:
    Settings::Json game;
};

inline bool SaveModEnabled(uint64_t title_id, std::string_view name, bool enabled,
                           const std::string& file = SettingsFile()) {
    if (name.empty() || name.size() > 255) return false;
    return Settings::SetGameListEntry(title_id, "mods_off", name, !enabled, file);
}

inline bool SaveModsEnabled(uint64_t title_id, bool enabled, const std::string& file = SettingsFile()) {
    return Settings::SaveGameSwitch(title_id, "mods", enabled, file);
}

inline bool SaveCheatsEnabled(uint64_t title_id, bool enabled, const std::string& file = SettingsFile()) {
    return Settings::SaveGameSwitch(title_id, "cheats", enabled, file);
}

inline bool EditChosenCheats(uint64_t title_id, auto edit, const std::string& file = SettingsFile()) {
    return Settings::EditGameList(title_id, "cheats_on", file, edit);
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
