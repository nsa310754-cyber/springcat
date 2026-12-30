#!/bin/bash
# FileBridge APK ビルド (Gradle不要)。SDK=build-tools と android.jar のある場所
set -e
cd "$(dirname "$0")"
SDK=${SDK:?SDK=/path/to/sdk を指定 (build-tools_r34 を展開した android-14/ と platform android-35/ を含む)}
BT=$SDK/android-14
JAR=$SDK/android-35/android.jar
rm -rf build && mkdir -p build/classes build/dex
"$BT/aapt2" compile --dir res -o build/res.zip
"$BT/aapt2" link -o build/base.apk -I "$JAR" --manifest AndroidManifest.xml build/res.zip
javac -encoding UTF-8 -source 8 -target 8 -nowarn -bootclasspath "$JAR" -classpath "$JAR" -d build/classes $(find src -name "*.java")
${D8:-"$BT/d8"} --min-api 21 --lib "$JAR" --output build/dex $(find build/classes -name '*.class')
cp build/base.apk build/unsigned.apk
(cd build/dex && zip -q ../unsigned.apk classes.dex)
"$BT/zipalign" -f 4 build/unsigned.apk build/aligned.apk
KS=${KS:-debug.keystore}
[ -f "$KS" ] || keytool -genkeypair -keystore "$KS" -storepass android -keypass android -alias fb \
  -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=FileBridge" >/dev/null 2>&1
"$BT/apksigner" sign --ks "$KS" --ks-pass pass:android --ks-key-alias fb --out FileBridge.apk build/aligned.apk
"$BT/apksigner" verify FileBridge.apk && echo "OK -> FileBridge.apk"
