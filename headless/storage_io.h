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
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace Eden::Storage {
enum class ReadResult { Ok, Missing, Error };

// PS5 titles cannot use lstat. O_NOFOLLOW protects the last component,
// so callers walking a tree must inspect each directory as they go.
inline bool IsDirectoryNoFollow(const std::string& path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    ::close(fd);
    return true;
}

inline bool StatNoFollow(const std::string& path, struct stat& info) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    const bool ok = ::fstat(fd, &info) == 0;
    const int error = errno;
    ::close(fd);
    if (!ok) errno = error;
    return ok;
}

// A streaming reader also closes on early returns and allocation failures.
inline auto OpenRead(const std::string& path) {
    const auto close = [](std::FILE* file) { std::fclose(file); };
    return std::unique_ptr<std::FILE, decltype(close)>(std::fopen(path.c_str(), "rb"), close);
}

// A missing file can be initialized. A failed or partial read must never be
// interpreted as a new profile, an empty save configuration or an empty queue.
inline ReadResult Read(const std::string& path, std::string& contents,
                       std::size_t limit = std::string::npos) {
    contents.clear();
    auto file = OpenRead(path);
    if (!file) return errno == ENOENT ? ReadResult::Missing : ReadResult::Error;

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

// Missing and unreadable launcher assets both select the caller's fallback.
inline bool ReadAsset(const std::string& path, std::string& contents, std::size_t limit = 64u << 20) {
    return Read(path, contents, limit) == ReadResult::Ok;
}

// Close the staging file before renaming it. Buffered writes can fail on close
// even if fwrite accepted the entire input (for example on a full drive).
inline bool ReplaceWith(const std::string& path, const auto& write) {
    const std::string temporary = path + ".tmp";
    // Never truncate a file reached via a stale temporary link. Writers of
    // this path are serialized, so an old staging file can be unlinked.
    constexpr int flags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW;
    int fd = ::open(temporary.c_str(), flags, 0666);
    if (fd < 0 && errno == EEXIST && ::unlink(temporary.c_str()) == 0)
        fd = ::open(temporary.c_str(), flags, 0666);
    if (fd < 0) return false;
    auto* file = ::fdopen(fd, "wb");
    if (!file) {
        ::close(fd);
        ::unlink(temporary.c_str());
        return false;
    }
    struct Pending {
        std::FILE* file;
        const std::string& path;
        bool committed = false;
        ~Pending() {
            if (file) std::fclose(file);
            if (!committed) ::unlink(path.c_str());
        }
    } pending{file, temporary};
    if (!write(file)) return false;
    const bool flushed = std::fflush(file) == 0;
    const bool closed = std::fclose(file) == 0;
    pending.file = nullptr;
    pending.committed = flushed && closed && std::rename(temporary.c_str(), path.c_str()) == 0;
    return pending.committed;
}

inline bool Replace(const std::string& path, std::string_view contents) {
    return ReplaceWith(path, [&](std::FILE* file) {
        return contents.empty() || std::fwrite(contents.data(), 1, contents.size(), file) == contents.size();
    });
}
} // namespace Eden::Storage
