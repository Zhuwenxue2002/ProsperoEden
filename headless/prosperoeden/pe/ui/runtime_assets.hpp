// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "pe/gfx/image.hpp"
#include <stdexcept>

namespace pe::ui {
inline gfx::Image load_runtime_image(const std::string& path, int max_width, int max_height,
                                     std::size_t remaining) {
    gfx::Image image;
    if (!gfx::load_tga(path, &image, {max_width, max_height, remaining}))
        throw std::runtime_error("Invalid or oversized launcher image");
    return image;
}
}
