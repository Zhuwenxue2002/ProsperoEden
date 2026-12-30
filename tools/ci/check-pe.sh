#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Release runner only. Use temporary data, simulated services and pad/audio
# ports, independently of the PS5 cross-compile.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$work"
json=$(python3 -B "$root/tools/deps.py" path nlohmann-json)
export CCACHE_NAMESPACE=pe-runner-checks
ccache --zero-stats
for file in "$root"/third_party/miniz/{miniz,miniz_tdef,miniz_tinfl,miniz_zip}.c; do
    ccache cc -c "$file"
done
sources=(
    "$root"/tools/ci/check-{storage,save-sync,catalog,directory,cover,romm,remote}.cpp
    "$root"/tools/ci/check-{pad-buttons,haptics,menu-audio,library-scan,textures}.cpp
    "$root"/headless/pad_{buttons,haptics}.cpp
    "$root"/headless/prosperoeden/pe/audio/{mixer,sounds,wav}.cpp
    "$root"/headless/remote/{save_backup,save_archive,catalog,catalog_cache,save_sync,download_files}.cpp
    "$root"/headless/remote/{remote,ftp,stream_check}.cpp
    "$root"/headless/remote/romm/{romm_client,romm_saves}.cpp
    "$root/headless/loading_art.cpp"
    "$root/headless/prosperoeden/pe/gfx/image.cpp"
    "$root/headless/prosperoeden/pe/ui/textures.cpp"
)
# Each source has a distinct basename. Keep the JSON-heavy compilations
# bounded even on runners with many cores.
jobs=${JOBS:-$(nproc)}
parallel=$((jobs > 4 ? 4 : jobs))
flags=(-std=c++20 -pthread -Wall -Wextra -Werror -I"$root/headless" -I"${json%/*}"
       -I"$root/headless/prosperoeden" -isystem "$root/third_party" -isystem "$root/third_party/miniz")
printf '%s\0' "${sources[@]}" | xargs -0 -n 1 -P "$parallel" ccache c++ -c "${flags[@]}"
c++ -pthread ./*.o -lcrypto -o check-pe

# The directory check above mocks the console's getdents. Link the updater
# separately so its recovery tests enumerate real temporary directories.
mkdir launcher
cd launcher
lua="$root/third_party/lua"
lua_sources=()
for file in "$lua"/*.c; do
    case ${file##*/} in
        lua.c|luac.c|linit.c|liolib.c|loslib.c|loadlib.c|ldblib.c) continue ;;
    esac
    lua_sources+=("$file")
done
printf '%s\0' "${lua_sources[@]}" | xargs -0 -n 1 -P "$parallel" \
    ccache c++ -x c++ -std=c++20 -w -include "$lua/runtime_api.hpp" -c
printf '%s\0' "$root/tools/ci/check-launcher-updates.cpp" "$root/headless/prosperoeden/pe/ui/launcher_updates.cpp" |
    xargs -0 -n 1 -P "$parallel" ccache c++ -c "${flags[@]}" -I"$lua"
c++ -pthread ./*.o ../miniz*.o -lcrypto -o check-launcher
cd "$work"
mkdir application
cd application
for file in "$root"/headless/update_check/{self_update,self_update_sha256,update_check}.c; do
    ccache clang-18 -std=c11 -Wall -Wextra -Werror -DUPDATE_CHECK_NO_NETWORK -c "$file"
done
printf '%s\0' "$root"/tools/ci/check-{self-update,update-job}.cpp "$root"/headless/self_update_helper/{archive,files,updater}.cpp |
    xargs -0 -n 1 -P "$parallel" ccache clang++-18 -c "${flags[@]}" -I"$root/headless/update_check" \
        -fno-exceptions -fno-rtti
clang++-18 -pthread check-self-update.o archive.o files.o updater.o update_check.o self_update_sha256.o \
    ../miniz*.o -Wl,--wrap=rename -o check-application
clang++-18 -pthread check-update-job.o self_update.o self_update_sha256.o update_check.o \
    -Wl,--wrap=pthread_mutex_unlock -o check-job
cd "$work"

# Substitute just the Eden module with the fixture's room member. The
# production resolver, join worker, snapshots and directory parser stay intact.
mkdir rooms
cd rooms
sed '/^import network;$/d' "$root/headless/multiplayer.cpp" > multiplayer.inc
printf '%s\0' "$root/tools/ci/check-multiplayer.cpp" "$root/headless/multiplayer_directory.cpp" |
    xargs -0 -n 1 -P "$parallel" ccache clang++-18 -c "${flags[@]}" -I.
clang++-18 -pthread ./*.o -Wl,--wrap=getaddrinfo -o check-rooms
cd "$work"
ccache --show-stats
./check-pe
./launcher/check-launcher
./application/check-application
./application/check-job
./rooms/check-rooms
