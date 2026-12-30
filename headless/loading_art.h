// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The picture of the loading screen (loading_scene.glsl): the game's cover and, beside it in the
// same texture, a small blurred copy that the screen spreads behind everything. Built once per
// start from the cover the launcher keeps of the game; both graphics backends upload it as it is.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Eden::Loading {
struct Art {
    int width{1}, height{1};            // the texture
    int cover_width{}, cover_height{};  // the cover in its top left corner; 0: the game has none
    std::vector<std::uint8_t> rgba = std::vector<std::uint8_t>(4);  // rows from the top
};

// Both renderers keep a snapshot until upload finishes. A new scene can
// replace it without copying the previous atlas or invalidating a reader.
std::shared_ptr<const Art> GetArt();
void SetArt(Art next, bool runtime = false);
void SetArtFromCover(const std::string& path);
} // namespace Eden::Loading
