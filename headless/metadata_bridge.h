// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#include <string>
#include <vector>

namespace Eden {
// Launch needs only the program ID and language flags. A scan also takes
// the names and add-ons from the same open container. No VFS objects escape.
struct GameInfo {
    uint64_t title_id = 0;
    uint32_t languages = 0;
    // Settings::Language index, with a variant of the chosen language preferred
    // over English, then the remaining console fallbacks.
    int Language(int chosen) const;
};
struct GameMetadata {
    GameInfo info;
    bool unsupported = false; // solid NCZ, unreadable at random offsets
    std::string update;
    unsigned dlc = 0;
    std::vector<std::string> names;
    std::vector<std::string> update_names;
    std::string Title(int language) const;
};
GameInfo ReadLaunchInfo(const std::string& path);
GameMetadata ReadGameMetadata(const std::string& path, std::vector<uint8_t>* icon);
} // namespace Eden

extern "C" {
#endif

// Cached for this process; restart after replacing setup files. Empty means ready.
const char* eden_startup_error(void);
uint64_t eden_game_title_id(const char* rom_path);

// Whether the Library may take a game file: 1 when its container can be read (an NSZ or XCZ must
// hold block-compressed NCZ only), 0 when it cannot (solid NCZ, or a file that does not open).
// An NSP or XCI is 1: it carries no NCZ to check. The Library scan and its installed count both
// use this, so a file left out is counted nowhere.
int eden_container_supported(const char* rom_path, const char* keys_dir);

// What an NSP, XCI, NSZ or XCZ holds: a game (it has an application), else an update, else DLC; 0
// when it cannot be read (no keys yet, a damaged file, solid-compressed content).
enum {
    EDEN_CONTENT_UNKNOWN = 0,
    EDEN_CONTENT_GAME = 1,
    EDEN_CONTENT_UPDATE = 2,
    EDEN_CONTENT_DLC = 3,
};
int eden_rom_content(const char* rom_path, const char* keys_dir);

// Update and DLC files (NSP, XCI, NSZ or XCZ, any depth) in updates_dir and in the game folders of roms_dir
// (its folders, one per game; roms_dir may be null), read with the provider that also applies them
// to a running game. Replaces the previous scan used by ReadGameMetadata and ReadLaunchInfo.
void eden_scan_addons(const char* updates_dir, const char* roms_dir, const char* keys_dir);
// The update and DLC files of a game in updates_dir and in game_dir, the game's own folder in
// roms/ (null for a game directly in roms/), NSP, XCI, NSZ or XCZ at any depth, by the title IDs they hold:
// each one's full path is handed to found. Returns how many there were.
typedef void (*eden_found_file)(void* user, const char* path);
int eden_game_addon_files(uint64_t title_id, const char* updates_dir, const char* game_dir, const char* keys_dir,
                          eden_found_file found, void* user);
// Whether deleting a game's own file cannot take another game with it: every title the container
// holds has the game's base title ID, so a game packed together with another one is kept. Unlike
// eden_game_title_id, which names one Program Title ID for the Library, this checks all of them.
// Nonzero when the whole file may be deleted; 0 when it holds another game's content (or could not
// be read) and has to be kept.
int eden_game_file_deletable(const char* rom_path, uint64_t title_id, const char* keys_dir);

#ifdef __cplusplus
}
#endif
