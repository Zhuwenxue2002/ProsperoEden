// SPDX-License-Identifier: GPL-3.0-or-later
#include "eden_services.h"

#include "assets_dir.h"
#include "diagnostics.h"
#include "file_names.h"
#include "metadata_bridge.h"
#include "pe/core/strings.hpp"
#include "profiles.h"
#include "remote/backends.h"
#include "remote/save_sync.h"
#include "ryujinx_saves.h"
#include "save_sync_config.h"
#include "storage_io.h"
#include "storage_paths.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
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

// A field of a JSON object as text; empty when it is not there or no text (save-sync.json and
// sources.json are edited by hand).
std::string TextOf(const nlohmann::json& object, const char* key) {
    if (!object.is_object()) return {};
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}
std::string TextOf(const Eden::SaveSync::Json& object, const char* key) {
    if (!object.is_object()) return {};
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

// A profile's entry in save-sync.json when it names a backend: what syncs its save data.
struct SyncSetup {
    std::string type;
    nlohmann::json settings;
    bool automatic = true;
};
bool SyncSetupOf(const std::string& profile, SyncSetup* setup) {
    if (!Eden::FilesystemAccess() || profile.empty()) return false;
    const Eden::SaveSync::Config config = Eden::SaveSync::Read();
    const Eden::SaveSync::Entry* entry = config.readable ? Eden::SaveSync::Find(config, profile) : nullptr;
    if (entry == nullptr || entry->type.empty()) return false;
    setup->type = entry->type;
    setup->settings = nlohmann::json::parse(entry->settings.dump(), nullptr, false);
    setup->automatic = config.automatic;
    return true;
}

std::vector<std::pair<std::string, std::string>> ReadPending() {
    std::vector<std::pair<std::string, std::string>> pending;
    std::string text;
    if (Eden::Storage::Read(PendingFile(), text) != Eden::Storage::ReadResult::Ok) return pending;
    const nlohmann::json list = nlohmann::json::parse(text, nullptr, false);
    if (!list.is_array()) return pending;
    for (const nlohmann::json& item : list)
        if (!TextOf(item, "profile").empty() && !TextOf(item, "file").empty())
            pending.emplace_back(TextOf(item, "profile"), TextOf(item, "file"));
    return pending;
}

void WritePending(const std::vector<std::pair<std::string, std::string>>& pending) {
    if (pending.empty()) {
        (void)std::remove(PendingFile().c_str());
        return;
    }
    nlohmann::json list = nlohmann::json::array();
    for (const auto& [profile, file] : pending) list.push_back({{"profile", profile}, {"file", file}});
    std::error_code ignored;
    std::filesystem::create_directories(SyncFolder(), ignored);
    (void)Eden::Storage::Replace(PendingFile(), list.dump(2) + "\n");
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
        const std::string type = TextOf(source, "type");
        const std::string url = TextOf(source, "url");
        const Eden::Remote::Backend* backend = Eden::Remote::FindBackend(type);
        if (url.empty() || backend == nullptr || backend->saves == nullptr || backend->pairing == nullptr) continue;
        PairSource item;
        item.name = TextOf(source, "name").empty() ? type : TextOf(source, "name");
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

std::string ProfileName(const std::string& key) {
    for (const auto& profile : Eden::Profiles::Read())
        if (profile.Key() == key) return profile.name;
    return {};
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
    std::vector<SyncJob> jobs;
    for (const auto& [profile, file] : ReadPending()) jobs.push_back({profile, file});
    if (!jobs.empty()) StartSync(std::move(jobs), false);
}

void EdenServices::StopSaveWorkers() {
    stop_save_sync();
    if (sync_thread_.joinable()) sync_thread_.join();
    pair_stop_ = true;
    if (pair_thread_.joinable()) pair_thread_.join();
}

// ---- save sync ----

bool EdenServices::save_sync_wanted(const std::string& file) {
    SyncSetup setup;
    return !file.empty() && SyncSetupOf(CurrentProfile(user_), &setup) && setup.automatic;
}

void EdenServices::start_save_sync(const std::string& file, bool before) {
    if (before) {
        StartSync({{CurrentProfile(user_), file}}, true);
        return;
    }
    std::vector<SyncJob> jobs;
    for (const auto& [profile, pending] : ReadPending())
        if (pending == file) jobs.push_back({profile, pending});
    StartSync(std::move(jobs), false);
}

void EdenServices::StartSync(std::vector<SyncJob> jobs, bool before) {
    if (sync_thread_.joinable()) {
        {
            const std::lock_guard lock(sync_lock_);
            if (sync_.stage == pe::ui::SaveSyncStage::working || sync_.stage == pe::ui::SaveSyncStage::conflict) return;
        }
        sync_thread_.join();
    }
    // What each needs, read here; its title ID on the thread: Eden's reader takes one caller at a
    // time, and the menu's scan of the games can hold it a while.
    struct Work {
        SyncJob job;
        Eden::Remote::SyncGame game;
        SyncSetup setup;
        bool syncs = false;
        std::string profile_name;
    };
    std::vector<Work> work;
    for (SyncJob& job : jobs) {
        Work item;
        item.job = std::move(job);
        item.game.file = item.job.file;
        item.game.name = GameTitle(item.job.file);
        // Turned off (save-sync.json's "auto"): neither before a game nor what waits from after one.
        item.syncs = SyncSetupOf(item.job.profile, &item.setup) && item.setup.automatic;
        item.profile_name = ProfileName(item.job.profile);
        work.push_back(std::move(item));
    }
    if (work.empty()) return;
    {
        const std::lock_guard lock(sync_lock_);
        sync_ = {};
        sync_.stage = pe::ui::SaveSyncStage::working;
        sync_.before = before;
        sync_.game = work.front().game.name;
        sync_.profile = work.front().profile_name;
        sync_choice_.reset();
    }
    sync_stop_ = false;
    sync_thread_ = std::thread([this, work = std::move(work), before] {
        pe::ui::SaveSync last;
        last.stage = pe::ui::SaveSyncStage::done;
        last.before = before;
        for (Work item : work) {
            if (sync_stop_) break;
            if (const std::string path = Eden::AssetsPath("roms/" + item.job.file); item.syncs && Eden::FileExists(path)) {
                const std::lock_guard lock(bridge_);
                item.game.title_id = eden_game_title_id(path.c_str());
            }
            {
                const std::lock_guard lock(sync_lock_);
                sync_.game = item.game.name;
                sync_.profile = item.profile_name;
                sync_.stage = pe::ui::SaveSyncStage::working;
            }
            Eden::Remote::SyncResult result;
            if (!item.syncs || item.game.title_id == 0) {
                // The profile no longer syncs, or the game is gone: nothing left to do for it.
                result.outcome = Eden::Remote::SyncOutcome::same;
            } else {
                const std::string& profile = item.job.profile;
                const std::string title = Eden::Remote::TitleFolder(item.game.title_id);
                Eden::Remote::SyncPlaces places;
                places.save = Eden::UserDir() + "/nand/user/save/0000000000000000/" + profile + "/" + title;
                places.store = SyncFolder() + "/" + profile;
                places.work = places.store + "/work";
                places.backups = std::string{Eden::kDataDir} + "/backup/save-sync/" + profile;
                places.lister = ListSaveFolder;
                result = Eden::Remote::SyncSaveData(
                    item.setup.type, item.setup.settings, item.game, places,
                    [this](const Eden::Remote::SavePlan& plan, const Eden::Remote::LocalSave& local) {
                        std::unique_lock lock(sync_lock_);
                        sync_.stage = pe::ui::SaveSyncStage::conflict;
                        sync_.console_time = local.updated;
                        sync_.server_time = plan.remote_updated;
                        sync_.server_device = plan.remote_device;
                        sync_choice_.reset();
                        sync_changed_.wait(lock, [this] { return sync_choice_.has_value() || sync_stop_.load(); });
                        sync_.stage = pe::ui::SaveSyncStage::working;
                        const pe::ui::SaveChoice choice = sync_choice_.value_or(pe::ui::SaveChoice::neither);
                        return choice == pe::ui::SaveChoice::console ? Eden::Remote::SyncChoice::console :
                               choice == pe::ui::SaveChoice::server  ? Eden::Remote::SyncChoice::server :
                                                                       Eden::Remote::SyncChoice::neither;
                    },
                    [this] { return sync_stop_.load(); });
                const std::string url = TextOf(item.setup.settings, "url");
                last.server = result.user.empty() ? url : result.user + " @ " + url;
                Eden::Report("save sync", (item.game.name + " (" + item.profile_name + "): " +
                                           (result.outcome == Eden::Remote::SyncOutcome::failed ? result.message :
                                            result.outcome == Eden::Remote::SyncOutcome::uploaded ? "uploaded" :
                                            result.outcome == Eden::Remote::SyncOutcome::downloaded ? "downloaded" :
                                            result.outcome == Eden::Remote::SyncOutcome::kept ? "conflict left as it is" :
                                            result.outcome == Eden::Remote::SyncOutcome::no_game ? "the server does not have the game" :
                                                                                                    "already in step"))
                                              .c_str());
            }
            // After a game: done with it unless it failed (then it is tried again on the next start),
            // or the menu closed in the middle (a conflict not answered is not an answer).
            if (!before && result.outcome != Eden::Remote::SyncOutcome::failed && !sync_stop_) {
                auto pending = ReadPending();
                std::erase(pending, std::pair{item.job.profile, item.job.file});
                WritePending(pending);
            }
            last.game = item.game.name;
            last.profile = item.profile_name;
            if (result.outcome == Eden::Remote::SyncOutcome::failed) {
                last.stage = pe::ui::SaveSyncStage::failed;
                last.error = result.message;
                last.too_old = result.too_old;
                last.server_version = result.version;
                last.needed_version = result.needed;
            } else if (last.stage != pe::ui::SaveSyncStage::failed) {
                last.outcome = result.outcome == Eden::Remote::SyncOutcome::uploaded   ? pe::ui::SaveSyncOutcome::uploaded :
                               result.outcome == Eden::Remote::SyncOutcome::downloaded ? pe::ui::SaveSyncOutcome::downloaded :
                               result.outcome == Eden::Remote::SyncOutcome::kept       ? pe::ui::SaveSyncOutcome::kept :
                               result.outcome == Eden::Remote::SyncOutcome::no_game    ? pe::ui::SaveSyncOutcome::no_game :
                                                                                         pe::ui::SaveSyncOutcome::same;
            }
        }
        const std::lock_guard lock(sync_lock_);
        sync_ = last;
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
    if (!save_sync_wanted(file)) return;
    auto pending = ReadPending();
    const std::pair<std::string, std::string> job{CurrentProfile(user_), file};
    if (std::find(pending.begin(), pending.end(), job) == pending.end()) pending.push_back(job);
    WritePending(pending);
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
            const std::string url = TextOf(entry->settings, "url");
            const std::string user = TextOf(entry->settings, "__server_user");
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
    const std::vector<PairSource> sources = PairSources();
    if (profile_index < 0 || profile_index >= static_cast<int>(profiles.size()) || server_index < 0 ||
        server_index >= static_cast<int>(sources.size()))
        return false;
    const auto profile = profiles[static_cast<std::size_t>(profile_index)];
    const PairSource source = sources[static_cast<std::size_t>(server_index)];
    {
        const std::lock_guard lock(pair_lock_);
        pair_ = {};
        pair_.stage = pe::ui::PairingStage::asking;
        pair_.profile = profile.name;
        pair_.server = source.name;
    }
    pair_stop_ = false;
    KeepSaveSyncFile(profiles); // the profile's entry is there to be filled in
    pair_thread_ = std::thread([this, key = profile.Key(), name = profile.name, source] {
        const std::string folder = SyncFolder() + "/" + key;
        const auto fail = [&](std::string error, bool denied = false, bool expired = false) {
            const std::lock_guard lock(pair_lock_);
            pair_.stage = pe::ui::PairingStage::failed;
            pair_.error = std::move(error);
            pair_.denied = denied;
            pair_.expired = expired;
            Eden::Report("save sync", ("pairing " + name + " with " + source.name + ": " +
                                       (denied ? "denied" : expired ? "expired" : pair_.error)).c_str());
        };
        Eden::Remote::PairingStart start;
        std::string error;
        const auto stopped = [this] { return pair_stop_.load(); };
        if (!source.pairing->start(source.settings, folder, &start, &error, stopped)) {
            if (pair_stop_) {
                const std::lock_guard lock(pair_lock_);
                pair_ = {};
                return;
            }
            return fail(error);
        }
        if (pair_stop_) {
            const std::lock_guard lock(pair_lock_);
            pair_ = {};
            return;
        }
        {
            const std::lock_guard lock(pair_lock_);
            pair_.stage = pe::ui::PairingStage::waiting;
            pair_.code = start.user_code;
            pair_.address = start.address;
            pair_until_ = std::chrono::steady_clock::now() + std::chrono::seconds(start.expires_in);
        }
        int interval = start.interval;
        for (;;) {
            // Waits the interval, looking now and then whether it is cancelled.
            for (int tenth = 0; tenth < interval * 10; ++tenth) {
                if (pair_stop_) {
                    const std::lock_guard lock(pair_lock_);
                    pair_ = {};
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            if (std::chrono::steady_clock::now() > pair_until_) return fail({}, false, true);
            start.interval = interval; // slow_down adds to the interval used so far
            const Eden::Remote::PairingResult result = source.pairing->poll(source.settings, folder, start, stopped);
            // Cancelled while it asked: not linked, whatever the answer.
            if (pair_stop_) {
                const std::lock_guard lock(pair_lock_);
                pair_ = {};
                return;
            }
            switch (result.state) {
            case Eden::Remote::PairingState::pending:
                interval = std::max(1, result.interval);
                continue;
            case Eden::Remote::PairingState::denied:
                return fail({}, true);
            case Eden::Remote::PairingState::expired:
                return fail({}, false, true);
            case Eden::Remote::PairingState::failed:
                return fail(result.error);
            case Eden::Remote::PairingState::approved: {
                Eden::SaveSync::Json fields = Eden::SaveSync::Json::parse(result.entry.dump());
                if (!result.user.empty()) fields["__server_user"] = result.user;
                if (!Eden::SaveSync::SetEntry(key, fields)) return fail("save-sync.json cannot be written");
                const std::lock_guard lock(pair_lock_);
                pair_.stage = pe::ui::PairingStage::done;
                pair_.user = result.user;
                Eden::Report("save sync", ("paired " + name + " with " + source.name + " as " + result.user).c_str());
                return;
            }
            }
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
    pair_stop_ = true;
    const std::lock_guard lock(pair_lock_);
    if (pair_.stage == pe::ui::PairingStage::done || pair_.stage == pe::ui::PairingStage::failed) pair_ = {};
}

bool EdenServices::unlink_profile(int profile_index) {
    const auto profiles = Eden::Profiles::Read();
    if (profile_index < 0 || profile_index >= static_cast<int>(profiles.size())) return false;
    const auto& profile = profiles[static_cast<std::size_t>(profile_index)];
    const bool unlinked = Eden::SaveSync::SetEntry(profile.Key(), Eden::SaveSync::Json::object());
    if (unlinked) Eden::Report("save sync", ("unlinked " + profile.name).c_str());
    return unlinked;
}
