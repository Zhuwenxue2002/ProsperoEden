// SPDX-License-Identifier: GPL-3.0-or-later
// The PS5 audio adapter is compiled as a module unit (headless/audio.cpp) so it can use Eden's
// imported headers; preferences.h (nlohmann/json, libc++ ranges) stays in this global unit.
#include <atomic>
#include <cstdint>
#include "preferences.h"

namespace Eden {
int SessionAudioVolume() noexcept {
    return AudioVolume(PreferencesFor(session_title.load()));
}
} // namespace Eden
