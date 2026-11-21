#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"
# Nix sets HOST_CC/HOST_CXX to its Clang wrapper with libc++; a developer machine uses the
# versioned distro compilers.
host_cc=${HOST_CC:-clang-21}
host_cxx=${HOST_CXX:-clang++-21}
# Nix sets this to its clang-tools wrapper, whose scanner carries the same libc++/libc
# include paths as HOST_CXX (NixOS/nixpkgs#452260). CMake's default lookup would pick
# llvm's unwrapped clang-scan-deps instead, which cannot find <chrono> and other headers.
scan_deps=()
if [[ -n ${HOST_CLANG_SCAN_DEPS:-} ]]; then
    scan_deps=(-DCMAKE_CXX_COMPILER_CLANG_SCAN_DEPS="$HOST_CLANG_SCAN_DEPS")
fi
# nixpkgs' libcxxClang wrapper already selects libc++; passing -stdlib=libc++ again
# only makes the driver warn, which sirit's -Werror turns into a hard failure. Set the
# cache entries to empty instead of omitting them: CMake would otherwise keep the values
# an earlier build of this directory wrote, and the warning would come back on reuse.
stdlib_flags=(-DCMAKE_CXX_FLAGS=-stdlib=libc++ -DCMAKE_EXE_LINKER_FLAGS=-stdlib=libc++)
if [[ -n ${HOST_CLANG_SCAN_DEPS:-} ]]; then
    stdlib_flags=(-DCMAKE_CXX_FLAGS= -DCMAKE_EXE_LINKER_FLAGS=)
fi
mkdir -p .local build/headless-host build/fixture
bash tools/build-core-fixture.sh
# Thousands of dependency files and compiler checks are slow across /mnt/c.
cache_parent="${XDG_CACHE_HOME:-$HOME/.cache}"
if [[ ! -f .local/headless-cache ]] || [[ ! -d "$(cat .local/headless-cache)" ]]; then
    mkdir -p "$cache_parent"
    scratch=$(mktemp -d "$cache_parent/ps5-eden-headless.XXXXXX")
    printf '%s\n' "$root" > "$scratch/owner"
    printf '%s\n' "$scratch" > .local/headless-cache
fi
scratch=$(cat .local/headless-cache)
[[ "$scratch" == "$cache_parent"/ps5-eden-headless.* && "$(cat "$scratch/owner")" == "$root" ]]
eden="$scratch/source"
eden_archive=eden-4089cfc.tar.gz
source_changed=0
# As in prepare-build.sh: a tree unpacked from another archive is another Eden revision.
if [[ ! -f "$eden/CMakeLists.txt" || $(cat "$eden/.unpacked-from" 2>/dev/null) != "$eden_archive" ]]; then
    source_changed=1
    python3 - <<'PY'
import hashlib, json, pathlib
p = pathlib.Path('.deps/eden-4089cfc.tar.gz')
assert hashlib.sha256(p.read_bytes()).hexdigest() == json.loads(pathlib.Path('UPSTREAM.json').read_text())['archives'][p.name]
PY
    if [[ -d $eden/.cache ]]; then rm -rf "$scratch/source-cache" && mv "$eden/.cache" "$scratch/source-cache"; fi
    rm -rf "$eden"
    mkdir -p "$eden"
    tar -xzf ".deps/$eden_archive" --strip-components=1 -C "$eden"
    if [[ -d $scratch/source-cache ]]; then mv "$scratch/source-cache" "$eden/.cache"; fi
    printf '%s\n' "$eden_archive" > "$eden/.unpacked-from"
fi
printf '%s\n' '4089cfcffd66a0907dd8b70293b8b954527a0973' > "$eden/GIT-COMMIT"
printf '%s\n' 'ps5-headless' > "$eden/GIT-REFSPEC"
# Same patch step as make prepare: a clean host cache gets the fixes too.
bash "$root/tools/apply-eden-patches.sh" "$eden" "$eden_archive"
# A build directory belongs to the source tree and toolchain it was configured from. Archives
# keep the sources' original timestamps, so a build left from an older Eden can consider the new
# sources older than its objects and skip them. CMake also discards its cache when the compiler
# path changes, and then loses the include hook, module scanner and options this script passes.
# Drop the build directory for either change; the source cache below it keeps the downloads.
build="$scratch/build"
resolve_build_tool() {
    local tool=$1 resolved
    resolved=$(command -v -- "$tool" 2>/dev/null || true)
    printf '%s' "${resolved:-$tool}"
}
scan_deps_tool=${HOST_CLANG_SCAN_DEPS:-}
if [[ -z $scan_deps_tool ]]; then
    scan_deps_tool=$(command -v clang-scan-deps-21 2>/dev/null || command -v clang-scan-deps 2>/dev/null || true)
fi
build_toolchain=$(printf '%s\n' \
    "$(resolve_build_tool "$host_cc")" \
    "$(resolve_build_tool "$host_cxx")" \
    "$(resolve_build_tool "$scan_deps_tool")")
if [[ $source_changed == 1 ]] ||
   [[ $(cat "$build/.eden-archive" 2>/dev/null) != "$eden_archive" ]] ||
   [[ $(cat "$build/.toolchain" 2>/dev/null) != "$build_toolchain" ]]; then
    rm -rf "$build"
fi
mkdir -p "$build"
printf '%s\n' "$eden_archive" > "$build/.eden-archive"
# FFmpeg links configure probes through the compiler driver, not raw ld.
# Keep the derivative in our cache and regenerate its Makefile when it changes.
python3 - "$eden" "$build" <<'PY'
import pathlib, sys
source = pathlib.Path('.deps/mirror-4089cfcffd66a0907dd8b70293b8b954527a0973/externals/ffmpeg/CMakeLists.txt')
text = source.read_text()
for old, new in (
    ('--ld=${CMAKE_LINKER}', '--ld=${CMAKE_C_COMPILER}'),
    ('elseif (NOT (CMAKE_HOST_SYSTEM_PROCESSOR MATCHES CMAKE_SYSTEM_PROCESSOR\n    AND CMAKE_HOST_SYSTEM_NAME MATCHES CMAKE_SYSTEM_NAME))', 'elseif (CMAKE_CROSSCOMPILING)'),
    ('set(FFmpeg_MAKE_ARGS -j${SYSTEM_THREADS})', 'set(FFmpeg_MAKE_ARGS -j6)'),
):
    assert text.count(old) == 1, old
    text = text.replace(old, new)
target = pathlib.Path(sys.argv[1]) / 'externals/ffmpeg/CMakeLists.txt'
if target.read_text() != text:
    target.write_text(text)
    (pathlib.Path(sys.argv[2]) / '_deps/ffmpeg-build/Makefile').unlink(missing_ok=True)
PY
cmake -S "$eden" -B "$build" -G Ninja \
    -DCMAKE_C_COMPILER="$host_cc" -DCMAKE_CXX_COMPILER="$host_cxx" \
    "${scan_deps[@]}" \
    "${stdlib_flags[@]}" \
    -DCMAKE_BUILD_TYPE=Release -DENABLE_LTO=OFF -DEDEN_HOST_ASAN=OFF \
    -DCMAKE_PROJECT_yuzu_INCLUDE="$root/headless/inject.cmake" \
    -DENABLE_QT=OFF -DYUZU_CMD=OFF -DYUZU_ROOM=OFF -DYUZU_ROOM_STANDALONE=OFF \
    -DYUZU_TESTS=OFF -DBUILD_TESTING=OFF -DENABLE_OPENGL=OFF -DENABLE_CUBEB=OFF \
    -DENABLE_WEB_SERVICE=OFF -DENABLE_LIBUSB=OFF -DYUZU_CRASH_DUMPS=OFF \
    -DYUZU_USE_EXTERNAL_FFMPEG=ON -DENABLE_WERROR=OFF -Dzstd_FORCE_BUNDLED=ON -DVulkanHeaders_FORCE_BUNDLED=ON -DVulkanUtilityLibraries_FORCE_BUNDLED=ON \
    -DDYNARMIC_ENABLE_NO_EXECUTE_SUPPORT=ON -DDYNARMIC_IGNORE_ASSERTS=OFF \
    -DSDL_UNIX_CONSOLE_BUILD=ON -DSDL_X11=OFF -DSDL_WAYLAND=OFF \
    -DSDL_OPENGL=OFF -DSDL_OPENGLES=OFF -DSDL_RENDER=OFF -DSDL_GPU=OFF
# Configure succeeded with this toolchain; keep resuming this directory until it changes again.
printf '%s\n' "$build_toolchain" > "$build/.toolchain"
python3 -B "$root/headless/check_slab_lifetime.py" \
    "$build/headless/include/core/hle/kernel/slab_helpers.h" \
    "$scratch/source/src/core/hle/kernel/slab_helpers.h"
cmake --build "$build" --target eden-headless eden-romfs-check eden-devices-check eden-scalar-check eden-memory-check eden-ryujinx-check eden-mods-check eden-shader-cache-check eden-settings-check eden-patch-library-check eden-update-check eden-update-files-check eden-profiles-check eden-save-sync-check -j 6
python3 -B "$root/tools/check-sparse-header.py" "$build"
python3 -B "$root/tools/check-multiplayer-headers.py" "$build"
python3 -B "$root/tools/check-heap-growth.py"
python3 -B "$root/tools/check-crash-report.py"
python3 -B "$root/tools/check-stop-limit.py"
python3 -B "$root/tools/check-image-pages.py"
python3 -B "$root/tools/check-astc-policy.py"
python3 -B "$root/tools/check-guest-clock.py"
python3 -B "$root/tools/check-gc-scan.py"
"$build/bin/eden-scalar-check"
"$build/bin/eden-memory-check"
python3 -B "$root/tools/check-decoder-startup.py"
python3 -B "$root/headless/check_audio_shutdown.py" "$build/headless/core.cpp" "$scratch/source/src/core/core.cpp"
"$build/bin/eden-romfs-check"
"$build/bin/eden-ryujinx-check"
"$build/bin/eden-patch-library-check"
"$build/bin/eden-update-check"
"$build/bin/eden-update-files-check"
"$build/bin/eden-profiles-check"
"$build/bin/eden-save-sync-check"
"$build/bin/eden-mods-check"
"$build/bin/eden-shader-cache-check"
"$build/bin/eden-settings-check"
python3 -B "$root/tools/check-remote.py"
# The same against real RomM servers in Docker (only with ROMM_CHECK=1, and Docker).
python3 -B "$root/tools/check-romm.py"
bash tools/check-headless-devices.sh
cp "$build/bin/eden-headless" build/headless-host/eden-headless
cp "$build/compile_commands.json" build/headless-host/compile_commands.json
