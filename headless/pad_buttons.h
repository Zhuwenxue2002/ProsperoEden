// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include "button_mapping.h"
#include "ps5_pad.hpp"

namespace Eden {
// One per player. Keep the raw edges for shortcuts separate from the buttons
// available to the game, including when a poll brings no new samples.
class PadButtons {
public:
    enum class Grip : std::uint8_t { usual, sideways_left, sideways_right, upright_left, upright_right };
    enum class SpeedShortcut : unsigned { none, standard, slow, turbo };
    struct Actions {
        bool exit_hold_started = false;
        bool return_to_menu = false;
        bool hud_toggle = false;
        SpeedShortcut speed = SpeedShortcut::none;
    };
    struct State {
        std::array<bool, kGameButtons> game{};
        bool left{}, up{}, right{}, down{};
    };
    Actions Apply(const ps5::pad::Data& sample, unsigned touch_width, float trigger_threshold);
    // Advance the tap/hold timers once per poll. True if the game needs another update.
    bool FinishPoll();
    State Resolve(const ButtonMapping& mapping, Grip grip) const;
    bool Held(ps5::pad::ButtonMask mask) const { return (buttons & mask) != 0; }

private:
    ps5::pad::ButtonMask last_buttons{};
    ps5::pad::ButtonMask buttons{};
    bool touch_chord = false;
    bool select_held = false;
    unsigned touch_polls = 0;
    unsigned select_pulse = 0;
    bool touch_right = false; // latched until the release pulse ends
    std::uint64_t menu_started_us = 0;
    unsigned menu_samples = 0;
    bool menu_tracking = false;
    bool hud_held = false;
    bool hud_blocked = false;
};
} // namespace Eden
