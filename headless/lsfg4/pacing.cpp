// SPDX-License-Identifier: GPL-3.0-or-later
// Adapted from PS5SXP ps5_framegen_pacing.h, Copyright (C) 2026 swordpdf.
#include "pacing.h"
#include "diagnostics.h"
#include "display_refresh.h"

#include <algorithm>
#include <cstdio>

namespace Eden {

bool Lsfg4Pacer::Select(Mode next, double refreshes) {
    if (mode_ != next) {
        mode_ = next;
        const char* status = next == Mode::Active ? "generating" :
                             next == Mode::NoRoom ? "no room for 2x" :
                             next == Mode::Cooling ? "slowdown, holding original frames" :
                             next == Mode::Unsteady ? "unstable cadence" : "reset";
        char line[160];
        std::snprintf(line, sizeof(line), "LSFG 4: %s, display %.2f Hz, %.2f refreshes per input",
                      status, output_ / 1000.0, refreshes);
        Report("framegen", line);
    }
    return next == Mode::Active;
}

// Adapt PS5SXP's speed check to PE's once-per-second emulation sample.
// After three slow seconds compare with real frames alone. A game that is
// slow on its own should not repeatedly lose interpolation for that reason.
bool Lsfg4Pacer::Cooling(Clock::time_point now) {
    using namespace std::chrono_literals;
    const auto sample = Display::speed_sample.load(std::memory_order_acquire);
    if (sample == speed_sample_ && (resume_ == Clock::time_point{} || now < resume_))
        return resume_ != Clock::time_point{};
    speed_sample_ = sample;
    const double speed = Display::speed_percent.load(std::memory_order_relaxed);
    const bool generated = generated_;
    generated_ = false;
    if (resume_ != Clock::time_point{}) {
        if (now < resume_ && speed > 0 && now >= resume_ - std::chrono::seconds(pause_seconds_) + 2s) {
            paused_sum_ += speed;
            ++paused_samples_;
        }
        if (now < resume_) return true;
        const double normal = paused_samples_ ? paused_sum_ / paused_samples_ : speed;
        if (normal >= 97 && normal >= slow_sum_ / 3 + 3) {
            pause_seconds_ = std::min(160u, pause_seconds_ * 2);
            floor_ = 95;
        } else {
            floor_ = std::clamp(normal - 3, 0.0, 95.0);
            pause_seconds_ = 10;
        }
        char line[160];
        std::snprintf(line, sizeof(line), "LSFG 4: speed with 2x %.1f%%, original %.1f%%, next pause %us",
                      slow_sum_ / 3, normal, pause_seconds_);
        Report("framegen", line);
        floor_until_ = now + 60s;
        resume_ = {};
        slow_ = paused_samples_ = 0;
        slow_sum_ = paused_sum_ = 0;
        return false;
    }
    if (now >= floor_until_) floor_ = 95;
    if (now >= floor_until_ + 240s) pause_seconds_ = 10;
    if (!generated || !(speed > 0 && speed < floor_)) {
        slow_ = 0;
        slow_sum_ = 0;
        return false;
    }
    slow_sum_ += speed;
    if (++slow_ < 3) return false;
    resume_ = now + std::chrono::seconds(pause_seconds_);
    return true;
}

void Lsfg4Pacer::TraceFrame(bool storage, bool room, bool presented) {
    auto& t = trace_;
    const auto now = Clock::now();
    if (!t.frames) t.start = now;
    ++t.frames;
    t.no_storage += !storage;
    t.no_room += !room;
    t.presented += presented;
    const double elapsed = std::chrono::duration<double>(now - t.start).count();
    if (elapsed < 5.0) return;
    char line[640];
    std::snprintf(line, sizeof(line),
        "LSFG 4 diag %.2fs: inputs=%u no_storage=%u no_extra_slot=%u samples=%u "
        "capture=%u generated_presents=%u window=%u/8 tick=%llu delta=%llu "
        "display=%.2fHz guest=%.2fHz max_gap=%.1fms resets=%u "
        "output_change=%u guest_change=%u skip_change=%u invalid_rate=%u "
        "zero_ticks=%u jump_ticks=%u long_gap=%u vi_now=%llu cadence_breaks=%u held_inputs=%u",
        elapsed, t.frames, t.no_storage, t.no_room, t.samples, t.captures, t.presented,
        count_, static_cast<unsigned long long>(tick_), static_cast<unsigned long long>(t.delta),
        output_ / 1000.0, game_ / 1000.0, t.longest_ms, t.resets,
        t.output_change, t.game_change, t.skips, t.invalid, t.zero, t.jump, t.gap,
        static_cast<unsigned long long>(Display::vi_tick.load(std::memory_order_relaxed)),
        t.breaks, t.holds);
    Report("framegen", line);
    t = {};
}

bool Lsfg4Pacer::Capture(Display::CompositeStamp stamp) {
    // Wall time only vetoes interpolation. Measure cadence in guest VI ticks so
    // display back-pressure cannot turn a 60 Hz title into a 30 Hz input.
    const auto now = Clock::now();
    // Match Eden's long-pause cutoff and recovery. The VI stamp, not a
    // blocked present, still determines whether there is room for 2x.
    constexpr double pause = 0.100;
    constexpr auto recovery = std::chrono::seconds(1);
    const bool first = last_ == Clock::time_point{};
    const double seconds = std::chrono::duration<double>(now - last_).count();
    last_ = now;
    const int output = Display::output_millihertz.load(std::memory_order_relaxed);
    const auto [tick, game] = stamp;
    const auto ticks = tick - tick_;
    tick_ = tick;
    const auto skipped = Display::skipped_frames.load(std::memory_order_relaxed);
    ++trace_.samples;
    trace_.delta = ticks;
    if (!first) trace_.longest_ms = std::max(trace_.longest_ms, seconds * 1000.0);
    if (output != output_ || game != game_ || skipped != skipped_ || output <= 0 ||
        game <= 0 || ticks == 0 || ticks > 8 || seconds > pause) {
        Select(Mode::Warming, 0);
        auto trace = trace_;
        ++trace.resets;
        trace.output_change += output != output_;
        trace.game_change += game != game_;
        trace.skips += skipped != skipped_;
        trace.invalid += output <= 0 || game <= 0;
        trace.zero += ticks == 0;
        trace.jump += ticks > 8;
        trace.gap += !first && seconds > pause;
        *this = {};
        trace_ = trace;
        if (!first) stable_after_ = now + recovery;
        last_ = now;
        tick_ = tick;
        output_ = output;
        game_ = game;
        skipped_ = skipped;
        speed_sample_ = Display::speed_sample.load(std::memory_order_acquire);
        return false;
    }
    if (Cooling(now)) {
        count_ = 0;
        stable_after_ = now + recovery;
        return Select(Mode::Cooling, 0);
    }

    const double refreshes = ticks * static_cast<double>(output) / game;
    // A short catch-up burst must not pair frames across the stall. Do
    // not impose a seconds-long cooldown for one late or early VI tick.
    if (mean_seconds_ > 0 && seconds < mean_seconds_ / 3.0) {
        ++trace_.breaks;
        mean_seconds_ = 0;
        return Select(Mode::Unsteady, refreshes);
    }
    mean_seconds_ = mean_seconds_ == 0 ? seconds : mean_seconds_ + 0.25 * (seconds - mean_seconds_);
    if (refreshes < 1.97) {
        if (mode_ == Mode::Active) ++trace_.breaks;
        return Select(Mode::NoRoom, refreshes);
    }
    if (now < stable_after_) ++trace_.holds;
    if (count_ < 8) ++count_;
    if (count_ < 8 || now < stable_after_) return false;
    generated_ |= mode_ == Mode::Active; // first eligible input seeds history
    ++trace_.captures;
    return Select(Mode::Active, refreshes);
}

} // namespace Eden
