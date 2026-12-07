package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.graphics.Typeface;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.util.Locale;

/**
 * タスク マネージャー: このアプリで動いているもの (コマンドプロンプト・窓で動くプログラム・X11・仮想マシン)
 * の一覧。パソコンと同じく、「切り替え」でその窓を前に出し、「タスクの終了」で止める。
 *
 * ここに出ているものは、窓を閉じたり、Android の □ で一覧から消したりしても止まらない。
 */
public class TaskManagerActivity extends Activity {

    private final Handler ui = new Handler(Looper.getMainLooper());
    private LinearLayout list;
    private LinearLayout appsBox, appsList;
    private TextView appsNote;
    private Button freezerButton;
    private TextView summary;
    private Button pauseButton;
    private TextView pauseNote, note;
    /** 仮想マシンが動いているか (確かめるのに少しかかるので、別スレッドで調べた結果を覚えておく) */
    private volatile boolean vmRunning;
    private volatile String vmName;
    private boolean visible;

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            if (!visible) return;
            refresh();
            ui.postDelayed(this, PowerSave.interval(2000));
        }
    };

    private final Runnable vmTick = new Runnable() {
        @Override
        public void run() {
            if (!visible) return;
            final android.content.Context app = getApplicationContext();
            new Thread(() -> {
                vmRunning = WinVm.runningPort(app) > 0;
                try {
                    vmName = WinVm.config(app).name;
                } catch (RuntimeException e) {
                    vmName = null;
                }
            }, "task-vm").start();
            ui.postDelayed(this, PowerSave.interval(3000));
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setTitle("タスク マネージャー");
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setBackgroundColor(0xFF0F172A);
        col.setPadding(dp(12), dp(12), dp(12), dp(12));

        TextView head = new TextView(this);
        head.setText("▤ タスク マネージャー");
        head.setTextColor(0xFFFFFFFF);
        head.setTextSize(20);
        head.setTypeface(Typeface.DEFAULT_BOLD);
        col.addView(head);

        summary = new TextView(this);
        summary.setTextColor(0xFF94A3B8);
        summary.setTextSize(13);
        summary.setPadding(0, dp(4), 0, dp(8));
        col.addView(summary);

        // 一時停止: 止めている間に開いたアプリは、ここに残さない (窓を閉じると終わる。前と同じ動き)
        pauseButton = button("", 0xFF334155);
        pauseButton.setOnClickListener(v -> togglePause());
        col.addView(pauseButton, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(44)));
        pauseNote = new TextView(this);
        pauseNote.setTextColor(0xFFFBBF24);
        pauseNote.setTextSize(12);
        pauseNote.setPadding(0, dp(4), 0, dp(8));
        col.addView(pauseNote);

        ScrollView sv = new ScrollView(this);
        list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        LinearLayout inner = new LinearLayout(this);
        inner.setOrientation(LinearLayout.VERTICAL);
        inner.addView(list);
        // 端末のふつうのアプリ (root)。2 秒ごとに作り直す上の一覧とは分けて、押したときだけ読み直す
        appsBox = new LinearLayout(this);
        appsBox.setOrientation(LinearLayout.VERTICAL);
        inner.addView(appsBox);
        sv.addView(inner);
        buildAppsHeader();
        col.addView(sv, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        note = new TextView(this);
        note.setText("ここにあるものは、窓を閉じたり、□ (最近使ったアプリ) で切り替えたり一覧から消したりしても、"
                + "裏で動き続けます (パソコンと同じ)。止めるときは「タスクの終了」を押してください。");
        note.setTextColor(0xFF94A3B8);
        note.setTextSize(12);
        note.setPadding(0, dp(8), 0, dp(8));
        col.addView(note);

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        Button stopAll = button("■ すべて終了", 0xFFB91C1C);
        stopAll.setOnClickListener(v -> confirmStopAll());
        Button desktop = button("デスクトップ", 0xFF334155);
        Tutorial.mark("tasks.desktop", desktop);
        desktop.setOnClickListener(v -> startActivity(new Intent(this, DesktopActivity.class)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)));
        Button close = button("閉じる", 0xFF334155);
        close.setOnClickListener(v -> finish());
        row.addView(stopAll, new LinearLayout.LayoutParams(0, dp(48), 1f));
        row.addView(desktop, new LinearLayout.LayoutParams(0, dp(48), 1f));
        row.addView(close, new LinearLayout.LayoutParams(0, dp(48), 1f));
        col.addView(row);
        setContentView(col);
        showPause();
    }

    /** タスク マネージャーの一時停止を切り替える */
    private void togglePause() {
        if (PowerSave.on(this)) {
            Toast.makeText(this, "バッテリー最適化モードの間は、一時停止を解けません (設定 → システムで切れます)",
                    Toast.LENGTH_LONG).show();
            return;
        }
        boolean on = !TermTask.paused(this);
        TermTask.setPaused(this, on);
        showPause();
        refresh();
        KeepAliveService.tasksChanged(getApplicationContext());
        Toast.makeText(this, on ? "タスク マネージャーを一時停止しました" : "タスク マネージャーを再開しました",
                Toast.LENGTH_SHORT).show();
    }

    private void showPause() {
        boolean on = TermTask.paused(this);
        pauseButton.setText(PowerSave.on(this) ? "🔋 一時停止中 (バッテリー最適化モード)"
                : on ? "▶ 再開する (いまは一時停止中)" : "⏸ タスク マネージャーを一時停止");
        pauseButton.setBackgroundColor(on ? 0xFFB45309 : 0xFF334155);
        pauseNote.setVisibility(on ? android.view.View.VISIBLE : android.view.View.GONE);
        pauseNote.setText("一時停止中: これから開くアプリ (コマンドプロンプト・窓で動くプログラム) は、"
                + "タスク マネージャーに残りません。窓を閉じたり、□ で一覧から消したりすると終わります。"
                + "一時停止の前から動いているものは、そのまま下に出ます。");
        note.setText(on
                ? "一時停止中です。下にあるのは、一時停止の前から動いているものです。止めるときは「タスクの終了」を押してください。"
                : "ここにあるものは、窓を閉じたり、□ (最近使ったアプリ) で切り替えたり一覧から消したりしても、"
                + "裏で動き続けます (パソコンと同じ)。止めるときは「タスクの終了」を押してください。");
    }

    @Override
    protected void onResume() {
        super.onResume();
        visible = true;
        Tutorial.attach(this); // 使い方の案内中なら、ネコの案内を出す
        ui.post(vmTick);
        ui.post(tick);
    }

    @Override
    protected void onPause() {
        visible = false;
        ui.removeCallbacks(tick);
        ui.removeCallbacks(vmTick);
        super.onPause();
    }

    private void refresh() {
        list.removeAllViews();
        int count = 0;
        if (MainActivity.promptListed()) {
            count++;
            addRow("C:\\ コマンドプロンプト", "シェル (中で動いているプログラムも含む)", null,
                    () -> startActivity(new Intent(this, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)),
                    () -> confirmEnd("コマンドプロンプト", "シェルと、その中で動いているプログラムを止めます。",
                            () -> MainActivity.endPrompt(this)));
        }
        for (final TermTask t : TermTask.list()) {
            if (!t.exited()) count++;
            String state = t.exited() ? "終了しました (exit " + t.exitCode() + ")" : "動いています · " + elapsed(t.started);
            addRow("▣ " + t.title, state, t.exited() ? "一覧から消す" : null,
                    () -> TermGameActivity.switchTo(this, t),
                    () -> {
                        if (t.exited()) t.remove(this);
                        else confirmEnd(t.title, "このプログラムを止めます。", () -> t.end(this));
                    });
        }
        if (X11Activity.running()) {
            count++;
            addRow("🖥 X11 (Linux・Windows のアプリの画面)", "X サーバーと、その上のアプリ", null,
                    () -> startActivity(new Intent(this, X11Activity.class)),
                    () -> confirmEnd("X11", "X サーバーと、その上で動いているアプリ (Wine の Windows のプログラムなど) を止めます。",
                            () -> X11Activity.stopSession(this)));
        }
        // stop で止める形のスクリプトで始めたもの (画面翻訳など)。スクリプト自身は終わっていても、始めたものは動いている
        for (java.util.Map.Entry<String, Boolean> e : ScriptStop.started(this).entrySet()) {
            final String name = e.getKey();
            count++;
            addRow("📜 " + name, "スクリプトで開始しました · 「タスクの終了」で " + name + " stop を動かします"
                            + (e.getValue() ? " (管理者として)" : ""), null,
                    () -> Toast.makeText(this, name + " は画面のないスクリプトです", Toast.LENGTH_SHORT).show(),
                    () -> confirmEnd(name, name + " stop を動かして止めます。", () -> ScriptStop.stop(this, name)));
        }
        if (vmRunning) {
            count++;
            addRow("💻 仮想マシン" + (vmName == null ? "" : " 「" + vmName + "」"), "動いています", null,
                    () -> startActivity(new Intent(this, WinVmScreenActivity.class)),
                    this::confirmEndVm);
        }
        summary.setText(count == 0 ? "動いているタスクはありません"
                : count + " 個のタスクが動いています");
        if (count == 0 && TermTask.list().isEmpty()) {
            TextView empty = new TextView(this);
            empty.setText("(ありません)");
            empty.setTextColor(0xFF64748B);
            empty.setPadding(0, dp(16), 0, dp(16));
            empty.setGravity(Gravity.CENTER);
            list.addView(empty);
        }
    }

    private void addRow(String title, String state, String endLabel, Runnable onSwitch, Runnable onEnd) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.VERTICAL);
        row.setBackgroundColor(0xFF1E293B);
        row.setPadding(dp(12), dp(10), dp(12), dp(10));
        TextView t = new TextView(this);
        t.setText(title);
        t.setTextColor(0xFFFFFFFF);
        t.setTextSize(15);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        row.addView(t);
        TextView s = new TextView(this);
        s.setText(state);
        s.setTextColor(0xFF94A3B8);
        s.setTextSize(12);
        row.addView(s);
        LinearLayout buttons = new LinearLayout(this);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        buttons.setPadding(0, dp(6), 0, 0);
        Button sw = button("切り替え", 0xFF2563EB);
        sw.setOnClickListener(v -> onSwitch.run());
        Button end = button(endLabel != null ? endLabel : "タスクの終了", 0xFF991B1B);
        end.setOnClickListener(v -> {
            onEnd.run();
            refresh();
        });
        buttons.addView(sw, new LinearLayout.LayoutParams(0, dp(40), 1f));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(40), 1f);
        lp.setMarginStart(dp(8));
        buttons.addView(end, lp);
        row.addView(buttons);
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rlp.bottomMargin = dp(8);
        list.addView(row, rlp);
    }

    // ------------------------------------------------------------------ 端末のふつうのアプリ (root)

    private void buildAppsHeader() {
        TextView h = new TextView(this);
        h.setText("📱 Android のアプリ (root)");
        h.setTextColor(0xFF93C5FD);
        h.setTextSize(16);
        h.setTypeface(Typeface.DEFAULT_BOLD);
        h.setPadding(0, dp(16), 0, dp(4));
        appsBox.addView(h);
        appsNote = new TextView(this);
        appsNote.setText("root があれば、端末のふつうのアプリも一覧に出して、切り替えとタスクの終了ができます。"
                + "「止めない」にしたアプリは、□ で裏に回したり画面を消したり (スリープ) しても、Android に一時停止されません。\n"
                + "ただし、見えなくなると自分で止まるアプリ (ゲームや動画など) は止まります。メモリが足りなくなったときに "
                + "Android がアプリを終わらせることも防げません。");
        appsNote.setTextColor(0xFF94A3B8);
        appsNote.setTextSize(12);
        appsBox.addView(appsNote);
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setPadding(0, dp(6), 0, dp(6));
        Button load = button("アプリの一覧を読み込む", 0xFF2563EB);
        load.setOnClickListener(v -> loadApps());
        freezerButton = button("", 0xFF334155);
        freezerButton.setOnClickListener(v -> toggleFreezer());
        showFreezer();
        row.addView(load, new LinearLayout.LayoutParams(0, dp(48), 1f));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(48), 1f);
        lp.setMarginStart(dp(8));
        row.addView(freezerButton, lp);
        appsBox.addView(row);
        appsList = new LinearLayout(this);
        appsList.setOrientation(LinearLayout.VERTICAL);
        appsBox.addView(appsList);
        // 「止めない」にしたアプリがあれば、root の見張りを動かしておく
        final android.content.Context app = getApplicationContext();
        new Thread(() -> {
            if (!AppKeeper.kept(app).isEmpty()) AppKeeper.ensureLoop(app);
        }, "app-keeper-start").start();
    }

    private void showFreezer() {
        freezerButton.setText(AppKeeper.freezerDisabled(this)
                ? "全体の一時停止: 切 (戻す)" : "全体の一時停止を切る (再起動で反映)");
    }

    /** Android 全体の「キャッシュされたアプリの実行を停止」を切る・戻す (開発者向けオプションと同じ) */
    private void toggleFreezer() {
        final boolean disable = !AppKeeper.freezerDisabled(this);
        new AlertDialog.Builder(this)
                .setTitle(disable ? "全体の一時停止を切る" : "全体の一時停止を戻す")
                .setMessage(disable
                        ? "裏に回ったすべてのアプリの一時停止 (開発者向けオプションの「キャッシュされたアプリの実行を停止」) を切ります。"
                        + "アプリごとの「止めない」より確実ですが、裏のアプリが電池を使いやすくなります。端末の再起動で反映されます。"
                        : "Android の初めの設定 (裏に回ったアプリを一時停止する) に戻します。端末の再起動で反映されます。")
                .setPositiveButton(disable ? "切る" : "戻す", (d, w) -> new Thread(() -> {
                    boolean ok = AppKeeper.setFreezerDisabled(disable);
                    ui.post(() -> {
                        showFreezer();
                        Toast.makeText(this, ok ? "設定しました。端末を再起動すると反映されます"
                                : "root で設定できませんでした", Toast.LENGTH_LONG).show();
                    });
                }, "freezer").start())
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private void loadApps() {
        appsList.removeAllViews();
        TextView wait = new TextView(this);
        wait.setText("読み込み中… (root の許可を求められたら「許可」してください)");
        wait.setTextColor(0xFF94A3B8);
        appsList.addView(wait);
        final android.content.Context app = getApplicationContext();
        new Thread(() -> {
            final java.util.Map<String, String> apps = AppKeeper.running(app);
            final java.util.Set<String> kept = AppKeeper.kept(app);
            ui.post(() -> {
                appsList.removeAllViews();
                if (apps == null) {
                    TextView t = new TextView(this);
                    t.setText("root が使えないため、ほかのアプリは見られません (Android の決まり)");
                    t.setTextColor(0xFFFCA5A5);
                    appsList.addView(t);
                    return;
                }
                // 「止めない」にしたが今は動いていないものも出す (解除できるように)
                java.util.Map<String, String> all = new java.util.TreeMap<>(apps);
                for (String p : kept) if (!all.containsKey(p)) all.put(p, p);
                if (all.isEmpty()) {
                    TextView t = new TextView(this);
                    t.setText("(動いているアプリはありません)");
                    t.setTextColor(0xFF64748B);
                    appsList.addView(t);
                }
                for (java.util.Map.Entry<String, String> e : all.entrySet()) {
                    appRow(e.getKey(), e.getValue(), apps.containsKey(e.getKey()), kept.contains(e.getKey()));
                }
            });
        }, "apps-load").start();
    }

    private void appRow(final String pkg, final String label, boolean runningNow, boolean keep) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.VERTICAL);
        row.setBackgroundColor(0xFF1E293B);
        row.setPadding(dp(12), dp(8), dp(12), dp(8));
        TextView t = new TextView(this);
        t.setText(label);
        t.setTextColor(0xFFFFFFFF);
        t.setTextSize(15);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        row.addView(t);
        TextView s = new TextView(this);
        s.setText(pkg + " · " + (runningNow ? "動いています" : "止まっています") + (keep ? " · 止めない" : ""));
        s.setTextColor(keep ? 0xFF86EFAC : 0xFF94A3B8);
        s.setTextSize(12);
        row.addView(s);
        LinearLayout buttons = new LinearLayout(this);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        buttons.setPadding(0, dp(6), 0, 0);
        Button sw = button("切り替え", 0xFF2563EB);
        sw.setOnClickListener(v -> {
            if (!AppKeeper.open(this, pkg)) Toast.makeText(this, "開けないアプリです", Toast.LENGTH_SHORT).show();
        });
        Button k = button(keep ? "止めない: 入" : "止めない: 切", keep ? 0xFF15803D : 0xFF475569);
        k.setOnClickListener(v -> {
            final android.content.Context app = getApplicationContext();
            k.setEnabled(false);
            new Thread(() -> {
                String msg;
                try {
                    msg = label + ": " + AppKeeper.setKept(app, pkg, !keep);
                } catch (java.io.IOException e) {
                    msg = e.getMessage();
                }
                final String m = msg;
                ui.post(() -> {
                    Toast.makeText(app, m, Toast.LENGTH_LONG).show();
                    loadApps();
                });
            }, "app-keep").start();
        });
        Button end = button("タスクの終了", 0xFF991B1B);
        end.setOnClickListener(v -> confirmEnd(label, "このアプリを強制停止します (am force-stop)。",
                () -> new Thread(() -> {
                    AppKeeper.forceStop(pkg);
                    ui.post(this::loadApps);
                }, "app-stop").start()));
        buttons.addView(sw, new LinearLayout.LayoutParams(0, dp(40), 1f));
        LinearLayout.LayoutParams lp1 = new LinearLayout.LayoutParams(0, dp(40), 1f);
        lp1.setMarginStart(dp(6));
        buttons.addView(k, lp1);
        LinearLayout.LayoutParams lp2 = new LinearLayout.LayoutParams(0, dp(40), 1f);
        lp2.setMarginStart(dp(6));
        buttons.addView(end, lp2);
        row.addView(buttons);
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rlp.bottomMargin = dp(8);
        appsList.addView(row, rlp);
    }

    private void confirmEnd(String name, String message, Runnable end) {
        new AlertDialog.Builder(this)
                .setTitle("「" + name + "」のタスクの終了")
                .setMessage(message + "\n保存していない内容は失われます。")
                .setPositiveButton("タスクの終了", (d, w) -> {
                    end.run();
                    ui.postDelayed(this::refresh, 300);
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }

    /** 仮想マシンは、まず安全なシャットダウンを頼む。止まらないときのために強制終了も選べる */
    private void confirmEndVm() {
        final android.content.Context app = getApplicationContext();
        new AlertDialog.Builder(this)
                .setTitle("仮想マシンのタスクの終了")
                .setMessage("「シャットダウン」は、中の OS に電源ボタンが押されたと伝えます (安全)。\n"
                        + "「強制終了」はすぐに止めます。保存していない内容は消え、ディスクが壊れることもあります。")
                .setPositiveButton("シャットダウン", (d, w) -> new Thread(() -> {
                    WinVm.powerdown(app);
                    ui.post(() -> Toast.makeText(app, "シャットダウンを伝えました", Toast.LENGTH_SHORT).show());
                }, "vm-powerdown").start())
                .setNeutralButton("強制終了", (d, w) -> new Thread(() -> {
                    WinVm.forceStop(app);
                    vmRunning = false;
                    ui.post(() -> Toast.makeText(app, "仮想マシンを強制終了しました", Toast.LENGTH_SHORT).show());
                }, "vm-force").start())
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private void confirmStopAll() {
        new AlertDialog.Builder(this)
                .setTitle("すべて終了")
                .setMessage("窓で動いているプログラム・コマンドプロンプトの中のプログラム・画面の上の表示・X11・"
                        + "ゲームの画面を終了します。コマンドプロンプト自体は残ります。")
                .setPositiveButton("すべて終了", (d, w) -> {
                    final android.content.Context app = getApplicationContext();
                    new Thread(() -> {
                        final String msg = StopAll.run(app);
                        ui.post(() -> {
                            Toast.makeText(app, msg, Toast.LENGTH_LONG).show();
                            refresh();
                        });
                    }, "stop-all").start();
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private static String elapsed(long since) {
        long s = Math.max(0, (System.currentTimeMillis() - since) / 1000);
        if (s < 60) return s + " 秒";
        if (s < 3600) return String.format(Locale.ROOT, "%d 分 %02d 秒", s / 60, s % 60);
        return String.format(Locale.ROOT, "%d 時間 %02d 分", s / 3600, (s / 60) % 60);
    }

    private Button button(String label, int color) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(0xFFFFFFFF);
        b.setTextSize(13);
        b.setBackgroundColor(color);
        return b;
    }

    private int dp(int v) {
        return (int) (v * getResources().getDisplayMetrics().density + 0.5f);
    }
}
