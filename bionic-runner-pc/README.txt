Bionic Runner PC (Windows x64 用)

Windows の PC で、ほかの CPU の Windows・いろいろな CPU の Linux・Mac (Apple シリコン) のコマンドのプログラムを
動かすアプリです。中身は QEMU (PC 全体を真似るプログラム) を使います。

■ はじめかた
1. zip の中身 (BionicRunnerPC フォルダ) を、好きな場所にすべて出す。
2. BionicRunnerPC.exe を開く (Java は jre フォルダに入っているので、別に入れなくてよい)。
3. 上の「QEMU を入れる」を押す。QEMU の公式サイトが案内している配布元 (qemu.weilnetz.de) から
   インストーラ (約 190MB) を取ってきて、SHA-256 で照合してから入れます。管理者の確認が出たら「はい」。
   すでに C:\Program Files\qemu に QEMU が入っていれば、それを使います。

■ 仮想マシン
「新しい仮想マシン…」から作ります。
 - Windows 11 (ARM64 版): この PC と違う CPU の Windows。QEMU が CPU を真似るので、とても遅いです
   (インストールに何時間もかかります)。
 - Windows (x64 版): この PC と同じ CPU。Windows の機能「Windows ハイパーバイザー プラットフォーム」を
   オンにすると速く動きます (コントロール パネル →「Windows の機能の有効化または無効化」)。
 - Linux など: x86_64・x86・ARM64・RISC-V・PowerPC (ppc64le)・IBM Z (s390x)。公式の Alpine Linux を
   取ってくる (SHA-256 で照合) か、自分の ISO を選べます。
Windows の ISO は、Microsoft の公式サイトから自分で取ってきてください (アプリには入っていません)。
Windows 11 の入れ方 (TPM の検査を外す手順など) は、アプリの「Windows 11 の入れ方」に書いてあります。
ネットワークは、はじめは「なし」です。「ネットワークを切り替え」で付けられます。
画面は QEMU の窓に出ます。マウスが QEMU の窓から出なくなったら Ctrl + Alt + G。

■ Mac のコマンド
Apple シリコン用 (arm64) の Mac のコマンドのプログラム (Homebrew のコマンドや、zig cc -target aarch64-macos で
作ったものなど) を動かします。ARM64 の小さな仮想マシンの中で、Bionic Runner (Android 版) と同じローダーを動かします。
 - 作業フォルダの中身 (256MB まで) が中に見えます。終わったら、増えたものと変わったものだけを戻します。
 - 文字で入出力するプログラムだけです (Mac の画面のアプリ・macOS そのものは動きません)。
 - 新しい macOS を Mac 以外の PC で動かすことは、Apple の使用許諾で認められていないので、このアプリではしません。
 - はじめて使うとき、カーネルを取り出すために Alpine Linux (aarch64 virt、約 90MB) を取ってきます (SHA-256 で照合)。

■ スマホとつなぐ (USB)
スマホの Bionic Runner (Android 版 2.15 以降) と USB ケーブルでつなぎます。
 - スマホの画面をパソコンに出す: スマホのアプリを、パソコンの大きな画面とマウス・キーボードで使えます
   (クリック = タップ、ドラッグ = スワイプ、右クリック = 戻る、ホイール = スクロール、キーボード = 文字)。
   スマホでは、ユーザー補助の「Bionic Runner 自動操作」をオンにしてください (操作に使います)。
   パスワードの欄に打つときは、スマホのキーボードを「Bionic Runner のキーボード」にしてください。
 - パソコンの画面をスマホに出す: スマホからこのパソコンを操作できます (始める前に、パソコンで確かめます。
   動いているあいだは画面の右上に赤い「スマホから操作されています」が出て、「切る」でいつでも止められます)。
つなぎ方: スマホの USB デバッグをオンにし、「スマホとつなぐ」のタブで「adb を入れる」(Google の配布元から取ってきて
SHA-256 で照合) →スマホで「パソコンとつなぐ」のボタンを押す →ここで「つなぐ」。
USB デバッグを許可したパソコンからしかつなげません。画面と打った文字はインターネットに送らず、保存もしません。

■ データの場所
%LOCALAPPDATA%\BionicRunnerPC (仮想マシン・取ってきたもの・アプリが入れた QEMU)

■ 中に入っているもの
 - Eclipse Temurin 21 (Java。jre フォルダ。GPLv2 + Classpath Exception。jre\legal を参照)
 - brinput.exe (スマホから打った文字を Windows に入れる小さなプログラム)
 - machorun (Mac のプログラムのローダー。LLVM の libc++・libc++abi・libunwind (Apache-2.0 with LLVM Exception) を含む)
QEMU (GPLv2) と adb (Google の Android SDK Platform-Tools) は入れていません。それぞれのボタンで、配布元から取ってきます。
