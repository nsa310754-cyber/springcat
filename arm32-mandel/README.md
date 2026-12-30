# ARM32 Mandelbrot (Android)

32bit ARM (armeabi-v7a) 専用のネイティブコードで動くマンデルブロ集合ビューア。
- 描画は C (`jni/mandel.c`)。ARMv7 NEON で4ピクセル同時計算、全コアでスレッド並列
- 画面に ABI・ポインタ幅(32bit)・NEON有無・描画時間を表示。NEON ON/OFF で速度比較
- タップ=拡大 / 長押し=縮小 / ドラッグ=移動。深い拡大では自動で倍精度に切替
- APK には `lib/armeabi-v7a/libmandel.so` だけを入れているので、32bit非対応の端末にはインストールできません

ビルド: `SDK=<build-tools r34・platform 35・NDK r28c> D8="java -cp r8.jar com.android.tools.r8.D8" ./build.sh`
