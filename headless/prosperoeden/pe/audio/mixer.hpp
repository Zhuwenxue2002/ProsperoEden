// ProsperoEden - Real-time stereo mixer (48 kHz, S16 output).
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

namespace pe::audio
{

constexpr int kSampleRate = 48000;

// Interleaved stereo PCM. The sound bank owns the samples until all voices
// have finished or the audio thread has acknowledged stop_all_fenced().
using Clip = std::span<const float>;

enum class Wave : std::uint8_t
{
    sine,
    triangle,
    soft_square,
};

// Synthesized placeholder sound: a pitch sweep with an attack/release envelope.
struct Tone
{
    Wave wave = Wave::sine;
    float start_hz = 440.0f;
    float end_hz = 440.0f;
    float seconds = 0.08f;
    float attack = 0.004f;
    float release = 0.03f;
};

struct PlayParams
{
    float gain = 1.0f;
    float pitch = 1.0f; // playback-rate multiplier for clips, frequency multiplier for tones
};

// The game thread posts commands; the audio thread renders. Posting never
// blocks or allocates; if the queue is full the command is dropped.
class Mixer
{
  public:
    static constexpr std::size_t kVoices = 32;
    static constexpr std::size_t kQueue = 256;

    // ---- game thread ----
    bool play_clip(Clip clip, const PlayParams &params);
    bool play_tone(const Tone &tone, const PlayParams &params);
    bool set_gain(float gain);
    // Wait for both freshly queued cues and playing voices when leaving the menu.
    bool idle() const;
    // Acknowledged on the audio thread after queued voices have relinquished their clips.
    std::uint64_t stop_all_fenced();
    std::uint64_t completed_fence() const { return fence_done_.load(std::memory_order_acquire); }

    // ---- audio thread ----
    // Renders frames of interleaved stereo S16 at kSampleRate.
    void render(std::int16_t *out, int frames);

    // Soft limiter applied to the final mix: linear below the knee, never
    // louder than kCeiling (-1 dBFS).
    static constexpr float kKnee = 0.7f;
    static constexpr float kCeiling = 0.891f;
    static float limit(float sample);

  private:
    enum class CommandType : std::uint8_t
    {
        clip,
        tone,
        gain,
        stop_all,
    };
    struct Command
    {
        CommandType type = CommandType::stop_all;
        Clip clip;
        Tone tone{};
        PlayParams params{};
        float value = 0.0f;
        std::uint64_t fence = 0;
    };
    struct Voice
    {
        bool active = false;
        Clip clip;
        double position = 0.0; // frames (clips) or seconds (tones)
        double phase = 0.0;
        Tone tone{};
        PlayParams params{};
        std::uint32_t age = 0;
    };

    bool post(const Command &command);
    void apply(const Command &command);
    Voice &allocate_voice();
    static float tone_sample(Voice &voice);

    std::array<Command, kQueue> queue_{};
    std::atomic<std::size_t> head_{0}; // written by the game thread
    std::atomic<std::size_t> tail_{0}; // written by the audio thread
    std::array<Voice, kVoices> voices_{};
    std::size_t voice_count_ = 0;
    float gain_ = 1.0f;
    float target_ = 1.0f;
    std::uint32_t voice_clock_ = 0;
    std::atomic<bool> playing_{false};
    std::uint64_t fence_next_ = 0;
    std::atomic<std::uint64_t> fence_done_{0};
};

} // namespace pe::audio
