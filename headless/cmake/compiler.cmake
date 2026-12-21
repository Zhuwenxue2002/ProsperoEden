# SPDX-License-Identifier: GPL-3.0-or-later
# The PS5 SDK's arpa/netdb headers do not pull in netinet/in.h, where IPPROTO_TCP is
# defined; hydrocarbon's socket module names the constant in its connect hints.
if(PS5_NATIVE AND TARGET hydrocarbon)
    target_compile_definitions(hydrocarbon PRIVATE IPPROTO_TCP=6)
endif()

# Keep successful JIT invariant checks inline; preserve upstream failure handling.
# Use a private include root so other core/renderer targets retain their headers.
file(READ "${PROJECT_SOURCE_DIR}/src/common/assert.h" jit_assert_header)
file(READ "${EDEN_PORT_DIR}/jit_assert.inc" jit_assert_override)
write_derived("${PORT_BUILD_DIR}/jit-checks/common/assert.h"
    "${jit_assert_header}\n${jit_assert_override}")
target_include_directories(dynarmic BEFORE PRIVATE "${PORT_BUILD_DIR}/jit-checks")
# Let the existing compiler inline across the JIT's translation units. Keep the
# rest of the native application on its qualified non-LTO build path.
target_compile_options(dynarmic PRIVATE -flto=thin)
if(PS5_NATIVE)
    # The GPU thread's per-draw work (command processing, buffer/texture caches) spans
    # video_core's translation units, and the console's CPU is a Zen 2 (AVX2, BMI2, LZCNT/TZCNT).
    # Not common or core: with them a title never reached its first frame (their fiber switches
    # move guest threads between host threads, which cross-unit inlining may not survive).
    target_compile_options(video_core PRIVATE -flto=thin -march=znver2)
endif()
if(NOT PS5_NATIVE)
    target_link_options(dynarmic INTERFACE -fuse-ld=lld-21)
endif()

# Clang 18 does not accept the upstream GCC TLS-dialect flag. Use the same
# compiler-rt emulated TLS configuration already qualified by G6 on PS5.
# Linux must match its system libstdc++'s native TLS ABI.
foreach(eden_target common core audio_core video_core hid_core network input_common frontend_common shader_recompiler gpu_logging dynarmic)
    if(TARGET ${eden_target})
        get_target_property(options ${eden_target} COMPILE_OPTIONS)
        if(options)
            list(FILTER options EXCLUDE REGEX "mtls-dialect")
            set_property(TARGET ${eden_target} PROPERTY COMPILE_OPTIONS "${options}")
        endif()
        if(PS5_NATIVE)
            target_compile_options(${eden_target} PRIVATE -femulated-tls)
        endif()
    endif()
endforeach()
if(PS5_NATIVE)
    set(COMPILER_RT "${PORT_ROOT}/.deps/compiler-rt-18.1.8")
    file(READ "${COMPILER_RT}/emutls.c" emutls)
    string(REPLACE "#define EMUTLS_SKIP_DESTRUCTOR_ROUNDS 0" "#define EMUTLS_SKIP_DESTRUCTOR_ROUNDS 1" emutls "${emutls}")
    write_derived("${PORT_BUILD_DIR}/emutls.c" "${emutls}")
    target_sources(common PRIVATE "${PORT_BUILD_DIR}/emutls.c")
    target_include_directories(common PRIVATE "${COMPILER_RT}")
endif()
# ReShade's effect compiler takes alloca from <malloc.h>, which the Payload SDK replaces by an
# #error. Its own copy of that header, for this target alone.
if(PS5_NATIVE AND TARGET reshadefx)
    write_derived("${PORT_BUILD_DIR}/reshadefx-compat/malloc.h"
        "#pragma once\n#include <stdlib.h>\n#ifndef alloca\n#define alloca __builtin_alloca\n#endif\n")
    target_include_directories(reshadefx BEFORE PRIVATE "${PORT_BUILD_DIR}/reshadefx-compat")
endif()
