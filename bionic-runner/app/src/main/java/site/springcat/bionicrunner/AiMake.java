package site.springcat.bionicrunner;

import android.content.Context;
import android.os.Build;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.security.KeyPairGenerator;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.cert.X509Certificate;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * 「AI に作らせる」の中身。
 *
 * ふだんは、AI に「できあがったファイル」(APK・Belf・Gelf・EXE) を作らせる指示を作る ({@link #filePrompt})。
 * AI がほかの場所で作った APK は、この端末の AI 用の鍵で署名し直す ({@link #resign})。
 *
 * AI がソースしか渡せなかったときや、ほかのアプリが aimake で頼んだときは、端末の上で作る ({@link #make}):
 * - APK: Android アプリ。index.html を 1 つ、ひな形の APK に入れ、この端末だけの鍵 (Android の鍵の保管庫) で署名する ({@link AiApk})
 * - Belf: Android (bionic) 用の ELF。C のソースを 1 つ、同梱の mkexe (TCC) で作る
 * - Gelf: Linux (glibc) 用の ELF。同じく mkexe -t glibc で作る
 * - EXE: Windows 用 (x86_64)。C のソースを、スマホの上で直接動く TCC (libtccwin64.so、native/build-tcc-win64.sh)
 *        で作る。QEMU も mingw-w64 も要らない。TCC で作れないソース (ヘッダが足りないなど) は、amd64 の環境の
 *        mingw-w64 の gcc が入っていれば、そちらで作り直す (Wine で動かす)
 * - FApp: Mac に似せた Bionic Runner 独自のアプリ (.fapp)。HTML を 1 つ、FApp の形にまとめる ({@link FApp})
 * - MS-DOS: 16bit の .com。アセンブリ (NASM) のソースを Linux の環境の nasm で作る (DOSBox で動かす)
 * - FApp (Swift): Swift で書いて Android 用にビルドした実行ファイルを入れた FApp。端末の上ではビルドできないので、
 *   AI にビルドしてもらう
 *
 * AI そのものはこのアプリに入っていない (API キーは使わない)。できたもの・受け取ったものは作業領域の ai/名前/ に置く。
 */
final class AiMake {

    enum Kind {
        APK("apk", "APK (Android アプリ)", "index.html"),
        BELF("Belf", "Belf (Android 用の実行ファイル)", "main.c"),
        GELF("Gelf", "Gelf (Linux・glibc 用の実行ファイル)", "main.c"),
        MACHO("macho", "Mach-O (Mac・Apple シリコンのプログラム)", "main.c"),
        SELF("Self", "Self (独自の CPU「splibic」の実行ファイル)", "main.c"),
        SELF32("Self32", "Self32 (独自の CPU「SPR32」・32bit の実行ファイル)", "main.c"),
        EXE("exe", "EXE (Windows のプログラム)", "main.c"),
        FAPP("fapp", "FApp (Mac 風のアプリ・HTML)", "index.html"),
        SWIFT("swift", "FApp (Swift で書いた Mac 風のアプリ)", "main.swift"),
        HTML("html", "HTML (ゲームモードのページ・近くの端末と通信も)", "index.html"),
        BHTML("bhtml", "拡張 HTML (.bhtml・とても大きな数)", "index.bhtml"),
        DOS("com", "MS-DOS のプログラム (.com)", "main.asm");

        final String ext, label, source;

        Kind(String ext, String label, String source) {
            this.ext = ext;
            this.label = label;
            this.source = source;
        }

        /** AI にはソースを書いてもらい、この端末の上で作る (か、そのまま動かす) 種類か */
        boolean sourceOnly() {
            return this == SELF || this == SELF32 || this == HTML || this == BHTML;
        }

        /** 中身が HTML の種類か */
        boolean html() {
            return this == APK || this == FAPP || this == SWIFT || this == HTML || this == BHTML;
        }

        static Kind of(String s) {
            if (s == null) return null;
            for (Kind k : values()) if (k.ext.equalsIgnoreCase(s) || k.name().equalsIgnoreCase(s)) return k;
            return null;
        }
    }

    interface Log {
        void line(String s);
    }

    private static final String KEY_ALIAS = "bionicrunner-aimake";
    /** 作る・道具を入れるのは 1 つずつ (同じフォルダの取り合いと、待ちの行列を防ぐ) */
    private static final java.util.concurrent.locks.ReentrantLock BUSY = new java.util.concurrent.locks.ReentrantLock();
    private static final String BUSY_MESSAGE = "いま別のものを作っています (か、道具を入れています)。終わってから、もう一度試してください";
    private static final String MINGW = "x86_64-w64-mingw32-gcc";

    private AiMake() {
    }

    /** 作ったものを置く場所 (作業領域の ai/) */
    static File dir(Context c) {
        return new File(WorkspaceAccess.home(c), "ai");
    }

    /**
     * 名前を、ファイル名・パッケージ名に使える形にする (英数字と - _ だけ。空なら app)。
     * 日本語など使えない文字があれば、元の名前から作った短い印 (SHA-256 の先頭 8 文字) を付けて見分ける
     * (「メモ帳」→ app_1a2b3c4d)。同じ名前なら毎回同じになる (作り直すと上書きの更新になる)
     */
    static String safeName(String name) {
        String t = name == null ? "" : name.trim().replaceAll("\\s+", "_");
        String n = t.replaceAll("[^A-Za-z0-9_-]", "");
        if (n.length() > 32) n = n.substring(0, 32);
        if (!n.equals(t) && !t.isEmpty()) {
            String h = hash8(t);
            n = n.replaceAll("^[_-]+|[_-]+$", "");
            n = n.isEmpty() ? "app_" + h : n + "_" + h;
        }
        return n.isEmpty() ? "app" : n;
    }

    private static String hash8(String s) {
        try {
            byte[] d = java.security.MessageDigest.getInstance("SHA-256").digest(s.getBytes(StandardCharsets.UTF_8));
            StringBuilder sb = new StringBuilder();
            for (int i = 0; i < 4; i++) sb.append(String.format(Locale.ROOT, "%02x", d[i]));
            return sb.toString();
        } catch (java.security.NoSuchAlgorithmException e) {
            return Integer.toHexString(s.hashCode());
        }
    }

    /** APK のパッケージ名 (名前ごとに決まる。同じ名前で作り直すと上書きの更新になる) */
    static String packageName(String name) {
        String n = safeName(name).toLowerCase(Locale.ROOT).replaceAll("[^a-z0-9_]", "_");
        if (!Character.isLetter(n.charAt(0))) n = "a" + n;
        return "site.springcat.aiapp." + n;
    }

    // ------------------------------------------------------------------ 使えるか

    /** 作れるか。作れなければ理由 (作れるなら null) */
    static String unavailable(Context c, Kind k) {
        switch (k) {
            case APK:
            case FAPP:
                return null;
            case SWIFT:
                return "Swift は、この端末の上ではビルドできません。AI に、ビルドした .fapp を作ってもらってください";
            case DOS:
                return Linux.ready(c) ? null
                        : "Linux の環境がありません (設定 → 追加機能 → Linux を入れてください。ソースは環境の中の nasm で作ります)";
            case BELF:
            case GELF:
            case SELF:
                return Mkexe.available(c) ? null : "この端末では作れません (64bit の ARM 端末だけ)";
            case SELF32:
                if (!Mkexe.available(c)) return "この端末では作れません (64bit の ARM 端末だけ)";
                return can32() ? null : "この端末は 32bit のプログラムを動かせないので、SPR32 (Self32) は動きません。"
                        + "「Self (splibic)」を選んでください";
            case HTML:
                return null;
            case MACHO:
                return MachORun.available(c) ? null : "この端末は arm64 ではないので、Mac のプログラムを動かせません (64bit の ARM 端末だけ)";
            case BHTML:
                return BigJs.enabled(c) ? null : BigJs.NOT_INSTALLED;
            default:
                if (tccWin64(c)) return null; // スマホの上の TCC で作れる
                if (!Amd64.ready(c)) return "amd64 の環境がありません (設定 → 追加機能 → Linux の「amd64 (x86_64)」を入れてください)";
                if (!exeToolsReady(c)) {
                    return "EXE を作る道具 (mingw-w64) がありません。「AI に作らせる」の画面の下の「EXE を作る道具を入れる」を押してください";
                }
                return null;
        }
    }

    /** 32bit のプログラムを動かせる端末か (SPR32 用。mkexe と同じく /system/bin/linker で見る) */
    static boolean can32() {
        return Build.SUPPORTED_32_BIT_ABIS.length > 0 && new File("/system/bin/linker").exists();
    }

    /** スマホの上で直接 EXE を作る TCC があるか (64bit の ARM 端末) */
    static boolean tccWin64(Context c) {
        return new File(c.getApplicationInfo().nativeLibraryDir, "libtccwin64.so").isFile();
    }

    static boolean exeToolsReady(Context c) {
        return new File(Amd64.rootfs(c), "usr/bin/" + MINGW).exists();
    }

    /** amd64 の環境に mingw-w64 の gcc を入れる (約 230MB。数分〜十数分) */
    static void installExeTools(Context c, Log log) throws IOException {
        PowerSave.checkDownload();
        if (!Amd64.ready(c)) throw new IOException("amd64 の環境がありません");
        if (!BUSY.tryLock()) throw new IOException(BUSY_MESSAGE);
        try {
            log.line("amd64 の環境に mingw-w64 (Windows 用の gcc) を入れています。QEMU を通すので、数分〜十数分かかります…");
            String out = Amd64.run(c, "apk update && apk add mingw-w64-gcc 2>&1 | tail -20", 3600);
            log.line(out.trim());
            if (!exeToolsReady(c)) throw new IOException("入れられませんでした");
            log.line("入れました");
        } finally {
            BUSY.unlock();
        }
    }

    // ------------------------------------------------------------------ 指示文

    /**
     * AI に、できあがった実行ファイルそのもの (APK・Belf・Gelf・EXE) を作らせる指示。
     * AI のコードを実行できる環境 (ChatGPT のデータ分析・Claude のコード実行など) でビルドして、ファイルで渡してもらう
     */
    static String filePrompt(Context c, Kind k, String name, String request) {
        return filePrompt(c, k, name, request, null);
    }

    /**
     * problem に、前に受け取ったものの困ったところ (エラーの文など) を入れると、直して作り直してもらう指示になる
     */
    static String filePrompt(Context c, Kind k, String name, String request, String problem) {
        String want = request == null || request.trim().isEmpty() ? "(ここに作りたいものを書いてください)" : request.trim();
        String n = safeName(name);
        String shown = name == null || name.trim().isEmpty() ? n : name.trim();
        String abi = Build.SUPPORTED_ABIS[0];
        String arch = arch(abi);
        if (arch == null) arch = abi;
        long page = MainActivity.pageSize();
        RootCheck.Result rc = RootCheck.last();
        boolean root = rc != null && rc.state == RootCheck.State.GRANTED;
        String device = Build.MANUFACTURER + " " + Build.MODEL + " (Android " + Build.VERSION.RELEASE + "・API "
                + Build.VERSION.SDK_INT + "・CPU " + abi + "・メモリのページ " + page / 1024 + "KB" + (root ? "・root あり" : "") + ")";
        boolean fix = problem != null && !problem.trim().isEmpty();
        String intro = fix
                ? "前に作ってもらった「" + shown + "」(" + k.label + ") が、うまくいきませんでした。直して、作り直したファイルを渡してください。\n\n"
                + "# 起きたこと\n" + problem.trim() + "\n\n"
                : "";
        String head = "# 作りたいもの\n" + want + "\n\n";
        String how = "# 渡し方 (いちばん大事)\n"
                + "- ソースを見せるだけで終わらせず、あなたのコードを実行できる環境 (サンドボックス) で実際にビルドし、"
                + "できあがったファイルを **ダウンロードできるファイル** として渡す\n"
                + "- 足りない道具は、その環境に入れてよい (pip・apt・公式のアーカイブなど。例: pip install ziglang で zig cc が使える)\n"
                + "- 渡す前に、file コマンドなどで形式 (CPU・種類) が条件どおりか確かめ、その結果も書く\n"
                + "- 使ったソースも答えの中に見せる (あとで直してもらうときのため)\n"
                + "- どうしてもビルドできない場合だけ、理由と、代わりにできることを書く\n"
                + "- 説明・画面の文字・コメントは日本語にする。短い使い方の説明も付ける\n\n"
                + "# 使う端末\n" + device + "。受け取ったファイルは、アプリ「Bionic Runner」で開いて使う "
                + "(開く前に形式を確かめ、APK はインストール、実行ファイルは登録して実行する)\n\n";
        String pageRule = page > 4096
                ? "- この端末はメモリのページが " + page / 1024 + "KB。リンクのときに -Wl,-z,max-page-size=" + page
                + " を付ける (付けないと読み込めない)\n"
                : "";
        // ソースだけを渡してもらう種類 (Self・HTML・拡張 HTML) の渡し方
        String howSource = "# 渡し方 (いちばん大事)\n"
                + "- 完成した、省略のないファイルを **ダウンロードできるファイル** として渡す (ファイルを作れないときだけ、"
                + "1 つのコードブロック (```) にまとめて答えに書く)\n"
                + "- コードを実行できる環境があれば、渡す前に自分で確かめる (下の「確かめ方」)\n"
                + "- 説明・画面の文字・コメントは日本語にする。短い使い方の説明も付ける\n\n"
                + "# 使う端末\n" + device + "。受け取ったファイルは、アプリ「Bionic Runner」で開いて使う\n\n";
        String term = "- 画面は「出力が流れる欄」と「1 行ずつ送る入力欄」だけの簡易端末 (TERM=dumb)。"
                + "標準出力へ文字を出し、標準入力から 1 行ずつ読む。curses・色・1 文字ずつのキー入力・GUI は使えない。"
                + "入力を待つ前に出力を flush する\n"
                + "- 作業ディレクトリは $HOME (書き込める)。一時ファイルは環境変数 TMPDIR の場所。/tmp は無い\n";
        switch (k) {
            case APK:
                return intro + "Android アプリ (APK ファイル) を作って、ファイルで渡してください。\n\n" + head + how
                        + "# 条件\n"
                        + "- ファイル名: " + n + ".apk。アプリの名前: " + shown + "。パッケージ名: " + packageName(n)
                        + " (必ずこの名前にする。ほかのアプリと重ならないように)\n"
                        + "- minSdkVersion は 24、targetSdkVersion は 34 以上\n"
                        + "- 署名はしなくてよい (しても構わない)。Bionic Runner が、この端末の鍵で署名し直してからインストールする\n"
                        + "- この端末の CPU (" + abi + ") で動くこと。ネイティブのライブラリ (.so) を入れるなら、その CPU 用を入れ、"
                        + "16KB の境界で作る (-Wl,-z,max-page-size=16384)\n"
                        + "- 作り方は自由 (Android SDK の Gradle・aapt2 と d8・Kotlin・Java・WebView に HTML を入れる形など)。"
                        + "Android SDK を入れられないなら、WebView で HTML を表示するだけのアプリにしてよい\n"
                        + "- 縦向きのスマホで使いやすい画面。権限は本当に要るものだけ\n";
            case BELF:
                return intro + "Android の端末で、コマンドとして動く実行ファイル (ELF) を作って、ファイルで渡してください。\n\n" + head + how
                        + "# 条件\n"
                        + "- ファイル名: " + n + "。CPU は " + arch + " (" + abi + ")。形式は ELF の実行ファイル\n"
                        + (root
                        ? "- Android の bionic に動的リンク (Android NDK の clang で --target=" + ndkTarget(abi) + "、PIE) か、"
                        + "静的リンク (例: zig cc -target " + arch + "-linux-musl -static -O2。Go なら CGO_ENABLED=0 GOOS=linux GOARCH="
                        + goArch(abi) + "、Rust なら " + arch + "-unknown-linux-musl)。この端末は root があるので、静的リンクでも動く\n"
                        : "- Android の bionic に動的リンクする: Android NDK の clang で --target=" + ndkTarget(abi) + " (PIE)。"
                        + "**静的リンクは不可** (root の無い端末では、静的リンクの実行ファイルを動かせない)。"
                        + "NDK を入れられないときは、そう伝える (代わりに glibc 用 (Gelf) で作ってもらう)\n")
                        + pageRule + term
                        + "- 名前解決 (DNS) は Android の仕組みで使える (bionic のとき)\n";
            case GELF:
                return intro + "Linux (glibc) 用の実行ファイル (ELF) を作って、ファイルで渡してください。Android の端末の上で、"
                        + "アプリ「Bionic Runner」が同梱の glibc で動かします (root は要らない)。\n\n" + head + how
                        + "# 条件\n"
                        + "- ファイル名: " + n + "。CPU は " + arch + " (" + abi + ")。形式は ELF の実行ファイルで、"
                        + "glibc に動的リンク (インタープリタは " + glibcLoader(abi) + ")\n"
                        + "- 例: zig cc -target " + arch + "-linux-gnu.2.31 -O2 (pip install ziglang)、"
                        + arch + "-linux-gnu-gcc -O2 (Debian・Ubuntu の gcc-" + arch + "-linux-gnu)。"
                        + "使うライブラリは libc・libm・libpthread・libdl だけ (ほかのライブラリは静的リンクして入れる)。"
                        + "glibc 2.41 より新しい関数は使わない\n"
                        + pageRule + term
                        + "- /etc/resolv.conf が無いので、名前解決 (DNS) はできない\n";
            case MACHO:
                return intro + "Mac (Apple シリコン) のコマンドのプログラム (Mach-O の実行ファイル) を作って、ファイルで渡してください。"
                        + "Android の端末の上で、アプリ「Bionic Runner」が自作のローダーで動かします (この端末と Apple シリコンの Mac は "
                        + "CPU が同じなので機械語はそのまま動き、Mac の libSystem の関数 (printf・malloc・open など) を Android の同じ働きの"
                        + "関数につなぎます。本物の Mac は要りません)。\n\n" + head + how
                        + "# 条件\n"
                        + "- ファイル名: " + n + " (拡張子なし)。形式は Mach-O の 64bit の実行ファイル (MH_EXECUTE)、CPU は arm64 "
                        + "(file コマンドで「Mach-O 64-bit executable arm64」)。arm64e だけのものは動かない。"
                        + "x86_64 (Intel Mac) 用も動くが、この端末では x86_64 の CPU エミュレータ (QEMU) の上で動くので遅い。"
                        + "ユニバーサル (fat) なら arm64 を入れる\n"
                        + "- 作り方の例 (Mac が無くてよい): pip install ziglang して python -m ziglang cc -target aarch64-macos -O2 -o "
                        + n + " main.c (C++ なら python -m ziglang c++ -target aarch64-macos)。zig は Mac 用のリンクと署名 (ad-hoc) まで"
                        + "自分でする。Mac の SDK があれば clang -arch arm64 でもよい\n"
                        + "- 言語は C か C++ (C++ の例外・標準ライブラリも使える)。Go・Rust・Swift は使わない\n"
                        + "- 使ってよい Mac の部品: libSystem (C の標準ライブラリ・POSIX・pthread・socket・GCD の一部)・libc++・libz。"
                        + "CoreFoundation・Security (乱数)・CommonCrypto (MD5・SHA・HMAC)・CoreGraphics・CoreText・ImageIO は、"
                        + "よく使う関数の一部だけ。ほかのフレームワーク (Metal・AVFoundation・UIKit・SwiftUI など) は使わない "
                        + "(入っていない関数を呼ぶと「未対応の Mac の関数」と出て止まる)。Mac の SDK が使えて Objective-C で書くなら、"
                        + "Foundation と AppKit の一部 (NSWindow・NSView の drawRect:・NSButton・NSTextField・NSTimer など。nib・storyboard は不可) "
                        + "も使える\n"
                        + term
                        + "- /System・/Library・~/Library などの Mac の場所は無い。設定やデータは HOME の下に書く\n";
            case SELF:
            case SELF32: {
                boolean b32 = k == Kind.SELF32;
                String cpu = b32 ? "SPR32" : "splibic";
                return intro + "C 言語で、コマンドとして動くプログラムを作り、**C のソース 1 つ (main.c)** をファイルで渡してください。"
                        + "アプリ「Bionic Runner」が、Android の端末の上で、独自の CPU「" + cpu + "」の実行ファイル (" + n + "." + k.ext
                        + ") にして動かします (" + cpu + " は Bionic Runner のために作った架空の CPU なので、あなたの環境ではビルドできません。"
                        + "ビルドは端末の上でします)。\n\n" + head + howSource
                        + "# 条件\n"
                        + "- C 言語 (C99。C11 の多くも可) のソース main.c 1 つ。C++・インラインアセンブラ (asm)・"
                        + "__builtin_return_address などの特別な組み込み関数は使えない (コンパイラは TCC)\n"
                        + "- 端末の上で mkexe -t " + cpu.toLowerCase(Locale.ROOT) + " -o " + n + " main.c と同じようにビルドする "
                        + "(tcc で -lm 付き)。使えるライブラリは Android の bionic の libc・libm (と libz・liblog)。"
                        + "pthread は -lpthread なしで使える\n"
                        + "- データの形は " + (b32 ? "32bit の ARM の Android (ILP32: int・long・ポインタ 32bit)"
                        : "64bit の ARM の Android (LP64: int 32bit、long・ポインタ 64bit)")
                        + " と同じ。char は符号なし。sizeof で書き、大きさを決め打ちしない\n"
                        + "- 命令を 1 つずつ読んで動かすので、ふつうより数十倍遅い。重い計算は控えめにする\n"
                        + term
                        + "- 通信 (socket・getaddrinfo) は Android の DNS で使える\n\n"
                        + "# 確かめ方 (できれば)\n"
                        + "- あなたの環境の gcc か clang で gcc -std=c99 -Wall -O2 main.c -lm -lpthread のようにふつうの Linux 用に"
                        + "ビルドし、警告とエラーが無いこと・動きが正しいことを確かめてから渡す (GCC だけの拡張は使わない)\n";
            }
            case HTML:
            case BHTML: {
                boolean big = k == Kind.BHTML;
                return intro + (big ? "「拡張 HTML」(.bhtml) のページ" : "HTML のページ (ゲームやツール)")
                        + "を 1 つのファイル (" + n + "." + k.ext + ") で作って、ファイルで渡してください。アプリ「Bionic Runner」の"
                        + "「ゲームモード」(Android の WebView を画面いっぱいに使う) で開きます。\n\n" + head + howSource
                        + "# 条件\n"
                        + "- ファイル名: " + n + "." + k.ext + "。HTML 1 つで完結させる (CSS は <style>、JavaScript は <script>)。"
                        + "画像は SVG・Canvas・絵文字・data: URL で作る\n"
                        + "- 表示は Android の WebView (Chrome と同じ最新の機能)。縦向きのスマホで使いやすくする "
                        + "(<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">)。タップで操作できるようにする\n"
                        + "- 画面の下に、Bionic Runner の ↑↓←→・Enter・Space などのボタンが並ぶ。押すと、ページには本物のキーと"
                        + "同じ keydown・keyup (key・code・keyCode) が届く。キーボードの操作はそれで受け取ってよい\n"
                        + "- 保存は localStorage。<input type=\"file\"> でファイルを選べる。a.download と Blob の URL で作ったファイルは、"
                        + "端末の「ダウンロード」フォルダに保存される\n"
                        + "- 外部のライブラリ・フォント・CDN は、できるだけ使わない (オフラインでも動くように)\n"
                        + (big ? BHTML_RULES : "")
                        + LOCALBASE_RULES
                        + "\n# 確かめ方 (できれば)\n"
                        + "- コードを実行できる環境があれば、ブラウザ (Playwright・Chromium など) で開いて、スクリプトのエラーが出ないことを"
                        + "確かめてから渡す" + (big ? " (大きな数の書き換えは Bionic Runner がするので、ふつうのブラウザでは 1e308 を超えると "
                        + "Infinity になる。そこは気にしなくてよい)" : "") + "\n";
            }
            case FAPP:
                return intro + "「FApp」(.fapp) というアプリを作って、ファイルで渡してください。FApp は、Android のアプリ「Bionic Runner」"
                        + "独自の、Mac のアプリ (.app) に似せた形のアプリで、Mac 風の専用の画面 (メニューバー・窓・Dock) の窓の中で動きます。"
                        + "中身は HTML・CSS・JavaScript です。\n\n" + head + how + FAPP_FORMAT
                        + "# 条件\n"
                        + "- ファイル名: " + n + ".fapp。名前 (name): " + shown + "。識別子 (id): " + fappId(n) + "\n"
                        + "- zip で作る (例: Python の zipfile)。mimetype をいちばん最初に、圧縮しないで (ZIP_STORED) 入れる。"
                        + "ほかは圧縮してよい\n"
                        + FAPP_RULES;
            case SWIFT:
                return intro + "「FApp」(.fapp) というアプリを、Swift で書いて作り、ファイルで渡してください。FApp は、Android のアプリ"
                        + "「Bionic Runner」独自の、Mac のアプリ (.app) に似せた形のアプリです。Mac の .app と同じように、"
                        + "Contents/MacOS/ に実行ファイルを入れます。Bionic Runner の Mac 風の画面の窓の中の、文字端末 (ゲームモードと同じ) "
                        + "で動きます。\n\n" + head + how
                        + "# FApp の形 (zip)\n"
                        + "```\nmimetype                  … 中身は application/x-fapp (改行なし)。いちばん最初に、圧縮しないで入れる\n"
                        + "Contents/Info.json        … 下の JSON\n"
                        + "Contents/MacOS/" + n + "        … Swift でビルドした実行ファイル\n"
                        + "Contents/Frameworks/*.so  … (要るときだけ) 実行ファイルが使う共有ライブラリ\n```\n"
                        + "Info.json の例:\n```json\n{\"format\": \"fapp-1\", \"id\": \"" + fappId(n) + "\", \"name\": \"" + shown
                        + "\", \"version\": \"1.0\", \"icon\": \"🐱\", \"executable\": \"" + n + "\",\n"
                        + " \"window\": {\"width\": 640, \"height\": 420},\n"
                        + " \"menus\": [{\"title\": \"ゲーム\", \"items\": [{\"title\": \"はじめから\", \"action\": \"restart\"}]}]}\n```\n"
                        + "icon は絵文字 1 つ。menus は無くてもよい。メニューの項目が押されると、action の文字と改行が、"
                        + "プログラムの標準入力に送られる\n\n"
                        + "# 条件\n"
                        + "- ファイル名: " + n + ".fapp\n"
                        + "- 言語は Swift。Swift の公式の「Swift SDK for Android」で、Android (" + arch + "、API 24 以上) 用にビルドする "
                        + "(例: swift build -c release --swift-sdk " + arch + "-unknown-linux-android28 --static-swift-stdlib)。"
                        + "Swift の標準ライブラリは静的リンクして、1 つの実行ファイルで動くようにする。"
                        + "どうしても共有ライブラリ (libswiftCore.so・libc++_shared.so など) が要るなら、Contents/Frameworks/ に入れる\n"
                        + "- できた実行ファイルは ELF (" + arch + "、インタープリタは /system/bin/linker64)\n"
                        + "- リンクのときに -Xlinker -z -Xlinker max-page-size=16384 を付ける (16KB のページの端末でも読み込めるように)\n"
                        + "- Foundation は使ってよい (静的リンクできるなら)。UIKit・AppKit・SwiftUI は無い (Mac・iPhone の画面の部品は使えない)\n"
                        + "- 画面は文字端末 (TERM=xterm-256color)。print で文字を出す。ANSI のエスケープ (色・カーソル移動・画面の消去) が使える。"
                        + "大きさ (文字の数) は環境変数 COLUMNS と LINES。入力は readLine() で 1 行ずつ読む "
                        + "(下に ↑↓←→・Enter・Space などのボタンがあり、矢印は ESC [ A などで来る)\n"
                        + "- 書き込める場所は環境変数 HOME (FApp ごとに分かれている)。インターネットは使わない\n"
                        + "- 説明・画面の文字・コメントは日本語にする\n";
            case DOS:
                return intro + "MS-DOS のプログラム (.com) を作って、ファイルで渡してください。Android の端末の上で、"
                        + "アプリ「Bionic Runner」が DOSBox で動かします。\n\n" + head + how
                        + "# 条件\n"
                        + "- ファイル名: " + n + ".com。16bit の MS-DOS の .com 形式 (見出しの無い機械語。"
                        + "0100h から読み込まれる。MZ の .exe にはしない)。大きさは 65280 バイトまで\n"
                        + "- 作り方の例: NASM のアセンブリで org 100h・bits 16 と書き、nasm -f bin -o " + n + ".com main.asm "
                        + "(apt install nasm か pip install nasm などで入れる)。C で書くなら OpenWatcom (wcl -mt) や "
                        + "gcc-ia16 (-mcmodel=tiny) でもよい。どうしても道具が無ければ、Python で機械語のバイトを直接書いてもよい "
                        + "(そのときは各命令の意味をコメントで示す)\n"
                        + "- CPU は 8086〜386 の実モード。使えるのは DOS の割り込み (int 21h)、BIOS の割り込み (int 10h の画面・"
                        + "int 16h のキー・int 1Ah の時計) と、画面のメモリへの直接書き込み (テキストは B800h、"
                        + "VGA の 320x200・256 色 (mode 13h) は A000h)。音は PC スピーカー (ポート 61h・43h・42h)\n"
                        + "- Windows の API・DOS の拡張 (DPMI・DOS/4GW)・ネットワークは使わない\n"
                        + "- DOSBox には日本語の文字 (シフト JIS の字形) が無いので、**画面に出す文字は英語かローマ字** にする "
                        + "(説明とソースのコメントは日本語でよい)\n"
                        + "- 終わるときは int 21h の 4Ch で DOS に戻る。キーを待つなら int 16h を使う。"
                        + "Esc キーで終われるようにする\n";
            default:
                return intro + "Windows のプログラム (.exe) を作って、ファイルで渡してください。Android の端末の上で、"
                        + "アプリ「Bionic Runner」が Wine で動かします。\n\n" + head + how
                        + "# 条件\n"
                        + "- ファイル名: " + n + ".exe。x86_64 (64bit) の Windows の実行ファイル (PE32+)\n"
                        + "- 例: x86_64-w64-mingw32-gcc -O2 -static (Debian・Ubuntu の gcc-mingw-w64-x86-64)、"
                        + "zig cc -target x86_64-windows-gnu。画面のあるプログラムは -mwindows を付ける。"
                        + "Go なら GOOS=windows GOARCH=amd64、Rust なら x86_64-pc-windows-gnu\n"
                        + "- 1 つの exe だけで動くこと (libstdc++-6.dll などの DLL が要らないよう、静的リンクする)\n"
                        + "- 画面は Win32 API (CreateWindow・GDI) で作る。.NET・DirectX 12・UWP・WinRT は使わない\n"
                        + "- 日本語の文字は、W の付く関数 (MessageBoxW など) と L\"文字\" で扱う\n";
        }
    }

    /** FApp の識別子 (名前から作る) */
    static String fappId(String n) {
        String id = safeName(n).toLowerCase(Locale.ROOT).replaceAll("[^a-z0-9_]", "_");
        if (!Character.isLetter(id.charAt(0))) id = "a" + id;
        return "site.springcat.aifapp." + id;
    }

    /** FApp (HTML) の形の説明 (AI に渡す) */
    private static final String FAPP_FORMAT = "# FApp の形 (zip)\n"
            + "```\nmimetype                       … 中身は application/x-fapp (改行なし)。いちばん最初に、圧縮しないで入れる\n"
            + "Contents/Info.json             … 下の JSON\n"
            + "Contents/Resources/index.html  … 画面。ほかの部品 (画像・JS・CSS) も Contents/Resources/ に置ける\n```\n"
            + "Info.json の例:\n```json\n{\"format\": \"fapp-1\", \"id\": \"site.example.memo\", \"name\": \"メモ\", \"version\": \"1.0\",\n"
            + " \"main\": \"index.html\", \"icon\": \"📝\", \"description\": \"短い説明\",\n"
            + " \"window\": {\"width\": 480, \"height\": 360},\n"
            + " \"menus\": [{\"title\": \"ファイル\", \"items\": [{\"title\": \"新規\", \"action\": \"new\", \"key\": \"N\"},\n"
            + "   {\"title\": \"保存…\", \"action\": \"save\", \"key\": \"S\"}]}]}\n```\n"
            + "icon は絵文字 1 つか、Resources の中の画像の名前 (icon.png など)。window は窓の大きさ (CSS の px)。"
            + "menus はメニューバーに出すメニュー (「ウインドウ」などは画面が自分で付ける)\n\n";

    /** FApp の HTML の決まりごと */
    private static final String FAPP_RULES =
            "- 窓の中いっぱいに表示される (窓は大きさを変えられる)。Mac のアプリらしい、落ち着いた見た目にする "
            + "(白・薄い灰色・角の丸いボタン・-apple-system のフォントなど)。スマホでも押しやすい大きさ\n"
            + "- JavaScript で使える命令 (Bionic Runner が自動で入れる。<script> で読み込まなくてよい):\n"
            + "  fapp.onMenu(action => { … })  メニューの項目が押されたとき (action は Info.json の action)\n"
            + "  fapp.setTitle(\"題名\")  /  await fapp.alert(\"文\")  /  await fapp.confirm(\"文\") → true・false  /  "
            + "await fapp.prompt(\"文\", \"初め\") → 文か null  /  fapp.toast(\"文\")\n"
            + "  await fapp.saveFile(\"名前.txt\", 文) → {ok, name}  /  await fapp.openFile() → {ok, name, text}  /  fapp.quit()\n"
            + "  (alert・confirm・prompt は、ブラウザのものではなく fapp. のものを使う)\n"
            + "- 保存は localStorage を使う (FApp ごとに分かれていて、閉じても残る)\n"
            + "- インターネットにはつながらない (外部のライブラリ・フォント・CDN・fetch は使えない)。全部ファイルの中に入れる\n"
            + "- 説明・画面の文字・コメントは日本語にする\n";

    /** 拡張 HTML (.bhtml) の説明 (AI への指示) */
    private static final String BHTML_RULES =
            "- **拡張 HTML**: Bionic Runner が、ページの中の <script> を書き換えてから動かすので、数が Infinity にならない "
            + "(1e200 * 1e200 が 1e+400 になる)。クリッカー・放置ゲームのように、数がとても大きくなるものに向く。"
            + "+ - * / % **・比べる式・+= ・++・Math.pow・floor・log10・max・JSON.parse は、そのまま書けば大きな数に対応する\n"
            + "- 使える道具 (読み込まなくてよい): bigFormat(x) → 1.23K・4.56Qa、bigFormat(x, \"ja\") → 1.23万・4.56億、"
            + "bigFormat(x, \"sci\") → 1.23e+400、big(\"1e500\")、big.cost(基本, 倍率, 持っている数, 買う数)、"
            + "big.buyMax(お金, 基本, 倍率, 持っている数) → 買える数、big.log10(x)・big.cmp(a, b)・big.isBig(x)\n"
            + "- 大きな数の表示は bigFormat を使う (toFixed・toLocaleString は使わない)。保存は JSON.stringify と "
            + "JSON.parse でそのままできる\n"
            + "- 書き換えないもの: eval・new Function・ビット演算 (| & << など)。大きな数にビット演算は使わない。"
            + "計算はふつうの数より遅いので、1 秒に何万回も計算しない\n";

    /** HTML・拡張 HTML の <localbase> の説明 (AI への指示)。近くの端末と遊ぶものを頼まれたときに使う */
    private static final String LOCALBASE_RULES =
            "- 近くの人と遊ぶもの (対戦・協力・チャットなど) を頼まれたら、Bionic Runner 独自のタグ <localbase> を使う "
            + "(サーバー・Firebase は使わない。同じテザリング・同じ Wi‑Fi の端末同士が直接つながる)。使わないなら書かない:\n"
            + "```html\n<localbase>\npass: input\nrule {\n"
            + "  move { allow: data.x is int && data.x >= 0 && data.x < 8; limit: 30 / 1 }\n"
            + "  chat { allow: data.text is string && data.text.length <= 100 }\n}\n</localbase>\n```\n"
            + "  pass: は合言葉。input と書くと、開いたときに合言葉の入力欄が出る (遊ぶ人同士で決めてもらう。ふつうはこれにする)。"
            + "pass: 123456 のように書くと、その合言葉に決まる。合言葉が同じ端末のデータだけが届く。タグの中身は画面に出ない\n"
            + "  JavaScript: localbase.send(\"名前\", データ) → 送った相手の数 / localbase.on(\"名前\", (データ, 相手の番号) => …) / "
            + "localbase.onPeer(p => …) (p は {id, joined, count}) / localbase.peers・localbase.id。"
            + "データは JSON で送られる (送った本人には届かない)。相手は数秒で自動的につながる\n"
            + "  rule は受け取る側の決まり: 名前ごとの欄に allow: (式)・deny: (式)・limit: 回数 / 秒数・size: バイト数。"
            + "欄を書いた名前しか受け取らない (rule {} ならすべて受け取る)。式は data・name・from・now、== != < <= > >=、"
            + "&& || !、+ - * / %、is string / number / int / boolean / array / object、in [ … ]、.length・.contains()・"
            + ".startsWith()・.has()。送る名前ごとに、届くデータの形に合わせて rule を書く\n"
            + "  どちらの端末も同じ立場 (親・子は無い)。同時に動くので、順番や当たり判定は、決めた 1 台 (例: id の小さい方) "
            + "が決めて送るようにする\n";

    /** Android の ABI 名を、コンパイラの CPU 名 (aarch64 など) に直す。分からなければ null */
    static String arch(String abi) {
        if (abi == null) return null;
        switch (abi) {
            case "arm64-v8a": return "aarch64";
            case "x86_64": return "x86_64";
            case "armeabi-v7a": return "arm";
            case "x86": return "x86";
            case "riscv64": return "riscv64";
            default: return null;
        }
    }

    private static String ndkTarget(String abi) {
        switch (abi) {
            case "x86_64": return "x86_64-linux-android24";
            case "armeabi-v7a": return "armv7a-linux-androideabi24";
            case "x86": return "i686-linux-android24";
            default: return "aarch64-linux-android24";
        }
    }

    private static String goArch(String abi) {
        switch (abi) {
            case "x86_64": return "amd64";
            case "armeabi-v7a": return "arm";
            case "x86": return "386";
            default: return "arm64";
        }
    }

    private static String glibcLoader(String abi) {
        String l = Glibc.loaderName(abi);
        if (l == null) return "/lib/ld-linux-aarch64.so.1";
        return ("x86_64".equals(abi) ? "/lib64/" : "/lib/") + l;
    }

    /** 作りたいものの例 {名前, 作りたいもの} */
    static String[][] examples(Kind k) {
        switch (k) {
            case APK:
                return new String[][]{
                        {"買い物リスト", "買い物リスト。品物を足して、買ったらチェックを付けられる。閉じても残る"},
                        {"タイマー", "キッチンタイマー。分と秒を決めてスタート。終わったら音と振動で知らせる"},
                        {"お絵かき", "指でお絵かきできるアプリ。色と太さを選べて、全部消すボタンがある"},
                        {"電卓", "大きなボタンの電卓。たし算・ひき算・かけ算・わり算と、% と ± がある"},
                };
            case BELF:
                return new String[][]{
                        {"bigfiles", "フォルダの中のファイルを大きい順に並べて、大きさを KB・MB で見やすく出すコマンド。フォルダは引数で渡す"},
                        {"primes", "1 から N までの素数を数えて、かかった時間を出す (速さくらべ)。N は引数で渡す"},
                        {"mojisu", "テキストファイルの文字数 (日本語も 1 文字と数える)・行数を数えるコマンド"},
                };
            case GELF:
                return new String[][]{
                        {"hello", "名前を聞いて、あいさつと今の日時を出すコマンド"},
                        {"sysinfo", "CPU の数・メモリの量・動いている時間 (/proc から読む) を見やすく出すコマンド"},
                        {"keisan", "1 行ずつ式 (例: (1+2)*3) を読んで計算するコマンド。exit で終わる"},
                };
            case MACHO:
                return new String[][]{
                        {"hello", "名前を聞いて、あいさつと今の日時を出すコマンド"},
                        {"wordcount", "テキストファイルの行数・単語数・文字数 (日本語も 1 文字) を数える。C++ の map で多い単語も出す"},
                        {"sha", "ファイルの SHA-256 と MD5 を出すコマンド (CommonCrypto を使う)"},
                };
            case SELF:
            case SELF32:
                return new String[][]{
                        {"kazuate", "1 から 100 の数あてゲーム。大きい・小さいを教えてくれる。何回で当てたかも出す"},
                        {"primes", "1 から N までの素数を数えて、かかった時間を出す (速さくらべ)。N は引数で渡す"},
                        {"calendar", "今月のカレンダーを文字で出す。今日の日付に印を付ける。引数で年と月も選べる"},
                };
            case HTML:
                return new String[][]{
                        {"oekaki-taisen", "近くの人と同じキャンバスに、同時にお絵かきできるページ。色と太さを選べる (<localbase> を使う)"},
                        {"marubatsu", "近くの人と対戦する三目並べ。先手・後手は自動で決める (<localbase> を使う)"},
                        {"block", "ブロック崩し。指でバーを動かす。←→ のボタンでも動かせる。点数と残りの球を出す"},
                };
            case BHTML:
                return new String[][]{
                        {"clicker", "押すとお金が増えるクリッカー。自動で増える施設を買える (値段は 1.15 倍ずつ上がる)。数は 1e+308 を超えても止まらない"},
                        {"houchi", "放置ゲーム。閉じている間も増える (閉じた時刻を保存)。転生すると倍率が上がる"},
                        {"kyodai", "大きな数の電卓。2^10000 や 100! を計算して、日本語の単位 (万・億…無量大数) でも出す"},
                };
            case FAPP:
                return new String[][]{
                        {"電卓", "Mac の電卓のような見た目の電卓。メニューの「表示」で、ふつうと関数電卓を切り替えられる"},
                        {"付箋", "デスクトップに貼る付箋のメモ。色を選べて、閉じても残る。メニューの「ファイル」で書き出せる"},
                        {"時計", "針のあるアナログ時計と、下にデジタルの日時。メニューで 12 時間・24 時間を切り替える"},
                };
            case SWIFT:
                return new String[][]{
                        {"snake", "文字で描くヘビのゲーム。矢印で動かし、エサを食べると伸びる。メニューの「はじめから」でやり直し"},
                        {"kazuate", "1 から 100 の数あてゲーム。大きい・小さいを教えてくれる。回数も出す"},
                        {"tetris", "色付きの文字で描くテトリス。←→で動かし、↑で回し、↓で落とす"},
                };
            case DOS:
                return new String[][]{
                        {"hello", "画面を青くして、真ん中に色付きの文字で Hello と出す。キーを押すと終わる"},
                        {"starfield", "VGA (mode 13h) で、星が奥から手前に飛んでくる画面。Esc で終わる"},
                        {"snake", "テキスト画面 (80x25) のヘビのゲーム。矢印キーで動かし、エサを食べると伸びる。点数も出す"},
                        {"piano", "キーボードの A〜K を押すと、PC スピーカーからドレミが鳴るピアノ"},
                };
            default:
                return new String[][]{
                        {"hello", "ボタンを押すと「こんにちは」とメッセージを出すウィンドウ"},
                        {"clock", "今の時刻を大きく表示して、1 秒ごとに進むウィンドウの時計"},
                        {"memo", "文を書いて、ファイルに保存・開くができるメモ帳 (ウィンドウ)"},
                };
        }
    }

    /**
     * 任意: Bionic Runner の「擬似 root」を使うプログラムにしたいときに、指示の終わりに足す説明。
     * 種類ごとに使える形だけを伝える。使えない種類なら null
     */
    static String pseudoNote(Kind k) {
        String common = "# 擬似 root (任意で使ってよい)\n"
                + "この端末のアプリ「Bionic Runner」には「擬似 root」がある (root が無い端末用)。本物の root ではなく、"
                + "Android のシステムのファイルを書き換えたように見せるしくみ:\n"
                + "- 書き換えた内容は Bionic Runner の専用領域 (内部ストレージの root/Androidsysfile) に写しとして入り、"
                + "本物の Android のファイルは変わらない。写しは Bionic Runner の中だけで本物の代わりに見える\n"
                + "- Android のシステムのファイル (/) は /root/Androidsysfile の中に見える (例: /system/etc/hosts は "
                + "/root/Androidsysfile/system/etc/hosts)\n"
                + "- 擬似 root で動かしたものの中では getuid() (id -u) が 0 に見える。本物の root の機能 "
                + "(カーネル・ほかのアプリの中身・mount・端末の設定を変える) は使えない\n"
                + "- 利用者が設定で「擬似 root を使う」をオンにしていないと働かない。働かないときは、そのことを画面に出して、"
                + "できる範囲で動く (止まったり壊れたりしない) ようにする\n"
                + "- 本物の root を前提にした処理や、端末やほかのアプリを壊す・隠す・守りを外す処理は書かない\n";
        switch (k) {
            case BELF:
            case SELF:
            case SELF32:
                return common
                        + "- このプログラムは Bionic Runner のコマンドプロンプトで動く。/root/Androidsysfile/… の場所を"
                        + "普通の fopen・open で読み書きすれば、擬似 root がオンのときは書き込みが専用領域に入る (特別な API は要らない)\n"
                        + "- 利用者は `sudo ./" + "プログラム` か、コマンドプロンプトで /psu (プロンプトが @ になる) と打ってから動かすと、"
                        + "擬似 root で動かせる。root が要る操作の前に getuid() を調べ、0 でなければ「sudo か /psu で動かしてください」と出す\n\n";
            case GELF:
                return common
                        + "- Gelf (glibc 用) は、Bionic Runner の場所の付け替えが効かないことがある。擬似 root を使う処理は、"
                        + "利用者がコマンドプロンプトで /psu と打ってから動かす前提にし、getuid() が 0 でなければその案内を出す\n\n";
            case APK:
                return common
                        + "- Android アプリからは、Bionic Runner に擬似 root でシェルのコマンドを 1 つ動かしてもらえる:\n"
                        + "  Intent i = new Intent(\"" + PseudoSuActivity.ACTION + "\");\n"
                        + "  i.setPackage(\"site.springcat.bionicrunner\");\n"
                        + "  i.putExtra(\"command\", \"id -u; cat /system/etc/hosts\");\n"
                        + "  startActivityForResult(i, 1);  // 必ず startActivityForResult で呼ぶ\n"
                        + "  結果: RESULT_OK なら extras の \"output\" (出力、最大 1MB) と \"exit_code\"。だめなら \"error\" (理由の文)\n"
                        + "- 初めて呼ぶと Bionic Runner が利用者に許可を聞く (拒否されることもある)。時間は 2 分まで\n"
                        + "- Android 11 以上で Bionic Runner が入っているか調べるなら、AndroidManifest.xml の <queries> に "
                        + "<package android:name=\"site.springcat.bionicrunner\" /> を入れる。入っていなければ、そのことを画面に出す\n"
                        + "- 利用者が打った文字をそのままコマンドに入れない (入れるなら ' で囲み、中の ' を '\\'' にする)\n\n";
            default:
                return null;
        }
    }

    /** AI にソースを書かせる指示 (ほかのアプリが aimake でこの端末の上で作るとき) */
    static String prompt(Context c, Kind k, String name, String request) {
        String want = request == null || request.trim().isEmpty() ? "(ここに作りたいものを書いてください)" : request.trim();
        String n = safeName(name);
        String common = "# 作りたいもの\n" + want + "\n\n";
        String answer = "# 答え方\n"
                + "- 省略のない完全なソースを、1 つのコードブロック (```) にまとめて出す (ファイルは " + k.source + " の 1 つだけ)\n"
                + "- コードブロックの前後に、短い使い方の説明を書く\n"
                + "- 説明・画面の文字・コメントは日本語にする\n";
        switch (k) {
            case APK:
                return "Android アプリを作ってください。アプリ「Bionic Runner」が、あなたの書いた 1 つの HTML ファイルを "
                        + "Android アプリ (APK) にします。\n\n" + common
                        + "# 条件\n"
                        + "- アプリの名前: " + (name == null || name.trim().isEmpty() ? n : name.trim()) + "\n"
                        + "- index.html 1 つで完結させる。CSS は <style>、JavaScript は <script> に書く。画像は SVG・Canvas・"
                        + "絵文字・data: URL で作り、別のファイルは使わない\n"
                        + "- 表示は Android の WebView (Chrome と同じ最新の機能が使える)。画面いっぱい・縦向きのスマホで"
                        + "使いやすくする (<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">)。"
                        + "タップで操作できるようにし、マウスの右クリックやキーボードに頼らない\n"
                        + "- インターネットの外部のライブラリ・フォント・CDN は使わない (オフラインで動くこと)。"
                        + "通信が要る機能なら fetch で直接 API を呼んでよい (権限 INTERNET はある)\n"
                        + "- 保存は localStorage を使う (アプリを閉じても残る)\n"
                        + "- 短い知らせは window.Android.toast(\"文\") で出せる (無い場合に備えて alert に切り替える)\n"
                        + "- Android の機能 (カメラ・通知・ファイル・センサーなど) の Java の API は使えない。"
                        + "Kotlin や Java のソースは書かない\n\n"
                        + answer;
            case BELF:
            case GELF: {
                boolean g = k == Kind.GELF;
                return "C 言語でコマンドラインのプログラムを作ってください。アプリ「Bionic Runner」が、Android 端末の上の"
                        + "コンパイラ TCC (tiny C compiler) で " + (g ? "glibc (Linux) 用" : "Android (bionic) 用")
                        + " の実行ファイルにします。\n\n" + common
                        + "# 条件\n"
                        + "- C 言語 (C99) のソース main.c 1 つ。C++ は使えない。GCC だけの拡張や、新しすぎる C の機能は避ける\n"
                        + "- コンパイルは tcc -O2 -o " + n + " main.c -lm と同じ。使えるライブラリは libc と libm だけ"
                        + (g ? " (glibc 2.41 のヘッダ)" : " (Android の bionic libc のヘッダ。Android " + Build.VERSION.RELEASE + ")")
                        + "。pthread は -lpthread なしで使える\n"
                        + "- 端末: " + Build.MANUFACTURER + " " + Build.MODEL + " / CPU は 64bit ARM (aarch64)\n"
                        + "- 画面は「出力が流れる欄」と「1 行ずつ送る入力欄」だけの簡易端末 (TERM=dumb)。"
                        + "標準出力へ文字を出し、標準入力から 1 行ずつ読む。curses・色・カーソル移動・1 文字ずつのキー入力・"
                        + "GUI は使えない。入力を待つ前に fflush(stdout) する\n"
                        + "- 作業ディレクトリは $HOME (書き込める)。一時ファイルは getenv(\"TMPDIR\") に置く\n"
                        + (g ? "- /etc/resolv.conf が無いので、ホスト名の解決 (getaddrinfo) はできない。通信が要るなら Belf (Android 用) を選ぶ\n"
                        : "- 通信 (socket・getaddrinfo) は Android の DNS で使える\n")
                        + "\n" + answer;
            }
            case MACHO:
                // Mach-O はこの端末の上ではビルドできないので、できあがったファイルを作ってもらう
                return filePrompt(c, k, name, request);
            case SELF:
            case SELF32: {
                String cpu = k == Kind.SELF32 ? "SPR32" : "splibic";
                return "C 言語でコマンドラインのプログラムを作ってください。アプリ「Bionic Runner」が、Android 端末の上の"
                        + "コンパイラ TCC で、独自の CPU「" + cpu + "」の実行ファイル (" + n + "." + k.ext + ") にします。\n\n" + common
                        + "# 条件\n"
                        + "- C 言語 (C99) のソース main.c 1 つ。C++・インラインアセンブラは使えない\n"
                        + "- 使えるライブラリは Android の bionic の libc と libm。pthread は -lpthread なしで使える\n"
                        + "- データの形は " + (k == Kind.SELF32 ? "32bit の ARM の Android と同じ (int・long・ポインタ 32bit)"
                        : "64bit の ARM の Android と同じ (long・ポインタ 64bit)") + "。char は符号なし\n"
                        + "- 命令を 1 つずつ読んで動かすので遅い。重い計算は控えめにする\n"
                        + "- 画面は「出力が流れる欄」と「1 行ずつ送る入力欄」だけの簡易端末 (TERM=dumb)。"
                        + "入力を待つ前に fflush(stdout) する\n\n" + answer;
            }
            case HTML:
            case BHTML:
                return (k == Kind.BHTML ? "「拡張 HTML」(.bhtml) のページ" : "HTML のページ") + "を作ってください。アプリ「Bionic Runner」が、"
                        + "ゲームモード (画面いっぱいの WebView) で開きます。\n\n" + common
                        + "# 条件\n"
                        + "- " + k.source + " 1 つで完結させる (CSS は <style>、JavaScript は <script>)。縦向きのスマホで使いやすくする\n"
                        + "- 画面の下の ↑↓←→・Enter・Space のボタンは、本物のキーと同じ keydown・keyup として届く\n"
                        + (k == Kind.BHTML ? BHTML_RULES : "") + LOCALBASE_RULES + "\n" + answer;
            case FAPP:
            case SWIFT:
                return "「FApp」(Mac に似せた形のアプリ) を作ってください。アプリ「Bionic Runner」が、あなたの書いた 1 つの HTML "
                        + "ファイルを FApp (.fapp) にして、Mac 風の画面 (メニューバー・窓・Dock) の窓の中で動かします。\n\n" + common
                        + "# 条件\n"
                        + "- アプリの名前: " + (name == null || name.trim().isEmpty() ? n : name.trim()) + "\n"
                        + "- index.html 1 つで完結させる (CSS は <style>、JavaScript は <script>)。画像は SVG・Canvas・絵文字・data: URL\n"
                        + "- メニューバーのメニューは、<head> に <meta name=\"fapp-menus\" content='[{\"title\":\"ファイル\",\"items\":"
                        + "[{\"title\":\"新規\",\"action\":\"new\",\"key\":\"N\"}]}]'> のように書く (JSON)。"
                        + "Dock のアイコンは <meta name=\"fapp-icon\" content=\"📝\"> (絵文字 1 つ)\n"
                        + FAPP_RULES + "\n" + answer;
            case DOS:
                return "MS-DOS のプログラム (.com) を、NASM のアセンブリで作ってください。アプリ「Bionic Runner」が、"
                        + "Android 端末の上の nasm で .com にし、DOSBox で動かします。\n\n" + common
                        + "# 条件\n"
                        + "- NASM のソース main.asm 1 つ。先頭に bits 16 と org 100h を書く。"
                        + "ビルドは nasm -f bin -o " + n + ".com main.asm と同じ (ほかのファイルを %include しない)\n"
                        + "- できる .com は 65280 バイトまで。CPU は 8086〜386 の実モード\n"
                        + "- 使えるのは DOS の割り込み (int 21h)、BIOS の割り込み (int 10h・int 16h・int 1Ah) と、"
                        + "画面のメモリへの直接書き込み (テキストは B800h、VGA の mode 13h は A000h)。音は PC スピーカー\n"
                        + "- DOSBox には日本語の字形が無いので、画面に出す文字は英語かローマ字にする (コメントは日本語)\n"
                        + "- 終わるときは int 21h の 4Ch。Esc キーで終われるようにする\n\n"
                        + answer;
            default:
                if (tccWin64(c)) {
                    return "C 言語で Windows のプログラム (x86_64 の .exe) を作ってください。アプリ「Bionic Runner」が、"
                            + "スマホの上の TCC (Tiny C Compiler 0.9.27 の系統、Windows 用) でビルドし、Android の上の Wine で動かします。\n\n"
                            + common
                            + "# 条件\n"
                            + "- C 言語のソース main.c 1 つ (C++ は使わない)。TCC で通るように C99 までの書き方にする "
                            + "(gcc だけの書き方・インラインアセンブリ・C11 の threads.h と _Generic は使わない)\n"
                            + "- ビルドは tcc -o " + n + ".exe main.c -luser32 -lgdi32 -lcomctl32 -lcomdlg32 -lshell32 -lole32 "
                            + "-lws2_32 -lwinmm -ladvapi32 と同じ。WinMain があれば画面のあるプログラムになる\n"
                            + "- **使えるヘッダは、C の標準のもの (stdio.h・stdlib.h・string.h・math.h・time.h・wchar.h など) と "
                            + "windows.h (winuser・wingdi・winbase などを含む)・winsock2.h・ws2tcpip.h だけ**。"
                            + "commctrl.h・commdlg.h・shellapi.h・mmsystem.h・shlobj.h などは無いので include しない。"
                            + "それらの関数 (例: GetOpenFileNameW・PlaySoundW・ShellExecuteW) や構造体が要るときは、"
                            + "main.c の中で自分で宣言する (__declspec(dllimport) WINAPI を付ける)\n"
                            + "- 文字だけのプログラムは main を使い、標準入出力で動かす (Windows のコンソール)。"
                            + "画面のあるプログラムは WinMain と Win32 API (CreateWindow・GDI) で作る。DirectX・OpenGL・.NET は使わない\n"
                            + "- 日本語の文字は、W の付く関数 (MessageBoxW・CreateWindowExW など) と L\"文字\" で扱う "
                            + "(wWinMain・wmain も使える)。ソースの文字コードは UTF-8\n"
                            + "- Wine で動くので、新しすぎる Windows の機能 (UWP・WinRT) は使わない\n\n"
                            + answer;
                }
                return "C 言語で Windows のプログラム (x86_64 の .exe) を作ってください。アプリ「Bionic Runner」が、"
                        + "mingw-w64 の gcc でビルドし、Android の上の Wine で動かします。\n\n" + common
                        + "# 条件\n"
                        + "- C 言語のソース main.c 1 つ (C++ は使わない)\n"
                        + "- ビルドは x86_64-w64-mingw32-gcc -O2 -static -o " + n + ".exe main.c -lgdi32 -luser32 -lcomctl32 "
                        + "-lcomdlg32 -lshell32 -lole32 -lws2_32 -lwinmm と同じ (WinMain があれば -mwindows も付く)\n"
                        + "- 文字だけのプログラムは main を使い、標準入出力で動かす (Windows のコンソール)。"
                        + "画面のあるプログラムは WinMain と Win32 API (CreateWindow・GDI) で作る。DirectX・OpenGL・.NET は使わない\n"
                        + "- 日本語の文字は、W の付く関数 (MessageBoxW・CreateWindowExW など) と L\"文字\" で扱う。"
                        + "ソースの文字コードは UTF-8\n"
                        + "- Wine で動くので、新しすぎる Windows の機能 (UWP・WinRT) は使わない\n\n"
                        + answer;
        }
    }

    // ------------------------------------------------------------------ 答えからソースを取り出す

    private static final Pattern FENCE = Pattern.compile("```([A-Za-z0-9_+.-]*)[^\\n]*\\n(.*?)```", Pattern.DOTALL);

    /** AI の答えからソースを取り出す。コードブロックがあればそれ (種類に合う中でいちばん長いもの)、無ければ全体 */
    static String extract(Kind k, String answer) {
        if (answer == null) return "";
        Matcher m = FENCE.matcher(answer);
        String best = null;
        boolean bestFits = false;
        while (m.find()) {
            String lang = m.group(1).toLowerCase(Locale.ROOT);
            String body = m.group(2);
            boolean fits = k.html() ? lang.equals("html") || body.contains("<html") || body.contains("<!DOCTYPE")
                    || body.contains("<!doctype")
                    : k == Kind.DOS ? lang.equals("asm") || lang.equals("nasm") || lang.equals("x86asm") || isAsm(body)
                    : lang.equals("c") || lang.equals("h") || body.contains("#include");
            if (best == null || (fits && !bestFits) || (fits == bestFits && body.length() > best.length())) {
                best = body;
                bestFits = fits;
            }
        }
        return best != null ? best : answer.trim() + "\n";
    }

    // ------------------------------------------------------------------ 作る

    /** source から k を作り、できたファイルを返す */
    static File make(Context c, Kind k, String name, String source, Log log) throws Exception {
        return make(c, k, name, null, source, log);
    }

    /**
     * 大きな C のソース (文字列に読み込まない) から作る。Belf・Gelf・Self・Self32・EXE だけ。
     * ソースはそのまま ~/ai/名前/main.c に写す
     */
    static File makeFromFile(Context c, Kind k, String name, File sourceFile, Log log) throws Exception {
        String why = unavailable(c, k);
        if (why != null) throw new IOException(why);
        if (k != Kind.BELF && k != Kind.GELF && k != Kind.SELF && k != Kind.SELF32 && k != Kind.EXE) {
            throw new IOException("大きなソースから作れるのは、C で書く形 (Belf・Gelf・Self・Self32・EXE) だけです");
        }
        if (!BUSY.tryLock()) throw new IOException(BUSY_MESSAGE);
        try {
            String n = safeName(name);
            File d = new File(dir(c), n);
            if (!d.isDirectory() && !d.mkdirs()) throw new IOException("フォルダを作れません: " + d);
            File src = new File(d, k.source);
            File orig = new File(d, "main.orig.c");
            copy(sourceFile, orig);
            // コメント (// と /* */) を消してからビルドする (行の番号は同じ)
            CComments.strip(orig, src);
            log.line("ソースを保存しました: ~/ai/" + n + "/" + k.source + " (" + String.format(Locale.ROOT, "%.1f MB", src.length() / 1048576.0)
                    + "。コメントを消したもの。元のものは main.orig.c。大きいので、作るのに時間がかかります)");
            if (k == Kind.EXE) return makeExeFromFile(c, n, d, src, log);
            return makeElf(c, k, n, d, log);
        } finally {
            BUSY.unlock();
        }
    }

    /** C のソースからビルドする種類か (コメントを消してから作る) */
    static boolean cSource(Kind k) {
        return k == Kind.BELF || k == Kind.GELF || k == Kind.SELF || k == Kind.SELF32 || k == Kind.EXE;
    }

    private static void copy(File from, File to) throws IOException {
        if (from.getCanonicalPath().equals(to.getCanonicalPath())) return;
        File tmp = new File(to.getParentFile(), to.getName() + ".tmp");
        try (InputStream in = new java.io.FileInputStream(from); java.io.OutputStream out = new java.io.FileOutputStream(tmp)) {
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
        if (!tmp.renameTo(to)) {
            to.delete();
            if (!tmp.renameTo(to)) throw new IOException("ソースを置けません: " + to);
        }
    }

    /** ファイルの中に s があるか (大きなソースを少しずつ読んで探す) */
    private static boolean fileContains(File f, String s) throws IOException {
        try (InputStream in = new java.io.FileInputStream(f)) {
            byte[] buf = new byte[1 << 16];
            String carry = "";
            int n;
            while ((n = in.read(buf)) > 0) {
                String t = carry + new String(buf, 0, n, StandardCharsets.ISO_8859_1);
                if (t.contains(s)) return true;
                carry = t.substring(Math.max(0, t.length() - s.length()));
            }
        }
        return false;
    }

    /** label は APK のときにホーム画面に出る名前 (空なら name) */
    static File make(Context c, Kind k, String name, String label, String source, Log log) throws Exception {
        String why = unavailable(c, k);
        if (why != null) throw new IOException(why);
        if (source == null || source.trim().isEmpty()) throw new IOException("ソースがありません");
        if (!BUSY.tryLock()) throw new IOException(BUSY_MESSAGE);
        try {
            return makeLocked(c, k, name, label, source, log);
        } finally {
            BUSY.unlock();
        }
    }

    private static File makeLocked(Context c, Kind k, String name, String label, String source, Log log) throws Exception {
        String n = safeName(name);
        File d = new File(dir(c), n);
        if (!d.isDirectory() && !d.mkdirs()) throw new IOException("フォルダを作れません: " + d);
        File src = new File(d, k.source);
        if (cSource(k)) {
            // C のソースは、コメント (// と /* */) を消してからビルドする。元のものは main.orig.c に残す
            write(new File(d, "main.orig.c"), source.getBytes(StandardCharsets.UTF_8));
            source = CComments.strip(source);
            write(src, source.getBytes(StandardCharsets.UTF_8));
            log.line("ソースを保存しました: ~/ai/" + n + "/" + k.source + " (コメントを消したもの。元のものは main.orig.c。行の番号は同じ)");
        } else {
            write(src, source.getBytes(StandardCharsets.UTF_8));
            log.line("ソースを保存しました: ~/ai/" + n + "/" + k.source);
        }
        switch (k) {
            case APK:
                return makeApk(c, n, label == null || label.trim().isEmpty() ? name : label, source, d, log);
            case BELF:
            case GELF:
            case SELF:
            case SELF32:
                return makeElf(c, k, n, d, log);
            case MACHO:
                throw new IOException("Mac のプログラム (Mach-O) は、この端末の上ではビルドできません。"
                        + "AI に、zig cc -target aarch64-macos でビルドしたファイルを作ってもらってください");
            case HTML:
            case BHTML: {
                // ページはそのまま動かす (作るのは名前を付けて置くだけ)
                File out = new File(d, n + "." + k.ext);
                write(out, source.getBytes(StandardCharsets.UTF_8));
                log.line("できました: ~/ai/" + n + "/" + out.getName());
                return out;
            }
            case FAPP:
            case SWIFT: {
                File out = new File(d, n + ".fapp");
                FApp.make(out, fappId(n), label == null || label.trim().isEmpty() ? name : label.trim(), source);
                log.line("できました: ~/ai/" + n + "/" + out.getName() + " (" + out.length() / 1024 + " KB)");
                return out;
            }
            case DOS:
                return makeCom(c, n, d, source, log);
            default:
                return makeExe(c, n, d, source, log);
        }
    }

    /** NASM のソースらしいか (org 100h と、16bit の印) */
    static boolean isAsm(String s) {
        String l = s.toLowerCase(Locale.ROOT);
        return l.matches("(?s).*\\borg\\s+(100h|0x100|256)\\b.*")
                || (l.contains("bits 16") && (l.contains("int 21h") || l.contains("int 0x21")));
    }

    /** .com の一番大きな大きさ (64KB から PSP の 256 バイトと、スタックの分を引いたもの) */
    static final int MAX_COM = 65280;

    private static File makeCom(Context c, String n, File d, String source, Log log) throws IOException {
        // Linux の環境の中へソースを写して nasm で作り、できたものを持って帰る
        File work = new File(Linux.rootfs(c), "root/ai-build/" + n);
        if (!work.isDirectory() && !work.mkdirs()) throw new IOException("作業場所を作れません");
        write(new File(work, "main.asm"), source.getBytes(StandardCharsets.UTF_8));
        // nasm が無ければ apk add で入れるので、名前解決の設定 (/etc/resolv.conf) を今のネットワークに合わせておく
        Linux.writeNetConfig(c, Linux.rootfs(c));
        File com = new File(work, n + ".com");
        com.delete();
        String script = "cd /root/ai-build/" + n + " && { command -v nasm >/dev/null 2>&1 || "
                + "{ echo 'nasm (アセンブラ) を入れています…'; apk add -q nasm; }; } && nasm -f bin -o " + n + ".com main.asm";
        log.line("nasm で .com を作っています…");
        ProcessBuilder pb = new ProcessBuilder(Linux.argv(c, Arrays.asList("/bin/sh", "-c", script)))
                .redirectErrorStream(true).directory(Linux.dir(c));
        Linux.env(c, pb.environment());
        Process p = pb.start();
        p.getOutputStream().close();
        try (java.io.BufferedReader r = new java.io.BufferedReader(
                new java.io.InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8))) {
            String line;
            while ((line = r.readLine()) != null) log.line(line);
        }
        int code;
        try {
            if (!p.waitFor(600, java.util.concurrent.TimeUnit.SECONDS)) {
                p.destroyForcibly();
                code = 124;
            } else code = p.exitValue();
        } catch (InterruptedException e) {
            p.destroyForcibly();
            code = 130;
        }
        if (code != 0 || !com.isFile()) {
            throw new IOException("作れませんでした (上のエラーを AI に見せて直してもらってください)");
        }
        if (com.length() == 0 || com.length() > MAX_COM) {
            throw new IOException(".com の大きさが " + com.length() + " バイトでした (1〜" + MAX_COM + " バイトにしてほしい)");
        }
        File out = new File(d, n + ".com");
        write(out, java.nio.file.Files.readAllBytes(com.toPath()));
        log.line("できました: ~/ai/" + n + "/" + out.getName() + " (" + out.length() + " バイト)");
        return out;
    }

    private static File makeApk(Context c, String n, String label, String html, File d, Log log) throws Exception {
        String pkg = packageName(n);
        String shown = label == null || label.trim().isEmpty() ? n : label.trim();
        log.line("APK を組み立てています (パッケージ名 " + pkg + ")…");
        Map<String, byte[]> assets = new LinkedHashMap<>();
        assets.put("index.html", html.getBytes(StandardCharsets.UTF_8));
        byte[] unsigned;
        try (InputStream t = c.getAssets().open("aimake/template.apk")) {
            unsigned = AiApk.build(t, pkg, shown, assets);
        }
        log.line("この端末の鍵で署名しています…");
        KeyStore ks = key();
        PrivateKey key = (PrivateKey) ks.getKey(KEY_ALIAS, null);
        X509Certificate cert = (X509Certificate) ks.getCertificate(KEY_ALIAS);
        byte[] signed = AiApk.signV2(unsigned, key, cert);
        File out = new File(d, n + ".apk");
        write(out, signed);
        log.line("できました: ~/ai/" + n + "/" + out.getName() + " (" + signed.length / 1024 + " KB)");
        return out;
    }

    /** 署名の鍵 (無ければ作る)。Android の鍵の保管庫に置き、取り出せない */
    private static KeyStore key() throws Exception {
        return key(KEY_ALIAS, "CN=Bionic Runner AI, O=springcat");
    }

    /** 名前 alias の署名の鍵 (無ければ作る)。Android の鍵の保管庫に置き、取り出せない */
    static KeyStore key(String alias, String subject) throws Exception {
        final String KEY_ALIAS = alias;
        KeyStore ks = KeyStore.getInstance("AndroidKeyStore");
        ks.load(null);
        if (!ks.containsAlias(KEY_ALIAS)) {
            KeyPairGenerator g = KeyPairGenerator.getInstance(KeyProperties.KEY_ALGORITHM_EC, "AndroidKeyStore");
            java.util.Calendar end = java.util.Calendar.getInstance();
            end.add(java.util.Calendar.YEAR, 30);
            g.initialize(new KeyGenParameterSpec.Builder(KEY_ALIAS, KeyProperties.PURPOSE_SIGN)
                    .setDigests(KeyProperties.DIGEST_SHA256)
                    .setCertificateSubject(new javax.security.auth.x500.X500Principal(subject))
                    .setCertificateSerialNumber(java.math.BigInteger.valueOf(System.currentTimeMillis()))
                    .setKeyValidityEnd(end.getTime())
                    .setCertificateNotAfter(end.getTime())
                    .build());
            g.generateKeyPair();
        }
        return ks;
    }

    private static File makeElf(Context c, Kind k, String n, File d, Log log) throws IOException {
        String type = k == Kind.GELF ? "glibc" : k == Kind.SELF ? "spr64" : k == Kind.SELF32 ? "spr32" : "bionic";
        String cmd = "cd " + MainActivity.sq(d.getAbsolutePath()) + " && \"$BR_NATIVE/libbash.so\" \"$BR_MKEXE\" -t " + type
                + " -o " + MainActivity.sq(n) + " main.c";
        int code = shell(c, cmd, 900, log);
        File out = new File(d, n + "." + k.ext);
        if (code != 0 || !out.isFile()) throw new IOException("コンパイルできませんでした (上のエラーを AI に見せて直してもらってください)");
        log.line("できました: ~/ai/" + n + "/" + out.getName());
        return out;
    }

    private static File makeExe(Context c, String n, File d, String source, Log log) throws IOException {
        if (tccWin64(c)) {
            File done = tryTccExe(c, n, d, new File(d, "main.c"), log);
            if (done != null) return done;
        }
        // amd64 の環境の中へソースを写してビルドし、できたものを持って帰る
        File work = new File(Amd64.rootfs(c), "root/ai-build/" + n);
        if (!work.isDirectory() && !work.mkdirs()) throw new IOException("作業場所を作れません");
        write(new File(work, "main.c"), source.getBytes(StandardCharsets.UTF_8));
        return buildExe(c, n, d, work, source.contains("WinMain") || source.contains("wWinMain"),
                source.contains("wWinMain") || source.contains("wmain("), log);
    }

    /** 大きなソース (ファイルのまま) から EXE を作る */
    private static File makeExeFromFile(Context c, String n, File d, File src, Log log) throws IOException {
        if (tccWin64(c)) {
            File done = tryTccExe(c, n, d, src, log);
            if (done != null) return done;
        }
        File work = new File(Amd64.rootfs(c), "root/ai-build/" + n);
        if (!work.isDirectory() && !work.mkdirs()) throw new IOException("作業場所を作れません");
        copy(src, new File(work, "main.c"));
        boolean wide = fileContains(src, "wWinMain") || fileContains(src, "wmain(");
        return buildExe(c, n, d, work, wide || fileContains(src, "WinMain"), wide, log);
    }

    /**
     * スマホの上の TCC (Windows 用) で EXE を作る。できれば EXE を返す。作れず、mingw-w64 で作り直せるときは null
     * (作り直せないときは、エラーを投げる)
     */
    private static File tryTccExe(Context c, String n, File d, File src, Log log) throws IOException {
        if (!Mkexe.install(c)) throw new IOException("EXE を作る部品 (TCC の補助) を置けませんでした");
        File sup = new File(Mkexe.support(c), "win64");
        File tcc = new File(c.getApplicationInfo().nativeLibraryDir, "libtccwin64.so");
        File tmp = new File(d, n + ".exe.tmp"), dst = new File(d, n + ".exe");
        tmp.delete();
        log.line("TCC (スマホの上で動く、Windows 用のコンパイラ) でビルドしています…");
        java.util.List<String> cmd = new java.util.ArrayList<>(Arrays.asList(tcc.getAbsolutePath(),
                "-B", sup.getAbsolutePath(), "-o", tmp.getAbsolutePath(), src.getAbsolutePath()));
        for (String l : new String[]{"user32", "gdi32", "comctl32", "comdlg32", "shell32", "ole32", "oleaut32",
                "ws2_32", "winmm", "advapi32", "shlwapi", "version", "imm32", "msimg32"}) {
            cmd.add("-l" + l);
        }
        ProcessBuilder pb = new ProcessBuilder(cmd).directory(d).redirectErrorStream(true);
        StringBuilder out = new StringBuilder();
        int code;
        try {
            Process p = pb.start();
            p.getOutputStream().close();
            try (java.io.BufferedReader r = new java.io.BufferedReader(
                    new java.io.InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8))) {
                String line;
                while ((line = r.readLine()) != null) {
                    line = line.replace(src.getAbsolutePath(), "main.c");
                    log.line(line);
                    if (out.length() < 32 * 1024) out.append(line).append('\n');
                }
            }
            if (!p.waitFor(600, java.util.concurrent.TimeUnit.SECONDS)) {
                p.destroyForcibly();
                throw new IOException("時間内に終わりませんでした");
            }
            code = p.exitValue();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            throw new IOException("止めました");
        }
        if (code == 0 && tmp.isFile() && tmp.length() > 0) {
            dst.delete();
            if (!tmp.renameTo(dst)) throw new IOException("できた EXE を置けません");
            dst.setReadable(true, false);
            boolean gui = fileContains(src, "WinMain");
            log.line("できました: ~/ai/" + n + "/" + dst.getName() + " (" + String.format(Locale.ROOT, "%.1f KB", dst.length() / 1024.0)
                    + (gui ? "、画面のあるプログラム" : "、文字だけのプログラム") + ")");
            return dst;
        }
        tmp.delete();
        boolean header = out.indexOf("include file") >= 0 && out.indexOf("not found") >= 0;
        if (Amd64.ready(c) && exeToolsReady(c)) {
            log.line("TCC では作れませんでした。mingw-w64 (QEMU を通すので遅い) で作り直します…");
            return null;
        }
        throw new IOException("ビルドできませんでした (TCC、終了コード " + code + ")。"
                + (header ? "TCC には無いヘッダを使っています (使えるのは C の標準のヘッダと windows.h・winsock2.h など)。"
                + "上の記録を AI に見せて、そのヘッダを使わないように直してもらってください"
                : "上の記録を AI に見せて直してもらってください"));
    }

    private static File buildExe(Context c, String n, File d, File work, boolean gui, boolean unicode, Log log) throws IOException {
        new File(work, n + ".exe").delete();
        // コンパイラの出力は build.log、終了コードは exit.txt に書かせて、ファイルから読む
        // (Amd64.run が返す出力は先頭の 64KB だけなので、警告が多いと最後の行が切れるため)
        File logFile = new File(work, "build.log");
        File exitFile = new File(work, "exit.txt");
        logFile.delete();
        exitFile.delete();
        String cmd = "cd /root/ai-build/" + n + " && { " + MINGW + " -O2 -static" + (gui ? " -mwindows" : "")
                + (unicode ? " -municode" : "")
                + " -o " + n + ".exe main.c -lgdi32 -luser32 -lcomctl32 -lcomdlg32 -lshell32 -lole32 -lws2_32 -lwinmm"
                + " > build.log 2>&1; echo $? > exit.txt; }";
        log.line("mingw-w64 でビルドしています (QEMU を通すので 1〜数分かかります)…");
        String out = Amd64.run(c, cmd, 1200);
        String buildLog = tail(logFile, 32 * 1024).trim();
        if (!buildLog.isEmpty()) log.line(buildLog);
        String code = exitFile.isFile() ? tail(exitFile, 64).trim() : "";
        if (code.isEmpty() && !out.trim().isEmpty()) log.line(out.trim()); // 環境そのものの失敗 (proot など)
        File exe = new File(work, n + ".exe");
        if (!"0".equals(code) || !exe.isFile()) {
            throw new IOException("ビルドできませんでした" + (code.isEmpty() ? "" : " (終了コード " + code + ")")
                    + "。上の記録を AI に見せて直してもらってください");
        }
        File dst = new File(d, n + ".exe");
        write(dst, java.nio.file.Files.readAllBytes(exe.toPath()));
        log.line("できました: ~/ai/" + n + "/" + dst.getName() + (gui ? " (画面のあるプログラム)" : " (文字だけのプログラム)"));
        return dst;
    }

    /** Bionic Runner のシェルと同じ環境でコマンドを動かし、出力を 1 行ずつ log に流す。終了コードを返す */
    static int shell(Context c, String cmd, int timeoutSec, Log log) throws IOException {
        Process p = new ProcessBuilder(Arrays.asList("/system/bin/sh", "-c", MainActivity.shellEnv(c) + "; " + cmd))
                .redirectErrorStream(true).start();
        p.getOutputStream().close();
        Thread t = new Thread(() -> {
            try (java.io.BufferedReader r = new java.io.BufferedReader(
                    new java.io.InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8))) {
                String line;
                while ((line = r.readLine()) != null) log.line(line);
            } catch (IOException ignored) {
                // 終わった
            }
        }, "aimake-out");
        t.start();
        try {
            if (!p.waitFor(timeoutSec, java.util.concurrent.TimeUnit.SECONDS)) {
                p.destroyForcibly();
                log.line("(時間内に終わりませんでした)");
                return 124;
            }
            t.join(2000);
            return p.exitValue();
        } catch (InterruptedException e) {
            p.destroyForcibly();
            return 130;
        }
    }

    /** ファイルの終わりの max バイト (無ければ空) */
    static String tail(File f, int max) {
        try (java.io.RandomAccessFile raf = new java.io.RandomAccessFile(f, "r")) {
            long len = raf.length();
            int n = (int) Math.min(len, max);
            byte[] b = new byte[n];
            raf.seek(len - n);
            raf.readFully(b);
            return (len > max ? "…\n" : "") + new String(b, StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }

    /** AI から受け取ったものを置く場所 (作業領域の ai/名前/received/) */
    static File receivedDir(Context c, String name) {
        return new File(new File(dir(c), safeName(name)), "received");
    }

    /**
     * AI がほかの場所で作った APK を、この端末の AI 用の鍵 (このアプリで作る APK と同じ鍵) で署名し直して out に書く。
     * 署名が無い APK も入れられるようになり、別の会話で作り直してもらっても上書きで更新できる
     */
    static File resign(File apk, File out) throws Exception {
        KeyStore ks = key();
        PrivateKey key = (PrivateKey) ks.getKey(KEY_ALIAS, null);
        X509Certificate cert = (X509Certificate) ks.getCertificate(KEY_ALIAS);
        byte[] signed = AiApk.resign(apk, key, cert);
        File parent = out.getParentFile();
        if (parent != null && !parent.isDirectory() && !parent.mkdirs()) throw new IOException("フォルダを作れません: " + parent);
        write(out, signed);
        return out;
    }

    private static void write(File f, byte[] data) throws IOException {
        try (OutputStream os = new FileOutputStream(f)) {
            os.write(data);
        }
    }
}
