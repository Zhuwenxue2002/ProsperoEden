// ProsperoEden - State shared by the home screen, game grid and per-game settings.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pe/audio/sounds.hpp"
#include "pe/ui/navigation.hpp"
#include "pe/ui/services.hpp"
#include "pe/ui/widgets.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <future>
#include <optional>
#include <string>
#include <vector>

namespace pe::ui
{

struct HomePage
{
    Home info;
    std::string session;
    bool docked = true;
    bool text_stale = false; // refresh after the scan releases the metadata reader
    int focus = 0; // main action, game settings, recent games, then View all
    bool on_grid = false;
    std::array<tween::Spring, 12> highlights{};
    std::array<tween::Spring, 4> controller_lit{};
    std::array<float, 4> controller_pop{};

    void name_games(const std::vector<Game> &games);
    void update_focus(float dt, bool rail_focus, float responsiveness);
    std::optional<audio::Cue> update_controllers(float dt, unsigned connected);

  private:
    unsigned controllers = 0;
    bool controllers_known = false;
};

struct LibraryPage
{
    std::vector<Game> games;
    bool loaded = false;
    bool language_rescan = false;
    float presence_wait = 0.0f;
    ListView list;
    ListView grid_rows;
    tween::Spring grid_x;
    tween::Spring grid_y;
    tween::Spring mode; // 0 docked .. 1 handheld
    tween::Spring mods_switch;
    tween::Spring detail;
    bool docked = true;
    bool details_read = true;
    int changes = 0;
    std::string session;

    Game &selected() { return games[static_cast<std::size_t>(list.selected)]; }
    const Game &selected() const { return games[static_cast<std::size_t>(list.selected)]; }
    std::string selected_file() const;
    void restore_selection(const std::string &file, int fallback);
    void refresh_selection(SettingsService &settings, const Navigation &nav);
    void sync_grid(bool snap, const Navigation &nav);
    void update(float dt, float cursor_spring);

    bool scanning() const { return scan_.valid(); }
    void start_scan(LibraryService &service);
    std::optional<std::vector<Game>> take_scan(bool wait);
    void wait_for_scan() const;

  private:
    std::future<std::vector<Game>> scan_;
};

struct GamePage
{
    GameSettings settings;
    bool docked = true;
    bool from_home = false; // where to return after closing game settings
    SaveSource import_source = SaveSource::none;
    bool import_armed = false;
    bool delete_armed = false;
    ListView rows;
    tween::Spring pane; // focus on the category or on its options
    std::vector<Mod> mods;
    ListView mod_rows;
    std::vector<GameCheat> cheats;
    bool cheats_enabled = true;
    ListView cheat_rows;
    int category = 0;
    ListView options;

    void read_cheats(LibraryService &service, std::uint64_t title_id);
    bool save(SettingsService &service, std::uint64_t title_id, const GameSettings &next);
    void update(float dt, bool in_pane);

    std::atomic<bool> seed_stop{false};
    std::future<std::optional<std::int64_t>> seed_edit;
    void close_keyboard();
};

} // namespace pe::ui
