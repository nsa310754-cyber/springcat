#!/bin/sh
# machorun (Mac の Mach-O のローダー) に入れる libc++ と libc++abi を、LLVM のソースから作る。
#
# NDK の libc++ は、Mac の libc++ と中身の作りが少し違う (Mac の arm64 は std::string の並びが違う・
# 名前の入れ物が std::__1・ctype の印の値・mbstate_t や pthread_mutex_t の大きさ)。そのままでは
# Mac のプログラムと物を渡し合えないので、Mac と同じ作りにした libc++ をここで作る。
#
# 使うソース: LLVM 18.1.8 (llvm-project-18.1.8.src.tar.xz)
#   SHA-256 0b58557a6d32ceee97c8d533a59b9212d87e0fc4d2833924eb6c611247db2f2a
#   (Homebrew の llvm@18 に書かれている値。照合できないものは使わない)
# 使い方: NDK=… LLVM_SRC=…/llvm-project-18.1.8.src OUT=…/作る場所 [ABI=x86_64] ./build-machorun-libcxx.sh
# 出来るもの: $OUT/lib/libc++.a と $OUT/lib/libc++abi.a (build-machorun.sh が MACHORUN_LIBCXX=$OUT で使う)
set -eu
cd "$(dirname "$0")"
here=$(pwd)
: "${NDK:?NDK を指定してください}" "${LLVM_SRC:?LLVM_SRC を指定してください}" "${OUT:?OUT を指定してください}"
mkdir -p "$OUT"
src="$OUT/src"
if [ ! -d "$src/libcxx" ]; then
    mkdir -p "$src"
    for d in libcxx libcxxabi runtimes cmake llvm/cmake llvm/utils/llvm-lit libunwind/include; do
        mkdir -p "$src/$(dirname "$d")"
        cp -R "$LLVM_SRC/$d" "$src/$d"
    done
fi
# Mac と同じ作りにする書き換え (何度してもよい)
python3 - "$src/libcxx" <<'EOF'
import sys
d = sys.argv[1]
def patch(path, old, new):
    p = d + '/' + path
    s = open(p).read()
    if new in s:
        return
    assert s.count(old) == 1, (path, old[:40])
    open(p, 'w').write(s.replace(old, new))
# ctype の印: Mac (Darwin) の値と、4 バイトの型
patch('include/__locale', '''  typedef unsigned long mask;
  static const mask space  = 1 << 0;
  static const mask print  = 1 << 1;
  static const mask cntrl  = 1 << 2;
  static const mask upper  = 1 << 3;
  static const mask lower  = 1 << 4;
  static const mask alpha  = 1 << 5;
  static const mask digit  = 1 << 6;
  static const mask punct  = 1 << 7;
  static const mask xdigit = 1 << 8;
  static const mask blank  = 1 << 9;
#  if defined(__BIONIC__)''', '''  // machorun: Mac (Darwin) と同じ印の値
  typedef __UINT32_TYPE__ mask;
  static const mask space  = 0x4000;
  static const mask print  = 0x40000;
  static const mask cntrl  = 0x200;
  static const mask upper  = 0x8000;
  static const mask lower  = 0x1000;
  static const mask alpha  = 0x100;
  static const mask digit  = 0x400;
  static const mask punct  = 0x2000;
  static const mask xdigit = 0x10000;
  static const mask blank  = 0x20000;
#  if defined(__BIONIC__) && 0''')
patch('include/__locale', '''  static const mask __regex_word = 1 << 10;
#  endif // defined(__BIONIC__)''', '''  static const mask __regex_word = 0x80;
#  endif // defined(__BIONIC__)''')
# regex の印の型も Mac と同じに
patch('include/regex', '''#if defined(__BIONIC__) || defined(_NEWLIB_VERSION)
  // Originally bionic''', '''#if defined(_NEWLIB_VERSION)
  // Originally bionic''')
EOF
TC="$NDK/build/cmake/android.toolchain.cmake"
flags="-isystem $here/machorun-compat"
# ABI=x86_64 で、Intel Mac (x86_64) 用のローダーに入れるものを作る。Intel Mac の std::string は
# ふつうの並び (Apple シリコンだけが別の並び) なので、その書き換えは arm64 だけ
abi=${ABI:-arm64-v8a}
string_layout=""
[ "$abi" = arm64-v8a ] && string_layout="_LIBCPP_ABI_ALTERNATE_STRING_LAYOUT"
cmake -G Ninja -S "$src/runtimes" -B "$OUT/build" \
    -DCMAKE_TOOLCHAIN_FILE="$TC" -DANDROID_ABI="$abi" -DANDROID_PLATFORM=24 -DANDROID_STL=none \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$OUT" \
    -DCMAKE_C_FLAGS="$flags" -DCMAKE_CXX_FLAGS="$flags" \
    -DLLVM_ENABLE_RUNTIMES="libcxx;libcxxabi" \
    -DLIBCXX_ABI_VERSION=1 -DLIBCXX_ABI_NAMESPACE=__1 -DLIBCXX_ABI_DEFINES="$string_layout" \
    -DLIBCXX_ENABLE_SHARED=OFF -DLIBCXX_ENABLE_STATIC=ON -DLIBCXXABI_ENABLE_SHARED=OFF -DLIBCXXABI_ENABLE_STATIC=ON \
    -DLIBCXXABI_USE_LLVM_UNWINDER=OFF -DLIBCXX_CXX_ABI=libcxxabi -DLIBCXX_INCLUDE_TESTS=OFF \
    -DLIBCXX_INCLUDE_BENCHMARKS=OFF -DLIBCXXABI_INCLUDE_TESTS=OFF -DLIBCXX_ENABLE_ABI_LINKER_SCRIPT=OFF \
    -DCMAKE_C_COMPILER_WORKS=ON -DCMAKE_CXX_COMPILER_WORKS=ON >/dev/null
ninja -C "$OUT/build" cxx_static cxxabi_static >/dev/null
mkdir -p "$OUT/lib"
cp "$OUT/build/lib/libc++.a" "$OUT/build/lib/libc++abi.a" "$OUT/lib/"
ls -la "$OUT/lib"
