// SPDX-License-Identifier: GPL-3.0-or-later
#include "remote/save_backup.h"
#include "storage_io.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <utility>
#include <vector>

namespace Eden::Remote::SaveBackup {
namespace fs = std::filesystem;
namespace {
constexpr std::size_t kBackups = 3;

std::string Note(const SyncPlaces& places, const std::string& title) {
    return places.backups + "/" + title + ".replacing";
}

// Only prune after the incoming save is live. Always keep this backup even if
// the clock moved backwards. Do not guess which copy is oldest on stat errors.
void Prune(const SyncPlaces& places, const std::string& folder, const std::string& newest) {
    std::error_code status;
    fs::last_write_time(newest, fs::file_time_type::clock::now(), status);
    std::vector<std::string> names;
    if (!places.lister || !places.lister(folder, &names)) return;
    std::vector<std::pair<fs::file_time_type, std::string>> older;
    for (const auto& name : names) {
        const std::string path = folder + "/" + name;
        if (path == newest) continue;
        const bool directory = fs::is_directory(path, status);
        if (status) return;
        if (!directory) continue;
        const auto time = fs::last_write_time(path, status);
        if (status) return;
        older.emplace_back(time, path);
    }
    std::sort(older.begin(), older.end());
    for (std::size_t i = 0; i + kBackups <= older.size(); ++i)
        fs::remove_all(older[i].second, status);
}
} // namespace

bool Recover(const SyncPlaces& places, const std::string& title, std::string* error) {
    const std::string note = Note(places, title);
    std::string backup;
    const auto read = Storage::Read(note, backup, 4096);
    if (read == Storage::ReadResult::Missing) return true;
    if (read != Storage::ReadResult::Ok) {
        *error = "Cannot read the save recovery record " + note;
        return false;
    }
    // The original may not have moved yet, or the new save may already be live.
    // In either case a live save takes precedence over the recovery record.
    std::error_code status;
    const bool live = fs::exists(places.save, status);
    if (status || (live && !fs::is_directory(places.save, status))) {
        *error = "Cannot check the console's save data at " + places.save;
        return false;
    }
    if (!live) {
        if (backup.ends_with('\n')) backup.pop_back();
        const fs::path path(backup);
        if (backup.find('\0') != std::string::npos || path.parent_path() != fs::path(places.backups) / title ||
            !path.has_filename() || path.filename() == "." || path.filename() == ".." ||
            !fs::is_directory(path, status) || std::rename(backup.c_str(), places.save.c_str()) != 0) {
            *error = "Cannot restore the console's save data. Recovery record kept at " + note;
            return false;
        }
    }
    if (std::remove(note.c_str()) != 0) {
        *error = "Cannot clear the save recovery record " + note;
        return false;
    }
    return true;
}

bool Install(const std::string& incoming, const SyncPlaces& places, const std::string& title,
             std::string* error) {
    std::error_code status;
    const bool had = fs::exists(places.save, status);
    if (status || (had && !fs::is_directory(places.save, status))) {
        *error = "Cannot check the console's save data at " + places.save;
        return false;
    }
    const std::string folder = places.backups + "/" + title;
    const std::string note = Note(places, title);
    std::string backup;
    if (had) {
        char stamp[32]{};
        const std::time_t now = std::time(nullptr);
        std::tm utc{};
        if (!gmtime_r(&now, &utc) || !std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &utc)) {
            *error = "Cannot timestamp the save backup";
            return false;
        }
        fs::create_directories(folder, status);
        if (status) {
            *error = "Cannot create the save backup folder " + folder;
            return false;
        }
        backup = folder + "/" + stamp;
        for (int n = 2; fs::exists(backup, status); ++n)
            backup = folder + "/" + stamp + "-" + std::to_string(n);
        if (status || !Storage::Replace(note, backup + "\n")) {
            *error = "Cannot prepare a backup of the console's save data in " + folder;
            return false;
        }
        if (std::rename(places.save.c_str(), backup.c_str()) != 0) {
            (void)std::remove(note.c_str());
            *error = "Cannot move the console's save data to " + backup;
            return false;
        }
    }
    if (std::rename(incoming.c_str(), places.save.c_str()) != 0) {
        const bool back = !had || std::rename(backup.c_str(), places.save.c_str()) == 0;
        if (had && back) (void)std::remove(note.c_str());
        *error = back ? "Cannot put the save data in place" :
                        "Cannot put the save data in place; the console's own is in " + backup;
        return false;
    }
    if (had) {
        (void)std::remove(note.c_str());
        Prune(places, folder, backup);
    }
    return true;
}
} // namespace Eden::Remote::SaveBackup
