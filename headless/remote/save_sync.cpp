// SPDX-License-Identifier: GPL-3.0-or-later
// A game's save data kept in step with a profile's save store; see save_sync.h.
#include "save_sync.h"

#include "file_names.h"
#include "remote/backends.h"
#include "remote/catalog.h"
#include "remote/json_fields.h"
#include "remote/save_backup.h"
#include "storage_io.h"

#include <cerrno>
#include <filesystem>
#include <memory>
#include <utility>
#include <vector>
#include <unistd.h>

namespace Eden::Remote {
namespace {

namespace fs = std::filesystem;

SyncResult Result(SyncOutcome outcome, std::string message = {}, const std::string& user = {}) {
    SyncResult result;
    result.outcome = outcome;
    result.message = std::move(message);
    result.user = user;
    return result;
}

SyncResult Failed(std::string message, const std::string& user = {}) {
    return Result(SyncOutcome::failed, std::move(message), user);
}

bool RemoveArchive(const std::string& path) {
    // The work ZIP is always a file. Never recursively delete a directory
    // at that path or proceed to overwrite an archive we could not clear.
    return ::unlink(path.c_str()) == 0 || errno == ENOENT;
}

bool RemoveIncoming(const std::string& path) {
    if (!Storage::IsDirectoryNoFollow(path)) return errno == ENOENT;
    std::error_code status;
    fs::remove_all(path, status);
    return !status;
}

// What each game's save data was when the console last had it in step with the store: the
// content hash of the console's and of the store's copy (the same save data, but packed another
// way, as JKSV's zips are, has another hash). It is the store's, as the server and user it is
// (another one, paired since, knows nothing of it). <store>/synced.json:
//   {"server": "<address> <user>",
//    "games": {"<title ID>": {"console": "<hash>", "store": "<hash>", "game": "<the store's id of it>"}}}
// The store's game it was in step with counts too: the same title as another game of the store
// (another file of it, found first once the store's list changed) knows nothing of it either.
struct InStep {
    std::string console;
    std::string store;
    std::string game;
    std::string unconfirmed; // installed save ID, until the server accepts the receipt
};

bool LoadSynced(const std::string& path, const std::string& server, nlohmann::json* synced) {
    std::string text;
    const auto status = Storage::Read(path, text);
    if (status == Storage::ReadResult::Error) return false;
    if (status == Storage::ReadResult::Ok) {
        *synced = nlohmann::json::parse(text, nullptr, false);
        if (!synced->is_object() || !synced->contains("server") || !synced->at("server").is_string() ||
            !synced->contains("games") || !synced->at("games").is_object()) return false;
        if (synced->at("server") == server) return true;
    }
    *synced = {{"server", server}, {"games", nlohmann::json::object()}};
    return true;
}

InStep Synced(const nlohmann::json& synced, const std::string& title) {
    const auto& games = synced.at("games");
    const auto found = games.find(title);
    if (found == games.end() || !found->is_object()) return {};
    using JsonFields::Text;
    return {Text(*found, "console"), Text(*found, "store"), Text(*found, "game"), Text(*found, "unconfirmed")};
}

bool KeepSynced(const std::string& path, nlohmann::json& synced, const std::string& title, const InStep& now) {
    nlohmann::json entry = {{"console", now.console}, {"store", now.store}, {"game", now.game}};
    if (!now.unconfirmed.empty()) entry["unconfirmed"] = now.unconfirmed;
    auto& recorded = synced["games"][title];
    if (recorded == entry) return true;
    recorded = entry;
    return Storage::Replace(path, synced.dump(2) + "\n");
}

// Verify both the download and the files written to disk before touching the
// live save. Cancellation during unpacking leaves the original in place.
bool Replace(const std::string& zip, const SyncPlaces& places, const std::string& title,
             const std::string& expected, const Stopped& stopped, InStep* now, std::string* error) {
    const std::string incoming = places.save + ".incoming";
    if (!RemoveIncoming(incoming)) {
        *error = "Cannot prepare the save staging folder " + incoming;
        return false;
    }
    SaveArchive::Unpacked hashes;
    if (SaveArchive::Unpack(zip, incoming, title, &hashes, error)) {
        if (stopped && stopped()) {
            *error = "Save sync cancelled";
        } else if (!expected.empty() && hashes.archive_hash != FileNames::Lower(expected)) {
            *error = "The downloaded save does not match the server's copy";
        } else if (SaveBackup::Install(incoming, places, title, error)) {
            now->console = std::move(hashes.console_hash);
            now->store = std::move(hashes.archive_hash);
            return true;
        }
    }
    RemoveIncoming(incoming);
    return false;
}

} // namespace

SyncResult SyncSaveData(const std::string& type, const nlohmann::json& settings, const SyncGame& game,
                        const SyncPlaces& places, const SyncChooser& choose, const Stopped& stopped) {
    if (game.title_id == 0) return Failed("The game's title ID is not known");
    std::string error;
    // An offline server must not prevent recovery of a local save.
    const std::string title = FileNames::TitleName(game.title_id);
    if (!SaveBackup::Recover(places, title, &error)) return Failed(error);
    std::unique_ptr<SaveStore> store = MakeSaveStore(type, settings, places.store, &error);
    if (!store) return Failed(error);
    if (!store->prepare(stopped, &error)) {
        SyncResult result = Failed(error);
        result.too_old = store->too_old(&result.version, &result.needed);
        return result;
    }
    const std::string user = store->user();

    // The game on the store: as a download source's game is found on the console.
    std::vector<SourceGame> games;
    if (!store->games(&games, stopped, &error)) return Failed(error, user);
    const std::string normal = NormalName(game.name);
    const SourceGame* found = nullptr;
    for (const SourceGame& candidate : games) {
        Game made;
        if (AsGame({}, candidate, &made) && SameAsLocal(made, game.title_id, normal, game.file)) {
            found = &candidate;
            break;
        }
    }
    if (found == nullptr) return Result(SyncOutcome::no_game, {}, user);

    SaveArchive::Folder folder;
    if (!SaveArchive::List(places.save, title, places.lister, &folder, &error)) return Failed(error, user);
    std::error_code made;
    fs::create_directories(places.work, made);
    if (made) return Failed("Cannot create " + places.work, user);
    const std::string packed = places.work + "/" + title + ".zip";
    const std::string fetched = places.work + "/" + title + "-store.zip";
    if (!Storage::IsDirectoryNoFollow(places.work) || !RemoveArchive(packed) || !RemoveArchive(fetched))
        return Failed("Cannot prepare save sync archives in " + places.work, user);
    LocalSave local;
    local.file_name = title + ".zip";
    if (!folder.files.empty()) {
        if (!SaveArchive::Hash(folder, &local.hash, &error)) return Failed(error, user);
        local.present = true;
        local.updated = folder.newest;
        local.size = folder.bytes;
    }
    const std::string server = store->address() + " " + user;

    const auto state_path = places.store + "/synced.json";
    nlohmann::json state;
    if (!LoadSynced(state_path, server, &state)) return Failed("Cannot read " + state_path, user);
    SavePlan plan;
    if (!store->compare(*found, local, &plan, &error)) {
        store->finish(false, {}, {}, &error);
        return Failed(error, user);
    }
    // What changed since this console's last sync, by the save data itself: the console's (its
    // hash is not the one it last had in step) and the store's (its copy's hash is not that one).
    // A store may only compare times when it no longer knows what this console had (RomM: when
    // another device's version came in since, or the console was registered again).
    InStep synced = Synced(state, title);
    if (!synced.game.empty() && synced.game != found->id) synced = {};
    bool overwrite = false;
    if (local.present && !plan.remote_hash.empty() && plan.action != SaveAction::none) {
        const bool console_changed = local.hash != synced.console;
        const bool store_changed = plan.remote_hash != synced.store;
        if (local.hash == plan.remote_hash || (!console_changed && !store_changed)) {
            plan.action = SaveAction::none;
        } else if (console_changed && !store_changed) {
            plan.action = SaveAction::upload; // over the copy this console had: nothing of another's lost
            overwrite = true;
        } else if (!console_changed && store_changed) {
            plan.action = SaveAction::download;
        } else {
            plan.action = SaveAction::conflict;
        }
    } else if (plan.action == SaveAction::download && local.present && local.hash != synced.console) {
        plan.action = SaveAction::conflict; // the store's copy not known: changed here, it is not replaced
    } else if (plan.action == SaveAction::upload && plan.remote.empty()) {
        overwrite = true; // the store has none of the game's: nothing to lose (another emulator's stays)
    }
    // A conflict: the player chooses; nothing is overwritten without that.
    SaveAction action = plan.action;
    bool kept = false;
    const auto resolve = [&] {
        const SyncChoice choice = choose ? choose(plan, local) : SyncChoice::neither;
        kept = choice == SyncChoice::neither;
        action = kept ? SaveAction::none : choice == SyncChoice::console ? SaveAction::upload : SaveAction::download;
        overwrite = choice == SyncChoice::console;
    };
    if (action == SaveAction::conflict) resolve();
    // A plan to send what the console does not have is no plan.
    if (action == SaveAction::upload && !local.present) action = SaveAction::none;

    SyncResult result = Result(kept ? SyncOutcome::kept : SyncOutcome::same, {}, user);
    bool done = true;
    if (action == SaveAction::upload) {
        // Packed only to go up: a compare needs its hash only.
        bool newer = false;
        done = SaveArchive::Pack(folder, packed, &error) &&
               store->upload(*found, local, packed, overwrite, &newer, &error);
        result.outcome = SyncOutcome::uploaded;
        // The store found a newer copy only now: a conflict after all.
        if (!done && newer && !overwrite) {
            plan.action = SaveAction::conflict;
            resolve();
            done = true;
            result.outcome = kept ? SyncOutcome::kept : SyncOutcome::same;
            if (action == SaveAction::upload) {
                done = store->upload(*found, local, packed, true, &newer, &error);
                result.outcome = SyncOutcome::uploaded;
            }
        }
    }
    InStep now;
    if (result.outcome == SyncOutcome::same && local.present && !plan.remote_hash.empty() &&
        plan.action == SaveAction::none) {
        now = {local.hash, local.hash == plan.remote_hash ? local.hash : synced.store, {}, {}};
        // A lost response must not cause a second install or silently lose
        // the acknowledgement. Never confirm a different save with the same content.
        if (synced.game == found->id && synced.unconfirmed == plan.remote &&
            synced.console == local.hash && synced.store == plan.remote_hash)
            now.unconfirmed = plan.remote;
    }
    if (action == SaveAction::upload && done) now = {local.hash, local.hash, {}, {}};
    if (action == SaveAction::download) {
        done = store->download(*found, plan, fetched, &error) &&
               Replace(fetched, places, title, plan.remote_hash, stopped, &now, &error);
        if (done) now.unconfirmed = plan.remote;
        result.outcome = SyncOutcome::downloaded;
    }
    now.game = found->id;
    if (done && !now.console.empty() && !now.store.empty() && !KeepSynced(state_path, state, title, now)) {
        done = false;
        error = "Cannot write " + state_path;
    }
    done = store->finish(done, now.unconfirmed, now.unconfirmed.empty() ? std::string{} : now.store, &error);
    if (done && !now.unconfirmed.empty()) {
        now.unconfirmed.clear();
        done = KeepSynced(state_path, state, title, now);
        if (!done) error = "Cannot write " + state_path;
    }
    RemoveArchive(packed);
    RemoveArchive(fetched);
    if (!done) return Failed(error, user);
    return result;
}

} // namespace Eden::Remote
