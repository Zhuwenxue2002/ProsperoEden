# SPDX-License-Identifier: GPL-3.0-or-later
# A prefetch abort (guest jump to an unmapped address) parks the thread for a debugger; with
# none attached, record it so the frontend ends the session instead of showing a black screen
# forever (headless/guest_fault.h).
file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/kernel/physical_core.cpp" physical_core_source)
set(prefetch_old "            } else {\n                interface->LogBacktrace(process);\n            }\n            thread->RequestSuspend(kernel, SuspendType::Debug);")
eden_require(physical_core_source "${prefetch_old}" "Pinned prefetch-abort handling changed")
# Guest core idle: count each wait and how long it lasted, and spin on the
# interrupt flag for a bounded time before sleeping on the condition variable, because waking a
# sleeping host thread puts the host scheduler's latency on the guest's critical path.
set(idle_old "void PhysicalCore::Idle() {\n    std::unique_lock lk{m_guard};\n    m_on_interrupt.wait(lk, [this] { return m_is_interrupted; });\n}")
eden_patch(physical_core_source "${idle_old}" [=[void PhysicalCore::Idle() {
    const long long start = ::Eden::Performance::NowNs();
    const unsigned spins = ::Eden::Performance::idle_spin_iterations.load(std::memory_order_relaxed);
    for (unsigned i = 0; i < spins && !__atomic_load_n(&m_is_interrupted, __ATOMIC_ACQUIRE); ++i)
        __builtin_ia32_pause();
    bool slept;
    {
        std::unique_lock lk{m_guard};
        slept = !m_is_interrupted;
        m_on_interrupt.wait(lk, [this] { return m_is_interrupted; });
    }
    ::Eden::Performance::CountIdle(m_core_index, ::Eden::Performance::NowNs() - start, slept);
}]=]
    "Pinned PhysicalCore::Idle changed")
string(REPLACE "${prefetch_old}"
    "            } else {\n                interface->LogBacktrace(process);\n                if (prefetch_abort)\n                    ::Eden::RecordGuestFault(\"guest thread \" + Core::GetThreadName(thread).value_or(\"?\") +\n                                             \" jumped to an unmapped address\");\n            }\n            thread->RequestSuspend(kernel, SuspendType::Debug);"
    physical_core_source "${physical_core_source}")
write_derived("${PORT_BUILD_DIR}/physical_core.cpp"
    "#include \"${EDEN_PORT_DIR}/guest_fault.h\"\n#include \"${EDEN_PORT_DIR}/performance.h\"\n#include \"core/arm/debug.h\"\n${physical_core_source}")
# The guest's tick counter gives when a frame is a little late (headless/guest_clock.h): its
# rate is applied where Eden applies its own clock settings, and it follows the frames the
# game hands in (BufferQueueProducer::QueueBuffer, below).
file(READ "${PROJECT_SOURCE_DIR}/src/core/core_timing.cpp" core_timing_source)
set(guest_clock_old "    if (::Settings::values.sync_core_speed.GetValue()) {")
eden_patch(core_timing_source "${guest_clock_old}"
    "    fres = ::Eden::GuestClock::Scale(fres);\n${guest_clock_old}"
    "Pinned CoreTiming::GetClockTicks changed")
write_derived("${PORT_BUILD_DIR}/core_timing.cpp" "#include \"${EDEN_PORT_DIR}/guest_clock.h\"\n${core_timing_source}")
file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/service/nvnflinger/buffer_queue_producer.cpp" producer_source)
set(queue_old "    input.Deflate(&timestamp, &is_auto_timestamp, &crop, &scaling_mode, &transform, &sticky_transform_, &async, &swap_interval, &fence);")
eden_patch(producer_source "${queue_old}"
    "${queue_old}\n    ::Eden::GuestClock::FrameQueued(swap_interval);"
    "Pinned buffer queue hand-off changed")
# (A development build adds its counters to the same source and writes it below.)
if(NOT EDEN_DEV_PROFILE)
    write_derived("${PORT_BUILD_DIR}/buffer_queue_producer.cpp" "#include \"${EDEN_PORT_DIR}/guest_clock.h\"\n${producer_source}")
    eden_source_override(core hle/service/nvnflinger/buffer_queue_producer.cpp "${PORT_BUILD_DIR}/buffer_queue_producer.cpp")
endif()
eden_source_override(core core_timing.cpp "${PORT_BUILD_DIR}/core_timing.cpp")
eden_source_override(core hle/kernel/physical_core.cpp "${PORT_BUILD_DIR}/physical_core.cpp")
# Guest kernel spin locks spin before blocking (performance.h kernel_spin_iterations).
file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/kernel/k_spin_lock.cpp" spin_source)
set(spin_old "void KSpinLock::Lock() {\n    m_lock.lock();\n}")
eden_patch(spin_source "${spin_old}"
    "void KSpinLock::Lock() {\n    ::Eden::Performance::SpinAcquire(m_lock);\n}"
    "Pinned KSpinLock::Lock changed")
write_derived("${PORT_BUILD_DIR}/k_spin_lock.cpp" "#include \"${EDEN_PORT_DIR}/performance.h\"\n${spin_source}")
eden_source_override(core hle/kernel/k_spin_lock.cpp "${PORT_BUILD_DIR}/k_spin_lock.cpp")
# Eden keeps up to 8,192 host files open and closes the least recently used one only past that.
# Each open file is a stdio FILE, and on the PS5 (as on FreeBSD) a FILE has its own thread library
# lock, made at its first read and kept until it is closed. Every NSP and XCI in the updates folder
# is opened when a game starts (ExternalContentProvider) and stays open for the session, so a full
# folder held hundreds of them on top of the game's own (#169). A file closed here is opened again
# when it is next read.
file(READ "${PROJECT_SOURCE_DIR}/src/core/file_sys/vfs/vfs_real.cpp" vfs_real_source)
set(open_files_old "constexpr size_t MaxOpenFiles = 8192;")
eden_patch(vfs_real_source "${open_files_old}" "constexpr size_t MaxOpenFiles = 512;"
    "Pinned vfs_real.cpp MaxOpenFiles changed")
write_derived("${PORT_BUILD_DIR}/vfs_real.cpp" "${vfs_real_source}")
eden_source_override(core file_sys/vfs/vfs_real.cpp "${PORT_BUILD_DIR}/vfs_real.cpp")
if(EDEN_DEV_PROFILE)
    # Guest-visible waits: syncpoint event registration to signal (GPU-pipeline latency
    # the game waits on) and buffer-queue dequeue waits (presentation back-pressure).
    file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/service/nvdrv/devices/nvhost_ctrl.cpp" ctrl_source)
    set(ctrl_old "    event.wait_handle =\n        host1x_syncpoint_manager.RegisterHostAction(fence_id, target_value, [this, slot]() {\n            auto& event_ = events[slot];")
    eden_patch(ctrl_source "${ctrl_old}"
        "    const auto wait_start = ::Eden::Performance::NowNs();\n    event.wait_handle =\n        host1x_syncpoint_manager.RegisterHostAction(fence_id, target_value, [this, slot, wait_start]() {\n            ::Eden::Performance::AddSince(::Eden::Performance::guest_sync_wait, wait_start);\n            auto& event_ = events[slot];"
        "Pinned nvhost_ctrl event wait changed")
    # Development: Eden stalls the guest when a syncpoint event wait failed three times; log the
    # stall and its length (a stall that never ends leaves only the begin line).
    set(stall_old [=[                auto lk = system.StallApplication();
                host1x_syncpoint_manager.WaitHost(fence_id, target_value);
                system.UnstallApplication();
]=])
    eden_patch(ctrl_source "${stall_old}" [=[                const long long stall_start = ::Eden::Performance::NowNs();
                std::fprintf(stderr, "EDEN_GPU_STALL begin fence=%u target=%u fails=%u mono_ns=%lld\n",
                             unsigned(fence_id), unsigned(target_value), unsigned(events[slot].fails), stall_start);
                auto lk = system.StallApplication();
                host1x_syncpoint_manager.WaitHost(fence_id, target_value);
                system.UnstallApplication();
                std::fprintf(stderr, "EDEN_GPU_STALL end fence=%u ms=%lld\n", unsigned(fence_id),
                             (::Eden::Performance::NowNs() - stall_start) / 1000000);
]=]
        "Pinned nvhost_ctrl stall changed")
    write_derived("${PORT_BUILD_DIR}/nvhost_ctrl.cpp" "#include <cstdio>\n#include \"${EDEN_PORT_DIR}/performance.h\"\n${ctrl_source}")
    eden_source_override(core hle/service/nvdrv/devices/nvhost_ctrl.cpp "${PORT_BUILD_DIR}/nvhost_ctrl.cpp")
    set(producer_old "        Status status = WaitForFreeSlotThenRelock(async, &found, &return_flags, lock);")
    eden_patch(producer_source "${producer_old}"
        "        const auto dequeue_start = ::Eden::Performance::NowNs();\n${producer_old}\n        ::Eden::Performance::AddSince(::Eden::Performance::guest_dequeue_wait, dequeue_start);"
        "Pinned buffer queue dequeue changed")
    write_derived("${PORT_BUILD_DIR}/buffer_queue_producer.cpp" "#include \"${EDEN_PORT_DIR}/guest_clock.h\"\n#include \"${EDEN_PORT_DIR}/performance.h\"\n${producer_source}")
    eden_source_override(core hle/service/nvnflinger/buffer_queue_producer.cpp "${PORT_BUILD_DIR}/buffer_queue_producer.cpp")
    # Guest asset streaming: time and bytes of fsp-srv IFile/IStorage backend reads.
    file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/service/filesystem/fsp/fs_i_file.cpp" fs_file_source)
    set(fs_file_old "    R_RETURN(\n        backend->Read(reinterpret_cast<size_t*>(out_size.Get()), offset, out_buffer.data(), size));")
    eden_patch(fs_file_source "${fs_file_old}"
        "    const auto fs_start = ::Eden::Performance::NowNs();\n    const Result fs_result =\n        backend->Read(reinterpret_cast<size_t*>(out_size.Get()), offset, out_buffer.data(), size);\n    ::Eden::Performance::AddSince(::Eden::Performance::guest_fs_file, fs_start);\n    ::Eden::Performance::guest_fs_file_bytes.fetch_add(static_cast<unsigned long long>(*out_size.Get()), std::memory_order_relaxed);\n    // Few per boot (save data): every read with its result.\n    LOG_WARNING(Service_FS, \"EDEN_FS_FILE_READ offset={:#x} size={} read={} result={:#x} ns={}\", offset, size, *out_size.Get(), fs_result.raw, ::Eden::Performance::NowNs() - fs_start);\n    R_RETURN(fs_result);"
        "Pinned IFile::Read changed")
    write_derived("${PORT_BUILD_DIR}/fs_i_file.cpp" "#include \"${EDEN_PORT_DIR}/performance.h\"\n${fs_file_source}")
    eden_source_override(core hle/service/filesystem/fsp/fs_i_file.cpp "${PORT_BUILD_DIR}/fs_i_file.cpp")
    file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/service/filesystem/fsp/fs_i_storage.cpp" fs_storage_source)
    set(fs_storage_old "    backend->Read(out_bytes.data(), length, offset);")
    eden_require(fs_storage_source "${fs_storage_old}" "Pinned IStorage::Read changed")
    # The pinned handler ignores the backend's byte count and reports success; report any
    # short storage read (the guest would get stale buffer bytes).
    string(REPLACE "${fs_storage_old}" "    const auto fs_start = ::Eden::Performance::NowNs();\n    const auto fs_read = backend->Read(out_bytes.data(), length, offset);\n    if (fs_read != static_cast<std::size_t>(length))\n        LOG_ERROR(Service_FS, \"EDEN_FS_SHORT_STORAGE offset={:#x} length={} read={} size={}\", offset, length, fs_read, backend->GetSize());\n    ::Eden::Performance::AddSince(::Eden::Performance::guest_fs_storage, fs_start);\n    ::Eden::Performance::guest_fs_storage_bytes.fetch_add(static_cast<unsigned long long>(length), std::memory_order_relaxed);" fs_storage_source "${fs_storage_source}")
    # Open/entry results for the few named-path requests (save data, BCAT, SD).
    file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/service/filesystem/fsp/fs_i_filesystem.cpp" fs_system_source)
    # (Statements carry semicolons, so no CMake lists here; quoted arguments keep them.)
    foreach(call_kind IN ITEMS file directory entry)
        if(call_kind STREQUAL "file")
            set(call_expression "backend->OpenFile(&vfs_file, FileSys::Path(path->str),\n                            static_cast<FileSys::OpenMode>(mode))")
        elseif(call_kind STREQUAL "directory")
            set(call_expression "backend->OpenDirectory(&vfs_dir, FileSys::Path(path->str),\n                                 static_cast<FileSys::OpenDirectoryMode>(mode))")
        else()
            set(call_expression "backend->GetEntryType(&vfs_entry_type, FileSys::Path(path->str))")
        endif()
        set(call_old "    R_TRY(${call_expression});")
        eden_patch(fs_system_source "${call_old}"
            "    const Result fs_open_result = ${call_expression};\n    LOG_WARNING(Service_FS, \"EDEN_FS_OPEN kind=${call_kind} path={} result={:#x}\", path->str, fs_open_result.raw);\n    R_TRY(fs_open_result);"
            "Pinned IFileSystem ${call_kind} request changed")
    endforeach()
    write_derived("${PORT_BUILD_DIR}/fs_i_filesystem.cpp" "${fs_system_source}")
    eden_source_override(core hle/service/filesystem/fsp/fs_i_filesystem.cpp "${PORT_BUILD_DIR}/fs_i_filesystem.cpp")
    write_derived("${PORT_BUILD_DIR}/fs_i_storage.cpp" "#include \"${EDEN_PORT_DIR}/performance.h\"\n${fs_storage_source}")
    eden_source_override(core hle/service/filesystem/fsp/fs_i_storage.cpp "${PORT_BUILD_DIR}/fs_i_storage.cpp")
    # HLE service requests: handling time per service command, and the guest's
    # svcSendSyncRequest latency (queueing behind other requests included).
    file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/service/service.cpp" hle_source)
    foreach(hle_call "        InvokeRequest(ctx);" "            InvokeRequestTipc(ctx);")
        eden_patch(hle_source "${hle_call}"
            "        {\n            const auto hle_start = ::Eden::Performance::NowNs();\n${hle_call}\n            ::Eden::Performance::RecordHle(service_name, ctx.GetCommand(), ::Eden::Performance::NowNs() - hle_start);\n        }"
            "Pinned HLE request dispatch changed")
    endforeach()
    # Named-path filesystem requests (save data): the requesting guest thread and its
    # return chain, from its context saved at svcSendSyncRequest (boot-race probe).
    string(REPLACE "            ::Eden::Performance::RecordHle(service_name, ctx.GetCommand(), ::Eden::Performance::NowNs() - hle_start);\n"
        "            ::Eden::Performance::RecordHle(service_name, ctx.GetCommand(), ::Eden::Performance::NowNs() - hle_start);\n            if (::Eden::Performance::trace_fs_callers.load(std::memory_order_relaxed) && std::string_view{service_name} == \"IFileSystem\") {\n                std::string frames;\n                for (const auto& entry : Core::GetBacktrace(&ctx.GetThread()))\n                    frames += std::format(\" {}+{:X}\", entry.module, entry.offset);\n                LOG_WARNING(Service_FS, \"EDEN_FS_CALLER command={} thread={} name={} frames={}\", ctx.GetCommand(),\n                            ctx.GetThread().GetThreadId(), Core::GetThreadName(&ctx.GetThread()).value_or(\"-\"), frames);\n            }\n"
        hle_source "${hle_source}")
    write_derived("${PORT_BUILD_DIR}/hle_service.cpp" "#include \"${EDEN_PORT_DIR}/performance.h\"\n#include \"core/arm/debug.h\"\n${hle_source}")
    eden_source_override(core hle/service/service.cpp "${PORT_BUILD_DIR}/hle_service.cpp")
    file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/kernel/svc/svc_ipc.cpp" ipc_source)
    set(ipc_old "    R_RETURN(session->SendSyncRequest(kernel, message, buffer_size));")
    eden_require(ipc_source "${ipc_old}" "Pinned SendSyncRequest changed")
    # Which guest thread is waiting, not only how long the waits summed to: a frame held up by one
    # thread and a frame with a dozen idle helpers reporting the same total look identical without
    # this, and only one of them can be costing the frame (performance.h).
    string(REPLACE "${ipc_old}" [=[    const auto ipc_start = ::Eden::Performance::NowNs();
    const Result ipc_result = session->SendSyncRequest(kernel, message, buffer_size);
    const long long ipc_ns = ::Eden::Performance::NowNs() - ipc_start;
    ::Eden::Performance::AddNs(::Eden::Performance::guest_ipc_wait, ipc_ns);
    {
        bool fresh = false;
        const unsigned ipc_slot =
            ::Eden::Performance::IpcThreadSlotFor(GetCurrentThread(kernel).GetThreadId(), &fresh);
        if (fresh) {
            if (const auto ipc_name = Core::GetThreadName(&GetCurrentThread(kernel)))
                ::Eden::Performance::SetIpcThreadName(ipc_slot, ipc_name->c_str());
        }
        ::Eden::Performance::AddIpcThread(ipc_slot, ipc_ns);
    }
    R_RETURN(ipc_result);]=] ipc_source "${ipc_source}")
    write_derived("${PORT_BUILD_DIR}/svc_ipc.cpp" "#include \"${EDEN_PORT_DIR}/performance.h\"\n#include \"core/arm/debug.h\"\n${ipc_source}")
    eden_source_override(core hle/kernel/svc/svc_ipc.cpp "${PORT_BUILD_DIR}/svc_ipc.cpp")
endif()
file(READ "${PROJECT_SOURCE_DIR}/src/core/memory.cpp" arena_source)
# An unmap zeroes the entries directly: zero the JIT's direct values first (jit-page-table.cmake).
set(unmap_old "            page_table.entries.ZeroRegion(base, end);\n")
eden_patch(arena_source "${unmap_old}"
    "            if (const auto mirror = page_table.entries.mirror_index; mirror != 0)\n                page_table.entries.ZeroRegion(base + mirror, end + mirror);\n${unmap_old}"
    "Pinned page-table unmap changed")
# Development: guest writes to GPU-tracked pages in detail (performance.h CpuWriteDetail).
set(tracked_old [=[        gpu_device_memory->ApplyOpOnPointer(p, scratch_buffers[core], [&](DAddr address) {
            auto& current_area = rasterizer_write_areas[core];
            PAddr subaddress = address >> YUZU_PAGEBITS;
]=])
set(tracked_new [=[        const bool detail = ::Eden::Performance::cpu_write_detail.load(std::memory_order_relaxed);
        auto& stats = ::Eden::Performance::cpu_write_stats[core];
        const long long detail_start = detail ? ::Eden::Performance::NowNs() : 0;
        SCOPE_EXIT {
            if (detail) {
                stats.tracked.fetch_add(1, std::memory_order_relaxed);
                stats.tracked_ns.fetch_add(::Eden::Performance::NowNs() - detail_start, std::memory_order_relaxed);
            }
        };
        ::Eden::Performance::cpu_write_core = static_cast<unsigned>(core);
        gpu_device_memory->ApplyOpOnPointer(p, scratch_buffers[core], [&](DAddr address) {
            auto& current_area = rasterizer_write_areas[core];
            PAddr subaddress = address >> YUZU_PAGEBITS;
            if (detail && current_area.last_address == subaddress)
                stats.passed.fetch_add(1, std::memory_order_relaxed);
            if (detail && current_area.last_address != subaddress) {
                stats.sizes[size <= 8 ? 0 : size <= 64 ? 1 : size <= 4096 ? 2 : 3].fetch_add(1, std::memory_order_relaxed);
                if (stats.last_page == subaddress)
                    stats.same_page.fetch_add(1, std::memory_order_relaxed);
                else if (stats.last_page + 1 == subaddress)
                    stats.next_page.fetch_add(1, std::memory_order_relaxed);
                stats.last_page = subaddress;
            }
]=])
set(collect_old [=[                if (do_collection) {
                    current_area.last_address = subaddress;
                } else {
                    return;
                }
]=])
set(collect_new [=[                if (do_collection) {
                    current_area.last_address = subaddress;
                } else {
                    if (detail && current_page_table->entries.GetUnchecked(v_address >> YUZU_PAGEBITS).Type() ==
                                      Common::PageType::RasterizerCachedMemory)
                        stats.still_tracked.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
]=])
foreach(pair IN ITEMS tracked collect)
    eden_patch(arena_source "${${pair}_old}" "${${pair}_new}"
        "Pinned HandleRasterizerWrite changed (${pair})")
endforeach()
string(PREPEND arena_source "#include \"${EDEN_PORT_DIR}/performance.h\"\n")
if(EDEN_A32_FASTMEM)
    # The window spans 4 GiB: only 32-bit applications get it as their fastmem arena.
    set(arena_old "        if (process.IsApplication() && Settings::IsFastmemEnabled()) {")
    eden_patch(arena_source "${arena_old}"
        "        if (process.IsApplication() && !process.Is64Bit() && Settings::IsFastmemEnabled()) {"
        "Pinned fastmem arena selection changed")
endif()
write_derived("${PORT_BUILD_DIR}/memory.cpp" "${arena_source}")
eden_source_override(core memory.cpp "${PORT_BUILD_DIR}/memory.cpp")
