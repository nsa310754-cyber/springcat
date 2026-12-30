package site.springcat.bionicrunner;

import android.content.Context;
import android.os.Build;

import java.io.File;

/**
 * root が無くても ELF を動かすための、proot (アプリの lib/ にあるので実行できる) を通す起動の仕方。
 *
 * Android 10 からは、アプリの作業領域にあるファイルを直接は実行できない。動的リンクの bionic 用は
 * Android のローダ (linker64)、glibc 用は同梱のローダに読み込ませれば動くが、次のものはローダが無い・
 * 端末に無いので、そのままでは root が要った:
 *   - 静的リンクの ELF (読み込み先が無い): proot が自分のローダで読み込む (Linux 環境は要らない)
 *   - 同梱の glibc 以外のローダを使う ELF (musl など): Linux 環境 (Alpine) の中にローダがあれば、
 *     その中で動かす。/data・/storage・/system は同じ場所で見えるようにする
 *   - PC 用 (x86_64) で、amd64 の Linux 環境の中にローダがあるもの: proot -q で QEMU を通す
 * root のときは、今まで通りそのまま実行する。
 */
final class ProotRun {

    enum Mode { NONE, STATIC, LINUX, AMD64 }

    private ProotRun() {
    }

    /** このプログラムを proot で動かすなら、その形。proot で動かさない (ほかの方法で動く) なら NONE */
    static Mode mode(Context c, ElfInfo info) {
        if (!new File(c.getApplicationInfo().nativeLibraryDir, "libproot.so").isFile()) return Mode.NONE;
        boolean mine = info.cpuMatches(Build.SUPPORTED_ABIS);
        if (mine && info.kind == ElfInfo.Kind.STATIC && !info.isSpr()) return Mode.STATIC;
        if (info.kind != ElfInfo.Kind.FOREIGN_LIBC || info.interpreter == null) return Mode.NONE;
        if (mine) {
            if (Glibc.supports(info)) return Mode.NONE; // 同梱の glibc で動く
            return inside(Linux.rootfs(c), info.interpreter) ? Mode.LINUX : Mode.NONE;
        }
        if (Box64.isX8664(info) && Amd64.ready(c) && inside(Amd64.rootfs(c), info.interpreter)
                && !Glibc.supports(info)) {
            return Mode.AMD64;
        }
        return Mode.NONE;
    }

    /** Linux 環境の中にそのファイルがあるか (リンクなら、環境の中で先をたどる) */
    static boolean inside(File rootfs, String path) {
        File f = new File(rootfs, path);
        for (int i = 0; i < 8; i++) {
            if (f.isFile()) return true;
            String link;
            try {
                link = android.system.Os.readlink(f.getAbsolutePath());
            } catch (Exception e) {
                return false;
            }
            f = link.startsWith("/") ? new File(rootfs, link) : new File(f.getParentFile(), link);
        }
        return false;
    }

    /** 人に見せる説明 (どうやって動かすか) */
    static String label(Mode m) {
        switch (m) {
            case STATIC: return "proot 経由で起動 (root なしで動かすため)";
            case LINUX: return "Linux 環境の中で起動 (root なし)";
            case AMD64: return "amd64 の Linux 環境の中で起動 (QEMU、root なし)";
            default: return "";
        }
    }

    /** 登録したプログラムの本体の置き場所 (bin には起動スクリプトを置く) */
    static File binDir(Context c) {
        return new File(c.getFilesDir(), "proot-bin");
    }

    /** bin に置く起動スクリプト */
    static String wrapperScript(Context c, Mode m, File real) {
        return "#!/system/bin/sh\n"
                + "# Bionic Runner: proot で動かすプログラムの起動スクリプト (自動生成)\n"
                + launchLines(c, m, real);
    }

    /**
     * 起動スクリプトのうち、本体を起動する部分。場所はできるだけ実行するときの環境変数 (BR_NATIVE・
     * BR_LINUX など) から取る (アプリを入れ直して lib/ の場所が変わっても動くように)
     */
    static String launchLines(Context c, Mode m, File realFile) {
        String real = MainActivity.sq(realFile.getAbsolutePath());
        String lib = c.getApplicationInfo().nativeLibraryDir;
        StringBuilder sb = new StringBuilder();
        // root なら、静的リンクのものは今まで通りそのまま実行する (ほかのローダを使うものは root でも proot が要る)
        if (m == Mode.STATIC) sb.append("if [ \"$(id -u)\" = 0 ]; then exec ").append(real).append(" \"$@\"; fi\n");
        sb.append("N=\"${BR_NATIVE:-").append(lib).append("}\"\n")
                .append("if [ ! -x \"$N/libproot.so\" ]; then\n")
                .append("  echo 'proot が見つかりません。Bionic Runner のコマンドプロンプトから実行してください' >&2\n")
                .append("  exit 126\n")
                .append("fi\n")
                // proot は、自分の小さなローダを lib/ から使う (作業領域に書き出すと実行できないため)
                .append("export PROOT_LOADER=\"$N/libproot-loader.so\"\n")
                .append("[ -f \"$N/libproot-loader32.so\" ] && export PROOT_LOADER_32=\"$N/libproot-loader32.so\"\n")
                .append("export PROOT_TMP_DIR=\"${PROOT_TMP_DIR:-${TMPDIR:-")
                .append(c.getCacheDir().getAbsolutePath()).append("}}\"\n")
                .append("mkdir -p \"$PROOT_TMP_DIR\" 2>/dev/null\n")
                // /root・/opt の補助 (LD_PRELOAD) は bionic 用。中のプログラム (musl など) には読めないので外す
                .append("unset LD_PRELOAD\n");
        if (m == Mode.STATIC) {
            sb.append("exec \"$N/libproot.so\" --kill-on-exit -w \"$PWD\" ").append(real).append(" \"$@\"\n");
            return sb.toString();
        }
        String var = m == Mode.AMD64 ? "BR_AMD64" : "BR_LINUX";
        File rootfs = m == Mode.AMD64 ? Amd64.rootfs(c) : Linux.rootfs(c);
        sb.append("R=\"${").append(var).append(":-").append(rootfs.getAbsolutePath()).append("}\"\n")
                .append("if [ ! -e \"$R/bin/busybox\" ]; then\n")
                .append("  echo '").append(m == Mode.AMD64
                        ? "このプログラムには amd64 の Linux 環境が要ります (x11 addons から入れてください)"
                        : "このプログラムには Linux 環境が要ります (x11 と打つか、デスクトップの「X11」で準備してください)")
                .append("' >&2\n  exit 126\nfi\n");
        String q = "";
        if (m == Mode.AMD64) {
            sb.append("if [ -z \"$BR_AMD64_Q\" ] || [ ! -f \"${BR_AMD64_Q##* }\" ]; then\n")
                    .append("  echo 'x86_64 用の QEMU が入っていません。x11 addons の「CPU エミュレータ」から入れてください' >&2\n")
                    .append("  exit 126\nfi\n")
                    .append("export LD_LIBRARY_PATH=\"$BR_QEMU_LIB\"\n")
                    .append("[ -n \"$BR_AMD64_TMP\" ] && export PROOT_TMP_DIR=\"$BR_AMD64_TMP\" && mkdir -p \"$BR_AMD64_TMP\" 2>/dev/null\n");
            q = "-q \"$BR_AMD64_Q\" ";
        }
        // 端末の場所 (/data・/storage・/system) をそのまま見せるので、本体も今いるフォルダも同じ場所で使える
        sb.append("exec \"$N/libproot.so\" ").append(q).append("--kill-on-exit --link2symlink -r \"$R\"")
                .append(" -b /dev -b /proc -b /sys -b /proc/self/fd:/dev/fd")
                .append(" -b /data -b /storage -b /system")
                .append(" ${BR_LINUX_SD:+-b \"$BR_LINUX_SD:/sdcard\"}")
                .append(" -w \"$PWD\" ").append(real).append(" \"$@\"\n");
        return sb.toString();
    }

    /** シェルに渡す 1 行 (起動スクリプトを使わずに動かすとき。前に登録した静的リンクの ELF など) */
    static String command(Context c, Mode m, File real) {
        return "/system/bin/sh -c " + MainActivity.sq(launchLines(c, m, real)) + " sh";
    }
}
