package site.springcat.bionicrunner;

import android.content.Context;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Map;

/**
 * amd64 (x86_64・PC 用の 64bit) の Linux 環境 (追加機能)。
 *
 * ふつうの Linux 環境 ({@link Linux}) は端末の CPU (arm64) 用の Alpine Linux。こちらは PC 用 (x86_64) の
 * Alpine Linux を files/linux-amd64/rootfs に置き、中のプログラムをすべて CPU エミュレータ (同梱の
 * QEMU の x86_64 用) で動かす。proot の -q で QEMU を挟むので、中で別のプログラムを起動しても
 * (シェルからコマンドを打つ・apk で入れたものを動かすなど) 自動で QEMU を通る。
 * PC 用 (x86_64) にしか無いプログラムを、apk で入れて動かせる。命令を置き換えながら動くので遅い。
 *
 * 取ってくるのは Alpine Linux の公式の配布元の minirootfs だけで、SHA-256 で照合してから展開する
 * (Linux 環境と同じ)。コマンドプロンプトで amd64 と打つと中に入る (amd64 コマンド でそのコマンドだけ動かす)。
 */
final class Amd64 {

    private static final String QEMU = "libqemux8664.so";

    private Amd64() {
    }

    /** この端末で使えるか (エミュレータは 64bit の ARM 端末用だけを同梱している) */
    static boolean supported(Context c) {
        return "aarch64".equals(Linux.alpineArch()) && Linux.proot(c).isFile()
                && (Emu.toolFile(c, QEMU) != null || CpuExtra.available(c, CpuExtra.USER));
    }

    /** この端末がもともと x86_64 か (それなら、ふつうの Linux 環境がそのまま amd64) */
    static boolean nativeAmd64() {
        return "x86_64".equals(Linux.alpineArch());
    }

    static File dir(Context c) {
        return new File(c.getFilesDir(), "linux-amd64");
    }

    static File rootfs(Context c) {
        return new File(dir(c), "rootfs");
    }

    /** QEMU (x86_64 用) の場所。1.95 から、追加機能の「よく使う CPU」を広げた場所 (まだ無くても場所は決まっている) */
    private static File qemu(Context c) {
        File f = Emu.toolFile(c, QEMU);
        return f != null ? f : new File(CpuExtra.dir(c, CpuExtra.USER), QEMU);
    }

    /**
     * proot の -q に渡すもの。Android 10 からは、files の中のプログラムを Android のローダに読み込ませるので
     * 「ローダ 本体」の 2 語になる (proot は -q の値を空白で分けて使う。場所に空白は無い)
     */
    static String qemuCommand(Context c) {
        return String.join(" ", CpuExtra.command(qemu(c)));
    }

    private static File versionFile(Context c) {
        return new File(dir(c), "version");
    }

    private static File tmp(Context c) {
        return new File(dir(c), "tmp");
    }

    static boolean ready(Context c) {
        return new File(rootfs(c), "bin/busybox").exists() && versionFile(c).isFile();
    }

    static String version(Context c) {
        try (InputStream in = new java.io.FileInputStream(versionFile(c))) {
            return new String(Icons.readAll(in), StandardCharsets.UTF_8).trim();
        } catch (IOException e) {
            return "";
        }
    }

    static long size(Context c) {
        return Archive.treeSize(dir(c));
    }

    static void remove(Context c) {
        Archive.deleteTree(dir(c));
    }

    /** x86_64 の Alpine を取ってきて展開し、動くか確かめる。log に経過を出す。UI スレッド以外で呼ぶ */
    static void install(Context c, Vm.Progress progress, LogSink log) throws IOException {
        if (!supported(c)) throw new IOException("この端末では使えません (64bit の ARM の端末だけです)");
        log.line("QEMU (x86_64 用) の部品を用意します");
        if (Emu.toolFile(c, QEMU) == null) CpuExtra.install(c, CpuExtra.USER);
        Emu.installQemuLibs(c);
        String ver = Linux.fetchRootfs("x86_64", dir(c), rootfs(c), 300, progress);
        Glibc.writeText(versionFile(c), ver + "\n");
        configure(c);
        log.line("Alpine Linux " + ver + " (x86_64) を展開しました。動くか確かめます…");
        String out = run(c, "uname -m; echo br-amd64-ok", 120);
        log.line(out.trim());
        if (!out.contains("br-amd64-ok")) {
            throw new IOException("展開はできましたが、この端末では x86_64 のプログラムが動きませんでした。"
                    + "上の表示を教えてください");
        }
    }

    /** 経過を 1 行ずつ受け取る */
    interface LogSink {
        void line(String s);
    }

    /** 起動のたびに、名前解決 (DNS) の設定などを書き直す */
    static void configure(Context c) {
        File root = rootfs(c);
        if (!root.isDirectory()) return;
        try {
            Linux.writeNetConfig(c, root);
        } catch (IOException ignored) {
            // 書けなくても、中に入ること自体はできる
        }
        new File(root, "tmp").mkdirs();
        tmp(c).mkdirs();
    }

    /** 中で command (シェルの 1 行) を動かし、出力を返す (確認用) */
    static String run(Context c, String command, int timeoutSec) {
        try {
            ensureQemu(c);
        } catch (IOException e) {
            return "起動できませんでした: " + e.getMessage() + "\n";
        }
        List<String> argv = argv(c, Arrays.asList("/bin/sh", "-c", command));
        ProcessBuilder pb = new ProcessBuilder(argv).redirectErrorStream(true).directory(dir(c));
        env(c, pb.environment());
        StringBuilder out = new StringBuilder();
        try {
            Process p = pb.start();
            p.getOutputStream().close();
            Thread reader = new Thread(() -> {
                byte[] buf = new byte[4096];
                try (InputStream in = p.getInputStream()) {
                    int n;
                    while ((n = in.read(buf)) > 0 && out.length() < 64 * 1024) {
                        synchronized (out) {
                            out.append(new String(buf, 0, n, StandardCharsets.UTF_8));
                        }
                    }
                } catch (IOException ignored) {
                    // 終了した
                }
            }, "amd64-run");
            reader.start();
            if (!p.waitFor(timeoutSec, java.util.concurrent.TimeUnit.SECONDS)) {
                p.destroyForcibly();
                synchronized (out) {
                    out.append("\n(時間内に終わりませんでした)\n");
                }
            }
            reader.join(2000);
        } catch (IOException | InterruptedException e) {
            out.append("起動できませんでした: ").append(e.getMessage()).append('\n');
        }
        synchronized (out) {
            return out.toString();
        }
    }

    /**
     * QEMU (x86_64 用) が広げてあるようにする。amd64 の環境を入れたあとで、QEMU がアプリの中の別の場所へ移った
     * (1.95〜 は追加機能の「よく使う CPU」) ときや、その追加機能を外したとき・アプリを新しくしたときに、
     * 決まった場所にファイルが無く「unable to open file …/libqemux8664.so」で止まっていたため、使う直前に確かめる。
     * UI スレッド以外で呼ぶ。広げられなければ IOException
     */
    static synchronized void ensureQemu(Context c) throws IOException {
        File f = Emu.toolFile(c, QEMU);
        boolean bundled = f != null && CpuExtra.tool(c, QEMU) == null;
        if (f != null && (bundled || !CpuExtra.outdated(c, CpuExtra.USER))) {
            Emu.installQemuLibs(c); // 版が同じなら何もしない
            return;
        }
        if (!CpuExtra.available(c, CpuExtra.USER)) {
            if (f != null) return;
            throw new IOException("x86_64 の CPU エミュレータ (QEMU) がありません (追加機能の「よく使う CPU (QEMU)」を入れてください)");
        }
        CpuExtra.install(c, CpuExtra.USER);
    }

    /**
     * 中で command を動かすコマンド。proot の -q で、中のプログラムはすべて QEMU (x86_64 用) を通して動く。
     * 環境変数は {@link #env} で足すこと
     */
    static List<String> argv(Context c, List<String> command) {
        List<String> a = new ArrayList<>(Arrays.asList(Linux.proot(c).getAbsolutePath(),
                "-q", qemuCommand(c),
                "--kill-on-exit", "--link2symlink", "--sysvipc", "-0",
                "-r", rootfs(c).getAbsolutePath(), "-w", "/root",
                "-b", "/dev", "-b", "/proc", "-b", "/sys",
                "-b", "/proc/self/fd:/dev/fd"));
        a.addAll(TmpNoexec.prootArgs(c, rootfs(c)));
        File sd = android.os.Environment.getExternalStorageDirectory();
        if (sd != null && sd.canRead()) a.addAll(Arrays.asList("-b", sd.getAbsolutePath() + ":/sdcard"));
        a.addAll(Arrays.asList("/usr/bin/env", "-i", "HOME=/root", "USER=root", "LOGNAME=root",
                "TERM=xterm-256color", "LANG=C.UTF-8", "TMPDIR=" + TmpNoexec.tmpdir(c, rootfs(c)), "DISPLAY=" + Linux.DISPLAY,
                "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"));
        a.addAll(command);
        return a;
    }

    /**
     * proot が使う環境変数。LD_LIBRARY_PATH は QEMU 自身のライブラリ探し用で、proot が QEMU にだけ渡す
     * (中の x86_64 のプログラムには渡らない)
     */
    static void env(Context c, Map<String, String> env) {
        Linux.env(c, env);
        tmp(c).mkdirs();
        env.put("PROOT_TMP_DIR", tmp(c).getAbsolutePath());
        env.put("LD_LIBRARY_PATH", Emu.libDir(c).getAbsolutePath());
    }

    /** シェルの関数 amd64 が使う場所 (コマンドプロンプトの起動時に送る) */
    static String shellExports(Context c) {
        return "export BR_AMD64=" + MainActivity.sq(rootfs(c).getAbsolutePath())
                + "; export BR_AMD64_TMP=" + MainActivity.sq(tmp(c).getAbsolutePath())
                + "; export BR_QEMU_LIB=" + MainActivity.sq(Emu.libDir(c).getAbsolutePath())
                + "; export BR_AMD64_Q=" + MainActivity.sq(qemuCommand(c));
    }
}
