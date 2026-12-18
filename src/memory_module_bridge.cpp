// SPDX-License-Identifier: GPL-3.0-or-later
// Module-side wrappers for the PS5 memory backend in src/memory_pages.cpp (a global unit):
// module common.memory's inline code (sparse_large_vector.ixx, host_memory.cpp) refers to these
// functions with module linkage, so the common.memory module interface needs its own copies
// that forward to the global implementation.
module;

#include <cstddef>
#include <cstdint>

module common.memory;

import :sparse_large_vector;
import common.types;

extern "C++" {
namespace CommonMemoryGlobal {
void* AllocateMemoryPages(std::size_t) noexcept;
void FreeMemoryPages(void*, std::size_t) noexcept;
void* AllocateGuestMemory(std::size_t) noexcept;
void* AllocateGuestMemoryWhereUsed(std::size_t) noexcept;
void FreeGuestMemory(void*, std::size_t) noexcept;
void ClearGuestMemory(std::uint8_t*, std::uint64_t, std::size_t, int) noexcept;
void CommitGuestMemory(std::uint64_t, std::size_t) noexcept;
void* AllocateSparsePages(std::size_t) noexcept;
void FreeSparsePages(void*, std::size_t) noexcept;
void CommitSparsePage(std::uintptr_t) noexcept;
void DecommitVectorPage(std::uintptr_t) noexcept;
bool SparseTablesAvailable() noexcept;
std::int64_t DirectMemoryStart(const void*) noexcept;
}
namespace Common {
void* AllocateMemoryPages(std::size_t size) noexcept { return CommonMemoryGlobal::AllocateMemoryPages(size); }
void FreeMemoryPages(void* base, std::size_t size) noexcept { CommonMemoryGlobal::FreeMemoryPages(base, size); }
void* AllocateGuestMemory(std::size_t size) noexcept { return CommonMemoryGlobal::AllocateGuestMemory(size); }
void* AllocateGuestMemoryWhereUsed(std::size_t size) noexcept { return CommonMemoryGlobal::AllocateGuestMemoryWhereUsed(size); }
void FreeGuestMemory(void* base, std::size_t size) noexcept { CommonMemoryGlobal::FreeGuestMemory(base, size); }
void ClearGuestMemory(std::uint8_t* at, std::uint64_t offset, std::size_t bytes, int fill) noexcept { CommonMemoryGlobal::ClearGuestMemory(at, offset, bytes, fill); }
void CommitGuestMemory(std::uint64_t offset, std::size_t bytes) noexcept { CommonMemoryGlobal::CommitGuestMemory(offset, bytes); }
void* AllocateSparsePages(std::size_t size) noexcept { return CommonMemoryGlobal::AllocateSparsePages(size); }
void FreeSparsePages(void* base, std::size_t size) noexcept { CommonMemoryGlobal::FreeSparsePages(base, size); }
void CommitSparsePage(std::uintptr_t page) noexcept { CommonMemoryGlobal::CommitSparsePage(page); }
void DecommitVectorPage(std::uintptr_t page) noexcept { CommonMemoryGlobal::DecommitVectorPage(page); }
bool SparseTablesAvailable() noexcept { return CommonMemoryGlobal::SparseTablesAvailable(); }
std::int64_t DirectMemoryStart(const void* pointer) noexcept { return CommonMemoryGlobal::DirectMemoryStart(pointer); }
} // namespace Common
} // extern "C++"
