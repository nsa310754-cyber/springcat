package site.springcat.bionicrunner;

import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;

/**
 * root で、端末のふつうのアプリ (Android のアプリ) もタスク マネージャーから扱う:
 *   - 動いているアプリの一覧・切り替え・タスクの終了 (am force-stop)
 *   - 「止めない」: □ で裏に回したり、画面を消したり (スリープ) しても、Android がそのアプリを止めないようにする
 *
 * Android がアプリを止める仕組みは 3 つあり、「止めない」はそれぞれを外す:
 *   1. 裏に回ったアプリの一時停止 (キャッシュされたアプリのフリーザー): root の見張りが、そのアプリの
 *      プロセスの一時停止 (cgroup.freeze) を 10 秒ごとに解く (見張りは 1 つだけ。このアプリが終わっても動き続け、
 *      「止めない」のアプリが無くなると終わる。端末を再起動したあとは、このアプリを開いたときに動き出す)
 *   2. スリープ中の省電力 (Doze): 省電力の対象から外す (deviceidle whitelist)
 *   3. 裏での実行の制限 (バッテリーの最適化・アプリの待機バケット): 制限なしにする (appops・standby bucket)
 *
 * できないこと: アプリが自分で止まるもの (ゲームや動画のアプリは、見えなくなると自分で一時停止することが多い) と、
 * メモリが足りなくなったときに Android がアプリを終わらせること。
 */
final class AppKeeper {

    private static Process loop;

    private AppKeeper() {
    }

    /** 「止めない」にしたアプリの一覧を書いておくファイル */
    private static File listFile(Context c) {
        return new File(c.getFilesDir(), "keep-apps.txt");
    }

    static boolean validPackage(String p) {
        return p != null && p.matches("[A-Za-z][A-Za-z0-9_]*(\\.[A-Za-z0-9_]+)+");
    }

    static synchronized Set<String> kept(Context c) {
        Set<String> out = new LinkedHashSet<>();
        File f = listFile(c);
        if (!f.isFile()) return out;
        try (InputStream in = new FileInputStream(f)) {
            for (String line : new String(Icons.readAll(in), StandardCharsets.UTF_8).split("\n")) {
                String p = line.trim();
                if (validPackage(p)) out.add(p);
            }
        } catch (IOException ignored) {
            // 無し
        }
        return out;
    }

    private static synchronized void save(Context c, Set<String> s) throws IOException {
        StringBuilder sb = new StringBuilder();
        for (String p : s) sb.append(p).append('\n');
        Glibc.writeText(listFile(c), sb.toString());
        listFile(c).setReadable(true, false);
    }

    /** root でコマンドを動かす。出力を返す */
    private static String su(String cmd, int timeoutSec) {
        return KvmCheck.run(Arrays.asList(RootCheck.su(), "-c", cmd), null, timeoutSec, null);
    }

    /**
     * 動いているアプリ (ホーム画面に出るもの) の、パッケージ名 → 表示名。root が無ければ null。
     * このアプリ自身は除く
     */
    static Map<String, String> running(Context c) {
        int[] code = {0};
        String ps = KvmCheck.run(Arrays.asList(RootCheck.su(), "-c", "ps -A -o NAME"), null, 20, code);
        if (code[0] != 0) return null;
        Set<String> names = new LinkedHashSet<>();
        for (String line : ps.split("\n")) {
            String n = line.trim();
            int colon = n.indexOf(':');
            names.add(colon > 0 ? n.substring(0, colon) : n);
        }
        PackageManager pm = c.getPackageManager();
        List<ResolveInfo> apps = pm.queryIntentActivities(
                new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER), 0);
        Map<String, String> out = new TreeMap<>();
        for (ResolveInfo r : apps) {
            String p = r.activityInfo.packageName;
            if (p.equals(c.getPackageName()) || !names.contains(p)) continue;
            out.put(p, String.valueOf(r.loadLabel(pm)));
        }
        return out;
    }

    /** アプリを前に出す */
    static boolean open(Context c, String pkg) {
        Intent i = c.getPackageManager().getLaunchIntentForPackage(pkg);
        if (i == null) return false;
        c.startActivity(i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        return true;
    }

    /** タスクの終了 (強制停止)。「止めない」にしていても止める (一覧には残る) */
    static void forceStop(String pkg) {
        if (!validPackage(pkg)) return;
        su("am force-stop " + pkg, 20);
    }

    /** 「止めない」の切り替え。結果の説明を返す */
    static String setKept(Context c, String pkg, boolean keep) throws IOException {
        if (!validPackage(pkg)) throw new IOException("パッケージ名が正しくありません");
        if (keep && PowerSave.on(c)) throw new IOException("バッテリー最適化モードでは「止めない」にできません");
        String cmd = keep
                ? "cmd deviceidle whitelist +" + pkg + " >/dev/null 2>&1; "
                + "cmd appops set " + pkg + " RUN_IN_BACKGROUND allow 2>/dev/null; "
                + "cmd appops set " + pkg + " RUN_ANY_IN_BACKGROUND allow 2>/dev/null; "
                + "am set-standby-bucket " + pkg + " active 2>/dev/null; "
                + "am unfreeze --sticky " + pkg + " >/dev/null 2>&1; echo ok"
                : "cmd deviceidle whitelist -" + pkg + " >/dev/null 2>&1; "
                + "cmd appops set " + pkg + " RUN_ANY_IN_BACKGROUND default 2>/dev/null; "
                + "cmd appops set " + pkg + " RUN_IN_BACKGROUND default 2>/dev/null; echo ok";
        String out = su(cmd, 60);
        if (!out.contains("ok")) throw new IOException("root で設定できませんでした: " + out.trim());
        Set<String> s = kept(c);
        if (keep) s.add(pkg);
        else s.remove(pkg);
        save(c, s);
        ensureLoop(c);
        return keep ? "止めないようにしました" : "元に戻しました (Android が裏で止められるようになります)";
    }

    /**
     * 「止めない」のアプリがあれば、root の見張りを動かす。10 秒ごとに、そのアプリのプロセスの一時停止を解く。
     * 見張りは root のプロセスなので、このアプリが裏で一時停止されても動き続け、このアプリが終わったら終わる
     */
    static synchronized void ensureLoop(Context c) {
        if (PowerSave.on(c)) {
            // バッテリー最適化モード: 見張りは動かさない
            stopLoop(c);
            return;
        }
        if (kept(c).isEmpty()) {
            if (loop != null) loop.destroy();
            loop = null;
            return;
        }
        if (alive(loop)) return;
        String list = KvmCheck.q(listFile(c).getAbsolutePath());
        String pid = KvmCheck.q(new File(c.getFilesDir(), "keep-apps.pid").getAbsolutePath());
        // 見張りは 1 つだけ (もう動いていれば何もしない)。このアプリが Android に終わらされても動き続け、
        // 「止めない」のアプリが無くなったら (アプリを消したときも) 終わる
        String script = "L=" + list + "; P=" + pid + "; "
                + "if [ -f \"$P\" ] && kill -0 \"$(cat \"$P\")\" 2>/dev/null; then exit 0; fi; echo $$ > \"$P\"; "
                + "while [ -s \"$L\" ]; do "
                + "while read -r p; do "
                + "case \"$p\" in ''|*[!A-Za-z0-9_.]*) continue ;; esac; "
                + "for i in $(pgrep -f \"^$p\"); do "
                + "for f in /sys/fs/cgroup/uid_*/pid_$i/cgroup.freeze; do "
                + "[ -f \"$f\" ] && [ \"$(cat \"$f\")\" != 0 ] && echo 0 > \"$f\"; "
                + "done; done; "
                + "done < \"$L\"; "
                + "sleep 10; done";
        try {
            Process p = new ProcessBuilder(RootCheck.su(), "-c", script).redirectErrorStream(true).start();
            p.getOutputStream().close();
            final InputStream in = p.getInputStream();
            new Thread(() -> {
                byte[] b = new byte[1024];
                try {
                    while (in.read(b) > 0) {
                        // 読み捨てる (詰まらないように)
                    }
                } catch (IOException ignored) {
                    // 終わった
                }
            }, "app-keeper").start();
            loop = p;
        } catch (IOException ignored) {
            // root が無い
        }
    }

    /** 見張りを止める (このアプリが前に始めたものも、pid のファイルから見つけて止める)。UI スレッド以外で呼ぶ */
    static synchronized void stopLoop(Context c) {
        if (loop != null) loop.destroy();
        loop = null;
        File pid = new File(c.getFilesDir(), "keep-apps.pid");
        if (!pid.isFile()) return;
        String p = KvmCheck.q(pid.getAbsolutePath());
        su("if [ -f " + p + " ]; then kill \"$(cat " + p + ")\" 2>/dev/null; rm -f " + p + "; fi; echo ok", 20);
    }

    static synchronized boolean loopRunning() {
        return alive(loop);
    }

    private static boolean alive(Process p) {
        if (p == null) return false;
        try {
            p.exitValue();
            return false;
        } catch (IllegalThreadStateException e) {
            return true;
        }
    }

    // ------------------------------------------------------------------ 全体の設定

    /** Android 全体の「キャッシュされたアプリの実行を停止」(開発者向けオプションと同じ設定) が切れているか */
    static boolean freezerDisabled(Context c) {
        String v = android.provider.Settings.Global.getString(c.getContentResolver(), "cached_apps_freezer");
        return "disabled".equals(v);
    }

    /** 全体の一時停止を切る・戻す。反映には端末の再起動が要る */
    static boolean setFreezerDisabled(boolean disabled) {
        String out = su("settings put global cached_apps_freezer " + (disabled ? "disabled" : "enabled") + " && echo ok", 30);
        return out.contains("ok");
    }

    static List<String> keptList(Context c) {
        return new ArrayList<>(kept(c));
    }
}
