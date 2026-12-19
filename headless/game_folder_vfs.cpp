// SPDX-License-Identifier: GPL-3.0-or-later
#include "game_folder_vfs.h"
#include <memory>
#include <string>
#include <vector>
#include "mods.h"
namespace Eden { std::string GameFolderAssetsPath(std::string_view); }

namespace Eden::GameFolderMods {

FileSys::VirtualDir Root(FileSys::VirtualDir shared, std::uint64_t title_id, std::string name) {
    const Mods::Places places{Eden::GameFolderAssetsPath("mods"), Eden::GameFolderAssetsPath("cheats"), Mods::SessionGameFolder()};
    // Its files keep a reference to the filesystem they came from: one for the whole run.
    static FileSys::RealVfsFilesystem vfs;
    std::vector<FileSys::VirtualDir> layers;
    if (!places.game_folder.empty())
        for (const auto& entry : Mods::ListFolder(places.game_folder))
            if (Mods::IsFolder(entry) && Mods::Lower(entry.path().filename().string()) == "mods")
                if (auto mods = vfs.OpenDirectory(entry.path().string(), FileSys::OpenMode::Read)) layers.push_back(mods);
    if (shared) layers.push_back(std::move(shared));
    std::vector<FileSys::VirtualFile> files;
    for (const auto& path : Mods::CheatFolderFiles(places, title_id))
        if (auto file = vfs.OpenFile(path.string(), FileSys::OpenMode::Read)) files.push_back(std::move(file));
    if (!files.empty()) {
        // <root>/<kCheatsFolder>/cheats/<build ID>.txt, as a mod with a cheats/ folder.
        auto cheats = std::make_shared<FileSys::VectorVfsDirectory>(std::move(files), std::vector<FileSys::VirtualDir>{},
                                                                    "cheats");
        auto mod = std::make_shared<FileSys::VectorVfsDirectory>(
            std::vector<FileSys::VirtualFile>{}, std::vector<FileSys::VirtualDir>{std::move(cheats)},
            std::string{Mods::kCheatsFolder});
        layers.push_back(std::make_shared<FileSys::VectorVfsDirectory>(
            std::vector<FileSys::VirtualFile>{}, std::vector<FileSys::VirtualDir>{std::move(mod)}, name));
    }
    if (layers.empty()) return nullptr;
    if (layers.size() == 1) return layers.front();
    return FileSys::LayeredVfsDirectory::MakeLayeredDirectory(std::move(layers), std::move(name));
}

} // namespace Eden::GameFolderMods
