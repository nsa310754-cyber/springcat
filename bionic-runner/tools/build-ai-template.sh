#!/bin/sh
# 「AI に作らせる」の APK のひな形 (templates/ai-apk) をビルドして、アプリの assets に置く。
# ひな形を変えたときだけ実行する (できたものはリポジトリに入れる)。
set -e
cd "$(dirname "$0")/.."
./gradlew -q :ai-apk-template:assembleRelease
cp templates/ai-apk/build/outputs/apk/release/ai-apk-template-release-unsigned.apk app/src/main/assets/aimake/template.apk
echo "app/src/main/assets/aimake/template.apk を更新しました"
