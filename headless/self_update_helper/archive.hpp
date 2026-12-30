// ps5-native-app-boilerplate - ZIP artifacts: validated from the directory, then unpacked.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace self_update
{
// Validate the directory once. Before writing, prepare receives the declared
// unpacked size for the free-space check and progress display. The caller
// removes the staging folder on failure.
bool extract_archive(const std::string &path, std::string_view title,
                     const std::string &destination, const std::atomic<bool> &cancelled,
                     std::atomic<std::uint64_t> &written, std::string &error,
                     const std::function<bool(std::uint64_t)> &prepare);
} // namespace self_update
