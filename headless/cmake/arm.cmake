# SPDX-License-Identifier: GPL-3.0-or-later
# Carry both qualified JIT configuration changes into the real core wrappers.
# Generate local derivatives; the pinned dependency itself remains unchanged.
# These edits operate on the current wrapper in the loop below. Keep callback
# signatures separate from the generated development probes.
macro(eden_count_a32_callback counter signature)
    eden_replace_exact(wrapper "${relative}" 1 "${signature} {"
        "${signature} {\n    ::Eden::Performance::CountJit(::Eden::Performance::jit_callbacks[m_parent.m_core_index].${counter});")
endmacro()

macro(eden_watch_a64_write signature byte_count expression)
    set(write_head "DynarmicCallbacks64::${signature} {\n")
    eden_replace_exact(wrapper "${relative}" 1 "${write_head}"
        "${write_head}    if (::Eden::Watch::Hit(vaddr, ${byte_count})) ::Eden::Watch::Report(vaddr, ${byte_count}, u64(${expression}), ${watch_context});\n")
endmacro()

option(EDEN_INLINE_EXCLUSIVES "Inline page-table exclusive accesses" ON)
foreach(bits 32 64)
    set(relative "arm/dynarmic/arm_dynarmic_${bits}.cpp")
    file(READ "${PROJECT_SOURCE_DIR}/src/core/${relative}" wrapper)
    eden_replace_exact(wrapper "${relative}" 1
        "Common::PageTable::SIGN_BIT" "std::countl_zero(Common::PageTable::ATTRIBUTE_MASK)")
    # The JIT's direct page table when the process has one (headless/jit-page-table.cmake).
    set(direct_anchor "            config.page_table_sign_extension = std::uint8_t(std::countl_zero(Common::PageTable::ATTRIBUTE_MASK));\n        }\n")
    eden_patch(wrapper "${direct_anchor}"
        "${direct_anchor}        if (void* const direct = page_table->DirectTable()) {\n            config.page_table = reinterpret_cast<decltype(config.page_table)>(direct);\n            config.page_table_pointer_mask = 0;\n            config.page_table_marked_bit = std::nullopt;\n            config.page_table_sign_extension = std::nullopt;\n        }\n"
        "Pinned page-table JIT configuration changed (${bits})")
    # Without fastmem every LDREX/STREX left JIT code through a callback under the
    # global monitor lock (~7,000 pairs/frame in a measured racing game). The exclusive
    # emitter in dynarmic.cmake supports page-table addresses for A64 and A32 (atomic loops,
    # 1-4 cores).
    if(EDEN_INLINE_EXCLUSIVES)
        foreach(spacing "  " " ")
            string(REPLACE "config.fastmem_exclusive_access = config.fastmem_pointer${spacing}!= std::nullopt;"
                "config.fastmem_exclusive_access = true;" wrapper "${wrapper}")
        endforeach()
        eden_require(wrapper "config.fastmem_exclusive_access = true;"
            "Pinned exclusive-access configuration changed")
        # Eden's Unsafe CPU mode (Settings > Performance > Faster CPU emulation) clears this again, twice:
        # cpuopt_unsafe_host_mmu is false on every platform but Apple, Linux, Android and Windows, so the
        # Unsafe case and the closing IsFastmemEnabled() check both drop fastmem_exclusive_access, and every
        # LDXR/STXR then left JIT code for the global-monitor helpers (14% of the core time in one game,
        # measured). The pointer reset stays; the inline page-table path needs no fastmem pointer.
        set(unsafe_old "        if (!Settings::values.cpuopt_unsafe_host_mmu) {\n            config.fastmem_pointer = std::nullopt;\n            config.fastmem_exclusive_access = false;\n        }")
        set(unsafe_new "        if (!Settings::values.cpuopt_unsafe_host_mmu) {\n            config.fastmem_pointer = std::nullopt;\n        }")
        set(final_old "    if (!Settings::IsFastmemEnabled()) {\n        config.fastmem_pointer = std::nullopt;\n        config.fastmem_exclusive_access = false;\n    }")
        set(final_new "    if (!Settings::IsFastmemEnabled()) {\n        config.fastmem_pointer = std::nullopt;\n    }")
        foreach(pair IN ITEMS unsafe final)
            eden_patch(wrapper "${${pair}_old}" "${${pair}_new}"
                "Pinned Unsafe CPU mode fastmem handling changed (${pair}, arm_dynarmic_${bits})")
        endforeach()
    endif()
    # Guest cores 0-2 share a 640 MiB code budget. A64: 256/192/192, since a large
    # open-world game's workers filled 64 MiB on cores 1/2 and evacuated whole caches
    # while streaming. A32 keeps the qualified 512/64/64.
    # Only the active architecture allocates these caches; core3/host stay 16 MiB.
    if(NOT PS5_NATIVE)
        set(jit_cache_sizes "16_MiB")
    elseif(bits EQUAL 64)
        set(jit_cache_sizes "m_core_index == 0 ? 256_MiB : m_core_index < 3 ? 192_MiB : 16_MiB")
    else()
        set(jit_cache_sizes "m_core_index == 0 ? 512_MiB : m_core_index < 3 ? 64_MiB : 16_MiB")
    endif()
    eden_replace_exact(wrapper "${relative}" 1 "std::uint32_t(512_MiB)" "std::uint32_t(${jit_cache_sizes})")
    set(derived "${PORT_BUILD_DIR}/arm_dynarmic_${bits}.cpp")
    # The overlay's four core loads (performance.h, SampleCoreCpu): each core reads its own CPU
    # time after a run when the overlay has asked, which on the console only the thread itself
    # can. The development build reads more at the same place (SampleCpu, below). Only the
    # console's app has the overlay and links performance.cpp; the PC checks link this core without it.
    if(PS5_NATIVE AND NOT EDEN_DEV_PROFILE)
        string(PREPEND wrapper "#include \"${EDEN_PORT_DIR}/performance.h\"\n")
        if(bits EQUAL 64)
            # Upstream now runs the core through a multicore compile gate. Keep one CPU-time
            # reading after every JIT run, whether the core entered it directly or after a stall.
            set(core_run_begin "HaltReason ArmDynarmic64::RunThread(Kernel::KThread* thread) {")
            set(core_run_end "void DynarmicCallbacks64::CompileBegin() {")
            set(core_run_body [=[HaltReason ArmDynarmic64::RunThread(Kernel::KThread* thread) {
    m_jit->ClearExclusiveState();
    for (;;) {
        if (m_gate != nullptr) {
            while (m_gate->stalls.load(std::memory_order_acquire) != 0) {
#if defined(__x86_64__) || defined(_M_X64)
                _mm_pause();
#endif
            }
        }
        const auto halt = m_jit->Run();
        ::Eden::Performance::SampleCoreCpu(m_core_index);
        if (m_gate == nullptr) {
            return TranslateHaltReason(halt);
        }
        if (halt != StallHalt) {
            return TranslateHaltReason(halt & ~StallHalt);
        }
    }
}

]=])
            eden_replace_block(wrapper "${core_run_begin}" "${core_run_end}" "${core_run_body}")
        else()
            set(core_run_site "    return TranslateHaltReason(m_jit->Run());")
            eden_patch(wrapper "${core_run_site}"
                "    const auto halt = m_jit->Run();
    ::Eden::Performance::SampleCoreCpu(m_core_index);
    return TranslateHaltReason(halt);"
                "Pinned RunThread dispatch changed; the overlay's core loads read there")
        endif()
    endif()
    if(EDEN_DEV_PROFILE)
        string(PREPEND wrapper "#include \"${EDEN_PORT_DIR}/performance.h\"\n")
        if(bits EQUAL 64)
            # The development build samples after every JIT run too; the gate adds a wait
            # before the run, not a second run.
            set(core_run_begin "HaltReason ArmDynarmic64::RunThread(Kernel::KThread* thread) {")
            set(core_run_end "void DynarmicCallbacks64::CompileBegin() {")
            set(core_run_body [=[HaltReason ArmDynarmic64::RunThread(Kernel::KThread* thread) {
    m_jit->ClearExclusiveState();
    const auto guest_tid = thread ? thread->GetThreadId() : 0;
    for (;;) {
        if (m_gate != nullptr) {
            while (m_gate->stalls.load(std::memory_order_acquire) != 0) {
#if defined(__x86_64__) || defined(_M_X64)
                _mm_pause();
#endif
            }
        }
        ::Eden::Performance::NoteRunning(guest_tid, ::Eden::Performance::NowNs());
        const auto halt = m_jit->Run();
        ::Eden::Performance::SampleCpu(m_core_index, guest_tid, m_jit->GetPC(), GetSvcNumber(), m_jit->GetFpcr());
        if (m_gate == nullptr) {
            return TranslateHaltReason(halt);
        }
        if (halt != StallHalt) {
            return TranslateHaltReason(halt & ~StallHalt);
        }
    }
}

]=])
            eden_replace_block(wrapper "${core_run_begin}" "${core_run_end}" "${core_run_body}")
        else()
            set(sample_pc "m_jit->Regs()[15]")
            set(sample_fp "m_jit->Fpscr()")
            # NoteRunning must sit before Run(): stamped at SetState, consumed on entry, so the
            # delta is time spent runnable-but-unscheduled. After Run() it would also count the
            # slice the thread then executes, which for a main loop is the larger half.
            string(REPLACE "    return TranslateHaltReason(m_jit->Run());"
                "    const auto guest_tid = thread ? thread->GetThreadId() : 0;\n    ::Eden::Performance::NoteRunning(guest_tid, ::Eden::Performance::NowNs());\n    const auto halt = m_jit->Run();\n    ::Eden::Performance::SampleCpu(m_core_index, guest_tid, ${sample_pc}, GetSvcNumber(), ${sample_fp});\n    return TranslateHaltReason(halt);"
                wrapper "${wrapper}")
        endif()
        eden_require(wrapper "NoteRunning(guest_tid" "Pinned RunThread dispatch sampling changed")
        if(bits EQUAL 32)
            eden_count_a32_callback(reads "u64 DynarmicCallbacks32::MemoryRead(u32 vaddr, size_t size)")
            eden_count_a32_callback(writes
                "void DynarmicCallbacks32::MemoryWrite(Dynarmic::A32::VAddr vaddr, u64 value, size_t size)")
            foreach(width IN ITEMS 8 16 32 64)
                eden_count_a32_callback(exclusive_writes
                    "bool DynarmicCallbacks32::MemoryWriteExclusive${width}(u32 vaddr, u${width} value, u${width} expected)")
            endforeach()
        endif()
        string(REPLACE "    m_jit.emplace(config);"
            "    std::printf(\"EDEN_DEV_JIT bits=${bits} core=%zu cache=%u\\n\", m_core_index, config.code_cache_size);\n    m_jit.emplace(config);"
            wrapper "${wrapper}")
        if(bits EQUAL 64)
            # Guest calls through null pointers (seen in a boot race):
            # dump the guest code around the return chain for offline disassembly.
            set(no_execute "        LOG_CRITICAL(Core_ARM, \"Cannot execute instruction at unmapped address {:#016x}\", pc);\n")
            eden_patch(wrapper "${no_execute}"
                "${no_execute}        ::Eden::CrashSite::Dump(m_memory, *m_parent.m_jit);\n        ::Eden::CrashSite::DumpThreads(\"fault\", *m_process);\n"
                "Pinned no-execute fault handler changed")
            string(PREPEND wrapper "#include \"${EDEN_PORT_DIR}/crash_site.h\"\n")
            # dev-settings watch=: writes into the watched range reach these callbacks (its
            # pages are marked debug) and are reported with the guest thread (watch.h).
            set(watch_context "m_memory, *m_parent.m_jit, Kernel::GetCurrentThread(m_parent.m_system.Kernel()), m_parent.m_core_index")
            eden_watch_a64_write("MemoryWrite(Dynarmic::A64::VAddr vaddr, u64 value, std::size_t size)" size value)
            eden_watch_a64_write("MemoryWrite128(u64 vaddr, Dynarmic::A64::Vector value)" 16 "value[0]")
            foreach(width IN ITEMS 8 16 32 64)
                math(EXPR byte_count "${width} / 8")
                eden_watch_a64_write(
                    "MemoryWriteExclusive${width}(u64 vaddr, std::uint${width}_t value, std::uint${width}_t expected)"
                    "${byte_count}" value)
            endforeach()
            eden_watch_a64_write(
                "MemoryWriteExclusive128(u64 vaddr, Dynarmic::A64::Vector value, Dynarmic::A64::Vector expected)"
                16 "value[0]")
            string(PREPEND wrapper "#include \"${EDEN_PORT_DIR}/watch.h\"\n#include \"core/hle/kernel/k_thread.h\"\n#include \"core/hle/kernel/kernel.h\"\n")
        endif()
    endif()
    write_derived("${derived}" "#include <bit>\n${wrapper}")
    eden_source_override(core "${relative}" "${derived}")
endforeach()
