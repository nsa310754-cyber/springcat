#!/bin/bash
# ARM32 Mandelbrot APK ビルド (Gradle不要)
#   SDK=<build-tools r34(android-14/)・platform android-35・android-ndk-r28c を展開した場所>
#   D8="java -cp r8.jar com.android.tools.r8.D8"
set -e
cd "$(dirname "$0")"
SDK=${SDK:?SDK を指定}
BT=$SDK/android-14
JAR=$SDK/android-35/android.jar
NDK=${NDK:-$SDK/android-ndk-r28c}
CC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/armv7a-linux-androideabi21-clang
STRIP=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip
rm -rf build && mkdir -p build/classes build/dex build/apk/lib/armeabi-v7a
# --- ARM32 ネイティブ (armeabi-v7a のみ)
$CC -O3 -march=armv7-a -mfpu=neon -mfloat-abi=softfp -mthumb -fPIC -shared -Wall \
    -Wl,-z,max-page-size=16384 -o build/apk/lib/armeabi-v7a/libmandel.so jni/mandel.c -ljnigraphics
$STRIP --strip-unneeded build/apk/lib/armeabi-v7a/libmandel.so
# --- リソース・Java
"$BT/aapt2" compile --dir res -o build/res.zip
"$BT/aapt2" link -o build/unsigned.apk -I "$JAR" --manifest AndroidManifest.xml build/res.zip
javac -encoding UTF-8 -source 8 -target 8 -nowarn -bootclasspath "$JAR" -classpath "$JAR" -d build/classes $(find src -name "*.java")
${D8:-"$BT/d8"} --min-api 21 --lib "$JAR" --output build/dex $(find build/classes -name '*.class')
cp build/dex/classes.dex build/apk/
(cd build/apk && zip -qr ../unsigned.apk classes.dex lib)
"$BT/zipalign" -f -p 4 build/unsigned.apk build/aligned.apk
KS=${KS:-debug.keystore}
[ -f "$KS" ] || keytool -genkeypair -keystore "$KS" -storepass android -keypass android -alias arm32 \
  -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=ARM32 Mandelbrot" >/dev/null 2>&1
"$BT/apksigner" sign --ks "$KS" --ks-pass pass:android --ks-key-alias arm32 --out ARM32Mandelbrot.apk build/aligned.apk
"$BT/apksigner" verify ARM32Mandelbrot.apk && echo "OK -> ARM32Mandelbrot.apk"
