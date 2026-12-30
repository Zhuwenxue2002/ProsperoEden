// SPDX-License-Identifier: GPL-3.0-or-later
// Shared state for the PS5 fixed 2x presenters.
// main.cpp sets these before a session's renderer starts; the Vulkan present path
// (prepare-vulkan-port.py) bypasses Eden LSFG when either method is active.
#pragma once

#include "lsfg4/resources.h"
#include <atomic>
#include <memory>
#include <string>

namespace Eden::MihawkGenBridge {

// Keep a failed PE selection out of Eden's eager DLL loader.
enum class Route { EdenLsfg, Fixed, Off };
inline std::atomic<Route> route{Route::Off};
inline std::shared_ptr<const Lsfg4Resources> resources;
inline std::string weights_path;
inline bool timing = false;

inline void EndSession() {
    route.store(Route::Off);
    resources.reset();
    weights_path.clear();
    timing = false;
}

} // namespace Eden::MihawkGenBridge
