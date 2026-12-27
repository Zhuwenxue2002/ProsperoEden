// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <vector>

namespace Eden {
using Lsfg4Resources = std::map<uint32_t, std::vector<uint8_t>>;
bool ValidateLsfg4(const std::map<uint32_t, std::span<const uint8_t>>& spans, Lsfg4Resources* out);
}

namespace VideoCore::FrameGen {
// A null output probes compatibility without retaining any DLL contents.
bool ReadLsfg4Resources(const std::filesystem::path& path, Eden::Lsfg4Resources* out);
}
