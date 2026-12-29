// SPDX-License-Identifier: GPL-3.0-or-later
// pending.json outlives the launcher. Keep each profile's game queued from
// launch until its post-game sync finishes, including across restarts.
#pragma once

#include "file_names.h"
#include "remote/json_fields.h"
#include "storage_io.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Eden::SaveSync {
struct Job {
    std::string profile;
    std::string file;
    bool operator==(const Job&) const = default;

    bool Valid() const {
        return profile.size() == 32 && profile.find_first_not_of('0') != std::string::npos &&
               std::all_of(profile.begin(), profile.end(), [](unsigned char c) { return std::isxdigit(c); }) &&
               ValidRomPath(file);
    }
};
using Jobs = std::vector<Job>;

// A damaged list cannot safely be rewritten from a partial set of entries.
inline std::optional<Jobs> ReadPending(const std::string& path) {
    std::string text;
    const auto status = Storage::Read(path, text);
    if (status == Storage::ReadResult::Missing) return Jobs{};
    if (status != Storage::ReadResult::Ok) return std::nullopt;
    const auto list = nlohmann::json::parse(text, nullptr, false);
    if (!list.is_array()) return std::nullopt;
    Jobs jobs;
    jobs.reserve(list.size());
    using Remote::JsonFields::Text;
    for (const auto& item : list) {
        Job job{Text(item, "profile"), Text(item, "file")};
        if (!job.Valid()) return std::nullopt;
        jobs.push_back(std::move(job));
    }
    return jobs;
}

inline bool SetPending(const std::string& path, const Job& job, bool pending) {
    static std::mutex mutex;
    const std::lock_guard lock(mutex);
    if (!job.Valid()) return false;
    auto jobs = ReadPending(path);
    if (!jobs) return false;
    if (pending) {
        if (std::find(jobs->begin(), jobs->end(), job) != jobs->end()) return true;
        jobs->push_back(job);
    } else {
        if (std::erase(*jobs, job) == 0) return true;
        if (jobs->empty()) return std::remove(path.c_str()) == 0;
    }
    auto list = nlohmann::json::array();
    for (const auto& [profile, file] : *jobs) list.push_back({{"profile", profile}, {"file", file}});
    std::error_code ec;
    const auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    return !ec && Storage::Replace(path, list.dump(2) + "\n");
}
} // namespace Eden::SaveSync
