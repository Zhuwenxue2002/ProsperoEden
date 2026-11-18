// SPDX-License-Identifier: GPL-3.0-or-later
// ShadowMountPlus mounts the data volume used for settings, saves and game files.
// If that mount is unavailable, keep diagnostic logs in /download0.
#pragma once
#include <cstdio>
#include <string>
#include <string_view>
#include <sys/stat.h>

namespace Eden {
inline constexpr const char* kDataDir = "/data/prosperoeden";
inline constexpr const char* kDefaultAssetsDir = "/data/prosperoeden";
inline constexpr const char* kInstallDir = "/data/homebrew/PPSA99008";

// Mount check at startup: -1 before the check, 0 when the data directory is usable.
inline int& FilesystemAccessStatus() {
    static int status = -1;
    return status;
}
inline bool FilesystemAccess() { return FilesystemAccessStatus() == 0; }

inline bool FileExists(const std::string& path) {
    struct stat info {};
    return stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode);
}
inline bool DirectoryExists(const std::string& path) {
    struct stat info {};
    return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

// Where the PS5 mounts the app it runs, whatever the source: a folder anywhere ShadowMountPlus
// scans (/data, ext or USB drives, its manual list) or an image.
inline constexpr const char* kMountedAppDir = "/system_ex/app/PPSA99008";

// The app's own files (eboot, ui/, development markers): /app0 while it is still mounted (some
// kinds of filesystem access keep it), else the PS5's mount of the running app, else the usual
// install folder. The mount follows ShadowMountPlus: an app on a USB drive is found there although
// /data/homebrew may hold nothing or an older copy.
inline const std::string& AppDir() {
    static const std::string directory = [] {
        if (!FilesystemAccess()) return std::string{"/app0"};
        for (const char* candidate : {"/app0", kMountedAppDir, kInstallDir, "/mnt/sandbox/PPSA99008_000/app0"})
            if (FileExists(std::string{candidate} + "/eboot.bin")) return std::string{candidate};
        return std::string{kInstallDir};
    }();
    return directory;
}
inline std::string AppFile(std::string_view name) { return AppDir() + "/" + std::string(name); }

// Settings, logs, covers and Eden's user folder.
inline std::string ConfigDir() { return std::string{kDataDir} + "/config"; }
// The logs alone have a place in the sandbox: they are how a start without access is looked into.
inline std::string LogsDir() { return FilesystemAccess() ? std::string{kDataDir} + "/logs" : "/download0/eden-headless-g7"; }
inline std::string CoversDir() { return std::string{kDataDir} + "/covers"; }
// The wallpaper images the launcher can show (Settings > Appearance > Wallpaper).
inline std::string WallpapersDir() { return std::string{kDataDir} + "/wallpapers"; }
// A game's cover in that folder. Covers are keyed by the ROM's file name in the game files
// folder, not its full path, so they survive a new game files folder.
inline unsigned int HashPath(std::string_view path) {
    unsigned int hash = 2166136261u;
    for (const unsigned char byte : path) hash = (hash ^ byte) * 16777619u;
    return hash;
}
inline std::string CoverFile(std::string_view file) {
    char name[16]{};
    std::snprintf(name, sizeof(name), "/%08x.tga", HashPath(file));
    return CoversDir() + name;
}
inline std::string UserDir() { return std::string{kDataDir} + "/user"; }
inline std::string ConfigFile(std::string_view name) { return ConfigDir() + "/" + std::string(name); }
inline std::string LogFile(std::string_view name) { return LogsDir() + "/" + std::string(name); }

inline bool ValidAssetsDir(std::string_view path) {
    if (path.empty() || path.size() > 240 || path.front() != '/') return false;
    if (path.size() > 1 && path.back() == '/') return false;
    for (unsigned char c : path)
        if (c < 32 || c == 127 || c == '\\') return false;
    for (std::size_t start = 1; start <= path.size();) {
        const std::size_t end = path.find('/', start);
        const std::string_view part = path.substr(start, end == std::string_view::npos ? path.npos : end - start);
        if (part.empty() || part == "." || part == "..") return path == "/";
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return true;
}

} // namespace Eden
