// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <optional>

namespace EdenNative {
inline constexpr unsigned candidate_limit = 16384;
// A persisted prefix has no branch, process address, relocation or guest memory
// access. R15 is Dynarmic's state pointer. Only RAX is scratch. Every write
// targets an architectural X register. Never interpret cache bytes as metadata.
struct Prefix {
    static constexpr unsigned capacity = 4;
    std::array<std::uint32_t, capacity> words{};
    std::array<std::uint8_t, 80> bytes{};
    std::uint32_t count{}, size{};
};
static_assert(sizeof(Prefix) == 104);

struct Request {
    Prefix prefix{};
    bool loaded{}, prepared{}, matched{}, published{};
};

// The checking sink consumes the cached instructions in place. It accepts
// exactly one encoding per guest instruction, including the ModRM, displacement
// and immediates. No executable byte is admitted on a checksum alone.
template<class Sink>
constexpr bool Integer(std::uint32_t word, Sink& out) {
    const unsigned dst = word & 31, src = (word >> 5) & 31;
    if (dst == 31) return false;
    const bool wide = (word >> 31) != 0;
    const auto imm32 = [&](std::uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) out(static_cast<std::uint8_t>(value >> (8 * i)));
    };
    const auto load = [&](unsigned reg) {
        out(wide ? 0x49 : 0x41); out(0x8b); out(0x87); imm32(reg * 8);
    };
    if ((word & 0x7f800000u) == 0x52800000u) { // MOVZ
        const unsigned shift = ((word >> 21) & 3) * 16;
        if (!wide && shift >= 32) return false;
        const auto value = std::uint64_t((word >> 5) & 0xffff) << shift;
        if (value >> 32) out(0x48);
        out(0xb8); imm32(static_cast<std::uint32_t>(value));
        if (value >> 32) imm32(static_cast<std::uint32_t>(value >> 32));
    } else if ((word & 0x7fe0ffe0u) == 0x2a0003e0u) { // MOV alias of ORR with ZR
        const unsigned reg = (word >> 16) & 31;
        if (reg == 31) { out(0x31); out(0xc0); }
        else load(reg);
    } else if ((word & 0x3f800000u) == 0x11000000u && src != 31) { // ADD/SUB immediate, no flags or SP
        load(src);
        if (wide) out(0x48);
        out((word & 0x40000000u) ? 0x2d : 0x05);
        imm32(((word >> 10) & 0xfff) << ((word & 0x400000u) ? 12 : 0));
    } else {
        return false;
    }
    out(0x49); out(0x89); out(0x87); imm32(dst * 8);
    return true;
}

template<class Read>
constexpr void Prepare(Request& request, std::uint64_t pc, Read read) {
    request.prepared = true;
    auto& p = request.prefix;
    // Leave the next instruction on this same page for the ordinary translator.
    const unsigned available = (4096u - unsigned(pc & 4095u)) / 4u;
    if (request.loaded && p.count && p.count <= Prefix::capacity && p.count < available &&
        p.size <= p.bytes.size()) {
        unsigned pos = 0;
        bool valid = true;
        auto check = [&](std::uint8_t b) {
            if (pos >= p.size || p.bytes[pos] != b) valid = false;
            ++pos;
        };
        for (unsigned i = 0; valid && i < p.count; ++i) {
            const auto word = read(pc + 4 * i);
            if (!word || *word != p.words[i] || !Integer(*word, check)) valid = false;
        }
        if (valid && pos == p.size) {
            request.matched = true;
            return;
        }
    }
    p = {};
    auto emit = [&](std::uint8_t b) { p.bytes[p.size++] = b; };
    static_assert(Prefix::capacity * 20 <= sizeof(p.bytes));
    while (p.count < Prefix::capacity && p.count + 1 < available) {
        const auto word = read(pc + 4 * p.count);
        if (!word || !Integer(*word, emit)) break;
        p.words[p.count++] = *word;
    }
}
// Checked when the overlay is compiled. MOVZ W0,#1 must zero-extend and
// store a whole X register; reject every single-byte mutation on replay.
static_assert([] {
    constexpr std::array<std::uint8_t, 12> expected{
        0xb8, 1, 0, 0, 0, 0x49, 0x89, 0x87, 0, 0, 0, 0};
    const auto read = [](std::uint64_t pc) -> std::optional<std::uint32_t> {
        return pc == 0 ? 0x52800020u : 0xd65f03c0u;
    };
    Request first;
    Prepare(first, 0, read);
    if (first.prefix.count != 1 || first.prefix.size != expected.size()) return false;
    for (unsigned i = 0; i < expected.size(); ++i) {
        if (first.prefix.bytes[i] != expected[i]) return false;
        Request damaged{first.prefix, true};
        damaged.prefix.bytes[i] ^= 1;
        Prepare(damaged, 0, read);
        if (damaged.matched) return false;
    }
    Request hit{first.prefix, true};
    Prepare(hit, 0, read);
    Request changed{first.prefix, true};
    Prepare(changed, 4, read);
    Request boundary{first.prefix, true};
    Prepare(boundary, 4092, read);
    return hit.matched && !changed.matched && !changed.prefix.count && !boundary.prefix.count;
}());
// Exercise both operand widths, immediate shifting, the XZR alias and the
// exclusion of flag-setting, SP and memory operations.
static_assert([] {
    std::array<std::uint8_t, 20> buffer{};
    unsigned n = 0;
    auto out = [&](std::uint8_t b) { buffer[n++] = b; };
    if (!Integer(0xd1000420u, out) || n != 20 || buffer[3] != 8 ||
        buffer[7] != 0x48 || buffer[8] != 0x2d || buffer[9] != 1) return false;
    n = 0;
    if (!Integer(0x11400420u, out) || n != 19 || buffer[7] != 0x05 ||
        buffer[8] != 0 || buffer[9] != 0x10) return false;
    n = 0;
    if (!Integer(0xaa1f03e0u, out) || n != 9 || buffer[0] != 0x31) return false;
    n = 0;
    return !Integer(0xb1000420u, out) && !Integer(0x910003e0u, out) &&
           !Integer(0xf9400020u, out) && !Integer(0x52c00020u, out) && n == 0;
}());
} // namespace EdenNative
