#!/bin/bash
# Termux が配っていない CPU 用の QEMU (ユーザーモード) を Android (arm64-v8a) 用にビルドし、
# libqemu<名前>.so の名前で app/src/main/assets/cpu-extra.zip にまとめる。アプリは追加機能から入れたときに
# 広げる (CpuExtra.java。使わない人の場所をとらないように、jniLibs には置かない)。
#   ppc64le・loongarch64・s390x・sparc・sparc32plus・sparc64・alpha・hppa・sh4・sh4eb・microblaze・microblazeel・
#   or1k・xtensa・xtensaeb・hexagon・armeb・aarch64_be (aarch64_be は libqemuaarch64be.so)
#
# 作り方は build-qemu-mips.sh と同じ (fetch-qemu.sh とは別に自分でビルドする)。違うのは次の 2 つ:
#  - bionic は __unused を「使わない」の印 (マクロ) にしているので、QEMU の中の同じ名前の欄を別の名前にする
#  - Hexagon の命令の説明を作る道具 (idef-parser) は使わない (無くても、手で書いた分で全部の命令が動く)
#  - ソース: download.qemu.org の qemu-11.1.4 (Termux の作り方に載っている SHA-256 で照合)
#  - Android 向けの手直し: termux-packages の packages/qemu-system-x86-64-headless の *.patch と setjmp-aarch64
#    (版を固定: TP_COMMIT)
#  - 使うライブラリ: glib・libandroid-shmem・zlib (Termux のもの。fetch-qemu.sh が assets/qemu/arm64-v8a.zip に
#    入れているものと同じ。ビルド用のヘッダは Termux の一覧の SHA-256 で照合して取る)
# QEMU は GPLv2。
#
#   使い方: ANDROID_NDK_HOME=/path/to/ndk native/build-qemu-mips.sh
#   必要なもの: curl, git, python3, dpkg-deb, gcc (ビルド用の道具を作るため), ninja, pkg-config, flex, bison, zip
set -euo pipefail
: "${ANDROID_NDK_HOME:?ANDROID_NDK_HOME に NDK の場所を指定してください}"
cd "$(dirname "$0")/.."
ROOT=$(pwd)
QEMU_VERSION=11.1.4
QEMU_SHA256=2ec793f6eb71425797906837e05f7539df2ba580810d5bcfcbb06f2dc9b07458
TP_COMMIT=4ec0a26fb8afd1956838d8cf202540d7da83de0d
TARGETS="ppc64le loongarch64 s390x sparc sparc32plus sparc64 alpha hppa sh4 sh4eb microblaze microblazeel or1k xtensa xtensaeb hexagon armeb aarch64_be"
T=$(echo "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin)
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
cd "$W"

curl -fsSL "https://download.qemu.org/qemu-$QEMU_VERSION.tar.xz" -o qemu.tar.xz
echo "$QEMU_SHA256  qemu.tar.xz" | sha256sum -c -

git init -q tp
git -C tp remote add origin https://github.com/termux/termux-packages
git -C tp sparse-checkout set packages/qemu-system-x86-64-headless
git -C tp fetch -q --depth 1 --filter=blob:none origin "$TP_COMMIT"
git -C tp checkout -q FETCH_HEAD
P=tp/packages/qemu-system-x86-64-headless

# ビルド用のヘッダとライブラリ (Termux の一覧の SHA-256 で照合)
python3 - <<'PY'
import gzip, hashlib, os, re, subprocess
REPO = 'https://packages.termux.dev/apt/termux-main'
idx = gzip.decompress(subprocess.check_output(['curl', '-fsSL', REPO + '/dists/stable/main/binary-aarch64/Packages.gz'])).decode()
pk = {}
for b in idx.split('\n\n'):
    f = dict(re.findall(r'^(\S+): (.*)$', b, re.M))
    if 'Package' in f:
        pk[f['Package']] = f
os.makedirs('sysroot')
for n in ['glib', 'libiconv', 'pcre2', 'libffi', 'libandroid-shmem', 'libandroid-support', 'zlib', 'gettext']:
    p = pk[n]
    d = subprocess.check_output(['curl', '-fsSL', REPO + '/' + p['Filename'].replace(':', '%3a')])
    if hashlib.sha256(d).hexdigest() != p['SHA256']:
        raise SystemExit('SHA-256 が一致しません: ' + n)
    open(n + '.deb', 'wb').write(d)
    subprocess.check_call(['dpkg-deb', '-x', n + '.deb', 'sysroot'])
PY
U=$W/sysroot/data/data/com.termux/files/usr

mkdir src
tar -xf qemu.tar.xz -C src --strip-components=1
for p in "$P"/*.patch; do
    sed 's|@TERMUX_PREFIX@|/data/data/com.termux/files/usr|g; s|@TERMUX_BASE_DIR@|/data/data/com.termux/files|g' "$p" \
        | patch -d src -p1 -s
done
sed -i 's/\b__unused\b/br_unused_pad/' src/linux-user/sparc/target_fcntl.h src/linux-user/loongarch64/signal.c

# Android 12 からのタグ付きポインタの回避 (Termux と同じ)、shm_open の無い bionic 用の空の librt
mkdir -p sj/private lib bin
for s in "$P"/setjmp-aarch64/*; do f=$(basename "$s"); cp "$s" "sj/${f/-//}"; done
(cd sj && "$T/aarch64-linux-android24-clang" -I. -c setjmp.S && "$T/llvm-ar" cru ../lib/libandroid-setjmp.a setjmp.o)
"$T/llvm-ar" cr lib/librt.a
for t in clang clang++; do
    printf '#!/bin/sh\nexec %s/aarch64-linux-android24-%s "$@"\n' "$T" "$t" > "bin/aarch64-linux-android-$t"
done
for t in ar nm strip objcopy ranlib readelf; do ln -sf "$T/llvm-$t" "bin/aarch64-linux-android-$t"; done
ln -sf "$(command -v pkg-config)" bin/aarch64-linux-android-pkg-config
chmod +x bin/*
export PATH=$W/bin:$PATH
export PKG_CONFIG_SYSROOT_DIR=$W/sysroot PKG_CONFIG_LIBDIR=$U/lib/pkgconfig
export CFLAGS="-O2 -fPIC -I$U/include" CXXFLAGS="-O2 -fPIC -I$U/include"
export LDFLAGS="-L$U/lib -Wl,-rpath-link,$U/lib -L$W/lib -l:libandroid-setjmp.a -landroid-shmem -llog -Wl,-z,max-page-size=16384"

mkdir build
cd build
../src/configure --without-default-features --extra-ldflags="-L$W/lib" \
    --cross-prefix=aarch64-linux-android- --cc=aarch64-linux-android-clang --cxx=aarch64-linux-android-clang++ \
    --objcc=aarch64-linux-android-clang --host-cc=gcc --disable-stack-protector \
    --disable-system --disable-tools --disable-docs --enable-trace-backends=nop --disable-werror \
    --disable-hexagon-idef-parser --target-list="$(printf '%s-linux-user,' $TARGETS | sed 's/,$//')"
ninja
mkdir -p out "$ROOT/app/src/main/assets"
for q in $TARGETS; do
    "$T/llvm-strip" -o "out/libqemu${q//_/}.so" "qemu-$q"
done
rm -f "$ROOT/app/src/main/assets/cpu-extra.zip"
(cd out && zip -q -9 "$ROOT/app/src/main/assets/cpu-extra.zip" ./*.so)
echo "できました: $ROOT/app/src/main/assets/cpu-extra.zip"
