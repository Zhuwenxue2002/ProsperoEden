// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>
#include "jit_list.h"

extern "C" void* eden_static_open(const void* table);
extern "C" void eden_static_close(void* handle);
extern "C" int eden_static_block(void* handle, unsigned long long location,
                                std::vector<unsigned long long>* successors);

namespace Eden::StaticCompile {
// Load-time AOT. Traverse linker edges before any guest execution, independently
// of the optional history worker. Unknown targets stay on the normal dispatcher.
template <typename Executable, typename Cancelled>
void Run(const void* table, JitList::Value entry, JitList::Value main_entry,
         Executable executable, Cancelled cancelled) {
    using Value = JitList::Value;
    using Clock = std::chrono::steady_clock;
    constexpr std::size_t limit = 4096;
    constexpr auto budget = std::chrono::milliseconds(100);
    const auto start = Clock::now();
    // Pin the exact group once for the whole walk. No group-registry scan per edge.
    std::unique_ptr<void, decltype(&eden_static_close)> handle(eden_static_open(table), eden_static_close);
    if (!handle) {
        std::puts("EDEN_STATIC_COMPILE unavailable (no matching application JIT)");
        return;
    }
    std::vector<Value> work, edges;
    std::unordered_set<Value> seen;
    work.reserve(limit);
    seen.reserve(limit);
    edges.reserve(4);
    const auto enqueue = [&](Value descriptor) {
        if (work.size() < limit && !(descriptor & (JitList::kSingleStep | 3)) &&
            seen.insert(descriptor).second)
            work.push_back(descriptor);
    };
    // Initial FPCR is zero. Different FPCR modes have distinct cache keys.
    enqueue(entry);
    enqueue(main_entry);
    std::size_t compiled = 0, skipped = 0, at = 0;
    const char* reason = "complete";
    while (at < work.size()) {
        if (cancelled()) {
            reason = "cancelled";
            break;
        }
        if (Clock::now() - start >= budget) {
            reason = "budget";
            break;
        }
        const Value descriptor = work[at++];
        if (!executable(descriptor & JitList::kAddressMask)) {
            ++skipped;
            continue;
        }
        edges.clear();
        const int result = eden_static_block(handle.get(), descriptor, &edges);
        if (result < 0 || result == 2) {
            reason = result == 2 ? "busy" : "unavailable";
            break;
        }
        if (result != 1) continue;
        ++compiled;
        for (const Value next : edges) enqueue(next);
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start);
    std::printf("EDEN_STATIC_COMPILE compiled=%zu visited=%zu queued=%zu skipped=%zu reason=%s ms=%lld\n",
                compiled, at, work.size(), skipped, at == limit ? "limit" : reason,
                static_cast<long long>(ms.count()));
}
} // namespace Eden::StaticCompile
