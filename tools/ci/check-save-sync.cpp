// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise PE's real catalog matching, sync decisions, archive and backup code.
// Only the remote server is replaced by an in-process store.
#include "file_names.h"
#include "remote/backends.h"
#include "remote/catalog.h"
#include "remote/save_sync.h"
#include "storage_io.h"

#include <cassert>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Eden::Remote {
namespace {
namespace fs = std::filesystem;

struct Server {
    SavePlan plan;
    bool cancel = false;
    bool reject_confirmation = false;
    bool finished = false;
    bool uploaded = false;
    int downloads = 0;
    std::string confirmed_hash;
} server;

class Store final : public SaveStore {
public:
    std::string address() const override { return "test"; }
    std::string user() const override { return "player"; }
    bool prepare(const Stopped&, std::string*) override { return true; }
    bool games(std::vector<SourceGame>* games, const Stopped&, std::string*) override {
        auto& game = games->emplace_back();
        game.id = "42";
        game.name = "Different name";
        game.title_id = "0100000000000001";
        game.files.push_back({"7", "Different.nsp", 100, FileKind::game});
        return true;
    }
    bool compare(const SourceGame&, const LocalSave&, SavePlan* plan, std::string*) override {
        *plan = server.plan;
        return true;
    }
    bool upload(const SourceGame&, const LocalSave&, const std::string& path, bool, bool*, std::string*) override {
        server.uploaded = fs::is_regular_file(path);
        return server.uploaded;
    }
    bool download(const SourceGame&, const SavePlan&, const std::string& path, std::string*) override {
        ++server.downloads;
        return fs::copy_file("server.zip", path);
    }
    bool finish(bool done, const std::string& remote, const std::string& hash, std::string* error) override {
        assert(remote.empty() == hash.empty());
        server.finished = done;
        if (done && !hash.empty()) {
            assert(remote == server.plan.remote);
            if (server.reject_confirmation) {
                *error = "confirmation failed";
                return false;
            }
            server.confirmed_hash = hash;
        }
        return done;
    }
};

bool List(const std::string& path, std::vector<std::string>* entries) {
    for (const auto& item : fs::directory_iterator(path)) entries->push_back(item.path().filename().string());
    return true;
}
} // namespace

std::unique_ptr<SaveStore> MakeSaveStore(const std::string&, const nlohmann::json&, const std::string&, std::string*) {
    return std::make_unique<Store>();
}

void CheckSaveSync() {
    const SyncGame game{0x0100000000000001ULL, "Example", "Example.nsp"};
    const auto title = FileNames::TitleName(game.title_id);
    const SyncPlaces places{"sync/local/" + title, "sync/store", "sync/store/work", "sync/backups", List};
    const auto live = places.save + "/data";
    const auto state = places.store + "/synced.json";
    fs::create_directories(places.save);
    fs::create_directory("upstream");
    assert(Storage::Replace(live, "before"));
    assert(Storage::Replace("upstream/data", "after"));
    SaveArchive::Folder remote;
    std::string expected, error;
    assert(SaveArchive::List("upstream", title, List, &remote, &error));
    assert(SaveArchive::Hash(remote, &expected, &error));
    assert(SaveArchive::Pack(remote, "server.zip", &error));

    const auto collision = places.work + "/" + title + "-store.zip";
    fs::create_directories(collision);
    assert(Storage::Replace(collision + "/keep", "user data"));
    const auto blocked = SyncSaveData("test", {}, game, places, {}, [] { return false; });
    assert(blocked.outcome == SyncOutcome::failed && Storage::ReadOrEmpty(collision + "/keep") == "user data");
    assert(Storage::ReadOrEmpty(live) == "before" && !fs::exists(state));
    fs::remove_all(collision);

    const auto run = [&](SyncChoice choice = SyncChoice::server) {
        server.finished = server.uploaded = false;
        server.confirmed_hash.clear();
        auto result = SyncSaveData("test", {}, game, places, [choice](const SavePlan&, const LocalSave&) {
            return choice;
        }, [] { return server.cancel; });
        assert(fs::is_empty(places.work));
        assert(!fs::exists(places.save + ".incoming"));
        return result;
    };
    server.plan.action = SaveAction::conflict;
    server.plan.remote = "1";
    server.plan.remote_hash = "different";
    assert(run().outcome == SyncOutcome::failed);
    assert(!server.finished && !fs::exists(state) && Storage::ReadOrEmpty(live) == "before");
    server.plan.remote_hash = expected;
    const auto incoming = places.save + ".incoming";
    assert(Storage::Replace(incoming, "keep this file"));
    const auto conflict = SyncSaveData("test", {}, game, places,
        [](const SavePlan&, const LocalSave&) { return SyncChoice::server; }, [] { return false; });
    assert(conflict.outcome == SyncOutcome::failed && Storage::ReadOrEmpty(incoming) == "keep this file");
    assert(!server.finished && !fs::exists(state) && Storage::ReadOrEmpty(live) == "before");
    fs::remove(incoming);
    fs::create_directory(incoming);
    assert(Storage::Replace(incoming + "/leftover", "interrupted"));
    server.cancel = true;
    assert(run().outcome == SyncOutcome::failed);
    assert(!server.finished && !fs::exists(state) && Storage::ReadOrEmpty(live) == "before");
    server.cancel = false;
    assert(run(SyncChoice::neither).outcome == SyncOutcome::kept);
    assert(!fs::exists(state) && Storage::ReadOrEmpty(live) == "before");

    assert(run().outcome == SyncOutcome::downloaded);
    assert(server.finished && server.confirmed_hash == expected);
    assert(Storage::ReadOrEmpty(live) == "after");
    const auto synced = Storage::ReadOrEmpty(state);
    assert(nlohmann::json::parse(synced)["games"][title]["console"] == expected);
    assert(run().outcome == SyncOutcome::same);
    assert(server.confirmed_hash.empty() && !server.uploaded);

    // Only the console changed. Preserve the baseline on an unsuccessful
    // state write, then retry. A failed acknowledgement also reaches the UI.
    assert(Storage::Replace(live, "next"));
    fs::create_directory(state + ".tmp");
    assert(run().outcome == SyncOutcome::failed);
    assert(server.uploaded && !server.finished && Storage::ReadOrEmpty(state) == synced);
    fs::remove(state + ".tmp");
    assert(run().outcome == SyncOutcome::uploaded);
    assert(server.uploaded && server.finished);
    server.reject_confirmation = true;
    assert(run().message == "confirmation failed");
    assert(server.confirmed_hash.empty() && Storage::ReadOrEmpty(live) == "after");
    const auto installed = server.downloads;
    const auto pending = nlohmann::json::parse(Storage::ReadOrEmpty(state));
    assert(pending["games"][title]["unconfirmed"] == "1");
    assert(run().message == "confirmation failed" && server.downloads == installed);
    server.reject_confirmation = false;
    assert(run().outcome == SyncOutcome::same && server.confirmed_hash == expected);
    assert(server.downloads == installed && Storage::ReadOrEmpty(state) == synced);
    assert(run().outcome == SyncOutcome::same && server.confirmed_hash.empty());

    // An equal hash on a different save ID is not a receipt for that version.
    assert(Storage::Replace(state, pending.dump()));
    server.plan.remote = "2";
    assert(run().outcome == SyncOutcome::same && server.confirmed_hash.empty());
    assert(server.downloads == installed && Storage::ReadOrEmpty(state) == synced);

    assert(Storage::Replace(state, "{"));
    assert(run().outcome == SyncOutcome::failed);
    assert(!server.finished && Storage::ReadOrEmpty(state) == "{");
}
} // namespace Eden::Remote
