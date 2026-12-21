# SPDX-License-Identifier: GPL-3.0-or-later
set(SLOT_VECTOR_INPUT "${PROJECT_SOURCE_DIR}/src/common/container/slot_vector.ixx")
set(SLOT_VECTOR_OUTPUT "${PORT_BUILD_DIR}/modules/common/container/slot_vector.ixx")
file(MAKE_DIRECTORY "${PORT_BUILD_DIR}/modules/common/container")
include("${EDEN_PORT_DIR}/slot_vector_recovery.cmake")
eden_module_override(common common_modules "(^|/)slot_vector\\.ixx$" "${SLOT_VECTOR_OUTPUT}")

# Use the already-qualified no-arena allocation contract in the full core.
eden_source_override(common memory/host_memory.cpp "${PORT_ROOT}/src/host_memory.cpp")
eden_source_override(common memory/sparse_large_vector.cpp "${PORT_ROOT}/src/memory_pages.cpp")

# Eden's large tables (the guest page table, the GPU's address tables) stay sparse on the PS5:
# their vector reserves its range with AllocateSparsePages and announces a first write to
# CommitSparsePage (src/memory_pages.cpp) where upstream maps anonymous memory and calls
# mprotect. A dense 39-bit page table alone was 1 GiB of the 12 GiB the CPU shares with the GPU.
file(READ "${PROJECT_SOURCE_DIR}/src/common/memory/sparse_large_vector.ixx" sparse_header)
# Both the initial allocation/destruction and a resize allocate and release pages.
eden_replace_exact(sparse_header sparse_large_vector.ixx 2
    "AllocateMemoryPages(alloc_size)" "AllocateSparsePages(alloc_size)")
eden_replace_exact(sparse_header sparse_large_vector.ixx 2
    "FreeMemoryPages(base_ptr, alloc_size)" "FreeSparsePages(base_ptr, alloc_size)")
# Eden defines the host page size, its bit count and its mask as three inline variables, the last
# two computed from the first. Each inline variable has an initializer of its own, and on the
# PS5 they do not run in the order of the header: the bit count and the mask were computed from
# a page size that was still zero, and every committed page then set a bit far outside the
# vector's bitmap, in whatever the heap kept next to it. Each one asks the system itself.
eden_replace_exact(sparse_header sparse_large_vector.ixx 1
    "inline const u64 HostPageBits = std::countr_zero(HostPageSize);"
    "inline const u64 HostPageBits = std::countr_zero(static_cast<u64>(sysconf(_SC_PAGESIZE)));")
eden_replace_exact(sparse_header sparse_large_vector.ixx 1
    "inline const u64 HostPageMask = ~(HostPageSize - 1);"
    "inline const u64 HostPageMask = ~(static_cast<u64>(sysconf(_SC_PAGESIZE)) - 1);")
# Eden tests the result; CommitSparsePage has none (it ends the app when memory runs out).
eden_replace_exact(sparse_header sparse_large_vector.ixx 1
    "mprotect(reinterpret_cast<void*>(page), HostPageSize, PROT_READ | PROT_WRITE)"
    "(CommitSparsePage(page), 0)")
# A vector can carry a mirror mirror_index entries further on (the JIT's direct page table,
# headless/jit-page-table.cmake): committing a page of the first part commits its mirror first,
# so a write of an entry may always write its mirror.
eden_replace_exact(sparse_header sparse_large_vector.ixx 1
    "    constexpr bool CommitPage(std::size_t index) noexcept {\n"
    "    constexpr bool CommitPage(std::size_t index) noexcept {\n        if (mirror_index != 0 && index < mirror_index && !IsCommittedPage(index + mirror_index))\n            CommitPage(index + mirror_index);\n")
eden_replace_exact(sparse_header sparse_large_vector.ixx 1
    "    std::size_t alloc_size{};\n"
    "public:\n    std::size_t mirror_index{};\n\nprivate:\n    std::size_t alloc_size{};\n")
file(MAKE_DIRECTORY "${PORT_BUILD_DIR}/modules/common/memory")
string(REPLACE "import common.types;\n" "import common.types;\nimport :eden_memory;\n" sparse_header "${sparse_header}")
eden_require(sparse_header "import :eden_memory;" "Pinned sparse_large_vector.ixx imports changed")
write_derived("${PORT_BUILD_DIR}/modules/common/memory/sparse_large_vector.ixx" "${sparse_header}")
eden_module_override(common common_modules "(^|/)sparse_large_vector\\.ixx$" "${PORT_BUILD_DIR}/modules/common/memory/sparse_large_vector.ixx")
# common.memory's PE partition: the memory backend's exported API (headless/eden_memory.ixx).
file(READ "${PROJECT_SOURCE_DIR}/src/common/memory/memory_module.ixx" memory_module_source)
string(REPLACE "export import :host_memory;" "export import :host_memory;\nexport import :eden_memory;" memory_module_source "${memory_module_source}")
if(NOT memory_module_source MATCHES "export import :eden_memory;")
    message(FATAL_ERROR "Pinned common.memory module interface changed")
endif()
write_derived("${PORT_BUILD_DIR}/modules/common/memory/memory_module.ixx" "${memory_module_source}")
eden_module_override(common common_modules "(^|/)memory_module\\.ixx$" "${PORT_BUILD_DIR}/modules/common/memory/memory_module.ixx")
target_sources(common PUBLIC FILE_SET common_modules TYPE CXX_MODULES BASE_DIRS "${EDEN_PORT_DIR}" FILES "${EDEN_PORT_DIR}/eden_memory.ixx")
include("${EDEN_PORT_DIR}/jit-page-table.cmake")

# The GPU's address space table (Common::MultiLevelPageTable, one per address space a game asks
# for) reserves its whole range with an anonymous mmap and relies on the system to back a page
# only when it is first written. On the PS5 an anonymous mapping comes out of the flexible pool
# (a few hundred MiB): a game that asked for a larger GPU address space (40 bits: a 1 GiB table)
# got no table at all, and the next mapping wrote through a null base ("assert base" in Eden's
# log, then SIGSEGV on nvservices). It is reserved like the other large tables instead, sparse
# (AllocateSparsePages, src/memory_pages.cpp), and each first-level chunk is committed when the
# table reserves it for a mapping (AllocateLevel), which is the only way a mapping is written.
file(READ "${PROJECT_SOURCE_DIR}/src/common/memory/multi_level_page_table.cpp" mlpt_source)
eden_patch(mlpt_source
    "    void* base{mmap(nullptr, alloc_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0)};\n    if (base == MAP_FAILED)\n        base = nullptr;\n"
    "    void* base{AllocateSparsePages(alloc_size)};\n")
eden_patch(mlpt_source "    ASSERT(munmap(base_ptr, alloc_size) == 0);\n"
    "    FreeSparsePages(base_ptr, alloc_size);\n")
eden_patch(mlpt_source "#else\n    void* base = ptr;\n#endif\n"
    "#else\n    void* base = ptr;\n    // The chunk is written next (MemoryManager::PageTableOp): give its slots memory of their own.\n    const auto chunk_begin = reinterpret_cast<std::uintptr_t>(ptr);\n    const auto chunk_end = chunk_begin + first_level_chunk_size;\n    for (std::uintptr_t page = chunk_begin; page < chunk_end; page += 0x200000)\n        CommitSparsePage(page);\n    CommitSparsePage(chunk_end - 1);\n#endif\n")
# This is an implementation of common.memory. The module already exports the PE
# sparse-page declarations via :eden_memory.
eden_patch(mlpt_source "module;\n" "module;\n\n#include <cstdint>\n")
write_derived("${PORT_BUILD_DIR}/multi_level_page_table.cpp" "${mlpt_source}")
eden_source_override(common memory/multi_level_page_table.cpp "${PORT_BUILD_DIR}/multi_level_page_table.cpp")

# An abandoned fiber stack is not unwound. Empty the by-value weak reference
# before switching; jump_fcontext returns the live destination supplied by the
# resumer, under that fiber's guard, just as the initial entry trampoline does.
file(READ "${PROJECT_SOURCE_DIR}/src/common/thread/fiber.cpp" fiber_source)
string(REPLACE "    to.impl->previous_fiber = weak_from.lock();"
    "    to.impl->previous_fiber = weak_from.lock();\n    ASSERT(to.impl->previous_fiber);\n    weak_from.reset();" fiber_source "${fiber_source}")
string(REPLACE "    // \"from\" might no longer be valid if the thread was killed\n    if (auto from = weak_from.lock()) {"
    "    if (auto* from = static_cast<Fiber*>(transfer.data)) {" fiber_source "${fiber_source}")
write_derived("${PORT_BUILD_DIR}/fiber.cpp" "${fiber_source}")
# Eden writes a log line on the thread that logs it, and flushes the file to storage after every
# error line. On the console a flush is a storage write of about 0.7 ms, and a game that reads
# unmapped memory logs an error for each read: a large open-world game does it six hundred to twelve
# hundred times at a stretch, which held a guest core inside the logger for 0.4 to 0.9 s while no
# frame was shown (33 such frames in a session of five and a half minutes). An error is flushed at
# once when the last flush is 100 ms old, as a lone error always is; in a burst the lines in between
# wait for the next flush (the next error after 100 ms, a full buffer, or the logger's own Flush).
file(READ "${PROJECT_SOURCE_DIR}/src/common/logging.cpp" logging_source)
set(old_error_flush "            if (write_limit_exceeded)\n                enabled = false;\n            file->Flush();")
set(old_log_file "    std::optional<FS::IOFile> file;")
foreach(pinned IN ITEMS old_error_flush old_log_file)
    eden_require(logging_source "${${pinned}}"
        "Pinned log file backend changed (${pinned}); review the flush of error lines.")
endforeach()
string(REPLACE "${old_error_flush}" [=[            if (write_limit_exceeded)
                enabled = false;
            const long long flush_now = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            if (write_limit_exceeded || flush_now - error_flushed_ms.load(std::memory_order_relaxed) >= 100) {
                error_flushed_ms.store(flush_now, std::memory_order_relaxed);
                file->Flush();
            }]=] logging_source "${logging_source}")
string(REPLACE "${old_log_file}" "    std::optional<FS::IOFile> file;\n    std::atomic<long long> error_flushed_ms{-1000};  // when an error line was last flushed" logging_source "${logging_source}")
string(REPLACE "module;\n" "module;\n\n#include <atomic>\n#include <chrono>\n" logging_source "${logging_source}")
write_derived("${PORT_BUILD_DIR}/logging.cpp" "${logging_source}")
eden_source_override(common logging.cpp "${PORT_BUILD_DIR}/logging.cpp")
eden_source_override(common thread/fiber.cpp "${PORT_BUILD_DIR}/fiber.cpp")
