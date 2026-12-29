// ProsperoEden - Audio output thread through sceAudioOut.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pe/platform/audio_out.hpp"

#include "pe/core/log.hpp"
#include "native_audio.hpp"

extern "C"
{
    int sceKernelUsleep(unsigned int microseconds);
}

namespace pe::ps5
{

namespace
{

constexpr int kSystemUser = 0xff;
constexpr int kPortMain = 0;
constexpr int kGrainFrames = ::ps5::native_audio::kAudioOutGrain;
static_assert(audio::kSampleRate == ::ps5::native_audio::kAudioOutRate);

} // namespace

AudioOut::~AudioOut()
{
    stop();
}

bool AudioOut::start(audio::Mixer &mixer)
{
    handle_ = sceAudioOutOpen(kSystemUser, kPortMain, 0, kGrainFrames, audio::kSampleRate,
                              ::ps5::native_audio::kAudioOutStereoS16);
    if (handle_ < 0)
    {
        sys::log("audio sceAudioOutOpen=0x%08x", static_cast<unsigned>(handle_));
        handle_ = -1;
        return false;
    }
    mixer_ = &mixer;
    stop_.store(false);
    // Never name threads: pthread_setname_np hangs on this platform.
    if (pthread_create(&thread_, nullptr, &AudioOut::thread_main, this) != 0)
    {
        sys::log("audio thread creation failed");
        sceAudioOutClose(handle_);
        handle_ = -1;
        return false;
    }
    running_ = true;
    sys::log("audio open handle=%d grain=%d rate=%d", handle_, kGrainFrames,
             audio::kSampleRate);
    return true;
}

void *AudioOut::thread_main(void *self)
{
    static_cast<AudioOut *>(self)->run();
    return nullptr;
}

void AudioOut::run()
{
    alignas(64) std::int16_t grain[kGrainFrames * 2];
    unsigned errors = 0;
    while (!stop_.load(std::memory_order_relaxed))
    {
        mixer_->render(grain, kGrainFrames);
        if (sceAudioOutOutput(handle_, grain) < 0)
        {
            ++errors;
            sceKernelUsleep(5000);
        }
    }
    sceAudioOutOutput(handle_, nullptr); // drain the queued grain
    if (errors)
        sys::log("audio output errors=%u", errors);
}

void AudioOut::stop()
{
    if (running_)
    {
        stop_.store(true);
        pthread_join(thread_, nullptr);
        running_ = false;
    }
    if (handle_ >= 0)
        sceAudioOutClose(handle_);
    handle_ = -1;
}

} // namespace pe::ps5
