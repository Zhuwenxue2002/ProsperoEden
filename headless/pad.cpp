// SPDX-License-Identifier: GPL-3.0-or-later
#include "devices.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
import common;
#include "common/logging.h"
#include "gameplay_test.h"
#include "input_common/input_poller.h"
#include <utility>

namespace {
// Signed-in users; unused entries are -1.
struct LoginUserIdList {
    std::int32_t user_id[4];
};
}
extern "C" int sceUserServiceGetForegroundUser(int* user);
extern "C" int sceUserServiceGetLoginUserIdList(LoginUserIdList* list);

namespace Eden {
// Look for newly signed-in (or signed-out) users about once a second at the 4 ms poll interval.
constexpr unsigned kPollsPerScan = 250;
// Eden's virtual gamepad numbers the right Joy-Con's SL and SR after its named buttons
// (hid_core, emulated_controller.cpp: virtual_button_params).
constexpr int kRightSL = 20;
constexpr int kRightSR = 21;

PadEngine::PadEngine(std::string name) : InputEngine(std::move(name)) {
    for (std::size_t player = 0; player < kPlayers; ++player) PreSetController(Identifier(player));
}
PadIdentifier PadEngine::Identifier(std::size_t player) const {
    return {.guid = Common::UUID{}, .port = player, .pad = 0};
}
// Eden's handheld controller is a controller of its own (port 8), played on player 1's DualSense
// while it is the one in use (handheld_in_use, devices.h): what player 1 sends then goes to both.
constexpr std::size_t kHandheld = 8;

void PadEngine::SetButtonState(std::size_t player, int button, bool value) {
    if (player < kPlayers) SetButton(Identifier(player), button, value);
    if (player == 0 && handheld_in_use.load()) SetButton(Identifier(kHandheld), button, value);
}
void PadEngine::SetButtonState(std::size_t player, VirtualButton button, bool value) {
    SetButtonState(player, static_cast<int>(button), value);
}
void PadEngine::SetStickPosition(std::size_t player, int axis, float x, float y) {
    if (player >= kPlayers) return;
    SetAxis(Identifier(player), axis * 2, x);
    SetAxis(Identifier(player), axis * 2 + 1, y);
    if (player != 0 || !handheld_in_use.load()) return;
    SetAxis(Identifier(kHandheld), axis * 2, x);
    SetAxis(Identifier(kHandheld), axis * 2 + 1, y);
}
void PadEngine::SetMotionState(std::size_t player, u64 delta_us, float gyro_x, float gyro_y, float gyro_z,
                               float accel_x, float accel_y, float accel_z) {
    if (player >= kPlayers) return;
    const BasicMotion motion{.gyro_x = gyro_x, .gyro_y = gyro_y, .gyro_z = gyro_z,
                             .accel_x = accel_x, .accel_y = accel_y, .accel_z = accel_z,
                             .delta_timestamp = delta_us};
    SetMotion(Identifier(player), 0, motion);
    if (player == 0 && handheld_in_use.load()) SetMotion(Identifier(kHandheld), 0, motion);
}
void PadEngine::ResetControllers() {
    for (std::size_t player = 0; player < kPlayers; ++player) {
        SetStickPosition(player, 0, 0.0f, 0.0f);
        SetStickPosition(player, 1, 0.0f, 0.0f);
        for (int button = 0; button <= kRightSR; ++button)
            SetButtonState(player, button, false);
        SetMotionAtRest(player);
    }
}
void PadEngine::SetMotionAtRest(std::size_t player) {
    // Level and still: gravity along -Z.
    SetMotionState(player, 0, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f);
}
Common::Input::DriverResult PadEngine::SetVibration(const PadIdentifier& identifier,
                                                    const Common::Input::VibrationStatus& vibration) {
    // The handheld controller (index 8) is played on player 1's DualSense.
    const std::size_t player = identifier.port == kHandheld ? 0 : identifier.port;
    if (player >= kPlayers) return Common::Input::DriverResult::InvalidParameters;
    std::scoped_lock lock(rumble_mutex);
    auto& sides = rumble[player];
    (identifier.pad == 2 ? sides.right : sides.left) = vibration;
    sides.changed = true;
    return Common::Input::DriverResult::Success;
}
bool PadEngine::TakeRumble(std::size_t player, HapticLevels& out) {
    if (player >= kPlayers) return false;
    Sides sides;
    {
        std::scoped_lock lock(rumble_mutex);
        if (!rumble[player].changed) return false;
        sides = rumble[player];
        rumble[player].changed = false;
    }
    // Both routes share the perceptual amplitude curve of Eden's SDL driver, which lifts the
    // middle of the range where human intensity perception compresses it, so falling back
    // does not change the feel. Each band follows the side that asks for more of it after
    // the curve (ties go to the left).
    const auto curve = [](float amplitude, Common::Input::VibrationAmplificationType type) {
        const float factor = type == Common::Input::VibrationAmplificationType::Linear ? 0.5f : 0.35f;
        if (!std::isfinite(amplitude)) return 0.0f;
        amplitude = std::clamp(amplitude, 0.0f, 1.0f);
        return (amplitude + std::pow(amplitude, factor)) * 0.5f;
    };
    using Vibration = Common::Input::VibrationStatus;
    const auto pick = [&](float Vibration::*amplitude, float Vibration::*frequency,
                          float& strength, float& hz, std::uint8_t& motor) {
        const float left = curve(sides.left.*amplitude, sides.left.type);
        const float right = curve(sides.right.*amplitude, sides.right.type);
        strength = std::max(left, right);
        hz = (right > left ? sides.right : sides.left).*frequency;
        motor = static_cast<std::uint8_t>(std::lround(strength * 255.0f));
    };
    pick(&Vibration::low_amplitude, &Vibration::low_frequency, out.large_amplitude, out.large_hz, out.large);
    pick(&Vibration::high_amplitude, &Vibration::high_frequency, out.small_amplitude, out.small_hz, out.small);
    return true;
}

Pad::Pad(float deadzone_, float threshold)
    : engine{std::make_shared<PadEngine>("virtual_gamepad")},
      deadzone{deadzone_}, trigger_threshold{threshold} {
    if (!std::isfinite(deadzone) || deadzone < 0 || deadzone >= 1 ||
        !std::isfinite(threshold) || threshold <= 0 || threshold > 1)
        throw std::invalid_argument("Invalid pad calibration");
    Common::Input::RegisterInputFactory("virtual_gamepad",
        std::make_shared<InputCommon::InputFactory>(engine));
    Common::Input::RegisterOutputFactory("virtual_gamepad",
        std::make_shared<InputCommon::OutputFactory>(engine));
}
Pad::~Pad() {
    Close();
    Common::Input::UnregisterInputFactory("virtual_gamepad");
    Common::Input::UnregisterOutputFactory("virtual_gamepad");
}
bool Pad::Open() {
    if (slots[0].handle >= 0) return true;
    owns_user_service = sceUserServiceInitialize(nullptr) == 0;
    int user = -1;
    // Player 1 is the application user, as for the title-aware launch controller.
    if (sceUserServiceGetForegroundUser(&user) < 0 || user < 0 || scePadInit() < 0) {
        Close();
        return false;
    }
    OpenSlot(0, user);
    if (slots[0].handle < 0) { Close(); return false; }
    int initial_user = -1;
    const int initial_result = sceUserServiceGetInitialUser(&initial_user);
    LOG_INFO(Input, "EDEN_PAD_USERS foreground={} initial={} initial_rc={}", user, initial_user, initial_result);
    Rescan();
    return true;
}
void Pad::OpenSlot(std::size_t player, int user) {
    int handle = scePadOpen(user, ps5::pad::kPortTypeStandard, 0, nullptr);
    // A handle the process already holds for this user (e.g. from the launcher) is reused.
    if (handle < 0) handle = scePadGetHandle(user, ps5::pad::kPortTypeStandard, 0);
    if (handle < 0) {
        LOG_WARNING(Input, "EDEN_PAD_OPEN_FAILED player={} user={} result={:#x}", player + 1, user,
                    static_cast<unsigned>(handle));
        return;
    }
    slots[player] = {user, handle};
    ps5::pad::ControllerInformation info{};
    if (scePadGetControllerInformation(handle, &info) == 0)
        slots[player].touch_width = info.touchpad.resolution_x;
    // Without a width the touch point's x says nothing about a half: the game must say so rather
    // than silently treating every click as the left half.
    if (slots[player].touch_width == 0) touch_split_unknown = true;
    slots[player].haptics = std::make_unique<HapticStream>();
    const auto haptic_stats = slots[player].haptics->Ensure(user, handle);
    slots[player].last_haptic_stats = haptic_stats;
    LOG_INFO(Input, "EDEN_PAD_HAPTICS player={} route={} port={} format={}", player + 1,
             haptic_stats.Active() ? "pcm" : "motors", haptic_stats.port,
             haptic_stats.float_format ? "f32" : "s16");
    const int vibration_mode = haptic_stats.vibration_mode;
    // Motion reports are on by default; failures only lose the feature.
    const int motion = scePadSetMotionSensorState(handle, true);
    if (vibration_mode < 0 || motion < 0)
        LOG_INFO(Input, "EDEN_PAD_FEEDBACK player={} vibration_mode={:#x} motion={:#x}", player + 1,
                 static_cast<unsigned>(vibration_mode), static_cast<unsigned>(motion));
    connected_players |= 1u << player;
    connection_changes |= 1u << player;
    LOG_INFO(Input, "EDEN_PAD_OPEN player={} user={} handle={}", player + 1, user, handle);
}
void Pad::CloseSlot(std::size_t player) {
    auto& slot = slots[player];
    if (slot.handle < 0) return;
    // Stop haptics first: it still uses the pad handle.
    if (slot.haptics) slot.haptics->Stop();
    const auto neutral = ps5::pad::neutral_data();
    Consume(player, {&neutral, 1});
    const int closed = scePadClose(slot.handle);
    LOG_INFO(Input, "EDEN_PAD_CLOSE player={} user={} close={}", player + 1, slot.user, closed);
    slot = {};
    connected_players &= ~(1u << player);
    connection_changes |= 1u << player;
}
void Pad::Rescan() {
    LoginUserIdList list;
    std::fill(std::begin(list.user_id), std::end(list.user_id), -1);
    if (sceUserServiceGetLoginUserIdList(&list) < 0) return;
    const auto signed_in = [&](int user) {
        return std::find(std::begin(list.user_id), std::end(list.user_id), user) != std::end(list.user_id);
    };
    // Player 1 stays with the launching user; other players leave when their user signs out.
    for (std::size_t player = 1; player < kMaxPlayers; ++player) {
        if (slots[player].handle >= 0 && !signed_in(slots[player].user)) CloseSlot(player);
    }
    for (const int user : list.user_id) {
        if (user < 0 || std::any_of(slots.begin(), slots.end(), [user](const Slot& slot) {
                return slot.handle >= 0 && slot.user == user; }))
            continue;
        for (std::size_t player = 1; player < kMaxPlayers; ++player) {
            if (slots[player].handle < 0) {
                OpenSlot(player, user);
                break;
            }
        }
    }
}
void Pad::Close() {
    engine->ResetControllers();
    exit_hold_started = false;
    touch_split_unknown = false;
    u64 haptic_outputs = 0, haptic_errors = 0, haptic_fallbacks = 0;
    for (std::size_t player = 0; player < kMaxPlayers; ++player) {
        if (!slots[player].haptics) continue;
        const auto stats = slots[player].haptics->GetStats();
        haptic_outputs += stats.outputs;
        haptic_errors += stats.output_errors;
        haptic_fallbacks += stats.fallbacks;
    }
    for (std::size_t player = 0; player < kMaxPlayers; ++player) {
        if (slots[player].handle < 0) continue;
        if (slots[player].haptics) slots[player].haptics->Stop();
        const int closed = scePadClose(slots[player].handle);
        if (player == 0) {
            LOG_INFO(Input, "EDEN_PAD_CLOSED polls={} samples={} usable={} intercepted={} circle={} errors={} last={} close={} "
                     "rumble={} rumble_errors={} rumble_last={:#x} haptics={} haptic_errors={} haptic_fallbacks={}",
                     polls, samples_read, usable_samples, intercepted_samples, circle_samples, read_errors, last_result, closed,
                     rumble_updates, rumble_errors, static_cast<unsigned>(rumble_last_error),
                     haptic_outputs, haptic_errors, haptic_fallbacks);
        }
        slots[player] = {};
    }
    GameplayTest::Report();
    connected_players = 0;
    connection_changes = 0;
    if (owns_user_service) { sceUserServiceTerminate(); owns_user_service = false; }
}
bool Pad::Poll() {
    if (GameplayTest::Replaying()) {
        // A recorded session drives the pad instead of the controller (gameplay_test.h). The
        // controller is left alone rather than closed, so the game still has its player 1.
        ++polls;
        ps5::pad::Data sample{};
        while (GameplayTest::Take(sample)) Consume(0, {&sample, 1});
        return true;
    }
    if (slots[0].handle >= 0 && ++polls_since_scan >= kPollsPerScan) {
        polls_since_scan = 0;
        Rescan();
    }
    ++polls;
    bool primary = false;
    std::array<ps5::pad::Data, ps5::pad::kMaxSamples> samples{};
    for (std::size_t player = 0; player < kMaxPlayers; ++player) {
        const int handle = slots[player].handle;
        if (handle < 0) continue;
        HapticLevels levels;
        if (engine->TakeRumble(player, levels)) {
            const int result = slots[player].haptics->Submit(levels);
            ++rumble_updates;
            if (result < 0) { ++rumble_errors; rumble_last_error = result; }
        }
        const int count = scePadRead(handle, samples.data(), samples.size());
        if (player == 0) last_result = count;
        if (count < 0 || count > static_cast<int>(samples.size())) {
            ++read_errors;
            const auto neutral = ps5::pad::neutral_data();
            Consume(player, {&neutral, 1});
            continue;
        }
        for (int i = 0; i < count; ++i) {
            ++samples_read;
            usable_samples += ps5::pad::is_usable(samples[i]);
            intercepted_samples += (samples[i].buttons & ps5::pad::kButtonIntercepted) != 0;
            circle_samples += ps5::pad::is_usable(samples[i]) && (samples[i].buttons & ps5::pad::kButtonCircle);
        }
        Consume(player, {samples.data(), static_cast<std::size_t>(count)});
        const auto haptic_stats = slots[player].haptics->Ensure(slots[player].user, handle);
        auto& last_haptic_stats = slots[player].last_haptic_stats;
        if (haptic_stats.fallbacks != last_haptic_stats.fallbacks)
            LOG_INFO(Input, "EDEN_PAD_HAPTIC_FALLBACK player={} outputs={} errors={}", player + 1,
                     haptic_stats.outputs, haptic_stats.output_errors);
        if (haptic_stats.Active() && !last_haptic_stats.Active())
            LOG_INFO(Input, "EDEN_PAD_HAPTICS player={} route=pcm port={} format={}", player + 1,
                     haptic_stats.port, haptic_stats.float_format ? "f32" : "s16");
        last_haptic_stats = haptic_stats;
        primary |= player == 0;
    }
    return primary;
}
void Pad::Consume(std::size_t player, std::span<const ps5::pad::Data> samples) {
    using namespace ps5::pad;
    using Button = InputCommon::VirtualGamepad::VirtualButton;
    // The game's buttons and the DualSense buttons, in the order of button_mapping.h.
    static constexpr Button kGame[kGameButtons] = {
        Button::ButtonA, Button::ButtonB, Button::ButtonX, Button::ButtonY, Button::TriggerL,
        Button::TriggerR, Button::TriggerZL, Button::TriggerZR, Button::ButtonPlus, Button::ButtonMinus,
        Button::StickL, Button::StickR};
    auto& slot = slots[player];
    const Grip grip = grips[player].load();
    const auto& buttons = slot.buttons;
    // SetButton notifies callbacks on every write. Publish each final button
    // once, after all mapping, shortcut and single Joy-Con substitutions.
    const auto emit_buttons = [&] {
        const auto state = buttons.Resolve(mapping, grip);
        engine->SetButtonState(player, Button::ButtonLeft, state.left);
        engine->SetButtonState(player, Button::ButtonUp, state.up);
        engine->SetButtonState(player, Button::ButtonRight, state.right);
        engine->SetButtonState(player, Button::ButtonDown, state.down);
        // SL and SR are used only by single Joy-Cons. Map both pairs so the
        // game can also use L1 + R1 on its controller selection screen.
        const bool sl = buttons.Held(kButtonL1), sr = buttons.Held(kButtonR1);
        engine->SetButtonState(player, Button::ButtonSL, sl);
        engine->SetButtonState(player, Button::ButtonSR, sr);
        engine->SetButtonState(player, kRightSL, sl);
        engine->SetButtonState(player, kRightSR, sr);
        for (int i = 0; i < kGameButtons; ++i)
            engine->SetButtonState(player, kGame[i], state.game[i]);
    };
    const auto axis = [this](u8 raw) {
        const float x = (static_cast<int>(raw) - 128) / (raw < 128 ? 128.0f : 127.0f);
        return std::abs(x) <= deadzone ? 0.0f :
            std::copysign((std::abs(x) - deadzone) / (1.0f - deadzone), x);
    };
    // Player 1's states go to the recording before the substitutions below take them for usable
    // or not (gameplay_test.h): replaying puts them back through the same substitutions.
    const bool recording = player == 0 && GameplayTest::Recording();
    for (const auto& raw : samples) {
        if (recording) GameplayTest::Record(raw);
        const bool usable = is_usable(raw);
        const auto sample = usable ? raw : neutral_data(raw.timestamp_us);
        const auto actions = slot.buttons.Apply(sample, slot.touch_width, trigger_threshold);
        if (actions.exit_hold_started) exit_hold_started = true;
        if (actions.return_to_menu) return_to_menu = true;
        if (actions.hud_toggle) hud_toggle = true;
        if (actions.speed != SpeedShortcut::none) speed_shortcut = actions.speed;
        emit_buttons();
        float left_x = axis(sample.left_stick.x), left_y = -axis(sample.left_stick.y);
        float right_x = axis(sample.right_stick.x), right_y = -axis(sample.right_stick.y);
        if (grip == Grip::upright_left || grip == Grip::upright_right) {
            // A physical arrow moves the upright Joy-Con's only stick.
            const float arrows_x = static_cast<float>(buttons.Held(kButtonRight)) - buttons.Held(kButtonLeft);
            const float arrows_y = static_cast<float>(buttons.Held(kButtonUp)) - buttons.Held(kButtonDown);
            if (arrows_x != 0.0f || arrows_y != 0.0f) {
                // Full tilt, also on a diagonal.
                const float tilt = arrows_x != 0.0f && arrows_y != 0.0f ? std::numbers::sqrt2_v<float> / 2.0f : 1.0f;
                left_x = right_x = arrows_x * tilt;
                left_y = right_y = arrows_y * tilt;
            } else if (right_x * right_x + right_y * right_y > left_x * left_x + left_y * left_y) {
                left_x = right_x;
                left_y = right_y;
            } else {
                right_x = left_x;
                right_y = left_y;
            }
        } else if (grip != Grip::usual) {
            // Rotate the stronger stick in the same direction as the buttons.
            const bool sideways_left = grip == Grip::sideways_left;
            const bool use_right = right_x * right_x + right_y * right_y > left_x * left_x + left_y * left_y;
            const float x = use_right ? right_x : left_x, y = use_right ? right_y : left_y;
            left_x = right_x = sideways_left ? y : -y;
            left_y = right_y = sideways_left ? -x : x;
        }
        engine->SetStickPosition(player, 0, left_x, left_y);
        engine->SetStickPosition(player, 1, right_x, right_y);
        // Motion: acceleration in G and angular velocity in rad/s, mapped to Eden's axes and units
        // the way its SDL driver maps a DualSense.
        auto& last_motion = slots[player].last_motion_us;
        if (!usable) {
            // Away (disconnected, or input taken by the system): stop, rather than keep turning.
            if (last_motion) engine->SetMotionAtRest(player);
            last_motion = 0;
        } else if (raw.timestamp_us > last_motion) {
            const u64 delta = last_motion ? raw.timestamp_us - last_motion : 0;
            last_motion = raw.timestamp_us;
            if (delta > 0 && delta < 1'000'000) {
                constexpr float turn = 2.0f * std::numbers::pi_v<float>;
                const auto& a = raw.acceleration;
                const auto& w = raw.angular_velocity;
                // Eden's axes: X to the right, Y away from the player, Z up. For a Joy-Con held
                // sideways they turn about Z with the stick and the buttons (see above).
                float gyro_x = w.x / turn, gyro_y = -w.z / turn, accel_x = -a.x, accel_y = a.z;
                if (grip == Grip::sideways_left) {
                    gyro_x = std::exchange(gyro_y, -gyro_x);
                    accel_x = std::exchange(accel_y, -accel_x);
                } else if (grip == Grip::sideways_right) {
                    gyro_y = std::exchange(gyro_x, -gyro_y);
                    accel_y = std::exchange(accel_x, -accel_y);
                }
                engine->SetMotionState(player, delta, gyro_x, gyro_y, w.y / turn, accel_x, accel_y, -a.y);
            }
        }
    }
    if (slot.buttons.FinishPoll()) emit_buttons();
}
}
