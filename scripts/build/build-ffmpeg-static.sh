#!/usr/bin/env bash
# 构建 Debian/OBS 与 Docker 镜像共用的 FFmpeg 静态库。
set -euo pipefail

prefix="$1"
work_dir="$2"
jobs="$3"
shift 3

if [ "$#" -gt 0 ]; then
    archive="$1"
    shift
else
    # shellcheck source=common.sh
    source "$(dirname "${BASH_SOURCE[0]}")/common.sh"
    TM_LOCK_DIR="$work_dir"
    TM_FFMPEG_SOURCE="$work_dir/ffmpeg-$TM_FFMPEG_VERSION.tar.gz"
    tm_ensure_ffmpeg_source
    archive="$TM_FFMPEG_SOURCE"
fi

source_dir="$work_dir/source"
rm -rf -- "$source_dir"
mkdir -p -- "$source_dir"
tar -xzf "$archive" -C "$source_dir" --strip-components=1
cd "$source_dir"

# 卡拉 OK 缓存需要 FLAC 编码器和封装器，PCM/WAV 用作回退。
if ! ./configure \
    --prefix="$prefix" --libdir="$prefix/lib" \
    --enable-static --disable-shared \
    --disable-programs --disable-doc \
    --disable-everything \
    --enable-decoder="mp3*,aac*,flac,vorbis*,opus,wavpack*,wmav*,ape,alac,pcm*,libopus,png,mjpeg,bmp,gif,webp" \
    --enable-demuxer="mp3,aac,flac,ogg,opus,wav,wv,wma*,ape,alac,mov,m4a,rm,aiff,image2,png_pipe,webp_pipe,bmp_pipe,gif" \
    --enable-encoder="flac,pcm_s16le,mjpeg" \
    --enable-muxer="flac,wav" \
    --enable-parser="mpegaudio,aac,flac,vorbis,opus" \
    --enable-protocol="file" \
    --enable-filter="aresample" \
    --disable-network --disable-iconv \
    --disable-libxcb --disable-xlib --enable-zlib --disable-bzlib \
    --disable-vaapi --disable-vdpau --disable-cuda \
    --disable-x86asm \
    --disable-ffplay --disable-ffprobe --disable-ffmpeg \
    "$@"; then
    if [ -f ffbuild/config.log ]; then
        tail -n 120 ffbuild/config.log >&2
    fi
    exit 1
fi
make -j"$jobs"
make install
