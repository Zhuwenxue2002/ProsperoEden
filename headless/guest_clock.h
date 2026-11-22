// Eden PS5 port: a guest tick counter that gives when the game steps its frame rate down.
//
// Some games time their own frames with the system tick counter and choose their frame rate by
// it: a large open-world game shows a frame every two display refreshes while its frames take
// 33.3 ms, and goes to three refreshes (20 frames a second) after a few frames that took longer.
// On the console its heavy scenes need 34 to 37 ms a frame: a few percent over, for which the
// game gave up a third of its frame rate, tried again a second later, and gave up again.
//
// The counter the guest reads follows the clock at a rate of its own (Scale). When the game
// steps its frame rate down (a longer swap interval than the fastest one seen lately), the rate
// is lowered in 5% steps, by up to 15%, so that the game times the frames at its fast interval
// again: it keeps that interval and the frames are shown as they come (27 to 28 a second in
// those scenes instead of 20 to 22). At the fast interval the rate climbs back in 2% steps, so a
// game with headroom returns to the real clock and one that needs the give steps down again.
// Only what the guest reads from the counter stretches; the kernel's timeouts, the display and
// the audio keep the clock.
//
// The rate follows the game's own swap interval, never the host frame time: a slowed clock makes
// host frames later, and measuring that would keep the rate down for ever. A probe that steps
// the rate up and is answered by a step down remembers that rate and backs off before trying it
// again, so a heavy scene is not dropped to 20 every two seconds.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>

#include "common/cpu_features.h"

namespace Eden::GuestClock {
inline constexpr std::uint32_t kOne = 1u << 16;                  // rates are 16.16
inline constexpr std::uint32_t kLowest = (kOne * 85 + 50) / 100; // 15% is the most it gives
// A slower interval is a new baseline only after this many consecutive frames at it. Frames, not
// elapsed time: a loading gap submits nothing and must not count as time spent at the new rate.
inline constexpr unsigned kBaselineFrames = 12;
// A short stop (a shader being built, a hitch) keeps the old search and its backoff. A long stop
// is a scene change: the old interval is stale and the new scene starts on the real clock.
inline constexpr std::uint64_t kShortStopNs = 500'000'000ull;
inline constexpr std::uint64_t kSceneStopNs = 3'000'000'000ull;
// After a failed probe, the known-good rate is held for one normal frame-rate retry cycle
// (about a second) before the controller lowers it again.
inline constexpr std::uint64_t kProbeSettleNs = 1'500'000'000ull;
inline std::atomic<std::uint32_t> sequence{0};                   // odd while the three below change
inline std::atomic<std::uint64_t> host_base{0}, guest_base{0};
inline std::atomic<std::uint32_t> rate{kOne};
inline std::atomic<std::uint32_t> pending_log_rate{0};
inline std::atomic_flag writing = ATOMIC_FLAG_INIT;

// What the frame-rate search remembers between frames. Reset() clears it before a new game, so
// one game's give cannot follow another into its first seconds.
struct State {
    std::uint64_t last_frame_ns{};
    std::uint64_t slow_since_ns{};
    std::uint64_t last_change_ns{};
    std::uint64_t next_probe_ns{};
    std::uint64_t last_downshift_ns{};
    std::uint64_t downshift_lower_after_ns{};
    std::uint32_t last_downshift_rate{};
    std::uint32_t probe_base_rate{};
    unsigned probe_failures{};
    unsigned slow_frames{};
    int fast_interval{};
    bool in_downshift{};
    bool probe_pending{};
    std::uint64_t probe_window_end_ns{};
};
inline State state;

// The guest's reading for a reading of the clock's counter.
inline std::uint64_t Scale(std::uint64_t host) noexcept {
    for (;;) {
        const std::uint32_t before = sequence.load(std::memory_order_acquire);
        const std::uint64_t from = host_base.load(std::memory_order_relaxed);
        const std::uint64_t base = guest_base.load(std::memory_order_relaxed);
        const std::uint32_t now = rate.load(std::memory_order_relaxed);
        if ((before & 1) || sequence.load(std::memory_order_acquire) != before) continue;
        // A reading taken just before the rate changed: the counter never goes back.
        return host <= from ? base : base + (((host - from) * now) >> 16);
    }
}

// The counter goes on from where it is, at a new rate.
inline void SetRate(std::uint32_t next) noexcept {
    while (writing.test_and_set(std::memory_order_acquire)) {}
    const bool changed = rate.load(std::memory_order_relaxed) != next;
    if (changed) {
        const std::uint64_t host = static_cast<std::uint64_t>(Common::g_wall_clock.GetCNTPCT());
        const std::uint64_t guest = Scale(host);
        sequence.fetch_add(1, std::memory_order_acq_rel);
        host_base.store(host, std::memory_order_relaxed);
        guest_base.store(guest, std::memory_order_relaxed);
        rate.store(next, std::memory_order_relaxed);
        sequence.fetch_add(1, std::memory_order_acq_rel);
    }
    writing.clear(std::memory_order_release);
    // The frame submission path must not wait for a log write (a small console write can take
    // ~25 ms, close to a 30 Hz frame). Leave the last rate for LogChanges(), called by a thread
    // that is not submitting frames.
    if (changed) pending_log_rate.store(next, std::memory_order_release);
}

// Writes the last rate change, if any, from a thread outside the frame submission path.
inline void LogChanges() noexcept {
    const std::uint32_t next = pending_log_rate.exchange(0, std::memory_order_acq_rel);
    if (next != 0) {
        std::printf("EDEN_GUEST_CLOCK rate_permille=%u\n", static_cast<unsigned>(next) * 1000u / kOne);
    }
}

// A new game starts on the real clock and with no memory of the previous game's probes.
inline void Reset() noexcept {
    state = State{};
    SetRate(kOne);
}

// How long to wait before trying a rate again after 1, 2, ... failures: 4 s, 8 s, ... 60 s.
inline std::uint64_t ProbeBackoffNs(unsigned failures) noexcept {
    const unsigned shift = failures > 5 ? 5 : failures;
    const std::uint64_t backoff = 2'000'000'000ull << shift;
    return backoff > 60'000'000'000ull ? 60'000'000'000ull : backoff;
}

// The game hands a frame in (BufferQueueProducer::QueueBuffer), asking for it to be shown
// `swap_interval` refreshes of the guest's 60 Hz display after the last. One thread calls this.
//
// A longer interval than the fastest one seen lately means the game has stepped its frame rate
// down. The rate then falls 5% at a time (never below the floor) until the game asks for the fast
// interval again; at the fast interval it climbs 2% at a time, so the least give that keeps the
// game at that interval is found from the game's own behaviour, not from host timing.
inline void FrameQueued(int swap_interval) noexcept {
    const std::uint64_t now_ns = static_cast<std::uint64_t>(Common::g_wall_clock.GetTimeNS().count());

    if (swap_interval < 1 || swap_interval > 4) {
        SetRate(kOne);
        return;
    }
    // One refresh per frame is a 60 Hz game, not one that has stepped down. The give exists to
    // keep a game from dropping 30 to 20; at 60 Hz it would only turn 60 into 51 and run the
    // game 15% slow. Leave such a game at the real clock, and let a later 30 Hz mode start a
    // new baseline instead of reading as a step down from 60.
    if (swap_interval == 1) {
        SetRate(kOne);
        state = State{};
        state.last_frame_ns = now_ns;
        return;
    }

    // A gap with no frames is not time spent at a slow frame rate: it resets the baseline
    // counters instead of making the first frame after the stop look like a mode that has
    // already lasted for seconds.
    if (state.last_frame_ns != 0) {
        const std::uint64_t gap_ns = now_ns - state.last_frame_ns;
        if (gap_ns > kShortStopNs) {
            state.slow_frames = 0;
            state.slow_since_ns = 0;
            state.in_downshift = false;
            state.probe_pending = false;
            if (gap_ns > kSceneStopNs) {
                // A long stop is a scene change: the old interval and its probe history are
                // stale. Start the new scene on the real clock and let its first frame set the
                // baseline again.
                state = State{};
                SetRate(kOne);
            }
            // A short stop keeps the rate ceiling, the failure count and the scheduled probe:
            // a shader being built must not turn a 60 s backoff into a 2 s retry.
        }
    }
    state.last_frame_ns = now_ns;

    // The fastest interval the game has asked for lately. A slower mode that arrives frame after
    // frame for long enough is a new baseline, not a step down from the old one: the game has
    // settled at that rate, so it runs at the real clock and the search state of the old rate is
    // dropped.
    if (state.fast_interval == 0 || swap_interval <= state.fast_interval) {
        state.fast_interval = swap_interval;
        state.slow_frames = 0;
        state.slow_since_ns = 0;
    } else {
        if (state.slow_frames == 0) state.slow_since_ns = now_ns;
        ++state.slow_frames;
        if (state.slow_frames >= kBaselineFrames &&
            now_ns - state.slow_since_ns >= 3'000'000'000ull) {
            state.fast_interval = swap_interval;
            state.slow_frames = 0;
            state.slow_since_ns = 0;
            state.in_downshift = false;
            state.probe_pending = false;
            state.probe_failures = 0;
            state.last_downshift_rate = 0;
            state.next_probe_ns = 0;
            SetRate(kOne);
        }
    }

    const std::uint32_t current = rate.load(std::memory_order_relaxed);
    // A probe is only "failed" when the game steps down inside the observation window after the
    // rate was raised. A game that steps down on its own still gets the 5% give, but does not
    // lengthen the retry interval: only the controller's own experiments may do that.
    if (state.probe_pending && now_ns >= state.probe_window_end_ns) {
        state.probe_pending = false;
        // A full-speed observation that survives its window is a stronger result than a slower
        // probe: the old failure history no longer describes the scene, so the next failure
        // starts from the shortest backoff again.
        if (current == kOne) {
            state.probe_failures = 0;
            state.last_downshift_rate = 0;
        }
    }
    if (swap_interval > state.fast_interval) {
        if (!state.in_downshift) {
            state.in_downshift = true;
            state.last_downshift_ns = now_ns;
            if (state.probe_pending) {
                state.probe_pending = false;
                state.probe_failures = state.probe_failures < 6 ? state.probe_failures + 1 : 6;
                state.last_downshift_rate = current;
                state.next_probe_ns = now_ns + ProbeBackoffNs(state.probe_failures);
                // The probe rate failed; the rate before it was known to hold the fast interval.
                // Go back there first and only lower further if the game stays down.
                if (state.probe_base_rate != 0 && state.probe_base_rate < current) {
                    SetRate(state.probe_base_rate);
                }
                state.last_change_ns = now_ns;
                state.downshift_lower_after_ns = now_ns + kProbeSettleNs;
                return;
            }
            if (state.next_probe_ns <= now_ns) state.next_probe_ns = now_ns + 2'000'000'000ull;
            state.downshift_lower_after_ns = now_ns;
        }
        if (now_ns >= state.downshift_lower_after_ns &&
            now_ns - state.last_change_ns >= 250'000'000ull) {
            SetRate(current > kLowest + kOne / 20 ? current - kOne / 20 : kLowest);
            state.last_change_ns = now_ns;
        }
        return;
    }
    state.in_downshift = false;

    // A long stable stretch at the fast interval means the scene may have changed; forget the
    // old failure ceiling and let the search try the real clock again.
    if (state.last_downshift_rate != 0 && now_ns - state.last_downshift_ns >= 30'000'000'000ull) {
        // Keep the failure history: a scene that keeps answering probes with a step down must
        // wait longer each time. Only the rate ceiling is forgotten, once: a probe already
        // scheduled further out keeps its time, so a 60 s backoff is not shortened to 2 s.
        state.last_downshift_rate = 0;
        if (state.next_probe_ns <= now_ns) state.next_probe_ns = now_ns + 2'000'000'000ull;
    }

    if (current < kOne && now_ns >= state.next_probe_ns) {
        const std::uint32_t ceiling = state.last_downshift_rate
            ? state.last_downshift_rate - kOne / 100
            : kOne;
        std::uint32_t next = current + kOne / 50;
        if (next > ceiling) next = ceiling;
        if (next > current) {
            state.probe_base_rate = current;
            SetRate(next);
            state.last_change_ns = now_ns;
            state.next_probe_ns = now_ns + 2'000'000'000ull;
            state.probe_pending = true;
            state.probe_window_end_ns = now_ns + 2'000'000'000ull;
        } else {
            state.next_probe_ns = now_ns + ProbeBackoffNs(state.probe_failures ? state.probe_failures : 1);
        }
    }
}
} // namespace Eden::GuestClock
