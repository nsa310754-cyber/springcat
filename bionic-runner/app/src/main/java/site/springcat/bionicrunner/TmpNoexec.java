package site.springcat.bionicrunner;

import android.content.Context;
import android.os.Looper;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * 設定 →「/tmp を実行禁止にする (noexec)」。
 *
 * オンのとき、Linux 環境 (linux・amd64) の /tmp を、中のファイルを実行できない場所にする。
 * - root があるとき: /tmp (rootfs/tmp) に、noexec・nosuid・nodev を付けた tmpfs (メモリ上のフォルダ) を
 *   このアプリのマウント名前空間の中にマウントする。Linux の
 *   「mount -o remount,noexec,nosuid,nodev /tmp」と同じで、カーネルが実行を止める (proot・QEMU も通れない)。
 *   端末に本物の /tmp があれば、それも同じ指定でマウントし直す。
 * - root が無いとき・マウントできなかったとき: 実行禁止にできないので、/tmp そのものを使えなくする
 *   (/tmp を /dev/null に差し替える。中のプログラムの一時ファイルは /var/tmp を使う)。
 *   必ずどちらかになる (実行できる /tmp のまま動くことは無い)。
 * 「権限の制限」を外したほかのアプリも、/tmp の中のファイルの実行と、/tmp のマウントのし直しはできない
 * (WorkspaceControlProvider で断る)。この設定は設定の画面からしか変えられない。
 */
final class TmpNoexec {

    private TmpNoexec() {
    }

    /** この起動 (プロセス) で、もう root でのマウントを試したか (断られたときに何度も su を出さない) */
    private static volatile boolean tried;

    static boolean on(Context c) {
        return c.getSharedPreferences("settings", Context.MODE_PRIVATE).getBoolean("tmpNoexec", false);
    }

    static void set(Context c, boolean on) {
        c.getSharedPreferences("settings", Context.MODE_PRIVATE).edit().putBoolean("tmpNoexec", on).apply();
        tried = false;
    }

    /** 対象の /tmp (Linux 環境の rootfs/tmp)。環境が入っていないものは除く */
    static List<File> dirs(Context c) {
        List<File> out = new ArrayList<>();
        for (File root : new File[]{Linux.rootfs(c), Amd64.rootfs(c)}) {
            if (!new File(root, "bin").exists()) continue;
            File t = new File(root, "tmp");
            t.mkdirs();
            out.add(canonical(t));
        }
        return out;
    }

    static File canonical(File f) {
        try {
            return f.getCanonicalFile();
        } catch (IOException e) {
            return f.getAbsoluteFile();
        }
    }

    /** /proc/self/mounts の、その場所の行 (無ければ null) */
    static String mountLine(File dir) {
        String want = " " + dir.getPath() + " ";
        String found = null;
        for (String line : mounts().split("\n")) {
            if (line.contains(want)) found = line; // 重ねてマウントしていれば最後のものが効く
        }
        return found;
    }

    static String mounts() {
        try {
            return new String(java.nio.file.Files.readAllBytes(new File("/proc/self/mounts").toPath()),
                    StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }

    /** その /tmp が noexec・nosuid・nodev の tmpfs になっているか */
    static boolean mounted(File dir) {
        String l = mountLine(canonical(dir));
        if (l == null) return false;
        String[] f = l.split(" ");
        if (f.length < 4 || !f[2].equals("tmpfs")) return false;
        List<String> opts = Arrays.asList(f[3].split(","));
        return opts.contains("noexec") && opts.contains("nosuid") && opts.contains("nodev");
    }

    /**
     * proot に足す引数。オンで、実行禁止の tmpfs になっていなければ、/tmp を使えなくする
     * (/dev/null に差し替える)。オフか、実行禁止になっていれば何も足さない
     */
    static List<String> prootArgs(Context c, File rootfs) {
        if (!on(c)) return new ArrayList<>();
        File t = new File(rootfs, "tmp");
        if (Looper.myLooper() != Looper.getMainLooper()) ensure(c);
        if (mounted(t)) return new ArrayList<>();
        return new ArrayList<>(Arrays.asList("-b", "/dev/null:/tmp"));
    }

    /** 中のプログラムに渡す TMPDIR (/tmp が使えないときは /var/tmp) */
    static String tmpdir(Context c, File rootfs) {
        return !on(c) || mounted(new File(rootfs, "tmp")) ? "/tmp" : "/var/tmp";
    }

    /**
     * オンなら、root で実行禁止の tmpfs をマウントする (済んでいれば何もしない)。
     * su を使うので UI のスレッドから呼ばないこと。結果の説明 (できなかった理由) を返す。null はできた・オフ
     */
    static synchronized String ensure(Context c) {
        if (!on(c)) return null;
        List<File> ds = dirs(c);
        List<String> todo = new ArrayList<>();
        for (File d : ds) if (!mounted(d)) todo.add(d.getPath());
        // 端末に本物の /tmp があれば、それも noexec にし直す (ふつうの Android には無い)
        boolean realTmp = false;
        for (String line : mounts().split("\n")) {
            String[] f = line.split(" ");
            if (f.length > 3 && f[1].equals("/tmp") && !("," + f[3] + ",").contains(",noexec,")) realTmp = true;
        }
        if (todo.isEmpty() && (tried || !realTmp)) return null;
        if (Looper.myLooper() == Looper.getMainLooper()) return "まだ設定していません";
        if (tried) return todo.isEmpty() ? null : "root でマウントできませんでした";
        tried = true;
        RootCheck.Result r = RootCheck.last();
        if (r == null) r = RootCheck.check();
        if (r.state != RootCheck.State.GRANTED) {
            return todo.isEmpty() ? null : "root が無いので、実行禁止にできません。/tmp は使えなくなります";
        }
        String out = runScript(c, "mount", todo);
        for (File d : ds) {
            if (!mounted(d)) return "マウントできませんでした (/tmp は使えなくなります): " + out.trim();
        }
        return null;
    }

    /** オフにしたとき: マウントした tmpfs を外す (root があれば)。UI のスレッドから呼ばないこと */
    static void release(Context c) {
        List<String> todo = new ArrayList<>();
        for (File d : dirs(c)) if (mounted(d)) todo.add(d.getPath());
        if (todo.isEmpty()) return;
        runScript(c, "umount", todo);
    }

    private static String runScript(Context c, String mode, List<String> dirs) {
        File script = script(c);
        if (script == null) return "準備に失敗しました";
        List<String> cmd = new ArrayList<>(Arrays.asList("/system/bin/sh", script.getPath(), mode,
                String.valueOf(android.os.Process.myUid()), String.valueOf(android.os.Process.myPid()),
                new File(Tools.dir(c), "busybox").getPath()));
        cmd.addAll(dirs);
        StringBuilder line = new StringBuilder();
        for (String a : cmd) line.append(RootSession.sq(a)).append(' ');
        return KvmCheck.run(Arrays.asList(RootCheck.su(), "-c", line.toString()), null, 30, null);
    }

    /**
     * root で動かす、マウントの手順。引数: mount か umount・アプリの利用者番号・アプリのプロセス番号
     * (その名前空間に入る)・busybox の場所・対象のフォルダ…
     * アプリのマウント名前空間に入ってマウントする (アプリ自身と、アプリが起動するプログラムに効く)
     */
    static File script(Context c) {
        File f = new File(Tools.dir(c), "br-tmpnoexec.sh");
        String s = "# Bionic Runner: /tmp を実行禁止 (noexec・nosuid・nodev) の tmpfs にする (root で動く)\n"
                + "mode=$1; uid=$2; pid=$3; bb=$4; shift 4\n"
                + "ns() { if nsenter -t \"$pid\" -m -- true 2>/dev/null; then nsenter -t \"$pid\" -m -- \"$@\";"
                + " else \"$bb\" nsenter -t \"$pid\" -m -- \"$@\"; fi; }\n"
                + "rc=0\n"
                + "for d in \"$@\"; do\n"
                + "  case \"$d\" in /data/*/tmp) ;; *) echo \"対象外: $d\"; rc=1; continue ;; esac\n"
                + "  if [ \"$mode\" = umount ]; then ns umount \"$d\" || rc=1; continue; fi\n"
                // アプリのファイルと同じ SELinux のラベルを付ける (付けないとアプリが読み書きできない)
                + "  ctx=$(ns ls -Zd \"$d\" 2>/dev/null | \"$bb\" awk '{print $1}')\n"
                + "  o=\"noexec,nosuid,nodev,mode=1777,size=25%,uid=$uid,gid=$uid\"\n"
                + "  case \"$ctx\" in u:object_r:*) o=\"$o,context=\\\"$ctx\\\"\" ;; esac\n"
                + "  ns mount -t tmpfs -o \"$o\" tmpfs \"$d\" || { echo \"マウントに失敗: $d\"; rc=1; }\n"
                + "done\n"
                // 端末に本物の /tmp (別にマウントされたもの) があれば、それも実行禁止にする
                + "if [ \"$mode\" = mount ] && grep -q ' /tmp ' /proc/1/mounts 2>/dev/null; then\n"
                + "  if nsenter -t 1 -m -- true 2>/dev/null; then nsenter -t 1 -m -- mount -o remount,noexec,nosuid,nodev /tmp;"
                + " else \"$bb\" nsenter -t 1 -m -- mount -o remount,noexec,nosuid,nodev /tmp; fi\n"
                + "fi\n"
                + "exit $rc\n";
        try {
            Tools.dir(c).mkdirs();
            Glibc.writeText(f, s);
            f.setReadable(true, false);
            return f;
        } catch (IOException e) {
            return null;
        }
    }

    /** f が /tmp (端末の /tmp か、Linux 環境の /tmp) の中か */
    static boolean inTmp(Context c, File f) {
        String p = canonical(f).getPath();
        for (File r : new File[]{new File("/tmp"), canonical(new File(Linux.rootfs(c), "tmp")),
                canonical(new File(Amd64.rootfs(c), "tmp"))}) {
            String b = r.getPath();
            if (p.equals(b) || p.startsWith(b + "/")) return true;
        }
        return false;
    }

    /**
     * ほかのアプリのコマンドが /tmp のマウントを変えようとしているか (mount・umount と tmp の両方を含む)。
     * 文字で見るだけなので、root を持つ相手が本気で隠せばすり抜けられる (できるだけ止める、の位置づけ)
     */
    static boolean touchesTmpMount(String cmd) {
        String s = cmd.toLowerCase(java.util.Locale.ROOT);
        return s.contains("tmp") && java.util.regex.Pattern.compile("(^|[^a-z0-9_])u?mount([^a-z0-9_]|$)")
                .matcher(s).find();
    }

    /** いまの状態の説明 (設定の画面用)。grep ' /tmp ' /proc/mounts にあたる行も出す */
    static String status(Context c) {
        StringBuilder sb = new StringBuilder();
        if (!on(c)) sb.append("オフ: /tmp はふつうに使えます\n");
        List<File> ds = dirs(c);
        if (ds.isEmpty()) sb.append("Linux 環境はまだ入っていません (入れたあとに効きます)\n");
        for (File d : ds) {
            String l = mountLine(d);
            String name = "linux-amd64".equals(d.getParentFile().getParentFile().getName()) ? "amd64" : "linux";
            if (!on(c)) continue;
            if (mounted(d)) {
                sb.append("✓ ").append(name).append(" の /tmp: 実行禁止 (noexec・nosuid・nodev)\n   ")
                        .append(l.replace(" " + d.getPath() + " ", " /tmp ")).append('\n');
            } else {
                sb.append("✕ ").append(name).append(" の /tmp: 実行禁止にできていないので、使えなくしています")
                        .append(" (一時ファイルは /var/tmp)\n");
            }
        }
        // 端末そのものの /tmp (ふつうの Android には無い)
        String real = null;
        for (String line : mounts().split("\n")) if (line.contains(" /tmp ")) real = line;
        sb.append("grep ' /tmp ' /proc/mounts: ").append(real == null ? "(この端末に /tmp はありません)" : real);
        return sb.toString().trim();
    }
}
