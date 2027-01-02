#!/bin/sh
# brlab (マルウェア解析の環境の、仮想マシンの中で動く部分, brlab.c) を ARM64 と x86_64 の Linux (musl, 静的) 向けに
# ビルドし、app/src/main/assets/lab へ置く。仮想マシンの中の Alpine Linux で動かすもの (端末の上では動かさない)。
# 必要なもの: zig (ZIG で指定できる。例: ZIG="python3 -m ziglang")
set -eu
cd "$(dirname "$0")"
ZIG=${ZIG:-zig}
for arch in aarch64 x86_64; do
    out=../app/src/main/assets/lab/brlab-$arch
    $ZIG cc -target "$arch-linux-musl" -O2 -static -s -Wall -Wextra -Wno-unused-result -o "$out" brlab.c -lpthread -lm
    ls -la "$out"
done
