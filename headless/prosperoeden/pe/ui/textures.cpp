// ProsperoEden - The launcher's textures: its own art and lazily loaded covers.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pe/ui/textures.hpp"

#include "pe/ui/theme.hpp"

#include "pe/core/log.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <future>
#include <utility>
#include <vector>

namespace pe::ui
{

namespace
{

constexpr std::size_t kMaxCovers = 160;

} // namespace

Textures::~Textures()
{
    release();
}

std::uint32_t Textures::create(const gfx::Image &image)
{
    return image.empty() ? 0 : batch_.create_texture(image.width, image.height, image.rgba.data());
}

bool Textures::load_art(const std::string &directory)
{
    const auto load = [&](const std::string &name, std::uint32_t *texture)
    {
        gfx::Image image;
        if (!gfx::load_tga(directory + "/" + name, &image))
        {
            sys::log("art %s could not be read", name.c_str());
            return false;
        }
        *texture = create(image);
        return *texture != 0;
    };
    // The theme names its artwork (theme.hpp).
    const std::string art = "art/";
    const bool backdrop = load(art + th().backdrop, &backdrop_);
    const bool blur = load(art + th().backdrop_blur, &backdrop_blur_);
    const bool brand = load(art + th().brand, &brand_);
    // Only the home screen's controller display needs this one.
    (void)load("art/controller.tga", &controller_);
    return backdrop && blur && brand;
}

bool Textures::load_splash(const std::string &path)
{
    drop_splash();
    gfx::Blocks blocks;
    if (!gfx::load_dds_bc7(path, &blocks))
    {
        sys::log("the launch picture %s could not be read", path.c_str());
        return false;
    }
    splash_ = batch_.create_bc7_texture(blocks.width, blocks.height, blocks.bc7.data(), blocks.bc7.size());
    if (splash_ == 0)
        sys::log("the launch picture was not taken as a texture");
    return splash_ != 0;
}

void Textures::drop_splash()
{
    batch_.delete_texture(splash_);
    splash_ = 0;
}

void Textures::load_game_backdrop(const std::string &cover_path)
{
    if (cover_path == game_backdrop_path_)
        return;
    clear_game_backdrop();
    game_backdrop_path_ = cover_path;
    if (cover_path.empty())
        return;
    gfx::Image image;
    if (!services_.load_image(cover_path, &image))
        return;
    for (std::size_t i = 0; i + 3 < image.rgba.size(); i += 4)
    {
        image.rgba[i + 0] = static_cast<std::uint8_t>(image.rgba[i + 0] * 0.35f);
        image.rgba[i + 1] = static_cast<std::uint8_t>(image.rgba[i + 1] * 0.35f);
        image.rgba[i + 2] = static_cast<std::uint8_t>(image.rgba[i + 2] * 0.35f);
    }
    gfx::blur(image, image.width / 32);
    game_backdrop_ = create(image);
    gfx::Image blurred = gfx::halve(image);
    game_backdrop_blur_ = create(blurred);
}

void Textures::clear_game_backdrop()
{
    batch_.delete_texture(game_backdrop_);
    batch_.delete_texture(game_backdrop_blur_);
    game_backdrop_ = 0;
    game_backdrop_blur_ = 0;
    game_backdrop_path_.clear();
}

Textures::WallpaperImage Textures::read_wallpaper(const std::string &path)
{
    WallpaperImage result;
    if (!gfx::load_image(path, &result.image, 2048))
    {
        sys::log("the wallpaper %s could not be read", path.c_str());
        return {};
    }
    result.frosted = gfx::halve(result.image);
    gfx::blur(result.frosted, std::max(4, result.frosted.width / 12));
    return result;
}

void Textures::load_wallpaper(const std::string &path)
{
    // A finished read: taken when it is the wanted one, and dropped when the choice moved on
    // while it was being prepared. Collect it even after returning to the current wallpaper.
    if (wallpaper_task_.valid() &&
        wallpaper_task_.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        WallpaperImage done;
        try
        {
            done = wallpaper_task_.get();
        }
        catch (const std::exception &error)
        {
            sys::log("wallpaper loading failed: %s", error.what());
        }
        if (pending_wallpaper_ == path)
        {
            // The textures of the wallpaper shown until now go first: each one is up to 16 MiB.
            clear_wallpaper();
            wallpaper_ = create(done.image);
            wallpaper_blur_ = create(done.frosted);
            wallpaper_w_ = done.image.width;
            wallpaper_h_ = done.image.height;
            wallpaper_path_ = std::move(pending_wallpaper_);
            return;
        }
    }
    if (path == wallpaper_path_)
        return;
    if (path.empty())
    {
        clear_wallpaper();
        return;
    }
    // One read at a time: a running one is replaced only after it finished and turned out
    // stale, so flipping through the list never queues up decodes.
    if (wallpaper_task_.valid())
        return;
    pending_wallpaper_ = path;
    try
    {
        wallpaper_task_ = std::async(std::launch::async, read_wallpaper, path);
    }
    catch (const std::exception &error)
    {
        sys::log("could not start wallpaper loading: %s", error.what());
        clear_wallpaper();
        wallpaper_path_ = std::move(pending_wallpaper_);
    }
}

void Textures::clear_wallpaper()
{
    batch_.delete_texture(wallpaper_);
    batch_.delete_texture(wallpaper_blur_);
    wallpaper_ = 0;
    wallpaper_blur_ = 0;
    wallpaper_w_ = 0;
    wallpaper_h_ = 0;
    wallpaper_path_.clear();
}

void Textures::release()
{
    drop_splash();
    clear_game_backdrop();
    clear_wallpaper();
    for (std::uint32_t *texture : {&backdrop_, &backdrop_blur_, &brand_, &controller_})
    {
        batch_.delete_texture(*texture);
        *texture = 0;
    }
    for (auto &level : covers_)
    {
        for (const auto &[path, entry] : level)
            batch_.delete_texture(entry.texture);
        level.clear();
    }
    queue_.clear();
}

Cover Textures::cover(const std::string &path, float size)
{
    if (path.empty())
        return {0, 0.0f, true};
    // Covers are 256 pixels a side: draw a small one from a halved copy, which
    // a single-level texture cannot do for itself.
    const float pixels = size * output_scale_;
    const std::size_t level = pixels > 128.0f ? 0 : pixels > 64.0f ? 1 : 2;
    const auto [it, inserted] = covers_[level].try_emplace(path);
    if (inserted)
        queue_.emplace_back(path, level);
    Entry &entry = it->second;
    entry.used = frame_;
    const float age = entry.loaded ? static_cast<float>(time_ - entry.loaded_at) : 0.0f;
    return {entry.texture, age, entry.loaded && entry.texture == 0};
}

void Textures::pump(float dt, int budget)
{
    ++frame_;
    time_ += dt;
    while (budget > 0 && !queue_.empty())
    {
        auto [path, level] = std::move(queue_.front());
        queue_.pop_front();
        auto &entries = covers_[level];
        const auto it = entries.find(path);
        // Scrolling may have moved the game off screen before its turn.
        if (it->second.used + 2 < frame_)
        {
            entries.erase(it);
            continue;
        }
        --budget; // unreadable files also cost a disk access
        Entry &entry = it->second;
        entry.loaded = true;
        entry.loaded_at = time_;
        gfx::Image image;
        if (!services_.load_image(path, &image))
            continue; // stays without a texture: the placeholder is drawn
        for (std::size_t i = 0; i < level && image.width > 64; ++i)
            image = gfx::halve(image);
        entry.texture = create(image);
    }
    std::size_t count = 0;
    for (const auto &level : covers_)
        count += level.size();
    if (count > kMaxCovers)
    {
        // Erasure preserves all other iterators. Avoid copying paths and looking them up again.
        std::vector<std::pair<Level *, Level::iterator>> order;
        for (auto &level : covers_)
            for (auto it = level.begin(); it != level.end(); ++it)
                if (it->second.loaded && it->second.used + 2 < frame_)
                    order.emplace_back(&level, it);
        std::sort(order.begin(), order.end(), [](const auto &a, const auto &b)
                  { return a.second->second.used < b.second->second.used; });
        for (const auto &[level, it] : order)
        {
            if (count <= kMaxCovers * 3 / 4)
                break;
            batch_.delete_texture(it->second.texture);
            level->erase(it);
            --count;
        }
    }
}

} // namespace pe::ui
