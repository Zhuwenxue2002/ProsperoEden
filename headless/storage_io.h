// SPDX-License-Identifier: GPL-3.0-or-later
// Whole-file I/O for PE configuration, metadata and assets. Callers own the
// parent directory and serialize changes to the same file.
#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>

namespace Eden::Storage {
enum class ReadResult { Ok, Missing, Error };

// A missing file can be initialized. A failed or partial read must never be
// interpreted as a new profile, an empty save configuration or an empty queue.
inline ReadResult Read(const std::string& path, std::string& contents,
                       std::size_t limit = std::string::npos) {
    contents.clear();
    const auto close = [](std::FILE* file) { std::fclose(file); };
    auto* input = std::fopen(path.c_str(), "rb");
    if (!input) return errno == ENOENT ? ReadResult::Missing : ReadResult::Error;

    std::unique_ptr<std::FILE, decltype(close)> file(input, close);
    char buffer[4096];
    while (const auto count = std::fread(buffer, 1, sizeof(buffer), file.get())) {
        if (count > limit - contents.size()) {
            contents.clear();
            return ReadResult::Error;
        }
        contents.append(buffer, count);
    }
    if (std::ferror(file.get())) {
        contents.clear();
        return ReadResult::Error;
    }
    return ReadResult::Ok;
}

inline std::string ReadOrEmpty(const std::string& path) {
    std::string contents;
    Read(path, contents);
    return contents;
}

// Close the staging file before renaming it. Buffered writes can fail on close
// even if fwrite accepted the entire input (for example on a full drive).
inline bool Replace(const std::string& path, std::string_view contents) {
    const std::string temporary = path + ".tmp";
    std::FILE* file = std::fopen(temporary.c_str(), "wb");
    if (!file) return false;
    const bool written = contents.empty() ||
        std::fwrite(contents.data(), 1, contents.size(), file) == contents.size();
    const bool flushed = std::fflush(file) == 0;
    const bool closed = std::fclose(file) == 0;
    if (written && flushed && closed && std::rename(temporary.c_str(), path.c_str()) == 0) return true;
    std::remove(temporary.c_str());
    return false;
}
} // namespace Eden::Storage
