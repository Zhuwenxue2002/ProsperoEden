// SPDX-License-Identifier: GPL-3.0-or-later
#include "remote/download_files.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <sys/stat.h>

namespace Eden::Remote::DownloadFiles {
std::string Staging(const Paths& paths, const std::string& source, const std::string& id) {
    return paths.downloads + "/" + Catalog::PathComponent(source) + "/" + Catalog::PathComponent(id);
}

std::int64_t Size(const std::string& path, std::error_code& error) {
    error.clear();
    struct stat info {};
    if (stat(path.c_str(), &info) != 0) {
        if (errno != ENOENT) error = {errno, std::generic_category()};
        return -1;
    }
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
    : staging(Staging(paths, game.source, game.id)), folder(paths.roms + "/" + GameFolder(game.file, game.id)) {
    files.reserve(game.parts.size());
    for (const bool update : {true, false}) {
        for (const auto& part : game.parts) {
            if (part.update != update) continue;
            const auto& legacy = update ? paths.updates : paths.roms;
            files.push_back({{part.id, part.name, part.size, update ? FileKind::update : FileKind::game},
                             staging + "/" + part.name, folder + "/" + part.name, legacy + "/" + part.name});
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
            ready = !ec;
        }
        if (ec || std::rename(file.staged.c_str(), file.target.c_str()) != 0) {
            *error = "Cannot move the download into " + folder;
            return false;
        }
    }
    return true;
}
} // namespace Eden::Remote::DownloadFiles
