package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.Intent;
import android.net.Uri;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.Map;

/**
 * ゲームモード (Go・Python・Lua・シェルスクリプト): プログラムを、画面制御のできる文字端末の画面で
 * 動かす。カーソル移動や色を使って文字で描くゲーム (テトリスなど) が、そのまま遊べる。
 * 下に操作ボタンを並べ、矢印キーなどを送れるようにする。画面をタップすると文字も打てる。
 *
 * 起動の前に文法の誤りを調べ、誤りがあればプログラムは動かさずに、エラーとコードを画面に表示する。
 *
 * パソコンと同じく、この画面は「窓」で、プログラムはアプリ全体が持つ ({@link TermTask})。窓を閉じたり、
 * Android の □ で切り替えたりしてもプログラムは止まらない。止めるのは「タスクの終了」。
 * 窓は 1 つずつ別の「最近使ったアプリ」の項目になるので、いくつも同時に開いて切り替えられる。
 */
public class TermGameActivity extends Activity {

    /** 実行するファイル (アプリが読める場所にあるもの) */
    static final String EXTRA_FILE = "file";
    /** 元のファイルの場所 (言語の判定と表示用) */
    static final String EXTRA_ORIGIN = "origin";
    /** ファイルではなく、このコマンドをそのまま動かす (仮想マシンなど)。文法の確認はしない */
    static final String EXTRA_ARGV = "argv";
    /** EXTRA_ARGV と一緒に: 足す環境変数 ("名前=値") と、画面の題名 */
    static final String EXTRA_ENV = "env";
    static final String EXTRA_TITLE = "title";
    /**
     * このコマンド (シェルの 1 行) を、コマンドプロンプトと同じ環境 (PATH・wine・linux などの命令) で動かす。
     * デスクトップから登録したプログラムを動かすときに使う。文法の確認はしない
     */
    static final String EXTRA_COMMAND = "command";

    private final Handler ui = new Handler(Looper.getMainLooper());
    private FrameLayout stage;
    private TermView term;
    /** この窓が映しているタスク (起動前・起動できなかったときは null) */
    private volatile TermTask task;
    private String taskId;
    private volatile boolean closed;
    private boolean started;
    private String file, origin;
    private Lang lang;
    private String[] argv, extraEnv;
    private String command;

    /** 新しい窓を開く Intent (窓ごとに「最近使ったアプリ」の別の項目になる) */
    static Intent newWindow(android.content.Context c) {
        Intent i = new Intent(c, TermGameActivity.class)
                .setData(Uri.fromParts("brtask", TermTask.newId(), null))
                .addFlags(Intent.FLAG_ACTIVITY_NEW_DOCUMENT | Intent.FLAG_ACTIVITY_MULTIPLE_TASK);
        if (!(c instanceof Activity)) i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        return i;
    }

    /** そのタスクの窓を前に出す (窓を閉じていれば、開き直して映す) */
    static void switchTo(android.content.Context c, TermTask t) {
        Uri data = Uri.fromParts("brtask", t.id, null);
        ActivityManager am = (ActivityManager) c.getSystemService(ACTIVITY_SERVICE);
        if (am != null) {
            for (ActivityManager.AppTask at : am.getAppTasks()) {
                try {
                    Intent base = at.getTaskInfo().baseIntent;
                    if (base != null && data.equals(base.getData())) {
                        at.moveToFront();
                        return;
                    }
                } catch (IllegalArgumentException ignored) {
                    // その項目はもう無い
                }
            }
        }
        c.startActivity(new Intent(c, TermGameActivity.class).setData(data)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_DOCUMENT | Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        StopAll.register(this); // 「すべて終了」で閉じる
        Uri data = getIntent().getData();
        taskId = data != null && "brtask".equals(data.getScheme()) ? data.getSchemeSpecificPart() : TermTask.newId();
        TermTask existing = TermTask.get(taskId);
        if (existing != null) {
            // 閉じた窓を開き直した: 動いているタスクをそのまま映す
            task = existing;
            setTitle(existing.title);
            buildUi();
            term.attach(existing.screen);
            existing.setView(term);
            return;
        }
        file = getIntent().getStringExtra(EXTRA_FILE);
        origin = getIntent().getStringExtra(EXTRA_ORIGIN);
        argv = getIntent().getStringArrayExtra(EXTRA_ARGV);
        command = getIntent().getStringExtra(EXTRA_COMMAND);
        if (command != null) argv = new String[]{"/system/bin/sh"}; // 中身は起動のときに作る (run)
        extraEnv = getIntent().getStringArrayExtra(EXTRA_ENV);
        if (argv != null) {
            String title = getIntent().getStringExtra(EXTRA_TITLE);
            setTitle(title != null ? title : new File(argv[0]).getName());
        } else {
            if (origin == null) origin = file;
            lang = file == null ? null : Lang.of(origin);
            if (lang == null || lang.type != Lang.Type.TERM) {
                if (file == null) {
                    // 前に開いていた窓の項目から開いたが、そのタスクはもう終わっている (アプリが止められたなど)
                    setTitle("終了したタスク");
                    buildUi();
                    fail("このタスクはもう終了しています。「✕ 閉じる」で窓を閉じてください", 0);
                    return;
                }
                finish();
                return;
            }
            setTitle(new File(origin).getName());
        }
        buildUi();
        // 画面の大きさ (何文字ぶんか) が決まってからプログラムを起動する
        term.onReady = this::start;
    }

    @Override
    public void setTitle(CharSequence title) {
        super.setTitle(title);
        // 「最近使ったアプリ」の一覧に、窓ごとの名前を出す
        try {
            setTaskDescription(new ActivityManager.TaskDescription(String.valueOf(title)));
        } catch (RuntimeException ignored) {
            // 出せなくても動く
        }
    }

    private void buildUi() {

        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setBackgroundColor(0xFF000000);
        stage = new FrameLayout(this);
        term = new TermView(this, this::send, true);
        stage.addView(term);
        col.addView(stage, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        Button keyboard = GameKeys.button(this, "⌨");
        keyboard.setOnClickListener(v -> showKeyboard());
        // Esc・F1〜F12・Ctrl・Alt などのある専用キーボードに切り替える (長押しで設定)
        Button pro = GameKeys.button(this, "⌨ 専用キーボード");
        pro.setOnClickListener(v -> KeyboardSwitch.pick(this, this::showKeyboard));
        pro.setOnLongClickListener(v -> {
            startActivity(new android.content.Intent(this, KeyboardSettingsActivity.class));
            return true;
        });
        // 最小化: 窓を裏に回すだけ。プログラムは動き続ける (□ の一覧や「タスク」から戻れる)
        Button minimize = GameKeys.button(this, "▁ 最小化");
        minimize.setOnClickListener(v -> moveTaskToBack(true));
        Button tasks = GameKeys.button(this, "▤ タスク");
        tasks.setOnClickListener(v -> startActivity(new Intent(this, TaskManagerActivity.class)));
        Button close = GameKeys.button(this, "✕ 閉じる");
        close.setOnClickListener(v -> askClose());
        col.addView(GameKeys.bar(this, (k, down) -> {
            if (down) send(k.bytes);
        }, keyboard, pro, minimize, tasks, close));
        setContentView(col);
    }

    /** ✕: 終わっていれば窓を閉じる。動いていれば、パソコンと同じく「タスクの終了」か「窓だけ閉じる」かを選ぶ */
    private void askClose() {
        final TermTask t = task;
        if (t == null || t.exited()) {
            if (t != null) t.remove(this);
            finishAndRemoveTask();
            return;
        }
        if (!t.kept) {
            // タスク マネージャーの一時停止中に開いたもの: 窓を閉じるとプログラムも終わる
            t.end(this);
            finishAndRemoveTask();
            return;
        }
        new android.app.AlertDialog.Builder(this)
                .setTitle("「" + t.title + "」")
                .setMessage("プログラムはまだ動いています。\n\n"
                        + "・タスクの終了: プログラムを止めて、窓を閉じます\n"
                        + "・窓だけ閉じる: プログラムは裏で動き続けます。デスクトップの「▤ タスク」から、また開けます")
                .setPositiveButton("タスクの終了", (d, w) -> {
                    t.end(this);
                    finishAndRemoveTask();
                })
                .setNeutralButton("窓だけ閉じる", (d, w) -> finishAndRemoveTask())
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private void showKeyboard() {
        term.showKeyboard();
    }

    /** プログラムへ文字を送る (キー入力) */
    private void send(final String text) {
        TermTask t = task;
        if (t != null) t.send(text);
    }

    private void start() {
        if (started) return;
        started = true;
        final String lib = getApplicationInfo().nativeLibraryDir;
        final int cols = term.screen.cols, rows = term.screen.rows;
        if (argv != null) {
            new Thread(() -> run(lib, cols, rows), "term-run").start();
            return;
        }
        new Thread(() -> {
            if (!lang.available(lib)) {
                fail(lang.label + " の処理系は、この端末の CPU 用には入っていません", 0);
                return;
            }
            // 先に文法だけを調べる。誤りがあれば動かさずに、エラーとコードを見せる
            try {
                Process check = new ProcessBuilder(lang.checkArgv(lib, file))
                        .redirectErrorStream(true).start();
                check.getOutputStream().close();
                String out = new String(readAll(check.getInputStream()), StandardCharsets.UTF_8);
                if (check.waitFor() != 0) {
                    String msg = out.replace(file, new File(origin).getName()).trim();
                    fail(msg.isEmpty() ? "文法エラー" : msg, Lang.errorLine(msg));
                    return;
                }
            } catch (IOException e) {
                fail("起動できませんでした: " + e.getMessage(), 0);
                return;
            } catch (InterruptedException e) {
                return;
            }
            run(lib, cols, rows);
        }, "term-run").start();
    }

    private void run(String lib, int cols, int rows) {
        List<String> cmd;
        if (command != null) {
            // コマンドプロンプトと同じ環境を作ってから動かす (環境を作る処理はファイルを書くので、ここで)
            // アプリを更新したあとなら、起動用のスクリプト (wine など) を今の場所に合わせて作り直してから
            MainActivity.prepareRuntime(this, true);
            File rc = MainActivity.writeShellRc(this);
            String rcs = rc == null ? "" : "[ -r " + MainActivity.sq(rc.getAbsolutePath()) + " ] && . "
                    + MainActivity.sq(rc.getAbsolutePath()) + "; ";
            cmd = new java.util.ArrayList<>(java.util.Arrays.asList("/system/bin/sh", "-c",
                    MainActivity.shellEnv(this) + "; " + rcs + "cd \"$HOME\" 2>/dev/null; " + command));
        } else {
            cmd = argv != null ? new java.util.ArrayList<>(java.util.Arrays.asList(argv)) : lang.argv(lib, file);
        }
        // 疑似端末を挟む。これが無いと、1 文字ずつのキー入力や画面の大きさの取得ができない
        File pty = new File(lib, "libptyrun.so");
        if (pty.isFile()) cmd.add(0, pty.getAbsolutePath());
        ProcessBuilder pb = new ProcessBuilder(cmd).redirectErrorStream(true);
        Map<String, String> env = pb.environment();
        env.put("BR_COLS", String.valueOf(cols));
        env.put("BR_ROWS", String.valueOf(rows));
        env.put("BR_TERM", "xterm-256color");
        env.put("TERM", "xterm-256color");
        env.put("COLUMNS", String.valueOf(cols));
        env.put("LINES", String.valueOf(rows));
        env.put("HOME", new File(getFilesDir(), "home").getAbsolutePath());
        env.put("TMPDIR", getCacheDir().getAbsolutePath());
        env.put("BR_NATIVE", lib);
        // 本物の Swift (「追加機能」から入れる) が入っていれば、.swift はそちらで動く
        env.put("BR_SWIFT", SwiftToolchain.script(this).getAbsolutePath());
        env.put("BR_PWSH", PowerShell.script(this).getAbsolutePath());
        // コマンドプロンプトと同じく、登録したプログラムと同梱のコマンド (br・7z・yara) を使えるように
        String path = env.get("PATH");
        env.put("PATH", new File(getFilesDir(), "bin").getAbsolutePath() + ":"
                + Tools.install(this).getAbsolutePath() + (path == null ? "" : ":" + path));
        Control control = Control.get(this);
        if (control != null) env.put("BR_API", control.address());
        GameHost game = GameHost.get(this);
        if (game != null) env.put("BR_DISPLAY", game.address());
        if (extraEnv != null) {
            for (String kv : extraEnv) {
                int eq = kv.indexOf('=');
                if (eq > 0) env.put(kv.substring(0, eq), kv.substring(eq + 1));
            }
        }
        File dir = origin == null ? null : new File(origin).getParentFile();
        pb.directory(dir != null && dir.canRead() ? dir : new File(getFilesDir(), "home"));
        if (closed) return; // 起動の前に窓を閉じた
        // プログラムは窓ではなくタスクが持つ (窓を閉じても止まらない)
        // タスク マネージャーを一時停止しているときは一覧に残さず、窓を閉じたら終わらせる
        final TermTask t = TermTask.create(taskId, String.valueOf(getTitle()), cols, rows, !TermTask.paused(this));
        try {
            t.start(pb, this);
        } catch (IOException e) {
            t.remove(this);
            fail("起動できませんでした: " + e.getMessage(), 0);
            return;
        }
        task = t;
        ui.post(() -> {
            if (closed) return;
            term.attach(t.screen);
            t.setView(term);
            // 裏に回っても Android に止められないよう、常駐を始める (前面にいるうちに)
            KeepAliveService.ensureForTasks(getApplicationContext());
        });
    }

    /** プログラムを動かせなかった: エラーの内容と、(分かれば) その行に印を付けたコードを画面に出す */
    private void fail(final String message, final int line) {
        String source;
        try {
            source = file == null ? "" : WebGameActivity.readText(new File(file));
        } catch (IOException e) {
            source = "";
        }
        final String code = source;
        ui.post(() -> {
            if (closed) return;
            LinearLayout box = new LinearLayout(this);
            box.setOrientation(LinearLayout.VERTICAL);
            box.setBackgroundColor(0xFF1A0B10);
            TextView head = new TextView(this);
            head.setText("⚠ " + message);
            head.setTextColor(0xFFFFFFFF);
            head.setTextSize(13);
            head.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
            head.setBackgroundColor(0xFFB91C1C);
            head.setTextIsSelectable(true);
            head.setPadding(GameKeys.dp(this, 12), GameKeys.dp(this, 10), GameKeys.dp(this, 12),
                    GameKeys.dp(this, 10));
            box.addView(head);
            final ScrollView sv = new ScrollView(this);
            LinearLayout lines = new LinearLayout(this);
            lines.setOrientation(LinearLayout.VERTICAL);
            String[] rows = code.split("\n", -1);
            View target = null;
            for (int i = 0; i < rows.length && i < 3000; i++) {
                TextView t = new TextView(this);
                t.setText(String.format(java.util.Locale.ROOT, "%4d  %s", i + 1,
                        rows[i].replace("\t", "    ")));
                t.setTypeface(Typeface.MONOSPACE);
                t.setTextSize(12);
                t.setTextColor(i + 1 == line ? 0xFFFFFFFF : 0xFFD1D5DB);
                if (i + 1 == line) {
                    t.setBackgroundColor(0xFF7F1D1D);
                    target = t;
                }
                t.setPadding(GameKeys.dp(this, 8), 0, GameKeys.dp(this, 8), 0);
                lines.addView(t);
            }
            sv.addView(lines);
            box.addView(sv, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
            stage.removeAllViews();
            stage.addView(box);
            final View hit = target;
            if (hit != null) sv.post(() -> sv.scrollTo(0, Math.max(0, hit.getTop() - sv.getHeight() / 3)));
        });
    }

    private static byte[] readAll(InputStream in) throws IOException {
        ByteArrayOutputStream bo = new ByteArrayOutputStream();
        byte[] buf = new byte[8192];
        int n;
        while ((n = in.read(buf)) > 0 && bo.size() < 256 * 1024) bo.write(buf, 0, n);
        return bo.toByteArray();
    }

    @Override
    protected void onDestroy() {
        closed = true;
        // 窓を閉じても、プログラムは止めない (止めるのは「タスクの終了」)。終わっていたタスクは一覧から消す
        TermTask t = task;
        if (t != null) {
            if (term != null) t.clearView(term);
            if (!t.kept && !isChangingConfigurations()) t.end(this); // 一時停止中に開いたもの: 窓と一緒に終わる
            else if (t.exited() && isFinishing()) t.remove(this);
        }
        super.onDestroy();
    }
}
