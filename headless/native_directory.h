// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "native_directory_records.h"

#include <cstdio>
#include <filesystem>
#include <string_view>
#include <system_error>
#include <vector>

namespace Eden {
inline std::vector<std::filesystem::directory_entry> ReadNativeDirectory(
        const std::filesystem::path& path, std::error_code& error) {
    std::vector<std::filesystem::directory_entry> entries;
    VisitNativeDirectory(path.c_str(), error, [&](std::string_view name, unsigned char) {
        entries.emplace_back(path / name, error);
        // Native lstat is denied even for readable app files. Eden's
        // directory callbacks use followed status, which stat supports.
        if (error == std::errc::operation_not_permitted) {
            const auto status = entries.back().status(error);
            if (!error && !std::filesystem::exists(status))
                error = std::make_error_code(std::errc::no_such_file_or_directory);
        }
    });
    if (error) {
        std::fprintf(stderr, "EDEN_DIRECTORY read error=%d path=%s\n", error.value(), path.c_str());
        return {};
    }
    return entries;
}
} // namespace Eden
