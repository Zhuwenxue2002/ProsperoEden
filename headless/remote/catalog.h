// SPDX-License-Identifier: GPL-3.0-or-later
// Game identity and file layout shared by the library, downloads and save sync.
#pragma once

#include "remote/source.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Eden::Remote {
// One file of a game.
struct Part {
    std::string id;         // the source's name for it
    std::string name;       // its file name, also on the console
    std::uint64_t size = 0; // 0 when not known
    bool update = false;    // an update or DLC, not the game's file
    bool operator==(const Part&) const = default;
};

// A game on a source.
struct Game {
    std::string source;     // the key of its source (SourceStatus::key)
    std::string id;         // the source's name for it
    std::string name;
    std::string file;       // its path in roms/ once downloaded: "<GameFolder>/<game file name>"
    std::uint64_t size = 0; // all of its files
    std::string cover;      // its cover's TGA on the console; empty without one
    std::string cover_source; // the source's name for the cover
    std::vector<Part> parts;  // the game's file first
    // What tells it apart (source.h, SourceGame): its title ID (16 capital hex digits; empty when
    // unknown), its ids at metadata providers, and whether its name comes from such metadata.
    std::string title_id;
    std::map<std::string, std::string> ids;
    bool identified = false;
    std::string normal_name; // NormalName(name), kept for comparing
    bool operator==(const Game&) const = default;
};

// The same game on several sources: one title, which can be downloaded from any of them.
struct Title {
    std::string key;         // which title it is, for the menu (TitleKey)
    std::vector<Game> games; // the game on each source that has it, in the order of sources.json
};

// ---- which game is which ----
// Two sources' games are the same game when, asked in this order, the first thing both know is
// the same: their title ID; their id at a metadata provider both have one of; their names, when
// both come from metadata (NormalName); else their file names.
bool SameGame(const Game& a, const Game& b);
// A source's game is a game on the console: by the file it is downloaded as first (its path in roms/;
// the file name alone when either has no folder, as a game downloaded before game folders has not),
// then by their title IDs when the source knows its own, else by their names when it comes from
// metadata. normal_name: the console game's name as NormalName makes it (once, for all the
// sources' games it is compared with). file: the console game's path in roms/.
bool SameAsLocal(const Game& game, std::uint64_t title_id, const std::string& normal_name, const std::string& file);
// A source's game as the console takes it (its game file, its updates and DLC); false when it has
// no game file the console can use. source: the key of its source ("" for none).
bool AsGame(const std::string& source, const SourceGame& from, Game* game);
// The folder in roms/ a game is downloaded to, from its game file's name: the name without its
// extension and the tags dumps carry ("Name [0100...][v0]", "Name (USA)"), as the Library names a
// game by its file; else the name without its extension, else the source's id for the game, each
// made fit for a folder's name.
std::string GameFolder(const std::string& file, const std::string& id);
// A name as names are compared: lower case, without accents, marks and anything but letters and
// digits ("Café: Let's Go!" is "cafeletsgo").
std::string NormalName(const std::string& name);
// A title's key, from its first game: its title ID, else its first provider id, else its name or
// file name ("title:0100...", "screenscraper:123456", "name:...", "file:...").
std::string TitleKey(const Game& game);

namespace Catalog {
bool GameFileName(const std::string& name);
std::string BaseName(const std::string& path);
std::string PathComponent(const std::string& name);
std::string NormalTitleId(const std::string& text);

// Per-source offline cache. Only a list belonging to the same configuration
// is usable. Cover paths are local to the launcher and are never serialized.
bool SaveCache(const std::string& path, const std::string& signature, const std::vector<Game>& games);
std::vector<Game> LoadCache(const std::string& path, const std::string& signature, const std::string& source);

// An immutable view of one catalog refresh. Keys select candidates only.
// SameGame and SameAsLocal still decide, in the original source order.
class Index {
public:
    using Names = std::map<std::string, std::string>;
    explicit Index(std::vector<Game> games, Names names = {});

    const std::vector<Title>& Titles() const { return titles_; }
    std::string SourceName(const std::string& source) const;
    const Title* ByKey(const std::string& key) const;
    std::pair<const Title*, const Game*> BySource(const std::string& source, const std::string& id) const;
    // Return Titles().size() when no title matches.
    std::size_t Match(std::uint64_t title_id, const std::string& name, const std::string& file) const;

private:
    Names names_;
    std::vector<Title> titles_;
    std::unordered_map<std::string, std::size_t> by_key_;
    std::map<std::pair<std::string, std::string>, std::pair<std::size_t, std::size_t>> by_source_;
    std::unordered_map<std::string, std::vector<std::size_t>> candidates_;
};
} // namespace Catalog
} // namespace Eden::Remote
