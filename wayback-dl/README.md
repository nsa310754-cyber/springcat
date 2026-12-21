# Wayback DL (Android)

web.archive.org のアーカイブURLから、当時のオリジナルHTML（`id_` 形式・ツールバーなし）を取得して保存するアプリ。
ブラウザ版はCORSで取得できないため、ネイティブ通信で取得する。

- 保存先: `ダウンロード/WaybackDL/`
- ブラウザの共有メニュー →「Wayback DL」でURLを渡せる
- ビルド: `SDK=<build-tools r34 と platform android-35 を展開した場所> D8="java -cp r8.jar com.android.tools.r8.D8" ./build.sh`
