// ProsperoEden - Real-time stereo mixer (48 kHz, S16 output).
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pe/audio/mixer.hpp"

#include <algorithm>
#include <cmath>

namespace pe::audio
{

namespace
{

constexpr double kTwoPi = 6.283185307179586;
// Per-sample smoothing toward target gains (about 5 ms), avoiding zipper noise.
constexpr float kGainSmoothing = 0.004f;

} // namespace

bool Mixer::post(const Command &command)
{
    const std::size_t head = head_.load(std::memory_order_relaxed);
    const std::size_t next = (head + 1) % kQueue;
    if (next == tail_.load(std::memory_order_acquire))
        return false;
    queue_[head] = command;
    head_.store(next, std::memory_order_release);
    return true;
}

bool Mixer::play_clip(Clip clip, const PlayParams &params)
{
    if (clip.empty() || clip.size() % 2 ||
        !std::isfinite(params.pitch) || params.pitch <= 0.0f)
        return false;
    Command command;
    command.type = CommandType::clip;
    command.clip = clip;
    command.params = params;
    return post(command);
}

bool Mixer::play_tone(const Tone &tone, const PlayParams &params)
{
    Command command;
    command.type = CommandType::tone;
    command.tone = tone;
    command.params = params;
    return post(command);
}

bool Mixer::set_gain(float gain)
{
    Command command;
    command.type = CommandType::gain;
    command.value = gain;
    return post(command);
}

bool Mixer::idle() const
{
    // The audio thread publishes its playing state before releasing queue slots.
    return head_.load(std::memory_order_relaxed) == tail_.load(std::memory_order_acquire) &&
           !playing_.load(std::memory_order_acquire);
}

std::uint64_t Mixer::stop_all_fenced()
{
    Command command;
    command.type = CommandType::stop_all;
    command.fence = ++fence_next_;
    return post(command) ? command.fence : 0;
}

Mixer::Voice &Mixer::allocate_voice()
{
    if (voice_count_ < voices_.size())
        return voices_[voice_count_++];
    return *std::min_element(voices_.begin(), voices_.end(),
                             [](const Voice &a, const Voice &b) { return a.age < b.age; });
}

void Mixer::apply(const Command &command)
{
    switch (command.type)
    {
    case CommandType::clip:
    case CommandType::tone:
    {
        Voice &voice = allocate_voice();
        voice = Voice{};
        voice.active = true;
        voice.clip = command.clip;
        voice.tone = command.tone;
        voice.params = command.params;
        voice.age = ++voice_clock_;
        break;
    }
    case CommandType::gain:
        target_ = std::clamp(command.value, 0.0f, 1.0f);
        break;
    case CommandType::stop_all:
        voice_count_ = 0;
        fence_done_.store(command.fence, std::memory_order_release);
        break;
    }
}

float Mixer::tone_sample(Voice &voice)
{
    const Tone &tone = voice.tone;
    const double t = voice.position;
    if (t >= tone.seconds)
    {
        voice.active = false;
        return 0.0f;
    }
    const double progress = t / std::max(1e-6f, tone.seconds);
    const double hz =
        (tone.start_hz + (tone.end_hz - tone.start_hz) * progress) * voice.params.pitch;
    voice.phase += hz / kSampleRate;
    voice.phase -= std::floor(voice.phase);
    const double p = voice.phase;
    double value = 0.0;
    switch (tone.wave)
    {
    case Wave::sine:
        value = std::sin(kTwoPi * p);
        break;
    case Wave::triangle:
        value = 4.0 * std::fabs(p - 0.5) - 1.0;
        break;
    case Wave::soft_square:
        value = std::tanh(3.0 * std::sin(kTwoPi * p)) * 0.8;
        break;
    }
    double envelope = 1.0;
    if (tone.attack > 0.0f && t < tone.attack)
        envelope = t / tone.attack;
    const double remaining = tone.seconds - t;
    if (tone.release > 0.0f && remaining < tone.release)
        envelope = std::min(envelope, remaining / tone.release);
    voice.position += 1.0 / kSampleRate;
    return static_cast<float>(value * envelope);
}

float Mixer::limit(float sample)
{
    const float magnitude = std::fabs(sample);
    if (magnitude <= kKnee)
        return sample;
    const float range = kCeiling - kKnee;
    const float shaped = kKnee + range * std::tanh((magnitude - kKnee) / range);
    return sample < 0.0f ? -shaped : shaped;
}

void Mixer::render(std::int16_t *out, int frames)
{
    // Drain commands posted since the last grain.
    std::size_t tail = tail_.load(std::memory_order_relaxed);
    const std::size_t head = head_.load(std::memory_order_acquire);
    while (tail != head)
    {
        apply(queue_[tail]);
        tail = (tail + 1) % kQueue;
    }
    if (voice_count_ == 0)
    {
        std::fill_n(out, frames * 2, 0);
        // Continue a volume ramp while silent, without scanning empty voices.
        for (int frame = 0; frame < frames; ++frame)
        {
            const float next = gain_ + (target_ - gain_) * kGainSmoothing;
            if (next == gain_)
                break;
            gain_ = next;
        }
    }
    for (int frame = 0; voice_count_ && frame < frames; ++frame)
    {
        gain_ += (target_ - gain_) * kGainSmoothing;
        float left = 0.0f;
        float right = 0.0f;
        for (std::size_t i = 0; i < voice_count_; ++i)
        {
            Voice &voice = voices_[i];
            if (!voice.active)
                continue;
            float l = 0.0f;
            float r = 0.0f;
            if (voice.clip.empty())
            {
                const float s = tone_sample(voice);
                l = s;
                r = s;
            }
            else
            {
                const auto index = static_cast<std::size_t>(voice.position);
                const float fraction = static_cast<float>(voice.position - static_cast<double>(index));
                const auto length = voice.clip.size() / 2;
                const float *a = voice.clip.data() + index * 2;
                const float *b = index + 1 < length ? a + 2 : a;
                l = a[0] + (b[0] - a[0]) * fraction;
                r = a[1] + (b[1] - a[1]) * fraction;
                voice.position += voice.params.pitch;
                voice.active = voice.position < static_cast<double>(length);
            }
            const float gain = voice.params.gain * gain_;
            left += l * gain;
            right += r * gain;
        }
        left = limit(left);
        right = limit(right);
        out[frame * 2] = static_cast<std::int16_t>(std::lrint(left * 32767.0f));
        out[frame * 2 + 1] = static_cast<std::int16_t>(std::lrint(right * 32767.0f));
    }

    const auto end = voices_.begin() + static_cast<std::ptrdiff_t>(voice_count_);
    const auto kept = std::remove_if(voices_.begin(), end, [](const Voice &v) { return !v.active; });
    voice_count_ = static_cast<std::size_t>(kept - voices_.begin());
    playing_.store(voice_count_ > 0, std::memory_order_release);
    tail_.store(tail, std::memory_order_release);
}

} // namespace pe::audio
