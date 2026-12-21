// SPDX-License-Identifier: GPL-3.0-or-later
// Eden::AssetsPath for the game folder library: assets_dir.h (settings/document.h, nlohmann/json)
// stays in this translation unit so game_folder_vfs.cpp can be a module unit with core headers.
#include <string>
#include <string_view>
#include "assets_dir.h"

namespace Eden {
std::string GameFolderAssetsPath(std::string_view child) {
    return AssetsPath(child);
}
} // namespace Eden
