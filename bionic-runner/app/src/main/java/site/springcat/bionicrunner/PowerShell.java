package site.springcat.bionicrunner;

import android.content.Context;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;

/**
 * PowerShell (Microsoft の公式の PowerShell 7、Linux・arm64 用)。「追加機能」から入れる (アプリには同梱しない)。
 *
 * 配布物は .NET 込みの glibc 用の一式なので、アプリに同梱の glibc のローダの上で動かす。配布物に付いている
 * 起動用の pwsh は自分の場所を /proc/self/exe から調べるため、ローダ経由では pwsh.dll を見つけられない。
 * そこで自作の小さな入口 (libpwshhost.so、ソースは native/pwshhost/pwshhost.c) から .NET の公式の起動の API
 * (libhostfxr.so) を呼ぶ。
 *
 * 取ってくるもの (すべて SHA-256 で照合し、合わなければ使わない):
 *   - powershell-7.6.11-linux-arm64.tar.gz (約 66MB。github.com/PowerShell/PowerShell のリリース)。
 *     SHA-256 は同じリリースの hashes.sha256 (Microsoft が公開しているもの) から 2026-12-27 に写した。
 *   - Debian 13 (trixie) の部品 4 つ (deb.debian.org): OpenSSL (Invoke-WebRequest などの https)・ICU
 *     (日本語の日付の書き方など)・zlib・zstd。SHA-256 は Debian の署名付きの InRelease (2026-12-27 に
 *     Debian 13 の鍵 04B5 4C3C DCA7 9751 B16B  C6B5 2256 29DF 75B1 88BD と 4158 7F7D B8C7 74BC CF13
 *     1416 762F 67A0 B2C3 9DE4 で署名が正しいことを確かめた) から main/binary-arm64/Packages.xz をたどって写した。
 *
 * 場所 (files/powershell/ の下):
 *   app/              PowerShell の一式 ($PSHOME)
 *   deps/             Debian のライブラリ
 *   pwsh.sh           pwsh コマンドの本体 (シェルの環境変数 BR_PWSH)
 *   powershell.exe    Wine の中に置く powershell.exe (Wine の外のこの PowerShell を呼ぶもの)
 *
 * 打った命令の履歴 (PSReadLine の履歴のファイル) は保存しない (パスワードを打つこともあるため)。
 * 利用状況の送信 (テレメトリ) と更新の確認も止める。
 *
 * PowerShell は MIT License (Copyright (c) Microsoft Corporation)。64bit の ARM 端末 (arm64-v8a) だけ。
 */
final class PowerShell {

    static final String VERSION = "7.6.11";
    private static final String ABI = "arm64-v8a";
    /** 配布物: 場所・SHA-256・大きさ (バイト) */
    private static final String[] DIST = {
            "https://github.com/PowerShell/PowerShell/releases/download/v7.6.11/powershell-7.6.11-linux-arm64.tar.gz",
            "92e565d57588b625d3f086b94101bc5b1250cc22d07f50b02b1f7313fee7ebb0", "69467644"};

    private static final String MIRROR = "https://deb.debian.org/debian/";
    /** Debian のパッケージ: 名前・版・配布元での場所・SHA-256・大きさ (バイト) */
    private static final String[][] PACKAGES = {
            {"libssl3t64", "3.5.9-1~deb13u1", "pool/main/o/openssl/libssl3t64_3.5.9-1~deb13u1_arm64.deb",
                    "18edc2b123e8e81efcc14ea5502454b4505285aa9d3325c22315e9304acb25ca", "2775368"},
            {"zlib1g", "1:1.3.dfsg+really1.3.1-1+deb13u1",
                    "pool/main/z/zlib/zlib1g_1.3.dfsg+really1.3.1-1+deb13u1_arm64.deb",
                    "0e41b3d7ad8ad7fcd36dd4d61ca91a70018478fc4af652e044f4be770784ddff", "85028"},
            {"libzstd1", "1.5.7+dfsg-1", "pool/main/libz/libzstd/libzstd1_1.5.7+dfsg-1_arm64.deb",
                    "924540bd59fdbfa77a0604360efdaca54411a43daf11c7e002a3c64791b67448", "266052"},
            {"libicu76", "76.1-4", "pool/main/i/icu/libicu76_76.1-4_arm64.deb",
                    "62eb15577c881b7d02aa861e3eb860902335630cc8174daf525b48c2fa39298f", "9523672"},
    };

    /** すべての利用者・すべての画面で読まれるプロファイル: ドライブ (C: など) を作り、履歴を残さない */
    private static final String PROFILE = ""
            + "# Bionic Runner (自動生成): C: (= /root/Windows) などのドライブを作り、打った命令の履歴を保存しない\n"
            + "if ($env:BR_PS_DRIVES) {\n"
            + "    foreach ($d in $env:BR_PS_DRIVES -split '\\|') {\n"
            + "        $n, $r = $d -split '=', 2\n"
            + "        if ($n -and $r -and (Test-Path -LiteralPath $r) -and -not (Get-PSDrive -Name $n -ErrorAction Ignore)) {\n"
            + "            New-PSDrive -Name $n -PSProvider FileSystem -Root $r -Scope Global | Out-Null\n"
            + "        }\n"
            + "    }\n"
            + "}\n"
            + "if (Get-Module PSReadLine) { Set-PSReadLineOption -HistorySaveStyle SaveNothing }\n";

    private PowerShell() {
    }

    /** この端末で使えるか (64bit の ARM だけ) */
    static boolean supported() {
        String[] abis = android.os.Build.SUPPORTED_ABIS;
        return abis.length > 0 && ABI.equals(abis[0]);
    }

    static File dir(Context c) {
        return new File(c.getFilesDir(), "powershell");
    }

    /** pwsh コマンドの本体 (シェルの環境変数 BR_PWSH) */
    static File script(Context c) {
        return new File(dir(c), "pwsh.sh");
    }

    private static File versionFile(Context c) {
        return new File(dir(c), "BR-VERSION");
    }

    static boolean installed(Context c) {
        if (!new File(dir(c), "app/pwsh.dll").isFile() || !script(c).isFile()) return false;
        try (FileInputStream in = new FileInputStream(versionFile(c))) {
            return VERSION.equals(new String(Icons.readAll(in), StandardCharsets.UTF_8).trim());
        } catch (IOException e) {
            return false;
        }
    }

    static long size(Context c) {
        return Archive.treeSize(dir(c));
    }

    static int downloadMegabytes() {
        long total = Long.parseLong(DIST[2]);
        for (String[] p : PACKAGES) total += Long.parseLong(p[4]);
        return (int) (total / 1024 / 1024);
    }

    /** 入れる (UI スレッド以外で呼ぶ)。途中で失敗したら、途中までのものは消す */
    static void install(Context c, Wine.Log log) throws IOException {
        if (!supported()) throw new IOException("PowerShell は、64bit の ARM の端末 (arm64-v8a) だけで使えます");
        File d = dir(c);
        if (!d.isDirectory() && !d.mkdirs()) throw new IOException("保存先を作れません");
        long free = d.getUsableSpace();
        if (free > 0 && free < 400L * 1024 * 1024) {
            throw new IOException("空き容量が足りません (PowerShell を入れるには、途中で 400MB ほど必要です)");
        }
        log.line("glibc を用意しています…");
        Glibc.ensureInstalled(c, ABI);

        File fresh = new File(d, "new");
        File dl = new File(d, "download");
        Archive.deleteTree(fresh);
        Archive.deleteTree(dl);
        if (!fresh.mkdirs() || !dl.mkdirs()) throw new IOException("保存先を作れません");
        try {
            int i = 0;
            for (String[] p : PACKAGES) {
                i++;
                long size = Long.parseLong(p[4]);
                File deb = new File(dl, p[0] + ".deb");
                log.line("(" + i + "/" + (PACKAGES.length + 1) + ") " + p[0] + " " + p[1]
                        + " をダウンロードしています (" + (size / 1024) + "KB)");
                Vm.download(MIRROR + p[2], deb, size, p[3], (m, pct) -> { });
                Wine.extractDeb(c, deb, new File(fresh, "deps"));
                deb.delete();
            }
            long size = Long.parseLong(DIST[2]);
            File tar = new File(dl, "powershell.tar.gz");
            final int[] last = {-1};
            log.line("(" + (PACKAGES.length + 1) + "/" + (PACKAGES.length + 1) + ") PowerShell " + VERSION
                    + " (Microsoft) をダウンロードしています (" + (size / 1024 / 1024) + "MB)");
            Vm.download(DIST[0], tar, size, DIST[1], (m, pct) -> {
                if (pct / 10 != last[0]) {
                    last[0] = pct / 10;
                    log.line("  " + pct + "%");
                }
            });
            log.line("  SHA-256 が一致しました。展開しています…");
            File app = new File(fresh, "app");
            try {
                Archive.extractRootfs(tar, app, path -> true);
            } finally {
                tar.delete();
            }
            if (!new File(app, "pwsh.dll").isFile() || !new File(app, "libhostfxr.so").isFile()) {
                throw new IOException("展開した中に PowerShell の本体 (pwsh.dll) がありません");
            }
            // 動かした記録を syslog (Android には無い) の代わりに画面へ出さないよう、記録は警告からにする
            Glibc.writeText(new File(app, "powershell.config.json"), "{\"LogLevel\":\"Warning\"}\n");
            Glibc.writeText(new File(app, "profile.ps1"), PROFILE);

            // 入れ替え: 前に入れたもの (あれば) を消してから、新しいものを置く
            for (String name : new String[]{"app", "deps"}) {
                File old = new File(d, name);
                Archive.deleteTree(old);
                if (!new File(fresh, name).renameTo(old)) throw new IOException("保存できません");
            }
            copyAsset(c, "wine/powershell.exe", new File(d, "powershell.exe"));
            Glibc.writeText(script(c), wrapper(c));
            script(c).setExecutable(true, false);
            Glibc.writeText(versionFile(c), VERSION + "\n");
        } finally {
            Archive.deleteTree(fresh);
            Archive.deleteTree(dl);
        }
        log.line("PowerShell " + VERSION + " を入れました (" + (size(c) / 1024 / 1024) + "MB)");
        log.line("試しに動かしています (最初の 1 回は数十秒かかることがあります)…");
        log.line(selfTest(c));
    }

    private static void copyAsset(Context c, String name, File out) throws IOException {
        File tmp = new File(out.getPath() + ".tmp");
        try (InputStream in = c.getAssets().open(name); OutputStream o = new FileOutputStream(tmp)) {
            byte[] b = new byte[65536];
            int n;
            while ((n = in.read(b)) > 0) o.write(b, 0, n);
        }
        if (!tmp.renameTo(out)) throw new IOException("保存できません: " + out.getName());
    }

    static void remove(Context c) {
        Archive.deleteTree(dir(c));
    }

    /**
     * pwsh コマンドの本体のスクリプト。pwsh 引数… でそのまま PowerShell に渡す。
     * 最初の引数が --br-wine のときは、Wine の中の powershell.exe から呼ばれたもの
     * (続く 2 つは、今いるフォルダと、終了コードを書くファイル)
     */
    private static String wrapper(Context c) {
        String s = MainActivity.sq(dir(c).getAbsolutePath());
        String g = MainActivity.sq(Glibc.libDir(c, ABI).getAbsolutePath());
        String certs = MainActivity.sq(new File(Tools.dir(c), "cacert.pem").getAbsolutePath());
        String drives = "C=" + StdFolders.windows(LinuxPaths.rootDir(c)).getAbsolutePath()
                + "|D=" + Wine.shared(c).getAbsolutePath();
        return "#!/system/bin/sh\n"
                + "# Bionic Runner: PowerShell " + VERSION + " (Microsoft) を、アプリの glibc で動かす (自動生成)\n"
                + "S=" + s + "\n"
                + "G=" + g + "\n"
                + "LP=\"$G:$S/deps/usr/lib/aarch64-linux-gnu\"\n"
                + "if [ \"$(id -u)\" = 0 ]; then LD=\"$G/" + Glibc.loaderName(ABI) + "\"; PRE=\n"
                + "elif [ -x \"$BR_NATIVE/" + Glibc.NATIVE_LOADER + "\" ]; then LD=\"$BR_NATIVE/" + Glibc.NATIVE_LOADER
                + "\"; PRE=\"$G/libbrshim.so\"\n"
                + "else echo 'pwsh: Bionic Runner のコマンドプロンプトから実行してください' >&2; exit 126; fi\n"
                + "HOST=\"$BR_NATIVE/libpwshhost.so\"\n"
                + "[ -f \"$HOST\" ] || { echo 'pwsh: アプリの部品 (libpwshhost.so) が見つかりません' >&2; exit 126; }\n"
                + "BR_PS_DRIVES=" + MainActivity.sq(drives) + "\n"
                + "ST=\n"
                + "if [ \"$1\" = --br-wine ]; then\n"
                // Wine の中から: 今いるフォルダへ移り、Wine の中の場所 (…/dosdevices/c:/…) を元の場所に直す。
                // E: など、その時だけのドライブも PowerShell の中に作る
                + "  [ -n \"$2\" ] && cd \"$2\" 2>/dev/null\n"
                + "  ST=$3; shift 3\n"
                + "  DD=\"${WINEPREFIX:-/nonexistent}/dosdevices\"\n"
                + "  BR_PS_DRIVES=\n"
                + "  for d in \"$DD\"/?:; do\n"
                + "    [ -e \"$d\" ] || continue\n"
                + "    l=${d##*/}; l=${l%:}; t=$(readlink -f \"$d\") || continue\n"
                + "    BR_PS_DRIVES=\"$BR_PS_DRIVES${BR_PS_DRIVES:+|}$(printf %s \"$l\" | tr a-z A-Z)=$t\"\n"
                + "  done\n"
                + "  case $PWD in \"$DD\"/?:*) p=$(pwd -P) && cd \"$p\" ;; esac\n"
                + "  n=$#; skip=\n"
                + "  for a do\n"
                + "    if [ -n \"$skip\" ]; then skip=; continue; fi\n"
                + "    case $a in\n"
                // Linux の PowerShell には無い指定 (Windows の画面の形・スレッドの形) は外す。
                // -NoProfile も外す (C: などのドライブはプロファイルで作るため)
                + "      -[Ww][Ii][Nn][Dd][Oo][Ww][Ss][Tt][Yy][Ll][Ee]|-[Ww]) skip=1; continue ;;\n"
                + "      -[Ss][Tt][Aa]|-[Mm][Tt][Aa]|-[Nn][Oo][Pp][Rr][Oo][Ff][Ii][Ll][Ee]|-[Nn][Oo][Pp]) continue ;;\n"
                + "      \"$DD\"/?:*) r=${a#\"$DD\"/}; dr=${r%%/*}; t=$(readlink -f \"$DD/$dr\") && a=\"$t${r#\"$dr\"}\" ;;\n"
                + "    esac\n"
                + "    set -- \"$@\" \"$a\"\n"
                + "  done\n"
                + "  shift $n\n"
                + "  unset LD_LIBRARY_PATH\n"
                + "fi\n"
                + "export BR_PS_DRIVES\n"
                + "export POWERSHELL_TELEMETRY_OPTOUT=1 POWERSHELL_UPDATECHECK=Off DOTNET_CLI_TELEMETRY_OPTOUT=1\n"
                // 動かしたあとで機械語を書き換える仕組み (呼ばれた回数を数えて速い形に直す) を止める。
                // 試した環境では、これが無いと日本語の設定のときなどに落ちることがあった
                + "export DOTNET_TC_CallCounting=${DOTNET_TC_CallCounting:-0}\n"
                + "[ -n \"$TMPDIR\" ] && [ -d \"$TMPDIR\" ] || { TMPDIR=\"$S/tmp\"; mkdir -p \"$TMPDIR\"; }\n"
                + "export TMPDIR\n"
                + "[ -n \"$HOME\" ] || export HOME=\"$S/home\"\n"
                + "[ -n \"$LANG\" ] || export LANG=ja_JP.UTF-8\n"
                + "[ -n \"$SSL_CERT_FILE\" ] || { [ -f " + certs + " ] && export SSL_CERT_FILE=" + certs + "; }\n"
                + "[ -n \"$TERM\" ] || export TERM=xterm-256color\n"
                // 打った命令の履歴を保存しない: 履歴のファイルを、書いても消える場所 (/dev/null) につなぐ
                + "H=\"${XDG_DATA_HOME:-$HOME/.local/share}/powershell/PSReadLine\"\n"
                + "mkdir -p \"$H\" 2>/dev/null\n"
                + "for f in ConsoleHost_history.txt; do\n"
                + "  [ \"$(readlink \"$H/$f\" 2>/dev/null)\" = /dev/null ] || { rm -f \"$H/$f\"; ln -s /dev/null \"$H/$f\" 2>/dev/null; }\n"
                + "done\n"
                + "run() {\n"
                + "  if [ -n \"$PRE\" ]; then \"$LD\" --preload \"$PRE\" --library-path \"$LP\" \"$HOST\" \"$S/app\" \"$@\"\n"
                + "  else \"$LD\" --library-path \"$LP\" \"$HOST\" \"$S/app\" \"$@\"; fi\n"
                + "}\n"
                + "if [ -n \"$ST\" ]; then run \"$@\"; rc=$?; echo \"$rc\" > \"$ST\"; exit \"$rc\"; fi\n"
                + "run \"$@\"\n";
    }

    /** 入れたあとの確かめ: 小さな命令を動かして、結果を 1 行で返す */
    static String selfTest(Context c) {
        try {
            ProcessBuilder pb = new ProcessBuilder("/system/bin/sh", script(c).getAbsolutePath(),
                    "-NoProfile", "-NonInteractive", "-Command",
                    "'OK ' + $PSVersionTable.PSVersion + ' ' + ((1..3 | ForEach-Object { $_ * 2 }) -join ',')")
                    .redirectErrorStream(true);
            pb.environment().put("BR_NATIVE", c.getApplicationInfo().nativeLibraryDir);
            pb.environment().put("HOME", new File(c.getFilesDir(), "home").getAbsolutePath());
            pb.environment().put("TMPDIR", c.getCacheDir().getAbsolutePath());
            Process p = pb.start();
            p.getOutputStream().close();
            byte[] out;
            try (InputStream in = p.getInputStream()) {
                out = Icons.readAll(in);
            }
            int code = p.waitFor();
            String text = new String(out, StandardCharsets.UTF_8).trim();
            if (code == 0 && text.contains("OK " + VERSION + " 2,4,6")) {
                return "試しの命令が動きました: " + text;
            }
            if (text.length() > 1500) text = text.substring(0, 1500) + "…";
            return "試しの命令が動きませんでした (終了コード " + code + ")。表示:\n" + text;
        } catch (IOException e) {
            return "試しの命令を動かせませんでした: " + e.getMessage();
        } catch (InterruptedException e) {
            return "試しを中断しました";
        }
    }
}
