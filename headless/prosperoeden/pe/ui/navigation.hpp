// ProsperoEden - Screen transitions, section rail and dialog visibility.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pe/core/tween.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace pe::ui
{

// The release and save notifications use the same slide animation, with different durations.
struct NoticeTimer
{
    float left = 0.0f;
    tween::Spring slide;

    void update(float dt)
    {
        if (left > 0.0f)
            left = std::max(0.0f, left - dt);
        slide.target = left > 0.4f ? 1.0f : 0.0f;
        slide.update(dt, 14.0f);
    }
};

enum class Screen : std::uint8_t
{
    home,
    library,
    multiplayer, // rooms: the public directory, a private room, the room joined
    settings,
    files,
    language,
    about,
};
enum class Modal : std::uint8_t
{
    none,
    video,
    performance,
    audio,
    controls,
    accessibility,
    diagnostics,
    game,
    mods,         // a game's mods, opened from its settings
    game_options, // one category of a game's own settings, opened from its settings
    mapping,      // button mapping for all games, one game or the menu
    shortcuts,    // the fixed in-game shortcuts: Settings > Controls > In-game shortcuts
    hud,          // the overlay's options: Settings > Video > Overlay options
    profiles,     // who is playing: Settings > Profiles
    update,       // a newer release of the app: install it or not (update.cpp)
    download,     // a game from a download source, started once it is downloaded (remote.cpp)
    source,       // which source a game is downloaded from, when several have it (remote.cpp)
    sources,      // Settings > Downloads: the download sources and the queue (remote.cpp)
    save_sync,    // a game's save data synced before it starts, or a conflict after (save_sync.cpp)
    sync_setup,   // Settings > Save sync: the profiles and their servers (pairing.cpp)
    pairing,      // a profile paired with a server by a QR code (pairing.cpp)
    appearance,   // Settings > Appearance: theme and launcher settings
    theme,        // Settings > Appearance > Theme: the launcher's look
    wallpaper,    // Settings > Appearance > Wallpaper: the image behind the screens
    menu_language, // Settings > Appearance > Menu language: the language of this menu
    accent,       // Settings > Colour: the accent preset
    cheats,       // a game's cheats, opened from its settings
};

// A dismissed dialog stops receiving input immediately. Its last frame stays
// available to draw until the closing animation has finished.
class DialogState
{
  public:
    void show(Modal modal) { active_ = shown_ = modal; }
    void close() { active_ = Modal::none; }
    Modal active() const { return active_; }
    Modal shown() const { return shown_; }
    float progress() const { return tween::clamp01(open_.value); }

    void update(float dt)
    {
        open_.target = active_ != Modal::none ? 1.0f : 0.0f;
        open_.update(dt, 20.0f);
        if (active_ == Modal::none && open_.value < 0.01f)
            shown_ = Modal::none;
    }

  private:
    Modal active_ = Modal::none;
    Modal shown_ = Modal::none;
    tween::Spring open_;
};

struct Navigation
{
    static constexpr std::array sections{Screen::home, Screen::library, Screen::multiplayer,
                                         Screen::settings, Screen::about};
    static constexpr int count = static_cast<int>(sections.size());

    Screen screen = Screen::home;
    Screen leaving = Screen::home;
    tween::Timer transition;
    bool forward = true;
    tween::Spring dim;
    float press = 0.0f; // a confirm dips the focused item
    float elapsed = 10.0f;
    bool drawing_current = true;
    bool rail_focus = false;
    int rail_index = 0;
    tween::Spring rail_open;
    std::array<tween::Spring, count> highlight{};
    std::array<tween::Spring, count> active{};

    int section() const
    {
        const auto root = screen == Screen::files || screen == Screen::language ? Screen::settings : screen;
        return static_cast<int>(std::find(sections.begin(), sections.end(), root) - sections.begin());
    }

    void open(Screen next, bool advancing, float duration)
    {
        leaving = screen;
        screen = next;
        forward = advancing;
        rail_focus = false;
        elapsed = 0.0f;
        transition.start(duration);
    }

    void update(float dt, bool top_nav, float focus_spring)
    {
        transition.update(dt);
        press = std::max(0.0f, press - dt / 0.18f);
        const bool home_dim = screen == Screen::home ||
                              (top_nav && (screen == Screen::library || screen == Screen::settings));
        dim.target = home_dim ? 0.0f : 1.0f;
        dim.update(dt, 8.0f);
        rail_open.target = rail_focus ? 1.0f : 0.0f;
        rail_open.update(dt, 18.0f);
        const int current = section();
        for (int i = 0; i < count; ++i)
        {
            const auto index = static_cast<std::size_t>(i);
            highlight[index].target = rail_focus && rail_index == i ? 1.0f : 0.0f;
            highlight[index].update(dt, focus_spring);
            active[index].target = current == i ? 1.0f : 0.0f;
            active[index].update(dt, 14.0f);
        }
    }
};

} // namespace pe::ui
