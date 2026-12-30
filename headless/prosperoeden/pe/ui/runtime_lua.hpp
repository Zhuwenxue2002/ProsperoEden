// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

#include <cstddef>
#include <cstdlib>

namespace pe::ui {
// The updater's syntax check and the live pack share the same script and VM
// limits. Lua retains the allocator's address until lua_close returns.
struct LuaMemory {
    static constexpr std::size_t script_bytes = 2u << 20;
    static constexpr std::size_t vm_bytes = 16u << 20;
    std::size_t used{};

    static void* resize(void* context, void* ptr, std::size_t old, std::size_t size) {
        auto& memory = *static_cast<LuaMemory*>(context);
        if (!ptr) old = 0; // For a new object Lua passes its type tag as the old size.
        if (!size) {
            std::free(ptr);
            memory.used -= old;
            return nullptr;
        }
        if (size > vm_bytes || memory.used - old > vm_bytes - size) return nullptr;
        void* next = std::realloc(ptr, size);
        if (next) memory.used = memory.used - old + size;
        return next;
    }
};
} // namespace pe::ui
