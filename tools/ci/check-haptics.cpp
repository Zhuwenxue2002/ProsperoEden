// SPDX-License-Identifier: GPL-3.0-or-later
// The real PE synthesis and worker, with only the pad and audio ABI replaced.
#include "native_audio.hpp"
#include "pad_haptics.h"
#include "ps5_pad.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <thread>

namespace {
using namespace std::chrono_literals;
constexpr auto frames = ps5::native_audio::kAudioOutGrain;
constexpr int pad = 12;
constexpr int port = 37;
constexpr Eden::HapticLevels pulse{151, 43, 0.6f, 0.15f, 75.0f, 180.0f};
int format, mode, opens, closes, drains;
ps5::pad::Vibration motors{};
std::atomic<bool> heard_pulse{}, fail{};

void Await(const auto& test) {
    const auto end = std::chrono::steady_clock::now() + 5s;
    while (!test()) {
        assert(std::chrono::steady_clock::now() < end);
        std::this_thread::sleep_for(1ms);
    }
}

void Samples() {
    Eden::HapticVoice voice;
    std::array<std::int16_t, 2 * frames> pcm{};
    std::array<float, 2 * frames> floats{};
    const auto quiet = [&] { return std::all_of(pcm.begin(), pcm.end(), [](auto sample) { return sample == 0; }); };
    const auto seed = voice.rng;
    pcm.fill(1);
    const float invalid = std::numeric_limits<float>::quiet_NaN();
    Eden::RenderHapticBlock(voice, {0, 0, invalid, -1.0f, 0, invalid}, frames, pcm.data(), floats.data());
    assert(quiet() && voice.rng == seed && std::isfinite(voice.phase_small));
    Eden::RenderHapticBlock(voice, pulse, frames, pcm.data(), floats.data());
    assert(!quiet() && voice.rng != seed);
    for (std::size_t i = 0; i < pcm.size(); ++i) assert(floats[i] == pcm[i] / 32768.0f);
    Eden::RenderHapticBlock(voice, {}, frames, pcm.data(), nullptr);
    assert(!quiet()); // release tail
    for (int block = 0; block < 4; ++block)
        Eden::RenderHapticBlock(voice, {}, frames, pcm.data(), floats.data());
    assert(quiet() && voice.envelope_large == 0 && voice.envelope_small == 0);
    assert(std::all_of(floats.begin(), floats.end(), [](float sample) { return sample == 0; }));
}
} // namespace

extern "C" int sceAudioOutInit() { return 0; }
extern "C" int sceAudioOutOpen(int user, int type, int index, std::uint32_t grain,
                                std::uint32_t rate, std::uint32_t candidate) {
    assert(user == 7 && type == 10 && index == 0 && grain == frames && rate == 48000);
    ++opens;
    return static_cast<int>(candidate) == format ? port : -1;
}
extern "C" int sceAudioOutOutput(int handle, const void* samples) {
    assert(handle == port);
    if (!samples) {
        ++drains;
        return 0;
    }
    if (fail) return -1;
    for (std::size_t i = 0; i < 2 * frames; ++i) {
        const auto sample = format == 1 ? static_cast<const std::int16_t*>(samples)[i] / 32768.0f
                                        : static_cast<const float*>(samples)[i];
        assert(std::isfinite(sample) && std::abs(sample) <= 1.0f);
        if (sample != 0) heard_pulse = true;
    }
    std::this_thread::sleep_for(1ms);
    return 0;
}
extern "C" int sceAudioOutClose(int handle) {
    assert(handle == port);
    ++closes;
    return 0;
}
extern "C" int scePadSetVibrationMode(int handle, int value) {
    assert(handle == pad);
    mode = value;
    return 0;
}
extern "C" int scePadSetVibration(int handle, const ps5::pad::Vibration* value) {
    assert(handle == pad && mode == ps5::pad::kVibrationModeCompatible);
    motors = *value;
    return 0;
}

void CheckHaptics() {
    Samples();
    for (int route : {1, 4, -1}) {
        format = route;
        opens = closes = drains = 0;
        heard_pulse = fail = false;
        Eden::HapticStream stream;
        const auto initial = stream.Ensure(7, pad);
        assert(initial.Active() == (route > 0) && initial.float_format == (route == 4));
        assert(stream.Submit(pulse) == 0);
        if (initial.Active()) Await([] { return heard_pulse.load(); });
        if (route == 4) {
            fail = true;
            Await([&] { return !stream.GetStats().Active(); });
            const auto stats = stream.GetStats();
            assert(stats.fallbacks == 1 && stats.output_errors == 40 && closes == 1);
        }
        if (route != 1) {
            assert(motors.large_motor == pulse.large && motors.small_motor == pulse.small);
            if (route < 0) assert(!stream.Ensure(7, pad).Active() && opens == 2);
        }
        stream.Stop();
        stream.Stop();
        assert(!stream.GetStats().Active() && motors.large_motor == 0 && motors.small_motor == 0);
        assert(closes == (route > 0 ? 1 : 0) && drains == (route == 1 ? 1 : 0));
    }
    std::puts("Haptics: silence, release, S16, F32, motor fallback and port lifetime PASS");
}
