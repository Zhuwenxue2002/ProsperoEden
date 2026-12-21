# SPDX-License-Identifier: GPL-3.0-or-later
# Carry both qualified JIT configuration changes into the real core wrappers.
# Generate local derivatives; the pinned dependency itself remains unchanged.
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
    eden_replace_exact(wrapper "${relative}" 1 "std::uint32_t(512_MiB)" "std::uint32_t(16_MiB)")
    # Guest cores 0-2 share a 640 MiB code budget. A64: 256/192/192, since a large
    # open-world game's workers filled 64 MiB on cores 1/2 and evacuated whole caches
    # while streaming. A32 keeps the qualified 512/64/64.
    # Only the active architecture allocates these caches; core3/host stay 16 MiB.
    if(PS5_NATIVE)
        if(bits EQUAL 64)
            set(jit_cache_sizes "m_core_index == 0 ? 256_MiB : m_core_index < 3 ? 192_MiB : 16_MiB")
        else()
            set(jit_cache_sizes "m_core_index == 0 ? 512_MiB : m_core_index < 3 ? 64_MiB : 16_MiB")
        endif()
        string(REPLACE "std::uint32_t(16_MiB)" "std::uint32_t(${jit_cache_sizes})" wrapper "${wrapper}")
    endif()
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
            foreach(counted IN ITEMS "u64 DynarmicCallbacks32::MemoryRead(u32 vaddr, size_t size) {|reads"
                    "void DynarmicCallbacks32::MemoryWrite(Dynarmic::A32::VAddr vaddr, u64 value, size_t size) {|writes")
                string(REPLACE "|" ";" counted_parts "${counted}")
                list(GET counted_parts 0 counted_head)
                list(GET counted_parts 1 counted_name)
                eden_patch(wrapper "${counted_head}"
                    "${counted_head}\n    ::Eden::Performance::CountJit(::Eden::Performance::jit_callbacks[m_parent.m_core_index].${counted_name});"
                    "Pinned A32 callback changed: ${counted_head}")
            endforeach()
            string(REPLACE "bool DynarmicCallbacks32::MemoryWriteExclusive8(u32 vaddr, u8 value, u8 expected) {"
                "bool DynarmicCallbacks32::MemoryWriteExclusive8(u32 vaddr, u8 value, u8 expected) {\n    ::Eden::Performance::CountJit(::Eden::Performance::jit_callbacks[m_parent.m_core_index].exclusive_writes);"
                wrapper "${wrapper}")
            string(REPLACE "bool DynarmicCallbacks32::MemoryWriteExclusive16(u32 vaddr, u16 value, u16 expected) {"
                "bool DynarmicCallbacks32::MemoryWriteExclusive16(u32 vaddr, u16 value, u16 expected) {\n    ::Eden::Performance::CountJit(::Eden::Performance::jit_callbacks[m_parent.m_core_index].exclusive_writes);"
                wrapper "${wrapper}")
            string(REPLACE "bool DynarmicCallbacks32::MemoryWriteExclusive32(u32 vaddr, u32 value, u32 expected) {"
                "bool DynarmicCallbacks32::MemoryWriteExclusive32(u32 vaddr, u32 value, u32 expected) {\n    ::Eden::Performance::CountJit(::Eden::Performance::jit_callbacks[m_parent.m_core_index].exclusive_writes);"
                wrapper "${wrapper}")
            string(REPLACE "bool DynarmicCallbacks32::MemoryWriteExclusive64(u32 vaddr, u64 value, u64 expected) {"
                "bool DynarmicCallbacks32::MemoryWriteExclusive64(u32 vaddr, u64 value, u64 expected) {\n    ::Eden::Performance::CountJit(::Eden::Performance::jit_callbacks[m_parent.m_core_index].exclusive_writes);"
                wrapper "${wrapper}")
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
            foreach(write IN ITEMS "MemoryWrite(Dynarmic::A64::VAddr vaddr, u64 value, std::size_t size)|size|value"
                    "MemoryWrite128(u64 vaddr, Dynarmic::A64::Vector value)|16|value[0]"
                    "MemoryWriteExclusive8(u64 vaddr, std::uint8_t value, std::uint8_t expected)|1|value"
                    "MemoryWriteExclusive16(u64 vaddr, std::uint16_t value, std::uint16_t expected)|2|value"
                    "MemoryWriteExclusive32(u64 vaddr, std::uint32_t value, std::uint32_t expected)|4|value"
                    "MemoryWriteExclusive64(u64 vaddr, std::uint64_t value, std::uint64_t expected)|8|value"
                    "MemoryWriteExclusive128(u64 vaddr, Dynarmic::A64::Vector value, Dynarmic::A64::Vector expected)|16|value[0]")
                string(REPLACE "|" ";" write_parts "${write}")
                list(GET write_parts 0 write_signature)
                list(GET write_parts 1 write_size)
                list(GET write_parts 2 write_value)
                set(write_head "DynarmicCallbacks64::${write_signature} {\n")
                eden_patch(wrapper "${write_head}"
                    "${write_head}    if (::Eden::Watch::Hit(vaddr, ${write_size})) ::Eden::Watch::Report(vaddr, ${write_size}, u64(${write_value}), ${watch_context});\n"
                    "Pinned A64 write callback changed: ${write_signature}")
            endforeach()
            string(PREPEND wrapper "#include \"${EDEN_PORT_DIR}/watch.h\"\n#include \"core/hle/kernel/k_thread.h\"\n#include \"core/hle/kernel/kernel.h\"\n")
        endif()
    endif()
    write_derived("${derived}" "#include <bit>\n${wrapper}")
    eden_source_override(core "${relative}" "${derived}")
endforeach()
