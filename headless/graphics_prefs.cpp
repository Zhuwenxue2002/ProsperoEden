// SPDX-License-Identifier: GPL-3.0-or-later
// Settings lookups used by graphics.cpp, kept out of its module-importing translation unit:
// settings_store.h includes nlohmann/json (<ranges>), which conflicts with imports before it.
#include <cstdint>
#include <string>
#include "preferences.h"

namespace Eden::GraphicsPrefs {

bool LoadingReduceMotion() {
    return LoadPreferences().reduce_motion;
}

struct HudValues {
    bool enabled, colors;
    int size, corner, fields;
};
HudValues SessionHud() {
    const auto prefs = PreferencesFor(session_title.load());
    return {prefs.hud, prefs.hud_colors, prefs.hud_size, prefs.hud_corner, prefs.hud_fields};
}

bool StoreHudEnabled(bool enabled) {
    const uint64_t title = session_title.load();
    return Settings::Update(SettingsFile(), [&](Settings::Json& document) {
        if (title && Settings::ReadGameSettings(document, title).hud >= 0)
            Settings::GameObject(document, title)["fps_overlay"] = enabled;
        else
            document["video"]["fps_overlay"] = enabled;
    });
}
} // namespace Eden::GraphicsPrefs
