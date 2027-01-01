// ProsperoEden - Choices shared by Settings, per-game options and the session summary.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "pe/core/strings.hpp"
#include "pe/ui/services.hpp"

#include <algorithm>
#include <iterator>
#include <string>
#include <tuple>
#include <vector>

namespace pe::ui
{

inline constexpr const char *kOutputs[] = {"1080p", "1440p", "2160p"};
inline constexpr const char *kFrameGenMethodNames[] = {"LSFG (Eden)", "MihawkGen", "LSFG 4 (PE)"};
inline constexpr const char *kFrameGenTargetNames[] = {"", "60", "90", "120", "144", "240"};
inline constexpr const char *kFrameGenMultiplierNames[] = {"2x", "3x", "4x"};

inline bool fixed_frame_gen(int method)
{
    return method == 1 || method == 2;
}

inline bool frame_gen_available(SettingsService &services, int method)
{
    switch (method)
    {
    case 0: return services.frame_gen_state() == 2;
    case 1: return services.mihawkgen_state() == 2;
    case 2: return services.lsfg4_state() == 2;
    default: return false;
    }
}

inline std::string frame_gen_unavailable(int method)
{
    std::string message = tr("Unavailable");
    if (method == 2)
        message += " (Lossless.dll 3.3.0.0)";
    return message;
}

// The order is also used by GameSettings::performance and the switch animations.
inline constexpr bool Preferences::*kPerformanceFields[] = {
    &Preferences::block_list, &Preferences::async_shaders, &Preferences::fast_gpu,
    &Preferences::unsafe_cpu, &Preferences::unsafe_dma, &Preferences::reactive_flushing,
    &Preferences::skip_invalidation, &Preferences::compact_memory, &Preferences::static_compile};
static_assert(std::size(kPerformanceFields) == std::tuple_size_v<decltype(GameSettings::performance)>);

std::string performance_name(int row);

inline const char *on_off(bool value)
{
    return value ? tr("On") : tr("Off");
}

inline std::string percent(int value)
{
    return fill(tr("{0}%"), {std::to_string(value)});
}

inline std::string speed_name(int value)
{
    return value > 0 ? percent(value) : std::string{tr("Unlimited")};
}

inline std::string frame_target_name(int index)
{
    if (index <= 0)
        return tr("Auto");
    const int last = static_cast<int>(std::size(kFrameGenTargetNames)) - 1;
    return fill(tr("{0} Hz"), {kFrameGenTargetNames[std::min(index, last)]});
}

inline std::string pick(const std::vector<std::string> &values, int index, const char *fallback = "-")
{
    return index >= 0 && index < static_cast<int>(values.size()) ?
               values[static_cast<std::size_t>(index)] : std::string{fallback};
}

} // namespace pe::ui
