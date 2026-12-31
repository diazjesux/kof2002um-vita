#!/bin/sh
# Builds KOF2002UM_PrepareData.exe on Linux (mingw-w64, nasm, pkg-config, make).
# Usage: ./build.sh X264_SOURCE_FOLDER FFMPEG_SOURCE_FOLDER      (tested with x264 0.164.3108 and FFmpeg 6.1.1)
set -e
H=x86_64-w64-mingw32
HERE=$(cd "$(dirname "$0")" && pwd)
if [ ! -f "$HERE/ffmpeg.exe" ]; then
    X264=$(cd "$1" && pwd); FF=$(cd "$2" && pwd); P=$HERE/libs
    (cd "$X264" && ./configure --host=$H --cross-prefix=$H- --prefix="$P" --enable-static --disable-cli --disable-opencl \
        --bit-depth=8 --chroma-format=420 --enable-strip && make -j4 && make install)
    (cd "$FF" && PKG_CONFIG_LIBDIR="$P/lib/pkgconfig" ./configure --arch=x86_64 --target-os=mingw32 --cross-prefix=$H- \
        --pkg-config=pkg-config --pkg-config-flags=--static --enable-gpl --enable-libx264 --disable-everything --disable-autodetect \
        --disable-doc --disable-ffplay --disable-ffprobe --disable-network --disable-debug --enable-small \
        --enable-decoder=wmv1,wmv3,wmav2,wmapro --enable-parser=vc1 --enable-demuxer=asf --enable-muxer=mp4 --enable-encoder=libx264,aac \
        --enable-protocol=file --enable-filter=scale,setsar,format,aresample,aformat,null,anull --enable-bsf=aac_adtstoasc \
        --enable-swscale --enable-swresample --extra-ldflags=-static --extra-libs="-static -lpthread" && make -j4)
    cp "$FF/ffmpeg.exe" "$HERE/"
fi
cd "$HERE"
$H-windres app.rc -O coff -o app.res
$H-gcc -O2 -Wall -municode -mwindows -static -s prepare_data.c app.res -o ../KOF2002UM_PrepareData.exe \
    -lcomctl32 -lole32 -lshell32 -ladvapi32 -lgdi32 -luser32
rm -f app.res
