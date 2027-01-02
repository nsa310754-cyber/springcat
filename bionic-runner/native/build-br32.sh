#!/bin/sh
# br32 (32bit の ARM の .so を前もって 64bit に翻訳する仕組み) を作り、app/src/main/jniLibs/arm64-v8a に置く。
#   libbr32rt.so   … 翻訳した .so が使う実行の仕組み (APK に入れて一緒に配る)
#   libbr32conv.so … 翻訳する道具 (実行ファイル。名前を .so にしているのは、Android が実行できる場所に置くため)
# 必要なもの: Android NDK (環境変数 NDK に、その場所)
set -eu
cd "$(dirname "$0")/br32"
B="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
CC="$B/aarch64-linux-android24-clang"
OUT=../../app/src/main/jniLibs/arm64-v8a
O=$(mktemp -d)
for f in rt/*.c rt/*.S rt_core.c rt_a64.S interp.c neon.c dec.c; do
    "$CC" -O2 -fPIC -Wall -Wextra -Wno-unused-parameter -c "$f" -o "$O/$(basename "$f").o"
done
"$CC" -shared -o "$OUT/libbr32rt.so" "$O"/*.o -llog -ldl -lm -Wl,--no-undefined -Wl,-z,max-page-size=16384 -Wl,-s
"$CC" -O2 -fPIE -pie -Wall -o "$OUT/libbr32conv.so" conv.c xlate.c dec.c -Wl,-z,max-page-size=16384 -Wl,-s
rm -f "$O"/*.o
rmdir "$O"
ls -la "$OUT/libbr32rt.so" "$OUT/libbr32conv.so"
