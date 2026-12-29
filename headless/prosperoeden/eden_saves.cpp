// SPDX-License-Identifier: GPL-3.0-or-later
#include "eden_services.h"

#include "assets_dir.h"
#include "diagnostics.h"
#include "file_names.h"
#include "metadata_bridge.h"
#include "native_directory_records.h"
#include "pe/core/strings.hpp"
#include "profiles.h"
#include "remote/backends.h"
#include "remote/json_fields.h"
#include "remote/save_sync.h"
#include "ryujinx_saves.h"
#include "save_sync_config.h"
#include "save_sync_pending.h"
#include "storage_io.h"
#include "storage_paths.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <exception>
#include <filesystem>
#include <system_error>
#include <utility>

namespace {
using pe::fill;
using pe::tr;

// The PS5's users: who is in front, who is signed in, and their names.
struct LoginUsers {
    int id[4];
};
extern "C" int sceUserServiceInitialize(const void* parameters);
extern "C" int sceUserServiceGetForegroundUser(int* user);
extern "C" int sceUserServiceGetLoginUserIdList(LoginUsers* list);
extern "C" int sceUserServiceGetUserName(int user, char* name, std::size_t size);

// The names a profile can take: the signed-in PS5 users', then "Player 1" to "Player 8".
std::vector<std::string> ProfileNames() {
    std::vector<std::string> names;
    LoginUsers users{{-1, -1, -1, -1}};
    if (sceUserServiceGetLoginUserIdList(&users) >= 0) {
        for (const int user : users.id) {
            char name[17]{};
            if (user < 0 || sceUserServiceGetUserName(user, name, sizeof(name)) < 0 || name[0] == '\0') continue;
            if (std::find(names.begin(), names.end(), name) == names.end()) names.emplace_back(name);
        }
    }
    for (int number = 1; number <= static_cast<int>(Eden::Profiles::kMax); ++number) {
        const std::string name = "Player " + std::to_string(number);
        if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    }
    return names;
}

// save-sync.json follows the profiles: an entry for each, in their order, with their names
// (save_sync_config.h). Only with filesystem access, where the remote config folder is.
void KeepSaveSyncFile(const std::vector<Eden::Profiles::Profile>& profiles) {
    if (!Eden::FilesystemAccess() || profiles.empty()) return;
    std::vector<Eden::SaveSync::Owner> owners;
    for (const auto& profile : profiles) owners.push_back({profile.Key(), profile.name});
    if (!Eden::SaveSync::Reconcile(owners))
        Eden::Report("save sync", "save-sync.json is not readable as JSON: it is left as it is");
}

// ---- save sync ----

std::string SyncFolder() { return Eden::ConfigFile("remote") + "/save-sync"; }
// The games whose save data is still to be synced after they were played, by profile.
std::string PendingFile() { return SyncFolder() + "/pending.json"; }

using Eden::Remote::JsonFields::Text;

bool SyncWanted(const std::string& profile) {
    if (!Eden::FilesystemAccess() || profile.empty()) return false;
    const auto config = Eden::SaveSync::Read();
    const auto* entry = Eden::SaveSync::Find(config, profile);
    return config.readable && config.automatic && entry && !entry->type.empty();
}

struct SyncWork {
    Eden::SaveSync::Job job;
    std::string name;
    std::string profile_name;
};

Eden::Remote::SyncResult SyncOne(const SyncWork& work, const Eden::SaveSync::Entry* entry, std::mutex& bridge,
                                 const Eden::Remote::SyncChooser& choose, const Eden::Remote::Stopped& stopped) {
    using namespace Eden::Remote;
    SyncResult result;
    if (!entry || entry->type.empty()) {
        result.outcome = SyncOutcome::same; // disabled or unlinked
        return result;
    }
    const auto& job = work.job;
    const auto path = Eden::AssetsPath("roms/" + job.file);
    std::error_code ec;
    SyncGame game{0, work.name, job.file};
    if (std::filesystem::exists(path, ec)) {
        const std::lock_guard lock(bridge);
        if (!stopped()) game.title_id = eden_game_title_id(path.c_str());
    } else if (!ec && Eden::DirectoryExists(Eden::AssetsPath("roms"))) {
        result.outcome = SyncOutcome::same; // removed from an accessible library
        return result;
    }
    if (stopped()) {
        result.message = "Save sync cancelled";
        return result;
    }
    if (game.title_id == 0) {
        result.message = "Cannot read the game's title ID. Check the game files drive.";
        return result;
    }
    const auto title = Eden::FileNames::TitleName(game.title_id);
    SyncPlaces places;
    places.save = Eden::UserDir() + "/nand/user/save/0000000000000000/" + job.profile + "/" + title;
    places.store = SyncFolder() + "/" + job.profile;
    places.work = places.store + "/work";
    places.backups = std::string{Eden::kDataDir} + "/backup/save-sync/" + job.profile;
    places.lister = Eden::ListNativeNames;
    return SyncSaveData(entry->type, entry->settings, game, places, choose, stopped);
}

// Both the notification and the log describe the same completed job. Keep
// the first failure visible while finishing the rest of a pending batch.
void RecordSync(pe::ui::SaveSync& last, const Eden::Remote::SyncResult& result,
                const SyncWork& work, const Eden::SaveSync::Entry* entry) {
    using Outcome = Eden::Remote::SyncOutcome;
    using Notice = pe::ui::SaveSyncOutcome;
    auto notice = Notice::same;
    const char* note = "already in step";
    switch (result.outcome) {
    case Outcome::same: break;
    case Outcome::uploaded: notice = Notice::uploaded; note = "uploaded"; break;
    case Outcome::downloaded: notice = Notice::downloaded; note = "downloaded"; break;
    case Outcome::kept: notice = Notice::kept; note = "conflict left as it is"; break;
    case Outcome::no_game: notice = Notice::no_game; note = "the server does not have the game"; break;
    case Outcome::failed: note = result.message.c_str(); break;
    }
    Eden::Report("save sync", (work.name + " (" + work.profile_name + "): " + note).c_str());
    if (last.stage == pe::ui::SaveSyncStage::failed) return;
    last.game = work.name;
    last.profile = work.profile_name;
    const auto url = entry ? Text(entry->settings, "url") : std::string{};
    last.server = result.user.empty() ? url : result.user + " @ " + url;
    last.outcome = notice;
    if (result.outcome == Outcome::failed) {
        last.stage = pe::ui::SaveSyncStage::failed;
        last.error = result.message;
        last.too_old = result.too_old;
        last.server_version = result.version;
        last.needed_version = result.needed;
    }
}

Eden::SaveSync::Jobs PendingJobs() {
    auto jobs = Eden::SaveSync::ReadPending(PendingFile());
    if (!jobs) {
        Eden::Report("save sync", "Cannot read pending.json. Pending syncs left unchanged.");
        return {};
    }
    return std::move(*jobs);
}

// The servers a profile can be paired with: the download sources whose kind of server can pair,
// with what their entry in save-sync.json starts from (the type, the address, the platform).
struct PairSource {
    std::string name;
    std::string address;
    nlohmann::json settings;
    const Eden::Remote::Pairing* pairing = nullptr;
};
std::vector<PairSource> PairSources() {
    std::vector<PairSource> list;
    std::string text;
    if (!Eden::FilesystemAccess() ||
        Eden::Storage::Read(Eden::ConfigFile("remote") + "/sources.json", text) != Eden::Storage::ReadResult::Ok)
        return list;
    const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
    if (!document.is_object() || !document.contains("sources") || !document["sources"].is_array()) return list;
    for (const nlohmann::json& source : document["sources"]) {
        if (!source.is_object()) continue;
        // sources.json is written by hand: a field that is no text is not there.
        const std::string type = Text(source, "type");
        const std::string url = Text(source, "url");
        const Eden::Remote::Backend* backend = Eden::Remote::FindBackend(type);
        if (url.empty() || backend == nullptr || backend->saves == nullptr || backend->pairing == nullptr) continue;
        PairSource item;
        item.name = Text(source, "name");
        if (item.name.empty()) item.name = type;
        item.address = url;
        item.settings = {{"type", type}, {"url", url}};
        if (source.contains("platform")) item.settings["platform"] = source["platform"];
        item.pairing = backend->pairing;
        list.push_back(std::move(item));
    }
    return list;
}

std::string CurrentProfile(int user) {
    const auto who = Eden::Profiles::Resolve(user);
    return who.profiles.empty() ? std::string{} : who.profiles[static_cast<std::size_t>(who.current)].Key();
}

} // namespace

void EdenServices::InitializeProfiles() {
    // Who is playing (profiles.h): the profile this PS5 user chose last, else the one chosen last.
    (void)sceUserServiceInitialize(nullptr); // already done by the controller code: refused, harmless
    if (sceUserServiceGetForegroundUser(&user_) < 0) user_ = -1;
    const auto who = Eden::Profiles::Resolve(user_);
    if (!who.profiles.empty())
        Eden::Report("profile", (who.profiles[static_cast<std::size_t>(who.current)].name + " (" +
                                 std::to_string(who.current + 1) + " of " + std::to_string(who.profiles.size()) +
                                 ")").c_str());
    KeepSaveSyncFile(who.profiles);
}

std::vector<pe::ui::Profile> EdenServices::profiles() {
    const auto who = Eden::Profiles::Resolve(user_);
    std::vector<pe::ui::Profile> list;
    for (std::size_t index = 0; index < who.profiles.size(); ++index)
        list.push_back({who.profiles[index].name, static_cast<int>(index) == who.current});
    return list;
}

std::string EdenServices::profile_key(int index) {
    const auto who=Eden::Profiles::Resolve(user_);
    return index>=0 && index<static_cast<int>(who.profiles.size()) ? who.profiles[index].Key() : std::string{};
}

bool EdenServices::choose_profile(int index) {
    if (rooms_.GetSnapshot().phase != Eden::Multiplayer::Phase::Idle) return false;
    const auto who = Eden::Profiles::Resolve(user_);
    if (index < 0 || index >= static_cast<int>(who.profiles.size())) return false;
    const auto& profile = who.profiles[static_cast<std::size_t>(index)];
    if (!Eden::Profiles::Choose(profile, user_)) return false;
    Eden::Report("profile", ("Now playing: " + profile.name).c_str());
    return true;
}

int EdenServices::add_profile() {
    auto list = Eden::Profiles::Read();
    if (list.empty() || list.size() >= Eden::Profiles::kMax) return -1;
    // A signed-in PS5 user's name when no profile has it yet, else the next "Player" name.
    std::string name = Eden::Profiles::FreeName(list);
    for (const std::string& candidate : ProfileNames()) {
        if (std::none_of(list.begin(), list.end(), [&](const auto& p) { return p.name == candidate; })) {
            name = candidate;
            break;
        }
    }
    list.push_back(Eden::Profiles::Make(name));
    if (!Eden::Profiles::Write(list)) return -1;
    // It starts with the settings of whoever made it; from then on they are its own.
    (void)Eden::Profiles::Seed(list.back());
    KeepSaveSyncFile(list);
    Eden::Report("profile", ("Added: " + name).c_str());
    return static_cast<int>(list.size()) - 1;
}

bool EdenServices::rename_profile(int index, int step) {
    auto list = Eden::Profiles::Read();
    if (index < 0 || index >= static_cast<int>(list.size())) return false;
    auto& profile = list[static_cast<std::size_t>(index)];
    // The names nobody else has; this profile's own name keeps its place among them.
    std::vector<std::string> names;
    for (const std::string& name : ProfileNames()) {
        const bool taken = std::any_of(list.begin(), list.end(), [&](const auto& other) {
            return &other != &profile && other.name == name;
        });
        if (!taken) names.push_back(name);
    }
    if (names.empty()) return false;
    const auto at = std::find(names.begin(), names.end(), profile.name);
    const int count = static_cast<int>(names.size());
    const int from = at == names.end() ? (step > 0 ? -1 : 0) : static_cast<int>(at - names.begin());
    profile.name = names[static_cast<std::size_t>(((from + step) % count + count) % count)];
    if (!Eden::Profiles::Write(list)) return false;
    KeepSaveSyncFile(list);
    return true;
}

bool EdenServices::remove_profile(int index) {
    const auto who = Eden::Profiles::Resolve(user_);
    auto list = who.profiles;
    if (list.size() < 2 || index < 0 || index >= static_cast<int>(list.size()) || index == who.current) return false;
    const std::string name = list[static_cast<std::size_t>(index)].name;
    const auto gone = list[static_cast<std::size_t>(index)];
    list.erase(list.begin() + index);
    if (!Eden::Profiles::Write(list)) return false;
    (void)Eden::Profiles::Forget(gone);
    KeepSaveSyncFile(list);
    // Its save data stays where it is (nand/user/save/.../<ID>): removing a name destroys nothing.
    Eden::Report("profile", ("Removed from the list: " + name + " (its save data stays on the console)").c_str());
    return true;
}

namespace {
namespace fs = std::filesystem;
namespace Transfer = Eden::RyujinxSaves;

struct SaveSource {
    pe::ui::SaveSource kind = pe::ui::SaveSource::none;
    std::vector<Transfer::Save> saves;
};

// Prefer a folder named for this title over the Ryujinx save index.
SaveSource FindSaveSource(std::uint64_t title_id) {
    if (!title_id) return {};
    std::string error;
    auto saves = Transfer::FindFolderSaves(Eden::AssetsPath("save-import"), title_id, error);
    if (!error.empty()) {
        Eden::Report("save import", error.c_str());
        return {};
    }
    if (!saves.empty()) return {pe::ui::SaveSource::folder, std::move(saves)};
    saves = Transfer::FindSaves(Eden::AssetsPath("ryujinx"), title_id, error);
    if (!saves.empty()) return {pe::ui::SaveSource::ryujinx, std::move(saves)};
    return {};
}

std::string TransferName(const std::string& title) {
    char stamp[32] = "now";
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    if (localtime_r(&now, &local)) std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &local);
    return title + "-" + stamp;
}

struct SavePaths {
    fs::path account;
    fs::path device;
};

// A missing profile table before the first game has run can use a single
// existing user directory. A damaged table must never select another user.
std::optional<SavePaths> TransferPaths(const std::string& title, pe::ui::SaveSyncStage stage,
                                       std::string* message) {
    if (stage == pe::ui::SaveSyncStage::working || stage == pe::ui::SaveSyncStage::conflict) {
        *message = tr("Syncing save data");
        return std::nullopt;
    }
    const fs::path root = fs::path{Eden::UserDir()} / "nand" / "user" / "save" / "0000000000000000";
    const std::string device(32, '0');
    std::vector<Eden::Profiles::Profile> profiles;
    const auto result = Eden::Profiles::ReadProfiles(Eden::Profiles::File(), profiles);
    std::string user;
    if (result == Eden::Storage::ReadResult::Missing) {
        std::error_code ec;
        for (const auto& entry : Transfer::ListFolder(root, ec)) {
            const auto name = entry.path().filename().string();
            if (name.size() != 32 || name == device ||
                !std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isxdigit(c); })) continue;
            const bool directory = entry.is_directory(ec);
            if (ec) break;
            if (!directory) continue;
            if (!user.empty()) {
                user.clear();
                break;
            }
            user = name;
        }
        if (ec || user.empty()) {
            *message = tr("Start any game once before importing a save.");
            return std::nullopt;
        }
    } else {
        const int index = Eden::Profiles::CurrentIndex(profiles);
        if (index < 0) {
            Eden::Report("save transfer", "Cannot determine the player from profiles.dat and prosperoeden.json");
            *message = tr("Could not save. Please try again.");
            return std::nullopt;
        }
        user = profiles[static_cast<std::size_t>(index)].Key();
    }
    return SavePaths{root / user / title, root / device / title};
}
} // namespace

bool EdenServices::save_transfer_available() { return true; }

pe::ui::SaveSource EdenServices::save_import_source(std::uint64_t title_id) {
    return FindSaveSource(title_id).kind;
}

bool EdenServices::save_import(std::uint64_t title_id, std::string* message) {
    const auto source = FindSaveSource(title_id);
    const auto title = Eden::FileNames::TitleName(title_id);
    if (source.saves.empty()) {
        *message = fill(tr("To import, copy a Ryujinx folder to ryujinx/ or a save to save-import/{0}/, next to roms/."),
                        {title});
        return false;
    }
    const auto paths = TransferPaths(title, save_sync().stage, message);
    if (!paths) return false;
    const fs::path backups = fs::path{Eden::kDataDir} / "backup" / "save-import";
    std::string error;
    const auto result = Transfer::Import(source.saves, paths->account, paths->device, backups, TransferName(title), error);
    if (result == Transfer::ImportResult::Failed || result == Transfer::ImportResult::RecoveryNeeded) {
        Eden::Report("save import", error.c_str());
        *message = result == Transfer::ImportResult::RecoveryNeeded ? error :
                   tr("Import failed. The current save is unchanged.");
        return false;
    }
    const char* origin = source.kind == pe::ui::SaveSource::folder ? " from save-import" : " from ryujinx";
    Eden::Report("save import", (title + origin).c_str());
    *message = result == Transfer::ImportResult::Replaced ?
               tr("Imported. The save it replaced was backed up.") : tr("Imported.");
    return true;
}

bool EdenServices::save_export(std::uint64_t title_id, std::string* message) {
    if (!title_id) {
        *message = tr("This game has no save to export yet.");
        return false;
    }
    const auto title = Eden::FileNames::TitleName(title_id);
    const auto paths = TransferPaths(title, save_sync().stage, message);
    if (!paths) return false;
    const auto name = TransferName(title);
    const fs::path target = fs::path{Eden::AssetsPath("save-export")} / name;
    std::string error;
    if (!Transfer::Export(paths->account, paths->device, target, error)) {
        Eden::Report("save export", error.c_str());
        *message = error == "no save yet" ? tr("This game has no save to export yet.") :
                   tr("Export failed. Check that the game files folder can be written.");
        return false;
    }
    *message = fill(tr("Exported to {0}."), {"save-export/" + name});
    Eden::Report("save export", target.string().c_str());
    return true;
}

void EdenServices::ResumePendingSaves() {
    if (!Eden::FilesystemAccess()) return;
    StartSync(PendingJobs(), false);
}

// ---- save sync ----

bool EdenServices::save_sync_wanted(const std::string& file) {
    return !file.empty() && SyncWanted(CurrentProfile(user_));
}

void EdenServices::start_save_sync(const std::string& file, bool before) {
    if (before) {
        StartSync({{CurrentProfile(user_), file}}, true);
        return;
    }
    auto jobs = PendingJobs();
    std::erase_if(jobs, [&](const auto& job) { return job.file != file; });
    StartSync(std::move(jobs), false);
}

void EdenServices::StartSync(Eden::SaveSync::Jobs jobs, bool before) {
    if (jobs.empty()) return;
    if (sync_thread_.joinable()) {
        {
            const std::lock_guard lock(sync_lock_);
            if (sync_.stage == pe::ui::SaveSyncStage::working || sync_.stage == pe::ui::SaveSyncStage::conflict) return;
        }
        sync_thread_.join();
    }
    // Settings and profile names are stable for this batch. Read title IDs
    // on the worker because the library scanner also uses Eden's reader.
    auto config = Eden::SaveSync::Read();
    const auto profiles = Eden::Profiles::Read();
    std::vector<SyncWork> work;
    work.reserve(jobs.size());
    for (auto& job : jobs) {
        SyncWork item;
        item.name = GameTitle(job.file);
        const int index = Eden::Profiles::IndexOf(profiles, job.profile);
        if (index >= 0) item.profile_name = profiles[static_cast<std::size_t>(index)].name;
        item.job = std::move(job);
        work.push_back(std::move(item));
    }
    {
        const std::lock_guard lock(sync_lock_);
        sync_ = {};
        sync_.stage = pe::ui::SaveSyncStage::working;
        sync_.before = before;
        sync_.game = work.front().name;
        sync_.profile = work.front().profile_name;
        sync_choice_.reset();
    }
    sync_stop_ = false;
    sync_thread_ = std::thread([this, work = std::move(work), before, config = std::move(config)] {
        const Eden::Remote::Stopped stopped = [this] { return sync_stop_.load(); };
        const Eden::Remote::SyncChooser choose = [this](const Eden::Remote::SavePlan& plan,
                                                        const Eden::Remote::LocalSave& local) {
            std::unique_lock lock(sync_lock_);
            sync_.stage = pe::ui::SaveSyncStage::conflict;
            sync_.console_time = local.updated;
            sync_.server_time = plan.remote_updated;
            sync_.server_device = plan.remote_device;
            sync_choice_.reset();
            sync_changed_.wait(lock, [this] { return sync_choice_.has_value() || sync_stop_.load(); });
            sync_.stage = pe::ui::SaveSyncStage::working;
            if (!sync_stop_ && sync_choice_ == pe::ui::SaveChoice::console) return Eden::Remote::SyncChoice::console;
            if (!sync_stop_ && sync_choice_ == pe::ui::SaveChoice::server) return Eden::Remote::SyncChoice::server;
            return Eden::Remote::SyncChoice::neither;
        };
        pe::ui::SaveSync last;
        last.stage = pe::ui::SaveSyncStage::done;
        last.before = before;
        for (const auto& item : work) {
            if (stopped()) break;
            {
                const std::lock_guard lock(sync_lock_);
                sync_.game = item.name;
                sync_.profile = item.profile_name;
                sync_.stage = pe::ui::SaveSyncStage::working;
            }
            const auto* entry = config.automatic ? Eden::SaveSync::Find(config, item.job.profile) : nullptr;
            Eden::Remote::SyncResult result;
            try {
                if (!config.error.empty()) result.message = config.error;
                else result = SyncOne(item, entry, bridge_, choose, stopped);
                // Interrupted or failed jobs remain pending when the menu closes.
                if (!before && result.outcome != Eden::Remote::SyncOutcome::failed && !stopped() &&
                    !Eden::SaveSync::SetPending(PendingFile(), item.job, false)) {
                    result.outcome = Eden::Remote::SyncOutcome::failed;
                    result.message = "Cannot update pending.json after save sync";
                }
            } catch (const std::exception& error) {
                result.outcome = Eden::Remote::SyncOutcome::failed;
                result.message = std::string("Save sync failed: ") + error.what();
            }
            RecordSync(last, result, item, entry);
        }
        const std::lock_guard lock(sync_lock_);
        sync_ = std::move(last);
    });
}

pe::ui::SaveSync EdenServices::save_sync() {
    const std::lock_guard lock(sync_lock_);
    return sync_;
}

void EdenServices::choose_save_data(pe::ui::SaveChoice choice) {
    {
        const std::lock_guard lock(sync_lock_);
        sync_choice_ = choice;
    }
    sync_changed_.notify_all();
}

void EdenServices::end_save_sync() {
    const std::lock_guard lock(sync_lock_);
    if (sync_.stage == pe::ui::SaveSyncStage::done || sync_.stage == pe::ui::SaveSyncStage::failed) sync_ = {};
}

void EdenServices::stop_save_sync() {
    {
        const std::lock_guard lock(sync_lock_);
        sync_stop_ = true;
    }
    sync_changed_.notify_all();
}

void EdenServices::will_play(const std::string& file) {
    const Eden::SaveSync::Job job{CurrentProfile(user_), file};
    if (SyncWanted(job.profile) && !Eden::SaveSync::SetPending(PendingFile(), job, true))
        Eden::Report("save sync", "Cannot record the game in pending.json for sync after play");
}

// ---- Settings > Save sync ----

pe::ui::SaveSyncSetup EdenServices::save_sync_setup() {
    pe::ui::SaveSyncSetup setup;
    setup.file = Eden::SaveSync::File();
    if (!Eden::FilesystemAccess()) return setup;
    const auto who = Eden::Profiles::Resolve(user_);
    const Eden::SaveSync::Config config = Eden::SaveSync::Read();
    if (!config.readable) setup.error = config.error;
    setup.automatic = config.automatic;
    for (std::size_t index = 0; index < who.profiles.size(); ++index) {
        const auto& profile = who.profiles[index];
        pe::ui::SaveSyncProfile item;
        item.name = profile.name;
        item.current = static_cast<int>(index) == who.current;
        const Eden::SaveSync::Entry* entry = config.readable ? Eden::SaveSync::Find(config, profile.Key()) : nullptr;
        item.linked = entry != nullptr && !entry->type.empty();
        if (item.linked) {
            const std::string url = Text(entry->settings, "url");
            const std::string user = Text(entry->settings, "__server_user");
            item.server = user.empty() ? url : user + " @ " + url;
            const Eden::Remote::Backend* backend = Eden::Remote::FindBackend(entry->type);
            if (backend == nullptr || backend->saves == nullptr)
                item.note = "Unknown type \"" + entry->type + "\" in save-sync.json";
        }
        setup.profiles.push_back(std::move(item));
    }
    return setup;
}

std::vector<pe::ui::PairServer> EdenServices::pair_servers() {
    std::vector<pe::ui::PairServer> list;
    for (const PairSource& source : PairSources()) list.push_back({source.name, source.address});
    return list;
}

bool EdenServices::start_pairing(int profile_index, int server_index) {
    {
        const std::lock_guard lock(pair_lock_);
        if (pair_.stage == pe::ui::PairingStage::asking || pair_.stage == pe::ui::PairingStage::waiting) return false;
    }
    if (pair_thread_.joinable()) pair_thread_.join();
    const auto profiles = Eden::Profiles::Read();
    auto sources = PairSources();
    if (profile_index < 0 || profile_index >= static_cast<int>(profiles.size()) || server_index < 0 ||
        server_index >= static_cast<int>(sources.size()))
        return false;
    const auto& profile = profiles[static_cast<std::size_t>(profile_index)];
    auto& source = sources[static_cast<std::size_t>(server_index)];
    {
        const std::lock_guard lock(pair_lock_);
        pair_ = {};
        pair_.stage = pe::ui::PairingStage::asking;
        pair_.profile = profile.name;
        pair_.server = source.name;
        pair_stop_ = false;
    }
    KeepSaveSyncFile(profiles); // the profile's entry is there to be filled in
    pair_thread_ = std::thread([this, key = profile.Key(), name = profile.name, source = std::move(source)] {
        const std::string folder = SyncFolder() + "/" + key;
        const auto fail = [&](std::string error, bool denied = false, bool expired = false) {
            const std::lock_guard lock(pair_lock_);
            if (pair_stop_) {
                pair_ = {};
                return;
            }
            pair_.stage = pe::ui::PairingStage::failed;
            pair_.error = std::move(error);
            pair_.denied = denied;
            pair_.expired = expired;
            Eden::Report("save sync", ("pairing " + name + " with " + source.name + ": " +
                                       (denied ? "denied" : expired ? "expired" : pair_.error)).c_str());
        };
        try {
            Eden::Remote::PairingStart start;
            std::string error;
            const auto stopped = [this] { return pair_stop_.load(); };
            if (!source.pairing->start(source.settings, folder, &start, &error, stopped)) return fail(error);
            {
                const std::lock_guard lock(pair_lock_);
                if (pair_stop_) {
                    pair_ = {};
                    return;
                }
                pair_.stage = pe::ui::PairingStage::waiting;
                pair_.code = start.user_code;
                pair_.address = start.address;
                pair_until_ = std::chrono::steady_clock::now() + std::chrono::seconds(start.expires_in);
            }
            for (;;) {
                // Wake on cancellation or expiry, even after the server asks us
                // to wait longer than the remaining lifetime of the code.
                {
                    std::unique_lock lock(pair_lock_);
                    const auto next = std::chrono::steady_clock::now() + std::chrono::seconds(start.interval);
                    if (pair_changed_.wait_until(lock, std::min(next, pair_until_), stopped)) {
                        pair_ = {};
                        return;
                    }
                }
                if (std::chrono::steady_clock::now() >= pair_until_) return fail({}, false, true);
                const Eden::Remote::PairingResult result = source.pairing->poll(source.settings, folder, start, stopped);
                switch (result.state) {
                case Eden::Remote::PairingState::pending:
                    start.interval = std::max(1, result.interval);
                    continue;
                case Eden::Remote::PairingState::denied:
                    return fail({}, true);
                case Eden::Remote::PairingState::expired:
                    return fail({}, false, true);
                case Eden::Remote::PairingState::failed:
                    return fail(result.error);
                case Eden::Remote::PairingState::approved: {
                    Eden::SaveSync::Json fields = result.entry;
                    if (!result.user.empty()) fields["__server_user"] = result.user;
                    // Serialize the final stop check and the local commit with
                    // cancel_pairing(). No network calls take place under this lock.
                    std::unique_lock lock(pair_lock_);
                    if (pair_stop_) {
                        pair_ = {};
                        return;
                    }
                    if (!Eden::SaveSync::SetEntry(key, fields)) {
                        lock.unlock();
                        return fail("save-sync.json cannot be written");
                    }
                    if (result.remember_device && !result.remember_device())
                        Eden::Report("save sync", "Sign-in saved, but the device cache could not be updated.");
                    pair_.stage = pe::ui::PairingStage::done;
                    pair_.user = result.user;
                    Eden::Report("save sync", ("paired " + name + " with " + source.name + " as " + result.user).c_str());
                    return;
                }
                }
            }
        } catch (const std::exception& error) {
            fail(std::string("Pairing failed: ") + error.what());
        }
    });
    return true;
}

pe::ui::PairingStatus EdenServices::pairing() {
    const std::lock_guard lock(pair_lock_);
    pe::ui::PairingStatus status = pair_;
    if (status.stage == pe::ui::PairingStage::waiting)
        status.seconds_left = static_cast<int>(std::max<std::int64_t>(
            0, std::chrono::duration_cast<std::chrono::seconds>(pair_until_ - std::chrono::steady_clock::now()).count()));
    return status;
}

void EdenServices::cancel_pairing() {
    {
        const std::lock_guard lock(pair_lock_);
        pair_stop_ = true;
        if (pair_.stage == pe::ui::PairingStage::done || pair_.stage == pe::ui::PairingStage::failed) pair_ = {};
    }
    pair_changed_.notify_all();
}

bool EdenServices::unlink_profile(int profile_index) {
    const auto profiles = Eden::Profiles::Read();
    if (profile_index < 0 || profile_index >= static_cast<int>(profiles.size())) return false;
    const auto& profile = profiles[static_cast<std::size_t>(profile_index)];
    const bool unlinked = Eden::SaveSync::SetEntry(profile.Key(), Eden::SaveSync::Json::object());
    if (unlinked) Eden::Report("save sync", ("unlinked " + profile.name).c_str());
    return unlinked;
}
