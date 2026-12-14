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
 * 「AI に作らせる」で、AI が書いたソースから 4 種類のものを端末の上で作る。
 *
 * - APK: Android アプリ。AI は index.html を 1 つ書く (HTML・CSS・JavaScript)。ひな形の APK に入れ、
 *   この端末だけの鍵 (Android の鍵の保管庫) で署名する ({@link AiApk})
 * - Belf: Android (bionic) 用の ELF。AI は C のソースを 1 つ書き、同梱の mkexe (TCC) で作る
 * - Gelf: Linux (glibc) 用の ELF。同じく mkexe -t glibc で作る
 * - EXE: Windows 用 (x86_64)。AI は C のソースを書き、amd64 の環境の mingw-w64 の gcc で作る (Wine で動かす)
 *
 * AI そのものはこのアプリに入っていない。指示文をコピーして好きな AI (ChatGPT・Claude など) に貼り、
 * 返ってきた答えを貼り戻す (API キーは使わない)。できたものは作業領域の ai/名前/ に置く。
 */
final class AiMake {

    enum Kind {
        APK("apk", "APK (Android アプリ)", "index.html"),
        BELF("Belf", "Belf (Android 用の実行ファイル)", "main.c"),
        GELF("Gelf", "Gelf (Linux・glibc 用の実行ファイル)", "main.c"),
        EXE("exe", "EXE (Windows のプログラム)", "main.c");

        final String ext, label, source;

        Kind(String ext, String label, String source) {
            this.ext = ext;
            this.label = label;
            this.source = source;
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
    private static final String MINGW = "x86_64-w64-mingw32-gcc";

    private AiMake() {
    }

    /** 作ったものを置く場所 (作業領域の ai/) */
    static File dir(Context c) {
        return new File(WorkspaceAccess.home(c), "ai");
    }

    /** 名前を、ファイル名・パッケージ名に使える形にする (英数字と - _ だけ。空なら app) */
    static String safeName(String name) {
        String n = name == null ? "" : name.trim().replaceAll("[^A-Za-z0-9_-]", "");
        if (n.length() > 40) n = n.substring(0, 40);
        return n.isEmpty() ? "app" : n;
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
                return null;
            case BELF:
            case GELF:
                return Mkexe.available(c) ? null : "この端末では作れません (64bit の ARM 端末だけ)";
            default:
                if (!Amd64.ready(c)) return "amd64 の環境がありません (設定 → 追加機能 → Linux の「amd64 (x86_64)」を入れてください)";
                if (!exeToolsReady(c)) return "EXE を作る道具 (mingw-w64) がありません。「EXE を作る道具を入れる」を押してください";
                return null;
        }
    }

    static boolean exeToolsReady(Context c) {
        return new File(Amd64.rootfs(c), "usr/bin/" + MINGW).exists();
    }

    /** amd64 の環境に mingw-w64 の gcc を入れる (約 230MB。数分〜十数分) */
    static void installExeTools(Context c, Log log) throws IOException {
        PowerSave.checkDownload();
        if (!Amd64.ready(c)) throw new IOException("amd64 の環境がありません");
        log.line("amd64 の環境に mingw-w64 (Windows 用の gcc) を入れています。QEMU を通すので、数分〜十数分かかります…");
        String out = Amd64.run(c, "apk update && apk add mingw-w64-gcc 2>&1 | tail -20", 3600);
        log.line(out.trim());
        if (!exeToolsReady(c)) throw new IOException("入れられませんでした");
        log.line("入れました");
    }

    // ------------------------------------------------------------------ 指示文

    /**
     * AI に、できあがった実行ファイルそのもの (APK・Belf・Gelf・EXE) を作らせる指示。
     * AI のコードを実行できる環境 (ChatGPT のデータ分析・Claude のコード実行など) でビルドして、ファイルで渡してもらう
     */
    static String filePrompt(Context c, Kind k, String name, String request) {
        String want = request == null || request.trim().isEmpty() ? "(ここに作りたいものを書いてください)" : request.trim();
        String n = safeName(name);
        String shown = name == null || name.trim().isEmpty() ? n : name.trim();
        String device = Build.MANUFACTURER + " " + Build.MODEL + " (Android " + Build.VERSION.RELEASE + "・API "
                + Build.VERSION.SDK_INT + "・CPU " + Build.SUPPORTED_ABIS[0] + ")";
        String head = "# 作りたいもの\n" + want + "\n\n";
        String how = "# 渡し方 (いちばん大事)\n"
                + "- ソースを見せるだけで終わらせず、あなたのコードを実行できる環境 (サンドボックス) で実際にビルドし、"
                + "できあがったファイルを **ダウンロードできるファイル** として渡す\n"
                + "- 足りない道具は、その環境に入れてよい (pip・apt・公式のアーカイブなど)\n"
                + "- 渡す前に、file コマンドなどで形式 (CPU・種類) が条件どおりか確かめ、その結果も書く\n"
                + "- どうしてもビルドできない場合だけ、理由と、代わりにできることを書く\n"
                + "- 説明・画面の文字・コメントは日本語にする。短い使い方の説明も付ける\n\n"
                + "# 使う端末\n" + device + "。受け取ったファイルは、アプリ「Bionic Runner」で開いて使う "
                + "(APK はインストール、実行ファイルは登録して実行)\n\n";
        switch (k) {
            case APK:
                return "Android アプリ (APK ファイル) を作って、ファイルで渡してください。\n\n" + head + how
                        + "# 条件\n"
                        + "- ファイル名: " + n + ".apk。アプリの名前: " + shown + "。パッケージ名: " + packageName(n) + "\n"
                        + "- 署名済み (APK 署名 v2 以上。デバッグ用の鍵でよい) で、zipalign 済み。"
                        + "minSdkVersion は 24、targetSdkVersion は 34 以上\n"
                        + "- この端末の CPU (" + Build.SUPPORTED_ABIS[0] + ") で動くこと。ネイティブのライブラリ (.so) を入れるなら、その CPU 用を入れる\n"
                        + "- 作り方は自由 (Android SDK の Gradle・aapt2 と d8・Kotlin・Java・WebView に HTML を入れる形など)。"
                        + "Android SDK を入れられないなら、WebView で HTML を表示するだけのアプリにしてよい\n"
                        + "- 縦向きのスマホで使いやすい画面。権限は本当に要るものだけ\n";
            case BELF:
                return "Android の端末で、コマンドとして動く実行ファイル (ELF) を作って、ファイルで渡してください。\n\n" + head + how
                        + "# 条件\n"
                        + "- ファイル名: " + n + "。CPU は aarch64 (64bit ARM)。形式は ELF の実行ファイル\n"
                        + "- **静的リンク** にする (Android には glibc が無い)。例: zig cc -target aarch64-linux-musl -static -O2、"
                        + "aarch64-linux-musl-gcc -static、または Android NDK の clang (--target=aarch64-linux-android24)。"
                        + "Go なら CGO_ENABLED=0 GOOS=linux GOARCH=arm64、Rust なら aarch64-unknown-linux-musl\n"
                        + "- 画面は「出力が流れる欄」と「1 行ずつ送る入力欄」だけの簡易端末 (TERM=dumb)。"
                        + "標準出力へ文字を出し、標準入力から 1 行ずつ読む。curses・色・1 文字ずつのキー入力・GUI は使えない。"
                        + "入力を待つ前に出力を flush する\n"
                        + "- 作業ディレクトリは $HOME (書き込める)。一時ファイルは環境変数 TMPDIR の場所。/tmp は無い\n"
                        + "- 静的リンクの musl では、/etc/resolv.conf が無いので名前解決 (DNS) ができないことがある。"
                        + "通信が要るなら NDK で作るか、DNS サーバー (例 1.1.1.1) を自分で使う\n";
            case GELF:
                return "Linux (glibc) 用の実行ファイル (ELF) を作って、ファイルで渡してください。Android の端末の上で、"
                        + "アプリ「Bionic Runner」が同梱の glibc で動かします。\n\n" + head + how
                        + "# 条件\n"
                        + "- ファイル名: " + n + "。CPU は aarch64 (64bit ARM)。形式は ELF の実行ファイルで、"
                        + "glibc に動的リンク (インタープリタは /lib/ld-linux-aarch64.so.1)\n"
                        + "- 例: aarch64-linux-gnu-gcc -O2 (Debian・Ubuntu の gcc-aarch64-linux-gnu)、"
                        + "zig cc -target aarch64-linux-gnu.2.31。使うライブラリは libc・libm・libpthread・libdl だけ "
                        + "(ほかのライブラリは静的リンクして入れる)。glibc 2.31 より新しい関数は使わない\n"
                        + "- 画面は「出力が流れる欄」と「1 行ずつ送る入力欄」だけの簡易端末 (TERM=dumb)。"
                        + "標準出力へ文字を出し、標準入力から 1 行ずつ読む。curses・色・GUI は使えない\n"
                        + "- 作業ディレクトリは $HOME (書き込める)。一時ファイルは環境変数 TMPDIR の場所\n"
                        + "- /etc/resolv.conf が無いので、名前解決 (DNS) はできない\n";
            default:
                return "Windows のプログラム (.exe) を作って、ファイルで渡してください。Android の端末の上で、"
                        + "アプリ「Bionic Runner」が Wine で動かします。\n\n" + head + how
                        + "# 条件\n"
                        + "- ファイル名: " + n + ".exe。x86_64 (64bit) の Windows の実行ファイル (PE32+)\n"
                        + "- 例: x86_64-w64-mingw32-gcc -O2 -static (Debian・Ubuntu の gcc-mingw-w64-x86-64)。"
                        + "画面のあるプログラムは -mwindows を付ける。Go なら GOOS=windows GOARCH=amd64、"
                        + "Rust なら x86_64-pc-windows-gnu\n"
                        + "- 1 つの exe だけで動くこと (DLL は静的リンクして、別のファイルを要らなくする)\n"
                        + "- 画面は Win32 API (CreateWindow・GDI) で作る。.NET・DirectX 12・UWP・WinRT は使わない\n"
                        + "- 日本語の文字は、W の付く関数 (MessageBoxW など) と L\"文字\" で扱う\n";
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
            default:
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
            boolean fits = k == Kind.APK ? lang.equals("html") || body.contains("<html") || body.contains("<!DOCTYPE")
                    || body.contains("<!doctype") : lang.equals("c") || lang.equals("h") || body.contains("#include");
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

    /** label は APK のときにホーム画面に出る名前 (空なら name) */
    static File make(Context c, Kind k, String name, String label, String source, Log log) throws Exception {
        String why = unavailable(c, k);
        if (why != null) throw new IOException(why);
        if (source == null || source.trim().isEmpty()) throw new IOException("ソースがありません (AI の答えを貼ってください)");
        String n = safeName(name);
        File d = new File(dir(c), n);
        if (!d.isDirectory() && !d.mkdirs()) throw new IOException("フォルダを作れません: " + d);
        File src = new File(d, k.source);
        write(src, source.getBytes(StandardCharsets.UTF_8));
        log.line("ソースを保存しました: ~/ai/" + n + "/" + k.source);
        switch (k) {
            case APK:
                return makeApk(c, n, label == null || label.trim().isEmpty() ? name : label, source, d, log);
            case BELF:
            case GELF:
                return makeElf(c, k, n, d, log);
            default:
                return makeExe(c, n, d, source, log);
        }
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
        KeyStore ks = KeyStore.getInstance("AndroidKeyStore");
        ks.load(null);
        if (!ks.containsAlias(KEY_ALIAS)) {
            KeyPairGenerator g = KeyPairGenerator.getInstance(KeyProperties.KEY_ALGORITHM_EC, "AndroidKeyStore");
            java.util.Calendar end = java.util.Calendar.getInstance();
            end.add(java.util.Calendar.YEAR, 30);
            g.initialize(new KeyGenParameterSpec.Builder(KEY_ALIAS, KeyProperties.PURPOSE_SIGN)
                    .setDigests(KeyProperties.DIGEST_SHA256)
                    .setCertificateSubject(new javax.security.auth.x500.X500Principal("CN=Bionic Runner AI, O=springcat"))
                    .setCertificateSerialNumber(java.math.BigInteger.valueOf(System.currentTimeMillis()))
                    .setKeyValidityEnd(end.getTime())
                    .setCertificateNotAfter(end.getTime())
                    .build());
            g.generateKeyPair();
        }
        return ks;
    }

    private static File makeElf(Context c, Kind k, String n, File d, Log log) throws IOException {
        String type = k == Kind.GELF ? "glibc" : "bionic";
        String cmd = "cd " + MainActivity.sq(d.getAbsolutePath()) + " && \"$BR_NATIVE/libbash.so\" \"$BR_MKEXE\" -t " + type
                + " -o " + MainActivity.sq(n) + " main.c";
        int code = shell(c, cmd, 900, log);
        File out = new File(d, n + "." + k.ext);
        if (code != 0 || !out.isFile()) throw new IOException("コンパイルできませんでした (上のエラーを AI に見せて直してもらってください)");
        log.line("できました: ~/ai/" + n + "/" + out.getName());
        return out;
    }

    private static File makeExe(Context c, String n, File d, String source, Log log) throws IOException {
        // amd64 の環境の中へソースを写してビルドし、できたものを持って帰る
        File work = new File(Amd64.rootfs(c), "root/ai-build/" + n);
        if (!work.isDirectory() && !work.mkdirs()) throw new IOException("作業場所を作れません");
        write(new File(work, "main.c"), source.getBytes(StandardCharsets.UTF_8));
        new File(work, n + ".exe").delete();
        boolean gui = source.contains("WinMain") || source.contains("wWinMain");
        String cmd = "cd /root/ai-build/" + n + " && " + MINGW + " -O2 -static" + (gui ? " -mwindows" : "")
                + (source.contains("wWinMain") || source.contains("wmain(") ? " -municode" : "")
                + " -o " + n + ".exe main.c -lgdi32 -luser32 -lcomctl32 -lcomdlg32 -lshell32 -lole32 -lws2_32 -lwinmm 2>&1;"
                + " echo \"exit=$?\"";
        log.line("mingw-w64 でビルドしています (QEMU を通すので 1〜数分かかります)…");
        String out = Amd64.run(c, cmd, 1200);
        log.line(out.trim());
        File exe = new File(work, n + ".exe");
        if (!out.contains("exit=0") || !exe.isFile()) {
            throw new IOException("ビルドできませんでした (上のエラーを AI に見せて直してもらってください)");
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

    private static void write(File f, byte[] data) throws IOException {
        try (OutputStream os = new FileOutputStream(f)) {
            os.write(data);
        }
    }
}
