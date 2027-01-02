#!/bin/bash
# native/qemu-bin/ にある QEMU (fetch-qemu.sh・build-qemu-mips.sh・build-qemu-extra.sh が置く) を、
# 追加機能で入れるときに広げる 3 つの圧縮ファイルにまとめて app/src/main/assets/ に置く (CpuExtra.java):
#   qemu-user.zip  … CPU エミュレータ (ARM 32bit・x86・RISC-V・PowerPC・m68k・MIPS)
#   cpu-extra.zip  … Termux に無い CPU (18 種類)
#   qemu-vm.zip    … 仮想マシンのエンジン (qemu-system の ARM64 と x86_64)
# 1.95 から、QEMU は jniLibs に置かない (使わない人の端末の場所をとらないように)
set -euo pipefail
cd "$(dirname "$0")/.."
B=native/qemu-bin
A=app/src/main/assets
mkdir -p "$A"
pack() {
    local out=$1; shift
    local f
    for f in "$@"; do [ -f "$B/$f" ] || { echo "ありません: $B/$f" >&2; exit 1; }; done
    rm -f "$A/$out"
    (cd "$B" && zip -q -9 -X "../../$A/$out" "$@")
    echo "$A/$out: $(du -h "$A/$out" | cut -f1)"
}
pack qemu-user.zip libqemuarm.so libqemux8664.so libqemui386.so libqemuriscv64.so libqemuriscv32.so \
    libqemuppc.so libqemuppc64.so libqemum68k.so libqemumips.so libqemumipsel.so libqemumips64.so \
    libqemumips64el.so libqemumipsn32.so libqemumipsn32el.so
pack cpu-extra.zip libqemuppc64le.so libqemuloongarch64.so libqemus390x.so libqemusparc.so \
    libqemusparc32plus.so libqemusparc64.so libqemualpha.so libqemuhppa.so libqemush4.so libqemush4eb.so \
    libqemumicroblaze.so libqemumicroblazeel.so libqemuor1k.so libqemuxtensa.so libqemuxtensaeb.so \
    libqemuhexagon.so libqemuarmeb.so libqemuaarch64be.so
pack qemu-vm.zip libqemusys.so libqemusysx86.so
