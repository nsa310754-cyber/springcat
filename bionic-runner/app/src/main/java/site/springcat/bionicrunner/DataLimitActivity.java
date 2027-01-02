package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.text.InputType;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;

/**
 * 設定 → 通信量。SIM のデータ通信と Wi-Fi それぞれの「1 か月」「1 日」の上限・例外のアプリを決め、
 * 使った量を見る。止める・戻すのは {@link DataLimit}。
 */
public class DataLimitActivity extends Activity {

    private final Handler ui = new Handler(Looper.getMainLooper());
    private LinearLayout col;
    private boolean destroyed;
    /** 読み込んだ使用量 (null なら読み込み中) */
    private volatile DataLimit.Usage[] usage;
    private volatile String status = "";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setTitle("通信量の設定");
        ScrollView sv = new ScrollView(this);
        sv.setBackgroundColor(0xFF111827);
        col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(16), dp(8), dp(16), dp(24));
        sv.addView(col);
        setContentView(sv);
    }

    @Override
    protected void onResume() {
        super.onResume();
        rebuild();
        reload(false);
    }

    @Override
    protected void onDestroy() {
        destroyed = true;
        super.onDestroy();
    }

    private int dp(float v) {
        return GameKeys.dp(this, v);
    }

    /** 使用量を読み直す。check なら、上限を確かめて止める・戻すところまで行う */
    private void reload(boolean check) {
        new Thread(() -> {
            if (RootCheck.last() == null) RootCheck.check();
            String st = check ? DataLimit.check(getApplicationContext()) : "";
            DataLimit.Usage[] u = new DataLimit.Usage[DataLimit.Net.values().length];
            if (DataLimit.hasAccess(this)) {
                Set<Integer> uids = DataLimit.exceptionUids(this);
                for (DataLimit.Net n : DataLimit.Net.values()) u[n.ordinal()] = DataLimit.usage(this, n, uids);
            }
            ui.post(() -> {
                if (destroyed) return;
                usage = u;
                status = st;
                rebuild();
            });
        }, "datalimit-ui").start();
    }

    // ------------------------------------------------------------------ 部品

    private Button button(String label, View.OnClickListener l) {
        Button b = new Button(this, null, android.R.attr.borderlessButtonStyle);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(14);
        b.setTextColor(Color.WHITE);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xFF1F2937);
        bg.setCornerRadius(dp(8));
        bg.setStroke(dp(1), 0x33FFFFFF);
        b.setBackground(bg);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(46));
        lp.topMargin = dp(8);
        b.setLayoutParams(lp);
        b.setOnClickListener(l);
        return b;
    }

    private TextView heading(String text) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextColor(0xFF60A5FA);
        t.setTextSize(15);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setPadding(0, dp(18), 0, dp(6));
        return t;
    }

    private TextView body(String text, int color) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextColor(color);
        t.setTextSize(14);
        t.setLineSpacing(0, 1.2f);
        return t;
    }

    private ProgressBar bar(long used, long limit) {
        ProgressBar p = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        p.setMax(1000);
        p.setProgress(limit > 0 && used >= 0 ? (int) Math.min(1000, used * 1000 / limit) : 0);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(10));
        lp.topMargin = dp(2);
        lp.bottomMargin = dp(6);
        p.setLayoutParams(lp);
        return p;
    }

    // ------------------------------------------------------------------ 画面

    private void rebuild() {
        col.removeAllViews();
        boolean on = DataLimit.enabled(this);
        col.addView(heading("通信量の制限"));
        col.addView(body("SIM のデータ通信と Wi-Fi のそれぞれで、1 か月・1 日に使える量を決めます。超えたら root の権限で"
                + "その通信を止め、期間 (日・月) が変わったら自動で戻します。例外のアプリの通信は数えず、止めたあとも"
                + "例外のアプリだけは通信できます。通信の中身や行き先は見ず、量だけを読みます。", 0xFFCBD5E1));
        Button main = button(on ? "📶 入 (押すと切る)" : "切 (押すと制限を始める)", v -> {
            DataLimit.setEnabled(this, !on);
            Toast.makeText(this, on ? "通信量の制限を切りました (止めていた通信は戻します)" : "通信量の制限を始めました",
                    Toast.LENGTH_SHORT).show();
            reload(false);
        });
        main.setTextColor(on ? 0xFF86EFAC : Color.WHITE);
        col.addView(main);

        // 必要な許可
        boolean access = DataLimit.hasAccess(this);
        RootCheck.Result r = RootCheck.last();
        boolean root = r != null && r.state == RootCheck.State.GRANTED;
        col.addView(heading("必要な許可"));
        col.addView(body("使用状況へのアクセス (通信量を読む): " + (access ? "✅ あり" : "❌ なし") + "\n"
                + "root (超えたら止める): " + (r == null ? "確認中…" : root ? "✅ あり"
                : "❌ なし (超えたら通知だけします)"), 0xFFE5E7EB));
        if (!access) col.addView(button("使用状況へのアクセスを許可する", v -> grantAccess()));

        // 毎月の始まり
        col.addView(heading("1 か月の数え方"));
        long[] m = DataLimit.month(this, System.currentTimeMillis());
        col.addView(body("毎月 " + DataLimit.cycleDay(this) + " 日から数えます (いまの期間: "
                + String.format(Locale.JAPAN, "%tm/%<td 〜 %tm/%<td", m[0], m[1] - 1) + ")。"
                + "携帯会社の締め日に合わせてください", 0xFFCBD5E1));
        col.addView(button("毎月の始まりの日を変える", v -> askCycleDay()));

        for (DataLimit.Net n : DataLimit.Net.values()) netSection(n);

        // 例外
        Set<String> ex = DataLimit.exceptions(this);
        col.addView(heading("例外のアプリ (" + ex.size() + ")"));
        col.addView(body(ex.isEmpty() ? "ありません。上限を超えたら、その通信そのもの (SIM のデータ通信・Wi-Fi) をオフにします"
                : names(ex) + "\nこれらの通信は数えず、上限を超えたあとも通信できます (ほかのアプリの通信だけを"
                + "ファイアウォールで止めます)", 0xFFCBD5E1));
        col.addView(button("例外のアプリを選ぶ", v -> chooseExceptions()));

        col.addView(heading("いまの状態"));
        long last = DataLimit.prefs(this).getLong("lastCheck", 0);
        col.addView(body((last > 0 ? "最後に確かめた時刻: " + String.format(Locale.JAPAN, "%tm/%<td %<tH:%<tM", last) : "まだ確かめていません")
                + (status.isEmpty() ? "" : "\n" + status)
                + "\n5 分ごとに確かめます (上限の 9 割を超えたら 1 分ごと)。Android の記録には少し遅れがあり、"
                + "端末の省電力中は確かめる間隔が空くので、上限を少し超えてから止まることがあります", 0xFF94A3B8));
        col.addView(button("今すぐ確かめる", v -> {
            Toast.makeText(this, "確かめています…", Toast.LENGTH_SHORT).show();
            reload(true);
        }));
    }

    private void netSection(DataLimit.Net n) {
        col.addView(heading(n == DataLimit.Net.SIM ? "📱 " + n.label : "📶 " + n.label));
        DataLimit.Usage[] us = usage;
        DataLimit.Usage u = us == null ? null : us[n.ordinal()];
        long ml = DataLimit.monthLimit(this, n), dl = DataLimit.dayLimit(this, n);
        boolean adj = DataLimit.adjusting(this, n);
        // 調整しているときは、使った量から計算した今日の上限を出す
        if (u != null && u.usedBefore >= 0) dl = u.dayLimit;
        boolean auto = DataLimit.dayAuto(this, n);
        String mu = u == null ? (us == null ? "読み込み中…" : "読めません") : DataLimit.gb(u.month);
        String du = u == null ? (us == null ? "読み込み中…" : "読めません") : DataLimit.gb(u.day);
        col.addView(body("今月: " + mu + (ml > 0 ? " / " + DataLimit.gb(ml) : " (上限なし)"), 0xFFE5E7EB));
        if (ml > 0) col.addView(bar(u == null ? -1 : u.month, ml));
        col.addView(body("今日: " + du + (dl > 0 ? " / " + DataLimit.gb(dl) + (adj ? " (使い方で調整)" : auto ? " (1 か月から計算)" : "") : " (上限なし)"),
                0xFFE5E7EB));
        if (dl > 0) col.addView(bar(u == null ? -1 : u.day, dl));
        if (adj && u != null && u.usedBefore >= 0) {
            col.addView(body("ふだんの 1 日分 " + DataLimit.gb(u.baseDayLimit) + "・今月の昨日までの量 "
                    + DataLimit.gb(u.usedBefore) + " から計算しました", 0xFF94A3B8));
        }
        String stopped = u == null ? "" : u.stoppedBy;
        long pause = DataLimit.pausedUntil(this, n);
        if (!stopped.isEmpty()) {
            col.addView(body("⛔ 上限を超えたので止めています ("
                    + (stopped.equals("fw") ? "例外のアプリだけ通信できます" : n.label + " をオフ") + ")", 0xFFFCA5A5));
        }
        if (pause > System.currentTimeMillis()) {
            col.addView(body("⏸ 今日は制限しません", 0xFFFDE68A));
            col.addView(button("今日も制限する", v -> {
                DataLimit.unpause(this, n);
                reload(true);
            }));
        } else if (!stopped.isEmpty()) {
            col.addView(button("今日は制限しない (すぐ戻す)", v -> new Thread(() -> {
                DataLimit.pauseToday(getApplicationContext(), n);
                ui.post(() -> reload(false));
            }).start()));
        }
        col.addView(button("1 か月の上限: " + (ml > 0 ? DataLimit.gb(ml) : "なし"), v -> askGb(n, true)));
        Button autoB = button("1 日の上限を 1 か月から決める: " + (auto ? "入" : "切"), v -> {
            DataLimit.setDayAuto(this, n, !auto);
            if (!auto && DataLimit.monthLimit(this, n) <= 0) {
                Toast.makeText(this, "先に 1 か月の上限を決めてください", Toast.LENGTH_LONG).show();
            }
            reload(false);
        });
        autoB.setTextColor(auto ? 0xFF86EFAC : Color.WHITE);
        col.addView(autoB);
        if (auto) {
            long base = DataLimit.dayLimit(this, n);
            col.addView(body("1 日に使えるのは 1 か月の上限 ÷ その月の日数 (" + DataLimit.gb(base) + ") までです", 0xFF94A3B8));
            int mode = DataLimit.adjust(this, n);
            Button adjB = button("使い方に応じて 1 日の量を調整: " + DataLimit.ADJUST_LABELS[mode], v -> askAdjust(n));
            adjB.setTextColor(mode != DataLimit.ADJUST_OFF ? 0xFF86EFAC : Color.WHITE);
            col.addView(adjB);
            if (mode == DataLimit.ADJUST_SPREAD) {
                col.addView(body("今日の上限 = (1 か月の上限 − 昨日までに使った量) ÷ 今日を含めた残りの日数。"
                        + "使わなかった日があると、残りの日に少しずつ増えます", 0xFF94A3B8));
            } else if (mode == DataLimit.ADJUST_CARRY) {
                col.addView(body("今日の上限 = 1 日分 + 前の日までに使わなかった分 (そのまま繰り越し)。"
                        + "使いすぎた日があると、その分だけ減ります", 0xFF94A3B8));
            }
        } else {
            long manual = DataLimit.dayLimitManual(this, n);
            col.addView(button("1 日の上限: " + (manual > 0 ? DataLimit.gb(manual) : "なし"), v -> askGb(n, false)));
        }
    }

    private void askAdjust(DataLimit.Net n) {
        long m = DataLimit.monthLimit(this, n);
        long[] p = DataLimit.month(this, System.currentTimeMillis());
        int days = (int) Math.max(1, Math.round((p[1] - p[0]) / 86400000.0));
        long base = DataLimit.dayLimit(this, n);
        // 例: 2 日目で、1 日目をまったく使わなかったとき
        String ex = m <= 0 ? "" : "\n  例: 前の日を使わなかったら、今日は ";
        String[] items = {
                "切 (毎日 " + (m > 0 ? DataLimit.gb(base) : "同じ量") + ")",
                "残りを日数で分け直す" + (m <= 0 ? "" : ex + DataLimit.gb(
                        DataLimit.adjustedDayLimit(m, 0, days * 86400000L, 86400000L, 0, DataLimit.ADJUST_SPREAD))),
                "使わなかった分をそのまま足す" + (m <= 0 ? "" : ex + DataLimit.gb(
                        DataLimit.adjustedDayLimit(m, 0, days * 86400000L, 86400000L, 0, DataLimit.ADJUST_CARRY)))};
        new AlertDialog.Builder(this)
                .setTitle("使い方に応じて 1 日の量を調整")
                .setSingleChoiceItems(items, DataLimit.adjust(this, n), (d, which) -> {
                    DataLimit.setAdjust(this, n, which);
                    d.dismiss();
                    if (which != DataLimit.ADJUST_OFF && m <= 0) {
                        Toast.makeText(this, "先に 1 か月の上限を決めてください", Toast.LENGTH_LONG).show();
                    }
                    reload(DataLimit.enabled(this));
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private String names(Set<String> pkgs) {
        PackageManager pm = getPackageManager();
        List<String> out = new ArrayList<>();
        for (String p : pkgs) {
            try {
                out.add(String.valueOf(pm.getApplicationInfo(p, 0).loadLabel(pm)));
            } catch (PackageManager.NameNotFoundException e) {
                out.add(p + " (入っていません)");
            }
        }
        return String.join("、", out);
    }

    // ------------------------------------------------------------------ 操作

    private void askGb(DataLimit.Net n, boolean month) {
        final EditText e = new EditText(this);
        e.setInputType(InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_FLAG_DECIMAL);
        long cur = month ? DataLimit.monthLimit(this, n) : DataLimit.dayLimitManual(this, n);
        if (cur > 0) e.setText(String.format(Locale.ROOT, "%s", trim(cur / (double) DataLimit.GB)));
        e.setHint("例: " + (month ? "31" : "1.5"));
        new AlertDialog.Builder(this)
                .setTitle(n.label + ": 1 " + (month ? "か月" : "日") + "の上限 (GB)")
                .setMessage("0 か空にすると上限なしです。1 GB = 1000 MB で数えます (Android の表示と同じ)")
                .setView(e)
                .setPositiveButton("決める", (d, w) -> {
                    double gb;
                    try {
                        String s = e.getText().toString().trim();
                        gb = s.isEmpty() ? 0 : Double.parseDouble(s);
                    } catch (NumberFormatException ex) {
                        Toast.makeText(this, "数字を入れてください", Toast.LENGTH_SHORT).show();
                        return;
                    }
                    if (gb < 0 || gb > 100000) {
                        Toast.makeText(this, "0〜100000 の数字を入れてください", Toast.LENGTH_SHORT).show();
                        return;
                    }
                    long bytes = Math.round(gb * DataLimit.GB);
                    if (month) DataLimit.setMonthLimit(this, n, bytes);
                    else DataLimit.setDayLimit(this, n, bytes);
                    reload(DataLimit.enabled(this));
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private static String trim(double v) {
        String s = String.format(Locale.ROOT, "%.3f", v);
        return s.replaceAll("0+$", "").replaceAll("\\.$", "");
    }

    private void askCycleDay() {
        String[] days = new String[31];
        for (int i = 0; i < 31; i++) days[i] = (i + 1) + " 日" + (i >= 28 ? " (無い月は月末)" : "");
        new AlertDialog.Builder(this)
                .setTitle("毎月の始まりの日")
                .setSingleChoiceItems(days, DataLimit.cycleDay(this) - 1, (d, which) -> {
                    DataLimit.setCycleDay(this, which + 1);
                    d.dismiss();
                    reload(DataLimit.enabled(this));
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private void chooseExceptions() {
        final PackageManager pm = getPackageManager();
        final Set<String> cur = DataLimit.exceptions(this);
        final List<String[]> apps = new ArrayList<>(); // {表示名, パッケージ名}
        Set<String> seen = new HashSet<>();
        for (ApplicationInfo ai : pm.getInstalledApplications(0)) {
            if (pm.getLaunchIntentForPackage(ai.packageName) == null && !cur.contains(ai.packageName)) continue;
            if (seen.add(ai.packageName)) apps.add(new String[]{String.valueOf(ai.loadLabel(pm)), ai.packageName});
        }
        // 選んであるものを上に、あとは名前順
        Collections.sort(apps, (a, b) -> {
            boolean ca = cur.contains(a[1]), cb = cur.contains(b[1]);
            if (ca != cb) return ca ? -1 : 1;
            return a[0].compareToIgnoreCase(b[0]);
        });
        String[] labels = new String[apps.size()];
        final boolean[] checked = new boolean[apps.size()];
        for (int i = 0; i < labels.length; i++) {
            labels[i] = apps.get(i)[0] + "\n" + apps.get(i)[1];
            checked[i] = cur.contains(apps.get(i)[1]);
        }
        new AlertDialog.Builder(this)
                .setTitle("例外にするアプリ")
                .setMultiChoiceItems(labels, checked, (d, which, isChecked) -> checked[which] = isChecked)
                .setPositiveButton("決める", (d, w) -> {
                    Set<String> out = new HashSet<>();
                    for (int i = 0; i < checked.length; i++) if (checked[i]) out.add(apps.get(i)[1]);
                    DataLimit.setExceptions(this, out);
                    // 止めているあいだに例外を変えたら、止め方を作り直す
                    new Thread(() -> {
                        for (DataLimit.Net n : DataLimit.Net.values()) DataLimit.resume(getApplicationContext(), n, null);
                        ui.post(() -> reload(DataLimit.enabled(this)));
                    }).start();
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private void grantAccess() {
        new Thread(() -> {
            RootCheck.Result r = RootCheck.last() == null ? RootCheck.check() : RootCheck.last();
            boolean ok = r.state == RootCheck.State.GRANTED && DataLimit.grantAccessWithRoot(this);
            ui.post(() -> {
                if (ok) {
                    Toast.makeText(this, "root で許可しました", Toast.LENGTH_SHORT).show();
                    reload(false);
                    return;
                }
                Toast.makeText(this, "一覧から Bionic Runner を選んで許可してください", Toast.LENGTH_LONG).show();
                try {
                    startActivity(new Intent(Settings.ACTION_USAGE_ACCESS_SETTINGS,
                            Uri.parse("package:" + getPackageName())));
                } catch (RuntimeException e) {
                    startActivity(new Intent(Settings.ACTION_USAGE_ACCESS_SETTINGS));
                }
            });
        }).start();
    }
}
