#!/bin/sh
# machorun (Mac の arm64 の Mach-O を動かすローダー, machorun*.c) を、Android (bionic) 用の 64bit の ARM 向けに
# ビルドし、app/src/main/jniLibs/arm64-v8a へ libmachorun.so として置く。
# Mac (Apple シリコン) と CPU が同じ arm64 だけ (x86_64 の端末では Mac のプログラムの機械語が動かない)。
# Mac の libc++ の代わりに、Mac と同じ作りでビルドした libc++ と libc++abi (build-machorun-libcxx.sh) と、
# NDK の libunwind を丸ごと中に入れ、名前で探せるようにする。
# 必要なもの: Android NDK (環境変数 NDK に、その場所)、MACHORUN_LIBCXX (build-machorun-libcxx.sh の OUT)
set -eu
cd "$(dirname "$0")"
B="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
out=../app/src/main/jniLibs/arm64-v8a/libmachorun.so
: "${MACHORUN_LIBCXX:?MACHORUN_LIBCXX を指定してください}"
wrap=""
for f in pthread_mutex_lock pthread_mutex_trylock pthread_mutex_unlock pthread_mutex_destroy pthread_cond_signal \
         pthread_cond_broadcast pthread_cond_destroy pthread_cond_wait pthread_cond_timedwait; do
    wrap="$wrap -Wl,--wrap=$f"
done
tmp=$(mktemp -d)
for f in machorun machorun_cxx machorun_fw machorun_posix; do
    "$B/aarch64-linux-android24-clang" -O2 -Wall -Wextra -fPIE -c -o "$tmp/$f.o" "$f.c"
done
"$B/aarch64-linux-android24-clang++" -fPIE -pie -Wl,-z,max-page-size=16384 -Wl,--build-id=none -s \
    -Wl,--export-dynamic -o "$out" "$tmp/machorun.o" "$tmp/machorun_cxx.o" "$tmp/machorun_fw.o" "$tmp/machorun_posix.o" \
    -nostdlib++ -Wl,--whole-archive "$MACHORUN_LIBCXX/lib/libc++.a" "$MACHORUN_LIBCXX/lib/libc++abi.a" -Wl,--no-whole-archive \
    $wrap -l:libunwind.a -lz -lm -ldl
rm -f "$tmp"/*.o
rmdir "$tmp"
ls -la "$out"
