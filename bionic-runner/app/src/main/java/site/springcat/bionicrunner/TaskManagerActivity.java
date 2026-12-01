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
    private TextView summary;
    /** 仮想マシンが動いているか (確かめるのに少しかかるので、別スレッドで調べた結果を覚えておく) */
    private volatile boolean vmRunning;
    private volatile String vmName;
    private boolean visible;

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            if (!visible) return;
            refresh();
            ui.postDelayed(this, 2000);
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
            ui.postDelayed(this, 3000);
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

        ScrollView sv = new ScrollView(this);
        list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        sv.addView(list);
        col.addView(sv, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        TextView note = new TextView(this);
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
        desktop.setOnClickListener(v -> startActivity(new Intent(this, DesktopActivity.class)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)));
        Button close = button("閉じる", 0xFF334155);
        close.setOnClickListener(v -> finish());
        row.addView(stopAll, new LinearLayout.LayoutParams(0, dp(48), 1f));
        row.addView(desktop, new LinearLayout.LayoutParams(0, dp(48), 1f));
        row.addView(close, new LinearLayout.LayoutParams(0, dp(48), 1f));
        col.addView(row);
        setContentView(col);
    }

    @Override
    protected void onResume() {
        super.onResume();
        visible = true;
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
        if (MainActivity.promptAlive()) {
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
