#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Print the same checkout-specific directory for CI cache restore and make prepare.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"
# Thousands of small files: keep the build cache on a native Linux filesystem, one per checkout.
cache_parent="${XDG_CACHE_HOME:-$HOME/.cache}"
scratch=$(cat .local/headless-cache 2>/dev/null || true)
if [[ ! -d $scratch ]]; then
    scratch="$cache_parent/ps5-eden-headless.$(printf '%s' "$root" | sha256sum | cut -c1-12)"
    mkdir -p .local "$scratch"
    if [[ ! -e $scratch/owner ]]; then
        printf '%s\n' "$root" > "$scratch/owner"
    fi
fi
if [[ $scratch != "$cache_parent"/ps5-eden-headless.* || $(cat "$scratch/owner") != "$root" ]]; then
    echo "Invalid build cache for $root: $scratch" >&2
    exit 1
fi
printf '%s\n' "$scratch" > .local/headless-cache
printf '%s\n' "$scratch"
