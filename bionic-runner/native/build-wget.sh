#!/bin/sh
# GNU wget を Android NDK で 4 種類の CPU 向けにビルドし、app/src/main/jniLibs へ libwget.so という
# 名前で置く。中身は実行ファイル (名前が lib〜.so なのは curl と同じ理由。ライブラリではない)。
# HTTPS には OpenSSL を使い、静的リンクするので、ほかのライブラリは要らない。
# 証明書は、アプリが Android の信頼できる認証局の一覧 (/system/etc/security/cacerts) からまとめた
# files/tools/cacert.pem を、環境変数 SSL_CERT_FILE で渡す (Tools.java)。
# ビルド結果はリポジトリに入れてあるので、版を上げるときだけ実行すればよい。
#   使い方: ANDROID_NDK_HOME=/path/to/ndk native/build-wget.sh
# 必要なコマンド: curl, tar, gzip, sha256sum, make, perl
set -eu
WGET=1.25.0
# GNU の署名 (wget-1.25.0.tar.gz.sig、GNU のキーリングの鍵) で確かめた中身の SHA-256
WGET_SHA=766e48423e79359ea31e41db9e5c289675947a7fcf2efdcedb726ac9d0da3784
OPENSSL=3.5.4
# openssl-3.5.4.tar.gz.sha256 (OpenSSL の公式の配布元) と同じ値
OPENSSL_SHA=967311f84955316969bdb1d8d4b983718ef42338639c621ec4c34fddef355e99

cd "$(dirname "$0")"
: "${ANDROID_NDK_HOME:?ANDROID_NDK_HOME に NDK の場所を指定してください}"
BIN=$(echo "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin)
OUT=$(pwd)/../app/src/main/jniLibs
WORK=${WORK:-$(pwd)/wget-build}
ABIS=${ABIS:-"arm64-v8a armeabi-v7a x86_64 x86"}
mkdir -p "$WORK"

fetch() { # 名前 URL SHA256
    [ -f "$WORK/$1" ] || curl -fsSL -o "$WORK/$1" "$2"
    echo "$3  $WORK/$1" | sha256sum -c -
}
fetch wget-$WGET.tar.gz https://ftp.gnu.org/gnu/wget/wget-$WGET.tar.gz $WGET_SHA
fetch openssl-$OPENSSL.tar.gz \
    https://github.com/openssl/openssl/releases/download/openssl-$OPENSSL/openssl-$OPENSSL.tar.gz $OPENSSL_SHA

export ANDROID_NDK_ROOT=$ANDROID_NDK_HOME
export PATH=$BIN:$PATH
for abi in $ABIS; do
    case $abi in
        arm64-v8a) host=aarch64-linux-android; target=android-arm64 ;;
        armeabi-v7a) host=armv7a-linux-androideabi; target=android-arm ;;
        x86_64) host=x86_64-linux-android; target=android-x86_64 ;;
        x86) host=i686-linux-android; target=android-x86 ;;
    esac
    P=$WORK/prefix-$abi
    # OpenSSL (暗号と TLS)。ライブラリだけを作る。API 24 で作る (アプリの minSdk と同じ。wget は Android の libc を
    # 動的にリンクするので、古い Android でも動くように)。
    # 小さくするため、wget が使わない古い暗号・機能 (SSL3・DTLS・QUIC・CMS など) は外す
    if [ ! -f "$P/lib/libssl.a" ]; then
        rm -rf "$WORK/openssl-$abi"
        mkdir -p "$WORK/openssl-$abi"
        tar -xzf "$WORK/openssl-$OPENSSL.tar.gz" -C "$WORK/openssl-$abi" --strip-components=1
        (cd "$WORK/openssl-$abi" \
            && ./Configure $target -D__ANDROID_API__=24 no-shared no-tests no-docs no-module no-engine \
                no-legacy no-comp no-ssl3 no-dtls no-srp no-gost no-sm2 no-sm3 no-sm4 \
                no-idea no-seed no-rc2 no-rc4 no-rc5 no-md4 no-mdc2 no-whirlpool no-bf no-cast no-camellia \
                no-aria no-cmp no-cms no-ts no-quic -ffunction-sections -fdata-sections \
                --prefix="$P" --libdir=lib >"$WORK/$abi-openssl.log" 2>&1 \
            && make -j"$(nproc)" build_libs >>"$WORK/$abi-openssl.log" 2>&1 \
            && make install_dev >>"$WORK/$abi-openssl.log" 2>&1) \
            || { tail -c 3000 "$WORK/$abi-openssl.log"; exit 1; }
    fi
    # wget。外部のライブラリが要る機能 (国際化ドメイン名・PSL・正規表現・圧縮・メッセージの翻訳・古い NTLM 認証) は外す。
    # max-page-size=16384: メモリの単位が 16KB の端末でも起動できるようにする (curl と同じ)
    # -static は付けない: 静的にリンクすると Android の名前解決 (netd の DNS の窓口) が使えず、
    # どのサーバーも「名前を解決できない」になるため (OpenSSL は中に入れる)
    rm -rf "$WORK/wget-$abi"
    mkdir -p "$WORK/wget-$abi"
    tar -xzf "$WORK/wget-$WGET.tar.gz" -C "$WORK/wget-$abi" --strip-components=1
    (cd "$WORK/wget-$abi" \
        && CC=${host}24-clang AR=llvm-ar RANLIB=llvm-ranlib \
           CFLAGS="-O2 -ffunction-sections -fdata-sections" CPPFLAGS="-I$P/include" \
           LDFLAGS="-L$P/lib -Wl,--gc-sections -Wl,--build-id=none -Wl,-z,max-page-size=16384" LIBS="-ldl" \
           OPENSSL_CFLAGS="-I$P/include" OPENSSL_LIBS="-L$P/lib -lssl -lcrypto" \
           ./configure --host=$host --with-ssl=openssl --without-libpsl --without-libidn --without-libuuid \
               --without-zlib --without-metalink --without-cares --disable-pcre --disable-pcre2 --disable-nls \
               --disable-iri --disable-ntlm --disable-rpath --disable-xattr >"$WORK/$abi-wget.log" 2>&1 \
        && make -j"$(nproc)" >>"$WORK/$abi-wget.log" 2>&1) \
        || { tail -c 3000 "$WORK/$abi-wget.log"; exit 1; }
    mkdir -p "$OUT/$abi"
    llvm-strip -o "$OUT/$abi/libwget.so" "$WORK/wget-$abi/src/wget"
    ls -la "$OUT/$abi/libwget.so"
done
echo "wget $WGET (OpenSSL $OPENSSL)"
