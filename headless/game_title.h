// SPDX-License-Identifier: GPL-3.0-or-later
// The name a game's Library entry shows: its name in the language the game will use. An update's
// control data replaces the game's at run time (Eden's PatchManager), so the update's name for
// that language is preferred; the game's own name for the same language is the fallback, and the
// game's first usable name (then the update's, when the game has none) is the last resort, as the
// Library showed it before.
#pragma once
#include "game_name.h"

#include <cstddef>
#include <string>
#include <vector>

namespace Eden {
// update_names: the update control data's names, empty when it has none;
// base_names: the game's own names;
// language: an NACP language index (Service::NS::ApplicationLanguage), or -1 for no preference.
inline std::string PickTitle(const std::vector<std::string>& update_names,
                             const std::vector<std::string>& base_names, int language) {
    const auto usable = [](const std::string& name) { return !name.empty() && UsableName(name); };
    if (language >= 0) {
        const auto index = static_cast<std::size_t>(language);
        if (index < update_names.size() && usable(update_names[index])) return PlainName(update_names[index]);
        if (index < base_names.size() && usable(base_names[index])) return PlainName(base_names[index]);
    }
    for (const auto& name : base_names)
        if (usable(name)) return PlainName(name);
    for (const auto& name : update_names)
        if (usable(name)) return PlainName(name);
    return {};
}
} // namespace Eden
