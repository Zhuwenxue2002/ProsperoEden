#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
scratch=$(cat "$root/.local/headless-cache")
[[ "$(cat "$scratch/owner")" == "$root" ]]
export PS5_PAYLOAD_SDK="$scratch/sdk"
# An out-of-tree FFmpeg build can use the verified extraction directly.
# deps.py resolves the archive's "creates" entry to the configure script.
configure=$(python3 -B "$root/tools/deps.py" path ffmpeg)
test -f "$configure"
mkdir -p "$scratch/ffmpeg-native"
cd "$scratch/ffmpeg-native"
# Use the same pinned, minimal decoder set as the Linux core. Avoid the full
# prebuilt FFmpeg package's unrelated codec and C++ runtime dependencies.
bash "$configure" --prefix="$scratch/ffmpeg-native/install" \
    --enable-cross-compile --arch=x86_64 --target-os=freebsd \
    --cc="bash $root/tools/ffmpeg-ps5-cc.sh" --ld="bash $root/tools/ffmpeg-ps5-cc.sh" \
    --ar=llvm-ar-18 --ranlib=llvm-ranlib-18 --nm=llvm-nm-18 \
    --disable-autodetect --disable-everything --disable-programs --disable-doc \
    --disable-avdevice --disable-avformat --disable-network --disable-swresample \
    --enable-decoder=h264,vp8,vp9 --enable-filter=yadif,scale --enable-pic \
    --enable-pthreads --disable-shared --enable-static
make -j"${EDEN_BUILD_JOBS:-$(nproc)}"
make install
touch "$scratch/ffmpeg-native/install/.complete"
