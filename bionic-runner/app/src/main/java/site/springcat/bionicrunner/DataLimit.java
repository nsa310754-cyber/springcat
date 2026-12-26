package site.springcat.bionicrunner;

import android.app.AlarmManager;
import android.app.AppOpsManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.usage.NetworkStats;
import android.app.usage.NetworkStatsManager;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.ConnectivityManager;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Process;

import java.util.Arrays;
import java.util.Calendar;
import java.util.HashSet;
import java.util.Locale;
import java.util.Set;
import java.util.TreeSet;

/**
 * 通信量の制限。SIM のデータ通信と Wi-Fi それぞれに「1 か月に何 GB まで」「1 日に何 GB まで」を決め、
 * 超えたら root でその通信を止める。例外にしたアプリの通信は数えず、止めたあとも使えるようにする。
 *
 * - 使った量は Android の記録 (NetworkStatsManager。「使用状況へのアクセス」の許可が要る) から読む。
 *   root があれば、読む前に Android に記録を最新にさせる (dumpsys netstats --poll)
 * - 止め方: 例外のアプリが無ければ、その通信そのものをオフにする (svc data disable / svc wifi disable)。
 *   例外のアプリがあれば、その通信の出口 (rmnet・wlan など) で、例外のアプリ以外の通信をファイアウォール
 *   (iptables) で止める (例外のアプリは通信を続けられる)
 * - このアプリが止めたものだけを、期間 (日・月) が変わったら元に戻す
 * - 5 分ごとに確かめる (上限の 9 割を超えたら 1 分ごと。Android の省電力中はもっと間が空くことがある)
 * - 何を通信したか (中身・行き先) は見ない・残さない。量だけを読む
 */
final class DataLimit {

    enum Net {
        SIM("SIM のデータ通信", "sim", ConnectivityManager.TYPE_MOBILE),
        WIFI("Wi-Fi", "wifi", ConnectivityManager.TYPE_WIFI);

        final String label, key;
        final int type;

        Net(String label, String key, int type) {
            this.label = label;
            this.key = key;
            this.type = type;
        }

        /** その通信の出口 (ネットワークの名前。端末によって違うので、よくあるものをまとめて) */
        String[] interfaces() {
            return this == SIM
                    ? new String[]{"rmnet+", "ccmni+", "seth+", "pdp+", "wwan+", "rmnet_data+", "v4-rmnet+", "v4-ccmni+"}
                    : new String[]{"wlan+", "v4-wlan+"};
        }

        String chain() {
            return "br_limit_" + key;
        }
    }

    static final long GB = 1000L * 1000 * 1000;
    private static final String PREFS = "datalimit";
    private static final String CHANNEL = "datalimit";
    /** DNS を引くための仕組みの UID。例外のアプリが名前を引けるように、いつも通す */
    private static final int UID_DNS = 1051;

    private DataLimit() {
    }

    static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    // ------------------------------------------------------------------ 設定

    static boolean enabled(Context c) {
        return prefs(c).getBoolean("on", false);
    }

    static void setEnabled(Context c, boolean on) {
        prefs(c).edit().putBoolean("on", on).apply();
        if (on) schedule(c, 1000);
        else cancel(c);
    }

    /** 1 か月の上限 (バイト。0 なら無し) */
    static long monthLimit(Context c, Net n) {
        return prefs(c).getLong(n.key + ".month", 0);
    }

    static void setMonthLimit(Context c, Net n, long bytes) {
        prefs(c).edit().putLong(n.key + ".month", Math.max(0, bytes)).apply();
    }

    /** 自分で決めた 1 日の上限 (バイト。0 なら無し) */
    static long dayLimitManual(Context c, Net n) {
        return prefs(c).getLong(n.key + ".day", 0);
    }

    static void setDayLimit(Context c, Net n, long bytes) {
        prefs(c).edit().putLong(n.key + ".day", Math.max(0, bytes)).apply();
    }

    /** 1 日の上限を 1 か月の上限から決める (1 か月の上限 ÷ その月の日数) */
    static boolean dayAuto(Context c, Net n) {
        return prefs(c).getBoolean(n.key + ".dayAuto", false);
    }

    static void setDayAuto(Context c, Net n, boolean on) {
        prefs(c).edit().putBoolean(n.key + ".dayAuto", on).apply();
    }

    /** 使い方に応じた 1 日の上限の調整: 切 / 残りの日数で分け直す / 使わなかった分をそのまま足す */
    static final int ADJUST_OFF = 0, ADJUST_SPREAD = 1, ADJUST_CARRY = 2;

    static final String[] ADJUST_LABELS = {"切", "残りを日数で分け直す", "使わなかった分をそのまま足す"};

    /** 調整のしかた (1 日の上限を 1 か月から決めるときだけ使う) */
    static int adjust(Context c, Net n) {
        return prefs(c).getInt(n.key + ".adjust", ADJUST_OFF);
    }

    static void setAdjust(Context c, Net n, int mode) {
        prefs(c).edit().putInt(n.key + ".adjust", mode).apply();
    }

    /** 調整が効いているか (1 日の上限を 1 か月から決めていて、1 か月の上限があり、調整が入) */
    static boolean adjusting(Context c, Net n) {
        return dayAuto(c, n) && monthLimit(c, n) > 0 && adjust(c, n) != ADJUST_OFF;
    }

    /**
     * 調整した今日の上限。monthLimit = 1 か月の上限、[start, end) = その月、dayStart = 今日の始まり、
     * usedBefore = 今月のうち昨日までに使った量。
     * SPREAD: (1 か月の上限 − 昨日までの量) ÷ 今日を含めた残りの日数
     * CARRY: 1 日分 × (今日を含めた経った日数) − 昨日までの量 (使わなかった分はそのまま、使いすぎた分はそのまま減る)
     * どちらも 0 より下にはしない
     */
    static long adjustedDayLimit(long monthLimit, long start, long end, long dayStart, long usedBefore, int mode) {
        int days = (int) Math.max(1, Math.round((end - start) / 86400000.0));
        int past = (int) Math.max(0, Math.min(days - 1, Math.round((dayStart - start) / 86400000.0)));
        long base = monthLimit / days;
        long v;
        if (mode == ADJUST_SPREAD) v = (monthLimit - usedBefore) / (days - past);
        else if (mode == ADJUST_CARRY) v = base * (past + 1) - usedBefore;
        else v = base;
        return Math.max(0, v);
    }

    /** いま使う 1 日の上限 (調整する前の、ふだんの値) */
    static long dayLimit(Context c, Net n) {
        if (dayAuto(c, n)) {
            long m = monthLimit(c, n);
            if (m <= 0) return 0;
            long[] p = month(c, System.currentTimeMillis());
            int days = (int) Math.max(1, Math.round((p[1] - p[0]) / 86400000.0));
            return m / days;
        }
        return dayLimitManual(c, n);
    }

    /** 毎月の始まりの日 (1〜31。その月に無い日なら月末) */
    static int cycleDay(Context c) {
        return prefs(c).getInt("cycleDay", 1);
    }

    static void setCycleDay(Context c, int d) {
        prefs(c).edit().putInt("cycleDay", Math.max(1, Math.min(31, d))).apply();
    }

    /** 例外のアプリ (パッケージ名) */
    static Set<String> exceptions(Context c) {
        return new TreeSet<>(prefs(c).getStringSet("exceptions", new HashSet<>()));
    }

    static void setExceptions(Context c, Set<String> pkgs) {
        prefs(c).edit().putStringSet("exceptions", new HashSet<>(pkgs)).apply();
    }

    /** 「今日は制限しない」の期限 (この時刻までは止めない) */
    static long pausedUntil(Context c, Net n) {
        return prefs(c).getLong(n.key + ".pause", 0);
    }

    // ------------------------------------------------------------------ 期間

    /** いまの月の {始まり, 終わり} (ミリ秒) */
    static long[] month(Context c, long now) {
        return month(cycleDay(c), now);
    }

    /** 毎月 cd 日から数えるときの、now を含む月の {始まり, 終わり} */
    static long[] month(int cd, long now) {
        Calendar cal = Calendar.getInstance();
        cal.setTimeInMillis(now);
        Calendar start = startOfCycle(cal.get(Calendar.YEAR), cal.get(Calendar.MONTH), cd);
        if (start.getTimeInMillis() > now) {
            cal.add(Calendar.MONTH, -1);
            start = startOfCycle(cal.get(Calendar.YEAR), cal.get(Calendar.MONTH), cd);
        }
        Calendar next = (Calendar) start.clone();
        next.set(Calendar.DAY_OF_MONTH, 1);
        next.add(Calendar.MONTH, 1);
        Calendar end = startOfCycle(next.get(Calendar.YEAR), next.get(Calendar.MONTH), cd);
        return new long[]{start.getTimeInMillis(), end.getTimeInMillis()};
    }

    private static Calendar startOfCycle(int year, int month, int day) {
        Calendar c = Calendar.getInstance();
        c.clear();
        c.set(year, month, 1, 0, 0, 0);
        c.set(Calendar.DAY_OF_MONTH, Math.min(day, c.getActualMaximum(Calendar.DAY_OF_MONTH)));
        return c;
    }

    /** 今日の {始まり, 終わり} */
    static long[] day(long now) {
        Calendar c = Calendar.getInstance();
        c.setTimeInMillis(now);
        c.set(Calendar.HOUR_OF_DAY, 0);
        c.set(Calendar.MINUTE, 0);
        c.set(Calendar.SECOND, 0);
        c.set(Calendar.MILLISECOND, 0);
        long s = c.getTimeInMillis();
        c.add(Calendar.DAY_OF_MONTH, 1);
        return new long[]{s, c.getTimeInMillis()};
    }

    // ------------------------------------------------------------------ 使った量

    /** 使用状況へのアクセス (通信量を読むのに要る) が許可されているか */
    static boolean hasAccess(Context c) {
        AppOpsManager ops = (AppOpsManager) c.getSystemService(Context.APP_OPS_SERVICE);
        int mode;
        if (Build.VERSION.SDK_INT >= 29) {
            mode = ops.unsafeCheckOpNoThrow(AppOpsManager.OPSTR_GET_USAGE_STATS, Process.myUid(), c.getPackageName());
        } else {
            mode = ops.checkOpNoThrow(AppOpsManager.OPSTR_GET_USAGE_STATS, Process.myUid(), c.getPackageName());
        }
        if (mode == AppOpsManager.MODE_DEFAULT) {
            return c.checkCallingOrSelfPermission(android.Manifest.permission.PACKAGE_USAGE_STATS)
                    == PackageManager.PERMISSION_GRANTED;
        }
        return mode == AppOpsManager.MODE_ALLOWED;
    }

    /** root で使用状況へのアクセスを許可する。できたら true */
    static boolean grantAccessWithRoot(Context c) {
        int[] code = {1};
        root("appops set " + c.getPackageName() + " GET_USAGE_STATS allow", 20, code);
        return code[0] == 0 && hasAccess(c);
    }

    /** 期間のうちに使った量 (例外のアプリの分を除く)。読めなければ -1 */
    static long used(Context c, Net n, long start, long end, Set<Integer> exceptUids) {
        NetworkStatsManager nsm = (NetworkStatsManager) c.getSystemService(Context.NETWORK_STATS_SERVICE);
        if (nsm == null) return -1;
        long total = 0;
        try (NetworkStats s = nsm.querySummary(n.type, null, start, end)) {
            NetworkStats.Bucket b = new NetworkStats.Bucket();
            while (s.hasNextBucket()) {
                s.getNextBucket(b);
                if (exceptUids.contains(b.getUid())) continue;
                total += b.getRxBytes() + b.getTxBytes();
            }
        } catch (android.os.RemoteException | RuntimeException e) {
            return -1;
        }
        return total;
    }

    /** 例外のアプリの UID */
    static Set<Integer> exceptionUids(Context c) {
        Set<Integer> out = new HashSet<>();
        PackageManager pm = c.getPackageManager();
        for (String p : exceptions(c)) {
            try {
                out.add(pm.getApplicationInfo(p, 0).uid);
            } catch (PackageManager.NameNotFoundException ignored) {
                // アンインストールされた
            }
        }
        return out;
    }

    /** 1 つの通信の様子 (画面と確認に使う) */
    static final class Usage {
        long month = -1, day = -1, monthLimit, dayLimit;
        /** 調整する前の 1 日の上限と、今月のうち昨日までに使った量 (調整したときだけ。しなければ -1) */
        long baseDayLimit, usedBefore = -1;
        /** このアプリが止めている (「svc」か「fw」。止めていなければ空) */
        String stoppedBy = "";

        boolean overMonth() {
            return monthLimit > 0 && month >= monthLimit;
        }

        boolean overDay() {
            return dayLimit > 0 && day >= dayLimit;
        }

        boolean near() {
            return (monthLimit > 0 && month >= monthLimit * 9 / 10) || (dayLimit > 0 && day >= dayLimit * 9 / 10);
        }
    }

    static Usage usage(Context c, Net n, Set<Integer> exceptUids) {
        long now = System.currentTimeMillis();
        Usage u = new Usage();
        long[] m = month(c, now), d = day(now);
        u.month = used(c, n, m[0], now + 60000, exceptUids);
        u.day = used(c, n, d[0], now + 60000, exceptUids);
        u.monthLimit = monthLimit(c, n);
        u.dayLimit = u.baseDayLimit = dayLimit(c, n);
        if (adjusting(c, n)) {
            u.usedBefore = d[0] <= m[0] ? 0 : used(c, n, m[0], d[0], exceptUids);
            if (u.usedBefore >= 0) {
                u.dayLimit = adjustedDayLimit(u.monthLimit, m[0], m[1], d[0], u.usedBefore, adjust(c, n));
            }
        }
        u.stoppedBy = prefs(c).getString(n.key + ".stoppedBy", "");
        return u;
    }

    static String gb(long bytes) {
        if (bytes < 0) return "?";
        return String.format(Locale.ROOT, bytes >= 10 * GB ? "%.1f GB" : "%.2f GB", bytes / (double) GB);
    }

    // ------------------------------------------------------------------ 確かめる (定期)

    /** 確かめて、必要なら止める・戻す。結果の短い説明を返す (画面用) */
    static synchronized String check(Context c) {
        if (!enabled(c)) {
            // 制限を切ったら、止めていたものは戻す
            for (Net n : Net.values()) resume(c, n, "通信量の制限を切りました");
            return "制限は切っています";
        }
        boolean root = rootAvailable();
        if (root) root("dumpsys netstats --poll >/dev/null 2>&1", 30, null);
        if (!hasAccess(c)) {
            notifyOnce(c, "noaccess", "通信量を読めません", "設定 → 通信量 で「使用状況へのアクセス」を許可してください");
            schedule(c, 30 * 60 * 1000L);
            return "使用状況へのアクセスがありません";
        }
        Set<Integer> uids = exceptionUids(c);
        long now = System.currentTimeMillis();
        boolean near = false;
        StringBuilder out = new StringBuilder();
        for (Net n : Net.values()) {
            Usage u = usage(c, n, uids);
            if (u.month < 0 || u.day < 0) continue;
            near |= u.near();
            boolean over = u.overMonth() || u.overDay();
            String tag = u.overMonth() ? "m" + month(c, now)[0] : "d" + day(now)[0];
            if (over && pausedUntil(c, n) <= now) {
                if (!u.stoppedBy.isEmpty() && tag.equals(prefs(c).getString(n.key + ".tag", ""))) {
                    // もう止めている。利用者がまたオンにしたら、もう一度止める
                    if (u.stoppedBy.equals("svc") && isOn(c, n)) stop(c, n, uids, tag, u, false);
                    else if (u.stoppedBy.equals("fw") && !firewallActive(n)) stop(c, n, uids, tag, u, false);
                } else {
                    stop(c, n, uids, tag, u, true);
                }
            } else if (!u.stoppedBy.isEmpty()) {
                resume(c, n, n.label + " の制限の期間が変わったので、元に戻しました");
            } else if (u.near()) {
                notifyOnce(c, n.key + ".warn" + tag, n.label + ": もうすぐ上限です",
                        "今月 " + gb(u.month) + (u.monthLimit > 0 ? " / " + gb(u.monthLimit) : "")
                                + "・今日 " + gb(u.day) + (u.dayLimit > 0 ? " / " + gb(u.dayLimit) : ""));
            }
            out.append(n.label).append(": 今月 ").append(gb(u.month)).append("・今日 ").append(gb(u.day)).append('\n');
        }
        prefs(c).edit().putLong("lastCheck", now).apply();
        schedule(c, near ? 60 * 1000L : 5 * 60 * 1000L);
        return out.toString().trim();
    }

    private static boolean rootAvailable() {
        RootCheck.Result r = RootCheck.last();
        return r != null && r.state == RootCheck.State.GRANTED;
    }

    /** n を止める。例外のアプリがあればファイアウォールで (例外は通す)、無ければオフにする */
    private static void stop(Context c, Net n, Set<Integer> uids, String tag, Usage u, boolean announce) {
        String why = (u.overMonth() ? "今月 " + gb(u.month) + " / 上限 " + gb(u.monthLimit)
                : "今日 " + gb(u.day) + " / 上限 " + gb(u.dayLimit));
        if (!rootAvailable()) {
            notifyOnce(c, n.key + ".over" + tag, n.label + ": 上限を超えました",
                    why + "。root が無いので自動では止められません。Android の設定でオフにしてください");
            return;
        }
        String by;
        if (!uids.isEmpty() && firewall(n, uids)) {
            by = "fw";
        } else {
            int[] code = {1};
            root(n == Net.SIM ? "svc data disable" : "svc wifi disable", 20, code);
            by = "svc";
        }
        prefs(c).edit().putString(n.key + ".stoppedBy", by).putString(n.key + ".tag", tag).apply();
        if (announce) {
            notify(c, n.ordinal() + 10, n.label + " を止めました",
                    why + (by.equals("fw") ? "。例外のアプリだけ通信できます" : "") + "。期間が変わると自動で戻します");
        }
    }

    /** このアプリが止めていたら戻す */
    static void resume(Context c, Net n, String message) {
        String by = prefs(c).getString(n.key + ".stoppedBy", "");
        if (by.isEmpty()) return;
        if (by.equals("fw")) unfirewall(n);
        else root(n == Net.SIM ? "svc data enable" : "svc wifi enable", 20, null);
        prefs(c).edit().remove(n.key + ".stoppedBy").remove(n.key + ".tag").apply();
        if (message != null) notify(c, n.ordinal() + 10, n.label + " を戻しました", message);
    }

    /** 「今日は制限しない」: 今日の終わりまで止めず、止めていたら戻す */
    static void pauseToday(Context c, Net n) {
        prefs(c).edit().putLong(n.key + ".pause", day(System.currentTimeMillis())[1]).apply();
        resume(c, n, null);
    }

    static void unpause(Context c, Net n) {
        prefs(c).edit().remove(n.key + ".pause").apply();
    }

    /** その通信がいまオンか */
    static boolean isOn(Context c, Net n) {
        if (n == Net.WIFI) {
            WifiManager w = (WifiManager) c.getApplicationContext().getSystemService(Context.WIFI_SERVICE);
            return w != null && w.isWifiEnabled();
        }
        return android.provider.Settings.Global.getInt(c.getContentResolver(), "mobile_data", 1) == 1;
    }

    // ------------------------------------------------------------------ ファイアウォール

    /** 例外の UID 以外の、n の出口からの通信を止める。できたら true */
    static boolean firewall(Net n, Set<Integer> uids) {
        String ch = n.chain();
        StringBuilder sh = new StringBuilder("set -e\nfor T in iptables ip6tables; do\n");
        sh.append("  $T -w -N ").append(ch).append(" 2>/dev/null || true\n");
        sh.append("  $T -w -F ").append(ch).append('\n');
        Set<Integer> all = new TreeSet<>(uids);
        all.add(UID_DNS);
        for (int u : all) sh.append("  $T -w -A ").append(ch).append(" -m owner --uid-owner ").append(u).append(" -j RETURN\n");
        sh.append("  $T -w -A ").append(ch).append(" -j REJECT\n");
        for (String i : n.interfaces()) {
            sh.append("  $T -w -C OUTPUT -o ").append(i).append(" -j ").append(ch)
                    .append(" 2>/dev/null || $T -w -I OUTPUT -o ").append(i).append(" -j ").append(ch).append('\n');
        }
        sh.append("done\n");
        int[] code = {1};
        root(sh.toString(), 30, code);
        if (code[0] != 0) {
            unfirewall(n);
            return false;
        }
        return true;
    }

    static void unfirewall(Net n) {
        String ch = n.chain();
        StringBuilder sh = new StringBuilder("for T in iptables ip6tables; do\n");
        for (String i : n.interfaces()) {
            sh.append("  while $T -w -D OUTPUT -o ").append(i).append(" -j ").append(ch).append(" 2>/dev/null; do :; done\n");
        }
        sh.append("  $T -w -F ").append(ch).append(" 2>/dev/null; $T -w -X ").append(ch).append(" 2>/dev/null\ndone\n");
        root(sh.toString(), 30, null);
    }

    static boolean firewallActive(Net n) {
        int[] code = {1};
        root("iptables -w -C OUTPUT -o " + n.interfaces()[0] + " -j " + n.chain(), 20, code);
        return code[0] == 0;
    }

    private static String root(String cmd, int timeoutSec, int[] code) {
        return KvmCheck.run(Arrays.asList(RootCheck.su(), "-c", cmd), null, timeoutSec, code);
    }

    // ------------------------------------------------------------------ 定期の確認

    static void schedule(Context c, long delayMs) {
        if (!enabled(c)) return;
        AlarmManager am = (AlarmManager) c.getSystemService(Context.ALARM_SERVICE);
        if (am == null) return;
        long at = System.currentTimeMillis() + delayMs;
        // 日の変わり目には必ず確かめる (止めていたものを戻すため)
        at = Math.min(at, day(System.currentTimeMillis())[1] + 5000);
        PendingIntent pi = alarmIntent(c);
        if (Build.VERSION.SDK_INT >= 23) am.setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, at, pi);
        else am.set(AlarmManager.RTC_WAKEUP, at, pi);
    }

    static void cancel(Context c) {
        AlarmManager am = (AlarmManager) c.getSystemService(Context.ALARM_SERVICE);
        if (am != null) am.cancel(alarmIntent(c));
        new Thread(() -> check(c.getApplicationContext()), "datalimit-off").start();
    }

    private static PendingIntent alarmIntent(Context c) {
        return PendingIntent.getBroadcast(c, 31, new Intent(c, Alarm.class),
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    /** 定期の確認と、端末の起動時 */
    public static class Alarm extends BroadcastReceiver {
        @Override
        public void onReceive(Context c, Intent intent) {
            final Context app = c.getApplicationContext();
            if (!enabled(app)) return;
            final PendingResult pr = goAsync();
            new Thread(() -> {
                try {
                    if (RootCheck.last() == null) RootCheck.check();
                    check(app);
                } catch (RuntimeException ignored) {
                    schedule(app, 5 * 60 * 1000L);
                } finally {
                    pr.finish();
                }
            }, "datalimit").start();
        }
    }

    // ------------------------------------------------------------------ 通知

    private static void channel(Context c) {
        if (Build.VERSION.SDK_INT < 26) return;
        NotificationManager nm = (NotificationManager) c.getSystemService(Context.NOTIFICATION_SERVICE);
        NotificationChannel ch = new NotificationChannel(CHANNEL, "通信量", NotificationManager.IMPORTANCE_DEFAULT);
        ch.setDescription("通信量が上限に近づいた・超えて止めた・戻したときに知らせます");
        nm.createNotificationChannel(ch);
    }

    static void notify(Context c, int id, String title, String text) {
        channel(c);
        NotificationManager nm = (NotificationManager) c.getSystemService(Context.NOTIFICATION_SERVICE);
        PendingIntent open = PendingIntent.getActivity(c, 30,
                new Intent(c, DataLimitActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
                PendingIntent.FLAG_IMMUTABLE);
        Notification.Builder b = Build.VERSION.SDK_INT >= 26
                ? new Notification.Builder(c, CHANNEL) : new Notification.Builder(c);
        b.setSmallIcon(R.drawable.ic_launcher).setContentTitle(title).setContentText(text)
                .setStyle(new Notification.BigTextStyle().bigText(text))
                .setContentIntent(open).setAutoCancel(true);
        try {
            nm.notify(3000 + id, b.build());
        } catch (RuntimeException ignored) {
            // 通知を出せない
        }
    }

    /** 同じ key では 1 回だけ知らせる */
    private static void notifyOnce(Context c, String key, String title, String text) {
        SharedPreferences p = prefs(c);
        if (p.getString("notified." + key.replaceAll("[0-9]+$", ""), "").equals(key)) return;
        p.edit().putString("notified." + key.replaceAll("[0-9]+$", ""), key).apply();
        notify(c, Math.abs(key.replaceAll("[0-9]+$", "").hashCode() % 1000), title, text);
    }
}
