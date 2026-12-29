// SPDX-License-Identifier: GPL-3.0-or-later
// Save transfer: a game's save data comes in from, or goes out to, plain folders. Emulators like Eden
// keep a save as the files the game wrote, so nothing is converted; only the folders differ.
//
// Import from Ryujinx. A Ryujinx data folder (the one holding bis/, or a portable folder around it)
// keeps each save in bis/user/save/<save ID, 16 lowercase hex digits>/0 and lists the saves in its
// save index, bis/system/save/8000000000000000/0/imkvdb.arc: a 12-byte "IMKV" header, then one
// 0x8C-byte "IMEN" entry per save, whose key holds the program ID (entry offset 0x0C) and the save
// type (0x2C: 1 account, 3 device) and whose value starts with the save ID (0x4C). Eden's desktop
// app links such folders (common/fs/ryujinx_compat.cpp reads the same index but drops the type);
// the PS5 has no Ryujinx beside ProsperoEden, so the launcher copies a game's saves in instead.
//
// Import from a save folder: <folder>/<title ID>/ filled by hand with what an emulator shows as the
// game's save directory (the account save), or holding account/ and device/ as Export writes them.
//
// Export: the game's saves copied to <folder>/account and <folder>/device.
#pragma once
#include "file_names.h"
#include "storage_io.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>
#include <fcntl.h>
#include <unistd.h>

#if defined(__PROSPERO__)
#include "native_directory.h"
#endif

namespace Eden::RyujinxSaves {
namespace fs = std::filesystem;

enum class Kind : uint8_t { Account = 1, Device = 3 };

struct Save {
    Kind kind;
    fs::path folder;  // bis/user/save/<save ID>/0
};

inline fs::path IndexPath(const fs::path& root) {
    return root / "bis" / "system" / "save" / "8000000000000000" / "0" / "imkvdb.arc";
}

// The Ryujinx data root in folder: folder itself or its portable/ subfolder, whichever holds the
// save index; empty when neither does.
inline fs::path DataRoot(const fs::path& folder) {
    for (const fs::path& root : {folder, folder / "portable"}) {
        std::error_code error;
        if (fs::is_regular_file(IndexPath(root), error)) return root;
    }
    return {};
}

// The game's saves in the Ryujinx data folder: the first account save (Ryujinx's first user with
// one) and the device save, each when its folder exists. Empty with error set when there is none.
inline std::vector<Save> FindSaves(const fs::path& folder, uint64_t title_id, std::string& error) {
    std::vector<Save> saves;
    const fs::path root = DataRoot(folder);
    if (root.empty()) {
        error = "no Ryujinx data";
        return saves;
    }
    std::string index;
    constexpr std::size_t header = 12, entry = 0x8C;
    if (Storage::Read(IndexPath(root).string(), index) != Storage::ReadResult::Ok ||
        index.size() < header || std::memcmp(index.data(), "IMKV", 4) != 0 || (index.size() - header) % entry != 0) {
        error = "save index unreadable";
        return saves;
    }
    for (std::size_t offset = header; offset < index.size(); offset += entry) {
        const char* item = index.data() + offset;
        if (std::memcmp(item, "IMEN", 4) != 0) {
            error = "save index unreadable";
            return {};
        }
        uint64_t program = 0, save_id = 0;
        std::memcpy(&program, item + 0x0C, sizeof(program));
        std::memcpy(&save_id, item + 0x4C, sizeof(save_id));
        const auto kind = static_cast<Kind>(static_cast<uint8_t>(item[0x2C]));
        if (program != title_id || (kind != Kind::Account && kind != Kind::Device)) continue;
        bool taken = false;
        for (const Save& save : saves) taken |= save.kind == kind;
        if (taken) continue;
        char name[17];
        std::snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(save_id));
        const fs::path save_folder = root / "bis" / "user" / "save" / name / "0";
        std::error_code status_error;
        if (fs::is_directory(save_folder, status_error)) saves.push_back({kind, save_folder});
        else if (status_error && status_error != std::errc::no_such_file_or_directory) {
            error = "cannot read " + save_folder.string();
            return {};
        }
    }
    if (saves.empty()) error = "none for this game";
    return saves;
}

inline std::vector<fs::directory_entry> ListFolder(const fs::path& folder, std::error_code& error);

// The game's saves in a folder of hand-copied saves: folder/<title ID, 16 hex digits in either
// case>/. With account/ or device/ inside, those are the two saves; otherwise the folder itself is
// the account save. An empty result with an error must not fall back to another source.
inline std::vector<Save> FindFolderSaves(const fs::path& folder, uint64_t title_id, std::string& error) {
    error.clear();
    const std::string title = FileNames::TitleName(title_id);
    const std::string lower = FileNames::Lower(title);
    for (const auto& name : {title, lower}) {
        const fs::path game = folder / name;
        std::error_code ec;
        if (fs::exists(game, ec)) {
            const auto entries = ListFolder(game, ec);
            bool split = false;
            std::vector<Save> saves;
            for (const auto& entry : entries) {
                if (ec) break;
                const auto leaf = entry.path().filename();
                if (leaf != "account" && leaf != "device") continue;
                if (!entry.is_directory(ec)) continue;
                split = true;
                if (!ListFolder(entry.path(), ec).empty())
                    saves.push_back({leaf == "account" ? Kind::Account : Kind::Device, entry.path()});
            }
            if (!ec && !entries.empty()) {
                if (!split) saves.push_back({Kind::Account, game});
                return saves;
            }
        }
        if (ec) {
            error = "cannot read " + game.string();
            return {};
        }
        if (title == lower) break;
    }
    return {};
}

inline std::vector<fs::directory_entry> ListFolder(const fs::path& folder, std::error_code& error) {
#if defined(__PROSPERO__)
    // Mounted PS5 drives need larger directory reads than the C library's iterator makes.
    return Eden::ReadNativeDirectory(folder, error);
#else
    std::vector<fs::directory_entry> entries;
    for (fs::directory_iterator it{folder, error}, end; !error && it != end; it.increment(error))
        entries.push_back(*it);
    return entries;
#endif
}

namespace Detail {
// Remove only a staging folder created by this operation. Two exports in
// the same second must never share, overwrite or clean up the same files.
class StagingFolder {
public:
    explicit StagingFolder(const fs::path& path) : path_(path) {}
    StagingFolder(const StagingFolder&) = delete;
    StagingFolder& operator=(const StagingFolder&) = delete;
    ~StagingFolder() {
        std::error_code ignored;
        if (owned_) fs::remove_all(path_, ignored);
    }

    bool Create() {
        std::error_code ec;
        if (path_.has_parent_path()) fs::create_directories(path_.parent_path(), ec);
        owned_ = !ec && fs::create_directory(path_, ec);
        return owned_;
    }
    bool Publish(const fs::path& target) {
        std::error_code ec;
        if (!owned_ || fs::exists(target, ec) || ec || std::rename(path_.c_str(), target.c_str()) != 0)
            return false;
        owned_ = false;
        return true;
    }

private:
    fs::path path_;
    bool owned_ = false;
};

inline bool CopyFile(const fs::path& from, const fs::path& to, std::vector<char>& buffer) {
    const int in = open(from.c_str(), O_RDONLY);
    if (in < 0) return false;
    const int out = open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (out < 0) {
        close(in);
        return false;
    }
    bool ok = true;
    for (;;) {
        const ssize_t count = read(in, buffer.data(), buffer.size());
        if (count == 0) break;
        if (count < 0) {
            ok = false;
            break;
        }
        ssize_t done = 0;
        while (done < count) {
            const ssize_t written = write(out, buffer.data() + done, static_cast<std::size_t>(count - done));
            if (written <= 0) break;
            done += written;
        }
        if (done < count) {
            ok = false;
            break;
        }
    }
    close(in);
    return close(out) == 0 && ok;
}

inline bool CopyTree(const fs::path& from, const fs::path& to, std::vector<char>& buffer, bool& has_files) {
    std::error_code error;
    const auto entries = ListFolder(from, error);
    if (error || !fs::create_directory(to, error)) return false;
    for (const auto& entry : entries) {
        const fs::path target = to / entry.path().filename();
#if !defined(__PROSPERO__)
        if (entry.is_symlink(error) || error) return false;
#endif
        if (entry.is_directory(error)) {
            if (!CopyTree(entry.path(), target, buffer, has_files)) return false;
        } else {
            if (error || !entry.is_regular_file(error) || !CopyFile(entry.path(), target, buffer)) return false;
            has_files = true;
        }
    }
    return true;
}

struct Transfer {
    fs::path incoming;
    fs::path target;
    fs::path backup;
    bool had_save = false;
    bool backed_up = false;
    bool installed = false;
};

// Undo the renames in reverse order. Never delete the old backup, even if
// the device stops accepting writes during rollback.
inline bool RollBack(std::vector<Transfer>& transfers, std::string& error) {
    bool restored = true;
    for (auto it = transfers.rbegin(); it != transfers.rend(); ++it) {
        if ((it->installed && std::rename(it->target.c_str(), it->incoming.c_str()) != 0) ||
            (it->backed_up && std::rename(it->backup.c_str(), it->target.c_str()) != 0)) {
            error += ". Check " + it->target.string();
            if (it->backed_up) error += " and its backup " + it->backup.string();
            restored = false;
        }
    }
    return restored;
}
} // namespace Detail

enum class ImportResult { Imported, Replaced, Failed, RecoveryNeeded };

// Stage both saves on the destination volume before moving either live
// directory. The backup layout remains <title>-<timestamp>-account or -device.
inline ImportResult Import(const std::vector<Save>& saves, const fs::path& account_folder,
                           const fs::path& device_folder, const fs::path& backup_root,
                           const std::string& name, std::string& error) {
    const fs::path stage = backup_root / (name + ".incoming");
    Detail::StagingFolder staging(stage);
    if (saves.empty() || !staging.Create()) {
        error = "cannot stage saves in " + stage.string();
        return ImportResult::Failed;
    }

    std::vector<char> buffer(1 << 20);
    std::vector<Detail::Transfer> transfers;
    bool replaced = false;
    for (const Save& save : saves) {
        const bool account = save.kind == Kind::Account;
        const std::string kind = account ? "account" : "device";
        auto& item = transfers.emplace_back(Detail::Transfer{
            stage / kind, account ? account_folder : device_folder, backup_root / (name + "-" + kind)});
        bool has_files = false;
        if (!Detail::CopyTree(save.folder, item.incoming, buffer, has_files) || !has_files) {
            error = "no complete save to copy from " + save.folder.string();
            return ImportResult::Failed;
        }
        std::error_code ec;
        if (item.target.has_parent_path()) fs::create_directories(item.target.parent_path(), ec);
        if (!ec) item.had_save = fs::exists(item.target, ec);
        if (ec || (item.had_save && (!fs::is_directory(item.target, ec) || fs::exists(item.backup, ec) || ec))) {
            error = "cannot prepare a backup of " + item.target.string();
            return ImportResult::Failed;
        }
        replaced |= item.had_save;
    }

    for (auto& item : transfers) {
        if (item.had_save) item.backed_up = std::rename(item.target.c_str(), item.backup.c_str()) == 0;
        if (!item.had_save || item.backed_up)
            item.installed = std::rename(item.incoming.c_str(), item.target.c_str()) == 0;
        if (!item.installed) {
            error = "cannot install " + item.target.string();
            return Detail::RollBack(transfers, error) ? ImportResult::Failed : ImportResult::RecoveryNeeded;
        }
    }
    return replaced ? ImportResult::Replaced : ImportResult::Imported;
}

inline bool Export(const fs::path& account_folder, const fs::path& device_folder, const fs::path& target,
                   std::string& error) {
    const fs::path stage = target.string() + ".incoming";
    Detail::StagingFolder staging(stage);
    bool started = false, copied = false;
    std::vector<char> buffer;
    for (const bool account : {true, false}) {
        const fs::path& source = account ? account_folder : device_folder;
        std::error_code ec;
        if (!fs::exists(source, ec) && !ec) continue;
        if (ec || !fs::is_directory(source, ec)) {
            error = "cannot read " + source.string();
            return false;
        }
        if (!started) {
            if (!staging.Create()) {
                error = "cannot stage " + target.string();
                return false;
            }
            buffer.resize(1 << 20);
            started = true;
        }
        const auto destination = stage / (account ? "account" : "device");
        bool has_files = false;
        if (!Detail::CopyTree(source, destination, buffer, has_files)) {
            error = "copy failed from " + source.string();
            return false;
        }
        if (!has_files) fs::remove_all(destination, ec);
        copied |= has_files;
    }
    if (!copied) {
        error = "no save yet";
        return false;
    }
    if (!staging.Publish(target)) {
        error = "cannot publish " + target.string();
        return false;
    }
    return true;
}
} // namespace Eden::RyujinxSaves
