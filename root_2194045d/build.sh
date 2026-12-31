#!/bin/bash
# root_2194045d.apk ビルド (Gradle不要)
#   SDK=<build-tools r34(android-14/) と platform android-35 を展開した場所>
#   D8="java -cp r8.jar com.android.tools.r8.D8"
set -e
cd "$(dirname "$0")"
SDK=${SDK:?SDK を指定}
BT=$SDK/android-14
JAR=$SDK/android-35/android.jar
rm -rf build && mkdir -p build/classes build/dex
"$BT/aapt2" compile --dir res -o build/res.zip
"$BT/aapt2" link -o build/unsigned.apk -I "$JAR" --manifest AndroidManifest.xml build/res.zip
javac -encoding UTF-8 -source 8 -target 8 -nowarn -bootclasspath "$JAR" -classpath "$JAR" -d build/classes $(find src -name "*.java")
${D8:-"$BT/d8"} --min-api 24 --lib "$JAR" --output build/dex $(find build/classes -name '*.class')
(cd build/dex && zip -q ../unsigned.apk classes.dex)
"$BT/zipalign" -f -p 4 build/unsigned.apk build/aligned.apk
KS=${KS:-debug.keystore}
[ -f "$KS" ] || keytool -genkeypair -keystore "$KS" -storepass android -keypass android -alias app \
  -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=root_2194045d" >/dev/null 2>&1
"$BT/apksigner" sign --ks "$KS" --ks-pass pass:android --ks-key-alias app --out root_2194045d.apk build/aligned.apk
"$BT/apksigner" verify root_2194045d.apk && echo "OK -> root_2194045d.apk"
