// ProsperoEden - Launcher: a game's own settings by category (Library > Game settings > Video,
// Performance, Audio, Controls, System, Language) and the button mapping (Settings > Controls,
// or a game's own).
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pe/ui/launcher.hpp"
#include "pe/ui/setting_choices.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <future>
#include <iterator>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace pe::ui
{

using audio::Cue;

namespace
{

// Placed as the game settings dialog is (library.cpp): five rows show, the list scrolls.
constexpr Rect kDialog{550.0f, 180.0f, 820.0f, 720.0f};
constexpr float kRowsTop = 334.0f;
constexpr float kRowPitch = 96.0f;
constexpr float kRowHeight = 94.0f;
constexpr int kRowsShown = 5;
constexpr Rect kWindow{592.0f, kRowsTop, 736.0f, kRowPitch * (kRowsShown - 1) + kRowHeight};
constexpr float kHints = 848.0f;

enum Category : int
{
    category_video,
    category_performance,
    category_audio,
    category_controls,
    category_system,
    category_language,
};

// The clock the game sees, in minutes from the console's own: days and hours either way, the
// offsets games' time events are usually moved by. The list is fixed so no keyboard is needed.
constexpr int kRtcOffsetsMinutes[] = {-43200, -10080, -1440, -720, -360, -60, 0,
                                       60,     360,    720,   1440, 10080, 43200};
constexpr const char *kRtcOffsetNames[] = {"-30d", "-7d", "-1d", "-12h", "-6h", "-1h", "0",
                                           "+1h",  "+6h", "+12h", "+1d", "+7d", "+30d"};
static_assert(std::size(kRtcOffsetsMinutes) == std::size(kRtcOffsetNames));

// The game's buttons and the DualSense buttons, in the mapping's order (services.hpp). The game's
// are its own names; the stick presses and the DualSense's named buttons are translated.
constexpr const char *kGameButtonNames[kGameButtons] = {
    "A", "B", "X", "Y", "L", "R", "ZL", "ZR", "+", "-", TR("Left stick press"), TR("Right stick press")};
// The DualSense buttons as they are drawn, in the same order.
constexpr Pad kPadButtonMarks[kPadButtons] = {Pad::cross, Pad::circle, Pad::square, Pad::triangle, Pad::l1,
                                              Pad::r1,    Pad::l2,     Pad::r2,     Pad::l3,       Pad::r3,
                                              Pad::options, Pad::create, Pad::touchpad};
constexpr const char *kPadButtonNames[kPadButtons] = {
    TR("Cross"), TR("Circle"), TR("Square"), TR("Triangle"), "L1", "R1", "L2", "R2", "L3", "R3",
    TR("Options"), TR("Create"), TR("Touchpad")};

// The row's choice for a clock offset: its own step, or the nearest one when the saved value is
// not one of the menu's steps.
int offset_choice(int minutes)
{
    int best = 0;
    for (int i = 1; i < static_cast<int>(std::size(kRtcOffsetsMinutes)); ++i)
        if (std::abs(kRtcOffsetsMinutes[i] - minutes) < std::abs(kRtcOffsetsMinutes[best] - minutes)) best = i;
    return best;
}

// The library counts the same fields the menu edits, even when a build hides a row.
// Only the selected category needs labels, translated choices or a lookup in Services.
struct Field
{
    enum Kind { choice, performance, mapping, seed, clock };
    int GameSettings::*member = nullptr;
    Kind kind = choice;
    std::size_t index = 0;

    constexpr Field(int GameSettings::*field) : member(field) {}
    constexpr Field(Kind special, std::size_t slot = 0) : kind(special), index(slot) {}

    bool overridden(const GameSettings &game) const
    {
        if (kind == clock)
            return game.rtc_enabled;
        if (member == &GameSettings::rtc_offset_minutes)
            return game.rtc_offset_minutes != 0;
        return value(game) >= 0;
    }

    int value(const GameSettings &game) const
    {
        switch (kind)
        {
        case performance: return game.performance[index];
        case mapping: return game.own_mapping ? 0 : -1;
        case seed: return game.rng_seed >= 0 ? 0 : -1;
        case clock: return game.rtc_enabled ? 1 : 0;
        case choice:
            if (member == &GameSettings::volume)
                return game.volume < 0 ? -1 : game.volume / 10;
            if (member == &GameSettings::rtc_offset_minutes)
                return offset_choice(game.rtc_offset_minutes);
            return game.*member;
        }
        return -1;
    }

    GameSettings changed(GameSettings game, int next, const Preferences &prefs) const
    {
        switch (kind)
        {
        case performance:
            game.performance[index] = next;
            break;
        case mapping:
            if (!game.own_mapping && next >= 0)
                game.mapping = prefs.mapping;
            game.own_mapping = next >= 0;
            break;
        case seed:
            game.rng_seed = next < 0 ? -1 : std::max<std::int64_t>(game.rng_seed, 0);
            break;
        case clock:
            game.rtc_enabled = next == 1;
            break;
        case choice:
            if (member == &GameSettings::volume)
                game.volume = next < 0 ? -1 : next * 10;
            else if (member == &GameSettings::rtc_offset_minutes)
                game.rtc_offset_minutes = kRtcOffsetsMinutes[next];
            else
                game.*member = next;
            break;
        }
        return game;
    }

    // A custom clock always has an on/off state and an offset, never "follow Settings".
    bool inherits() const { return kind != clock && member != &GameSettings::rtc_offset_minutes; }
};

struct Choices
{
    std::string name;
    std::vector<std::string> values;
    std::string usual;
    bool locked = false;
};

struct Context
{
    const GameSettings &game;
    const Preferences &prefs;
    SettingsService &services;
    std::string (*hertz)(int);
    bool frame_gen_locked = false;

    int frame_gen_method() const
    {
        return game.frame_gen_method < 0 ? prefs.frame_gen_method : game.frame_gen_method;
    }
};

Choices indexed(std::string name, std::vector<std::string> values, int usual, bool locked = false)
{
    std::string label = pick(values, usual);
    return {std::move(name), std::move(values), std::move(label), locked};
}

Choices toggle(std::string name, bool usual, bool locked = false)
{
    return {std::move(name), {tr("Off"), tr("On")}, on_off(usual), locked};
}

Choices speeds(int row, const auto &values, int usual)
{
    std::vector<std::string> labels;
    for (int value : values)
        labels.push_back(speed_name(value));
    return indexed(performance_name(row), std::move(labels), usual);
}

struct GameOption
{
    Field field;
    Choices (*describe)(const Context &);
};

constexpr GameOption kVideo[] = {
    {&GameSettings::renderer, [](const Context &c) {
        return indexed(tr("Renderer"), {"OpenGL", "Vulkan"}, c.prefs.renderer);
    }},
    {&GameSettings::resolution, [](const Context &c) {
        auto result = indexed(tr("Resolution"), c.services.resolution_labels(), c.prefs.resolution);
        // Only the first word of "0.5x (faster, softer)" fits in the default label.
        result.usual = result.usual.substr(0, result.usual.find(' '));
        return result;
    }},
    {&GameSettings::filter, [](const Context &c) {
        return indexed(tr("Upscaling filter"), c.services.filter_labels(), c.prefs.filter);
    }},
    {&GameSettings::astc, [](const Context &c) {
        return indexed(tr("ASTC textures"), c.services.astc_labels(), c.prefs.astc);
    }},
    {&GameSettings::refresh, [](const Context &c) {
        return indexed(tr("Refresh rate"), {c.hertz(0), c.hertz(1)}, c.prefs.refresh);
    }},
    {&GameSettings::hud, [](const Context &c) { return toggle(tr("FPS overlay"), c.prefs.hud); }},
    {&GameSettings::hud_size, [](const Context &c) -> Choices {
        return {tr("Overlay size"), {tr("Regular"), tr("Medium"), tr("Large")},
                tr(kHudSizeNames[std::clamp(c.prefs.hud_size, 0, 2)])};
    }},
    {&GameSettings::hud_corner, [](const Context &c) -> Choices {
        return {tr("Overlay corner"), {tr("Top left"), tr("Top right"), tr("Bottom left"), tr("Bottom right")},
                tr(kHudCornerNames[std::clamp(c.prefs.hud_corner, 0, 3)])};
    }},
    {&GameSettings::post_processing, [](const Context &c) {
        return indexed(tr("Post-processing"), c.services.post_processing_labels(), c.prefs.post_processing);
    }},
    // The last four rows are hidden together on builds without frame generation.
    {&GameSettings::frame_gen, [](const Context &c) {
        return toggle(tr("Frame generation"), c.prefs.frame_gen, c.frame_gen_locked);
    }},
    {&GameSettings::frame_gen_method, [](const Context &c) {
        const auto end = std::end(kFrameGenMethodNames) - (c.services.lsfg4_state() != 0 ? 0 : 1);
        return indexed(tr("Frame gen method"), {std::begin(kFrameGenMethodNames), end},
                       c.prefs.frame_gen_method);
    }},
    {&GameSettings::frame_gen_target, [](const Context &c) {
        std::vector<std::string> frames;
        for (int i = 0; i < static_cast<int>(std::size(kFrameGenTargetNames)); ++i)
            frames.push_back(frame_target_name(i));
        return indexed(tr("Frame gen target"), std::move(frames), c.prefs.frame_gen_target, c.frame_gen_locked);
    }},
    {&GameSettings::frame_gen_multiplier, [](const Context &c) {
        return indexed(tr("Frame gen multiplier"),
                       {std::begin(kFrameGenMultiplierNames), std::end(kFrameGenMultiplierNames)},
                       c.prefs.frame_gen_multiplier, c.frame_gen_locked);
    }},
};

constexpr int kSpeedLimitRow = static_cast<int>(std::size(kPerformanceFields));
template <std::size_t I>
constexpr GameOption performance_switch()
{
    return {{Field::performance, I}, [](const Context &c) {
        return toggle(performance_name(I), c.prefs.*kPerformanceFields[I]);
    }};
}

template <std::size_t... I>
constexpr auto performance_options(std::index_sequence<I...>)
{
    return std::to_array<GameOption>({
        performance_switch<I>()...,
        {&GameSettings::speed_limit, [](const Context &c) {
            return speeds(kSpeedLimitRow, kSpeedLimitPercents, c.prefs.speed_limit);
        }},
        {&GameSettings::slow_speed, [](const Context &c) {
            return speeds(kSpeedLimitRow + 1, kSlowSpeedPercents, c.prefs.slow_speed);
        }},
        {&GameSettings::turbo_speed, [](const Context &c) {
            return speeds(kSpeedLimitRow + 2, kTurboSpeedPercents, c.prefs.turbo_speed);
        }},
    });
}
constexpr auto kPerformance = performance_options(std::make_index_sequence<std::size(kPerformanceFields)>{});

constexpr GameOption kAudio[] = {
    {&GameSettings::volume, [](const Context &c) -> Choices {
        std::vector<std::string> levels;
        for (int level = 0; level <= 100; level += 10)
            levels.push_back(percent(level));
        return {tr("Game volume"), std::move(levels), percent(c.prefs.volume)};
    }},
    {&GameSettings::mute, [](const Context &c) { return toggle(tr("Mute"), c.prefs.mute); }},
};
constexpr GameOption kControls[] = {
    {&GameSettings::vibration, [](const Context &c) { return toggle(tr("Vibration"), c.prefs.vibration); }},
    {Field::mapping, [](const Context &c) -> Choices {
        const auto *usual = c.prefs.mapping == kDefaultMapping ? tr("As usual") : tr("Changed");
        return {tr("Button mapping"), {tr("This game")}, usual};
    }},
    {&GameSettings::controller, [](const Context &) -> Choices {
        return {tr("Controller type"), {tr("Pro Controller"), tr("Handheld"), tr("Dual Joy-Cons"),
                                        tr("Left Joy-Con"), tr("Right Joy-Con")}, tr("Automatic")};
    }},
};
constexpr GameOption kSystem[] = {
    {Field::seed, [](const Context &c) -> Choices {
        return {tr("RNG seed"), {std::to_string(std::max<std::int64_t>(c.game.rng_seed, 0))}, tr("Random")};
    }},
    {Field::clock, [](const Context &) { return toggle(tr("Custom RTC"), false); }},
    {&GameSettings::rtc_offset_minutes, [](const Context &) -> Choices {
        return {tr("Time offset"), {std::begin(kRtcOffsetNames), std::end(kRtcOffsetNames)}, "0"};
    }},
};
constexpr GameOption kLanguage[] = {
    {&GameSettings::language, [](const Context &c) {
        return indexed(tr("Language"), c.services.language_labels(), c.prefs.language);
    }},
};

using Options = std::span<const GameOption>;

constexpr Options kCategories[] = {kVideo, kPerformance, kAudio, kControls, kSystem, kLanguage};

// Build availability only affects the visible rows. A hidden override still counts.
Options visible_options(int category, Context &context)
{
    Options rows = kCategories[category];
    if (category != category_video)
        return rows;
    auto &services = context.services;
    if (services.frame_gen_state() == 0 && services.mihawkgen_state() == 0)
    {
        const auto first = std::find_if(rows.begin(), rows.end(), [](const GameOption &row) {
            return row.field.member == &GameSettings::frame_gen;
        });
        return rows.first(static_cast<std::size_t>(first - rows.begin()));
    }
    context.frame_gen_locked = !frame_gen_available(services, context.frame_gen_method());
    return rows;
}

int overrides(const GameSettings &game, Options rows)
{
    return static_cast<int>(std::count_if(rows.begin(), rows.end(), [&](const GameOption &row) {
        return row.field.overridden(game);
    }));
}

} // namespace

int Launcher::game_changes(const GameSettings &game)
{
    static_assert(std::size(kCategories) == kGameOptionCategories);
    int total = 0;
    for (const auto rows : kCategories)
        total += overrides(game, rows);
    // The library summary has always omitted the method, even though Video counts it.
    return total - (game.frame_gen_method >= 0);
}

int Launcher::game_overrides(int category) const
{
    return overrides(game_.settings, kCategories[category]);
}

void Launcher::open_game_options(int category)
{
    game_.category = std::clamp(category, 0, kGameOptionCategories - 1);
    game_.options.visible = layout::kPaneRows;
    game_.options.pitch = layout::kPanePitch;
    Context context{game_.settings, prefs_, services_, hertz};
    game_.options.reset(static_cast<int>(visible_options(game_.category, context).size()), 0);
    options_.row = 0;
    dialogs_.show(Modal::game_options);
    message_.clear();
    cue(Cue::open);
}

void Launcher::edit_seed()
{
    game_.seed_stop = false;
    try
    {
        game_.seed_edit = std::async(std::launch::async, [this, current = game_.settings.rng_seed] {
            return services_.ask_seed(current, game_.seed_stop);
        });
    }
    catch (const std::exception &)
    {
        say(tr("The keyboard could not be opened."), true);
        cue(Cue::error);
    }
}

void Launcher::update_game_options()
{
    if (!game_.seed_edit.valid() || game_.seed_edit.wait_for(std::chrono::seconds{0}) != std::future_status::ready)
        return;
    std::optional<std::int64_t> answer;
    try
    {
        answer = game_.seed_edit.get();
    }
    catch (const std::exception &)
    {
        say(tr("The keyboard could not be opened."), true);
        cue(Cue::error);
        return;
    }
    // Cancelled, or the dialog it was for is gone.
    if (!answer || game_.seed_stop || dialogs_.active() != Modal::game_options || game_.category != category_system ||
        library_.games.empty())
        return;
    if (*answer < 0)
    {
        say(tr("Enter a number between 0 and 4294967295."), true);
        cue(Cue::error);
        return;
    }
    GameSettings next = game_.settings;
    next.rng_seed = *answer;
    report_game_save(game_.save(services_, library_.selected().title_id, next));
}

bool GamePage::save(SettingsService &service, std::uint64_t title_id, const GameSettings &next)
{
    if (!service.set_game_settings(title_id, next))
        return false;
    settings = next;
    return true;
}

void GamePage::close_keyboard()
{
    seed_stop = true;
    if (seed_edit.valid())
        seed_edit.wait();
}

void GamePage::update(float dt, bool in_pane)
{
    pane.target = in_pane ? 1.0f : 0.0f;
    pane.update(dt, 18.0f);
    rows.update(dt);
    mod_rows.update(dt);
    cheat_rows.update(dt);
    options.update(dt);
}

void Launcher::press_game_options(Key key)
{
    // The keyboard is open: Circle takes it away, nothing else is for this dialog.
    if (game_.seed_edit.valid())
    {
        if (key == Key::circle)
            game_.seed_stop = true;
        return;
    }
    Context context{game_.settings, prefs_, services_, hertz};
    const bool fixed = game_.category == category_video && fixed_frame_gen(context.frame_gen_method()) &&
                       game_.options.count == static_cast<int>(std::size(kVideo));
    switch (key)
    {
    case Key::circle:
        // Back to the game's settings, on this category's row.
        dialogs_.show(Modal::game);
        options_.row = game_.rows.selected;
        message_.clear();
        cue(Cue::back);
        return;
    case Key::up:
    case Key::down:
        if (game_.options.move(key == Key::down ? 1 : -1, fixed ? 2 : 0))
        {
            options_.row = game_.options.selected;
            message_.clear();
            cue(Cue::focus);
        }
        return;
    case Key::left:
    case Key::right:
    case Key::cross:
        break;
    default:
        return;
    }
    const Options rows = visible_options(game_.category, context);
    const int row = std::clamp(game_.options.selected, 0, static_cast<int>(rows.size()) - 1);
    const auto &option = rows[static_cast<std::size_t>(row)];
    const Field field = option.field;
    if (fixed && (field.member == &GameSettings::frame_gen_target || field.member == &GameSettings::frame_gen_multiplier))
        return;
    if (key == Key::cross)
    {
        switch (option_action())
        {
        case OptionAction::mapping: return open_mapping(MappingTarget::game);
        case OptionAction::seed: return edit_seed();
        case OptionAction::change: break;
        }
    }
    const Choices choices = option.describe(context);
    if (choices.locked)
    {
        if (context.frame_gen_method() == 2)
            say(frame_gen_unavailable(2), true);
        else
            say(context.frame_gen_method() == 1 ? tr("Frame generation needs MihawkGen weights (network.fgw).")
                : tr("Frame generation needs Lossless.dll, from Lossless Scaling, in the lossless folder."), true);
        cue(Cue::error);
        return;
    }
    const int first = field.inherits() ? -1 : 0;
    const int count = static_cast<int>(choices.values.size()) - first;
    const int step = key == Key::left ? -1 : 1;
    const int next = first + (field.value(game_.settings) - first + step + count) % count;
    const bool saved = game_.save(services_, library_.selected().title_id, field.changed(game_.settings, next, prefs_));
    if (saved && field.member == &GameSettings::frame_gen_method && fixed_frame_gen(context.frame_gen_method()))
        game_.options.reveal_below(2);
    // 120 Hz is a request: the display has the last word.
    const bool fast = saved && field.member == &GameSettings::refresh &&
                      (game_.settings.refresh >= 0 ? game_.settings.refresh : prefs_.refresh) == 1;
    // Held decoded, these textures take four times the memory they take compressed.
    const bool full = saved && field.member == &GameSettings::astc &&
                      (game_.settings.astc >= 0 ? game_.settings.astc : prefs_.astc) == 1;
    const bool rtc_off = saved && field.member == &GameSettings::rtc_offset_minutes && !game_.settings.rtc_enabled;
    say(rtc_off ? tr("Saved. Turn Custom RTC on to use it.") :
        fast ? tr("Saved. A display that cannot show 120 Hz stays at 60 Hz.") :
        full ? tr("Saved. Full quality uses four times the graphics memory for these textures and can run out "
                  "above 1x.") :
        saved ? tr("Saved for this game. Applies on next launch.") : tr("Could not save. Please try again."),
        !saved);
    cue(saved ? Cue::toggle : Cue::error);
}

Launcher::OptionAction Launcher::option_action() const
{
    const Field &field = kCategories[game_.category][static_cast<std::size_t>(game_.options.selected)].field;
    if (field.kind == Field::mapping && game_.settings.own_mapping)
        return OptionAction::mapping;
    if (field.kind == Field::seed)
        return OptionAction::seed;
    return OptionAction::change;
}

std::string Launcher::option_about(int category, int row) const
{
    // The Performance switches and the speed limit each say what they do (settings.cpp).
    if (category == category_performance)
        return tr(performance_about(row));
    return {};
}

void Launcher::draw_option_pane(Canvas &c, const Rect &pane, int category, bool active)
{
    gfx::DrawList &list = c.list;
    const Theme &t = th();
    Context context{game_.settings, prefs_, services_, hertz};
    const Options rows = visible_options(category, context);
    const float pitch = layout::kPanePitch;
    const float height = layout::kPaneRow;
    const int count = static_cast<int>(rows.size());
    // The rows as they are while the focus is on the kinds; the list's own place once it is here.
    const float scroll = active ? game_.options.scroll() : 0.0f;
    const int first = active ? game_.options.first_row() : 0;
    const int last = std::min(count, active ? game_.options.last_row() + 1 : layout::kPaneRows) - 1;
    list.push_opacity(active ? 1.0f : 0.72f);
    list.push_clip({pane.x - 24.0f, pane.y - 8.0f, pane.w + 48.0f, pitch * (layout::kPaneRows - 1) + height + 16.0f});
    const auto row_top = [&](int row) { return pane.y + static_cast<float>(row) * pitch - scroll; };
    for (int row = first; row <= last; ++row)
    {
        list.push_opacity(active ? game_.options.row_alpha(row, height) : 1.0f);
        plate_rest(c, row_plate(), {pane.x, row_top(row), pane.w, height});
        list.pop_opacity();
    }
    if (active)
        plate_focus(c, row_plate(), {pane.x, pane.y + game_.options.cursor() - scroll, pane.w, height}, 1.0f);
    for (int row = first; row <= last; ++row)
    {
        const auto &definition = rows[static_cast<std::size_t>(row)];
        const Choices option = definition.describe(context);
        const bool target = definition.field.member == &GameSettings::frame_gen_target;
        const bool fixed = fixed_frame_gen(context.frame_gen_method()) &&
                           (target || definition.field.member == &GameSettings::frame_gen_multiplier);
        const int selected = fixed ? -1 : definition.field.value(game_.settings);
        const float top = row_top(row);
        const bool focused = active && row == game_.options.selected;
        list.push_opacity(active ? game_.options.row_alpha(row, height) : 1.0f);
        // The game's own choice, or "Default (what Settings has)".
        const std::string value = fixed ? (target ? tr("Off") : kFrameGenMultiplierNames[0]) :
            option.locked ? frame_gen_unavailable(context.frame_gen_method()) :
            selected >= 0 ? pick(option.values, selected) : fill(tr("Default ({0})"), {option.usual});
        if (fixed || option.locked)
            list.push_opacity(0.38f);
        const float taken = chooser(c, value, pane.x + pane.w - 24.0f, baseline(top, height, t.size_text),
                                    focused ? 1.0f : 0.0f, selected >= 0 ? t.accent : t.meta);
        // A dot before the name of what the game has of its own.
        const float lead = selected >= 0 ? 22.0f : 0.0f;
        if (selected >= 0)
            list.circle(pane.x + 34.0f, top + height * 0.5f, 4.0f, t.accent);
        text_shrink(c, option.name, pane.x + 28.0f + lead, baseline(top, height, t.size_text), t.size_text,
                    focused ? t.title : t.value, pane.w - 28.0f - lead - 24.0f - taken - 28.0f);
        if (fixed || option.locked)
            list.pop_opacity();
        list.pop_opacity();
    }
    list.pop_clip();
    if (active)
        scrollbar(c, game_.options, pane.x + pane.w + 14.0f, pane.y, pitch * (layout::kPaneRows - 1) + height);
    list.pop_opacity();
}

// ---------------------------------------------------------------- the button mapping

void MappingPage::open(MappingTarget selected)
{
    target = selected;
    rows.visible = kRowsShown;
    rows.pitch = kRowPitch;
    rows.reset(target == MappingTarget::menu ? kMenuActions : kGameButtons, 0);
}

void Launcher::open_mapping(MappingTarget target)
{
    mapping_.open(target);
    dialogs_.show(Modal::mapping);
    message_.clear();
    cue(Cue::open);
}

void Launcher::press_mapping(Key key)
{
    const bool menu = mapping_.target == MappingTarget::menu;
    const bool for_game = mapping_.target == MappingTarget::game;
    switch (key)
    {
    case Key::circle:
        if (for_game)
        {
            dialogs_.show(Modal::game_options);
            options_.row = game_.options.selected;
        }
        else
        {
            dialogs_.show(Modal::controls);
            options_.row = menu ? kControlMenuKeys : kControlMapping;
            options_.cursor.snap(options_.row_top(Modal::controls, options_.row));
        }
        message_.clear();
        cue(Cue::back);
        return;
    case Key::up:
    case Key::down:
        if (mapping_.rows.move(key == Key::down ? 1 : -1))
        {
            message_.clear();
            cue(Cue::focus);
        }
        return;
    case Key::square:
    case Key::left:
    case Key::right:
    case Key::cross:
        break;
    default:
        return;
    }

    // Square resets the whole mapping. Otherwise cycle only the selected row and swap
    // its old button with the row that held the new one.
    const auto change = [&](const auto &binding, const auto &defaults, int buttons, auto assign)
    {
        if (key == Key::square)
            return defaults;
        const int row = std::clamp(mapping_.rows.selected, 0, static_cast<int>(binding.size()) - 1);
        const int step = key == Key::left ? -1 : 1;
        const int pad = (binding[static_cast<std::size_t>(row)] + step + buttons) % buttons;
        return assign(binding, row, pad);
    };
    if (for_game)
    {
        GameSettings next = game_.settings;
        next.own_mapping = true;
        next.mapping = change(next.mapping, kDefaultMapping, kPadButtons, assign_button);
        return report_game_save(game_.save(services_, library_.selected().title_id, next));
    }

    const Preferences before = prefs_;
    if (menu)
        prefs_.menu_bind = change(prefs_.menu_bind, kDefaultMenuBinding, kMenuActions, assign_menu);
    else
        prefs_.mapping = change(prefs_.mapping, kDefaultMapping, kPadButtons, assign_button);
    const bool saved = save_preferences();
    if (!saved)
        prefs_ = before;
    cue(saved ? Cue::toggle : Cue::error);
}

void Launcher::draw_mapping(Canvas &c, float open)
{
    static constexpr const char *kMenuActionNames[kMenuActions] = {
        TR("Select"), TR("Back"), TR("Secondary"), TR("Game settings")};
    const bool menu = mapping_.target == MappingTarget::menu;
    const bool for_game = mapping_.target == MappingTarget::game;
    const ButtonMapping &mapping = for_game ? game_.settings.mapping : prefs_.mapping;
    const char *const *names = menu ? kMenuActionNames : kGameButtonNames;
    const int buttons = menu ? kMenuActions : kPadButtons;
    gfx::DrawList &list = c.list;
    list.push_opacity(open);
    list.push_transform(1.0f - 0.03f * (1.0f - open) * motion(), 960.0f, 540.0f, 0.0f,
                        (1.0f - open) * 26.0f * motion());
    glass(c, kDialog, th().radius_panel, th().panel.with_alpha(0.97f), th().panel_edge.with_alpha(0.66f), 1.6f);
    text_shrink(c, menu ? tr("Menu keybinds") : tr("Button mapping"), 592.0f,
                baseline(218.0f, 62.0f, th().size_display), th().size_display, th().title, 736.0f);
    const std::string caption = menu ? tr("Which face button does what in the menu.") :
        for_game && !library_.games.empty() ? library_.selected().name :
                                      tr("For every controller. A game can have its own.");
    text_fit(c, caption, 592.0f, baseline(291.0f, 32.0f, th().size_small), th().size_small, th().copy, 736.0f);

    list.push_clip({kWindow.x - 24.0f, kWindow.y - 6.0f, kWindow.w + 48.0f, kWindow.h + 12.0f});
    const auto row_top = [&](int row)
    { return kRowsTop + static_cast<float>(row) * kRowPitch - mapping_.rows.scroll(); };
    for (int row = mapping_.rows.first_row(); row <= mapping_.rows.last_row(); ++row)
    {
        list.push_opacity(mapping_.rows.row_alpha(row, kRowHeight));
        plate_rest(c, row_plate(), {592.0f, row_top(row), 736.0f, kRowHeight});
        list.pop_opacity();
    }
    plate_focus(c, row_plate(), {592.0f, kRowsTop + mapping_.rows.cursor() - mapping_.rows.scroll(), 736.0f, kRowHeight},
                1.0f);
    for (int row = mapping_.rows.first_row(); row <= mapping_.rows.last_row(); ++row)
    {
        const float top = row_top(row);
        const auto index = static_cast<std::size_t>(row);
        const int pad = menu ? prefs_.menu_bind[index] : mapping[index];
        const bool usual = pad == (menu ? kDefaultMenuBinding[index] : kDefaultMapping[index]);
        const int button = std::clamp(pad, 0, buttons - 1);
        list.push_opacity(mapping_.rows.row_alpha(row, kRowHeight));
        const float taken = chooser(c, tr(kPadButtonNames[button]), 1296.0f,
                                    baseline(top, kRowHeight, th().size_text),
                                    row == mapping_.rows.selected ? 1.0f : 0.0f,
                                    usual ? th().accent_pale : th().accent);
        const Pad mark = kPadButtonMarks[button];
        const float mark_width = pad_width(mark, 32.0f);
        draw_pad(c, mark, 1296.0f - taken - 16.0f - mark_width, top + kRowHeight * 0.5f, 32.0f);
        text_shrink(c, tr(names[row]), 628.0f, baseline(top, kRowHeight, th().size_text),
                    th().size_text, th().value, 664.0f - taken - 16.0f - mark_width - 28.0f);
        list.pop_opacity();
    }
    list.pop_clip();
    scrollbar(c, mapping_.rows, 1340.0f, kWindow.y, kWindow.h);

    if (!message_.empty())
    {
        notice_block(c, message_, 592.0f, kHints - 6.0f, th().size_small, 26.0f,
                     message_warning_ ? th().warning : th().accent_pale, 736.0f, 2, message_warning_);
    }
    else
    {
        static constexpr Hint kHintsRow[] = {{Pad::updown, TR("Select")},
                                             {Pad::leftright, TR("Change")},
                                             {Pad::square, TR("Reset")},
                                             {Pad::circle, TR("Back")}};
        draw_menu_hints(c, kHintsRow, 4, 592.0f, kHints, th().copy, 736.0f);
    }
    list.pop_transform();
    list.pop_opacity();
}

} // namespace pe::ui
