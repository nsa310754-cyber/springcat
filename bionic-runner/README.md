# Bionic Runner

Android (bionic libc) 向けにビルドされた ELF 実行ファイルを root 権限で実行し、
APK もインストールできるアプリ。

ビルド済み APK: `dist/BionicRunner-2.25.0.apk.part0`・`.part1`・`.part2` (すべての CPU 用が入ったもの。147MB あり GitHub の上限を超えるので 3 つに分けてある。つなげ方は [`dist/BionicRunner-2.25.0.README.txt`](dist/BionicRunner-2.25.0.README.txt))

PC 版 (Windows x64): [`../bionic-runner-pc`](../bionic-runner-pc) (`dist/BionicRunnerPC-1.1.0-windows-x64.zip`)。QEMU でほかの CPU の Windows (ARM64)・いろいろな CPU の Linux を動かし、Mac (Apple シリコン) のコマンドのプログラムを ARM64 の小さな仮想マシンの中の machorun (bionic を静的にリンクしたもの) で動かす。1.1 からは「スマホとつなぐ」(下の 2.15) にも対応。使い方は [`README.txt`](../bionic-runner-pc/README.txt)

## 最近の主な追加 (1.35〜2.25)

| 版 | 内容 |
| --- | --- |
| 2.25 | 設定の「擬似 root」に「擬似 root を許可するアプリ」を追加 (root 管理アプリの su の許可と同じ考え)。アプリを選んで追加・外すことができる。許可したアプリは、アクション `site.springcat.bionicrunner.action.PSEUDO_SU` (extra `command`) を startActivityForResult で呼ぶと、Bionic Runner の擬似 root (psu と同じ) でコマンドを動かし、`output` と `exit_code` を受け取れる。許可していないアプリからは、コマンドを見せて「許可 / 今回だけ許可 / 拒否」を聞く。呼んだアプリは getCallingPackage で確かめる。本物の Android のファイルは変わらない |
| 2.24 | 擬似 root を直した。設定の「システム」の一番上に「擬似 root (root が無い端末用)」を置いた (前は安全の項目の中にあって見つけにくかった)。オンにすると、内部ストレージ (ファイルアプリから見える場所) に root フォルダを作り、擬似 root の写し (root/Androidsysfile) と Linux のフォルダ (bin・etc・home・usr など) を入れる (「全ファイルへのアクセス」が無ければアプリの中)。エクスプローラー: root が無くて中を見られないフォルダ (/data など) も擬似 root なら空のフォルダとして開けるようにし、このアプリ自身の領域 (/data/user/0/…) までたどれるよう名前を足した。「擬似 root: オン/オフ」「内部の root」のボタンを追加。root モードのコマンドプロンプトで cd /root・cd /root/Androidsysfile/… が効かなかったのを直した。sudo で su が無いときに擬似 root の案内を出す |
| 2.23 | エクスプローラーの一番上 (/) は、アプリの領域 (root) と opt (と Linux のフォルダ一式) だけにし、Android のシステムのファイルは `/root/Androidsysfile` の中に見せる (Windows の C:\\Windows のように)。コマンドプロンプト (`/root/Androidsysfile/…` → 本当の場所) と Linux 環境の中でも同じ場所に見える。設定に「擬似 root」を追加 (許可を聞いてからオン)。オンにすると、アプリが変えられない場所 (システム・ほかのアプリの領域) への書き込みは、アプリの中の専用領域 (files/pseudoroot) の同じ場所に写しとして入り、このアプリの中だけで本物の代わりに見える。本物の Android のファイルは変えない。一覧は本物と写しを合わせて見せ (写しは 🛡)、写しを消すと本物に戻る。専用領域そのものは削除できない (エクスプローラー・rm -rf とも)。このアプリ自身の領域は本当に書き換わる。`sudo`・`asroot` は su が無ければ擬似 root (proot で uid 0 に見せ、すべての場所の書き込みを専用領域へ) で動かす。`psu [コマンド]` で、root があっても擬似 root を使える |
| 2.22 | コマンド `prun [-l\|-a] プログラム [引数]` を追加。どんなプログラムでも、手で proot (root 不要) を通して動かせる。`-l` は Linux 環境 (Alpine) の中、`-a` は amd64 の Linux 環境の中 (QEMU)。端末の場所 (/data・/storage・/system) と今いるフォルダは中でも同じ。root のシェルからはアプリの権限に戻して動かす。`help` にも載せた |
| 2.21 | root が無くても、ELF を proot (同梱) を通して動かす。静的リンクの ELF (前は root のシェルでしか起動できなかった) は Linux 環境が無くても動く。同梱の glibc 以外のローダ (musl など) を使うものは、Linux 環境の中にそのローダがあれば、その中で動かす (/data・/storage・/system は同じ場所で見える)。PC 用 (x86_64) で amd64 の Linux 環境の中にローダがあるものは、QEMU を通してその中で動かす。登録したもの・圧縮ファイルから入れたもの・デスクトップの窓・`./プログラム` と打ったとき (brpath) のどれでも同じ。前の版で登録した静的リンクの ELF もそのまま動く |
| 2.20 | APK の検査のリスクのスコアに、端末管理 (admin) と root のリスクを足した。端末管理: 受け手 (receiver) に付く BIND_DEVICE_ADMIN を見つけるようにし (前は見落としていた)、device_admin の XML の求める力 (データの消去 wipe-data +20・ロックのパスワードの変更 reset-password +20・すぐにロック・カメラを止める など)、端末の持ち主 (Device Owner) +20、MANAGE_DEVICE_POLICY_… +15、端末管理 + ユーザー補助 +10 を数える。root: dex・.so・スクリプトの中の記述を探し、root を取る攻撃 (Dirty COW・Dirty Pipe などの脆弱性の名前) +50、su でコマンドを動かす (libsu・RootTools・`su -c`) +30、システムの領域の remount +20、ACCESS_SUPERUSER +20、root の有無を調べるだけ (銀行アプリなどにもある) +5 |
| 2.19 | 赤いスマートスクリーンを追加した: APK のリスクのスコアが 80 点以上なら、青いスマートスクリーンの代わりに赤い画面「このアプリは、保護のためにブロックされました」で止める。Windows の赤い SmartScreen のように、ふだんは「インストールしない」しか出さず、「詳細情報」を開いたときだけ「Bionic Runner のマルウェア警告を無視してインストールする」が出る (押すともう一度確かめる)。許可は覚えないので、同じ APK でも毎回出る |
| 2.18 | 「localStorage の管理」を追加した (デスクトップのアイコン「LS」)。HTML・JavaScript のファイル (ゲームなど) と FApp ごとの localStorage を、キーの一覧で見る・探す・値を直す・消す・すべて消す・JSON に書き出す・読み込むことができる。ファイルから開いたページはみんなで 1 つの localStorage を使うので、ページの補助スクリプトが、そのページが書いた・消したキーの名前だけを記録し (値は記録しない)、「このゲームを初期化」でそのゲームの保存だけを消せる (同じ名前のキーをほかのゲームも使っていれば知らせる)。ゲームモードの画面にも「⟲ 初期化」ボタンを付けた (ゲームを閉じてから消し、始めから動かす) |
| 2.17 | 「64bit に翻訳して入れる (試験中)」を追加した: 32bit の ARM の部品 (lib/armeabi-v7a/*.so) しか無いアプリを、64bit 専用の端末に入れるときに選べる (「APK をインストール」の「64bit 用に直す」)。部品の命令を前もってすべて arm64 の命令に翻訳し (`native/br32`、自作。翻訳の道具 libbr32conv.so)、翻訳した部品と実行の仕組み (libbr32rt.so: 下の 4GB に 32bit の部品を置き、libc・pthread・JNI・OpenGL ES などの呼び出しを 64bit の本物へつなぐ) を入れた APK を作り、署名し直して入れる。Java から呼ばれる関数の引数の形は、dex の native のメソッドから調べる。NEON のよく使う命令もそのまま翻訳する。システムは書き換えない (root も要らない)。制限: シグナルの処理・OpenSL ES・AAudio・NativeActivity だけのアプリ・Vulkan は使えない、OpenGL ES は一部だけ。試験中 |
| 2.16 | 「マルウェア解析」(デスクトップのアイコン・仮想マシンの画面) を追加した: Linux のプログラム (検体) を、ネットワークをつながない使い捨ての Alpine Linux の仮想マシンの中で動かし、記録する。中の brlab (`native/brlab.c`、自作) が「偽のインターネット」を作る: すべての IP アドレスを仮想マシン自身にし、DNS はどの名前にも偽の住所を返し、HTTP は 200 のダミー (プログラムを求められたら何もしないダミー)、HTTPS は行き先の名前ごとに偽の認証局 (仮想マシンの中だけで信頼) の証明書で答え、FTP・SMTP・POP3・IMAP・IRC・SSH・Telnet にはそれらしい返事、ほかの番号はつながったまま受け取る。システムコールの見張り (ptrace) で、どの宛先への接続も偽のインターネットへ回す。C2 の疑い (一定の間隔のくり返し・IP への直接の接続・DGA のような名前・DNS トンネル・よく悪用される番号・IRC ボット・エンコードした送信・指令によくある場所) を記録し、成功したふりをして検体が止まらないようにする。ほかに、プロセス・ファイル (永続化の場所に印)・execve などを記録し、デバッガの検出 (ptrace)・長い sleep・再起動・モジュールの読み込みは成功したふりでかわす。最後にまとめ (名前・つないだ先・作ったファイルの SHA-256・怪しい動き・点数の目安) を出す。記録は virtconsole で端末の `malware-lab/日時_名前/log.txt` に保存し、画面の「これまでの結果」から見られる。作ったファイルの持ち帰り (tar、既定はしない)・root で動かす・終わったあと中に残る も選べる |
| 2.15 | 「パソコンとつなぐ」(デスクトップのアイコン) を追加した: USB ケーブル + USB デバッグ (adb) で Bionic Runner PC 1.1 とつなぐ。「スマホの画面をパソコンに出す」は、画面の録画 (MediaProjection、毎回 Android が確かめる) を JPEG で送り、パソコンのマウス (クリック = タップ、ドラッグ = スワイプ、右クリック = 戻る、ホイール = スクロール) とキーボードの操作を、ユーザー補助と Bionic Runner のキーボード (パスワードの欄にも入る) で行う。「パソコンの画面をスマホに出す」は、パソコンを指で操作する (長押しで右クリック、指 2 本で拡大、Ctrl・Alt・Win も)。つなげるのは adb (シェルの権限) からだけで、ほかのアプリやネットワークからはつなげない。画面と打った文字は保存も記録もしない |
| 2.14 | `linux`・`amd64` が起動しなかったのを直した: アプリの場所 (`/data/app/~~…==/`) に「=」があるため、`env -u LD_PRELOAD …/libproot.so` の `env` が、proot の場所を変数の代入と読んでいた。`env` を使わず、サブシェルの中で `unset LD_PRELOAD` と `export` をしてから `exec` で起動する (終了コードはそのまま返る)。同じ形だった `mkexe run` の SPR32 (sprvm32) と、`top` の開き直しも直した |
| 2.13 | 補助ライブラリ libbrpath.so (`/root`・`/opt`・Linux のフォルダ一式を見せるもの) の繰り返しを直した: 「Linux のフォルダ一式」がオンのとき、`/usr`・`/etc` などを調べると、bionic の `access` が中で呼ぶ `faccessat` も差し替えていたため、同じ処理を何度も繰り返してスタックがあふれていた (`top` の Segmentation fault などの原因)。調べている間はスレッドごとの印を付けて書き換えないようにした。あわせて、libc の準備より前に呼ばれると環境変数を読めず、ずっと何もしないままになることがあったのを直した。全 CPU 版 (libbrpath32.so も) を作り直した |
| 2.12 | コマンドプロンプトの `top` が落ちたとき (Segmentation fault など) に、自動で開き直す。まず補助ライブラリ (libbrpath.so) を外して Android の top をもう一度、それでも落ちたらアプリ同梱の BusyBox の top で開く。どれで動いたかを表示する |
| 2.11 | 「AI に作らせる」に **Mach-O** (Mac・Apple シリコンのコマンドのプログラム) を追加。AI に `zig cc -target aarch64-macos` でビルドしてもらい、自作のローダーで動かす。届いたものの CPU・種類・入っていない部品を確かめる。ローダーを直した: zig c++ で作った C++ の例外が止まっていた (Android の libc の古い `_Unwind_SetGR` が見つかっていた)、地域の設定付きの関数 (`…_l`)・`newlocale`・`dlsym` などを追加、Mac の `long double` (8 バイト) の `%Lf`・`strtold` が違う数になっていたのを直した |
| 2.10 | 「AI に作らせる」の種類に **Self (SPR64)**・**Self32 (SPR32)**・**HTML** (ゲームモードのページ。`<localbase>` で近くの人と遊ぶものも)・**拡張 HTML (.bhtml)** を追加。Self は AI から C のソースをもらい、この端末で `mkexe -t spr64` で作る。HTML・拡張 HTML は `ai/名前/` に置いてゲームモードで開く。指示には、ゲームモードのボタン・保存・`<localbase>` の pass と rule・大きな数の道具などを書く。届いた SPR64・SPR32 の実行ファイルも見分ける |
| 2.09 | `<localbase>` の `rule {…}` の書き方を決めた (Firebase のルールに似た独自の小さな言語)。名前ごとの欄 (`chat { … }`・`game.* { … }`・`* { … }`) に `allow:` `deny:` `limit: 回数 / 秒数` `size:` を書く。式は `data` `name` `from` `now`・比べる・計算・`is string` などの型・`in`・`.length` `.contains()` など。書き方の誤りがあれば何も受け取らない。説明は `samples/localbase/RULE.md` |
| 2.08 | HTML に独自のタグ `<localbase>` (`pass:` と `rule {}`) を追加。近くの端末同士が、テザリング (同じローカルネットワーク) だけで直接やり取りできる (サーバー無し・UDP で探して TCP でつなぐ・受け取った側が合言葉と rule で判定・モバイル回線側からは受け付けない)。JavaScript から `localbase.send` / `on` / `onPeer`。`pass: input` で開いたときに合言葉を入れる。確認用のページは `samples/localbase` |
| 2.07 | 追加機能に PowerShell 7.6.11 (Microsoft の Linux 版) を追加。コマンドプロンプトで `pwsh` / `powershell`。アプリの glibc の上で動き、C: (= `/root/Windows`)・D: のドライブも使える。Wine の中の `powershell.exe`・`pwsh.exe` も、この PowerShell を呼ぶものに置き換える (引数の C:\… は直して渡し、終了コードも返す)。打った命令の履歴は保存せず、テレメトリも止める |
| 2.06 | 「AI に作らせる」の作るものを「▼作りたい種類を選ぶ」の一覧から選ぶ形にした。mini Swift (swiftrun) を WebAssembly (WASI) にもビルドできるようにした (ブラウザで動かせる) |
| 2.05 | 作業領域に Windows と Mac の標準のフォルダを追加。`/root/Windows` が Wine の C: ドライブになり (C:\download に保存すると `/root/Windows/download` に入る。前の版の C: の中身は 1 回だけ自動で移す)、`/root/Mac` は Mac のプログラムから `/Applications`・`/Users` などに見える (ホームは `/Users/user`)。標準のフォルダそのものと Windows 本体の場所は、エクスプローラーから消したり名前を変えたりできない |
| 2.04 | 追加機能に「Swift 6.4.4 (本物・swift.org)」を追加。swift.org の公式の Linux 版を、アプリ同梱の glibc の上で動かす (64bit の ARM の端末だけ。ダウンロード約 1.1GB・入れたあと約 450MB・すべて SHA-256 で照合)。入れると `swift ファイル.swift` が本物で動く (Foundation・Codable なども可)。内蔵の小さな Swift は `swiftrun` で使える |
| 2.03 | プログラム言語に Swift を追加 (`.swift` をそのまま実行・ゲームモードも可)。自作の小さな処理系 (native/swiftrun) で、struct・class・enum・protocol・クロージャ・エラー処理など Swift の一部の書き方が動く。シェルでは `swift ファイル.swift` |
| 2.02 | Mac のプログラムで Objective-C・Foundation・GCD・AppKit の一部が使えるように (すべて自作)。NSWindow・NSView (drawRect:)・NSButton・NSTextField・NSSlider・NSAlert・NSColor・NSBezierPath・NSImage・NSTimer など。窓はアプリの画面に出て、タッチとキーで操作できる。nib・storyboard・Swift は不可 |
| 2.01 | Mac のプログラムの部品をさらに追加: CoreText (端末のフォントで文字を描く・並べる・折り返す。日本語の禁則も)、ImageIO (PNG・JPEG・GIF・BMP・TIFF の読み書きを自作。WebP・HEIC は Android 11 から読むだけ)、CGPath、CoreFoundation の文字列・配列・辞書・URL など。図形の縁をなめらかにした |
| 2.00 | Mac のプログラムの部品を追加: C++ (libc++.1.dylib を Mac と同じ形で作り直して入れた・例外・thread_local も可)、Security (乱数) と CommonCrypto (MD5・SHA・HMAC)、CoreGraphics の一部 (図形の計算・画面の大きさ・画像に描く)、CoreFoundation の一部、zlib、シグナル・posix_spawn など。本物の jsonnet・astyle・ninja が動くのを確かめた |
| 1.99 | Mac (Apple シリコン・arm64) の実行ファイル (Mach-O) を、自作のローダー (libmachorun.so) で本当に動かす。Mac の libSystem の関数を Android の同じ働きの関数につなぐ (コマンドのプログラムだけ。画面のアプリ・Intel Mac 用は不可)。コマンド `macho`。本物の .app の中身が arm64 のコマンドのプログラムなら、FApp に変換して動かす |
| 1.98 | DOSBox と古い Mac を、X11 (Xサーバー) から分けて、それぞれ専用の画面サーバーにした。「Mc サーバー」は QEMU 自身の画面サーバー (VNC) で Mac の画面 (1024x768) をそのまま映す (X は使わない。「CD から起動」で ISO を選べる)。「DsBx サーバー」は DOSBox だけを映す専用の Xvnc (800x600、窓の枠なし。「プログラムを開く」で .com・.exe を選べる)。DOSBox Staging が最初から有効にしていたネットワーク (NE2000) を切った。TigerVNC の Xvnc には GLX が無く DOSBox が止まっていたので、EGL を使うようにした |
| 1.97 | 「AI に作らせる」に MS-DOS のプログラム (.com) を追加。DOSBox で動かす。AI がファイルを作れないときは、アセンブリ (NASM) のソースから、この端末の Linux の環境の nasm で作れる (nasm は初めてのときに自動で入れる) |
| 1.96 | Mac に似せた独自のアプリ「FApp」(.fapp) を追加。専用の画面 (メニューバー・窓・Dock) で動く。中身は HTML か、Swift などで作った実行ファイル (窓の中の文字端末で動く。ゲームモードと同じく色・カーソル移動が使える)。インターネットにはつながらない。「AI に作らせる」に FApp と FApp (Swift) を追加。Mac のアプリ → FApp の変換 (Electron で作ったアプリだけ。ふつうの Mac のアプリは中身が Mac の CPU の命令なので変換できず、わけを知らせる) |
| 1.95 | QEMU を全部、追加機能から入れる形にした (「よく使う CPU」「Termux に無い CPU」「仮想マシンのエンジン」の 3 つ。アプリの中に圧縮して持ち、入れたときだけ広げる。使わない人は約 150MB の場所が空く)。仮想マシン・x86_64 の Linux 環境は、要るときに自動で入れる。Linux の追加機能に「古い Mac (PowerMac G4)」を追加 (QEMU で PowerPC の Mac をまるごと真似る。Mac OS 9・Mac OS X 10.4 などの CD は自分で用意。ネットワークなし) |
| 1.94 | 追加機能の「CPU エミュレータ」に「Termux に無い CPU (18 種類)」を追加: ppc64le・LoongArch64・s390x・SPARC (32bit・v8plus・64bit)・Alpha・HP PA-RISC・SuperH (SH-4)・MicroBlaze・OpenRISC・Xtensa・Hexagon・ビッグエンディアンの ARM。QEMU 11.1.4 を自分でビルド (native/build-qemu-extra.sh) し、アプリの中に圧縮して持ち、入れたときだけ広げる。DOSBox を直した (Alpine 3.25 に「dosbox」が無くなったので DOSBox Staging を入れ、アプリの X11 の画面で動く設定で起動する) |
| 1.93 | 32bit の部品 (lib/armeabi-v7a など) しか無い APK を、64bit 専用の端末に入れられるようにした (APK のインストールの「64bit 用に直す」)。部品を外し、この端末の鍵で署名し直して (v2) 入れる。アプリのコードが部品を使っていそうかも調べて知らせる (部品は CPU の命令なので変換はできず、使うアプリは動かない)。直したものは Download に「…-64bit.apk」で残す。分割 APK のまとめでは、端末に合う CPU の分割だけを入れる |
| 1.92 | 追加機能の「CPU エミュレータ」に「32bit のアプリ (APK) を入れられるか」を追加。小さな 32bit のプログラム (native/arm32check.S) を実際に動かし、CPU のコアの種類・32bit のローダと libc・zygote も見て、そのまま入れられるか・ブートローダーを解除して ROM を入れれば可能になりうるか・CPU に 32bit の命令が無いので不可能か、を表示する (システムは書き換えない) |
| 1.91 | 追加機能に「CPU エミュレータ」を追加。CPU ごと (arm64・32bit の ARM・x86_64・x86・RISC-V・PowerPC・m68k) に、この端末でそのまま動くか・同梱か・ダウンロードできるかを表示し、同梱していない端末 (x86_64 の端末など) では、その端末用の QEMU を Termux の配布元からダウンロードして入れられる (一覧の SHA-256 で照合、要るライブラリだけ残す)。Box64・MIPS・SPR64/SPR32 の状態も表示 |
| 1.90 | 独自の CPU の 32bit 版「SPR32」を追加。`mkexe -t spr32 hello.c` で `.Self32` を作り、`./hello.Self32` で動かせる。呼び出し規約は 32bit の ARM の Android (armeabi-v7a) と同じで、端末の 32bit の bionic を呼ぶ (32bit のプログラムを動かせる端末だけ)。SPR64 も `stdatomic.h` (`__atomic_*`) がスレッドで正しく動くようにした。Android 7・8 で同梱のプログラムが毎回出していた `unsupported flags DT_FLAGS_1` の警告を消した。説明は native/spr/SPR32.md |
| 1.89 | 設定を「破損の恐れがあるコードは禁止する」に広げた (はじめからオン)。コマンドプロンプトに打った・貼り付けた行が、フォーク爆弾 (`:(){ :|:& };:` など)・ストレージへの直接書き込み (`dd of=/dev/block/…`)・フォーマット・パーティションの書き換え・`rm -rf /` や `chmod -R 777 /`・`kill -9 -1`・`/proc/sysrq-trigger`・端末の初期化・Android に欠かせないアプリの削除・ストレージを使い切る書き込みなら、実行せずに止める。root の `rm -rf` も引き続き止める。オフにするには 10 秒待つ |
| 1.88 | 設定の「セキュリティ」に「root のシェルで rm -rf を禁止する」を追加 (はじめからオン)。root で動いているとき (root のシェル・sudo・asroot) に、-rf・-fr・-r -f・--recursive --force などの rm (busybox rm・del・erase も) を止める。オフにするには確認画面で 10 秒待つ。mkexe の bionic 用ヘッダの補いに NAN・INFINITY・isnan などを追加 |
| 1.87 | 独自の CPU「SPR64」を追加。`mkexe -t spr64 hello.c` で SPR64 用の実行ファイル (`.Self`) を作り、`./hello.Self` で動かせる。命令の形と ELF の印は独自、呼び出し規約は arm64 と同じなので、中から端末の bionic をそのまま呼ぶ (glibc では動かない)。C だけ。説明は native/spr/SPR64.md |
| 1.86 | **MIPS のエミュレータを追加** (32bit・64bit・n32 の、ビッグ・リトルエンディアンの 6 つ)。Termux に無いので、QEMU 11.1.4 のソースに Termux の Android 向けの手直しを当てて NDK でビルドした (`native/build-qemu-mips.sh`)。静的リンクの MIPS のプログラムを「実行ファイル」で登録すると動く |
| 1.85 | **`./` で動かせないときに黙って「Permission denied」になっていたのを直した**: 実行の権限が無ければ「chmod +x で付けて」と出す。内部ストレージ・SD カード (chmod +x が効かず、Android が中のプログラムを実行させない) のプログラムは、権限が無くても、アプリの中 (cache/exec) に写してから動かす |
| 1.84 | **エクスプローラーで、Linux のフォルダ一式の中にファイル・フォルダを作れるように**: Android に本物がある /etc・/bin・/tmp・/mnt なども、本物の中身と一式の中身 (files/fhs) を合わせて見せ、新しく作るもの・貼り付けるものは一式の側に入る (コマンドプロンプトの重ね合わせと同じ)。本物のファイルは今までどおり閲覧のみ |
| 1.83 | **`./` での実行を広げた**: 静的リンクのプログラムは proot (lib/ にあるので実行できる) に読み込ませる。musl (Alpine など) 用は Linux 環境の musl を使って proot で動かす (/data・/storage・/system はそのままの場所)。動かせないとき (別の CPU 用・glibc の準備中・Linux 環境が無い) は、理由と直し方を 1 行出す (`nohup ./xm` の「No such file or directory」だけで分からなかったのを直した) |
| 1.82 | **`./a.out`・`./run.sh` で直接実行できるように**: Android 10 からアプリの作業領域のファイルは直接 exec できないので、`libbrpath.so` の execve が断られたときに中身を見て動かし直す (bionic の ELF は /system/bin/linker64、glibc 用は同梱の libbrld.so、`#!` は処理系、`#!` の無いテキストは sh)。chmod +x が要るのは Linux と同じ。**エクスプローラーの一番上に「Linux のフォルダ一式」(/usr・/home・/var など、Android に無いもの) も出す**ようにした |
| 1.81 | **追加機能「Linux のフォルダ一式」** (`LinuxFhs`): /usr・/usr/bin・/usr/local・/home・/etc・/var・/tmp・/srv・/media・/run などと、/etc/os-release・passwd・group・resolv.conf・証明書を一斉に追加 (files/fhs、ダウンロードなし)。`libbrpath.so` が重ね合わせで見せる (Android に本物があればそちら)。/usr/bin に Android・同梱・BusyBox のコマンドのリンク (/bin・/sbin も同じ)。`#!/bin/bash`・`#!/usr/bin/env python3` のスクリプトも動く (execve で #! の処理系を直す)。bionic・glibc・Box64・QEMU から使える。QEMU で `ls /` が -L の中身だけになっていたのも直した |
| 1.80 | **/root と /opt をプログラムからも使えるように** (`LinuxPaths`・`native/brpath.c`): コマンドプロンプト (シェル自身の cd・`>` も)、Android 用 (bionic)・glibc 用・Box64 のプログラムは補助ライブラリ `libbrpath.so` (LD_PRELOAD) が場所を書き換える。CPU エミュレータ (QEMU) は `-L files/emu-root` で同じ場所を見せる。`pwd` も `/root/…` と出る。静的リンク (busybox など)・Go のプログラム・Wine・Linux 環境の中には効かない。設定 →「/root と /opt (Linux の場所)」でオフにできる |
| 1.79 | **エクスプローラーの一番上 (/) に `/root` と `/opt` を追加** (Linux に近づけるため)。`/root` はアプリの作業領域 (コマンドプロンプトの HOME)、`/opt` はアプリの中の `files/opt`。中に入ると、場所も `/root/…`・`/opt/…` と表示する |
| 1.78 | **ソースコードの復元を修正**: メモリの実行を禁じた端末で、jadx (Java) が `grsecurity/PaX` のエラーで止まるのを直した (補助ライブラリ libbrwx.so と java の包み) |
| 1.77 | **拡張 HTML・JS・JSX (とても大きな数)**: 追加機能の「プログラミング言語」に追加。`.bhtml`・`.bjs`・`.bjsx` では `1e200 * 1e200` が `1e+400` になる (Infinity にならない)。`bigFormat`・`big.cost`・`big.buyMax` などクリッカー・放置ゲーム向けの道具付き。ふつうの `.jsx` も動くようにした。ゲームモードでファイルの選択とダウンロードができるようにした |
| 1.76 | **rundll32**: `rundll32 ファイル.dll,関数名` で Windows の DLL の関数を呼べる (Wine に付いている rundll32.exe を使う。32bit の DLL は追加機能の 32bit 用の部品で動く) |
| 1.75 | **/tmp の実行禁止 (noexec)**: 設定 → システムでオンにすると、Linux 環境の /tmp を noexec・nosuid・nodev にする (root があれば tmpfs をマウント。無ければ /tmp を使えなくする)。権限の制限を外したアプリも /tmp の中は実行できず、マウントも変えられない |
| 1.74 | **wget・busybox を同梱**: GNU wget 1.25 (OpenSSL 3.5 で証明書を確かめる) と BusyBox 1.38 (`busybox vi` など 380 のコマンド) をコマンドプロンプトとスクリプトから使える。証明書は端末の CA 証明書から作る (curl は前から同梱) |
| 1.73 | **AI に作らせる: 受け取ったものを確かめる・APK の署名し直し・直してもらう指示・例**: 開く前に形式・CPU・ページ・DLL・APK の設定を調べ、違えば AI に直してもらう指示を作る。AI の APK は端末の鍵で署名し直す (署名不要・作り直しても更新できる)。ソースが来たら端末の上で作れる。日本語の名前・EXE の道具・ビルドの終了コードなどを直した |
| 1.72 | **AI に作らせる: AI がファイルを直接作る**: 答えを貼る欄をなくした。AI が自分の環境でビルドした APK・Belf・Gelf・EXE を、「できたファイルを選ぶ」か「共有」で開く |
| 1.71 | **AI に作らせる: APK・Belf・Gelf・EXE**: 標準アプリになった。AI の答えを貼ると、この端末の上で APK (WebView・端末の鍵で署名)・Belf・Gelf (mkexe)・EXE (amd64 の環境の mingw-w64) を作る。ほかのアプリからも `aiprompt`・`aimake` で使える |
| 1.70 | **権限の制限**: 設定からだけ外せる強い権限。外したアプリは作業領域の外 (端末全体・隠しファイル) に触れ、コマンド・実行ファイルの実行 (root でも)・アプリのアンインストールができる |
| 1.69 | **作業領域へのアクセス**: Magisk のスーパーユーザーのように、ほかのアプリごとに作業領域 (files/home) の読み書きを許可する。許可したアプリはアプリの中から直接 作業領域に保存できる。見本のアプリ `samples/workspace-demo` |
| 1.68 | **通信量: 使い方に応じて 1 日の量を調整**: 「残りを日数で分け直す」か「使わなかった分をそのまま足す」(1 日の上限を 1 か月から決めるときだけ) |
| 1.67 | **通信量の設定**: SIM のデータ通信・Wi-Fi それぞれに 1 か月・1 日の上限 (1 日は「1 か月 ÷ 日数」にもできる)。超えたら root で止め、期間が変わったら戻す。例外のアプリは数えず、止めたあとも通信できる |
| 1.66 | **個別検査**: セキュリティから 1 つのファイルを選ぶ (または「共有」で渡す) と、10 個の検知の仕組みで調べ、エンジンごとに「検知あり (レベル 1〜5)」「安全」「検知不可」を出す (VirusTotal のような一覧。端末の中だけで調べ、API キーも使わない) |
| 1.65 | **APK のリスクのスコア**: APK を開く・インストールするたびに、権限・署名・中身の検査から 0〜100 の点と段階 (🟢 低い / 🟡 中くらい / 🟠 高い / 🔴 とても高い) を理由付きで出す。高くても危険とは限らない目安 |
| 1.64 | **バッテリー最適化モードを強く**: タスク マネージャーの登録をすべて解除・登録不可、ダウンロード不可 (追加機能など)、X11・仮想マシンはネットワーク無し、ウイルス対策はリアルタイム保護とクイックだけ |
| 1.63 | **バッテリー最適化モード** (設定 → システム): 常駐・root の見張りを止め、自動の更新と画面の更新をゆっくりにして電池を長持ちさせる |
| 1.62 | **スクリプトのアンインストールで片付け**: 「スクリプト uninstall」がある物は、登録を消す前にそれを動かす (画面翻訳ならユーザー補助から消えて止まる) |
| 1.61 | **スクリプトの停止**: 「スクリプト stop」で止める形のスクリプト (画面翻訳など) を、アイコンの長押しの「⏹ 停止」やタスク マネージャーから止める |
| 1.60 | **amd64 (x86_64) の Linux 環境** (追加機能): PC 用の Alpine Linux を別に入れ、QEMU で動かす。コマンドプロンプトで `amd64` と打つと中に入る |
| 1.59 | **タスク マネージャーの一時停止**: 止めている間に開いたアプリはタスク マネージャーに残らず、窓を閉じると終わる (前の動き) |
| 1.58 | **「Bionic Runner の使い方」**: 黄色いネコが本物の画面の上で案内し、実際にタップしたりキーボードで打ったりして覚える。アプリのアイコンにもネコを小さく入れた |
| 1.57 | **端末のふつうのアプリもタスク マネージャーで (root)**: 動いているアプリの一覧・切り替え・タスクの終了。「止めない」にしたアプリは、□ で裏に回したりスリープしたりしても Android に一時停止されない |
| 1.56 | **ソースコードの復元 (逆コンパイル)**: APK・dex・jar → Java (jadx)、.NET の exe・dll → C# (ILSpy)、ネイティブの exe・ELF・.so → C に近い形 (radare2)。道具は Linux の追加機能から入れ、保存先のフォルダを選べる |
| 1.55 | **パソコンのように、いくつも同時に動かせる**: 登録したプログラムは 1 つずつ別の窓 (タスク) で動き、窓を閉じたり □ で切り替え・一覧から消したりしても止まらない。デスクトップの「▤ タスク」(タスク マネージャー) で切り替えと「タスクの終了」 |
| 1.54 | **Android の実行の形を直接開く**: dex (と dex の入った jar) を ART で実行、.so を読み込んで関数を呼ぶ、分割 APK のまとめ (.apks・.xapk・.apkm) をまとめてインストール |
| 1.53 | **管理者として実行**: ホーム画面のアイコンの長押しから、確認 (Windows のユーザーアカウント制御のような画面) のあと root で実行 |
| 1.52 | エクスプローラーで、見えない制御文字を 1 文字の記号 (␀ ␛ ␡ など) で表示する切り替え (例: ELF の先頭が「␡ELF」) |
| 1.51 | **「実行ファイル」で開ける形式を追加**: Linux のパッケージ (.deb・.rpm・AppImage)、Windows の .msi・.bat・.cmd・.vbs・.reg、MS-DOS のプログラム (.com・16bit の .exe)、Linux 環境の言語のソース (Ruby・Perl・PHP・C・C++・Rust・Java・.jar など 25 種類) |
| 1.50 | **Linux の追加機能のプログラミング言語を 39 に** (34 を追加): Rust・.NET (C#・F#)・Ruby・PHP・Perl・Lua・TypeScript・Deno・Zig・Nim・Haskell・OCaml・Elixir・Gleam・Lisp・Scheme・R など。一覧の「プログラミング言語」の見出しの下にまとめ、使い方の例も出す |
| 1.49 | **専用キーボードのローマ字入力**: ローマ字 → ひらがな、Space で漢字・カタカナに変換 (SKK 辞書・約 17 万語。打った言葉は覚えない) |
| 1.48 | **Linux・BSD の公式の ISO のカタログ**: Alpine・Debian・Ubuntu (デスクトップ / サーバー)・Fedora Workstation・Kali・AlmaLinux・FreeBSD の ARM64 版を、選ぶだけで取ってきて照合し、マシンも作る |
| 1.47 | **ARM64 の ISO を動かす仮想マシン**: Windows 11 のほか、Linux・BSD など UEFI で起動できる ARM64 の ISO も。マシンを何台でも作れる。ISO の中に ARM64 用の起動ファイルがあるか確かめる |
| 1.46 | 仮想マシンへファイルを送る (読み取り専用の USB ドライブ)。仮想マシンのインターネット (名前解決の修正・Windows のドライバをまとめて入れるコマンド) |
| 1.45 | **Windows 11 (ARM64) の仮想マシン** (KVM・root。UEFI・NVMe の 64GB の qcow2・VNC の画面・要件の確認を外す設定ファイル)。Pixel 8a でインストールの画面まで進んだ |
| 1.44 | **KVM の診断**: CPU のコアの種類を調べて固定し、保護モードの KVM (pKVM) の制限を調整役 (`libbrkvmshim.so`) で避ける。Alpine が KVM で約 3〜8 秒で起動 |
| 1.43 | Wine: WebView2 Runtime を取り込む (Authenticode の署名を Microsoft のルート証明書まで確かめる。試験中) |
| 1.42 | リアルタイム保護の修正 (新しいファイルの検査・「動作を確かめる」) |
| 1.41 | Wine: .NET のプログラム (Wine Mono)・WebView2 の案内 |
| 1.40 | Wine: X サーバーを裏で起動し、ウィンドウが出たら画面を切り替える。ドライブ P:・E: |
| 1.39 | Windows Script File (.wsf) の実行・「実行ファイル」から APK をインストール (警告の画面付き) |
| 1.38 | Wine: 32bit の exe (試験中。Debian の libwine:i386 の DLL を新しい WoW64 で) |
| 1.37 | Wine: 日本語の表示 (Noto CJK・字体の置き換え・Shift_JIS の出力の変換) |
| 1.35〜1.36 | 圧縮ファイルの「すべて登録」(1 つのフォルダにまとめる)・ホーム画面の複数選択 |

## できること

- **パソコン風のホーム画面** — 端末のホームアプリに設定できるデスクトップ。登録した実行ファイルが
  アイコンとして並び、タップするとターミナルで実行される (長押しで引数付き実行・削除)。
  アイコンは長押ししたまま動かすと並べ替えられ、別のアイコンに重ねるとフォルダになる
  (フォルダにさらに重ねると中に入る)。フォルダはタップで開き、長押しで名前の変更・解除、
  中のアイコンの長押しで「フォルダから出す」。中身が 1 個になったフォルダは自動で解除される。
  並びとフォルダ分けは保存され、次に開いたときもそのまま。
  タスクバーの「☑ 選択」(またはフォルダの長押し →「複数選択」) で **複数選択** ができる。
  タップで選ぶ / 外し、下の帯の「すべて選択」「📁 フォルダにまとめる」「🗑 アンインストール」で
  まとめて操作する (選んだフォルダは中身ごと)。アンインストールは、登録したプログラムはそのまま削除、
  Android アプリは Android の確認画面を 1 つずつ出し、ショートカットはホーム画面から外す。
  組み込みの機能は消さない。「✕ やめる」か戻るボタンで選択を終える。
  - **ホーム画面の表示の切り替え** — タスクバーの「表示: …」で、並べるものを 4 つから選ぶ:
    「全部」(組み込みの機能・登録したプログラム・端末の Android アプリ・Chrome の「ホーム画面に追加」で
    置いたショートカット)、「APK・AAB・PWA のみ」(Android アプリとショートカット)、「bionic・glibc のみ」
    (登録した実行ファイル。ほかの CPU 用でエミュレータで動かすものも含む)、「その他のみ」(sh などの
    スクリプト・tar.gz などから展開したもの)。並びとフォルダ分けは表示ごとに別に覚える。
    組み込みの機能は「全部」のときだけ並ぶ (ほかの表示ではタスクバーから開く)。
  - **Chrome の「ホーム画面に追加」** — Bionic Runner をホームアプリにしていると、Chrome などがホーム画面に
    ショートカットを置くときに確認が出て、「追加」でホーム画面に並ぶ (Android 8 以降)。PWA を
    インストールしたもの (WebAPK) は Android アプリとして並ぶ。
  - **管理者として実行 (1.53.0〜)** — 登録したプログラムのアイコンを長押しして (フォルダの中のアイコンも)
    「管理者として実行」を選ぶと、Windows のユーザーアカウント制御のように「root で動くと端末のすべてのファイルや
    システムの設定を読み書きできる」ことを見せて確かめてから (引数も付けられる)、root (su) で実行する。
    コマンドプロンプトが root で動いていないとき (制限モードや、root を使わずに起動し直したとき) でも、そのプログラムだけ
    root で動かす (中身はコマンドプロンプトの `asroot`)。もう root で動いているときは、そう知らせてそのまま実行する。
    Windows のプログラム (Wine) は、安全のため root では動かさず、いつも通りアプリの権限で動かす
    (Wine の中では、もともと管理者 (Administrator) として動く)。
  - **アイコンの情報** — アイコンを長押しして (動かさずに) 離すと、アプリ情報が出る。
    種類 (APK / AAB から入れた分割 APK / PWA / ショートカット / bionic / glibc / 静的リンク /
    ほかの CPU 用 / スクリプトの言語 / 圧縮ファイルから展開)、版・大きさ・入手元・CPU・ローダなどの詳しい情報、
    セーブデータ (Android アプリは root で大きさの表示・Download へのバックアップ・消去。登録したプログラムは
    ~/.名前・~/.config/名前 などの保存場所の表示・バックアップ・消去・エクスプローラーで開く)、
    アンインストール (ショートカットは「ホーム画面から外す」)、その他 (実行・強制停止・APK の取り出し・
    Play ストア・ウイルス検査・アイコンの変更など)。
  元から入っている Android アプリは、タスクバーの「スタート」から検索して起動する
  (長押しでアプリ情報)。ホームアプリの切り替えはスタートメニュー下部の「ホームアプリの設定」から。

- **実行ファイルの実行** — ファイルを選ぶとヘッダを読み、bionic 動的リンク / 静的リンク /
  glibc 動的リンク / Windows の .exe / スクリプトを判定して表示。
  登録するとアプリ内の `bin` に置かれ、以後はコマンド名だけで呼び出せる。
- **圧縮ファイルの実行** — 「実行ファイル」から tar.gz (tgz)・tar・tar.xz・tar.bz2・zip を選ぶと、
  展開して中の実行ファイル (ELF とスクリプト) を探す。1 個ならそのまま、複数あれば選んで登録する。
  同梱のデータを読めるよう、展開した一式は `pkg/<登録名>` にまとめて置き、既定では
  そのフォルダの中で実行する (登録時のチェックで切り替え)。圧縮しただけの 1 個のファイル
  (`prog.gz` など) も、取り出して実行できる。検知は展開した全ファイルに対して行う。
  展開先の外へ書き出そうとする項目 (`../`、外を指すリンク) は取り出さない。
  複数あるときは、選ぶ画面のいちばん上の「★ すべて登録」で、中の実行ファイルを全部それぞれの
  コマンド名 (ファイル名。同じ名前は `-2` などを付ける) で登録できる。中身は 1 個目の登録名の
  `pkg/<登録名>` に 1 つだけ置き、ほかの登録名の `pkg/<登録名>/root` はそこへのリンクにして共有する。
  登録するだけで、全部を一度に起動はしない (補助のプログラムまで動いて重くなるため)。
  共有元の登録を消しても、中身は残りの登録へ引き継ぐので、ほかのコマンドは動き続ける。
  ホーム画面では、まとめて登録したアイコンを 1 つのフォルダ (名前は圧縮ファイルの名前) に入れる
  (表示の切り替えごとに、次に開いたときにまとめる)。1.35.0 で登録したものも、1 回だけまとめる。
  xz と bzip2 は端末の `xzcat` / `bzcat` を使うので、それが無い古い端末では展開できない。
  7z・rar・zstd には対応していない。root が無い場合、展開した中のスクリプトが同梱の別の
  プログラムを直接呼び出すものは動かない (Android がデータ領域のファイルの実行を禁じているため)。
- **アップデート** — 実行ファイルや圧縮ファイルを開いたとき、同じアプリがもう登録されていれば
  「アップデート」として扱い、同じ登録名で中身を置き換える (デスクトップでの位置やフォルダ、
  アイコンはそのまま)。名前が版の番号や CPU の種類で少し違っていても (`game-1.2.exe` と
  `game-1.3-arm64.exe` など) 同じアプリとして見つける。別のアプリとして残したいときは登録名を変える。
  中身がまったく同じなら置き換えず、登録済みのものをそのまま実行できる。
- **アイコン** — 登録したプログラムにアイコンがあれば、デスクトップに頭文字の代わりに表示する。
  圧縮ファイルから登録したときは、中のアイコンらしい画像 (`icon.png`・`.DirIcon`・`.desktop` の
  `Icon=` が指す画像・実行ファイルと同じ名前の画像・`.ico`) を使う。Windows のインストーラーや
  自己解凍形式の exe から登録したときは、exe に埋め込まれたアイコンを取り出す。
  デスクトップで長押し →「アイコンを変更」で好きな画像にもできる。
- **glibc 用プログラムの実行** — 一般の Linux 向け (glibc 動的リンク) の ELF も、同梱の
  glibc 2.41 + libstdc++ (GCC 14) で起動する。初回に端末の CPU 用の一式を展開する。
- **絵や音を出すプログラム (ゲーム)** — SDL2 を使う glibc 用プログラムは、ウィンドウの中身が
  アプリのゲーム画面に表示され、音が端末から出る。タッチはマウス操作、画面上のボタン
  (矢印・Z・X・Space・Enter・Esc) と画面キーボードはキー入力として届く。
- **32bit の ARM 用プログラム (armeabi / armeabi-v7a)** — 64bit 専用の端末 (対応 CPU が arm64-v8a
  だけの最近の機種) では OS が 32bit のプログラムを実行できないので、同梱の CPU エミュレータ
  (QEMU のユーザーモード `qemu-arm`。Termux の Android 用ビルド) を挟んで動かす。直接より遅い。
  動かせるのは静的リンクの ELF と、glibc を動的リンクした ELF (同梱の 32bit 用 glibc を使う)。
  32bit の Android 用 (bionic 動的リンク) は、端末に 32bit 版のシステムライブラリが無いので動かない
  (その旨を表示する)。エミュレータは `fetch-qemu.sh` で取得する (リポジトリには入れていない)。
- **PC 用 (x86_64) の Linux のプログラム** — ARM の端末でも、同梱の CPU エミュレータ
  (`qemu-x86_64`。32bit ARM 用と同じく Termux の Android 用ビルド) を挟んで動かす。
  動かせるのは静的リンクの ELF と、glibc を動的リンクした ELF (同梱の x86_64 用 glibc を使う)。
  x86_64 の Android 用 (bionic) は動かない。32bit の x86 (i386) 用には対応していない。
- **Box64 (x86_64 を速く動かす)** — x86_64 の Linux のプログラムは、Box64 (x86_64 の命令を ARM64 の命令に
  変換しながら動かす仕組み。MIT ライセンス) が入っていれば、QEMU より速い Box64 で動かす。下の Wine の
  土台でもある。
  - **入れ方**: ビルドの前に `./fetch-box64.sh` を実行する (Termux の termux-pacman の glibc 系の配布物
    `box64-glibc` の arm64 版を取る)。版は動作を確かめたもの (0.4.4-0) に固定してあり、スクリプトに書いた
    SHA-256 で照合する (ビルドする日によって中身が変わらないように)。`BOX64_LATEST=1 ./fetch-box64.sh` で、
    配布元の一覧からその時点の最新版を取る (一覧の SHA-256 で照合)。取った版は `assets/box64/VERSIONS.txt`。
    本体は `jniLibs/arm64-v8a/libbox64.so` (デバッグ用の情報を外して約 35MB)、x86_64 用の補助ライブラリ・
    設定ファイル・ライセンス・動作確認用の小さなプログラムは `assets/box64/arm64-v8a.zip`。
    リポジトリには入れない。実行しなくてもビルドはでき、そのときは今までどおり QEMU で動く。
  - **しくみ**: Termux 版の Box64 は glibc の arm64 用プログラムなので、アプリ同梱の arm64 用 glibc の上で
    動かす。x86_64 のプログラムが使うライブラリは、同梱の x86_64 用 glibc (`assets/glibc/x86_64.zip`)
    と Box64 付属の補助ライブラリを `BOX64_LD_LIBRARY_PATH` で渡す (`BOX64_PATH` は PATH と同じ)。
  - **切り替え**: 設定 → 個人設定 →「x86_64 の実行方法」で 自動 / Box64 / QEMU を選ぶ。どれで動かすかは
    実行のたびに起動スクリプトの中で決めるので、登録済みのプログラムにもすぐ効く。1 回だけ変えるときは
    `BR_X86=qemu 名前.Gelf` のように環境変数で指定する。
  - **動かないとき**: 初めて x86_64 のプログラムを実行するとき (とアプリの更新後) に、小さな x86_64 の
    プログラムを Box64 で動かして、この端末で動くか確かめる。動かなければ (ページサイズが 16KB の端末
    など)、自動で QEMU に切り替えて「Box64 が使えないため QEMU で実行します (理由)」と 1 行出す。
    たまたまの失敗 (メモリ不足など) で決めつけないよう、次の実行でもう 1 回だけ確かめ、2 回続けて
    失敗したときだけ「この端末では動かない」と記録して、以後は QEMU で動かす。
    設定の「Box64 が動くか、次の実行でもう一度確かめる」でやり直せる。
  - **制限**: 64bit の ARM 端末だけ。32bit の x86 (i386) などは QEMU のまま (Box64 の i386 対応版は入れていない)。
    圧縮ファイルから展開した一式の中の x86_64 のプログラムは、登録し直すまで QEMU のまま。
    Box64 は、プログラムが使うライブラリのうち対応しているもの (libc など) を ARM 用の本物に置き換えて
    速くするので、プログラムによっては動かないことがある (そのときは設定で QEMU を選ぶ)。
    APK が約 30MB 大きくなる。
  - **速度を比べる**: 設定 → 個人設定 →「速度を比べる (ネイティブ・Box64・QEMU)」で、同梱のベンチマーク
    (`bench4`) を動かし、1. 整数の計算とループ (割り算なし) 2. メモリの読み書き 3. libc の関数
    4. 起動の速さ (50 回) の時間を、ネイティブ (同じソースを mkexe の tcc で arm64 向けにビルド)・Box64・QEMU
    で並べた表にする。サンプルの元は [`samples/x86_64-glibc`](samples/x86_64-glibc) (`bench4.c`・`bench.sh`)。
- **Windows のプログラム (Wine)** — 64bit の Windows のプログラム (x86_64 の PE / .exe) を、Box64 の上の
  Wine で動かす。ウィンドウは X11 の画面 (Xvnc) に出る。
  - **入れ方**: X11 の画面の「追加機能」(コマンドなら `x11 addons`) のいちばん上の
    「Windows のプログラム (Wine)」で「ダウンロード」。大きいのでアプリには同梱せず、この画面を閉じても
    最後まで続く。取ってくるのは **Debian 13 (trixie) の公式の配布物** (`deb.debian.org`) の
    `wine64`・`libwine`・`fonts-wine` (Wine 10.0~repack-6) と `libz-mingw-w64`、Wine が使う x86_64 用の
    ライブラリ (libX11・FreeType・fontconfig など 22 個) の合わせて 26 個 (約 110MB、入れたあと約 750MB)。
    fontconfig (字体の設定) は 1.30.15 で足した (無いと Wine 10.0 は画面まわりの初期化の途中で、読み込めなかった
    fontconfig の関数を呼んで落ち、ウィンドウステーションが作られずに止まる)。それより前に入れた Wine には、
    「追加機能」の「更新」で、足りない 2 個 (約 0.5MB) だけを足す。
    版を固定し、各パッケージの SHA-256 を `Wine.java` に書いてあり、ダウンロードのたびに照合して、
    合わないものは使わない (表の値は、Debian の鍵で署名された一覧 (Release → Packages) から写した)。
    Box64 が無い APK (`fetch-box64.sh` を実行せずにビルドしたもの) や 64bit の ARM 以外の端末では、
    「Wine は使えません」と出る。
  - **使い方**:
    - 「実行ファイル」で .exe を選ぶと、ほかのプログラムと同じ登録の画面 (検査の結果・登録名・引数・
      「登録して実行」「登録のみ」) が出る。登録すると、本体を `files/wine/programs/` に置き、デスクトップの
      アイコンやコマンド名から Wine で動かせる。動かせないもの (ARM64 用の exe や、32bit の部品を入れていない
      ときの 32bit の exe) は、理由だけを出す。
    - エクスプローラーで .exe を長押し →「Wine で実行」。登録と同じ検査をしてから、コマンドプロンプトに
      `wine ファイル` が送られ、出力はそこに出る。危険な記述が見つかったときは内容を見せ、
      「それでも実行」を選んだときだけ動かす。
    - 検査 (危険な操作の記述を探す) には、Windows 向けの項目もある: 復元用の記録 (シャドウコピー・バックアップ)
      の削除、起動・回復の設定の書き換え、ドライブの初期化・完全消去、Windows Defender の無効化、
      PowerShell・certutil などで外から取ってきて実行、イベントログの消去、ブラウザのパスワードや暗号資産の
      ウォレットの読み取り。Windows のプログラムが UTF-16 で持つ文字列も調べる
      (Wine 付属の 752 個のプログラムで、誤って危険と判定するものが無いことを確かめた)。
    - コマンドプロンプトで `wine プログラム.exe 引数…`。例: `wine cmd /c echo hello`、`wine notepad`、
      `wine winecfg`。`wine --stop` で、動いている Windows のプログラムをすべて止める。
      `wine --reset` で Windows の環境 (C: ドライブ) を消して作り直す。
      `wine --diag` で、動かないときの原因の手がかり (利用者・カーネル・ページサイズ・フォルダの状態・
      Wine と Box64 の詳しい記録) を `Download/wine-diag.txt` に保存する (保存するだけで、どこにも送らない)。
    - **rundll32 (1.76.0〜)**: `rundll32 ファイル.dll,関数名 [引数]` (または `wine rundll32 …`) で、DLL の中の関数を
      Wine に付いている rundll32.exe で呼ぶ。新しく取ってくるものは無い (Wine のパッケージ libwine に元から入っている)。
      DLL がこの端末のファイルなら exe と同じように C: / D: / P: / E: の場所に直して渡し (Z: は作らない)、
      DLL のあるフォルダから始める。ファイルでなければ Windows の中の DLL の名前としてそのまま渡す
      (例: `rundll32 shell32.dll,Control_RunDLL`)。`ファイル.dll 関数名` と空白で分けてもよい。
      32bit の DLL は 32bit の rundll32 (C:\windows\syswow64) で呼ぶ (追加機能の「32bit の exe も動かす」が要る)。
      ARM64 の DLL と、DLL でないファイルは知らせる。
    - ウィンドウを出すプログラム (exe の中の印で判断する) のときは、X サーバーを **裏で** 起動して
      (画面はまだ切り替えない)、準備ができるのを待ってから動かす。X11 の画面に切り替えるのは、プログラムの
      ウィンドウが本当に出てから (`libbrxwin.so` (`native/brxwin.c`): X サーバーに、起動したときに無かった
      普通のウィンドウが出るまで待つ小さな道具。X11 の決まりのうち接続・QueryTree・GetWindowAttributes だけを
      自分で話し、画面の中身は読まない)。それまではコマンドプロンプトに経過やエラーが出たままなので、
      ウィンドウを出さずに終わったり落ちたりしたときも、そこで分かる (「ウィンドウを出さずに終わりました」と出す)。
      先に X11 の画面を見るときは `x11` と入力する。Linux 環境や X サーバーがまだ入っていない (初回の準備が要る)
      ときだけは、最初から X11 の画面を開く。
    - 初めて動かすときに Windows の環境 (`files/wine/prefix`、WINEPREFIX) を作る (1〜数分。途中の経過を出す)。
      Wine 付属の DLL は、同じ中身のコピーの代わりに本体へのリンクにして、約 700MB を約 20MB にしている
      (Wine が環境を更新するときにリンクの先を書き換えて壊さないよう、本体は書き込み禁止にしてある)。
      作るのに失敗したとき (kernel32.dll ができていないとき) は Wine の記録の最後を出し、次の実行で作り直す。
    - 環境変数は `WINEDEBUG=-all`、`WINEDLLOVERRIDES=winemenubuilder.exe=d;mscoree=d;mshtml=d` (Linux のメニューや
      ファイルの関連付けを作らせない。.NET (Mono) とブラウザ部品 (Gecko) を入れようとしない)、`LC_ALL=C.UTF-8`、
      `DISPLAY=:1`。スマホのメモリで足りるよう、Wine に見せる CPU の数は 4 にする (Box64 の設定では 64)。
      Windows の環境づくりは優先度を下げて動かし、5 秒ごとにメモリの様子を記録する
      (`wine --log` で `Download/wine-log.txt` に保存。メモリ不足でアプリごと止められたときに調べるため)。
      環境づくりの間はデスクトップ (explorer.exe) を起動させない (スマホでは explorer が起動に失敗し続け、
      プログラムが動くたびに起動し直してメモリを使い切っていた)。
      安全装置: 空きメモリが 250MB を切った状態が 2 回 (約 4 秒) 続いたら、Windows のプログラムをすべて止めて
      理由を出す (端末が固まったり、アプリごと止められたりしないように)。
  - **ドライブの割り当て (安全のため)**: Wine のふつうの設定では Z: ドライブが `/` (端末全体) になる。
    これを作らず、ドライブは **C: (Windows の環境)・D: (共有フォルダ `files/wine/shared`)・
    P: (登録した Windows のプログラムの置き場所 `files/wine/programs`)** と、動かす exe のフォルダを指す **E:** だけにする。
    Windows のプログラムとファイルを受け渡すときは D: (エクスプローラーの「アプリの作業領域」→ wine → shared)
    を使う。Z: は毎回確かめて、作られていれば消す (winecfg で足しても次の実行で消える)。
    動かす exe は、Windows の場所 (ドライブ名付き) で Wine に渡す (どのドライブにも無い場所のままだと、Wine が
    見つけられず「ShellExecuteEx が失敗: ファイルが見つかりません」になる。1.40.0 までは、登録した exe がこれで
    動かなかった)。C: / D: / P: の中ならそのドライブで、それ以外の場所 (`wine /sdcard/Download/x.exe` など) なら、
    その exe のフォルダを E: にして渡す (E: は動かすたびに付け替える。別の場所の exe を 2 つ同時に動かすと、
    先のほうから E: が見えなくなる)。
  - **権限**: root モードのときも、Wine は root ではなくアプリの普通の権限で動かす。root のシェルの `wine`
    コマンドはアプリに合図を送り、アプリ自身 (普通の権限) が動かして、出力をコマンドプロンプトに出す
    (`su アプリの番号` で戻すだけだと、作ったファイルの SELinux の印が普通のアプリと違ってしまい、あとで
    普通のモードから消したり書き換えたりできなくなるため。このとき Windows のプログラムへの文字の入力はできない)。
    wine.sh 自体も root では動かない。1.30.1 以前に root モードで動かして消せないファイルが残ったときは、
    root モードで `wine --reset` (Windows の環境を消す。D: の中身は残す)。初めて Windows の
    プログラムを動かすときに「Windows のプログラムはアプリの権限で動きます。信頼できないものは動かさないで
    ください」と 1 回だけ確かめる。
  - **しくみ**: `wine` は `files/wine/wine.sh` (中身は `assets/wine/wine.sh`) を呼ぶ。これが Box64 で
    `wine64` を動かす。Box64 が自分を起動し直すとき (wine64 が wineserver を起動するときなど) のために、
    `fetch-box64.sh` が libbox64.so に書かれたローダの場所を `files/box64/ld` に書き換え、アプリがそこから
    同梱の `libbox64ld.so` (`native/box64ld.c`。アプリと同じ形 (libbrld.so + 補助ライブラリ) で Box64 を
    起動し直すだけの小さなプログラム) へのリンクを作る。
    Debian の Wine は、wineserver との連絡用のフォルダを `/run/user/番号` か `/tmp` に作るが、Android には
    どちらも無い。環境変数 TMPDIR で変える仕組みは Debian の変更 (`temporary-directory.patch`) の不具合で
    強制終了するので使えない。そこで、入れるときに `ntdll.so` と `wineserver64` の中の「/run/user」を使う
    1 か所だけを、アプリのフォルダ (`files/wine/run`) を指すように書き換える (`WinePatch.java`)。
    また `win32u.so` の、画面まわりの初期化 (init_user: 描画・設定・ウィンドウステーションの準備) を
    `pthread_once` 経由で呼ぶ 1 か所を、直接呼ぶように書き換える (call 命令の行き先 4 バイト)。
    Box64 の pthread_once は、同じ初期化が実行中だと 10 ミリ秒で待つのをやめて「終わった」とみなすので、
    スマホでは初期化が行われないまま進み、ウィンドウステーション (WinSta0) が作られずに止まっていたため
    (この関数はプログラムごとに 1 回しか呼ばれないので、直接呼んでも同じ)。入れ済みの Wine には、
    アプリの起動時に同じ書き換えをする。
    ほかに、wineserver を起動する Debian 用のスクリプトを本体へのリンクに置き換え、`zlib1.dll` を
    Windows の環境に置く。
  - **制限**:
    - **32bit の exe (PE32・i386) は試験中**。追加機能の画面の「32bit の exe も動かす (試験中)」で部品を
      入れると動く (入れていないと、入れ方を案内して止める)。ときどき落ちることがある。ARM64 用の exe は動かない。
      - 方式: 64bit 版の Wine の「新しい WoW64」(64bit のプロセスの中で 32bit の Windows のプログラムを動かす。
        32bit の Linux の部品も Box86 も要らない)。Debian の 64bit 版 Wine 10.0 はこの方式に対応していて、
        32bit 用の Windows の DLL が `i386-windows` にあれば、自分でこの方式に切り替わる
        (記録に「starting … in experimental wow64 mode」と出る)。32bit のコードは Box64 0.4.4 が変換する
        (設定は今のままでよい)。WinePatch の書き換え (/run/user・pthread_once) は Linux 側のファイルが同じなので
        そのまま効き、新しい書き換えは要らない。
      - 部品: Debian 13 の `libwine_10.0~repack-6_i386.deb` (約 100MB、SHA-256 `fef4802a…1527b`) の中の
        `usr/lib/i386-linux-gnu/wine/i386-windows` (810 個、約 595MB) だけを、64bit 版が探す
        `files/wine/dist/usr/lib/x86_64-linux-gnu/wine/i386-windows` に置く。中身は照合したまま変えない
        (デバッグ情報も消さない)。Debian の InRelease の署名は、debian-archive-keyring 2025.1 の
        Debian 13 の鍵 (Automatic Signing Key (13/trixie) 主鍵 `04B5 4C3C DCA7 9751 B16B C6B5 2256 29DF 75B1 88BD`、
        Stable Release Key (13/trixie) `4158 7F7D B8C7 74BC CF13 1416 762F 67A0 B2C3 9DE4`) で正しいことを確かめ、
        そこから Packages.xz → deb の SHA-256 をたどった。
      - 入れたあと、次に wine を動かしたときに 1 回だけ、Windows の環境に 32bit の部分 (`syswow64`) を足す
        (`wineboot -u`。数分。新しく作る環境では最初から一緒に作る)。DLL はいったんコピーされてから
        本体へのリンクに置き換わる (`syswow64`・`winsxs` も) ので、その間だけ約 600MB の空きが要る
        (入れる前に 1.3GB の空きを確かめる)。リンクにしたあとの環境は約 40MB。
      - 容量を戻すときは、同じ画面の「削除」で 32bit の部品だけを消す (Wine 本体と 64bit の exe はそのまま)。
      - 32bit の exe の登録の画面・「Wine で実行」・コマンドプロンプトには「試験中」と出す。動かしている間は
        Wine のエラーを `files/wine/wow64-last.log` に記録し (画面には出さない)、落ちたとき (Wine が
        「Unhandled page fault」などを出したとき・シグナルで終わったとき) や起動できなかったときは、
        記録の場所と「wine --diag」を案内する。`wine --diag` は、この記録 (落ちた箇所と最後の 120 行) も
        `Download/wine-diag.txt` にまとめる。
      - **.NET (C# など) のプログラム**: 追加機能の画面の「.NET のプログラムも動かす (Wine Mono)」で、Wine 10.0 が使う
      Wine Mono 9.4.0 (`wine-mono-9.4.0-x86.tar.xz`、約 42MB、入れたあと約 230MB) を WineHQ の公式の配布元から取り、
      SHA-256 (`fd772219…f13858`) で照合して `files/wine/dist/usr/share/wine/mono/wine-mono-9.4.0` に置く
      (照合の値は、ファイルの SHA-512 が Arch Linux のパッケージ wine-mono 9.4.0-1 のものと一致することを確かめてから
      写した。WineHQ はハッシュ値を出していない)。入っていないと、.NET の exe は「Wine Mono を入れてください」と
      案内して止める (exe の中の .NET の見出しで判断する)。
      - Windows の環境には、Mono の公式のインストーラーが使う場所 `C:\windows\mono\mono-2.0` を、入れた Wine Mono への
        リンクにして見せる (コピーしない)。.NET の設定 (レジストリなど) は、Mono に付いている `winemono-support.msi` で
        1 回だけ行う (この中の補助プログラムは 32bit なので、32bit の部品が無いと一部が省かれるが、.NET は動く)。
      - Windows の環境を作る・更新するときは .NET (mscoree) を止めたままにする (止めないと、Wine が自分で Mono を
        ネットから取ってこようとする)。
      - どの CPU 向けでも動く .NET のプログラム (AnyCPU。多くはこれで、exe は 32bit の形) は 64bit で動くので、
        32bit の部品は要らない。
      - Box64 の上では、.NET のプログラムは終わるときに強制終了 (SIGKILL) の形になる (出力は最後まで出ている。
        Box64 を使わない場合は普通に終わる)。.NET のときだけ、終了コード 137 を 0 に直し、「Killed」の表示を消す。
      - 確かめたこと (PC の上の qemu で、APK と同じ Box64 0.4.4・同じ wine.sh): `samples/windows/dotnet` の
        コンソール版 (64bit で動き、日本語も出る) と Windows フォーム版 (日本語のボタン・押した回数) が動いた。
        32bit の部品が無くても動く。Wine Mono が無いときは案内が出る。
      - 削除は同じ画面の「削除」(容量が戻る。.NET 以外の Windows のプログラムはそのまま)。
    - **Microsoft Edge WebView2 を取り込む (試験中)** (画面の表示に Edge を使うプログラム用)。
      **WebView2 Runtime そのものは APK にもこのリポジトリにも入れていない** (Microsoft の再配布の条件のため)。
      使う人が Microsoft の「Fixed Version」の x64 の zip (`Microsoft.WebView2.FixedVersionRuntime.<版>.x64.cab` を
      zip にしたもの。名前が `webview2` で始まる zip を「ダウンロード」に置くと候補に出る) を自分で用意し、
      X11 の画面の「追加機能」→「WebView2 を取り込む (試験中)」で取り込む。
      - 取り込むときに調べること (すべて端末の中だけで行い、どこにも送らない):
        1. zip を安全に取り出す (`..` や外を指すリンクは取り出さない)。`msedgewebview2.exe` が無ければ止める
        2. `msedgewebview2.exe` が x64 か (x86・ARM64 なら、理由を出して止める)
        3. 版をフォルダの名前と exe の版の情報の両方から読み、違えば警告する
        4. **Authenticode の署名を最後まで確かめる**: exe の中身のハッシュ値 (SHA-256 など) を計算して署名の
           中の値と比べ、署名そのものを証明書の公開鍵で確かめ、証明書のつながりがアプリに入れた Microsoft の
           ルート証明書 (`app/src/main/assets/certs/`、指紋は同じ場所の README.txt) まで届くかを確かめる。
           署名した人が「Microsoft Corporation」でなければ止める。`msedge.dll`・
           `EBWebView/x64/EmbeddedBrowserWebView.dll` も同じように確かめる。
           **確かめないこと**: 証明書の期限と、署名の時刻の印 (タイムスタンプ)、取り消し (失効) の確認
           (ネットにつながないため)。
        5. zip と exe の SHA-256 を画面に出し、記録 (`files/wine/webview2/info.txt`) に残す
        6. 構造の検査 (ExeScanner) を 3 つのファイルにかけ、結果をそのまま見せる (止めはしない)。
           135.0.3179.98 での結果: `msedgewebview2.exe` は **「危険」10 点** (書き込みも実行もできるメモリの
           区画 +3、ほかのプログラムに命令を書き込んで動かす機能の記述 +6、TLS コールバック 6 個 +1)。
           これは Chromium がサンドボックスで子プロセスを起動・制御する正規の仕組みによるもので、署名は
           正しい。`EmbeddedBrowserWebView.dll` は「問題なし」4 点、`msedge.dll` は 0 点。
      - 置く場所: `C:\Program Files (x86)\Microsoft\EdgeWebView\Application\<版>\` (中身は 1 か所だけに置き、
        Windows の環境からはリンクで見せる。写しは作らない。必要な空きは取り込む前に見積もって出す。約 600MB)
      - レジストリの印: `HKLM\SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}`
        の `pv`。調べた結果、WebView2Loader は 64bit の場所 (`HKLM\SOFTWARE\Microsoft\EdgeUpdate\…`) と
        `HKCU` も探すので、3 か所に書く。ただし Wine では印だけでは見つからないことがあったため、
        環境変数 `WEBVIEW2_BROWSER_EXECUTABLE_FOLDER` でも場所を教える。
      - 起動の設定: `WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS` (初めは `--no-sandbox --disable-gpu`)。
        `--single-process`・`--in-process-gpu`・`--use-angle=swiftshader` などを選べる。
      - 「削除」でフォルダとレジストリの印を消す (容量が戻る)。
      - 取り込んであれば、WebView2 を使う exe を選んだときの知らせは「試験中: 表示されないことがあります」になる。
      - `wine --diag` の「6. WebView2」で 3 段階を試す:
        A. `msedgewebview2.exe --version`、B. `--headless --dump-dom` で data: の URL を出す、
        C. `D:` に `samples/windows/webview2` の `hello-webview2.exe` と `WebView2Loader.dll` を置いたとき、それを動かす。
      - **確かめた結果** (WebView2 135.0.3179.98、Wine 10.0):
        - PC の上の qemu で、APK と同じ Box64 0.4.4・同じ wine.sh: A と B は終了コード 13 (msedgewebview2.exe は
          WebView2 として呼ばれないと 13 で終わる作りのため。Chromium の本体を単体で動かす確認にはならない)。
          **C は、版の読み取り・環境の作成・表示部品の作成・ページの読み込みの指示まですべて成功 (0x00000000)** した。
        - Box64 を使わない PC の Wine でも同じ。ウィンドウは出るが、**ページの部分は白いままで、HTML は表示されない**
          (Edge が別のプロセスとしてウィンドウの中に描く仕組みが Wine 10 で表示されない。Wine 11 以降で直ったという
          報告がある)。Edge の部分だけで約 2GB のメモリを使う。
        - Android の実機ではまだ試していない。
    - 確かめたこと (PC の上の qemu で、APK と同じ Box64 0.4.4・同じ wine.sh): 32bit の `hello-console-32.exe`・
        `jp-console-32.exe` (Shift_JIS の変換も)・`hello-window-32.exe` (ボタン)・`jp-window-32.exe` (日本語の表示と
        メッセージボックス)・32bit のメモ帳が動いた。64bit の exe も今まで通り動く。
        `jp-window-32.exe` のメッセージボックスで 1 回落ちたことがある (64bit 版と、Box64 を使わない場合は
        落ちない。Box64 の 32bit の変換の不具合とみられる)。32bit は Wine と Box64 の両方の変換を通るので、
        64bit より遅い。
    - **日本語の表示** (ウィンドウ): Linux の追加機能の「日本語フォント (Noto CJK)」を入れると、Wine の
      ウィンドウの日本語 (ボタン・メニュー・入力欄・メッセージボックス) が □ にならずに表示される。
      - 字体のファイルは Wine の中へコピーしない。wine.sh が `files/wine/fonts-ja` に Linux 環境の
        `/usr/share/fonts/noto/Noto{Sans,Serif}CJK-*.ttc` へのリンクを作り、fontconfig
        (`files/wine/fonts.conf`) に教える。追加機能を消すとリンクも消える。
      - レジストリで、名前で指定される日本語の字体を Noto CJK に割り当てる: FontSubstitutes と
        Wine の Replacements で、MS ゴシック・MS P ゴシック・MS UI Gothic・メイリオ (Meiryo UI)・
        游ゴシック (Yu Gothic UI) → Noto Sans CJK JP、MS 明朝・MS P 明朝・游明朝 → Noto Serif CJK JP。
        FontLink (SystemLink) で、Tahoma・Microsoft Sans Serif・Segoe UI・Arial などの英語の字体に
        無い日本語を Noto CJK で補う (Windows の標準の字体のボタンやメニューに効く)。
        中身はアプリが作る `files/wine/jpfont.reg` (`WineFonts.java`) で、wine.sh が中身か文字コードの
        設定が変わったときだけ `regedit /S` で読み込む。
      - 日本語フォントが無いときは、Wine の確認画面と wine コマンドが「日本語を表示するには追加機能の
        『日本語フォント』を入れてください」と案内する (止めはしない)。Android 自体に Noto CJK
        (`/system/fonts/NotoSansCJK-Regular.ttc`) がある機種では、それで代わりに表示する。
    - **日本語の文字コード**: ふだんは C.UTF-8 で、Windows の文字コードは英語 (ANSI コードページ 1252)。
      Unicode で文字を扱うプログラム (多くのもの) はこれで日本語を表示・入力できる。追加機能の画面の Wine の
      「日本語の環境で動かす (LANG=ja_JP.UTF-8)」を選ぶと、Windows の文字コードが日本語 (932) になり、
      Shift_JIS (ANSI) の文字列で日本語を扱う、日本語版 Windows を前提にしたプログラムも化けずに動く
      (メモ帳などの Wine の画面も日本語になる)。Android には glibc のロケールが無いので、
      `native/build-ja-locale.sh` で作った ja_JP.UTF-8 のロケール (`assets/wine/locale-ja.zip`、約 0.3MB) を
      `files/wine/locale` に置き、`LOCPATH` で教える。
      - メモ帳: ふだんの環境では保存の「文字コード」が ANSI Latin 1 なので、日本語を保存するときは
        「Unicode (UTF-8)」を選ぶ (選ばないと「文字が失われます」と確認が出る)。日本語の環境では
        Shift_JIS で保存される。どちらも読み直して同じ日本語が出ることを確かめてある。
    - **コンソールのプログラムの日本語**: 出力は `libbrcp932.so` (`native/brcp932.c`) に通す。
      UTF-8 として正しい行はそのまま、そうでない行は Shift_JIS とみなして UTF-8 に直す
      (変換表は Wine の `c_932.nls` を読む)。UTF-8 で出すプログラムも Shift_JIS で出すプログラムも化けない。
      ふだんの環境 (1252) で、Unicode の文字列を ANSI に変換して出すプログラムは「?」になる
      (文字コードの制限。日本語の環境にすれば正しく出る)。
    - 確認用のプログラム: `samples/windows/japanese/` (`jp-console.exe`・`jp-window.exe`)。
    - Z: は無いが、Wine の `\\?\unix\…` という書き方を使えば、アプリの権限で読み書きできる場所
      (アプリの作業領域や、許可していれば内部ストレージ) には Windows のプログラムからも届く。
      Wine は守りの仕組み (サンドボックス) ではないので、信頼できないプログラムは動かさないこと。
    - 音は出ない。3D (OpenGL / DirectX) は CPU で描くか、動かない。動くかどうかは Box64 次第で、
      この端末で Box64 が動かないときは Wine も使えない。
    - Wine は LGPL 2.1 以降。ソースは https://dl.winehq.org/wine/source/10.0/ と、Debian のソースパッケージ
      https://sources.debian.org/src/wine/10.0~repack-6/ 。ライセンスの全文 (`assets/licenses/LGPL-2.1.txt`)
      はアプリの設定 → 個人設定 →「オープンソースのライセンス」にある。
- **bash と curl** — 本物の GNU bash 5.3 (公式の修正パッチ 020 まで) と curl 8.23 (HTTPS は mbedTLS。
  証明書は Android の信頼できる認証局の一覧を使う) を同梱。どちらも NDK で静的リンクしたもので
  (`native/build-bash.sh`・`native/build-curl.sh`)、4 種類の CPU 用がある。コマンドプロンプトでも
  スクリプトからでも `bash`・`curl` で呼べる。`#!/bin/bash`・`#!/usr/bin/env bash` のスクリプトは、
  登録するときに同梱の bash を指すよう直すので、配列などの bash 専用の書き方もそのまま動く。
- **wget と BusyBox** — GNU wget 1.25.0 (HTTPS は OpenSSL 3.5.4。`native/build-wget.sh`) と
  BusyBox 1.38.0 (`native/build-busybox.sh`) を同梱。どちらも NDK で静的リンクしたもので、4 種類の CPU 用がある。
  - `wget` は相手の証明書を必ず確かめる。証明書の束 (`files/tools/cacert.pem`) は、端末が信頼する
    CA 証明書 (`/apex/com.android.conscrypt/cacerts` か `/system/etc/security/cacerts`) からアプリが作り、
    環境変数 `SSL_CERT_FILE` で渡す。証明書が更新されると作り直す。NTLM 認証・国際化ドメイン名は外してある。
  - BusyBox は `busybox vi メモ.txt`・`busybox unzip a.zip`・`busybox httpd -p 8080` のように、
    `busybox` の後にコマンド名を書いて使う (`busybox --list` で一覧)。`ls` などの名前のリンクは作らない
    (Android 本来のコマンドを隠さないため)。`busybox wget` は証明書を確かめられないので https は外してあり、
    http だけ。https は `wget` か `curl` を使う。
  - 取ってくるソースは、すべて SHA-256 で照合してから使う (wget は GNU の署名も確かめた値)。
- **ほかの CPU 用の Linux のプログラム** — Termux が Android 用にビルドしているユーザーモードの
  CPU エミュレータ (QEMU) をすべて同梱し、端末の CPU では直接動かないプログラムを挟んで動かす。
  対応: 32bit の ARM・PC 用の x86_64 / x86 (i386)・RISC-V (64bit / 32bit)・PowerPC (32bit)・
  PowerPC64 (ビッグエンディアン)・m68k・MIPS (32bit / 64bit / n32、ビッグ・リトルエンディアン)。動かせるのは静的リンクの ELF と、glibc を動的リンクした ELF
  (同梱の glibc がある ARM・x86_64・x86 のみ)。その CPU 用の Android 向け (bionic) は動かない。
  MIPS は Termux にエミュレータが無いので、Termux の Android 向けの手直しを当てて自分でビルドした
  (`native/build-qemu-mips.sh`)。ppc64le (リトルエンディアンの PowerPC64) は対応していない。
- **「inaccessible or not found」の対策** — Android のシェルは、コマンドが見つからないときも実行できない
  ときも同じこの文言を出すので、原因が分からない。そこで:
  - 登録するスクリプトを Android で動く形に直す: 1 行目の `#!/bin/bash`・`#!/usr/bin/env python3` などを
    端末にある処理系 (`/system/bin/sh`・同梱の python3・lua) に置き換え、Windows の改行 (CR LF) を直す。
  - 同梱のコマンド (`bash`・`curl`・`wget`・`busybox`・`br`・`7z`・`yara`・`python3`・`lua`・`gorun`) は PATH 上の本物のコマンドにしてある
    (スクリプトからも呼べる)。
  - それでも出力にこの文言が出たら、名前の挙がったファイルを調べて「見つからない」「CPU が違う」
    「ローダが無い」「SD カード上にあって実行できない」「1 行目の処理系が無い」などの本当の原因と
    直し方を [診断] として表示する。
- **AI に作らせる (1.71.0〜 標準アプリ)** (`AiMakeActivity`・`AiMake`・`AiCheck`・`AiApk`) — デスクトップの「AI に作らせる」・
  コマンドプロンプトの「AIに作らせる」。**APK・Belf・Gelf・Self・Mach-O・EXE・FApp・HTML・拡張 HTML・MS-DOS** などから選び、作りたいものを書いて (「例」から選んでもよい)
  「指示をコピー」(か「AI アプリへ送る」) → コードを実行できる AI (ChatGPT・Claude・Gemini など) に貼る →
  **AI が自分の環境でビルドして、できあがったファイルを渡す** → 「できたファイルを選ぶ」(か、AI のアプリの「共有」で
  「Bionic Runner で開く (AI が作ったもの)」) で開く。AI はこのアプリに入っていない (コピーと貼り付けで使う) ので、
  **API キーは要らない**。書いた文は保存しない。
  - **名前**: 日本語でもよい。ファイル名・パッケージ名には英数字だけを使い、日本語などがあれば元の名前から作った短い印を
    付ける (例「メモ帳」→ `app_6d82fa7a.apk`・`site.springcat.aiapp.app_6d82fa7a`)。同じ名前なら毎回同じなので、
    作り直すと上書きの更新になる。入力欄の下に、実際のファイル名・パッケージ名が出る。
  - **指示**には、この端末 (機種・Android の版・CPU・メモリのページの大きさ・root の有無) と、形式ごとの条件を書く:
    - **APK**: minSdk 24・targetSdk 34 以上・指示どおりのパッケージ名。**署名は不要** (下の「署名し直し」)
    - **Belf**: root が無ければ Android NDK で bionic に動的リンク (静的リンクの ELF は root が無いと動かないため)。
      root があれば静的リンク (zig cc・musl・Go・Rust) でもよい
    - **Gelf**: glibc に動的リンクした ELF (zig cc -target aarch64-linux-gnu・gcc-aarch64-linux-gnu)。root は要らない
    - **EXE**: x86_64 の exe 1 つ (DLL が要らないよう静的リンク)。Wine で動かす
    - **Self・Self32 (2.10.0〜)**: 独自の CPU (SPR64・SPR32) は AI の環境ではビルドできないので、C のソース `main.c` 1 つを
      もらい、この端末の上で `mkexe -t spr64` (`spr32`) で `.Self` (`.Self32`) にする。TCC で通る C99・bionic の libc と
      libm だけ・データの形・遅さを指示に書く。SPR32 は 32bit を動かせる端末だけ
    - **Mach-O (2.11.0〜)**: Mac (Apple シリコン・arm64) のコマンドのプログラム。AI に `zig cc -target aarch64-macos`
      (`pip install ziglang`。本物の Mac は要らない) でビルドしてもらい、自作のローダー (libmachorun.so) で動かす。
      C・C++ (例外・標準ライブラリも)。使える部品 (libSystem・libc++・libz と、一部だけの CoreFoundation・CommonCrypto など) を
      指示に書く。届いたものは CPU (arm64・arm64e・x86_64)・種類・入っていない部品を確かめる
    - **HTML・拡張 HTML (2.10.0〜)**: 1 つの `.html`・`.bhtml` をもらい、`ai/名前/` に置いてゲームモードで開く。下のボタンが
      keydown・keyup で届くこと・保存とファイルの選択とダウンロード・`<localbase>` (pass・rule・`localbase.send/on/onPeer`。
      近くの人と遊ぶものを頼まれたときだけ使う)、拡張 HTML では大きな数の書き方と道具 (`bigFormat`・`big.cost` など) を指示に書く
    - メモリのページが 16KB の端末なら `-Wl,-z,max-page-size=16384` も。ソースも答えに書いてもらう (あとで直すため)
  - **受け取ったものを確かめる (1.73.0〜)**: 開く前に、作業領域の `ai/名前/received/` に写して形式を調べる (端末の中だけで行う)。
    - 形式 (APK・ELF・exe・zip・スクリプト・ソース・文)、CPU (違えば「エミュレータで動くが遅い」か「動かない」)、
      静的リンク (root が無いと動かない)、musl の動的リンク、共有ライブラリ (.so)、メモリのページの境界、
      exe の DLL (libstdc++-6.dll など一緒に要る DLL)・ARM 用・.NET (Wine Mono が要る)・32bit、
      APK の部品の CPU (lib/○○/)・minSdk・targetSdk・パッケージ名・同じパッケージ名のほかのアプリ (置き換わってしまう)
    - 頼んだものと違う・動かないところがあれば「⚠ 確かめてください」に理由を出し、「直してもらう指示をコピー」
      (理由をそのまま AI に伝える文になる)・「それでも開く」・「やめる」から選ぶ。問題が無ければそのまま開く。
  - **APK の署名し直し (1.73.0〜)**: AI が作った APK は、この端末の AI 用の鍵 (Android の鍵の保管庫。端末の上で作る APK と同じ鍵)
    で署名し直してから入れる。古い署名 (v1 の META-INF の署名ファイル・v2 以上の署名のブロック) を外して zip を作り直し、
    resources.arsc を無圧縮に、無圧縮の .so を 16KB の境界に、ほかの無圧縮のものを 4 バイトの境界にそろえ (zipalign -p と同じ)、
    APK 署名 v2 を付ける (64MB まで)。署名の無い APK も入れられ、AI の別の会話で作り直してもらっても上書きで更新できる。
    できたものは `ai/名前/名前.apk`。開いたあとは、ふだんの APK と同じ検査 → インストールへ。
  - **ソースが来たとき**: AI がファイルを作れずソース (HTML・C。``` で囲んだ答えの文でもよい) を渡してきたら、
    「この端末で作る」でこの端末の上でビルドする (HTML → APK、C → Belf・Gelf・EXE)。失敗したら、記録を付けて
    「直してもらう指示をコピー」。
  - **うまく動かないとき**: 「起きたこと」を書いて「直してもらう指示をコピー」(か「AI アプリへ送る」)。前と同じ条件に
    起きたことを付けた指示になるので、同じ AI の会話に貼ると話の続きとして直してくれる。
  - **この端末の上で作る道具**: APK・Belf・Gelf はそのまま作れる。EXE は amd64 の環境に mingw-w64 (約 230MB) が要るので、
    画面の下の「EXE を作る道具を入れる」で入れる。作るのは 1 つずつ (同時に頼むと「いま別のものを作っています」)。
    EXE のビルドは、コンパイラの出力と終了コードをファイルに書かせて読む (出力が長くても成功・失敗を取り違えない)。
  - 今までの指示 (シェルスクリプトなど) も「ほかの形で作ってもらう指示をコピー」で使える。
  - **ほかのアプリから使う**: `content://site.springcat.bionicrunner.control` を `ContentResolver.call` で
    (アプリの AndroidManifest.xml に `<queries><package android:name="site.springcat.bionicrunner" /></queries>`):
    - `aiprompt` (だれでも呼べる): `type` (`apk`・`belf`・`gelf`・`exe`)・`name`・`request` → `prompt` (指示の文)。
      ふつうは AI にファイルを作らせる指示。`problem` (起きたこと) を付けると、直して作り直してもらう指示。
      `mode` を `source` にすると、下の `aimake` に渡すソースを書かせる指示。
    - できたファイルは、`ACTION_VIEW` (content:// の URI と、読む許可) で Bionic Runner に開かせる。
      Bionic Runner 自身の窓口 (`site.springcat.bionicrunner.*`) を指す URI は、ほかのアプリからは開けない。
    - `aimake` (作業領域へのアクセスを **読み書き** で許可されたアプリ、または制限なしのアプリだけ): ソースから
      この端末の上で作る。`type`・`name`・`label` (APK のアプリの名前)・`source` (ソース) か `answer` (AI の答えそのまま。
      ``` の中を使う) → `exit` (0 なら成功)・`path` (作業領域の中の場所。例 `ai/memo/memo.apk`)・`uri` (作業領域の
      ツリーの document URI)・`output` (ビルドの記録)・`error`。APK は WebView のひな形 (`templates/ai-apk`) に 1 枚の
      HTML を入れて端末の鍵で署名、Belf・Gelf は C を `mkexe`、EXE は C を amd64 の環境の mingw-w64 (入れてあるとき) で。
      時間がかかるので UI のスレッド以外で呼ぶ。作るのは 1 つずつ。使うたびに記録し、画面の下に短く知らせる。
      許可が無ければ SecurityException。

    ```java
    Uri ctl = Uri.parse("content://site.springcat.bionicrunner.control");
    Bundle q = new Bundle();
    q.putString("type", "exe");
    q.putString("name", "hello");
    q.putString("request", "ボタンを押すとメッセージを出すウィンドウ");
    // q.putString("problem", "起動するとすぐ終わる");  // 直してもらうとき
    String prompt = getContentResolver().call(ctl, "aiprompt", null, q).getString("prompt");
    // prompt を AI に渡す → AI が hello.exe を作って渡す → それを Bionic Runner で開く:
    Intent open = new Intent(Intent.ACTION_VIEW)
        .setDataAndType(exeUri, "application/octet-stream")
        .setPackage("site.springcat.bionicrunner")
        .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
    startActivity(open);
    ```
- **APK のインストール** — root の `pm install` で確認画面なしに導入 (上書き更新可)。
  「APK を入れる」のほか、「実行ファイル」で APK を選んでもインストールできる。どちらの入り口でも、
  インストールの前に APK を調べる (`ApkCheck`。端末の中だけで行い、どこにも送らない):
  - 中の実行できる部分 (classes.dex・lib の .so・assets などのスクリプト) を取り出して、ほかのファイルと同じ
    検査 (危険な操作の記述・YARA ルール) をし、APK 全体をウイルスの定義 (ClamAV のハッシュ値) と照合する。
    見つかれば **赤い警告画面** (「詳細」で内容を見てから「それでもインストール」)。
  - 見つからなくても、**認識されない APK** (同じアプリが同じ署名で入っていない、かつ前に許可していない) なら、
    **青いスマートスクリーン** を出す。「詳細情報」で、アプリの名前・パッケージ名・版・発行元 (署名の
    証明書の名前と SHA-256)・注意が必要な権限 (ユーザー補助・SMS・端末管理・ほかのアプリの上に表示など)・
    求める権限の一覧を見てから「それでもインストールする」で進む。同じ中身 (SHA-256) の APK は次から出さない
    (覚えるのは SHA-256 だけで、端末の中に 300 件まで)。同じ発行元の更新 (同じ署名) は出さない。
    同じパッケージが別の署名で入っているときは「偽物の可能性」と出す。
  - このアプリ自身の同じ署名の更新は、中に検査の見本 (危険な操作の記述) を持っているので、記述の検査では止めない
    (ウイルスの定義に一致したときだけ止める)。
  - 確かめたこと (PC で、同じ検査の部分を動かして): F-Droid・Fossify Gallery・Termux・OshiLog・BlockDestroy の
    APK は、どれも危険な記述なし (Termux の中のツール集のファイル名 `bin/mkfs.cramfs` に反応していたので、
    「フォーマット」の項目を、装置 (`/dev/…`) を相手に使う記述だけにした)。
  - **リスクのスコア (1.65.0〜)** (`ApkCheck.score`): インストールの確認・スマートスクリーンの「詳細情報」・分割 APK の確認に
    いつも出す (端末のログにも「[APK の検査] 名前: リスクのスコア N / 100」と出る)。権限は「必ずしも危険ではない」ので、
    止めるのではなく **目安の点数と理由** を見せて、本人が決める。
    - 権限ごとの点: ユーザー補助・端末管理 25、SMS を送る 20、通知を読む・安全な設定を変える・SMS を読む 15、
      ほかのアプリを入れる 12、通話の記録・電話をかける・上に重ねて表示・裏での位置情報・すべてのファイル・VPN 10、
      連絡先・録音・使用状況 8、カメラ・正確な位置・電話の状態・アプリの一覧・設定の変更 5 など
    - 組み合わせ: ユーザー補助 + 上に重ねて表示 +15、SMS を読む + インターネット +10、ほかのアプリを入れる + ユーザー補助 +10
    - 署名: 同じパッケージが別の署名で入っている +30、署名を読めない +10、開発用の署名 +5。同じ発行元の更新は −20
    - 中身の検査で見つかったもの 1 つにつき +25。ウイルスの定義に一致したら 100 (「🔴 危険」)
    - 段階: 0〜14 🟢 低い / 15〜39 🟡 中くらい / 40〜69 🟠 高い / 70〜 🔴 とても高い
- **/tmp の実行禁止 (noexec) (1.75.0〜)** (`TmpNoexec`)
  - 設定 → システムの「/tmp を実行禁止にする」。既定はオフ。この画面からしか変えられない。
  - root があるとき: Linux 環境 (linux・amd64) の /tmp (`rootfs/tmp`) に、`noexec,nosuid,nodev` を付けた
    tmpfs をマウントする (`mount -o remount,noexec,nosuid,nodev /tmp` と同じ効き目。アプリのマウント名前空間の中だけ)。
    カーネルが実行を止めるので、proot・QEMU (amd64) からも実行できない。端末に本物の /tmp があれば、それも同じ指定でマウントし直す。
  - root が無い・マウントできないとき: 実行できる /tmp のままにはせず、/tmp を `/dev/null` に差し替えて使えなくする
    (TMPDIR は /var/tmp。X11 の画面は使えない)。
  - 確かめ方: 設定の画面に、マウントの行 (`grep ' /tmp ' /proc/mounts` にあたるもの) を出す。proot の中の /proc/mounts は
    端末側の場所 (…/rootfs/tmp) で出るので、Linux 環境の中では `grep '/rootfs/tmp ' /proc/mounts` で見る。
  - 「権限の制限」を外したアプリ: `run` で /tmp の中のファイルを実行しようとすると断る。`exec` で mount・umount と tmp を
    含むコマンドも断る (文字で見るだけなので、root を持つ相手が隠せばすり抜けられる)。
  - `sh /tmp/a.sh` のようにシェルに読ませるスクリプトは止められない (Linux の noexec と同じ)。
  - コンパイルして実行 (C・C++・Rust など) の出力先は /var/tmp に変えた。
- **作業領域へのアクセス (1.69.0〜)** (`WorkspaceAccess`・`WorkspaceProvider`・`WorkspaceGrantActivity`・`WorkspaceAccessActivity`)
  - 設定 → システムの「作業領域へのアクセスを開く」。ほかのアプリ (アプリ A) が、このアプリの作業領域
    (エクスプローラーの「アプリの作業領域」= `files/home`) のファイルを、アプリの中から直接 読み書きできるようにする。
  - **Magisk のスーパーユーザーのような許可**: アプリごとに「読み書き」「読み取りだけ」「拒否」。初めてのアプリが
    読み書きしようとすると、アイコン・名前・パッケージ名の付いた確認の画面が出る (「ずっと」か「10 分だけ」を選ぶ。
    20 秒 決めなければ拒否で、1 分は聞き直さない)。決めたことは一覧から変えられ、取り消すと渡した URI の権限も取り消す。
    確認の画面をほかのアプリの上に出すには「ほかのアプリの上に重ねて表示」の許可が要る (無ければ通知で知らせ、その回は拒否)。
  - 仕組み: Android のファイルの仕組み (Storage Access Framework) の DocumentsProvider
    (`site.springcat.bionicrunner.workspace`)。Android の「ファイル」アプリやファイルを選ぶ画面にも
    「Bionic Runner」として出る (そこで利用者が自分で操作するのは許可の対象にしない)。読み書きのたびに、
    呼んだアプリ (`getCallingPackage`) の許可を確かめる。
  - 守ること: 見せるのは `files/home` の中だけ (リンクで外を指していても外へは出さない)。名前が「.」で始まる
    隠しファイル・フォルダ (シェルの設定など) は、ほかのアプリには見せず、作ることも読み書きもさせない
    (root のシェルで動くものを書き換えられないように)。止めると、ファイルを選ぶ画面からも消える。
  - 記録: だれが・いつ・何をしたか (一覧・読み取り・書き込み・作成・削除・名前の変更と、許可か拒否か) を、
    最新 300 件ほど `files/workspace-access.log` に残す (ほかのアプリからは見えない。ファイルの中身は残さない)。
  - **アプリを作る人へ**: `site.springcat.bionicrunner.action.REQUEST_WORKSPACE` を `startActivityForResult` で開くと
    確認の画面が出て、許可されると作業領域のツリーの URI が権限付きで返る (`EXTRA` の
    `site.springcat.bionicrunner.extra.READ_ONLY` を true にすると読み取りだけを求める)。あとは
    `takePersistableUriPermission` して、ふつうの `DocumentsContract.createDocument`・`openOutputStream` で保存する。
    確認の画面の答えを待つあいだ (最大 20 秒) 呼び出しが止まるので、読み書きは画面のスレッド以外で行う。
    使い方は設定の画面にも出る。
  - **権限の制限 (1.70.0〜)**: 許可したアプリにも、ふだんは「権限の制限」が付いている (作業領域の中・隠しファイル以外だけ)。
    **設定の画面からだけ外せる** (確認の画面で許可しても外れない)。外すときは、危険をすべて書いた確認に
    「理解しました」の印を付け、10 秒待ってから押す。外したアプリは一覧に「🔥 制限なし」と出て、いつでも戻せる
    (読み書き以外にすると自動で戻る)。制限を外したアプリは:
    - 作業領域の外も読み書き・削除できる: ファイルを選ぶ画面の「Bionic Runner (制限なし)」(端末全体。制限なしの
      アプリがあるときだけ出る) と、作業領域の隠しファイル。このアプリの権限で読める範囲
    - 強い機能の入り口 `content://site.springcat.bionicrunner.control` を `ContentResolver.call` で使える:
      `exec` (シェルのコマンド。Bionic Runner のシェルと同じ PATH・HOME。`root` を true にすると su で) /
      `run` (実行ファイル・スクリプトに実行できる印を付けて実行。`wait` を false にすると待たない) /
      `uninstall` (アプリのアンインストール。root があれば確認なし、無ければ Android の確認の画面。Bionic Runner 自身は不可) /
      `files` (端末全体のツリーの URI を権限付きで渡す) / `status` (状態。これだけはだれでも呼べる)。
      AI に作らせる `aiprompt`・`aimake` は制限があっても使える (上の「AI に作らせる」)
    - 使うたびに記録し、画面の下に「Bionic Runner: ○○ がコマンドを実行しました」のように短く知らせる
    - 制限のあるアプリが呼ぶと SecurityException
  - 見本のアプリ: `samples/workspace-demo` (「作業領域の見本」。`./gradlew assembleRelease` で一緒にできる。
    ビルド済み: `dist/WorkspaceDemo-1.1.apk`)。「許可をもらう」→「作業領域に保存する」で、書いた文が
    `files/home/memo-日時.txt` に保存される。
- **通信量の設定 (1.67.0〜)** (`DataLimit`・`DataLimitActivity`)
  - 設定 → システムの「通信量の設定を開く」。SIM のデータ通信と Wi-Fi のそれぞれに、「1 か月 ○ GB まで」と
    「1 日 ○ GB まで」を決める (0 は上限なし。1 GB = 1000 MB で、Android の表示と同じ)。毎月の始まりの日
    (携帯会社の締め日) も選べる (31 日のように無い月は月末)。
  - 「1 日の上限を 1 か月から決める」を入にすると、1 日に使えるのは「1 か月の上限 ÷ その月の日数」まで
    (例: 31 GB で 31 日の月なら 1 日 1 GB)。
  - **使い方に応じて 1 日の量を調整 (1.68.0〜)**: 上の「1 か月から決める」が入のときだけ選べる。今月の昨日までに使った量から、
    今日の上限を計算し直す。
    - 残りを日数で分け直す: (1 か月の上限 − 昨日までの量) ÷ 今日を含めた残りの日数。
      31 GB の月で 1 日目を使わなかったら、2 日目は 31 ÷ 30 ≒ 1.03 GB
    - 使わなかった分をそのまま足す: 1 日分 × 今日を含めた経った日数 − 昨日までの量。
      1 日目を使わなかったら、2 日目は 1 + 1 = 2 GB
    - どちらも、使いすぎた日があればその分だけ減る (0 より下にはならない。0 なら今日は使えない)
  - 使った量は Android の記録 (`NetworkStatsManager`) から読む。「使用状況へのアクセス」の許可が要る
    (root があればボタン 1 つで `appops` で許可、無ければ Android の設定の画面を開く)。root があれば、読む前に
    `dumpsys netstats --poll` で記録を最新にする。通信の中身や行き先は見ず、量だけを読む。
  - 超えたら root で止める: 例外のアプリが無ければ `svc data disable` / `svc wifi disable` でその通信をオフにする。
    例外のアプリがあれば、その通信の出口 (SIM: `rmnet+`・`ccmni+` など、Wi-Fi: `wlan+`) で、例外のアプリと DNS
    以外の通信を iptables・ip6tables で止める (例外のアプリは通信を続けられる。うまくいかなければオフにする)。
    利用者がオンに戻しても、期間のうちはもう一度止める。「今日は制限しない」で今日の終わりまで止めずにすぐ戻せる。
  - このアプリが止めたものだけを、日 (1 日の上限) や月 (1 か月の上限) が変わったら自動で戻す。制限を切ったときも戻す。
  - 例外のアプリ (起動できるアプリから選ぶ) の通信は、使った量に数えない。
  - 5 分ごとに確かめる (上限の 9 割を超えたら 1 分ごと。9 割で 1 回通知)。Android の省電力中は間が空くことがあり、
    上限を少し超えてから止まることがある。端末を起動しなおしたら 30 秒後に確かめ直す (ファイアウォールの決まりは
    起動しなおすと消えるため)。root が無いときは、超えたら通知だけ出す。
- **バッテリー最適化モード (1.63.0〜)** (`PowerSave`)
  - 設定 → システムのいちばん上で切り替える (設定は覚えている)。電池の残りと、Android の「バッテリーの最適化」の状態も出し、
    「Android の電池の設定を開く」で Android 側の設定にも行ける。
  - 入にすると: タスクのための常駐 (KeepAliveService) を出さない (裏のタスクは Android に止められることがある) /
    root の「止めない」の見張り (`AppKeeper`) を止める / タスク マネージャー・設定の CPU 表示の自動の更新を 3 倍の間隔にする /
    X11・仮想マシンの画面 (VNC) の更新を 1 秒に約 15 回までにする。
  - Wine や追加機能を入れている途中の作業の常駐は、途中で止まると壊れるので、このモードでも出す。
  - 1.64.0 から、さらに:
    - タスク マネージャーに残すもの (窓を閉じても動くタスク・預けたコマンドプロンプト・「止めない」のアプリ・スクリプトで始めたもの) を
      入にしたときにすべて解除し、新しく登録もできない (タスク マネージャーはいつも一時停止)。窓の無いタスクは終了する。
    - ダウンロードはすべてできない (`Vm`・`AvDefs`・`LinuxIsos` の通信の入口で止める)。追加機能・Wine・Linux 環境・amd64 の環境・
      仮想マシンの ISO・ウイルスの定義の更新など。入っているものの削除と、使うことはできる。
    - X11 は入っているときだけ (X サーバーの準備のダウンロードはしない)。仮想マシンは設定によらずネットワーク無し。
    - ウイルス対策はリアルタイム保護とクイックスキャンだけ (フル・カスタムはできない)。今ある定義で端末の中だけで調べる。
    - コマンドプロンプトで自分で打つコマンド (curl など) は止めない。
- **スクリプトの停止 (1.61.0〜)** (`ScriptStop`)
  - 起動すると裏で何か (ユーザー補助のサービスなど) を始めてすぐ終わるスクリプトは、窓やタスクとして残らないので
    「タスクの終了」で止められなかった。スクリプトの初めの部分に `stop)` の分岐か「… stop」の使い方があれば、
    「スクリプト stop」で止める形とみなす。
  - デスクトップのアイコンの長押しに「⏹ 停止 (stop)」を出す。root が要るスクリプト (`id -u` を 0 と比べているもの) は
    管理者として動かす。
  - デスクトップから起動したら覚えておき、タスク マネージャーに「📜 名前」として出す。「タスクの終了」で `名前 stop` を動かす。
  - 1.62.0: `uninstall)` の分岐か「… uninstall」の使い方があるスクリプトは、デスクトップの「アンインストール」で、
    登録を消す前に `スクリプト uninstall` を動かして (root が要るものは root で) 終わるのを待つ。失敗したら出力を見せ、
    それでも登録だけ消すかを聞く。まとめてアンインストールでも同じ。
  - 1.61.1: root が要るスクリプトは、アイコンを押して「実行」しても、いつも「管理者として実行」の確認を出す
    (ふつうに実行すると「root で実行してください」で終わるだけだったため)。引数を付けて実行したときも、その引数を入れておく。
- **amd64 (x86_64) の Linux 環境 (1.60.0〜)** (`Amd64`)
  - Linux の追加機能 (x11 addons) の「amd64 (x86_64) の Linux 環境」から入れる。PC 用 (x86_64) の Alpine Linux の
    minirootfs (約 4MB) を公式の配布元から取り、`latest-releases.yaml` の SHA-256 で照合してから `files/linux-amd64/rootfs` に展開する。
  - 中のプログラムは、proot の `-q` で同梱の QEMU (x86_64 用・`libqemux8664.so`) を通して動く。中で別のプログラムを
    起動しても自動で QEMU を通るので、シェル・`apk add` で入れたものもそのまま動く。QEMU 自身のライブラリの場所は
    proot を起動するときの `LD_LIBRARY_PATH` で渡す (proot が QEMU にだけ渡し、中の x86_64 のプログラムには渡さない)。
  - 使い方: コマンドプロンプトで `amd64` (中に入る) / `amd64 uname -m` (1 つだけ動かす) / `amd64 apk add bash`。
  - 入れたあと `uname -m` を動かして、この端末で動くかを確かめる。命令を置き換えながら動くので、ふつうの Linux 環境よりずっと遅い。
  - 64bit の ARM の端末だけ (QEMU はその端末用だけを同梱しているため)。ふつうの Linux 環境とは別なので、削除しても互いに影響しない。
- **タスク マネージャーの一時停止 (1.59.0〜)** (`TermTask.paused`)
  - タスク マネージャーの上の「⏸ タスク マネージャーを一時停止」で切り替える (「▶ 再開する」で戻す。設定は覚えている)。
  - 一時停止中に開いたもの (コマンドプロンプト・窓で動くプログラム) はタスク マネージャーに残らない。
    窓を閉じたり、□ で一覧から消したりすると、プログラムも終わる (1.54 までと同じ動き)。常駐の数にも数えない。
  - 一時停止の前から動いているものは、そのまま一覧に出て、「タスクの終了」で止められる。
  - X11・仮想マシン・root の「止めない」(端末のふつうのアプリ) は、一時停止と関係なく今までどおり。
- **「Bionic Runner の使い方」(1.58.0〜)** (`Tutorial`・`CatView`)
  - デスクトップの「Bionic Runner の使い方」(最初から入っている) を開くと、案内役の黄色いネコが出てくる。
    文を読むだけでなく、本物の画面で、ネコが指している場所を実際に押したり、キーボードで打ったりして進む。
  - 内容 (全 11 手順): スタートメニューの開け閉め → 「C:\ コマンド」でコマンドプロンプトを開く →
    `echo hello` と打って送信 → 「▤ タスク」でタスク マネージャー → 「デスクトップ」で戻る → 「📁 ファイル」。
  - 案内中は画面に薄い幕がかかり、押す場所だけが明るく抜けて、黄色い枠が脈打つ。ネコは片手でその場所を指し、
    吹き出しで話す (しゃべる間は口が動き、ときどきまばたきする)。吹き出しは、押す場所と反対の側に出る。
  - 案内にない動き (光っていない所を押す・戻るボタンで別の画面へ行くなど) をすると「使い方の途中です」と出て、
    「続ける」(案内している画面へ戻る) か「やめる」を選べる。吹き出しの「やめる」でもやめられる。
  - ネコは、もらった三面図 (正面・横・後ろ) をもとに図形で描き直した (元の絵は 200×200 と小さく、拡大するとぼやけるため)。
    黄色の体・こげ茶のふち・ピンクの耳の内側・おでこの白い 3 本線・ω の口・巻いたしっぽ。
  - アプリのアイコン: 「>_」の右上に、ネコの顔を小さく入れた。
- **ソースコードの復元 (逆コンパイル) (1.56.0〜)** (`DecompileActivity`・`Decompilers`)
  - デスクトップの「ソースコードの復元」か、Linux の追加機能の「ソースコードの復元を開く」から使う。
    ① ファイルを選ぶ → ② 保存先のフォルダを選ぶ (Android のフォルダ選択。次回も覚えている) → ③ 復元を始める。
    できたものは、選んだフォルダの中の「名前_source」フォルダに入る。大きいファイルは時間がかかる (「中止」で止められる)。
  - ファイルの中身を見て、道具を選ぶ:

    | ファイル | できるもの | 道具 (Linux の追加機能) |
    | --- | --- | --- |
    | APK・分割 APK (.apks・.xapk・.apkm・.aab)・dex・jar・class | Java のソース (Kotlin のアプリも Java の形) とリソース | jadx 1.5.6 |
    | .NET の exe・dll (C#・VB.NET などで作ったもの。PE の CLI ヘッダーで見分ける) | C# のソースとプロジェクト (.csproj) | ILSpy (ilspycmd 11.2) |
    | ネイティブの exe・ELF・.so・macOS のもの (C・C++・Rust・Go など) | 関数ごとの「C に近い形」の読み物 (.c) と、取り込む関数・文字列などの一覧 | radare2 6.1 (`pdc`) |

  - **元のソースそのものは戻らない**: コメント・変数の名前・書き方は失われている。ネイティブのものは C に近いだけの読み物で、
    そのままではコンパイルできない。C# にできるのは .NET で作ったものだけ (C で作った exe や ELF は C# にはできない)。
  - 他の人のソフトの解析は、利用規約で禁止されていることがある。自分で作ったものや、許可のあるものに使う (画面にも書いてある)。
  - ファイルは Linux 環境の中 (`/root/decompile`) に写して復元し、終わったら消す。端末の外へは送らない。
  - 道具の入れ方: radare2 と、Java・.NET の実行環境 (openjdk21-jre-headless・dotnet10-runtime) は Alpine の公式の配布元から apk で入れる。
    jadx は Maven Central と Google Maven から部品 57 個を、ILSpy は NuGet から ilspycmd.any を取り、どれも 1 つずつ
    SHA-256 で照合する (合わなければ消して止まる)。全部そろってから「入っている」の印 (Linux 環境の `/etc/bionic-runner/br-jadx`・`br-ilspy`) を作る。
  - 1.56.1: 1.56.0 では「入っている」の印に apk の仮の包み (`apk add -t`) を使っていたが、Alpine 3.24 の apk で
    「1 error」になって jadx と ILSpy が入らなかったのを直した。印はふつうのファイルにし、前の版が残した仮の包みは入れ直すときに片付ける。
  - 1.56.2: 「1 error」の本当の原因は、Java の証明書などの後処理 (トリガー) が proot の中で失敗することだった
    (パッケージ自体は入っている)。apk が error を返しても、入れるものが全部入ったかを 1 つずつ確かめ、入っていれば先へ進むようにした
    (すべての追加機能で同じ)。SHA-256 の照合はそのまま。
  - 1.78.0: 一部の端末で jadx が `Failed to mark memory page as executable - check if grsecurity/PaX is enabled` で
    止まるのを直した。その端末は、アプリが名前の無いメモリを実行できる形にすること (SELinux の execmem) を禁じていて、
    Java の JIT が起動の確認で終わってしまう。補助ライブラリ `libbrwx.so` (`native/brwx.c`) を Linux 環境の
    `/usr/local/lib` に置き、`/usr/local/bin/java` などの包みが `LD_PRELOAD` で読み込ませる (`JvmWrap`)。
    実行の印が断られたときだけ、その範囲を memfd (メモリの中のファイル) の共有のメモリに写し替える
    (Android の ART の JIT と同じ仕組みなので許される)。断られない端末では何もしない。jadx 以外の `java`・`javac` などにも効く。
    64bit の ARM と x86_64 だけ。試験は、`BRWX_FORCE=1` (いつも写し替える) で Alpine (aarch64, musl) の OpenJDK 21 を動かして確かめた。
- **パソコンのような同時実行とタスク マネージャー (1.55.0〜)** (`TermTask`・`TaskManagerActivity`)
  - Android は、□ (最近使ったアプリ) で別のアプリに切り替えたり、一覧から消したりすると、アプリの画面と一緒に
    中のプログラムも止めてしまう。パソコンでは、プログラムは「タスクの終了」を押すまで止まらない。これに合わせた。
  - プログラムは窓 (画面) ではなくアプリ全体が持つ (`TermTask`)。窓は中身を映すだけなので、窓を閉じても、
    □ で一覧から消しても、プログラムは動き続ける。窓を開き直すと、続きがそのまま映る。
  - デスクトップから「実行」した登録済みのプログラムは、1 つずつ**別の窓**で動く (それぞれが □ の一覧の別の項目になる)。
    いくつも同時に動かして、□ や「▤ タスク」で切り替えられる。Windows のプログラム (Wine) の画面は今まで通り X11 に出る。
    root が要る静的リンクの ELF と「管理者として実行」は、今まで通りコマンドプロンプトで動かす。
  - コマンドプロンプトも、窓を閉じてもシェルと中のプログラムは止まらない。開き直すと、それまでの表示と、
    閉じていたあいだの出力の続きが出る。止めるのは、上の「✕ 終了」か、タスク マネージャーの「タスクの終了」。
  - 窓の下のボタン: 「▁ 最小化」(裏に回すだけ)・「▤ タスク」・「✕ 閉じる」(動いていれば「タスクの終了」か「窓だけ閉じる」かを選ぶ)。
  - **タスク マネージャー** (デスクトップのタスクバーの「▤ タスク」・常駐の通知をタップ): コマンドプロンプト・窓で動く
    プログラム (動いている時間つき)・X11・仮想マシンの一覧。「切り替え」でその窓を前に出し、「タスクの終了」で止める。
    仮想マシンは「シャットダウン」(中の OS に電源ボタンを伝える) と「強制終了」を選べる。下に「すべて終了」もある。
  - タスクがあるあいだは常駐 (通知「N 個のタスクが動いています」) を出す。これが無いと、裏に回ったときに Android が
    アプリごとプログラムを一時停止してしまう。タスクが全部終わると、常駐も自動で終わる。
  - 端末の電源を切ったときや、Android が (メモリ不足などで) アプリを強制的に止めたときは、パソコンの電源を切ったのと同じく止まる。
  - **端末のふつうのアプリ (1.57.0〜、root が要る)** (`AppKeeper`): タスク マネージャーの「Android のアプリ (root)」で
    「アプリの一覧を読み込む」を押すと、動いているアプリ (ホーム画面に出るもの) が並ぶ。
    - 「切り替え」でそのアプリを前に出し、「タスクの終了」で強制停止する (`am force-stop`)。
    - 「止めない」を入にすると、Android がそのアプリを止める 3 つの仕組みを外す:
      裏に回ったアプリの一時停止 (root の見張りが 10 秒ごとに、そのアプリのプロセスの `cgroup.freeze` を解く)・
      スリープ中の省電力 Doze (`cmd deviceidle whitelist +パッケージ`)・裏での実行の制限
      (`cmd appops set … RUN_ANY_IN_BACKGROUND allow`・`am set-standby-bucket … active`)。切にすると元に戻す。
      見張りは 1 つだけで、このアプリが終わっても動き続け、「止めない」のアプリが無くなると終わる。端末を再起動したあとは、
      このアプリを開いたときに動き出す。
    - 「全体の一時停止を切る」: 開発者向けオプションの「キャッシュされたアプリの実行を停止」と同じ設定
      (`settings put global cached_apps_freezer disabled`)。すべてのアプリに効き、いちばん確実。端末の再起動で反映される。
    - できないこと: 見えなくなると自分で止まるアプリ (ゲームや動画のアプリなど。アプリ自身の作り) と、メモリが足りないときに
      Android がアプリを終わらせること。root が無いと、Android の決まりでほかのアプリは見えない。
  - 1.56.3: アプリを更新したあと、コマンドプロンプトを一度も開かずにデスクトップから Windows のプログラムを動かすと、
    「Wine は使えません (Box64 が使えない)」と出ていたのを直した。アプリの部品の場所は更新のたびに変わり、wine などの起動用の
    スクリプトはコマンドプロンプトを開いたときにしか作り直していなかった。別の窓で動かすときも、先に作り直すようにした。
- **Android の実行の形を「実行ファイル」から開く (1.54.0〜)** (`AndroidFormats`)
  - **dex** (`.dex` と、中に `classes.dex` がある `.jar` / `.zip`): dex の中の method_ids から、実行の入口
    (`public static void main(String[])`) を持つクラスを探して選んでもらい、端末に入っている Android の実行環境 (ART) の
    `app_process` で実行する (`CLASSPATH=… app_process /system/bin クラス 引数`。出力はコマンドプロンプト)。
    Android 14 から書き換えられる dex は読み込めないので、写したものを読み取り専用にする。ART の作業の場所
    (`ANDROID_DATA`) はアプリの一時フォルダにする。画面 (Activity) を持つアプリの部品は、APK としてインストールしないと動かない。
    PC で、d8 で作った dex と、それを入れた jar から main のあるクラスだけを正しく見つけることを確かめた。
  - **共有ライブラリ** (`.so`。ローダの指定の無い ELF。中にローダの指定があるものは今まで通り実行ファイルとして動かす):
    外から呼べる関数 (動的シンボルの表の、定義された FUNC の GLOBAL・WEAK) の一覧から 1 つ選ぶと、同梱の小さな道具
    `libbrsocall.so` (`native/brsocall.c`。4 種類の CPU 向け) が `dlopen` で読み込んで、その関数を main と同じ形
    (`int 関数(int argc, char **argv)`) で呼び、戻った値を出す。「読み込むだけ」も選べる (初期化の処理だけが動く)。
    JNI の関数 (`Java_…`・`JNI_OnLoad`) は Java から呼ぶものなので並べない。端末のアプリの部品と CPU の種類が違う .so は
    読み込めないので、そう出す。root で動いていないと、Android の制限 (アプリのデータの場所のファイルを実行の形で読み込めない)
    で読み込めないことがある。PC で、ARM64・ARM 32bit・x86_64 の .so から関数の一覧を読めることと、道具が関数を呼べることを確かめた。
  - **分割 APK のまとめ** (`.apks`: bundletool の出力。`splits/` の中を使い、古い端末用の `standalones/` は使わない・
    `.xapk`・`.apkm`): 中の APK を取り出し、本体 (base) から名前・パッケージ・版・署名・注意が必要な権限を読み、すべての APK の
    実行できる部分を調べてから (危険な記述があれば赤い画面)、まとめてインストールする。root があれば `pm install-create` の
    セッションに 1 個ずつ `cat` で流し込んで `pm install-commit` (確認の画面なし)、無ければ Android の PackageInstaller の
    セッションで入れる (確認の画面は Android が出す)。`.xapk` の追加データ (`Android/obb/<パッケージ>/`) も
    `/sdcard/Android/obb/` に置く (root が無いときは、アプリがそこに書けるときだけ)。新しい `.apkm` は暗号化されていて読めないことがある。
  - Android App Bundle (`.aab`) はそのままでは入れられない (bundletool で APK にして、署名し直す必要がある)。
- **いろいろな形式のファイルを「実行ファイル」から開く (1.51.0〜)** — ELF・Windows の exe・圧縮ファイル以外に、次の形式を
  見分けて動かす。要るもの (Wine・Linux の追加機能の言語・DOSBox) が入っていなければ、そう出して「追加機能を開く」へ案内する。
  動かす前に、危険な操作の記述が無いかも調べる (見つかれば、確認の画面に並べる)。
  - **Linux のパッケージ** (`PackageFormats`。インストールの手順のスクリプトは動かさず、中のファイルだけを取り出す):
    - `.deb` (Debian・Ubuntu): ar の形の中の `data.tar.*` を取り出す
    - `.rpm` (Fedora・openSUSE など): 先頭・署名の見出し・本体の見出しを読み飛ばし、圧縮した cpio を取り出す
    - AppImage: 起動用の ELF の終わり (節の見出しの表の終わり) から後ろの SquashFS を切り出す (FUSE を使わない)
    取り出したものは、ふつうの圧縮ファイルと同じ流れで展開して登録する (中の実行ファイルを選ぶ・glibc 用なら同梱の
    glibc で動かす・x86_64 用なら Box64 で動かす)。PC で、Debian の `hello` (arm64)・Fedora 45 の `tree` (aarch64、
    zstd の cpio)・`appimagetool` (aarch64) の AppImage から、中身を正しく取り出せることを確かめた
    (zstd で圧縮した SquashFS は、PC の 7-Zip 23.01 では開けなかった。アプリの 7-Zip 26.06 で開けるかは未確認で、
    開けなければその旨を出す)。
  - **Windows のもの** (Wine で。ファイルを D: ドライブに写して動かす): `.msi` (`msiexec /i`)・`.bat` / `.cmd`
    (`cmd /c`)・`.vbs` (`cscript`)・`.reg` (`regedit`。Wine の Windows の環境のレジストリに書き込むことを、先に知らせる)。
  - **MS-DOS のプログラム** (Linux の追加機能の DOSBox で。X11 の画面に出る): `.com` と、MZ で始まるが PE の見出しが
    無い `.exe` (16bit の DOS や Windows 3.x の形)。DOSBox が扱えるよう 8.3 の名前にして `/root/dos` に写す。
  - **Linux 環境の言語のソース** (ファイルを `/root/run` に写して、コマンドプロンプトで動かす): Ruby・Perl・PHP・Java
    (`.java` を 1 つ・`.jar`。`.jar` は「X11 の画面で」も選べる)・C・C++・Rust・Haskell・Elixir・Nim・Zig・Scheme・
    Common Lisp・Racket・Raku・Fortran・COBOL・D・Ada・OCaml・Hare・Tcl・R。C・C++・Rust・Nim・Fortran・COBOL・Ada は、
    コンパイルしてから動かす。`/run` で動かせる言語 (Python・JavaScript・TypeScript・Go・Lua・sh・HTML) は今まで通り。
  - 入れていないもの: PowerShell の `.ps1` (Wine に PowerShell が無い)、ショートカットの `.lnk`、Microsoft Store の
    `.msix` / `.appx` (Wine が対応していない)、Flatpak・Snap (それぞれの仕組みが要る)。
- **Windows Script File (.wsf)** — 「実行ファイル」で .wsf を選ぶと、Wine で動かす。
  Wine 10 の cscript / wscript は .wsf に対応していないので、アプリが .wsf (XML) を読み、選んだ job を
  1 つの .js / .vbs にまとめて (`WsfFile`) D: ドライブに置き、Wine の cscript (メッセージボックスなど画面を
  使うものは wscript。X11 の画面に出る) で動かす。`<object>` は先頭でオブジェクトを作る文に、
  `<resource>` は getResource("id") になる。job が複数あれば選ぶ。
  - 動かす前に、ほかのファイルと同じ検査に加えて、スクリプトの危険な使い方 (ネットから取ってきて保存・起動、
    自動起動への登録、スタートアップへの配置、難読化した中身の実行、一括削除、保護機能の停止) を探す。
    見つかれば **赤い警告画面**、見つからなくても初めて見る中身なら **青いスマートスクリーン**
    (発行元は「不明な発行元」。job・言語・使うオブジェクトの一覧を「詳細情報」に出す)。
  - 動かせないもの (理由を出す): 1 つの job に JScript と VBScript が混ざっているもの、`src=` で別のファイルを
    読み込むもの、暗号化されたスクリプト (.encode)、JScript・VBScript 以外の言語。
  - Wine の制限への対応: Wine の cscript は UTF-16 のスクリプトを読まず、ほかは Windows の文字コードで読むので、
    JScript は英数字だけ (`\uXXXX`) にし、VBScript は Windows の文字コードで書く (日本語の環境なら Shift_JIS、
    そうでなければ日本語は ?。Wine の VBScript では `ChrW` が使えない)。また、Wine の VBScript は、かっこ無しの
    呼び出しの行が CR LF で終わると何もしないので、改行は LF にする。日本語を出すスクリプトは、Wine の
    「日本語の環境で動かす」をオンにすると正しく出る。
  - 確かめたこと (PC の上の qemu で、APK と同じ Box64 0.4.4・同じ wine.sh): `samples/windows/wsf/hello.wsf` の
    JScript と VBScript の job が動き、日本語の環境では日本語も正しく出た。`redscreen-test.wsf` は「危険」になる。
- **コマンドプロンプト (root シェル)** — Windows 風の命令 `dir` `cd` `type` `copy` `move` `ren`
  `del` `md` `rd` `cls` `ver` が使える (`help` で一覧)。プロンプトには今いるフォルダが出る。
  中身は Linux のシェルなので、区切りは `/`、ドライブ名は無い。
  入力欄で `/su` と打つと root モード、`/exsu` と打つと普通のモード (アプリの権限) に切り替わる
  (シェルを起動し直す。選んだモードは次回も使う)。
  シェルが root でないとき (制限モードや、root のシェルが作業領域に入れず root を使わずに
  起動し直したとき) でも、`sudo コマンド` か「root で実行」ボタンで、そのコマンドだけ
  root 権限 (su 経由) で実行できる。root 側でも `dir` などの命令と同梱の `7z`・`yara` が使える。
  端末が root 化されていなければ使えない。
- **エクスプローラー** — root 権限で端末のどこでも見られるファイル画面。テキストは表示、
  バイナリは先頭を 16 進表示する。内部ストレージ・外部 SD カード・アプリの作業領域では
  新規作成・名前変更・コピー・移動・削除・テキスト編集ができる。**システム領域は閲覧のみ**
  (誤操作で端末が起動しなくなるのを防ぐため。変更したい場合はコマンドプロンプトで行う)。
  システム領域のファイルを編集できる場所へコピーすることはできる。
  「選択」(または長押し →「選択」) で複数を選び、まとめてコピー・移動・削除・圧縮できる。
  圧縮は zip か tar.gz で、1 つにまとめることも、1 個ずつ別の圧縮ファイルにすることもできる。
  圧縮ファイルは長押し →「解凍」で、同じ場所に新しいフォルダを作って展開する
  (tar・tar.gz・tar.xz・tar.bz2・zip と、圧縮しただけの .gz / .xz / .bz2)。
  root が無い場合、内部ストレージの編集には「全ファイルへのアクセス」の許可が必要
  (未許可なら開いたときに案内が出る)。
  - **制御文字の表示 (1.52.0〜)**: ファイルを開いた画面の下の「制御文字」のボタンで、見えない制御文字 (0x00〜0x1F・0x7F) を
    1 文字の大きさの記号 (Unicode の Control Pictures: ␀ ␁ … ␛ … ␟ ␡) で表示するか、今まで通り (16 進表示の右の欄は「.」、
    文字の表示は「□」など) にするかを切り替える (既定は記号。設定は覚える)。例えば Linux の実行ファイル (ELF) の先頭は
    「.ELF....」ではなく「␡ELF␂␁␁␀」と出る。改行とタブ、改行の前の CR (CRLF) はそのまま。文字のファイルに制御文字が
    あって記号に置き換えたときは、そのまま保存すると中身が変わってしまうので編集できなくする (「そのまま」に切り替えると編集できる)。
- **検知 (実行ファイルの簡易検査)** — 実行ファイルを開くと、端末を壊したりデータを消したりする
  操作の記述がないか調べる。見つからなければ緑の「スマホが保護されました」を表示してそのまま
  実行できる。見つかれば赤い警告画面で実行を止め、「詳細」で内容を確認したあとの
  「それでも実行」でだけ実行できる。設定で切ることもできる。
- **zip.exe (圧縮・解凍アプリ)** — デスクトップに最初から入っている。ファイルを選んで zip に
  まとめ、パスワードを付ければ AES-256 で暗号化する (WinZip と同じ方式。WinZip・7-Zip・
  Windows 11 のエクスプローラーなどで開ける)。圧縮ファイルを開くと中身の一覧を表示し、
  選んだフォルダへ解凍する。パスワード付きの zip は AES (128 / 192 / 256) と古い方式 (ZipCrypto) の
  どちらも解凍できる。受け渡しは Android のファイル選択画面を通すので、root も
  「全ファイルへのアクセス」の許可も要らない。エクスプローラーの圧縮・解凍でも同じ暗号化が使える。
  zip の決まりで、暗号化されるのは中身だけで、ファイルの名前と大きさは見える。
  パスワード付きで作れるのは合計 4GB・1 個 4GB まで。暗号の計算は Android 標準の機能
  (AES・HMAC-SHA1) だけで行い、外部のライブラリは使っていない。
  - 1.54.1: 「圧縮して保存…」のボタンが出ていなかったのを直した (横に並べた「クリア」が横幅いっぱいの設定のままで、
    幅を分け合う側の「圧縮して保存…」の幅が 0 になっていた)。「実行ファイル」で開いた圧縮ファイルに実行できるものが
    無かったとき (中のファイル何個に…と出るとき) と、パスワード付きだったときは、「zip.exe で解凍」のボタンを出し、
    押すとその圧縮ファイルを zip.exe で開いて、好きな場所に解凍できる (元のファイルは、押すまでアプリのキャッシュに取っておく)。
- **いろいろな形式の圧縮と解凍 (7-Zip 同梱)** — zip.exe・エクスプローラー・「実行ファイル」のどれでも、
  zip・tar・gzip 以外の形式を同梱の 7-Zip 26.06 (`native/build-7zip.sh` でビルドした `7zz`) で扱う。
  - 解凍できるもの: 7z・rar (RAR5 を含む)・zip・tar (gz / xz / bz2 / zst / lzma)・cab・iso・msi・
    wim・deb・rpm・cpio・lzh・arj・dmg・xar・chm・squashfs・仮想ディスク (vhd / vmdk / qcow2) など。
  - 作れるもの: zip・7z・tar.gz・tar.xz・tar.bz2・tar。パスワードを付けられるのは zip (AES-256) と
    7z (AES-256。ファイルの名前の一覧も暗号化する)。rar は作れない (unRAR のライセンスの制限)。
  - **exe の解凍**: インストーラー (NSIS など) や自己解凍形式の exe は、エクスプローラーで長押し →
    「解凍」、または zip.exe で中身を取り出せる。「実行ファイル」から選んだ場合は、展開した中に
    Linux / Android 用の実行ファイルがあればそれを登録できる。
    ただし **Windows 用のプログラムを Linux 用に変換することはできない** (命令は同じ CPU 用でも、
    呼び出す OS の機能がまったく違うため。Wine のような互換層が要り、このアプリには入っていない)。
    インストーラーでも自己解凍形式でもない普通の exe は、解凍もできない。
  - コマンドプロンプトでは `7z x ファイル`・`7z a 名前.7z 対象`・`7z l ファイル` がそのまま使える。
  - 7-Zip は LGPL (一部 BSD)。RAR の展開部分には unRAR の制限 (RAR 圧縮の再現に使わないこと) が付く。
    ライセンス文は 7-Zip のソース配布物の `DOC/License.txt`・`DOC/unRarLicense.txt` にある。
- **ソースをそのまま実行 (`/run`)** — HTML・JavaScript・TypeScript・JSX・Go・Python・Lua・
  シェルスクリプトのファイルを、コンパイルなしで実行する。コマンドプロンプトで `/run game.go`
  と打つか、エクスプローラーでファイルを長押し →「実行」。2 つのモードを選べる
  (`/run game.go game`・`/run game.go run` で指定もできる)。
  - **ゲームモード**: 画面で動かす。HTML / JS / TS はアプリの中のブラウザ部品で画面いっぱいに表示する
    (JS / TS だけのファイルにはキャンバスを用意する)。Go / Python / Lua / sh は、色やカーソル移動を
    使える文字端末の画面で動く。どちらも下に操作ボタン (矢印・Space・Enter・Z・X など) が並ぶ。
    プログラムに誤りがあれば、画面にエラーと、その行に印を付けたコードを表示する。
  - **実行モード**: コマンドプロンプトで動かし、出力のあとに終了コードを表示する
    (`print(a)` → `a` / `exit 0`)。JS / TS では `print` と `console.log` が使える。
    30 秒たっても終わらないページは止める。
  - 処理系: JS / HTML は Android の WebView、TS は同梱の TypeScript 5.9 で変換 (型の検査はしない)、
    Go は yaegi (インタープリタ。標準ライブラリと `golang.org/x/term` が使える)、Python は
    MicroPython 1.26 (標準ライブラリは一部だけ。pygame や tkinter などは無い)、Lua は 5.4。
    外部のパッケージ (npm・pip・`github.com/...`) は使えない。
  - C / C++ / Rust / Java などコンパイルが要る言語は実行できない (実行ファイルにしてから
    「実行ファイル」で選ぶ)。言語は `Lang.java` の表に 1 行足せば増やせる。
  - Go の処理系は 1 個 20MB あるので、32bit の x86 用は入れていない。
  - サンプル: [`samples/run`](samples/run) (落ち物ゲームの Go 版・JS 版と、各言語の hello)。
  - **ファイルの選択とダウンロード (ゲームモード, 1.77.0〜)** (`WebFiles`): `<input type="file">` で Android の
    ファイルを選ぶ画面を開く (複数・`accept` の種類にも対応)。ダウンロードは、http / https のものは Android の
    ダウンロード (通知付き) で「ダウンロード」フォルダへ。ページの中で作ったもの (`a.download` と `blob:`・`data:` の
    URL。セーブデータの書き出しなど) は、`harness.js` が受け取ってアプリが「ダウンロード」フォルダに書く
    (Android 10 からは許可なし)。`URL.revokeObjectURL` をすぐ呼ぶ書き方でも保存できる。
  - **Firebase (調べた結果, 1.77.0)**: ページは `file://` で開くので、Origin は `null` になる。
    - 使える: Firebase の JavaScript SDK を gstatic から読み込む (`Access-Control-Allow-Origin: *`)、
      Cloud Firestore・Realtime Database・Cloud Storage・Authentication の REST (`Origin: null` を許す応答を確かめた)。
      Auth はメールとパスワード・匿名・カスタムトークンのログインが使える。
    - 使えない: Google などのポップアップ / リダイレクトのログインと電話番号のログイン (SDK が http / https のページかを
      確かめる。Google はアプリの中のブラウザ部品でのログインも断る)、Analytics (Cookie が使えない)、
      Cloud Messaging (Service Worker と Push が無い)、App Check (reCAPTCHA は登録したドメインが要る。
      App Check を「必須」にしたプロジェクトでは Firestore なども断られる)。
    - API キーに「HTTP リファラーの制限」を付けていると断られる (ファイルのページはリファラーを送らない)。
    - 拡張 (とても大きな数) の Big は、そのままでは Firestore に入れられない。`String(x)` で入れて `big(値)` で戻す。
    - Linux 環境の Node.js (追加機能) なら、`firebase-tools`・`firebase-admin` もふつうに使える。
  - **JSX (`.jsx`, 1.77.0〜)**: TypeScript の変換器で JavaScript に直して動かす。React は無いので、JSX は
    本物の DOM の要素になる (`document.body.append(<div>…</div>)`)。`React.createElement`・`ReactDOM.render`・
    `ReactDOM.createRoot(…).render(…)` も同じ働きにしてある (フック (useState など) は無い)。
  - **拡張 HTML・JS・JSX (とても大きな数, 1.77.0〜)** (`BigJs`・`assets/run/bignum.js`) — 追加機能の
    「プログラミング言語」で入れる (アプリに入っているのでダウンロードは無く、オンにするだけ)。
    拡張子 `.bhtml`・`.bjs`・`.bjsx` のファイルは、数が Infinity にならない: `1e200 * 1e200` は `1e+400`。
    - 1.8e+308 を超えた数 (と 5e-324 より小さい数) は「仮数 × 10^指数」(指数は ±9e15 まで、仮数は約 15 桁) で持つ。
      ふつうの範囲の数は今までどおりの number。
    - 動かす前に、ソースの `+ - * / % **`・比べる式・`+=` など・`++ --`・`-x`・`typeof`・`1e400` のような数・
      `Number()`・`parseFloat()` を、大きな数の計算に書き換える (同梱の TypeScript 5.9 の変換器を使う)。
      `Math.pow`・`floor`・`log10`・`max` など、`isFinite`、`JSON.parse` (保存した `"1e+400"` を数に戻す) も対応。
    - 道具: `bigFormat(x)` (1.23K・4.56Qa…)、`bigFormat(x, "ja")` (1.23万・4.56億…無量大数)、
      `bigFormat(x, "sci")`、`big("1e500")`、`big.cost(基本, 倍率, 持っている数, 買う数)`、
      `big.buyMax(お金, 基本, 倍率, 持っている数)`、`big.log10`・`big.cmp`・`big.isBig`。
    - 拡張 HTML: ページの中の `<script>` と、同じ端末の `.js` (`src="logic.js"`) を書き換えてから、ページの最後で
      順に動かす。`onclick="…"` などの要素に書いた処理も書き換える。`type="text/babel"`・`text/jsx` の中では JSX も
      書ける。ネットから読み込むスクリプト (CDN) と `data-bignum="off"` を付けたものは、そのまま動く。
    - 書き換えないもの: `eval`・`new Function`・ビット演算 (`|` `&` `<<` など)。計算はふつうの数倍遅い。
    - 見本: [`samples/bignum/clicker.bhtml`](samples/bignum/clicker.bhtml) (数が 1e+308 を超えても止まらないクリッカー)。
- **画面の上への表示と自動操作 (`br` コマンド)** — 実行したプログラムが、ほかのアプリの上に文字を出したり
  (通信速度の常時表示など)、画面に出ているボタンを探して押したり (自動操作の bot) できる。
  `br overlay set 名前 文字`・`br ui click 文字`・`br ui dump`・`br tap X Y`・`br swipe`・`br key back`・
  `br net`・`br kill パッケージ名` など (`br help` で一覧)。シェルスクリプトからはそのまま、
  C や Go からは `br` を外部コマンドとして呼ぶか、環境変数 `BR_API` の窓口へ直接つなぐ。
  - 既定ではオフ。設定 → 個人設定 →「自動操作と画面上の表示」でオンにする
    (ほかのアプリを勝手に操作できる強い機能なので、信頼できるプログラムを動かすときだけ)。
  - 表示には「他のアプリの上に重ねて表示」の許可、画面の読み取りとボタン押しにはユーザー補助の
    有効化が要る。タップ・スワイプ・戻るなどは、root が使えればユーザー補助なしでも動く。
  - 使っているあいだは通知を出して常駐し、別のアプリを前面にしても動き続ける。通知の「停止」で終わる。
  - 押せるのは、文字か説明が付いているボタンだけ (絵だけのボタンは見つけられない)。
  - サンプル: [`samples/br`](samples/br) (通信速度の表示、「閉じる」ボタンの自動タップ)。
- **実行中のアプリケーションをすべて終了** — デスクトップのタスクバーの「■ すべて終了」か、
  自動操作の bot などが動いているあいだに出る通知の「すべて終了」で、Bionic Runner から動かしている
  プログラムをまとめて止める。広告を閉じる bot などを止めるのに、それぞれのコマンドプロンプトへ
  行かなくてよい。止めるのは、すべてのコマンドプロンプトで実行中のプログラム (その子や孫も。
  root で動かしたものは su 経由で)・画面の上の表示 (br overlay)・X11 と Linux のアプリ・仮想マシンや
  ゲームの画面・切り離して動かしたまま残ったもの。コマンドプロンプト自体は残り、プロンプトに戻る。
  Linux の追加機能のインストールなど apk の作業は、Linux 環境が壊れないよう止めない。
  通知の「表示だけ停止」は、これまでの「停止」(画面の上の表示を消すだけ)。
- **アプリの強制終了** — 設定 →「プログラム」→「Android アプリを強制終了…」で選んだアプリを止める。
  root があればその場で止め、無ければ Android の「アプリ情報」を開く (そこの「強制停止」を押す)。
  プログラムからは `br kill パッケージ名`。
- **仮想マシン (セキュリティ研究用)** — デスクトップの「仮想マシン」から、怪しいプログラムを
  端末から切り離された使い捨ての Linux (Alpine Linux の virt 版) の中で動かせる。
  CPU は ARM64 (端末と同じで速め) と x86_64 (PC 用のプログラムを中で動かす。遅め) から選べる。
  中身は CPU エミュレータ QEMU (`qemu-system-aarch64`・`qemu-system-x86_64`。Termux の Android 用ビルドを
  `fetch-qemu.sh` で取得して同梱) で、root は要らない (QEMU はアプリの権限で動く)。
  - 切り離し方: 中は別の OS (自分専用のカーネル)。ディスクを持たずメモリの上だけで動くので、
    電源を切ると中で起きたことはすべて消え、毎回まっさらな状態から始まる。ネットワークは既定で無し。
  - 調べるファイルは「共有フォルダ」(`files/home/vm-share`。エクスプローラーの「アプリの作業領域」から
    見える) に入れる。中からは読み取り専用のディスク (`/dev/vdb1`) に見え、中から書き換えはできない。
  - Alpine Linux (約 90MB) は APK に入れず、初めて使うときに公式サイトから取ってきて、
    公式の SHA-256 で確かめる。
  - ネットワーク有りでも起動できるが、そのときは QEMU の NAT の仕組み上、中から `10.0.2.2` 経由で
    端末の 127.0.0.1 で待ち受けているものにも届く (起動前に警告する)。マルウェアは無しで動かす。
  - 普段は CPU を真似て (TCG) 動かすので、起動には 1〜数分かかる。64bit の ARM 端末だけで使える。
  - **KVM の診断** (1.44.0〜): 端末の CPU の仮想化の機能 (`/dev/kvm`) を使えるかを、仮想マシンの画面の
    「KVM の診断」で確かめる。以前は `/dev/kvm` に書き込み権限があるだけで KVM を使おうとしていたが、
    権限が `crw-rw-rw-` でも SELinux に拒否されることがあるため、実際に開いて確かめる形に変えた。
    1. CPU のコアの種類を調べる (`/sys/devices/system/cpu/cpu*/regs/identification/midr_el1`。読めなければ
       `/proc/cpuinfo`)。Tensor G3 (Pixel 8) なら Cortex-A510 ×4・A715 ×4・X3 ×1 のように、種類ごとにまとめる。
    2. `/dev/kvm` をアプリの権限と root (使えれば) の両方で開き、仮想マシンと仮想 CPU を作って、
       仮想 CPU で命令を 4 つ実際に動かすところまで確かめる (`native/brkvm.c` → `libbrkvm.so probe`)。
       失敗したら、どの段階で何の理由 (errno) かを出す。プロセスの SELinux の文脈と `/dev/kvm` のラベルも出す。
    3. Alpine Linux を KVM で 2 回ずつ (1 回 45 秒まで) 起動して、「login:」が出るまでの秒数と、毎回起動できたかを
       比べる: コアの種類ごとに固定し、仮想 CPU を 1 個・(一番よいまとまりで 2 個)・そのコアの数 (最大 4) で。
       一番よいまとまりでは、性能カウンタ (PMU) 無し・待ち時間の記録 (steal time) 無しも試し、固定しない場合も 1 つ。
       止まったときは、中の Linux の起動の記録の最後の 12 行を出す (診断のときだけ quiet を外し、earlycon で
       起動のごく最初から出させる)。時間切れのときは、QEMU の監視の画面 (`-monitor unix:…`) に `libbrkvm.so hmp` で
       つないで、仮想 CPU の一覧と各仮想 CPU の命令の場所 (PC)・状態 (PSTATE) を出し、`libbrkvm.so threads` で
       QEMU のスレッドごとの状態 (動いている・眠っている・何を待っているか)・CPU の時間・いたコアも出す。
       コアの固定は `libbrkvm.so pin <コア> -- qemu…` (QEMU を起動する前に自分をそのコアに固定する。
       QEMU のすべてのスレッドに引き継がれる)。
    4. 毎回起動できた設定のうち、固定したもの・仮想 CPU が多いもの・速いものの順で選んで保存する。
       アプリの権限で使えたときだけ、普段の起動 (「3. 起動」) でも KVM を使う (起動の前に毎回すばやく確かめ、
       使えなくなっていれば CPU を真似る形に戻す)。root でしか使えなかったときは、この Alpine の仮想マシンでは使わず
       (QEMU を root で動かすことになるため)、下の「ARM64 の ISO を動かす仮想マシン」で使う。「KVM を使わない」で設定を消せる。
    - **保護モードの KVM (pKVM)** (1.44.1〜): Pixel 8a (Tensor G3、Android 17) の診断では、`/dev/kvm` は
      アプリの権限では SELinux に拒否され (`untrusted_app` から `kvm_device` を開けない)、root (`u:r:magisk:s0`)
      なら開けて、仮想 CPU で命令も動いた。しかし QEMU は起動直後に `kvm_set_phys_mem: error registering slot:
      Operation not permitted` で止まった (コアを固定してもしなくても同じ)。Android の KVM は保護モード (pKVM) で
      動いていて、「読み取り専用のメモリ領域 (`KVM_MEM_READONLY`)」の登録などを拒否するのに、カーネルは
      「使える」と答えるため、QEMU が ROM やフラッシュの場所をその形で登録しようとするのが原因とみられる。
      そこで、KVM を使うときは QEMU に小さな調整役 `libbrkvmshim.so` (`native/brkvmshim.c`) を `LD_PRELOAD` で
      読み込ませ、「読み取り専用の領域を使えるか」の問い合わせにだけ「使えない」と答える (QEMU はその領域を
      登録せず、装置と同じく自分で処理する)。ほかの呼び出しはそのまま通す。診断ではメモリの登録の結果も出し、
      `probe` で、読み取り専用・書き込みを記録する領域・動かしたあとの追加と削除が通るかも確かめる。
    - Pixel 8a での結果 (1.44.1): 調整役を入れると起動できた。**Cortex-X3 に固定・仮想 CPU 1 個で 3 回とも
      2.6〜2.8 秒** (KVM なしは 6 分たっても終わらない)。仮想 CPU 4 個は、どのコアに固定しても多くが時間切れ
      (A715 で 3 回中 1 回だけ 5.8 秒で起動)。保護モードの KVM は、読み取り専用の領域・書き込みを記録する領域の
      登録と、仮想 CPU を動かしたあとの領域の削除を拒否する (追加はできる)。
    - 1.44.2〜1.44.3 の結果: 安定したのは **A715 に固定・仮想 CPU 1 個 (約 6 秒)・2 個 (約 8 秒)** と X3 の 1 個
      (約 3 秒)。仮想 CPU 4 個はどこに固定してもほとんど止まり、PMU・steal time を切っても直らなかった。止まった
      ときの中の様子を見ると、中の Linux が 2 個目以降の仮想 CPU を起こす途中 (`smp: Bringing up secondary CPUs`) で、
      2〜3 個の仮想 CPU が回り続けたまま、残りが一度も動いていなかった (原因はまだ分からない)。A510 は 1 個でも、
      中の Linux が起動のごく最初 (`init_cpu_features`) に「Undefined instruction」で止まるので使えない。
      そのため、ARM64 の仮想マシンの選択肢は、速いコアのまとまりに仮想 CPU 2 個まで。
    - 記録は `files/home/kvm-diag.txt` (エクスプローラーの「アプリの作業領域」) にも保存する。
    - root で試す QEMU は、ネットワーク無し・ディスクへの書き込みを捨てる設定で動かし、測り終わったら
      root で止める (万一止め損ねても `timeout` で 2 分ほどで止まる)。
  - 完全な安全を保証するものではない (QEMU 自体に穴が見つかることもある)。この Alpine の仮想マシンの QEMU は
    アプリの権限で動くので、万一破られても Android のアプリとしての制限の中にとどまる (下の ARM64 の仮想マシンは
    KVM のために root で動くので、この点では違う。怪しいものを調べるのはこちらを使う)。
- **ARM64 の ISO を動かす仮想マシン (1.47.0〜)** — 下の Windows 11 の仮想マシンを広げて、Linux・BSD など、
  UEFI の ARM64 で起動できる ISO も動かせるようにした。画面の「新しいマシンを作る」で、名前と種類 (Windows /
  Linux・BSD など) を選んで何台でも作れる (マシンごとに仮想ディスク・UEFI の設定・設定が別。UEFI と virtio-win は共用。
  はじめからある Windows 11 のマシンの場所は今まで通り `files/winvm`、作ったマシンは `files/uefivm/m<番号>`)。
  - Windows 以外のマシンは、画面を virtio-gpu、キーボードを英語配列、メモリを 2GB で始め、Windows 用の部品
    (virtio-win の CD・要件の確認を外す設定ファイル・CD の「Press any key」の自動のキー) は付けない。
    ディスクは NVMe、ネットワークは virtio-net (Linux などは最初からドライバがある)。
  - ISO を選ぶと、同梱の 7-Zip で中の一覧を読み、UEFI の ARM64 用の起動ファイル `efi/boot/bootaa64.efi` が
    あるか確かめる (PC 用の bootx64.efi しか無ければ、そう知らせる)。Alpine の ARM64 版の ISO で、PC の QEMU で
    この形で起動することを確かめた。動かないもの: PC (x86) 用だけの ISO、Raspberry Pi 専用のイメージなど UEFI でない形。
  - ファイルを送る USB ドライブは、入れ替えたあとも名前 BR-SHARE を保つ (`change` に json: の形で label を渡す)。
    Linux などでは `sudo mount -o ro /dev/disk/by-label/BR-SHARE /mnt` で見られる。
  - **公式の ISO のカタログ (1.48.0〜)**: 「Linux・BSD をカタログから選んで作る」で OS を選ぶと、その名前の
    マシンを作り (おすすめのメモリ。インストールの途中でネットから取る netinst はネットワークも付ける)、公式の
    場所から ISO を取ってきて照合し、そのマシンに付ける。「Linux など」のマシンの「公式の ISO をダウンロード」からも。
    ISO はアプリの中 (`files/winvm/isos`。すべてのマシンで共用) に置き、「ダウンロードした ISO を消す…」で消せる。
    途中で切れたら、もう一度選ぶと続きから取る (HTTP の Range)。版を固定し、公式の保管場所へ移ったときの場所も順に試す。

    | OS | 大きさ | 照合 (表の SHA-256 を写した元) |
    | --- | --- | --- |
    | Alpine Linux 3.24.4 virt / standard | 89MB / 376MB | 公式の latest-releases.yaml |
    | Debian 13.8.0 netinst | 703MB | Debian CD signing key (DF9B 9C49 … 6294 BE9B) の署名付きの SHA256SUMS |
    | Ubuntu 26.04.1 LTS デスクトップ / サーバー | 3.9GB / 2.9GB | Ubuntu CD Image Automatic Signing Key (2012) (8439 38DF … EFE2 1092) の署名付きの SHA256SUMS |
    | Fedora 45 Workstation (Live) | 2.8GB | Fedora (45) (4F50 A611 … F577 861E) の署名付きの CHECKSUM |
    | Kali Linux 2026.3 インストーラー / netinst | 3.8GB / 575MB | Kali Linux Archive Automatic Signing Key (2025) (827C 8569 … C8D5 E4C5) の署名付きの SHA256SUMS |
    | AlmaLinux 10.3 minimal | 1.5GB | AlmaLinux OS 10 (EE6D B7B9 … C2A1 E572) の署名付きの CHECKSUM |
    | FreeBSD 15.1 disc1 | 1.1GB | 公式の CHECKSUM.SHA256 (一覧そのものには署名が無い) |

    署名は 2026-11-26 に、それぞれの公式の鍵で正しいことを確かめた。openSUSE は、今の版の照合の値が SHA-512 だけ
    だったので入れていない (照合は SHA-256 にそろえている)。PC で、Alpine を途中 (30MB) で止めて続きから取り、
    SHA-256 が表と一致することと、Debian 13.8.0 の netinst が「Linux など」のマシンと同じ装置の組み合わせ
    (virtio-gpu の画面) でインストーラーの最初の画面 (GRUB) まで起動することを確かめた (KVM の代わりに CPU を真似る形で)。
- **Windows 11 (ARM64) の仮想マシン (試験中、1.45.0〜)** — 「仮想マシン」の画面の「ARM64 の仮想マシンを開く」から
  (はじめからある「Windows 11」のマシン)。
  端末の CPU の仮想化の機能 (KVM) を使って、ARM64 版の Windows 11 を QEMU の中で動かす。
  **Windows は試すことはできるが、使い続けるにはライセンス (プロダクトキー) が必要。**
  - 要るもの: root と、「KVM の診断」で root で KVM を使えると確かめてあること。`/dev/kvm` はアプリの権限では
    SELinux に拒否される (Pixel 8a で確認) ので、**QEMU は root で動かす**。コアは診断で安定していた組み合わせに固定する
    (`libbrkvm.so pin`。Pixel 8a では Cortex-A715 (4〜7) に仮想 CPU 2 個がおすすめ。遅いコアのまとまり (A510) は、
    中の Linux が起動のごく最初に「Undefined instruction」で止まったので選択肢から外す)。
  - 部品 (すべて SHA-256 で照合し、合わないものは使わない):
    - UEFI: Debian 13 の `qemu-efi-aarch64` 2025.02-8+deb13u1 (AAVMF、セキュアブート無しの版)。Debian の鍵で署名された
      InRelease → `main/binary-all/Packages.xz` (SHA-256 bb4c324e…f20526) → パッケージ (a00b2411…5276ed) とたどった。
    - ドライバ: virtio-win 0.1.302 の ISO (Fedora のプロジェクトの公式の配布 fedorapeople.org)。配布元には SHA-256 の一覧が
      無い (RPM の MD5 だけ) ので、公式の RPM の中に書かれた ISO の SHA-256 と、直接取ってきた ISO の SHA-256 が
      一致することを確かめて固定した (303f7ae4…67949d)。RPM には署名が無いので、確かめられるのは「公式の場所の 2 つの
      配布物が同じ」ところまで。中に Windows 11 の ARM64 用のドライバ (NetKVM・viogpudo・vioinput など) がある。
    - **Windows 11 の ISO はアプリにもリポジトリにも入れないし、代わりに取ってくることもしない。** 利用者が Microsoft の
      公式サイトから ARM64 版をダウンロードして選ぶ (「ダウンロード」の ISO が一覧に出る)。名前に ARM64 が無ければ注意を出す。
  - 仮想マシンの形: `virt` (GIC は端末と同じ版)・`-cpu host`・メモリ 3/4/6GB (端末のメモリに合わせて 4GB が目安。
    全体から 2.5GB 引いた量より多いと警告、今の空きより多いと警告)・画面は ramfb (+ 設定で virtio-gpu。Windows に
    viogpudo を入れたあと)・入力は qemu-xhci + usb-kbd + usb-tablet (タッチした場所にそのままポインタが動く)・
    ディスクは NVMe (Windows に最初からドライバがある) の 64GB の qcow2 (内部ストレージ。中身の分だけ大きくなる。
    アプリが qcow2 の形を自分で書く。作る前に空きを確かめ、32GB 未満なら警告)・CD は USB の記憶装置
    (Windows の ISO・virtio-win・要件の確認を外す設定ファイルの読み取り専用の FAT)。ネットワークは初めは無し
    (設定で NAT の virtio-net を付けられる。中から 10.0.2.2 経由で端末の 127.0.0.1 にも届くので警告する)。
  - **保護モードの KVM の対策 (フラッシュの形)**: UEFI はフラッシュの上の命令をそのまま実行するが、pKVM は読み取り専用の
    メモリ領域と、動かしたあとの登録の削除を拒否する。そこで `libbrkvmshim.so` を `BRKVM_SHIM_FLASH=1` で読み込ませ、
    1 つ目のフラッシュ (UEFI の本体。0x04000000 より下) はふつうのメモリとして登録し、それ以外の読み取り専用の登録
    (2 つ目のフラッシュ = UEFI の設定の保存場所など) は登録したことにして読み書きを QEMU に任せる (設定の書き込みの手順の
    途中の削除も、消したことにする)。書き込みを記録する印は外す。
  - 画面: QEMU の VNC を 127.0.0.1 だけで待ち受け、毎回作る 8 文字のパスワードを付ける (ほかのアプリから 127.0.0.1 に
    つながれても操作されないように。パスワードはアプリ専用の場所のファイルで QEMU に渡す)。アプリの VncView が VNC の
    パスワード認証 (DES。端末に頼らず自分で計算する。PC の Java の DES と 2000 通りで一致を確認) でつないで映す。
    画面の下のボタンで、キーボード・Esc・Tab・Win・Ctrl・Alt・Shift+F10・Ctrl+Alt+Del・矢印・右クリック。
    VNC はキー (X の keysym) を PC のキーの番号に直すのに対応表 (keymaps) を使う。Termux の QEMU では別のパッケージ
    `qemu-common` に入っているので、同じ版 (1:11.1.3) を署名付きの一覧 (InRelease → Packages.gz → パッケージ) の
    SHA-256 で照合して取り出し、同梱物の `fw/keymaps/` に足した (1.45.2。`fetch-qemu.sh` も取るように直した)。
    キーボードの配列は Windows の側に合わせて日本語 (JIS、既定) か英語 (US) を選ぶ (`-k ja` / `-k en-us`)。
    画面を閉じても仮想マシンは動き続ける (QEMU は `-daemonize` で裏に回る)。止めるのは Windows の中から、
    「シャットダウン」(Windows に電源ボタンを伝える)、または「強制終了」。
  - **インターネット** (1.46.1〜): 設定の「ネットワークを付ける」を入れて起動し、Windows で設定ファイルのドライブの
    `install-virtio-drivers.cmd` を動かす (自分で管理者として実行し直し、virtio-win の CD の NetKVM・Balloon・vioinput・
    vioserial・viorng・viogpudo の w11\ARM64 のドライバを `pnputil /add-driver … /install` で入れる。ARM64 の NetKVM は
    Microsoft の署名付き (Microsoft Windows Hardware Compatibility Publisher) であることを確かめた)。
    もう 1 つの原因として、同梱の libslirp (Termux 版) は名前解決の設定を Termux の場所
    (`/data/data/com.termux/files/usr/etc/resolv.conf`) から読むので、このアプリでは名前を引けなかった。同じ長さの
    `/data/data/site.springcat.bionicrunner/files/rc` に書き換え (同梱物の中で 1 か所。`fetch-qemu.sh` も書き換える)、
    起動のたびに端末が使っている DNS サーバー (と予備の 1.1.1.1・8.8.8.8) をそこに書く (Alpine の仮想マシンも同じ)。
    NAT なので ping (ICMP) は通らない (ブラウザなどは使える)。
  - **Windows の ISO は、インストールが終わったら消してよい** (起動には使わない)。「Windows の ISO を付ける」を
    外してから消す。付けたまま消しても、Windows が入っていれば (ディスクが 2GB 以上) ISO を付けずに起動する。
    入れ直し・修復のときはまた要る。
  - **ファイルを仮想マシンへ送る** (1.46.0〜): 準備の画面の「ファイルを仮想マシンへ送る」か、Windows の画面の下の
    「ファイルを送る」でファイルを選ぶ (いくつでも)。送るフォルダ (`files/home/winvm-share`。エクスプローラーの
    「アプリの作業領域」→ winvm-share) に写し、Windows からは読み取り専用の USB ドライブ (QEMU の vvfat。
    名前は BR-SHARE) に見せる。動いている Windows に送ったときは、QEMU の監視の画面の
    `change share json:{"driver":"raw","file":{"driver":"vvfat",…,"label":"BR-SHARE"}}` で、USB ドライブを挿したまま
    中身だけを入れ替える (名前も保つ) (抜いて挿し直す
    `device_del`/`device_add` の形は、PC の QEMU で `device_add` のところで QEMU が固まったので使わない。
    `change` は何回入れ替えても固まらず、読み取り専用のままだった)。FAT16 の形なので合計 480MB まで。
    日本語の名前もそのまま見える (長い名前の形。中身も同じことを PC で確かめた)。Windows の側では、使う前に
    デスクトップなどへコピーする (読み取り専用のため)。
  - **要件の確認 (TPM・セキュアブートなど) を外す手順**を画面と、付ける FAT のドライブの README.txt に書いた。
    「要件の確認を外す設定ファイルを付ける」(既定で入) を入れると、そのドライブの `autounattend.xml` がインストールの
    始めに読み込まれ、`HKLM\SYSTEM\Setup\LabConfig` の BypassTPMCheck・BypassSecureBootCheck・BypassRAMCheck・
    BypassCPUCheck・BypassStorageCheck を 1 にする (ほかは何も自動にしない。言語・ディスク・アカウントはいつも通り画面で選ぶ)。
    初期設定でネットワーク無しで進めるための BypassNRO も入れる。手で外すための `bypass.cmd` も置く (Shift+F10 から)。
  - 確かめたこと (PC の QEMU。KVM は無いので CPU を真似る形で、同じ装置の組み合わせ): UEFI が ramfb に出て、USB の CD
    (起動できる ARM64 の ISO として Alpine を使用) から起動した。virtio-gpu の形でも起動した。3 つの CD は USB 3 に
    つながった。アプリが作った qcow2 を `qemu-img check` が正しいと判定し、書いた分だけ大きくなった。VNC は
    正しいパスワードでだけつながった。調整役のフラッシュの形は、登録・削除の呼び出しを真似た試験で思った通りに動いた。
    **Pixel 8a で、KVM で UEFI が起動して画面が映り、Windows の CD・設定ファイルのドライブ・NVMe のディスクが
    見えた (1.45.2)。** ただし CD の「Press any key to boot from CD or DVD…」(5 秒) に間に合わず UEFI のシェルに
    なったので、1.45.3 から、まだ Windows が入っていない (ディスクが 2GB 未満) あいだは、起動から 25 秒だけ
    QEMU の監視の画面の `sendkey spc` で 1 秒ごとに空白のキーを押す。シェルになったときの手順 (`FS0:` →
    `\efi\boot\bootaa64.efi`) も画面に書いた。**Pixel 8a で、Windows 11 のインストールの画面まで進んだ (1.45.3)。**
    インストールが最後まで終わるか、インターネットの修正 (1.46.1)・Windows 以外の OS (1.47.0) が Pixel で動くかは、
    まだ確かめていない。

- **X11 (Xサーバー)** — デスクトップの「X11」(またはコマンドプロンプトで `x11`) で、Linux 用の
  X のアプリ (xterm など、ウィンドウを持つもの) を動かして、その画面をアプリの中に映せる。root は要らない。
  - 仕組み: アプリの中に Linux 環境 (Alpine Linux の最小構成 minirootfs) を作り、同梱の PRoot
    (`libproot.so`。Termux 版 (GPL-2.0) を `native/build-proot.sh` でビルド) で「その中にいるように見せて」動かす。
    X サーバーはその中の Xvnc (TigerVNC)。アプリの画面が VNC の手順で映して、操作を送る。
  - 初めて開いたときに Alpine Linux (約 4MB) を公式サイトから取ってきて公式の SHA-256 で確かめ、
    中で `apk add tigervnc xterm twm xsetroot font-misc-misc` を実行する (100MB ほどダウンロード。
    展開後は 300MB ほど)。最初の画面は、ウィンドウの枠 (twm) と端末 (xterm)。新しい窓は自動で置かれる。
  - 操作: 軽く触る = 左クリック、なぞる = スクロール (スマホと同じ向き。上下・左右)、
    長押しして離す = 右クリック、長押し (振動したら) してなぞる = 左ボタンを押したまま動かす
    (文字の範囲選択・ウィンドウの移動)、2 本指 = 拡大・縮小と移動。下のボタンで ⌨ (キーボード)・Esc・Tab・Ctrl・Alt
    (次のキーに付く)・矢印・右クリック・ホイール・貼り付け (Android でコピーした文字)・全体表示。
    X の中でコピーした文字は Android のクリップボードに入る。
  - **ホーム画面から起動**: 追加機能で入れた画面を持つアプリ (Chromium・Firefox・GIMP など) は、デスクトップ
    (表示が「全部」か「その他」のとき) にアイコンが出る。押すと X11 の画面を開き、X サーバーが止まっていれば
    起動してから、そのアプリを起動する (アイコンからは、アプリが知っている追加機能のアプリだけを起動する)。
  - **ダウンロードの保存先**: アプリが内部ストレージに書き込めるとき (「全ファイルへのアクセス」を許可したとき) は、
    Chromium・Firefox でダウンロードしたものを端末の Download フォルダ (中では /sdcard/Download) に保存する
    (ブラウザの設定 (ポリシー) を、Linux 環境を用意するたびに書く。利用者が自分で書いた Firefox の設定は触らない)。
    書き込めないときは、Linux 環境の中の /root/Downloads に保存される。
    Alpine 版の Chromium では Google の安全確認 (セーフ ブラウジング) が働かず、ダウンロードが
    「Unconfirmed 123456.crdownload」のまま利用者の確認を待って止まるため、確認待ちにしない設定
    (`DownloadRestrictions: 0`・`SafeBrowsingProtectionLevel: 0`) も書く。Download に入ったファイルは、
    セキュリティのリアルタイム保護 (オンのとき) が、名前が確定したところで調べる。
  - **Linux の追加機能** — デスクトップの「Linux の追加機能」(X11 の画面の「追加機能」ボタン、
    `x11 addons` でも開ける) で、使いたいものを選んで「ダウンロード」を押すと入る。アプリには同梱せず、
    押したものだけを Alpine Linux の公式の配布元から apk で取ってくる。入っているものは「削除」で消せる。
    入れる作業は画面を閉じても最後まで続く。並んでいるもの (ダウンロードの目安):
    日本語フォント (75MB)・Chromium (230MB)・Firefox (160MB)・Xfce デスクトップ (165MB)・
    Mousepad・Geany・PCManFM・GIMP・LibreOffice (320MB)・VLC・Python 3・開発ツール (gcc・git)・
    Thunderbird (メール・125MB)・Evince (PDF)・Ristretto (画像)・Krita (お絵描き・155MB)・Inkscape (SVG)・
    Xournal++ (手書きノート)・AbiWord (文書)・Gnumeric (表計算)・Galculator (電卓)・KeePassXC (パスワード管理)・
    FileZilla (FTP)・Xarchiver (圧縮)・Thunar (ファイル)・DOSBox・端末の道具 (neovim・htop・tmux)・
    Node.js と npm・OpenJDK 21 (160MB)・Go (114MB)・glxgears・xeyes。
    (Alpine Linux 3.24 の aarch64 の一覧で、名前があることと、Xサーバーの分を除いたダウンロードの大きさを確かめた。
    音を出せないので、音楽・動画の編集ソフトは並べていない)
    - **プログラミング言語** (1.50.0〜。一覧の「プログラミング言語」の見出しの下。各行に使い方の例を出す):
      Python 3・C / C++ (gcc)・Clang / LLVM・Node.js・TypeScript・Deno・Java 21・Java 25 (コマンドの名前に 25 が付く)・
      Maven と Gradle・Clojure・Go・Rust・.NET 10 (C#・F#)・Ruby・PHP 8.5・Perl・Raku・Lua 5.4・MicroPython・Tcl / Tk・
      Zig・Nim・D (LDC)・Ada (GNAT)・Fortran・COBOL・Vala・Haxe・Hare・Haskell (約 1.7GB)・OCaml・Idris 2・Elixir・
      Gleam・Common Lisp (SBCL)・Scheme (Guile)・Racket・R・GNU Octave の 39 個。どれも Alpine の公式の配布元から apk で入れ、
      コマンドプロンプトで `linux python3 hello.py` のように使う。大きさは、依存するものを含めて Alpine の一覧から見積もった。
      - Java: Alpine の OpenJDK は `java` だけを `/usr/bin` に置くので、入れるときに `javac`・`jar`・`jshell`・`javadoc`
        へのリンクを `/usr/local/bin` に作る (前の版で入れた Java は、一度消して入れ直すと `javac` が使えるようになる)。
        Java 25 は 21 と分けられるよう `java25`・`javac25` などの名前にする。
      - .NET: 使った情報を Microsoft に送る仕組み (テレメトリ) が初めは有効なので、`DOTNET_CLI_TELEMETRY_OPTOUT=1` などを
        付けて起動するスクリプトを `/usr/local/bin/dotnet` に置く (消すときに一緒に消す)。
      - 確かめたこと (PC の上の Alpine Linux 3.24 の aarch64 の環境。CPU を真似る形): Ruby・PHP・Perl・Lua・MicroPython・
        Tcl・TypeScript・Guile・Java 21 (javac のリンク)・Deno・Nim・Elixir・Rust・.NET 10 (テレメトリを切るスクリプト経由で
        `dotnet --version`) が、使い方の例どおりに動いた。Chez Scheme と Crystal は、この試しの形 (CPU を真似る形) では
        落ちたので、実機で動くか確かめられるまで並べていない。Kotlin・Swift・Julia・Dart は Alpine の ARM64 版が無い。
    - 画面を持つアプリは、X11 の画面の「アプリ」ボタンで選んで起動する。X の背景から指でなぞると出る
      twm のメニューにも並ぶ (メニューは「Reload menu」で入れ直したものを読み直す)。
      コマンドプロンプトからは `linux chromium &` のように起動できる。
    - Chromium は、proot の中ではページごとの隔離 (サンドボックス) が使えないため、`--no-sandbox` で動く
      (設定は `/etc/chromium/zz-bionic-runner.conf`)。信用できないサイトは開かないこと。
    - Xfce を入れると、次に X を起動したときから X11 の画面が Xfce のデスクトップになる
      (`/root/.xsession` を置けば、そちらが優先)。
    - GTK の画像の読み込み (glycin) が使う隔離の道具 bwrap も proot の中では動かないので、隔離をせずに
      そのまま実行する代わりのもの (`/usr/local/bin/bwrap`) を置いている。
  - 一覧に無いものも、コマンドプロンプトで `linux` と打って Linux 環境に入り (`exit` で戻る)、
    `apk add アプリ名` で入れられる (`DISPLAY=:1` は設定済み)。
  - X サーバーは X11 の画面を閉じても動き続ける (開き直すと続きが見える)。止めるのは「X を終了」か
    `x11 stop`。Linux 環境ごと消すには、接続が切れたときの画面の「Linux 環境を削除」。
  - 端末の内部ストレージは、中から `/sdcard` に見える (読める場合)。
  - apk は同時に 1 つしか動かせない。2 つ目は前のものが終わるまで待つ (`/etc/apk/config` に `wait 300`)。
    初回の準備の途中で X11 の画面を閉じても準備は続き、開き直すとその続きが表示される。
  - VNC の接続口は TCP ではなく、アプリだけが入れる場所の UNIX ソケットなので、同じ端末のほかの
    アプリから X の画面を覗いたり操作したりはできない。
  - root のシェル (`/su`) から `linux` を使うと、アプリの権限に戻して動かす (中のファイルの持ち主を
    揃えるため)。
- **セキュリティ (ウイルス対策)** — デスクトップの「🛡 セキュリティ」。PC の「Windows セキュリティ」のように、
  保護の状態・スキャン・リアルタイム保護・ウイルスの定義の更新・隔離・保護の履歴をまとめて扱う。
  - **スキャン**: クイック (ダウンロード・ドキュメント・Bluetooth・メッセージアプリの受信ファイル
    (Android/media)・登録したプログラム)、フル (内部ストレージ全体・アプリの作業領域・インストール済みの
    アプリの APK)、カスタム (フォルダを選ぶ)。画面を閉じても続く。見つかったものは「隔離」「削除」
    「許可」(今後は検出しない) を選べる。インストール済みのアプリなら「アンインストール」。
  - **個別検査 (1.66.0〜)** (`FileCheck`・`FileCheckActivity`): セキュリティの「個別検査を開く」で、ファイルを 1 つ選ぶか
    場所を入力する。ほかのアプリの「共有」から「個別検査」を選んでもよい。VirusTotal のように、アプリにある
    検知の仕組み (エンジン) すべてで調べて一覧にする。**調べるのは端末の中だけ**で、ファイルもハッシュ値も外へ
    送らない (外部のサービスや API キーは使わない)。共有などで受け取ったファイルは、アプリの一時フォルダに写して調べ、
    終わったら消す (1GB まで)。
    - エンジン (10 個): ウイルスの定義 (ハッシュ値) / ClamAV エンジン (定義のすべて) / 危険な操作の記述 (`ExeScanner`) /
      YARA ルール / Windows プログラムの構造 (`scanPe`) / Android アプリの中身 / Android アプリの権限 (リスクのスコア) /
      圧縮ファイル (zip) の中身 (中のファイルごとにハッシュ値・危険な記述・偽装を調べる。300 個・合計 256MB まで) /
      拡張子の偽装 (名前は .jpg・.pdf なのに中身がプログラム、「.pdf.exe」のような二重の拡張子、文字の向きを変える
      見えない文字 U+202E) / 中身の偏り (ELF・exe のエントロピーが 7.5 以上なら、圧縮・暗号化で隠している可能性)
    - エンジンごとの判定: **検知あり (レベル 1〜5)** / **安全** / **検知不可** (形が対象外、定義・ルールが無い、
      パスワード付きで読めない、など)。まとめは、検知したエンジンの中でいちばん高いレベル。検知が無く、
      1 つでも調べられたら「安全」。どれも調べられなければ「検知不可」。つまり全体で 7 段階になる。
    - レベルの目安: 1 = テスト文字列 (EICAR)・権限のスコア 15〜39 / 2 = 望ましくないアプリ (PUA)・構造が要注意・
      中身の偏り・スコア 40〜69 / 3 = 危険な記述 1 つ・偽装・推測による検知 (Heuristics)・スコア 70〜89 /
      4 = 危険な記述が複数・YARA に一致・構造が危険・スコア 90〜 / 5 = ウイルスの定義に一致
    - 検知ありのときは「隔離」(場所を入力したとき)・「元のファイルを削除」を選べる。結果は保護の履歴にも残る。
  - **検査の中身**: オープンソースのウイルス対策エンジン ClamAV 1.5.4 (Termux の Android 用ビルドを
    `fetch-clamav.sh` で同梱。64bit の ARM 端末だけ) と、その公式の定義 (約 360 万件)。あわせて、追加した
    YARA ルールと、実行ファイルに書かれた危険な操作 (`ExeScanner`。「疑わしい」として出す) も調べる。
    ClamAV のエンジンは定義を読み込むのに 1GB ほどメモリを使い、読み込みに 1 分ほどかかる。
    メモリ不足で止められたときや、エンジンの無い端末では、内蔵の検査 (下) で調べる。
  - **リアルタイム保護**: オンにすると常駐し (通知が出たままになる)、上の場所にファイルが置かれたり
    書き換えられたりしたら、すぐ調べる。見つけたときの処置は 3 つから選ぶ: 「隔離する」(既定。あとで
    復元できる)・「問答無用で削除して、通知だけ来る」(確認なしですぐ消す。元に戻せない)・
    「何もせず、通知だけ来る」。「疑わしい」もの (危険な操作が書かれた実行ファイル) も対象にするかを
    スイッチで選べる (既定は対象にする)。
    エンジンを毎回読み込むと重すぎるので、ここでは内蔵の検査を使う: 定義のうち「ファイル全体の
    ハッシュ値」の約 54 万件を小さな索引 (約 13MB) にして照合し、テスト文字列 (EICAR)・YARA ルール・
    危険な操作の記述も調べる。端末の起動時にも、オンなら自動で始まる。
    - **新しいファイルの見つけ方** (1.42.0 から 3 つ。どれかで気づけばよく、同じ中身のファイルは二度調べない):
      1. ファイルの変化の知らせ (FileObserver)
      2. Android のメディアの一覧 (MediaStore) の変化。ブラウザやダウンロードの仕組みが保存したファイルは、
         1 の知らせが来ないことがあるため (それまでは、これで検出されないことがあった)
      3. 20 秒ごとの見回り: 前回より後に中身が変わったフォルダだけを開いて、新しいファイルを探す
    - **全ファイルへのアクセス**: ほかのアプリ (ブラウザなど) が置いたファイルを読むには、Android 11 からは
      この許可が要る。リアルタイム保護をオンにしたときに許可が無ければ、理由を出して設定の画面を開く。
      無いあいだは、常駐の通知とセキュリティの画面に「全ファイルへのアクセスがありません」と出す。
    - **調べる中身** (1.42.0 で広げた): Windows のプログラム (先頭が MZ なら拡張子に関係なく。文字列の検査と、
      構造の検査で「危険」のもの)、Windows のスクリプト (.bat・.cmd・.ps1・.vbs・.wsf・.hta。WSF はスクリプトの
      危険な使い方も)、APK (中の dex・.so・スクリプト。このアプリ自身の同じ署名の更新は除く)、zip の中の EICAR。
    - **動作の確認**: セキュリティの画面の「動作を確かめる」で、害の無いテスト用のファイル (EICAR) を
      ダウンロードのフォルダに置く。数秒〜20 秒で検出の通知が出て、設定した処置 (隔離など) が行われる。
  - **定義の更新**: 「定義の更新」で ClamAV の公式の配布元 (database.clamav.net) から main.cvd・daily.cvd
    を取る (初回は約 110MB。2 回目からは新しい版があるものだけ)。ファイルの頭に書かれた MD5 で
    中身を確かめ、エンジンも読み込むときに ClamAV の署名を確かめる。定義はアプリに同梱しない。
  - **隔離**: 中身を変換して (そのままでは実行も検出もされない形にして) アプリの中にしまい、元の
    ファイルを消す。「復元」で戻す (そのファイルは以後「許可」扱い)、「完全に削除」で消す。
  - 実行ファイルや圧縮ファイルを開くときの検査 (`ExeScanner`) でも、定義のハッシュ値と照合する。
  - ウイルス対策アプリと同じく、すべての脅威を見つけられるわけではない。ClamAV は PC (Windows) 向けの
    定義が多く、Android のアプリ (APK) の検出は専用のウイルス対策アプリほど強くない。
- **Linux の実行ファイル (ELF) の名前** — 登録した ELF の名前には、元の拡張子に関係なく種類の拡張子が付く:
  bionic 用は `名前.Belf`、glibc 用は `名前.Gelf`、そのほか (静的リンクなど) は `名前.elf`
  (元の `.bin`・`.elf`・`.out`・`.so` などは外してから付ける)。コマンド名もこの名前になる
  (例: `game.Belf`)。前の版で登録したものも、起動時に名前を付け直す (アイコン・デスクトップの並びも引き継ぐ)。
  圧縮ファイルから展開したもの (tar.gz など) とスクリプトは、名前を変えない。
- **mkexe (端末の上で実行ファイルを作る)** — コマンドプロンプトで `mkexe ソース.c` と打つと、C のソースから
  bionic (Android) 用の実行ファイルを作る (`-t glibc` で glibc (Linux) 用)。引数なしの `mkexe` は対話形式。
  コンパイラは同梱の TCC (`native/build-tcc.sh` で NDK を使ってビルド。64bit の ARM 端末だけ)。libc の
  ヘッダとライブラリは初めて使うときに公式の配布元 (Termux の ndk-sysroot・Debian 13 の glibc 2.41) から
  取ってきて SHA-256 で確かめる。できるファイルの名前は、bionic 用が `名前.Belf`、glibc 用が `名前.Gelf`。bionic 用は `./名前.Belf` で、
  glibc 用は `mkexe run 名前.Gelf` で動く。
  詳しい使い方と確認したことは [`samples/mkexe`](samples/mkexe)。C++ は使えない。
- **専用キーボード** — 普通の Android のキーボードに無い Esc・F1〜F12・Ctrl・Alt・Shift・Win (Meta)・
  矢印・Home/End・PgUp/PgDn・Ins/Del のあるキーボード。Android の「入力方法」として入っているので、
  ターミナル・X11 のほか、どのアプリでも使える。日本語入力は無い (英数字と記号だけ)。
  打った内容は保存も送信もせず、ログにも出さない (保存するのはキーの高さの設定だけ)。
  - **有効にする (最初の 1 回)**: コマンドプロンプト・X11・ゲームモードの画面の「⌨ 専用キーボード」を押すと
    手順が出る。「設定を開く」→ 一覧の「Bionic Runner 専用キーボード」をオン (Android の決まった注意が出る)
    → 戻ってもう一度「⌨ 専用キーボード」を押して選ぶ。Android の設定 → システム → キーボード からでもよい。
  - **切り替え**: 「⌨ 専用キーボード」でキーボードの一覧が出る。元に戻すのは専用キーボードの 🌐
    (長押しで一覧)。「⌨ 専用キーボード」の長押しか、キーボードの ⚙ で設定 (キーの高さを縦画面・横画面
    それぞれ 28〜72dp で変えられる。試し打ちの欄つき)。
  - **キー一覧**:

    | 段 | キー |
    |---|---|
    | 1 段目 (横に流せる) | Esc F1〜F12 Ins Del Home End PgUp PgDn ⚙ |
    | 2 段目 | `` ` `` 1〜0 - = (Shift で ~ ! @ # $ % ^ & * ( ) _ +) |
    | 3 段目 | q〜p [ ] \ (Shift で { } \|) |
    | 4 段目 | Tab a〜l ; ' |
    | 5 段目 | Shift z〜m , . / ⌫ |
    | 6 段目 | Ctrl Alt Win 🌐 Space ← ↑ ↓ → Enter |

  - Ctrl・Alt・Shift・Win は、1 回押すと次の 1 キーだけ有効 (青)、2 回押すと固定 (濃い青・黄色の字)、
    もう一度押すと解除。キーは長押しで繰り返す。
  - 送り方: 普通の文字は文字として渡し、Ctrl・Alt・Win と一緒のときや特別なキーは、正しい keyCode と
    metaState (CTRL_ON など) のキーとして送る (Ctrl+C・Alt+Tab・Ctrl+Alt+Del なども届く)。
    1 行の入力欄で Enter を押すと、その欄の決まった動作 (送信など) をする。
  - ターミナルでは xterm と同じバイト列になる (`KeySeq`): 矢印 `ESC[A`〜 (vim などが使う
    アプリケーションカーソルモード `ESC[?1h` では `ESCOA`〜)、Home/End `ESC[H`/`ESC[F`、F1〜F4 `ESCOP`〜`ESCOS`、
    F5〜F12 `ESC[15~`〜`ESC[24~`、Ins/Del/PgUp/PgDn `ESC[2~`/`ESC[3~`/`ESC[5~`/`ESC[6~`、修飾キー付きは
    `ESC[1;5D` (Ctrl+←) のように番号付き、Shift+Tab `ESC[Z`、Ctrl+文字は制御文字、Alt+文字は ESC 付き。
    コマンドプロンプトでは、Ctrl+C で中断、F1〜F12・Esc・Tab・↑↓・PgUp/PgDn・Ctrl/Alt の組み合わせを
    実行中のプログラムへ送る。入力欄の編集 (←→・Home・End・Backspace・Ctrl+V など) はこれまでどおり。
    全画面の表示中で入力欄が空なら、←→・Backspace もプログラムへ送る。
  - X11 では対応する X のキー (keysym) として届く (Shift・Win も付く。Win は Super_L)。
  - **ローマ字入力 (1.49.0〜)**: 下の段の「A / あ」で切り替える (「あ」のとき)。ローマ字をひらがなにして入力欄に
    下線付きで出し、**Space で漢字・カタカナに変換**、もう一度 Space で次の候補。候補はキーボードの上の帯にも出て、
    触ると確定。Enter で確定、⌫ で 1 文字戻す (変換中なら読みに戻す)、Esc でやめる。変換中に次の字を打つと、
    今の候補で確定して続ける。綴りは Windows の日本語入力とほぼ同じ (shi/si・tsu/tu・kya・kka → っか・nn / n' → ん・
    xa / la → ぁ・- → ー・, → 、・. → 。・[ ] → 「 」)。大文字・数字はそのまま入る。単語ごとに変換する形
    (文をまとめて変換する機能は無い)。辞書に無い長めの読みは、カタカナを先に出す (ばいおりん → バイオリン)。
    - 辞書は SKK 辞書 (skk-dev/dict の SKK-JISYO.L、約 17 万語、GPL-2.0 以降)。`fetch-skk.sh` で、コミットを固定して
      SHA-256 で照合し、UTF-8 に直して注釈を外し、読みの順に並べて `assets/skk/` に置いた (ライセンスの説明も同じ場所)。
      アプリの中で二分探索で引く (PC で、17 万語の読み込み約 0.1 秒・1 回の変換 1ms 未満)。
    - **打った言葉は覚えないし、保存も送信もしない** (辞書は読むだけ。覚えるのは「ローマ字入力にしているか」だけ)。
      打ちかけの字は、入力欄を離れるとメモリから消す。
    - ターミナル・X11・仮想マシンの画面のような「文字の欄ではない」相手には、打ちかけの字を入れず、候補の帯にだけ出して、
      確定した字だけを渡す (相手が 1 字ずつキーとして送ってしまうため)。仮想マシンの中の Windows などに日本語を
      打つときは、その OS の日本語入力を使う (VNC は日本語の文字そのものを送れないため)。
- **YARA ルール** — 「実行ファイル」から `.yar` / `.yara` を選ぶと、書き方を確かめたうえで
  「検知に追加」か「ファイルをスキャン」を選べる。検知に追加したルールは、実行ファイルや
  圧縮ファイルを開くときの検査で一緒に使われ、一致すると赤い警告画面で実行を止める
  (設定の「個人設定」で外せる)。「ファイルをスキャン」は選んだファイルをその場で調べて結果を表示する。
  コマンドプロンプトでは `yara ルール 対象` (フォルダごとは `yara -r`) がそのまま使える。
  追加済みのルールの置き場所は `$BR_YARA_RULES`。
  中身は同梱の YARA 4.5.2 (`native/build-yara.sh` でビルド)。pe・elf・math・dotnet・macho・dex
  などのモジュールは使えるが、`hash` モジュール (md5 / sha256 など)・magic・cuckoo は入っていない。
- **設定** — システム情報 (機種・Android・CPU 使用率・メモリ・ストレージ)、タスクマネージャー
  (CPU を使っている順のプロセス一覧と終了)、プログラム (実行ファイルと APK のインストール、
  実行ファイルと Android アプリのアンインストール)、個人設定 (壁紙・検知の入切)。
- **色とカーソル移動 (ANSI エスケープシーケンス)** — コマンドプロンプトのログ表示でも、文字の色の指定
  (文字色 30〜37・90〜97、背景色 40〜47・100〜107、太字、リセット、256 色、24bit 色) を反映するので、
  `ls --color=always` や `grep --color=always` の出力が色付きで読める。画面全体に描くプログラム
  (画面消去 `ESC[2J`・カーソル位置の指定 `ESC[行;列H`・代替画面 `ESC[?1049h` を出すもの。
  文字の雨や htop・btop など) が動くと、ゲームモードと同じ文字端末の画面に切り替わり、
  80×24 文字の画面として正しく描かれる (カーソルの表示・非表示にも対応)。
  プログラムが終わるか、代替画面を抜けると、元のログ表示に戻る (それまでのログは残る。
  代替画面を使わないプログラムは、最後に描いた画面をログに残す)。右下の「ログに戻る」でも戻れる。
  全画面のあいだも、下の入力欄・送信・「中断 ^C」は使える。対応していないエスケープシーケンスは、
  文字として出さずに捨てる。サンプル: [`samples/ansi/matrix.sh`](samples/ansi/matrix.sh) (文字の雨)。
- **入力欄** — 下の入力欄からコマンドを直接実行。実行中のプログラムへの入力にもなる。
  「中断 ^C」で実行中のコマンドに SIGINT を送る。
  複数行を貼り付けると (Termux と同じように) 1 行ずつ実行する。1 行目のコマンドが終わってプロンプトに
  戻ってから 2 行目を送るので、前のコマンドが次の行を入力として読んでしまうことがない
  (`for` 文など、続きの入力を待つ途中のプロンプトでも次の行を送る)。「中断 ^C」で残りの行を取り消す。
- Debian のパッケージ (.deb) も、圧縮ファイルと同じように選べる。外側 (ar) を開いたあと、中の data.tar.* を
  続けて展開し、その中の実行ファイルを選んで登録する。glibc 用のプログラムは、動くのに必要なライブラリのうち
  アプリにもパッケージの中にも無いものを登録の画面に出す (Google Chrome のような、Debian・Ubuntu の多くの
  ライブラリを使う大きなアプリは動かない。ブラウザは「追加機能」の Chromium を使う)。
- ファイルマネージャの「アプリで開く」から APK / 実行ファイルを受け取れる。

## サンプル

- [`samples/br`](samples/br) — `br` コマンドのサンプル (通信速度を画面の上に表示、「閉じる」を自動で押す)。
- [`samples/arm32`](samples/arm32)・[`samples/x86_64`](samples/x86_64) — エミュレータで動く、ほかの CPU 用のサンプル。
- [`samples/run`](samples/run) — `/run` で動かすソースのサンプル (落ち物ゲームの Go 版・JS 版など)。
- [`samples/neondrift`](samples/neondrift) — **Neon Drift**: bionic 用 ELF のゲーム (root 不要)。
  ライブラリを使わず画面・音声サーバへ直接つなぐ例。
- [`samples/starcatch`](samples/starcatch) — Star Catch: glibc + SDL2 のゲーム。
- [`samples/redscreen-test`](samples/redscreen-test) — 検知の赤い警告画面を試す、害の無いスクリプト。
- [`samples/yara-test`](samples/yara-test) — YARA ルールのサンプル。
- [`samples/windows`](samples/windows) — Wine で動かす Windows のプログラム (コンソール用と
  ウィンドウを出すもの。64bit 版と 32bit 版。C のソースと、PC の MinGW でのビルドのしかた付き)。
  [`samples/windows/wsf`](samples/windows/wsf) は Windows Script File (.wsf) の確認用。

## 必要なもの

- Android 7.0 (API 24) 以上
- root は**あれば使う**。無くても、登録したプログラムやゲームの実行、エクスプローラーでの
  内部ストレージの閲覧・編集 (「全ファイルへのアクセス」の許可が必要) はできる。
  root が必要なのは、APK の確認なしインストール、システム領域の中の読めないファイルの閲覧、
  タスクマネージャー、静的リンクの ELF の実行、ARM64 の仮想マシン (Windows 11・Linux など。KVM を使うため。
  `/dev/kvm` があり、「KVM の診断」で root で使えると確かめられる端末だけ)。
- root を使う場合は Magisk / KernelSU / APatch など `su` が使えること。
  このアプリ自体は端末を root 化しない。
  - Magisk: アプリの起動時に出る許可の確認画面で許可する。以前に拒否したか時間切れに
    なった場合は確認画面が出ないので、Magisk アプリの「スーパーユーザー」でオンにする。
  - KernelSU / APatch: 確認画面は出ない。管理アプリの「スーパーユーザー」で許可する。
  - Magisk で「root の権限を制限する」設定がオンだと、uid は 0 でも権限 (ケーパビリティ) が
    すべて外され、root のシェルからアプリの作業領域に入れない。その場合は [診断] に直し方を表示し、
    root を使わずに起動し直す。設定をオフにして「再起動」を押せば root で動く。
  - タスクバーの「root ✔ / ✖」か、コマンドプロンプトの「root 確認」を押すと、
    使えない原因 (su が無い・拒否された) と直し方が表示される。
- root が無い場合は「制限モード」で起動する: APK は標準インストーラ経由になる。
  bionic 動的リンクの実行ファイル (システムのローダ経由)、glibc 動的リンクの実行ファイル
  (アプリの `lib/` のローダ経由)、スクリプトは実行できる。

## 実行できないもの

- メモリのページが 16KB の端末 (Android 15 以降の新しい機種) で、4KB 境界で作られた ELF。
  ファイルを開いたときにその旨を表示する。`-Wl,-z,max-page-size=16384` を付けて
  ビルドし直せば動く (GNU の gcc と Go は既定で満たす。NDK r27 以前は指定が必要)。

- Windows の `.exe` (PE 形式) は Wine で動かす (上の「Windows のプログラム (Wine)」)。32bit の exe は試験中
  (追加機能で 32bit の部品を入れたときだけ)。
- musl を動的リンクしたバイナリ (静的リンク版なら動く)。
- 同梱以外の共有ライブラリ (libz, libssl など) が要る glibc バイナリ。必要な `.so` を
  `files/glibc/<ABI>/lib` に root で置けば読み込まれる。
- glibc 2.44 より新しい環境でビルドした glibc バイナリ。
- 端末と CPU が違うバイナリのうち、エミュレータの無い CPU 用 (ppc64le・s390・LoongArch など)。
- ARM64 の仮想マシンで、PC (x86_64) 用だけの ISO や、Raspberry Pi 専用のイメージなど UEFI でない形の OS
  (ARM64 の UEFI で起動できる ISO だけ)。仮想 CPU は、今のところ 2 個まで (それより多いと起動の途中で止まる端末がある)。
- コマンドプロンプトでの、1 文字単位のキー入力 (`vi` や `top` の操作など)。画面は全画面モードで
  正しく描かれるが、キーは入力欄から 1 行ずつ (Enter 付きで) 送ることになる。1 文字ずつのキー操作が
  要るゲームなどは `/run ファイル game` (ゲームモード) で動かす。
- OpenGL / Vulkan で描画するゲーム (3D ゲームの大半)、X11 や Wayland を直接使う GUI アプリ。
  絵が出せるのは SDL2 (または SDL 1.2) のソフトウェア描画を使うプログラムだけ。

## 検知について

ファイルに含まれる文字列 (スクリプトなら各行、バイナリなら埋め込まれた文字列) から、
次のような操作の記述を探す (`ExeScanner`)。

- ストレージやパーティションへの直接書き込み、フォーマット (装置 `/dev/…` を相手にしたもの)、起動領域の書き換え
- `/`・`/system`・`/data`・`/sdcard` などの一括削除、端末の初期化
- システム領域を書き込み可能にする変更、SELinux などの保護の無効化
- アプリの削除・無効化、フォーク爆弾
- ネットから取得した命令の実行、遠隔操作、認証情報の読み取り
- ウイルス検査用のテスト文字列 (EICAR)。警告画面の動作確認に使える

**記述を探すだけの簡易検査で、ウイルス対策ソフトではない。** 文字列を隠したプログラムや、
危険な操作をシステムコールで直接行うバイナリは見逃す。逆に、ディスク管理ツールのような
正当なプログラムを危険と判定することもある。緑の表示は「安全の保証」ではない。

PC 上での確認: Debian のゲーム 6 本と無害なスクリプト 2 本、補助プログラムは「安全」、
危険な操作を書いたスクリプト 10 本・EICAR・データを消す ARM64 バイナリは「危険」と判定された。

### Windows の exe の構造の検査 (`PeInfo`・`ExeScanner.scanPe`)

文字列を探すだけでは、危険な部分を暗号化して隠す「ローダー型」のウイルス (書き込みも実行もできるメモリを取り、
暗号を解いた命令を動かし、設定はファイルの末尾に付け足したデータに入れておく、など) を見逃す。そこで Windows の
exe・dll (32bit・64bit) は、作り (構造) も調べる。ファイルは先頭から 64MB までしか読まず、壊れたファイルや
わざと壊したファイルでも止まらない (範囲の確認・数の上限・回数の上限)。端末の中だけで調べ、どこにも送らない。

1 つの特徴だけでは危険とは言えないので、特徴ごとの点数の合計で判定する。

| 特徴 | 点数 |
|---|---|
| 実行するときに、書き込みも実行もできるメモリを用意する (VirtualAlloc・VirtualProtect と CreateThread など、または「書き込みも実行もできる」と指定している箇所) | 3 |
| ほかのプログラムに命令を書き込んで動かす (OpenProcess + VirtualAllocEx + WriteProcessMemory + CreateRemoteThread・QueueUserAPC・SetThreadContext) | 6 |
| 書き込みも実行もできるセクション | 3 |
| 中身がランダムに近いセクション (ばらつき 7.2 以上・4KB 以上。絵や音の部分は除く) | 3 |
| 末尾に付け足されたデータが 1MB 以上、またはランダムに近い (署名とデバッグ用の記号の表は除く) | 3 |
| 使う関数がほとんど無い (LoadLibrary と GetProcAddress だけ、など) / ひとつも無い | 3 / 2 |
| 圧縮の道具の印 (UPX・ASPack など) / 解析を難しくする道具の印 (Themida・VMProtect など) | 2 / 3 |
| 最初に動く場所が、コードの部分の外 (最後のセクションなど) | 3 |
| メインの処理より前に動く仕組み (TLS コールバック) | 1 |
| キー入力の記録 (SetWindowsHookEx + キーを文字にする関数、GetAsyncKeyState + 前面のウィンドウ) ・画面の取り込み (BitBlt + GetDC + 画面全体 + 保存) | 3 |
| 自分自身のファイルを読み (GetModuleFileName + CreateFile + ReadFile)、末尾に付け足したデータがある | 3 |
| 壊れた PE | 3 |

ほかの DLL への取り次ぎ (自分でも同じ名前の関数を提供しているもの。Windows 自身の DLL に多い) は数えない。

**判定: 5 点以上で「要注意」、8 点以上で「危険」。** 「要注意」以上なら、登録の画面と「Wine で実行」の確認で、
見つかった特徴と理由を一覧で見せ、「それでも実行する」を押さないと実行しない。ClamAV の定義があれば、その照合の
結果 (ファイル全体のハッシュ値) も一緒に出す。

しきい値の決め方 (`tools/run-pe-tests.sh` で確かめられる。単体テストは `app/src/test/java/…/PeScannerTest.java`):

- 誤判定: Wine 10.0 に付いている exe と dll 750 個 (PE でない 2 個を除く) は、0 点が 743 個・3 点が 7 個で、
  最高は 3 点 (特徴 1 つ)。だから「要注意」は特徴が 2 つ以上そろう 5 点からにした
- 見逃し: `samples/windows/scanner-test/` の確認用の exe (ローダー型の特徴だけを持つ害の無いもの。64bit と 32bit) は、
  どちらも 10 点 (メモリの準備 3・末尾のデータ 3・自分を読む 3・TLS 1)。特徴が 3 つそろう 8 点を「危険」にした
  (TLS の 1 点が無くても 9 点で「危険」のまま)。この 2 つは、文字列の検査では何も見つからない

**これも完全ではない。** 名前でなく実行中に関数を探す作り (点数は付くが、ほかの特徴が無ければ「問題なし」になる) や、
ふつうのプログラムと見分けがつかない作りのウイルスは見逃す。インストーラーや保護ツールを使った正当なプログラムが
「要注意」になることもある。ClamAV の照合はファイル全体のハッシュ値だけで、PE のセクションごとの定義 (.mdb) は使っていない。
登録したあとにデスクトップのアイコンから動かすときは、検査をし直さない。

## 絵と音の仕組み

同梱の glibc 一式に、出力先をこのアプリに差し替えた SDL2 を入れてある
(`native/sdl/` が差し替えたドライバ、`native/build-sdl.sh` がビルド手順)。

- プログラムが SDL2 でウィンドウを作ると、SDL2 がアプリ内のサーバ (127.0.0.1) に接続し、
  フレームと PCM 音声を送る。接続先と合言葉はシェルの環境変数 `BR_DISPLAY` で渡している。
- 同梱ライブラリ: SDL2 2.32.10、SDL2_image (PNG・JPG・BMP・GIF など)、
  SDL2_mixer (WAV・OGG・MP3・FLAC)、SDL2_ttf、SDL 1.2 互換 (`libSDL-1.2.so.0`)。
  SDL2 を**動的リンク**しているプログラムが対象で、SDL2 を静的に取り込んだものや、
  ここに無いライブラリ (SDL_net、SDL 1.2 用の SDL_image / SDL_mixer など) が要るものは動かない。
- 描画はソフトウェア描画のみ。OpenGL のコンテキストは作れない。
- ゲームのデータファイルが決まった場所 (`/usr/share/...`) に必要なプログラムは、
  そのままでは動かない (実行ファイル 1 個で完結するものが向いている)。
- root は不要 (root なしでの実行は実機で未確認)。

## 動作確認したゲーム

Debian の `bsdgames` (arm64・glibc 動的リンク) を、アプリと同じ経路 (同梱 glibc + ptyrun +
1 行ずつの入力) で PC 上のエミュレーションにより確認した。Android 実機での確認ではない。

| ゲーム | 結果 |
| --- | --- |
| Colossal Cave Adventure、Hunt the Wumpus、go-fish、arithmetic | 遊べる |
| tetris-bsd など curses を使うもの | 起動しない (libncurses が無い。入れても画面描画に非対応) |
| Sopwith (Debian の arm64 版、SDL2) | タイトル画面とプレイ画面の表示、キー入力、音声の送出を確認 |
| SDL2_image / SDL2_ttf / SDL2_mixer を使う自作テスト | PNG の表示、文字描画、WAV の再生データを確認 |

絵と音の確認は、アプリ内のサーバ部分 (`DisplayServer`) を PC 上で動かし、届いたフレームを
画像に保存して目視したもの。Android 上のゲーム画面 (`GameActivity`) の表示・音の再生・
タッチ操作は実機で未確認。

## glibc について

- 同梱しているのは libc, libm, libpthread, libdl, librt, libresolv, libgcc_s, libstdc++ など。
  対応 CPU は arm64-v8a / armeabi-v7a / x86_64 / x86。
- glibc 本体は Termux プロジェクトの配布物 (termux-pacman の `glibc` パッケージ、2.44) を使う。
  Android のアプリのプロセスでは一部のシステムコール (clone3、rseq、set_robust_list など) が
  禁止されていて、普通の glibc はそれを呼んで強制終了させられる。Termux 版はそれらを呼ばない。
- **root が無くても動く。** その場合はアプリの `lib/` に入れたローダ (`libbrld.so`) で起動し、
  禁止されたシステムコールで終了させられる代わりに「未対応」を返す補助ライブラリ
  (`native/brshim.c`) を先に読み込ませる。プログラムが自分で SIGSYS の処理を登録しても (Wine など)、
  この補助ライブラリの処理は外さず、登録された処理は覚えておいて、seccomp 以外の理由の SIGSYS だけを渡す。
  Box64 で動かすとき (環境変数 `BR_DROP_EXEC=1`) は、アプリのフォルダのファイルを「実行できる形」で
  メモリに読み込むのを Android (SELinux) に拒否されたら、その印 (PROT_EXEC) を外してやり直す
  (Box64 は x86 の命令を変換して動かすので不要。Wine が Windows の DLL を読み込むときに必要になる。
  Termux 版の glibc の mprotect が拒否されたときに走らせる独自の処理は落ちることがあるので、通らない)。
  それでも Android の制限に触れるプログラムは動かない。
- root のシェルがアプリの作業領域に入れない端末では、自動で root を使わないシェルに切り替える。
- Android には `/etc/resolv.conf` が無いので、glibc 用プログラムはホスト名を解決できない
  (IP アドレス直指定の通信はできる)。`/etc/passwd` やロケールデータも無い。
- Wine (「追加機能」から入れたときだけ) は LGPL-2.1 以降。Debian 13 の `wine` 10.0~repack-6 のパッケージを
  そのまま使い、アプリが書き換えるのは `ntdll.so` と `wineserver64` の連絡用フォルダの場所 1 か所ずつ。
- Box64 は MIT ライセンス (Copyright (c) 2020 ptitSeb)。全文は `assets/box64/arm64-v8a.zip` の
  `LICENSE-box64.txt` と、アプリの設定 → 個人設定 →「オープンソースのライセンス」にある。
- SDL2・SDL2_image・SDL2_mixer・SDL2_ttf は zlib ライセンス (SDL2_ttf に含まれる FreeType は
  FreeType License)。SDL 1.2 互換は Debian の `libsdl1.2debian` (sdl12-compat、zlib ライセンス)。
- libgcc / libstdc++ は Debian 13 (trixie) の公式パッケージ `libgcc-s1` `libstdc++6`
  (GPL-3.0 以降 + GCC Runtime Library Exception、ソースは Debian のソースパッケージ `gcc-14`)。
- glibc は LGPL-2.1 以降。使っている版と調整内容 (パッチ) のソースは
  https://github.com/termux-pacman/glibc-packages の `gpkg/glibc` にある。
  版は APK 内の `assets/glibc/VERSIONS.txt` に記録している。

## 権限

| 権限 | 用途 |
| --- | --- |
| スーパーユーザー (su) | 実行ファイルの実行、`pm install`、ARM64 の仮想マシン (QEMU を root で動かして `/dev/kvm` を使う) |
| INTERNET / ACCESS_NETWORK_STATE | 制限モードで実行したプログラムの通信 |
| REQUEST_INSTALL_PACKAGES | 制限モードで標準インストーラに APK を渡す |
| MANAGE_EXTERNAL_STORAGE (+ 旧 READ/WRITE) | 制限モードのシェルから `/sdcard` を使う (「権限」ボタンで付与) |

## ビルド

```sh
echo "sdk.dir=/path/to/android-sdk" > local.properties
native/build-sdl.sh         # SDL2 一式をビルド (初回のみ。各 CPU 向けの GNU クロスコンパイラが必要)
native/build-shim.sh        # root なし実行用の補助ライブラリをビルド
./fetch-glibc.sh            # glibc 一式を Debian から取得して SDL2 と合わせる (初回のみ)
./fetch-qemu.sh             # CPU エミュレータ (QEMU) を Termux から取得 (初回のみ。VNC のキーボードの対応表も取り、
                            # libslirp の resolv.conf の場所をこのアプリの場所に書き換える)
./fetch-clamav.sh           # ウイルス対策エンジン (ClamAV) を Termux から取得 (初回のみ)
./fetch-box64.sh            # x86_64 を速く動かす Box64 を Termux から取得 (任意。無ければ QEMU で動く)
./fetch-skk.sh              # ローマ字入力の変換の辞書 (SKK-JISYO.L) を取得して変換 (結果はリポジトリに入れてある)
./gradlew assembleRelease   # app/build/outputs/apk/release/app-release.apk
```

Java のライブラリには依存していない。
補助プログラム `ptyrun` (シェルを疑似端末の中で動かす) はビルド済みのものを
`app/src/main/jniLibs` に入れてある。`native/ptyrun.c` を変えたら
`ANDROID_NDK_HOME=... native/build.sh` で作り直す (KVM の診断とコアの固定の `libbrkvm.so`、保護モードの KVM の
調整役 `libbrkvmshim.so`、Wine 用の `libbrcp932.so`・`libbrxwin.so` なども同じ)。mkexe の TCC も同じくビルド済みで、
作り直すときは `ANDROID_NDK_HOME=... native/build-tcc.sh` (GitHub Actions の build-mkexe でもできる)。X11 用の PRoot (`libproot.so`・`libproot-loader.so`)
も同じくビルド済みで、作り直すときは `ANDROID_NDK_HOME=... native/build-proot.sh`。署名は同梱の `bionicrunner.keystore`
(自前配布用の固定鍵・パスワードは `app/build.gradle` に記載) で行うので、
再ビルドしても上書き更新できる。Play ストア等で公開する場合は非公開の鍵に差し替えること。
