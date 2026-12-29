// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the real render-thread queue without a GL context.
#include "pe/ui/textures.hpp"
#include "pe/ui/theme.hpp"

#include <cassert>
#include <cstdio>
#include <map>

namespace {
std::map<std::uint32_t, int> widths;
std::uint32_t next_texture = 1;

struct Images final : pe::ui::ImageService {
    int reads = 0;
    bool load_image(const std::string& path, pe::gfx::Image* image) override {
        ++reads;
        if (path.starts_with("missing")) return false;
        image->width = image->height = path == "large" ? 256 : 2;
        image->rgba.resize(image->width * image->height * 4, 255);
        return true;
    }
};
} // namespace

namespace pe::ui {
const Theme& th() {
    static const Theme theme{};
    return theme;
}
} // namespace pe::ui

namespace pe::gfx {
GlBatch::~GlBatch() = default;
std::uint32_t GlBatch::create_texture(int width, int, const std::uint8_t*) {
    widths.emplace(next_texture, width);
    return next_texture++;
}
std::uint32_t GlBatch::create_bc7_texture(int, int, const std::uint8_t*, std::size_t) { return 0; }
void GlBatch::delete_texture(std::uint32_t texture) {
    if (texture) assert(widths.erase(texture) == 1);
}
} // namespace pe::gfx

void CheckTextures() {
    pe::gfx::GlBatch batch;
    Images images;
    pe::ui::Textures textures(batch, images);
    assert(textures.cover("", 128).missing);
    for (const char* path : {"missing1", "missing2", "missing3", "visible", "large"})
        assert(!textures.cover(path, 200).missing);
    textures.pump(0.25f);
    assert(images.reads == 2 && textures.cover("missing1", 200).missing);
    assert(!textures.cover("visible", 200).texture);
    textures.pump(0.25f);
    assert(images.reads == 4 && textures.cover("visible", 200).texture);
    textures.pump(0.25f);
    assert(images.reads == 4 && textures.cover("visible", 200).age == 0.25f);
    // A stale request was dropped. Showing the game again queues one read per level.
    for (int size : {200, 200, 128, 64}) assert(!textures.cover("large", size).texture);
    textures.pump(0.25f, 3);
    assert(images.reads == 7);
    for (int size : {256, 128, 64}) assert(widths.at(textures.cover("large", size).texture) == size);
    textures.release();
    assert(widths.empty());

    for (int i = 0; i < 161; ++i) textures.cover(std::to_string(i), 200);
    textures.pump(0.25f, 161);
    const auto keep = textures.cover("3", 200).texture;
    textures.pump(0.25f);
    textures.pump(0.25f);
    assert(widths.size() == 120 && widths.contains(keep));
    textures.release();
    assert(widths.empty());
    std::puts("Textures: read budget, off-screen requests, scale levels, fade and eviction PASS");
}
