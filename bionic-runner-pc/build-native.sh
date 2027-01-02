#!/bin/sh
# resources/ の部品 (ARM64 の小さな仮想マシンの中で動くもの) を作る。
#   machorun-aarch64: Mac のプログラムを動かすローダー (../bionic-runner/native/build-machorun-pc.sh)
#   brpcinit-aarch64: 仮想マシンの中で最初に動くプログラム (native/brpcinit.c)
# どちらも bionic を静的にリンクする (仮想マシンの中には Android の部品が無いため)。
# 必要なもの: NDK・MACHORUN_LIBCXX (../bionic-runner/native/build-machorun-libcxx.sh で作ったもの)
set -eu
cd "$(dirname "$0")"
: "${NDK:?NDK を指定してください}"
B="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
mkdir -p resources
"$B/aarch64-linux-android30-clang" -O2 -Wall -Wextra -static -s -Wl,--build-id=none \
    -o resources/brpcinit-aarch64 native/brpcinit.c
sh ../bionic-runner/native/build-machorun-pc.sh
ls -la resources
