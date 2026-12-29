// ProsperoEden - RGBA images for textures: image files, TGA files and box downsampling.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pe::gfx
{

struct Image
{
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba; // straight alpha, top row first
    bool empty() const
    {
        return width <= 0 || height <= 0;
    }
};

struct ImageLimits
{
    int width = 8192;
    int height = 8192;
    std::size_t bytes = 8192u * 8192u * 4;
};

// Reads an uncompressed true-colour TGA (24 or 32 bit, either row order).
// Check runtime pack limits against the same header used for decoding.
bool load_tga(const std::string &path, Image *image, ImageLimits limits = {});

// Store a JPEG or PNG as a top-down TGA. Keep the old cover until the new
// one is complete. Game icons retain their size, server covers fit in 512 px.
enum class CoverSource { game, server };
bool write_cover(const std::uint8_t *encoded, std::size_t size, const std::string &path, CoverSource source);

// Reads any image file a wallpaper can be: PNG, JPEG, BMP, GIF, TGA, PSD, HDR or PNM through
// stb_image, and a BC7 DDS through bcdec. Fit both axes to the display budget.
bool load_image(const std::string &path, Image *image, int max_side = 8192);

// A picture kept compressed, as the graphics card reads it: BC7 blocks, top row first.
struct Blocks
{
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> bc7;
};

// Reads a DDS file holding one BC7 picture (the format of the app's sce_sys pictures) without
// decoding it. False for anything else.
bool load_dds_bc7(const std::string &path, Blocks *blocks);

// Half the size in each direction, averaging 2x2 blocks (alpha-weighted).
Image halve(const Image &image);

// Box blur at the image's own resolution. Three horizontal+vertical passes at the given radius
// (clamped to half the shorter side). Treats alpha as opaque for the backdrop use case.
void blur(Image &image, int radius);

} // namespace pe::gfx
