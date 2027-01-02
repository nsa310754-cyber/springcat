#!/bin/sh
# brwx (メモリの実行を禁じた端末で Java の JIT を動かす補助ライブラリ, brwx.c) を 64bit の ARM と x86_64 向けに
# ビルドし、app/src/main/jniLibs へ libbrwx.so として置く。libc にはつながないので、Linux 環境 (musl) で使える。
# 必要なもの: aarch64-linux-gnu-gcc と x86_64-linux-gnu-gcc (build-shim.sh と同じ)
set -eu
cd "$(dirname "$0")"
for pair in arm64-v8a:aarch64-linux-gnu x86_64:x86_64-linux-gnu; do
    abi=${pair%%:*}
    host=${pair##*:}
    out=../app/src/main/jniLibs/$abi/libbrwx.so
    "$host-gcc" -O2 -Wall -Wextra -shared -fPIC -nostdlib -fno-stack-protector -fno-builtin \
        -Wl,-z,max-page-size=16384 -Wl,--hash-style=both -o "$out" brwx.c
    "$host-strip" --strip-unneeded "$out"
    ls -la "$out"
done
