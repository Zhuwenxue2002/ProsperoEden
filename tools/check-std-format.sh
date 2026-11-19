#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Does the console toolchain's standard library give the console build std::format?
#
# Eden's newest source formats its log lines with std::format and no longer depends on fmt. This
# probe answers the one question that decides whether that source can be built here at all, and it
# answers it separately from the port's own patches: if this fails, the wall is the toolchain, not
# a patch that no longer matches.
#
# Run after `make deps` (the SDK comes from the boilerplate's setup), or with PS5_PAYLOAD_SDK set.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
sdk=${PS5_PAYLOAD_SDK:-$root/../ps5-native-app-boilerplate/.deps/native/ps5-payload-sdk}
compiler="$sdk/bin/prospero-clang++"
[[ -x $compiler ]] || compiler="$sdk/bin/prospero-clang"
test -x "$compiler" || {
    echo "check-std-format: no console compiler under $sdk/bin (run make deps, or set PS5_PAYLOAD_SDK)" >&2
    exit 1
}

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

echo "check-std-format: SDK $sdk"
PS5_PAYLOAD_SDK="$sdk" "$compiler" --version | head -1 || true

# 1. The header and the type exist.
echo 'check-std-format: compiling <format>' >&2
if ! PS5_PAYLOAD_SDK="$sdk" "$compiler" -std=c++20 -O2 -fPIC -c \
        "$root/tools/check-std-format.cpp" -o "$work/probe.o"; then
    echo 'check-std-format: <format> does not compile — the console standard library has no std::format' >&2
    exit 1
fi
echo 'check-std-format: <format> compiles' >&2

# 2. The library provides what the header calls. The format string is dynamic, so vformat is a
#    real symbol, not something the compiler can fold away.
echo 'check-std-format: linking the probe' >&2
if ! PS5_PAYLOAD_SDK="$sdk" "$compiler" -std=c++20 -O2 -fPIC -shared -Wl,--no-undefined \
        "$work/probe.o" -o "$work/libprobe.so"; then
    echo 'check-std-format: <format> compiles, but the console standard library does not provide' >&2
    echo 'check-std-format: std::format at link time (see the undefined symbols above).' >&2
    exit 1
fi

echo 'check-std-format: std::format is available to the console build' >&2
