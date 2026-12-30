// SPDX-License-Identifier: GPL-3.0-or-later
#include "loading_art.h"
#include "pe/gfx/image.hpp"
#include "pe/ui/runtime_assets.hpp"
#include "storage_io.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#include <miniz.h>

namespace {
using Bytes = std::vector<std::uint8_t>;

void Put32(Bytes& bytes, std::uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8)
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
}

// A solid colour makes every sample checkable, even for single-row images
// where the short axis is smaller than the downsampling factor.
Bytes Png(int width, int height) {
    Bytes png{137, 80, 78, 71, 13, 10, 26, 10};
    const auto chunk = [&](const char* name, const Bytes& data) {
        Put32(png, data.size());
        const auto offset = png.size();
        png.insert(png.end(), name, name + 4);
        png.insert(png.end(), data.begin(), data.end());
        Put32(png, mz_crc32(0, png.data() + offset, 4 + data.size()));
    };
    Bytes header;
    Put32(header, width);
    Put32(header, height);
    header.insert(header.end(), {8, 6, 0, 0, 0});
    chunk("IHDR", header);
    Bytes pixels;
    for (int y = 0; y < height; ++y) {
        pixels.push_back(0);
        for (int x = 0; x < width; ++x) pixels.insert(pixels.end(), {12, 34, 56, 200});
    }
    mz_ulong size = mz_compressBound(pixels.size());
    Bytes compressed(size);
    assert(mz_compress(compressed.data(), &size, pixels.data(), pixels.size()) == MZ_OK);
    compressed.resize(size);
    chunk("IDAT", compressed);
    chunk("IEND", {});
    return png;
}
} // namespace

void CheckCover() {
    using namespace pe::gfx;
    const std::string path = "test-cover.tga";
    const auto check = [&](int w, int h, CoverSource source, int expected_w, int expected_h) {
        const auto encoded = Png(w, h);
        assert(write_cover(encoded.data(), encoded.size(), path, source));
        Image image;
        assert(load_tga(path, &image));
        assert(image.width == expected_w && image.height == expected_h);
        for (std::size_t i = 0; i < image.rgba.size(); i += 4)
            assert(std::memcmp(image.rgba.data() + i, "\x0c\x22\x38\xc8", 4) == 0);
    };
    check(4096, 1, CoverSource::server, 512, 1);
    check(1, 4096, CoverSource::server, 1, 512);
    // A game cover retains its original resolution on disk. The loading
    // screen needs to reduce it even when its other axis has one pixel.
    const auto loading = [&](int w, int h, int width, int height) {
        check(w, h, CoverSource::game, w, h);
        Eden::Loading::SetArtFromCover(path);
        const auto art = Eden::Loading::GetArt();
        assert(art->cover_width == width && art->cover_height == height);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const auto* pixel = art->rgba.data() + (y * art->width + x) * 4;
                assert(std::memcmp(pixel, "\x0c\x22\x38\xc8", 4) == 0);
            }
        }
    };
    loading(2, 2048, 1, 512);
    loading(4096, 1, 512, 1);
    loading(1, 4096, 1, 512);
    loading(9, 17, 9, 17);
    Eden::Loading::Art atlas;
    atlas.width = 512;
    atlas.height = 2;
    atlas.rgba.resize(512 * 2 * 4);
    const auto* bytes = atlas.rgba.data();
    Eden::Loading::SetArt(std::move(atlas), true);
    const auto previous = Eden::Loading::GetArt();
    assert(previous->rgba.data() == bytes);
    Eden::Loading::SetArtFromCover(path);
    assert(Eden::Loading::GetArt() == previous);
    Eden::Loading::SetArt({});
    assert(Eden::Loading::GetArt()->rgba.size() == 4 && previous->rgba.data() == bytes);
    std::puts("Loading art: narrow covers, runtime atlas handoff and retry PASS");
    check(9, 17, CoverSource::server, 9, 17);
    const auto saved = Eden::Storage::ReadOrEmpty(path);
    const auto too_wide = Png(4097, 1);
    assert(!write_cover(too_wide.data(), too_wide.size(), path, CoverSource::server));
    assert(!write_cover(too_wide.data(), 12, path, CoverSource::game));
    assert(Eden::Storage::ReadOrEmpty(path) == saved);
    assert(Eden::Storage::Replace(path, saved.substr(0, saved.size() - 1)));
    Image image;
    assert(!load_tga(path, &image) && image.empty() && image.rgba.empty());
    Eden::Loading::SetArtFromCover(path);
    assert(Eden::Loading::GetArt()->cover_width == 0);

    // A bottom-up, 24-bit image with a one-byte image ID.
    std::string raw(18, '\0');
    raw[0] = 1;
    raw[2] = 2;
    raw[12] = 1;
    raw[14] = 2;
    raw[16] = 24;
    raw.append("X\x03\x02\x01\x06\x05\x04", 7);
    assert(Eden::Storage::Replace(path, raw) && load_tga(path, &image));
    assert(image.rgba == Bytes({4, 5, 6, 255, 1, 2, 3, 255}));
    assert(halve(image).rgba == Bytes({3, 4, 5, 255}));
    assert(pe::ui::load_runtime_image(path, 1, 2, 8).rgba == image.rgba);
    assert(!load_tga(path, &image, {1, 1, 8}) && image.empty());
    assert(!load_tga(path, &image, {1, 2, 7}) && image.empty());

    // Compare successive in-place reductions to independent outputs. Include
    // narrow axes and an odd, non-uniform image with transparent pixels.
    const auto check_wallpaper = [&](int width, int height, int expected_w, int expected_h) {
        const auto png = Png(width, height);
        const std::string wallpaper = "wallpaper.png";
        assert(Eden::Storage::Replace(wallpaper, {reinterpret_cast<const char*>(png.data()), png.size()}));
        assert(load_image(wallpaper, &image, 2));
        assert(image.width == expected_w && image.height == expected_h);
        for (std::size_t i = 0; i < image.rgba.size(); i += 4)
            assert(std::memcmp(image.rgba.data() + i, "\x0c\x22\x38\xc8", 4) == 0);
    };
    check_wallpaper(1, 8193, 1, 2);
    check_wallpaper(4096, 1, 2, 1);
    check_wallpaper(9, 17, 1, 2);
    raw[12] = 9;
    raw[14] = 17;
    raw[16] = 32;
    raw.resize(19);
    for (int i = 0; i < 9 * 17; ++i) {
        raw.append({static_cast<char>(i * 3), static_cast<char>(i * 5), static_cast<char>(i),
                    static_cast<char>(i % 2 == 0 ? 255 : 0)});
    }
    Image reference;
    assert(Eden::Storage::Replace(path, raw) && load_image(path, &reference));
    while (reference.height > 2) reference = halve(reference);
    assert(load_image(path, &image, 2) && image.rgba == reference.rgba);
}
