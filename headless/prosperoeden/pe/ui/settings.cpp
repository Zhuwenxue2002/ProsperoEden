// ProsperoEden - Launcher settings: the category list and its dialogs.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pe/ui/launcher.hpp"
#include "pe/ui/setting_choices.hpp"
#include "pe/ui/menu_languages.hpp"
#include "../../../file_names.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace pe::ui
{

using audio::Cue;

namespace
{

constexpr Rect kDialog{550.0f, 180.0f, 820.0f, 720.0f};
// The categories: a tile each, four to a row; under them, what the focused one is about.
enum Category
{
    kProfiles,
    kVideo,
    kPerformance,
    kAudio,
    kControls,
    kAccessibility,
    kDiagnostics,
    kFiles,
    kDownloads,
    kSaveSync,
    kLanguage,
    kAppearance,
    kColour,
    kCategoryCount,
};
constexpr const char *kCategories[kCategoryCount] = {
    TR("Profiles"), TR("Video"), TR("Performance"), TR("Audio"), TR("Controls"), TR("Accessibility"),
    TR("Diagnostics"), TR("Game files"), TR("Downloads"), TR("Save sync"), TR("Language"), TR("Appearance"),
    TR("Colour")};
constexpr Icon kIcons[kCategoryCount] = {
    Icon::profile, Icon::video, Icon::performance, Icon::audio, Icon::controls, Icon::accessibility,
    Icon::diagnostics, Icon::files, Icon::downloads, Icon::sync, Icon::language, Icon::theme,
    Icon::theme};
constexpr int kTileColumns = 4;
constexpr int kTileRows = 4;
constexpr float kTileGap = 20.0f;
constexpr float kTileWidth = (layout::kWidth - kTileGap * (kTileColumns - 1)) / kTileColumns;
constexpr float kTileHeight = 182.0f;
constexpr float kTilesTop = 140.0f;
constexpr Rect kStrip{layout::kLeft, kTilesTop + (kTileHeight + kTileGap) * kTileRows, layout::kWidth, 68.0f};
Rect tile_rect(int index)
{
    return {layout::kLeft + (kTileWidth + kTileGap) * static_cast<float>(index % kTileColumns),
            kTilesTop + (kTileHeight + kTileGap) * static_cast<float>(index / kTileColumns), kTileWidth, kTileHeight};
}

// The name of a menu language to show: the language's own, or English when the console's fonts
// cannot draw that one (pe/ui/menu_languages.hpp).
std::string MenuLanguageLabel(const Fonts &fonts, int index)
{
    // The language's own name, except for "Follow the console", which the catalog translates.
    const std::string own = index == kMenuFollowConsole ? std::string{tr(menu_language_name(index))} :
                                                          std::string{menu_language_name(index)};
    if (fonts.font != nullptr && !fonts.font->can_draw(own))
        return menu_language_english(index);
    return own;
}

// The Video dialog's rows, and the window that shows five of them (placed as a game's settings
// are).
enum VideoRow : int
{
    video_renderer,
    video_output,
    video_resolution,
    video_filter,
    video_astc,
    video_refresh,
    video_overlay,         // the FPS overlay's own switch
    video_overlay_options, // opens the overlay's options (Modal::hud)
    video_post_processing, // one of Eden's ReShade FX presets, or off (Vulkan only)
    // Frame generation: not shown in a build without it (Services::frame_gen_state).
    video_frame_gen,
    video_frame_gen_method,
    video_frame_gen_target,
    video_frame_gen_multiplier,
    kVideoRows,
};
// The overlay's options (Modal::hud): what its line says, and how the chip is drawn. Opened from
// Settings > Video > Overlay options; the colour and size switches live here, and the field
// switches are the pieces of the line the user may turn off (hud.h's kHudField*).
enum HudRow : int
{
    hud_colors_row,  // Enable colors
    hud_size_row,    // Size
    hud_corner_row,  // Corner
    hud_backend_row, // from here, one switch per piece of the line
    hud_fps_row,
    hud_ms_row,
    hud_speed_row,
    hud_cpu_row,
    hud_gpu_row,
    hud_mem_row,
    hud_ping_row,
    hud_cores_row, // the CPU piece as each of the four cores (its bit clear), or only the busiest
    hud_resolution_row, // the game's own picture, as it renders it (bit 9; last, so no earlier bit moves)
    kHudRows,
};
constexpr int kFrameGenMethods = static_cast<int>(std::size(kFrameGenMethodNames));
constexpr int kFrameGenMultipliers = static_cast<int>(std::size(kFrameGenMultiplierNames));
constexpr int kHudSizes = static_cast<int>(std::size(kHudSizeNames));
constexpr int kHudCorners = static_cast<int>(std::size(kHudCornerNames));
constexpr int kHudRowsShown = 5;
constexpr float kVideoRowsTop = 334.0f;
constexpr float kVideoRowPitch = 96.0f;
constexpr float kVideoRowHeight = 94.0f;
constexpr int kVideoRowsShown = 5;
// The overlay's options (Modal::hud) show five of their rows and scroll, as Video's do.
constexpr Rect kHudWindow{592.0f, kVideoRowsTop, 736.0f,
                          kVideoRowPitch * (kHudRowsShown - 1) + kVideoRowHeight};
// The Performance dialog's switches, and the window that shows four of them over what the
// highlighted one does.
enum PerformanceRow : int
{
    speed_block_list,
    speed_async_shaders,
    speed_fast_gpu,
    speed_unsafe_cpu,
    speed_unsafe_dma,
    speed_reactive_flushing,
    speed_skip_invalidation,
    speed_compact_memory,
    speed_static_compile,
    speed_limit_row,     // how fast a game may run: the row a game's own settings have after the switches
    speed_slow_row,      // what Slow mode runs at
    speed_turbo_row,     // what Turbo mode runs at
    speed_memory_layout, // the memory a game's console is told it has; last
    kPerformanceRows,
};
constexpr int kPerformanceSwitches = speed_limit_row;
static_assert(kPerformanceSwitches == std::size(kPerformanceFields));
constexpr int kPerformanceRowsShown = 4;
// The Controls dialog's rows, under its shortcuts: three of the five show and the list scrolls.
constexpr float kControlsRowsTop = 510.0f;
constexpr int kControlsRowsShown = 3;
// The Colour dialog's rows (Default and the theme's presets): shorter than the other dialogs'
// rows, six of the nine show and the list scrolls.
constexpr float kAccentRowPitch = 80.0f;
constexpr float kAccentRowHeight = 72.0f;
constexpr int kAccentRowsShown = 6;
// Settings > Performance > Memory: what the guest's kernel is told the console has
// (settings_store.h's kMemoryLayoutKeys). A size and its unit, so nothing here to translate.
constexpr const char *kMemoryLayouts[] = {"4 GiB", "6 GiB", "8 GiB"};

// Left and Right wrap around the list, starting at the nearest valid choice.
int cycle_choice(int index, int step, const auto &values)
{
    const int count = static_cast<int>(std::size(values));
    return (std::clamp(index, 0, count - 1) + step + count) % count;
}

// A path that fits a label: the end is what tells folders apart.
std::string short_path(const std::string &path, std::size_t limit)
{
    return path.size() <= limit ? path : "..." + path.substr(path.size() - (limit - 3));
}

// The Wallpaper dialog's rows: "None" and the folder's images, which scroll with the folder's
// name under them (docs/WALLPAPERS.md).
constexpr int kWallpaperRowsShown = 4;

// Only offer names the settings can store and formats the image loader supports.
bool WallpaperImage(const std::string &name)
{
    if (!Eden::ValidWallpaperName(name) || name.find_last_of('.') == 0)
        return false;
    const auto extension = Eden::FileNames::Extension(name);
    return extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".bmp" ||
           extension == ".gif" || extension == ".tga" || extension == ".dds";
}

// The row what is in use sits on: "None" (0) or the folder's image (1+).
int WallpaperRow(const std::string &chosen, const std::vector<std::string> &files)
{
    if (chosen.empty())
        return 0;
    for (std::size_t index = 0; index < files.size(); ++index)
        if (files[index] == chosen)
            return 1 + static_cast<int>(index);
    return 0;
}

} // namespace

void Launcher::press_settings(Key key)
{
    int &at = settings_.categories.selected;
    const int before = at;
    switch (key)
    {
    case Key::options:
        launcher_picker_ = true;
        return;
    case Key::circle:
        go_section(0);
        return;
    case Key::up:
        if (th().list_settings)
            settings_.categories.move(-1);
        else if (at >= kTileColumns)
            at -= kTileColumns;
        break;
    case Key::down:
        if (th().list_settings)
            settings_.categories.move(1);
        else if (at < kTileColumns * (kTileRows - 1))
            at += kTileColumns;
        break;
    case Key::left:
        if (th().list_settings || at % kTileColumns == 0)
            return focus_rail();
        at -= 1;
        break;
    case Key::right:
        if (!th().list_settings && at % kTileColumns != kTileColumns - 1)
            at += 1;
        break;
    case Key::cross:
        nav_.press = 1.0f;
        switch (at)
        {
        case kFiles:
            open(Screen::files, true);
            browser_.open(services_);
            message_.clear();
            break;
        case kLanguage:
            open(Screen::language, true);
            enter_language();
            break;
        case kProfiles:
            open_profiles();
            break;
        case kDownloads:
            open_sources();
            break;
        case kSaveSync:
            open_sync_setup();
            break;
        case kVideo:
            open_modal(Modal::video);
            break;
        case kPerformance:
            open_modal(Modal::performance);
            break;
        case kAudio:
            open_modal(Modal::audio);
            break;
        case kControls:
            open_modal(Modal::controls);
            break;
        case kAccessibility:
            open_modal(Modal::accessibility);
            break;
        case kAppearance:
            open_modal(Modal::appearance);
            break;
        case kColour:
            open_modal(Modal::accent, accent_index() + 1);
            break;
        default:
            open_modal(Modal::diagnostics);
            break;
        }
        return;
    default:
        return;
    }
    if (at != before)
    {
        settings_.section.value = 0.0f;
        settings_.section.velocity = 0.0f;
        message_.clear();
        cue(Cue::focus);
    }
}

void Launcher::draw_settings(Canvas &c)
{
    gfx::DrawList &list = c.list;
    const Theme &t = th();
    draw_frame(c, tr("Settings"), tr("Fine-tune your experience"));

    // What each category is set to, in a few words.
    const auto states = OptionList::switch_states(Modal::performance, prefs_);
    const auto switches = std::count(states.begin(), states.end(), true);
    const std::string summaries[kCategoryCount] = {
        users_.playing,
        pick(services_.resolution_keys(), prefs_.resolution) + "  /  " + pick(services_.filter_labels(), prefs_.filter) +
            "  /  " + output_name(prefs_.output) + "  /  " + hertz(prefs_.refresh),
        fill(tr("{0} of {1} on"), {std::to_string(switches), std::to_string(kPerformanceSwitches)}),
        prefs_.mute ? tr("Muted") : percent(prefs_.volume),
        prefs_.vibration ? tr("Vibration on") : tr("Vibration off"),
        prefs_.large_text || prefs_.high_contrast || prefs_.reduce_motion ? tr("On") : tr("Off"),
        prefs_.detailed_logging ? tr("Detailed logs on") : home_.info.setup_ready ? tr("Ready") : tr("Needs attention"),
        short_path(services_.files_folder(), 28),
        !remote_.sources.configured ? std::string{tr("Not set up")} :
        remote_.sources.list.size() == 1 ? remote_.sources.list.front().name :
                                    fill(tr("{0} sources"), {std::to_string(remote_.sources.list.size())}),
        [&] {
            int linked = 0;
            for (const SaveSyncProfile &profile : pair_.setup.profiles)
                linked += profile.linked ? 1 : 0;
            return linked == 0 ? std::string{tr("Off")} : fill(tr("{0} of {1} profiles"), {std::to_string(linked),
                                                                                           std::to_string(pair_.setup.profiles.size())});
        }(),
        pick(services_.language_labels(), prefs_.language),
        t.name,
        accent_index() < 0 ? std::string{tr("Default")} :
            std::string{accent_presets()[static_cast<std::size_t>(accent_index())].name},
    };
    if (t.list_settings)
    {
        constexpr float kListRowHeight = 78.0f;
        const float kListLeft = t.top_nav ? 960.0f : layout::kLeft;
        const float kListWidth = t.top_nav ? 864.0f : layout::kWidth;
        const float kListTop = t.top_nav ? 110.0f : 152.0f;
        const float kListWindowHeight = t.top_nav ? 870.0f : 840.0f;
        if (t.top_nav)
            kicker(c, tr("SETTINGS"), kListLeft, baseline(80.0f, 30.0f, t.size_small), t.accent_pale, kListWidth);
        const auto list_row_rect = [&](int row) -> Rect
        {
            return {kListLeft, kListTop + static_cast<float>(row) * settings_.categories.pitch - settings_.categories.scroll(),
                    kListWidth, kListRowHeight};
        };
        list.push_clip({kListLeft - 24.0f, kListTop - 6.0f, kListWidth + 48.0f, kListWindowHeight + 12.0f});
        for (int row = settings_.categories.first_row(); row <= settings_.categories.last_row(); ++row)
        {
            list.push_opacity(settings_.categories.row_alpha(row, kListRowHeight));
            plate_rest(c, row_plate(), list_row_rect(row));
            list.pop_opacity();
        }
        plate_focus(c, row_plate(),
                    {kListLeft, kListTop + settings_.categories.cursor() - settings_.categories.scroll(), kListWidth, kListRowHeight},
                    1.0f);
        for (int row = settings_.categories.first_row(); row <= settings_.categories.last_row(); ++row)
        {
            const Rect r = list_row_rect(row);
            list.push_opacity(settings_.categories.row_alpha(row, kListRowHeight));
            icon(c, kIcons[row], r.x + 48.0f, r.y + r.h * 0.5f, 36.0f,
                 gfx::mix(t.accent, t.accent_pale,
                           tween::clamp01(settings_.highlights[static_cast<std::size_t>(row)].value)));
            {
                const Heavy heavy(c);
                text_shrink(c, tr(kCategories[row]), r.x + 88.0f,
                            baseline(r.y, r.h, t.size_text), t.size_text, t.title, 420.0f);
            }
            text_shrink(c, summaries[row], r.x + r.w - 28.0f,
                        baseline(r.y, r.h, t.size_small), t.size_small,
                        gfx::mix(t.meta, t.body,
                                  tween::clamp01(settings_.highlights[static_cast<std::size_t>(row)].value)),
                        r.w - 560.0f, Align::right);
            list.pop_opacity();
        }
        list.pop_clip();
        if (settings_.categories.count > settings_.categories.visible)
            scrollbar(c, settings_.categories, kListLeft + kListWidth + 16.0f, kListTop, kListWindowHeight);
    }
    else
    {
        for (int i = 0; i < kCategoryCount; ++i)
        {
            const Rect r = tile_rect(i);
            const float f = tween::clamp01(settings_.highlights[static_cast<std::size_t>(i)].value);
            const float scale = 1.0f + (0.03f * f - 0.035f * nav_.press * f) * motion();
            const float here = arrive(i);
            list.push_opacity(here);
            list.push_transform(scale, r.x + r.w * 0.5f, r.y + r.h * 0.5f, 0.0f,
                                -3.0f * f * motion() + (1.0f - here) * 18.0f);
            plate(c, tile_plate(), r, f);
            icon(c, kIcons[i], r.x + 50.0f, r.y + 52.0f, 44.0f, gfx::mix(t.accent, t.accent_pale, f));
            {
                const Heavy heavy(c);
                const char *name = tr(kCategories[i]);
                const float width = r.w - 56.0f;
                const float line = baseline(r.y + r.h - 98.0f, 38.0f, 30.0f);
                if (text_width(c, name, 30.0f) > width && std::string_view{name}.find(' ') != std::string_view::npos &&
                    fonts_.font->wrap(name, text_size(30.0f), width).size() == 2)
                    text_block(c, name, r.x + 28.0f, line - 36.0f, 30.0f, 36.0f, t.title, width, 2, kShrink);
                else
                    text_shrink(c, name, r.x + 28.0f, line, 30.0f, t.title, width);
            }
            text_shrink(c, summaries[i], r.x + 28.0f, baseline(r.y + r.h - 56.0f, 28.0f, t.size_small), t.size_small,
                        gfx::mix(t.meta, t.body, f), r.w - 56.0f);
            list.pop_transform();
            list.pop_opacity();
        }
        if (!t.top_nav)
        {
        glass(c, kStrip, t.radius_row + 2.0f, t.panel.with_alpha(0.80f), t.panel_edge.with_alpha(0.34f), 0.5f);
        const char *about = "";
        switch (settings_.categories.selected)
        {
        case kProfiles:
            about = tr("Who is playing. Each profile keeps its own save data and settings.");
            break;
        case kVideo:
            about = tr("Graphics backend and how games are scaled to your TV.");
            break;
        case kPerformance:
            about = tr("Faster games, at some cost in accuracy.");
            break;
        case kAudio:
            about = tr("Game volume, and the sounds of this menu.");
            break;
        case kControls:
            about = tr("Vibration, button mapping and the shortcuts during a game.");
            break;
        case kAccessibility:
            about = tr("Make the menu easier to see and follow.");
            break;
        case kDiagnostics:
            about = tr("Setup status and detailed logs.");
            break;
        case kFiles:
            about = tr("The folder that holds your keys, firmware and games.");
            break;
        case kDownloads:
            about = tr("Games on your network, downloaded when you play them.");
            break;
        case kSaveSync:
            about = tr("Each profile's save data on a server of its own, synced before and after a game.");
            break;
        case kLanguage:
            about = tr("The language games use when they offer it.");
            break;
        case kAppearance:
            about = tr("Choose a theme or change the launcher layout.");
            break;
        default:
            break;
        }
        const float version = text(c, version_, kStrip.x + kStrip.w - 28.0f, baseline(kStrip.y, kStrip.h, t.size_small),
                                   t.size_small, t.faint, Align::right);
        const float shown = tween::clamp01(settings_.section.value);
        list.push_opacity(shown);
        list.push_transform(1.0f, 0.0f, 0.0f, 0.0f, (1.0f - shown) * 8.0f * motion());
        list.circle(kStrip.x + 34.0f, kStrip.y + kStrip.h * 0.5f, 5.0f, t.accent);
        text_shrink(c, about, kStrip.x + 56.0f, baseline(kStrip.y, kStrip.h, 22.0f), 22.0f, t.copy,
                    kStrip.w - 28.0f - version - 40.0f - 56.0f);
        list.pop_transform();
        list.pop_opacity();
        }
    }

    if (t.top_nav)
    {
        static constexpr Hint kHints[] = {
            {Pad::cross, TR("Select")}, {Pad::options, TR("Launcher")}, {Pad::circle, TR("Home")}, {Pad::l1, TR("Sections"), Pad::r1}};
        draw_footer(c, kHints, 4);
        return;
    }
    static constexpr Hint kHints[] = {
        {Pad::cross, TR("Select")}, {Pad::options, TR("Launcher")}, {Pad::circle, TR("Back")}, {Pad::l1, TR("Sections"), Pad::r1}};
    draw_footer(c, kHints, 4, home_.info.system_status);
}

std::string performance_name(int row)
{
    static constexpr const char *kNames[kPerformanceRows] = {
        TR("Compile ahead"), TR("Asynchronous shaders"), TR("Faster GPU emulation"),
        TR("Faster CPU emulation"), TR("Faster DMA"), TR("Reactive flushing"),
        TR("Skip CPU invalidation"), TR("Compact memory"), TR("Static recompilation"),
        TR("Speed limit"), TR("Slow speed"),
        TR("Turbo speed"), TR("Memory")};
    // Asynchronous shaders act with Vulkan only.
    return std::string{tr(kNames[row])} + (row == speed_async_shaders ? " (Vulkan)" : "");
}

const char *Launcher::performance_about(int row)
{
    static constexpr const char *kAbout[kPerformanceSwitches] = {
        TR("Compiles the code a game used before as it starts, so new areas stutter less."),
        TR("Draws an effect once its shader is ready instead of pausing. Things can be missing "
           "for a moment."),
        TR("Lowest GPU accuracy: faster in demanding games, and graphics can be wrong."),
        TR("Less exact floating-point math: faster, and a few games misbehave."),
        TR("Less exact memory transfers to the GPU: faster, and a few games show wrong graphics."),
        TR("Keeps what a game reads back from the GPU exact. Off is faster, and some effects "
           "break."),
        TR("Skips some checks when a game changes memory the GPU uses: faster, and textures "
           "can be stale."),
        TR("Gives back memory a game left empty, 16 KiB at a time. More free memory; a game that "
           "writes there again can stutter for a moment."),
        TR("Compiles reachable startup code before a 64-bit game runs, even on first launch. May increase loading time.")};
    // The speed limit is the row after the switches here and in a game's own settings
    // (game_options.cpp), so the same line describes it in both.
    if (row == speed_limit_row)
        return TR("Above 100%, a game locked to 30 FPS can reach 60, and a game that counts its "
                  "frames plays faster too.");
    // The memory row has no line of its own: every language would need one, and its value says
    // what it is (a size of memory) while the message after it changes says when it arrives.
    if (row >= kPerformanceSwitches)
        return "";
    return kAbout[row];
}

// ---------------------------------------------------------------- dialogs

int Launcher::dialog_rows(Modal modal) const
{
    switch (modal)
    {
    case Modal::video:
        return (services_.frame_gen_state() == 0 && services_.mihawkgen_state() == 0)
            ? static_cast<int>(video_frame_gen) : static_cast<int>(kVideoRows);
    case Modal::hud:
        return kHudRows;
    case Modal::performance:
        return kPerformanceRows;
    case Modal::audio:
    case Modal::accessibility:
        return 3;
    case Modal::appearance:
        return 4; // theme, launcher, wallpaper and the menu language
    case Modal::menu_language:
        return kMenuLanguageCount;
    case Modal::wallpaper:
        return 1 + static_cast<int>(settings_.wallpapers.size()); // "None" and the images
    case Modal::theme:
        return static_cast<int>(themes().size());
    case Modal::accent:
        return static_cast<int>(accent_presets().size()) + 1;
    case Modal::game:
        // Console mode, video, performance, audio, controls, system, language, mods, cheats; save
        // data in builds that move saves.
        // A game a download source has can be deleted from the console (and downloaded again).
        return (services_.save_transfer_available() ? 10 : 9) +
               (library_.list.selected < static_cast<int>(library_.games.size()) &&
                        !library_.selected().sources.empty() &&
                        !library_.selected().remote ? 1 : 0);
    case Modal::controls:     // vibration, its strength, the button mapping, the menu's own buttons
        return kControlRows;
    case Modal::diagnostics:  // detailed logging, logs written at once, update notices
        return 3;
    default:
        return 1;
    }
}

// Keep the cursor, scrolling window and input handling on the same row geometry.
void SettingsPage::reset_categories(int selected)
{
    static_assert(std::tuple_size_v<decltype(highlights)> == kCategoryCount);
    categories.wrap = false;
    categories.visible = th().list_settings ? 10 : kCategoryCount;
    categories.pitch = th().list_settings ? 84.0f : 88.0f;
    categories.reset(kCategoryCount, selected);
}

void SettingsPage::update(float dt, bool rail_focus, float responsiveness)
{
    for (std::size_t i = 0; i < highlights.size(); ++i)
    {
        highlights[i].target = static_cast<int>(i) == categories.selected && !rail_focus ? 1.0f : 0.0f;
        highlights[i].update(dt, responsiveness);
    }
    categories.update(dt);
    language.update(dt);
    hud.update(dt);
    section.target = 1.0f;
    section.update(dt, 14.0f);
}

void OptionList::reset(Modal modal, int selected, int count, const Preferences &prefs)
{
    row = selected;
    const auto layout = layout_for(modal);
    if (layout.visible > 0)
    {
        rows.visible = layout.visible;
        rows.pitch = layout.pitch;
        rows.reset(count, selected);
    }
    cursor.snap(row_top(modal, selected));
    // Switches show their state at once and animate when changed.
    const auto states = switch_states(modal, prefs);
    for (std::size_t i = 0; i < states.size(); ++i)
        switches[i].snap(states[i] ? 1.0f : 0.0f);
}

void OptionList::update(float dt, const DialogState &dialogs, const Preferences &prefs, float responsiveness)
{
    rows.update(dt);
    if (dialogs.active() != Modal::none)
        cursor.target = row_top(dialogs.active(), row);
    cursor.update(dt, responsiveness);
    const auto states = switch_states(dialogs.shown(), prefs);
    for (std::size_t i = 0; i < states.size(); ++i)
    {
        switches[i].target = states[i] ? 1.0f : 0.0f;
        switches[i].update(dt, 22.0f);
    }
}

std::array<bool, OptionList::switch_count> OptionList::switch_states(Modal modal, const Preferences &prefs)
{
    switch (modal)
    {
    case Modal::video:
        return {prefs.hud, false, false};
    case Modal::performance:
    {
        std::array<bool, std::size(kPerformanceFields)> states{};
        for (std::size_t i = 0; i < states.size(); ++i)
            states[i] = prefs.*kPerformanceFields[i];
        return states;
    }
    case Modal::audio:
        return {prefs.mute, false, false};
    case Modal::controls:
        return {prefs.vibration, false, false};
    case Modal::accessibility:
        return {prefs.large_text, prefs.high_contrast, prefs.reduce_motion};
    case Modal::wallpaper:
        return {}; // no switches: the dialog only lists the folder's images
    default:
        return {prefs.detailed_logging, prefs.immediate_logs, prefs.update_notices};
    }
}

OptionList::Layout OptionList::layout_for(Modal modal)
{
    switch (modal)
    {
    case Modal::audio:
    case Modal::accessibility:
    case Modal::theme:
        return {370.0f, 102.0f, kVideoRowHeight};
    case Modal::appearance:
        return {334.0f, 102.0f, kVideoRowHeight};
    case Modal::menu_language:
    case Modal::accent:
        return {kVideoRowsTop, kAccentRowPitch, kAccentRowHeight, kAccentRowsShown};
    case Modal::performance:
        return {kVideoRowsTop, kVideoRowPitch, kVideoRowHeight, kPerformanceRowsShown};
    case Modal::video:
        return {kVideoRowsTop, kVideoRowPitch, kVideoRowHeight, kVideoRowsShown};
    case Modal::wallpaper:
        return {kVideoRowsTop, kVideoRowPitch, kVideoRowHeight, kWallpaperRowsShown};
    case Modal::game:
        return {334.0f, 96.0f, kVideoRowHeight};
    case Modal::controls:
        return {kControlsRowsTop, kVideoRowPitch, kVideoRowHeight, kControlsRowsShown};
    case Modal::diagnostics:
        return {470.0f, kVideoRowPitch, kVideoRowHeight};
    default:
        return {670.0f, 0.0f, kVideoRowHeight};
    }
}

float OptionList::row_top(Modal modal, int index) const
{
    const auto layout = layout_for(modal);
    const float scroll = layout.visible > 0 ? rows.scroll() : 0.0f;
    return layout.top + layout.pitch * static_cast<float>(index) - scroll;
}

void Launcher::press_dialog(Key key)
{
    const int rows = dialog_rows(dialogs_.active());
    const bool adjust = key == Key::left || key == Key::right;
    const bool activate = key == Key::cross;
    const int step = key == Key::left ? -1 : 1;
    if (key == Key::circle)
    {
        if (dialogs_.active() == Modal::theme || dialogs_.active() == Modal::wallpaper || dialogs_.active() == Modal::menu_language)
        {
            // Back to Appearance, on the row that opened these options.
            const bool from_language = dialogs_.active() == Modal::menu_language;
            const bool from_wallpaper = dialogs_.active() == Modal::wallpaper;
            dialogs_.show(Modal::appearance);
            options_.row = from_language ? 3 : from_wallpaper ? 2 : 0;
            options_.cursor.snap(options_.row_top(Modal::appearance, options_.row));
            message_.clear();
            cue(Cue::back);
        }
        else
            close_modal();
        return;
    }
    if ((key == Key::up || key == Key::down) && OptionList::layout_for(dialogs_.active()).visible > 0)
    {
        const bool fixed = dialogs_.active() == Modal::video && rows == kVideoRows && fixed_frame_gen(prefs_.frame_gen_method);
        if (options_.rows.move(key == Key::down ? 1 : -1, fixed ? 2 : 0))
        {
            options_.row = options_.rows.selected;
            message_.clear();
            cue(Cue::focus);
        }
        return;
    }
    if ((key == Key::up || key == Key::down) && rows > 1)
    {
        options_.row = (options_.row + (key == Key::down ? 1 : rows - 1)) % rows;
        message_.clear();
        cue(Cue::focus);
        return;
    }
    if (!adjust && !activate)
        return;
    if (dialogs_.active() == Modal::appearance)
    {
        if (!activate)
            return;
        if (options_.row == 0)
        {
            open_modal(Modal::theme, theme_index());
        }
        else if (options_.row == 1)
        {
            launcher_picker_ = true;
            cue(Cue::open);
        }
        else if (options_.row == 2)
        {
            // The wallpaper's own dialog (docs/WALLPAPERS.md): the folder's images, each on its
            // own row, with "None" above them.
            settings_.wallpapers = services_.wallpapers();
            std::erase_if(settings_.wallpapers, [](const std::string &name) { return !WallpaperImage(name); });
            open_modal(Modal::wallpaper, WallpaperRow(prefs_.wallpaper, settings_.wallpapers));
        }
        else
        {
            // Every language the launcher's own text can be shown in: Settings > Appearance >
            // Menu language (pe/ui/menu_languages.hpp).
            open_modal(Modal::menu_language, prefs_.menu_language);
        }
        return;
    }
    if (dialogs_.active() == Modal::theme)
    {
        // The look changes on the spot, and is kept for the next start.
        if (!activate)
            return;
        const Theme &chosen = themes()[static_cast<std::size_t>(std::clamp(options_.row, 0, rows - 1))];
        const std::string had = prefs_.theme;
        const std::string had_accent = prefs_.accent;
        prefs_.theme = chosen.id;
        if (had != prefs_.theme) prefs_.accent.clear(); // keep the colour when reselecting this theme
        const bool saved = save_preferences(true);
        if (saved)
        {
            use_theme(chosen.id);
            settings_.reset_categories(settings_.categories.selected);
            use_accent(prefs_.accent);
        }
        else
        {
            prefs_.theme = had;
            prefs_.accent = had_accent;
        }
        cue(saved ? Cue::saved : Cue::error);
        return;
    }
    if (dialogs_.active() == Modal::accent)
    {
        if (!activate)
            return;
        const auto presets = accent_presets();
        const int chosen = std::clamp(options_.row, 0, rows - 1);
        const std::string had = prefs_.accent;
        prefs_.accent = chosen == 0 ? "" : presets[static_cast<std::size_t>(chosen - 1)].id;
        const bool saved = save_preferences(true);
        if (saved)
        {
            use_accent(prefs_.accent);
        }
        else
            prefs_.accent = had;
        cue(saved ? Cue::saved : Cue::error);
        return;
    }
    if (dialogs_.active() == Modal::menu_language)
    {
        // The language changes on the spot: the frontend reads the setting back and loads its
        // catalog before it draws the next frame (frontend.cpp, ApplyLanguage).
        if (!activate)
            return;
        const int chosen = std::clamp(options_.row, 0, kMenuLanguageCount - 1);
        const int had = prefs_.menu_language;
        prefs_.menu_language = chosen;
        const bool saved = save_preferences(true);
        if (!saved)
            prefs_.menu_language = had;
        cue(saved ? Cue::saved : Cue::error);
        return;
    }

    const Preferences before = prefs_;
    Cue sound = Cue::toggle;
    switch (dialogs_.active())
    {
    case Modal::video:
        if (options_.row == video_renderer)
            prefs_.renderer = prefs_.renderer != 0 ? 0 : 1;
        else if (options_.row == video_output)
        {
            // The menu follows at once (the frontend opens its display again at this size).
            prefs_.output = cycle_choice(prefs_.output, step, kOutputs);
        }
        else if (options_.row == video_resolution)
        {
            const int count = static_cast<int>(services_.resolution_labels().size());
            prefs_.resolution = (prefs_.resolution + step + count) % count;
        }
        else if (options_.row == video_filter)
        {
            const int count = static_cast<int>(services_.filter_labels().size());
            prefs_.filter = (prefs_.filter + step + count) % count;
        }
        else if (options_.row == video_astc)
            prefs_.astc = prefs_.astc != 0 ? 0 : 1;
        else if (options_.row == video_refresh)
            prefs_.refresh = prefs_.refresh != 0 ? 0 : 1;
        else if (options_.row == video_post_processing)
        {
            // The shared presets only: a game's own are in its settings (Services::post_processing_shared).
            const int count = std::clamp(services_.post_processing_shared(), 1,
                                         static_cast<int>(services_.post_processing_labels().size()));
            prefs_.post_processing = (std::clamp(prefs_.post_processing, 0, count - 1) + step + count) % count;
        }
        else if (options_.row == video_overlay_options)
        {
            // The overlay's options have their own list (settings.cpp, Modal::hud).
            if (activate)
                open_hud();
            return;
        }
        else if (options_.row == video_frame_gen_method) {
            int m = std::clamp(prefs_.frame_gen_method, 0, kFrameGenMethods - 1);
            for (int i = 0; i < kFrameGenMethods; ++i) {
                m = (m + step + kFrameGenMethods) % kFrameGenMethods;
                // Leave an incompatible LSFG 4 file selectable so the user
                // sees the required version instead of silently skipping it.
                if (m == 2 ? services_.lsfg4_state() >= 2 : frame_gen_available(services_, m)) break;
            }
            prefs_.frame_gen_method = m;
            if (fixed_frame_gen(m))
                options_.rows.reveal_below(2);
        }
        else if (fixed_frame_gen(prefs_.frame_gen_method) && options_.row >= video_frame_gen_target)
            return;
        else if (options_.row >= video_frame_gen && options_.row != video_frame_gen_method &&
                 !frame_gen_available(services_, prefs_.frame_gen_method))
        {
            if (prefs_.frame_gen_method == 2)
                say(frame_gen_unavailable(2), true);
            else if (prefs_.frame_gen_method == 0)
                say(tr("Frame generation needs Lossless.dll, from Lossless Scaling, in the lossless folder."), true);
            else
                say(tr("Frame generation needs MihawkGen weights (network.fgw)."), true);
            cue(Cue::error);
            return;
        }
        else if (options_.row == video_frame_gen)
            prefs_.frame_gen = !prefs_.frame_gen;
        else if (options_.row == video_frame_gen_target)
            prefs_.frame_gen_target = cycle_choice(prefs_.frame_gen_target, step, kFrameGenTargetNames);
        else if (options_.row == video_frame_gen_multiplier)
            prefs_.frame_gen_multiplier = cycle_choice(prefs_.frame_gen_multiplier, step, kFrameGenMultiplierNames);
        else
            prefs_.hud = !prefs_.hud; // the FPS overlay's own switch
        break;
    case Modal::audio:
        if (options_.row == 0)
        {
            if (!adjust)
                return;
            prefs_.volume = std::clamp(prefs_.volume + 10 * step, 0, 100);
            sound = Cue::slider;
        }
        else if (options_.row == 1)
            prefs_.mute = !prefs_.mute;
        else
        {
            if (!adjust)
                return;
            prefs_.menu_volume = std::clamp(prefs_.menu_volume + 10 * step, 0, 100);
            sound = Cue::slider;
        }
        break;
    case Modal::performance:
    {
        if (options_.row == speed_memory_layout)
            prefs_.memory_layout = cycle_choice(prefs_.memory_layout, step, kMemoryLayouts);
        else if (options_.row == speed_limit_row)
            prefs_.speed_limit = cycle_choice(prefs_.speed_limit, step, kSpeedLimitPercents);
        else if (options_.row == speed_slow_row)
            prefs_.slow_speed = cycle_choice(prefs_.slow_speed, step, kSlowSpeedPercents);
        else if (options_.row == speed_turbo_row)
            prefs_.turbo_speed = cycle_choice(prefs_.turbo_speed, step, kTurboSpeedPercents);
        else
        {
            const int row = std::clamp(options_.row, 0, kPerformanceSwitches - 1);
            bool &value = prefs_.*kPerformanceFields[row];
            value = !value;
        }
        break;
    }
    case Modal::controls:
        if (options_.row == kControlMapping || options_.row == kControlMenuKeys)
        {
            if (activate)
                open_mapping(options_.row == kControlMapping ? MappingTarget::all_games : MappingTarget::menu);
            return;
        }
        if (options_.row == kControlShortcuts)
        {
            // The in-game shortcuts are fixed: this only shows what they are.
            if (activate)
                open_modal(Modal::shortcuts);
            return;
        }
        if (options_.row == kControlStrength)
        {
            // The strength: a quarter at a time, never off (the switch above is for that).
            if (!adjust)
                return;
            prefs_.vibration_strength = std::clamp(prefs_.vibration_strength + 25 * step, 25, 100);
            sound = Cue::slider;
            // The controller answers at that strength, so the level is chosen by feel; with the
            // vibration switched off it stays still.
            if (prefs_.vibration)
                services_.vibration_pulse(prefs_.vibration_strength);
            break;
        }
        prefs_.vibration = !prefs_.vibration;
        break;
    case Modal::accessibility:
        if (options_.row == 0)
            prefs_.large_text = !prefs_.large_text;
        else if (options_.row == 1)
            prefs_.high_contrast = !prefs_.high_contrast;
        else
            prefs_.reduce_motion = !prefs_.reduce_motion;
        break;
    case Modal::diagnostics:
        if (options_.row == 0)
            prefs_.detailed_logging = !prefs_.detailed_logging;
        else if (options_.row == 1)
            prefs_.immediate_logs = !prefs_.immediate_logs;
        else
            prefs_.update_notices = !prefs_.update_notices;
        break;
    case Modal::wallpaper:
        if (!activate)
            return;
        {
            // "None" (row 0) shows the theme's own art again; a row below is that image. The
            // picture changing is the confirmation, as the theme's look changing is.
            const int chosen =
                options_.row >= 1 && options_.row - 1 < static_cast<int>(settings_.wallpapers.size()) ? options_.row - 1 : -1;
            prefs_.wallpaper =
                chosen < 0 ? std::string{} : settings_.wallpapers[static_cast<std::size_t>(chosen)];
            sound = Cue::saved;
        }
        break;
    default:
        return;
    }
    // The launcher's look changes on the spot: that is its own confirmation.
    if (!save_preferences(dialogs_.active() == Modal::accessibility || dialogs_.active() == Modal::wallpaper))
    {
        prefs_ = before;
        sound = Cue::error;
    }
    else if (dialogs_.active() == Modal::video && options_.row == video_refresh && prefs_.refresh == 1)
    {
        // 120 Hz is a request: the display has the last word.
        say(tr("Saved. A display that cannot show 120 Hz stays at 60 Hz."));
    }
    else if (dialogs_.active() == Modal::video && options_.row == video_post_processing && prefs_.post_processing > 0)
    {
        // Eden's ReShade FX pass is drawn by the Vulkan renderer; OpenGL shows the game as it is.
        say(prefs_.renderer != 0 ? tr("Saved. Applies when a game starts.")
                                 : tr("Saved. Post-processing needs the Vulkan renderer."));
    }
    else if (dialogs_.active() == Modal::video && options_.row == video_astc && prefs_.astc == 1)
    {
        // Held decoded, these textures take four times the memory they take compressed.
        say(tr("Saved. Full quality uses four times the graphics memory for these textures and can run out "
               "above 1x."));
    }
    else if (dialogs_.active() == Modal::performance &&
             (options_.row == speed_memory_layout || options_.row == speed_limit_row ||
              options_.row == speed_slow_row || options_.row == speed_turbo_row))
    {
        // The guest's memory is taken, and the speeds set, as a game starts, so this says when the
        // change arrives.
        say(tr("Saved. Applies when a game starts."));
    }
    else if (dialogs_.active() == Modal::diagnostics && options_.row == 2)
    {
        // Update notices: the check and its answer come as the app opens.
        say(tr("Saved. Applies the next time ProsperoEden opens."));
    }
    apply_look();
    cue(sound);
}

void Launcher::press_shortcuts(Key key)
{
    if (key != Key::circle)
        return;
    // Back to Settings > Controls, on the In-game shortcuts row.
    dialogs_.show(Modal::controls);
    options_.row = kControlShortcuts;
    options_.rows.select(kControlShortcuts);
    options_.cursor.snap(options_.row_top(Modal::controls, options_.row));
    message_.clear();
    cue(Cue::back);
}

void Launcher::draw_shortcuts(Canvas &c, float open)
{
    gfx::DrawList &list = c.list;
    list.push_opacity(open);
    list.push_transform(1.0f - 0.03f * (1.0f - open) * motion(), 960.0f, 540.0f, 0.0f,
                        (1.0f - open) * 26.0f * motion());
    glass(c, kDialog, th().radius_panel, th().panel.with_alpha(0.97f), th().panel_edge.with_alpha(0.66f),
          1.6f);
    text_shrink(c, tr("In-game shortcuts"), 592.0f, baseline(218.0f, 62.0f, th().size_display),
                th().size_display, th().title, 736.0f);
    text_fit(c, tr("Fixed shortcuts while a game runs."), 592.0f,
             baseline(291.0f, 32.0f, th().size_small), th().size_small, th().copy, 736.0f);

    // The five shortcuts: the touchpad click, then the button held with it, then what it does.
    struct Shortcut
    {
        Pad with;
        const char *button;
        const char *action;
    };
    static constexpr Shortcut kShortcuts[] = {
        {Pad::l1, "L1", TR("Hold 1 s: end the game and return to the library")},
        {Pad::r1, "R1", TR("Show or hide the FPS overlay")},
        {Pad::dpad, TR("D-pad Up"), TR("Turbo speed")},
        {Pad::dpad, TR("D-pad Down"), TR("Slow speed")},
        {Pad::dpad, TR("D-pad Left"), TR("Back to the session's starting speed")}};
    constexpr float kRowTop = 326.0f;
    constexpr float kRowPitch = 58.0f;
    constexpr float kRowHeight = 48.0f;
    constexpr float kButton = 34.0f;
    constexpr float kPlus = 24.0f;
    // The button's name gets the room the longest of them needs (a translation may be wider than
    // the English), and what it does gets the rest: a long one wraps to two lines rather than
    // being cut short.
    constexpr float kLabelLeft = 826.0f;
    const float label_column =
        value_column(c, {"L1", "R1", tr("D-pad Up"), tr("D-pad Down"), tr("D-pad Left")}, kLabelLeft,
                     0.0f, 21.0f);
    const float label_width = label_column - kLabelLeft - 12.0f;
    const float action_width = 1328.0f - label_column;
    const float action_size = text_size(21.0f);
    const float action_line = action_size + 1.0f;
    for (int i = 0; i < static_cast<int>(std::size(kShortcuts)); ++i)
    {
        const float top = kRowTop + kRowPitch * static_cast<float>(i);
        const Rect cap{592.0f, top, 210.0f, kRowHeight};
        list.bordered_rect(cap, 12.0f, th().row.with_alpha(0.9f), 1.0f, th().row_edge.with_alpha(0.6f));
        const float cy = cap.y + cap.h * 0.5f;
        float x = cap.x + (cap.w - pad_width(Pad::touchpad, kButton) - kPlus -
                           pad_width(kShortcuts[i].with, kButton)) * 0.5f;
        draw_pad(c, Pad::touchpad, x, cy, kButton);
        x += pad_width(Pad::touchpad, kButton);
        list.line(x + kPlus * 0.5f - 5.0f, cy, x + kPlus * 0.5f + 5.0f, cy, 2.0f, th().label);
        list.line(x + kPlus * 0.5f, cy - 5.0f, x + kPlus * 0.5f, cy + 5.0f, 2.0f, th().label);
        draw_pad(c, kShortcuts[i].with, x + kPlus, cy, kButton);
        text_shrink(c, tr(kShortcuts[i].button), kLabelLeft, baseline(top, kRowHeight, 21.0f), 21.0f,
                    th().body, label_width);
        const std::string action = tr(kShortcuts[i].action);
        if (c.fonts.font->measure(action, action_size) <= action_width / kShrink)
            text_shrink(c, action, label_column, baseline(top, kRowHeight, 21.0f), 21.0f, th().body,
                        action_width);
        else
            text_block(c, action, label_column,
                       top + kRowHeight * 0.5f + action_size * 0.35f - action_line * 0.5f, 21.0f,
                       action_line, th().body, action_width, 2, kShrink);
    }

    // The touchpad on its own is split by the touch position, not by two physical buttons.
    const float split_top = kRowTop + kRowPitch * 5.0f + 12.0f;
    text_shrink(c, tr("Touchpad alone (click)"), 592.0f, baseline(split_top, 26.0f, 21.0f), 21.0f,
                th().copy, 736.0f);
    const Rect split{592.0f, split_top + 32.0f, 736.0f, 46.0f};
    list.bordered_rect(split, 12.0f, th().row.with_alpha(0.9f), 1.0f, th().row_edge.with_alpha(0.6f));
    list.line(960.0f, split.y + 6.0f, 960.0f, split.y + split.h - 6.0f, 1.0f, th().row_edge);
    text_shrink(c, tr("Left half: Minus"), 612.0f, baseline(split.y, 46.0f, 20.0f), 20.0f, th().body,
                320.0f);
    text_shrink(c, tr("Right half: Plus"), 980.0f, baseline(split.y, 46.0f, 20.0f), 20.0f, th().body,
                320.0f);

    const float notes = split.y + split.h + 26.0f;
    text_fit(c, tr("Press the touchpad down; touching it alone does nothing."), 592.0f,
             notes, th().size_small, th().meta, 736.0f);
    const std::string fixed_note =
        tr("These shortcuts are fixed; Button mapping and Menu keybinds do not change them.");
    const auto fixed_lines = c.fonts.font->wrap(fixed_note, text_size(th().size_small), 736.0f);
    const int fixed_count = std::min<int>(2, static_cast<int>(fixed_lines.size()));
    text_block(c, fixed_note, 592.0f, notes + 26.0f, th().size_small, 24.0f, th().meta, 736.0f, 2,
               kShrink);
    text_block(c,
               tr("If the controller cannot report touch position, the game says \"Touchpad sides "
                  "cannot be told apart\" and shortcuts work from either half."),
               592.0f, notes + 26.0f + 24.0f * static_cast<float>(fixed_count), th().size_small,
               24.0f, th().meta, 736.0f, 2, kShrink);

    static constexpr Hint kHints[] = {{Pad::circle, TR("Back")}};
    draw_menu_hints(c, kHints, 1, 592.0f, 848.0f, th().copy, 736.0f);
    list.pop_transform();
    list.pop_opacity();
}

void Launcher::draw_dialog(Canvas &c, float open)
{
    const Modal modal = dialogs_.shown();
    gfx::DrawList &list = c.list;
    list.push_opacity(open);
    list.push_transform(1.0f - 0.03f * (1.0f - open) * motion(), 960.0f, 540.0f, 0.0f,
                        (1.0f - open) * 26.0f * motion());
    glass(c, kDialog, th().radius_panel, th().panel.with_alpha(0.97f), th().panel_edge.with_alpha(0.66f),
          1.6f);

    const char *title = "";
    const char *copy = "";
    switch (modal)
    {
    case Modal::video:
        title = tr("Video");
        copy = tr("How games are drawn and scaled to your TV.");
        break;
    case Modal::performance:
        title = tr("Performance");
        copy = tr("Faster games, at some cost in accuracy.");
        break;
    case Modal::audio:
        title = tr("Audio");
        copy = tr("Game audio; PS5 system-menu music is unchanged.");
        break;
    case Modal::controls:
        title = tr("Controls");
        copy = tr("Controller shortcuts and supported features.");
        break;
    case Modal::accessibility:
        title = tr("Accessibility");
        copy = tr("Make the menu easier to see and follow.");
        break;
    case Modal::appearance:
        title = tr("Appearance");
        copy = tr("Theme and launcher settings.");
        break;
    case Modal::wallpaper:
        title = tr("Wallpaper");
        copy = tr("An image of your own behind this menu.");
        break;
    case Modal::theme:
        title = tr("Theme");
        copy = tr("The look of this menu.");
        break;
    case Modal::accent:
        title = tr("Colour");
        copy = tr("The accent colour of the current theme.");
        break;
    case Modal::menu_language:
        title = tr("Menu language");
        copy = tr("The language of this menu.");
        break;
    default:
        title = tr("Diagnostics");
        copy = options_.row == 0 ? tr("Detailed logs apply to the next game launch.") :
               options_.row == 1 ? tr("Keeps the last line before a crash, but games stutter. From the next start.") :
                              tr("Says when homebrew.page has a newer version. Off, only About names it.");
        break;
    }
    text_shrink(c, title, 592.0f, baseline(218.0f, 62.0f, th().size_display), th().size_display,
                th().title, 736.0f);
    text_shrink(c, copy, 592.0f, baseline(291.0f, 32.0f, th().size_small), th().size_small,
                th().copy, 736.0f);

    const int rows = dialog_rows(modal);
    const auto layout = OptionList::layout_for(modal);
    const bool scrolls = layout.visible > 0;
    const ListView &rows_view = options_.rows;
    const float row_h = layout.height;
    const Rect window{592.0f, layout.top, 736.0f,
                      scrolls ? layout.pitch * static_cast<float>(layout.visible - 1) + row_h : 0.0f};
    const int first = scrolls ? rows_view.first_row() : 0;
    const int last = scrolls ? rows_view.last_row() : rows - 1;
    if (scrolls)
        list.push_clip({window.x - 24.0f, window.y - 6.0f, window.w + 48.0f, window.h + 12.0f});
    for (int row = first; row <= last; ++row)
    {
        list.push_opacity(scrolls ? rows_view.row_alpha(row, row_h) : 1.0f);
        plate_rest(c, row_plate(), {592.0f, options_.row_top(modal, row), 736.0f, row_h});
        list.pop_opacity();
    }
    plate_focus(c, row_plate(),
                {592.0f,
                 scrolls ? layout.top + rows_view.cursor() - rows_view.scroll() :
                           options_.cursor.value,
                 736.0f, row_h},
                1.0f);

    // A row's name takes what its control (`taken` wide, at the right) leaves of the row.
    const auto label = [&](int row, const char *value, float taken)
    {
        text_shrink(c, value, 628.0f, baseline(options_.row_top(modal, row), row_h, th().size_text),
                    th().size_text, th().value, 664.0f - taken - 28.0f);
    };
    const auto choice = [&](int row, const std::string &value)
    {
        return chooser(c, value, 1296.0f,
                       baseline(options_.row_top(modal, row), row_h, th().size_text),
                       row == options_.row ? 1.0f : 0.0f, th().accent_pale);
    };
    constexpr float kToggle = 64.0f;
    const auto row_centre = [&](int row) { return options_.row_top(modal, row) + row_h * 0.5f; };
    const auto selection = [&](int row, const char *name, bool current)
    {
        if (scrolls)
            list.push_opacity(rows_view.row_alpha(row, row_h));
        label(row, name, kToggle);
        if (current)
        {
            list.circle(1268.0f, row_centre(row), 17.0f, th().accent);
            const bool contrast = look().high_contrast;
            look().high_contrast = false;
            icon(c, Icon::check, 1268.0f, row_centre(row), 22.0f, th().on_accent);
            look().high_contrast = contrast;
        }
        if (scrolls)
            list.pop_opacity();
    };
    const float knob = tween::clamp01(options_.switches[0].value);

    switch (modal)
    {
    case Modal::video:
    {
        const std::string values[] = {
            prefs_.renderer != 0 ? tr("Vulkan (recommended)") : "OpenGL",
            output_name(prefs_.output),
            pick(services_.resolution_labels(), prefs_.resolution),
            pick(services_.filter_labels(), prefs_.filter),
            pick(services_.astc_labels(), prefs_.astc),
            hertz(prefs_.refresh),
            std::string{}, // FPS overlay: a switch
            std::string{}, // Overlay options: an opener
            pick(services_.post_processing_labels(), prefs_.post_processing),
            on_off(prefs_.frame_gen),
            std::string{kFrameGenMethodNames[std::clamp(prefs_.frame_gen_method, 0, kFrameGenMethods - 1)]},
            frame_target_name(prefs_.frame_gen_target),
            kFrameGenMultiplierNames[std::clamp(prefs_.frame_gen_multiplier, 0, kFrameGenMultipliers - 1)],
        };
        const bool frame_gen_locked = !frame_gen_available(services_, prefs_.frame_gen_method);
        static constexpr const char *kNames[kVideoRows] = {
            TR("Renderer"),         TR("Output resolution"), TR("Resolution"),
            TR("Upscaling filter"), TR("ASTC textures"),     TR("Refresh rate"),
            TR("FPS overlay"),      TR("Overlay options"),   TR("Post-processing"),
            TR("Frame generation"), TR("Frame gen method"),  TR("Frame gen target"),  TR("Frame gen multiplier")};
        for (int row = first; row <= last; ++row)
        {
            list.push_opacity(rows_view.row_alpha(row, row_h));
            if (row == video_overlay)
            {
                label(row, tr(kNames[row]), kToggle);
                toggle(c, 1292.0f, row_centre(row), knob);
            }
            else if (row == video_overlay_options)
            {
                // Opens the overlay's options (Modal::hud): a hint that more is inside.
                const float shown = text_shrink(c, ">", 1292.0f,
                                                baseline(options_.row_top(modal, row), row_h, th().size_small),
                                                th().size_small, th().meta, 320.0f, Align::right);
                label(row, tr(kNames[row]), shown);
            }
            else if (fixed_frame_gen(prefs_.frame_gen_method) && row >= video_frame_gen_target)
            {
                list.push_opacity(0.38f);
                label(row, tr(kNames[row]), choice(row, row == video_frame_gen_target ? tr("Off") : kFrameGenMultiplierNames[0]));
                list.pop_opacity();
            }
            else if (row >= video_frame_gen && row != video_frame_gen_method && frame_gen_locked)
            {
                // Greyed out: the selected method's requirement is not met.
                list.push_opacity(0.38f);
                label(row, tr(kNames[row]), choice(row, frame_gen_unavailable(prefs_.frame_gen_method)));
                list.pop_opacity();
            }
            else
            {
                label(row, tr(kNames[row]), choice(row, values[row]));
            }
            list.pop_opacity();
        }
        break;
    }
    case Modal::audio:
    {
        // A level row: its value at the right, the bar ending 20 before it (or where "100%"
        // would leave it), and the name in what remains.
        const auto level_row = [&](int row, const char *name, const std::string &value, int level)
        {
            const float shown =
                text(c, value, 1292.0f, baseline(options_.row_top(modal, row), row_h, th().size_text),
                     th().size_text, th().accent_pale, Align::right);
            const float gap = std::max(96.0f, shown + 20.0f);
            level_bar(c, 1292.0f - gap, row_centre(row), 260.0f, static_cast<float>(level) / 100.0f,
                      options_.row == row ? 1.0f : 0.0f);
            label(row, name, 260.0f + gap);
        };
        level_row(0, tr("Game volume"), percent(prefs_.volume), prefs_.volume);
        label(1, tr("Mute"), kToggle);
        toggle(c, 1292.0f, row_centre(1), knob);
        level_row(2, tr("Menu sounds"), prefs_.menu_volume > 0 ? percent(prefs_.menu_volume) : tr("Off"),
                  prefs_.menu_volume);
        break;
    }
    case Modal::controls:
    {
        // Each shortcut: the two buttons held together, drawn as the controller has them, then
        // what they do.
        struct Shortcut
        {
            Pad with;
            const char *action;
        };
        static constexpr Shortcut kShortcuts[] = {
            {Pad::l1, TR("Hold to end the game and return to this menu")},
            {Pad::r1, TR("Show or hide the FPS overlay")}};
        for (int i = 0; i < 2; ++i)
        {
            const float top = 366.0f + 78.0f * static_cast<float>(i);
            const Rect cap{592.0f, top, 186.0f, 54.0f};
            list.bordered_rect(cap, 14.0f, th().row.with_alpha(0.9f), 1.0f, th().row_edge.with_alpha(0.6f));
            constexpr float kButton = 38.0f;
            constexpr float kPlus = 28.0f;
            const float cy = cap.y + cap.h * 0.5f;
            float x = cap.x + (cap.w - pad_width(Pad::touchpad, kButton) - kPlus - pad_width(kShortcuts[i].with, kButton)) * 0.5f;
            draw_pad(c, Pad::touchpad, x, cy, kButton);
            x += pad_width(Pad::touchpad, kButton);
            list.line(x + kPlus * 0.5f - 5.0f, cy, x + kPlus * 0.5f + 5.0f, cy, 2.0f, th().label);
            list.line(x + kPlus * 0.5f, cy - 5.0f, x + kPlus * 0.5f, cy + 5.0f, 2.0f, th().label);
            draw_pad(c, kShortcuts[i].with, x + kPlus, cy, kButton);
            text_shrink(c, tr(kShortcuts[i].action), 802.0f, baseline(top, 54.0f, 22.0f), 22.0f,
                        th().body, 526.0f);
        }
        for (int row = first; row <= last; ++row)
        {
            list.push_opacity(rows_view.row_alpha(row, row_h));
            if (row == kControlVibration)
            {
                label(row, tr("Vibration"), kToggle);
                toggle(c, 1292.0f, row_centre(row), knob);
            }
            else if (row == kControlStrength)
            {
                const float value =
                    text(c, percent(prefs_.vibration_strength), 1292.0f,
                         baseline(options_.row_top(modal, row), row_h, th().size_text), th().size_text,
                         th().accent_pale, Align::right);
                const float gap = std::max(96.0f, value + 20.0f);
                level_bar(c, 1292.0f - gap, row_centre(row), 260.0f,
                          static_cast<float>(prefs_.vibration_strength) / 100.0f,
                          options_.row == row ? 1.0f : 0.0f);
                label(row, tr("Vibration strength"), 260.0f + gap);
            }
            else if (row == kControlShortcuts)
            {
                // A read-only list: the shortcuts are fixed (settings.cpp, press_shortcuts).
                const float shown = text_shrink(
                    c, ">", 1292.0f, baseline(options_.row_top(modal, row), row_h, th().size_small),
                    th().size_small, th().meta, 320.0f, Align::right);
                label(row, tr("In-game shortcuts"), shown);
            }
            else
            {
                // An opener (Button mapping, Menu keybinds): as usual or changed, opened with Cross.
                const bool changed = row == kControlMapping ? prefs_.mapping != kDefaultMapping
                                                            : prefs_.menu_bind != kDefaultMenuBinding;
                const float shown = text_shrink(
                    c, changed ? tr("Changed") : tr("As usual"), 1292.0f,
                    baseline(options_.row_top(modal, row), row_h, th().size_small), th().size_small,
                    changed ? th().accent_pale : th().meta, 320.0f, Align::right);
                label(row, row == kControlMapping ? tr("Button mapping") : tr("Menu keybinds"), shown);
            }
            list.pop_opacity();
        }
        break;
    }
    case Modal::performance:
    {
        const auto speed = [](const auto &values, int index)
        {
            return speed_name(values[std::clamp(index, 0, static_cast<int>(std::size(values)) - 1)]);
        };
        for (int row = first; row <= last; ++row)
        {
            const auto name = performance_name(row);
            list.push_opacity(rows_view.row_alpha(row, row_h));
            if (row == speed_limit_row)
                label(row, name.c_str(), choice(row, speed(kSpeedLimitPercents, prefs_.speed_limit)));
            else if (row == speed_slow_row)
                label(row, name.c_str(), choice(row, speed(kSlowSpeedPercents, prefs_.slow_speed)));
            else if (row == speed_turbo_row)
                label(row, name.c_str(), choice(row, speed(kTurboSpeedPercents, prefs_.turbo_speed)));
            else if (row == speed_memory_layout)
            {
                const int last_layout = static_cast<int>(std::size(kMemoryLayouts)) - 1;
                label(row, name.c_str(), choice(row, kMemoryLayouts[std::clamp(prefs_.memory_layout, 0, last_layout)]));
            }
            else
            {
                label(row, name.c_str(), kToggle);
                toggle(c, 1292.0f, row_centre(row),
                       tween::clamp01(options_.switches[static_cast<std::size_t>(row)].value));
            }
            list.pop_opacity();
        }
        break;
    }
    case Modal::accessibility:
    {
        static constexpr const char *kNames[] = {TR("Larger text"), TR("High contrast"),
                                                 TR("Reduce motion")};
        static constexpr const char *kAbout[] = {
            TR("Draws the menu's small text larger."),
            TR("Solid panels, brighter text and an outlined highlight."),
            TR("Stops the background drifting and the screens sliding, here and on the loading "
               "screen.")};
        for (int row = 0; row < 3; ++row)
        {
            label(row, tr(kNames[row]), kToggle);
            toggle(c, 1292.0f, row_centre(row),
                   tween::clamp01(options_.switches[static_cast<std::size_t>(row)].value));
        }
        // What the highlighted switch does.
        text_block(c, tr(kAbout[std::clamp(options_.row, 0, 2)]), 592.0f,
                   baseline(700.0f, 30.0f, th().size_small), th().size_small, 30.0f, th().meta, 736.0f,
                   2, kShrink);
        break;
    }
    case Modal::appearance:
    {
        static constexpr const char *kNames[] = {TR("Theme"), TR("Launcher"), TR("Wallpaper"),
                                                 TR("Menu language")};
        const std::string wallpaper_name =
            prefs_.wallpaper.empty() ? std::string{tr("None")} : prefs_.wallpaper;
        const std::string language_name = MenuLanguageLabel(fonts_, prefs_.menu_language);
        const std::string_view values[] = {th().name, {}, wallpaper_name, language_name};
        for (int row = 0; row < rows; ++row)
        {
            const float shown = row == 1 ? 0.0f :
                text_shrink(c, values[row], 1292.0f, baseline(options_.row_top(modal, row), row_h, th().size_small),
                            th().size_small, th().meta, 320.0f, Align::right);
            label(row, tr(kNames[row]), shown);
        }
        const char *about = options_.row == 0    ? tr("Choose the colours and appearance of this menu.") :
                            options_.row == 1    ? tr("Use another home screen, library and menu layout.") :
                            options_.row == 2    ? tr("Show an image of your own behind the menu.") :
                                              tr("The language of this menu.");
        text_block(c, about, 592.0f, baseline(752.0f, 30.0f, th().size_small), th().size_small,
                   30.0f, th().meta, 736.0f, 2, kShrink);
        break;
    }
    case Modal::menu_language:
    {
        for (int row = first; row <= last; ++row)
            selection(row, MenuLanguageLabel(fonts_, row).c_str(), row == prefs_.menu_language);
        break;
    }
    case Modal::wallpaper:
    {
        const int current = WallpaperRow(prefs_.wallpaper, settings_.wallpapers);
        for (int row = first; row <= last; ++row)
        {
            const char *name = row == 0 ? tr("None") : "";
            if (row > 0 && row <= static_cast<int>(settings_.wallpapers.size()))
                name = settings_.wallpapers[static_cast<std::size_t>(row - 1)].c_str();
            selection(row, name, row == current);
        }
        break;
    }
    case Modal::theme:
    {
        const auto all = themes();
        const int active = theme_index();
        for (int row = 0; row < rows; ++row)
            selection(row, all[static_cast<std::size_t>(row)].name, row == active);
        text_block(c, tr(all[static_cast<std::size_t>(std::clamp(options_.row, 0, rows - 1))].summary), 592.0f,
                   baseline(700.0f, 30.0f, th().size_small), th().size_small, 30.0f, th().meta, 736.0f, 2,
                   kShrink);
        break;
    }
    case Modal::accent:
    {
        const auto presets = accent_presets();
        const int active = accent_index();
        for (int row = first; row <= last; ++row)
        {
            const char *name = row == 0 ? tr("Default") : presets[static_cast<std::size_t>(row - 1)].name;
            selection(row, name, row == 0 ? active < 0 : row - 1 == active);
        }
        break;
    }
    default:
    {
        text_block(c, services_.setup_details(), 592.0f, baseline(350.0f, 38.0f, th().size_text),
                   th().size_text, 38.0f, th().body, 736.0f, 3, kShrink);
        static constexpr const char *kNames[] = {TR("Detailed logging"), TR("Write logs at once"),
                                                 TR("Update notices")};
        static constexpr const char *kAbout[] = {
            TR("Eden's debug messages in the logs of a game."),
            TR("Keeps the last line before a crash, but games stutter. From the next start."),
            TR("Says when homebrew.page has a newer version. Off, only About names it.")};
        for (int row = 0; row < 3; ++row)
        {
            label(row, tr(kNames[row]), kToggle);
            toggle(c, 1292.0f, row_centre(row),
                   tween::clamp01(options_.switches[static_cast<std::size_t>(row)].value));
        }
        // The folder stays available after the startup notice is gone.
        const std::string reports = services_.crash_reports_folder();
        text_block(c, reports.empty() ? std::string{tr(kAbout[std::clamp(options_.row, 0, 2)])} :
                       fill(tr("Crash reports (FTP): {0}\nAttach crash-*.txt and its matching logs to your issue."), {reports}),
                   592.0f, baseline(772.0f, 26.0f, th().size_small),
                   th().size_small, 26.0f, th().body, 736.0f, 3, kShrink);
        break;
    }
    }

    if (scrolls)
    {
        list.pop_clip();
        scrollbar(c, rows_view, 1340.0f, window.y, window.h);
    }
    if (modal == Modal::performance && *performance_about(options_.row))
    {
        // What the highlighted switch (or the speed limit) does, under the window.
        text_block(c, tr(performance_about(options_.row)), 592.0f,
                   baseline(window.y + window.h + 22.0f, 30.0f, th().size_small), th().size_small, 30.0f,
                   th().meta, 736.0f, 2, kShrink);
    }
    if (modal == Modal::wallpaper)
    {
        // The folder the images are put in (as Performance says what its switches do).
        const std::string folder = services_.wallpapers_folder();
        text_block(c, folder.empty() ?
                          std::string{tr("Put images in the wallpapers folder to show them here.")} :
                          fill(tr("Images in this folder: {0}"), {short_path(folder, 64)}),
                   592.0f, baseline(window.y + window.h + 22.0f, 30.0f, th().size_small), th().size_small,
                   30.0f, th().meta, 736.0f, 2, kShrink);
    }

    // Under the rows: Video's five, Performance's four with their line of text, Controls' that
    // scroll under its shortcuts and Diagnostics' three over the crash reports' folder all end
    // lower than the other dialogs' rows.
    const float foot = scrolls || modal == Modal::diagnostics ? 848.0f : 811.0f;
    if (!message_.empty() && scrolls)
    {
        // Two lines, placed as a game's own settings place theirs: what a Video choice costs
        // takes more than one.
        notice_block(c, message_, 592.0f, foot - 6.0f, th().size_small, 26.0f,
                     message_warning_ ? th().warning : th().accent_pale, 736.0f, 2, message_warning_);
    }
    else if (!message_.empty())
    {
        notice(c, message_, 592.0f, foot + 7.0f, th().size_small,
               message_warning_ ? th().warning : th().accent_pale, 736.0f, message_warning_);
    }
    else if ((modal == Modal::controls &&
              (options_.row == kControlMapping || options_.row == kControlMenuKeys || options_.row == kControlShortcuts)) ||
             (modal == Modal::video && options_.row == video_overlay_options))
    {
        static constexpr Hint kOpen[] = {
            {Pad::updown, TR("Select")}, {Pad::cross, TR("Open")}, {Pad::circle, TR("Back")}};
        draw_menu_hints(c, kOpen, 3, 592.0f, foot, th().copy, 736.0f);
    }
    else if (modal == Modal::appearance)
    {
        static constexpr Hint kOpen[] = {
            {Pad::updown, TR("Select")}, {Pad::cross, TR("Open")}, {Pad::circle, TR("Back")}};
        draw_hints(c, kOpen, 3, 592.0f, foot, th().copy, 736.0f);
    }
    else if (modal == Modal::theme || modal == Modal::wallpaper || modal == Modal::menu_language)
    {
        static constexpr Hint kApply[] = {
            {Pad::updown, TR("Select")}, {Pad::cross, TR("Apply")}, {Pad::circle, TR("Back")}};
        draw_hints(c, kApply, 3, 592.0f, foot, th().copy, 736.0f);
    }
    else if (rows > 1)
    {
        static constexpr Hint kHints[] = {
            {Pad::updown, TR("Select")}, {Pad::leftright, TR("Change")}, {Pad::circle, TR("Back")}};
        draw_menu_hints(c, kHints, 3, 592.0f, foot, th().copy, 736.0f);
    }
    else
    {
        static constexpr Hint kHints[] = {{Pad::cross, TR("Change")}, {Pad::circle, TR("Back")}};
        draw_menu_hints(c, kHints, 2, 592.0f, foot, th().copy, 736.0f);
    }
    list.pop_transform();
    list.pop_opacity();
}

void Launcher::open_hud()
{
    settings_.hud.visible = kHudRowsShown;
    settings_.hud.pitch = kVideoRowPitch;
    settings_.hud.reset(kHudRows, 0);
    dialogs_.show(Modal::hud);
    message_.clear();
    cue(Cue::open);
}

void Launcher::press_hud(Key key)
{
    const bool adjust = key == Key::left || key == Key::right;
    const bool activate = key == Key::cross;
    const int step = key == Key::left ? -1 : 1;
    if (key == Key::circle)
    {
        // Back to Video, on the row that opened these options (the parent list kept its position).
        dialogs_.show(Modal::video);
        options_.row = video_overlay_options;
        options_.cursor.snap(options_.row_top(Modal::video, options_.row));
        message_.clear();
        cue(Cue::back);
        return;
    }
    if (key == Key::up || key == Key::down)
    {
        if (settings_.hud.move(key == Key::down ? 1 : -1))
        {
            options_.row = settings_.hud.selected;
            message_.clear();
            cue(Cue::focus);
        }
        return;
    }
    if (!adjust && !activate)
        return;
    const int row = std::clamp(settings_.hud.selected, 0, kHudRows - 1);
    const Preferences before = prefs_;
    if (row == hud_colors_row)
        prefs_.hud_colors = !prefs_.hud_colors;
    else if (row == hud_size_row)
        prefs_.hud_size = cycle_choice(prefs_.hud_size, step, kHudSizeNames);
    else if (row == hud_corner_row)
        prefs_.hud_corner = cycle_choice(prefs_.hud_corner, step, kHudCornerNames);
    else
    {
        // One of the line's pieces, turned on or off (hud.h's kHudField*).
        prefs_.hud_fields ^= 1 << (row - hud_backend_row);
    }
    const bool saved = save_preferences();
    if (!saved)
        prefs_ = before;
    cue(saved ? Cue::toggle : Cue::error);
}

void Launcher::draw_hud(Canvas &c, float open)
{
    gfx::DrawList &list = c.list;
    list.push_opacity(open);
    list.push_transform(1.0f - 0.03f * (1.0f - open) * motion(), 960.0f, 540.0f, 0.0f,
                        (1.0f - open) * 26.0f * motion());
    glass(c, kDialog, th().radius_panel, th().panel.with_alpha(0.97f), th().panel_edge.with_alpha(0.66f),
          1.6f);
    text_shrink(c, tr("Overlay options"), 592.0f, baseline(218.0f, 62.0f, th().size_display),
                th().size_display, th().title, 736.0f);
    text_fit(c, tr("What the FPS overlay's line says, and how the chip is drawn."), 592.0f,
             baseline(291.0f, 32.0f, th().size_small), th().size_small, th().copy, 736.0f);

    list.push_clip({kHudWindow.x - 24.0f, kHudWindow.y - 6.0f, kHudWindow.w + 48.0f, kHudWindow.h + 12.0f});
    const auto row_top = [&](int row)
    { return kVideoRowsTop + kVideoRowPitch * static_cast<float>(row) - settings_.hud.scroll(); };
    for (int row = settings_.hud.first_row(); row <= settings_.hud.last_row(); ++row)
    {
        list.push_opacity(settings_.hud.row_alpha(row, kVideoRowHeight));
        plate_rest(c, row_plate(), {592.0f, row_top(row), 736.0f, kVideoRowHeight});
        list.pop_opacity();
    }
    plate_focus(c, row_plate(),
                {592.0f, kVideoRowsTop + settings_.hud.cursor() - settings_.hud.scroll(), 736.0f, kVideoRowHeight},
                1.0f);

    // A row's name takes what its control (`taken` wide, at the right) leaves of the row.
    const auto label = [&](int row, const char *value, float taken)
    {
        text_shrink(c, value, 628.0f, baseline(row_top(row), kVideoRowHeight, th().size_text),
                    th().size_text, th().value, 664.0f - taken - 28.0f);
    };
    const auto choice = [&](int row, const std::string &value)
    {
        return chooser(c, value, 1296.0f, baseline(row_top(row), kVideoRowHeight, th().size_text),
                       row == settings_.hud.selected ? 1.0f : 0.0f, th().accent_pale);
    };
    constexpr float kToggle = 64.0f;
    const auto row_centre = [&](int row) { return row_top(row) + kVideoRowHeight * 0.5f; };

    static constexpr const char *kNames[kHudRows] = {
        TR("Enable colors"), TR("Size"), TR("Corner"), TR("Backend"), TR("FPS"),
        TR("Frame time"), TR("Speed"), TR("CPU"), TR("GPU"), TR("Memory"), TR("Ping"),
        TR("CPU by core"), TR("Resolution")};
    for (int row = settings_.hud.first_row(); row <= settings_.hud.last_row(); ++row)
    {
        list.push_opacity(settings_.hud.row_alpha(row, kVideoRowHeight));
        if (row == hud_colors_row)
        {
            label(row, tr(kNames[row]), kToggle);
            toggle(c, 1292.0f, row_centre(row), prefs_.hud_colors ? 1.0f : 0.0f);
        }
        else if (row == hud_size_row)
            label(row, tr(kNames[row]),
                  choice(row, tr(kHudSizeNames[std::clamp(prefs_.hud_size, 0, kHudSizes - 1)])));
        else if (row == hud_corner_row)
            label(row, tr(kNames[row]),
                  choice(row, tr(kHudCornerNames[std::clamp(prefs_.hud_corner, 0, kHudCorners - 1)])));
        else
        {
            // One of the line's pieces, on or off.
            // "CPU by core" is on while its bit is clear: on in every setting saved before it.
            const bool on = ((prefs_.hud_fields & (1 << (row - hud_backend_row))) != 0) != (row == hud_cores_row);
            label(row, tr(kNames[row]), kToggle);
            toggle(c, 1292.0f, row_centre(row), on ? 1.0f : 0.0f);
        }
        list.pop_opacity();
    }
    list.pop_clip();
    scrollbar(c, settings_.hud, 1340.0f, kHudWindow.y, kHudWindow.h);

    const float foot = 848.0f;
    if (!message_.empty())
        notice_block(c, message_, 592.0f, foot - 6.0f, th().size_small, 26.0f,
                     message_warning_ ? th().warning : th().accent_pale, 736.0f, 2, message_warning_);
    else
    {
        static constexpr Hint kHints[] = {
            {Pad::updown, TR("Select")}, {Pad::leftright, TR("Change")}, {Pad::circle, TR("Back")}};
        draw_menu_hints(c, kHints, 3, 592.0f, foot, th().copy, 736.0f);
    }
    list.pop_transform();
    list.pop_opacity();
}

} // namespace pe::ui
