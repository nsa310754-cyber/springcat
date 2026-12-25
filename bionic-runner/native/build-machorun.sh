#!/bin/sh
# machorun (Mac の arm64 の Mach-O を動かすローダー, machorun.c) を、Android (bionic) 用の 64bit の ARM 向けに
# ビルドし、app/src/main/jniLibs/arm64-v8a へ libmachorun.so として置く。
# Mac (Apple シリコン) と CPU が同じ arm64 だけ (x86_64 の端末では Mac のプログラムの機械語が動かない)。
# 必要なもの: Android NDK (環境変数 NDK に、その場所)
set -eu
cd "$(dirname "$0")"
CC="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang"
out=../app/src/main/jniLibs/arm64-v8a/libmachorun.so
"$CC" -O2 -Wall -Wextra -fPIE -pie -Wl,-z,max-page-size=16384 -Wl,--build-id=none -s -o "$out" machorun.c -lm
ls -la "$out"
