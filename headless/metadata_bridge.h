#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    EDEN_METADATA_TITLE = 1,
    EDEN_METADATA_COVER = 2,
    // A container the emulator cannot open: a solid .nsz/.xcz (only block-compressed NCZ reads
    // where it is asked for), the way Eden's own game list leaves it out. Returned on its own, not
    // as a bit of a result.
    EDEN_METADATA_UNSUPPORTED = -1,
};

// Cached for this process; restart after replacing setup files. Empty means ready.
const char* eden_startup_error(void);
uint64_t eden_game_title_id(const char* rom_path);

// Whether the Library may take a game file: 1 when its container can be read (an NSZ or XCZ must
// hold block-compressed NCZ only), 0 when it cannot (solid NCZ, or a file that does not open).
// An NSP or XCI is 1: it carries no NCZ to check. The Library scan and its installed count both
// use this, so a file left out is counted nowhere.
int eden_container_supported(const char* rom_path, const char* keys_dir);

// The game's first usable name in `title` (the identity name used for source matching and save
// sync), and, when `display_title` is given, the name to show the player: its `name_language_tag`'s
// name (the launcher's actual menu language; empty is English), then the same language's variant,
// then the language the game will actually use (an Eden Settings::Language value, resolved from
// `chosen_language` against the file read now), then English, then the first usable name.
// `used_language`, when given, receives that resolved language. `display_title` stays empty when
// the control data has no usable name; `fallback_title`, when given, is the first fallback name.
// `fallback_titles`, when given, holds all fallback candidates in priority order separated by
// 0x1F, so the UI can try every complete candidate before a partial title.
int eden_extract_game_metadata(const char* rom_path, const char* keys_dir,
                               const char* cover_tga_path,
                               const char* name_language_tag, int chosen_language, int* used_language,
                               char* title, size_t title_capacity,
                               char* display_title, size_t display_capacity,
                               char* fallback_title, size_t fallback_capacity,
                               char* fallback_titles, size_t fallback_titles_capacity);

// A cover in a picture file's bytes (PNG or JPEG, as a download source sends it) as the TGA the
// launcher draws, at most 512 pixels a side. Nonzero when it was written.
int eden_write_cover_tga(const unsigned char* encoded, size_t size, const char* cover_tga_path);

// The languages the game declares in its own control data (NACP flags: bit n is NS
// ApplicationLanguage n), or 0 when they cannot be read.
uint32_t eden_game_supported_languages(const char* rom_path, const char* keys_dir);
// The language the game will use when the player chose `chosen` (an index of Eden's
// Settings::Language): that language or a variant of it when the game has one, else English,
// else the next one in the console's fallback order. The game's languages are read from
// its update's control data when the last eden_scan_addons found one, else from its own; `chosen`
// itself when the game's languages are unknown.
int eden_game_language(const char* rom_path, const char* keys_dir, uint64_t title_id, int chosen);
// The same resolution for starting a game: uses the current profile's disabled-add-on settings,
// not the snapshot kept by the last library scan.
int eden_game_language_current(const char* rom_path, const char* keys_dir, uint64_t title_id, int chosen);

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
// to a running game. Replaces the previous scan; eden_game_addons queries it.
void eden_scan_addons(const char* updates_dir, const char* roms_dir, const char* keys_dir);
// The effective disabled-add-on list for a Library scan, set by the launcher before
// eden_scan_addons. It is kept separate from Eden's launch-time Settings::values table so a
// background scan and a foreground mod switch never mutate the same map.
void eden_scan_addons_set_disabled(uint64_t title_id, const char* const* names, size_t count);
void eden_scan_addons_clear_disabled();
// The same scan for one file's update only, used when a game starts: it refreshes the version
// the Library may have scanned earlier and supplies one for a --rom launch. `game_dir` is the
// file's folder in roms/ (null for a file directly in roms/).
void eden_scan_update_for_game(const char* rom_path, const char* updates_dir, const char* game_dir,
                               const char* keys_dir);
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
// For a base game: the update the game loads (the highest enabled version in updates/ or in
// rom_path's game folder) and its DLC count. `update_version` is empty without an update;
// `rom_path` may be null to use the highest update found anywhere. Returns nonzero when either
// exists.
int eden_game_addons(uint64_t title_id, const char* rom_path, char* update_version, size_t capacity,
                     unsigned* dlc_count);

// Save transfer for one game (ryujinx_saves.h). Sources, in the game files folder next to roms/:
// save-import/<title ID>/ (a save folder copied by hand) or ryujinx/ (a Ryujinx data folder).
enum {
    EDEN_SAVE_NONE = 0,      // nothing to import for the game
    EDEN_SAVE_FOLDER = 1,    // save-import/<title ID>/
    EDEN_SAVE_RYUJINX = 2,   // ryujinx/
};
int eden_save_import_source(uint64_t title_id);
enum {
    EDEN_SAVE_DONE = 0,
    EDEN_SAVE_NOTHING = 1,   // no source (import), or the game has no save yet (export)
    EDEN_SAVE_NO_USER = 2,   // ProsperoEden has not created its user: start any game once
    EDEN_SAVE_FAILED = 3,    // the copy failed; the current save is unchanged
};
// Copies the game's saves from the source into ProsperoEden's, after moving the current ones to
// /data/prosperoeden/backup/save-import (path receives that folder, or stays empty when the game
// had no save).
int eden_save_import(uint64_t title_id, char* path, size_t capacity);
// Copies the game's saves to save-export/<title ID>-<date>-<time>/ (account/ and device/) in the
// game files folder; path receives that folder.
int eden_save_export(uint64_t title_id, char* path, size_t capacity);

#ifdef __cplusplus
}
#endif
