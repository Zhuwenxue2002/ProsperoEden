// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "remote/save_sync.h"

namespace Eden::Remote::SaveBackup {

// Recover a previous interrupted swap before comparing any files with the server.
bool Recover(const SyncPlaces& places, const std::string& title, std::string* error);

// The incoming directory is a complete save beside places.save. The caller owns
// cleanup of that directory on failure. Existing saves move to the backup tree.
bool Install(const std::string& incoming, const SyncPlaces& places, const std::string& title,
             std::string* error);

} // namespace Eden::Remote::SaveBackup
