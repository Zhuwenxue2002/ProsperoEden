// SPDX-License-Identifier: GPL-3.0-or-later
#include "eden_services.h"

#include "assets_dir.h"
#include "crash_report.h"
#include "diagnostics.h"
#include "file_names.h"
#include "game_name.h"
#include "native_directory_records.h"
#include "pe/core/strings.hpp"
#include "pe/gfx/image.hpp"
#include "remote/remote.h"
#include "settings_store.h"
#include "storage_io.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <dirent.h>
#include <exception>
#include <filesystem>
#include <initializer_list>
#include <iterator>
#include <map>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace {

using pe::fill;
using pe::tr;

bool IsFile(const std::string& path) {
    struct stat info {};
    return stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode);
}

// "Update 1.2.0, 2 DLC"; brief leaves the word out ("v1.2.0, 2 DLC") for places with little room.
std::string AddOnSummary(const Eden::GameMetadata& addons, bool brief = false) {
    std::string text;
    if (!addons.update.empty()) {
        text = brief ? (addons.update[0] == 'v' ? addons.update : "v" + addons.update)
                     : fill(tr("Update {0}"), {addons.update});
    }
    if (addons.dlc) text += (text.empty() ? "" : ", ") + fill(tr("{0} DLC"), {std::to_string(addons.dlc)});
    return text;
}

// The language a game will use for the chosen one (Settings > Language), and a note when the game
// does not offer the choice and falls back to another language.
struct GameLanguage {
    std::string label;
    std::string note;
};

// The words for a choice and the language a game will use (Eden's Settings::Language code).
GameLanguage LanguageWords(int choice, int used) {
    GameLanguage result{tr(Eden::kLanguageLabels[choice]), {}};
    if (used == Eden::kLanguageSettings[choice]) return result;
    result.label = tr("Another language");
    for (std::size_t i = 0; i < std::size(Eden::kLanguageSettings); ++i)
        if (Eden::kLanguageSettings[i] == used) result.label = tr(Eden::kLanguageLabels[i]);
    result.note = fill(tr("{0} not available"), {tr(Eden::kLanguageLabels[choice])});
    return result;
}

// Why a game did not start, as headless/main.cpp reports it. The reasons that are whole sentences
// are shown in the player's language; the others carry codes and file names and stay as they are.
// (tools/launcher/strings.py checks that main.cpp still says these.)
constexpr const char* kLaunchErrors[] = {
    TR("Selected ROM is no longer available"),
    TR("PS5 controller initialization failed"),
    TR("Graphics backend initialization failed. Try another backend in Settings; see stderr.log and eden_log.txt for "
       "driver details."),
    TR("The game ran out of graphics memory. Lower the resolution in Settings, Video (or in the game's own settings) "
       "and start it again."),
};
std::string LaunchError(const std::string& reason) {
    std::string text = reason;
    for (const char* known : kLaunchErrors)
        if (reason == known) text = tr(known);
    // "Details:" follows it: a reason without its own full stop gets one.
    if (!text.empty() && text.back() != '.' && text.back() != '!' && text.back() != '?') text += '.';
    return text;
}

std::string JoinPath(const std::string& directory, const std::string& name) {
    return directory == "/" ? "/" + name : directory + "/" + name;
}

// The browser walks the console filesystem. Skip unavailable individual
// entries, but never accept a malformed or incomplete directory read.
bool VisitEntries(const std::string& path, const auto& visit) {
    std::error_code error;
    Eden::VisitNativeDirectory(path.c_str(), error, [&](std::string_view name, unsigned char type) {
        if (type == DT_UNKNOWN || type == DT_LNK) {
            struct stat info {};
            if (stat(JoinPath(path, std::string(name)).c_str(), &info) != 0) return;
            if (S_ISDIR(info.st_mode)) type = DT_DIR;
            else if (S_ISREG(info.st_mode)) type = DT_REG;
        }
        if (type == DT_REG || type == DT_DIR) visit(name, type == DT_DIR);
    });
    return !error;
}

bool ListEntries(const std::string& path, std::vector<std::string>* folders, std::vector<std::string>* files) {
    if (folders) folders->clear();
    if (files) files->clear();
    const bool ok = VisitEntries(path, [&](std::string_view name, bool directory) {
        if (auto* output = directory ? folders : files) output->emplace_back(name);
    });
    for (auto* list : {folders, files}) {
        if (!list) continue;
        if (!ok) {
            list->clear();
            continue;
        }
        std::sort(list->begin(), list->end(), [](std::string_view a, std::string_view b) {
            return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
                [](unsigned char x, unsigned char y) { return std::tolower(x) < std::tolower(y); });
        });
    }
    return ok;
}

// Count directly, without sorting or storing the directory listing.
int CountFiles(const std::string& directory, std::initializer_list<std::string_view> extensions) {
    int count = 0;
    const bool ok = VisitEntries(directory, [&](std::string_view name, bool folder) {
        if (folder) return;
        const auto ext = Eden::FileNames::Extension(name);
        if (name.size() > ext.size() && std::find(extensions.begin(), extensions.end(), ext) != extensions.end())
            ++count;
    });
    return ok ? count : -1;
}

std::string GameFormat(const std::string& file) {
    if (file.size() <= 4) return {};
    std::string format = file.substr(file.size() - 3);
    std::transform(format.begin(), format.end(), format.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return format;
}

// A title from the file's name: without its extension and the tags dumps carry
// ("Name [0100...][v0]", "Name (USA)").
std::string CleanTitle(const std::string& filename) {
    std::string title = std::filesystem::path(filename).stem().string();
    if (title.rfind("[Game] ", 0) == 0) title.erase(0, 7);
    if (const auto tag = title.find_first_of("[("); tag != std::string::npos && tag > 0) title.erase(tag);
    while (!title.empty() && (title.back() == ' ' || title.back() == '_' || title.back() == '-')) title.pop_back();
    return title.empty() ? std::filesystem::path(filename).stem().string() : title;
}

// Covers are keyed by the ROM's file name, not its full path, so they survive a new game
// files folder (storage_paths.h).
std::string CoverPath(const std::string& filename) { return Eden::CoverFile(filename); }

// The game's own name is kept beside its cover once the ROM has been read, so the home screen
// can name its games without opening them.
std::string NamePath(const std::string& filename) {
    char name[16]{};
    std::snprintf(name, sizeof(name), "/%08x.name", Eden::HashPath(filename));
    return Eden::CoversDir() + name;
}

std::string SavedTitle(const std::string& filename) {
    std::string title;
    Eden::Storage::Read(NamePath(filename), title, 512);
    return title;
}

GameLanguage LocalizeGame(const Eden::GameMetadata& metadata, const Eden::Settings::Json& settings,
                          int language_default, const std::string& file, std::string& title) {
    const int chosen = Eden::Settings::GameLanguage(settings, metadata.info.title_id, language_default);
    const int used = metadata.info.Language(Eden::kLanguageSettings[chosen]);
    if (auto name = metadata.Title(used); !name.empty()) {
        if (SavedTitle(file) != name)
            (void)Eden::Storage::Replace(NamePath(file), name);
        title = std::move(name);
    }
    return LanguageWords(chosen, used);
}

// The metadata reader owns the VFS only for this call. Image decoding uses the
// launcher's existing JPEG/PNG decoder, after the container has been closed.
Eden::GameMetadata ReadLocalGame(const std::string& path, const std::string& file, std::string& cover) {
    std::vector<std::uint8_t> icon;
    auto metadata = Eden::ReadGameMetadata(path, cover.empty() ? &icon : nullptr);
    if (!icon.empty()) {
        const auto output = CoverPath(file);
        if (pe::gfx::write_cover(icon.data(), icon.size(), output, pe::gfx::CoverSource::game))
            cover = output;
    }
    return metadata;
}

// "6.4 GB", "512.0 MB".
std::string SizeLabel(double bytes) {
    char size[32];
    if (bytes >= 1073741824.0) std::snprintf(size, sizeof(size), "%.1f GB", bytes / 1073741824.0);
    else std::snprintf(size, sizeof(size), "%.1f MB", bytes / 1048576.0);
    return size;
}

bool WriteCover(const std::string& encoded, const std::string& path) {
    return pe::gfx::write_cover(reinterpret_cast<const std::uint8_t*>(encoded.data()), encoded.size(),
                                path, pe::gfx::CoverSource::server);
}

// Whether a file in a game folder is an update or DLC rather than a game (eden_rom_content),
// remembered by its size and time so that each file is read once. A file that cannot be read is
// taken for a game, as one directly in roms/ always is. Called with the metadata reader held.
bool AddOnInGameFolder(const std::string& path) {
    struct Seen {
        off_t size;
        time_t modified;
        bool addon;
    };
    static std::map<std::string, Seen> seen;
    struct stat info {};
    if (stat(path.c_str(), &info) != 0) return false;
    if (const auto found = seen.find(path);
        found != seen.end() && found->second.size == info.st_size && found->second.modified == info.st_mtime)
        return found->second.addon;
    const int content = eden_rom_content(path.c_str(), Eden::AssetsPath("keys").c_str());
    const bool addon = content == EDEN_CONTENT_UPDATE || content == EDEN_CONTENT_DLC;
    seen[path] = {info.st_size, info.st_mtime, addon};
    return addon;
}

// The games in roms/, by their paths in it: its NSP, XCI, NSZ and XCZ files, and those in its game
// folders (one level down, issue 168) that hold a game and not its update or DLC. A container the
// Library cannot read (a solid-compressed NSZ/XCZ) is left out here too, so the installed count
// says the same number the Library lists. Called with the metadata reader held.
std::vector<std::string> GameFiles() {
    const std::string roms = Eden::AssetsPath("roms");
    const std::string keys = Eden::AssetsPath("keys");
    const auto supported = [&](const std::string& file) {
        return eden_container_supported(Eden::AssetsPath("roms/" + file).c_str(), keys.c_str()) != 0;
    };
    std::vector<std::string> files;
    std::vector<std::string> folders, names;
    if (!ListEntries(roms, &folders, &names)) return files;
    for (const auto& name : names)
        if (Eden::ValidRomPath(name) && supported(name)) files.push_back(name);
    for (const auto& folder : folders) {
        if (folder.front() == '.' || !ListEntries(JoinPath(roms, folder), nullptr, &names)) continue;
        for (const auto& name : names) {
            const std::string file = folder + "/" + name;
            if (Eden::ValidRomPath(file) && supported(file) &&
                !AddOnInGameFolder(JoinPath(roms, file)))
                files.push_back(file);
        }
    }
    return files;
}

// The game folder of a game in one (the path of its folder in roms/), else empty.
std::string GameFolderOf(const std::string& file) {
    const auto slash = file.find('/');
    return slash == std::string::npos ? std::string{} : Eden::AssetsPath("roms/" + file.substr(0, slash));
}

int CountInstalledGames() { return static_cast<int>(GameFiles().size()); }

// What is missing from the setup, as metadata_bridge.cpp words it, in the player's language. Each
// message is one of these texts, with a folder or a code where it says {0}.
std::string SetupMessage(const std::string& english) {
    static constexpr const char* kMessages[] = {
        TR("Missing or empty keys/prod.keys in {0}."),
        TR("prod.keys could not supply an NCA header key. Replace it with a valid key dump."),
        TR("Cannot read firmware/ in {0}. Install extracted firmware NCAs."),
        TR("A firmware NCA cannot be read. Reinstall the firmware dump."),
        TR("Firmware NCA validation failed (code {0}). Check that firmware and prod.keys are compatible."),
        TR("No firmware NCAs found in {0}."),
        TR("Firmware SystemVersion data is missing or unreadable. Install a complete firmware dump."),
        TR("Setup validation failed. Check that firmware and key files are readable and valid."),
    };
    for (const std::string_view pattern : kMessages) {
        const std::size_t hole = pattern.find("{0}");
        if (hole == std::string_view::npos) {
            if (english == pattern) return tr(english);
            continue;
        }
        const std::string_view before = pattern.substr(0, hole);
        const std::string_view after = pattern.substr(hole + 3);
        if (english.size() >= before.size() + after.size() && english.starts_with(before) &&
            english.ends_with(after))
            return fill(tr(std::string(pattern)),
                        {std::string_view{english}.substr(before.size(),
                                                           english.size() - before.size() - after.size())});
    }
    return english;
}

} // namespace

// The name kept for a game, when it is one that can be shown (game_name.h: an earlier version
// kept whatever the game's first name held), else the name its file gives.
std::string EdenServices::GameTitle(const std::string& filename) {
    const std::string saved = SavedTitle(filename);
    return Eden::UsableName(saved) ? Eden::PlainName(saved) : CleanTitle(filename);
}

EdenServices::EdenServices(std::string launch_error, Eden::Multiplayer::RoomClient& rooms)
    : rooms_(rooms), launch_error_(std::move(launch_error)) {
    (void)mkdir(Eden::ConfigDir().c_str(), 0777);
    // The folder the wallpapers are put in (docs/WALLPAPERS.md), so it exists to be filled.
    (void)mkdir(Eden::WallpapersDir().c_str(), 0777);
    InitializeProfiles();
    setup_ = eden_startup_error();
    Eden::Report("setup", setup_.empty() ? "Keys and firmware startup checks passed" : setup_.c_str());
    // The download sources' games and the download queue (remote/remote.h): only with filesystem access,
    // where the game files folder can be written.
    if (Eden::FilesystemAccess())
        Eden::Remote::Start({Eden::ConfigFile("remote"), Eden::CoversDir(), Eden::AssetsPath("roms"),
                             Eden::AssetsPath("updates"), Eden::AssetsPath(".remote-downloads")},
                            WriteCover, Eden::ListNativeNames);
    ResumePendingSaves();
}

EdenServices::~EdenServices() {
    // Signal every worker before waiting on a blocked network request.
    stop_save_sync();
    cancel_pairing();
    if (Eden::FilesystemAccess()) Eden::Remote::Stop();
    if (sync_thread_.joinable()) sync_thread_.join();
    if (pair_thread_.joinable()) pair_thread_.join();
}

pe::ui::Home EdenServices::home() {
    const std::lock_guard lock(bridge_);
    pe::ui::Home home;
    home.setup_ready = setup_.empty() && Eden::FilesystemAccess();
    if (!Eden::FilesystemAccess()) {
        // No data is kept anywhere else (storage_paths.h): say so, and start nothing.
        home.status = fill(tr("ProsperoEden could not get access to the console's storage, so it cannot read your settings, saves and games. Nothing was changed. Close ProsperoEden and open it again. (Code {0})"),
                           {std::to_string(Eden::FilesystemAccessStatus())});
    } else if (!home.setup_ready) {
        home.status = fill(tr("Setup required: {0} Open Settings, Game files to choose the folder that holds your "
                              "keys, firmware and roms folders (or add the files to {1}), then reopen ProsperoEden."),
                           {SetupMessage(setup_), Eden::AssetsDir()});
    } else if (launch_error_.starts_with(Eden::Crash::kNotice)) {
        // The previous run ended with a crash report (headless/crash_report.h).
        home.status = fill(tr("ProsperoEden stopped because of an error. A report was saved to {0}."),
                           {launch_error_.substr(Eden::Crash::kNotice.size())});
        home.launch_failed = true;
    } else if (!launch_error_.empty()) {
        home.status = fill(tr("Game could not start: {0} Details: {1}"),
                           {LaunchError(launch_error_), Eden::LogFile("stderr.log")});
        home.launch_failed = true;
    }

    const auto settings = Eden::Settings::Load(Eden::SettingsFile());
    const int language_default = Eden::Settings::SystemLanguage(settings);
    home.last_file = Eden::Settings::ReadLastGame(settings);
    auto history = Eden::Settings::ReadRecentGames(settings);
    // A game no longer in the game files folder is not offered: the most recent one that is
    // takes its place (or none).
    if (!home.last_file.empty() && !IsFile(Eden::AssetsPath("roms/" + home.last_file))) {
        home.last_file.clear();
        for (const auto& name : history) {
            if (IsFile(Eden::AssetsPath("roms/" + name))) {
                home.last_file = name;
                break;
            }
        }
    }
    const std::string last_path = Eden::AssetsPath("roms/" + home.last_file);
    home.last_exists = !home.last_file.empty() && IsFile(last_path);
    if (!home.last_file.empty()) {
        home.last_title = GameTitle(home.last_file);
        home.last_caption = home.last_exists ? tr("Last game opened") :
                                               tr("ROM missing from the game files folder");
        home.last_caption_warning = !home.last_exists;
        const auto cover = CoverPath(home.last_file);
        if (Eden::FileExists(cover)) home.last_cover = cover;
    }
    if (home.setup_ready && home.last_exists) {
        (void)mkdir(Eden::CoversDir().c_str(), 0777);
        if (scanned_file_ != home.last_file) {
            eden_scan_addons(Eden::AssetsPath("updates").c_str(), Eden::AssetsPath("roms").c_str(),
                             Eden::AssetsPath("keys").c_str());
            scanned_ = ReadLocalGame(last_path, home.last_file, home.last_cover);
            scanned_file_ = home.last_file;
        }
        const auto language = LocalizeGame(scanned_, settings, language_default, home.last_file, home.last_title);
        home.last_title_id = scanned_.info.title_id;
        home.last_addons = AddOnSummary(scanned_);
        home.last_language = language.label;
        if (!language.note.empty()) {
            home.last_caption = language.note;
            home.last_caption_warning = true;
        }
    }

    if (history.empty() && home.last_exists) {
        if (!Eden::RecordPlayedGame(home.last_file))
            Eden::Report("history", "Could not seed recent games from last played game");
        history.push_back(home.last_file);
    }
    for (const auto& name : history) {
        if (name == home.last_file && home.last_exists) {
            home.recents.push_back({name, home.last_title, home.last_cover});
            continue;
        }
        const auto path = Eden::AssetsPath("roms/" + name);
        if (!IsFile(path)) continue;
        auto title = GameTitle(name);
        auto cover = CoverPath(name);
        if (!Eden::FileExists(cover)) {
            cover.clear();
            (void)mkdir(Eden::CoversDir().c_str(), 0777);
            const auto metadata = ReadLocalGame(path, name, cover);
            LocalizeGame(metadata, settings, language_default, name, title);
        }
        home.recents.push_back({name, std::move(title), std::move(cover)});
    }
    const int installed = CountInstalledGames();
    home.system_status = fill(installed == 1 ? tr("{0} game installed") : tr("{0} games installed"),
                              {std::to_string(installed)}) +
        "  /  " + (home.setup_ready ? tr("Firmware ready") : tr("Setup required"));
    return home;
}

std::vector<pe::ui::Game> EdenServices::games() {
    // This runs on the scan thread. What it translates (a game's language, its update and DLC)
    // stays in the catalog it started with while the menu can load another one (Settings >
    // Appearance > Menu language): the snapshot keeps those entries alive for the whole scan.
    const pe::CatalogSnapshot text;
    const auto catalog = Eden::Remote::Library();
    const auto& titles = catalog->Titles();
    // The launcher reads the list beside its menu (pe/ui/library.cpp), so the metadata reader
    // is used by one thread at a time.
    std::unique_lock lock(bridge_);
    scanned_file_.clear();
    std::map<std::uint64_t, std::string> folders;
    std::vector<pe::ui::Game> games;
    (void)mkdir(Eden::ConfigDir().c_str(), 0777);
    (void)mkdir(Eden::CoversDir().c_str(), 0777);
    // Without a roms folder there are still the download sources' games.
    const std::vector<std::string> files = GameFiles();
    eden_scan_addons(Eden::AssetsPath("updates").c_str(), Eden::AssetsPath("roms").c_str(),
                     Eden::AssetsPath("keys").c_str());
    // The home screen shows the last game: what the scan reads of it is kept for another language.
    const auto settings = Eden::Settings::Load(Eden::SettingsFile());
    const int language_default = Eden::Settings::SystemLanguage(settings);
    const std::string last_file = Eden::Settings::ReadLastGame(settings);
    games.reserve(files.size() + titles.size());
    std::vector<bool> local(titles.size(), false);
    const auto sources_of = [&](const Eden::Remote::Title& title) {
        std::vector<std::string> sources;
        sources.reserve(title.games.size());
        for (const auto& game : title.games) sources.push_back(catalog->SourceName(game.source));
        return sources;
    };
    for (const std::string& file : files) {
        const std::string format = GameFormat(file);
        const std::string path = Eden::AssetsPath("roms/" + file);
        struct stat info {};
        if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) continue;
        pe::ui::Game game;
        game.name = CleanTitle(file);
        game.format = format;
        game.size = SizeLabel(static_cast<double>(info.st_size));
        game.file = file;
        // A game whose data cannot be read is still listed, by its file name; a solid-compressed
        // .nsz/.xcz, which could not start at all, is not.
        try {
            auto metadata = ReadLocalGame(path, file, game.cover);
            if (metadata.unsupported) {
                Eden::Report("library", (file + " is solid-compressed (not the block form); not listed").c_str());
                continue;
            }
            game.title_id = metadata.info.title_id;
            if (const auto folder = GameFolderOf(file); game.title_id && !folder.empty())
                folders[game.title_id] = folder;
            const auto language = LocalizeGame(metadata, settings, language_default, file, game.name);
            game.addons = AddOnSummary(metadata);
            game.addons_short = AddOnSummary(metadata, true);
            game.language = language.label;
            game.language_note = language.note;
            if (file == last_file) {
                scanned_ = std::move(metadata);
                scanned_file_ = file;
            }
        } catch (const std::exception& error) {
            Eden::Report("library", (file + ": " + error.what()).c_str());
        }
        games.push_back(std::move(game));
    }
    {
        // Readers see a complete scan. A game moved out of its own folder
        // must no longer look for mods under the previous path.
        const std::lock_guard publishing(game_folders_lock_);
        game_folders_.swap(folders);
    }
    lock.unlock(); // Catalog matching and sorting do not use the metadata reader.
    for (auto& game : games) {
        const auto i = catalog->Match(game.title_id, game.name, game.file);
        if (i == titles.size()) continue;
        game.sources = sources_of(titles[i]);
        game.key = titles[i].key;
        local[i] = true;
    }
    // The titles that are not on the console (yet); one that is shows as above.
    for (std::size_t i = 0; i < titles.size(); ++i) {
        if (local[i]) continue;
        const Eden::Remote::Game& entry = titles[i].games.front();
        pe::ui::Game game;
        game.name = entry.name.empty() ? CleanTitle(entry.file) : entry.name;
        game.format = GameFormat(entry.file);
        game.size = entry.size > 0 ? SizeLabel(static_cast<double>(entry.size)) : std::string{"-"};
        game.file = entry.file;
        // The first source's cover, or another one's when it has none.
        for (const Eden::Remote::Game& other : titles[i].games)
            if (game.cover.empty()) game.cover = other.cover;
        game.sources = sources_of(titles[i]);
        game.key = titles[i].key;
        game.remote = true;
        games.push_back(std::move(game));
    }
    std::sort(games.begin(), games.end(),
              [](const pe::ui::Game& a, const pe::ui::Game& b) { return a.name < b.name; });
    return games;
}

std::string EdenServices::game_path(const std::string& file) { return Eden::AssetsPath("roms/" + file); }

bool EdenServices::game_exists(const std::string& file) {
    return Eden::ValidRomPath(file) && IsFile(Eden::AssetsPath("roms/" + file));
}

std::string EdenServices::crash_reports_folder() { return Eden::LogsDir(); }

std::string EdenServices::setup_details() {
    return setup_.empty() ?
        tr("Keys and firmware: startup checks passed. Game-specific compatibility is checked at launch.") :
        SetupMessage(setup_);
}

bool EdenServices::folders(const std::string& directory, std::vector<std::string>* names) {
    return ListEntries(directory, names, nullptr);
}

std::vector<std::string> EdenServices::wallpapers() {
    std::vector<std::string> names;
    ListEntries(Eden::WallpapersDir(), nullptr, &names);
    return names;
}

std::string EdenServices::wallpapers_folder() { return Eden::WallpapersDir(); }

pe::ui::FolderInfo EdenServices::folder_info(const std::string& directory) {
    pe::ui::FolderInfo info;
    info.keys = Eden::FileExists(JoinPath(directory, "keys/prod.keys"));
    info.firmware = CountFiles(JoinPath(directory, "firmware"), {".nca"});
    info.games = CountFiles(JoinPath(directory, "roms"), {".nsp", ".xci", ".nsz", ".xcz"});
    return info;
}

std::string EdenServices::files_folder() { return Eden::AssetsDir(); }
std::string EdenServices::saved_files_folder() { return Eden::LoadSavedAssetsDir(); }
std::string EdenServices::default_files_folder() { return Eden::kDefaultAssetsDir; }

bool EdenServices::set_files_folder(const std::string& directory) {
    const bool saved = Eden::SaveAssetsDir(directory);
    if (!saved) Eden::Report("settings", "Could not write the game files folder");
    return saved;
}

int EdenServices::filesystem_access() { return Eden::FilesystemAccessStatus(); }

pe::ui::Sources EdenServices::sources() {
    pe::ui::Sources sources;
    sources.setup_file = Eden::ConfigFile("remote/sources.json");
    if (!Eden::FilesystemAccess()) {
        sources.error = "Download sources need filesystem access";
        return sources;
    }
    const Eden::Remote::Status status = Eden::Remote::Current();
    sources.configured = status.configured;
    sources.error = status.error;
    sources.generation = status.generation;
    sources.ftp_port = status.ftp_port;
    for (const Eden::Remote::SourceStatus& source : status.sources)
        sources.list.push_back({source.name, source.address, source.refreshing, source.online, source.error,
                                static_cast<int>(source.games)});
    return sources;
}

void EdenServices::refresh_sources() {
    if (Eden::FilesystemAccess()) Eden::Remote::Refresh();
}

bool EdenServices::download(const pe::ui::Game& game, int source, bool first) {
    if (!Eden::FilesystemAccess() || source < 0) return false;
    const auto catalog = Eden::Remote::Library();
    const auto* title = catalog->ByKey(game.key);
    const auto index = static_cast<std::size_t>(source);
    if (!title || index >= title->games.size()) return false;
    const auto& entry = title->games[index];
    return Eden::Remote::Enqueue(entry.source, entry.id, first);
}

bool EdenServices::cancel_download(const std::string& key) {
    if (!Eden::FilesystemAccess()) return false;
    const auto catalog = Eden::Remote::Library();
    const auto* title = catalog->ByKey(key);
    if (!title) return false;
    for (const auto& game : title->games)
        if (Eden::Remote::Cancel(game.source, game.id)) return true;
    return false;
}

std::vector<pe::ui::Download> EdenServices::downloads() {
    std::vector<pe::ui::Download> list;
    if (!Eden::FilesystemAccess()) return list;
    // Asked four times a second: nothing more is read while the queue is empty.
    const std::vector<Eden::Remote::Download> queue = Eden::Remote::Downloads();
    if (queue.empty()) return list;
    const auto catalog = Eden::Remote::Library();
    list.reserve(queue.size());
    for (const Eden::Remote::Download& entry : queue) {
        pe::ui::Download download;
        static_assert(static_cast<int>(pe::ui::DownloadState::verifying) == static_cast<int>(Eden::Remote::State::verifying) &&
                      static_cast<int>(pe::ui::DownloadState::failed) == static_cast<int>(Eden::Remote::State::failed));
        download.state = static_cast<pe::ui::DownloadState>(entry.state); // the same order
        download.done = entry.done;
        download.total = entry.total;
        download.rate = entry.rate;
        download.error = entry.error;
        download.source = catalog->SourceName(entry.source);
        const auto [title, game] = catalog->BySource(entry.source, entry.id);
        if (game) {
            download.key = title->key;
            download.name = game->name.empty() ? CleanTitle(game->file) : game->name;
            download.file = game->file;
            download.cover = game->cover;
        } else {
            download.name = entry.id;
        }
        list.push_back(std::move(download));
    }
    return list;
}

bool EdenServices::delete_game(const pe::ui::Game& game, std::string* message) {
    if (!Eden::FilesystemAccess() || game.sources.empty() || game.remote || !Eden::ValidRomPath(game.file))
        return false;
    const std::lock_guard lock(bridge_);
    const std::string rom = Eden::AssetsPath("roms/" + game.file);
    const std::string keys = Eden::AssetsPath("keys");
    const std::uint64_t title_id = game.title_id ? game.title_id : eden_game_title_id(rom.c_str());
    // A file whose title ID cannot be read cannot be checked for other games: it can be listed by
    // its file name and still be matched to a source, whose old same-named files are deleted below.
    if (!title_id) {
        Eden::Report("library", (game.file + " has no readable title ID; kept").c_str());
        *message = fill(tr("Could not delete {0}."), {rom});
        return false;
    }
    // The Library lists a container by one Program Title ID, but it can hold more than one game:
    // deleting the file would take the other game with it. Nothing of the game is deleted then.
    if (eden_game_file_deletable(rom.c_str(), title_id, keys.c_str()) == 0) {
        Eden::Report("library", (game.file + " holds another game or could not be checked; kept").c_str());
        *message = fill(tr("Could not delete {0}."), {rom});
        return false;
    }
    // The game, what came with it from its sources, and every update and DLC of it in updates/
    // (also one put there by hand), found by the title IDs the files hold.
    std::vector<std::string> files{rom};
    const auto catalog = Eden::Remote::Library();
    if (const auto* title = catalog->ByKey(game.key))
        for (const auto& entry : title->games)
            for (std::string& path : Eden::Remote::Files(entry.source, entry.id)) {
                // A source names a file; the one with that name on the console may have been
                // put there by hand and hold another game. Check it like the game's own file.
                if (eden_game_file_deletable(path.c_str(), title_id, keys.c_str()) == 0) {
                    Eden::Report("library",
                                 (path + " holds another game or could not be checked; kept").c_str());
                    continue;
                }
                files.push_back(std::move(path));
            }
    const std::string folder = GameFolderOf(game.file);
    (void)eden_game_addon_files(title_id, Eden::AssetsPath("updates").c_str(),
                                folder.empty() ? nullptr : folder.c_str(), keys.c_str(),
                                [](void* user, const char* path) {
                                    static_cast<std::vector<std::string>*>(user)->emplace_back(path);
                                },
                                &files);
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    int deleted = 0;
    std::uint64_t bytes = 0;
    std::string kept;
    for (const std::string& path : files) {
        struct stat info {};
        if (stat(path.c_str(), &info) != 0) continue;
        if (std::remove(path.c_str()) == 0) {
            ++deleted;
            bytes += static_cast<std::uint64_t>(info.st_size);
        } else if (kept.empty()) {
            kept = path;
        }
    }
    // A game folder left empty goes too (one that still holds anything stays).
    if (!folder.empty()) (void)rmdir(folder.c_str());
    scanned_file_.clear();
    // The Library reads its list again: the game is on its sources only now.
    Eden::Remote::Changed();
    if (!kept.empty()) {
        *message = fill(tr("Could not delete {0}."), {kept});
        return false;
    }
    *message = fill(deleted == 1 ? tr("Deleted 1 file ({0}). Save data and settings are kept.") :
                                   tr("Deleted {1} files ({0}). Save data and settings are kept."),
                    {SizeLabel(static_cast<double>(bytes)), std::to_string(deleted)});
    return true;
}
