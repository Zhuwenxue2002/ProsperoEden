#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Apply the port's fixes to an unpacked Eden tree. Both the PS5 prepare step and the Linux host
# build use this, so a clean host build cannot skip the patches that the PS5 build gets.
# Usage: tools/apply-eden-patches.sh <eden-source-dir> <eden-archive-name>
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
eden=${1:?usage: apply-eden-patches.sh EDEN_DIR EDEN_ARCHIVE}
eden_archive=${2:?usage: apply-eden-patches.sh EDEN_DIR EDEN_ARCHIVE}
[[ -f $eden/CMakeLists.txt ]] || { echo "not an Eden source tree: $eden" >&2; exit 1; }
command -v patch >/dev/null || { echo "patch is required (apt install patch)" >&2; exit 1; }

# Each patch is applied once: one that reverses cleanly is already in the tree. One that neither
# reverses nor applies was changed after an earlier version of it went in, so the files it touches
# come back from the pinned archive first and the current patch is applied to those.
for eden_patch in "$root"/tools/eden-patches/*.diff; do
    [[ -e $eden_patch ]] || continue
    if patch -d "$eden" -p1 -R --dry-run -s -f < "$eden_patch" >/dev/null 2>&1; then
        continue
    fi
    echo "== Eden patch $(basename "$eden_patch")"
    if ! patch -d "$eden" -p1 -N --dry-run -s -f < "$eden_patch" >/dev/null 2>&1; then
        sed -n 's|^+++ b/||p' "$eden_patch" | sed 's|^|*/|' |
            xargs tar -xzf "$root/.deps/$eden_archive" --wildcards --strip-components=1 -C "$eden"
    fi
    patch -d "$eden" -p1 -N -s < "$eden_patch" || {
        echo "$eden_patch does not apply to Eden's source" >&2
        exit 1
    }
done
