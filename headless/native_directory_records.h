// SPDX-License-Identifier: GPL-3.0-or-later
// Mounted PS5 drives need larger directory reads than libc's iterator makes.
// Callers choose how to open the directory and whether they need file status.
#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <vector>

extern "C" int sceKernelGetdents(int, char*, int);

namespace Eden {
// Names refer to the current kernel read buffer. A visitor can stop the
// traversal by setting error, e.g. when a save entry cannot be inspected.
inline void VisitNativeDirectory(int fd, std::error_code& error, const auto& visit) {
    // FS service threads have small stacks.
    std::vector<char> buffer(65536);
    error.clear();
    for (;;) {
        const int count = sceKernelGetdents(fd, buffer.data(), static_cast<int>(buffer.size()));
        if (count == 0) return;
        if (count < 0 || count > static_cast<int>(buffer.size())) {
            error = std::make_error_code(std::errc::io_error);
            return;
        }
        for (std::size_t offset = 0; offset < static_cast<std::size_t>(count);) {
            constexpr auto name_offset = offsetof(dirent, d_name);
            const auto available = static_cast<std::size_t>(count) - offset;
            const char* record = buffer.data() + offset;
            std::uint16_t length = 0;
            if (available > name_offset)
                std::memcpy(&length, record + offsetof(dirent, d_reclen), sizeof(length));
            if (length <= name_offset || length > available) {
                error = std::make_error_code(std::errc::io_error);
                return;
            }
            const char* name = record + name_offset;
            const auto* end = static_cast<const char*>(std::memchr(name, 0, length - name_offset));
            if (!end || end == name || std::memchr(name, '/', end - name)) {
                error = std::make_error_code(std::errc::io_error);
                return;
            }
            const std::string_view entry{name, static_cast<std::size_t>(end - name)};
            if (entry != "." && entry != "..") {
                visit(entry, static_cast<unsigned char>(record[offsetof(dirent, d_type)]));
                if (error) return;
            }
            offset += length;
        }
    }
}

inline void VisitNativeDirectory(const char* path, std::error_code& error, const auto& visit) {
    const int fd = open(path, O_RDONLY | O_DIRECTORY);
    if (fd < 0) {
        error = {errno, std::generic_category()};
        return;
    }
    struct Close { int fd; ~Close() { close(fd); } } close_fd{fd};
    VisitNativeDirectory(fd, error, visit);
}

// Callers that inspect each path themselves need neither sorting nor stat
// here. Never return a partial save listing or cleanup candidate list.
inline bool ListNativeNames(const std::string& folder, std::vector<std::string>* names) {
    std::error_code error;
    names->clear();
    VisitNativeDirectory(folder.c_str(), error, [&](std::string_view name, unsigned char) {
        names->emplace_back(name);
    });
    if (error) names->clear();
    return !error;
}
} // namespace Eden
