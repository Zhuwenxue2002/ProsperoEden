// SPDX-License-Identifier: GPL-3.0-or-later
// Shared state for the PS5 fixed 2x presenters.
// main.cpp sets these before a session's renderer starts; the Vulkan present path
// (prepare-vulkan-port.py) bypasses Eden LSFG when either method is active.
#pragma once

#include "lsfg4/resources.h"
#include <atomic>
#include <string>

namespace Eden::MihawkGenBridge {

inline std::atomic<bool> active{false};
inline bool lsfg4 = false;
inline Lsfg4Resources resources;
inline std::string weights_path;
inline bool timing = false;

} // namespace Eden::MihawkGenBridge
