# SPDX-License-Identifier: GPL-3.0-or-later
# Each Vulkan pipeline locks its own std::mutex and signals its own std::condition_variable once,
# when its build ends, and keeps both while it is cached. On the PS5 those are thread library
# objects, of which a process has only so many: a game with thousands of pipelines used them up
# and the next lock failed with "mutex lock failed: Cannot allocate memory" (#204). The pipelines
# share a fixed set of them instead (headless/striped_wait.h).
foreach(pipeline_header IN ITEMS vk_graphics_pipeline.h vk_compute_pipeline.h)
    file(READ "${PROJECT_SOURCE_DIR}/src/video_core/renderer_vulkan/${pipeline_header}" pipeline_source)
    eden_replace_exact(pipeline_source "${pipeline_header}" 1
        "    std::condition_variable build_condvar;\n    std::mutex build_mutex;\n"
        "    ::Eden::StripedCondition build_condvar;\n    ::Eden::StripedMutex build_mutex;\n")
    string(PREPEND pipeline_source "#include \"${EDEN_PORT_DIR}/striped_wait.h\"\n")
    write_derived("${PORT_BUILD_DIR}/pipeline-wait/video_core/renderer_vulkan/${pipeline_header}"
        "${pipeline_source}")
endforeach()
target_include_directories(video_core BEFORE PRIVATE "${PORT_BUILD_DIR}/pipeline-wait")

# A pixel shader's colour that is not a number (NaN) is written as zero. The guest's shaders
# were written against the guest GPU, and an expression that gives a finite colour there can give
# NaN here; a later pass that blurs or reprojects the frame (glow, bloom, temporal history) then
# spreads it, so a few such pixels became dark boxes that grew from frame to frame until they
# covered the screen (issue 245). Zero keeps a bad pixel to itself. Only float outputs change.
file(READ "${PROJECT_SOURCE_DIR}/src/shader_recompiler/backend/spirv/emit_spirv_context_get_set.cpp" frag_color_source)
set(frag_color_site "        const Id pointer{ctx.OpAccessChain(ctx.output_f32, ctx.frag_color.at(index), component_id)};\n        ctx.OpStore(pointer, value);\n")
eden_patch(frag_color_source "${frag_color_site}"
    "        const Id pointer{ctx.OpAccessChain(ctx.output_f32, ctx.frag_color.at(index), component_id)};\n        ctx.OpStore(pointer, ctx.OpSelect(ctx.F32[1], ctx.OpIsNan(ctx.U1, value), ctx.Const(0.0f), value));\n"
    "Pinned fragment colour output changed; review the NaN colour output.")
write_derived("${PORT_BUILD_DIR}/emit_spirv_context_get_set.cpp" "${frag_color_source}")
eden_source_override(shader_recompiler backend/spirv/emit_spirv_context_get_set.cpp "${PORT_BUILD_DIR}/emit_spirv_context_get_set.cpp")

file(READ "${PROJECT_SOURCE_DIR}/src/video_core/video_core.cpp" video_factory)
if(NOT EDEN_PS5_VULKAN)
    eden_replace_exact(video_factory video_core.cpp 1
        "#include \"video_core/renderer_vulkan/renderer_vulkan.h\"" "")
    eden_replace_exact(video_factory video_core.cpp 1
        "    case Settings::RendererBackend::Vulkan:\n        return std::make_unique<Vulkan::RendererVulkan>(emu_window, device_memory, gpu, std::move(context));\n" "")
endif()
write_derived("${PORT_BUILD_DIR}/video_core.cpp" "${video_factory}")
if(EDEN_PS5_VULKAN)
    include("${EDEN_PORT_DIR}/vulkan.cmake")
else()
    get_target_property(video_sources video_core SOURCES)
    list(FILTER video_sources EXCLUDE REGEX "^(renderer_vulkan|vulkan_common)/")
    set_property(TARGET video_core PROPERTY SOURCES "${video_sources}")
endif()
eden_source_override(video_core video_core.cpp "${PORT_BUILD_DIR}/video_core.cpp")

if(ENABLE_RESHADE)
    include("${EDEN_PORT_DIR}/cmake/reshade.cmake")
endif()

# Remove a derived header left by the isolated classic-uniform experiment.
file(REMOVE "${PORT_BUILD_DIR}/include/video_core/buffer_cache/buffer_cache_base.h")
# Join the worker before its renderer/context and scheduler are destroyed.
# C++ members are destroyed in reverse declaration order.
file(READ "${PROJECT_SOURCE_DIR}/src/video_core/gpu.cpp" gpu_source)
set(gpu_first_members ": system{system_}\n        , gpu_thread{system_}")
eden_patch(gpu_source "${gpu_first_members}" ": system{system_}"
    "Pinned GPU member order changed")
eden_replace_exact(gpu_source gpu.cpp 1
    ", is_async{is_async_}" ", is_async{is_async_}\n        , gpu_thread{system_}")
eden_replace_exact(gpu_source gpu.cpp 1
    "    // Destruction of thread must be done before all (non trivial)\n    // previous members has been destroyed\n    VideoCommon::GPUThread::ThreadManager gpu_thread;\n" "")
eden_replace_exact(gpu_source gpu.cpp 1
    "    u64 pending_composite_fence{};" "    u64 pending_composite_fence{};\n    VideoCommon::GPUThread::ThreadManager gpu_thread;")
if(EDEN_PS5_OPENGL)
    file(READ "${PROJECT_SOURCE_DIR}/src/video_core/renderer_opengl/gl_buffer_cache.cpp" buffer_source)
    string(REPLACE "static_cast<GLsizeiptr>(size), GL_RED, GL_UNSIGNED_INT, &value);"
        "static_cast<GLsizeiptr>(size), GL_RED_INTEGER, GL_UNSIGNED_INT, &value);" buffer_source "${buffer_source}")
    write_derived("${PORT_BUILD_DIR}/gl_buffer_cache.cpp" "${buffer_source}")
    eden_source_override(video_core renderer_opengl/gl_buffer_cache.cpp "${PORT_BUILD_DIR}/gl_buffer_cache.cpp")
    if(PS5_NATIVE)
        # PS5 permits reading an ended query while another query is active.
        # Retain the upstream NVIDIA workaround on all other builds.
        file(READ "${PROJECT_SOURCE_DIR}/src/video_core/renderer_opengl/gl_query_cache.cpp" query_source)
        set(query_slice "const bool slice_counter = WaitPending() && stream.IsEnabled();")
        eden_patch(query_source "${query_slice}"
            "const bool slice_counter = false; // PS5: do not split cached query reads."
            "Pinned query slicing workaround changed")
        write_derived("${PORT_BUILD_DIR}/gl_query_cache.cpp" "${query_source}")
        eden_source_override(video_core renderer_opengl/gl_query_cache.cpp "${PORT_BUILD_DIR}/gl_query_cache.cpp")
    endif()
    # Record actual guest draw submission, separately from the startup GL oracle.
    file(READ "${PROJECT_SOURCE_DIR}/src/video_core/renderer_opengl/gl_rasterizer.cpp" rasterizer_source)
    set(draw_end "        }\n    });\n}\n\nvoid RasterizerOpenGL::DrawIndirect()")
    eden_patch(rasterizer_source "${draw_end}"
        [=[        }
        static unsigned traced_draws{};
        if (traced_draws < 3) {
            ++traced_draws;
            LOG_INFO(Render_OpenGL, "EDEN_GUEST_GL_DRAW count={} error={}", traced_draws, glGetError());
        }
    });
}

void RasterizerOpenGL::DrawIndirect()]=]
        "Pinned guest draw callback changed")
    if(EDEN_DEV_PROFILE)
        file(READ "${PROJECT_SOURCE_DIR}/src/video_core/renderer_opengl/gl_texture_cache.cpp" texture_source)
        set(copy_end "dst_origin.y, dst_origin.z, region.width, region.height, region.depth);")
        eden_patch(texture_source "${copy_end}"
            "${copy_end}\n        static unsigned copy_errors = 0;\n        const GLenum copy_error = copy_errors < 8 ? glGetError() : GL_NO_ERROR;\n        if (copy_error && copy_errors++ < 8) {\n            GLint sw = 0, dw = 0;\n            glGetTextureLevelParameteriv(src_name, src_origin.level, GL_TEXTURE_WIDTH, &sw);\n            glGetTextureLevelParameteriv(dst_name, dst_origin.level, GL_TEXTURE_WIDTH, &dw);\n            std::printf(\"EDEN_DEV_COPY error=%x src=%u target=%x level=%d x=%d width=%d dst=%u target=%x level=%d x=%d width=%d extent=%dx%dx%d\\n\", copy_error, src_name, src_target, src_origin.level, src_origin.x, sw, dst_name, dst_target, dst_origin.level, dst_origin.x, dw, region.width, region.height, region.depth);\n        }"
            "Pinned texture copy changed")
        string(PREPEND texture_source "#include <cstdio>\n")
        write_derived("${PORT_BUILD_DIR}/gl_texture_cache.cpp" "${texture_source}")
        eden_source_override(video_core renderer_opengl/gl_texture_cache.cpp "${PORT_BUILD_DIR}/gl_texture_cache.cpp")
        string(PREPEND rasterizer_source "#include \"${EDEN_PORT_DIR}/performance.h\"\n")
        string(PREPEND rasterizer_source "#include \"${EDEN_PORT_DIR}/dev_render_passes.inc\"\n")
        string(REPLACE "        static unsigned traced_draws{};"
            "        CaptureDevelopmentPass();\n        static unsigned traced_draws{};"
            rasterizer_source "${rasterizer_source}")
        string(REPLACE "void RasterizerOpenGL::Draw(bool is_indexed, u32 instance_count) {"
            "void RasterizerOpenGL::Draw(bool is_indexed, u32 instance_count) {\n    ::Eden::Performance::Timer draw_timer(::Eden::Performance::rasterizer_draw);"
            rasterizer_source "${rasterizer_source}")
    endif()
    write_derived("${PORT_BUILD_DIR}/gl_rasterizer.cpp" "${rasterizer_source}")
    eden_source_override(video_core renderer_opengl/gl_rasterizer.cpp "${PORT_BUILD_DIR}/gl_rasterizer.cpp")
    file(READ "${PROJECT_SOURCE_DIR}/src/video_core/renderer_opengl/renderer_opengl.cpp" renderer_source)
    write_derived("${PORT_BUILD_DIR}/renderer_opengl.cpp" "${renderer_source}")
    eden_source_override(video_core renderer_opengl/renderer_opengl.cpp "${PORT_BUILD_DIR}/renderer_opengl.cpp")
    # Join the GPU worker before transferring its context to the teardown thread.
    if(PS5_NATIVE)
        set(MACRO_INPUT "${PROJECT_SOURCE_DIR}/src/video_core/macro.cpp")
        set(MACRO_OUTPUT "${PORT_BUILD_DIR}/macro_recovery.cpp")
        include("${EDEN_PORT_DIR}/macro_recovery.cmake")
        eden_source_override(video_core macro.cpp "${MACRO_OUTPUT}")
    endif()
    file(READ "${PROJECT_SOURCE_DIR}/src/video_core/gpu_thread.h" gpu_thread_header)
    # 256 entries (upstream: 4096). With 8, a heavy scene (a 3D platformer, ~37 submissions a
    # frame) filled the queue mid-frame: the guest's render thread waited 0.6-0.8 s of every 5 s
    # while the GPU worker sat idle 44% of the time, and the game dropped to 40-45 FPS.
    string(REPLACE "using CommandQueue = Common::BoundedSPSCQueue<CommandDataContainer>;"
        "using CommandQueue = Common::BoundedSPSCQueue<CommandDataContainer, 256>;"
        gpu_thread_header "${gpu_thread_header}")
    string(REPLACE "    ~ThreadManager();" "    ~ThreadManager();\n    void Stop() { thread.request_stop(); if (thread.joinable()) thread.join(); }" gpu_thread_header "${gpu_thread_header}")
    if(PS5_NATIVE)
        string(PREPEND gpu_thread_header "#include <pthread.h>\n")
        string(REPLACE "    void Stop() { thread.request_stop(); if (thread.joinable()) thread.join(); }"
            "    void Stop();" gpu_thread_header "${gpu_thread_header}")
        string(REPLACE "    std::jthread thread;"
            "    void RunWorker(VideoCore::RendererBase&, Core::Frontend::GraphicsContext&, Tegra::Control::Scheduler&);\n    pthread_t thread{};\n    std::stop_source stop_source;\n    bool thread_joinable{};" gpu_thread_header "${gpu_thread_header}")
        file(READ "${PROJECT_SOURCE_DIR}/src/video_core/gpu_thread.cpp" gpu_worker)
        set(worker_start "void ThreadManager::StartThread(VideoCore::RendererBase& renderer, Core::Frontend::GraphicsContext& context, Tegra::Control::Scheduler& scheduler) {\n    rasterizer = renderer.ReadRasterizer();\n    thread = std::jthread([&](std::stop_token stop_token) {")
        eden_patch(gpu_worker "${worker_start}"
            "void ThreadManager::RunWorker(VideoCore::RendererBase& renderer, Core::Frontend::GraphicsContext& context, Tegra::Control::Scheduler& scheduler) {\n    const auto stop_token = stop_source.get_token();"
            "Pinned GPU worker entry changed")
        string(REPLACE "    });\n}" "}" gpu_worker "${gpu_worker}")
        string(REPLACE "thread.get_stop_token()" "stop_source.get_token()" gpu_worker "${gpu_worker}")
        string(REPLACE "ThreadManager::~ThreadManager() = default;" "ThreadManager::~ThreadManager() { Stop(); }" gpu_worker "${gpu_worker}")
        # Eden's own shutdown of its std::jthread worker: the worker here is a pthread, ended by Stop.
        set(worker_shutdown "void ThreadManager::NotifyShutdown() {\n    if (thread.joinable()) {\n        thread.request_stop();\n        thread.join();\n    }\n}")
        eden_patch(gpu_worker "${worker_shutdown}" "void ThreadManager::NotifyShutdown() { Stop(); }"
            "Pinned GPU worker shutdown changed")
        string(REPLACE "        CommandDataContainer next;" "        unsigned dispatches = 0;\n        CommandDataContainer next;" gpu_worker "${gpu_worker}")
        set(dispatch_call "                scheduler.Push(system.GPU(), submit_list->channel, std::move(submit_list->entries));")
        string(REPLACE "${dispatch_call}"
            "                const auto count = ++dispatches;\n                if (count <= 3) LOG_INFO(Render_OpenGL, \"EDEN_GPU_DISPATCH_BEGIN count={}\", count);\n${dispatch_call}\n                if (count <= 3) LOG_INFO(Render_OpenGL, \"EDEN_GPU_DISPATCH_END count={}\", count);" gpu_worker "${gpu_worker}")
        # A full queue must not retain a producer after its consumer stops.
        string(REPLACE "    state.queue.EmplaceWait(std::move(command_data), fence, block);"
            [=[    while (!stop_source.stop_requested() &&
           !state.queue.TryEmplace(std::move(command_data), fence, block))
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    if (stop_source.stop_requested())
        return state.signaled_fence.load(std::memory_order_relaxed);]=]
            gpu_worker "${gpu_worker}")
        file(READ "${EDEN_PORT_DIR}/native_gpu_thread.inc" native_gpu_lifecycle)
        string(REPLACE "#include \"diagnostics.h\"" "#include \"${EDEN_PORT_DIR}/diagnostics.h\""
            native_gpu_lifecycle "${native_gpu_lifecycle}")
        string(REPLACE "#include \"gpu_failure.h\"" "#include \"${EDEN_PORT_DIR}/gpu_failure.h\""
            native_gpu_lifecycle "${native_gpu_lifecycle}")
        string(APPEND gpu_worker "\n${native_gpu_lifecycle}")
        # Animate only until guest presentation, on the renderer-owning worker.
        set(hud_wait "            state.queue.PopWait(next, stop_token);")
        eden_require(gpu_worker "${hud_wait}" "Pinned GPU queue wait changed")
        string(PREPEND gpu_worker "namespace VideoCore { class RendererBase; }\nnamespace Eden { bool LoadingTick(VideoCore::RendererBase&, bool idle); }\n")
        string(REPLACE "${hud_wait}"
            "            if (Eden::LoadingTick(renderer, false)) {\n                if (!state.queue.TryPop(next)) {\n                    Eden::LoadingTick(renderer, true);\n                    std::this_thread::sleep_for(std::chrono::milliseconds(1));\n                    continue;\n                }\n            } else {\n${hud_wait}\n            }" gpu_worker "${gpu_worker}")
        # The overlay's GPU share reads the producer-side waits from every build, so these two
        # scopes are not development-only and pass `always` to Performance::Timer, which is
        # otherwise off outside a development build because its timers sit on hot paths. Each
        # wraps a wait that already blocks, so a clock read either side costs nothing.
        string(PREPEND gpu_worker "#include \"${EDEN_PORT_DIR}/performance.h\"\n")
        string(REPLACE "${hud_wait}"
            "            { ::Eden::Performance::Timer idle_timer(::Eden::Performance::gpu_queue_wait, 0, true);\n${hud_wait}\n            }"
            gpu_worker "${gpu_worker}")
        # Time guest-side back-pressure: pushes that found the 8-entry queue full. The pattern
        # has to be exactly what the EmplaceWait rewrite above left behind.
        set(full_wait "    while (!stop_source.stop_requested() &&\n           !state.queue.TryEmplace(std::move(command_data), fence, block))\n        std::this_thread::sleep_for(std::chrono::microseconds(100));")
        eden_patch(gpu_worker "${full_wait}"
            "    if (stop_source.stop_requested() ||\n        !state.queue.TryEmplace(std::move(command_data), fence, block)) {\n        ::Eden::Performance::Timer full_timer(::Eden::Performance::gpu_queue_full, 0, true);\n${full_wait}\n    }"
            "Pinned GPU queue push changed")
        if(EDEN_DEV_PROFILE)
            string(REPLACE "${dispatch_call}"
                "                { ::Eden::Performance::Timer dispatch_timer(::Eden::Performance::gpu_dispatch);\n${dispatch_call}\n                }"
                gpu_worker "${gpu_worker}")
            string(REPLACE "if (count <= 3) LOG_INFO(Render_OpenGL, \"EDEN_GPU_DISPATCH_"
                "if (count <= 3 || ::Eden::Performance::BootTrace()) LOG_INFO(Render_OpenGL, \"EDEN_GPU_DISPATCH_"
                gpu_worker "${gpu_worker}")
        endif()
        write_derived("${PORT_BUILD_DIR}/gpu_thread.cpp" "${gpu_worker}")
        eden_source_override(video_core gpu_thread.cpp "${PORT_BUILD_DIR}/gpu_thread.cpp")
    endif()
    string(PREPEND gpu_source "#include <glad/glad.h>\n")
    write_derived("${PORT_BUILD_DIR}/include/video_core/gpu_thread.h" "${gpu_thread_header}")
    target_include_directories(video_core BEFORE PRIVATE "${PORT_BUILD_DIR}/include")
    set(old_gpu_destructor [=[    ~Impl() {
        // The renderer must go before the channels and the scheduler (declared after it):
        // ~RasterizerVulkan submits its last work, which marks the dirty flags of the bound
        // channel's Maxwell3D state.
        renderer.reset();
    }]=])
    eden_patch(gpu_source "${old_gpu_destructor}"
        [=[    ~Impl() {
        gpu_thread.Stop();
        if (renderer && Settings::IsOpenGL()) { renderer->Context().MakeCurrent(); glFinish(); }
        // The renderer must go before the channels and the scheduler (declared after it):
        // ~RasterizerVulkan submits its last work, which marks the dirty flags of the bound
        // channel's Maxwell3D state.
        renderer.reset();
    }]=]
        "Pinned GPU destructor changed")
    # Join before unique_ptr destruction clears GPU::impl: queued draws call back
    # through GPU::TickWork. NotifyShutdown also protects service-owned state.
    # Eden joins its worker first; here the waiters are woken first, so that a guest thread waiting
    # on the worker cannot keep it from ending.
    set(old_gpu_shutdown [=[    void NotifyShutdown() {
        shutting_down = true;
        gpu_thread.NotifyShutdown();
        std::unique_lock lk{sync_mutex};
        shutting_down.store(true, std::memory_order::relaxed);
        sync_cv.notify_all();
    }]=])
    eden_patch(gpu_source "${old_gpu_shutdown}"
        [=[    void NotifyShutdown() {
        shutting_down = true;
        {
            std::unique_lock lk{sync_mutex};
            shutting_down.store(true, std::memory_order::relaxed);
            sync_cv.notify_all();
        }
        gpu_thread.Stop();
    }]=]
        "Pinned GPU shutdown changed")
    # In-flight guest waits must also unwind before Stop can join the worker. VideoCore::Host
    # carries no shutdown flag of its own; it offers IsPoweredOn, which upstream's own
    # DmaPusher::DispatchCalls loop uses for the same purpose, and Core::System clears it in
    # ShutdownMainProcess before the GPU thread stops.
    foreach(unit dma_pusher engines/puller)
        file(READ "${PROJECT_SOURCE_DIR}/src/video_core/${unit}.cpp" command_source)
        string(REPLACE "        sync_cv.wait(lk, [this]() { return synced; });"
            "        while (!synced && system.IsPoweredOn())\n            sync_cv.wait_for(lk, std::chrono::milliseconds(10));\n        if (!system.IsPoweredOn()) return false;" command_source "${command_source}")
        string(REPLACE "    while (word != value) {" "    while (word != value && dma_pusher.system.IsPoweredOn()) {" command_source "${command_source}")
        if(unit STREQUAL "dma_pusher")
            # Guest writes queued while a cache lock was held (performance.h cpu_write_defer) reach the
            # caches before the GPU thread runs work submitted after them (FlushCaching runs the queue).
            set(dispatch_old "void DmaPusher::DispatchCalls() {\n")
            eden_patch(command_source "${dispatch_old}" [=[void DmaPusher::DispatchCalls() {
    if (::Eden::Performance::gpu_dirty_pending.load(std::memory_order_relaxed)) {
        memory_manager.FlushCaching();
    }
]=]
                "Pinned DmaPusher::DispatchCalls changed")
            # Incrementing runs of store-only registers go to the engine's method sink in one pass
            # (performance.h dma_batch); the first word that starts engine work, the puller's
            # methods, increase-once writes and engines missing from the subchannel stay per word.
            set(dma_word [=[        } else if (dma_state.method_count) {
            auto const command_header = commands[index]; //can copy
]=])
            eden_require(command_source "${dma_word}" "Pinned DmaPusher::ProcessCommands changed")
            if(EDEN_DEV_PROFILE)
                set(dma_count_run [=[
                    ::Eden::Performance::dma_batch_runs.store(::Eden::Performance::dma_batch_runs.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
                    ::Eden::Performance::dma_batch_words.store(::Eden::Performance::dma_batch_words.load(std::memory_order_relaxed) + run, std::memory_order_relaxed);]=])
                set(dma_count_word [=[
            ::Eden::Performance::dma_single_words.store(::Eden::Performance::dma_single_words.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);]=])
            else()
                set(dma_count_run "")
                set(dma_count_word "")
            endif()
            string(REPLACE "${dma_word}" "        } else if (dma_state.method_count) {
            if (!dma_increment_once && dma_state.method >= non_puller_methods &&
                ::Eden::Performance::dma_batch.load(std::memory_order_relaxed)) {
                auto* const engine = subchannels[dma_state.subchannel];
                if (engine) {
                    const auto& mask = engine->execution_mask;
                    const u32 available = u32(std::min<std::size_t>(dma_state.method_count, commands.size() - index));
                    const u32 limit = dma_state.method < mask.size()
                        ? u32(std::min<std::size_t>(available, mask.size() - dma_state.method)) : 0;
                    u32 run = 0;
                    while (run < limit && !mask[dma_state.method + run])
                        ++run;
                    if (run != 0) {
                        auto& sink = engine->method_sink;
                        for (u32 i = 0; i < run; ++i)
                            sink.emplace_back(dma_state.method + i, commands[index + i].argument);
                        dma_state.method += run;
                        dma_state.method_count -= run;
                        index += run;
${dma_count_run}
                        continue;
                    }
                }
            }
${dma_count_word}
            auto const command_header = commands[index]; //can copy
" command_source "${command_source}")
            string(PREPEND command_source "#include <atomic>\n#include \"${EDEN_PORT_DIR}/performance.h\"\n")
        endif()
        string(PREPEND command_source "#include <chrono>\n")
        string(REPLACE "/" "_" unit_name "${unit}")
        write_derived("${PORT_BUILD_DIR}/${unit_name}.cpp" "${command_source}")
        eden_source_override(video_core "${unit}.cpp" "${PORT_BUILD_DIR}/${unit_name}.cpp")
    endforeach()
    # Once the worker has joined, queued callbacks can never execute. Drop them
    # before waking waiters: some callbacks borrow their callers' stack storage.
    string(REPLACE "        gpu_thread.Stop();\n    }"
        [=[        gpu_thread.Stop();
        {
            std::lock_guard lock{sync_request_mutex};
            sync_requests.clear();
            sync_requests_stopped = true;
        }
        sync_request_cv.notify_all();
    }]=] gpu_source "${gpu_source}")
    string(REPLACE "    u64 pending_composite_fence{};" "    bool sync_requests_stopped{}; // Protected by sync_request_mutex.\n    u64 pending_composite_fence{};" gpu_source "${gpu_source}")
    string(REPLACE "        const u64 fence = ++last_sync_fence;" "        if (sync_requests_stopped) return CurrentSyncRequestFence();\n        const u64 fence = ++last_sync_fence;" gpu_source "${gpu_source}")
    string(REPLACE "return CurrentSyncRequestFence() >= fence;" "return sync_requests_stopped || CurrentSyncRequestFence() >= fence;" gpu_source "${gpu_source}")
    string(REPLACE "GPU::~GPU() = default;" "GPU::~GPU() { impl->NotifyShutdown(); }" gpu_source "${gpu_source}")
    string(REPLACE "void GPU::PushGPUEntries(s32 channel, Tegra::CommandList&& entries) {"
        [=[void GPU::PushGPUEntries(s32 channel, Tegra::CommandList&& entries) {
    static std::atomic<unsigned> submissions{};
    const auto count = ++submissions;
    if (count <= 3) LOG_INFO(Render_OpenGL, "EDEN_GUEST_GPU_SUBMIT count={} channel={}", count, channel);]=]
        gpu_source "${gpu_source}")
    if(EDEN_DEV_PROFILE)
        string(PREPEND gpu_source "#include \"${EDEN_PORT_DIR}/performance.h\"\n")
        string(REPLACE "    if (count <= 3) LOG_INFO(Render_OpenGL, \"EDEN_GUEST_GPU_SUBMIT count={} channel={}\", count, channel);"
            "    if (count <= 3 || ::Eden::Performance::BootTrace()) LOG_INFO(Render_OpenGL, \"EDEN_GUEST_GPU_SUBMIT count={} channel={} entries={}\", count, channel, entries.command_lists.size());"
            gpu_source "${gpu_source}")
    endif()
endif()
write_derived("${PORT_BUILD_DIR}/gpu.cpp" "${gpu_source}")
eden_source_override(video_core gpu.cpp "${PORT_BUILD_DIR}/gpu.cpp")
# Guest writes queued while a cache lock was held (performance.h cpu_write_defer) run before the next
# draw, clear, dispatch or engine copy: the GPU thread calls FlushCaching first in each, so the caches
# see them no later than had the guest waited for the lock.
file(READ "${PROJECT_SOURCE_DIR}/src/video_core/memory_manager.cpp" gpu_memory_source)
set(flush_caching_old "void MemoryManager::FlushCaching() {\n")
eden_require(gpu_memory_source "${flush_caching_old}" "Pinned MemoryManager::FlushCaching changed")
string(REPLACE "#include \"memory_manager.h\"\n" "" gpu_memory_source "${gpu_memory_source}")
string(REPLACE "${flush_caching_old}" [=[void MemoryManager::FlushCaching() {
    if (::Eden::Performance::gpu_dirty_pending.load(std::memory_order_relaxed) &&
        ::Eden::Performance::gpu_dirty_pending.exchange(false, std::memory_order_acq_rel)) {
        ::Eden::Performance::gpu_dirty_replays.fetch_add(1, std::memory_order_relaxed);
        for (unsigned core = 0; core < 4; ++core) {
            for (const auto& write : ::Eden::Performance::TakeDeferredWrites(core)) {
                if (rasterizer->OnCPUWrite(write.address, write.end - write.address)) {
                    // Collect represents 32 x 64-byte blocks, not an entire device page.
                    constexpr u64 region_size = 1ULL << (Core::DEVICE_PAGEBITS - 1);
                    for (u64 address = write.address; address < write.end;) {
                        const u64 size = std::min<u64>(write.end - address,
                                                  region_size - (address & (region_size - 1)));
                        system.MarkGPUDirtyMemory(core, address, size);
                        address += size;
                    }
                }
            }
        }
    }
]=] gpu_memory_source "${gpu_memory_source}")
write_derived("${PORT_BUILD_DIR}/memory_manager.cpp"
    "#include <atomic>\n#include \"${EDEN_PORT_DIR}/performance.h\"\n${gpu_memory_source}")
eden_source_override(video_core memory_manager.cpp "${PORT_BUILD_DIR}/memory_manager.cpp")
if(EDEN_DEV_PROFILE)
    # Render-enable evaluations per mode and result (EDEN_DEV_GUEST cond=), to tell GPU
    # render conditions apart from the game's own LOD choices (LOD swaps).
    file(READ "${PROJECT_SOURCE_DIR}/src/video_core/engines/maxwell_3d.cpp" maxwell_source)
    set(condition_accelerated "    if (rasterizer->AccelerateConditionalRendering()) {\n        execute_on = true;\n        return;\n    }")
    set(condition_end "    }\n    }\n}\n\nvoid Maxwell3D::ProcessCounterReset() {")
    foreach(anchor IN ITEMS condition_accelerated condition_end)
        eden_require(maxwell_source "${${anchor}}"
            "Pinned Maxwell3D::ProcessQueryCondition changed (${anchor})")
    endforeach()
    string(REPLACE "${condition_accelerated}"
        "    if (rasterizer->AccelerateConditionalRendering()) {\n        execute_on = true;\n        ::Eden::Performance::CountCondition(0);\n        return;\n    }"
        maxwell_source "${maxwell_source}")
    string(REPLACE "${condition_end}"
        [=[    }
    }
    ::Eden::Performance::CountCondition(
        regs.render_enable_override == Regs::RenderEnable::Override::AlwaysRender ? 1u :
        regs.render_enable_override == Regs::RenderEnable::Override::NeverRender ? 2u :
        3u + static_cast<unsigned>(regs.render_enable.mode) * 2u + (execute_on ? 1u : 0u));
}

void Maxwell3D::ProcessCounterReset() {]=]
        maxwell_source "${maxwell_source}")
    write_derived("${PORT_BUILD_DIR}/maxwell_3d.cpp" "#include \"${EDEN_PORT_DIR}/performance.h\"\n${maxwell_source}")
    eden_source_override(video_core engines/maxwell_3d.cpp "${PORT_BUILD_DIR}/maxwell_3d.cpp")
endif()
# The shader cache file's reader checks what it reads and keeps the whole entries of a damaged
# file (shader_cache_reader.inc).
file(READ "${PROJECT_SOURCE_DIR}/src/video_core/shader_environment.cpp" shader_environment_source)
string(FIND "${shader_environment_source}" "void LoadPipelines(" shader_reader_begin)
string(FIND "${shader_environment_source}" "} // namespace VideoCommon" shader_reader_end REVERSE)
if(shader_reader_begin LESS 0 OR shader_reader_end LESS shader_reader_begin)
    message(FATAL_ERROR "Pinned shader cache reader changed")
endif()
string(SUBSTRING "${shader_environment_source}" 0 ${shader_reader_begin} shader_environment_head)
string(SUBSTRING "${shader_environment_source}" ${shader_reader_end} -1 shader_environment_tail)
string(PREPEND shader_environment_head "#include <cstdio>\n#include <new>\n#include <stdexcept>\n#include <system_error>\n")
write_derived("${PORT_BUILD_DIR}/shader_environment.cpp"
    "${shader_environment_head}#include \"${EDEN_PORT_DIR}/shader_cache_reader.inc\"\n\n${shader_environment_tail}")
set_property(SOURCE "${PORT_BUILD_DIR}/shader_environment.cpp" APPEND PROPERTY OBJECT_DEPENDS
    "${EDEN_PORT_DIR}/shader_cache_reader.inc")
# Eden recompresses an ASTC texture to BC1 or BC3 a mip level at a time: every layer of the level
# is decoded into one buffer, four bytes a pixel, and then compressed. For a texture array of 121
# layers that buffer is 484 MiB, asked of the pool the CPU shares with the GPU at the moment a game
# loads new textures (a session ended there with the pool at 620 MiB in one piece), and the heap
# keeps what it grew by. A layer at a time needs 4 MiB and writes the same bytes: both steps
# already work layer by layer, each layer at its own offset.
if(EDEN_PS5_VULKAN)
    # cache.py adds the partial-upload helpers to the same Eden translation unit.
    # Apply both edits in order so video_core has just one definition of ConvertImage.
    file(READ "${PORT_BUILD_DIR}/texture_util.cpp" texture_util_source)
else()
    file(READ "${PROJECT_SOURCE_DIR}/src/video_core/texture_cache/util.cpp" texture_util_source)
endif()
set(recompress_old [=[            decode_scratch.resize_destructive(level_size);

            Tegra::Texture::ASTC::Decompress(
                input_offset, copy.image_extent.width, copy.image_extent.height,
                copy.image_subresource.num_layers * copy.image_extent.depth, tile_size.width,
                tile_size.height, decode_scratch);

            compress(decode_scratch, copy.image_extent.width, copy.image_extent.height,
                     copy.image_subresource.num_layers * copy.image_extent.depth,
                     output.subspan(output_offset));
]=])
eden_patch(texture_util_source "${recompress_old}" [=[            // A layer at a time (headless/cmake/video.cmake): ASTC blocks are 16 bytes, BC blocks
            // cover 4x4 pixels.
            const u32 layers = copy.image_subresource.num_layers * copy.image_extent.depth;
            const u32 layer_input = Common::DivideUp(copy.image_extent.width, tile_size.width) *
                                    Common::DivideUp(copy.image_extent.height, tile_size.height) * 16;
            const u32 layer_output = Common::AlignUp(copy.image_extent.width, 4) *
                                     Common::AlignUp(copy.image_extent.height, 4) / bpp_div;
            decode_scratch.resize_destructive(level_size / (std::max)(layers, 1u));
            for (u32 layer = 0; layer < layers; ++layer) {
                Tegra::Texture::ASTC::Decompress(
                    input_offset.subspan(layer * layer_input), copy.image_extent.width,
                    copy.image_extent.height, 1, tile_size.width, tile_size.height, decode_scratch);
                compress(decode_scratch, copy.image_extent.width, copy.image_extent.height, 1,
                         output.subspan(output_offset + layer * layer_output));
            }
]=]
    "Pinned ASTC recompression changed (texture_cache/util.cpp, ConvertImage)")
write_derived("${PORT_BUILD_DIR}/texture_cache_util.cpp" "${texture_util_source}")
eden_source_override(video_core texture_cache/util.cpp "${PORT_BUILD_DIR}/texture_cache_util.cpp")
eden_source_override(video_core shader_environment.cpp "${PORT_BUILD_DIR}/shader_environment.cpp")
