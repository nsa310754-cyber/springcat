package site.springcat.bionicrunner;

import android.content.Context;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.util.Arrays;

/**
 * Linux 環境の Java (OpenJDK) を、メモリの実行を禁じた端末でも動かす。
 *
 * 一部の端末は、アプリが「名前の無いメモリ」を実行できる形にすることを禁じていて、Java は起動してすぐ
 * "Failed to mark memory page as executable - check if grsecurity/PaX is enabled" で終わってしまう
 * (jadx などの Java の道具も動かない)。そこで補助ライブラリ libbrwx.so (native/brwx.c) を
 * Linux 環境の /usr/local/lib に置き、/usr/local/bin に java などの包み (LD_PRELOAD で読み込ませて、
 * 本物を動かすだけのスクリプト) を作る。PATH では /usr/local/bin が先なので、java と打っても、
 * jadx などの道具から呼ばれても、包みを通る。禁じられていない端末では、補助ライブラリは何もしない。
 * 64bit の ARM と x86_64 だけ (補助ライブラリがその 2 つだけ)。
 */
final class JvmWrap {

    static final String LIB = "/usr/local/lib/libbrwx.so";
    /** 包みを作る、Java の道具の名前 */
    private static final String[] TOOLS = {"java", "javac", "jar", "jshell", "keytool", "jarsigner", "jlink",
            "jpackage", "javadoc", "jdeps", "jcmd", "jstack", "jfr"};
    private static final String MARK = "# Bionic Runner: Java の包み";

    private JvmWrap() {
    }

    /** 補助ライブラリと包みを用意する (変わっていなければ何もしない) */
    static void ensure(Context c, File root) {
        File src = new File(c.getApplicationInfo().nativeLibraryDir, "libbrwx.so");
        File bin = new File(root, "usr/local/bin");
        try {
            File lib = new File(root, LIB.substring(1));
            if (src.isFile()) {
                byte[] want = Files.readAllBytes(src.toPath());
                if (!lib.isFile() || !Arrays.equals(want, Files.readAllBytes(lib.toPath()))) {
                    File d = lib.getParentFile();
                    if (d != null) d.mkdirs();
                    File t = new File(lib.getPath() + ".new");
                    Files.write(t.toPath(), want);
                    if (!t.renameTo(lib)) throw new IOException("置けませんでした");
                }
            }
            // Java の本物がある道具だけ包む (無いのに包みがあると、java が入っているように見えてしまう)
            File jvm = new File(root, "usr/lib/jvm");
            for (String n : TOOLS) {
                File w = new File(bin, n);
                boolean real = false;
                File[] ds = jvm.listFiles();
                if (ds != null) for (File d : ds) if (new File(d, "bin/" + n).exists()) real = true;
                if (real) {
                    String text = script(n);
                    if (!w.isFile() || !text.equals(new String(Files.readAllBytes(w.toPath()), "UTF-8"))) {
                        bin.mkdirs();
                        Glibc.writeText(w, text);
                        try {
                            android.system.Os.chmod(w.getAbsolutePath(), 0755);
                        } catch (android.system.ErrnoException ignored) {
                            // 実行の権限を付けられなくても、次に作り直す
                        }
                    }
                } else if (w.isFile() && new String(Files.readAllBytes(w.toPath()), "UTF-8").contains(MARK)) {
                    //noinspection ResultOfMethodCallIgnored
                    w.delete(); // Java を外したので、包みも外す
                }
            }
        } catch (IOException ignored) {
            // 用意できなくても、ふつうの端末では Java は動く
        }
    }

    static String script(String name) {
        return "#!/bin/sh\n"
                + MARK + " (" + name + ")。メモリの実行を禁じた端末でも Java の JIT が動くよう、\n"
                + "# 補助ライブラリ (" + LIB + ") を読み込ませてから本物を動かす。アプリが作り直すので、書き換えないこと\n"
                + "for d in /usr/lib/jvm/default-jvm /usr/lib/jvm/*; do\n"
                + "  if [ -x \"$d/bin/" + name + "\" ]; then\n"
                + "    [ -f " + LIB + " ] && export LD_PRELOAD=\"" + LIB + "${LD_PRELOAD:+:$LD_PRELOAD}\"\n"
                + "    exec \"$d/bin/" + name + "\" \"$@\"\n"
                + "  fi\n"
                + "done\n"
                + "echo '" + name + ": Java が見つかりません (追加機能で入れ直してください)' >&2\n"
                + "exit 127\n";
    }
}
