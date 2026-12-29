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
c++ -std=c++20 -pthread -Wall -Wextra -Werror -I"$root/headless" -I"${json%/*}" \
    -I"$root/headless/prosperoeden" -isystem "$root/third_party" \
    -isystem "$root/third_party/miniz" "$root/tools/ci/check-storage.cpp" \
    "$root/headless/remote/save_backup.cpp" "$root/headless/remote/save_archive.cpp" \
    "$root/headless/remote/catalog.cpp" "$root/headless/remote/save_sync.cpp" \
    "$root/tools/ci/check-save-sync.cpp" "$root/tools/ci/check-catalog.cpp" \
    "$root/tools/ci/check-directory.cpp" "$root/headless/remote/download_files.cpp" \
    "$root/tools/ci/check-cover.cpp" "$root/headless/prosperoeden/pe/gfx/image.cpp" \
    ./*.o -lcrypto -o check-storage
./check-storage
python3 -B "$root/tools/check-game-title.py"
