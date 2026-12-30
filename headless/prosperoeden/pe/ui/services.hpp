// ProsperoEden - What the launcher screens ask of the application.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "pe/gfx/image.hpp"
#include "pe/ui/service_models.hpp"
#include "../../../multiplayer.h"
#include "../../../multiplayer_directory.h"

#include <atomic>
#include <optional>

namespace pe::ui
{

struct LaunchService
{
    virtual ~LaunchService() = default;

    // The value the launcher hands back to start a game.
    virtual std::string game_path(const std::string &file) = 0;
    // Whether a game's file is still in the game files folder (one look at the file, no reading).
    virtual bool game_exists(const std::string &) { return true; }
    virtual bool can_launch_game() { return true; }
    // A game starts: once the menu is back, its save data is synced after it (start_save_sync,
    // not before), and on later starts until that worked.
    virtual void will_play(const std::string &) {}
};

struct LibraryService
{
    virtual ~LibraryService() = default;

    virtual Home home() = 0;
    virtual std::vector<Game> games() = 0; // reads every game file: slow

    // ---- mods and cheats: patches, replacement files and cheats the player added for a game ----
    virtual std::vector<Mod> mods(std::uint64_t) { return {}; }
    virtual bool set_mod_enabled(std::uint64_t, const std::string &, bool) { return false; }
    // One cheat of a mod (GameCheat::mod and GameCheat::name). Choosing one of a group (two frame
    // rates) takes the other out: the list is read again afterwards. A mod of one cheat alone is
    // switched as a whole.
    virtual bool set_cheat_enabled(std::uint64_t, const std::string &, const std::string &, bool) { return false; }
    // Every cheat of a game, for its Cheats list. By default: those of mods() that list several.
    virtual std::vector<GameCheat> cheats(std::uint64_t title_id)
    {
        std::vector<GameCheat> result;
        for (const Mod &mod : mods(title_id))
            for (const Cheat &cheat : mod.cheats)
                result.push_back({mod.name, cheat.name, cheat.enabled});
        return result;
    }
    // One switch for all of a game's cheats, apart from the Mods switch, on unless turned off.
    // The cheats keep their own switches behind it.
    virtual bool cheats_enabled(std::uint64_t) { return true; }
    virtual bool set_cheats_enabled(std::uint64_t, bool) { return false; }
    // Where a game's cheat files go, as the player would write it.
    virtual std::string cheats_folder(std::uint64_t) { return {}; }
    // One switch for all of a game's mods (the Library's Mods switch), on unless turned off. The
    // mods keep their own switches behind it.
    virtual bool mods_enabled(std::uint64_t) { return true; }
    virtual bool set_mods_enabled(std::uint64_t, bool) { return false; }
    // Where a game's mods go, as the player would write it: "roms/<game>/mods/".
    virtual std::string mods_folder(std::uint64_t) { return {}; }
    // Makes that folder; false when it cannot be made.
    virtual bool make_mods_folder(std::uint64_t) { return false; }
};

struct SettingsService
{
    virtual ~SettingsService() = default;

    virtual bool docked(std::uint64_t title_id) = 0;
    virtual bool set_docked(std::uint64_t title_id, bool docked) = 0;
    virtual GameSettings game_settings(std::uint64_t title_id) = 0;
    virtual bool set_game_settings(std::uint64_t title_id, const GameSettings &settings) = 0;
    virtual Preferences preferences() = 0;
    virtual bool set_preferences(const Preferences &preferences) = 0;
    virtual const std::vector<std::string> &resolution_labels() = 0; // "1x (native)"
    virtual const std::vector<std::string> &resolution_keys() = 0;   // "1x"
    virtual const std::vector<std::string> &filter_labels() = 0;
    virtual const std::vector<std::string> &astc_labels() = 0; // "Compressed", "Full quality"
    // Post-processing: "Off", then the presets the console has (Eden's bundled ones and the .fxp
    // files in post_presets), by name. Read again each time the settings are read.
    virtual const std::vector<std::string> &post_processing_labels()
    {
        static const std::vector<std::string> off{"Off"};
        return off;
    }
    // How many of those the general settings offer: "Off" and the shared presets. A game's own
    // presets (its game folder's reshade/) come after them, in its settings only.
    virtual int post_processing_shared() { return static_cast<int>(post_processing_labels().size()); }
    // Frame generation: 0 this build has none (its settings are not shown), 1 the user's
    // Lossless.dll is missing (they are shown greyed out), 2 ready.
    virtual int frame_gen_state() { return 0; }
    // Same states as frame_gen_state, plus 3 for an incompatible DLL.
    virtual int lsfg4_state() { return 0; }
    // MihawkGen neural frame generation: 0 not compiled, 1 weights missing, 2 ready.
    virtual int mihawkgen_state() { return 0; }
    virtual const std::vector<std::string> &language_labels() = 0;
    virtual std::string language_region(int language) = 0;

    // ---- wallpaper: an image behind the launcher's screens (Settings > Appearance) ----
    // The image file names in the wallpapers folder, sorted; and the folder itself (empty when
    // this build has no folder to put wallpapers in).
    virtual std::vector<std::string> wallpapers() { return {}; }
    virtual std::string wallpapers_folder() { return {}; }
    // Asks for a game's RNG seed on the system keyboard (digits only), starting from the seed it
    // has (-1: none). The seed typed; -1 when what was typed is not a seed (0 to 4294967295);
    // nothing when the keyboard was cancelled. Throws when the keyboard cannot be opened.
    virtual std::optional<std::int64_t> ask_seed(std::int64_t /*current*/, const std::atomic<bool>& /*stop*/)
    { return std::nullopt; }
};

struct FileService
{
    virtual ~FileService() = default;

    // The subfolder names of a folder; false when it cannot be opened.
    virtual bool folders(const std::string &directory, std::vector<std::string> *names) = 0;
    virtual FolderInfo folder_info(const std::string &directory) = 0;
    virtual std::string files_folder() = 0;       // in use by this process
    virtual std::string saved_files_folder() = 0; // used from the next start; empty when none
    virtual std::string default_files_folder() = 0;
    virtual bool set_files_folder(const std::string &directory) = 0;
    virtual int filesystem_access() = 0; // 0: the whole filesystem
};

struct ProfileService
{
    virtual ~ProfileService() = default;

    // Each profile keeps its own save data and its own recently played games. Empty: this build
    // has none to choose from.
    virtual std::vector<Profile> profiles() { return {}; }
    // The profile games start with from now on.
    virtual std::string profile_key(int index)
    {
        const auto list = profiles();
        if (index < 0 || index >= static_cast<int>(list.size()))
            return {};
        return std::to_string(index) + ":" + list[static_cast<std::size_t>(index)].name;
    }
    virtual bool choose_profile(int) { return false; }
    // A new profile, named by itself; its place in the list, or -1 (eight is the most).
    virtual int add_profile() { return -1; }
    // The next (step 1) or the one before (step -1) of the names a profile can take: the PS5
    // users signed in, then "Player 1" to "Player 8".
    virtual bool rename_profile(int, int) { return false; }
    // Takes a profile off the list; its save data stays on the console. Not the one playing.
    virtual bool remove_profile(int) { return false; }
};

struct SaveService
{
    virtual ~SaveService() = default;

    // ---- save transfer: a game's save in from, or out to, a folder (not in every build) ----
    virtual bool save_transfer_available() { return false; }
    // What there is to import for the game.
    virtual SaveSource save_import_source(std::uint64_t) { return SaveSource::none; }
    // Each returns whether it was done, with what to tell the player in message.
    virtual bool save_import(std::uint64_t, std::string *) { return false; }
    virtual bool save_export(std::uint64_t, std::string *) { return false; }

    // ---- save sync: a game's save data in step with the profile's save store ----
    // Whether the profile playing syncs the game's save data before it starts and after it ended.
    virtual bool save_sync_wanted(const std::string &) { return false; }
    // Syncs a game's save data (its file in roms/), on a thread of its own; save_sync() tells how
    // it goes. before: the game is about to start (else: it ended, the menu is back).
    virtual void start_save_sync(const std::string &, bool) {}
    virtual SaveSync save_sync() { return {}; }
    // The player's choice in a conflict.
    virtual void choose_save_data(SaveChoice) {}
    // What the last sync came to was shown: save_sync() is idle again.
    virtual void end_save_sync() {}
    // The player does not wait for the sync before a game: it stops, changing nothing more.
    virtual void stop_save_sync() {}

    // ---- Settings > Save sync: profiles linked with a server ----
    virtual SaveSyncSetup save_sync_setup() { return {}; }
    // The servers a profile can be paired with, in the order of sources.json.
    virtual std::vector<PairServer> pair_servers() { return {}; }
    // Pairs a profile (an index into save_sync_setup().profiles) with a server (into
    // pair_servers()), on a thread of its own; pairing() tells how it goes. False when it cannot
    // start (one runs already).
    virtual bool start_pairing(int, int) { return false; }
    virtual PairingStatus pairing() { return {}; }
    // Stops a pairing that waits, or forgets the end of one: pairing() is idle again.
    virtual void cancel_pairing() {}
    // Takes a profile's server out of save-sync.json: its save data stays on the console and on
    // the server.
    virtual bool unlink_profile(int) { return false; }
};

struct RemoteService
{
    virtual ~RemoteService() = default;

    virtual Sources sources() { return {}; }
    // Reads every source's game list again.
    virtual void refresh_sources() {}
    // Puts a game in the download queue, from one of its sources (an index into Game::sources):
    // first (to play it as soon as it is there) or last; a failed one is tried again. False when
    // the source no longer has it.
    virtual bool download(const Game &, int, bool) { return false; }
    // Takes a game (Game::key) out of the queue and deletes what it had downloaded.
    virtual bool cancel_download(const std::string &) { return false; }
    // The queue, in order.
    virtual std::vector<Download> downloads() { return {}; }
    // Deletes a game that a source has from the console (Game::sources): its file and all of its
    // updates and DLC in updates/. Its save data and settings stay. Says what was done in message.
    virtual bool delete_game(const Game &, std::string *) { return false; }
};

struct MultiplayerService
{
    virtual ~MultiplayerService() = default;

    virtual Eden::Multiplayer::Snapshot room_status() { return {}; }
    virtual Eden::Multiplayer::Phase room_phase() { return room_status().phase; }
    virtual Eden::Multiplayer::RoomDirectory public_rooms(const std::atomic<bool>&)
    { return {{}, "Public rooms are unavailable."}; }
    virtual Eden::Multiplayer::Connection room_connection() { return {}; }
    virtual bool connect_room(const Eden::Multiplayer::Connection&) { return false; }
    // Joins a room from the public directory. The saved private room stays as it is; only the
    // nickname is shared between the two.
    virtual bool connect_public_room(const Eden::Multiplayer::Connection&) { return false; }
    // Keeps what was typed across restarts: the whole private room form, or only the nickname.
    virtual void remember_room(const Eden::Multiplayer::Connection&, bool /*private_room*/) {}
    virtual void leave_room() {}
    virtual std::optional<std::string> room_text(int, const std::string&, const std::atomic<bool>&)
    { return std::nullopt; }
};

struct UpdateService
{
    virtual ~UpdateService() = default;

    // A newer release than this one is listed (asked once per launch): handed over once, when the
    // answer has come.
    virtual bool take_update(UpdateOffer *) { return false; }
    // Installing it (the offer must be installable): begin downloading and unpacking it beside the
    // app (false: it could not begin), where that is, stop it (nothing is changed before
    // apply_update), and once it is ready the go-ahead (true: the app must close now; its files
    // are replaced once it has). finish_update after a cancel or a failure.
    virtual bool start_update() { return false; }
    virtual UpdateStatus update_status() { return {}; }
    virtual void cancel_update() {}
    virtual bool apply_update() { return false; }
    virtual void finish_update() {}
};

struct SystemService
{
    virtual ~SystemService() = default;

    virtual std::string clock() = 0;   // "14:05"
    // The players (bit 0 is player 1) whose controller is connected right now.
    virtual unsigned controllers() { return 1u; }
    // A short vibration of the controller at `percent` of full strength: what the strength
    // being set in Settings > Controls feels like.
    virtual void vibration_pulse(int percent) { (void)percent; }
    virtual std::string version() = 0; // "v1.000.040"
    virtual std::string setup_details() = 0;
    virtual std::string crash_reports_folder() { return {}; }
};

struct ImageService
{
    virtual ~ImageService() = default;

    virtual bool load_image(const std::string &path, gfx::Image *image) = 0;
};

// The console supplies all of these together. Consumers of a single capability
// take the corresponding interface directly.
struct Services : LaunchService, LibraryService, SettingsService, FileService, ProfileService,
                  SaveService, RemoteService, MultiplayerService, UpdateService, SystemService, ImageService
{
    ~Services() override = default;
};

} // namespace pe::ui
