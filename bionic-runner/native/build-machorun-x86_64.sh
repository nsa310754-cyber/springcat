#!/bin/sh
# Intel Mac (x86_64) の Mach-O を動かすローダー machorun を作る。中身は Apple シリコン用 (build-machorun.sh) と
# 同じソース (machorun*.c)。CPU ごとに違うところ (可変長の引数・スレッドごとの変数・objc_msgSend・
# 例外の表 compact unwind) は、ソースの中で __x86_64__ のときの形にしてある。
# bionic を静的にリンクした実行ファイル (ほかに何も要らない) にするので、そのまま 2 つの使い方ができる:
#   - x86_64 の Android 端末: そのまま実行する (jniLibs/x86_64/libmachorun.so)
#   - 64bit の ARM の端末: x86_64 の Linux 用の QEMU (CPU エミュレータ。「Linux のファイル」の amd64) の上で実行する
#     (jniLibs/arm64-v8a/libmachorun_x86_64.so)
# 静的なので dlsym が使えない。C++ の関数の表 (machorun_static_syms.inc) を、中に入れる libc++ などの名前の一覧から作る
# (build-machorun-pc.sh と同じ)。
# 必要なもの: NDK・MACHORUN_LIBCXX64 (ABI=x86_64 で build-machorun-libcxx.sh を動かした OUT)
set -eu
cd "$(dirname "$0")"
: "${NDK:?NDK を指定してください}" "${MACHORUN_LIBCXX64:?MACHORUN_LIBCXX64 を指定してください}"
B="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
UNWIND=$(find "$NDK/toolchains/llvm/prebuilt/linux-x86_64/lib/clang" -path "*linux/x86_64/libunwind.a" | head -1)
[ -n "$UNWIND" ] || { echo "NDK の x86_64 の libunwind.a が見つかりません" >&2; exit 1; }
out_arm=../app/src/main/jniLibs/arm64-v8a/libmachorun_x86_64.so
out_x86=../app/src/main/jniLibs/x86_64/libmachorun.so
tmp=$(mktemp -d)
"$B/llvm-nm" --defined-only -g "$MACHORUN_LIBCXX64/lib/libc++.a" "$MACHORUN_LIBCXX64/lib/libc++abi.a" "$UNWIND" 2>/dev/null \
    | awk 'NF == 3 && $2 ~ /^[TWDBRVu]$/ { print $3 }' \
    | grep -E '^(_Z|__cxa_|_Unwind_)' | LC_ALL=C sort -u \
    | awk '{ printf "SYM(%d, \"%s\")\n", NR, $0 }' > "$tmp/machorun_static_syms.inc"
echo "C++ の関数の表: $(wc -l < "$tmp/machorun_static_syms.inc") 個"
wrap=""
for f in pthread_mutex_lock pthread_mutex_trylock pthread_mutex_unlock pthread_mutex_destroy pthread_cond_signal \
         pthread_cond_broadcast pthread_cond_destroy pthread_cond_wait pthread_cond_timedwait; do
    wrap="$wrap -Wl,--wrap=$f"
done
for f in machorun machorun_cxx machorun_fw machorun_posix; do
    "$B/x86_64-linux-android30-clang" -O2 -Wall -Wextra -DMACHORUN_STATIC -I"$tmp" -c -o "$tmp/$f.o" "$f.c"
done
"$B/x86_64-linux-android30-clang++" -static -Wl,--build-id=none -s -o "$out_x86" \
    "$tmp/machorun.o" "$tmp/machorun_cxx.o" "$tmp/machorun_fw.o" "$tmp/machorun_posix.o" \
    -nostdlib++ -Wl,--whole-archive "$MACHORUN_LIBCXX64/lib/libc++.a" "$MACHORUN_LIBCXX64/lib/libc++abi.a" -Wl,--no-whole-archive \
    $wrap "$UNWIND" -lz -lm -ldl
cp "$out_x86" "$out_arm"
rm -f "$tmp"/*.o "$tmp/machorun_static_syms.inc"
rmdir "$tmp"
ls -la "$out_x86" "$out_arm"
