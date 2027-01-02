package site.springcat.bionicrunner;

import android.content.Context;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;

/**
 * 本物の Swift (swift.org の公式の Swift 6.4.4、Linux 用)。「追加機能」から入れる (アプリには同梱しない)。
 *
 * swift.org が配っている Linux 用の一式 (Debian 13・aarch64 向け) は glibc 用なので、アプリに同梱の
 * glibc ランタイム (Glibc) のローダの上でコンパイラ (swift-frontend) を動かす。swift-frontend の
 * -interpret (JIT。その場で機械語に直して動かす) を使うので、リンカ (ld) は要らない。
 *
 * 取ってくるもの (すべて SHA-256 で照合し、合わなければ使わない):
 *   - swift-6.4.4-RELEASE-debian13-aarch64.tar.gz (約 1.1GB。download.swift.org)。
 *     2026-12-26 に、swift.org の署名 (.sig) が「Swift 6.x Release Signing Key」
 *     (主鍵 52BB 7E3D E28A 71BE 22EC  05FF EF80 A866 B47A 981F) で正しいことを確かめてから SHA-256 を写した。
 *     このうち動かすのに要る部分 (約 400MB) だけを取り出し、残り (lldb・clangd など) は書き出さない。
 *   - Debian 13 (trixie) の部品 7 つ (deb.debian.org): コンパイラが使うライブラリ (libuuid・zlib・zstd・
 *     libxml2・liblzma) と、C の標準ライブラリの見出し (libc6-dev・linux-libc-dev。import Glibc や
 *     Foundation が使う)。SHA-256 は Debian の署名付きの InRelease (2026-12-26 に Debian 13 の鍵
 *     04B5 4C3C DCA7 9751 B16B  C6B5 2256 29DF 75B1 88BD などで署名が正しいことを確かめた) から
 *     main/binary-arm64/Packages.xz をたどって写した。
 *
 * 場所 (files/swift/ の下):
 *   toolchain/  swift.org の一式から取り出した部分 (bin/swift-frontend・lib/swift など)
 *   deps/       Debian のライブラリ
 *   sysroot/    C の見出し (usr/include)
 *   cache/      コンパイル済みの部品の置き場 (初回だけ時間がかかる)
 *   swift.sh    swift コマンドの本体 (自作の swift 処理系 libswift.so が、これがあれば任せる)
 *
 * Swift は Apache License 2.0 (Runtime Library Exception 付き)。著作権は Apple Inc. と Swift の作者たち。
 * ソース: https://github.com/swiftlang/swift (タグ swift-6.4.4-RELEASE)。
 * 64bit の ARM 端末 (arm64-v8a) だけ。
 */
final class SwiftToolchain {

    static final String VERSION = "6.4.4";
    private static final String ABI = "arm64-v8a";
    private static final String TOP = "swift-6.4.4-RELEASE-debian13-aarch64/usr/";
    /** swift.org の一式: 場所・SHA-256・大きさ (バイト) */
    private static final String[] TOOLCHAIN = {
            "https://download.swift.org/swift-6.4.4-release/debian13-aarch64/swift-6.4.4-RELEASE/"
                    + "swift-6.4.4-RELEASE-debian13-aarch64.tar.gz",
            "8520f7cb0840247df3b9969d69096a3ec4adb01c56a16313a1f9193a344d824b", "1104162744"};

    private static final String MIRROR = "https://deb.debian.org/debian/";
    /** Debian のパッケージ: 名前・版・配布元での場所・SHA-256・大きさ (バイト)・展開先 (deps か sysroot) */
    private static final String[][] PACKAGES = {
            {"libuuid1", "2.41.5-0+deb13u1", "pool/main/u/util-linux/libuuid1_2.41.5-0+deb13u1_arm64.deb",
                    "448ad6b190184dbff24508ef2eda88bd737a5ffc0f9750eb779fcf9885292bea", "37648", "deps"},
            {"zlib1g", "1:1.3.dfsg+really1.3.1-1+deb13u1",
                    "pool/main/z/zlib/zlib1g_1.3.dfsg+really1.3.1-1+deb13u1_arm64.deb",
                    "0e41b3d7ad8ad7fcd36dd4d61ca91a70018478fc4af652e044f4be770784ddff", "85028", "deps"},
            {"libzstd1", "1.5.7+dfsg-1", "pool/main/libz/libzstd/libzstd1_1.5.7+dfsg-1_arm64.deb",
                    "924540bd59fdbfa77a0604360efdaca54411a43daf11c7e002a3c64791b67448", "266052", "deps"},
            {"libxml2", "2.12.7+dfsg+really2.9.14-2.1+deb13u3",
                    "pool/main/libx/libxml2/libxml2_2.12.7+dfsg+really2.9.14-2.1+deb13u3_arm64.deb",
                    "a66b9c960acef8ed9653223cbd00b155a92ebb758ea13a788c41609246c23bc7", "631428", "deps"},
            {"liblzma5", "5.8.1-1+deb13u2", "pool/main/x/xz-utils/liblzma5_5.8.1-1+deb13u2_arm64.deb",
                    "88f3aa499dc30edf01b9209ab40f11e37edfbecef971f84f4721de1874ed4827", "302984", "deps"},
            {"libc6-dev", "2.41-12+deb13u5", "pool/main/g/glibc/libc6-dev_2.41-12+deb13u5_arm64.deb",
                    "ff13ef61799ef4a9526a9e9568a8b91311f25f4211ea2ab1dd63028c000b0451", "1626676", "sysroot"},
            {"linux-libc-dev", "6.12.117-1", "pool/main/l/linux/linux-libc-dev_6.12.117-1_all.deb",
                    "8b4848725a2705e5b1612f2135c44300716690ba762368ab87df127e9a5ed416", "3085840", "sysroot"},
    };

    /** swift.org の一式のうち、取り出すもの (TOP からの場所。/ で終わるものはフォルダの中すべて) */
    private static final String[] KEEP = {
            "bin/swift-frontend",
            "lib/swift/linux/", "lib/swift/shims/", "lib/swift/dispatch/", "lib/swift/CoreFoundation/",
            "lib/swift/_FoundationCShims/", "lib/swift/_foundation_unicode/", "lib/swift/os/",
            "lib/swift/Block/", "lib/swift/apinotes/", "lib/swift/clang",
            "lib/swift/host/compiler/", "lib/clang/21/include/",
    };
    /** 取り出さないもの (KEEP の中でも使わない大きなもの) */
    private static final String[] SKIP = {
            "lib/swift/host/compiler/lib_InternalSwiftScan.so", // 依存関係を調べる道具用 (約 195MB)
    };

    private SwiftToolchain() {
    }

    /** この端末で使えるか (64bit の ARM だけ) */
    static boolean supported() {
        String[] abis = android.os.Build.SUPPORTED_ABIS;
        return abis.length > 0 && ABI.equals(abis[0]);
    }

    static File dir(Context c) {
        return new File(c.getFilesDir(), "swift");
    }

    /** swift コマンドの本体 (シェルの環境変数 BR_SWIFT で、自作の処理系に場所を知らせる) */
    static File script(Context c) {
        return new File(dir(c), "swift.sh");
    }

    private static File versionFile(Context c) {
        return new File(dir(c), "BR-VERSION");
    }

    static boolean installed(Context c) {
        if (!new File(dir(c), "toolchain/bin/swift-frontend").isFile() || !script(c).isFile()) return false;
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
        long total = Long.parseLong(TOOLCHAIN[2]);
        for (String[] p : PACKAGES) total += Long.parseLong(p[4]);
        return (int) (total / 1024 / 1024);
    }

    /** 入れる (UI スレッド以外で呼ぶ)。途中で失敗したら、途中までのものは消す */
    static void install(Context c, Wine.Log log) throws IOException {
        if (!supported()) throw new IOException("本物の Swift は、64bit の ARM の端末 (arm64-v8a) だけで使えます");
        File d = dir(c);
        if (!d.isDirectory() && !d.mkdirs()) throw new IOException("保存先を作れません");
        long free = d.getUsableSpace();
        if (free > 0 && free < 1700L * 1024 * 1024) {
            throw new IOException("空き容量が足りません (本物の Swift を入れるには、途中で 1.7GB ほど必要です)");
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
                Wine.extractDeb(c, deb, new File(fresh, p[5]));
                deb.delete();
            }
            long size = Long.parseLong(TOOLCHAIN[2]);
            File tar = new File(dl, "swift.tar.gz");
            final int[] last = {-1};
            log.line("(" + (PACKAGES.length + 1) + "/" + (PACKAGES.length + 1) + ") Swift " + VERSION
                    + " (swift.org) をダウンロードしています (" + (size / 1024 / 1024) + "MB)");
            Vm.download(TOOLCHAIN[0], tar, size, TOOLCHAIN[1], (m, pct) -> {
                if (pct / 5 != last[0]) {
                    last[0] = pct / 5;
                    log.line("  " + pct + "%");
                }
            });
            log.line("  SHA-256 が一致しました。使う部分 (約 400MB) を取り出しています…");
            File raw = new File(fresh, "raw");
            try {
                Archive.extractRootfs(tar, raw, SwiftToolchain::keep);
            } finally {
                tar.delete();
            }
            File usr = new File(raw, TOP);
            if (!new File(usr, "bin/swift-frontend").isFile()) {
                throw new IOException("展開した中に Swift のコンパイラ (swift-frontend) がありません");
            }
            if (!usr.renameTo(new File(fresh, "toolchain"))) throw new IOException("保存できません");
            Archive.deleteTree(raw);
            new File(fresh, "cache").mkdirs();

            // 入れ替え: 前に入れたもの (あれば) を消してから、新しいものを置く
            for (String name : new String[]{"toolchain", "deps", "sysroot", "cache"}) {
                File old = new File(d, name);
                Archive.deleteTree(old);
                if (!new File(fresh, name).renameTo(old)) throw new IOException("保存できません");
            }
            Glibc.writeText(script(c), wrapper(c));
            script(c).setExecutable(true, false);
            Glibc.writeText(versionFile(c), VERSION + "\n");
        } finally {
            Archive.deleteTree(fresh);
            Archive.deleteTree(dl);
        }
        log.line("本物の Swift " + VERSION + " を入れました (" + (size(c) / 1024 / 1024) + "MB)");
        log.line("試しにコンパイルしています (初回は、標準の部品の準備に数十秒〜数分かかります)…");
        String test = selfTest(c);
        log.line(test);
    }

    private static boolean keep(String path) {
        if (!path.startsWith(TOP)) return false;
        String p = path.substring(TOP.length());
        for (String s : SKIP) if (p.equals(s)) return false;
        // 静的ライブラリ (.a) は、実行ファイルを作るとき (リンク) にしか使わない
        if (p.startsWith("lib/swift/linux/") && p.endsWith(".a")) return false;
        for (String k : KEEP) {
            if (k.endsWith("/") ? p.startsWith(k) || (p + "/").equals(k) : p.equals(k)) return true;
            // KEEP の中のフォルダの親 (lib/ など) も作る
            if (k.startsWith(p + "/")) return true;
        }
        return false;
    }

    static void remove(Context c) {
        Archive.deleteTree(dir(c));
    }

    /**
     * swift コマンドの本体のスクリプト。swift ファイル.swift 引数… でその場で動かし (JIT)、
     * swift --check ファイル.swift で型の誤りまで調べる (実行はしない)
     */
    private static String wrapper(Context c) {
        String s = MainActivity.sq(dir(c).getAbsolutePath());
        String g = MainActivity.sq(Glibc.libDir(c, ABI).getAbsolutePath());
        return "#!/system/bin/sh\n"
                + "# Bionic Runner: 本物の Swift " + VERSION + " (swift.org) を、アプリの glibc で動かす (自動生成)\n"
                + "S=" + s + "\n"
                + "G=" + g + "\n"
                + "T=\"$S/toolchain\"\n"
                + "LP=\"$G:$S/deps/usr/lib/aarch64-linux-gnu:$T/lib/swift/linux:$T/lib/swift/host/compiler\"\n"
                // root のシェルでは展開したローダをそのまま使う。root でなければ、アプリのデータ領域のファイルは
                // 直接実行できないので APK の lib/ のローダを使い、止められたシステムコールを「未対応」にする補助を読み込む
                + "if [ \"$(id -u)\" = 0 ]; then LD=\"$G/" + Glibc.loaderName(ABI) + "\"; PRE=\n"
                + "elif [ -x \"$BR_NATIVE/" + Glibc.NATIVE_LOADER + "\" ]; then LD=\"$BR_NATIVE/" + Glibc.NATIVE_LOADER
                + "\"; PRE=\"$G/libbrshim.so\"\n"
                + "else echo 'swift: Bionic Runner のコマンドプロンプトから実行してください' >&2; exit 126; fi\n"
                + "fe() {\n"
                + "  if [ -n \"$PRE\" ]; then exec \"$LD\" --preload \"$PRE\" --library-path \"$LP\" \"$T/bin/swift-frontend\" \"$@\"; fi\n"
                + "  exec \"$LD\" --library-path \"$LP\" \"$T/bin/swift-frontend\" \"$@\"\n"
                + "}\n"
                + "case \"$1\" in\n"
                + "  ''|-h|--help)\n"
                + "    echo '本物の Swift " + VERSION + " (swift.org)'\n"
                + "    echo '使い方: swift ファイル.swift [引数…]   その場で動かす'\n"
                + "    echo '        swift --check ファイル.swift   型の誤りまで調べる (動かさない)'\n"
                + "    echo '        swift --version'\n"
                + "    echo '        swiftrun ファイル.swift        アプリ内蔵の小さな Swift (一部だけ) で動かす'\n"
                + "    echo '対話の画面 (REPL)・実行ファイルを作ること (swiftc)・URLSession は使えません'\n"
                + "    exit 0 ;;\n"
                + "  --version|-version|-v) fe -version -sdk \"$S/sysroot\" ;;\n"
                + "  --check)\n"
                + "    [ -n \"$2\" ] || { echo 'swift: ファイルを指定してください' >&2; exit 2; }\n"
                + "    fe -frontend -typecheck \"$2\" -module-name main -resource-dir \"$T/lib/swift\""
                + " -sdk \"$S/sysroot\" -module-cache-path \"$S/cache\" ;;\n"
                + "  -*) echo \"swift: この指定には対応していません: $1\" >&2; exit 2 ;;\n"
                + "esac\n"
                + "f=$1; shift\n"
                + "fe -frontend -interpret \"$f\" -module-name main -resource-dir \"$T/lib/swift\""
                + " -sdk \"$S/sysroot\" -module-cache-path \"$S/cache\" -- \"$@\"\n";
    }

    /** 入れたあとの確かめ: 小さなプログラムを動かして、結果を 1 行で返す */
    static String selfTest(Context c) {
        File src = new File(dir(c), "cache/br-selftest.swift");
        try {
            Glibc.writeText(src, "import Foundation\nlet xs = [3, 1, 2].sorted()\n"
                    + "print(\"OK\", xs, String(format: \"%.2f\", sqrt(2.0)))\n");
            ProcessBuilder pb = new ProcessBuilder("/system/bin/sh", script(c).getAbsolutePath(), src.getAbsolutePath())
                    .redirectErrorStream(true);
            pb.environment().put("BR_NATIVE", c.getApplicationInfo().nativeLibraryDir);
            pb.environment().put("HOME", new File(c.getFilesDir(), "home").getAbsolutePath());
            pb.environment().put("TMPDIR", c.getCacheDir().getAbsolutePath());
            Process p = pb.start();
            p.getOutputStream().close();
            byte[] out;
            try (java.io.InputStream in = p.getInputStream()) {
                out = Icons.readAll(in);
            }
            int code = p.waitFor();
            String text = new String(out, StandardCharsets.UTF_8).trim();
            if (code == 0 && text.startsWith("OK [1, 2, 3] 1.41")) {
                return "試しのプログラムが動きました: " + text;
            }
            if (text.length() > 1500) text = text.substring(0, 1500) + "…";
            return "試しのプログラムが動きませんでした (終了コード " + code + ")。表示:\n" + text;
        } catch (IOException e) {
            return "試しのプログラムを動かせませんでした: " + e.getMessage();
        } catch (InterruptedException e) {
            return "試しを中断しました";
        } finally {
            src.delete();
        }
    }
}
