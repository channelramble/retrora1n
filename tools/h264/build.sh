#!/bin/bash
# build.sh FFMPEG.tar.xz : builds H264H2.videodecoder in the current folder. Most of FFmpeg stays out, only its decoders for H.264, MPEG-4 and H.263 are used.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd); out=$PWD
cc="xcrun clang -target armv7s-apple-ios6.0 -marm -fno-stack-protector -D_FORTIFY_SOURCE=0 -Wno-incompatible-sysroot"
cp "$src/libSystem.tbd" .
mkdir ffmpeg && tar xf "$1" -C ffmpeg --strip-components 1 && cd ffmpeg
./configure --enable-cross-compile --arch=arm --cpu=cortex-a9 --target-os=darwin --cc="$cc" --as="$cc" --enable-neon --enable-asm \
    --disable-everything --disable-autodetect --disable-programs --disable-doc --disable-avdevice --disable-avformat --disable-swscale \
    --disable-swresample --disable-avfilter --disable-network --enable-pthreads --disable-debug --enable-small --enable-decoder=h264,mpeg4,h263 \
    --enable-parser=h264 --enable-static --disable-shared --enable-pic --extra-cflags="-O2 -fPIC" \
    --extra-ldflags="-nostdlib -Wl,-platform_version,ios,6.0,6.0 -Wl,-e,_main $out/libSystem.tbd" > configure.log
# These are in the phone's libSystem, configure can't see that without an SDK for it.
for name in ATANF ATAN2F CBRT CBRTF COSF ERF EXP2 EXP2F EXPF HYPOT LDEXPF LLRINT LLRINTF LOG2 LOG2F LRINT LRINTF POWF RINT ROUND ROUNDF SINF TRUNC TRUNCF; do
    /usr/bin/sed -i '' "s/#define HAVE_$name 0/#define HAVE_$name 1/" config.h
done
make -j4 libavcodec/libavcodec.a libavutil/libavutil.a > make.log 2>&1 || { tail -20 make.log; exit 1; }
cd "$out"
$cc -O2 -Iffmpeg -Wall -Werror -c "$src/h264sw_videodecoder.c" -o h264sw.o
xcrun ld -arch armv7s -dylib -platform_version ios 6.0 6.0 -install_name /System/Library/VideoDecoders/H264H2.videodecoder \
    -exported_symbol _H264H2Register -dead_strip -o H264H2.videodecoder h264sw.o ffmpeg/libavcodec/libavcodec.a ffmpeg/libavutil/libavutil.a libSystem.tbd
codesign -f -s - H264H2.videodecoder
codesign --verify H264H2.videodecoder
rm -r ffmpeg h264sw.o libSystem.tbd
