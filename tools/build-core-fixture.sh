#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"
mkdir -p build/fixture
clang-18 --target=aarch64-none-elf -c fixtures/core-homebrew.S -o build/fixture/core-homebrew.o
# Packaging asks for the one fixture it ships. With no arguments build the
# full diagnostic set, including intentionally wrong answers for negative checks.
build_fixture() {
    local name=$1
    shift
    if [[ -n $requested && $requested != "$name" ]]; then return; fi
    matched=true
    clang-18 --target=aarch64-none-elf -Os -ffreestanding -fno-builtin -fno-stack-protector \
        -mno-outline-atomics "$@" -c fixtures/core-services.c -o "build/fixture/$name-c.o"
    ld.lld-18 -T fixtures/core-homebrew.ld build/fixture/core-homebrew.o "build/fixture/$name-c.o" \
        -o "build/fixture/$name.elf"
    llvm-objcopy-18 -O binary "build/fixture/$name.elf" "build/fixture/$name.nro"
    python3 -B headless/check.py --fixture "build/fixture/$name.nro"
}
requested=${1:-}
matched=false
build_fixture core-homebrew
build_fixture core-devices -DEDEN_GUEST_DEVICES=1
build_fixture core-save-write -DEDEN_GUEST_SAVE_PHASE=1
build_fixture core-save-read -DEDEN_GUEST_SAVE_PHASE=2
build_fixture core-threads -DEDEN_GUEST_THREADS_EXPECTED=40000
build_fixture core-threads-wrong -DEDEN_GUEST_THREADS_EXPECTED=39999
build_fixture core-fp -DEDEN_GUEST_FP=7
build_fixture core-fp-wrong -DEDEN_GUEST_FP=6
build_fixture core-lifecycle -DEDEN_GUEST_LIFECYCLE=1
build_fixture core-lifecycle-wrong -DEDEN_GUEST_LIFECYCLE=0
build_fixture core-churn -DEDEN_GUEST_CHURN=1
build_fixture core-integration -DEDEN_GUEST_LIFECYCLE=1 -DEDEN_GUEST_THREADS_EXPECTED=40000 -DEDEN_GUEST_FP=7
if ! "$matched"; then
    echo "Unknown fixture: $requested" >&2
    exit 2
fi
