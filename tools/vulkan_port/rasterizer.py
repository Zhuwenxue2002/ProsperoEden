# SPDX-License-Identifier: GPL-3.0-or-later
"""Vulkan draw, dispatch and conditional rendering."""

from . import Port


def commands(port: Port):
    port.adapt('src/video_core/renderer_vulkan/vk_rasterizer.cpp', 'vulkan_rasterizer.cpp', [
        # Compute synchronization (dev_vulkan.h compute_barriers): indirect
        # dispatches returned before the pre-dispatch barrier, and no barrier made a dispatch's
        # writes visible to later indirect arguments, vertex/index fetch, shaders or copies.
        ('void RasterizerVulkan::DispatchCompute() {',
         """namespace {
constexpr VkMemoryBarrier COMPUTE_WRITE_BARRIER{
    .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
    .pNext = nullptr,
    .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
    .dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_INDEX_READ_BIT |
                     VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT |
                     VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                     VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
};
constexpr VkMemoryBarrier COMPUTE_INPUT_BARRIER{
    .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
    .pNext = nullptr,
    .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
    .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT,
};
constexpr VkPipelineStageFlags COMPUTE_CONSUMER_STAGES =
    VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
    VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
    VK_PIPELINE_STAGE_TRANSFER_BIT;
} // namespace

void RasterizerVulkan::DispatchCompute() {"""),
        ('        scheduler.RequestOutsideRenderPassOperationContext();\n        scheduler.Record([pipeline, indirect_buffer = buffer->Handle(),',
         """        scheduler.RequestOutsideRenderPassOperationContext();
        if (::Eden::DevVulkan::compute_barriers) {
            scheduler.Record([](vk::CommandBuffer cmdbuf) {
                cmdbuf.PipelineBarrier(vk::PIPELINE_STAGE_GRAPHICS_COMPUTE_TRANSFER,
                                       VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                                       0, COMPUTE_INPUT_BARRIER);
            });
        }
        scheduler.Record([pipeline, indirect_buffer = buffer->Handle(),"""),
        ('            cmdbuf.DispatchIndirect(indirect_buffer, indirect_offset);\n',
         """            cmdbuf.DispatchIndirect(indirect_buffer, indirect_offset);
            if (::Eden::DevVulkan::compute_barriers)
                cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, COMPUTE_CONSUMER_STAGES, 0,
                                       COMPUTE_WRITE_BARRIER);
"""),
        ('        cmdbuf.Dispatch(dim[0], dim[1], dim[2]);\n',
         """        cmdbuf.Dispatch(dim[0], dim[1], dim[2]);
        if (::Eden::DevVulkan::compute_barriers)
            cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, COMPUTE_CONSUMER_STAGES, 0,
                                   COMPUTE_WRITE_BARRIER);
"""),
        # CounterEnable below starts a query immediately. A deferred clear has no
        # active pass yet, so later realization would end that query in a different
        # render-pass scope (VUID-vkCmdEndQuery-None-07007). Keep the immediate path
        # when the guest enables occlusion counting.
        ('const bool can_defer_clear = ENABLE_DEFERRED_CLEAR &&',
         'const bool can_defer_clear = ENABLE_DEFERRED_CLEAR && !regs.zpass_pixel_count_enable &&'),
        ('#include <algorithm>', '#include <algorithm>\n#include "performance.h"'),
        # Guest threads take the cache locks here (tracked-page writes, flush-area reads).
        ('bool RasterizerVulkan::OnCPUWrite(DAddr addr, u64 size) {',
         'bool RasterizerVulkan::OnCPUWrite(DAddr addr, u64 size) {\n    ::Eden::Performance::Timer guest_write_timer(::Eden::Performance::guest_cpu_write);'),
        ('VideoCore::RasterizerDownloadArea RasterizerVulkan::GetFlushArea(DAddr addr, u64 size) {',
         'VideoCore::RasterizerDownloadArea RasterizerVulkan::GetFlushArea(DAddr addr, u64 size) {\n    ::Eden::Performance::Timer guest_read_timer(::Eden::Performance::guest_cpu_read);\n'
         # A read of memory no image was ever registered in: the texture cache would find none and
         # change nothing, so its lock (held by the GPU thread through every draw) is not taken
         # (headless/image_pages.h).
         '    if (::Eden::ImagePages::NeverHeld(addr, size)) {\n'
         '        return VideoCore::RasterizerDownloadArea{\n'
         '            .start_address = Common::AlignDown(addr, Core::DEVICE_PAGESIZE),\n'
         '            .end_address = Common::AlignUp(addr + size, Core::DEVICE_PAGESIZE),\n'
         '            .preemtive = true,\n'
         '        };\n'
         '    }'),
        # ... and wait for those locks spinning briefly before sleeping (performance.h GuestCacheLock).
        ('        std::scoped_lock lock{texture_cache.mutex};\n        auto area = texture_cache.GetFlushArea(addr, size);',
         '        ::Eden::Performance::GuestCacheLock(texture_cache.mutex);\n'
         '        std::lock_guard lock{texture_cache.mutex, std::adopt_lock};\n        auto area = texture_cache.GetFlushArea(addr, size);'),
        ('        std::scoped_lock lock{buffer_cache.mutex};\n        if (buffer_cache.OnCPUWrite(addr, size)) {',
         '        ::Eden::Performance::GuestCacheLock(buffer_cache.mutex);\n'
         '        std::lock_guard lock{buffer_cache.mutex, std::adopt_lock};\n        if (buffer_cache.OnCPUWrite(addr, size)) {'),
        ('        std::scoped_lock lock{texture_cache.mutex};\n        texture_cache.WriteMemory(addr, size);\n    }\n    pipeline_cache.InvalidateRegion(addr, size);',
         '        ::Eden::Performance::GuestCacheLock(texture_cache.mutex);\n'
         '        std::lock_guard lock{texture_cache.mutex, std::adopt_lock};\n        texture_cache.WriteMemory(addr, size);\n    }\n    pipeline_cache.InvalidateRegion(addr, size);'),
        # The upstream code has an __ANDROID__ ifdef for DRAWS_TO_DISPATCH (512 vs 4096) and
        # CHECK_MASK (3 vs 7). Neither branch applies: replace the whole block. 512 draws per
        # command buffer submission: 4,096 exceeds the PS5 GPU watchdog timeout in shader-heavy
        # scenes (VK_ERROR_DEVICE_LOST in one game's cities). CHECK_MASK is the configurable
        # dispatch interval (dev-settings dispatch_draws=N); default 64 draws between hand-offs.
        ('#ifdef __ANDROID__\n    static constexpr u32 DRAWS_TO_DISPATCH = 512;\n    static constexpr u32 CHECK_MASK = 3;\n#else\n    static constexpr u32 DRAWS_TO_DISPATCH = 4096;\n    static constexpr u32 CHECK_MASK = 7;\n#endif // __ANDROID__\n\n    static_assert(DRAWS_TO_DISPATCH % (CHECK_MASK + 1) == 0);\n',
         '    static constexpr u32 DRAWS_TO_DISPATCH = 512;\n    const u32 CHECK_MASK = ::Eden::Performance::dispatch_mask.load(std::memory_order_relaxed);\n    recorded_tick = scheduler.CurrentTick();\n\n'),
        # A guest fence with something to wait for submits twice in a row: its own Flush
        # (InnerFence::Queue, vk_fence_manager.cpp), then the fence manager's FlushCommands, which
        # asks only whether a draw was counted since the counter was last cleared - and a fence's
        # Flush does not clear it. The second submission holds nothing: a quarter of a millisecond
        # of the worker thread in the driver, and a large open-world game makes seven of them a
        # frame (24 submissions a frame, 7 of them empty). FlushCommands now submits only when
        # nothing has been submitted since the last draw was recorded (FlushWork notes the
        # scheduler's tick at every draw, clear and dispatch).
        ('void RasterizerVulkan::FlushCommands() {\n    if (draw_counter == 0) {\n        return;\n    }\n    draw_counter = 0;\n    scheduler.Flush();\n}',
         'namespace {\n// The scheduler\'s tick when the last draw, clear or dispatch was recorded (GPU thread).\nu64 recorded_tick = 0;\n} // namespace\n\nvoid RasterizerVulkan::FlushCommands() {\n    if (draw_counter == 0) {\n        return;\n    }\n    draw_counter = 0;\n    if (scheduler.CurrentTick() != recorded_tick) {\n        return; // a submission has taken every draw already\n    }\n    scheduler.Flush();\n}'),
        # Where the ~4 us a draw spends goes: six phases under one running clock, each Mark taking the
        # gap since the previous one so they do not overlap. The Timer still wraps the whole function,
        # so a draw that returns early is charged for its unmarked tail and the sum of the six falls
        # short by that amount plus two clock reads per phase. control/scheduler.cpp aside, this is the
        # only place the dispatch's time can be spent - so its six numbers should add up to it.
        ('''    FlushWork();
    gpu_memory->FlushCaching();

    GraphicsPipeline* const pipeline{pipeline_cache.CurrentGraphicsPipeline()};
    if (!pipeline) {
        return;
    }
    std::scoped_lock lock{buffer_cache.mutex, texture_cache.mutex};
    // update engine as channel may be different.
    pipeline->SetEngine(maxwell3d, gpu_memory);
    attribute_handle_pipeline = nullptr;
    attribute_handle_runs.clear();
    if (split_attribute_handles && pipeline->UsesAttributeHandle()) {
        CollectAttributeHandleRuns(is_indexed);
        if (!attribute_handle_runs.empty()) {
            attribute_handle_pipeline = pipeline;
            pipeline->SetAttributeHandle(attribute_handle_runs.front().handle);
        }
    }
    if (!pipeline->Configure(is_indexed))
        return;

    UpdateDynamicStates();

    query_cache.NotifySegment(true);
    HandleTransformFeedback();
    query_cache.CounterEnable(VideoCommon::QueryType::ZPassPixelCount64, maxwell3d->regs.zpass_pixel_count_enable);
    draw_func();''',
         '''    const ::Eden::Performance::Timer rasterizer_draw_timer(::Eden::Performance::rasterizer_draw);
    auto phase = ::Eden::Performance::MarkStart();
    FlushWork();
    gpu_memory->FlushCaching();
    ::Eden::Performance::Mark(::Eden::Performance::draw_flush, phase);

    GraphicsPipeline* const pipeline{pipeline_cache.CurrentGraphicsPipeline()};
    ::Eden::Performance::Mark(::Eden::Performance::draw_pipeline, phase);
    if (!pipeline) {
        return;
    }
    std::scoped_lock lock{buffer_cache.mutex, texture_cache.mutex};
    // update engine as channel may be different.
    pipeline->SetEngine(maxwell3d, gpu_memory);
    attribute_handle_pipeline = nullptr;
    attribute_handle_runs.clear();
    if (split_attribute_handles && pipeline->UsesAttributeHandle()) {
        CollectAttributeHandleRuns(is_indexed);
        if (!attribute_handle_runs.empty()) {
            attribute_handle_pipeline = pipeline;
            pipeline->SetAttributeHandle(attribute_handle_runs.front().handle);
        }
    }
    if (!pipeline->Configure(is_indexed))
        return;
    ::Eden::Performance::Mark(::Eden::Performance::draw_config, phase);

    UpdateDynamicStates();

    query_cache.NotifySegment(true);
    HandleTransformFeedback();
    query_cache.CounterEnable(VideoCommon::QueryType::ZPassPixelCount64, maxwell3d->regs.zpass_pixel_count_enable);
    ::Eden::Performance::Mark(::Eden::Performance::draw_state, phase);
    draw_func();
    ::Eden::Performance::Mark(::Eden::Performance::draw_record, phase);'''),
        # Development: where OnCPUWrite spends its time (performance.h CpuWriteDetail).
        ("""    DEBUG_ASSERT(addr != 0 || size != 0);
    {
        ::Eden::Performance::GuestCacheLock(buffer_cache.mutex);
        std::lock_guard lock{buffer_cache.mutex, std::adopt_lock};
        if (buffer_cache.OnCPUWrite(addr, size)) {
            return true;
        }
    }
    {
        ::Eden::Performance::GuestCacheLock(texture_cache.mutex);
        std::lock_guard lock{texture_cache.mutex, std::adopt_lock};
        texture_cache.WriteMemory(addr, size);
    }
    pipeline_cache.InvalidateRegion(addr, size);
    return false;
""",
         """    DEBUG_ASSERT(addr != 0 || size != 0);
    // A write to the page this core's last queued write covers joins it (performance.h DeferWrite).
    if (::Eden::Performance::cpu_write_defer.load(std::memory_order_relaxed) &&
        ::Eden::Performance::ExtendDeferredWrite(addr, size, ::Eden::Performance::cpu_write_core)) {
        return false;
    }
    // Under the buffer cache lock: mark the buffer pages after this write CPU-modified as their own
    // first writes would (performance.h cpu_write_ahead), up to a page no buffer covers or one the
    // GPU modified.
    const auto write_ahead = [this](DAddr written, u64 written_size) {
        const unsigned pages = ::Eden::Performance::cpu_write_ahead.load(std::memory_order_relaxed);
        unsigned marked = 0;
        DAddr page = Common::AlignDown(written + written_size - 1, Core::DEVICE_PAGESIZE) + Core::DEVICE_PAGESIZE;
        for (; marked < pages; ++marked, page += Core::DEVICE_PAGESIZE)
            if (!buffer_cache.IsRegionRegistered(page, Core::DEVICE_PAGESIZE) ||
                buffer_cache.OnCPUWrite(page, Core::DEVICE_PAGESIZE))
                break;
        return marked;
    };
    if (::Eden::Performance::cpu_write_detail.load(std::memory_order_relaxed)) [[unlikely]] {
        using Detail = ::Eden::Performance::CpuWriteDetail;
        Detail& stats = ::Eden::Performance::cpu_write_stats[::Eden::Performance::cpu_write_core & 3];
        long long mark = ::Eden::Performance::NowNs();
        const auto lap = [&](std::atomic<unsigned long long> Detail::*total) {
            const long long now = ::Eden::Performance::NowNs();
            (stats.*total).fetch_add(static_cast<unsigned long long>(now - mark), std::memory_order_relaxed);
            mark = now;
        };
        {
            ::Eden::Performance::GuestCacheLock(buffer_cache.mutex);
            std::lock_guard lock{buffer_cache.mutex, std::adopt_lock};
            lap(&Detail::buffer_wait_ns);
            const bool registered = buffer_cache.IsRegionRegistered(addr, size);
            const bool gpu_modified = buffer_cache.OnCPUWrite(addr, size);
            lap(&Detail::buffer_ns);
            (!registered ? stats.unregistered : gpu_modified ? stats.gpu_modified : stats.cpu_modified)
                .fetch_add(1, std::memory_order_relaxed);
            if (gpu_modified) {
                return true;
            }
            if (registered)
                stats.ahead_pages.fetch_add(write_ahead(addr, size), std::memory_order_relaxed);
            lap(&Detail::buffer_ns);
        }
        {
            ::Eden::Performance::GuestCacheLock(texture_cache.mutex);
            std::lock_guard lock{texture_cache.mutex, std::adopt_lock};
            lap(&Detail::texture_wait_ns);
            texture_cache.WriteMemory(addr, size);
            lap(&Detail::texture_ns);
        }
        pipeline_cache.InvalidateRegion(addr, size);
        lap(&Detail::shader_ns);
        return false;
    }
    {
        ::Eden::Performance::GuestCacheLock(buffer_cache.mutex);
        std::lock_guard lock{buffer_cache.mutex, std::adopt_lock};
        if (buffer_cache.OnCPUWrite(addr, size)) {
            return true;
        }
        write_ahead(addr, size);
    }
    {
        ::Eden::Performance::GuestCacheLock(texture_cache.mutex);
        std::lock_guard lock{texture_cache.mutex, std::adopt_lock};
        texture_cache.WriteMemory(addr, size);
    }
    pipeline_cache.InvalidateRegion(addr, size);
    return false;
"""),
        # A forced release blocks the GPU thread until the fence thread has retired
        # every older fence. Time only that producer-side drain.
        ('    fence_manager.WaitPendingFences(force);',
         '''    if (force) {
        ::Eden::Performance::Timer drain_timer(::Eden::Performance::gpu_fence_drain, 0, true);
        fence_manager.WaitPendingFences(force);
    } else {
        fence_manager.WaitPendingFences(force);
    }'''),
        # UpdateDynamicStates asked the cache for the current pipeline a second time
        # per draw, recomputing the same fixed-state key. Reuse PrepareDraw's result;
        # other callers keep the original lookup.
        ('template <typename Func>\nvoid RasterizerVulkan::PrepareDraw(bool is_indexed, Func&& draw_func) {',
         '''namespace {
// GPU thread only: the pipeline PrepareDraw refreshed for the draw in progress.
GraphicsPipeline* prepared_pipeline = nullptr;
} // namespace

template <typename Func>
void RasterizerVulkan::PrepareDraw(bool is_indexed, Func&& draw_func) {'''),
        ('    std::scoped_lock lock{buffer_cache.mutex, texture_cache.mutex};\n    // update engine as channel may be different.',
         '''    ::Eden::Performance::YieldToGuests();  // a guest thread asleep on a cache lock goes first
    ::Eden::AstcPolicy::Draw();
    std::scoped_lock lock{buffer_cache.mutex, texture_cache.mutex};
    // The wait for both cache locks ends here; the handle collection below is draw work.
    ::Eden::Performance::Mark(::Eden::Performance::draw_lock_wait, phase);
    prepared_pipeline = pipeline;
    SCOPE_EXIT {
        prepared_pipeline = nullptr;
    };
    // update engine as channel may be different.'''),
        ('        if (auto* gp = pipeline_cache.CurrentGraphicsPipeline(); gp && gp->HasDynamicVertexInput()) {',
         '        if (auto* gp = prepared_pipeline ? prepared_pipeline : pipeline_cache.CurrentGraphicsPipeline();\n            gp && gp->HasDynamicVertexInput()) {'),
        # Development GPU fault probe (dev_vulkan.h, pipeline_trace=on): once the runner
        # creates /app0/sync-draws.txt, report every draw/dispatch to klog and wait for the
        # GPU, so the last report before a fatal GPU fault names the operation.
        ('#include "performance.h"', '#include "performance.h"\n#include "dev_vulkan.h"\n#include "diagnostics.h"\n#include "image_pages.h"\n#include "astc_policy.h"\n#include <filesystem>'),
        ('GraphicsPipeline* prepared_pipeline = nullptr;',
         'GraphicsPipeline* prepared_pipeline = nullptr;\n'
         '// The pipeline of the last prepared draw, for the development fault probe.\n'
         'GraphicsPipeline* probe_pipeline = nullptr;\n'
         'bool SyncProbeActive() {\n'
         '    static unsigned poll = 0;\n'
         '    static bool active = false;\n'
         '    if (!active && ::Eden::DevVulkan::trace_pipelines && (++poll & 255) == 0)\n'
         '        active = std::filesystem::exists("/app0/sync-draws.txt");\n'
         '    return active;\n'
         '}\n'
         'void SyncProbe(Scheduler& scheduler, const char* kind, const void* pipeline) {\n'
         '    if (!SyncProbeActive()) return;\n'
         '    static unsigned long long sequence = 0;\n'
         '    char text[96];\n'
         '    std::snprintf(text, sizeof(text), "%s #%llu p=%p", kind, ++sequence, pipeline);\n'
         '    ::Eden::Report("sync", text);\n'
         '    scheduler.Finish();\n'
         '}'),
        ('    prepared_pipeline = pipeline;\n', '    prepared_pipeline = pipeline;\n    probe_pipeline = pipeline;\n'),
        # Development: how long draw preparation holds the cache locks guest writes wait for.
        ('    probe_pipeline = pipeline;\n',
         '    probe_pipeline = pipeline;\n'
         '    const long long hold_start = ::Eden::Performance::cpu_write_detail.load(std::memory_order_relaxed)\n'
         '        ? ::Eden::Performance::NowNs() : 0;\n'
         '    SCOPE_EXIT {\n'
         '        if (hold_start != 0) ::Eden::Performance::AddSince(::Eden::Performance::draw_cache_hold, hold_start);\n'
         '    };\n'),
        ('        }\n    });\n}\n\nvoid RasterizerVulkan::DrawIndirect() {',
         '        }\n    });\n    SyncProbe(scheduler, "draw", probe_pipeline);\n}\n\nvoid RasterizerVulkan::DrawIndirect() {'),
        ('void RasterizerVulkan::DrawTexture() {', 'void RasterizerVulkan::DrawTexture() {\n    SCOPE_EXIT { SyncProbe(scheduler, "draw_texture", nullptr); };'),
        ('void RasterizerVulkan::Clear(u32 layer_count) {', 'void RasterizerVulkan::Clear(u32 layer_count) {\n    SCOPE_EXIT { SyncProbe(scheduler, "clear", nullptr); };'),
        ('    ComputePipeline* const pipeline{pipeline_cache.CurrentComputePipeline()};\n    if (!pipeline) {\n        return;\n    }',
         '    ComputePipeline* const pipeline{pipeline_cache.CurrentComputePipeline()};\n    if (!pipeline) {\n        return;\n    }\n'
         '    SCOPE_EXIT { SyncProbe(scheduler, "dispatch", pipeline); };'),
        # Guest writes while the GPU thread holds a cache lock are queued instead of waiting
        # (performance.h cpu_write_defer); the GPU thread runs them before its next draw.
        ('''    {
        ::Eden::Performance::GuestCacheLock(buffer_cache.mutex);
        std::lock_guard lock{buffer_cache.mutex, std::adopt_lock};
        if (buffer_cache.OnCPUWrite(addr, size)) {
            return true;
        }
        write_ahead(addr, size);
    }
    {
        ::Eden::Performance::GuestCacheLock(texture_cache.mutex);
        std::lock_guard lock{texture_cache.mutex, std::adopt_lock};
        texture_cache.WriteMemory(addr, size);
    }
''',
         '''    {
        if (!::Eden::Performance::GuestCacheLockOrDefer(buffer_cache.mutex)) {
            ::Eden::Performance::DeferWrite(addr, size, ::Eden::Performance::cpu_write_core);
            return false;
        }
        std::lock_guard lock{buffer_cache.mutex, std::adopt_lock};
        if (buffer_cache.OnCPUWrite(addr, size)) {
            return true;
        }
        write_ahead(addr, size);
    }
    {
        if (!::Eden::Performance::GuestCacheLockOrDefer(texture_cache.mutex)) {
            ::Eden::Performance::DeferWrite(addr, size, ::Eden::Performance::cpu_write_core);
            return false;
        }
        std::lock_guard lock{texture_cache.mutex, std::adopt_lock};
        texture_cache.WriteMemory(addr, size);
    }
'''),
        ('''            ::Eden::Performance::GuestCacheLock(buffer_cache.mutex);
            std::lock_guard lock{buffer_cache.mutex, std::adopt_lock};
            lap(&Detail::buffer_wait_ns);
''',
         '''            if (!::Eden::Performance::GuestCacheLockOrDefer(buffer_cache.mutex)) {
                lap(&Detail::buffer_wait_ns);
                ::Eden::Performance::DeferWrite(addr, size, ::Eden::Performance::cpu_write_core);
                return false;
            }
            std::lock_guard lock{buffer_cache.mutex, std::adopt_lock};
            lap(&Detail::buffer_wait_ns);
'''),
        ('''            ::Eden::Performance::GuestCacheLock(texture_cache.mutex);
            std::lock_guard lock{texture_cache.mutex, std::adopt_lock};
            lap(&Detail::texture_wait_ns);
''',
         '''            if (!::Eden::Performance::GuestCacheLockOrDefer(texture_cache.mutex)) {
                lap(&Detail::texture_wait_ns);
                ::Eden::Performance::DeferWrite(addr, size, ::Eden::Performance::cpu_write_core);
                return false;
            }
            std::lock_guard lock{texture_cache.mutex, std::adopt_lock};
            lap(&Detail::texture_wait_ns);
'''),
        # Guest reads may skip the download check while the texture cache lock is held (cpu_read_skip).
        ('''        ::Eden::Performance::GuestCacheLock(texture_cache.mutex);
        std::lock_guard lock{texture_cache.mutex, std::adopt_lock};
        auto area = texture_cache.GetFlushArea(addr, size);''',
         '''        if (::Eden::Performance::cpu_read_skip.load(std::memory_order_relaxed)) {
            if (!texture_cache.mutex.try_lock()) {
                ::Eden::Performance::cpu_read_skipped.fetch_add(1, std::memory_order_relaxed);
                // Empty: HandleRasterizerDownload does not remember it, so the next read checks again.
                return VideoCore::RasterizerDownloadArea{.start_address = addr, .end_address = addr, .preemtive = true};
            }
        } else {
            ::Eden::Performance::GuestCacheLock(texture_cache.mutex);
        }
        std::lock_guard lock{texture_cache.mutex, std::adopt_lock};
        auto area = texture_cache.GetFlushArea(addr, size);'''),
        ('        if (hold_start != 0) ::Eden::Performance::AddSince(::Eden::Performance::draw_cache_hold, hold_start);\n',
         '        if (hold_start != 0) ::Eden::Performance::AddHold(hold_start);\n'),
        # Dynamic vertex input: a stream with instancing on and frequency 0 advances per vertex, as the
        # pipeline's static vertex input (binding_divisors) and OpenGL's divisor 0 take it. Here it was
        # an instance-rate binding with divisor 0, every vertex reading element 0: geometry collapsed
        # (objects vanishing for a frame, a whole scene drawn as one flat colour).
        ('        const bool is_instanced{regs.vertex_stream_instances.IsInstancingEnabled(binding)};\n',
         '        const bool is_instanced{regs.vertex_stream_instances.IsInstancingEnabled(binding) &&\n'
         '                                input_binding.frequency != 0};\n'),
    ])


def query_cache(port: Port):
    # Host conditional rendering (VK_EXT_conditional_rendering, dev_vulkan.h hcr_mode): count each
    # decision (EDEN_DEV_GUEST cond= slots 13-19); hcr=exact sends the conditions Eden would draw
    # unconditionally, or predicate from a pending host query, to the exact CPU evaluation;
    # hcr=cpu evaluates every condition on the CPU and predicates from constant 0/1 buffers.
    port.adapt('src/video_core/renderer_vulkan/vk_query_cache.cpp', 'vulkan_query_cache.cpp', [
        ('#include "video_core/vulkan_common/vulkan_wrapper.h"\n',
         '#include "video_core/vulkan_common/vulkan_wrapper.h"\n#include "dev_vulkan.h"\n#include "performance.h"\n'),
        ('    vk::Buffer hcr_resolve_buffer;\n',
         '    vk::Buffer hcr_resolve_buffer;\n    vk::Buffer hcr_constant_buffer; // hcr=cpu: predicates 0 and 1\n'),
        ('        hcr_resolve_buffer = memory_allocator.CreateBuffer(buffer_ci, MemoryUsage::DeviceLocal);\n    }\n',
         '''        hcr_resolve_buffer = memory_allocator.CreateBuffer(buffer_ci, MemoryUsage::DeviceLocal);
        if (device.IsExtConditionalRendering() && ::Eden::DevVulkan::hcr_mode == 2) {
            VkBufferCreateInfo constant_ci = buffer_ci;
            constant_ci.size = 2 * sizeof(u32);
            constant_ci.usage = VK_BUFFER_USAGE_CONDITIONAL_RENDERING_BIT_EXT;
            hcr_constant_buffer = memory_allocator.CreateBuffer(constant_ci, MemoryUsage::Upload);
            const u32 predicates[2]{0, 1};
            std::memcpy(hcr_constant_buffer.Mapped().data(), predicates, sizeof(predicates));
            hcr_constant_buffer.Flush();
        }
    }
'''),
        ('''bool QueryCacheRuntime::HostConditionalRenderingCompareValue(VideoCommon::LookupData object_1,
                                                             [[maybe_unused]] bool qc_dirty) {
    if (!impl->device.IsExtConditionalRendering()) {
        return false;
    }
    HostConditionalRenderingCompareBCImpl(object_1.address, true, true);
    return true;
}''',
         '''namespace {
// hcr=cpu: Maxwell3D::ProcessQueryCondition's exact evaluation (the read flushes pending GPU
// results), then the driver predicates the draws from a constant buffer. kind: 0 Conditional,
// 1 IfEqual, 2 IfNotEqual.
bool HostConditionalRenderingOnCpu(QueryCacheRuntime& runtime, QueryCacheRuntimeImpl& impl, DAddr address,
                                   unsigned kind) {
    if (address == 0 || !impl.hcr_constant_buffer) {
        ::Eden::Performance::CountCondition(13);
        runtime.EndHostConditionalRendering();
        return false;
    }
    u32 compare[6]{};
    impl.device_memory.ReadBlock(address, compare, sizeof(compare));
    const bool equal = compare[0] == compare[4] && compare[1] == compare[5];
    const bool execute = kind == 0 ? compare[0] != 0 && compare[1] != 0 : (kind == 1 ? equal : !equal);
    ::Eden::Performance::CountCondition(execute ? 17 : 18);
    const bool was_running = impl.is_hcr_running;
    if (was_running) {
        runtime.PauseHostConditionalRendering();
    }
    impl.hcr_setup.buffer = *impl.hcr_constant_buffer;
    impl.hcr_setup.offset = execute ? sizeof(u32) : 0;
    impl.hcr_setup.flags = 0;
    impl.hcr_is_set = true;
    impl.is_hcr_running = false;
    if (was_running) {
        runtime.ResumeHostConditionalRendering();
    }
    return true;
}
} // namespace

bool QueryCacheRuntime::HostConditionalRenderingCompareValue(VideoCommon::LookupData object_1,
                                                             [[maybe_unused]] bool qc_dirty) {
    if (!impl->device.IsExtConditionalRendering()) {
        return false;
    }
    if (::Eden::DevVulkan::hcr_mode == 2) {
        return HostConditionalRenderingOnCpu(*this, *impl, object_1.address, 0);
    }
    if (::Eden::DevVulkan::hcr_mode == 1 && qc_dirty) {
        ::Eden::Performance::CountCondition(19);
        EndHostConditionalRendering();
        return false;
    }
    ::Eden::Performance::CountCondition(16);
    HostConditionalRenderingCompareBCImpl(object_1.address, true, true);
    return true;
}'''),
        ('''    if (!impl->device.IsExtConditionalRendering()) {
        return false;
    }

    const auto check_in_bc = [&](DAddr address) {''',
         '''    if (!impl->device.IsExtConditionalRendering()) {
        return false;
    }
    if (::Eden::DevVulkan::hcr_mode == 2) {
        return HostConditionalRenderingOnCpu(*this, *impl, object_1.address, equal_check ? 1 : 2);
    }

    const auto check_in_bc = [&](DAddr address) {'''),
        ('''    if (!is_in_ac[0] && !is_in_ac[1]) {
        EndHostConditionalRendering();
        return false;
    }

    if (!qc_dirty && !is_in_bc[0] && !is_in_bc[1]) {
        EndHostConditionalRendering();
        return false;
    }
''',
         '''    if (!is_in_ac[0] && !is_in_ac[1]) {
        ::Eden::Performance::CountCondition(13);
        EndHostConditionalRendering();
        return false;
    }

    if (!qc_dirty && !is_in_bc[0] && !is_in_bc[1]) {
        ::Eden::Performance::CountCondition(13);
        EndHostConditionalRendering();
        return false;
    }
    // hcr=exact: a pending host query is not in any buffer yet; the CPU evaluation waits for it.
    if (::Eden::DevVulkan::hcr_mode == 1 && qc_dirty) {
        ::Eden::Performance::CountCondition(19);
        EndHostConditionalRendering();
        return false;
    }
'''),
        ('''            HostConditionalRenderingCompareValueImpl(*objects[j], equal_check);
            return true;''',
         '''            ::Eden::Performance::CountCondition(15);
            HostConditionalRenderingCompareValueImpl(*objects[j], equal_check);
            return true;'''),
        ('''    if (!is_gpu_high) {
        EndHostConditionalRendering();
        return true;
    }

    if (!is_in_bc[0] && !is_in_bc[1]) {
        EndHostConditionalRendering();
        return true;
    }
    HostConditionalRenderingCompareBCImpl(object_1.address, equal_check);''',
         '''    // Eden draws these unconditionally; hcr=exact evaluates them on the CPU instead.
    if (!is_gpu_high || (!is_in_bc[0] && !is_in_bc[1])) {
        ::Eden::Performance::CountCondition(14);
        EndHostConditionalRendering();
        return ::Eden::DevVulkan::hcr_mode != 1;
    }
    ::Eden::Performance::CountCondition(16);
    HostConditionalRenderingCompareBCImpl(object_1.address, equal_check);'''),
    ])
