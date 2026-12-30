#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
[[ $# == 0 || ( $# == 1 && ( "$1" == --devices || "$1" == --graphics || "$1" == --gpu-probe ) ) ]]
devices=OFF
graphics=OFF
probe=OFF
if [[ ${1:-} == --devices ]]; then devices=ON; fi
if [[ ${1:-} == --graphics ]]; then graphics=ON; fi
if [[ ${1:-} == --gpu-probe ]]; then graphics=ON; probe=ON; fi
jobs=${EDEN_BUILD_JOBS:-$(nproc)}
[[ "$jobs" =~ ^[1-9][0-9]*$ ]] || { echo "Invalid EDEN_BUILD_JOBS: $jobs" >&2; exit 1; }
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
command -v ninja >/dev/null
cache=$(command -v ccache)
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"
# A C++ module importer can have unchanged source and flags after Eden changes
# a type layout. Keep native objects from other pins or patches out of lookups,
# including objects restored from a shared Actions cache or release snapshot.
eden_inputs=$(sha256sum UPSTREAM.json tools/apply-eden-patches.sh tools/eden-patches/*.diff | sha256sum)
export CCACHE_NAMESPACE="pe-eden-${eden_inputs%% *}"
scratch=$(cat .local/headless-cache)
[[ "$scratch" == "${XDG_CACHE_HOME:-$HOME/.cache}"/ps5-eden-headless.* && "$(cat "$scratch/owner")" == "$root" ]]
eden_archive=$(cat "$scratch/source/.unpacked-from" 2>/dev/null || true)
[[ -n $eden_archive ]] || { echo 'Eden source is not prepared; run make prepare first.' >&2; exit 1; }
# A native build directory belongs to the Eden archive it was configured from. prepare-build.sh
# replaces the source tree when the pin changes, but archives keep the sources' original
# timestamps: Ninja can then treat the old objects as newer than the new sources and keep them.
native="$scratch/native-local"
if [[ $(cat "$native/.eden-archive" 2>/dev/null) != "$eden_archive" ]]; then
    rm -rf "$native"
fi
mkdir -p "$native"
printf '%s\n' "$eden_archive" > "$native/.eden-archive"
# prepare-build.sh sets up the same SDK for FFmpeg and Eden.
test -f "$scratch/sdk/.complete"
if [[ ! -f "$scratch/cdeps/.complete" ]]; then
    mkdir -p "$scratch/cdeps"
    cp -a "${EDEN_CDEPS_SOURCE:-$root/.deps/pacbrew-0.41.1/opt/ps5-payload-sdk/target/user/homebrew}/." "$scratch/cdeps/"
    touch "$scratch/cdeps/.complete"
fi
export PS5_PAYLOAD_SDK="$scratch/sdk"
export EDEN_NATIVE_C_DEPS="$scratch/cdeps"
export PKG_CONFIG_LIBDIR="$scratch/empty-pkgconfig"
export PKG_CONFIG_PATH=
mkdir -p "$PKG_CONFIG_LIBDIR"
cdeps="$EDEN_NATIVE_C_DEPS"
test -f "$cdeps/lib/libcrypto.a"
ffmpeg="$scratch/ffmpeg-native/install"
test -f "$ffmpeg/lib/libavcodec.a" || { echo 'Run tools/build-headless-ffmpeg.sh first.' >&2; exit 1; }
# These source checks need no compiler output. Report broken launcher and
# session wiring before configuring and compiling the core.
if [[ ${EDEN_SKIP_SOURCE_CHECKS:-0} != 1 ]]; then
    python3 -B "$root/tools/check-menu-language.py"
    python3 -B "$root/tools/check-launcher-theme.py"
    python3 -B "$root/tools/check-performance-settings.py"
    python3 -B "$root/tools/check-game-name.py"
    python3 -B "$root/tools/check-game-title.py"
fi
cmake -S "$scratch/source" -B "$native" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$root/headless/ps5.cmake" -DPS5_NATIVE=ON -DEDEN_DEVICE_FRONTEND="$devices" \
    -DCMAKE_BUILD_TYPE=Release -DENABLE_LTO=OFF \
    -DEDEN_PS5_VULKAN="${EDEN_PS5_VULKAN:-OFF}" \
    -DEDEN_VULKAN_DRIVER="${EDEN_VULKAN_DRIVER:-CUSTOM}" \
    -DEDEN_DEV_VULKAN="${EDEN_DEV_VULKAN:-OFF}" \
    -DCMAKE_C_COMPILER_LAUNCHER="$cache" -DCMAKE_CXX_COMPILER_LAUNCHER="$cache" \
    -DEDEN_DEV_ROM_ID="${EDEN_DEV_ROM_ID:-}" \
    -DEDEN_DEV_PROFILE="${EDEN_DEV_PROFILE:-OFF}" \
    -DEDEN_DEV_PROFILE_TITLE="${EDEN_DEV_PROFILE_TITLE:-$(cat "$root/.local/dev-profile-title" 2>/dev/null || true)}" \
    -DEDEN_DEV_WAIT_CALLERS="${EDEN_DEV_WAIT_CALLERS:-OFF}" \
    -DCMAKE_FIND_USE_SYSTEM_ENVIRONMENT_PATH=ON \
    -DCMAKE_PROJECT_yuzu_INCLUDE="$root/headless/inject.cmake" \
    -DEDEN_GPU_PROBE="$probe" -DENABLE_QT=OFF -DYUZU_CMD=OFF -DYUZU_ROOM=OFF -DYUZU_ROOM_STANDALONE=OFF \
    -DYUZU_TESTS=OFF -DBUILD_TESTING=OFF -DENABLE_OPENGL="$graphics" -DEDEN_PS5_OPENGL="$graphics" -DENABLE_CUBEB=OFF \
    -DENABLE_WEB_SERVICE=OFF -DENABLE_LIBUSB=OFF -DYUZU_CRASH_DUMPS=OFF \
    -U 'FFmpeg_*' -DYUZU_USE_EXTERNAL_FFMPEG=OFF -DFFMPEG_DIR="$ffmpeg" \
    -DOPENSSL_INCLUDE_DIR="$cdeps/include" -DOPENSSL_SSL_LIBRARY="$cdeps/lib/libssl.a" \
    -DOPENSSL_CRYPTO_LIBRARY="$cdeps/lib/libcrypto.a" -DOpenSSL_FORCE_SYSTEM=ON \
    -DZLIB_INCLUDE_DIR="$cdeps/include" -DZLIB_LIBRARY="$cdeps/lib/libz.a" \
    -DENABLE_WERROR=OFF -Dzstd_FORCE_BUNDLED=ON -DVulkanHeaders_FORCE_BUNDLED=ON -DVulkanUtilityLibraries_FORCE_BUNDLED=ON -DBoost_FORCE_BUNDLED=ON \
    -DDYNARMIC_ENABLE_NO_EXECUTE_SUPPORT=ON -DDYNARMIC_IGNORE_ASSERTS=OFF \
    -DSDL_UNIX_CONSOLE_BUILD=ON -DSDL_OPENGL=OFF -DSDL_OPENGLES=OFF -DSDL_RENDER=OFF -DSDL_GPU=OFF
python3 -B "$root/headless/check_slab_lifetime.py" \
    "$native/headless/include/core/hle/kernel/slab_helpers.h" \
    "$scratch/source/src/core/hle/kernel/slab_helpers.h"
echo "Building Eden with $jobs parallel jobs"
cmake --build "$native" --target eden-headless core -j "$jobs"
# In every build, check the sparse table operations and multiplayer layouts together.
python3 -B "$root/tools/check-derived-headers.py" "$native"
# Source checks of the release configuration (development builds opt out: EDEN_SKIP_SOURCE_CHECKS=1).
[[ ${EDEN_SKIP_SOURCE_CHECKS:-0} == 1 ]] && exit 0
python3 -B "$root/headless/check_audio_shutdown.py" "$native/headless/core.cpp" "$scratch/source/src/core/core.cpp"
# These checks read the finished build and compile their fixtures in separate
# temporary folders. Start the two longest ones first. Keep the same gates
# for device and GPU-probe builds and fail packaging if any check fails.
checks=(
    tools/check-jit-allocator.py
    tools/check-crash-report.py
    tools/check-load-failure.py
    tools/check-nso-memory.py
    tools/check-performance.py
    tools/check-startup-performance.py
    tools/check-worker-affinity.py
    tools/check-tsc-fallback.py
    tools/check-jit-protection.py
    tools/check-jit-patch-lookup.py
    tools/check-jit-assert.py
    tools/check-system-keyboard.py
    tools/check-hud.py
    tools/check-game-frame-summary.py
)
if [[ "$probe" == OFF ]]; then
    checks+=(tools/check-exclusive-monitor.py)
else
    # The graphics-only entry returns before Core construction; its JIT is dead-stripped.
    python3 -B "$root/tools/check-gpu-probe.py" --self-test
    checks+=(tools/check-native-queue-probe.py)
fi
if [[ "$graphics" == ON ]]; then
    checks+=(
        tools/check-native-gpu-thread.py
        tools/check-gpu-producer-stop.py
        tools/check-gpu-sync-stop.py
        tools/check-nvdrv-process-lifetime.py
        tools/check-integer-buffer-clear.py
        tools/check-game-capture-shutdown.py
    )
fi
check_jobs=$((jobs > 4 ? 4 : jobs))
echo "Running ${#checks[@]} release checks with $check_jobs parallel jobs"
# Several fixtures intentionally trigger fatal signals. They inspect wait
# status and PE's own reports, and never need Linux core files.
ulimit -c 0
printf '%s\0' "${checks[@]}" | xargs -0 -n 1 -P "$check_jobs" python3 -B
