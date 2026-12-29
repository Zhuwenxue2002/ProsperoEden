// SPDX-License-Identifier: GPL-3.0-or-later
#include "pad_haptics.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include "audio_out_init.h"
#include "native_audio.hpp"
#include "ps5_pad.hpp"

namespace Eden {
namespace {
// The pad's vibration audio port: PCM written here reaches the haptic actuators
// rather than the compatible-mode motor emulation
constexpr int kHapticPortType = 10;
// sceAudioOut format low byte: 1 is S16 stereo, 4 is F32 stereo.
constexpr std::uint32_t kHapticFormatF32Stereo = 4;
constexpr int kOutputFailuresToFallback = 40;
constexpr auto kRetryInterval = std::chrono::seconds(2);
// The synthesis follows per-band sine plus low-passed decorrelated noise,
// envelopes so level steps do not click, and the same headroom below full scale.
constexpr float kEnvelopeRate = 0.02f;
constexpr float kNoiseLowPass = 0.08f;
constexpr float kOutputHeadroom = 26000.0f;
constexpr float kDefaultLargeHz = 55.0f;
constexpr float kDefaultSmallHz = 190.0f;

float SanitizeAmplitude(float amplitude) {
    if (!std::isfinite(amplitude)) return 0.0f;
    return std::clamp(amplitude, 0.0f, 1.0f);
}

float SanitizeHz(float hz, float fallback_hz) {
    if (!std::isfinite(hz) || hz <= 0.0f) return fallback_hz;
    return std::clamp(hz, 20.0f, 1200.0f);
}

float HapticNoise(std::uint32_t& rng) {
    rng = rng * 1664525u + 1013904223u;
    return static_cast<float>((rng >> 9) & 0xffffu) / 32768.0f - 1.0f;
}

std::int16_t ToS16(float sample) {
    const float scaled = sample * kOutputHeadroom;
    if (scaled >= 32767.0f) return 32767;
    if (scaled <= -32768.0f) return -32768;
    return static_cast<std::int16_t>(scaled);
}
} // namespace

void RenderHapticBlock(HapticVoice& voice, const HapticLevels& levels, std::uint32_t frames,
                       std::int16_t* s16_out, float* f32_out) {
    using ps5::native_audio::kAudioOutRate;
    const float large_amplitude = SanitizeAmplitude(levels.large_amplitude);
    const float small_amplitude = SanitizeAmplitude(levels.small_amplitude);
    const float large_step = SanitizeHz(levels.large_hz, kDefaultLargeHz) / kAudioOutRate;
    const float small_step = SanitizeHz(levels.small_hz, kDefaultSmallHz) / kAudioOutRate;
    // Preserve the release tail. Once even the maximum mix of both bands
    // (1.2 + 1.0) rounds towards zero in S16, keep the port paced with silence.
    constexpr float silent = 1.0f / (3.0f * kOutputHeadroom);
    if (large_amplitude == 0 && small_amplitude == 0 &&
        voice.envelope_large < silent && voice.envelope_small < silent) {
        voice.envelope_large = voice.envelope_small = 0;
        voice.noise_left = voice.noise_right = 0;
        voice.phase_large = std::fmod(voice.phase_large + static_cast<double>(large_step) * frames, 1.0);
        voice.phase_small = std::fmod(voice.phase_small + static_cast<double>(small_step) * frames, 1.0);
        std::fill_n(s16_out, 2 * frames, 0);
        if (f32_out) std::fill_n(f32_out, 2 * frames, 0.0f);
        return;
    }
    for (std::uint32_t i = 0; i < frames; ++i) {
        voice.envelope_large += (large_amplitude - voice.envelope_large) * kEnvelopeRate;
        voice.envelope_small += (small_amplitude - voice.envelope_small) * kEnvelopeRate;
        const float random_left = HapticNoise(voice.rng);
        const float random_right = HapticNoise(voice.rng);
        voice.noise_left += kNoiseLowPass * (random_left - voice.noise_left);
        voice.noise_right += kNoiseLowPass * (random_right - voice.noise_right);
        voice.phase_large += large_step;
        voice.phase_small += small_step;
        if (voice.phase_large >= 1.0) voice.phase_large -= 1.0;
        if (voice.phase_small >= 1.0) voice.phase_small -= 1.0;
        constexpr double kTwoPi = 2.0 * std::numbers::pi;
        const auto large_sine = static_cast<float>(std::sin(kTwoPi * voice.phase_large));
        const auto small_sine = static_cast<float>(std::sin(kTwoPi * voice.phase_small));
        // Both actuators carry both bands; the decorrelated noise keeps textures from
        // reading as one monotone buzz.
        const float left = voice.envelope_large * (0.70f * large_sine + 0.50f * voice.noise_left) +
                           voice.envelope_small * (0.55f * small_sine + 0.45f * voice.noise_right);
        const float right = voice.envelope_large * (0.70f * large_sine + 0.50f * voice.noise_right) +
                            voice.envelope_small * (0.55f * small_sine + 0.45f * voice.noise_left);
        s16_out[2 * i] = ToS16(left);
        s16_out[2 * i + 1] = ToS16(right);
        if (f32_out) {
            f32_out[2 * i] = s16_out[2 * i] / 32768.0f;
            f32_out[2 * i + 1] = s16_out[2 * i + 1] / 32768.0f;
        }
    }
}

HapticStream::~HapticStream() {
    Stop();
}

HapticStream::Stats HapticStream::GetStats() const {
    std::scoped_lock lock(mutex_);
    return stats_;
}

int HapticStream::SelectCompatibleLocked() {
    if (compatible_selected_) return 0;
    const int result = scePadSetVibrationMode(pad_handle_, ps5::pad::kVibrationModeCompatible);
    compatible_selected_ = result == 0;
    stats_.vibration_mode = compatible_selected_ ? ps5::pad::kVibrationModeCompatible : -1;
    return result;
}

HapticStream::Stats HapticStream::Ensure(int user_id, int pad_handle) {
    std::unique_lock lock(mutex_);
    if (stats_.Active()) return stats_;
    pad_handle_ = pad_handle;
    const auto now = std::chrono::steady_clock::now();
    if (thread_start_failed_ || now < retry_after_) {
        SelectCompatibleLocked();
        return stats_;
    }
    // Reap a worker that fell back by itself without holding its routing lock.
    if (worker_.joinable()) {
        lock.unlock();
        worker_.join();
        lock.lock();
    }
    retry_after_ = now + kRetryInterval;
    using ps5::native_audio::kAudioOutGrain, ps5::native_audio::kAudioOutRate,
        ps5::native_audio::kAudioOutStereoS16;
    if (!AudioOutReady()) {
        SelectCompatibleLocked();
        return stats_;
    }
    int port = sceAudioOutOpen(user_id, kHapticPortType, 0, kAudioOutGrain, kAudioOutRate,
                               kAudioOutStereoS16);
    bool float_format = false;
    if (port < 0) {
        port = sceAudioOutOpen(user_id, kHapticPortType, 0, kAudioOutGrain, kAudioOutRate,
                               kHapticFormatF32Stereo);
        float_format = port >= 0;
    }
    if (port < 0) {
        SelectCompatibleLocked();
        return stats_;
    }
    if (scePadSetVibrationMode(pad_handle, ps5::pad::kVibrationModeAdvanced) != 0) {
        sceAudioOutClose(port);
        SelectCompatibleLocked();
        return stats_;
    }
    compatible_selected_ = false;
    stats_.port = port;
    stats_.float_format = float_format;
    stats_.vibration_mode = ps5::pad::kVibrationModeAdvanced;
    try {
        worker_ = std::jthread([this](std::stop_token stop) { Worker(stop); });
    } catch (...) {
        sceAudioOutClose(port);
        stats_.port = -1;
        thread_start_failed_ = true;
        ++stats_.fallbacks;
        SelectCompatibleLocked();
    }
    return stats_;
}

int HapticStream::Submit(const HapticLevels& levels) {
    std::scoped_lock lock(mutex_);
    levels_ = levels;
    if (stats_.Active()) return 0;
    if (pad_handle_ < 0) return 0; // stopped: nowhere to route to
    const int mode = SelectCompatibleLocked();
    if (mode != 0) return mode;
    const ps5::pad::Vibration vibration{.large_motor = levels.large, .small_motor = levels.small};
    return scePadSetVibration(pad_handle_, &vibration);
}

void HapticStream::Stop() {
    worker_.request_stop();
    if (worker_.joinable()) worker_.join();
    std::scoped_lock lock(mutex_);
    if (stats_.Active()) {
        sceAudioOutOutput(stats_.port, nullptr);
        sceAudioOutClose(stats_.port);
        stats_.port = -1;
    }
    if (pad_handle_ >= 0) {
        (void)scePadSetVibrationMode(pad_handle_, ps5::pad::kVibrationModeCompatible);
        const ps5::pad::Vibration stop{};
        (void)scePadSetVibration(pad_handle_, &stop);
        stats_.vibration_mode = ps5::pad::kVibrationModeCompatible;
    }
    pad_handle_ = -1;
    compatible_selected_ = false;
    retry_after_ = {};
    levels_ = {};
}

void HapticStream::Worker(std::stop_token stop) {
    using ps5::native_audio::kAudioOutGrain;
    alignas(16) std::int16_t pcm_s16[kAudioOutGrain * 2];
    alignas(16) float pcm_f32[kAudioOutGrain * 2];
    HapticVoice voice;
    int failures = 0;
    std::unique_lock lock(mutex_);
    const int port = stats_.port;
    const bool float_format = stats_.float_format;
    const void* samples = float_format ? static_cast<const void*>(pcm_f32) : static_cast<const void*>(pcm_s16);
    while (!stop.stop_requested()) {
        const auto levels = levels_;
        lock.unlock();
        RenderHapticBlock(voice, levels, kAudioOutGrain, pcm_s16, float_format ? pcm_f32 : nullptr);
        const int result = sceAudioOutOutput(port, samples);
        if (result < 0 && failures + 1 < kOutputFailuresToFallback)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        lock.lock();
        if (result < 0) {
            ++stats_.output_errors;
            if (++failures >= kOutputFailuresToFallback) {
                FallbackFromWorker();
                return;
            }
        } else {
            failures = 0;
            ++stats_.outputs;
        }
    }
}

void HapticStream::FallbackFromWorker() {
    // Called with mutex_ held, from the worker only.
    if (pad_handle_ >= 0 && SelectCompatibleLocked() == 0) {
        const ps5::pad::Vibration levels{.large_motor = levels_.large, .small_motor = levels_.small};
        (void)scePadSetVibration(pad_handle_, &levels);
    }
    sceAudioOutClose(stats_.port);
    stats_.port = -1;
    ++stats_.fallbacks;
}
} // namespace Eden
