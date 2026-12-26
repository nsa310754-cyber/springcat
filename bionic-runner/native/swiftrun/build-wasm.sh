#!/bin/sh
# mini Swift (swiftrun) を WebAssembly (WASI) にする。ブラウザで動かす用 (例外処理に対応したブラウザが要る)。
# 使い方: ZIG=zig の場所 sh build-wasm.sh [出力]   (zig 0.17 で確かめた)
set -e
cd "$(dirname "$0")"
"${ZIG:-zig}" cc -target wasm32-wasi -Os -s -mllvm -wasm-enable-sjlj -mexception-handling \
    -D_WASI_EMULATED_GETPID -lwasi-emulated-getpid -o "${1:-swift.wasm}" eval.c lib.c main.c parse.c value.c wasm-tag.s
