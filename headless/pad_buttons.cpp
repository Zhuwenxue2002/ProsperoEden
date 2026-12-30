// SPDX-License-Identifier: GPL-3.0-or-later
#include "pad_buttons.h"

namespace Eden {
namespace {
// The touchpad is a game button (the guest's Minus unless the mapping says otherwise) as well as
// the shortcut key. So that a shortcut never reaches the game as a press, a tap presses the button
// when the touchpad is released (for about 100 ms), and a press held this long (about a quarter of
// a second) holds it.
constexpr unsigned kSelectTapPolls = 25;
constexpr unsigned kSelectHoldPolls = 60;
// Touchpad + L1 leaves only after this hold; a short press is a game input combination or a miss.
constexpr std::uint64_t kExitHoldUs = 1'000'000;
// A controller that sends no sample timestamps is counted instead: about a second of samples.
constexpr unsigned kExitHoldSamples = 250;
} // namespace

PadButtons::Actions PadButtons::Apply(const ps5::pad::Data& sample, unsigned touch_width,
                                     float trigger_threshold) {
    using namespace ps5::pad;
    if (!is_usable(sample)) {
        // Losing the controller cancels a shortcut or tap without firing it.
        *this = {};
        return {};
    }
    Actions actions;
    const auto pressed = sample.buttons;
    // Latch the click side before checking shortcuts, including simultaneous presses.
    const bool touch = (pressed & kButtonTouchPad) != 0;
    const bool touched = (last_buttons & kButtonTouchPad) != 0;
    if (touch && !touched) {
        touch_chord = false;
        touch_polls = 0;
        select_pulse = 0;
        hud_blocked = false;  // a new press may toggle the overlay again
        touch_right = touch_width > 0 && sample.touch.count == 1 &&
            sample.touch.points[0].x < touch_width &&
            sample.touch.points[0].x >= touch_width / 2;
    }
    // Only the Select (left) side owns shortcuts; the right side remains game input.
    constexpr ButtonMask menu_chord = kButtonTouchPad | kButtonL1;
    constexpr ButtonMask hud_chord = kButtonTouchPad | kButtonR1;
    // Speed modes: D-pad up is faster, down slower, left back to the standard speed. The same
    // touchpad press keeps them out of the game's input.
    constexpr ButtonMask turbo_chord = kButtonTouchPad | kButtonUp;
    constexpr ButtonMask slow_chord = kButtonTouchPad | kButtonDown;
    constexpr ButtonMask standard_chord = kButtonTouchPad | kButtonLeft;
    const bool menu = !touch_right && (pressed & menu_chord) == menu_chord;
    // The overlay's chord is acted on when it is let go (below), not when it goes down.
    const bool hud = !touch_right && (pressed & hud_chord) == hud_chord;
    // A speed chord is read only when no other shortcut chord matched: with R1 held for the
    // HUD, a D-pad press is not also a Turbo request. One speed chord at a time, too.
    const bool turbo = !menu && !hud && !touch_right && (pressed & turbo_chord) == turbo_chord;
    const bool slow = !menu && !hud && !turbo && !touch_right && (pressed & slow_chord) == slow_chord;
    const bool standard = !menu && !hud && !turbo && !slow && !touch_right &&
                          (pressed & standard_chord) == standard_chord;
    // Exit: the chord must be held for a second, so a game's own L1 + touchpad input does not
    // end the session by accident. A release before then cancels it. The hold is measured on
    // the samples' own clock: a poll hands over a batch of samples taken earlier, so the time
    // the batch is processed would overstate it and a press let go at 950 ms could leave.
    const bool menu_edge = menu && (last_buttons & menu_chord) != menu_chord;
    if (menu_edge) {
        menu_started_us = sample.timestamp_us;
        menu_samples = 0;
        menu_tracking = true;
        // This press leaves the game; it is not also the overlay's.
        hud_blocked = true;
        actions.exit_hold_started = true;
    }
    if (menu && menu_tracking) {
        bool held = false;
        if (sample.timestamp_us != 0 && menu_started_us != 0 &&
            sample.timestamp_us >= menu_started_us) {
            held = sample.timestamp_us - menu_started_us >= kExitHoldUs;
        } else {
            // A controller that sends no timestamps (the development input) is counted instead.
            held = ++menu_samples >= kExitHoldSamples;
        }
        if (held) {
            actions.return_to_menu = true;
            menu_tracking = false;
        }
    }
    if (!menu) {
        // Let go before the second: the press does not leave the game, so the overlay may
        // still have it. A completed exit keeps it blocked until the next press.
        if (menu_tracking) hud_blocked = false;
        menu_tracking = false;
    }
    // One chord has one meaning, and the release is the last word: a three-key press that ends
    // the game has blocked the overlay by then, instead of also rewriting its setting.
    if (hud_held && !hud && !hud_blocked) actions.hud_toggle = true;
    hud_held = hud;
    if (turbo && (last_buttons & turbo_chord) != turbo_chord)
        actions.speed = SpeedShortcut::turbo;
    if (slow && (last_buttons & slow_chord) != slow_chord)
        actions.speed = SpeedShortcut::slow;
    if (standard && (last_buttons & standard_chord) != standard_chord)
        actions.speed = SpeedShortcut::standard;
    // Only the buttons of the chord that matched are taken from the game: a HUD press must not
    // also swallow a D-pad press the game is using.
    ButtonMask shortcut_buttons = 0;
    if (menu) shortcut_buttons |= menu_chord;
    if (hud) shortcut_buttons |= hud_chord;
    if (turbo) shortcut_buttons |= turbo_chord;
    if (slow) shortcut_buttons |= slow_chord;
    if (standard) shortcut_buttons |= standard_chord;
    if (shortcut_buttons) {
        touch_chord = true;
        select_held = false;
    }
    if (!touch && touched) {
        if (!touch_chord && !select_held) select_pulse = kSelectTapPolls + 1;
        select_held = false;
    }
    last_buttons = pressed;
    buttons = pressed & ~(shortcut_buttons | kButtonTouchPad);
    if (sample.triggers.l2 / 255.0f >= trigger_threshold) buttons |= kButtonL2;
    if (sample.triggers.r2 / 255.0f >= trigger_threshold) buttons |= kButtonR2;
    return actions;
}

bool PadButtons::FinishPoll() {
    if ((last_buttons & ps5::pad::kButtonTouchPad) != 0 && !touch_chord && !select_held &&
        ++touch_polls >= kSelectHoldPolls) {
        select_held = true;
        return true;
    }
    return select_pulse > 0 && --select_pulse == 0;
}

PadButtons::State PadButtons::Resolve(const ButtonMapping& mapping, Grip grip) const {
    using namespace ps5::pad;
    // In PadButton order. The touchpad bit is synthesized only after shortcuts.
    static constexpr ButtonMask kPad[kPadButtons] = {
        kButtonCross, kButtonCircle, kButtonSquare, kButtonTriangle, kButtonL1, kButtonR1, kButtonL2,
        kButtonR2, kButtonL3, kButtonR3, kButtonOptions, kButtonCreate, kButtonTouchPad};
    const bool click = select_held || select_pulse > 0;
    ButtonMask mapped = buttons;
    if ((click && !touch_right) || (Held(kButtonCreate) && MappedTo(mapping, pad_create) < 0))
        mapped |= kButtonTouchPad;
    State state;
    auto& game = state.game;
    for (int i = 0; i < kGameButtons; ++i)
        game[i] = (mapped & kPad[mapping[i]]) != 0;
    if (click && touch_right) game[game_plus] = true;

    state.left = Held(kButtonLeft);
    state.up = Held(kButtonUp);
    state.right = Held(kButtonRight);
    state.down = Held(kButtonDown);
    if (grip == Grip::upright_left || grip == Grip::upright_right) {
        // An upright Joy-Con only has one of each pair. The left one's
        // arrows are its four face buttons. The physical arrows move the stick.
        const bool left = grip == Grip::upright_left;
        if (left) {
            state.left = game[game_y];
            state.up = game[game_x];
            state.right = game[game_a];
            state.down = game[game_b];
        }
        game[left ? game_l : game_r] = game[game_l] || game[game_r];
        game[left ? game_zl : game_zr] = game[game_zl] || game[game_zr];
        game[left ? game_minus : game_plus] = game[game_minus] || game[game_plus];
        game[left ? game_left_stick : game_right_stick] = game[game_left_stick] || game[game_right_stick];
    } else if (grip == Grip::sideways_left) {
        // Sideways, rotate the physical positions by a quarter turn. An
        // arrow and the corresponding shape both press the same button.
        state.right = Held(kButtonUp | kButtonTriangle);
        state.down = Held(kButtonRight | kButtonCircle);
        state.left = Held(kButtonDown | kButtonCross);
        state.up = Held(kButtonLeft | kButtonSquare);
    } else if (grip == Grip::sideways_right) {
        game[game_y] = Held(kButtonUp | kButtonTriangle);
        game[game_x] = Held(kButtonRight | kButtonCircle);
        game[game_a] = Held(kButtonDown | kButtonCross);
        game[game_b] = Held(kButtonLeft | kButtonSquare);
    }
    return state;
}
} // namespace Eden
