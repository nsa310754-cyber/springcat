#!/bin/sh
# swiftrun (Swift のソースをそのまま動かす自作の小さな処理系, swiftrun/*.c) を、Android NDK で 4 種類の CPU 向けに
# ビルドし、app/src/main/jniLibs へ libswift.so として置く。中身は実行ファイル (名前が lib〜.so なのは ptyrun と同じ理由)。
# 外から取ってくるものはない (すべてこのリポジトリの中のソース)。
#   使い方: ANDROID_NDK_HOME=/path/to/ndk native/build-swiftrun.sh
set -eu
cd "$(dirname "$0")"
: "${ANDROID_NDK_HOME:?ANDROID_NDK_HOME に NDK の場所を指定してください}"
BIN=$(echo "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin)
OUT=$(pwd)/../app/src/main/jniLibs
# max-page-size=16384: メモリの単位が 16KB の端末でも起動できるようにする (ptyrun と同じ)
LINK="-pie -Wl,--build-id=none -Wl,-z,max-page-size=16384"
for pair in arm64-v8a:aarch64-linux-android24 armeabi-v7a:armv7a-linux-androideabi24 \
            x86_64:x86_64-linux-android24 x86:i686-linux-android24; do
    abi=${pair%%:*}
    mkdir -p "$OUT/$abi"
    "$BIN/${pair##*:}-clang" -O2 -Wall -fPIE $LINK -o "$OUT/$abi/libswift.so" swiftrun/*.c -lm
    "$BIN/llvm-strip" "$OUT/$abi/libswift.so"
    ls -la "$OUT/$abi/libswift.so"
done
