#!/usr/bin/env bash
set -euo pipefail

: "${DEVKITPRO:?Set DEVKITPRO to the devkitPro installation}"
export PATH="${DEVKITA64:-$DEVKITPRO/devkitA64}/bin:$PATH"
here=$(cd "$(dirname "$0")" && pwd)
prefix="$here/switch"
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT

tar -xJf "$here/ffmpeg-7.1.4.tar.xz" -C "$build"
mkdir "$build/obj"
cd "$build/obj"
../ffmpeg-7.1.4/configure \
    --arch=aarch64 --cpu=cortex-a57 --target-os=none \
    --enable-cross-compile --cross-prefix=aarch64-none-elf- \
    --prefix="$prefix" --enable-pic --enable-static --disable-shared \
    --extra-cflags="-march=armv8-a+crc+crypto -mtp=soft" \
    --disable-autodetect --disable-everything --disable-programs --disable-doc \
    --disable-network --disable-pthreads --disable-iconv \
    --disable-avdevice --disable-avfilter --disable-postproc \
    --enable-demuxer=mov --enable-protocol=file \
    --enable-decoder=h264,aac --enable-parser=h264,aac
make -j "${FFMPEG_JOBS:-4}"
make install-libs install-headers
touch "$prefix/.built"
