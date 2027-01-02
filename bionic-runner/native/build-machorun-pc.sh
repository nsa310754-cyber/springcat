#!/bin/sh
# PC 版 (bionic-runner-pc) の「Mac のコマンド」で使う machorun を作る。
# PC 版は、ARM64 の小さな仮想マシン (QEMU) の中で Mac のプログラムを動かす。仮想マシンの中は Android ではない
# ふつうの Linux のカーネルだけなので、bionic を静的にリンクした実行ファイル (ほかに何も要らない) にする。
# 中身は Android 版 (build-machorun.sh) と同じソース。違いは:
#   - -static (NDK の libc.a)。bionic の静的な TLS の決まり (64 バイトそろえ) のため、API 30 でビルドする
#   - dlsym が使えないので、C++ の関数の表 (machorun_static_syms.inc) を、中に入れる libc++ などの名前の一覧から作る
# 必要なもの: NDK・MACHORUN_LIBCXX (build-machorun.sh と同じ)
# 出来るもの: ../../bionic-runner-pc/resources/machorun-aarch64 (PC 版の jar に入る)
set -eu
cd "$(dirname "$0")"
: "${NDK:?NDK を指定してください}" "${MACHORUN_LIBCXX:?MACHORUN_LIBCXX を指定してください}"
B="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
UNWIND=$(find "$NDK/toolchains/llvm/prebuilt/linux-x86_64/lib/clang" -path "*linux/aarch64/libunwind.a" | head -1)
[ -n "$UNWIND" ] || { echo "NDK の libunwind.a が見つかりません" >&2; exit 1; }
out=../../bionic-runner-pc/resources/machorun-aarch64
mkdir -p "$(dirname "$out")"
tmp=$(mktemp -d)
# C++ の名前 (_Z…)・__cxa_…・_Unwind_… のうち、中で定義されているもの。名前の順 (C の strcmp と同じ並び)
"$B/llvm-nm" --defined-only -g "$MACHORUN_LIBCXX/lib/libc++.a" "$MACHORUN_LIBCXX/lib/libc++abi.a" "$UNWIND" 2>/dev/null \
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
    "$B/aarch64-linux-android30-clang" -O2 -Wall -Wextra -DMACHORUN_STATIC -I"$tmp" -c -o "$tmp/$f.o" "$f.c"
done
"$B/aarch64-linux-android30-clang++" -static -Wl,--build-id=none -s -o "$out" \
    "$tmp/machorun.o" "$tmp/machorun_cxx.o" "$tmp/machorun_fw.o" "$tmp/machorun_posix.o" \
    -nostdlib++ -Wl,--whole-archive "$MACHORUN_LIBCXX/lib/libc++.a" "$MACHORUN_LIBCXX/lib/libc++abi.a" -Wl,--no-whole-archive \
    $wrap "$UNWIND" -lz -lm -ldl
rm -f "$tmp"/*.o "$tmp/machorun_static_syms.inc"
rmdir "$tmp"
ls -la "$out"
