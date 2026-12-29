// SPDX-License-Identifier: GPL-3.0-or-later
#include "remote/download_files.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <sys/stat.h>
#include <unistd.h>

namespace Eden::Remote::DownloadFiles {
// PS5 titles cannot use lstat. Open each component in order since O_NOFOLLOW
// only applies to the last component of a path.
bool IsDirectory(const std::string& path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    ::close(fd);
    return true;
}

Staging::Staging(const Paths& paths, const std::string& source, const std::string& id)
    : root(paths.downloads), server(root + "/" + Catalog::PathComponent(source)),
      game(server + "/" + Catalog::PathComponent(id)) {}

bool Staging::Prepare() const {
    for (const auto* path : {&root, &server, &game}) {
        if (::mkdir(path->c_str(), 0777) != 0 && (errno != EEXIST || !IsDirectory(*path))) return false;
    }
    return true;
}

bool Staging::Ready() const {
    return IsDirectory(root) && IsDirectory(server) && IsDirectory(game);
}

void Staging::Remove(const std::vector<std::string>& names) const {
    if (!Ready()) return;
    for (const auto& name : names)
        if (Catalog::GameFileName(name)) (void)::unlink((game + "/" + name).c_str());
    (void)::rmdir(game.c_str());
    (void)::rmdir(server.c_str());
    (void)::rmdir(root.c_str());
}

std::int64_t Size(const std::string& path, std::error_code& error) {
    error.clear();
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        if (errno != ENOENT) error = {errno, std::generic_category()};
        return -1;
    }
    struct stat info {};
    if (::fstat(fd, &info) != 0) error = {errno, std::generic_category()};
    ::close(fd);
    if (error) return -1;
    if (!S_ISREG(info.st_mode)) {
        error = std::make_error_code(std::errc::invalid_argument);
        return -1;
    }
    return static_cast<std::int64_t>(info.st_size);
}

std::int64_t File::InstalledSize(std::error_code& error) const {
    const auto size = Size(target, error);
    return size >= 0 || error ? size : Size(legacy, error);
}

std::uint64_t File::Present() const {
    std::error_code ignored;
    const auto size = InstalledSize(ignored);
    if (size >= 0) return static_cast<std::uint64_t>(size);
    return static_cast<std::uint64_t>(std::max<std::int64_t>(0, Size(staged, ignored)));
}

Batch::Batch(const Paths& paths, const Game& game)
    : staging(paths, game.source, game.id), folder(paths.roms + "/" + GameFolder(game.file, game.id)) {
    files.reserve(game.parts.size());
    for (const bool update : {true, false}) {
        for (const auto& part : game.parts) {
            if (part.update != update) continue;
            const auto& legacy = update ? paths.updates : paths.roms;
            files.push_back({{part.id, part.name, part.size, update ? FileKind::update : FileKind::game},
                             staging.game + "/" + part.name, folder + "/" + part.name, legacy + "/" + part.name});
        }
    }
}

std::uint64_t Batch::Present() const {
    std::uint64_t bytes = 0;
    for (const auto& file : files) bytes += file.Present();
    return bytes;
}

bool Batch::Publish(std::string* error) const {
    // A drive may have disconnected while the remaining parts downloaded.
    // Preflight the entire group before the first rename.
    if (!staging.Ready()) {
        *error = "Cannot access " + staging.game;
        return false;
    }
    std::error_code ec;
    for (const auto& file : files) {
        if (file.InstalledSize(ec) >= 0) continue;
        if (ec) {
            *error = "Cannot check the installed file " + file.source.name;
            return false;
        }
        const auto size = Size(file.staged, ec);
        if (size <= 0 || (file.source.size && static_cast<std::uint64_t>(size) != file.source.size)) {
            *error = "The download is incomplete: " + file.source.name;
            return false;
        }
    }
    bool ready = false;
    for (const auto& file : files) {
        // A file copied by hand during the transfer takes precedence.
        if (file.InstalledSize(ec) >= 0) {
            if (Size(file.staged, ec) >= 0) (void)std::remove(file.staged.c_str());
            continue;
        }
        if (!ec && !ready) {
            std::filesystem::create_directories(folder, ec);
            ready = !ec && IsDirectory(folder);
        }
        if (ec || !ready || std::rename(file.staged.c_str(), file.target.c_str()) != 0) {
            *error = "Cannot move the download into " + folder;
            return false;
        }
    }
    return true;
}
} // namespace Eden::Remote::DownloadFiles
