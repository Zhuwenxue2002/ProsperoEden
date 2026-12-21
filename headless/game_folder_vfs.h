// SPDX-License-Identifier: GPL-3.0-or-later
// A game's mods as Eden's patch manager reads them: one folder that holds the mods of the game's
// own folder in roms/, those of mods/<title ID>/, and the cheats/ folders' cheat files as one more
// mod (mods.h has the layout and the rules; the launcher lists the same with Mods::List). The
// derived bis_factory.cpp returns this for the game's mod folder (headless/cmake/platform.cmake).
#pragma once
#include <memory>
#include <string>
#include <vector>
#include <cstdint>

#include "core/file_sys/vfs/vfs_layered.h"
#include "core/file_sys/vfs/vfs_real.h"
#include "core/file_sys/vfs/vfs_vector.h"

namespace Eden::GameFolderMods {

// shared: the game's folder in mods/, or null.
FileSys::VirtualDir Root(FileSys::VirtualDir shared, std::uint64_t title_id, std::string name);

} // namespace Eden::GameFolderMods
