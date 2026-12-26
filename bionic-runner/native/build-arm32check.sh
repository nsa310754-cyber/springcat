#!/bin/sh
# arm32check.S を 32bit の ARM の静的なプログラムにして、64bit の ARM 用の lib/ に置く
# (アプリの lib/ は実行できる場所なので)。必要なもの: clang と ld.lld
set -eu
cd "$(dirname "$0")"
out=../app/src/main/jniLibs/arm64-v8a/libarm32check.so
clang --target=armv7a-linux-androideabi -nostdlib -static -fuse-ld=lld -Wl,-e,_start \
    -Wl,-z,max-page-size=16384 -Wl,--build-id=none -Wl,-s -o "$out" arm32check.S
ls -la "$out"
