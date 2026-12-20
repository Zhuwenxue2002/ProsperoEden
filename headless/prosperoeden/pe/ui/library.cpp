// ProsperoEden - Launcher library: the game list, its details and per-game settings.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pe/ui/launcher.hpp"

#include "pe/core/log.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <future>
#include <string>
#include <utility>

namespace pe::ui
{

using audio::Cue;

namespace
{

// The Library: covers four to a row at the left, the selected game's details at the right.
constexpr int kColumns = 4;
constexpr float kCover = 240.0f;
constexpr float kCellPitchX = kCover + 32.0f;
constexpr float kCellPitchY = 346.0f; // a cover, its name on up to two lines, a line under it, and the gap
constexpr float kGridTop = 152.0f;
constexpr float kGridBottom = 972.0f;
constexpr float kGridWidth = kCellPitchX * (kColumns - 1) + kCover;
constexpr Rect kDetail{1304.0f, 136.0f, 520.0f, 836.0f};

// A game's settings: a page of three parts beside the rail.
constexpr Rect kKinds{layout::kLeft, 160.0f, 400.0f, 792.0f};
constexpr float kKindPitch = 80.0f;
constexpr float kKindHeight = 72.0f;
constexpr Rect kMiddle{624.0f, 160.0f, 760.0f, 792.0f};
constexpr Rect kExplain{1424.0f, 160.0f, 400.0f, 792.0f};

// The game page's rows on the left. Video to Language open what the game does differently from
// Settings (game_options.cpp).
enum GameRow : int
{
    row_mode,
    row_video,
    row_performance,
    row_audio,
    row_controls,
    row_system,
    row_language,
    row_mods,
    row_cheats,
    row_save,   // in builds that move saves
    row_delete, // a game a download source has: deleted from the console
};
constexpr const char *kKindNames[] = {TR("Console mode"), TR("Video"),    TR("Performance"),
                                      TR("Audio"),        TR("Controls"), TR("System"),
                                      TR("Language"),     TR("Mods"),     TR("Cheats"),
                                      TR("Save data"),    TR("Delete from console")};

// The mod Eden makes of a game's cheats folder (headless/mods.h), named in the player's language.
constexpr const char *kCheatsFolder = TR("Cheats folder");

// "3 changed", or that the game follows Settings.
std::string changes_text(int changes)
{
    return changes == 0 ? std::string{tr("Follows Settings")} : fill(tr("{0} changed"), {std::to_string(changes)});
}

} // namespace

void LibraryPage::start_scan(LibraryService &service)
{
    if (!scanning())
        scan_ = std::async(std::launch::async, [&service] { return service.games(); });
}

void LibraryPage::wait_for_scan() const
{
    if (scanning())
        scan_.wait();
}

std::optional<std::vector<Game>> LibraryPage::take_scan(bool wait)
{
    if (!scanning() || (!wait && scan_.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
        return std::nullopt;
    return scan_.get();
}

void Launcher::start_scan()
{
    if (home_.info.setup_ready)
        library_.start_scan(services_);
}

void LibraryPage::update(float dt, float cursor_spring)
{
    list.update(dt);
    grid_rows.update(dt);
    grid_x.update(dt, cursor_spring);
    grid_y.update(dt, cursor_spring);
    mode.target = docked ? 0.0f : 1.0f;
    mode.update(dt, 22.0f);
    const bool mods_on = list.selected >= 0 && list.selected < static_cast<int>(games.size()) &&
                         selected().mods_enabled;
    mods_switch.target = mods_on ? 1.0f : 0.0f;
    mods_switch.update(dt, 22.0f);
    detail.target = 1.0f;
    detail.update(dt, 14.0f);
}

// A game's name as it is shown: with the characters a font has, the launcher's own or the
// console's. One with nothing left that says anything (a name in a script no font here has, or
// on a console whose fonts could not be read) is replaced by the name its file gives, rather than
// drawn as question marks.
static std::string shown_name(const gfx::Font *font, const std::string &name, const std::string &file)
{
    if (font == nullptr || name.empty() || font->can_draw(name))
        return name;
    std::string kept;
    for (const char c : font->drawable(name))
        if (c != ' ' || (!kept.empty() && kept.back() != ' '))
            kept += c;
    while (!kept.empty() && kept.back() == ' ')
        kept.pop_back();
    const bool says = std::any_of(kept.begin(), kept.end(), [](char c)
                                  { return std::isalnum(static_cast<unsigned char>(c)) != 0 ||
                                           static_cast<unsigned char>(c) >= 0x80; });
    if (says)
        return kept;
    const std::string stem = file.substr(0, file.find_last_of('.'));
    return stem.empty() ? name : stem;
}

void Launcher::finish_scan(bool wait)
{
    try
    {
        if (auto games = library_.take_scan(wait))
            apply_games(std::move(*games));
    }
    catch (const std::exception &error)
    {
        sys::log("game list: %s", error.what());
        library_.loaded = true; // the list stays as it was
    }
}

std::string LibraryPage::selected_file() const
{
    return list.selected < static_cast<int>(games.size()) ? selected().file : std::string{};
}

void LibraryPage::restore_selection(const std::string &file, int fallback)
{
    const int count = static_cast<int>(games.size());
    int index = std::min(fallback, std::max(0, count - 1));
    for (int i = 0; i < count; ++i)
        if (games[static_cast<std::size_t>(i)].file == file)
            index = i;
    list.reset(count, index);
}

void Launcher::apply_games(std::vector<Game> games)
{
    // The same games in the same order (the usual case) keep the list where it is; otherwise
    // the selection follows its game.
    bool same = library_.loaded && games.size() == library_.games.size();
    for (std::size_t i = 0; same && i < games.size(); ++i)
        same = games[i].file == library_.games[i].file;
    const std::string selected = library_.selected_file();
    library_.games = std::move(games);
    for (Game &game : library_.games)
        game.name = shown_name(fonts_.font, game.name, game.file);
    library_.loaded = true;
    for (Game &game : library_.games)
        if (game.title_id != 0)
            count_mods(game, game_mods(game.title_id));
    if (!same)
    {
        library_.restore_selection(selected, 0);
        library_.refresh_selection(services_, nav_);
        library_.mode.snap(library_.docked ? 0.0f : 1.0f);
    }
    home_.name_games(library_.games);
}

void Launcher::read_home()
{
    // home() takes the metadata reader's lock, which a scan holds for its whole run: say the text
    // is stale and let the frame update read it once the scan is done, rather than stop the frame.
    if (library_.scanning())
    {
        home_.text_stale = true;
        return;
    }
    home_.info = services_.home();
    home_.info.last_title = shown_name(fonts_.font, home_.info.last_title, home_.info.last_file);
    for (Recent &recent : home_.info.recents)
        recent.title = shown_name(fonts_.font, recent.title, recent.file);
    if (home_.info.last_title_id == 0)
        return;
    const std::vector<Mod> mods = game_mods(home_.info.last_title_id);
    home_.info.last_mods = static_cast<int>(mods.size());
    // With the game's Mods switch off none of them is on.
    const bool enabled = mods.empty() || services_.mods_enabled(home_.info.last_title_id);
    home_.info.last_mods_on = !enabled ? 0 : static_cast<int>(
        std::count_if(mods.begin(), mods.end(), [](const Mod &mod) { return mod.enabled; }));
}

void Launcher::check_games_present()
{
    // The home screen: its game, or one of its recent ones, is gone. Its focus stays where it can.
    if (nav_.screen == Screen::home && dialogs_.active() == Modal::none)
    {
        bool gone = home_.info.last_exists && !services_.game_exists(home_.info.last_file);
        for (const Recent &recent : home_.info.recents)
            gone = gone || !services_.game_exists(recent.file);
        if (gone)
        {
            read_home();
            const int recents = static_cast<int>(home_.info.recents.size());
            // (2..9 are recent games, 10 is "view all", 1 is game settings: home.cpp.)
            if (home_.focus >= 2 && home_.focus < 10 && home_.focus - 2 >= recents)
                home_.focus = recents > 0 ? 1 + recents : 10;
            if (home_.focus == 1 && !home_.info.last_exists)
                home_.focus = 0;
        }
    }
    // The Library's list, whatever screen shows: a game's own dialogs stay with their game.
    if (dialogs_.active() == Modal::none)
        drop_missing_games();
}

bool Launcher::drop_missing_games()
{
    if (!library_.loaded)
        return false;
    const std::string selected = library_.selected_file();
    // A game on download sources has no file yet: it leaves when their lists do not have it.
    const auto gone = std::remove_if(library_.games.begin(), library_.games.end(), [this](const Game &game)
                                     { return !game.remote && !services_.game_exists(game.file); });
    if (gone == library_.games.end())
        return false;
    library_.games.erase(gone, library_.games.end());
    // The selection stays on its game, or on the one that took its place.
    library_.restore_selection(selected, library_.list.selected);
    library_.refresh_selection(services_, nav_);
    return true;
}

void Launcher::count_mods(Game &game, const std::vector<Mod> &mods)
{
    game.mods = static_cast<int>(mods.size());
    // The game's Mods switch (the Library's) comes first: off, none of its mods is used, whatever
    // their own switches say.
    game.mods_enabled = mods.empty() || services_.mods_enabled(game.title_id);
    game.mods_on = !game.mods_enabled ? 0 : static_cast<int>(
        std::count_if(mods.begin(), mods.end(), [](const Mod &mod) { return mod.enabled; }));
    // The home screen says the same of its game.
    if (game.file == home_.info.last_file && home_.info.last_title_id != 0)
    {
        home_.info.last_mods = game.mods;
        home_.info.last_mods_on = game.mods_on;
    }
}

std::vector<Mod> Launcher::game_mods(std::uint64_t title_id)
{
    std::vector<Mod> mods = services_.mods(title_id);
    std::erase_if(mods, [](const Mod &mod) { return mod.cheats_only; });
    return mods;
}

void Launcher::read_mods(Game &game)
{
    game_.mods = game_mods(game.title_id);
    count_mods(game, game_.mods);
    game_.read_cheats(services_, game.title_id);
}

void GamePage::read_cheats(LibraryService &service, std::uint64_t title_id)
{
    cheats = service.cheats(title_id);
    cheats_enabled = service.cheats_enabled(title_id);
}

std::string Launcher::addons_line(const std::string &addons, int mods, int mods_on, bool brief)
{
    std::string line = addons;
    if (mods > 0)
    {
        // Mods that are switched off are still there: "1 of 2 mods on", or "1/2 mods" where there
        // is little room.
        const std::string count = std::to_string(mods);
        const char *counted = mods == 1 ? tr("{0} mod") : tr("{0} mods");
        line += (line.empty() ? "" : ", ") +
                (mods_on == mods ? fill(counted, {count}) :
                 brief ? fill(counted, {std::to_string(mods_on) + "/" + count}) :
                         fill(tr("{0} of {1} mods on"), {std::to_string(mods_on), count}));
    }
    return line.empty() ? std::string{tr("None")} : line;
}

std::string Launcher::hertz(int refresh)
{
    return fill(tr("{0} Hz"), {refresh == 1 ? "120" : "60"});
}

void Launcher::enter_library()
{
    if (library_.loaded)
    {
        // Games copied to the console since the list was read appear in a moment; games taken
        // away leave it at once.
        finish_scan(false);
        drop_missing_games();
        start_scan();
    }
    else
    {
        start_scan();
        finish_scan(true);
    }
    library_.list.wrap = false;
    library_.list.reset(static_cast<int>(library_.games.size()), 0);
    library_.refresh_selection(services_, nav_);
    library_.sync_grid(true, nav_);
    library_.detail.snap(1.0f);
    library_.mode.snap(library_.docked ? 0.0f : 1.0f);
}

void LibraryPage::refresh_selection(SettingsService &settings, const Navigation &nav)
{
    const std::uint64_t id = games.empty() ? 0 : selected().title_id;
    docked = id == 0 || settings.docked(id);
    // Its Mods switch shows its state at once; it only animates when changed.
    mods_switch.snap(!games.empty() && selected().mods_enabled ? 1.0f : 0.0f);
    detail.value = 0.0f;
    detail.velocity = 0.0f;
    // What it has of its own is read once the selection rests (read_selected_details).
    details_read = false;
    changes = 0;
    session.clear();
    sync_grid(false, nav);
}

void LibraryPage::sync_grid(bool snap, const Navigation &nav)
{
    const int count = static_cast<int>(games.size());
    const int rows = (count + kColumns - 1) / kColumns;
    const int row = count > 0 ? list.selected / kColumns : 0;
    const bool panel = th().top_nav;
    grid_rows.visible = panel ? 3 : 2;
    grid_rows.pitch = panel ? 248.0f : kCellPitchY;
    grid_rows.wrap = false;
    if (snap || grid_rows.count != rows)
        grid_rows.reset(rows, row);
    else
        grid_rows.select(row);
    grid_x.target = static_cast<float>(count > 0 ? list.selected % kColumns : 0) * kCellPitchX;
    grid_y.target = static_cast<float>(row) * kCellPitchY;
    // The highlight glides only where it can be seen doing it.
    if (snap || nav.screen != Screen::library || nav.transition.running)
    {
        grid_x.snap(grid_x.target);
        grid_y.snap(grid_y.target);
    }
}

void Launcher::read_selected_details()
{
    library_.details_read = true;
    library_.changes = 0;
    library_.session.clear();
    if (library_.games.empty())
        return;
    const Game &game = library_.selected();
    if (game.title_id == 0 || game.remote)
        return;
    const GameSettings own = services_.game_settings(game.title_id);
    library_.changes = game_changes(own);
    library_.session = session_line(own, library_.docked);
}

void Launcher::report_game_save(bool saved)
{
    say(saved ? tr("Saved for this game. Applies on next launch.") : tr("Could not save. Please try again."),
        !saved);
    cue(saved ? Cue::toggle : Cue::error);
}

void Launcher::open_game_settings(Game &game, bool from_home)
{
    if (game.remote || game.title_id == 0)
    {
        // Only the Library shows a message. The minimal home grid plays the error cue alone.
        if (nav_.screen == Screen::library)
            say(game.remote ? tr("Download the game to change its settings.") :
                              tr("This game's settings cannot be saved (no title ID)."), true);
        cue(Cue::error);
        return;
    }
    game_.settings = services_.game_settings(game.title_id);
    game_.docked = library_.docked;
    game_.from_home = from_home;
    game_.import_source = services_.save_transfer_available() ?
                         services_.save_import_source(game.title_id) : SaveSource::none;
    game_.import_armed = false;
    game_.delete_armed = false;
    read_mods(game);
    open_modal(Modal::game);
    game_.pane.snap(0.0f);
    game_.rows.visible = 11;
    game_.rows.pitch = game_kind_pitch();
    game_.rows.reset(dialog_rows(Modal::game), 0);
}

void Launcher::press_game_grid(Key key)
{
    const bool home = nav_.screen == Screen::home;
    const int count = static_cast<int>(library_.games.size());
    Game *game = count > 0 ? &library_.selected() : nullptr;
    const auto go = [&](int next)
    {
        if (home)
            library_.list.selected = next;
        else
        {
            if (!library_.list.select(next))
                return;
            message_.clear();
        }
        library_.refresh_selection(services_, nav_);
        if (!home)
            library_.mode.snap(library_.docked ? 0.0f : 1.0f);
        cue(Cue::focus);
    };
    switch (key)
    {
    case Key::circle:
        if (!home)
            go_section(0);
        return;
    case Key::up:
    case Key::down:
    {
        if (count == 0)
            return;
        int next = library_.list.selected + (key == Key::down ? kColumns : -kColumns);
        // Down onto a place the last row does not have: its last game.
        if (next >= count && library_.list.selected / kColumns < (count - 1) / kColumns)
            next = count - 1;
        if (next >= 0 && next < count)
            go(next);
        return;
    }
    case Key::left:
        if (count == 0 || library_.list.selected % kColumns == 0)
        {
            if (!home)
                return focus_rail();
            home_.on_grid = false;
            cue(Cue::focus);
            return;
        }
        go(library_.list.selected - 1);
        return;
    case Key::right:
        if (count > 0 && library_.list.selected % kColumns != kColumns - 1 && library_.list.selected + 1 < count)
            go(library_.list.selected + 1);
        return;
    case Key::square:
    {
        if (!game)
            return;
        if (game->remote)
            return queue_remote(*game);
        // The Mods switch leaves the individual mods' switches untouched.
        if (game->title_id == 0 || game->mods == 0)
            return cue(Cue::error);
        const bool saved = services_.set_mods_enabled(game->title_id, !game->mods_enabled);
        if (saved)
            count_mods(*game, game_mods(game->title_id));
        report_game_save(saved);
        return;
    }
    case Key::triangle:
        if (game)
            open_game_settings(*game, home);
        return;
    case Key::cross:
        if (!game || !home_.info.setup_ready)
            return cue(Cue::error);
        if (home)
        {
            nav_.press = 1.0f;
            if (game->remote)
                return queue_remote(*game);
            return launch(game->file, game->name, game->cover);
        }
        if (game->remote)
            return play_remote(*game);
        launch_from_ = {layout::kLeft + static_cast<float>(library_.list.selected % kColumns) * kCellPitchX,
                        kGridTop + static_cast<float>(library_.list.selected / kColumns) * kCellPitchY - library_.grid_rows.scroll(),
                        kCover, kCover};
        launch(game->file, game->name, game->cover);
        return;
    default:
        return;
    }
}

void Launcher::draw_library(Canvas &c)
{
    gfx::DrawList &list = c.list;
    const Theme &t = th();
    const int count = static_cast<int>(library_.games.size());

    if (t.top_nav)
    {
        constexpr float kPanelLeft = layout::kPanelLeft;
        constexpr float kPanelWidth = layout::kPanelWidth;
        constexpr float kPanelCover = 176.0f;
        constexpr float kPanelCellX = (kPanelWidth - kPanelCover) / 3.0f;
        constexpr float kPanelRowPitch = 248.0f;
        constexpr float kPanelTop = layout::kPanelTop;
        constexpr float kPanelBottom = layout::kPanelBottom;
        kicker(c, tr("LIBRARY"), kPanelLeft, baseline(80.0f, 30.0f, t.size_small), t.accent_pale, kPanelWidth);
        if (count == 0)
        {
            text(c, library_.loaded || !home_.info.setup_ready ? tr("No ROM files found.") : tr("Reading..."),
                 kPanelLeft + kPanelWidth * 0.5f, baseline(400.0f, 38.0f, t.size_text), t.size_text,
                 t.copy, Align::center);
        }
        else
        {
            list.push_clip({kPanelLeft - 16.0f, kPanelTop - 8.0f, kPanelWidth + 32.0f,
                            kPanelBottom - kPanelTop + 8.0f});
            const float scroll = library_.grid_rows.scroll();
            const float scale_x = kPanelCellX / kCellPitchX;
            const float scale_y = kPanelRowPitch / kCellPitchY;
            const Rect ring{kPanelLeft + library_.grid_x.value * scale_x,
                            kPanelTop + library_.grid_y.value * scale_y - scroll,
                            kPanelCover, kPanelCover};
            const int first = library_.grid_rows.first_row() * kColumns;
            const int last = std::min(count - 1, (library_.grid_rows.last_row() + 1) * kColumns - 1);
            for (int i = first; i <= last; ++i)
            {
                const Game &game = library_.games[static_cast<std::size_t>(i)];
                const Rect r{kPanelLeft + static_cast<float>(i % kColumns) * kPanelCellX,
                             kPanelTop + static_cast<float>(i / kColumns) * kPanelRowPitch - scroll,
                             kPanelCover, kPanelCover};
                const float near = tween::clamp01(
                    1.0f - (std::fabs(r.x - ring.x) + std::fabs(r.y - ring.y)) / 150.0f);
                const bool grid_active = nav_.screen == Screen::home ? home_.on_grid : !nav_.rail_focus;
                const float f = grid_active ? near : 0.0f;
                const float here = arrive(i - first, 0.018f);
                list.push_opacity(here);
                list.push_transform(1.0f, 0.0f, 0.0f, 0.0f, (1.0f - here) * 14.0f);
                const float sc = 1.0f + (0.04f * f - 0.035f * nav_.press * f) * motion();
                list.push_transform(sc, r.x + r.w * 0.5f, r.y + r.h, 0.0f, 0.0f);
                focus_ring(c, r, t.radius_card, f);
                if (game.remote)
                    remote_cover(c, game.cover, r, t.radius_card, 0.3f + 0.5f * f);
                else
                    cover(c, game.cover, r, t.radius_card, 0.3f + 0.5f * f);
                list.pop_transform();
                text_shrink(c, game.name, r.x, baseline(r.y + kPanelCover + 6.0f, 24.0f, 18.0f),
                            18.0f, gfx::mix(t.body, t.title, f), kPanelCover);
                list.pop_transform();
                list.pop_opacity();
            }
            list.pop_clip();
            if (library_.grid_rows.count > library_.grid_rows.visible && !look().high_contrast)
                list.gradient_rect({kPanelLeft - 16.0f, kPanelBottom - 100.0f, kPanelWidth + 32.0f, 100.0f},
                                   0.0f, t.base.with_alpha(0.0f), t.base.with_alpha(0.72f));
            scrollbar(c, library_.grid_rows, kPanelLeft + kPanelWidth + 12.0f, kPanelTop,
                      kPanelBottom - kPanelTop - 80.0f);
        }
        if (nav_.screen != Screen::home)
        {
            static constexpr Hint kHints[] = {{Pad::cross, TR("Play")},
                                              {Pad::triangle, TR("Game settings")},
                                              {Pad::circle, TR("Home")},
                                              {Pad::l1, TR("Sections"), Pad::r1}};
            draw_footer(c, kHints, 4, count > 0 ? list_position(library_.list.selected + 1, count) : std::string{});
        }
        return;
    }

    const float left = layout::kLeft;
    draw_frame(c, tr("Library"), count > 0 ? fill(tr("{0} games"), {std::to_string(count)}).c_str() : "");

    // ---- the covers ----
    if (count == 0)
    {
        const float cx = left + kGridWidth * 0.5f;
        icon(c, Icon::library, cx, 460.0f, 96.0f, t.rule);
        text_shrink(c, library_.loaded || !home_.info.setup_ready ? tr("No ROM files found.") : tr("Reading..."), cx,
                    baseline(540.0f, 38.0f, t.size_text), t.size_text, t.copy, kGridWidth, Align::center);
    }
    else
    {
        // The window is wider than its covers so the highlight's light is not cut at the sides.
        list.push_clip({left - 30.0f, kGridTop - 24.0f, kGridWidth + 60.0f, kGridBottom - kGridTop + 24.0f});
        const float scroll = library_.grid_rows.scroll();
        const Rect ring{left + library_.grid_x.value, kGridTop + library_.grid_y.value - scroll, kCover, kCover};
        const int first = library_.grid_rows.first_row() * kColumns;
        const int last = std::min(count - 1, (library_.grid_rows.last_row() + 1) * kColumns - 1);
        for (int i = first; i <= last; ++i)
        {
            const Game &game = library_.games[static_cast<std::size_t>(i)];
            const Rect r{left + static_cast<float>(i % kColumns) * kCellPitchX,
                         kGridTop + static_cast<float>(i / kColumns) * kCellPitchY - scroll, kCover, kCover};
            // How much of the gliding highlight lies on this cover.
            const float near = tween::clamp01(1.0f - (std::fabs(r.x - ring.x) + std::fabs(r.y - ring.y)) / 150.0f);
            const float f = nav_.rail_focus ? 0.0f : near;
            const float scale = 1.0f + (0.04f * f - 0.035f * nav_.press * f) * motion();
            const float here = arrive(i - first, 0.022f);
            list.push_opacity(here);
            list.push_transform(1.0f, 0.0f, 0.0f, 0.0f, (1.0f - here) * 20.0f);
            list.push_transform(scale, r.x + r.w * 0.5f, r.y + r.h, 0.0f, 0.0f);
            focus_ring(c, r, t.radius_card, f);
            if (game.remote)
                remote_cover(c, game.cover, r, t.radius_card, 0.5f + 0.7f * f);
            else
                cover(c, game.cover, r, t.radius_card, 0.5f + 0.7f * f);
            const Download *download = game.remote ? remote_.find(game.key) : nullptr;
            if (download != nullptr &&
                (download->state == DownloadState::downloading || download->state == DownloadState::verifying) &&
                download->total > 0)
            {
                // What is done of its download, over the cover.
                const float done = std::clamp(static_cast<float>(static_cast<double>(download->done) /
                                                                 static_cast<double>(download->total)),
                                              0.0f, 1.0f);
                list.gradient_rect({r.x, r.y + r.h - 96.0f, r.w, 96.0f}, t.radius_card, t.scrim.with_alpha(0.0f),
                                   t.scrim.with_alpha(0.86f));
                text(c, fill(tr("{0}%"), {std::to_string(static_cast<int>(done * 100.0f))}), r.x + r.w - 20.0f,
                     r.y + r.h - 40.0f, t.size_small, t.title, Align::right);
                progress_bar(c, {r.x + 20.0f, r.y + r.h - 28.0f, r.w - 40.0f, 8.0f}, done);
            }
            list.pop_transform();
            // Its name on up to two lines (real names are long), and a line about it under that.
            const float line = look().large_text ? 32.0f : 28.0f;
            const int name_lines = text_block(c, game.name, r.x, baseline(r.y + kCover + 12.0f, line, 22.0f), 22.0f,
                                              line, gfx::mix(t.body, t.title, f), kCover, 2);
            const float under = r.y + kCover + 12.0f + line * static_cast<float>(std::max(1, name_lines));
            if (game.remote)
            {
                Color tone = t.meta;
                const std::string state = remote_state(game, &tone);
                text_shrink(c, state, r.x, baseline(under, 24.0f, 18.0f), 18.0f, tone, kCover);
            }
            else
            {
                text_shrink(c, game.format + "  /  " + game.size, r.x, baseline(under, 24.0f, 18.0f), 18.0f,
                            gfx::mix(t.faint, t.accent_pale, f), kCover);
            }
            list.pop_transform();
            list.pop_opacity();
        }
        list.pop_clip();
        // More rows wait under the window: it fades out over them.
        if (library_.grid_rows.count > library_.grid_rows.visible && !look().high_contrast)
            list.gradient_rect({left - 30.0f, kGridBottom - 140.0f, kGridWidth + 60.0f, 140.0f}, 0.0f,
                               t.base.with_alpha(0.0f), t.base.with_alpha(0.92f));
        scrollbar(c, library_.grid_rows, left + kGridWidth + 22.0f, kGridTop, kGridBottom - kGridTop - 152.0f);
    }

    // ---- the selected game ----
    const Game *game = count > 0 ? &library_.selected() : nullptr;
    const bool remote = game != nullptr && game->remote;
    const float x = kDetail.x + 36.0f;
    const float width = kDetail.w - 72.0f;
    glass(c, kDetail, t.radius_panel, t.panel.with_alpha(0.90f), t.panel_edge.with_alpha(0.42f), 1.2f);
    const float shown = tween::clamp01(library_.detail.value);
    list.push_opacity(shown);
    // Its cover again as a band across the top, running out into the panel.
    const Rect band{kDetail.x + 1.0f, kDetail.y + 1.0f, kDetail.w - 2.0f, 148.0f};
    if (game != nullptr && !game->cover.empty())
    {
        const Cover picture = c.textures.cover(game->cover, kDetail.w);
        if (picture.texture != 0)
        {
            // Drawn taller than the band and cut at its foot, so only its upper corners are round.
            const Rect tall{band.x, band.y, band.w, band.h + 60.0f};
            list.push_clip(band);
            list.rounded_image(picture.texture, tall, {0.0f, 0.27f, 1.0f, tall.h / tall.w}, t.radius_panel - 1.0f,
                               Color{1.0f, 1.0f, 1.0f, remote ? 0.55f : 0.9f});
            list.pop_clip();
        }
        // (With high contrast the panel is solid, and of its own colour: glass() in widgets.cpp.)
        const Color ground = look().high_contrast ? gfx::mix(t.scrim, t.panel, 0.4f) : t.panel.with_alpha(0.97f);
        list.gradient_rect({band.x, band.y + 40.0f, band.w, band.h - 39.0f}, 0.0f, ground.with_alpha(0.0f), ground);
    }
    list.push_transform(1.0f, 0.0f, 0.0f, 0.0f, (1.0f - shown) * 10.0f * motion());
    kicker(c, tr("GAME DETAILS"), x, baseline(kDetail.y + 162.0f, 30.0f, t.size_small), t.accent, width);
    float y = kDetail.y + 198.0f;
    {
        const Heavy heavy(c);
        const int lines = text_block(c, game != nullptr ? game->name : tr("No ROM selected"), x,
                                     baseline(y, 46.0f, t.size_lead), t.size_lead, 46.0f, t.title, width, 2, 0.8f);
        y += 46.0f * static_cast<float>(std::max(1, lines)) + 8.0f;
    }
    if (game != nullptr)
    {
        text_shrink(c, game->format + "  /  " + game->size, x, baseline(y, 30.0f, 22.0f), 22.0f, t.copy, width);
        y += 30.0f;
        text_fit(c, game->file, x, baseline(y, 26.0f, 18.0f), 18.0f, t.faint, width);
        y += 38.0f;
    }
    // What it comes with and the language it will use; where it is, for one still on its sources.
    if (game != nullptr)
    {
        float cx = x;
        const auto add = [&](const std::string &words, Tone tone)
        {
            const float room = x + width - cx;
            if (words.empty() || (cx > x && chip_width(c, words, tone, 2000.0f) > room))
                return;
            cx += chip(c, words, cx, y + 22.0f, tone, room) + 10.0f;
        };
        if (remote)
        {
            Color tone = t.value;
            const std::string state = remote_state(*game, &tone);
            const Download *download = remote_.find(game->key);
            add(download != nullptr ? state : std::string{tr("Not on the console")},
                download != nullptr && download->state == DownloadState::failed ? Tone::warning : Tone::plain);
            std::string sources;
            for (const std::string &name : game->sources)
                sources += (sources.empty() ? "" : ", ") + name;
            add(sources, Tone::plain);
        }
        else
        {
            add(game->addons_short.empty() ? game->addons : game->addons_short, Tone::plain);
            add(game->language, game->language_note.empty() ? Tone::plain : Tone::warning);
        }
        y += 56.0f;
        if (!remote && !game->language_note.empty())
        {
            notice(c, game->language_note, x, baseline(y, 26.0f, 18.0f), 18.0f, t.warning, width, false);
            y += 30.0f;
        }
    }
    // What it is set to: one line each.
    if (game != nullptr && !remote)
    {
        const bool can_configure = game->title_id != 0;
        const bool has_mods = can_configure && game->mods > 0;
        struct Line
        {
            const char *name;
            std::string value;
            Color color;
        };
        const Line lines[] = {
            {tr("Console mode"),
             can_configure ? std::string{library_.docked ? tr("Docked") : tr("Handheld")} : std::string{tr("Unavailable")},
             can_configure ? t.value : t.meta},
            {tr("Mods"),
             !has_mods ? std::string{can_configure ? tr("No mods") : tr("Unavailable")} :
             game->mods_enabled ? fill(tr("{0} of {1} on"), {std::to_string(game->mods_on), std::to_string(game->mods)}) :
                                  std::string{tr("Off")},
             has_mods && game->mods_enabled ? t.accent_pale : t.meta},
            {tr("Game settings"), can_configure ? changes_text(library_.changes) : std::string{tr("Unavailable")},
             library_.changes > 0 ? t.accent_pale : t.meta},
        };
        for (const Line &line : lines)
        {
            const float value = text_shrink(c, line.value, x + width, baseline(y, 46.0f, t.size_small), t.size_small,
                                            line.color, width * 0.6f, Align::right);
            text_shrink(c, line.name, x, baseline(y, 46.0f, t.size_small), t.size_small, t.label,
                        width - value - 20.0f);
            list.rounded_rect({x, y + 45.0f, width, 1.0f}, 0.0f, t.rule.with_alpha(0.45f));
            y += 46.0f;
        }
        // What it runs with, once that is read, where a long name and a note leave it room over
        // the buttons.
        if (!library_.session.empty() && y + 44.0f <= kDetail.y + kDetail.h - 36.0f - 68.0f - 14.0f - 76.0f - 8.0f)
        {
            icon(c, library_.docked ? Icon::docked : Icon::handheld, x + 13.0f, y + 28.0f, 26.0f, t.label);
            text_shrink(c, library_.session, x + 38.0f, baseline(y + 12.0f, 32.0f, 18.0f), 18.0f, t.meta,
                        width - 38.0f);
        }
    }
    list.pop_transform();
    list.pop_opacity();

    // Its actions, as the buttons that do them.
    const Rect first{x, kDetail.y + kDetail.h - 36.0f - 68.0f - 14.0f - 76.0f, width, 76.0f};
    const Rect second{x, kDetail.y + kDetail.h - 36.0f - 68.0f, width, 68.0f};
    const Download *queued = remote ? remote_.find(game->key) : nullptr;
    if (remote)
    {
        primary_button(c, first, queued != nullptr ? tr("Play when downloaded") : tr("Download and play"),
                       translate_hint(Pad::cross), 0.0f, 0.0f);
        secondary_button(c, second, queued != nullptr ? tr("Cancel download") : tr("Download"),
                         translate_hint(Pad::square), 0.0f, 0.0f);
    }
    else
    {
        primary_button(c, first, tr("Play"), translate_hint(Pad::cross), 0.0f, 0.0f,
                       game != nullptr && home_.info.setup_ready);
        secondary_button(c, second, tr("Game settings"), translate_hint(Pad::triangle), 0.0f, 0.0f,
                         game != nullptr && game->title_id != 0);
    }

    if (remote)
    {
        // What a failed download said takes the status's place.
        const std::string failed = queued != nullptr && queued->state == DownloadState::failed ? queued->error :
                                                                                               std::string{};
        static constexpr Hint kRemote[] = {{Pad::cross, TR("Download and play")},
                                           {Pad::square, TR("Download")},
                                           {Pad::circle, TR("Back")},
                                           {Pad::l1, TR("Sections"), Pad::r1}};
        static constexpr Hint kQueued[] = {{Pad::cross, TR("Play when downloaded")},
                                           {Pad::square, TR("Cancel download")},
                                           {Pad::circle, TR("Back")},
                                           {Pad::l1, TR("Sections"), Pad::r1}};
        draw_footer(c, queued != nullptr ? kQueued : kRemote, 4, failed);
        return;
    }
    static constexpr Hint kHints[] = {{Pad::cross, TR("Play")},
                                      {Pad::triangle, TR("Game settings")},
                                      {Pad::square, TR("Mods")},
                                      {Pad::circle, TR("Back")},
                                      {Pad::l1, TR("Sections"), Pad::r1}};
    draw_footer(c, kHints, 5, count > 0 ? list_position(library_.list.selected + 1, count) : std::string{});
}

// ---------------------------------------------------------------- game settings dialog

int Launcher::game_row(int row) const
{
    if (row < row_save)
        return row;
    return services_.save_transfer_available() ? row : row + 1;
}

float Launcher::game_kind_pitch() const
{
    // Eleven rows at the usual pitch would run into the hints.
    return dialog_rows(Modal::game) > 10 ? kKindPitch - 8.0f : kKindPitch;
}

void Launcher::press_game(Key key)
{
    Game &game = library_.selected();
    const int kind = game_row(options_.row);
    switch (key)
    {
    case Key::circle:
        close_modal();
        library_.docked = game_.docked;
        // What the Library says of the game follows what was changed here.
        library_.refresh_selection(services_, nav_);
        if (game_.from_home)
        {
            // Opened from the home screen: back there.
            game_.from_home = false;
            open(Screen::home, false);
            home_.session = session_line(home_.info.last_title_id);
        }
        return;
    case Key::up:
    case Key::down:
        if (game_.rows.move(key == Key::down ? 1 : -1))
        {
            options_.row = game_.rows.selected;
            message_.clear();
            game_.import_armed = false;
            game_.delete_armed = false;
            cue(Cue::focus);
        }
        return;
    case Key::square:
        if (kind != row_save)
            return;
        break;
    case Key::left:
    case Key::right:
    case Key::cross:
        break;
    default:
        return;
    }
    if (kind >= row_video && kind <= row_language)
    {
        // A kind of setting has its own list, in the middle of the page.
        if (key == Key::cross || key == Key::right)
            open_game_options(kind - row_video);
        return;
    }
    if (kind == row_mods)
    {
        // The game's mods have their own list. It is read again: mods may have been copied in
        // since this dialog opened.
        if (key != Key::cross && key != Key::right)
            return;
        read_mods(game);
        game_.mod_rows.visible = layout::kPaneRows;
        game_.mod_rows.pitch = layout::kPanePitch;
        game_.mod_rows.reset(static_cast<int>(game_.mods.size()), 0);
        dialogs_.show(Modal::mods);
        message_.clear();
        cue(Cue::open);
        return;
    }
    if (kind == row_cheats)
    {
        // So do its cheats, the game's Cheats switch first.
        if (key != Key::cross && key != Key::right)
            return;
        read_mods(game);
        game_.cheat_rows.visible = layout::kPaneRows;
        game_.cheat_rows.pitch = layout::kPanePitch;
        game_.cheat_rows.reset(game_.cheats.empty() ? 0 : 1 + static_cast<int>(game_.cheats.size()), 0);
        dialogs_.show(Modal::cheats);
        message_.clear();
        cue(Cue::open);
        return;
    }
    if (kind == row_delete)
    {
        // Deleting a game a download source has: its file and all of its updates and DLC go, its save
        // data and settings stay. Cross asks first, then deletes.
        if (key != Key::cross)
            return;
        if (!game_.delete_armed)
        {
            game_.delete_armed = true;
            say(tr("Press again to delete the game and its updates and DLC from the console. Save data and "
                   "settings are kept."),
                true);
            cue(Cue::notify);
            return;
        }
        game_.delete_armed = false;
        std::string result;
        if (!services_.delete_game(game, &result))
        {
            say(result.empty() ? std::string{tr("Could not delete the game.")} : result, true);
            cue(Cue::error);
            return;
        }
        // On its sources only now: so it shows until the list is read again (it keeps its place).
        game.remote = true;
        game.title_id = 0;
        game.addons.clear();
        game.addons_short.clear();
        game.mods = game.mods_on = 0;
        close_modal();
        read_home();
        library_.refresh_selection(services_, nav_);
        say(result);
        cue(Cue::saved);
        return;
    }
    if (kind == row_save)
    {
        // Save data: Square copies the game's save out, Cross (twice) copies one in.
        std::string result;
        if (key == Key::square)
        {
            game_.import_armed = false;
            const bool exported = services_.save_export(game.title_id, &result);
            say(result, !exported);
            cue(exported ? Cue::saved : Cue::error);
        }
        else if (key != Key::cross)
        {
            cue(Cue::error);
        }
        else if (game_.import_source != SaveSource::none && !game_.import_armed)
        {
            // Importing replaces the save in use, so it asks first.
            game_.import_armed = true;
            say(tr("Press again to replace this game's save. The current one is backed up."), true);
            cue(Cue::notify);
        }
        else
        {
            // With nothing to import the answer says where a save has to be put.
            game_.import_armed = false;
            const bool imported = services_.save_import(game.title_id, &result);
            say(result, !imported && game_.import_source != SaveSource::none);
            cue(imported ? Cue::saved : game_.import_source != SaveSource::none ? Cue::error : Cue::notify);
        }
        return;
    }
    // The console mode.
    const bool saved = services_.set_docked(game.title_id, !game_.docked);
    if (saved)
        game_.docked = !game_.docked;
    report_game_save(saved);
}

// The page a game's settings are: its kinds at the left, the one chosen in the middle, what it
// means at the right. It lies over the Library, beside the rail.
void Launcher::draw_game_page(Canvas &c, float open)
{
    gfx::DrawList &list = c.list;
    const Theme &t = th();
    if (library_.games.empty())
        return;
    const Game &game = library_.selected();
    const float pane = tween::clamp01(game_.pane.value);
    list.push_opacity(open);
    // Its own ground over the Library: the artwork again, further back.
    list.rounded_rect({0.0f, 0.0f, 1920.0f, 1080.0f}, 0.0f, t.base);
    if (!look().high_contrast && textures_.backdrop() != 0)
        list.image(textures_.backdrop(), c.backdrop.picture(textures_), {0.0f, 0.0f, 1.0f, 1.0f}, Color{1.0f, 1.0f, 1.0f, 0.22f});
    list.hgradient_rect({0.0f, 0.0f, 1920.0f, 1080.0f}, 0.0f, t.base.with_alpha(0.55f), t.base.with_alpha(0.25f));
    list.push_transform(1.0f, 0.0f, 0.0f, (1.0f - open) * 48.0f * motion(), 0.0f);

    // ---- which game, and how much it has of its own ----
    const float hdr = t.top_nav ? 96.0f : 36.0f;
    cover(c, game.cover, {layout::kLeft, hdr, 84.0f, 84.0f}, 20.0f, 0.6f);
    kicker(c, tr("Game settings"), layout::kLeft + 108.0f, baseline(hdr + 2.0f, 28.0f, t.size_small), t.accent, 900.0f);
    const float clock = text_width(c, clock_, t.size_heading) + 28.0f;
    const int changes = game_changes(game_.settings);
    const std::string changed = changes_text(changes);
    const Tone tone = changes > 0 ? Tone::accent : Tone::plain;
    const float chip_w = chip_width(c, changed, tone, 420.0f);
    chip(c, changed, layout::kRight - clock - chip_w, hdr + 32.0f, tone, 420.0f);
    {
        const Heavy heavy(c);
        text_fit(c, game.name, layout::kLeft + 108.0f, baseline(hdr + 30.0f, 54.0f, 44.0f), 44.0f, t.title,
                 layout::kRight - clock - chip_w - 32.0f - (layout::kLeft + 108.0f));
    }

    // ---- its kinds of setting ----
    const float shift = t.game_page_offset;
    const Rect kinds{kKinds.x, kKinds.y + shift, kKinds.w, kKinds.h - shift};
    const Rect middle{kMiddle.x, kMiddle.y + shift, kMiddle.w, kMiddle.h - shift};
    const Rect explain{kExplain.x, kExplain.y + shift, kExplain.w, kExplain.h - shift};
    const int rows = game_.rows.count;
    const int chosen = std::clamp(game_.rows.selected, 0, std::max(0, rows - 1));
    const int kind = game_row(chosen);
    // A kind of setting: what the game does differently from Settings, if anything.
    const auto state = [&](int which) -> std::string
    {
        switch (which)
        {
        case row_mode:
            return game_.docked ? tr("Docked") : tr("Handheld");
        case row_mods:
            // With the game's Mods switch off (the Library's), none of them is on.
            return game_.mods.empty() ? std::string{tr("No mods")} :
                   !game.mods_enabled ? std::string{tr("Off")} :
                       fill(tr("{0} of {1} on"),
                            {std::to_string(std::count_if(game_.mods.begin(), game_.mods.end(),
                                                          [](const Mod &mod) { return mod.enabled; })),
                             std::to_string(game_.mods.size())});
        case row_cheats:
            // With the game's Cheats switch off, none of them is on.
            return game_.cheats.empty() ? std::string{tr("No cheats")} :
                   !game_.cheats_enabled ? std::string{tr("Off")} :
                       fill(tr("{0} of {1} on"),
                            {std::to_string(std::count_if(game_.cheats.begin(), game_.cheats.end(),
                                                          [](const GameCheat &cheat) { return cheat.enabled; })),
                             std::to_string(game_.cheats.size())});
        case row_save:
            return game_.import_source == SaveSource::ryujinx ? tr("Ryujinx save found") :
                   game_.import_source == SaveSource::folder ? tr("Save folder found") : tr("Nothing to import");
        case row_delete:
            return game.size;
        default:
            return changes_text(game_overrides(which - row_video));
        }
    };
    const auto there = [&](int which)
    {
        return which == row_mode ? true :
               which == row_mods ? !game_.mods.empty() && game.mods_enabled :
               which == row_cheats ? !game_.cheats.empty() && game_.cheats_enabled :
               which == row_save ? game_.import_source != SaveSource::none :
               which == row_delete ? false : game_overrides(which - row_video) > 0;
    };
    // The highlight: whole while the focus is on the kinds, quieter once it is on the rows.
    const float pitch = game_.rows.pitch;
    const float height = kKindHeight - (kKindPitch - pitch);
    const float inset = (kKindPitch - pitch) * 0.5f;
    const Rect lit{kinds.x, kinds.y + game_.rows.cursor(), kinds.w, height};
    plate_focus(c, row_plate(), lit, 1.0f - 0.62f * pane);
    if (!look().high_contrast)
        list.rounded_rect({lit.x + 14.0f, lit.y + 20.0f, 4.0f, height - 40.0f}, 2.0f, t.accent);
    for (int row = 0; row < rows; ++row)
    {
        const int which = game_row(row);
        const float top = kinds.y + pitch * static_cast<float>(row) - inset;
        const bool on = row == chosen;
        text_shrink(c, tr(kKindNames[which]), kinds.x + 34.0f, baseline(top + 8.0f, 32.0f, t.size_text), t.size_text,
                    which == row_delete ? t.warning : on ? t.title : t.copy, kinds.w - 58.0f);
        text_shrink(c, state(which), kinds.x + 34.0f, baseline(top + 40.0f, 24.0f, 18.0f), 18.0f,
                    there(which) && which != row_mode ? t.accent : t.faint, kinds.w - 58.0f);
    }

    // ---- the kind chosen ----
    const bool active = dialogs_.shown() != Modal::game;
    if (kind == row_mode)
        draw_mode_pane(c, middle);
    else if (kind == row_mods)
        draw_mods_pane(c, middle, active);
    else if (kind == row_cheats)
        draw_cheats_pane(c, middle, active);
    else if (kind == row_save || kind == row_delete)
        draw_save_pane(c, middle, kind == row_delete);
    else
        draw_option_pane(c, middle, kind - row_video, active);
    draw_explain_pane(c, explain, kind);

    // ---- hints ----
    const float cy = layout::kFooter;
    const auto hints = [&](const Hint *list_of, int count)
    { draw_menu_hints(c, list_of, count, layout::kLeft, cy, t.copy, layout::kWidth); };
    if (dialogs_.shown() == Modal::mods)
    {
        if (game_.mods.empty())
        {
            static constexpr Hint kEmpty[] = {{Pad::square, TR("Create the folder")}, {Pad::circle, TR("Back")}};
            hints(kEmpty, 2);
        }
        else
        {
            static constexpr Hint kMods[] = {{Pad::updown, TR("Select")},
                                             {Pad::cross, TR("Turn on or off")},
                                             {Pad::circle, TR("Back")}};
            hints(kMods, 3);
        }
    }
    else if (dialogs_.shown() == Modal::cheats)
    {
        if (game_.cheats.empty())
        {
            static constexpr Hint kEmpty[] = {{Pad::circle, TR("Back")}};
            hints(kEmpty, 1);
        }
        else
        {
            static constexpr Hint kCheats[] = {{Pad::updown, TR("Select")},
                                               {Pad::cross, TR("Turn on or off")},
                                               {Pad::circle, TR("Back")}};
            hints(kCheats, 3);
        }
    }
    else if (dialogs_.shown() == Modal::game_options || dialogs_.shown() == Modal::mapping)
    {
        // What Cross does on the focused row: nothing of its own, open the mapping, or the keyboard.
        const auto action = option_action();
        if (action == OptionAction::mapping)
        {
            static constexpr Hint kOpen[] = {
                {Pad::cross, TR("Open")}, {Pad::leftright, TR("Change")}, {Pad::circle, TR("Back")}};
            hints(kOpen, 3);
        }
        else if (action == OptionAction::seed)
        {
            static constexpr Hint kType[] = {
                {Pad::cross, TR("Edit")}, {Pad::leftright, TR("Change")}, {Pad::circle, TR("Back")}};
            hints(kType, 3);
        }
        else
        {
            static constexpr Hint kChange[] = {
                {Pad::updown, TR("Select")}, {Pad::leftright, TR("Change")}, {Pad::circle, TR("Back")}};
            hints(kChange, 3);
        }
    }
    else if (kind == row_delete)
    {
        static constexpr Hint kDelete[] = {{Pad::cross, TR("Delete")}, {Pad::circle, TR("Back")}};
        hints(kDelete, 2);
    }
    else if (kind == row_save)
    {
        static constexpr Hint kTransfer[] = {{Pad::cross, TR("Import")},
                                             {Pad::square, TR("Export a copy")},
                                             {Pad::circle, TR("Back")}};
        hints(kTransfer, 3);
    }
    else if (kind != row_mode)
    {
        static constexpr Hint kOpen[] = {{Pad::updown, TR("Select")}, {Pad::cross, TR("Open")}, {Pad::circle, TR("Back")}};
        hints(kOpen, 3);
    }
    else
    {
        static constexpr Hint kHints[] = {
            {Pad::updown, TR("Select")}, {Pad::leftright, TR("Change")}, {Pad::circle, TR("Back")}};
        hints(kHints, 3);
    }
    list.pop_transform();
    list.pop_opacity();
}

// The console mode: the two ways a game can run, the one chosen lit.
void Launcher::draw_mode_pane(Canvas &c, const Rect &pane)
{
    gfx::DrawList &list = c.list;
    const Theme &t = th();
    const float width = (pane.w - 20.0f) * 0.5f;
    for (int i = 0; i < 2; ++i)
    {
        const bool chosen = (i == 0) == game_.docked;
        const Rect r{pane.x + (width + 20.0f) * static_cast<float>(i), pane.y, width, 232.0f};
        if (chosen && !look().high_contrast)
            list.bordered_rect(r, t.radius_card, t.accent.with_alpha(0.14f), 1.5f, t.accent.with_alpha(0.75f));
        else if (chosen)
            list.bordered_rect(r, t.radius_card, gfx::mix(t.scrim, t.row_focus, 0.7f), 3.0f, t.title);
        else
            plate_rest(c, tile_plate(), r);
        const Color ink = chosen ? t.accent_pale : t.label;
        icon(c, i == 0 ? Icon::docked : Icon::handheld, r.x + r.w * 0.5f, r.y + 92.0f, 84.0f, ink);
        text_shrink(c, i == 0 ? tr("Docked") : tr("Handheld"), r.x + r.w * 0.5f, baseline(r.y + 160.0f, 40.0f, 28.0f),
                    28.0f, chosen ? t.title : t.copy, r.w - 48.0f, Align::center);
        if (chosen)
        {
            list.circle(r.x + r.w - 36.0f, r.y + 36.0f, 16.0f, t.accent);
            const bool contrast = look().high_contrast;
            look().high_contrast = false;
            icon(c, Icon::check, r.x + r.w - 36.0f, r.y + 36.0f, 22.0f, t.on_accent);
            look().high_contrast = contrast;
        }
    }
}

// The game's mods, each with its switch. Their cheats are in the Cheats list.
void Launcher::draw_mods_pane(Canvas &c, const Rect &pane, bool active)
{
    gfx::DrawList &list = c.list;
    const Theme &t = th();
    const Game &game = library_.selected();
    if (game_.mods.empty())
    {
        text_block(c,
                   fill(tr("No mods for this game yet. Copy each mod's folder to {0}."),
                        {services_.mods_folder(game.title_id)}),
                   pane.x + 8.0f, baseline(pane.y + 8.0f, 40.0f, t.size_text), t.size_text, 40.0f, t.body,
                   pane.w - 16.0f, 6, kShrink);
        return;
    }
    const float pitch = layout::kPanePitch;
    const float height = layout::kPaneRow;
    const float scroll = active ? game_.mod_rows.scroll() : 0.0f;
    const int count = static_cast<int>(game_.mods.size());
    const int first = active ? game_.mod_rows.first_row() : 0;
    const int last = active ? game_.mod_rows.last_row() : std::min(count, layout::kPaneRows) - 1;
    list.push_opacity(active ? 1.0f : 0.72f);
    list.push_clip({pane.x - 24.0f, pane.y - 8.0f, pane.w + 48.0f, pitch * (layout::kPaneRows - 1) + height + 16.0f});
    const auto row_top = [&](int row) { return pane.y + static_cast<float>(row) * pitch - scroll; };
    for (int row = first; row <= last; ++row)
    {
        list.push_opacity(active ? game_.mod_rows.row_alpha(row, height) : 1.0f);
        plate_rest(c, row_plate(), {pane.x, row_top(row), pane.w, height});
        list.pop_opacity();
    }
    if (active)
        plate_focus(c, row_plate(), {pane.x, pane.y + game_.mod_rows.cursor() - scroll, pane.w, height}, 1.0f);
    // With the game's Mods switch off (the Library's) no mod is used: their own switches keep
    // their state, drawn faint.
    const bool live = game.mods_enabled;
    const float right = pane.x + pane.w - 28.0f;
    for (int row = first; row <= last && row < count; ++row)
    {
        const Mod &mod = game_.mods[static_cast<std::size_t>(row)];
        const float top = row_top(row);
        list.push_opacity(active ? game_.mod_rows.row_alpha(row, height) : 1.0f);
        // Its name as the player's folder has it, what it changes under it, its switch.
        text_fit(c, mod.name, pane.x + 28.0f, baseline(top + 10.0f, 36.0f, t.size_text), t.size_text,
                 mod.enabled && live ? t.value : t.meta, pane.w - 28.0f - 120.0f);
        text_shrink(c, mod.kind, pane.x + 28.0f, baseline(top + 46.0f, 26.0f, 18.0f), 18.0f, t.meta,
                    pane.w - 28.0f - 120.0f);
        list.push_opacity(live ? 1.0f : 0.4f);
        toggle(c, right, top + height * 0.5f, mod.enabled ? 1.0f : 0.0f);
        list.pop_opacity();
        list.pop_opacity();
    }
    list.pop_clip();
    if (active)
        scrollbar(c, game_.mod_rows, pane.x + pane.w + 14.0f, pane.y, pitch * (layout::kPaneRows - 1) + height);
    list.pop_opacity();
}

// The game's cheats: the switch for all of them, then each with its switch and the file it came
// from under its name.
void Launcher::draw_cheats_pane(Canvas &c, const Rect &pane, bool active)
{
    gfx::DrawList &list = c.list;
    const Theme &t = th();
    const Game &game = library_.selected();
    if (game_.cheats.empty())
    {
        text_block(c,
                   fill(tr("No cheats for this game yet. Copy its cheat files (<build ID>.txt) to {0}."),
                        {services_.cheats_folder(game.title_id)}),
                   pane.x + 8.0f, baseline(pane.y + 8.0f, 40.0f, t.size_text), t.size_text, 40.0f, t.body,
                   pane.w - 16.0f, 6, kShrink);
        return;
    }
    const float pitch = layout::kPanePitch;
    const float height = layout::kPaneRow;
    const float scroll = active ? game_.cheat_rows.scroll() : 0.0f;
    const int count = 1 + static_cast<int>(game_.cheats.size());
    const int first = active ? game_.cheat_rows.first_row() : 0;
    const int last = active ? game_.cheat_rows.last_row() : std::min(count, layout::kPaneRows) - 1;
    list.push_opacity(active ? 1.0f : 0.72f);
    list.push_clip({pane.x - 24.0f, pane.y - 8.0f, pane.w + 48.0f, pitch * (layout::kPaneRows - 1) + height + 16.0f});
    const auto row_top = [&](int row) { return pane.y + static_cast<float>(row) * pitch - scroll; };
    for (int row = first; row <= last; ++row)
    {
        list.push_opacity(active ? game_.cheat_rows.row_alpha(row, height) : 1.0f);
        plate_rest(c, row_plate(), {pane.x, row_top(row), pane.w, height});
        list.pop_opacity();
    }
    if (active)
        plate_focus(c, row_plate(), {pane.x, pane.y + game_.cheat_rows.cursor() - scroll, pane.w, height}, 1.0f);
    // With the game's Cheats switch off no cheat runs: their own switches keep their state, drawn
    // faint.
    const float right = pane.x + pane.w - 28.0f;
    for (int row = first; row <= last && row < count; ++row)
    {
        const float top = row_top(row);
        list.push_opacity(active ? game_.cheat_rows.row_alpha(row, height) : 1.0f);
        if (row == 0)
        {
            const Heavy heavy(c);
            text_fit(c, tr("All cheats"), pane.x + 28.0f, baseline(top, height, t.size_text), t.size_text,
                     game_.cheats_enabled ? t.title : t.meta, pane.w - 28.0f - 120.0f);
            toggle(c, right, top + height * 0.5f, game_.cheats_enabled ? 1.0f : 0.0f);
            list.pop_opacity();
            continue;
        }
        const GameCheat &cheat = game_.cheats[static_cast<std::size_t>(row - 1)];
        text_fit(c, cheat.name, pane.x + 28.0f, baseline(top + 10.0f, 36.0f, t.size_text), t.size_text,
                 cheat.enabled && game_.cheats_enabled ? t.value : t.meta, pane.w - 28.0f - 120.0f);
        // The game's cheats folder is a mod of Eden's making: it is named in the player's language.
        const std::string from = cheat.mod == "Cheats folder" ? std::string{tr(kCheatsFolder)} : cheat.mod;
        text_shrink(c, from, pane.x + 28.0f, baseline(top + 46.0f, 26.0f, 18.0f), 18.0f, t.meta,
                    pane.w - 28.0f - 120.0f);
        list.push_opacity(game_.cheats_enabled ? 1.0f : 0.4f);
        toggle(c, right, top + height * 0.5f, cheat.enabled ? 1.0f : 0.0f);
        list.pop_opacity();
        list.pop_opacity();
    }
    list.pop_clip();
    if (active)
        scrollbar(c, game_.cheat_rows, pane.x + pane.w + 14.0f, pane.y, pitch * (layout::kPaneRows - 1) + height);
    list.pop_opacity();
}

// Save data in or out, or the game off the console: what there is, and what the buttons do.
void Launcher::draw_save_pane(Canvas &c, const Rect &pane, bool removing)
{
    const Theme &t = th();
    const Game &game = library_.selected();
    const Rect r{pane.x, pane.y, pane.w, 232.0f};
    plate_rest(c, tile_plate(), r);
    icon(c, removing ? Icon::downloads : Icon::sync, r.x + 72.0f, r.y + r.h * 0.5f, 72.0f,
         removing ? t.warning : t.accent_pale);
    const float x = r.x + 144.0f;
    const float width = r.w - 144.0f - 32.0f;
    if (removing)
    {
        text_shrink(c, tr("Delete from console"), x, baseline(r.y + 70.0f, 40.0f, 28.0f), 28.0f, t.warning, width);
        text_shrink(c, game.format + "  /  " + game.size, x, baseline(r.y + 118.0f, 32.0f, 22.0f), 22.0f, t.copy,
                    width);
        return;
    }
    text_shrink(c,
                game_.import_source == SaveSource::ryujinx ? tr("Ryujinx save found") :
                game_.import_source == SaveSource::folder ? tr("Save folder found") : tr("Nothing to import"),
                x, baseline(r.y + 70.0f, 40.0f, 28.0f), 28.0f, game_.import_source != SaveSource::none ? t.title : t.copy,
                width);
    text_shrink(c, game.name, x, baseline(r.y + 118.0f, 32.0f, 22.0f), 22.0f, t.meta, width);
}

// What the kind chosen is about, what the game has of its own in it, and what the menu last said.
void Launcher::draw_explain_pane(Canvas &c, const Rect &pane, int kind)
{
    const Theme &t = th();
    glass(c, {pane.x, pane.y, pane.w, 712.0f}, t.radius_card + 4.0f, t.panel.with_alpha(0.90f),
          t.panel_edge.with_alpha(0.40f), 0.8f);
    const float x = pane.x + 32.0f;
    const float width = pane.w - 64.0f;
    float y = pane.y + 30.0f;
    kicker(c, tr(kKindNames[kind]), x, baseline(y, 30.0f, t.size_small), kind == row_delete ? t.warning : t.accent,
           width);
    y += 48.0f;
    const bool rows_have_focus = dialogs_.shown() == Modal::game_options;
    const char *about = "";
    switch (kind)
    {
    case row_mode:
        about = tr("Change mode. Saved per game.");
        break;
    case row_video:
        about = tr("How games are drawn and scaled to your TV.");
        break;
    case row_performance:
        about = tr("Faster games, at some cost in accuracy.");
        break;
    case row_audio:
        about = tr("Game audio; PS5 system-menu music is unchanged.");
        break;
    case row_controls:
        about = tr("Controller shortcuts and supported features.");
        break;
    case row_language:
        about = tr("The language games use when they offer it.");
        break;
    default:
        break;
    }
    // What the focused switch does says more than what its kind is about.
    const std::string detail = rows_have_focus ? option_about(kind - row_video, game_.options.selected) : std::string{};
    const std::string words = !detail.empty() ? detail : std::string{about};
    if (!words.empty())
    {
        const int lines = text_block(c, words, x, baseline(y, 32.0f, 22.0f), 22.0f, 32.0f, t.body, width, 7, kShrink);
        y += 32.0f * static_cast<float>(lines) + 20.0f;
    }
    if (kind >= row_video && kind <= row_language)
    {
        const int own = game_overrides(kind - row_video);
        chip(c, changes_text(own), x, y + 22.0f, own > 0 ? Tone::accent : Tone::plain, width);
    }
    // What the menu last said, at the foot.
    if (!message_.empty())
    {
        const float top = pane.y + 712.0f - 32.0f - 28.0f * 5.0f;
        c.list.rounded_rect({x, top - 18.0f, width, 1.0f}, 0.0f, t.rule.with_alpha(0.6f));
        notice_block(c, message_, x, baseline(top, 28.0f, t.size_small), t.size_small, 28.0f,
                     message_warning_ ? t.warning : t.accent_pale, width, 5, message_warning_);
    }
}

// ---------------------------------------------------------------- a game's mods

void Launcher::press_mods(Key key)
{
    Game &game = library_.selected();
    switch (key)
    {
    case Key::circle:
        // Back to the game's settings, on its Mods row.
        dialogs_.show(Modal::game);
        message_.clear();
        cue(Cue::back);
        return;
    case Key::up:
    case Key::down:
        if (game_.mod_rows.move(key == Key::down ? 1 : -1))
        {
            message_.clear();
            cue(Cue::focus);
        }
        return;
    case Key::square:
    {
        // With no mods yet: the folder they go in, named after the game's ID, is made on request.
        if (!game_.mods.empty())
            return;
        const bool made = services_.make_mods_folder(game.title_id);
        say(made ? fill(tr("Created {0}. Copy each mod's folder into it."),
                        {services_.mods_folder(game.title_id)}) :
                   tr("Could not create the folder. Check that the game files folder can be written."),
            !made);
        cue(made ? Cue::saved : Cue::error);
        return;
    }
    case Key::cross:
    case Key::left:
    case Key::right:
    {
        if (game_.mods.empty())
            return;
        Mod &mod = game_.mods[static_cast<std::size_t>(game_.mod_rows.selected)];
        // With the game's Mods switch off (the Library's), choosing a mod turns the switch on and
        // that mod with it: nobody switches a mod in a list that is switched off.
        const bool revive = !game.mods_enabled;
        const bool enabled = revive || !mod.enabled;
        const bool saved = (!revive || services_.set_mods_enabled(game.title_id, true)) &&
                           services_.set_mod_enabled(game.title_id, mod.name, enabled);
        if (saved)
            mod.enabled = enabled;
        count_mods(game, game_.mods);
        report_game_save(saved);
        return;
    }
    default:
        return;
    }
}

// ---------------------------------------------------------------- a game's cheats

void Launcher::press_cheats(Key key)
{
    const Game &game = library_.selected();
    switch (key)
    {
    case Key::circle:
        // Back to the game's settings, on its Cheats row.
        dialogs_.show(Modal::game);
        message_.clear();
        cue(Cue::back);
        return;
    case Key::up:
    case Key::down:
        if (game_.cheat_rows.move(key == Key::down ? 1 : -1))
        {
            message_.clear();
            cue(Cue::focus);
        }
        return;
    case Key::cross:
    case Key::left:
    case Key::right:
    {
        if (game_.cheats.empty())
            return;
        bool saved = false;
        if (game_.cheat_rows.selected == 0)
        {
            // The game's Cheats switch: all of its cheats on or off at once.
            saved = services_.set_cheats_enabled(game.title_id, !game_.cheats_enabled);
        }
        else
        {
            // One cheat. With the game's Cheats switch off, choosing one turns the switch on and
            // that cheat with it, as in the Mods list. One of a group (two frame rates) takes the
            // other's place, so the list is read again.
            const GameCheat &cheat = game_.cheats[static_cast<std::size_t>(game_.cheat_rows.selected - 1)];
            const bool revive = !game_.cheats_enabled;
            saved = (!revive || services_.set_cheats_enabled(game.title_id, true)) &&
                    services_.set_cheat_enabled(game.title_id, cheat.mod, cheat.name, revive || !cheat.enabled);
        }
        game_.read_cheats(services_, game.title_id);
        const int rows = game_.cheats.empty() ? 0 : 1 + static_cast<int>(game_.cheats.size());
        if (game_.cheat_rows.count != rows)
            game_.cheat_rows.reset(rows, 0);
        report_game_save(saved);
        return;
    }
    default:
        return;
    }
}

} // namespace pe::ui
