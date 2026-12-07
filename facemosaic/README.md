# facemosaic — 動画の顔をすべてモザイクにする (Android / bionic 用)

Android 端末のアプリ「Bionic Runner」で動かすコマンドです。
動画をアップロードすると、映っている顔をすべて探してモザイクをかけ、MP4 でダウンロードできます。

- 形式: **Android NDK でビルドした ELF (bionic libc)**、64bit ARM (arm64-v8a)
- 端末の `libc.so` `libm.so` `libdl.so` だけを使う 1 個のファイル (約 9 MB)。外部コマンドも別のファイルも要りません
- 中身: 動画の読み書き = FFmpeg 7.1.1 (H.264 の書き出しは x264)、顔検出 = libfacedetection v3.0 (CNN、学習済みの重みは内蔵)
- 処理はすべて端末の中だけで行います (動画をどこにも送りません)

## 使い方

`facemosaic` を Bionic Runner の「実行ファイル」で選んで登録します (登録名 `facemosaic`)。

### 1. ブラウザでアップロード → ダウンロード (おすすめ)

入力欄に次のように打ちます:

```
facemosaic serve
```

次のように表示されたら、**同じ端末の Chrome で `http://127.0.0.1:8080` を開きます**。

```
Web 画面を開きました。この端末のブラウザ (Chrome など) で次のアドレスを開いてください:
    http://127.0.0.1:8080
```

1. 「動画を選ぶ」をタップして動画を選び、「アップロードしてモザイクをかける」を押す
2. 進み具合が表示される (Bionic Runner の画面にも 10% ごとに表示)
3. 終わると、モザイク済みの動画のプレビューと「ダウンロード」ボタンが出る
   (ダウンロードした動画は「ダウンロード」フォルダーに `元の名前_mosaic.mp4` で保存される)

動かしている間に入力欄へ打てる言葉:

| 入力 | 意味 |
| --- | --- |
| `jobs` | 変換の一覧 (状態・進み具合) |
| `stop` | 変換中のものを中止 |
| `q` | 終了 (Web 画面も閉じる) |

`facemosaic` だけを打つと、次のメニューが出ます (何も入れずに Enter で 1)。

```
  1  ブラウザでアップロードして変換する (Web 画面を開く)
  2  端末の中のファイルを指定して変換する
  h  設定の説明
  q  終了
番号を入力してください (何も入れずに Enter なら 1):
```

### 2. 端末の中のファイルを直接変換

```
facemosaic /sdcard/DCIM/Camera/PXL_20261201_123456789.mp4
```

同じ場所に `PXL_20261201_123456789_mosaic.mp4` ができます。保存先を指定するなら 2 つ目に書きます:

```
facemosaic /sdcard/DCIM/Camera/PXL_20261201_123456789.mp4 /sdcard/Download/mosaic.mp4
```

### 設定

どの使い方にも付けられます (例 `facemosaic -t 45 -b 6 serve`)。

| 指定 | 意味 | 初めの値 |
| --- | --- | --- |
| `-t 数` | 顔とみなす確からしさ 0〜100。**見逃しがあるときは下げる** (誤検出は増える) | 55 |
| `-s 数` | 顔を探す画像の長辺 (px)。**遠くの小さな顔も隠したいときは 960〜1280 に上げる** (遅くなる) | 640 |
| `-b 数` | モザイクの細かさ: 顔の幅を何マスにするか (小さいほど粗い) | 10 |
| `-m 数` | 顔の枠を何 % 広げてから隠すか (髪・耳まで) | 30 |
| `-k 数` | 顔を一瞬見失っても、何コマのあいだモザイクを残すか (ちらつき・見逃し対策) | 12 |
| `-e 数` | 何コマごとに顔を探すか。2 にすると約 2 倍速 (間のコマは前の枠を使う) | 1 |
| `-q 数` | 画質 (CRF。小さいほど高画質で大きなファイル) | 20 |
| `-p 名前` | 速さ: `ultrafast` `superfast` `veryfast` `faster` `fast` `medium` | veryfast |
| `--port 数` | Web 画面のポート | 8080 |
| `--lan` | 同じ Wi-Fi の PC からも Web 画面を開けるようにする (表示されるアドレスを開く) | 切 |
| `--save 場所` | Web 画面で変換したものを、端末のこの場所にも保存 (例 `--save /sdcard/Download`) | なし |

## ビルド

### パソコン (Linux x86_64) で

```sh
git clone https://github.com/nsa310754-cyber/springcat
cd springcat/facemosaic
sudo apt-get install -y pkg-config make unzip curl git
./build.sh            # Android NDK r27c・FFmpeg・x264・libfacedetection を取ってきてビルド (初回は 10〜20 分)
ls -l build/facemosaic
```

手元に Android NDK があれば `./build.sh /path/to/android-ndk` で使えます。

### GitHub Actions で (パソコンが無いとき)

[`.github/workflows/build.yml`](../.github/workflows/build.yml) が入っています。

1. GitHub のリポジトリの **Actions** → 「build facemosaic」→ **Run workflow** (facemosaic/ を変更して push しても動きます)
2. 終わったら (初回 15 分ほど)、その実行のページの一番下 **Artifacts** の **facemosaic-android-arm64** をダウンロード
3. zip を開くと `facemosaic` が入っています。これを端末に置き、Bionic Runner で選びます

## 仕組み

1. FFmpeg で動画を 1 コマずつ読む (H.264 / H.265 / VP9 / MPEG-4 など。MP4・MOV・MKV・WebM・AVI・TS など)
2. 縮小した画像で顔を探す。スマホの縦撮りの動画は横倒しのまま記録されている (向きは別の情報) ので、
   顔がまっすぐになる向きに回してから探し、見つけた枠を元の向きに戻す
3. 枠を少し広げ、ブロックごとの平均の色で塗ってモザイクにする。
   一瞬見失っても数コマはモザイクを残す (横を向いた瞬間などに顔が出ないように)
4. H.264 (x264) の MP4 に書き出す。縦撮りの向きの情報はそのまま写すので、再生すると正しい向きになる。
   音声は MP4 の AAC ならそのまま写し、それ以外は AAC に変換する

## 確認したこと / 気をつけること

この開発環境で、ARM64 の Android 9 の bionic (Termux の `aosp-libs`) を qemu で動かして確認しました:

- 横長の動画と、スマホと同じ「横倒し + 回転の情報」付きの縦撮りの動画で、顔にモザイクがかかること
  (出力は H.264 + AAC の MP4、コマ数・長さは元と同じ)
- Web 画面: アップロード (日本語のファイル名)・進み具合・プレビュー・ダウンロードを、スマホの画面幅のブラウザで操作
- 誤検出の確からしさは 25〜49、本物の顔は 99 だったため、初めのしきい値を 55 にしています

Pixel 8a の実機ではまだ動かしていません。気をつけること:

- **「すべての顔」を完全に保証するものではありません。** 横顔・うつむき・マスク・ぼやけた顔・とても小さな顔は
  見逃すことがあります。公開する前に必ず見返し、見逃しがあれば `-t` を下げる・`-s` を上げる・`-k` を増やす
- 速さの目安: 実機では 1080p でおおよそ数〜十数コマ/秒の見込み (未計測)。長い動画は時間がかかるので、
  `-e 2` や `-p superfast` で速くできます
- HDR (10bit) の動画は、普通の 8bit の色で書き出します (少し色味が変わることがあります)
- アップロードした元の動画は変換後に消します。変換済みの動画は `$TMPDIR` に置き、次に `serve` で起動したときに消します

## ライセンス

- このプログラム (`src/`) は、組み込んでいる x264 と FFmpeg (GPL で構成) に合わせて **GPL v2 以降**
- FFmpeg: LGPL v2.1 以降 / GPL (`--enable-gpl --enable-libx264`) — https://ffmpeg.org
- x264: GPL v2 以降 — https://www.videolan.org/developers/x264.html
- libfacedetection: 3 条項 BSD (Copyright (c) 2015-2019, Shiqi Yu) — https://github.com/ShiqiYu/libfacedetection

ビルドしたファイルを人に配るときは、これらのソースの入手先 (上のリンクと `build.sh` の版) も一緒に伝えてください。
