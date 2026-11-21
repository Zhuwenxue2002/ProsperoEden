#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Sourced by the desktop previews before they compile. An object file carries its compiler's ABI
# and the C++ standard library it was built against; reusing a GCC/libstdc++ object in a
# Clang/libc++ link fails. Key the object directory by both compilers and the C++ standard
# library so switching toolchains rebuilds everything instead of mixing ABI-incompatible objects.
# The two previews also compile different entry points (PE_RUNTIME_PREVIEW), so keep their
# objects apart even with the same compiler.
: "${build:?}" "${cxx:?}" "${object_cache_flavor:?}"
cc=${HOST_CC:-cc}
object_cache_id=$(
    {
        command -v "$cxx" || true
        "$cxx" --version | sed -n '1p'
        command -v "$cc" || true
        "$cc" --version | sed -n '1p'
        "$cxx" -std=c++20 -E -x c++ -dM -include cstddef /dev/null |
            sed -n 's/^#define \(__GLIBCXX__\|_LIBCPP_VERSION\) .*/\1/p'
    } | sha256sum | cut -c1-16
)
object_dir="$build/obj/$object_cache_flavor-$object_cache_id"
mkdir -p "$object_dir"
