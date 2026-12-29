// SPDX-License-Identifier: GPL-3.0-or-later
// Durable part of the download queue. Progress and worker state are rebuilt
// from the catalog and staged files on startup.
#pragma once

#include "remote/json_fields.h"
#include "remote/remote.h"
#include "storage_io.h"

#include <cstdint>
#include <deque>
#include <set>
#include <string>
#include <utility>

namespace Eden::Remote::DownloadQueue {
struct Entry {
    std::uint64_t serial = 0;
    std::string source;
    std::string id;
    State state = State::queued;
    std::uint64_t done = 0;
    std::uint64_t total = 0;
    std::string error;
};
using Entries = std::deque<Entry>;

// Cleanup relies on this list to tell an abandoned transfer from a paused
// one. Do not publish even a valid prefix of a broken queue.
inline Storage::ReadResult Load(const std::string& path, Entries& entries) {
    std::string text;
    const auto read = Storage::Read(path, text);
    if (read != Storage::ReadResult::Ok) return read;
    const auto list = nlohmann::json::parse(text, nullptr, false);
    if (!list.is_array()) return Storage::ReadResult::Error;
    Entries loaded;
    std::set<std::pair<std::string, std::string>> seen;
    for (const auto& item : list) {
        Entry entry;
        entry.source = JsonFields::Text(item, "source");
        entry.id = JsonFields::Text(item, "id");
        if (entry.source.empty() || entry.id.empty()) return Storage::ReadResult::Error;
        if (seen.emplace(entry.source, entry.id).second) loaded.push_back(std::move(entry));
    }
    entries.swap(loaded);
    return Storage::ReadResult::Ok;
}

// Only publish a change in memory after the file has been replaced, so
// callers can safely schedule deletion of a cancelled game's staging files.
inline bool Commit(const std::string& path, Entries& entries, Entries next) {
    auto list = nlohmann::json::array();
    for (const auto& entry : next) list.push_back({{"source", entry.source}, {"id", entry.id}});
    if (!Storage::Replace(path, list.dump())) return false;
    entries.swap(next);
    return true;
}
} // namespace Eden::Remote::DownloadQueue
