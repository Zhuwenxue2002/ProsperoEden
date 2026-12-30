// SPDX-License-Identifier: GPL-3.0-or-later
#include "jit_list.h"
#include "profiles.h"
#include "remote/download_files.h"
#include "remote/download_queue.h"
#include "remote/save_archive.h"
#include "remote/save_backup.h"
#include "ryujinx_saves.h"
#include "save_sync_config.h"
#include "save_sync_pending.h"
#include "settings_store.h"
#include "storage_io.h"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

void CheckDirectory();
void CheckCover();
void CheckTextures();
void CheckRomm();
void CheckPadButtons();
void CheckHaptics();
void CheckMenuAudio();
void CheckLibraryScan();
namespace Eden::Remote {
void CheckCatalog();
void CheckRemote();
void CheckSaveSync();
}

namespace {
namespace fs = std::filesystem;
namespace Storage = Eden::Storage;
namespace Archive = Eden::Remote::SaveArchive;
namespace Backup = Eden::Remote::SaveBackup;
const std::string title = "0100000000000001";

bool List(const std::string& folder, std::vector<std::string>* names) {
    for (const auto& entry : fs::directory_iterator(folder))
        names->push_back(entry.path().filename().string());
    return true;
}

void CheckJitList() {
    using namespace Eden::JitList;
    constexpr Value base = 0x8000000, mode = Value{1} << 56;
    const auto entries = Encode({base + 8, base + 8, mode | (base + 4), base - 4,
                                 kSingleStep | base, base + 16},
                                base, 16, {8, 0, 20});
    assert((entries == std::vector<Value>{8, mode | 4, 0}));
    assert(Decode(entries[1], base + 16) == (mode | (base + 20)));

    BuildId build{1};
    const std::string path = "game.blocks";
    assert(Save(path, build, entries));
    const auto original = Storage::ReadOrEmpty(path);
    assert(original.starts_with("EJL1") && original.size() == 44 + entries.size() * sizeof(Value));
    assert(Load(path, build) == entries && Load(path, BuildId{2}).empty());
    fs::create_directory(path + ".tmp");
    assert(!Save(path, build, {4}) && Load(path, build) == entries);
    fs::remove(path + ".tmp");
    assert(Storage::Replace(path, original.substr(0, original.size() - 1)));
    assert(Load(path, build).empty());
    std::puts("JIT list: relocation, deduplication, build ID, truncation and failed replacement PASS");
}

void CheckBackup() {
    Eden::Remote::SyncPlaces places;
    places.save = "local/" + title;
    places.backups = "backups";
    places.lister = List;
    const auto folder = places.backups + "/" + title;
    const auto note = folder + ".replacing";
    const auto backup = folder + "/previous";
    const auto save = places.save + "/data";
    std::string error;
    fs::create_directories("local");
    fs::create_directories(folder);
    assert(Backup::Recover(places, title, &error));

    // Simulate a crash after the first rename. An inaccessible backup must
    // leave the record intact, then a retry can restore the original.
    assert(Storage::Replace(note, backup + "\n"));
    assert(!Backup::Recover(places, title, &error));
    assert(fs::exists(note) && !fs::exists(places.save));
    fs::create_directory(backup);
    assert(Storage::Replace(backup + "/data", "old"));
    assert(Backup::Recover(places, title, &error));
    assert(!fs::exists(note) && Storage::ReadOrEmpty(save) == "old");
    assert(Backup::Recover(places, title, &error));

    // A failed second rename rolls back. A completed swap takes precedence
    // over a record left behind before the final unlink.
    assert(!Backup::Install("absent", places, title, &error));
    assert(Storage::ReadOrEmpty(save) == "old" && !fs::exists(note));
    // A hand-kept copy and a linked directory do not consume retention
    // slots. Exercise both the original timestamp and the collision suffix.
    const auto manual = folder + "/20251231-235959-before-update";
    const auto linked = folder + "/20251231-235959-2";
    fs::create_directory(manual);
    assert(Storage::Replace(manual + "/data", "hand-kept"));
    fs::create_directory_symlink(fs::absolute(manual), linked);
    fs::create_directory(folder + "/20250101-000000");
    fs::create_directory(folder + "/20250101-000000-10");
    for (int n = 0; n < 5; ++n) {
        fs::create_directory("incoming");
        assert(Storage::Replace("incoming/data", std::to_string(n)));
        assert(Backup::Install("incoming", places, title, &error));
        assert(Storage::ReadOrEmpty(save) == std::to_string(n));
    }
    std::vector<std::string> kept;
    List(folder, &kept);
    assert(kept.size() == 5);
    assert(Storage::ReadOrEmpty(manual + "/data") == "hand-kept" && fs::is_symlink(linked));
    std::string last;
    for (const auto& name : kept) {
        const auto path = folder + "/" + name;
        if (Storage::ReadOrEmpty(path + "/data") == "3") last = path;
    }
    assert(!last.empty() && Storage::Replace(note, last + "\n"));
    assert(Backup::Recover(places, title, &error));
    assert(!fs::exists(note) && Storage::ReadOrEmpty(save) == "4");
    fs::rename(places.save, "parked-save");
    assert(Storage::Replace(note, linked + "\n"));
    assert(!Backup::Recover(places, title, &error));
    assert(fs::exists(note) && fs::is_symlink(linked) && !fs::exists(places.save));
    fs::rename("parked-save", places.save);
    assert(Backup::Recover(places, title, &error));
    fs::rename(places.backups, "original-backups");
    fs::create_directory_symlink(fs::absolute("original-backups"), places.backups);
    assert(Storage::Replace(note, last + "\n"));
    assert(!Backup::Recover(places, title, &error));
    assert(fs::exists(note) && Storage::ReadOrEmpty(save) == "4");
    fs::remove(places.backups);
    fs::rename("original-backups", places.backups);
    assert(Backup::Recover(places, title, &error));
}

void CheckArchive() {
    std::string error, local;
    Archive::Unpacked hashes;
    fs::create_directories("source/nested");
    assert(Storage::Replace("source/data", "main"));
    assert(Storage::Replace("source/nested/extra", "more"));
    Archive::Folder files;
    assert(Archive::List("source", title, List, &files, &error));
    assert(Archive::Hash(files, &local, &error));
    assert(Archive::Pack(files, "save.zip", &error));
    assert(Archive::Unpack("save.zip", "extracted", title, &hashes, &error));
    assert(!local.empty() && hashes.archive_hash == local && hashes.console_hash == local);
    assert(Storage::ReadOrEmpty("extracted/data") == "main");
    assert(Storage::ReadOrEmpty("extracted/nested/extra") == "more");

    files = {};
    files.files = {{".nx_save_meta.bin", "source/data"}};
    assert(Archive::Pack(files, "meta.zip", &error));
    assert(!Archive::Unpack("meta.zip", "empty", title, &hashes, &error));
    assert(!fs::exists("empty"));
    files.files.emplace_back("data", "source/data");
    files.files.emplace_back("nested/extra", "source/nested/extra");
    std::string jksv;
    assert(Archive::Hash(files, &jksv, &error));
    assert(Archive::Pack(files, "jksv.zip", &error));
    assert(Archive::Unpack("jksv.zip", "jksv", title, &hashes, &error));
    assert(jksv != local && hashes.archive_hash == jksv && hashes.console_hash == local);
    assert(!fs::exists("jksv/.nx_save_meta.bin"));
    files.files = {{"data", "source/data"}, {"./data", "source/nested/extra"}};
    assert(Archive::Pack(files, "repeat.zip", &error));
    assert(!Archive::Unpack("repeat.zip", "ambiguous", title, &hashes, &error));
    assert(!fs::exists("ambiguous"));

    // Neither an external file nor a directory link belongs to a save.
    fs::create_symlink(fs::absolute("save.zip"), "source/linked");
    assert(!Archive::List("source", title, List, &files, &error));
    fs::remove("source/linked");
    fs::create_directory_symlink(fs::absolute("extracted"), "source/linked");
    assert(!Archive::List("source", title, List, &files, &error));
    assert(!Archive::List("source/linked", title, List, &files, &error));
    std::puts("Save storage: manual backup retention, recovery and linked entries PASS");
}

void CheckTransfers() {
    namespace Saves = Eden::RyujinxSaves;
    using Result = Saves::ImportResult;
    const std::string account = "live/account", device = "live/device";
    const std::string source = "imports/" + title;
    std::string error;
    for (const auto& dir : {account, device, source + "/account", source + "/device"})
        fs::create_directories(dir);
    assert(Storage::Replace(account + "/a", "old account"));
    assert(Storage::Replace(device + "/d", "old device"));
    assert(Storage::Replace(source + "/account/a", "new account"));
    assert(Storage::Replace(source + "/device/d", "new device"));
    auto saves = Saves::FindFolderSaves("imports", 0x0100000000000001ULL, error);
    assert(saves.size() == 2);
    if (saves.front().kind == Saves::Kind::Device) std::swap(saves.front(), saves.back());
    assert(saves.front().kind == Saves::Kind::Account && saves.back().kind == Saves::Kind::Device);

    // A read failure on the second source must leave both live saves alone.
    fs::rename(source + "/device", "disconnected");
    assert(Saves::Import(saves, account, device, "history", title, error) == Result::Failed);
    assert(Storage::ReadOrEmpty(account + "/a") == "old account");
    assert(Storage::ReadOrEmpty(device + "/d") == "old device");
    assert(!fs::exists("history/" + title + "-account"));
    fs::rename("disconnected", source + "/device");

    // Simulate a destination disappearing between preflight and rename:
    // the first swap moves the nested destination out of the way.
    fs::create_directory(account + "/nested");
    assert(Saves::Import(saves, account, account + "/nested", "history", title, error) == Result::Failed);
    assert(Storage::ReadOrEmpty(account + "/a") == "old account" && fs::exists(account + "/nested"));
    assert(Saves::Import(saves, account, device, "history", title, error) == Result::Replaced);
    assert(Storage::ReadOrEmpty(account + "/a") == "new account");
    assert(Storage::ReadOrEmpty(device + "/d") == "new device");
    assert(Storage::ReadOrEmpty("history/" + title + "-account/a") == "old account");
    assert(Storage::ReadOrEmpty("history/" + title + "-device/d") == "old device");
    assert(Saves::Import(saves, account, device, "history", title, error) == Result::Failed);
    assert(Storage::ReadOrEmpty("history/" + title + "-account/a") == "old account");

    assert(Saves::Export(account, device, "exports/first", error));
    assert(Storage::Replace(account + "/a", "later"));
    assert(!Saves::Export(account, device, "exports/first", error));
    assert(Storage::ReadOrEmpty("exports/first/account/a") == "new account");
    assert(Storage::ReadOrEmpty("exports/first/device/d") == "new device");
    assert(!Saves::Export(account, device + "/d", "exports/partial", error));
    assert(!fs::exists("exports/partial") && !fs::exists("exports/partial.incoming"));
    assert(Saves::Export(account, "absent", "exports/single", error));
    assert(!fs::exists("exports/single/device"));
}

void CheckDownloadFiles() {
    Eden::Remote::Paths paths;
    paths.downloads = "library/stage";
    paths.roms = "library/roms";
    paths.updates = "library/updates";
    Eden::Remote::Game game;
    game.id = "1";
    game.source = "source";
    game.file = "Demo/Demo.nsp";
    game.parts = {{"1", "Demo.nsp", 4, false}, {"2", "Update.nsp", 3, true}, {"3", "Extra.nsp", 1, true}};
    const Eden::Remote::DownloadFiles::Batch batch(paths, game);
    assert(batch.files.size() == 3 && batch.files.back().source.name == "Demo.nsp");
    const auto& base = batch.files.back();
    const auto& update = batch.files.front();
    const auto& extra = batch.files[1];
    fs::create_directories(paths.updates);
    assert(batch.staging.Prepare() && batch.staging.Ready());
    std::string error;
    fs::create_symlink("missing", base.staged);
    std::error_code ec;
    assert(Eden::Remote::DownloadFiles::Size(base.staged, ec) < 0 && ec);
    fs::remove(base.staged);
    assert(Storage::Replace(base.staged, "base"));
    assert(Storage::Replace(update.staged, "new"));
    assert(batch.Present() == 7);
    assert(!batch.Publish(&error));
    assert(!fs::exists(batch.folder) && fs::exists(update.staged));
    assert(Storage::Replace(extra.staged, "wrong size"));
    assert(!batch.Publish(&error));
    assert(!fs::exists(batch.folder) && fs::exists(base.staged));

    // A manually placed legacy update wins even if the transfer was ready.
    assert(Storage::Replace(update.legacy, "player copy"));
    assert(Storage::Replace(extra.staged, "x"));
    assert(batch.Publish(&error));
    assert(Storage::ReadOrEmpty(update.legacy) == "player copy" && !fs::exists(update.target));
    assert(Storage::ReadOrEmpty(base.target) == "base" && Storage::ReadOrEmpty(extra.target) == "x");
    assert(fs::is_empty(batch.staging.game));
    assert(batch.Publish(&error));
    batch.staging.Remove({});
    fs::create_directory_symlink(fs::absolute(batch.folder), paths.downloads);
    assert(!batch.staging.Prepare() && !batch.staging.Ready());
    assert(!fs::exists(batch.folder + "/source"));
    fs::remove(paths.downloads);
    fs::create_directories(batch.staging.server);
    fs::create_directory_symlink(fs::absolute(batch.folder), batch.staging.game);
    assert(!batch.staging.Prepare() && !batch.Publish(&error));
    batch.staging.Remove({"Demo.nsp"});
    assert(Storage::ReadOrEmpty(base.target) == "base");
}

void CheckDownloads() {
    namespace Queue = Eden::Remote::DownloadQueue;
    const std::string file = "downloads/queue.json";
    Queue::Entries jobs;
    assert(Queue::Load(file, jobs) == Storage::ReadResult::Missing);
    fs::create_directory("downloads");
    const std::string valid = R"([{"source":"a","id":"1"},{"source":"b","id":"2"}])";
    assert(Storage::Replace(file, valid));
    assert(Queue::Load(file, jobs) == Storage::ReadResult::Ok);
    assert(jobs.size() == 2 && jobs[0].source == "a" && jobs[1].id == "2");
    assert(Storage::Replace(file, R"([{"source":"a","id":"1"},{}])"));
    assert(Queue::Load(file, jobs) == Storage::ReadResult::Error && jobs.size() == 2);
    assert(Storage::Replace(file, valid));
    auto next = jobs;
    next.pop_front();
    fs::create_directory(file + ".tmp");
    assert(!Queue::Commit(file, jobs, next));
    assert(jobs.size() == 2 && Storage::ReadOrEmpty(file) == valid);
    fs::remove(file + ".tmp");
    assert(Queue::Commit(file, jobs, next));
    assert(jobs.size() == 1 && jobs.front().source == "b");
    Queue::Entries reloaded;
    assert(Queue::Load(file, reloaded) == Storage::ReadResult::Ok);
    assert(reloaded.size() == 1 && reloaded.front().id == "2");
}

void CheckPending() {
    namespace Sync = Eden::SaveSync;
    const std::string file = "queue/pending.json";
    const Sync::Job first{std::string(32, '1'), "Game A/Game A.nsp"};
    const Sync::Job second{std::string(32, '2'), "Game B.xci"};
    assert(Sync::ReadPending(file)->empty());
    assert(Sync::SetPending(file, first, true));
    assert(Sync::SetPending(file, first, true));
    assert(Sync::ReadPending(file)->size() == 1);
    std::thread add([&] { assert(Sync::SetPending(file, second, true)); });
    std::thread complete([&] { assert(Sync::SetPending(file, first, false)); });
    add.join();
    complete.join();
    const auto jobs = Sync::ReadPending(file);
    assert(jobs && *jobs == Sync::Jobs{second});
    assert(Sync::SetPending(file, second, false));
    assert(!fs::exists(file));
    for (const std::string malformed : {"[", "{}", "[{}]", R"([{"profile":"?","file":"game.nsp"}])"}) {
        assert(Storage::Replace(file, malformed));
        assert(!Sync::ReadPending(file));
        assert(!Sync::SetPending(file, first, true));
        assert(!Sync::SetPending(file, second, false));
        assert(Storage::ReadOrEmpty(file) == malformed);
    }

    const std::string config = "queue/save-sync.json";
    assert(Sync::Reconcile({{first.profile, "Player 1"}}, config));
    const nlohmann::json values = {{"type", "romm"}, {"url", "http://example.invalid"}, {"extra", {1, 2}}};
    std::thread pair([&] { assert(Sync::SetEntry(first.profile, values, config)); });
    std::thread rename([&] { assert(Sync::Reconcile({{first.profile, "Renamed"}}, config)); });
    pair.join();
    rename.join();
    const auto data = Sync::Read(config);
    const auto* profile = Sync::Find(data, first.profile);
    assert(profile && profile->type == "romm" && profile->profile_name == "Renamed");
    const nlohmann::json fields = profile->settings;
    assert(fields["extra"] == values["extra"]);
    assert(Sync::SetEntry(first.profile, Sync::Json::object(), config));
    assert(Sync::Read(config).entries.front().type.empty());
    assert(Storage::Replace(config, "{"));
    assert(!Sync::SetEntry(first.profile, values, config));
    assert(!Sync::Reconcile({{first.profile, "Other"}}, config));
    assert(Storage::ReadOrEmpty(config) == "{");
}

void CheckHistory() {
    const std::string file = "preferences.json";
    assert(Storage::Replace(file, R"({"system":{"language":"ja"},"games":{"0100000000000001":{"language":"fr"}}})"));
    assert(Eden::RecordPlayedGame("A.nsp", file));
    assert(Eden::RecordPlayedGame("B.xci", file));
    assert(Eden::RecordPlayedGame("A.nsp", file));
    const auto settings = Eden::Settings::Load(file);
    assert(Eden::Settings::ReadLastGame(settings) == "A.nsp");
    assert(Eden::Settings::ReadRecentGames(settings) == std::vector<std::string>({"A.nsp", "B.xci"}));
    const int language = Eden::Settings::SystemLanguage(settings);
    for (const auto id : {0ULL, 0x0100000000000001ULL, 0x0100000000000002ULL})
        assert(Eden::Settings::GameLanguage(settings, id, language) ==
               Eden::LoadSessionSettings(id, file).preferences.language);
}

void CheckSessionSettings() {
    const std::string file = "session.json";
    assert(Storage::Replace(file, R"({
        "video":{"fps_overlay":true},
        "accessibility":{"reduce_motion":true},
        "audio":{"volume":50},
        "performance":{"fast_gpu":true,"async_shaders":true},
        "games":{"0100000000000001":{
            "console_mode":"handheld","renderer":"vulkan","fps_overlay":false,"mute":true,
            "rng_seed":123,"custom_rtc":true,"rtc_offset_minutes":-30,
            "performance":{"fast_gpu":false}
        }}
    })"));
    const auto id = 0x0100000000000001ULL;
    const auto session = Eden::LoadSessionSettings(id, file);
    assert(!session.docked && !session.preferences.hud && session.preferences.reduce_motion);
    assert(session.preferences.backend == Eden::GraphicsBackend::Vulkan);
    assert(Eden::AudioVolume(session.preferences) == 0);
    assert(!session.performance.fast_gpu && session.performance.async_shaders);
    assert(session.game.rng_seed == 123 && session.game.rtc_enabled && session.game.rtc_offset_minutes == -30);
    // A title without its own HUD flag changes the global setting. A title
    // with an override must leave the rest of the profile alone.
    assert(Eden::StoreHudEnabled(2, false, file));
    assert(Eden::StoreHudEnabled(id, true, file));
    assert(Eden::LoadSessionSettings(id, file).preferences.hud);
    for (const auto other : {0ULL, 2ULL}) {
        const auto next = Eden::LoadSessionSettings(other, file);
        assert(next.docked && !next.preferences.hud && next.game.hud == -1);
        assert(Eden::AudioVolume(next.preferences) == 0x4000);
        assert(next.performance.fast_gpu && !next.game.rtc_enabled && next.game.rng_seed == -1);
    }
    assert(Eden::Settings::Update(file, [](auto& doc) { doc["accessibility"]["reduce_motion"] = false; }));
    assert(!Eden::LoadSessionSettings(id, file).preferences.reduce_motion);
    assert(session.preferences.reduce_motion && !session.preferences.hud);
}

void CheckProfiles() {
    namespace Profiles = Eden::Profiles;
    const std::string table = "users/profiles.dat", settings = "users/settings.json";
    const auto initial = Profiles::Resolve(1, table, settings);
    assert(initial.profiles.size() == 1);
    auto rows = initial.profiles;
    rows[0].rest.front() = 10;
    rows[0].rest.back() = 42;
    rows.push_back(Profiles::Make("Player 2"));
    assert(Profiles::Write(rows, table));
    assert(Profiles::Choose(rows[0], 1, settings));
    assert(Profiles::Choose(rows[1], 2, settings));
    const auto loaded = Profiles::Read(table);
    assert(loaded.size() == 2 && loaded[0].rest == rows[0].rest && loaded[1].name == rows[1].name);
    assert(Profiles::CurrentIndex(loaded, settings) == 1);
    assert(Profiles::Resolve(1, table, settings).current == 0);
    assert(Profiles::Resolve(2, table, settings).current == 1);

    const auto saved = Storage::ReadOrEmpty(settings);
    const auto valid = Storage::ReadOrEmpty(table);
    assert(valid.size() == Profiles::kFileBytes);
    for (const auto& invalid : {valid.substr(0, 0x100), valid + "?", std::string(valid.size(), '\0')}) {
        assert(Storage::Replace(table, invalid));
        assert(Profiles::Resolve(1, table, settings).profiles.empty());
        assert(Storage::ReadOrEmpty(table) == invalid && Storage::ReadOrEmpty(settings) == saved);
    }
    assert(Storage::Replace(table, valid));
    assert(Storage::Replace(settings, "{"));
    assert(Profiles::Resolve(1, table, settings).profiles.empty());
    assert(Profiles::CurrentIndex(loaded, settings) < 0);
}

void CheckSettings() {
    const std::string file = "profiles.json";
    Eden::Profiles::Profile first, second;
    first.id[0] = 1;
    second.id[0] = 2;
    assert(Eden::Profiles::Choose(first, 1, file));
    assert(Eden::RecordPlayedGame("First.nsp", file));
    assert(Eden::SaveGameDocked(1, false, file));
    assert(Eden::Profiles::Seed(second, file));
    assert(Eden::Profiles::Choose(second, 2, file));
    assert(Eden::Settings::ReadLastGame(Eden::Settings::Load(file)).empty());
    assert(!Eden::LoadGameDocked(1, file));

    // Independent edits to the same file must both survive.
    std::thread history([&] { assert(Eden::RecordPlayedGame("Second.xci", file)); });
    std::thread mode([&] { assert(Eden::SaveGameDocked(1, true, file)); });
    history.join();
    mode.join();
    assert(Eden::LoadGameDocked(1, file));
    assert(Eden::LoadSessionSettings(1, file).docked);
    assert(Eden::Settings::ReadLastGame(Eden::Settings::Load(file)) == "Second.xci");
    assert(Eden::SaveRoomConnection({"room.invalid", 24872, "Player", "private"}, file));
    assert(Eden::Settings::Update(file, [](auto& doc) { doc["multiplayer"]["extra"] = 7; }));
    assert(Eden::SaveRoomNickname("Public", file));
    const auto room = Eden::LoadRoomConnection(file);
    assert(room.nickname == "Public" && room.host == "room.invalid" && room.port == 24872);
    assert(room.password == "private" && Eden::Settings::Load(file).at("multiplayer").at("extra") == 7);
    assert(!Eden::SaveRoomNickname(std::string(21, 'x'), file));
    assert(Eden::SaveAssetsDir("/mnt/ext1/games", file));
    assert(Eden::Profiles::Choose(first, 1, file));
    assert(Eden::LoadRoomConnection(file).nickname.empty());
    assert(Eden::LoadSavedAssetsDir(file) == "/mnt/ext1/games");
    assert(!Eden::LoadGameDocked(1, file));
    assert(!Eden::LoadSessionSettings(1, file).docked);
    assert(Eden::Settings::ReadLastGame(Eden::Settings::Load(file)) == "First.nsp");

    assert(Storage::Replace(file, R"({"multiplayer":false})"));
    assert(!Eden::SaveRoomNickname("Other", file) && !Eden::SaveRoomConnection(room, file));
    assert(Storage::ReadOrEmpty(file) == R"({"multiplayer":false})");
    for (const std::string input : {"{", "[]", R"({"library":false})"}) {
        assert(Storage::Replace(file, input));
        assert(!Eden::RecordPlayedGame("Other.nsp", file));
        assert(Storage::ReadOrEmpty(file) == input);
    }
}
} // namespace

int main() {
    CheckPadButtons();
    CheckHaptics();
    CheckMenuAudio();
    CheckLibraryScan();
    CheckDirectory();
    CheckCover();
    CheckTextures();
    CheckRomm();
    CheckJitList();
    CheckBackup();
    CheckArchive();
    Eden::Remote::CheckCatalog();
    Eden::Remote::CheckRemote();
    Eden::Remote::CheckSaveSync();
    CheckTransfers();
    CheckDownloadFiles();
    CheckDownloads();
    CheckPending();
    CheckHistory();
    CheckSessionSettings();
    CheckProfiles();
    CheckSettings();
    std::puts("Storage: recovery, rollback, retention, archives, transfers, profiles and settings PASS");
}
