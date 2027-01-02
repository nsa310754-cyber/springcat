#!/bin/sh
# 「AI に作らせる」の EXE を、QEMU も mingw-w64 も使わずに、スマホの上で直接作るための TCC。
# arm64 の Android の上で動き、Windows の 64bit (x86_64) の EXE (PE) を作るクロスコンパイラ。
#   app/src/main/jniLibs/arm64-v8a/libtccwin64.so … TCC 本体 (TCC_TARGET_X86_64 + TCC_TARGET_PE)
#   app/src/main/assets/mkexe/arm64-v8a.zip の win64/ … ヘッダ・libtcc1.a・DLL の一覧 (.def)
#     win64/include  TCC に付いている Windows 用のヘッダ (mingw-w64 由来、public domain) と TCC 自身のヘッダ
#     win64/lib      libtcc1.a (起動の部品。TCC の win32/lib から作る) と .def
# .def は「その DLL が外に見せている関数の名前の一覧」。kernel32・user32・gdi32・msvcrt・ws2_32 は TCC に
# 付いているものを使い、ほかの DLL (shell32・comctl32 など) は Wine の PE の DLL から tcc -impdef で作る
# (名前の一覧だけで、Wine のコードは入らない)。できた EXE は Windows に初めからある DLL (msvcrt.dll など) だけを使う。
#   使い方: ANDROID_NDK_HOME=/path/to/ndk native/build-tcc-win64.sh
#   必要なもの: git・gcc・make・zip・Wine (PE の DLL が /usr/lib/x86_64-linux-gnu/wine/x86_64-windows にあるもの)
set -eu
REPO=https://repo.or.cz/tinycc.git
COMMIT=6a24b762d3e1086dcffd002c68cb5ca3a33a5c6d   # build-tcc.sh と同じ版

cd "$(dirname "$0")"
: "${ANDROID_NDK_HOME:?ANDROID_NDK_HOME に NDK の場所を指定してください}"
BIN=$(echo "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin)
HERE=$(pwd)
JNI=$HERE/../app/src/main/jniLibs/arm64-v8a
ASSETS=$HERE/../app/src/main/assets/mkexe
WINE_DLLS=${WINE_DLLS:-/usr/lib/x86_64-linux-gnu/wine/x86_64-windows}
W=$HERE/tcc-win64-build
rm -rf -- "$HERE/tcc-win64-build"
mkdir -p "$W"

git clone -q "$REPO" "$W/src"
SRC=$W/src
(cd "$SRC" && git checkout -q -f "$COMMIT")
# PC 用のクロスコンパイラと libtcc1.a (x86_64-win32-tcc・x86_64-win32-libtcc1.a)
(cd "$SRC" && ./configure > /dev/null && make -j"$(nproc)" cross-x86_64-win32 > /dev/null)

cat > "$W/cfg-win64.h" <<'EOF'
#define ONE_SOURCE 1
#define TCC_TARGET_X86_64 1
#define TCC_TARGET_PE 1
#define CONFIG_TCC_BCHECK 0
#define CONFIG_TCC_BACKTRACE 0
#define CONFIG_TCCDIR "/nonexistent/mkexe"
#define CONFIG_TCC_SYSINCLUDEPATHS "{B}/include:{B}/include/winapi"
#define CONFIG_TCC_LIBPATHS "{B}/lib"
#define TCC_LIBTCC1 "libtcc1.a"
EOF
"$BIN/aarch64-linux-android24-clang" -O2 -include "$W/cfg-win64.h" -I"$SRC" -o "$JNI/libtccwin64.so" "$SRC/tcc.c" -lm -ldl
"$BIN/llvm-strip" "$JNI/libtccwin64.so"

# 補助一式
Z=$W/z/win64
mkdir -p "$Z/lib"
cp -r "$SRC/win32/include" "$Z/include"
cp "$SRC"/include/*.h "$Z/include/"
cp "$SRC"/win32/lib/*.def "$Z/lib/"
cp "$SRC/x86_64-win32-libtcc1.a" "$Z/lib/libtcc1.a"
for n in shell32 comctl32 comdlg32 advapi32 winmm ole32 oleaut32 opengl32 shlwapi version imm32 msimg32 crypt32 \
         iphlpapi dwmapi uxtheme winspool; do
    f=$WINE_DLLS/$n.dll
    [ -f "$WINE_DLLS/$n.drv" ] && f=$WINE_DLLS/$n.drv
    "$SRC/x86_64-win32-tcc" -impdef "$f" -o "$Z/lib/$n.def"
done
cp "$SRC/COPYING" "$Z/COPYING.tcc"
echo "tcc $COMMIT x86_64-win32" > "$Z/VERSION"

# 今の zip に足す (前の win64/ は消してから)
cp "$ASSETS/arm64-v8a.zip" "$W/base.zip"
zip -q -d "$W/base.zip" 'win64/*' 2>/dev/null || true
(cd "$W/z" && zip -q -r -X "$W/base.zip" win64)
cp "$W/base.zip" "$ASSETS/arm64-v8a.zip"
grep -q ' + win64 ' "$ASSETS/VERSIONS.txt" || sed -i "1s/\$/ + win64 tcc-pe $(echo "$COMMIT" | cut -c1-12)/" "$ASSETS/VERSIONS.txt"
ls -l "$JNI/libtccwin64.so" "$ASSETS/arm64-v8a.zip"
rm -rf -- "$HERE/tcc-win64-build"
