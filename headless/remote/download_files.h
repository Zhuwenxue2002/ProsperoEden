// SPDX-License-Identifier: GPL-3.0-or-later
// Resolve a game's download paths once. Keep the base game out of the
// library until all of its updates and DLC have reached their destinations.
#pragma once

#include "remote/remote.h"

#include <cstdint>
#include <string>
#include <system_error>
#include <vector>

namespace Eden::Remote::DownloadFiles {
bool IsDirectory(const std::string& path);

struct Staging {
    Staging(const Paths& paths, const std::string& source, const std::string& id);
    std::string root;
    std::string server;
    std::string game;

    bool Prepare() const;
    bool Ready() const;
    void Remove(const std::vector<std::string>& names) const;
};

// -1 with a clear error means missing. Other stat errors must not allow a
// rename over a file that might already be on the drive.
std::int64_t Size(const std::string& path, std::error_code& error);

struct File {
    SourceFile source;
    std::string staged;
    std::string target;
    std::string legacy; // installations predating game folders

    std::int64_t InstalledSize(std::error_code& error) const;
    std::uint64_t Present() const;
};

struct Batch {
    Batch(const Paths& paths, const Game& game);
    Staging staging;
    std::string folder;
    std::vector<File> files; // in publication order, game last

    std::uint64_t Present() const;
    bool Publish(std::string* error) const;
};
} // namespace Eden::Remote::DownloadFiles
