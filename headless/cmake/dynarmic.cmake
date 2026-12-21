# SPDX-License-Identifier: GPL-3.0-or-later
# One compiled-code namespace per guest process for the A64 JITs (headless/dynarmic/jit_group.h).
include("${EDEN_PORT_DIR}/dynarmic/shared-jit.cmake")
# Register-allocator bookkeeping visits only the host locations in use (compile time).
include("${EDEN_PORT_DIR}/dynarmic/reg_alloc.cmake")
# Shorter x64 code for FCMP, DMB and CBZ/TBZ-style branches (block compile time switches).
include("${EDEN_PORT_DIR}/dynarmic/fast_paths.cmake")
if(PS5_NATIVE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(EDEN_SHARED_JIT ON)
endif()

get_target_property(jit_sources dynarmic SOURCES)
list(FILTER jit_sources EXCLUDE REGEX "exception_handler_posix\\.cpp$")
set_property(TARGET dynarmic PROPERTY SOURCES "${jit_sources}")
# A32 fastmem: src/host_memory.cpp aliases 32-bit guest memory into a 4 GiB window at
# the PS5's 16 KiB page size; this handler sends faulting JIT accesses to their
# page-table fallback. Without it the generic handler keeps fastmem off.
option(EDEN_A32_FASTMEM "A32 fastmem window with JIT fault recovery" ON)
if(EDEN_A32_FASTMEM AND (PS5_NATIVE OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    target_sources(dynarmic PRIVATE "${EDEN_PORT_DIR}/fastmem_handler.cpp")
else()
    target_sources(dynarmic PRIVATE "${PROJECT_SOURCE_DIR}/src/dynarmic/src/dynarmic/backend/exception_handler_generic.cpp")
endif()

# Page-local W^X: constants stay RW/NX; old code stays RX unless patched.
# Apply the same derivative to Linux host correctness/pressure tests.
if(PS5_NATIVE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(code_relative "dynarmic/backend/x64/block_of_code")
    file(READ "${PROJECT_SOURCE_DIR}/src/dynarmic/src/${code_relative}.h" code_header)
    string(REPLACE "    bool prelude_complete = false;"
        "    size_t protection_end = 0;\n    size_t executable_end = 0;\n    size_t write_begin = 0;\n    bool writing = true;\n    std::vector<size_t> patch_pages;\n    bool prelude_complete = false;" code_header "${code_header}")
    write_derived("${PORT_BUILD_DIR}/include/${code_relative}.h" "#include <vector>\n${code_header}")
    target_include_directories(dynarmic BEFORE PUBLIC "${PORT_BUILD_DIR}/include")
    file(READ "${PROJECT_SOURCE_DIR}/src/dynarmic/src/${code_relative}.cpp" code_source)
    include("${EDEN_PORT_DIR}/jit-alias.cmake")
    string(REPLACE "#include \"dynarmic/backend/x64/block_of_code.h\""
        "#include \"dynarmic/backend/x64/block_of_code.h\"\nimport common.memory;\n#include \"${EDEN_PORT_DIR}/jit-allocator.h\"" code_source "${code_source}")
    string(REPLACE "        , nullptr)\n    , constant_pool"
        "        , EdenJitAllocator())\n    , constant_pool" code_source "${code_source}")
    if(PS5_NATIVE)
        string(PREPEND code_source "#define EDEN_JIT_ALIAS_NATIVE 1\n")
        string(REPLACE "    GenRunCode(rcp);"
            "    std::printf(\"EDEN_JIT_FEATURES mask=%x cache_bytes=%zu\\n\", unsigned(GetHostFeatures()), total_code_size);\n    GenRunCode(rcp);" code_source "${code_source}")
    endif()
    # A cache takes its memory as it fills (src/memory_pages.cpp): the JIT asks before every
    # block, and before it takes room for constants, how far it is about to write.
    set(commit_site "void BlockOfCode::EnsureMemoryCommitted([[maybe_unused]] size_t codesize) {\n")
    eden_patch(code_source "${commit_site}"
        "${commit_site}    commitMemory(std::min<size_t>(maxSize_, size_ + codesize));\n"
        "Pinned JIT memory commit changed")
    # ConstantPool has completed construction before this body. Isolate its last
    # page from executable prelude, without accessing fields during construction.
    string(REPLACE "    EnableWriting();\n    EnsureMemoryCommitted(PRELUDE_COMMIT_SIZE);"
        "    align(sysconf(_SC_PAGESIZE));\n    write_begin = getSize();\n    executable_end = write_begin;\n    if (hasWritableAlias() && mprotect(const_cast<u8*>(getCode()), write_begin, PROT_READ) != 0) std::abort();\n    EnableWriting();\n    EnsureMemoryCommitted(PRELUDE_COMMIT_SIZE);" code_source "${code_source}")
    # Keep generated helper routines RX even while guest blocks are being patched.
    string(REPLACE "    prelude_complete = true;"
        "    align(sysconf(_SC_PAGESIZE));\n    prelude_complete = true;" code_source "${code_source}")
    file(READ "${EDEN_PORT_DIR}/jit-permissions.inc" permission_methods)
    eden_replace_block(code_source "void BlockOfCode::EnableWriting()"
        "size_t BlockOfCode::SpaceRemaining()" "${permission_methods}\n")
    string(REPLACE "    setSize(required_size);" [=[    ASSERT(writing);
    ASSERT(!prelude_complete || required_size >= size_t(reinterpret_cast<const u8*>(code_begin) - getCode()));
    protection_end = std::max(protection_end, getSize());
    // Backward cursor moves are EmitX64::Patch sites, at most 23 bytes.
    static const size_t page = sysconf(_SC_PAGESIZE);
    const size_t patch_end = std::min(write_begin, required_size + 23);
    size_t first_new = patch_end, last_new = patch_end;
    for (size_t offset = required_size & ~(page - 1); !hasWritableAlias() && offset < patch_end; offset += page) {
        if (std::find(patch_pages.begin(), patch_pages.end(), offset) == patch_pages.end()) {
            patch_pages.push_back(offset);
            first_new = std::min(first_new, offset);
            last_new = offset + page;
        }
    }
    if (last_new > first_new) ProtectMemory(getCode() + first_new, last_new - first_new, false);
    setSize(required_size);
    protection_end = std::max(protection_end, getSize());]=] code_source "${code_source}")
    string(REPLACE "    size_t current_size = getCurr<const u8*>()"
        "    ASSERT(size <= 23);\n    size_t current_size = getCurr<const u8*>()" code_source "${code_source}")
    string(REPLACE "    mprotect(reinterpret_cast<void*>(roundAddr), size + (iaddr - roundAddr), mode);"
        "    const size_t span = (size + (iaddr - roundAddr) + pageSize - 1) & ~(pageSize - 1);\n    if (mprotect(reinterpret_cast<void*>(roundAddr), span, mode) != 0) std::abort();" code_source "${code_source}")
    write_derived("${PORT_BUILD_DIR}/block_of_code.cpp" "#include <algorithm>\n#include <cstdio>\n#include <cstdlib>\n#include <unistd.h>\n${code_source}")
    eden_source_override(dynarmic backend/x64/block_of_code.cpp "${PORT_BUILD_DIR}/block_of_code.cpp")
    foreach(bits 32 64)
        file(READ "${PROJECT_SOURCE_DIR}/src/dynarmic/src/dynarmic/backend/x64/a${bits}_emit_x64.cpp" emitter)
        if(bits EQUAL 32 AND EDEN_A32_FASTMEM)
            file(READ "${PROJECT_SOURCE_DIR}/src/dynarmic/src/dynarmic/backend/x64/a32_emit_x64.h" emitter_header)
            set(site_member "    A32::Jit* jit_interface;")
            eden_require(emitter_header "${site_member}" "Pinned A32 JIT interface changed")
            eden_require(emitter "    fastmem_patch_info.clear();" "Pinned A32 checked-site cleanup changed")
            string(REPLACE "${site_member}" "${site_member}\n    std::deque<Eden::CheckedSite> checked_sites;" emitter_header "${emitter_header}")
            write_derived("${PORT_BUILD_DIR}/include/dynarmic/backend/x64/a32_emit_x64.h"
                "#include \"${EDEN_PORT_DIR}/dynarmic/checked_site.h\"\n${emitter_header}")
            # Full cache retirement happens after generated code returns; individual invalidations
            # may still be executing their fallback and must retain their site pointers.
            string(REPLACE "    fastmem_patch_info.clear();" "    fastmem_patch_info.clear();\n    checked_sites.clear();" emitter "${emitter}")
            target_compile_definitions(dynarmic PRIVATE EDEN_CHECKED_SITE_OWNERSHIP=1)
        endif()
        if(bits EQUAL 64)
            file(READ "${PROJECT_SOURCE_DIR}/src/dynarmic/src/dynarmic/backend/x64/a64_emit_x64.h" emitter_header)
            string(REPLACE "Emit(IR::Block& block) noexcept" "Emit(IR::Block& block, bool publish = true) noexcept" emitter_header "${emitter_header}")
            eden_shared_jit_emitter_header()
            write_derived("${PORT_BUILD_DIR}/include/dynarmic/backend/x64/a64_emit_x64.h" "${emitter_header}")
            string(REPLACE "A64EmitX64::Emit(IR::Block& block) noexcept" "A64EmitX64::Emit(IR::Block& block, bool publish) noexcept" emitter "${emitter}")
            string(REPLACE "    code.DisableWriting();\n    shared_labels.clear();" "    if (publish) code.DisableWriting();\n    shared_labels.clear();" emitter "${emitter}")
        endif()
        set(lookup_transitions "        code.DisableWriting();\n        (*fast_dispatch_table_lookup)(location.Value()) = {};\n        code.EnableWriting();")
        eden_patch(emitter "${lookup_transitions}"
            "        // Prelude occupies separate RX pages throughout guest-code patching.\n        (*fast_dispatch_table_lookup)(location.Value()) = {};"
            "Pinned JIT fast-dispatch invalidation changed")
        if(bits EQUAL 64)
            eden_shared_jit_emitter()
        endif()
        eden_fast_paths_emitter(${bits})
        write_derived("${PORT_BUILD_DIR}/a${bits}_emit_x64.cpp" "${emitter}")
        eden_source_override(dynarmic "backend/x64/a${bits}_emit_x64.cpp" "${PORT_BUILD_DIR}/a${bits}_emit_x64.cpp")
    endforeach()
endif()

# Compiled-block code ranges by 4 KiB guest page (headless/dynarmic/block_range_information.*):
# upstream's interval map of hash sets split intervals and copied sets on every compilation that
# overlaps earlier blocks, ~8% of A64 compile time on the console.
file(READ "${EDEN_PORT_DIR}/dynarmic/block_range_information.h" range_header)
write_derived("${PORT_BUILD_DIR}/include/dynarmic/backend/block_range_information.h" "${range_header}")
eden_source_override(dynarmic backend/block_range_information.cpp "${EDEN_PORT_DIR}/dynarmic/block_range_information.cpp")
# The override header shadows upstream's only by include order, which build tools do not track:
# a definition on the target recompiles every dynarmic object that saw the upstream layout.
target_compile_definitions(dynarmic PRIVATE EDEN_BLOCK_RANGE_PAGES=1)
if(EDEN_SHARED_JIT)
    eden_shared_jit_sources()
endif()
if(PS5_NATIVE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    eden_reg_alloc_sources()
    eden_fast_paths_sources()
endif()

# Upstream #4822 now does the sparse patch lookup itself (find, not operator[]): the old
# workaround that changed its absent-target path is gone.
file(READ "${PROJECT_SOURCE_DIR}/src/dynarmic/src/dynarmic/backend/x64/emit_x64.cpp" emitter)
if(PS5_NATIVE)
    # PS5 has no perf-map writer. Its no-op still evaluates the formatted name.
    string(REPLACE "    PerfMapRegister(entrypoint, code.getCurr(), LocationDescriptorToFriendlyName(descriptor));"
        "" emitter "${emitter}")
endif()
write_derived("${PORT_BUILD_DIR}/emit_x64.cpp" "${emitter}")
eden_source_override(dynarmic backend/x64/emit_x64.cpp "${PORT_BUILD_DIR}/emit_x64.cpp")

# Scalar loads use S/D register tracking; scalar arithmetic must use the same
# widths so GetSetElimination can retain their values instead of spilling Q.
set(translator_relative "dynarmic/frontend/A64/translate")
file(READ "${PROJECT_SOURCE_DIR}/src/dynarmic/src/${translator_relative}/impl/impl.cpp" scalar_source)
set(scalar_read "    return ir.VectorGetElement(bitsize, ir.GetQ(vec), 0);")
set(scalar_write "    ir.SetQ(vec, ir.ZeroExtendToQuad(value));")
foreach(anchor IN ITEMS scalar_read scalar_write)
    eden_require(scalar_source "${${anchor}}" "Pinned scalar register helper changed")
endforeach()
string(REPLACE "${scalar_read}"
    "    return ir.VectorGetElement(bitsize, bitsize == 32 || bitsize == 64 ? V(bitsize, vec) : ir.GetQ(vec), 0);" scalar_source "${scalar_source}")
string(REPLACE "${scalar_write}" [=[    if (bitsize == 32 || bitsize == 64) {
        V(bitsize, vec, ir.ZeroExtendToQuad(value));
    } else {
        ir.SetQ(vec, ir.ZeroExtendToQuad(value));
    }]=] scalar_source "${scalar_source}")
write_derived("${PORT_BUILD_DIR}/scalar_impl.cpp" "${scalar_source}")
file(READ "${PROJECT_SOURCE_DIR}/src/dynarmic/src/${translator_relative}/a64_translate.cpp" translator)
string(REPLACE "${translator_relative}/impl/impl.cpp" "${PORT_BUILD_DIR}/scalar_impl.cpp" translator "${translator}")
if(EDEN_FAST_PATHS_SYSTEM)
    eden_patch(translator "${translator_relative}/impl/system.cpp" "${EDEN_FAST_PATHS_SYSTEM}"
        "Pinned a64_translate.cpp system.cpp include changed")
endif()
write_derived("${PORT_BUILD_DIR}/a64_translate.cpp" "${translator}")
eden_source_override(dynarmic frontend/A64/translate/a64_translate.cpp "${PORT_BUILD_DIR}/a64_translate.cpp")

# Decoder tables: upstream fills 4096 lists and, for each list, parses the bit string of every
# instruction pattern again (~640 for A64, ~260 for A32): about half a second in the first block
# a game compiles, on the guest core that asked for it. Parse every pattern once, then fill the
# lists from that, in the same order.
foreach(decoder IN ITEMS "A64/decoder/a64" "A32/decoder/arm")
    set(decoder_source "${PROJECT_SOURCE_DIR}/src/dynarmic/src/dynarmic/frontend/${decoder}")
    file(READ "${decoder_source}.h" decoder_header)
    get_filename_component(decoder_name "${decoder}" NAME)
    set(decoder_loop "        for (size_t i = 0; i < t.size(); ++i) {\n#define INST")
    set(decoder_match "        if ((i & make_fast_index(mask)) == make_fast_index(expect)) { \\\n            t[i].emplace_back(")
    set(decoder_end "#include \"./${decoder_name}.inc\"\n#undef INST\n        }\n        return t;")
    foreach(anchor IN ITEMS decoder_loop decoder_match decoder_end)
        eden_require(decoder_header "${${anchor}}"
            "Pinned ${decoder_name} decoder table changed (${anchor})")
    endforeach()
    string(REPLACE "${decoder_loop}" "        std::vector<Handler> all;\n        {\n#define INST" decoder_header "${decoder_header}")
    string(REPLACE "${decoder_match}" "        { \\\n            all.emplace_back(" decoder_header "${decoder_header}")
    string(REPLACE "${decoder_end}" "#include \"${decoder_source}.inc\"\n#undef INST\n        }\n        for (size_t i = 0; i < t.size(); ++i)\n            for (auto const& e : all)\n                if ((i & make_fast_index(e.mask)) == make_fast_index(e.expect))\n                    t[i].push_back(e);\n        return t;" decoder_header "${decoder_header}")
    # The other use of the pattern list in the header (the instruction's name).
    string(REPLACE "#include \"./${decoder_name}.inc\"" "#include \"${decoder_source}.inc\"" decoder_header "${decoder_header}")
    write_derived("${PORT_BUILD_DIR}/include/dynarmic/frontend/${decoder}.h" "${decoder_header}")
endforeach()
# The override headers shadow upstream's only by include order: a definition on the target
# recompiles every dynarmic object that saw the upstream ones.
target_compile_definitions(dynarmic PRIVATE EDEN_DECODER_ONE_PARSE=1)

# Cancel low-lane extraction of a scalar that was just zero-extended to Q.
# Preserve other lanes, arbitrary vectors and all floating-point operations.
file(READ "${PROJECT_SOURCE_DIR}/src/dynarmic/src/dynarmic/ir/opt_passes.cpp" optimizer)
set(fold_anchor "        case Op::LeastSignificantWord:\n            FoldLeastSignificantWord(inst);\n            break;")
eden_require(optimizer "${fold_anchor}" "Pinned scalar folding boundary changed")
file(READ "${EDEN_PORT_DIR}/scalar-fold.inc" scalar_fold)
string(REPLACE "${fold_anchor}" "${fold_anchor}\n${scalar_fold}" optimizer "${optimizer}")
# One page lookup for nearby A64 accesses (dynarmic/page-reuse.cmake).
include("${EDEN_PORT_DIR}/dynarmic/page-reuse.cmake")
eden_page_reuse_opcodes()
eden_page_reuse_optimizer()
write_derived("${PORT_BUILD_DIR}/opt_passes.cpp" "${optimizer}")
eden_source_override(dynarmic ir/opt_passes.cpp "${PORT_BUILD_DIR}/opt_passes.cpp")

# Avoid a 64-bit mask load for Eden's packed pointer in the checked page-table path. Apply to
# both A32 and A64 emitters.
set(memory_relative "dynarmic/backend/x64/emit_x64_memory.h")
file(READ "${PROJECT_SOURCE_DIR}/src/dynarmic/src/${memory_relative}" memory_emitter)
set(pointer_mask "    // mask away attributes\n    if (ctx.conf.page_table_pointer_mask == 0) {")
# The A32 and the A64 lookup end their own sign extension differently; each closes the else.
set(pointer_end_a32 "        code.sar(page, 63 - int(*ctx.conf.page_table_sign_extension));\n    }\n")
set(pointer_end_a64 "        code.sar(page, *ctx.conf.page_table_sign_extension);\n    }\n")
foreach(anchor IN ITEMS pointer_mask pointer_end_a32 pointer_end_a64)
    string(REPLACE "${${anchor}}" "" without "${memory_emitter}")
    string(LENGTH "${memory_emitter}" before)
    string(LENGTH "${without}" after)
    string(LENGTH "${${anchor}}" each)
    math(EXPR found "(${before} - ${after}) / ${each}")
    if(anchor STREQUAL "pointer_mask")
        set(expected 2)
    else()
        set(expected 1)
    endif()
    if(NOT found EQUAL expected)
        message(FATAL_ERROR "Pinned page-table pointer decoding changed: ${found} of ${anchor}, expected ${expected}")
    endif()
endforeach()
string(REPLACE "${pointer_mask}" [=[    // Eden packs pointer bits 12..55. Sign extension removes the upper
    // attributes first, leaving a page mask that fits an x86 immediate.
    if (ctx.conf.page_table_pointer_mask == 0x00fffffffffff000ULL &&
        ctx.conf.page_table_sign_extension == 8) {
        code.shl(page, 8);
        code.sar(page, 8);
        code.and_(page, -4096);
    } else {
    // mask away attributes
    if (ctx.conf.page_table_pointer_mask == 0) {]=] memory_emitter "${memory_emitter}")
foreach(anchor IN ITEMS pointer_end_a32 pointer_end_a64)
    string(REPLACE "${${anchor}}" "${${anchor}}    }\n" memory_emitter "${memory_emitter}")
endforeach()
# The packed-pointer decoder above uses only immediates. Like upstream's
# unmasked absolute-offset path, it can reuse the index register for the page.
# Relative offsets and other pointer formats still need two scratch registers.
set(reuse_index "ctx.conf.absolute_offset_page_table && ctx.conf.page_table_pointer_mask == 0 ? page")
eden_patch(memory_emitter "${reuse_index}"
    "ctx.conf.absolute_offset_page_table && (ctx.conf.page_table_pointer_mask == 0 || (ctx.conf.page_table_pointer_mask == 0x00fffffffffff000ULL && ctx.conf.page_table_sign_extension == 8)) ? page"
    "Pinned page-table scratch allocation changed")
# Eden's mark is bit zero: use a normal test/branch instead of extracting carry.
# Keep the upstream bit-test path for every other configured mark position.
set(mark_test "        code.bt(page, *ctx.conf.page_table_marked_bit);\n        code.jc(abort, code.T_NEAR);")
eden_patch(memory_emitter "${mark_test}" [=[        if (*ctx.conf.page_table_marked_bit == 0) {
            code.test(page.cvt32(), 1);
            code.jnz(abort, code.T_NEAR);
        } else {
            code.bt(page, *ctx.conf.page_table_marked_bit);
            code.jc(abort, code.T_NEAR);
        }]=]
    "Pinned page-table mark check changed")
# Retain the ordinary page-table lookup on window misses. Reserve scratch
# registers before branching: allocator spills must run on both paths.
set(lookup_args "Xbyak::Label& abort, Xbyak::Reg64 vaddr)")
string(REPLACE "${lookup_args};"
    "Xbyak::Label& abort, Xbyak::Reg64 vaddr, std::optional<std::pair<Xbyak::Reg64, Xbyak::Reg64>> scratch = std::nullopt);"
    memory_emitter "${memory_emitter}")
string(REPLACE "${lookup_args} {"
    "Xbyak::Label& abort, Xbyak::Reg64 vaddr, std::optional<std::pair<Xbyak::Reg64, Xbyak::Reg64>> scratch) {"
    memory_emitter "${memory_emitter}")
string(REPLACE "const Xbyak::Reg64 page = ctx.reg_alloc.ScratchGpr(code);"
    "const Xbyak::Reg64 page = scratch ? scratch->first : ctx.reg_alloc.ScratchGpr(code);"
    memory_emitter "${memory_emitter}")
string(REPLACE "const Xbyak::Reg64 tmp = ctx.conf.absolute_offset_page_table"
    "const Xbyak::Reg64 tmp = scratch ? scratch->second : ctx.conf.absolute_offset_page_table"
    memory_emitter "${memory_emitter}")
set(memory_inc "dynarmic/backend/x64/emit_x64_memory.cpp.inc")
file(READ "${PROJECT_SOURCE_DIR}/src/dynarmic/src/${memory_inc}" memory_source)
# Exclusive operations already allocated these two registers before their
# monitor/early-exit branches. Never introduce a conditional allocator spill.
string(FIND "${memory_source}" "void AxxEmitX64::EmitExclusiveReadMemoryInline" exclusive_start)
if(exclusive_start LESS 0)
    message(FATAL_ERROR "Pinned ${memory_inc}: EmitExclusiveReadMemoryInline is missing")
endif()
string(SUBSTRING "${memory_source}" 0 ${exclusive_start} memory_prefix)
string(SUBSTRING "${memory_source}" ${exclusive_start} -1 memory_exclusive)
# Keep upstream's monitor and compare/exchange implementation, but allow
# checked page-table addresses when direct fastmem is unavailable.
string(REPLACE "ASSERT(conf.global_monitor && conf.fastmem_pointer);"
    "ASSERT(conf.global_monitor && (conf.fastmem_pointer || conf.page_table));"
    memory_exclusive "${memory_exclusive}")
string(REPLACE "if (!exception_handler.SupportsFastmem())"
    "if (!conf.page_table && !exception_handler.SupportsFastmem())"
    memory_exclusive "${memory_exclusive}")
string(REPLACE "if (fastmem_marker) {" "if (fastmem_marker || conf.page_table) {"
    memory_exclusive "${memory_exclusive}")
string(REPLACE "bool require_abort_handling = false;" "bool require_abort_handling = !fastmem_marker;"
    memory_exclusive "${memory_exclusive}")
foreach(arguments IN ITEMS "" ", tmp")
    set(old "= EmitFastmemVAddr(code, ctx, *abort, vaddr, require_abort_handling${arguments});")
    eden_patch(memory_exclusive "${old}"
        "= fastmem_marker ? EmitFastmemVAddr(code, ctx, *abort, vaddr, require_abort_handling${arguments}) : EmitExclusiveVAddrLookup(code, ctx, bitsize, *abort, vaddr, tmp2, tmp);"
        "Pinned exclusive lookup changed")
endforeach()
string(REPLACE "fastmem_patch_info.emplace(" "if (fastmem_marker) fastmem_patch_info.emplace("
    memory_exclusive "${memory_exclusive}")
set(memory_source "${memory_prefix}${memory_exclusive}")
include("${EDEN_PORT_DIR}/scalar-memory.cmake")
if(EDEN_A32_FASTMEM)
    include("${EDEN_PORT_DIR}/checked-fastmem.cmake")
endif()
if(EDEN_SHARED_JIT)
    eden_shared_jit_memory_inc()
endif()
eden_page_reuse_memory_inc()
write_derived("${PORT_BUILD_DIR}/include/${memory_inc}" "${memory_source}")
set(exclusive_lookup [=[template<typename EmitContext>
Xbyak::RegExp EmitExclusiveVAddrLookup(BlockOfCode& code, EmitContext& ctx, size_t bitsize,
        Xbyak::Label& abort, Xbyak::Reg64 vaddr, Xbyak::Reg64 page, Xbyak::Reg64 tmp) {
    if (bitsize > 8) {
        code.test(vaddr, u32(bitsize / 8 - 1));
        code.jnz(abort, code.T_NEAR);
    }
    // Natural alignment excludes page crossings, including CMPXCHG16B's
    // stricter alignment requirement. Skip the duplicate generic check.
    return EmitVAddrLookup(code, ctx, 8, abort, vaddr, std::make_optional(std::pair{page, tmp}));
}

]=])
set(fastmem_declaration "template<typename EmitContext>\nXbyak::RegExp EmitFastmemVAddr")
string(REPLACE "${fastmem_declaration}" "${exclusive_lookup}${fastmem_declaration}"
    memory_emitter "${memory_emitter}")
if(EDEN_SHARED_JIT)
    eden_shared_jit_memory_header()
endif()
# Ordered reads (LDAR, LDAPR, and every exclusive read: LDXR/LDAXR) were a locked RMW of zero
# (lock xadd), ~20 cycles and a full barrier each; a game's job and object-table code runs them in
# its hottest blocks. Under x86-TSO a naturally aligned 8-64-bit load is atomic and already has
# acquire semantics, and ordered writes stay xchg (a full barrier), so a plain load keeps ARM's
# STLR->LDAR order: the usual sequentially consistent mapping (load = mov, store = xchg). Exclusive
# reads stay correct because misaligned ones leave for the callback and the exclusive write's
# lock cmpxchg compares against the value read. 128-bit reads keep cmpxchg16b (a 16-byte load is
# not atomic). dev-settings jit_plain_ordered_reads=off restores the locked read.
set(ordered_read_old [=[const void* EmitReadMemoryMov(BlockOfCode& code, int value_idx, const Xbyak::RegExp& addr, bool ordered) {
    if (ordered) {
]=])
eden_patch(memory_emitter "${ordered_read_old}" [=[const void* EmitReadMemoryMov(BlockOfCode& code, int value_idx, const Xbyak::RegExp& addr, bool ordered) {
    if (ordered && (bitsize == 128 || !__atomic_load_n(&eden_plain_ordered_reads, __ATOMIC_RELAXED))) {
]=]
    "Pinned EmitReadMemoryMov changed")
string(REPLACE "#pragma once\n" "#pragma once\nextern \"C\" bool eden_plain_ordered_reads;  // ProsperoEden (CMakeLists.txt, ordered reads)\n"
    memory_emitter "${memory_emitter}")
write_derived("${PORT_BUILD_DIR}/include/${memory_relative}" "${memory_emitter}")
# New include overlays do not invalidate objects whose depfile still names
# upstream headers. Derive both translation units so the first build cannot
# silently keep old objects; subsequent depfiles track the overlay normally.
foreach(bits 32 64)
    set(memory_unit "a${bits}_emit_x64_memory.cpp")
    file(READ "${PROJECT_SOURCE_DIR}/src/dynarmic/src/dynarmic/backend/x64/${memory_unit}" memory_source)
    if(EDEN_SHARED_JIT)
        eden_shared_jit_memory_unit(${bits})
    endif()
    if(bits EQUAL 64)
        eden_page_reuse_memory_unit()
    endif()
    write_derived("${PORT_BUILD_DIR}/${memory_unit}" "${memory_source}")
    eden_source_override(dynarmic "backend/x64/${memory_unit}" "${PORT_BUILD_DIR}/${memory_unit}")
endforeach()


if(PS5_NATIVE)
    file(READ "${PROJECT_SOURCE_DIR}/src/dynarmic/src/dynarmic/common/spin_lock_x64.cpp" spin_source)
    string(FIND "${spin_source}" "namespace {\nstruct SpinLockImpl" spin_offset)
    if(spin_offset LESS 0)
        message(FATAL_ERROR "Pinned JIT monitor lock implementation changed")
    endif()
    string(SUBSTRING "${spin_source}" 0 ${spin_offset} spin_source)
    file(READ "${EDEN_PORT_DIR}/spin-lock.inc" spin_methods)
    write_derived("${PORT_BUILD_DIR}/spin_lock_x64.cpp" "${spin_source}${spin_methods}\n} // namespace Dynarmic\n")
    eden_source_override(dynarmic common/spin_lock_x64.cpp "${PORT_BUILD_DIR}/spin_lock_x64.cpp")
endif()

# Diagnostics record actual automatic cache evacuation, not explicit clears.
set(jit_interface "${PROJECT_SOURCE_DIR}/src/dynarmic/src/dynarmic/backend/x64/a64_interface.cpp")
file(READ "${jit_interface}" jit_source)
if(PS5_NATIVE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(compile_begin "        // LocationDescriptor ctor() does important ops (like tflags) do not skip")
    # The upstream compile block now brackets translation and emission with the multicore
    # stall gate. The batch overlay replaces the whole block, gate calls included.
    set(compile_end "        conf.callbacks->CompileEnd();\n        return entrypoint;")
    string(FIND "${jit_source}" "${compile_begin}" begin)
    string(FIND "${jit_source}" "${compile_end}" end)
    if(begin LESS 0 OR end LESS begin)
        message(FATAL_ERROR "Pinned JIT compilation boundary changed")
    endif()
    string(LENGTH "${compile_end}" end_length)
    math(EXPR end "${end} + ${end_length}")
    string(SUBSTRING "${jit_source}" 0 ${begin} prefix)
    string(SUBSTRING "${jit_source}" ${end} -1 suffix)
    file(READ "${EDEN_PORT_DIR}/jit-compile-batch.inc" compile_batch)
    set(jit_source "${prefix}${compile_batch}${suffix}")
endif()
set(pressure_site "            // Immediately evacuate cache")
eden_require(jit_source "${pressure_site}" "Pinned JIT cache evacuation changed.")
set(pressure_log "            std::fprintf(stderr, \"EDEN_JIT_PRESSURE core=%u capacity=%u remaining=%zu\\n\", unsigned(conf.processor_id), unsigned(conf.code_cache_size), block_of_code.SpaceRemaining());")
if(PS5_NATIVE)
    # Every whole-cache evacuation (first 200 per core, with the monotonic time the
    # performance reports use) and a counter for them (eden_jit_evacuation).
    set(pressure_log "            static thread_local unsigned pressure_count;\n            if (++pressure_count <= 200) std::printf(\"EDEN_JIT_PRESSURE core=%u capacity=%u remaining=%zu count=%u mono_ns=%lld\\n\", unsigned(conf.processor_id), unsigned(conf.code_cache_size), block_of_code.SpaceRemaining(), pressure_count, static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()));\n            if (eden_jit_evacuation) eden_jit_evacuation(unsigned(conf.processor_id));")
endif()
string(REPLACE "${pressure_site}"
    "${pressure_log}\n${pressure_site}"
    jit_source "${jit_source}")
if(PS5_NATIVE AND EDEN_DEV_PROFILE)
    # Development: time every block compilation (cache misses) per guest core.
    set(compile_site "        if (auto block = emitter.GetBasicBlock(descriptor))\n            return block->entrypoint;\n")
    eden_patch(jit_source "${compile_site}"
        "${compile_site}        struct EdenCompileTimer {\n            unsigned core;\n            std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();\n            ~EdenCompileTimer() {\n                if (eden_jit_compile)\n                    eden_jit_compile(core, static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count()));\n            }\n        } eden_compile_timer{unsigned(conf.processor_id)};\n"
        "Pinned JIT block lookup changed.")
    # Development: the compile phases of every block (eden_jit_phases).
    set(phase_old "            A64::Translate(ir_block, arch_descriptor, conf);\n            Optimization::Optimize(ir_block, conf, polyfill_options);\n            const auto entrypoint = emitter.Emit(ir_block, false).entrypoint;")
    eden_patch(jit_source "${phase_old}"
        "            const auto eden_t0 = std::chrono::steady_clock::now();\n            A64::Translate(ir_block, arch_descriptor, conf);\n            const auto eden_t1 = std::chrono::steady_clock::now();\n            Optimization::Optimize(ir_block, conf, polyfill_options);\n            const auto eden_t2 = std::chrono::steady_clock::now();\n            const auto entrypoint = emitter.Emit(ir_block, false).entrypoint;\n            if (eden_jit_phases) {\n                const auto eden_ns = [](auto a, auto b) { return static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count()); };\n                eden_jit_phases(unsigned(conf.processor_id), eden_ns(eden_t0, eden_t1), eden_ns(eden_t1, eden_t2), eden_ns(eden_t2, std::chrono::steady_clock::now()), descriptor.Value());\n            }"
        "Pinned JIT compile batch changed.")
    string(PREPEND jit_source "extern \"C\" void eden_jit_phases(unsigned core, unsigned long long translate, unsigned long long optimize, unsigned long long emit, unsigned long long location) __attribute__((weak));\n")
endif()
if(EDEN_SHARED_JIT)
    eden_shared_jit_interface()
endif()
write_derived("${PORT_BUILD_DIR}/a64_interface.cpp" "#include <chrono>\n#include <cstdio>\nextern \"C\" void eden_jit_evacuation(unsigned core) __attribute__((weak));\nextern \"C\" void eden_jit_compile(unsigned core, unsigned long long ns) __attribute__((weak));\n${jit_source}")
eden_source_override(dynarmic backend/x64/a64_interface.cpp "${PORT_BUILD_DIR}/a64_interface.cpp")

if(PS5_NATIVE)
    file(READ "${PROJECT_SOURCE_DIR}/src/dynarmic/src/dynarmic/backend/x64/a32_interface.cpp" a32_interface)
    string(REPLACE "            invalidate_entire_cache = true;"
        "            static thread_local unsigned pressure_count;\n            if (++pressure_count <= 3) std::printf(\"EDEN_JIT_PRESSURE bits=32 core=%u capacity=%u remaining=%zu\\n\", unsigned(conf.processor_id), unsigned(conf.code_cache_size), block_of_code.SpaceRemaining());\n            invalidate_entire_cache = true;"
        a32_interface "${a32_interface}")
    set(a32_emit "        return emitter.Emit(ir_block);\n    }")
    eden_patch(a32_interface "${a32_emit}"
        "        const auto emitted = emitter.Emit(ir_block);\n        if (eden_jit_block)\n            eden_jit_block(unsigned(conf.processor_id), descriptor.Value(), reinterpret_cast<const void*>(emitted.entrypoint), emitted.size);\n        return emitted;\n    }"
        "Pinned A32 block emission changed")
    write_derived("${PORT_BUILD_DIR}/a32_interface.cpp" "#include <cstdio>\nextern \"C\" void eden_jit_block(unsigned core, unsigned long long location, const void* entry, unsigned long long size) __attribute__((weak));\n${a32_interface}")
    eden_source_override(dynarmic backend/x64/a32_interface.cpp "${PORT_BUILD_DIR}/a32_interface.cpp")
endif()
