// ProsperoEden - Launcher data shared by the built-in menu and script API.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "../../../button_mapping.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pe::ui
{

// One pressed button (a first press, or a repeat of a held direction or shoulder button).
enum class Key : std::uint8_t
{
    cross,
    circle,
    square,
    triangle,
    options,
    l1,
    r1,
    up,
    down,
    left,
    right,
};

// A newer release of the app, listed on homebrew.page.
struct UpdateOffer
{
    std::string version;      // its name: "v1.000.060"
    std::uint64_t size = 0;   // its download in bytes; 0 when not known
    bool installable = false; // the app can install it itself (otherwise it is only announced)
    std::string notes;        // what the developer wrote on the release (plain text); may be empty
    bool notes_truncated = false; // the catalog cut the notes; the rest is on the app's page
};
// Where installing it is.
enum class UpdatePhase : std::uint8_t
{
    idle,
    starting,
    downloading,
    unpacking,
    ready,
    applying,
    cancelled,
    failed,
};
struct UpdateStatus
{
    UpdatePhase phase = UpdatePhase::idle;
    std::uint64_t done = 0;
    std::uint64_t total = 0; // 0 while not known
    std::string error;       // why it failed (English, technical)
    double rate = 0;         // smoothed bytes per second for the native progress display
};

// A game file in the games folder.
struct Game
{
    std::string name;
    std::string format; // "NSP", "XCI", "NSZ" or "XCZ"
    std::string size;   // "1.2 GB"
    std::string file;   // its name in the games folder
    std::string cover;  // image path; empty without cover art
    std::uint64_t title_id = 0;
    std::string addons;        // "Update 1.2.0, 2 DLC"; empty without either
    std::string addons_short;  // the same where there is little room: "v1.2.0, 2 DLC"
    std::string language;      // the language the game will use
    std::string language_note; // set when that is not the chosen one
    // Its mods, and how many of them are switched on. The launcher counts them (Services::mods)
    // when it takes the list and whenever they change. With the game's Mods switch off
    // (Services::mods_enabled) none is on.
    int mods = 0;
    int mods_on = 0;
    bool mods_enabled = true;
    // The download sources that have the game (their names, in the order they are set up in): it
    // can be downloaded from any of them, again once deleted. Empty for a game only on the console.
    std::vector<std::string> sources;
    // Which game it is on the sources (the same on all of them; Download::key); empty without.
    std::string key;
    // Not on the console yet: on its sources only. Its file is the name it gets in roms/.
    bool remote = false;
};

// A download source: a place on the network with Switch games (headless/remote/remote.h).
struct SourceInfo
{
    std::string name;
    std::string address;
    bool refreshing = false; // its game list is being read
    bool online = false;     // the last look at it worked
    std::string error;       // why the last look failed, or what is wrong with its entry (English)
    int games = 0;
};
struct Sources
{
    bool configured = false; // sources.json names at least one source
    std::string setup_file;  // where sources.json goes
    std::string error;       // what is wrong with sources.json itself (English)
    std::vector<SourceInfo> list;
    // Changes when a source's games, their covers or the downloaded files changed: the Library
    // reads its list again.
    std::uint64_t generation = 0;
    int ftp_port = 2121; // the console's FTP server, which writes the downloads; it has to run
};

// The sync of a game's save data with the profile's save store (save-sync.json): before the game
// starts, and once the menu is back after it ended.
enum class SaveSyncStage : std::uint8_t
{
    idle,
    working,
    conflict, // both changed since they were last the same: the player chooses (choose_save_data)
    done,
    failed,
};
enum class SaveSyncOutcome : std::uint8_t
{
    same,       // nothing to do
    uploaded,   // the console's save data went to the server
    downloaded, // the server's replaced the console's (the console's is in the backups)
    kept,       // a conflict left as it is
    no_game,    // the server does not have the game, so it cannot keep its save data
};
struct SaveSync
{
    SaveSyncStage stage = SaveSyncStage::idle;
    bool before = true;      // before the game starts; false: after it ended
    std::string game;        // its name
    std::string profile;     // the profile's name
    std::string server;      // where it syncs to: "alex on http://nas:3000"
    SaveSyncOutcome outcome = SaveSyncOutcome::same; // done: what happened
    std::string error;       // failed: why (English, technical)
    // Failed because the server is older than the save sync takes (shown until the player confirms
    // it): its version and the oldest one taken.
    bool too_old = false;
    std::string server_version;
    std::string needed_version;
    // A conflict: when each was last changed (seconds since 1970, 0: not known), and the device
    // that changed the server's.
    std::int64_t console_time = 0;
    std::int64_t server_time = 0;
    std::string server_device;
};
// What the player chose in a conflict.
enum class SaveChoice : std::uint8_t
{
    console, // the console's goes to the server
    server,  // the server's replaces the console's
    neither, // both stay as they are
};

// Settings > Save sync: each profile and where it keeps its save data (save-sync.json).
struct SaveSyncProfile
{
    std::string name;
    bool current = false; // the one playing
    bool linked = false;  // its entry names a server
    std::string server;   // where: "player @ http://nas:3000" (who, when known)
    std::string note;     // what is wrong with its entry (English); empty when nothing
};
struct SaveSyncSetup
{
    std::vector<SaveSyncProfile> profiles;
    std::string error; // save-sync.json cannot be read (English): nothing syncs
    bool automatic = true;
    std::string file;  // where save-sync.json is, for editing it over FTP
};
// A server a profile can be paired with: a download source whose kind of server can pair.
struct PairServer
{
    std::string name;
    std::string address;
};
// A pairing: the code shown, approved on the server signed in as the profile's user.
enum class PairingStage : std::uint8_t
{
    idle,
    asking,  // the server is asked for a code
    waiting, // the code shows: approve it on the server
    done,    // approved: the profile syncs with that user
    failed,  // see error; denied and expired say so
};
struct PairingStatus
{
    PairingStage stage = PairingStage::idle;
    std::string profile;  // its name
    std::string server;   // the server's name
    std::string code;     // to tell the request on the server's page
    std::string address;  // the page that approves it, the code in it (the QR code)
    int seconds_left = 0; // until the code expires
    std::string user;     // done: who it signed in as
    bool denied = false;  // failed: the player said no on the server
    bool expired = false; // failed: nobody approved it in time
    std::string error;    // failed otherwise (English)
};

// A game in the download queue.
enum class DownloadState : std::uint8_t
{
    queued,
    downloading,
    verifying, // one that goes on from where it was: what its files have is read first, for the check
               // of their contents (done goes up to where it goes on)
    failed,
};
struct Download
{
    std::string key;     // which game it is (Game::key)
    std::string file;    // its file in roms/ once downloaded (from this source)
    std::string name;
    std::string source;  // the name of the source it comes from
    std::string cover;
    DownloadState state = DownloadState::queued;
    std::uint64_t done = 0;
    std::uint64_t total = 0; // 0 when not known
    std::uint64_t rate = 0;  // bytes a second while it downloads; 0 when not known yet
    std::string error;       // why it failed (English, technical)
};

struct Recent
{
    std::string file;
    std::string title;
    std::string cover;
};

// The home screen's content.
struct Home
{
    bool setup_ready = false;
    std::string status;    // a setup or launch problem; empty when there is none
    bool launch_failed = false; // the status is about the game that just failed to start
    std::string last_file; // the last game played; empty before the first one
    bool last_exists = false;
    std::string last_title;
    std::string last_caption;
    bool last_caption_warning = false; // the caption says what is wrong with the game
    std::string last_cover;
    // What the last game comes with, when it can be started: its title ID, its update and DLC
    // (as Game::addons) and the language it will use. Its mods are counted by the launcher.
    std::uint64_t last_title_id = 0;
    std::string last_addons;
    std::string last_language;
    int last_mods = 0;
    int last_mods_on = 0;
    std::vector<Recent> recents; // at most eight
    std::string system_status;
};

// Button mapping: which DualSense button presses each of the game's buttons, on every controller.
// The game's buttons: A B X Y L R ZL ZR + - and the two stick presses; the DualSense buttons:
// Cross Circle Square Triangle L1 R1 L2 R2 L3 R3 Options Create Touchpad. A mapping never names
// a DualSense button twice (headless/button_mapping.h).
constexpr int kGameButtons = Eden::kGameButtons;
constexpr int kPadButtons = Eden::kPadButtons;
using Eden::ButtonMapping;
using Eden::kDefaultMapping;

inline ButtonMapping assign_button(ButtonMapping mapping, int game, int pad)
{
    return Eden::Assign(mapping, game, pad);
}

// The launcher's own menu buttons (Settings > Controls > Menu keybinds): which face button presses
// each core menu action. Only the four face buttons take part, each once; the D-pad, the shoulders
// and Options stay fixed (headless/button_mapping.h). The action order is select, back, secondary,
// game settings, matching Key's first four (cross, circle, square, triangle).
constexpr int kMenuActions = Eden::kMenuActions;
using Eden::MenuBinding;
using Eden::kDefaultMenuBinding;
// The menu action a pressed face button means under this binding; the buttons that are not part of
// it pass through unchanged.
inline Key menu_key_for(Key pressed, const MenuBinding &binding)
{
    const int physical = static_cast<int>(pressed);
    if (physical < 0 || physical >= kMenuActions)
        return pressed;
    for (int action = 0; action < kMenuActions; ++action)
        if (binding[static_cast<std::size_t>(action)] == physical)
            return static_cast<Key>(action);
    return pressed;
}
// An action takes the face button; the action that had it gets this one's old one.
inline MenuBinding assign_menu(MenuBinding binding, int action, int pad)
{
    if (action < 0 || action >= kMenuActions || pad < 0 || pad >= kMenuActions) return binding;
    for (int other = 0; other < kMenuActions; ++other)
        if (other != action && binding[static_cast<std::size_t>(other)] == pad)
            binding[static_cast<std::size_t>(other)] = binding[static_cast<std::size_t>(action)];
    binding[static_cast<std::size_t>(action)] = pad;
    return binding;
}

// One of the people who play on this console.
struct Profile
{
    std::string name;
    bool playing = false; // games start as this one
};

// The overlay's chip corners, in the order Preferences::hud_corner counts them (settings_store.h
// persists the same four by key). Shared by Settings > Video and a game's own Video settings.
inline constexpr const char *kHudCornerNames[] = {"Top left", "Top right", "Bottom left", "Bottom right"};
// The overlay's chip sizes, in the order Preferences::hud_size counts them (settings_store.h
// persists the same three by key): regular is 1x, medium one and a half, large twice over.
inline constexpr const char *kHudSizeNames[] = {"Regular", "Medium", "Large"};

// Settings > Performance > Speed limit, as percentages of the console a game was made for; 0 is no
// limit. The same steps as settings_store.h's kSpeedLimitKeys (eden_services.cpp checks).
inline constexpr int kSpeedLimitPercents[] = {100, 150, 200, 300, 0};
// Settings > Performance > Slow and Turbo speed: what those modes run at, as percentages. The same
// steps as settings_store.h's kSlowSpeedKeys and kTurboSpeedKeys (eden_services.cpp checks).
inline constexpr int kSlowSpeedPercents[] = {25, 33, 50, 75, 90};
inline constexpr int kTurboSpeedPercents[] = {125, 150, 200, 300, 400};
inline constexpr int kSlowSpeedDefault = 2;   // 50%
inline constexpr int kTurboSpeedDefault = 2;  // 200%

struct Preferences
{
    bool hud = true;
    int volume = 100; // game volume, 0-100
    bool mute = false;
    bool detailed_logging = false;
    bool immediate_logs = false; // every log line written as it comes; from the next start
    int renderer = 1; // 0 OpenGL, 1 Vulkan
    int resolution = 2;
    int filter = 0;
    int astc = 0; // ASTC textures: 0 kept compressed, 1 full quality (four times the memory)
    int refresh = 0; // the output while a game runs: 0 60 Hz, 1 120 Hz
    int output = 0;  // the size of the picture, menu and games: 0 1080p, 1 1440p, 2 2160p
    // Lossless Scaling frame generation (Vulkan only): between a game's own frames, show
    // frames generated from them, up to the output's rate.
    bool frame_gen = false;
    int frame_gen_method = 0;      // 0 Lossless Scaling, 1 MihawkGen, 2 LSFG 4 (PE)
    int frame_gen_target = 0;      // index into kFrameGenTargetKeys: 0 auto, then 60/90/120/144/240
    int frame_gen_multiplier = 0;  // index into kFrameGenMultiplierKeys: 2x, 3x, 4x
    int post_processing = 0;       // index into Services::post_processing_labels: 0 off, then a preset
    bool vibration = true;
    int vibration_strength = 100; // percent of what a game asks for: 25, 50, 75 or 100
    int language = 0;
    // Settings > Appearance > Menu language: the language of this menu, an index into
    // kMenuLanguages (menu_languages.hpp); 0 follows the console.
    int menu_language = 0;
    int menu_volume = 70; // launcher sounds, 0-100
    std::string theme = "canopy"; // the launcher's look (theme.hpp); one this build lacks reads as the first
    std::string accent;           // Settings > Colour: one of the theme's accent presets ("": its own colours)
    // Accessibility: how the launcher itself is shown (theme.hpp, Look).
    bool large_text = false;
    bool high_contrast = false;
    bool reduce_motion = false;
    // Performance: speed against accuracy, for every game.
    bool block_list = false;    // compile the code of earlier sessions ahead
    bool async_shaders = false; // draw before a new shader is ready
    bool fast_gpu = false;      // the emulator's lowest GPU accuracy
    bool unsafe_cpu = false;    // inexact floating-point shortcuts
    bool unsafe_dma = false;    // unsafe DMA accuracy
    bool reactive_flushing = true;  // off is faster; some effects break
    bool skip_invalidation = false; // fewer invalidations of what the GPU caches hold
    bool compact_memory = false;    // the game's memory given back 16 KiB at a time where it is empty
    bool static_compile = false;
    // How much memory a game's console is told it has (settings_store.h's kMemoryLayoutKeys): an
    // index into them, and the memory a mod that keeps a heap of its own asks the kernel for.
    int memory_layout = 0;
    // How fast a game may run: an index into kSpeedLimitPercents (0 is 100%, the console's own pace).
    int speed_limit = 0;
    // What the Slow and Turbo modes run at: indexes into kSlowSpeedPercents and kTurboSpeedPercents.
    int slow_speed = kSlowSpeedDefault;
    int turbo_speed = kTurboSpeedDefault;
    ButtonMapping mapping = kDefaultMapping; // Settings > Controls > Button mapping
    // Settings > Video: the overlay's chip (the same values Eden::Preferences keeps).
    int hud_size = 0;   // 0 regular, 1 medium, 2 large
    int hud_corner = 0; // 0 top left, 1 top right, 2 bottom left, 3 bottom right
    bool hud_colors = true;  // the line in its inks rather than one
    // What the overlay's line may say, bit by bit (hud.h's kHudField*): the pieces the user has
    // chosen to show. All of them by default, the game's own resolution (bit 9) with the rest.
    int hud_fields = 0x2ff;
    // Which face button presses each core menu action (Settings > Controls > Menu keybinds).
    MenuBinding menu_bind = kDefaultMenuBinding;
    // Settings > Appearance > Wallpaper: the image file's name in the wallpapers folder ("" when
    // the theme's own art shows).
    std::string wallpaper;
    // Settings > Diagnostics: the dialog (or notification) at the start when homebrew.page lists a
    // newer release. Off, the check still runs and About names the newer version.
    bool update_notices = true;
};

// What one game does differently from Settings (Library > Game settings). Each value is -1 while
// the game follows Settings; switches are 0 off, 1 on.
struct GameSettings
{
    int renderer = -1;   // 0 OpenGL, 1 Vulkan
    int resolution = -1; // index into Services::resolution_labels
    int filter = -1;     // index into Services::filter_labels
    int astc = -1;       // index into Services::astc_labels
    int refresh = -1;    // 0 60 Hz, 1 120 Hz
    int hud = -1;        // FPS overlay
    int hud_size = -1;   // the overlay's chip: 0 regular, 1 large
    int hud_corner = -1; // 0 top left, 1 top right, 2 bottom left, 3 bottom right
    int frame_gen = -1;  // Lossless Scaling frame generation (Vulkan only)
    int frame_gen_method = -1;      // 0 Lossless Scaling, 1 MihawkGen, 2 LSFG 4 (PE)
    int frame_gen_target = -1;      // index into kFrameGenTargetKeys
    int frame_gen_multiplier = -1;  // index into kFrameGenMultiplierKeys
    int post_processing = -1;       // index into Services::post_processing_labels (0 off)
    int volume = -1;     // game volume, 0-100
    int mute = -1;
    int vibration = -1;
    int language = -1;   // index into Services::language_labels
    int controller = -1; // 0 Pro Controller, 1 handheld, 2 two Joy-Cons, 3 left Joy-Con, 4 right Joy-Con
    bool own_mapping = false; // the game has a button mapping of its own
    ButtonMapping mapping = kDefaultMapping;
    // The Performance switches, in the order of Preferences: block list, async shaders, fast GPU,
    // unsafe CPU, unsafe DMA, reactive flushing, skip invalidation, compact memory, static recompilation.
    std::array<int, 9> performance{-1, -1, -1, -1, -1, -1, -1, -1, -1};
    int64_t rng_seed = -1;
    int speed_limit = -1; // index into kSpeedLimitPercents
    int slow_speed = -1;  // index into kSlowSpeedPercents
    int turbo_speed = -1; // index into kTurboSpeedPercents
    // The clock the game sees, moved from the console's own: off, or an offset in minutes.
    bool rtc_enabled = false;
    int rtc_offset_minutes = 0;
};

// One cheat of a mod that lists several: each is chosen on its own.
struct Cheat
{
    std::string name;     // as its file names it
    bool enabled = false; // chosen: runs when its mod is on
};

// A mod of one game, from its mods folder.
struct Mod
{
    std::string name;    // its folder's name
    std::string kind;    // what it is made of: "Patch", "Files", "Cheats"
    bool enabled = true; // used when the game starts
    std::vector<Cheat> cheats; // its cheats when it lists several; empty for a single one
    // Cheats and nothing else: the Cheats list has it (Services::cheats), not the Mods list.
    bool cheats_only = false;
};

// One cheat of a game as the Cheats list has it, whichever file it came from: a mod's cheats
// folder, a loose cheat file, or the game's cheats folder.
struct GameCheat
{
    std::string mod;      // the mod it comes from, as Services::set_cheat_enabled names it
    std::string name;     // shown
    bool enabled = false; // runs when the game starts (with the game's Cheats switch on)
};

// Where a save to import was found, in the game files folder.
enum class SaveSource : std::uint8_t
{
    none,
    folder,  // save-import/<title ID>/, copied by hand
    ryujinx, // ryujinx/, a Ryujinx data folder
};

// What a folder holds, for Settings > Game files. Counts are -1 without the subfolder.
struct FolderInfo
{
    bool keys = false;
    int firmware = -1;
    int games = -1;
};

} // namespace pe::ui
