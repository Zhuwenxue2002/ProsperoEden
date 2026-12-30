// SPDX-License-Identifier: GPL-3.0-or-later
#include "loading_art.h"
#include "hud.h"
#include "prosperoeden/pe/gfx/image.hpp"
#include <algorithm>
#include <cmath>
#include <mutex>
#include <utility>

namespace Eden::Loading {
namespace {
// The blurred copy is this many texels a side and stands this many to the right of the cover
// (loading_scene.glsl knows both).
constexpr int kArtBlur = 64;
constexpr int kArtGap = 2;
constexpr int kArtLargest = 512;  // a larger cover is reduced to this

std::mutex art_lock;
std::shared_ptr<const Art>& CurrentArt() {
    static auto art = std::make_shared<const Art>();
    return art;
}

// The texture for a cover of width x height RGBA pixels (rows from the top).
Art MakeArt(const uint8_t* cover, int width, int height) {
    Art art;
    if (!cover || width <= 0 || height <= 0) return art;
    // The mean of a block of the cover, over the dark a clear pixel shows.
    const auto mean = [&](int x0, int y0, int x1, int y1, float out[4]) {
        x1 = std::max(x1, x0 + 1);
        y1 = std::max(y1, y0 + 1);
        float sum[4]{};
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                const uint8_t* pixel = cover + (static_cast<size_t>(y) * static_cast<size_t>(width) +
                                                static_cast<size_t>(x)) * 4;
                const float alpha = static_cast<float>(pixel[3]) / 255.0f;
                for (int k = 0; k < 3; ++k) sum[k] += static_cast<float>(pixel[k]) * alpha;
                sum[3] += static_cast<float>(pixel[3]);
            }
        const float count = static_cast<float>((x1 - x0) * (y1 - y0));
        for (int k = 0; k < 4; ++k) out[k] = sum[k] / count;
    };
    int step = 1;
    while (std::max(width, height) / step > kArtLargest) ++step;
    art.cover_width = std::max(1, width / step);
    art.cover_height = std::max(1, height / step);
    art.width = art.cover_width + kArtGap + kArtBlur;
    art.height = std::max(art.cover_height, kArtBlur);
    art.rgba.assign(static_cast<size_t>(art.width) * static_cast<size_t>(art.height) * 4, 0);
    const auto at = [&](int x, int y) {
        return art.rgba.data() + (static_cast<size_t>(y) * static_cast<size_t>(art.width) + static_cast<size_t>(x)) * 4;
    };
    for (int y = 0; y < art.cover_height; ++y) {
        if (step == 1) {
            std::copy_n(cover + static_cast<size_t>(y) * width * 4, width * 4, at(0, y));
            continue;
        }
        // Map each axis independently. One dimension can be narrower than
        // the reduction factor, and the last box must include the odd edge.
        for (int x = 0; x < art.cover_width; ++x) {
            float value[4]{};
            mean(x * width / art.cover_width, y * height / art.cover_height,
                 (x + 1) * width / art.cover_width, (y + 1) * height / art.cover_height, value);
            uint8_t* out = at(x, y);
            // Colours were weighted by their cover: undo it for the stored pixel.
            const float alpha = std::max(value[3] / 255.0f, 1.0f / 255.0f);
            for (int k = 0; k < 3; ++k)
                out[k] = static_cast<uint8_t>(std::clamp(value[k] / alpha + 0.5f, 0.0f, 255.0f));
            out[3] = static_cast<uint8_t>(value[3] + 0.5f);
        }
    }
    // The blurred copy: the whole cover in kArtBlur texels a side, then a wide Gaussian.
    std::vector<float> small(static_cast<size_t>(kArtBlur) * kArtBlur * 3), pass(small.size());
    for (int y = 0; y < kArtBlur; ++y)
        for (int x = 0; x < kArtBlur; ++x) {
            float value[4]{};
            mean(x * width / kArtBlur, y * height / kArtBlur, (x + 1) * width / kArtBlur, (y + 1) * height / kArtBlur,
                 value);
            for (int k = 0; k < 3; ++k) small[(static_cast<size_t>(y) * kArtBlur + static_cast<size_t>(x)) * 3 + k] = value[k];
        }
    constexpr int kReach = 12;
    constexpr float kSigma = 4.5f;
    float weights[kReach + 1];
    float total = 0;
    for (int i = 0; i <= kReach; ++i) {
        weights[i] = std::exp(-static_cast<float>(i * i) / (2.0f * kSigma * kSigma));
        total += i ? 2.0f * weights[i] : weights[i];
    }
    const auto blur = [&](const std::vector<float>& from, std::vector<float>& to, bool down) {
        for (int y = 0; y < kArtBlur; ++y)
            for (int x = 0; x < kArtBlur; ++x)
                for (int k = 0; k < 3; ++k) {
                    float sum = 0;
                    for (int i = -kReach; i <= kReach; ++i) {
                        const int sx = down ? x : std::clamp(x + i, 0, kArtBlur - 1);
                        const int sy = down ? std::clamp(y + i, 0, kArtBlur - 1) : y;
                        sum += weights[i < 0 ? -i : i] *
                               from[(static_cast<size_t>(sy) * kArtBlur + static_cast<size_t>(sx)) * 3 + k];
                    }
                    to[(static_cast<size_t>(y) * kArtBlur + static_cast<size_t>(x)) * 3 + k] = sum / total;
                }
    };
    blur(small, pass, false);
    blur(pass, small, true);
    for (int y = 0; y < kArtBlur; ++y)
        for (int x = 0; x < kArtBlur; ++x) {
            uint8_t* out = at(art.cover_width + kArtGap + x, y);
            for (int k = 0; k < 3; ++k)
                out[k] = static_cast<uint8_t>(std::clamp(
                    small[(static_cast<size_t>(y) * kArtBlur + static_cast<size_t>(x)) * 3 + k] + 0.5f, 0.0f, 255.0f));
            out[3] = 255;
        }
    return art;
}
} // namespace

std::shared_ptr<const Art> GetArt() {
    const std::scoped_lock held{art_lock};
    return CurrentArt();
}

void SetArt(Art next, bool runtime) {
    const auto size = static_cast<uint32_t>(next.cover_width) | static_cast<uint32_t>(next.cover_height) << 16;
    auto snapshot = std::make_shared<const Art>(std::move(next));
    const std::scoped_lock held{art_lock};
    CurrentArt().swap(snapshot);
    art_size.store(size, std::memory_order_relaxed);
    runtime_scene_active.store(runtime, std::memory_order_relaxed);
}

void SetArtFromCover(const std::string& path) {
    // An external launcher's scene survives an automatic retry of the same game.
    if (runtime_scene_active.load(std::memory_order_relaxed)) return;
    pe::gfx::Image image;
    if (pe::gfx::load_tga(path, &image, {4096, 4096, 64u << 20}))
        SetArt(MakeArt(image.rgba.data(), image.width, image.height));
    else
        SetArt({});
}
} // namespace Eden::Loading
