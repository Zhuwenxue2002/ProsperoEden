# SPDX-License-Identifier: GPL-3.0-or-later
"""Texture downloads, eviction, partial refresh and buffer synchronization."""

from . import Port


def textures(port: Port):
    download_source = (port.source / 'src/video_core/texture_cache/texture_cache.h').read_text()
    download_begin = download_source.index('void TextureCache<P>::DownloadMemory(DAddr cpu_addr, size_t size)')
    download_loop = download_source.index('    for (const ImageId image_id : images) {', download_begin)
    download_prefix = download_source[download_begin:download_loop]
    # Reuse DeleteImage's exact accounting to stop lookahead when its existing
    # pressure policy changes. Fail on source drift rather than inventing a budget.
    delete_begin = download_source.index('    if (image.HasScaled()) {', download_source.index('void TextureCache<P>::DeleteImage('))
    delete_end = download_source.index('    const GPUVAddr gpu_addr', delete_begin)
    reclaimed_bytes = download_source[delete_begin:delete_end].replace('total_used_memory -=', 'bytes +=')
    gc_begin = download_source.index('void TextureCache<P>::RunGarbageCollector() {')
    gc_end = download_source.index('\ntemplate <class P>', gc_begin)
    gc_original = download_source[gc_begin:gc_end]
    gc = gc_original
    gc_setup = '''    const auto ReclaimedBytes = [&](const ImageBase& image) {
        u64 bytes = 0;
''' + reclaimed_bytes + '''        return bytes;
    };
''' + (port.headless / 'vulkan_gc_downloads.inc').read_text()
    for old, new in [
        ('    const auto Cleanup = [this, &num_iterations, &high_priority_mode, &aggressive_mode]',
         gc_setup + '\n    const auto Cleanup = [&, this]'),
        ('        if (must_download) {', '        if (must_download && !TakePrefetched(image_id, image)) {'),
        # Time the per-image drain Cleanup still takes for an image the prefetch could not batch.
        # One GPU pipeline wait per eviction, against one wait for a whole batch in the batched path:
        # this is the stall the prefetch exists to remove, so keep it visible.
        ('            image.DownloadMemory(map, copies);\n            runtime.Finish();\n'
         '            SwizzleImage(*gpu_memory, image.gpu_addr, image.info, copies, map.mapped_span, swizzle_data_buffer);',
         '            image.DownloadMemory(map, copies);\n'
         '            {\n'
         '                const ::Eden::Performance::Timer drain_timer(\n'
         '                    ::Eden::Performance::gc_unbatched_drain, 1);\n'
         '                runtime.Finish();\n'
         '            }\n'
         '            SwizzleImage(*gpu_memory, image.gpu_addr, image.info, copies, map.mapped_span, swizzle_data_buffer);'),
        ('(!high_priority_mode && must_download)) {', '(!DirtyEvictions() && must_download)) {'),
        ('    Configure(false);', '    Configure(false);\n    PrefetchDownloads();'),
        ('        Configure(true);', '        Configure(true);\n        PrefetchDownloads();'),
        # The eviction budget counts visits, not evictions: skipped images (decoding,
        # costly, or dirty images kept below the critical mark) burn it and stop the
        # scan, so kept images shield everything behind them. Count evictions; bound
        # the scan separately. gc_scan=upstream restores visit counting.
        ('    size_t num_iterations = 0;',
         '    size_t num_iterations = 0;\n    size_t num_scanned = 0;\n    constexpr size_t max_scanned = 8192;'),
        ('        if (num_iterations == 0) {\n            return true;\n        }\n        --num_iterations;',
         '        if (num_iterations == 0 || num_scanned >= max_scanned) {\n            return true;\n        }\n        ++num_scanned;\n        if (::Eden::Performance::gc_count_visits.load(std::memory_order_relaxed)) {\n            --num_iterations;\n        }'),
        ('        if ((!aggressive_mode && True(image.flags & ImageFlagBits::CostlyLoad)) || (!DirtyEvictions() && must_download)) {\n            return false;\n        }',
         '        if ((!aggressive_mode && True(image.flags & ImageFlagBits::CostlyLoad)) || (!DirtyEvictions() && must_download)) {\n            return false;\n        }\n        if (!::Eden::Performance::gc_count_visits.load(std::memory_order_relaxed)) {\n            --num_iterations;\n        }'),
        # The aggressive pass gets its own scan allowance: Configure resets the
        # eviction budget per pass, and the scan counter must reset with it, or a
        # first pass spent on skips would stillborn the second one. Runs after the
        # Configure(true) pair above, whose first line this matches.
        ('        Configure(true);',
         '        Configure(true);\n        num_scanned = 0;'),
    ]:
        if gc.count(old) != 1:
            raise RuntimeError(f'Pinned GC anchor changed: {old}')
        gc = gc.replace(old, new)
    texture_costs = []
    for signature, index in (
        ('RunGarbageCollector()', 13), ('DownloadMemory(DAddr cpu_addr, size_t size)', 14),
        ('PopAsyncFlushes()', 15),
    ):
        anchor = f'void TextureCache<P>::{signature} {{'
        scope = f'''
    std::optional<Eden::Performance::Timer> cost_timer;
    if constexpr (std::is_same_v<Runtime, Vulkan::TextureCacheRuntime>) {{
        if (Eden::Performance::vulkan_cost_enabled.load(std::memory_order_relaxed))
            cost_timer.emplace(Eden::Performance::vulkan_api[{index}]);
    }}
'''
        if index == 13:
            scope += '''    if constexpr (std::is_same_v<Runtime, Vulkan::TextureCacheRuntime>) {
        if ((cost_timer || Eden::Performance::texture_budget_log.load(std::memory_order_relaxed)) &&
            frame_tick % 300 == 0)
            std::printf("EDEN_VULKAN_TEXTURE_BUDGET frame=%llu usage=%llu expected=%llu critical=%llu "
                        "keep_dirty=%d memory_short=%d\\n",
                        static_cast<unsigned long long>(frame_tick),
                        static_cast<unsigned long long>(total_used_memory),
                        static_cast<unsigned long long>(expected_memory),
                        static_cast<unsigned long long>(critical_memory),
                        int(Eden::Performance::gc_keep_dirty.load(std::memory_order_relaxed)),
                        int(Eden::Performance::graphics_memory_short.load(std::memory_order_relaxed)));
    }
'''
        texture_costs.append((anchor, anchor + scope))
    # Large textures re-upload only the block rows guest writes changed (headless/texture_partial.h).
    VULKAN_CACHE = 'if constexpr (std::is_same_v<Runtime, Vulkan::TextureCacheRuntime>) {'
    texture_partial = [
        # The page lists belong to this cache's images: a title started after another in the same
        # process (return to menu) must not see the previous cache's ImageId indices.
        ('    : runtime{runtime_}, device_memory{device_memory_} {\n',
         '    : runtime{runtime_}, device_memory{device_memory_} {\n'
         '    ' + VULKAN_CACHE + '\n'
         '        Eden::TexturePartial::images.clear();\n'
         '    }\n'),
        ('    ForEachImageInRegion(cpu_addr, size, [this](ImageId image_id, Image& image) {\n'
         '        if (True(image.flags & ImageFlagBits::CpuModified)) {\n'
         '            return;\n'
         '        }\n'
         '        image.flags |= ImageFlagBits::CpuModified;',
         '    ForEachImageInRegion(cpu_addr, size, [this, cpu_addr, size](ImageId image_id, Image& image) {\n'
         '        ' + VULKAN_CACHE + '\n'
         '            if (Eden::TexturePartial::Write(device_memory, image, image_id.index, cpu_addr, size)) {\n'
         '                return;\n'
         '            }\n'
         '        }\n'
         '        if (True(image.flags & ImageFlagBits::CpuModified)) {\n'
         '            return;\n'
         '        }\n'
         '        image.flags |= ImageFlagBits::CpuModified;'),
        ('    ASSERT(True(image.flags & ImageFlagBits::Tracked));\n'
         '    image.flags &= ~ImageFlagBits::Tracked;',
         '    ASSERT(True(image.flags & ImageFlagBits::Tracked));\n'
         '    ' + VULKAN_CACHE + '\n'
         '        Eden::TexturePartial::End(device_memory, image_id.index);\n'
         '    }\n'
         '    image.flags &= ~ImageFlagBits::Tracked;'),
        ('    if (invalidate) {\n'
         '        image.flags &= ~(ImageFlagBits::CpuModified | ImageFlagBits::GpuModified);',
         '    if (invalidate) {\n'
         '        ' + VULKAN_CACHE + '\n'
         '            Eden::TexturePartial::End(device_memory, image_id.index);\n'
         '        }\n'
         '        image.flags &= ~(ImageFlagBits::CpuModified | ImageFlagBits::GpuModified);'),
        ('    ASSERT_MSG(False(image.flags & ImageFlagBits::Tracked), "Image was not untracked");',
         '    ASSERT_MSG(False(image.flags & ImageFlagBits::Tracked), "Image was not untracked");\n'
         '    ' + VULKAN_CACHE + '\n'
         '        Eden::TexturePartial::images.erase(image_id.index);\n'
         '    }'),
        ('    if (False(image.flags & ImageFlagBits::CpuModified)) {\n'
         '        // Only upload modified images\n'
         '        return;\n'
         '    }\n',
         '    if (False(image.flags & ImageFlagBits::CpuModified)) {\n'
         '        // Only upload modified images\n'
         '        return;\n'
         '    }\n'
         '    ' + VULKAN_CACHE + '\n' + (port.headless / 'texture_partial_refresh.inc').read_text() + '    }\n'),
    ]
    port.adapt('src/video_core/texture_cache/texture_cache.h',
          'vulkan-cache/video_core/texture_cache/texture_cache.h', [
        ('namespace VideoCommon {', '#include "performance.h"\n#include "texture_partial.h"\n#include "image_pages.h"\n#include "astc_policy.h"\n#include "common/scope_exit.h"\nnamespace Vulkan { class TextureCacheRuntime; }\n\nnamespace VideoCommon {'),
        # An ASTC texture kept as BC3 is converted in the background in a busy frame only, and in
        # place on a light screen (headless/astc_policy.h). The frame is counted where the texture
        # cache ends its own.
        ('    if (True(image.flags & ImageFlagBits::AsynchronousDecode)) {\n        QueueAsyncDecode(image, image_id);\n        return;\n    }',
         '    if (True(image.flags & ImageFlagBits::AsynchronousDecode) && ::Eden::AstcPolicy::InBackground()) {\n        QueueAsyncDecode(image, image_id);\n        return;\n    }'),
        ('    TickAsyncDecode();\n    TickAsyncUnswizzle();', '    ::Eden::AstcPolicy::Frame();\n    TickAsyncDecode();\n    TickAsyncUnswizzle();'),
        # Every place an image is registered at is marked before the texture cache can find the
        # image there (headless/image_pages.h): the two inserts below are the only ones.
        ('        auto map_id =\n            slot_map_views.insert(image.gpu_addr, image.cpu_addr, image.guest_size_bytes, image_id);',
         '        ::Eden::ImagePages::Mark(image.cpu_addr, image.guest_size_bytes);\n'
         '        auto map_id =\n            slot_map_views.insert(image.gpu_addr, image.cpu_addr, image.guest_size_bytes, image_id);'),
        ('            auto map_id = slot_map_views.insert(gpu_addr, cpu_addr, size, image_id);',
         '            ::Eden::ImagePages::Mark(cpu_addr, size);\n'
         '            auto map_id = slot_map_views.insert(gpu_addr, cpu_addr, size, image_id);'),
        (download_prefix, download_prefix + (port.headless / 'vulkan_download_batch.inc').read_text() + '\n'),
        (gc_original, gc),
        # RADV reports all Vulkan allocations, not just cached textures. A game's
        # measured ~1.9 GiB working set triggered dirty eviction at the old 1.6 GiB
        # threshold despite a 4 GiB budget. Retain 40% headroom; keep the original
        # critical threshold and minimum 1 GiB spacing. OpenGL remains unchanged.
        ('const s64 min_vacancy_expected = (6 * mem_threshold) / 10;',
         'const s64 min_vacancy_expected =\n            ((std::is_same_v<Runtime, Vulkan::TextureCacheRuntime> ? 4 : 6) * mem_threshold) / 10;'),
    ] + texture_partial + texture_costs)

    # CMake applies the shared ASTC edit to this intermediate before compiling texture_cache_util.cpp.
    port.adapt('src/video_core/texture_cache/util.cpp', 'texture_util.cpp', [
        ('#include <vector>', '#include <cstring>\n#include <vector>\n#include "texture_partial.h"'),
        ('} // namespace VideoCommon', (port.headless / 'texture_rows.inc').read_text() + '\n} // namespace VideoCommon'),
    ])


def buffers(port: Port):
    # The four calls inside bind_geometry and the three inside bind_update. They sit in buffer_cache.h
    # rather than in Configure, and both spend their time in SynchronizeBuffer's page walk over the
    # memory tracker - once for the index buffer, once per enabled vertex buffer, once per per-stage
    # segment, every draw, dirty or not. Which of the seven that is cannot be decided by reading it:
    # the texture-buffer loop looked like the cost of bind and measured 2.8%.
    port.adapt('src/video_core/buffer_cache/buffer_cache.h',
          'vulkan-cache/video_core/buffer_cache/buffer_cache.h', [
        ('#include "video_core/buffer_cache/buffer_cache_base.h"',
         '#include "video_core/buffer_cache/buffer_cache_base.h"\n#include "performance.h"'),
        ('void BufferCache<P>::BindHostGeometryBuffers(bool is_indexed) {',
         'void BufferCache<P>::BindHostGeometryBuffers(bool is_indexed) {\n'
         '    long long since_geo = ::Eden::Performance::MarkStart();'),
        ('    BindHostVertexBuffers();\n'
         '    BindHostTransformFeedbackBuffers();\n'
         '    if (current_draw_indirect) {\n'
         '        BindHostDrawIndirectBuffers();\n'
         '    }\n'
         '}',
         '    ::Eden::Performance::Mark(::Eden::Performance::geo_index, since_geo);\n'
         '    BindHostVertexBuffers();\n'
         '    ::Eden::Performance::Mark(::Eden::Performance::geo_vertex, since_geo);\n'
         '    BindHostTransformFeedbackBuffers();\n'
         '    ::Eden::Performance::Mark(::Eden::Performance::geo_xf, since_geo);\n'
         '    if (current_draw_indirect) {\n'
         '        BindHostDrawIndirectBuffers();\n'
         '    }\n'
         '    ::Eden::Performance::Mark(::Eden::Performance::geo_indirect, since_geo);\n'
         '}'),
        ('void BufferCache<P>::DoUpdateGraphicsBuffers(bool is_indexed) {',
         'void BufferCache<P>::DoUpdateGraphicsBuffers(bool is_indexed) {\n'
         '    long long since_upd = ::Eden::Performance::MarkStart();'),
        ('        UpdateTransformFeedbackBuffers();\n'
         '        for (size_t stage = 0; stage < NUM_STAGES; ++stage) {\n'
         '            UpdateUniformBuffers(stage);\n'
         '            UpdateStorageBuffers(stage);\n'
         '            UpdateTextureBuffers(stage);\n'
         '        }\n'
         '        if (current_draw_indirect) {\n'
         '            UpdateDrawIndirect();\n'
         '        }',
         '        UpdateTransformFeedbackBuffers();\n'
         '        ::Eden::Performance::Mark(::Eden::Performance::upd_state, since_upd);\n'
         '        for (size_t stage = 0; stage < NUM_STAGES; ++stage) {\n'
         '            UpdateUniformBuffers(stage);\n'
         '            UpdateStorageBuffers(stage);\n'
         '            UpdateTextureBuffers(stage);\n'
         '        }\n'
         '        ::Eden::Performance::Mark(::Eden::Performance::upd_stage, since_upd);\n'
         '        if (current_draw_indirect) {\n'
         '            UpdateDrawIndirect();\n'
         '        }\n'
         '        ::Eden::Performance::Mark(::Eden::Performance::upd_indirect, since_upd);'),
    ])
