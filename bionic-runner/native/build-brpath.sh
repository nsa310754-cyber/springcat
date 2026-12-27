#!/bin/sh
# brpath (/root・/opt をプログラムからも使えるようにする補助ライブラリ, brpath.c) を 4 種類の CPU 向けにビルドし、
# app/src/main/jniLibs へ libbrpath.so として置く。libc にはつながない (bionic・glibc・musl のどれにも読み込める)。
# 必要なもの: clang と ld.lld
set -eu
cd "$(dirname "$0")"
for pair in arm64-v8a:aarch64-linux-android armeabi-v7a:armv7a-linux-androideabi \
            x86_64:x86_64-linux-android x86:i686-linux-android; do
    abi=${pair%%:*}
    target=${pair##*:}
    out=../app/src/main/jniLibs/$abi/libbrpath.so
    # arm64 では、原子操作 (スレッドの印に使う) を libgcc の関数 (__aarch64_cas4_acq_rel など) に頼らず、その場の命令にする
    extra=""
    [ "$abi" = arm64-v8a ] && extra="-mno-outline-atomics"
    clang --target="$target" $extra -O2 -Wall -Wextra -Wno-unused-parameter -fPIC -shared -nostdlib \
        -ffreestanding -fno-builtin -fno-stack-protector -fuse-ld=lld \
        -Wl,-z,max-page-size=16384 -Wl,--hash-style=both -Wl,-s -o "$out" brpath.c
    ls -la "$out"
done
# SPR32 (sprvm32 は 32bit の ARM のプログラム) を 64bit の端末で動かすときに読み込ませる 32bit 版
cp ../app/src/main/jniLibs/armeabi-v7a/libbrpath.so ../app/src/main/jniLibs/arm64-v8a/libbrpath32.so
ls -la ../app/src/main/jniLibs/arm64-v8a/libbrpath32.so
