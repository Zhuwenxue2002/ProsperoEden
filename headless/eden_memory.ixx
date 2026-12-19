// SPDX-License-Identifier: GPL-3.0-or-later
// The PS5 memory backend's common.memory interface.
//
// src/memory_pages.cpp (and host_memory.cpp for the Fastmem state) implement these; the
// module's own units and the translation units outside it (headless, core, dynarmic) import
// common.memory and get them here, instead of each of them declaring the names again.
module;

#include <cstddef>
#include <cstdint>

export module common.memory:eden_memory;

export namespace Common {

// Sparse tables (src/memory_pages.cpp).
void* AllocateSparsePages(std::size_t size) noexcept;
void FreeSparsePages(void* base, std::size_t size) noexcept;
void CommitSparsePage(std::uintptr_t page) noexcept;
bool SparseTablesAvailable() noexcept;

// The guest's memory as a service (src/guest_memory_service.inc).
void CommitGuestMemory(std::uint64_t offset, std::size_t bytes) noexcept;
void CommitGuestMemoryOnHandOut(std::uint64_t offset, std::size_t bytes) noexcept;
void FillGuestMemory(std::uint8_t* at, int fill, std::size_t bytes) noexcept;
void GuestMemoryFreed(std::uint64_t offset, std::size_t bytes) noexcept;
void SetGuestMemoryService(bool on, bool scan, bool dedup) noexcept;
void SetGuestMemoryFine(bool on) noexcept;

// The growing heap (headless/heap_arenas.inc), the JIT code caches (headless/jit-allocator.h).
void* ReserveMemoryRange(std::size_t size) noexcept;
bool CommitMemoryRange(void* address, std::size_t size) noexcept;
void* ReserveCodeRange(std::size_t size, void** executable) noexcept;
bool CommitCodeRange(const void* executable, std::size_t bytes) noexcept;
bool FreeCodeRange(void* executable) noexcept;
void* MapExecutableAlias(void* pointer, std::size_t size) noexcept;
void FreeMemoryPages(void* base) noexcept;
void SparseUsage(std::size_t* reserved, std::size_t* committed) noexcept;

} // namespace Common

export namespace Eden::Fastmem {

struct Stats {
    std::uint64_t window, mapped_pages, aliased_chunks, direct_reads, direct_writes;
    std::uint64_t map_calls, unmap_calls, protect_calls;
    std::uint64_t kernel_calls, kernel_ns, failures, large_blocks;
};

void Request(bool enabled) noexcept;
bool Requested() noexcept;
void RequestLarge(bool enabled) noexcept;
Stats WindowStats() noexcept;

} // namespace Eden::Fastmem
