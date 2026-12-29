// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// DualSense HD rumble through audio haptics: one HapticStream per pad.
//
// This module depends only on the C++ standard library and the native ABI contracts
// (third_party/); in particular it never logs, so it also compiles into a standalone
// host harness. The caller (headless/pad.cpp) reports route changes from Stats.
#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>

namespace Eden {
// Amplitudes arrive with the perceptual curve already applied (the caller shares it
// with the motor bytes); the synthesis itself stays linear.
struct HapticLevels {
    std::uint8_t large = 0;
    std::uint8_t small = 0;
    float large_amplitude = 0.0f;
    float small_amplitude = 0.0f;
    float large_hz = 55.0f;
    float small_hz = 190.0f;
};

// Threaded through every block; rendering stays continuous across block boundaries.
struct HapticVoice {
    double phase_large = 0.0;
    double phase_small = 0.0;
    float envelope_large = 0.0f;
    float envelope_small = 0.0f;
    float noise_left = 0.0f;
    float noise_right = 0.0f;
    std::uint32_t rng = 0x9e3779b9u;
};

// Renders `frames` stereo frames at 48 kHz into `s16_out`; `f32_out` (nullable) gets
// S16/32768. Amplitudes clamp to 0..1 (non-finite to 0) and frequencies to 20..1200 Hz
// (bad values to 55/190 Hz): a zero frequency would freeze an oscillator into a DC
// offset on a voice coil.
void RenderHapticBlock(HapticVoice& voice, const HapticLevels& levels, std::uint32_t frames,
                       std::int16_t* s16_out, float* f32_out);

class HapticStream final {
public:
    HapticStream() = default;
    ~HapticStream();
    HapticStream(const HapticStream&) = delete;
    HapticStream& operator=(const HapticStream&) = delete;

    struct Stats {
        int port = -1;            // open vibration audio port, -1 when none
        bool float_format = false;
        int vibration_mode = -1;  // 1 advanced, 2 compatible, -1 neither selected yet
        std::uint64_t outputs = 0;
        std::uint64_t output_errors = 0;
        std::uint64_t fallbacks = 0;  // worker/thread failures that fell back to motors
        bool Active() const { return port >= 0; }
    };
    Stats GetStats() const;

    // Only the pad poll thread calls Ensure, Submit and Stop. Check the
    // route on open and after each successful poll, retrying at most every 2 s.
    Stats Ensure(int user_id, int pad_handle);
    // Routes levels to the PCM stream when it is active, else to the motors. Returns
    // the motor-path result when that path carries the levels, 0 otherwise.
    int Submit(const HapticLevels& levels);
    // Leaves the pad on the compatible path with still motors, as the launcher's menu
    // pulse expects. Idempotent.
    void Stop();

private:
    void Worker(std::stop_token stop);
    void FallbackFromWorker();
    // Compatible mode, selected once until the next advanced bring-up. Call with mutex_
    // held.
    int SelectCompatibleLocked();

    mutable std::mutex mutex_;
    HapticLevels levels_;  // both bands and the fallback motors of the same request
    int pad_handle_ = -1;
    bool compatible_selected_ = false;
    bool thread_start_failed_ = false;
    std::chrono::steady_clock::time_point retry_after_{};
    std::jthread worker_;
    Stats stats_;
};
} // namespace Eden
