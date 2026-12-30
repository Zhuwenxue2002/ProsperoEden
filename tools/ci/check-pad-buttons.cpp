// SPDX-License-Identifier: GPL-3.0-or-later
#include "pad_buttons.h"
#include <cassert>
#include <cstdio>

void CheckPadButtons() {
    using namespace Eden;
    using namespace ps5::pad;
    using Grip = PadButtons::Grip;
    using Speed = PadButtons::SpeedShortcut;
    PadButtons pad;
    auto data = neutral_data();
    data.connected = 1;
    const auto apply = [&](ButtonMask mask, std::uint64_t time = 0) {
        data.buttons = mask;
        data.timestamp_us = time;
        return pad.Apply(data, 1920, 0.5f);
    };
    const auto read = [&](Grip grip = Grip::usual, const ButtonMapping& mapping = kDefaultMapping) {
        return pad.Resolve(mapping, grip);
    };

    // Neither the release nor an empty poll reintroduces a consumed shortcut.
    const auto plus_l1 = Assign(kDefaultMapping, game_plus, pad_l1);
    const auto plus_r1 = Assign(kDefaultMapping, game_plus, pad_r1);
    constexpr auto menu = kButtonTouchPad | kButtonL1, hud = kButtonTouchPad | kButtonR1;
    assert(apply(menu, 100).exit_hold_started);
    assert(!apply(menu, 950100).return_to_menu);
    assert(!pad.FinishPoll() && !read(Grip::upright_left, plus_l1).game[game_minus]);
    assert(!pad.Held(kButtonL1) && !read(Grip::usual, plus_l1).game[game_plus]);
    assert(!apply(0).return_to_menu && !read().game[game_minus]);
    assert(apply(hud | kButtonUp).speed == Speed::none);
    assert(read().up && !pad.Held(kButtonR1) && !read(Grip::usual, plus_r1).game[game_plus]);
    assert(apply(0).hud_toggle && !apply(0).hud_toggle);
    assert(apply(menu | hud, 10).exit_hold_started);
    assert(!apply(menu | hud, 1000009).return_to_menu);
    assert(apply(menu | hud, 1000010).return_to_menu);
    assert(!apply(menu | hud, 1000020).return_to_menu && !apply(0).hud_toggle);
    for (int i = 0; i < 249; ++i) assert(!apply(menu).return_to_menu);
    assert(apply(menu).return_to_menu);
    apply(0);
    assert(apply(kButtonTouchPad | kButtonUp).speed == Speed::turbo && !read().up);
    assert(apply(kButtonTouchPad | kButtonUp).speed == Speed::none);
    assert(apply(kButtonTouchPad | kButtonDown).speed == Speed::slow && !read().down);
    assert(apply(kButtonTouchPad | kButtonLeft).speed == Speed::standard && !read().left);
    apply(0);

    // Holding an analog trigger through the entire tap must keep Plus down.
    data.triggers.l2 = 128;
    const auto plus_l2 = Assign(kDefaultMapping, game_plus, pad_l2);
    const auto touch_a = Assign(plus_l2, game_a, pad_touchpad);
    apply(kButtonTouchPad);
    assert(!read(Grip::upright_left, touch_a).right && !pad.FinishPoll());
    apply(0);
    for (int i = 0; i < 25; ++i) {
        assert(!pad.FinishPoll());
        const auto state = read(Grip::upright_left, touch_a);
        assert(state.right && state.game[game_plus] && state.game[game_minus]);
    }
    assert(pad.FinishPoll());
    assert(!read(Grip::upright_left, touch_a).right && read(Grip::usual, plus_l2).game[game_plus]);
    data.triggers.l2 = 127;
    apply(0);
    assert(!read(Grip::usual, plus_l2).game[game_plus]);
    apply(kButtonL2);
    assert(read(Grip::usual, plus_l2).game[game_plus]);
    apply(kButtonCreate);
    assert(read().game[game_minus] && read(Grip::upright_left, touch_a).right);
    const auto create_b = Assign(kDefaultMapping, game_b, pad_create);
    assert(read(Grip::usual, create_b).game[game_b] && !read(Grip::usual, create_b).game[game_minus]);

    // Right click stays bound to Plus, even if the finger moves. Disconnect
    // or interception cannot introduce a tap or leave a previous press held.
    data.touch.count = 1;
    data.touch.points[0].x = 960;
    assert(!apply(menu).exit_hold_started && pad.Held(kButtonL1));
    data.touch.points[0].x = 0;
    apply(kButtonTouchPad);
    for (int i = 0; i < 59; ++i) assert(!pad.FinishPoll());
    assert(pad.FinishPoll() && read().game[game_plus] && !read().game[game_minus]);
    apply(0);
    assert(!read().game[game_plus]);
    apply(hud);
    assert(!apply(kButtonIntercepted | kButtonCircle).hud_toggle && !read().game[game_a]);
    apply(kButtonTouchPad);
    data.connected = 0;
    apply(0);
    assert(!read().game[game_minus]);
    data.connected = 1;

    apply(kButtonTriangle | kButtonR1 | kButtonR2 | kButtonR3 | kButtonOptions);
    const auto left = read(Grip::upright_left);
    assert(left.up && left.game[game_l] && left.game[game_zl] &&
           left.game[game_left_stick] && left.game[game_minus]);
    assert(read(Grip::sideways_left).right && read(Grip::sideways_right).game[game_y]);
    apply(kButtonLeft | kButtonL1 | kButtonL2 | kButtonL3 | kButtonCreate);
    const auto right = read(Grip::upright_right);
    assert(right.game[game_r] && right.game[game_zr] && right.game[game_right_stick] && right.game[game_plus]);
    assert(read(Grip::sideways_left).up && !read(Grip::sideways_left).left);
    assert(read(Grip::sideways_right).game[game_b] && read().left);
    std::puts("Pad buttons: shortcuts, trigger holds, touch pulses, remapping and Joy-Con grips PASS");
}
