#!/bin/sh
# BusyBox を Android NDK で 4 種類の CPU 向けにビルドし、app/src/main/jniLibs へ libbusybox.so という
# 名前で置く。中身は実行ファイル (名前が lib〜.so なのは curl と同じ理由。ライブラリではない)。
# 静的リンクなので、ほかのライブラリは要らない。`busybox ls`・`busybox vi` のように使う
# (Android の同じ名前のコマンドを置き換えないよう、個々のコマンド名のリンクは作らない)。
# ビルド結果はリポジトリに入れてあるので、版を上げるときだけ実行すればよい。
#   使い方: ANDROID_NDK_HOME=/path/to/ndk native/build-busybox.sh
# 必要なコマンド: curl, tar, bzip2, sha256sum, make, perl, gcc (設定を作る道具のため)
set -eu
BB=1.38.0
# busybox-1.38.0.tar.bz2.sha256 (BusyBox の公式の配布元) と同じ値
BB_SHA=34f9ea6ff8636f2c9241153b9114eefa9e65674a45318ae1ef95bb5f31c53bb2

cd "$(dirname "$0")"
: "${ANDROID_NDK_HOME:?ANDROID_NDK_HOME に NDK の場所を指定してください}"
BIN=$(echo "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin)
OUT=$(pwd)/../app/src/main/jniLibs
WORK=${WORK:-$(pwd)/busybox-build}
ABIS=${ABIS:-"arm64-v8a armeabi-v7a x86_64 x86"}
mkdir -p "$WORK"
[ -f "$WORK/busybox-$BB.tar.bz2" ] || curl -fsSL -o "$WORK/busybox-$BB.tar.bz2" https://busybox.net/downloads/busybox-$BB.tar.bz2
echo "$BB_SHA  $WORK/busybox-$BB.tar.bz2" | sha256sum -c -

export PATH=$BIN:$PATH
for abi in $ABIS; do
    case $abi in
        arm64-v8a) host=aarch64-linux-android ;;
        armeabi-v7a) host=armv7a-linux-androideabi ;;
        x86_64) host=x86_64-linux-android ;;
        x86) host=i686-linux-android ;;
    esac
    S=$WORK/busybox-$abi
    rm -rf "$S"
    mkdir -p "$S"
    tar -xjf "$WORK/busybox-$BB.tar.bz2" -C "$S" --strip-components=1
    # Android (API 24 以降) の libc に既にある関数を、BusyBox が自分でも作ろうとして重なるのを直す
    perl -0pi -e 's/(pid_t getsid\(pid_t pid\).*?return syscall\(__NR_adjtimex, buf\);\n\})/# if __ANDROID_API__ < 21\n$1\n# endif/s' \
        "$S/libbb/missing_syscalls.c"
    perl -0pi -e 's/# undef HAVE_MEMPCPY\n# undef HAVE_STRCHRNUL\n/# if __ANDROID_API__ < 24\n#  undef HAVE_MEMPCPY\n#  undef HAVE_STRCHRNUL\n# endif\n/' \
        "$S/include/platform.h"
    grep -q "__ANDROID_API__ < 24" "$S/include/platform.h" || { echo "platform.h を直せませんでした"; exit 1; }
    (cd "$S" && make defconfig >/dev/null 2>&1)
    # 静的リンクにする。Android の libc (bionic) に無いものを使う部分は外す:
    # 文字の形 (sys/kd.h)・utmp・su (Android の su と重なる)・hush (ash を使う)・ifconfig/arp (in6_ifreq の重なり)・
    # tc・minix のファイルシステム・ipcs・mount・swap・nslookup (_res が無い)・yescrypt (explicit_bzero が無い) など。
    # busybox wget の HTTPS (と ssl_client) は、証明書を確かめないので外す (HTTPS は GNU wget か curl を使う)
    sed -i 's/^# CONFIG_STATIC is not set/CONFIG_STATIC=y/' "$S/.config"
    for o in LOADFONT SETFONT CONSPY HOSTID FEATURE_UTMP FEATURE_WTMP RUNLEVEL USE_BB_CRYPT_YES SU ADJTIMEX \
             ETHER_WAKE IFCONFIG ARP IFENSLAVE TC SHELL_HUSH HUSH FSCK_MINIX MKFS_MINIX IPCRM IPCS MOUNT \
             SWAPON SWAPOFF NSLOOKUP FEATURE_NSLOOKUP_BIG FEATURE_WGET_HTTPS SSL_CLIENT; do
        sed -i "s/^CONFIG_$o=y/# CONFIG_$o is not set/" "$S/.config"
    done
    (cd "$S" && yes "" | make oldconfig >/dev/null 2>&1)
    # max-page-size=16384: メモリの単位が 16KB の端末でも起動できるようにする (curl と同じ)
    (cd "$S" && make -j"$(nproc)" CC=${host}30-clang HOSTCC=gcc AR=llvm-ar STRIP=llvm-strip \
        EXTRA_LDFLAGS="-Wl,--build-id=none -Wl,-z,max-page-size=16384" >"$WORK/$abi-busybox.log" 2>&1) \
        || { grep -E "error" "$WORK/$abi-busybox.log" | head -20; exit 1; }
    mkdir -p "$OUT/$abi"
    llvm-strip -o "$OUT/$abi/libbusybox.so" "$S/busybox_unstripped"
    ls -la "$OUT/$abi/libbusybox.so"
done
echo "BusyBox $BB"
