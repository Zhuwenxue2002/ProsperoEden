# SPDX-License-Identifier: GPL-3.0-or-later
# Slab allocation constructs C++ objects; returning a slot must release their
# host RAII members as well as the guest resources handled by Finalize().
set(slab_header "core/hle/kernel/k_slab_heap.h")
file(READ "${PROJECT_SOURCE_DIR}/src/${slab_header}" slab_source)
eden_replace_exact(slab_source k_slab_heap.h 1 "    void Free(T* obj) {\n        BaseHeap::Free(obj);"
    "    void Free(T* obj) {\n        std::destroy_at(obj);\n        BaseHeap::Free(obj);")
# The slab heap's lock and a thread's context guard stay spin locks (headless/kernel_spin_lock.h).
set(slab_lock "    std::mutex m_lock;\n")
eden_patch(slab_source "${slab_lock}" "    ::Eden::KernelSpinLock m_lock;\n"
    "Pinned slab heap lock changed")
string(PREPEND slab_source "#include \"${EDEN_PORT_DIR}/kernel_spin_lock.h\"\n")
write_derived("${PORT_BUILD_DIR}/include/${slab_header}" "${slab_source}")
set(thread_header "core/hle/kernel/k_thread.h")
file(READ "${PROJECT_SOURCE_DIR}/src/${thread_header}" thread_source)
set(thread_guard "    std::mutex m_context_guard{};\n")
eden_patch(thread_source "${thread_guard}" "    ::Eden::KernelSpinLock m_context_guard{};\n"
    "Pinned thread context guard changed")
string(PREPEND thread_source "#include \"${EDEN_PORT_DIR}/kernel_spin_lock.h\"\n")
write_derived("${PORT_BUILD_DIR}/include/${thread_header}" "${thread_source}")

# PostDestroy can release an owner process and enter the scheduler using the
# current dummy thread's mutex. Keep that thread alive through this cleanup.
set(slab_helpers "core/hle/kernel/slab_helpers.h")
file(READ "${PROJECT_SOURCE_DIR}/src/${slab_helpers}" helpers_source)
# Both slab helper implementations must release the slot after PostDestroy.
eden_replace_exact(helpers_source slab_helpers.h 2
    "        Free(kernel, static_cast<Derived*>(this));\n        if (is_initialized) {\n            Derived::PostDestroy(kernel, arg);\n        }"
    "        if (is_initialized) {\n            Derived::PostDestroy(kernel, arg);\n        }\n        Free(kernel, static_cast<Derived*>(this));")
write_derived("${PORT_BUILD_DIR}/include/${slab_helpers}" "${helpers_source}")

# Finish queued process/thread finalizers before shutting down their kernel
# dependencies or reusing slab storage for the next session.
set(worker_header "core/hle/kernel/k_worker_task_manager.h")
file(READ "${PROJECT_SOURCE_DIR}/src/${worker_header}" worker_source)
eden_replace_exact(worker_source k_worker_task_manager.h 1
    "    KWorkerTaskManager();" "    KWorkerTaskManager();\n    void WaitForRequests() { m_waiting_thread.WaitForRequests(); }")
write_derived("${PORT_BUILD_DIR}/include/${worker_header}" "${worker_source}")

# Keep service threads until their outer callbacks and C++ destructors finish.
# Finalization can wait for process/page-table light locks. Holding the outer
# scheduler lock postpones that wait until its stack-owned queue is already gone.
file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/kernel/k_thread.cpp" thread_source)
set(old_finish [=[        // Acquire the scheduler lock.
        KScopedSchedulerLock sl{kernel};

        // Signal.
        m_signaled = true;
        KSynchronizationObject::NotifyAvailable(kernel);

        // Close the thread.
        this->Close(kernel);]=])
eden_patch(thread_source "${old_finish}"
    [=[        {
            KScopedSchedulerLock sl{kernel};
            m_signaled = true;
            KSynchronizationObject::NotifyAvailable(kernel);
        }

        // Finalization may block; scheduling must be enabled here.
        this->Close(kernel);]=]
    "Pinned thread termination changed; review finalization lock scope.")

# Which guest thread was blocked, on what, and for how long. A core with nothing to run reads the
# same whether its thread is asleep until a timeout or waiting on something only the GPU thread can
# signal, and only one of those is ours to fix. BeginWait stamps the thread; SetState is the single
# place the wait reason is cleared, so the reason read there is the one the wait actually ran under.
set(wait_begin [=[    void KThread::BeginWait(KernelCore& kernel, KThreadQueue* queue) {
        // Set our state as waiting.
        this->SetState(kernel, ThreadState::Waiting);

        // Set our wait queue.
        m_wait_queue = queue;
    }]=])
eden_patch(thread_source "${wait_begin}" [=[    void KThread::BeginWait(KernelCore& kernel, KThreadQueue* queue) {
        // Set our state as waiting.
        this->SetState(kernel, ThreadState::Waiting);

        // Set our wait queue.
        m_wait_queue = queue;

        // No name lookup here: this runs under the scheduler lock, and a thread's name lives in
        // guest memory. Every thread that matters sends requests, so the IPC path names it.
        // Counted in development builds only (performance.h, dev_marks).
        if (::Eden::Performance::dev_marks.load(std::memory_order_relaxed))
            ::Eden::Performance::WaitBegin(GetThreadId(), ::Eden::Performance::NowNs());
    }]=]
    "Pinned KThread::BeginWait changed")

set(wait_end [=[    void KThread::SetState(KernelCore& kernel, ThreadState state) {
        KScopedSchedulerLock sl{kernel};
        // Clear debugging state
        this->SetWaitReasonForDebugging({});
        const ThreadState old_state = m_thread_state.load(std::memory_order_relaxed);]=])
eden_patch(thread_source "${wait_end}" [=[    void KThread::SetState(KernelCore& kernel, ThreadState state) {
        KScopedSchedulerLock sl{kernel};
        // Close any wait this thread was under. SetState is the only place the reason is cleared,
        // so reading it here attributes the wait to the reason it ran under (performance.h).
        const bool marks = ::Eden::Performance::dev_marks.load(std::memory_order_relaxed);
        if (const auto wait_reason = this->GetWaitReasonForDebugging();
            marks && wait_reason != ThreadWaitReasonForDebugging::None) {
            const auto* waker = GetCurrentThreadPointer(kernel);
            ::Eden::Performance::WaitEnd(GetThreadId(), static_cast<unsigned>(wait_reason),
                                         ::Eden::Performance::NowNs(),
                                         waker ? waker->GetThreadId() : 0);
        }
        // Clear debugging state
        this->SetWaitReasonForDebugging({});
        const ThreadState old_state = m_thread_state.load(std::memory_order_relaxed);
        // Only the transition into Runnable is stamped: a thread already running that gets
        // re-marked Runnable must not report its own remaining execution as time spent waiting to
        // be scheduled (performance.h).
        if (marks && (old_state & ThreadState::Mask) != ThreadState::Runnable &&
            (state & ThreadState::Mask) == ThreadState::Runnable) {
            ::Eden::Performance::NoteRunnable(GetThreadId(), ::Eden::Performance::NowNs());
        }]=]
    "Pinned KThread::SetState changed")

write_derived("${PORT_BUILD_DIR}/k_thread.cpp" "#include \"${EDEN_PORT_DIR}/performance.h\"\n${thread_source}")
eden_source_override(core hle/kernel/k_thread.cpp "${PORT_BUILD_DIR}/k_thread.cpp")

# Game exit: the application's page table frees every physical page it maps (~1 s for a 4 GiB
# game) although the kernel shutdown that finalizes it recreates the memory manager at the next
# initialization. Skip those frees during a kernel shutdown; an in-game process exit (applets)
# still frees its pages.
file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/kernel/k_page_table_base.cpp" page_table_source)
set(page_free_old [=[        // Get physical pages.
        KPageGroup pg(m_system.Kernel(), m_block_info_manager);
        this->MakePageGroup(pg, addr, size / PageSize);

        // Free the pages.
        pg.CloseAndReset(m_system.Kernel());
    };]=])
eden_patch(page_table_source "${page_free_old}" [=[        // The memory manager is recreated after a kernel shutdown.
        if (m_system.Kernel().IsShuttingDown()) {
            return;
        }

        // Get physical pages.
        KPageGroup pg(m_system.Kernel(), m_block_info_manager);
        this->MakePageGroup(pg, addr, size / PageSize);

        // Free the pages.
        pg.CloseAndReset(m_system.Kernel());
    };]=]
    "Pinned page table finalization changed")
write_derived("${PORT_BUILD_DIR}/k_page_table_base.cpp" "${page_table_source}")
eden_source_override(core hle/kernel/k_page_table_base.cpp "${PORT_BUILD_DIR}/k_page_table_base.cpp")

# A server's stopped flag only covers its inner request loop; stopping the CPU
# immediately after it fires can abandon the applet destructor mid-cleanup.
file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/kernel/kernel.cpp" kernel_source)
# The guest's memory is backed where it is used (src/memory_pages.cpp). Here: everything outside
# the pools, as soon as the kernel knows where the pools are and before its first write (the
# slab heaps). A pool's pages follow when they are handed out (k_memory_manager.cpp below).
set(guest_backing_site "        DeriveInitialMemoryLayout();\n        Init::InitializeSlabHeaps(system, *memory_layout);")
eden_patch(kernel_source "${guest_backing_site}"
    [=[        DeriveInitialMemoryLayout();
        for (const auto& region : memory_layout->GetPhysicalMemoryRegionTree()) {
            const u64 dram = Core::DramMemoryMap::Base;
            if (region.IsDerivedFrom(KMemoryRegionType_DramUserPool) || region.GetLastAddress() < dram) continue;
            const u64 start = std::max<u64>(region.GetAddress(), dram);
            ::Common::CommitGuestMemory(start - dram, region.GetLastAddress() - start + 1);
        }
        Init::InitializeSlabHeaps(system, *memory_layout);]=]
    "Pinned kernel start changed; review where the guest's memory is backed.")
string(PREPEND kernel_source "#include <algorithm>\n#include <cstddef>\n#include <cstdint>\n#include \"core/device_memory.h\"\nimport common.memory;\n")
file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/kernel/k_memory_manager.cpp" pool_source)
string(PREPEND pool_source "#include <cstddef>\n#include <cstdint>\nimport common.memory;\n")
# Its two places: a run of pages in one piece, and the blocks of a page group.
set(continuous_site "    // If we failed to allocate, quit now.\n    if (allocated_block == 0) {\n        return 0;\n    }\n")
set(group_site "                KPhysicalAddress allocated_block = cur_manager->AllocateBlock(index, random);\n                if (allocated_block == 0) {\n                    break;\n                }\n")
eden_patch(pool_source "${continuous_site}"
    "${continuous_site}    ::Common::CommitGuestMemoryOnHandOut(GetInteger(allocated_block) - Core::DramMemoryMap::Base, num_pages * PageSize);\n"
    "Pinned contiguous guest page allocation changed")
eden_patch(pool_source "${group_site}"
    "${group_site}                ::Common::CommitGuestMemoryOnHandOut(GetInteger(allocated_block) - Core::DramMemoryMap::Base, pages_per_alloc * PageSize);\n"
    "Pinned guest page group allocation changed")
# With the guest's memory as a service (src/guest_memory_service.inc), a page filled with zeroes
# where the slot still shows the zero block is left alone, and pages the guest's kernel frees
# give whole slots back.
set(optimized_fill_site "            std::memset(ptr + offset * PageSize, fill_pattern, PageSize);")
eden_patch(pool_source "${optimized_fill_site}"
    "            ::Common::FillGuestMemory(ptr + offset * PageSize, fill_pattern, PageSize);"
    "Pinned optimized allocation fill changed; review the guest memory service.")
write_derived("${PORT_BUILD_DIR}/k_memory_manager.cpp" "${pool_source}")
file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/kernel/k_page_heap.cpp" page_heap_source)
set(page_heap_free_site "void KPageHeap::Free(KPhysicalAddress addr, size_t num_pages) {\n    // Freeing no pages is a no-op.\n    if (num_pages == 0) {\n        return;\n    }\n")
eden_patch(page_heap_source "${page_heap_free_site}"
    "${page_heap_free_site}    ::Common::GuestMemoryFreed(GetInteger(addr) - Core::DramMemoryMap::Base, num_pages * PageSize);\n"
    "Pinned page heap free changed; review the guest memory service.")
string(PREPEND page_heap_source "#include <cstddef>\n#include <cstdint>\n#include \"core/device_memory.h\"\nimport common.memory;\n")
write_derived("${PORT_BUILD_DIR}/k_page_heap.cpp" "${page_heap_source}")
eden_source_override(core hle/kernel/k_memory_manager.cpp "${PORT_BUILD_DIR}/k_memory_manager.cpp")
eden_source_override(core hle/kernel/k_page_heap.cpp "${PORT_BUILD_DIR}/k_page_heap.cpp")
string(REPLACE "    void Shutdown(KernelCore& kernel) {" "    void Shutdown(KernelCore& kernel) {\n        worker_task_manager.WaitForRequests();" kernel_source "${kernel_source}")
# RunOnGuestCoreProcess drops Create's reference on scope exit. Keep a separate
# reference for CloseServices until it has waited for the stopped thread.
string(REPLACE "    ASSERT(R_SUCCEEDED(thread->Run(*this)));\n}"
    "    ASSERT(thread->Open(*this));\n    impl->service_threads.push_back(thread);\n    ASSERT(R_SUCCEEDED(thread->Run(*this)));\n}" kernel_source "${kernel_source}")
string(REPLACE "    std::mutex server_lock;" "    std::vector<KThread*> service_threads;\n    bool services_closing = false;\n    std::mutex server_lock;" kernel_source "${kernel_source}")
string(REPLACE "    void Initialize(KernelCore& kernel) {"
    "    void Initialize(KernelCore& kernel) {\n        services_closing = false;" kernel_source "${kernel_source}")
string(REPLACE "        {\n            std::scoped_lock lk{server_lock};\n            server_managers.clear();\n        }"
    [=[        decltype(server_managers) closing_managers;
        {
            std::scoped_lock lk{server_lock};
            services_closing = true;
            closing_managers.swap(server_managers);
        }
        for (auto& manager : closing_managers) manager->RequestStop();
        closing_managers.clear();
        for (auto* thread : service_threads) {
            s32 index;
            KSynchronizationObject* objects[] = {thread};
            ASSERT(KSynchronizationObject::Wait(system.Kernel(), &index, objects, 1, -1).IsSuccess());
            thread->Close(system.Kernel());
        }
        service_threads.clear();]=] kernel_source "${kernel_source}")
if(EDEN_DEV_PROFILE)
    # Development: time the service shutdown phases and every slow manager destruction, named by
    # the service process that ran it.
    string(PREPEND kernel_source "#include <algorithm>\n#include <chrono>\n#include <cstdio>\n#include <string>\n")
    string(REPLACE "    bool services_closing = false;" "    bool services_closing = false;\n    std::vector<std::string> server_names;" kernel_source "${kernel_source}")
    string(REPLACE "            impl->server_managers.emplace_back(std::move(server_manager));\n        }"
        [=[            impl->server_managers.emplace_back(std::move(server_manager));
            auto* eden_process = GetCurrentProcessPointer(*this);
            impl->server_names.emplace_back(eden_process ? eden_process->GetName() : "?");
        }]=] kernel_source "${kernel_source}")
    string(REPLACE [=[        decltype(server_managers) closing_managers;
        {
            std::scoped_lock lk{server_lock};
            services_closing = true;
            closing_managers.swap(server_managers);
        }
        for (auto& manager : closing_managers) manager->RequestStop();
        closing_managers.clear();
        for (auto* thread : service_threads) {
            s32 index;
            KSynchronizationObject* objects[] = {thread};
            ASSERT(KSynchronizationObject::Wait(system.Kernel(), &index, objects, 1, -1).IsSuccess());
            thread->Close(system.Kernel());
        }
        service_threads.clear();]=] [=[        using EdenClock = std::chrono::steady_clock;
        const auto eden_ms = [](EdenClock::time_point from) {
            return std::chrono::duration<double, std::milli>(EdenClock::now() - from).count();
        };
        const auto eden_start = EdenClock::now();
        decltype(server_managers) closing_managers;
        decltype(server_names) closing_names;
        {
            std::scoped_lock lk{server_lock};
            services_closing = true;
            closing_managers.swap(server_managers);
            closing_names.swap(server_names);
        }
        const double eden_lock_ms = eden_ms(eden_start);
        const size_t eden_count = closing_managers.size();
        auto eden_phase = EdenClock::now();
        double eden_stop_worst = 0;
        for (auto& manager : closing_managers) {
            const auto eden_one = EdenClock::now();
            manager->RequestStop();
            eden_stop_worst = std::max(eden_stop_worst, eden_ms(eden_one));
        }
        const double eden_stop_ms = eden_ms(eden_phase);
        eden_phase = EdenClock::now();
        double eden_worst = 0;
        for (size_t i = 0; i < closing_managers.size(); ++i) {
            const auto eden_one = EdenClock::now();
            closing_managers[i].reset();
            const double ms = eden_ms(eden_one);
            eden_worst = std::max(eden_worst, ms);
            if (ms >= 20.0) {
                std::fprintf(stderr, "EDEN_SHUTDOWN_MANAGER index=%zu name=%s ms=%.1f\n", i,
                             i < closing_names.size() ? closing_names[i].c_str() : "?", ms);
            }
        }
        closing_managers.clear();
        const double eden_destroy_ms = eden_ms(eden_phase);
        eden_phase = EdenClock::now();
        double eden_wait_worst = 0;
        const size_t eden_threads = service_threads.size();
        for (auto* thread : service_threads) {
            const auto eden_one = EdenClock::now();
            s32 index;
            KSynchronizationObject* objects[] = {thread};
            ASSERT(KSynchronizationObject::Wait(system.Kernel(), &index, objects, 1, -1).IsSuccess());
            thread->Close(system.Kernel());
            eden_wait_worst = std::max(eden_wait_worst, eden_ms(eden_one));
        }
        service_threads.clear();
        std::fprintf(stderr, "EDEN_SHUTDOWN_SERVICES managers=%zu threads=%zu lock_ms=%.1f stop_ms=%.1f "
                     "worst_stop_ms=%.1f destroy_ms=%.1f worst_manager_ms=%.1f wait_ms=%.1f "
                     "worst_wait_ms=%.1f total_ms=%.1f\n", eden_count, eden_threads, eden_lock_ms,
                     eden_stop_ms, eden_stop_worst, eden_destroy_ms, eden_worst, eden_ms(eden_phase),
                     eden_wait_worst, eden_ms(eden_start));]=] kernel_source "${kernel_source}")
    # Development: time the kernel teardown steps after the services close (>= 20 ms each), and
    # the cost of an unbuffered stderr line on the console.
    eden_patch(kernel_source [=[    void Shutdown(KernelCore& kernel) {
        worker_task_manager.WaitForRequests();]=] [=[    void Shutdown(KernelCore& kernel) {
        auto eden_last = std::chrono::steady_clock::now();
        const auto eden_mark = [&eden_last](const char* step) {
            const auto now = std::chrono::steady_clock::now();
            const double ms = std::chrono::duration<double, std::milli>(now - eden_last).count();
            if (ms >= 20.0) std::fprintf(stderr, "EDEN_SHUTDOWN_KERNEL step=%s ms=%.1f\n", step, ms);
            eden_last = std::chrono::steady_clock::now();
        };
        {
            const auto probe = std::chrono::steady_clock::now();
            for (int line = 0; line < 20; ++line) std::fprintf(stderr, "EDEN_SHUTDOWN_WRITE_PROBE line=%d\n", line);
            std::fprintf(stderr, "EDEN_SHUTDOWN_WRITE_PROBE lines=20 ms=%.1f\n",
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - probe).count());
            eden_last = std::chrono::steady_clock::now();
        }
        worker_task_manager.WaitForRequests();
        eden_mark("worker_tasks");]=])
    eden_patch(kernel_source [=[        CloseServices();

        if (application_process) {
            application_process->Close(system.Kernel());
            application_process = nullptr;
        }
]=] [=[        CloseServices();
        eden_mark("close_services");

        if (application_process) {
            application_process->Close(system.Kernel());
            application_process = nullptr;
        }
        eden_mark("application_process");
]=])
    eden_patch(kernel_source [=[        CleanupObject(system_resource_limit);
]=] [=[        CleanupObject(system_resource_limit);
        eden_mark("persistent_objects");
]=])
    eden_patch(kernel_source [=[            schedulers[core_id].reset();
        }
]=] [=[            schedulers[core_id].reset();
        }
        eden_mark("schedulers");
]=])
    eden_patch(kernel_source [=[                registered_in_use_objects.clear();
            }
        }
]=] [=[                registered_in_use_objects.clear();
            }
        }
        eden_mark("in_use_objects");
]=])
    eden_patch(kernel_source [=[        global_object_list_container.reset();
]=] [=[        global_object_list_container.reset();
        eden_mark("object_container");
]=])
    eden_patch(kernel_source [=[        hardware_timer.reset();
]=] [=[        hardware_timer.reset();
        eden_mark("hardware_timer");
]=])
endif()
if(EDEN_DEV_PROFILE)
    # Development: time the application process teardown steps (>= 20 ms each).
    file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/kernel/k_process.cpp" process_source)
    string(PREPEND process_source "#include <chrono>\n#include <cstdio>\n")
    # First occurrence after KProcess::Finalize only: the comments recur in other functions.
    function(eden_patch_process match replacement)
        string(FIND "${process_source}" "void KProcess::Finalize(KernelCore& kernel) {" finalize_at)
        if(finalize_at LESS 0)
            message(FATAL_ERROR "Pinned KProcess::Finalize signature changed")
        endif()
        string(SUBSTRING "${process_source}" ${finalize_at} -1 tail)
        string(FIND "${tail}" "${match}" found_at)
        if(found_at LESS 0)
            message(FATAL_ERROR "Pinned process finalization changed")
        endif()
        math(EXPR found_at "${finalize_at} + ${found_at}")
        string(LENGTH "${match}" match_length)
        math(EXPR after_at "${found_at} + ${match_length}")
        string(SUBSTRING "${process_source}" 0 ${found_at} head)
        string(SUBSTRING "${process_source}" ${after_at} -1 rest)
        set(process_source "${head}${replacement}${rest}" PARENT_SCOPE)
    endfunction()
    eden_patch_process([=[void KProcess::Finalize(KernelCore& kernel) {
    // Delete the process local region.
    this->DeleteThreadLocalRegion(kernel, m_plr_address);
]=] [=[void KProcess::Finalize(KernelCore& kernel) {
    auto eden_last = std::chrono::steady_clock::now();
    const auto eden_mark = [&eden_last](const char* step) {
        const auto now = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - eden_last).count();
        if (ms >= 20.0) std::fprintf(stderr, "EDEN_SHUTDOWN_PROCESS step=%s ms=%.1f\n", step, ms);
        eden_last = std::chrono::steady_clock::now();
    };
    // Delete the process local region.
    this->DeleteThreadLocalRegion(kernel, m_plr_address);
    eden_mark("local_region");
]=])
    eden_patch_process([=[    m_page_table.Finalize();
]=] [=[    eden_mark("used_memory_size");
    m_page_table.Finalize();
    eden_mark("page_table");
]=])
    eden_patch_process([=[    // Free all shared memory infos.
]=] [=[    eden_mark("system_resource");
    // Free all shared memory infos.
]=])
    eden_patch_process([=[    // Our thread local page list must be empty at this point.
]=] [=[    eden_mark("shared_memory");
    // Our thread local page list must be empty at this point.
]=])
    eden_patch_process([=[    // Clear expensive resources, as the destructor is not called for guest objects.
    for (auto& interface : m_arm_interfaces) {
        interface.reset();
    }
    m_exclusive_monitor.reset();
]=] [=[    eden_mark("resource_limit");
    // Clear expensive resources, as the destructor is not called for guest objects.
    for (auto& interface : m_arm_interfaces) {
        interface.reset();
    }
    eden_mark("arm_interfaces");
    m_exclusive_monitor.reset();
    eden_mark("exclusive_monitor");
]=])
    write_derived("${PORT_BUILD_DIR}/k_process.cpp" "${process_source}")
    eden_source_override(core hle/kernel/k_process.cpp "${PORT_BUILD_DIR}/k_process.cpp")
endif()
# Never wait for service fibers while holding their registration mutex. A late
# registration keeps caller ownership, stops, and runs its normal completion path.
string(REPLACE "        if (impl->is_shutting_down) {\n            return;\n        }\n\n        impl->server_managers.emplace_back(std::move(server_manager));"
    "        if (!impl->services_closing && !impl->is_shutting_down) {\n            impl->server_managers.emplace_back(std::move(server_manager));\n        }" kernel_source "${kernel_source}")
string(REPLACE "    manager->LoopProcess();" "    if (server_manager) manager->RequestStop();\n    manager->LoopProcess();" kernel_source "${kernel_source}")
set(server_header "core/hle/service/server_manager.h")
file(READ "${PROJECT_SOURCE_DIR}/src/${server_header}" server_header_source)
eden_replace_exact(server_header_source server_manager.h 1
    "    Result LoopProcess();" "    void RequestStop();\n    Result LoopProcess();")
if(EDEN_DEV_PROFILE)
    eden_replace_exact(server_header_source server_manager.h 1
        "    Mutex m_selection_mutex;" "    Mutex m_selection_mutex;\n    std::string m_eden_names;")
endif()
write_derived("${PORT_BUILD_DIR}/include/${server_header}" "${server_header_source}")
file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/service/server_manager.cpp" server_source)
eden_replace_exact(server_source server_manager.cpp 1
    "ServerManager::~ServerManager() {\n    // Signal stop.\n    m_stop_source.request_stop();\n    m_wakeup_event->Signal(m_system.Kernel());"
    "void ServerManager::RequestStop() {\n    m_stop_source.request_stop();\n    m_wakeup_event->Signal(m_system.Kernel());\n}\n\nServerManager::~ServerManager() {\n    RequestStop();")
if(EDEN_DEV_PROFILE)
    # Development: split a slow manager destruction into its phases.
    string(PREPEND server_source "#include <chrono>\n#include <cstdio>\n")
    eden_patch(server_source [=[    // Add the new server to sm: and get the moved server port.
    Kernel::KServerPort* server_port{};]=] [=[    // Add the new server to sm: and get the moved server port.
    Kernel::KServerPort* server_port{};
    m_eden_names += service_name + " ";]=])
    eden_patch(server_source [=[    // Create a new port.
    auto* port = Kernel::KPort::Create(m_system.Kernel());]=] [=[    // Create a new port.
    auto* port = Kernel::KPort::Create(m_system.Kernel());
    m_eden_names += service_name + " ";]=])
    eden_patch(server_source [=[ServerManager::~ServerManager() {
    RequestStop();]=] [=[ServerManager::~ServerManager() {
    RequestStop();
    const auto eden_t0 = std::chrono::steady_clock::now();]=])
    eden_patch(server_source [=[    m_stopped.Wait();
    m_threads.clear();]=] [=[    m_stopped.Wait();
    const auto eden_t1 = std::chrono::steady_clock::now();
    m_threads.clear();
    const auto eden_t2 = std::chrono::steady_clock::now();]=])
    eden_patch(server_source [=[    // Clean up sessions.]=] [=[    const auto eden_t3 = std::chrono::steady_clock::now();
    size_t eden_sessions = 0;
    // Clean up sessions.]=])
    eden_patch(server_source [=[        delete session;
    }

    // Close wakeup event.]=] [=[        delete session;
        ++eden_sessions;
    }
    const auto eden_t4 = std::chrono::steady_clock::now();

    // Close wakeup event.]=])
    eden_patch(server_source [=[        // Write event is owned by ServiceManager
    }
}]=] [=[        // Write event is owned by ServiceManager
    }
    const auto eden_t5 = std::chrono::steady_clock::now();
    const auto eden_span = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    if (eden_span(eden_t0, eden_t5) >= 10.0) {
        std::fprintf(stderr, "EDEN_SHUTDOWN_DTOR manager=%p services=%s stopped=%.1f threads=%.1f ports=%.1f sessions=%.1f n=%zu events=%.1f\n",
                     static_cast<void*>(this), m_eden_names.c_str(), eden_span(eden_t0, eden_t1), eden_span(eden_t1, eden_t2),
                     eden_span(eden_t2, eden_t3), eden_span(eden_t3, eden_t4), eden_sessions, eden_span(eden_t4, eden_t5));
    }
}]=])
endif()
write_derived("${PORT_BUILD_DIR}/server_manager.cpp" "${server_source}")
eden_source_override(core hle/service/server_manager.cpp "${PORT_BUILD_DIR}/server_manager.cpp")
foreach(thread main_thread idle_thread)
    string(REPLACE "            KThread::Register(system.Kernel(), ${thread});"
        "            KThread::Register(system.Kernel(), ${thread});\n            system.Kernel().RegisterInUseObject(${thread});" kernel_source "${kernel_source}")
endforeach()
# Shutdown fibers never call ExitThread. Their original array-held reference
# keeps them alive until CPU joins; balance Run()'s additional reference here.
string(REPLACE "    for (auto* thread : impl->shutdown_threads)\n        void(thread->Run(*this));"
    "    for (auto* thread : impl->shutdown_threads) {\n        ASSERT(thread->Run(*this).IsSuccess());\n        thread->Close(*this);\n    }" kernel_source "${kernel_source}")
write_derived("${PORT_BUILD_DIR}/kernel.cpp" "${kernel_source}")
eden_source_override(core hle/kernel/kernel.cpp "${PORT_BUILD_DIR}/kernel.cpp")
