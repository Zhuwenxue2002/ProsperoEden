#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Release runner only. Exercise PE file operations against temporary data,
# independently of the PS5 cross-compile and without a console or network.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$work"
json=$(python3 -B "$root/tools/deps.py" path nlohmann-json)
cc -c "$root"/third_party/miniz/{miniz,miniz_tdef,miniz_tinfl,miniz_zip}.c
sources=(
    "$root"/tools/ci/check-{storage,save-sync,catalog,directory,cover,romm,remote,haptics}.cpp
    "$root/headless/pad_haptics.cpp"
    "$root"/headless/remote/{save_backup,save_archive,catalog,catalog_cache,save_sync,download_files}.cpp
    "$root"/headless/remote/{remote,ftp,stream_check}.cpp
    "$root"/headless/remote/romm/{romm_client,romm_saves}.cpp
    "$root/headless/prosperoeden/pe/gfx/image.cpp"
)
# Each source has a distinct basename. Keep the JSON-heavy compilations
# bounded even on runners with many cores.
jobs=${JOBS:-$(nproc)}
printf '%s\0' "${sources[@]}" | xargs -0 -n 1 -P "$((jobs > 4 ? 4 : jobs))" \
    c++ -c -std=c++20 -pthread -Wall -Wextra -Werror -I"$root/headless" -I"${json%/*}" \
    -I"$root/headless/prosperoeden" -isystem "$root/third_party" -isystem "$root/third_party/miniz"
c++ -pthread ./*.o -lcrypto -o check-storage
./check-storage
