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
// those scenes instead of 20 to 22). At the fast interval the rate climbs back 2% every two
// seconds, so a game with headroom returns to the real clock and one that needs the give steps
// down again. Only what the guest reads from the counter stretches; the kernel's timeouts, the
// display and the audio keep the clock.
//
// The rate follows the game's own swap interval, never the host frame time: a slowed clock makes
// host frames later, and measuring that would keep the rate down for ever.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>

#include "common/cpu_features.h"

namespace Eden::GuestClock {
inline constexpr std::uint32_t kOne = 1u << 16;                  // rates are 16.16
inline constexpr std::uint32_t kLowest = (kOne * 85 + 50) / 100; // 15% is the most it gives
inline std::atomic<std::uint32_t> sequence{0};                   // odd while the three below change
inline std::atomic<std::uint64_t> host_base{0}, guest_base{0};
inline std::atomic<std::uint32_t> rate{kOne};
inline std::atomic_flag writing = ATOMIC_FLAG_INIT;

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
    if (changed) {
        std::printf("EDEN_GUEST_CLOCK rate_permille=%u\n", static_cast<unsigned>(next) * 1000u / kOne);
    }
}

// The game hands a frame in (BufferQueueProducer::QueueBuffer), asking for it to be shown
// `swap_interval` refreshes of the guest's 60 Hz display after the last. One thread calls this.
//
// A longer interval than the fastest one seen lately means the game has stepped its frame rate
// down. The rate then falls 5% at a time (never below the floor) until the game asks for the fast
// interval again; at the fast interval it climbs 2% every two seconds, so the least give that
// keeps the game at that interval is found from the game's own behaviour, not from host timing.
inline void FrameQueued(int swap_interval) noexcept {
    static std::uint64_t fast_seen_ns = 0, last_change_ns = 0;
    static int fast_interval = 0;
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
        fast_interval = 0;
        fast_seen_ns = now_ns;
        return;
    }

    // The fastest interval the game has asked for lately. A slower mode for more than three
    // seconds is a new baseline, not a step down from the old one.
    if (fast_interval == 0 || swap_interval <= fast_interval ||
        now_ns - fast_seen_ns > 3'000'000'000ull) {
        fast_interval = swap_interval;
        fast_seen_ns = now_ns;
    }

    const std::uint32_t current = rate.load(std::memory_order_relaxed);
    if (swap_interval > fast_interval) {
        // The game has stepped down: give a little more clock time, at most every 250 ms, until
        // it asks for the fast interval again.
        if (now_ns - last_change_ns >= 250'000'000ull) {
            SetRate(current > kLowest + kOne / 20 ? current - kOne / 20 : kLowest);
            last_change_ns = now_ns;
        }
        return;
    }

    // At the fast interval, try to return to the real clock. A game with headroom keeps the fast
    // interval and climbs; one that needs the give steps down again and is caught above.
    if (current < kOne && now_ns - last_change_ns >= 2'000'000'000ull) {
        SetRate(current + kOne / 50 < kOne ? current + kOne / 50 : kOne);
        last_change_ns = now_ns;
    }
}
} // namespace Eden::GuestClock
