// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic samples only. Exercise PE's mixer and pack retirement protocol.
#include "pe/audio/mixer.hpp"
#include "pe/audio/sounds.hpp"
#include "pe/audio/wav.hpp"
#include "storage_io.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <limits>

void CheckMenuAudio() {
    using namespace pe::audio;
    // One mono S16 frame. A short clip must still reach both output channels.
    constexpr char bytes[] = "RIFF\x26\0\0\0WAVEfmt \x10\0\0\0\x01\0\x01\0"
                             "\x80\xbb\0\0\0\x77\x01\0\x02\0\x10\0data\x02\0\0\0\0\x20";
    const std::string input(bytes, sizeof(bytes) - 1);
    const auto wav = decode_wav(input);
    assert(wav.ok() && wav.samples.size() == 2 && wav.samples[0] == 0.25f && wav.samples[1] == 0.25f);
    auto partial = input;
    partial[40] = 1;
    assert(!decode_wav(partial).ok());
    assert(!decode_wav(input.substr(0, input.size() - 1)).ok());
    std::filesystem::create_directory("sounds");
    assert(Eden::Storage::Replace("sounds/focus_01.wav", input));
    assert(Eden::Storage::Replace("sounds/focus_02.wav", partial));
    SoundBank bank;
    std::vector<std::string> errors;
    assert(bank.load("sounds", &errors) == 1 && errors.size() == 1);
    Mixer mixer;
    std::array<std::int16_t, 512> out{};
    const auto quiet = [&] {
        return std::all_of(out.begin(), out.end(), [](auto sample) { return sample == 0; });
    };
    assert(mixer.idle());
    bank.play(mixer, Cue::focus);
    assert(!mixer.idle());
    mixer.render(out.data(), 256);
    assert(out[0] == 8192 && out[1] == 8192 && mixer.idle());
    mixer.render(out.data(), 256);
    assert(quiet());

    const std::array clip{0.25f, -0.25f, 0.5f, -0.5f};
    assert(!mixer.play_clip(Clip(clip).first(1), {}));
    assert(!mixer.play_clip(clip, {.pitch = std::numeric_limits<float>::quiet_NaN()}));
    assert(mixer.play_clip(clip, {.pitch = 0.5f}));
    mixer.render(out.data(), 2);
    assert(!mixer.idle() && out[2] == 12288 && out[3] == -12288);
    mixer.render(out.data(), 2);
    assert(mixer.idle() && out[2] == 16384 && out[3] == -16384);

    for (std::size_t i = 0; i < Mixer::kQueue - 1; ++i) assert(mixer.play_clip(clip, {}));
    assert(!mixer.stop_all_fenced() && !mixer.completed_fence());
    mixer.render(out.data(), 1);
    assert(!mixer.idle() && out[0] > 0 && out[1] < 0);
    const auto fence = mixer.stop_all_fenced();
    assert(fence && !mixer.completed_fence());
    mixer.render(out.data(), 256);
    assert(mixer.completed_fence() == fence && mixer.idle() && quiet());
    assert(mixer.set_gain(0));
    for (int n = 0; n < 16; ++n) mixer.render(out.data(), 256);
    assert(mixer.play_clip(clip, {}));
    mixer.render(out.data(), 256);
    assert(quiet() && mixer.idle());
    std::puts("Menu audio: mono, interpolation, idle, volume, queue pressure and clip release PASS");
}
