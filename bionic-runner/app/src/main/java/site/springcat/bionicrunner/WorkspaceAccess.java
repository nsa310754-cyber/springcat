package site.springcat.bionicrunner;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Build;
import android.provider.DocumentsContract;
import android.provider.Settings;

import java.io.File;
import java.io.FileWriter;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TreeMap;

/**
 * 作業領域へのアクセス許可 (Magisk の「スーパーユーザー」のような、アプリごとの許可)。
 *
 * ほかのアプリ (アプリ A) が、このアプリの作業領域 (files/home) のファイルを読み書きするときに、
 * アプリごとに「読み書き」「読み取りだけ」「拒否」を決める。初めてのアプリには確認の画面を出す
 * (Magisk のように、決めないまま 20 秒たつと拒否)。決めたことは覚え、設定から変えられる。
 *
 * - 見せるのは files/home の中だけ。名前が「.」で始まるもの (シェルの設定ファイルなど) は、ほかのアプリには
 *   見せず、読み書きもさせない (root のシェルで動くものを書き換えられないように)
 * - Android の「ファイル」アプリ (DocumentsUI) は、利用者が自分で操作しているので許可の対象にしない
 * - だれが・いつ・何をしたかを記録する (最新 300 件。files の中で、ほかのアプリからは見えない)
 */
final class WorkspaceAccess {

    static final String AUTHORITY = "site.springcat.bionicrunner.workspace";
    static final String ROOT = "home";
    /** ほかのアプリが確認の画面を出して、許可をもらうための Intent の action */
    static final String ACTION_REQUEST = "site.springcat.bionicrunner.action.REQUEST_WORKSPACE";
    /** ACTION_REQUEST に付ける: true なら読み取りだけを求める */
    static final String EXTRA_READ_ONLY = "site.springcat.bionicrunner.extra.READ_ONLY";

    static final String RW = "rw", READ = "r", DENY = "no";

    private static final String PREFS = "workspace-access";
    private static final String CHANNEL = "workspace-access";
    /** 確認の画面で決めるのを待つ時間 */
    static final int ASK_SECONDS = 20;

    private WorkspaceAccess() {
    }

    static File home(Context c) {
        return new File(c.getFilesDir(), ROOT);
    }

    static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    /** ほかのアプリからのアクセスを受け付けるか (切なら、だれにも見せない) */
    static boolean enabled(Context c) {
        return prefs(c).getBoolean("on", true);
    }

    static void setEnabled(Context c, boolean on) {
        prefs(c).edit().putBoolean("on", on).apply();
        c.getContentResolver().notifyChange(DocumentsContract.buildRootsUri(AUTHORITY), null);
    }

    /** ツリー全体の URI (許可したアプリに渡す) */
    static Uri treeUri() {
        return DocumentsContract.buildTreeDocumentUri(AUTHORITY, ROOT + ":");
    }

    // ------------------------------------------------------------------ 許可

    /** 一時的な許可 (「10 分だけ」)。パッケージ名 → {期限, 種類} */
    private static final Map<String, Object[]> temporary = new HashMap<>();

    /** pkg に決めてあるもの (RW / READ / DENY)。決めていなければ null */
    static String grant(Context c, String pkg) {
        synchronized (temporary) {
            Object[] t = temporary.get(pkg);
            if (t != null) {
                if ((Long) t[0] > System.currentTimeMillis()) return (String) t[1];
                temporary.remove(pkg);
            }
        }
        return prefs(c).getString("app." + pkg, null);
    }

    /** 決める。minutes が 0 ならずっと、それ以外はその分だけ (覚えない) */
    static void setGrant(Context c, String pkg, String what, int minutes) {
        if (minutes > 0) {
            synchronized (temporary) {
                temporary.put(pkg, new Object[]{System.currentTimeMillis() + minutes * 60000L, what});
            }
        } else {
            synchronized (temporary) {
                temporary.remove(pkg);
            }
            SharedPreferences.Editor e = prefs(c).edit().putString("app." + pkg, what);
            if (!RW.equals(what)) e.remove("full." + pkg); // 読み書きでなくなったら、制限も戻す
            e.apply();
        }
        log(c, pkg, "許可の変更", what.equals(RW) ? "読み書き" : what.equals(READ) ? "読み取りだけ" : "拒否",
                minutes > 0 ? minutes + " 分だけ" : "ずっと");
    }

    // ------------------------------------------------------------------ 権限の制限 (設定からだけ外せる)

    /**
     * 権限の制限を外しているか (制限なし)。外すと、そのアプリは作業領域の外 (端末のファイル全体・隠しファイル) にも
     * 触れ、コマンド・実行ファイルの実行や、アプリのアンインストールもできる (root があれば root で)。
     * 確認の画面からは決して外さず、設定の画面で利用者が確かめたときだけ外す
     */
    static boolean unrestricted(Context c, String pkg) {
        return enabled(c) && RW.equals(grant(c, pkg)) && prefs(c).getBoolean("full." + pkg, false);
    }

    /** 設定の画面からだけ呼ぶ */
    static void setUnrestricted(Context c, String pkg, boolean full) {
        if (full) {
            // 制限なしは読み書きの許可 (ずっと) が前提
            prefs(c).edit().putString("app." + pkg, RW).putBoolean("full." + pkg, true).apply();
        } else {
            prefs(c).edit().remove("full." + pkg).apply();
        }
        log(c, pkg, "権限の制限", full ? "外しました (制限なし)" : "戻しました", "設定から");
        // 「端末全体」をファイルの画面に出す・消す
        c.getContentResolver().notifyChange(DocumentsContract.buildRootsUri(AUTHORITY), null);
    }

    /** 制限なしの全体のツリーの URI */
    static Uri fullTreeUri() {
        return DocumentsContract.buildTreeDocumentUri(AUTHORITY, FULL_ROOT + ":/");
    }

    static final String FULL_ROOT = "all";

    /** 決めたことを消す (次に使うときにまた聞く) */
    static void forget(Context c, String pkg) {
        synchronized (temporary) {
            temporary.remove(pkg);
        }
        prefs(c).edit().remove("app." + pkg).remove("full." + pkg).apply();
        log(c, pkg, "許可の変更", "消しました", "");
    }

    /** 決めてあるアプリの一覧 (パッケージ名 → 種類) */
    static Map<String, String> grants(Context c) {
        Map<String, String> out = new TreeMap<>();
        for (Map.Entry<String, ?> e : prefs(c).getAll().entrySet()) {
            if (e.getKey().startsWith("app.") && e.getValue() instanceof String) {
                out.put(e.getKey().substring(4), (String) e.getValue());
            }
        }
        synchronized (temporary) {
            for (Map.Entry<String, Object[]> e : temporary.entrySet()) {
                if ((Long) e.getValue()[0] > System.currentTimeMillis()) out.put(e.getKey(), (String) e.getValue()[1]);
            }
        }
        return out;
    }

    static boolean allows(String grant, boolean write) {
        if (grant == null) return false;
        return grant.equals(RW) || (!write && grant.equals(READ));
    }

    // ------------------------------------------------------------------ 確認の画面を待つ

    /** 確認の画面の答え。null なら まだ */
    private static final Map<String, String> answers = new HashMap<>();
    /** いま確認の画面を出しているアプリ */
    private static final java.util.Set<String> asking = new java.util.HashSet<>();
    /** 答えなかった時刻 */
    private static final Map<String, Long> lastUnanswered = new HashMap<>();

    /** 確認の画面が答えたときに呼ぶ */
    static void answered(String pkg, String what) {
        synchronized (answers) {
            asking.remove(pkg);
            answers.put(pkg, what);
            answers.notifyAll();
        }
    }

    /**
     * pkg に聞く。ほかのアプリの上に画面を出せる (「ほかのアプリの上に重ねて表示」の許可がある) ときは
     * 確認の画面を出して答えを待つ。出せないときは通知で知らせ、今回は拒否する
     */
    static String ask(Context c, String pkg, boolean write) {
        Intent i = new Intent(c, WorkspaceGrantActivity.class)
                .putExtra(WorkspaceGrantActivity.EXTRA_PACKAGE, pkg)
                .putExtra(WorkspaceGrantActivity.EXTRA_WRITE, write)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_MULTIPLE_TASK);
        boolean canShow = Build.VERSION.SDK_INT < 23 || Settings.canDrawOverlays(c);
        if (!canShow) {
            notifyRequest(c, pkg, write, i);
            return null;
        }
        boolean show;
        synchronized (answers) {
            // 答えなかったアプリには、しばらく聞き直さない (確認の画面が続けて出ないように)
            Long last = lastUnanswered.get(pkg);
            if (last != null && System.currentTimeMillis() - last < 60000) return null;
            // すでに聞いている最中なら、同じ答えを待つ
            show = asking.add(pkg);
            if (show) answers.remove(pkg);
        }
        if (show) {
            try {
                c.startActivity(i);
            } catch (RuntimeException e) {
                synchronized (answers) {
                    asking.remove(pkg);
                }
                notifyRequest(c, pkg, write, i);
                return null;
            }
        }
        long until = System.currentTimeMillis() + (ASK_SECONDS + 5) * 1000L;
        synchronized (answers) {
            while (!answers.containsKey(pkg)) {
                long left = until - System.currentTimeMillis();
                if (left <= 0) {
                    asking.remove(pkg);
                    lastUnanswered.put(pkg, System.currentTimeMillis());
                    return null;
                }
                try {
                    answers.wait(left);
                } catch (InterruptedException e) {
                    return null;
                }
            }
            // 同じ答えを待っているほかの呼び出しも読めるように、すぐには消さない
            String a = answers.get(pkg);
            if (a == null) lastUnanswered.put(pkg, System.currentTimeMillis());
            return a;
        }
    }

    private static void notifyRequest(Context c, String pkg, boolean write, Intent open) {
        if (Build.VERSION.SDK_INT >= 26) {
            NotificationManager nm = (NotificationManager) c.getSystemService(Context.NOTIFICATION_SERVICE);
            NotificationChannel ch = new NotificationChannel(CHANNEL, "作業領域へのアクセスの確認",
                    NotificationManager.IMPORTANCE_HIGH);
            ch.setDescription("ほかのアプリが作業領域を使おうとしたときに知らせます");
            nm.createNotificationChannel(ch);
        }
        NotificationManager nm = (NotificationManager) c.getSystemService(Context.NOTIFICATION_SERVICE);
        PendingIntent pi = PendingIntent.getActivity(c, pkg.hashCode(), open,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        String label = label(c, pkg);
        Notification.Builder b = Build.VERSION.SDK_INT >= 26
                ? new Notification.Builder(c, CHANNEL) : new Notification.Builder(c);
        b.setSmallIcon(R.drawable.ic_launcher)
                .setContentTitle(label + " が作業領域を使おうとしています")
                .setContentText("今回は拒否しました。押して許可するか決めてください (" + (write ? "読み書き" : "読み取り") + ")")
                .setContentIntent(pi).setAutoCancel(true);
        try {
            nm.notify(4000 + Math.abs(pkg.hashCode() % 1000), b.build());
        } catch (RuntimeException ignored) {
            // 通知を出せない
        }
    }

    static String label(Context c, String pkg) {
        try {
            return String.valueOf(c.getPackageManager().getApplicationInfo(pkg, 0).loadLabel(c.getPackageManager()));
        } catch (Exception e) {
            return pkg;
        }
    }

    // ------------------------------------------------------------------ 記録

    private static File logFile(Context c) {
        return new File(c.getFilesDir(), "workspace-access.log");
    }

    static synchronized void log(Context c, String pkg, String op, String path, String result) {
        File f = logFile(c);
        String line = String.format(Locale.JAPAN, "%tm/%<td %<tH:%<tM:%<tS\t%s\t%s\t%s\t%s%n",
                System.currentTimeMillis(), pkg, op, path.replace('\t', ' ').replace('\n', ' '), result);
        try {
            if (f.length() > 256 * 1024) trim(f);
            try (FileWriter w = new FileWriter(f, true)) {
                w.write(line);
            }
        } catch (IOException ignored) {
            // 記録できなくても続ける
        }
    }

    private static void trim(File f) throws IOException {
        List<String[]> all = log(f, 300);
        try (FileWriter w = new FileWriter(f, false)) {
            for (int i = all.size() - 1; i >= 0; i--) w.write(String.join("\t", all.get(i)) + "\n");
        }
    }

    /** 新しい順に max 件 ({時刻, パッケージ, 操作, 場所, 結果}) */
    static synchronized List<String[]> log(Context c, int max) {
        try {
            return log(logFile(c), max);
        } catch (IOException e) {
            return new ArrayList<>();
        }
    }

    private static List<String[]> log(File f, int max) throws IOException {
        List<String[]> out = new ArrayList<>();
        if (!f.isFile()) return out;
        try (RandomAccessFile r = new RandomAccessFile(f, "r")) {
            long len = r.length();
            long from = Math.max(0, len - 128 * 1024);
            r.seek(from);
            byte[] b = new byte[(int) (len - from)];
            r.readFully(b);
            String[] lines = new String(b, StandardCharsets.UTF_8).split("\n");
            for (int i = lines.length - 1; i >= 0 && out.size() < max; i--) {
                String[] p = lines[i].split("\t", -1);
                if (p.length == 5) out.add(p);
            }
        }
        return out;
    }

    static void clearLog(Context c) {
        logFile(c).delete();
    }
}
