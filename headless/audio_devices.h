// SPDX-License-Identifier: GPL-3.0-or-later
// The PS5 AudioOut sink: Eden's in-process audio output adapter.
#pragma once
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <vector>
#include "audio_core/sink/sink.h"

namespace Eden {
class AudioStream final : public AudioCore::Sink::SinkStream {
public:
    AudioStream(AudioCore::Host&, u32 channels, const std::string&, AudioCore::Sink::StreamType);
    ~AudioStream() override;
    void Start(bool resume = false) override;
    void Stop() override;
    void Finalize() override;
    void AppendBuffer(AudioCore::Sink::SinkBuffer&, std::span<s16>) override;
    bool Healthy() const { return !failed; }
private:
    int handle = -1;
    std::atomic<bool> failed = false;
    bool in_flight = false;
    u64 output_frames = 0;
    u64 nonzero_frames = 0;
    std::mutex mutex;
    std::condition_variable_any wake;
    std::jthread worker;
};

class AudioSink final : public AudioCore::Sink::Sink {
public:
    AudioCore::Sink::SinkStream* AcquireSinkStream(AudioCore::Host&, u32, const std::string&,
                                                  AudioCore::Sink::StreamType) override;
    void CloseStream(AudioCore::Sink::SinkStream*) override;
    void CloseStreams() override { streams.clear(); }
    f32 GetDeviceVolume() const override { return device_volume; }
    void SetDeviceVolume(f32) override;
    void SetSystemVolume(f32) override;
private:
    std::vector<AudioCore::Sink::SinkStreamPtr> streams;
    float device_volume = 1.0f;
    float system_volume = 1.0f;
};
}
