// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../display_refresh.h"

#include <chrono>
#include <cstdint>

namespace Eden {

// Renderer-thread only. Sample real composites, never intermediate presents.
class Lsfg4Pacer {
public:
    bool Capture(Display::CompositeStamp stamp);
    void TraceFrame(bool storage, bool room, bool presented);

private:
    using Clock = std::chrono::steady_clock;
    enum class Mode { Warming, NoRoom, Unsteady, Cooling, Active };
    bool Select(Mode next, double refreshes);

    bool Cooling(Clock::time_point now);
    Clock::time_point last_{}, resume_{}, floor_until_{};
    Clock::time_point stable_after_{};
    unsigned speed_sample_{}, slow_{}, pause_seconds_{10};
    double floor_{95}, slow_sum_{}, paused_sum_{};
    unsigned paused_samples_{};
    bool generated_{};

    std::uint64_t tick_{};
    double mean_seconds_{};
    unsigned count_{}, skipped_{};
    int output_{}, game_{};
    Mode mode_ = Mode::Warming;

    // Preserve the observation window across repeated warm-up resets.
    struct Trace {
        Clock::time_point start{};
        unsigned frames{}, no_storage{}, no_room{}, samples{}, resets{}, captures{}, presented{};
        unsigned output_change{}, game_change{}, skips{}, invalid{}, zero{}, jump{}, gap{};
        unsigned holds{}, breaks{};
        std::uint64_t delta{};
        double longest_ms{};
    } trace_;
};

} // namespace Eden
