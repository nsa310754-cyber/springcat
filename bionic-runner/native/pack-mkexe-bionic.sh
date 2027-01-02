#!/bin/sh
# mkexe の bionic 用のヘッダと起動用の部品 (Termux の ndk-sysroot) を、アプリに同梱するために用意する。
# 端末の上で毎回ダウンロードしなくても (通信できなくても) Belf・Self (splibic)・Self32 を作れるようにするため。
# mkexe.sh 自身の setup_bionic を PC で動かすので、中身は端末でダウンロードしたときと同じになる
# (Termux の一覧の SHA-256 で照合する)。結果は app/src/main/assets/mkexe/arm64-v8a.zip の bionic-sysroot/ に入れる。
#   使い方: native/pack-mkexe-bionic.sh   (必要なもの: bash・curl・7z・tar・sha256sum・awk・zip)
set -eu
cd "$(dirname "$0")"
ASSETS=$(pwd)/../app/src/main/assets/mkexe
W=$(pwd)/mkexe-bionic-build
rm -rf -- "$(pwd)/mkexe-bionic-build"
mkdir -p "$W/home" "$W/tmp" "$W/z"
# setup_bionic だけを呼ぶ (main は動かさない)
sed '$d' "$ASSETS/mkexe.sh" > "$W/mkexe-lib.sh"
HOME=$W/home TMPDIR=$W/tmp MKEXE_HOME=$W/home/.mkexe bash -c ". '$W/mkexe-lib.sh'; setup_bionic"
cp -r "$W/home/.mkexe/bionic" "$W/z/bionic-sysroot"
cat "$W/z/bionic-sysroot/VERSION"
# 今の zip に足す (前の bionic-sysroot/ は消してから)
cp "$ASSETS/arm64-v8a.zip" "$W/base.zip"
zip -q -d "$W/base.zip" 'bionic-sysroot/*' 2>/dev/null || true
(cd "$W/z" && zip -q -r -X "$W/base.zip" bionic-sysroot)
cp "$W/base.zip" "$ASSETS/arm64-v8a.zip"
ls -l "$ASSETS/arm64-v8a.zip"
rm -rf -- "$(pwd)/mkexe-bionic-build"
