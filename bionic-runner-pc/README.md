# Bionic Runner PC

Windows の PC で **Linux (glibc)** と **Android (bionic)** の実行ファイルを動かすアプリ。
Android 版 [Bionic Runner](https://github.com/nsa310754-cyber/springcat/tree/6189b5ca92325ec797d0d8cc05693b6b38211cf5/bionic-runner)
と同じ作り (状態表示・ボタン列・出力・入力欄、ELF の判定、登録してコマンド名で実行) の PC 版です。

ビルド済み exe: [`dist/BionicRunnerPC-1.6.0.exe`](dist/BionicRunnerPC-1.6.0.exe)
(約 240 KB・インストール不要。Windows 10 / 11 に最初から入っている .NET Framework 4.x で動きます)

## 使い方

1. `BionicRunnerPC-1.3.0.exe` をダブルクリックする。
   - **デスクトップ (ホーム画面) とスタートメニューに「Bionic Runner PC」のアイコンが追加されます。**
     exe 本体は `%LOCALAPPDATA%\Programs\BionicRunnerPC` にコピーされるので、ダウンロードした exe は消して構いません。
2. 「Linux を使えるようにします。始めますか?」で「はい」。
   - WSL が無効な PC では、管理者の確認画面のあと WSL を有効にします。**PC の再起動が必要**です
     (再起動後、自動で続きから始まります)。
   - Ubuntu 24.04 の rootfs・Termux・qemu などを合計約 400 MB ダウンロードします。
3. 完了すると、デスクトップに **「Linux (glibc)」「Termux (bionic)」** のアイコンも追加されます。

## Android アプリ (APK) を Windows に入れる

Microsoft の「Windows Subsystem for Android」は 2025 年に終了したので、その代わりを自前で用意しました。
本体の「Android」ボタン →「Android を準備」で、Google 公式の部品を Google の配布元から入れます (ISO は使いません)。

| 部品 | 入手先 (公式) | 大きさ |
| --- | --- | --- |
| Android Emulator (Windows 用・安定版) | dl.google.com/android/repository | 約 430 MB |
| Android 本体 (Google Play 付き・x86_64・正式版の最新) | dl.google.com/android/repository/sys-img/google_apis_playstore | 約 2.1 GB |
| adb (platform-tools) | dl.google.com/android/repository | 約 7 MB |

- どれも配布元の一覧 (repository2-3.xml) から自動で選び、SHA-1 を確かめてから展開します。
- 仮想の Android 端末「BionicAndroid」を作ります (Android Studio の Device Manager が作るものと同じ形の設定ファイル)。
  PC のキーボードで文字が打てる・GPU を使う・2 回目からは前回の続きから速く起動、の設定です。
- CPU の仮想化 (Windows ハイパーバイザー プラットフォーム) が無効なら、管理者の確認のあと有効にして再起動します。

エクスプローラーでは、`.apk` (と `.apks` `.xapk` `.apkm`) の「種類」が **「Android 実行ファイル」** になり、専用のアイコン
(スマホの形に実行の三角) が付きます。これは Bionic Runner PC を起動した時点で登録されます (Android の準備の前でも)。
前に別のアプリが `.apk` を登録していた場合は覚えておき、「エクスプローラーの登録を解除」やアンインストールで元に戻します。
ただし、利用者が「プログラムから開く → 常にこのアプリを使う」で別のアプリを選んでいると、Windows はそちらを優先します
(アプリからは変えられない設定です)。そのときは本体の画面に、選び直す手順を表示します。

準備ができたら:

- **エクスプローラーで APK をダブルクリック** → Android が起動し、インストールして、そのアプリが開きます
  (右クリック →「Android にインストール (Bionic Runner)」でも)。`.apks` `.xapk` `.apkm` (分割 APK をまとめたもの・追加データ OBB 付き) も入ります。
- 入れたアプリは **アプリのアイコン付きで、スタートメニュー (「Android アプリ」) とデスクトップに並びます**。
  Windows のアプリのように、クリックで開きます。
- 「Android」の画面で、入れたアプリの一覧・開く・アンインストール・アイコンの作り直しができます。

### アンインストール (入れるの逆)

| 消すもの | やり方 |
| --- | --- |
| 入れた Android アプリ 1 つ | **Windows の「設定 → アプリ → インストールされているアプリ」** (または「プログラムと機能」) に、アプリ名・版・大きさ付きで並ぶので、そこから「アンインストール」。スタートメニューのアイコンを右クリック →「アンインストール」からも同じ一覧に行けます。「Android」の画面の「アンインストール」でも可 |
| Android 丸ごと | 「Android」の画面 →「Android を削除…」。エミュレーター・Android 本体・端末・入れたアプリとそのデータ・アイコン・「設定 → アプリ」の項目をすべて消し、15〜25 GB の空きが戻ります (APK を開けば準備からやり直せます) |
| Bionic Runner PC 全体 | 「設定 → アプリ」の「Bionic Runner PC」→「アンインストール」、または本体の「セットアップ ▾」→「アンインストール…」 |

Android アプリを消すと、Android の中のアプリとそのデータ・デスクトップとスタートメニューのアイコン・「設定 → アプリ」の項目が一緒に消えます。
Android を先に削除していた場合は、Windows 側の項目だけを消します。

### APK の構造 (このアプリが自分で読み解いているもの)

APK は ZIP で、主な中身は次のとおりです。`src/ApkInfo.cs` が外部の道具を使わずに読みます。

| 中身 | 内容 |
| --- | --- |
| `AndroidManifest.xml` | アプリの設定書。普通の文字の XML ではなく **バイナリ XML (AXML)**: 文字列プール・属性の資源番号の表・要素の並び。パッケージ名・版・対応 Android・権限・起動画面 (MAIN + LAUNCHER の activity) を取り出す |
| `resources.arsc` | **資源の表**。`@string/app_name` や `@mipmap/ic_launcher` は 0x7f010000 のような番号で、この表で「言語・画面密度ごとの実際の値」に引き当てる (日本語のアプリ名・一番細かいアイコン画像を選ぶ)。難読化で `res/o-.png` のように縮められたパスもここから分かる |
| `res/…` | 画像や画面の部品。アダプティブアイコン (背景 + 前景の 2 枚重ね) はここの XML (これもバイナリ XML) を読んで合成する |
| `classes*.dex` | アプリ本体のプログラム (Android の仮想マシン ART 用)。これがあるので APK は Android の上でしか動かない |
| `lib/<ABI>/*.so` | CPU 別のネイティブ部品 (bionic 用 ELF)。PC の Android は x86_64 なので、ARM 専用の部品しか無いアプリは入らないことがある |
| `assets/…` | アプリが自由に使うファイル |
| `META-INF/…` / APK Signing Block | 署名。v1 は META-INF の中、v2 / v3 は ZIP の中央ディレクトリの直前の「APK Sig Block 42」の中。署名の無い APK は Android に入らない |

公式の解析ツール (aapt2) の結果と、パッケージ名・版・対象 Android・アプリ名・起動画面・対応 CPU が一致することを確認済みです。

## ゲーム・アプリを開く / エクスプローラーから直接実行

**エクスプローラーで Linux の実行ファイルをダブルクリックすると、そのまま動きます。**
セットアップが終わると、Windows (自分のユーザーの設定だけ) に次のように登録されます。

| エクスプローラーでの操作 | 動き |
| --- | --- |
| 拡張子なしのファイル・`.AppImage`・`.x86_64`・`.x86`・`.elf`・`.arm64`・`.aarch64`・`.run` をダブルクリック | Linux で実行 (一般ユーザー `$`) |
| 上のファイルを右クリック →「管理者として実行 (Linux の root)」 | root (`#`) で実行 |
| どのファイルでも右クリック →「Linux で実行 (Bionic Runner)」 | Linux で実行 (Windows 11 では「その他のオプションを確認」の中) |

- 実行する前にファイルの中身を見て判定します (元の Bionic Runner と同じ)。
  glibc / musl / bionic / 静的リンク / スクリプト / AppImage、CPU が違えば qemu。
- **画面のあるアプリ (ゲームなど)** は Linux のウィンドウがそのまま Windows のウィンドウとして開きます (WSLg)。
  OpenGL / Vulkan (GPU 対応)・SDL2・GTK3・音 (PulseAudio)・日本語フォントを入れてあります。
  失敗したときは理由をメッセージで表示します。
- **画面の無いアプリ (コマンド・文字のゲーム)** は端末のウィンドウで開き、終わったら Enter で閉じます。
- ゲームはファイルのある場所で実行します (自分の場所のデータを読むゲームが多いため)。
- 拡張子なしのファイルでも、実行ファイルでないもの (README など) はメモ帳で開きます。
- 既に他のアプリが使っている拡張子は横取りしません (「プログラムから開く」の候補に加えるだけ)。
- 登録の解除は「セットアップ ▾」→「エクスプローラーの登録を解除」(アンインストールでも消えます)。
- 本体の画面でも、判定ダイアログの「ウィンドウで開く」で同じように開けます。

**スマホ (ARM64) の Linux で動くプログラム** も、PC では qemu で模擬して動きます。
そのための ARM64 用の Linux (sysroot) にも、画面・音のライブラリ (SDL2 など) を同じように入れてあります。
それでも「error while loading shared libraries: lib….so: cannot open shared object file」と出るときは、
そのライブラリが ARM64 側に足りていません。管理者として起動して、入力欄で次のように足せます
(パッケージ名はライブラリ名から付くことが多い: `libSDL2-2.0.so.0` → `libsdl2-2.0-0`)。

```sh
apt-aarch64 search sdl2            # 探す
apt-aarch64 install libsdl2-2.0-0  # ARM64 側に入れる (PC 側の Linux には影響しない)
```

(ARM 版の Windows では逆に `apt-x86_64` になります。)

画面を出すには **WSLg** (Windows 11、または Windows 10 で Microsoft Store 版の WSL) が必要です。
無い場合は「画面 (WSLg) が使えません」と表示されます (`wsl --update` で入ります)。

## 他の CPU を入れる (ARM32・RISC-V・PowerPC・IBM Z など)

ツールバーの **「他の CPU」** ボタンで、この PC とは違う CPU 用の Linux を入れておけます。
入れておくと、その CPU 用の実行ファイル (ELF) をダブルクリック・ドラッグ・コマンド入力したとき、
自動的に対応する qemu でそのまま動きます。

| CPU | 内容 |
| --- | --- |
| `aarch64` | ARM64 (スマホ・ラズベリーパイ・Apple Silicon 等)。セットアップ時に既定で入る |
| `arm` | ARM32 (古いスマホ・ラズベリーパイ 等) |
| `riscv64` | RISC-V 64bit |
| `ppc64le` | PowerPC 64bit (リトルエンディアン) |
| `s390x` | IBM Z メインフレーム |
| `x86_64` | 普通の PC の CPU (x86 の PC では「本体」=何もしなくても動く) |

- どれも Ubuntu 24.04 の公式 rootfs (glibc) を SHA256 を確かめてから入れます (ISO は使いません)。1 つ約 30 MB。
- 「入れる + 画面・音のライブラリ」を選ぶと、その CPU 用に SDL2・OpenGL・音・日本語フォントも入れます (ゲーム用、数分)。
- 足りないライブラリは `apt-<CPU> install …` で後から足せます (例 `apt-s390x install libpng16-16t64`)。
- 静的リンクの実行ファイルなら、その CPU を入れていなくても qemu があれば動きます。

## 管理者で実行すると root (`#`)

Windows の権限と Linux のユーザーを対応させています。

| 起動のしかた | Linux のユーザー | プロンプト |
| --- | --- | --- |
| ふつうにダブルクリック | 一般ユーザー `user` (uid 1000) | `$` |
| 右クリック →「管理者として実行」 | `root` | `#` (入力欄の記号も赤くなる) |

- 本体の画面・「Linux 端末」「Termux 端末」ボタン・デスクトップの「Linux (glibc)」「Termux (bionic)」アイコン、すべて同じ規則です
  (アイコンは右クリック →「管理者として実行」で root の端末になります)。
- 画面の「セットアップ ▾」→「管理者として開き直す」でも root に切り替えられます。
- Termux を root で開くと `~ #` になりますが、Termux 自身の決まりで **root では `pkg` / `apt` が使えません**
  (「Cannot run 'pkg' command as root」)。パッケージを入れるときは普通に起動するか、root の画面から
  `termux pkg install …` と打ってください (`termux` コマンドは自動で一般ユーザーに切り替えて実行します)。
- 管理者でも一般ユーザーで開きたいときは `BionicRunnerPC.exe --user`。
- これは使い分けのための対応づけで、セキュリティの境界ではありません。WSL の仕様上、
  Windows の一般ユーザーでも `wsl -u root` で Linux の root になれます。

## できること

| | 内容 |
| --- | --- |
| **glibc** | 土台は Ubuntu 24.04 (glibc 2.39)。普通の Linux 用プログラムがそのまま動き、`apt install` でソフトを足せる。musl 用 (Alpine など) も動く |
| **bionic** | `/system` に Android 9 の bionic (`linker64` / `libc.so` など) を置いてあるので、**Android 用にビルドされた ELF がそのまま起動する** |
| **Termux** | Termux の環境一式 (bionic で動く bash・apt・pkg)。`termux` コマンドか「Termux 端末」で入る。`termux pkg install python` のように使える |
| **他の CPU** | ツールバーの「他の CPU」で、**ARM32 / ARM64 / RISC-V / PowerPC / IBM Z** などの Linux を入れておける。その CPU 用の ELF はダブルクリックすれば自動で qemu で動く (ARM 版 Windows では x86_64 も) |
| **実行ファイル** | 「実行ファイル」で選ぶかウィンドウ/アイコンにドラッグすると、ヘッダを読んで bionic / glibc / musl / 静的 / スクリプト / Windows 用 / CPU を判定して表示。登録すると以後はコマンド名だけで呼び出せる (CPU が違うものは自動で qemu 経由) |
| **ゲーム・アプリ** | ELF のゲームや画面のあるアプリを Windows のウィンドウで開く (WSLg)。エクスプローラーのダブルクリックでも開ける |
| **APK** | APK の `lib/<ABI>/` にあるネイティブの実行ファイルを取り出して登録できる (APK 自体は Android 端末用なのでそのままは動かない) |
| **シェル** | 下の入力欄からコマンドを実行 (一般ユーザー `$`、管理者なら root `#`)。実行中のプログラムへの入力にもなる。「中断 ^C」で実行中のコマンドを止める。↑↓ で履歴 |
| **端末** | 「Linux 端末」「Termux 端末」で本物の端末を開く (`vi` や `top` などの全画面プログラムはこちらで) |
| **ファイル** | 「ファイル」で登録済みの実行ファイルの場所 (`\\wsl.localhost\BionicRunner\opt\bionic-runner\bin`) をエクスプローラーで開く |

Linux 側で使えるコマンド:

- `termux [--root] [コマンド…]` — Termux (bionic) の環境に入る / その中でコマンドを実行する (`--root` は root のまま・`pkg` 不可)
- `brun ファイル [引数…]` — CPU を見て、違えば qemu で実行する
- `bropen [--pause] [--gui] ファイル [引数…]` — ファイルの場所に移って実行する (エクスプローラーから使う)
- `br-cpu list` / `br-cpu add <CPU>` / `br-cpu remove <CPU>` — 他の CPU 用の Linux を入れる・消す (root で。画面の「他の CPU」ボタンと同じ)
- `apt-<CPU> install パッケージ…` — その CPU 用の Linux にライブラリを入れる (例 `apt-riscv64 install libsdl2-2.0-0`。root で)

## ISO イメージは使いません

入手するのは次のものだけです (どれも公式の配布元から、ISO ではないアーカイブ):

| 何を | どこから | 形式 |
| --- | --- | --- |
| WSL 本体 | Windows (`wsl --install --no-distribution`) | Windows の機能 |
| Ubuntu 24.04 base (glibc) | cdimage.ubuntu.com/ubuntu-base | `.tar.gz` (約 30 MB・SHA256 を確認) |
| Ubuntu のパッケージ (curl, qemu-user-static, musl など) | Ubuntu の apt | `.deb` |
| Termux bootstrap | github.com/termux/termux-packages の Releases | `.zip` |
| bionic (`aosp-libs` / `aosp-utils`) | packages-cf.termux.dev | `.deb` |

bionic と Termux の組み立て方は Termux 公式の [termux-docker](https://github.com/termux/termux-docker) と同じです。

## 仕組み

```
Bionic Runner PC (Windows / .NET Framework 4.x の WinForms)
  └─ wsl.exe -d BionicRunner …                       … WSL 2 の Linux カーネル
        ├─ Ubuntu 24.04 (glibc)                        /bin, /usr …
        ├─ Android 9 bionic                            /system → /data/data/com.termux/files/usr/opt/aosp
        ├─ Termux                                      /data/data/com.termux/files/usr  (termux コマンド)
        ├─ qemu-user-static + 他の CPU の sysroot     /opt/bionic-runner/sysroot/<cpu>  (brun / br-cpu)
        └─ 登録した実行ファイル                        /opt/bionic-runner/bin  (PATH に入っている)
```

- WSL のディストリ名は `BionicRunner`、場所は `%LOCALAPPDATA%\BionicRunnerPC\distro`。
- Linux 側の準備は [`src/linux/setup.sh`](src/linux/setup.sh) (exe に埋め込み)。何度実行してもよい。
- 管理者権限を使うのは WSL を有効にするときだけ。それ以外は自分のユーザーの範囲だけを変更する。

## 必要なもの

- Windows 10 (バージョン 2004 以降) / Windows 11、x64 または ARM64
- CPU の仮想化 (VT-x / AMD-V) が有効なこと (WSL 2 に必要。無効なら WSL 1 で作るか選べる)
- インターネット接続 (初回セットアップ時)

## 実行できないもの

- 新しい Android (API 29 以降) にしか無い関数を使う bionic 用プログラム (bionic が Android 9 相当のため)
- Android アプリ (APK) そのもの (ART / Android フレームワークは無い)
- 他の CPU 用の musl・32bit glibc プログラム (bionic 版・静的リンク版なら動く)
- Android の画面 (NativeActivity など) を使う Android 用プログラム (Linux の画面のアプリは動く)

## アンインストール

「セットアップ ▾」→「アンインストール…」。Linux 環境 (`BionicRunner`) とアイコン、
`%LOCALAPPDATA%` のファイルを削除します (WSL 本体は Windows に残ります)。

## ビルド (Linux 上で)

```sh
sudo apt install mono-devel binutils-mingw-w64-x86-64 cpp
./build.sh            # → dist/BionicRunnerPC-1.3.0.exe
```

| ファイル | 役割 |
| --- | --- |
| `src/Program.cs` | 起動・二重起動防止・アイコン追加 |
| `src/MainForm.cs` | 画面 (Android 版 MainActivity に相当) |
| `src/WslShell.cs` | 常駐シェル (Android 版 RootShell に相当) |
| `src/ElfInfo.cs` | ELF の判定 (Android 版 ElfInfo の移植) |
| `src/Setup.cs` | WSL の有効化・rootfs の入手と検証・インポート |
| `src/Installer.cs` | exe の配置・デスクトップとスタートメニューのアイコン・アンインストール |
| `src/Wsl.cs` | wsl.exe の呼び出し |
| `src/linux/setup.sh` | Linux 側の準備 (glibc の道具・bionic・Termux・qemu) |
| `src/res/` | アイコン・マニフェスト・バージョン情報 |

## 確認済みのこと / 未確認のこと

このリポジトリでの開発環境 (Linux) で確認したこと:

- `setup.sh` を Ubuntu 24.04 base の chroot で実行し、glibc・bionic (x86_64)・Termux (bash / apt でのパッケージ追加)・
  qemu 経由の ARM64 bionic・ARM64 glibc がすべて動くこと
- exe を Mono + 仮想 X サーバーで起動し、`wsl.exe` を chroot で代用して、初回セットアップ
  (rootfs のダウンロードと SHA256 確認 → インポート → setup.sh) → シェル → ARM64 bionic の登録と実行 →
  APK からの取り出し → 登録済み一覧・削除 → 中断、が動くこと
- SDL2 で作ったゲームが、エクスプローラーと同じ `--open` 経由・本体の「ウィンドウで開く」の両方で
  ウィンドウを開いて動くこと (仮想 X サーバーで確認)、画面が無いときに理由が表示されること、
  エクスプローラーへの登録と解除
- スマホ (ARM64) 向けに SDL2 を直接リンクしたゲームで「libSDL2-2.0.so.0: cannot open shared object file」を再現し、
  セットアップ v4 (ARM64 側への画面のライブラリの追加) のあとは qemu 経由でウィンドウが開いて動くこと
- APK の読み取り (このリポジトリの APK Builder / Block Destroy / OshiLog、難読化された release 版を含む) が
  公式の aapt2 と一致すること、アイコンの取り出し、Google の配布元の一覧から Windows 用の安定版を選ぶこと、
  配布 zip のフォルダー構成、端末の設定ファイル、adb の代役を使ったインストール → 起動 → アイコン作成の流れ (.xapk と OBB を含む)
- 「他の CPU」で ARM32 (armhf) / RISC-V / PowerPC (ppc64le) / IBM Z (s390x) の Linux を入れ、
  それぞれの CPU の実行ファイルが brun 経由で正しい qemu に振り分けられて動くこと、ライブラリを apt-<CPU> で足せること
- 管理者モード (root・`#`) と一般モード (`user`・`$`) の切り替え、Linux / Termux の端末のプロンプト、
  セットアップ v1 → v2 の更新 (ユーザー名の移行と Termux のファイルの持ち主の修復)

**実際の Windows ではまだ動かしていません。** WSL の有効化 (管理者確認・再起動)、`wsl.exe` との受け渡し、
デスクトップのアイコン作成 (Windows のシェル API)、「管理者として実行」したときの WSL の動き、WSLg でのウィンドウ表示・GPU・音、エクスプローラーのダブルクリック、**Android Emulator での実際の起動と APK のインストール** (この開発環境には仮想化が無く起動できない) は Windows 実機での確認が必要です。
