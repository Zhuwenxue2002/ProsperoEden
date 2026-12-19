# SPDX-License-Identifier: GPL-3.0-or-later
"""GPU submission timing, CPU wait sites and command scheduling."""

import re

from . import Port, replace_once


def gpu_timing(port: Port):
    # Development GPU fault probe (dev_vulkan.h, submit_sync=on): wait for every
    # submission, so the CPU never records against work the GPU has not finished.
    GPU_TIME_HELPERS = r'''
namespace {
// GPU execution time, for the FPS overlay (performance.h, gpu_time_wanted) and for the
// development report (dev_vulkan.h gpu_time): timestamps at the start and end
// of every scheduler command buffer, summed once the GPU has run them and printed every
// 5 s as EDEN_GPU_TIME. Worker thread only.
struct GpuTimeProbe {
    static constexpr u32 SLOTS = 512;
    vk::QueryPool pool;
    PFN_vkCmdWriteTimestamp write{};
    double period_ns{};
    u64 next{}, first_pending{};
    u32 current{};
    u64 busy_ns{}, max_ns{}, submissions{};
    std::chrono::steady_clock::time_point report{};
    bool failed{};
    bool stamped{}; // the command buffer being recorded has its first timestamp
} gpu_time;

bool GpuTimeWanted() {
    return ::Eden::DevVulkan::gpu_time || ::Eden::Performance::gpu_time_wanted.load(std::memory_order_relaxed);
}
void GpuTimeGaveUp() {
    gpu_time.failed = true;
    ::Eden::Performance::gpu_time_failed.store(true, std::memory_order_relaxed);
}

void GpuTimeBegin(const Device& device, vk::CommandBuffer cmdbuf) {
    gpu_time.stamped = false;
    if (!GpuTimeWanted() || gpu_time.failed) return;
    if (!gpu_time.write) {
        const auto& dld = device.GetDispatchLoader();
        gpu_time.write = reinterpret_cast<PFN_vkCmdWriteTimestamp>(
            dld.vkGetDeviceProcAddr(*device.GetLogical(), "vkCmdWriteTimestamp"));
        gpu_time.period_ns = device.GetPhysical().GetProperties().limits.timestampPeriod;
        if (!gpu_time.write || gpu_time.period_ns <= 0) { GpuTimeGaveUp(); return; }
        gpu_time.pool = device.GetLogical().CreateQueryPool({
            .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .queryType = VK_QUERY_TYPE_TIMESTAMP,
            .queryCount = GpuTimeProbe::SLOTS * 2,
            .pipelineStatistics = 0,
        });
        gpu_time.report = std::chrono::steady_clock::now();
    }
    if (gpu_time.next - gpu_time.first_pending >= GpuTimeProbe::SLOTS) {
        GpuTimeGaveUp(); // results stopped arriving; never overwrite a pending slot
        std::printf("EDEN_GPU_TIME failed=ring\n");
        return;
    }
    gpu_time.current = static_cast<u32>(gpu_time.next++ % GpuTimeProbe::SLOTS);
    cmdbuf.ResetQueryPool(*gpu_time.pool, gpu_time.current * 2, 2);
    gpu_time.write(*cmdbuf, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, *gpu_time.pool, gpu_time.current * 2);
    gpu_time.stamped = true;
}

void GpuTimeEnd(vk::CommandBuffer cmdbuf) {
    if (!gpu_time.stamped) return;
    gpu_time.write(*cmdbuf, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, *gpu_time.pool, gpu_time.current * 2 + 1);
}

void GpuTimeCollect(const Device& device) {
    if (gpu_time.failed || !gpu_time.write) return;
    while (gpu_time.first_pending + 1 < gpu_time.next) {
        const u32 slot = static_cast<u32>(gpu_time.first_pending % GpuTimeProbe::SLOTS);
        std::array<u64, 2> stamps{};
        if (device.GetLogical().GetQueryResults(*gpu_time.pool, slot * 2, 2, sizeof(stamps), stamps.data(),
                                               sizeof(u64), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) break;
        const u64 ns = stamps[1] > stamps[0]
                           ? static_cast<u64>(double(stamps[1] - stamps[0]) * gpu_time.period_ns) : 0;
        gpu_time.busy_ns += ns;
        ::Eden::Performance::gpu_time_busy_ns.fetch_add(ns, std::memory_order_relaxed);
        ::Eden::Performance::gpu_time_results.fetch_add(1, std::memory_order_relaxed);
        gpu_time.max_ns = (std::max)(gpu_time.max_ns, ns);
        ++gpu_time.submissions;
        ++gpu_time.first_pending;
    }
    const auto now = std::chrono::steady_clock::now();
    const auto wall = std::chrono::duration_cast<std::chrono::nanoseconds>(now - gpu_time.report).count();
    if (wall >= 5'000'000'000 && ::Eden::DevVulkan::gpu_time) {
        std::printf("EDEN_GPU_TIME wall_ms=%.1f busy_ms=%.1f submissions=%llu max_ms=%.2f\n", wall / 1e6,
                    gpu_time.busy_ns / 1e6, static_cast<unsigned long long>(gpu_time.submissions),
                    gpu_time.max_ns / 1e6);
        gpu_time.busy_ns = gpu_time.max_ns = gpu_time.submissions = 0;
        gpu_time.report = now;
    }
}
} // namespace
'''
    port.adapt('src/video_core/renderer_vulkan/vk_scheduler.cpp', 'vulkan_scheduler.cpp', [
        ('#include <memory>', '#include <memory>\n#include <array>\n#include <atomic>\n#include <chrono>\n#include <cstdio>\n#include "dev_vulkan.h"\n#include "performance.h"'),
        ('namespace Vulkan {\n', 'namespace Vulkan {\n' + GPU_TIME_HELPERS),
        ('        .pInheritanceInfo = nullptr,\n    });\n    current_upload_cmdbuf = vk::CommandBuffer(command_pool->Commit(), device.GetDispatchLoader());',
         '        .pInheritanceInfo = nullptr,\n    });\n    GpuTimeBegin(device, current_cmdbuf);\n'
         '    current_upload_cmdbuf = vk::CommandBuffer(command_pool->Commit(), device.GetDispatchLoader());'),
        ('        upload_cmdbuf.End();\n        cmdbuf.End();\n',
         '        upload_cmdbuf.End();\n        GpuTimeEnd(cmdbuf);\n        cmdbuf.End();\n'),
        ('            vk::Check(result);\n            break;\n        }\n    });\n    chunk->MarkSubmit();',
         '            vk::Check(result);\n            break;\n        }\n        GpuTimeCollect(device);\n    });\n    chunk->MarkSubmit();'),
        ('    const u64 signal_value = SubmitExecution(signal_semaphore, wait_semaphore);\n'
         '    AllocateNewContext();\n    return signal_value;',
         '    const u64 signal_value = SubmitExecution(signal_semaphore, wait_semaphore);\n'
         '    if (::Eden::DevVulkan::sync_submissions) {\n        Wait(signal_value);\n    }\n'
         '    AllocateNewContext();\n    return signal_value;'),
    ])


def wait_sites(port: Port):
    # Scope only the existing synchronous operations; never alter their ordering.
    # Report these caller costs separately from the overlapping API totals.
    # Development GPU fault probes (dev_vulkan.h): multi-range storage buffers are
    # the one path that binds sparse ranges of the console's device memory.
    probes = {
        'vk_multi_range_buffer': [
            ('#include <algorithm>', '#include <algorithm>\n#include <cstdio>\n#include "dev_vulkan.h"\n#include "diagnostics.h"'),
            ('    if (bind_result != VK_SUCCESS) {\n        return SparseBuffer{};\n    }',
             '    if (bind_result != VK_SUCCESS) {\n'
             '        if (::Eden::DevVulkan::trace_pipelines) ::Eden::Report("multirange", "sparse bind failed");\n'
             '        return SparseBuffer{};\n    }'),
            ('    retired.push_back(Retired{',
             '    if (::Eden::DevVulkan::trace_pipelines) {\n'
             '        static unsigned retires = 0;\n'
             '        if (++retires <= 64) {\n'
             '            char text[96];\n'
             '            std::snprintf(text, sizeof(text), "retire #%u sparse=%d tick=%llu", retires,\n'
             '                          int(bool(entry.sparse_handle)), (unsigned long long)scheduler.CurrentTick());\n'
             '            ::Eden::Report("multirange", text);\n'
             '        }\n'
             '    }\n'
             '    retired.push_back(Retired{'),
            ('    entries.emplace(key, std::move(entry));',
             '    if (::Eden::DevVulkan::trace_pipelines) {\n'
             '        static unsigned created = 0;\n'
             '        if (++created <= 256) {\n'
             '            char text[192];\n'
             '            std::snprintf(text, sizeof(text), "new #%u key=%llx total=%llu sources=%zu sparse=%d addr=%llx",\n'
             '                          created, (unsigned long long)key, (unsigned long long)total, sources.size(),\n'
             '                          int(bool(entry.sparse_handle)), (unsigned long long)entry.address);\n'
             '            ::Eden::Report("multirange", text);\n'
             '        }\n'
             '    }\n'
             '    entries.emplace(key, std::move(entry));'),
        ],
        'vk_buffer_cache': [
            ('#include <algorithm>', '#include <algorithm>\n#include "dev_vulkan.h"'),
            ('bool BufferCacheRuntime::BindMultiRangeStorageBuffer(u64 key, bool is_written) {\n',
             'bool BufferCacheRuntime::BindMultiRangeStorageBuffer(u64 key, bool is_written) {\n'
             '    if (::Eden::DevVulkan::disable_multi_range) {\n        return false;\n    }\n'),
        ],
        # With custom border colours off (the console default), report which clamp-to-border
        # samplers ask for a colour the three standard ones cannot give exactly.
        'vk_texture_cache': [
            ('#include <algorithm>', '#include <algorithm>\n#include <cstdio>\n#include "dev_vulkan.h"\n#include "diagnostics.h"'),
            ('    has_custom_border_colors = samples_border && device.IsCustomBorderColorUsable();',
             '    if (::Eden::DevVulkan::trace_pipelines && samples_border) {\n'
             '        static std::vector<std::array<float, 4>> reported;\n'
             '        const auto report = [](const std::array<float, 4>& c, const char* kind) {\n'
             '            if (c == std::array<float, 4>{0, 0, 0, 0} || c == std::array<float, 4>{0, 0, 0, 1} ||\n'
             '                c == std::array<float, 4>{1, 1, 1, 1} || reported.size() >= 32 ||\n'
             '                std::find(reported.begin(), reported.end(), c) != reported.end()) return;\n'
             '            reported.push_back(c);\n'
             '            char text[128];\n'
             '            std::snprintf(text, sizeof(text), "non-standard %s border %g %g %g %g", kind, c[0], c[1],\n'
             '                          c[2], c[3]);\n'
             '            ::Eden::Report("sampler", text);\n'
             '        };\n'
             '        report(border_color, "linear");\n'
             '        if (tsc.srgb_conversion) report(srgb_border_color, "srgb");\n'
             '    }\n'
             '    has_custom_border_colors = samples_border && device.IsCustomBorderColorUsable();'),
        ],
    }
    for name, index, expected in (
        ('vk_fence_manager', 6, 1), ('vk_buffer_cache', 7, 3),
        ('vk_texture_cache', 8, 2), ('vk_swapchain', 9, 6),
        ('vk_descriptor_buffer', 10, 2), ('vk_multi_range_buffer', 11, 1),
        # 8caacfe removed the ASTC decode's scheduler.Finish(); keep the check so a wait that comes
        # back in this file fails the configure instead of being timed as if it were the old one.
        ('vk_compute_pass', 12, 0),
    ):
        relative = f'src/video_core/renderer_vulkan/{name}.cpp'
        destination = 'vulkan_swapchain.cpp' if name == 'vk_swapchain' else name + '_cost.cpp'
        # Preserve the earlier swapchain error-recovery adaptation.
        path = port.output / destination
        text = path.read_text() if name == 'vk_swapchain' else (port.source / relative).read_text()
        pattern = r'(?m)^( +)(scheduler\.(?:Wait|Finish)\([^\n]*\);)$'
        matches = list(re.finditer(pattern, text))
        if len(matches) != expected:
            raise RuntimeError(f'Wait-site anchors changed: {name}: {len(matches)} != {expected}')
        if not matches:
            # Nothing to time in this file: compile upstream's copy instead of generating one.
            continue
        text = re.sub(pattern, lambda m: m[1] + '{ auto timer = Eden::Performance::VulkanTimer('
                      + str(index) + '); ' + m[2] + ' }', text)
        text = replace_once(text, probes.get(name, []), f'Probe anchor changed: {name}')
        text = '#include "performance.h"\n' + text
        port.write(destination, text)


def dispatch(port: Port):
    # Split the dispatch into its three phases (Tegra::Control::Scheduler::Push): the channel lock,
    # queueing the submit list, and executing the guest's methods. The dispatch timer wraps the whole
    # call from gpu_thread.cpp, so these say which of the three it is spent in.
    port.adapt('src/video_core/control/scheduler.cpp', 'control_scheduler.cpp', [
        ('#include <memory>', '#include <memory>\n#include "performance.h"'),
        ('        std::unique_lock lk(scheduling_guard);\n'
         '        auto it = channels.find(channel);\n'
         '        ASSERT(it != channels.end());\n'
         '        channel_state = it->second;\n'
         '        gpu.BindChannel(channel_state->bind_id);\n'
         '    }\n'
         '    // Process commands outside the lock to reduce contention.\n'
         '    // Multiple channels can prepare their commands in parallel.\n'
         '    channel_state->payload->dma_pusher.Push(std::move(entries));\n'
         '    channel_state->payload->dma_pusher.DispatchCalls();',
         '        const ::Eden::Performance::Timer sched_lock_timer(::Eden::Performance::gpu_sched_lock);\n'
         '        std::unique_lock lk(scheduling_guard);\n'
         '        auto it = channels.find(channel);\n'
         '        ASSERT(it != channels.end());\n'
         '        channel_state = it->second;\n'
         '        gpu.BindChannel(channel_state->bind_id);\n'
         '    }\n'
         '    // Process commands outside the lock to reduce contention.\n'
         '    // Multiple channels can prepare their commands in parallel.\n'
         '    {\n'
         '        const ::Eden::Performance::Timer dma_push_timer(::Eden::Performance::gpu_dma_push);\n'
         '        channel_state->payload->dma_pusher.Push(std::move(entries));\n'
         '    }\n'
         '    {\n'
         '        const ::Eden::Performance::Timer dma_dispatch_timer(::Eden::Performance::gpu_dma_dispatch);\n'
         '        channel_state->payload->dma_pusher.DispatchCalls();\n'
         '    }'),
    ])
