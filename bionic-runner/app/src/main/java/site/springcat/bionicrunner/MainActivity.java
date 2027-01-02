package site.springcat.bionicrunner;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.text.Editable;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.widget.Button;
import android.widget.EditText;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Arrays;
import java.util.List;

public class MainActivity extends Activity {

    /** デスクトップ画面から頼まれる操作 */
    static final String ACTION_RUN = "run";
    /** 管理者 (root) として実行 */
    static final String ACTION_RUN_ADMIN = "runAdmin";
    static final String ACTION_PICK_EXEC = "pickExec";
    static final String ACTION_PICK_APK = "pickApk";
    static final String ACTION_AI = "ai";
    /** content:// の URI を、ファイルを開いたときと同じ流れ (検査 → インストール・登録) で開く */
    static final String ACTION_OPEN_URI = "openUri";
    /** ソースのファイルを実行する (エクスプローラーの「実行」から)。名前 = ファイルの場所、引数 = モード */
    static final String ACTION_RUN_FILE = "runFile";
    /** Windows のプログラム (exe) を Wine で動かす (エクスプローラーの「Wine で実行」から)。名前 = ファイルの場所 */
    static final String ACTION_WINE = "wine";

    /**
     * デスクトップ画面からの依頼 {操作, 登録名, 引数}。Intent の extra ではなく同じプロセス内の
     * 変数で渡す。この画面は「アプリで開く」用に外部公開しているので、Intent で受けると
     * 他のアプリが root シェルに任意のコマンドを流せてしまうため。
     */
    private static final java.util.ArrayList<String[]> pendingRequests = new java.util.ArrayList<>();

    /**
     * 依頼を順番待ちに入れる (シェルの起動を待っている実行の依頼があっても、上書きして消さない)。
     * action が null なら、待っている依頼をすべて取り消す
     */
    static synchronized void setPending(String action, String name, String args) {
        if (action == null) {
            pendingRequests.clear();
            return;
        }
        if (pendingRequests.size() >= 8) pendingRequests.remove(0); // 古すぎる依頼は捨てる
        pendingRequests.add(new String[]{action, name, args});
    }

    /** 今すぐ扱える依頼をいちばん古いものから 1 つ取り出す。実行の依頼は、シェルが立ち上がるまで取っておく */
    private static synchronized String[] takePending(boolean shellReady) {
        for (int i = 0; i < pendingRequests.size(); i++) {
            String[] p = pendingRequests.get(i);
            boolean needsShell = ACTION_RUN.equals(p[0]) || ACTION_RUN_ADMIN.equals(p[0]) || ACTION_RUN_FILE.equals(p[0])
                    || ACTION_WINE.equals(p[0]);
            if (needsShell && !shellReady) continue;
            return pendingRequests.remove(i);
        }
        return null;
    }

    private static final int REQ_PICK_EXEC = 1;
    private static final int REQ_PICK_APK = 2;
    private static final int REQ_PICK_YARA_TARGET = 4;

    /** 「ファイルをスキャン」で対象を選んでいる間の YARA ルール (一時ファイル) とその名前 */
    private File yaraRule;
    private String yaraRuleName;
    private static final int REQ_STORAGE = 3;

    /** 画面に保持する出力の上限 (文字数)。超えたら古い方から捨てる */
    private static final int MAX_OUTPUT = 120_000;
    private static final int TRIM_TO = 80_000;



    private final Handler ui = new Handler(Looper.getMainLooper());
    private final StringBuilder pending = new StringBuilder();
    private boolean flushScheduled;

    private TextView status;
    private TextView output;
    private ScrollView scroll;
    /** 全画面で描くプログラムを表示する文字端末の画面 (ふだんは隠れていて、ログ表示が見えている) */
    private View fullBox;
    private TermView fullTerm;
    /** 出力を読み解いて、ログ表示と全画面に振り分ける */
    private AnsiLog ansi;
    /** 全画面モードに入ったのが代替画面 (ESC[?1049h) か */
    private boolean fullAlt;
    /** 文字端末の画面がまだできていない (画面の大きさが決まる前) うちに届いた全画面の出力 */
    private final StringBuilder fullPending = new StringBuilder();
    /** 疑似端末の大きさ (ptyrun の既定)。全画面で描くプログラムは、この大きさの画面だと思って描く */
    private static final int PTY_COLS = 80, PTY_ROWS = 24;
    private EditText input;

    private RootShell shell;
    /** いまのシェルの出力の行き先 (窓を閉じて預けたシェルを、次の窓が引き継ぐときに付け替える) */
    private Route route;
    /** 「タスクの終了」で閉じる: 窓を閉じるときにシェルも止める */
    private boolean endShellOnClose;

    /**
     * シェルの出力の行き先。窓 (この画面) が閉じているあいだは出力をため、次に開いた窓が引き継ぐ。
     * パソコンと同じく、コマンドプロンプトは窓を閉じても (□ で一覧から消しても) 止まらない。
     */
    private static final class Route {
        private volatile MainActivity act;
        private volatile int gen;
        RootShell shell;
        private final StringBuilder kept = new StringBuilder();
        CharSequence log;
        String status;
        int statusColor;

        Route(MainActivity a, int gen) {
            act = a;
            this.gen = gen;
        }

        MainActivity target() {
            MainActivity a = act;
            return a != null && a.shellGeneration == gen && a.route == this ? a : null;
        }

        void keep(String text) {
            synchronized (kept) {
                kept.append(text);
                if (kept.length() > 256 * 1024) kept.delete(0, kept.length() - 192 * 1024);
            }
        }

        String takeKept() {
            synchronized (kept) {
                String t = kept.toString();
                kept.setLength(0);
                return t;
            }
        }
    }

    /** 窓を閉じて預けているシェル (無ければ null) */
    private static Route parked;
    /** いま窓に映っているシェル */
    private static Route shown;

    /** コマンドプロンプトのシェルが動いているか (窓を閉じて預けているものも含む) */
    static synchronized boolean promptAlive() {
        Route r = shown != null ? shown : parked;
        return r != null && r.shell != null && r.shell.isAlive();
    }

    /**
     * タスク マネージャーに出すか: 窓を閉じて預けているシェルは出す。いま窓に映っているシェルは、
     * タスク マネージャーを一時停止しているときは出さない (窓を閉じると終わるので)
     */
    static synchronized boolean promptListed() {
        if (parked != null && parked.shell != null && parked.shell.isAlive()) return true;
        return !TermTask.pausedNow() && shown != null && shown.shell != null && shown.shell.isAlive();
    }

    /** バッテリー最適化モードにしたとき: 窓を閉じて預けているシェルを終了する (窓に映っているものはそのまま) */
    static void releaseParked(android.content.Context c) {
        Route p;
        synchronized (MainActivity.class) {
            p = parked;
            parked = null;
        }
        if (p != null && p.shell != null) p.shell.close();
        KeepAliveService.tasksChanged(c.getApplicationContext());
    }

    /** タスク マネージャーの「タスクの終了」: シェル (と中で動いているもの) を止め、窓も閉じる */
    static void endPrompt(android.content.Context c) {
        Route p, v;
        synchronized (MainActivity.class) {
            p = parked;
            v = shown;
            parked = null;
        }
        if (p != null && p.shell != null) p.shell.close();
        MainActivity a = v == null ? null : v.act;
        if (a != null) {
            a.runOnUiThread(() -> {
                a.endShellOnClose = true;
                a.finishAndRemoveTask();
            });
        } else if (v != null && v.shell != null) {
            v.shell.close();
        }
        KeepAliveService.tasksChanged(c.getApplicationContext());
    }

    /** 前の窓が預けたシェルがあれば引き継ぐ。引き継いだら真 */
    private boolean adoptParkedShell() {
        Route r;
        synchronized (MainActivity.class) {
            r = parked;
            parked = null;
        }
        if (r == null || r.shell == null || !r.shell.isAlive()) return false;
        shell = r.shell;
        route = r;
        r.gen = ++shellGeneration;
        r.act = this;
        synchronized (MainActivity.class) {
            shown = r;
        }
        if (r.log != null) output.setText(r.log, TextView.BufferType.EDITABLE);
        r.log = null;
        if (r.status != null) setStatus(r.status, r.statusColor);
        note("前に開いていたコマンドプロンプトの続きです (窓を閉じても、中のプログラムは動き続けていました)");
        String kept = r.takeKept();
        if (!kept.isEmpty()) appendOutput(kept);
        shellReady = true;
        return true;
    }
    /** シェルの起動と初期設定が済み、コマンドを送ってよい状態か (UI スレッドだけが触る) */
    private boolean shellReady;
    private int shellGeneration;

    private File binDir;
    private File homeDir;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        // 分割 APK を root なしで入れるときの、Android からの結果 (確認の画面を出す・結果を伝える)
        android.content.IntentFilter installFilter = new android.content.IntentFilter(INSTALL_RESULT);
        if (Build.VERSION.SDK_INT >= 33) registerReceiver(installReceiver, installFilter, RECEIVER_NOT_EXPORTED);
        else registerReceiver(installReceiver, installFilter);
        appContext = getApplicationContext();
        binDir = new File(getFilesDir(), "bin");
        homeDir = new File(getFilesDir(), "home");
        binDir.mkdirs();
        homeDir.mkdirs();
        // 前の版で登録した Linux の実行ファイルの名前に、種類の拡張子 (.Belf・.Gelf・.elf) を付け直す
        final int renamed = ElfName.migrate(this);
        // x86_64 などのエミュレータ用の起動スクリプトを、今の版の形 (Box64 対応) に作り直す
        // あわせて、Box64 が自分を起動し直すときのリンクと、wine コマンドの中身も今の版に合わせる
        // (glibc 用の起動スクリプトは、シェルより先に下で作り直す)
        new Thread(() -> prepareRuntime(getApplicationContext(), false), "emu-wrappers").start();
        if (renamed > 0) {
            ui.post(() -> note("登録済みの Linux の実行ファイル " + renamed + " 個の名前に、種類の拡張子"
                    + " (bionic 用は .Belf、glibc 用は .Gelf、そのほかは .elf) を付けました"));
        }
        // 前回、展開の途中で止められて残った仮の展開先を片付ける
        if (savedInstanceState == null) Archive.cleanStaging(getFilesDir());
        SevenZip.init(getApplicationInfo().nativeLibraryDir);
        buildUi();
        // glibc 用プログラムの起動スクリプトを今の版の作りに合わせて作り直してから、シェルを起動する
        Glibc.rewriteWrappers(this);
        // 前に「root のシェルでは作業領域に入れない」と分かった端末では、最初から root を使わない
        if (!adoptParkedShell()) startShell(Prefs.shellNoRoot(this) || Prefs.shellPseudo(this));
        handleViewIntent(getIntent());
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        handleViewIntent(intent);
    }

    @Override
    protected void onResume() {
        super.onResume();
        consumePending();
        Tutorial.attach(this); // 使い方の案内中なら、ネコの案内を出す
        // 裏に回っても Android に止められないよう、常駐を始める (前面にいるうちに)
        KeepAliveService.ensureForTasks(getApplicationContext());
    }

    private void consumePending() {
        // 「起動中」や「これから起動し直す」シェルには渡さない。渡すと、そのシェルと一緒に依頼が消える
        String[] p = takePending(shellReady && shell != null && shell.isAlive());
        if (p == null) return;
        switch (p[0]) {
            case ACTION_PICK_EXEC:
                pick(REQ_PICK_EXEC, "*/*");
                break;
            case ACTION_PICK_APK:
                pick(REQ_PICK_APK, "application/vnd.android.package-archive");
                break;
            case ACTION_AI:
                startActivity(new Intent(this, AiMakeActivity.class));
                break;
            case ACTION_OPEN_URI:
                if (p.length > 1 && p[1] != null) openUri(Uri.parse(p[1]));
                break;
            case ACTION_RUN_FILE:
                sendLine("__br_run " + sq(p[2] == null ? "" : p[2]) + " " + sq(p[1]));
                break;
            case ACTION_WINE:
                runWine(p[1]);
                break;
            case ACTION_RUN_ADMIN: {
                File af = new File(binDir, safeName(p[1]));
                if (af.isFile()) {
                    runAsAdmin(af, p[2] == null ? "" : p[2]);
                } else {
                    note("見つかりません: " + p[1]);
                }
                break;
            }
            case ACTION_RUN:
                File f = new File(binDir, safeName(p[1]));
                if (f.isFile()) {
                    run(f, p[2] == null ? "" : p[2]);
                } else {
                    note("見つかりません: " + p[1]);
                }
                break;
            default:
                break;
        }
    }

    @Override
    protected void onDestroy() {
        try {
            unregisterReceiver(installReceiver);
        } catch (IllegalArgumentException ignored) {
            // 登録していない
        }
        Route r = route;
        // タスク マネージャーの一時停止中は預けない (窓を閉じるとシェルも終わる。画面の回転などで作り直すときは預ける)
        boolean keep = !TermTask.paused(this) || isChangingConfigurations();
        if (keep && shell != null && shell.isAlive() && !endShellOnClose && r != null && r.shell == shell) {
            // パソコンと同じく、窓を閉じてもシェルと中のプログラムは止めない。次に開いた窓が引き継ぐ
            r.log = new android.text.SpannableStringBuilder(output.getText());
            r.status = String.valueOf(status.getText());
            r.statusColor = status.getCurrentTextColor();
            r.act = null;
            synchronized (MainActivity.class) {
                if (parked != null && parked != r && parked.shell != null) parked.shell.close();
                parked = r;
                if (shown == r) shown = null;
            }
        } else {
            synchronized (MainActivity.class) {
                if (shown == r) shown = null;
            }
            if (shell != null) shell.close();
        }
        shellGeneration++;
        KeepAliveService.tasksChanged(getApplicationContext());
        if (webRun != null) {
            // 実行モードで動かしていたページを止める
            ui.removeCallbacks(webRunTimeout);
            webRun.destroy();
            webRun = null;
        }
        if (webRunLocal != null) {
            webRunLocal.stop();
            webRunLocal = null;
        }
        super.onDestroy();
    }

    // ------------------------------------------------------------------ 画面

    private int dp(float v) {
        return Math.round(TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()));
    }

    private void buildUi() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.BLACK);

        status = new TextView(this);
        status.setPadding(dp(12), dp(8), dp(12), dp(8));
        status.setTextSize(13);
        status.setBackgroundColor(0xFF111418);
        root.addView(status, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setPadding(dp(4), 0, dp(4), 0);
        bar.addView(barButton("デスクトップ", v ->
                startActivity(new Intent(this, DesktopActivity.class)
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))));
        bar.addView(barButton("ファイル", v ->
                startActivity(new Intent(this, FilesActivity.class)
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))));
        bar.addView(barButton("実行ファイル", v -> pick(REQ_PICK_EXEC, "*/*")));
        bar.addView(barButton("APKインストール",
                v -> pick(REQ_PICK_APK, "application/vnd.android.package-archive")));
        bar.addView(barButton("AIに作らせる", v -> startActivity(new Intent(this, AiMakeActivity.class))));
        bar.addView(barButton("登録済み", v -> showRegistered()));
        bar.addView(barButton("中断 ^C", v -> {
            cancelPasted();
            if (webRun != null) stopWebRun(130, "中断しました");
            else if (shell != null) shell.interrupt();
        }));
        // Esc・F1〜F12・Ctrl・Alt などのある専用キーボードに切り替える (長押しで設定)
        Button kb = barButton("⌨ 専用キーボード", v -> KeyboardSwitch.pick(this, () -> {
            input.requestFocus();
        }));
        kb.setOnLongClickListener(v -> {
            startActivity(new Intent(this, KeyboardSettingsActivity.class));
            return true;
        });
        bar.addView(kb);
        bar.addView(barButton("再起動", v -> startShell()));
        // 動いているもの (ほかの窓のプログラム・X11 など) の一覧。切り替えと「タスクの終了」ができる
        Button tasksButton = barButton("▤ タスク", v -> startActivity(new Intent(this, TaskManagerActivity.class)));
        Tutorial.mark("main.tasks", tasksButton);
        bar.addView(tasksButton);
        // パソコンの「タスクの終了」: シェルと中のプログラムを止めて、窓を閉じる。
        // (□ で一覧から消したり、窓を閉じたりしただけでは止まらない)
        bar.addView(barButton("✕ 終了", v -> new android.app.AlertDialog.Builder(this)
                .setTitle("コマンドプロンプトのタスクの終了")
                .setMessage("シェルと、その中で動いているプログラムを止めて、窓を閉じます。")
                .setPositiveButton("タスクの終了", (d, w) -> {
                    endShellOnClose = true;
                    finishAndRemoveTask();
                })
                .setNegativeButton("キャンセル", null)
                .show()));
        bar.addView(barButton("消去", v -> output.setText("")));
        bar.addView(barButton("権限", v -> requestStorageAccess()));
        bar.addView(barButton("root で実行", v -> askRootCommand()));
        bar.addView(barButton("root 確認", v -> checkRoot()));
        HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.setHorizontalScrollBarEnabled(false);
        hs.setBackgroundColor(0xFF111418);
        hs.addView(bar);
        root.addView(hs, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        output = new TextView(this);
        output.setTypeface(Typeface.MONOSPACE);
        output.setTextSize(12);
        output.setTextColor(0xFFE5E7EB);
        output.setPadding(dp(8), dp(8), dp(8), dp(8));
        output.setTextIsSelectable(true);
        output.setText("", TextView.BufferType.EDITABLE);
        scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.addView(output, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        // ログ表示と、全画面で描くプログラム用の文字端末の画面を同じ場所に重ねる。
        // 文字端末は隠しておくだけで、大きさは決めておく (画面の準備が切り替えに間に合うように)
        android.widget.FrameLayout outputArea = new android.widget.FrameLayout(this);
        outputArea.addView(scroll);
        fullTerm = new TermView(this, reply -> {
            // 端末への問い合わせ (カーソル位置など) の答えを、プログラムへ返す
            if (shell != null) shell.sendRaw(reply);
        }, false);
        fullTerm.setFixedSize(PTY_COLS, PTY_ROWS);
        fullTerm.onReady = () -> {
            if (fullPending.length() > 0) {
                fullTerm.screen.feed(fullPending.toString());
                fullPending.setLength(0);
                fullTerm.invalidate();
            }
        };
        android.widget.FrameLayout termWrap = new android.widget.FrameLayout(this);
        termWrap.setBackgroundColor(Color.BLACK);
        termWrap.addView(fullTerm);
        Button backToLog = new Button(this, null, android.R.attr.borderlessButtonStyle);
        backToLog.setText("ログに戻る");
        backToLog.setAllCaps(false);
        backToLog.setTextSize(12);
        backToLog.setTextColor(Color.WHITE);
        backToLog.setBackgroundColor(0x99374151);
        backToLog.setOnClickListener(v -> ansi.leaveFull());
        termWrap.addView(backToLog, new android.widget.FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(36), Gravity.BOTTOM | Gravity.END));
        termWrap.setVisibility(View.INVISIBLE);
        fullBox = termWrap;
        outputArea.addView(termWrap);
        ansi = new AnsiLog(new AnsiLog.Sink() {
            @Override
            public void text(String s, int fg, int bg, boolean bold) {
                appendLog(s, fg, bg, bold);
            }

            @Override
            public void clearLog() {
                output.setText("", TextView.BufferType.EDITABLE);
            }

            @Override
            public void enterFull(boolean altScreen) {
                showFull(altScreen);
            }

            @Override
            public void full(String raw) {
                feedFull(raw);
            }

            @Override
            public void exitFull() {
                hideFull();
            }

            @Override
            public void prompt() {
                // 前のコマンドが終わった: 貼り付けた複数行の、次の行を送る
                ui.post(MainActivity.this::sendNextPasted);
            }
        });
        root.addView(outputArea, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        LinearLayout line = new LinearLayout(this);
        line.setOrientation(LinearLayout.HORIZONTAL);
        line.setGravity(Gravity.CENTER_VERTICAL);
        line.setBackgroundColor(0xFF111418);
        line.setPadding(dp(8), 0, dp(4), 0);
        input = new EditText(this);
        input.setTypeface(Typeface.MONOSPACE);
        input.setTextSize(14);
        input.setSingleLine(true);
        input.setHint("コマンド / プログラムへの入力");
        input.setInputType(InputType.TYPE_CLASS_TEXT
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
                | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD);
        input.setImeOptions(EditorInfo.IME_ACTION_SEND | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        // 複数行を貼り付けたら (Termux と同じように) 1 行ずつ実行する。1 行目が終わって
        // プロンプトに戻ってから 2 行目を送る (前のコマンドが 2 行目を入力として読んでしまわないように)
        input.setFilters(new android.text.InputFilter[]{(source, start, end, dest, dstart, dend) -> {
            String added = source.subSequence(start, end).toString();
            if (added.indexOf('\n') < 0 && added.indexOf('\r') < 0) return null;
            String all = dest.subSequence(0, dstart) + added + dest.subSequence(dend, dest.length());
            ui.post(() -> pasteLines(all));
            return dest.subSequence(dstart, dend); // 入力欄はいったんそのまま (すぐ空にする)
        }});
        input.setOnEditorActionListener((v, actionId, event) -> {
            boolean enter = event != null && event.getKeyCode() == KeyEvent.KEYCODE_ENTER
                    && event.getAction() == KeyEvent.ACTION_DOWN;
            if (actionId == EditorInfo.IME_ACTION_SEND || enter) {
                submitInput();
                return true;
            }
            // ENTER の ACTION_UP も消費しておく (二重送信と改行挿入を防ぐ)
            return event != null && event.getKeyCode() == KeyEvent.KEYCODE_ENTER;
        });
        line.addView(input, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        // 使い方の案内で「ここに打ってね」と示す場所 (入力欄と送信ボタン)
        Tutorial.mark("main.input", line);
        Button send = new Button(this, null, android.R.attr.borderlessButtonStyle);
        send.setText("送信");
        send.setTextColor(0xFF4ADE80);
        send.setOnClickListener(v -> submitInput());
        line.addView(send);
        root.addView(line, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        setContentView(root);
    }

    /**
     * キーボード (専用キーボードや、つないだキーボード) のキーを、実行中のプログラムへ送る。
     * Ctrl+C は中断。F1〜F12・Esc・Tab・↑↓・PgUp/PgDn・Ctrl や Alt の組み合わせは、xterm と同じ
     * バイト列にして送る。入力欄の編集に使うキー (←→・Home・End・Backspace・Enter・Ctrl+V などの
     * 貼り付け) と普通の文字は、これまでどおり入力欄に入る。全画面の表示中で入力欄が空なら、
     * ←→・Backspace などもプログラムへ送る (vim などの操作のため)。打った内容はどこにも残さない
     */
    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        if (terminalKey(e)) return true;
        return super.dispatchKeyEvent(e);
    }

    private boolean terminalKey(KeyEvent e) {
        if (shell == null || input == null || !input.hasFocus()) return false;
        int code = e.getKeyCode();
        if (code == KeyEvent.KEYCODE_BACK || KeyEvent.isModifierKey(code)
                || code == KeyEvent.KEYCODE_VOLUME_UP || code == KeyEvent.KEYCODE_VOLUME_DOWN) {
            return false;
        }
        boolean ctrl = e.isCtrlPressed(), alt = e.isAltPressed(), meta = e.isMetaPressed();
        boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
        boolean full = fullBox != null && fullBox.getVisibility() == View.VISIBLE;
        boolean lineEmpty = input.getText().length() == 0;
        // Ctrl+C: 実行中のコマンドを中断 (入力欄で文字を選んでいるときは、これまでどおりコピー)
        if (ctrl && !alt && !meta && code == KeyEvent.KEYCODE_C && (full || !input.hasSelection())) {
            if (down && e.getRepeatCount() == 0) {
                cancelPasted();
                if (webRun != null) stopWebRun(130, "中断しました");
                else shell.interrupt();
            }
            return true;
        }
        boolean plain = !ctrl && !alt && !meta;
        boolean editKey = code == KeyEvent.KEYCODE_DPAD_LEFT || code == KeyEvent.KEYCODE_DPAD_RIGHT
                || code == KeyEvent.KEYCODE_MOVE_HOME || code == KeyEvent.KEYCODE_MOVE_END
                || code == KeyEvent.KEYCODE_DEL || code == KeyEvent.KEYCODE_FORWARD_DEL
                || code == KeyEvent.KEYCODE_ENTER || code == KeyEvent.KEYCODE_NUMPAD_ENTER;
        if (plain && editKey) {
            // 入力欄の編集に使う。全画面のときは、入力欄が空なら (Enter 以外は) プログラムへ送る
            boolean enter = code == KeyEvent.KEYCODE_ENTER || code == KeyEvent.KEYCODE_NUMPAD_ENTER;
            if (!full || !lineEmpty || enter) return false;
        }
        // 入力欄の切り取り・コピー・貼り付け・全選択・元に戻す
        if (ctrl && !alt && !meta && (code == KeyEvent.KEYCODE_V || code == KeyEvent.KEYCODE_X
                || code == KeyEvent.KEYCODE_A || code == KeyEvent.KEYCODE_Z) && !full) {
            return false;
        }
        // 普通の文字 (Shift だけ付いたものも) は入力欄へ
        if (plain && code != KeyEvent.KEYCODE_TAB && code != KeyEvent.KEYCODE_ESCAPE
                && e.getUnicodeChar() != 0) {
            return false;
        }
        String seq = KeySeq.encode(e, fullTerm != null && fullTerm.screen != null && fullTerm.screen.appCursor);
        if (seq == null) return false;
        if (down) shell.sendRaw(seq);
        return true;
    }

    private Button barButton(String label, View.OnClickListener l) {
        Button b = new Button(this, null, android.R.attr.borderlessButtonStyle);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(13);
        b.setTextColor(0xFFE5E7EB);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setPadding(dp(10), 0, dp(10), 0);
        b.setOnClickListener(l);
        return b;
    }

    private void setStatus(String text, int color) {
        status.setText(text);
        status.setTextColor(color);
    }

    /** アプリ自身からのお知らせ (シェルの出力と区別するため » を付ける) */
    // 「inaccessible or not found」の原因を最後に調べた名前と時刻 (同じものを何度も調べない)
    private String lastNotFound;
    private long lastNotFoundAt;

    /**
     * シェルの出力に「inaccessible or not found」が出たら、名前の挙がったコマンドやファイルを調べて、
     * 本当の原因と直し方を表示する (この文言は、見つからないときも実行できないときも同じで、
     * 文言だけでは原因が分からないため)。
     */
    private void watchNotFound(String text) {
        if (!text.contains("not found")) return;
        final String[] hit = NotFoundDoctor.find(text);
        if (hit == null) return;
        long now = android.os.SystemClock.elapsedRealtime();
        String key = hit[0] + "|" + hit[2];
        synchronized (this) {
            if (key.equals(lastNotFound) && now - lastNotFoundAt < 10_000) return;
            lastNotFound = key;
            lastNotFoundAt = now;
        }
        final boolean root = shell != null && shell.isRoot();
        final String[] path = {binDir.getAbsolutePath(), Tools.dir(this).getAbsolutePath(),
                "/system/bin", "/system/xbin", "/vendor/bin", "/product/bin"};
        new Thread(() -> {
            String why = NotFoundDoctor.diagnose(this, hit[2], hit[0], path, root);
            note("[診断] " + why);
        }, "not-found").start();
    }

    private void note(String text) {
        appendOutput("» " + text + "\n");
    }

    /** どのスレッドからでも呼べる。出力が大量でも UI が詰まらないよう、まとめて反映する */
    private void appendOutput(String text) {
        text = takeRunRequests(text);
        if (text.isEmpty()) return;
        synchronized (pending) {
            pending.append(text);
            if (pending.length() > MAX_OUTPUT) {
                pending.delete(0, pending.length() - TRIM_TO);
            }
            if (flushScheduled) return;
            flushScheduled = true;
        }
        ui.postDelayed(this::flushOutput, 50);
    }

    // シェルの出力に混ざって届く「このファイルを実行して」の合図 (__br_run が出す) の途中経過
    private final StringBuilder runMarker = new StringBuilder();
    private boolean inRunMarker;

    /**
     * 出力から合図 (制御文字 RS と US で挟まれた "BRRUN|モード|場所") を抜き取り、残りを返す。
     * 合図は読み取りの切れ目で分かれて届くことがあるので、続きを覚えておく。
     */
    private synchronized String takeRunRequests(String text) {
        if (!inRunMarker && text.indexOf('\u001E') < 0) return text;
        StringBuilder rest = new StringBuilder(text.length());
        for (int i = 0; i < text.length(); i++) {
            char c = text.charAt(i);
            if (inRunMarker) {
                if (c == '\u001F') {
                    inRunMarker = false;
                    final String m = runMarker.toString();
                    runMarker.setLength(0);
                    ui.post(() -> onRunMarker(m));
                } else if (runMarker.length() < 8192) {
                    runMarker.append(c);
                }
            } else if (c == '\u001E') {
                inRunMarker = true;
            } else {
                rest.append(c);
            }
        }
        return rest.toString();
    }

    private void onRunMarker(String marker) {
        if (marker.startsWith("BRWINE|")) {
            int gs = marker.indexOf('\u001D');
            if (gs > 0) runWineAsApp(marker.substring(7, gs), marker.substring(gs + 1));
            return;
        }
        if (marker.startsWith("BRX11|")) {
            if (marker.endsWith("|stop")) {
                X11Activity.stopSession(this);
            } else if (marker.endsWith("|addons")) {
                startActivity(new Intent(this, LinuxAddonsActivity.class));
            } else if (marker.endsWith("|start")) {
                // 裏で X サーバーを起動する (画面は切り替えない)。初回の準備が要るときだけ X11 の画面を開く
                final android.content.Context app = getApplicationContext();
                new Thread(() -> {
                    if (!X11Activity.startInBackground(app)) {
                        ui.post(() -> startActivity(new Intent(this, X11Activity.class)));
                    }
                }, "x11-background").start();
            } else {
                // open (x11 コマンド) と show (Windows のプログラムのウィンドウが出た): X11 の画面を開く
                startActivity(new Intent(this, X11Activity.class));
            }
            return;
        }
        if (!marker.startsWith("BRRUN|")) return;
        int bar = marker.indexOf('|', 6);
        if (bar < 0) return;
        chooseRunMode(marker.substring(6, bar), marker.substring(bar + 1));
    }

    private void flushOutput() {
        String text;
        synchronized (pending) {
            text = pending.toString();
            pending.setLength(0);
            flushScheduled = false;
        }
        // 色の指定はログに反映し、全画面で描くプログラムの出力は文字端末の画面へ回す
        ansi.feed(text);
    }

    /** ログに文字を足す。fg / bg は色 (-1 は既定の色のまま) */
    private void appendLog(String text, int fg, int bg, boolean bold) {
        if (fg == -1 && bg == -1 && !bold) {
            output.append(text);
        } else {
            android.text.SpannableString span = new android.text.SpannableString(text);
            int flags = android.text.Spanned.SPAN_EXCLUSIVE_EXCLUSIVE;
            if (fg != -1) span.setSpan(new android.text.style.ForegroundColorSpan(fg), 0, text.length(), flags);
            if (bg != -1) span.setSpan(new android.text.style.BackgroundColorSpan(bg), 0, text.length(), flags);
            if (bold) span.setSpan(new android.text.style.StyleSpan(Typeface.BOLD), 0, text.length(), flags);
            output.append(span);
        }
        Editable e = output.getEditableText();
        if (e != null && e.length() > MAX_OUTPUT) {
            e.delete(0, e.length() - TRIM_TO);
        }
        scroll.post(() -> scroll.fullScroll(View.FOCUS_DOWN));
    }

    /** 全画面モードに切り替える。前のプログラムが描いたものは消して、まっさらな画面から始める */
    private void showFull(boolean altScreen) {
        fullAlt = altScreen;
        fullPending.setLength(0);
        if (fullTerm.screen != null) {
            fullTerm.screen.feed("\u001Bc"); // 端末の初期化 (画面を消し、色やカーソルを元に戻す)
        }
        fullBox.setVisibility(View.VISIBLE);
    }

    private void feedFull(String raw) {
        if (fullTerm.screen == null) {
            fullPending.append(raw);
            return;
        }
        fullTerm.screen.feed(raw);
        fullTerm.invalidate();
    }

    /**
     * 全画面モードを終えて、ログ表示に戻す。それまでのログはそのまま。
     * 代替画面を使わないプログラムは、普通の端末と同じく、最後に描いたものをログに残す。
     * 何も描かずに画面を消しただけ (clear コマンドなど) なら、これまでどおりログを消す。
     */
    private void hideFull() {
        fullBox.setVisibility(View.INVISIBLE);
        if (fullAlt || fullTerm.screen == null) return;
        String shown = fullTerm.screen.text().replaceAll("[ \t]+\n", "\n").replaceAll("\n+$", "");
        if (shown.trim().isEmpty()) {
            output.setText("", TextView.BufferType.EDITABLE);
        } else {
            appendLog(shown + "\n", -1, -1, false);
        }
    }

    // ---------------------------------------------------------------- シェル

    private void startShell() {
        startShell(false);
    }

    /**
     * noRoot が真なら、root が使えても使わずに起動する。root のシェルがアプリの作業領域に
     * 入れない端末では、root で起動しても登録したプログラムを実行できないため。
     */
    /**
     * コマンドプロンプトのモードを切り替える。/su は root モード、/exsu は普通のモード (アプリの権限)。
     * シェルを起動し直すので、今いるフォルダや実行中のコマンドは引き継がない。選んだモードは次回も使う。
     */
    private void switchMode(boolean root) {
        appendOutput("> " + (root ? "/su" : "/exsu") + "\n");
        boolean nowRoot = shell != null && shell.isAlive() && shell.isRoot();
        boolean nowPseudo = shell != null && shell.isAlive() && shell.isPseudo();
        if (nowPseudo) {
            Prefs.setShellPseudo(this, false);
            Prefs.setShellNoRoot(this, !root);
            note(root ? "擬似 root モードから root モードに切り替えます…" : "擬似 root モードから普通のモードに戻します…");
            startShell(!root);
            return;
        }
        if (nowRoot == root) {
            note(root ? "すでに root モードです (uid 0)。普通のモードに戻るには /exsu"
                    : "すでに普通のモードです。root モードにするには /su");
            return;
        }
        Prefs.setShellNoRoot(this, !root);
        Prefs.setShellPseudo(this, false);
        note(root ? "root モードに切り替えます… (root の許可を求められたら「許可」してください)"
                : "普通のモード (アプリの権限) に切り替えます…");
        startShell(!root);
    }

    /** /psu: 擬似 root モード (プロンプトは @)。本物の root は使わず、変更は擬似 root の専用領域に入る */
    private void switchPseudo() {
        appendOutput("> /psu\n");
        if (shell != null && shell.isAlive() && shell.isPseudo()) {
            note("すでに擬似 root モードです (@)。普通のモードに戻るには /exsu、root モードは /su");
            return;
        }
        if (!Prefs.pseudoRoot(this) || !LinuxPaths.on(this)) {
            note("擬似 root モードを使うには、設定 →「システム」の「擬似 root を使う」と「/root と /opt (プログラムからも使う)」を"
                    + "オンにしてください");
            return;
        }
        Prefs.setShellPseudo(this, true);
        note("擬似 root モードに切り替えます… (uid 0 に見えますが本物の root ではありません。"
                + "変更は擬似 root の専用領域に入り、本物の Android のファイルは変わりません)");
        startShell(true);
    }

    private void startShell(final boolean noRoot) {
        final int gen = ++shellGeneration;
        shellReady = false;
        if (shell != null) shell.close();
        setStatus("シェル起動中… su の許可ダイアログが出たら「許可」してください", 0xFFFACC15);

        final Route r = new Route(this, gen);
        final RootShell s = new RootShell(new RootShell.Listener() {
            @Override
            public void onOutput(String text) {
                MainActivity a = r.target();
                if (a != null) {
                    a.appendOutput(text);
                    a.watchNotFound(text);
                } else {
                    r.keep(text); // 窓を閉じているあいだの出力は、開き直したときに出す
                }
            }

            @Override
            public void onExit(int code) {
                synchronized (MainActivity.class) {
                    if (parked == r) parked = null;
                }
                final MainActivity a = r.target();
                if (a == null) {
                    KeepAliveService.tasksChanged(appContext);
                    return;
                }
                a.ui.post(() -> {
                    if (r.target() != a) return;
                    a.shellReady = false;
                    a.note("シェルが終了しました (終了コード " + code + ")。「再起動」で起動し直せます");
                    a.setStatus("シェル停止中", 0xFFF87171);
                    KeepAliveService.tasksChanged(appContext);
                });
            }
        }, ptyHelperPath());
        r.shell = s;
        shell = s;
        route = r;
        synchronized (MainActivity.class) {
            shown = r;
        }

        s.setNoRoot(noRoot);
        // 擬似 root モード (/psu)。設定「本物の root の代わりに擬似 root を使う」なら、root モードも擬似 root にする
        final boolean pseudo = (Prefs.shellPseudo(this) && Prefs.pseudoRoot(this) && LinuxPaths.on(this))
                || (!noRoot && PseudoRoot.replacesRoot(this));
        s.setPseudo(pseudo);
        // 設定で /tmp を実行禁止にしていれば、裏で (root で) マウントしておく (linux と打つまでに済む)
        if (TmpNoexec.on(this)) {
            final android.content.Context app = getApplicationContext();
            new Thread(() -> TmpNoexec.ensure(app), "tmp-noexec").start();
        }
        final File rc = writeShellRc(this);
        final String env = shellEnv(this);
        // sudo / asroot が root 側のシェルに同じ環境 (PATH や dir などの命令) を作るための前置き
        // (シェルへは 1 行ずつ送るので、途中に改行を入れない)
        final String sudoPre = env + (rc == null ? "" : "; [ -r " + sq(rc.getAbsolutePath())
                + " ] && . " + sq(rc.getAbsolutePath()));
        // 準備完了の合図より前に、短い行に分けて送る初期設定 (長い 1 行にまとめてはいけない。
        // 理由は RootShell.start の説明を参照)
        final java.util.List<String> setup = new java.util.ArrayList<>();
        setup.add(env);
        setup.add("export BR_SU=" + sq(RootCheck.su()) + "; export BR_SUDO_PRE=" + sq(sudoPre));
        setup.add("cd \"$HOME\" 2>/dev/null");
        setup.add("__br_diag() { " + accessDiagnosis() + "; }");
        // 設定ファイルが読めれば読み込む。読めないのは「root なのにアプリの作業領域に
        // 入れない」異常なので、原因の手がかりを画面に出す。
        final String init = rc == null ? "" : "if [ -r " + sq(rc.getAbsolutePath()) + " ]; then . "
                + sq(rc.getAbsolutePath()) + "; else __br_diag; fi";
        if (rc != null) s.setAccessProbe(rc.getAbsolutePath(), android.os.Process.myPid());
        // シェル自身 (cd・> などの組み込みの命令) にも /root・/opt が効くよう、最初から補助ライブラリを読み込ませる
        s.setExtraEnv(LinuxPaths.env(this));
        new Thread(() -> {
            try {
                s.start(setup, init);
            } catch (IOException e) {
                ui.post(() -> {
                    if (gen != shellGeneration) return;
                    note("シェルを起動できませんでした: " + e.getMessage());
                    setStatus("シェル停止中", 0xFFF87171);
                });
                return;
            }
            ui.post(() -> {
                if (gen != shellGeneration) return;
                String abis = Arrays.toString(Build.SUPPORTED_ABIS);
                if (s.isRoot() && !s.filesReadable()) {
                    // root は取れたのに、そのシェルからアプリの作業領域が読めない。
                    // このままでは何も実行できないので、アプリ自身の権限で起動し直す。
                    note("root のシェルからアプリの作業領域に入れないため、root を使わずに起動し直します。"
                            + "bionic 用のプログラムやスクリプト、/run はこのまま使えます。"
                            + "上の [診断] に直し方が出ていなければ、その内容を開発者に送ってください。");
                    Prefs.setShellNoRoot(this, true);
                    // [診断] の出力が届ききるまで少し待ってから切り替える (すぐ閉じると途中で切れる)
                    ui.postDelayed(() -> {
                        if (gen == shellGeneration) startShell(true);
                    }, 1200);
                    return;
                }
                // root のシェルで問題なく読めたなら、次回も root から試す
                if (s.isRoot()) Prefs.setShellNoRoot(this, false);
                if (s.isPseudo()) {
                    setStatus("擬似 root モード (@)  ·  " + Build.SUPPORTED_ABIS[0], 0xFFF472B6);
                    note("擬似 root モードでシェルを開始しました (プロンプトは @)。id -u は 0 に見えますが、"
                            + "本物の root ではありません。書き込みは擬似 root の専用領域に入り、本物の Android のファイルは"
                            + "変わりません。普通のモードに戻るには /exsu");
                } else if (noRoot) {
                    setStatus("普通のモード (root なし)  ·  " + Build.SUPPORTED_ABIS[0], 0xFFFACC15);
                    note("普通のモード (アプリ自身の権限) でシェルを開始しました。登録したプログラムやゲームは"
                            + "実行できます。APK のインストールは標準インストーラ経由になります。"
                            + "root モードにするには /su と入力してください。");
                } else if (s.isRoot()) {
                    setStatus("root モード (uid 0)  ·  " + Build.SUPPORTED_ABIS[0], 0xFF4ADE80);
                    note("root シェルを開始しました。対応 CPU: " + abis + "。普通のモードに戻すには /exsu");
                } else {
                    setStatus("制限モード (root なし)  ·  " + Build.SUPPORTED_ABIS[0], 0xFFFACC15);
                    RootCheck.Result why = RootCheck.last();
                    note((why == null ? "root 権限を使えません" : RootUi.summary(why))
                            + "。root なしの制限モードで動作します。「root 確認」で原因と直し方を表示できます。");
                    note("制限モードでも、登録したプログラムやゲームは実行できます (静的リンクの ELF を除く)。"
                            + "APK のインストールは標準インストーラ経由になります。");
                }
                note("「実行ファイル」で bionic 用の ELF を選ぶか、下の欄にコマンドを入力してください。"
                        + " dir・cd・type・copy・del・cls なども使えます (help で一覧)。");
                // 端末かどうかはシェルの最初の応答で分かるので、少し待ってから確かめる
                ui.postDelayed(() -> {
                    if (gen == shellGeneration && s.isAlive() && !s.isTty()) {
                        String why = s.ptyError();
                        note("疑似ターミナル (プログラムの文字を画面に届けるアプリ内部の仕組み) を"
                                + "使えなかったため、簡易接続で動作しています。プログラムによっては、"
                                + "文字が終了時までまとめて表示されません。"
                                + (why == null ? "" : " 原因: " + why));
                    }
                }, 3000);
                shellReady = true;
                consumePending(); // 起動待ちの間にデスクトップから頼まれていた実行を始める
            });
        }, "shell-start").start();
    }

    private static boolean runtimeReady;

    /**
     * アプリの更新のあとに、端末の中の場所 (アプリの部品の場所は更新のたびに変わる) を書き込んだ起動用のスクリプト
     * (wine・glibc・x86_64 の起動用など) を今の版に合わせて作り直す。アプリが動き出してから 1 回だけ行う。
     * コマンドプロンプトを開かずに、デスクトップから別の窓でプログラムを動かすときも、先にこれを済ませる
     * (済ませないと、古い場所を見て「Box64 が使えない」などと出る)。時間がかかるので UI スレッド以外で呼ぶ
     */
    static synchronized void prepareRuntime(android.content.Context c, boolean glibcWrappers) {
        if (runtimeReady) return;
        android.content.Context app = c.getApplicationContext();
        // アプリを更新したときに、展開済みの glibc 一式 (補助ライブラリを含む) を新しい版に入れ替える
        // (中身が同じなら何もしない)
        for (String abi : new String[]{"arm64-v8a", "armeabi-v7a", "x86_64", "x86"}) {
            if (!Glibc.libDir(app, abi).isDirectory()) continue;
            try {
                Glibc.ensureInstalled(app, abi);
            } catch (IOException ignored) {
                // 古いまま使う
            }
        }
        try {
            if (Wine.installed(app)) Box64.ensureInstalled(app);
        } catch (IOException ignored) {
            // 古いまま使う
        }
        if (Amd64.ready(app)) {
            // amd64 の Linux 環境: QEMU の部品を新しい版に入れ替え、名前解決 (DNS) の設定を書き直す
            try {
                Emu.installQemuLibs(app);
            } catch (IOException ignored) {
                // 古いまま使う
            }
            Amd64.configure(app);
        }
        Wine.updatePatches(app);
        // Intel Mac のプログラム (macho) を QEMU の上で動かすときに、QEMU が使うライブラリ
        MachORun.prepareX86(app);
        // amd64 の環境 (コマンドプロンプトの amd64・EXE を作る道具) が使う QEMU を広げておく (無いと起動できない)
        if (Amd64.rootfs(app).isDirectory()) {
            try {
                Amd64.ensureQemu(app);
            } catch (IOException ignored) {
                // 使うときに理由を出す
            }
        }
        loadBundledLibs(app);
        Emu.rewriteWrappers(app);
        Box64.linkLoader(app);
        Wine.writeScript(app);
        if (glibcWrappers) Glibc.rewriteWrappers(app);
        runtimeReady = true;
    }

    /**
     * シェルの環境 (PATH や、wine・linux などの命令が使う場所) を作るコマンド。コマンドプロンプトと、
     * デスクトップから別の窓 (タスク) で動かすプログラムの両方で使う
     */
    static String shellEnv(android.content.Context c) {
        final GameHost gameHost = GameHost.get(c);
        final Control control = Control.get(c);
        // 同梱のコマンド (br・7z・yara・wget・busybox など) は files/tools に置いたリンクから呼ぶ (スクリプトからも使えるように)
        final File tools = Tools.install(c);
        // wget (OpenSSL) が https の相手を確かめるための証明書の束 (端末の CA 証明書から作る)
        final File ca = Tools.caFile(c);
        // 設定で /tmp を実行禁止にしていれば、ここで (root で) マウントしておく
        final boolean tmpNoexec = TmpNoexec.on(c);
        if (tmpNoexec && android.os.Looper.myLooper() != android.os.Looper.getMainLooper()) TmpNoexec.ensure(c);
        final File tmpScript = tmpNoexec ? TmpNoexec.script(c) : null;
        return "export PATH=" + sq(new File(c.getFilesDir(), "bin").getAbsolutePath()) + ":"
                + sq(tools.getAbsolutePath()) + ":$PATH"
                + "; export HOME=" + sq(new File(c.getFilesDir(), "home").getAbsolutePath())
                + "; export TMPDIR=" + sq(c.getCacheDir().getAbsolutePath())
                + (ca != null ? "; export SSL_CERT_FILE=" + sq(ca.getAbsolutePath()) : "")
                + (tmpNoexec ? "; export BR_TMP_NOEXEC=1; export BR_BUSYBOX=" + sq(new File(tools, "busybox").getAbsolutePath())
                        + (tmpScript != null ? "; export BR_TMP_SCRIPT=" + sq(tmpScript.getAbsolutePath()) : "")
                        : "; unset BR_TMP_NOEXEC")
                // root なしでも実行できる補助プログラム (glibc のローダなど) の置き場所
                + "; export BR_NATIVE=" + sq(c.getApplicationInfo().nativeLibraryDir)
                + "; export BR_YARA_RULES=" + sq(Yara.rulesDir(c).getAbsolutePath())
                // Intel Mac (x86_64) のプログラムを macho で動かすときの、x86_64 用のローダーと QEMU の場所
                + MachORun.x86Exports(c)
                // Linux 環境 (linux・x11 の命令) の場所と、proot が使う設定。root のシェルから
                // アプリの権限に戻すときのために、アプリの利用者番号も渡す
                + "; " + Linux.shellExports(c)
                // /root と /opt を、コマンドプロンプトで動かすプログラムからも使えるようにする (設定でオフにできる)
                + "; " + LinuxPaths.shellExports(c)
                // C のソースから実行ファイルを作るコマンド mkexe の本体と、コンパイラの補助一式
                + (Mkexe.install(c) ? "; export BR_MKEXE=" + sq(Mkexe.script(c).getAbsolutePath())
                        + "; export BR_MKEXE_SUPPORT=" + sq(Mkexe.support(c).getAbsolutePath()) : "")
                + "; export BR_APP_UID=" + android.os.Process.myUid()
                // Windows のプログラムを動かすコマンド wine の本体 (Wine は「追加機能」から入れる)
                + "; export BR_WINE=" + sq(Wine.script(c).getAbsolutePath())
                // 本物の Swift (「追加機能」から入れる) の起動スクリプト。入っていれば swift コマンドがこれに任せる
                + "; export BR_SWIFT=" + sq(SwiftToolchain.script(c).getAbsolutePath())
                // PowerShell (「追加機能」から入れる) の起動スクリプト。pwsh・powershell の命令と、Wine の中の powershell.exe が使う
                + "; export BR_PWSH=" + sq(PowerShell.script(c).getAbsolutePath())
                // 絵や音を出すプログラム (同梱の SDL2) がアプリの画面へつなぐための接続先
                + (gameHost == null ? "" : "; export BR_DISPLAY=" + sq(gameHost.address()))
                // 画面の上への表示や自動操作をアプリに頼む窓口 (br コマンドが使う)
                + (control == null ? "" : "; export BR_API=" + sq(control.address()));
    }

    /**
     * Windows のコマンドプロンプトと同じ名前の命令を定義したファイルを書き出す。
     * シェルの起動時に読み込ませる。書けなければ null (命令が増えないだけで他は動く)。
     */
    static File writeShellRc(android.content.Context c) {
        File f = new File(c.getFilesDir(), "shellrc");
        try {
            Glibc.writeText(f, ShellRc.text(Prefs.dangerGuard(c)));
            f.setReadable(true, false);
            return f;
        } catch (IOException e) {
            return null;
        }
    }

    /**
     * シェルからアプリの作業領域が読めないときに実行させる診断コマンド。
     * 誰として動いているか、保護機能の状態、ファイルの見え方がアプリと同じか、を表示する。
     */
    private String accessDiagnosis() {
        int pid = android.os.Process.myPid();
        return "echo '[診断] シェルからアプリの作業領域を読めません。登録したプログラムは実行できません。'"
                + "; echo \"[診断] id: $(id 2>&1)\""
                + "; echo \"[診断] selinux: $(getenforce 2>&1) / $(cat /proc/self/attr/current 2>&1)\""
                + "; echo \"[診断] $(grep CapEff /proc/self/status 2>&1)\""
                // 権限 (ケーパビリティ) が 1 つも無い root は、名前だけの root。アプリ専用の
                // フォルダにも入れない。Magisk の「root の権限を制限する」設定でこうなる
                + "; case \"$(grep CapEff /proc/self/status 2>/dev/null)\" in *0000000000000000) "
                + "echo '[診断] root の権限がすべて外されています (制限付きの root)。"
                + "Magisk アプリの「スーパーユーザー」で Bionic Runner の設定を開き、"
                + "root の権限を制限する項目をオフにすると、root のまま使えるようになります。';; esac"
                + "; echo \"[診断] ns: shell=$(readlink /proc/self/ns/mnt 2>&1) app=$(readlink /proc/"
                + pid + "/ns/mnt 2>&1)\""
                + "; echo \"[診断] dir: $(ls -ldZ " + sq(getFilesDir().getAbsolutePath()) + " 2>&1)\""
                + "; echo '[診断] この画面のスクリーンショットを送ってください。'";
    }

    /** root が使えるか確かめ直して結果を表示する。使えるようになっていたらシェルを root で起動し直す */
    private void checkRoot() {
        note("root 権限を確認しています…");
        new Thread(() -> {
            final RootCheck.Result r = RootCheck.check();
            ui.post(() -> {
                boolean nowRoot = r.state == RootCheck.State.GRANTED;
                if (nowRoot && (shell == null || !shell.isRoot())) {
                    note("root 権限を使えるようになりました。シェルを起動し直します。");
                    startShell();
                } else {
                    RootUi.show(this, r, this::checkRoot);
                }
            });
        }, "root-check").start();
    }

    /**
     * コマンドを 1 つ尋ねて、root 権限で実行する。シェルが root でないとき (制限モードや、
     * root を使わずに起動し直したとき) でも、そのコマンドだけ su 経由で root として動かす。
     */
    private void askRootCommand() {
        final EditText field = dialogField("例: pm list packages", "");
        boolean already = shell != null && shell.isAlive() && shell.isRoot();
        new AlertDialog.Builder(this)
                .setTitle("root で実行")
                .setView(dialogBody(already
                        ? "このシェルはすでに root 権限 (uid 0) で動いているので、下の入力欄に打つコマンドは"
                        + "すべて root で実行されます。ここから実行しても同じです。"
                        : "入力したコマンドを root 権限 (su) で実行します。root の許可を求める画面が出たら"
                        + "「許可」してください。root 化されていない端末では実行できません。\n"
                        + "入力欄で「sudo コマンド」と打っても同じことができます。", field))
                .setPositiveButton("実行", (d, w) -> {
                    String cmd = field.getText().toString().trim();
                    if (!cmd.isEmpty() && !blockedAsDangerous(cmd)) sendLine("asroot " + sq(cmd));
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }

    /** APK の lib/ に入れてある補助プログラム ptyrun の場所。入っていなければ null */
    private String ptyHelperPath() {
        File f = new File(getApplicationInfo().nativeLibraryDir, "libptyrun.so");
        return f.isFile() ? f.getAbsolutePath() : null;
    }

    /** 貼り付けた複数行のうち、まだ送っていない行 */
    private final java.util.ArrayDeque<String> pasted = new java.util.ArrayDeque<>();
    /** 貼り付けた行を送って、プロンプトに戻るのを待っているところか */
    private boolean pasteWaiting;

    /** 改行を含む文字が入力欄に入った: 行に分けて、順に実行する */
    private void pasteLines(String text) {
        input.setText("");
        for (String l : text.replace("\r\n", "\n").replace('\r', '\n').split("\n")) {
            if (!l.trim().isEmpty()) pasted.add(l);
        }
        if (pasted.size() > 1) note(pasted.size() + " 行を順に実行します (中断 ^C で残りを取り消します)");
        // 端末モードでなければ (プロンプトの印が出ないので) 待たずに全部送る。シェルが 1 行ずつ実行する
        if (shell != null && !shell.isTty()) {
            while (!pasted.isEmpty()) submitLine(pasted.poll());
            return;
        }
        if (!pasteWaiting) sendNextPasted();
    }

    /** 貼り付けた行を 1 行送る (前の行が終わってプロンプトに戻ったとき) */
    private void sendNextPasted() {
        String line = pasted.poll();
        if (line == null) {
            pasteWaiting = false;
            return;
        }
        pasteWaiting = true;
        submitLine(line);
    }

    /** 貼り付けた行の残りを取り消す (中断したとき) */
    private void cancelPasted() {
        if (!pasted.isEmpty()) note("貼り付けた残りの " + pasted.size() + " 行は実行しません");
        pasted.clear();
        pasteWaiting = false;
    }

    private void submitInput() {
        String line = input.getText().toString();
        input.setText("");
        submitLine(line);
    }

    private void submitLine(String line) {
        Tutorial.event("command", line);
        if (line.trim().equals("/run") || line.trim().startsWith("/run ")) {
            runCommand(line.trim().substring(4).trim());
            return;
        }
        if (line.trim().equals("/su")) {
            if (PseudoRoot.replacesRoot(this)) {
                // 設定「本物の root の代わりに擬似 root を使う」
                note("設定で、本物の root の代わりに擬似 root を使うようにしています。");
                switchPseudo();
                return;
            }
            switchMode(true);
            return;
        }
        if (line.trim().equals("/exsu")) {
            switchMode(false);
            return;
        }
        if (line.trim().equals("/psu")) {
            switchPseudo();
            return;
        }
        if (blockedAsDangerous(line)) return;
        sendLine(line);
    }

    /**
     * 設定「破損の恐れがあるコードは禁止する」がオンで、行が端末やデータを壊すおそれのある命令なら、
     * 送らずに理由を出して真を返す。行の中身は表示も保存もしない (パスワードを打つこともあるため)
     */
    private boolean blockedAsDangerous(String line) {
        if (!Prefs.dangerGuard(this)) return false;
        String why = CommandGuard.check(line);
        if (why == null) return false;
        note("止めました: " + why + " のおそれがある命令です。この行は実行していません。\n"
                + "(設定の「破損の恐れがあるコードは禁止する」がオンのため。どうしても必要なときは、設定でオフにしてください)");
        // 貼り付けた残りの行も送らない (次の行がこの行の結果を前提にしていることがあるため)
        cancelPasted();
        return true;
    }

    private void sendLine(String line) {
        if (shell == null || !shell.isAlive()) {
            Toast.makeText(this, "シェルが動いていません。「再起動」を押してください",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        // 端末モードでは入力した行を端末がエコーしてくれる。パイプモードでは自分で表示する
        if (!shell.isTty()) appendOutput("$ " + line + "\n");
        if (!shell.send(line)) {
            note("シェルに送信できませんでした。「再起動」を押してください");
        }
    }

    /** シェルの単一引用符で安全に囲む */
    static String sq(String s) {
        return "'" + s.replace("'", "'\\''") + "'";
    }

    // ------------------------------------------------------- ファイルの受け取り

    private void pick(int req, String mime) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType(mime);
        try {
            startActivityForResult(i, req);
        } catch (ActivityNotFoundException e) {
            Toast.makeText(this, "ファイル選択アプリが見つかりません", Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        boolean picked = resultCode == RESULT_OK && data != null && data.getData() != null;
        if (requestCode == REQ_PICK_YARA_TARGET) {
            final File rule = yaraRule;
            final String ruleName = yaraRuleName;
            yaraRule = null;
            if (rule == null) return;
            if (picked) scanWithRule(rule, ruleName, data.getData());
            else showYaraDialog(rule, ruleName); // 選ぶのをやめた: ルールの画面へ戻る
            return;
        }
        if (!picked) return;
        if (requestCode == REQ_PICK_EXEC || requestCode == REQ_PICK_APK) {
            openUri(data.getData());
        }
    }

    private void handleViewIntent(Intent intent) {
        if (intent == null || !Intent.ACTION_VIEW.equals(intent.getAction())) return;
        Uri uri = intent.getData();
        intent.setAction(Intent.ACTION_MAIN); // 画面の作り直しで二重に処理しない
        if (uri == null) return;
        // このアプリ自身の窓口 (作業領域・AI に作らせたものなど) の URI は、ほかのアプリからは受け取らない
        // (このアプリの権限で、ほかのアプリが読めないファイルを開かせることになるため。自分で開くときは順番待ちで渡す)
        if (uri.getAuthority() != null && uri.getAuthority().startsWith(getPackageName())) {
            note("このアプリ自身のファイルを指す URI は、ほかのアプリからは開けません");
            return;
        }
        openUri(uri);
    }

    /** 受け取ったファイルを作業領域へ写し、中身を見て APK・圧縮ファイル・実行ファイルに振り分ける */
    private void openUri(final Uri uri) {
        final String name = safeName(displayName(uri));
        note("読み込み中: " + name);
        new Thread(() -> {
            final File tmp = new File(getCacheDir(), "incoming-" + System.nanoTime());
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                if (in == null) throw new IOException("開けませんでした");
                byte[] buf = new byte[65536];
                try (OutputStream out = new FileOutputStream(tmp)) {
                    int n;
                    while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                }
            } catch (IOException | SecurityException e) {
                tmp.delete();
                ui.post(() -> note("読み込みに失敗しました: " + e.getMessage()));
                return;
            }
            if (Yara.isRuleName(name)) {
                openYaraRule(tmp, name);
                return;
            }
            // Android の形: 分割 APK のまとめ (.apks・.xapk・.apkm) はまとめてインストール、
            // dex (と、中に classes.dex がある jar) は Android の ART で main を実行する
            java.util.List<String> bundle = AndroidFormats.bundleApks(tmp, name);
            if (bundle != null) {
                checkBundle(tmp, name, bundle);
                return;
            }
            if (AndroidFormats.isDex(tmp) || (name.toLowerCase(java.util.Locale.ROOT).matches(".*\\.(jar|zip)")
                    && AndroidFormats.isDexJar(tmp))) {
                openDex(tmp, name);
                return;
            }
            // Linux のパッケージ (.deb・.rpm・AppImage): 中の一式を取り出して、圧縮ファイルと同じ流れで登録する
            PackageFormats.Kind pk = PackageFormats.kind(tmp, name);
            if (pk != null) {
                openPackage(tmp, name, pk);
                return;
            }
            // FApp (.fapp): Bionic Runner 独自の、Mac に似せたアプリ。専用の画面で開く
            if (FApp.isFApp(tmp)) {
                openFApp(tmp, name);
                return;
            }
            // Mac の実行ファイル (Mach-O): arm64 のコマンドのプログラムは、Mach-O のローダーで本当に動かす
            if (MachORun.looksLike(tmp)) {
                openMachO(tmp, name);
                return;
            }
            // ELF・exe 以外で動かせるもの (Windows の .msi・.bat・.vbs・.reg、MS-DOS のプログラム、
            // Linux 環境の言語のソース・.jar)。/run で動かせる言語 (Python・JavaScript など) は今まで通り
            if (Lang.of(name) == null) {
                ExtraRunners.Runner er = ExtraRunners.of(tmp, name);
                if (er != null) {
                    prepareExtraRunner(tmp, name, er);
                    return;
                }
            }
            Archive.Format format;
            try {
                format = Archive.detect(tmp);
            } catch (IOException e) {
                format = Archive.Format.NONE;
            }
            if (format == Archive.Format.ZIP && Archive.isApk(tmp)) {
                checkApk(uri, tmp, name);
            } else if (format == Archive.Format.NONE && WsfFile.looksLike(tmp, name)) {
                openWsf(tmp, name);
            } else if (format == Archive.Format.UNSUPPORTED) {
                tmp.delete();
                ui.post(() -> note("この圧縮形式 (7z / rar / zstd) は展開できません: " + name
                        + "\ntar.gz か zip にしてから選んでください"));
            } else if (format != Archive.Format.NONE) {
                openArchive(tmp, name, format);
            } else {
                inspectFile(tmp, name);
            }
        }, "import").start();
    }

    // ------------------------------------------------------ zip.exe (解凍アプリ) へ渡す

    /** 元の圧縮ファイルを、zip.exe に渡せる場所へ移す (移せなければ消して null) */
    private File keepForZipApp(File tmp) {
        File dir = new File(getCacheDir(), "zip-handoff");
        dir.mkdirs();
        // 古い渡し残し (1 日より前) は片付ける
        File[] old = dir.listFiles();
        if (old != null) {
            for (File f : old) if (System.currentTimeMillis() - f.lastModified() > 24L * 3600 * 1000) f.delete();
        }
        File h = new File(dir, "a-" + System.nanoTime());
        if (tmp.renameTo(h)) return h;
        tmp.delete();
        return null;
    }

    /** 「zip.exe で解凍」を勧める。押さなければ渡す用のファイルを消す */
    private void offerZipApp(File handoff, String name, String message) {
        if (handoff == null) return;
        new AlertDialog.Builder(this)
                .setTitle(name)
                .setMessage(message)
                .setPositiveButton("zip.exe で解凍", (d, w) -> startActivity(new Intent(this, ZipActivity.class)
                        .putExtra(ZipActivity.EXTRA_FILE, handoff.getAbsolutePath())
                        .putExtra(ZipActivity.EXTRA_NAME, name)))
                .setNegativeButton("閉じる", (d, w) -> handoff.delete())
                .setOnCancelListener(d -> handoff.delete())
                .show();
    }

    // ------------------------------------------------------ FApp (.fapp)

    /** 読み込み用のスレッドで呼ぶ。中身を確かめて、Mac 風の専用の画面で開くか聞く */
    private void openFApp(File tmp, String name) {
        FApp.Info info;
        try {
            info = FApp.read(tmp);
        } catch (IOException e) {
            tmp.delete();
            ui.post(() -> note("FApp を開けませんでした (" + name + "): " + e.getMessage()));
            return;
        }
        String warn = "";
        if (info.executable != null && Prefs.scanEnabled(this)) {
            // 実行ファイルの FApp は、中の実行ファイルを検査する (端末の中だけで調べる)
            File exe = new File(getCacheDir(), "fapp-scan-" + System.nanoTime());
            try (java.util.zip.ZipFile z = new java.util.zip.ZipFile(tmp);
                 java.io.InputStream in = z.getInputStream(z.getEntry(FApp.MACOS + info.executable))) {
                java.nio.file.Files.copy(in, exe.toPath());
                ExeScanner.Report rep = ExeScanner.scan(exe);
                Yara.addFindings(this, rep, exe, null);
                if (rep.dangerous()) {
                    StringBuilder sb = new StringBuilder("\n\n⚠ 中の実行ファイルに、危ないかもしれないところがあります:\n");
                    for (ExeScanner.Finding f : rep.findings) if (sb.length() < 400) sb.append("・").append(f.title).append('\n');
                    warn = sb.toString();
                }
            } catch (IOException | RuntimeException ignored) {
                // 検査できなくても続ける
            } finally {
                exe.delete();
            }
        }
        final String w2 = warn;
        ui.post(() -> new AlertDialog.Builder(this)
                .setTitle("FApp: " + info.name)
                .setMessage("Mac に似せた、Bionic Runner 独自のアプリです。\n\n名前: " + info.name + "\n版: " + info.version
                        + "\n識別子: " + info.id + "\n中身: " + (info.executable != null
                        ? "実行ファイル (" + info.executable + "。Swift などで作ったもの。窓の中の文字端末で動きます)"
                        : "HTML (インターネットにはつながりません)")
                        + (info.description.isEmpty() ? "" : "\n\n" + info.description) + w2
                        + "\n\n「アプリケーション」に入れて、FApp の画面で開きますか?")
                .setPositiveButton("開く", (d, w) -> startActivity(new Intent(this, FAppActivity.class)
                        .putExtra(FAppActivity.EXTRA_FILE, tmp.getAbsolutePath())))
                .setNegativeButton("やめる", (d, w) -> tmp.delete())
                .setOnCancelListener(d -> tmp.delete())
                .show());
    }

    // ------------------------------------------------------ Mac の実行ファイル (Mach-O)

    /** 読み込み用のスレッドで呼ぶ。Mach-O を調べ、動かせそうならコマンドプロンプトで動かす */
    private void openMachO(File tmp, String name) {
        MachORun.Info info = MachORun.probe(tmp);
        boolean loader = MachORun.available(this);
        StringBuilder msg = new StringBuilder("Mac の実行ファイル (Mach-O) です。\n\n").append(MachORun.describe(info));
        if ((info.arm64Exe || info.x86Exe) && Prefs.scanEnabled(this)) {
            try {
                ExeScanner.Report rep = ExeScanner.scan(tmp);
                Yara.addFindings(this, rep, tmp, null);
                if (rep.dangerous()) {
                    msg.append("\n\n⚠ 危ないかもしれないところがあります:\n");
                    for (ExeScanner.Finding f : rep.findings) if (msg.length() < 1200) msg.append("・").append(f.title).append('\n');
                }
            } catch (IOException | RuntimeException ignored) {
                // 検査できなくても続ける
            }
        }
        final boolean ok = MachORun.canRun(this, info);
        String why = MachORun.whyNot(this, info);
        if (why != null) {
            msg.append("\n\n✖ ").append(why);
        } else if (!loader) {
            msg.append("\n\n✖ この端末の CPU では、Mac のプログラムの機械語を動かせません");
        } else if (info.x86Exe && !MachORun.nativeX86()) {
            msg.append("\n\nIntel Mac (x86_64) 用のプログラムです。x86_64 の CPU エミュレータ (QEMU) の上で、Intel Mac 用のローダーを"
                    + "動かし、Mac の部品 (printf・open など) を Android の同じ働きのものにつないで動かします。"
                    + "命令を 1 つずつ置き換えながら動くので、Apple シリコン用より遅くなります。動くのは、コマンドのプログラム "
                    + "(C / C++ (例外も可)・Objective-C) と、AppKit の一部を使う窓のアプリです。足りない関数を使うと「未対応の Mac の関数」と出て止まります。");
            String note = MachORun.libNote(info);
            if (!note.isEmpty()) msg.append("\n\n").append(note);
            msg.append("\n\nコマンドプロンプトで動かしますか? (あとから macho ファイル 引数… でも動かせます)");
        } else {
            msg.append("\n\nこの端末と Apple シリコンの Mac は CPU が同じなので、Mac の部品 (printf・open など) を Android の"
                    + "同じ働きのものにつないで、本当に動かします。動くのは、コマンドのプログラム "
                    + "(C / C++ (例外も可)・Objective-C) と、AppKit の一部を使う窓のアプリです (窓はこのアプリの画面に出ます)。足りない関数を使うと「未対応の Mac の関数」と出て止まります。");
            String note = MachORun.libNote(info);
            if (!note.isEmpty()) msg.append("\n\n").append(note);
            msg.append("\n\nコマンドプロンプトで動かしますか? (あとから macho ファイル 引数… でも動かせます)");
        }
        ui.post(() -> {
            AlertDialog.Builder b = new AlertDialog.Builder(this)
                    .setTitle("Mac のプログラム: " + name)
                    .setMessage(msg.toString())
                    .setOnCancelListener(d -> tmp.delete());
            if (ok) {
                b.setPositiveButton("実行", (d, w) -> runMachO(tmp, name, ""));
                b.setNeutralButton("引数を付けて実行", (d, w) -> {
                    final android.widget.EditText et = new android.widget.EditText(this);
                    et.setSingleLine(true);
                    et.setHint("例: --help");
                    new AlertDialog.Builder(this)
                            .setTitle("引数 (空白で区切る)")
                            .setView(et)
                            .setPositiveButton("実行", (d2, w2) -> runMachO(tmp, name, et.getText().toString()))
                            .setNegativeButton("やめる", (d2, w2) -> tmp.delete())
                            .setOnCancelListener(d2 -> tmp.delete())
                            .show();
                });
                b.setNegativeButton("やめる", (d, w) -> tmp.delete());
            } else {
                b.setPositiveButton("閉じる", (d, w) -> tmp.delete());
            }
            b.show();
        });
    }

    /** Mach-O を files/mac に置いて、コマンドプロンプトで動かす。args はそのままシェルに渡す */
    private void runMachO(File tmp, String name, String args) {
        if (!shell_ok()) {
            tmp.delete();
            return;
        }
        File dir = new File(getFilesDir(), "mac");
        dir.mkdirs();
        File dest = new File(dir, ExtraRunners.safeFileName(name));
        try {
            copyFile(tmp, dest);
        } catch (IOException e) {
            note("写せませんでした: " + e.getMessage());
            return;
        } finally {
            tmp.delete();
        }
        android.util.DisplayMetrics dm = getResources().getDisplayMetrics();
        // CoreGraphics の「画面の大きさ」は、この端末の画面の大きさにする
        String line = "MACHORUN_SCREEN=" + dm.widthPixels + "x" + dm.heightPixels + " macho " + sq(dest.getAbsolutePath()) + (args.trim().isEmpty() ? "" : " " + args.trim());
        appendOutput("> " + line + "\n");
        shell.send(line);
    }

    // ------------------------------------------------------ Android の dex・.so・分割 APK のまとめ

    /** 読み込み用のスレッドで呼ぶ。dex の中の main を探して、選んでもらう */
    private void openDex(File tmp, String name) {
        java.util.List<String> mains;
        try {
            mains = AndroidFormats.dexMainClasses(tmp);
        } catch (IOException e) {
            tmp.delete();
            ui.post(() -> note("dex を読めませんでした (" + name + "): " + e.getMessage()));
            return;
        }
        String warn = null;
        if (Prefs.scanEnabled(this)) {
            try {
                ExeScanner.Report rep = ExeScanner.scan(tmp);
                Yara.addFindings(this, rep, tmp, null);
                if (rep.dangerous()) {
                    StringBuilder sb = new StringBuilder();
                    for (ExeScanner.Finding f : rep.findings) if (sb.length() < 400) sb.append("・").append(f.title).append('\n');
                    warn = sb.toString();
                }
            } catch (IOException ignored) {
                // 検査できなくても続ける
            }
        }
        final java.util.List<String> m = mains;
        final String w = warn;
        ui.post(() -> {
            if (m.isEmpty()) {
                tmp.delete();
                note("この dex には、実行の入口 (public static void main(String[] args)) を持つクラスがありません: " + name
                        + "\nアプリの部品 (Activity など) は、APK としてインストールしないと動きません。");
                return;
            }
            final EditText argsField = dialogField("引数 (省略可)", "");
            final String[] chosen = {m.get(0)};
            LinearLayout body = dialogBody("形式: Android の dex (" + (AndroidFormats.isDex(tmp) ? "dex" : "dex の入った jar")
                    + ")\n端末に入っている Android の実行環境 (ART。app_process) で、選んだクラスの main を実行します。"
                    + "出力はコマンドプロンプトに出ます。画面 (Activity) を持つアプリの部品は動きません。"
                    + (w != null ? "\n\n⚠ 危険な操作の記述が見つかりました:\n" + w : "")
                    + "\n\n実行するクラス:", argsField);
            android.widget.RadioGroup rg = new android.widget.RadioGroup(this);
            for (int i = 0; i < m.size() && i < 30; i++) {
                android.widget.RadioButton rb = new android.widget.RadioButton(this);
                rb.setText(m.get(i));
                rb.setId(1000 + i);
                rg.addView(rb);
            }
            rg.check(1000);
            rg.setOnCheckedChangeListener((g, id) -> chosen[0] = m.get(id - 1000));
            body.addView(rg, 1);
            new AlertDialog.Builder(this)
                    .setTitle(name)
                    .setView(body)
                    .setPositiveButton("実行", (d, x) -> runDex(tmp, name, chosen[0], argsField.getText().toString()))
                    .setNegativeButton("キャンセル", (d, x) -> tmp.delete())
                    .setOnCancelListener(d -> tmp.delete())
                    .show();
        });
    }

    private void runDex(File tmp, String name, String cls, String args) {
        if (!shell_ok() || !cls.matches("[A-Za-z0-9_.$]+")) {
            tmp.delete();
            return;
        }
        File dir = new File(getCacheDir(), "br-dex");
        File art = new File(dir, "art/dalvik-cache");
        art.mkdirs();
        File dex = new File(dir, ExtraRunners.safeFileName(name) + (AndroidFormats.isDex(tmp) ? "" : ".jar"));
        try {
            dex.delete();
            copyFile(tmp, dex);
        } catch (IOException e) {
            note("写せませんでした: " + e.getMessage());
            return;
        } finally {
            tmp.delete();
        }
        // Android 14 からは、書き換えられる dex は読み込ませてもらえないので、読み取り専用にする
        dex.setReadOnly();
        String a = args.trim();
        String line = "ANDROID_DATA=" + sq(art.getParent()) + " CLASSPATH=" + sq(dex.getAbsolutePath())
                + " app_process /system/bin " + cls + (a.isEmpty() ? "" : " " + a);
        appendOutput("> " + line + "\n");
        shell.send(line);
    }

    /** 共有ライブラリ (.so): 外から呼べる関数の一覧から選んで呼ぶ (読み込むだけもできる) */
    private void showSoDialog(File tmp, String name, ElfInfo info) {
        java.util.List<String> all;
        try {
            all = AndroidFormats.soExports(tmp);
        } catch (IOException e) {
            all = new java.util.ArrayList<>();
        }
        final java.util.List<String> funcs = new java.util.ArrayList<>();
        int jni = 0;
        for (String f : all) {
            if (AndroidFormats.isJni(f)) jni++;
            else funcs.add(f);
        }
        String abi = info.abi();
        boolean match = abi != null && abi.equals(Build.SUPPORTED_ABIS[0]);
        StringBuilder msg = new StringBuilder("形式: 共有ライブラリ (.so)  CPU: " + info.machineName()
                + (info.is64 ? " (64bit)" : " (32bit)") + "\n");
        if (!match) {
            msg.append("\n✖ この端末のアプリの部品 (" + Build.SUPPORTED_ABIS[0] + ") とは CPU の種類が違うので、読み込めません。"
                    + "ライブラリは、それを使うプログラムと同じ種類のものしか読み込めません。");
            new AlertDialog.Builder(this).setTitle(name).setMessage(msg.toString())
                    .setPositiveButton("閉じる", (d, w) -> tmp.delete()).setOnCancelListener(d -> tmp.delete()).show();
            return;
        }
        msg.append("ライブラリは単体では動かないので、読み込んで、中の関数を 1 つ呼びます。関数は main と同じ形"
                + " (int 関数(int argc, char **argv)) として呼び、戻った値を出します。違う形の関数は正しく動かないことがあります。\n"
                + "外から呼べる関数: " + funcs.size() + " 個" + (jni > 0 ? " (ほかに、Java から呼ぶ JNI の関数が " + jni
                + " 個。ここからは呼べません)" : "") + "\n"
                + "root で動いていないと、Android の制限で読み込めないことがあります。");
        String[] items = new String[funcs.size() + 1];
        items[0] = "読み込むだけ (初期化の処理だけを動かす)";
        for (int i = 0; i < funcs.size(); i++) items[i + 1] = funcs.get(i) + "()";
        new AlertDialog.Builder(this)
                .setTitle(name)
                .setMessage(msg.toString())
                .setPositiveButton("関数を選ぶ…", (d, w) -> new AlertDialog.Builder(this)
                        .setTitle("呼ぶ関数")
                        .setItems(items, (d2, which) -> {
                            if (which == 0) {
                                runSo(tmp, name, null, "");
                                return;
                            }
                            final String fn = funcs.get(which - 1);
                            final EditText argsField = dialogField("引数 (省略可)", "");
                            new AlertDialog.Builder(this)
                                    .setTitle(fn + "() を呼ぶ")
                                    .setView(dialogBody("関数に渡す引数 (空白で区切る):", argsField))
                                    .setPositiveButton("呼ぶ", (d3, w3) -> runSo(tmp, name, fn, argsField.getText().toString()))
                                    .setNegativeButton("キャンセル", (d3, w3) -> tmp.delete())
                                    .show();
                        })
                        .setOnCancelListener(d2 -> tmp.delete())
                        .show())
                .setNegativeButton("キャンセル", (d, w) -> tmp.delete())
                .setOnCancelListener(d -> tmp.delete())
                .show();
    }

    private void runSo(File tmp, String name, String fn, String args) {
        if (!shell_ok()) {
            tmp.delete();
            return;
        }
        File dir = new File(getCacheDir(), "br-so");
        dir.mkdirs();
        File so = new File(dir, ExtraRunners.safeFileName(name));
        try {
            copyFile(tmp, so);
        } catch (IOException e) {
            note("写せませんでした: " + e.getMessage());
            return;
        } finally {
            tmp.delete();
        }
        String helper = new File(getApplicationInfo().nativeLibraryDir, "libbrsocall.so").getAbsolutePath();
        String a = args.trim();
        String line = "LD_LIBRARY_PATH=" + sq(dir.getAbsolutePath()) + " " + sq(helper) + " " + sq(so.getAbsolutePath())
                + (fn == null ? "" : " " + sq(fn) + (a.isEmpty() ? "" : " " + a));
        appendOutput("> " + line + "\n");
        shell.send(line);
    }

    /** 読み込み用のスレッドで呼ぶ。分割 APK のまとめの中を取り出して調べ、インストールを確かめる */
    private void checkBundle(File tmp, String name, java.util.List<String> apks) {
        ui.post(() -> note("分割 APK のまとめを調べています: " + name + " (" + apks.size() + " 個の APK)"));
        File work = new File(getCacheDir(), "bundle-" + System.nanoTime());
        work.mkdirs();
        java.util.List<File> files = new java.util.ArrayList<>();
        File base = null;
        String baseName = AndroidFormats.baseApk(apks);
        try (java.util.zip.ZipFile z = new java.util.zip.ZipFile(tmp)) {
            int i = 0;
            for (String e : apks) {
                File out = new File(work, (i++) + "-" + ExtraRunners.safeFileName(e.substring(e.lastIndexOf('/') + 1)));
                try (InputStream in = z.getInputStream(z.getEntry(e))) {
                    java.nio.file.Files.copy(in, out.toPath());
                }
                files.add(out);
                if (e.equals(baseName)) base = out;
            }
        } catch (IOException | RuntimeException e) {
            Archive.deleteTree(work);
            tmp.delete();
            ui.post(() -> note("分割 APK のまとめを読めませんでした (" + name + "): " + e.getMessage()
                    + "\n(.apkm の新しい形は暗号化されていて、読めないことがあります)"));
            return;
        }
        final ApkCheck.Info info = ApkCheck.inspect(this, base);
        ExeScanner.Report report = null;
        if (Prefs.scanEnabled(this)) {
            report = new ExeScanner.Report();
            for (File f : files) {
                File sw = new File(work, "scan-" + f.getName());
                try {
                    ExeScanner.Report r = ApkCheck.scan(this, f, sw);
                    report.findings.addAll(r.findings);
                    report.truncated |= r.truncated;
                } finally {
                    Archive.deleteTree(sw);
                }
            }
        }
        final java.util.List<String> obbs = AndroidFormats.bundleObbs(tmp);
        final ExeScanner.Report fr = report;
        final ApkCheck.Score score = ApkCheck.score(info, report,
                info.sameSignerInstalled && getPackageName().equals(info.packageName));
        ui.post(() -> {
            appendOutput("[APK の検査] " + name + ": リスクのスコア " + score.points + " / 100 " + score.level() + "\n");
            Runnable install = () -> confirmBundleInstall(tmp, name, files, work, info, obbs, score);
            if (fr != null && fr.dangerous()) {
                showDangerScreen(tmp, name, fr, null, install, "このアプリ (分割 APK)", "インストール");
            } else {
                install.run();
            }
        });
    }

    private void confirmBundleInstall(File tmp, String name, java.util.List<File> files, File work,
                                      ApkCheck.Info info, java.util.List<String> obbs, ApkCheck.Score score) {
        final boolean root = shell != null && shell.isAlive() && shell.isRoot();
        // CPU ごとの分割 (config.arm64_v8a など) は、この端末に合うものだけを入れる。
        // 合うものが無く、32bit 用だけなら (64bit 専用の端末)、CPU の分割を外して入れてみる (部品を使うアプリは動かない)
        String abiNote = "";
        {
            java.util.List<File> keep = new java.util.ArrayList<>(), drop = new java.util.ArrayList<>();
            java.util.Set<String> splitAbis = new java.util.TreeSet<>();
            for (File f : files) {
                String a = ApkAbi.splitAbi(f.getName());
                if (a != null) splitAbis.add(a);
            }
            boolean match = ApkAbi.anySupported(splitAbis, Build.SUPPORTED_ABIS);
            for (File f : files) {
                String a = ApkAbi.splitAbi(f.getName());
                boolean ok = a == null;
                if (a != null && match) {
                    // 合うもののうち、いちばん優先するもの (SUPPORTED_ABIS の先頭に近いもの) だけを残す
                    for (String sa : Build.SUPPORTED_ABIS) {
                        if (splitAbis.contains(sa)) {
                            ok = sa.equals(a);
                            break;
                        }
                    }
                }
                (ok ? keep : drop).add(f);
            }
            if (!drop.isEmpty()) {
                StringBuilder dn = new StringBuilder();
                for (File f : drop) dn.append(dn.length() > 0 ? "・" : "").append(ApkAbi.splitAbi(f.getName()));
                abiNote = match ? "この端末に合わない CPU の分割 (" + dn + ") は入れません。\n"
                        : "⚠ CPU の分割が 32bit 用など、この端末に合わないものしかありません (" + dn + ")。"
                        + "その分割を外して入れます。部品を使うアプリは、起動したときか、その機能を使ったときに止まります"
                        + " (部品は CPU の命令そのものなので、64bit に変換はできません)。\n";
                for (File f : drop) f.delete();
                files = keep;
            }
        }
        final java.util.List<File> parts = files;
        long total = 0;
        StringBuilder list = new StringBuilder();
        for (File f : parts) {
            total += f.length();
            list.append("・").append(f.getName().replaceFirst("^\\d+-", "")).append(" (").append(f.length() / 1024)
                    .append(" KB)\n");
        }
        String about = (info.label.isEmpty() ? "" : info.label + "  ") + info.packageName + "  版 " + info.versionName
                + (info.signer.isEmpty() ? "" : "\n発行元 (署名): " + info.signer)
                + (info.otherSignerInstalled ? "\n⚠ 同じパッケージのアプリが別の署名で入っています (発行元が違います)" : "")
                + "\n\n" + score.text() + "\n\n";
        final long size = total;
        new AlertDialog.Builder(this)
                .setTitle("分割 APK をまとめてインストール")
                .setMessage(about + abiNote + parts.size() + " 個の APK (合計 " + (total / 1024) + " KB):\n" + list
                        + (obbs.isEmpty() ? "" : "\n追加データ (OBB) " + obbs.size() + " 個も、Android/obb に置きます\n")
                        + "\n" + (root ? "root 権限の pm で、確認画面なしにまとめてインストールします (同じアプリがあれば上書き更新)。"
                        : "Android 標準のインストールの確認画面を出します。") + "\n\n信頼できる入手元のものだけをインストールしてください。")
                .setPositiveButton("インストール", (d, w) -> {
                    if (root) installBundleRoot(tmp, parts, work, size, info.packageName, obbs);
                    else installBundleSession(tmp, parts, work, info.packageName, obbs);
                })
                .setNegativeButton("キャンセル", (d, w) -> {
                    tmp.delete();
                    Archive.deleteTree(work);
                })
                .setOnCancelListener(d -> {
                    tmp.delete();
                    Archive.deleteTree(work);
                })
                .show();
    }

    /** root: pm のインストールのセッションに、1 個ずつ流し込んでから確定する (pm はアプリの場所を直接読めないので cat で渡す) */
    private void installBundleRoot(File tmp, java.util.List<File> files, File work, long total, String pkg,
                                   java.util.List<String> obbs) {
        StringBuilder sb = new StringBuilder();
        sb.append("sid=$(pm install-create -r -S ").append(total)
                .append(" | sed -n 's/.*\\[\\([0-9]*\\)\\].*/\\1/p'); ")
                .append("if [ -z \"$sid\" ]; then echo 'インストールを始められませんでした'; else ");
        int i = 0;
        for (File f : files) {
            sb.append("cat ").append(sq(f.getAbsolutePath())).append(" | pm install-write -S ").append(f.length())
                    .append(" \"$sid\" split").append(i++).append(".apk - >/dev/null && ");
        }
        sb.append("pm install-commit \"$sid\"; fi");
        String obbDir = extractObbs(tmp, obbs, work);
        if (obbDir != null && pkg.matches("[A-Za-z0-9_.]+")) {
            sb.append("; mkdir -p /sdcard/Android/obb/").append(pkg).append(" && cp -r ").append(sq(obbDir))
                    .append("/. /sdcard/Android/obb/").append(pkg).append("/ && echo '追加データ (OBB) を置きました'");
        }
        sb.append("; rm -rf ").append(sq(work.getAbsolutePath()));
        tmp.delete();
        appendOutput("> (分割 APK を " + files.size() + " 個まとめてインストール)\n");
        shell.send(sb.toString());
    }

    /** まとめの中の OBB を work/obb に取り出す (無ければ null) */
    private String extractObbs(File tmp, java.util.List<String> obbs, File work) {
        if (obbs.isEmpty()) return null;
        File dir = new File(work, "obb");
        try (java.util.zip.ZipFile z = new java.util.zip.ZipFile(tmp)) {
            for (String e : obbs) {
                String rest = e.substring("Android/obb/".length());
                int slash = rest.indexOf('/');
                File out = new File(dir, slash >= 0 ? rest.substring(slash + 1) : rest);
                if (!out.getCanonicalPath().startsWith(dir.getCanonicalPath())) continue;
                out.getParentFile().mkdirs();
                try (InputStream in = z.getInputStream(z.getEntry(e))) {
                    java.nio.file.Files.copy(in, out.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
                }
            }
        } catch (IOException e) {
            return null;
        }
        return dir.getAbsolutePath();
    }

    /** root なし: Android の PackageInstaller のセッションで入れる (確認の画面は Android が出す) */
    private void installBundleSession(File tmp, java.util.List<File> files, File work, String pkg,
                                      java.util.List<String> obbs) {
        new Thread(() -> {
            String err = null;
            try {
                android.content.pm.PackageInstaller pi = getPackageManager().getPackageInstaller();
                android.content.pm.PackageInstaller.SessionParams params = new android.content.pm.PackageInstaller.SessionParams(
                        android.content.pm.PackageInstaller.SessionParams.MODE_FULL_INSTALL);
                int sid = pi.createSession(params);
                try (android.content.pm.PackageInstaller.Session s = pi.openSession(sid)) {
                    int i = 0;
                    for (File f : files) {
                        try (InputStream in = new java.io.FileInputStream(f);
                             OutputStream out = s.openWrite("split" + (i++) + ".apk", 0, f.length())) {
                            byte[] buf = new byte[65536];
                            int n;
                            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                            s.fsync(out);
                        }
                    }
                    Intent result = new Intent(INSTALL_RESULT).setPackage(getPackageName());
                    int flags = android.app.PendingIntent.FLAG_UPDATE_CURRENT
                            | (Build.VERSION.SDK_INT >= 31 ? android.app.PendingIntent.FLAG_MUTABLE : 0);
                    android.app.PendingIntent pend = android.app.PendingIntent.getBroadcast(this, sid, result, flags);
                    s.commit(pend.getIntentSender());
                }
                // OBB は、アプリがそこに書けるとき (全ファイルへのアクセス) だけ置く
                String obbDir = extractObbs(tmp, obbs, work);
                if (obbDir != null && pkg.matches("[A-Za-z0-9_.]+")) {
                    File dest = new File(Environment.getExternalStorageDirectory(), "Android/obb/" + pkg);
                    File[] fs = new File(obbDir).listFiles();
                    if (dest.mkdirs() || dest.isDirectory()) {
                        if (fs != null) for (File f : fs) copyFile(f, new File(dest, f.getName()));
                    }
                }
            } catch (IOException | RuntimeException e) {
                err = e.getMessage();
            } finally {
                tmp.delete();
                Archive.deleteTree(work);
            }
            final String e2 = err;
            ui.post(() -> note(e2 == null ? "インストールの確認の画面を出しました" : "インストールできませんでした: " + e2));
        }, "bundle-install").start();
    }

    /** PackageInstaller の結果を受け取る (確認の画面を出す・結果を伝える) */
    static final String INSTALL_RESULT = "site.springcat.bionicrunner.INSTALL_RESULT";
    private final android.content.BroadcastReceiver installReceiver = new android.content.BroadcastReceiver() {
        @Override
        public void onReceive(android.content.Context c, Intent intent) {
            int status = intent.getIntExtra(android.content.pm.PackageInstaller.EXTRA_STATUS, -999);
            if (status == android.content.pm.PackageInstaller.STATUS_PENDING_USER_ACTION) {
                Intent confirm = intent.getParcelableExtra(Intent.EXTRA_INTENT);
                if (confirm != null) {
                    confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                    try {
                        startActivity(confirm);
                    } catch (ActivityNotFoundException ignored) {
                        // 出せない
                    }
                }
            } else if (status == android.content.pm.PackageInstaller.STATUS_SUCCESS) {
                note("✔ インストールしました");
            } else {
                String m = intent.getStringExtra(android.content.pm.PackageInstaller.EXTRA_STATUS_MESSAGE);
                note("インストールできませんでした (" + status + "): " + (m == null ? "" : m));
            }
        }
    };

    // ------------------------------------------------------ Linux のパッケージ (.deb・.rpm・AppImage)

    /** 読み込み用のスレッドで呼ぶ。中の一式を取り出し、圧縮ファイルとして展開・登録する */
    private void openPackage(File tmp, String name, PackageFormats.Kind kind) {
        ui.post(() -> note(kind.label + " の中身を取り出しています: " + name
                + "\n(インストールの手順 (スクリプト) は動かさず、中のファイルだけを取り出します)"));
        File work = new File(getCacheDir(), "pkg-" + System.nanoTime());
        try {
            File p = PackageFormats.payload(kind, tmp, work);
            String pn = p.getName();
            // cpio を圧縮したもの・zstd などで圧縮した tar は、先に 1 段だけ伸ばす (gz・xz・bz2 の tar はそのまま展開できる)
            if (pn.startsWith("payload.cpio.") || pn.endsWith(".tar.zst") || pn.endsWith(".tar.lzma")) {
                Archive.Format f = Archive.detect(p);
                if (f == Archive.Format.NONE || f == Archive.Format.UNSUPPORTED) {
                    throw new IOException("中身の圧縮の形 (" + pn + ") を展開できません");
                }
                Archive.Result r = Archive.extract(p, f, new File(work, "inner"), "inner");
                if (r.files.size() != 1) throw new IOException("中身の形が思っていたのと違います");
                p = r.files.get(0).file;
            }
            Archive.Format f = Archive.detect(p);
            if (f == Archive.Format.NONE || f == Archive.Format.UNSUPPORTED) {
                throw new IOException(kind == PackageFormats.Kind.APPIMAGE
                        ? "中身 (SquashFS) を展開できません。新しい圧縮の形の AppImage かもしれません"
                        : "中身を展開できません");
            }
            openArchive(p, name, f);
        } catch (IOException | RuntimeException e) {
            final String why = String.valueOf(e.getMessage());
            ui.post(() -> note("取り出せませんでした (" + name + "): " + why));
        } finally {
            tmp.delete();
            Archive.deleteTree(work);
        }
    }

    // ------------------------------------------------------ ELF・exe 以外のもの (Windows・DOS・言語のソース)

    /** 読み込み用のスレッドで呼ぶ。要るものが入っているかと、危険な記述が無いかを調べてから聞く */
    private void prepareExtraRunner(File tmp, String name, ExtraRunners.Runner r) {
        java.util.Set<String> pkgs = Linux.ready(this) ? LinuxAddons.installedPackages(this)
                : new java.util.HashSet<>();
        boolean ok = ExtraRunners.ready(this, r, pkgs);
        String warn = null;
        if (Prefs.scanEnabled(this)) {
            try {
                ExeScanner.Report rep = ExeScanner.scan(tmp);
                Yara.addFindings(this, rep, tmp, null);
                if (rep.dangerous()) {
                    StringBuilder sb = new StringBuilder();
                    for (ExeScanner.Finding f : rep.findings) {
                        if (sb.length() < 400) sb.append("・").append(f.title).append('\n');
                    }
                    warn = sb.toString();
                }
            } catch (IOException ignored) {
                // 検査できなくても続ける
            }
        }
        final String w = warn;
        ui.post(() -> showExtraRunner(tmp, name, r, ok, w));
    }

    private void showExtraRunner(File tmp, String name, ExtraRunners.Runner r, boolean ok, String warn) {
        StringBuilder msg = new StringBuilder("形式: " + r.label + "\n");
        switch (r.needs) {
            case WINE:
                msg.append("動かし方: Wine (Windows の D: ドライブに写して、wine ")
                        .append(r.command.replace("%f", "D:\\" + ExtraRunners.safeFileName(name))).append(")\n");
                break;
            case DOSBOX:
                msg.append("動かし方: Linux 環境の DOSBox (DOSBox 専用の画面「DsBx サーバー」に出ます。音は出ません)\n");
                break;
            default:
                msg.append("動かし方: Linux 環境で ").append(r.command.replace("%f", ExtraRunners.safeFileName(name)))
                        .append("\n(出力はコマンドプロンプトに出ます。窓を出すプログラムは X11 の画面に出ます)\n");
                break;
        }
        msg.append("要るもの: ").append(ExtraRunners.needsLabel(r)).append(ok ? " ✔ 入っています" : " ✖ まだ入っていません")
                .append('\n');
        if (r.caution != null) msg.append("\n⚠ ").append(r.caution).append('\n');
        if (warn != null) msg.append("\n⚠ 危険な操作の記述が見つかりました:\n").append(warn);
        AlertDialog.Builder b = new AlertDialog.Builder(this)
                .setTitle(name)
                .setMessage(msg.toString())
                .setOnCancelListener(d -> tmp.delete());
        if (ok) {
            b.setPositiveButton("実行", (d, w) -> runExtra(tmp, name, r, false));
            if (name.toLowerCase(java.util.Locale.ROOT).endsWith(".jar")) {
                b.setNeutralButton("X11 の画面で", (d, w) -> runExtra(tmp, name, r, true));
            }
        } else {
            b.setPositiveButton("追加機能を開く", (d, w) -> {
                tmp.delete();
                startActivity(new Intent(this, LinuxAddonsActivity.class));
            });
        }
        b.setNegativeButton("キャンセル", (d, w) -> tmp.delete());
        b.show();
    }

    /** 写してから、コマンドプロンプトで動かす。x11 が真なら、X の画面を開いてそこで動かす (窓のあるアプリ用) */
    private void runExtra(File tmp, String name, ExtraRunners.Runner r, boolean x11) {
        if (r.needs == ExtraRunners.Needs.DOSBOX) {
            // DOSBox は X11 ではなく、専用の画面サーバー (DsBx サーバー) で動かす
            String dn = ExtraRunners.dosName(ExtraRunners.safeFileName(name));
            File dir = new File(Linux.rootfs(this), "root/dos");
            dir.mkdirs();
            try {
                copyFile(tmp, new File(dir, dn));
            } catch (IOException e) {
                note("写せませんでした: " + e.getMessage());
                return;
            } finally {
                tmp.delete();
            }
            startActivity(AppServerActivity.intent(this, AppServerActivity.Server.DSBX, "/root/dos/" + dn));
            return;
        }
        if (!shell_ok()) {
            tmp.delete();
            return;
        }
        String safe = ExtraRunners.safeFileName(name);
        String line;
        try {
            switch (r.needs) {
                case WINE: {
                    File dest = new File(Wine.shared(this), safe);
                    copyFile(tmp, dest);
                    line = "wine " + r.command.replace("%f", sq("D:\\" + safe));
                    break;
                }
                case DOSBOX: {
                    String dn = ExtraRunners.dosName(safe);
                    File dir = new File(Linux.rootfs(this), "root/dos");
                    dir.mkdirs();
                    copyFile(tmp, new File(dir, dn));
                    line = "x11 >/dev/null; linux sh -c " + sq(waitX11() + "exec dosbox " + sq("/root/dos/" + dn) + " -exit")
                            + " >/dev/null 2>&1 &";
                    break;
                }
                default: {
                    File dir = new File(Linux.rootfs(this), "root/run");
                    dir.mkdirs();
                    copyFile(tmp, new File(dir, safe));
                    String cmd = "cd /root/run && " + r.command.replace("%f", sq("/root/run/" + safe));
                    line = x11 ? "x11 >/dev/null; linux sh -c " + sq(waitX11() + cmd) + " >/dev/null 2>&1 &"
                            : "linux sh -c " + sq(cmd);
                    break;
                }
            }
        } catch (IOException e) {
            note("写せませんでした: " + e.getMessage());
            return;
        } finally {
            tmp.delete();
        }
        appendOutput("> " + line + "\n");
        shell.send(line);
    }

    /** X サーバーが待ち受けるまで (最大 90 秒) 待つシェルの文 */
    private static String waitX11() {
        return "i=0; while [ ! -S /tmp/.X11-unix/X1 ] && [ $i -lt 90 ]; do sleep 1; i=$((i+1)); done; ";
    }

    private static void copyFile(File from, File to) throws IOException {
        java.nio.file.Files.copy(from.toPath(), to.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
    }

    /** アプリに入っている、glibc 用のプログラムが使えるライブラリの名前 (CPU ごと)。起動時に裏で作る */
    private static final java.util.Map<String, java.util.Set<String>> bundledLibs =
            new java.util.concurrent.ConcurrentHashMap<>();

    private static void loadBundledLibs(android.content.Context c) {
        for (String abi : new String[]{"arm64-v8a", "armeabi-v7a", "x86_64", "x86"}) {
            java.util.Set<String> names = new java.util.HashSet<>();
            zipNames(c, "glibc/" + abi + ".zip", null, names);
            // x86_64 のプログラムを Box64 で動かすときは、Box64 の補助ライブラリも使える
            if (abi.equals("x86_64")) zipNames(c, "box64/arm64-v8a.zip", "x86_64/", names);
            if (!names.isEmpty()) bundledLibs.put(abi, names);
        }
    }

    private static void zipNames(android.content.Context c, String asset, String prefix, java.util.Set<String> out) {
        try (java.util.zip.ZipInputStream z = new java.util.zip.ZipInputStream(c.getAssets().open(asset))) {
            java.util.zip.ZipEntry e;
            while ((e = z.getNextEntry()) != null) {
                String n = e.getName();
                if (prefix != null && !n.startsWith(prefix)) continue;
                out.add(n.substring(n.lastIndexOf('/') + 1));
            }
        } catch (IOException ignored) {
            // その CPU 用は入っていない
        }
    }

    /**
     * glibc 用のプログラムが必要とするライブラリのうち、アプリにも、パッケージの中にも、同じフォルダにも
     * 無いもの。調べられない (一覧がまだ無い・glibc 用でない) ときは空
     */
    private List<String> missingLibs(ElfInfo info, File exe, Archive.Pkg pkg) {
        List<String> out = new java.util.ArrayList<>();
        if (info.kind != ElfInfo.Kind.FOREIGN_LIBC || !Glibc.supports(info) || info.needed.isEmpty()) return out;
        java.util.Set<String> have = bundledLibs.get(info.abi());
        if (have == null) return out;
        java.util.Set<String> local = new java.util.HashSet<>();
        if (pkg != null) for (Archive.Entry e : pkg.result.files) local.add(e.file.getName());
        File[] near = exe.getParentFile() == null ? null : exe.getParentFile().listFiles();
        if (near != null) for (File f : near) local.add(f.getName());
        for (String n : info.needed) {
            if (n.startsWith("ld-linux") || have.contains(n) || local.contains(n)) continue;
            out.add(n);
        }
        return out;
    }

    /** Windows の exe の検査の結果 (構造の検査と ClamAV)。登録の画面に出すまで、ファイルの場所で覚えておく */
    static final class PeScan {
        ExeScanner.PeReport pe;
        /** ClamAV の定義があって調べたか */
        boolean clamChecked;
        /** 一致した定義の名前 (一致しなければ null) */
        String clamHit;
    }

    private final java.util.Map<String, PeScan> peScans = new java.util.concurrent.ConcurrentHashMap<>();

    /** Windows の exe を調べる (構造の検査と、ClamAV の定義との照合)。読み込み用のスレッドで呼ぶ */
    private PeScan scanWindows(File f, ExeScanner.Report strings) {
        PeScan r = new PeScan();
        r.pe = ExeScanner.scanPe(f);
        r.clamChecked = AvDefs.ready(this);
        if (strings != null) {
            for (ExeScanner.Finding x : strings.findings) {
                if (x.title.startsWith("ウイルスの定義 (ClamAV)")) r.clamHit = x.title;
            }
        } else if (r.clamChecked) {
            ExeScanner.Report tmp = new ExeScanner.Report();
            addDefinitionHit(tmp, f, null);
            if (!tmp.findings.isEmpty()) r.clamHit = tmp.findings.get(0).title;
        }
        return r;
    }

    /** 構造の検査と ClamAV の結果を、色の付いた欄にする */
    private TextView peBanner(PeScan scan) {
        ExeScanner.PeReport pe = scan.pe;
        StringBuilder sb = new StringBuilder();
        int color;
        if (pe.error != null && pe.findings.isEmpty()) {
            sb.append("🔎 構造の検査: 調べられませんでした (").append(pe.error).append(")");
            color = 0xFF475569;
        } else if (pe.level == ExeScanner.PeLevel.OK) {
            sb.append("🔎 構造の検査 (Windows のプログラムの作り): 問題なし (").append(pe.score).append(" 点)");
            color = 0xFF15803D;
        } else {
            sb.append(pe.level == ExeScanner.PeLevel.DANGER ? "⛔ " : "⚠ ").append("構造の検査: ")
                    .append(pe.level.label).append(" (").append(pe.score).append(" 点)\n")
                    .append("危険なプログラムによくある特徴が見つかりました:");
            color = pe.level == ExeScanner.PeLevel.DANGER ? 0xFFB91C1C : 0xFFB45309;
        }
        if (pe.level != ExeScanner.PeLevel.OK) {
            for (ExeScanner.PeFinding x : pe.findings) {
                sb.append("\n・").append(x.title).append(" (+").append(x.points).append(")\n   ").append(x.reason);
            }
            sb.append("\n(").append(ExeScanner.PE_CAUTION).append(" 点以上で要注意、").append(ExeScanner.PE_DANGER)
                    .append(" 点以上で危険。信頼できるものでなければ実行しないでください)");
        }
        sb.append("\n🦠 ウイルスの定義 (ClamAV): ");
        if (scan.clamHit != null) {
            sb.append("一致しました — ").append(scan.clamHit);
            color = 0xFFB91C1C;
        } else if (scan.clamChecked) {
            sb.append("一致しませんでした");
        } else {
            sb.append("まだありません (セキュリティの画面の「定義の更新」で取れます)");
        }
        sb.append("\n(どちらも簡易検査のため、安全を保証するものではありません)");
        TextView t = new TextView(this);
        t.setText(sb.toString());
        t.setTextColor(Color.WHITE);
        t.setTextSize(13);
        t.setBackgroundColor(color);
        t.setPadding(dp(12), dp(10), dp(12), dp(10));
        return t;
    }

    /** 構造の検査が「要注意」以上か、ClamAV の定義に一致したか (実行の前に確かめる必要があるか) */
    private static boolean peWarn(PeScan scan) {
        return scan != null && (scan.pe.level != ExeScanner.PeLevel.OK || scan.clamHit != null);
    }

    /** 実行ファイル 1 個を調べて、登録の確認 (危険な記述があれば警告) を出す。読み込み用スレッドで呼ぶ */
    private void inspectFile(final File tmp, final String name) {
        ElfInfo info;
        try {
            info = ElfInfo.read(tmp);
        } catch (IOException e) {
            info = new ElfInfo();
        }
        final ElfInfo fi = info;
        // 危険な操作の記述が無いか検査する (設定で切っていれば省く)
        ExeScanner.Report report = null;
        if (Prefs.scanEnabled(this)) {
            try {
                report = ExeScanner.scan(tmp);
            } catch (IOException e) {
                report = null; // 読めなかった: 検査なしとして扱う
            }
            // 追加してある YARA ルールでも調べる
            if (report != null) Yara.addFindings(this, report, tmp, null);
            // ウイルスの定義 (セキュリティの「定義の更新」で取ったもの) とも照合する
            if (report != null) addDefinitionHit(report, tmp, null);
        }
        final ExeScanner.Report fr = report;
        // Windows の exe は、構造の検査もする (暗号化して中身を隠すプログラムは文字列の検査では見つけにくい)
        if (fi.kind == ElfInfo.Kind.WINDOWS_PE && Prefs.scanEnabled(this)) {
            peScans.put(tmp.getAbsolutePath(), scanWindows(tmp, fr));
        }
        ui.post(() -> {
            if (fi.kind == ElfInfo.Kind.SHARED_OBJECT) {
                // 共有ライブラリ (.so): 読み込んで、中の関数を呼ぶ
                Runnable open = () -> showSoDialog(tmp, name, fi);
                if (fr != null && fr.dangerous()) {
                    showDangerScreen(tmp, name, fr, null, open, "このライブラリ (.so)", "読み込む");
                } else {
                    open.run();
                }
                return;
            }
            if (fr != null && fr.dangerous()) showDangerScreen(tmp, name, fi, fr, null);
            else showExecDialog(tmp, name, fi, fr != null, null);
        });
    }

    // ------------------------------------------------------ ソースをそのまま実行

    /** 実行モードで動かしている HTML / JavaScript / TypeScript (画面には出さないブラウザ部品) */
    private android.webkit.WebView webRun;
    private Runnable webRunTimeout;
    /** 実行モードのページに <localbase> があるときの、近くの端末との通信 (無ければ null) */
    private LocalBase webRunLocal;
    /** 実行モードの制限時間。終わらないプログラム (ゲームなど) を動かしたままにしないため */
    private static final int WEB_RUN_LIMIT_MS = 30_000;

    /** 入力欄の「/run ファイル [game|run]」を処理する */
    private void runCommand(String args) {
        if (!shell_ok()) return;
        appendOutput("> /run " + args + "\n");
        if (args.isEmpty()) {
            note("使い方: /run ファイル [game|run]\n  game = ゲームモード (画面で動かす)、run = 実行モード"
                    + " (出力を表示して終わる)。省くと選べます。\n  実行できる種類: " + Lang.supported());
            return;
        }
        String mode = "";
        String[] words = {" game", " -g", " ゲーム", " run", " -r", " 実行"};
        for (int i = 0; i < words.length; i++) {
            if (args.endsWith(words[i])) {
                mode = i < 3 ? "game" : "run";
                args = args.substring(0, args.length() - words[i].length()).trim();
                break;
            }
        }
        // 引用符で囲んであれば外す (名前に空白があるファイル用)
        if (args.length() >= 2 && (args.charAt(0) == '"' || args.charAt(0) == '\'')
                && args.charAt(args.length() - 1) == args.charAt(0)) {
            args = args.substring(1, args.length() - 1);
        }
        shell.send("__br_run " + sq(mode) + " " + sq(args));
    }

    private boolean shell_ok() {
        if (shell != null && shell.isAlive()) return true;
        Toast.makeText(this, "シェルが動いていません。「再起動」を押してください",
                Toast.LENGTH_SHORT).show();
        return false;
    }

    /** モードが決まっていなければ選んでもらってから実行する。path は元のファイルの場所 */
    private void chooseRunMode(String mode, final String path) {
        final Lang lang = Lang.of(path);
        final String name = new File(path).getName();
        if (lang == null) {
            note("この種類のファイルは実行できません: " + name + "\n実行できる種類: " + Lang.supported()
                    + "\nC / C++ / Rust / Java などは、コンパイルして実行ファイルにしてから"
                    + "「実行ファイル」で選んでください。");
            return;
        }
        if (mode.equals("game") || mode.equals("run")) {
            runSource(lang, mode, path);
            return;
        }
        String gameHelp = lang.type == Lang.Type.WEB
                ? "画面いっぱいに表示して動かします。キャンバスに描くゲームなどはこちら。"
                : "色やカーソル移動を使える端末の画面で動かします。文字で描くゲームなどはこちら。";
        new AlertDialog.Builder(this)
                .setTitle(name + "  (" + lang.label + ")")
                .setMessage("ゲームモード: " + gameHelp + "誤りがあれば、画面にエラーとコードを表示します。\n\n"
                        + "実行モード: コマンドプロンプトで動かし、出力と終了コード (exit 0 など) を表示します。")
                .setPositiveButton("ゲームモード", (d, w) -> runSource(lang, "game", path))
                .setNeutralButton("実行モード", (d, w) -> runSource(lang, "run", path))
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private void runSource(Lang lang, String mode, String path) {
        String lib = getApplicationInfo().nativeLibraryDir;
        if (!lang.available(lib)) {
            note(lang.label + " の処理系は、この端末の CPU 用には入っていません");
            return;
        }
        if (BigJs.needs(lang) && !BigJs.enabled(this)) {
            note(BigJs.NOT_INSTALLED);
            return;
        }
        // アプリが元のファイルを読めなければ (root でしか読めない場所など)、シェルが作った写しを使う
        File staged = new File(getCacheDir(), "br-run/src");
        String readable = new File(path).canRead() ? path : staged.getAbsolutePath();
        boolean game = mode.equals("game");
        if (lang.type == Lang.Type.WEB) {
            if (game) {
                startActivity(new Intent(this, WebGameActivity.class)
                        .putExtra(WebGameActivity.EXTRA_FILE, readable)
                        .putExtra(WebGameActivity.EXTRA_ORIGIN, path));
            } else {
                startWebRun(lang, readable, path);
            }
        } else if (game) {
            startActivity(TermGameActivity.newWindow(this)
                    .putExtra(TermGameActivity.EXTRA_FILE, readable)
                    .putExtra(TermGameActivity.EXTRA_ORIGIN, path));
        } else {
            // シェルの中で動かす (今いるフォルダや root 権限はシェルのまま)。終わったら終了コードを出す
            StringBuilder cmd = new StringBuilder();
            for (String a : lang.argv(lib, path)) cmd.append(sq(a)).append(' ');
            sendLine(cmd + "; echo \"exit $?\"");
        }
    }

    /** 実行モード (HTML / JS / TS): 画面に出さないブラウザ部品で動かし、出力をここへ流す */
    private void startWebRun(Lang lang, String readable, String origin) {
        if (webRun != null) stopWebRun(130, "前の実行を止めました");
        String source;
        try {
            source = WebGameActivity.readText(new File(readable));
        } catch (IOException e) {
            note("読み込めませんでした: " + e.getMessage());
            return;
        }
        final android.webkit.WebView web;
        try {
            web = new android.webkit.WebView(this);
        } catch (RuntimeException e) {
            note("この端末ではブラウザ部品 (WebView) を使えません: " + e.getMessage());
            return;
        }
        webRun = web;
        web.setWebViewClient(new android.webkit.WebViewClient());
        RunBridge bridge = new RunBridge(lang.id, "run", new File(origin).getName(), source,
                new RunBridge.Listener() {
                    @Override
                    public void onOutput(String text, boolean error) {
                        if (webRun == web) appendOutput(text);
                    }

                    @Override
                    public void onExit(int code) {
                        ui.post(() -> {
                            if (webRun == web) stopWebRun(code, null);
                        });
                    }
                });
        bridge.track(WebStore.dir(this), new File(origin).getAbsolutePath());
        RunBridge.attach(web, bridge);
        webRunTimeout = () -> stopWebRun(124, "30 秒たっても終わらないので止めました"
                + " (動き続けるプログラムはゲームモードで実行してください)");
        ui.postDelayed(webRunTimeout, WEB_RUN_LIMIT_MS);
        webRunLocal = RunBridge.load(web, bridge, new File(origin).getParentFile());
    }

    private void stopWebRun(int code, String why) {
        android.webkit.WebView web = webRun;
        if (web == null) return;
        webRun = null;
        ui.removeCallbacks(webRunTimeout);
        if (webRunLocal != null) {
            webRunLocal.stop();
            webRunLocal = null;
        }
        web.stopLoading();
        web.destroy();
        // 出力の最後が改行で終わっていなくても、終了コードは行の頭に出す
        appendOutput((why == null ? "" : "\n" + why) + "\nexit " + code + "\n");
    }

    // ------------------------------------------------------------ YARA ルール

    /** 受け取った YARA ルールの書き方を確かめ、使い道を選んでもらう。読み込み用スレッドで呼ぶ */
    private void openYaraRule(final File tmp, final String name) {
        String problem;
        try {
            problem = Yara.check(this, tmp);
        } catch (IOException e) {
            problem = e.getMessage();
        }
        if (problem != null) {
            tmp.delete();
            final String why = problem;
            ui.post(() -> note("YARA ルールを読み込めませんでした (" + name + "):\n" + why));
            return;
        }
        ui.post(() -> showYaraDialog(tmp, name));
    }

    private void showYaraDialog(final File tmp, final String name) {
        final boolean[] keep = {false};
        new AlertDialog.Builder(this)
                .setTitle(name)
                .setMessage("YARA ルール (書き方の確認: 問題なし)\n\n"
                        + "「検知に追加」: 実行ファイルや圧縮ファイルを開くときの検査で、このルールも使います。"
                        + "一致すると赤い警告画面で実行を止めます。設定の「個人設定」から外せます。\n\n"
                        + "「ファイルをスキャン」: 選んだファイルを、このルールで今すぐ調べます。")
                .setPositiveButton("検知に追加", (d, w) -> {
                    keep[0] = true;
                    try {
                        note("YARA ルールを検知に追加しました: " + Yara.install(this, tmp, name));
                    } catch (IOException e) {
                        tmp.delete();
                        note("追加できませんでした (" + name + "): " + e.getMessage());
                    }
                })
                .setNeutralButton("ファイルをスキャン", (d, w) -> {
                    keep[0] = true;
                    yaraRule = tmp;
                    yaraRuleName = name;
                    pick(REQ_PICK_YARA_TARGET, "*/*");
                })
                .setNegativeButton("キャンセル", null)
                .setOnDismissListener(d -> {
                    if (!keep[0]) tmp.delete();
                })
                .show();
    }

    /** 選ばれたファイルをルールで調べ、結果を画面に出す。終わったらルールの画面へ戻る */
    private void scanWithRule(final File rule, final String ruleName, final Uri target) {
        final String targetName = safeName(displayName(target));
        note("YARA で検査中: " + targetName);
        new Thread(() -> {
            final File tmp = new File(getCacheDir(), "yara-target-" + System.nanoTime());
            final StringBuilder sb = new StringBuilder();
            try (InputStream in = getContentResolver().openInputStream(target)) {
                if (in == null) throw new IOException("開けませんでした");
                byte[] buf = new byte[65536];
                try (OutputStream out = new FileOutputStream(tmp)) {
                    int n;
                    while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                }
                List<Yara.Match> matches = Yara.scan(this, rule, tmp);
                sb.append("YARA の検査結果: ").append(targetName).append(" (ルール: ")
                        .append(ruleName).append(")\n");
                if (matches.isEmpty()) sb.append("  一致するルールはありませんでした");
                for (Yara.Match m : matches) {
                    sb.append("  ● 一致: ").append(m.rule);
                    if (!m.detail.isEmpty()) sb.append("   ").append(m.detail);
                    sb.append('\n');
                }
            } catch (IOException | SecurityException e) {
                sb.setLength(0);
                sb.append("YARA で検査できませんでした (").append(targetName).append("): ")
                        .append(e.getMessage());
            } finally {
                tmp.delete();
            }
            ui.post(() -> {
                note(sb.toString().trim());
                showYaraDialog(rule, ruleName);
            });
        }, "yara-scan").start();
    }

    // ------------------------------------------------------------ 圧縮ファイル

    /**
     * 圧縮ファイル (tar.gz・zip など) を展開し、中の実行ファイルを登録できるようにする。
     * 読み込み用スレッドで呼ぶ。tmp は展開が済んだら消す。
     */
    private void openArchive(final File tmp, final String name, Archive.Format format) {
        ui.post(() -> note("展開中: " + name));
        File staging = null;
        final Archive.Result result;
        try {
            staging = Archive.newStaging(getFilesDir());
            result = Archive.extract(tmp, format, new File(staging, "root"),
                    safeName(Archive.stripExtension(name)));
        } catch (IOException | RuntimeException e) {
            if (staging != null) Archive.deleteTree(staging);
            if (e instanceof ZipCrypt.PasswordException) {
                // パスワード付き: zip.exe ならパスワードを入れて解凍できる
                File handoff = keepForZipApp(tmp);
                ui.post(() -> offerZipApp(handoff, name, "パスワード付きの圧縮ファイルです: " + name
                        + "\nzip.exe でパスワードを入れて解凍できます。"));
                return;
            }
            tmp.delete();
            final String why = e instanceof java.io.EOFException
                    || e instanceof java.util.zip.ZipException
                    ? "圧縮ファイルが壊れているか、途中で切れています" : String.valueOf(e.getMessage());
            ui.post(() -> note("展開に失敗しました (" + name + "): " + why));
            return;
        }
        // Windows の exe (インストーラーや自己解凍形式) を開いたのか。結果の説明に使う
        final boolean fromExe = Archive.isWindowsExe(tmp);
        // exe に埋め込まれたアイコンがあれば、消す前に取り出しておく
        final File exeIcon = fromExe && result.tree
                ? Icons.fromWindowsExe(tmp, new File(staging, "exe-icon")) : null;
        // 実行できるものが無かったときに zip.exe で解凍できるよう、元のファイルはまだ消さずに取っておく
        final File handoff = keepForZipApp(tmp);
        if (!result.tree) {
            // 圧縮されていただけの 1 個のファイル (prog.gz など)。取り出して、ふつうの実行ファイルとして扱う
            Archive.Entry only = result.files.get(0);
            File one = new File(Archive.pkgRoot(getFilesDir()), ".incoming-file-" + System.nanoTime());
            boolean moved = only.file.renameTo(one);
            Archive.deleteTree(staging);
            if (handoff != null) handoff.delete();
            if (moved) inspectFile(one, only.path);
            else ui.post(() -> note("展開に失敗しました (" + name + ")"));
            return;
        }
        final List<Archive.Entry> candidates =
                Archive.candidates(result, name, Build.SUPPORTED_ABIS);
        if (candidates.isEmpty()) {
            Archive.deleteTree(staging);
            final String msg = fromExe
                    ? "この exe はインストーラー (または自己解凍形式) で、中身を展開できましたが、"
                    + "Linux / Android 用の実行ファイルは入っていませんでした (" + result.files.size()
                    + " 個)。Windows 用のプログラムを Linux 用に変換することはできません。"
                    : "実行できるファイルが見つかりませんでした: " + name + " (中のファイル "
                    + result.files.size() + " 個に、ELF の実行ファイルもスクリプトもありません)";
            ui.post(() -> {
                note(msg);
                offerZipApp(handoff, name, msg + "\n\n中の " + result.files.size()
                        + " 個のファイルは、zip.exe で好きな場所に解凍できます。");
            });
            return;
        }
        if (handoff != null) handoff.delete();
        final ExeScanner.Report report = Prefs.scanEnabled(this) ? scanAll(result) : null;
        if (report != null) {
            File root = new File(staging, "root");
            Yara.addFindings(this, report, root, root);
        }
        final Archive.Pkg pkg = new Archive.Pkg();
        pkg.staging = staging;
        pkg.result = result;
        pkg.icon = exeIcon;
        ui.post(() -> chooseArchiveExe(pkg, candidates, name, report));
    }

    /** 定義との照合に使う (static の検査処理から使うため) */
    private static volatile android.content.Context appContext;

    /** ウイルスの定義のハッシュ値と一致したら、検査結果に加える (定義が無ければ何もしない) */
    private static void addDefinitionHit(ExeScanner.Report report, File f, String where) {
        android.content.Context c = appContext;
        if (c == null || !AvDefs.ready(c) || f.length() > 200L * 1024 * 1024) return;
        try {
            String hit = AvDefs.lookup(c, AvDefs.hashes(f), f.length());
            if (hit != null) {
                report.findings.add(0, new ExeScanner.Finding("ウイルスの定義 (ClamAV) に一致: " + hit,
                        (where == null ? "" : where + ": ") + "既知の脅威と同じファイルです"));
            }
        } catch (IOException ignored) {
            // 読めない
        }
    }

    /** 展開した全ファイルを検査し、見つかった記述をどのファイルのものか分かる形でまとめる */
    private static ExeScanner.Report scanAll(Archive.Result result) {
        ExeScanner.Report all = new ExeScanner.Report();
        java.util.Set<String> seen = new java.util.HashSet<>();
        long left = 256L * 1024 * 1024; // 検査に時間をかけすぎないための上限
        for (Archive.Entry e : result.files) {
            if (left <= 0) {
                all.truncated = true;
                break;
            }
            left -= e.file.length();
            try {
                ExeScanner.Report one = ExeScanner.scan(e.file);
                addDefinitionHit(one, e.file, null);
                all.truncated |= one.truncated;
                for (ExeScanner.Finding f : one.findings) {
                    // 同じ種類は最初に見つかった 1 件だけ報告する
                    if (seen.add(f.title)) {
                        all.findings.add(new ExeScanner.Finding(f.title, e.path + ": " + f.evidence));
                    }
                }
            } catch (IOException ignored) {
                // 読めなかったファイルは検査なしとして扱う
            }
        }
        return all;
    }

    /** 起動できそうなファイルが複数あれば選んでもらう。1 個ならそのまま進む */
    private void chooseArchiveExe(final Archive.Pkg pkg, final List<Archive.Entry> candidates,
                                  String archiveName, final ExeScanner.Report report) {
        if (candidates.size() == 1) {
            confirmArchiveExe(pkg, candidates.get(0), report);
            return;
        }
        final boolean[] picked = {false};
        List<String> items = new java.util.ArrayList<>();
        // いちばん上: 中の実行ファイルをすべて、それぞれのコマンド名で登録する
        items.add("★ すべて登録 (" + candidates.size() + " 個)");
        items.addAll(Archive.paths(candidates));
        new AlertDialog.Builder(this)
                .setTitle("実行するファイルを選択 (" + archiveName + ")")
                .setItems(items.toArray(new String[0]), (d, which) -> {
                    picked[0] = true;
                    if (which == 0) confirmArchiveAll(pkg, candidates, archiveName, report);
                    else confirmArchiveExe(pkg, candidates.get(which - 1), report);
                })
                .setNegativeButton("キャンセル", null)
                .setOnDismissListener(d -> {
                    if (!picked[0]) discard(null, pkg);
                })
                .show();
    }

    private void confirmArchiveExe(Archive.Pkg pkg, Archive.Entry exe, ExeScanner.Report report) {
        pkg.exe = exe;
        // 一式の中にアイコンらしい画像があれば、それをデスクトップのアイコンにする
        File inside = Icons.findInTree(pkg.result.files, exe.path);
        if (inside != null) pkg.icon = inside;
        // ほかのファイルも入っているなら、本体がそれを読めるよう展開したフォルダの中で実行する
        pkg.cd = pkg.result.files.size() > 1;
        ElfInfo info;
        try {
            info = ElfInfo.read(exe.file);
        } catch (IOException e) {
            info = new ElfInfo();
        }
        String name = safeName(exe.path);
        if (report != null && report.dangerous()) {
            showDangerScreen(exe.file, name, info, report, pkg);
        } else {
            showExecDialog(exe.file, name, info, report != null, pkg);
        }
    }

    /** 「すべて登録」の登録名。中の場所が違っても同じ名前になるものは、後ろに -2, -3 … を付ける */
    static List<String> allNames(List<Archive.Entry> candidates) {
        List<String> out = new java.util.ArrayList<>();
        java.util.Set<String> used = new java.util.HashSet<>();
        for (Archive.Entry e : candidates) {
            String base = safeName(e.path), n = base;
            for (int i = 2; !used.add(n); i++) n = base + "-" + i;
            out.add(n);
        }
        return out;
    }

    /** 「すべて登録」: 登録するコマンド名を見せてから登録する (危険な記述があれば警告の画面を先に出す) */
    private void confirmArchiveAll(final Archive.Pkg pkg, final List<Archive.Entry> candidates,
                                   String archiveName, ExeScanner.Report report) {
        final List<String> names = allNames(candidates);
        if (report != null && report.dangerous()) {
            showDangerScreen(null, archiveName, new ElfInfo(), report, pkg,
                    () -> registerAll(pkg, candidates, names, archiveName));
            return;
        }
        StringBuilder sb = new StringBuilder("次の " + names.size()
                + " 個をコマンドとして登録します。中身は 1 か所にまとめて置き、全部で共有します。\n"
                + "登録するだけで、起動はしません (使うものを、コマンド名やデスクトップから起動してください)。\n");
        if (report == null) sb.append("\n※ 検査はオフになっています。\n");
        else if (!report.findings.isEmpty()) {
            sb.append("\n注意 (危険とまでは言えない記述):\n");
            for (ExeScanner.Finding f : report.findings) sb.append("● ").append(f.title).append('\n');
        }
        sb.append('\n');
        for (int i = 0; i < names.size(); i++) {
            sb.append("・").append(names.get(i)).append("  ← ").append(candidates.get(i).path).append('\n');
        }
        TextView tv = new TextView(this);
        tv.setText(sb);
        tv.setTextSize(13);
        tv.setTextIsSelectable(true);
        tv.setPadding(dp(20), dp(8), dp(20), dp(8));
        ScrollView sv = new ScrollView(this);
        sv.addView(tv);
        final boolean[] ok = {false};
        new AlertDialog.Builder(this)
                .setTitle("すべて登録 (" + archiveName + ")")
                .setView(sv)
                .setPositiveButton("登録する", (d, w) -> {
                    ok[0] = true;
                    registerAll(pkg, candidates, names, archiveName);
                })
                .setNegativeButton("キャンセル", null)
                .setOnDismissListener(d -> {
                    if (!ok[0]) discard(null, pkg);
                })
                .show();
    }

    /**
     * 「すべて登録」の本体。一式は 1 個目の登録名の場所 (files/pkg/<名前>) へ置き、2 個目以降は
     * そこを共有する。bin にはそれぞれの起動スクリプトを置く
     */
    private void registerAll(final Archive.Pkg pkg, final List<Archive.Entry> candidates,
                             final List<String> names, final String archiveName) {
        note("登録しています… (" + names.size() + " 個)");
        new Thread(() -> {
            final List<String> done = new java.util.ArrayList<>();
            final List<String> failed = new java.util.ArrayList<>();
            final String main = names.get(0);
            try {
                // アイコンは、一式を移す前 (ファイルの場所が変わる前) に読んでおく
                for (int i = 0; i < candidates.size(); i++) {
                    File inside = Icons.findInTree(pkg.result.files, candidates.get(i).path);
                    android.graphics.Bitmap icon = Icons.decode(inside != null ? inside : pkg.icon);
                    if (icon != null) Icons.save(this, names.get(i), icon);
                }
                pkg.exe = candidates.get(0);
                pkg.cd = pkg.result.files.size() > 1;
                Archive.install(getFilesDir(), pkg, main);
            } catch (IOException e) {
                discard(null, pkg);
                ui.post(() -> note("登録に失敗しました: " + e.getMessage()));
                return;
            }
            for (int i = 0; i < candidates.size(); i++) {
                String name = names.get(i);
                String path = candidates.get(i).path;
                try {
                    File exe = i == 0
                            ? new File(new File(Archive.pkgDir(getFilesDir(), main), "root"), path)
                            : Archive.linkPackage(getFilesDir(), name, main, path);
                    ElfInfo info = ElfInfo.read(exe);
                    if (info.kind == ElfInfo.Kind.SCRIPT && Scripts.normalize(this, exe) != null) {
                        info = ElfInfo.read(exe);
                    }
                    boolean viaGlibc = Glibc.supports(info) && info.cpuMatches(Build.SUPPORTED_ABIS);
                    boolean viaEmu = Emu.supports(this, info, Build.SUPPORTED_ABIS);
                    ProotRun.Mode viaProot = viaGlibc || viaEmu || info.kind == ElfInfo.Kind.SCRIPT
                            ? ProotRun.Mode.NONE : ProotRun.mode(this, info);
                    new File(glibcBinDir(), name).delete();
                    new File(Emu.binDir(this), name).delete();
                    if (viaGlibc) Glibc.ensureInstalled(this, info.abi());
                    if (viaEmu) Emu.ensureInstalled(this, info);
                    File dst = new File(binDir, name);
                    dst.delete();
                    Glibc.writeText(dst, Archive.launcherScript(info, exe, pkg.cd,
                            viaEmu ? Emu.launchLines(this, info, exe)
                            : viaGlibc ? Glibc.launchLines(this, info.abi(), exe)
                            : viaProot != ProotRun.Mode.NONE ? ProotRun.launchLines(this, viaProot, exe) : null));
                    dst.setReadable(true, false);
                    dst.setExecutable(true, false);
                    done.add(name);
                } catch (IOException e) {
                    failed.add(name + " (" + e.getMessage() + ")");
                }
            }
            // ホーム画面では、まとめて登録したものを 1 つのフォルダ (名前は圧縮ファイルの名前) に入れる
            if (done.size() >= 2) {
                List<String> ids = new java.util.ArrayList<>();
                for (String n : done) ids.add("x:" + n);
                String folder = Archive.stripExtension(archiveName);
                Prefs.addPendingFolder(this, folder.isEmpty() ? archiveName : folder, ids);
            }
            ui.post(() -> {
                StringBuilder sb = new StringBuilder("登録しました (" + done.size() + " 個): ");
                sb.append(String.join(", ", done)).append("。コマンド名としてそのまま入力できます"
                        + (done.size() >= 2 ? "。ホーム画面では 1 つのフォルダにまとめます" : ""));
                if (!failed.isEmpty()) sb.append("\n登録できなかったもの: ").append(String.join(", ", failed));
                note(sb.toString());
            });
        }, "register-all").start();
    }

    /** 登録をやめたときの後始末。圧縮ファイルから展開したものは一式ごと消す */
    private static void discard(File tmp, Archive.Pkg pkg) {
        if (pkg != null) Archive.deleteTree(pkg.staging);
        else if (tmp != null) tmp.delete();
    }

    private String displayName(Uri uri) {
        String name = null;
        try (Cursor c = getContentResolver().query(uri,
                new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst() && !c.isNull(0)) name = c.getString(0);
        } catch (RuntimeException ignored) {
            // 名前を教えてくれない提供元もある。下の代替を使う
        }
        if (name == null) name = uri.getLastPathSegment();
        return name == null ? "program" : name;
    }

    /** bin に置くファイル名として安全な文字だけにする */
    static String safeName(String raw) {
        String s = raw;
        int slash = Math.max(s.lastIndexOf('/'), s.lastIndexOf(':'));
        if (slash >= 0) s = s.substring(slash + 1);
        s = s.replaceAll("[^A-Za-z0-9._+-]", "_");
        while (s.startsWith(".") || s.startsWith("-")) s = s.substring(1);
        if (s.isEmpty()) s = "program";
        if (s.length() > 64) s = s.substring(0, 64);
        return s;
    }

    // ------------------------------------------------------------ 実行ファイル

    private String describe(ElfInfo info) {
        StringBuilder sb = new StringBuilder();
        boolean cpuOk = info.cpuMatches(Build.SUPPORTED_ABIS);
        switch (info.kind) {
            case BIONIC_DYNAMIC:
                sb.append("形式: ELF / bionic 動的リンク (Android 用)\n");
                break;
            case STATIC:
                sb.append("形式: ELF / 静的リンク\n");
                break;
            case FOREIGN_LIBC:
                sb.append(Glibc.supports(info) ? "形式: ELF / glibc 動的リンク (一般の Linux 用)\n"
                        : "形式: ELF / Android 以外の Linux 用 (musl など)\n");
                break;
            case SHARED_OBJECT:
                sb.append("形式: ELF / 共有ライブラリ (.so) の可能性\n");
                break;
            case SCRIPT:
                sb.append("形式: スクリプト (#!").append(info.shebang).append(")\n");
                break;
            case WINDOWS_PE:
                sb.append("形式: Windows の実行ファイル (PE / .exe)\n");
                break;
            default:
                sb.append("形式: 不明 (ELF でもスクリプトでもありません)\n");
        }
        if (info.isElf()) {
            sb.append("CPU: ").append(info.machineName())
                    .append(info.is64 ? " (64bit)" : " (32bit)").append('\n');
            if (info.interpreter != null) {
                sb.append("ローダ: ").append(info.interpreter).append('\n');
            }
        }
        sb.append('\n');
        if (ProotRun.mode(this, info) == ProotRun.Mode.AMD64 && !Emu.supports(this, info, Build.SUPPORTED_ABIS)) {
            sb.append("✔ PC 用 (x86_64) で、このローダ (" + info.interpreter + ") は amd64 の Linux 環境の中にあります。"
                    + "root なしで、その環境の中で QEMU を通して起動します (遅くなります)。");
            return sb.toString();
        }
        if (Emu.isForeign(info, Build.SUPPORTED_ABIS) && Emu.available(this, info)) {
            // 端末の CPU では直接動かない (32bit の ARM 用・PC 用の x86_64)。エミュレータなら動くものがある
            String cpu = Emu.cpuLabel(info);
            if (Emu.supports(this, info, Build.SUPPORTED_ABIS) && Box64.isX8664(info) && Box64.available(this)
                    && !Box64.QEMU.equals(Box64.mode(this))) {
                sb.append("✔ " + cpu + " 用です。この端末の CPU では直接動かないので、同梱の Box64 (x86_64 の命令を"
                        + " ARM の命令に変換する仕組み) で実行します。Box64 が使えないときは CPU エミュレータ (QEMU) で"
                        + "実行します。設定 → 個人設定 →「x86_64 の実行方法」で切り替えられます。");
            } else if (info.isSpr64()) {
                sb.append("✔ splibic (Bionic Runner 独自の CPU) のプログラムです。同梱の sprvm が命令を 1 つずつ読んで"
                        + "動かします。printf などの関数は端末の bionic のものをそのまま使います (mkexe -t spr64 で作れます)。");
            } else if (info.isSpr32() && Emu.has32Bit()) {
                sb.append("✔ SPR32 (Bionic Runner 独自の CPU、32bit) のプログラムです。同梱の sprvm32 が命令を 1 つずつ読んで"
                        + "動かします。printf などの関数は端末の 32bit の bionic のものをそのまま使います (mkexe -t spr32 で作れます)。");
            } else if (info.isSpr32()) {
                sb.append("✖ SPR32 (Bionic Runner 独自の CPU、32bit) のプログラムです。SPR32 は端末の 32bit の bionic を使いますが、"
                        + "この端末は 32bit のプログラムを動かせない (64bit 専用の) ため、実行できません。"
                        + "splibic で作り直してください (mkexe -t spr64)。");
            } else if (Emu.supports(this, info, Build.SUPPORTED_ABIS)) {
                sb.append("✔ " + cpu + " 用です。この端末の CPU では直接動かないので、CPU エミュレータ"
                        + " (QEMU) で実行します。直接動かすより遅くなります。");
            } else if (info.kind == ElfInfo.Kind.BIONIC_DYNAMIC) {
                sb.append("✖ " + cpu + " の Android 用 (bionic 動的リンク) です。これが読み込む、その CPU 用の"
                        + "システムライブラリがこの端末に入っていないため、エミュレータでも実行できません。"
                        + "静的リンク (-static) か、普通の Linux 用 (glibc) でビルドしたものなら実行できます。");
            } else {
                String loader = Emu.glibcLoader(info);
                sb.append("✖ " + cpu + " 用ですが、このローダ (" + info.interpreter + ") は同梱していない"
                        + "ため実行できません。" + (loader != null
                        ? "静的リンク版か、glibc (" + loader + ") 用のものならエミュレータで実行できます。"
                        : "この CPU 用の glibc は同梱していないので、静的リンク (-static) 版を使ってください。"));
            }
            return sb.toString();
        }
        switch (info.kind) {
            case BIONIC_DYNAMIC:
            case STATIC:
                sb.append(!cpuOk ? "✖ CPU が合いません。この端末は "
                        + Arrays.toString(Build.SUPPORTED_ABIS) + " 用です。" + Emu.downloadHint(info)
                        : !info.fitsPageSize(pageSize()) ? pageSizeProblem(info)
                        : info.kind == ElfInfo.Kind.STATIC && (shell == null || !shell.isRoot())
                        ? (ProotRun.mode(this, info) != ProotRun.Mode.NONE
                        ? "✔ 静的リンクの ELF です。root が無いので、proot (同梱) を通して起動します。"
                        : "△ 静的リンクの ELF は root のシェルでしか起動できません "
                        + "(Android は、アプリのデータ領域にあるファイルの直接実行を禁じています)。")
                        : "✔ この端末で実行できる形式です。");
                break;
            case FOREIGN_LIBC:
                ProotRun.Mode pm = ProotRun.mode(this, info);
                if (pm == ProotRun.Mode.LINUX || pm == ProotRun.Mode.AMD64) {
                    sb.append("✔ このローダ (" + info.interpreter + ") は、入れてある"
                            + (pm == ProotRun.Mode.AMD64 ? "amd64 の " : "") + "Linux 環境の中にあります。"
                            + "root なしで、Linux 環境の中 (proot) で起動します"
                            + (pm == ProotRun.Mode.AMD64 ? " (QEMU を通すので遅くなります)" : "") + "。");
                } else if (!Glibc.supports(info)) {
                    sb.append("✖ このローダは Android にもアプリ同梱の glibc にも無いため起動できません。"
                            + "静的リンク版を使ってください"
                            + (Linux.ready(this) ? "。" : " (musl 用なら、Linux 環境を入れると動きます)。"));
                } else if (!cpuOk) {
                    sb.append("✖ CPU が合いません。この端末は "
                            + Arrays.toString(Build.SUPPORTED_ABIS) + " 用です。" + Emu.downloadHint(info));
                } else if (!info.fitsPageSize(pageSize())) {
                    sb.append(pageSizeProblem(info));
                } else if (shell != null && shell.isRoot()) {
                    sb.append("✔ アプリ同梱の glibc 2.44 を使って実行できます。");
                } else {
                    sb.append("✔ アプリ同梱の glibc 2.44 を使って実行できます (root なしでは、"
                            + "Android の制限に触れる一部のプログラムは動かないことがあります)。");
                }
                break;
            case SHARED_OBJECT:
                sb.append("✖ 共有ライブラリのようです。通常は単体では実行できません"
                        + " (古いリンカで作った静的 PIE の場合は実行できます)。");
                break;
            case SCRIPT:
                sb.append("✔ シェルスクリプトとして実行できます。");
                break;
            case WINDOWS_PE:
                sb.append(Wine.usable(this)
                        ? "✔ Windows のプログラム (64bit) です。登録すると Wine で動かします (ウィンドウは X11 の画面に出ます)。"
                        + (Wine.installed(this) ? "" : "\n※ Wine がまだ入っていない (または更新が必要な) ので、動かす前に"
                        + "「追加機能」で Wine を入れてください。")
                        : "✖ Windows のプログラムです。この端末では Wine が使えないため動かせません。");
                break;
            default:
                sb.append("✖ 実行できる形式ではなさそうです。");
        }
        return sb.toString();
    }

    /** この端末のメモリの 1 ページの大きさ (バイト)。古い端末は 4096、新しい端末は 16384 のことがある */
    static long pageSize() {
        try {
            long n = android.system.Os.sysconf(android.system.OsConstants._SC_PAGESIZE);
            return n > 0 ? n : 4096;
        } catch (RuntimeException e) {
            return 4096;
        }
    }

    private static String pageSizeProblem(ElfInfo info) {
        return "✖ この端末はメモリを " + (pageSize() / 1024) + "KB 単位で扱いますが、このファイルは "
                + (info.loadAlign / 1024) + "KB 単位で作られているため起動できません。"
                + "リンク時に -Wl,-z,max-page-size=16384 を付けてビルドし直してください。";
    }

    private EditText dialogField(String hint, String value) {
        EditText e = new EditText(this);
        e.setSingleLine(true);
        e.setHint(hint);
        e.setText(value);
        e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        return e;
    }

    private LinearLayout dialogBody(String message, View... fields) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(24), dp(12), dp(24), 0);
        TextView msg = new TextView(this);
        msg.setText(message);
        msg.setTextSize(14);
        box.addView(msg);
        for (View f : fields) box.addView(f);
        return box;
    }

    /** 登録名のファイル (bin の中) に対応する本体。glibc 用・32bit 用・圧縮ファイルからのものは別の場所にある */
    private File realFileOf(File registered) {
        String name = registered.getName();
        File packed = Archive.packageExe(getFilesDir(), name);
        if (packed != null) return packed;
        File emulated = new File(Emu.binDir(this), name);
        if (emulated.isFile()) return emulated;
        File glibc = new File(glibcBinDir(), name);
        return glibc.isFile() ? glibc : registered;
    }

    /** 2 つのファイルの中身が同じか。大きさが違えば読まずに「違う」と分かる */
    private static boolean sameContent(File a, File b) {
        if (a.length() != b.length()) return false;
        try (InputStream x = new java.io.BufferedInputStream(new java.io.FileInputStream(a), 65536);
             InputStream y = new java.io.BufferedInputStream(new java.io.FileInputStream(b), 65536)) {
            int c;
            while ((c = x.read()) >= 0) if (c != y.read()) return false;
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    /** scanned が真なら「検査して問題が見つからなかった」ことを緑の帯で知らせる */
    private void showExecDialog(final File tmp, String name, final ElfInfo info, boolean scanned,
                                final Archive.Pkg pkg) {
        // Windows のプログラム (exe): 動かせない種類 (32bit など) や Wine が使えない端末では、理由だけを出す。
        // 動かせるものは、ほかのプログラムと同じ登録の画面を出す (登録すると Wine で動く)
        if (info.kind == ElfInfo.Kind.WINDOWS_PE && pkg == null
                && (!Wine.usable(this) || Wine.checkPe(this, tmp) != null)) {
            showWineDialog(tmp, name);
            return;
        }
        // 同じアプリがもう登録されていれば、アップデートとして扱う (同じ登録名で置き換える)。
        // 名前が版の番号などで少し違っていても、同じアプリとみなせるものを探す
        final File existing = AppNames.findRegistered(binDir, name);
        final boolean same = existing != null && pkg == null && sameContent(tmp, realFileOf(existing));
        // Linux の実行ファイル (ELF) は、種類が分かる拡張子 (.Belf・.Gelf・.elf) の名前にする
        final EditText nameField = dialogField("登録名", existing != null ? existing.getName()
                : pkg == null ? ElfName.apply(safeName(name), info) : name);
        final EditText argsField = dialogField("引数 (省略可)", "");
        String about = describe(info);
        if (pkg != null) {
            about = "圧縮ファイルから " + pkg.result.files.size() + " 個のファイルを展開しました"
                    + (pkg.result.skipped > 0 ? " (展開先の外を指すなど、安全でない項目 "
                    + pkg.result.skipped + " 個は取り出していません)" : "")
                    + "\n実行するファイル: " + pkg.exe.path + "\n\n" + about;
        }
        LinearLayout body = dialogBody(about, nameField, argsField);
        if (existing != null) {
            File old = realFileOf(existing);
            CharSequence when = android.text.format.DateFormat.format("yyyy/MM/dd HH:mm", old.lastModified());
            TextView update = new TextView(this);
            update.setText(same
                    ? "＝ 登録済みの「" + existing.getName() + "」と同じ内容です。登録し直す必要はありません"
                    : "🔄 アップデート: 登録済みの「" + existing.getName() + "」を新しい内容に置き換えます\n"
                    + "登録済み: " + (old.length() / 1024) + " KB (" + when + ")  →  新しいもの: "
                    + (tmp.length() / 1024) + " KB\n別のアプリとして残したいときは、登録名を変えてください");
            update.setTextColor(Color.WHITE);
            update.setTextSize(13);
            update.setBackgroundColor(same ? 0xFF475569 : 0xFF1D4ED8);
            update.setPadding(dp(12), dp(10), dp(12), dp(10));
            LinearLayout.LayoutParams ulp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            ulp.bottomMargin = dp(10);
            body.addView(update, 0, ulp);
        }
        if (pkg != null && pkg.icon != null) {
            TextView icon = new TextView(this);
            icon.setText("🖼 アイコンが見つかりました。デスクトップに表示します");
            icon.setTextSize(13);
            body.addView(icon);
        }
        if (pkg != null && pkg.result.files.size() > 1) {
            final android.widget.CheckBox cd = new android.widget.CheckBox(this);
            cd.setText("展開したフォルダの中で実行する (同梱のデータを読むプログラム向け)");
            cd.setTextSize(13);
            cd.setChecked(pkg.cd);
            cd.setOnCheckedChangeListener((b, on) -> pkg.cd = on);
            body.addView(cd);
        }
        List<String> missing = missingLibs(info, tmp, pkg);
        if (!missing.isEmpty()) {
            TextView m = new TextView(this);
            StringBuilder ms = new StringBuilder("⚠ 動くのに必要なライブラリのうち " + missing.size()
                    + " 個が、アプリにもパッケージの中にもありません:\n");
            for (int i = 0; i < Math.min(8, missing.size()); i++) ms.append(i == 0 ? "" : ", ").append(missing.get(i));
            if (missing.size() > 8) ms.append(" ほか ").append(missing.size() - 8).append(" 個");
            ms.append("\nこのままでは起動しないことがあります。Debian や Ubuntu 用の大きなアプリ (Google Chrome など) は、"
                    + "たくさんのライブラリを使うので動きません。ブラウザは「追加機能」の Chromium を使ってください。");
            m.setText(ms.toString());
            m.setTextColor(Color.WHITE);
            m.setTextSize(13);
            m.setBackgroundColor(0xFFB45309);
            m.setPadding(dp(12), dp(10), dp(12), dp(10));
            LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            mlp.bottomMargin = dp(10);
            body.addView(m, 0, mlp);
        }
        final PeScan pe = info.kind == ElfInfo.Kind.WINDOWS_PE ? peScans.remove(tmp.getAbsolutePath()) : null;
        final boolean peWarn = peWarn(pe);
        // Windows のプログラム: 日本語の字体が無ければ、入れ方を案内する (止めはしない)
        String jpNotice = info.kind == ElfInfo.Kind.WINDOWS_PE && Wine.installed(this) ? WineFonts.notice(this) : null;
        if (info.kind == ElfInfo.Kind.WINDOWS_PE && Wine.is32bit(tmp)) {
            jpNotice = Wine.WOW64_NOTICE + (jpNotice == null ? "" : "\n" + jpNotice);
        }
        if (info.kind == ElfInfo.Kind.WINDOWS_PE && Wine.isDotNet(tmp)) {
            jpNotice = Wine.DOTNET_NOTICE + (jpNotice == null ? "" : "\n" + jpNotice);
        }
        if (info.kind == ElfInfo.Kind.WINDOWS_PE && Wine.usesWebView2(tmp)) {
            jpNotice = Wine.webView2Notice(this) + (jpNotice == null ? "" : "\n" + jpNotice);
        }
        if (jpNotice != null) {
            TextView jt = new TextView(this);
            jt.setText("⚠ " + jpNotice);
            jt.setTextSize(13);
            jt.setTextColor(Color.WHITE);
            jt.setBackgroundColor(0xFF92400E);
            jt.setPadding(dp(12), dp(10), dp(12), dp(10));
            LinearLayout.LayoutParams jlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            jlp.bottomMargin = dp(10);
            body.addView(jt, 0, jlp);
        }
        if (pe != null) {
            LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            plp.bottomMargin = dp(10);
            body.addView(peBanner(pe), 0, plp);
        }
        if (scanned && peWarn) {
            // 構造の検査で気になる点があるときは、「保護されました」とは出さない
            TextView s1 = new TextView(this);
            s1.setText("文字列の検査: 危険な操作の記述は見つかりませんでした");
            s1.setTextSize(13);
            body.addView(s1, 0);
        } else if (scanned) {
            TextView ok = new TextView(this);
            ok.setText("✔ スマホが保護されました\n危険な操作の記述は見つかりませんでした"
                    + " (簡易検査のため、安全を保証するものではありません)");
            ok.setTextColor(Color.WHITE);
            ok.setTextSize(13);
            ok.setBackgroundColor(0xFF15803D);
            ok.setPadding(dp(12), dp(10), dp(12), dp(10));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.bottomMargin = dp(10);
            body.addView(ok, 0, lp);
        }
        android.widget.ScrollView scroll = new android.widget.ScrollView(this);
        scroll.addView(body);
        new AlertDialog.Builder(this)
                .setTitle(name)
                .setView(scroll)
                .setPositiveButton(peWarn ? "それでも実行する" : same ? "そのまま実行" : existing != null ? "更新して実行"
                        : "登録して実行", (d, w) -> {
                    String chosen = nameField.getText().toString();
                    if (same && safeName(chosen).equals(existing.getName())) {
                        // 中身が同じなので置き換えず、登録済みのものを実行する
                        discard(tmp, pkg);
                        run(existing, argsField.getText().toString());
                    } else {
                        register(tmp, chosen, info, argsField.getText().toString(), pkg);
                    }
                })
                .setNeutralButton(same ? "登録し直す" : existing != null ? "更新のみ" : "登録のみ",
                        (d, w) -> register(tmp, nameField.getText().toString(), info, null, pkg))
                .setNegativeButton("キャンセル", (d, w) -> discard(tmp, pkg))
                .setOnCancelListener(d -> discard(tmp, pkg))
                .show();
    }

    /** Windows のプログラム (exe) を選んだとき: Wine で動かすかを聞く。動かすなら D: ドライブ (共有フォルダ) に写す */
    private void showWineDialog(final File tmp, String name) {
        final String why = Wine.checkPe(this, tmp);
        final String file = safeName(name);
        String msg = "形式: Windows の実行ファイル (PE / .exe)\n\n";
        if (!Wine.usable(this)) {
            msg += "✖ Wine は使えません (この端末では Box64 が使えないためです)。";
        } else if (why != null) {
            msg += "✖ " + why;
        } else {
            msg += "✔ Wine で動かせます。D: ドライブ (共有フォルダ) に " + file + " として写してから動かします。"
                    + (Wine.installed(this) ? "" : "\n(Wine がまだ入っていません。先に「追加機能」から入れてください)");
            if (Wine.is32bit(tmp)) msg += "\n\n⚠ " + Wine.WOW64_NOTICE;
            if (Wine.isDotNet(tmp)) msg += "\n\n" + Wine.DOTNET_NOTICE;
            if (Wine.usesWebView2(tmp)) msg += "\n\n⚠ " + Wine.webView2Notice(this);
            String jp = WineFonts.notice(this);
            if (jp != null) msg += "\n\n⚠ " + jp;
        }
        AlertDialog.Builder b = new AlertDialog.Builder(this)
                .setTitle(name)
                .setMessage(msg)
                .setNegativeButton("キャンセル", (d, w) -> tmp.delete())
                .setOnCancelListener(d -> tmp.delete());
        if (Wine.usable(this) && why == null) {
            b.setPositiveButton("Wine で実行", (d, w) -> {
                File dest = new File(Wine.shared(this), file);
                try {
                    Wine.shared(this).mkdirs();
                    Archive.copyFile(tmp, dest);
                } catch (IOException e) {
                    note("写せませんでした: " + e.getMessage());
                    return;
                } finally {
                    tmp.delete();
                }
                runWine(dest.getAbsolutePath());
            });
        }
        b.show();
    }

    /**
     * root モードの wine コマンドから: アプリ自身 (普通の権限) で wine.sh を動かし、出力をここに出す。
     * args はシェルが単一引用符で囲んだ引数の並び。root のシェルからは入力を渡せないので、
     * 初回の確認はここで出す
     */
    private void runWineAsApp(final String cwd, final String args) {
        if (!Wine.agreed(this)) {
            new AlertDialog.Builder(this)
                    .setTitle("Windows のプログラムを動かします")
                    .setMessage("Windows のプログラムはアプリの権限で動きます。信頼できないものは動かさないでください。")
                    .setPositiveButton("動かす", (d, w) -> {
                        Wine.setAgreed(this);
                        runWineAsApp(cwd, args);
                    })
                    .setNegativeButton("やめる", null)
                    .show();
            return;
        }
        final File script = Wine.script(this);
        final File shared = Wine.shared(this);
        new Thread(() -> {
            int code;
            try {
                shared.mkdirs();
                Process p = new ProcessBuilder("/system/bin/sh", "-c",
                        "cd " + sq(cwd) + " 2>/dev/null || cd " + sq(shared.getAbsolutePath()) + "; exec /system/bin/sh "
                                + sq(script.getAbsolutePath()) + " " + args)
                        .redirectErrorStream(true).start();
                p.getOutputStream().close();
                try (java.io.Reader r = new java.io.InputStreamReader(p.getInputStream(),
                        java.nio.charset.StandardCharsets.UTF_8)) {
                    char[] buf = new char[4096];
                    int n;
                    while ((n = r.read(buf)) > 0) appendOutput(new String(buf, 0, n));
                }
                code = p.waitFor();
            } catch (IOException | InterruptedException e) {
                appendOutput("» Wine を起動できませんでした: " + e.getMessage() + "\n");
                return;
            }
            appendOutput("» Wine が終わりました (終了コード " + code + ")\n");
        }, "wine-app").start();
    }

    /** Windows のプログラムを、コマンドプロンプトで wine コマンドを使って動かす (出力はここに出る) */
    private void runWine(final String path) {
        if (!Wine.usable(this)) {
            note("Wine は使えません (この端末では Box64 が使えないためです)");
            return;
        }
        if (!Wine.installed(this)) {
            boolean update = Wine.needsUpdate(this);
            new AlertDialog.Builder(this)
                    .setTitle(update ? "Wine の更新が必要です" : "Wine が入っていません")
                    .setMessage(update ? "Wine に足りない部品 (約 0.5MB) があります。追加機能の画面で「更新」を押してください。"
                            + "画面を開きますか？"
                            : "Windows のプログラムを動かすには、先に Wine を入れてください (約 "
                            + Wine.downloadMegabytes() + "MB のダウンロード)。追加機能の画面を開きますか？")
                    .setPositiveButton("開く", (d, w) -> startActivity(new Intent(this, LinuxAddonsActivity.class)))
                    .setNegativeButton("キャンセル", null)
                    .show();
            return;
        }
        File f = new File(path);
        if (f.canRead()) {
            String why = Wine.checkPe(this, f);
            if (why != null) {
                note(why + ": " + path);
                return;
            }
            if (Wine.is32bit(f)) note("⚠ " + Wine.WOW64_NOTICE);
            if (Wine.usesWebView2(f)) note("⚠ " + Wine.webView2Notice(this));
        }
        // 危険な操作の記述が無いか検査する (登録するときと同じ検査。設定で切っていれば省く)
        if (f.canRead() && Prefs.scanEnabled(this)) {
            note("検査しています: " + f.getName());
            new Thread(() -> {
                ExeScanner.Report r;
                try {
                    r = ExeScanner.scan(f);
                    Yara.addFindings(this, r, f, null);
                    addDefinitionHit(r, f, null);
                } catch (IOException e) {
                    r = null;
                }
                final ExeScanner.Report fr = r;
                final PeScan pe = scanWindows(f, r);
                ui.post(() -> {
                    if (fr != null && fr.dangerous() || peWarn(pe)) confirmDangerousWine(path, fr, pe);
                    else runWineChecked(path);
                });
            }, "wine-scan").start();
            return;
        }
        runWineChecked(path);
    }

    /** 検査で危険な記述が見つかった exe: 内容を見せ、「それでも実行」を選んだときだけ動かす */
    private void confirmDangerousWine(final String path, ExeScanner.Report report, PeScan pe) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(20), dp(8), dp(20), 0);
        TextView head = new TextView(this);
        head.setTextSize(14);
        StringBuilder sb = new StringBuilder();
        if (report != null && report.dangerous()) {
            sb.append("文字列の検査: 危険な操作の記述が見つかりました。");
            for (ExeScanner.Finding x : report.findings) sb.append("\n・").append(x.title).append("\n  ").append(x.evidence);
        } else {
            sb.append("文字列の検査: 危険な操作の記述は見つかりませんでした。");
        }
        head.setText(sb.toString());
        box.addView(head);
        if (pe != null) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.topMargin = dp(10);
            box.addView(peBanner(pe), lp);
        }
        android.widget.ScrollView scroll = new android.widget.ScrollView(this);
        scroll.addView(box);
        new AlertDialog.Builder(this)
                .setTitle("⚠ " + new File(path).getName())
                .setView(scroll)
                .setPositiveButton("やめる", null)
                .setNegativeButton("それでも実行する", (d, w) -> runWineChecked(path))
                .show();
    }

    /** 検査のあと: 初回の確認を出してから、コマンドプロンプトで wine を動かす */
    private void runWineChecked(final String path) {
        if (!Wine.agreed(this)) {
            new AlertDialog.Builder(this)
                    .setTitle("Windows のプログラムを動かします")
                    .setMessage("Windows のプログラムはアプリの権限で動きます。信頼できないものは動かさないでください。")
                    .setPositiveButton("動かす", (d, w) -> {
                        Wine.setAgreed(this);
                        sendLine("wine " + sq(path));
                    })
                    .setNegativeButton("やめる", null)
                    .show();
            return;
        }
        sendLine("wine " + sq(path));
    }

    /**
     * 危険な操作の記述が見つかったときの赤い警告画面。
     * そのままでは実行できず、「詳細」で見つかった内容を確認してからでないと実行ボタンが出ない。
     */
    private void showDangerScreen(final File tmp, final String name, final ElfInfo info,
                                  ExeScanner.Report report, final Archive.Pkg pkg) {
        showDangerScreen(tmp, name, info, report, pkg, () -> register(tmp, name, info, "", pkg));
    }

    /** 危険な記述の警告。「それでも実行」を押したときだけ proceedAction を行う */
    private void showDangerScreen(final File tmp, final String name, final ElfInfo info,
                                  ExeScanner.Report report, final Archive.Pkg pkg,
                                  final Runnable proceedAction) {
        showDangerScreen(tmp, name, report, pkg, proceedAction, "この実行可能ファイル", "実行");
    }

    /**
     * 危険な記述の警告 (赤い画面)。what は「この実行可能ファイル」「このアプリ (APK)」など、verb は「実行」
     * 「インストール」など。「詳細」で内容を見てから「それでも〜」を押したときだけ proceedAction を行う
     */
    private void showDangerScreen(final File tmp, final String name, ExeScanner.Report report,
                                  final Archive.Pkg pkg, final Runnable proceedAction,
                                  final String what, final String verb) {
        final android.app.Dialog dialog =
                new android.app.Dialog(this, android.R.style.Theme_Material_NoActionBar);
        final boolean[] proceed = {false};

        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setBackgroundColor(0xFFB91C1C);
        col.setPadding(dp(24), dp(40), dp(24), dp(24));

        TextView mark = new TextView(this);
        mark.setText("⚠");
        mark.setTextSize(64);
        mark.setTextColor(Color.WHITE);
        mark.setGravity(Gravity.CENTER_HORIZONTAL);
        col.addView(mark);

        TextView title = new TextView(this);
        title.setText(what + "はスマホを破損させる可能性があります");
        title.setTextSize(21);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(Color.WHITE);
        title.setPadding(0, dp(12), 0, dp(8));
        col.addView(title);

        TextView file = new TextView(this);
        file.setText(name + "\n" + verb + "は止めてあります。信頼できるファイルでなければ" + verb + "しないでください。");
        file.setTextSize(14);
        file.setTextColor(0xFFFEE2E2);
        col.addView(file);

        StringBuilder sb = new StringBuilder("見つかった危険な操作:\n");
        for (ExeScanner.Finding f : report.findings) {
            sb.append("\n● ").append(f.title).append("\n   記述: ").append(f.evidence).append('\n');
        }
        sb.append("\nroot 権限で実行すると、これらの操作は確認なしに行われます。");
        if (report.truncated) sb.append("\nファイルが大きいため、検査したのは先頭の一部です。");
        final TextView detail = new TextView(this);
        detail.setText(sb);
        detail.setTextSize(13);
        detail.setTextColor(Color.WHITE);
        detail.setTypeface(Typeface.MONOSPACE);
        detail.setTextIsSelectable(true);
        detail.setBackgroundColor(0x33000000);
        detail.setPadding(dp(12), dp(10), dp(12), dp(10));
        detail.setVisibility(View.GONE);
        ScrollView sv = new ScrollView(this);
        sv.addView(detail);
        LinearLayout.LayoutParams svp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        svp.topMargin = dp(16);
        col.addView(sv, svp);

        final Button cancel = dangerButton(verb + "しない (おすすめ)", 0xFFFFFFFF, 0xFFB91C1C);
        cancel.setOnClickListener(v -> dialog.dismiss());
        col.addView(cancel);

        final Button runAnyway = dangerButton("それでも" + verb, 0x33000000, 0xFFFFFFFF);
        runAnyway.setVisibility(View.GONE);
        runAnyway.setOnClickListener(v -> {
            proceed[0] = true;
            dialog.dismiss();
            proceedAction.run();
        });

        final Button more = dangerButton("詳細", 0x33000000, 0xFFFFFFFF);
        more.setOnClickListener(v -> {
            detail.setVisibility(View.VISIBLE);
            more.setVisibility(View.GONE);
            runAnyway.setVisibility(View.VISIBLE);
        });
        col.addView(more);
        col.addView(runAnyway);

        dialog.setContentView(col);
        // 戻るボタンや画面外タップで閉じた場合も「実行しない」と同じ扱いにする
        dialog.setOnDismissListener(d -> {
            if (!proceed[0]) {
                discard(tmp, pkg);
                note(verb + "を中止しました: " + name);
            }
        });
        dialog.show();
    }

    private Button dangerButton(String label, int background, int textColor) {
        Button b = new Button(this, null, android.R.attr.borderlessButtonStyle);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(16);
        b.setTextColor(textColor);
        b.setBackgroundColor(background);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(52));
        lp.topMargin = dp(10);
        b.setLayoutParams(lp);
        return b;
    }

    /**
     * bin へ登録する。登録名はそのままコマンド名として使える。runArgs が null でなければ続けて実行する。
     * glibc 用のものは本体を glibc-bin に置き、bin には同梱ローダ経由で起動するスクリプトを置く。
     */
    private void register(final File tmp, String rawName, final ElfInfo info,
                          final String runArgs, final Archive.Pkg pkg) {
        if (info.kind == ElfInfo.Kind.WINDOWS_PE && pkg == null) {
            registerWindows(tmp, safeName(rawName), runArgs);
            return;
        }
        // Linux の実行ファイル (ELF) は、元の拡張子に関係なく種類の拡張子を付ける:
        // bionic 用は .Belf、glibc 用は .Gelf、そのほか (静的リンクなど) は .elf。
        // 圧縮ファイルから展開したもの・スクリプトはそのまま
        final String name = pkg == null ? ElfName.apply(safeName(rawName), info) : safeName(rawName);
        final File dst = new File(binDir, name);
        final boolean updating = dst.isFile(); // 同じ登録名がもうある: 置き換える
        final boolean viaGlibc = Glibc.supports(info) && info.cpuMatches(Build.SUPPORTED_ABIS);
        // 32bit の ARM 用を 64bit 専用の端末で: エミュレータ経由で起動する
        final boolean viaEmu = Emu.supports(this, info, Build.SUPPORTED_ABIS);
        // 静的リンクのものや、Linux 環境の中のローダ (musl など) を使うもの: root なしでも proot で動かす
        final ProotRun.Mode viaProot = viaGlibc || viaEmu || info.kind == ElfInfo.Kind.SCRIPT
                ? ProotRun.Mode.NONE : ProotRun.mode(this, info);
        if (viaGlibc) note("glibc を準備しています…");
        if (viaEmu) note("エミュレータを準備しています…");
        new Thread(() -> {
            try {
                if (pkg != null) {
                    // アイコンは、一式を移す前 (ファイルの場所が変わる前) に読んでおく
                    android.graphics.Bitmap icon = Icons.decode(pkg.icon);
                    if (icon != null) Icons.save(this, name, icon);
                    // 圧縮ファイルから展開した一式: files/pkg/<登録名> へ移し、bin には中の本体を
                    // 起動するスクリプトを置く
                    File exe = Archive.install(getFilesDir(), pkg, name);
                    // スクリプトなら、Android で動く形に直す (#!/bin/bash → #!/system/bin/sh など)
                    ElfInfo launch = info;
                    if (info.kind == ElfInfo.Kind.SCRIPT) {
                        String fixed = Scripts.normalize(this, exe);
                        if (fixed != null) {
                            ui.post(() -> note(fixed));
                            launch = ElfInfo.read(exe);
                        }
                    }
                    new File(glibcBinDir(), name).delete();
                    new File(Emu.binDir(this), name).delete();
                    new File(ProotRun.binDir(this), name).delete();
                    if (viaGlibc) Glibc.ensureInstalled(this, info.abi());
                    if (viaEmu) Emu.ensureInstalled(this, info);
                    dst.delete();
                    Glibc.writeText(dst, Archive.launcherScript(launch, exe, pkg.cd,
                            viaEmu ? Emu.launchLines(this, info, exe)
                            : viaGlibc ? Glibc.launchLines(this, info.abi(), exe)
                            : viaProot != ProotRun.Mode.NONE ? ProotRun.launchLines(this, viaProot, exe) : null));
                    dst.setReadable(true, false);
                    dst.setExecutable(true, false);
                } else {
                    File real = viaEmu ? new File(Emu.binDir(this), name)
                            : viaGlibc ? new File(glibcBinDir(), name)
                            : viaProot != ProotRun.Mode.NONE ? new File(ProotRun.binDir(this), name) : dst;
                    real.getParentFile().mkdirs();
                    real.delete();
                    if (!tmp.renameTo(real)) throw new IOException("ファイルを移動できません");
                    // root シェル (別 uid) からも実行できるよう全員に実行・読み取りを許可する
                    real.setReadable(true, false);
                    real.setExecutable(true, false);
                    // スクリプトなら、Android で動く形に直す (#!/bin/bash → #!/system/bin/sh、改行など)
                    if (info.kind == ElfInfo.Kind.SCRIPT) {
                        String fixed = Scripts.normalize(this, real);
                        if (fixed != null) ui.post(() -> note(fixed));
                    }
                    Archive.deletePackage(getFilesDir(), name); // 同名の古い一式が残らないように
                    if (!viaEmu) new File(Emu.binDir(this), name).delete(); // 同名の古いものを残さない
                    if (viaProot == ProotRun.Mode.NONE) new File(ProotRun.binDir(this), name).delete();
                    if (viaProot != ProotRun.Mode.NONE) {
                        new File(glibcBinDir(), name).delete();
                        dst.delete();
                        Glibc.writeText(dst, ProotRun.wrapperScript(this, viaProot, real));
                        dst.setReadable(true, false);
                        dst.setExecutable(true, false);
                    } else if (viaEmu) {
                        new File(glibcBinDir(), name).delete();
                        Emu.ensureInstalled(this, info);
                        Glibc.writeText(dst, Emu.wrapperScript(this, info, real));
                        dst.setReadable(true, false);
                        dst.setExecutable(true, false);
                    } else if (viaGlibc) {
                        Glibc.ensureInstalled(this, info.abi());
                        Glibc.writeText(dst, Glibc.wrapperScript(this, info.abi(), real));
                        dst.setReadable(true, false);
                        dst.setExecutable(true, false);
                    } else {
                        new File(glibcBinDir(), name).delete(); // 同名の古い glibc 版が残らないように
                    }
                }
            } catch (IOException e) {
                discard(tmp, pkg);
                ui.post(() -> note("登録に失敗しました (" + name + "): " + e.getMessage()));
                return;
            }
            ui.post(() -> {
                note((updating ? "アップデートしました: " : "登録しました: ") + name + (viaEmu ? " (エミュレータ経由で起動)"
                        : viaGlibc ? " (glibc 経由で起動)"
                        : viaProot != ProotRun.Mode.NONE ? " (" + ProotRun.label(viaProot) + ")" : "")
                        + "。コマンド名としてそのまま入力できます");
                if (runArgs != null) run(dst, runArgs);
            });
        }, "register").start();
    }

    /**
     * Windows のプログラム (exe) を登録する。本体は files/wine/programs/ に置き、bin/<登録名> には
     * Wine で動かす小さなスクリプトを置く (デスクトップのアイコンやコマンド名から動かせる)
     */
    private void registerWindows(final File tmp, final String name, final String runArgs) {
        final File dst = new File(binDir, name);
        final boolean updating = dst.isFile();
        new Thread(() -> {
            try {
                File dir = Wine.programs(this);
                if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("保存先を作れません");
                File real = new File(dir, name);
                real.delete();
                if (!tmp.renameTo(real)) throw new IOException("ファイルを移動できません");
                real.setReadable(true, false);
                // 同じ登録名の古いもの (Linux 用など) を残さない
                Archive.deletePackage(getFilesDir(), name);
                new File(glibcBinDir(), name).delete();
                new File(Emu.binDir(this), name).delete();
                dst.delete();
                Glibc.writeText(dst, Wine.launcherScript(this, real));
                dst.setReadable(true, false);
                dst.setExecutable(true, false);
            } catch (IOException e) {
                tmp.delete();
                ui.post(() -> note("登録に失敗しました (" + name + "): " + e.getMessage()));
                return;
            }
            ui.post(() -> {
                note((updating ? "アップデートしました: " : "登録しました: ") + name
                        + " (Windows のプログラム。Wine で動かします)。コマンド名としてそのまま入力できます");
                if (runArgs != null) {
                    if (!Wine.installed(this)) runWine(new File(Wine.programs(this), name).getAbsolutePath());
                    else run(dst, runArgs);
                }
            });
        }, "register").start();
    }

    private File glibcBinDir() {
        return new File(getFilesDir(), "glibc-bin");
    }

    private void run(File f, String args) {
        sendLine(launchCommand(this, f, args, shell != null && shell.isRoot()));
    }

    /** 登録したプログラムを動かすコマンド (シェルに渡す 1 行) */
    static String launchCommand(android.content.Context c, File f, String args, boolean root) {
        ElfInfo info;
        try {
            info = ElfInfo.read(f);
        } catch (IOException e) {
            info = new ElfInfo();
        }
        String cmd = sq(f.getAbsolutePath());
        if (!root) {
            // root が無いと、アプリのデータ領域にあるファイルは直接 exec できない
            // (Android 10 以降の制限)。システムのローダに読み込ませる形なら起動できる。
            if (info.kind == ElfInfo.Kind.SCRIPT) {
                // 1 行目 (#!) の処理系に読み込ませる (sh とは限らない: python3 や lua のこともある)
                cmd = Scripts.runCommand(c, f, info.shebang);
            } else if (info.kind == ElfInfo.Kind.BIONIC_DYNAMIC) {
                cmd = (info.is64 ? "/system/bin/linker64 " : "/system/bin/linker ") + cmd;
            }
        }
        // 前の版で bin にそのまま登録した静的リンクの ELF なども、root なしで proot から動かす
        ProotRun.Mode pm = root && info.kind == ElfInfo.Kind.STATIC ? ProotRun.Mode.NONE : ProotRun.mode(c, info);
        if (pm != ProotRun.Mode.NONE) cmd = ProotRun.command(c, pm, f);
        String a = args.trim();
        return a.isEmpty() ? cmd : cmd + " " + a;
    }

    /**
     * 管理者 (root) として実行する。シェルが root でなければ、このプログラムだけ su で root として動かす。
     * Windows のプログラム (Wine) は root では動かさない (起動用のスクリプトがアプリの権限に戻して動かす)
     */
    private void runAsAdmin(File f, String args) {
        if (isWineLauncher(f)) {
            note("Windows のプログラムは、安全のため root では動かしません。いつも通りアプリの権限で動かします"
                    + " (Wine の中では、もともと管理者 (Administrator) として動きます)。");
            run(f, args);
            return;
        }
        if (shell != null && shell.isRoot()) {
            note("このコマンドプロンプトは、もう管理者 (root) の権限で動いています。そのまま実行します");
            run(f, args);
            return;
        }
        note("管理者 (root) として実行します: " + f.getName());
        String a = args.trim();
        String cmd = sq(f.getAbsolutePath()) + (a.isEmpty() ? "" : " " + a);
        sendLine("asroot " + sq(cmd));
    }

    /** 登録した Windows のプログラム (Wine で動かす起動用のスクリプト) か */
    private static boolean isWineLauncher(File f) {
        if (f.length() > 4096) return false;
        try (java.io.InputStream in = new java.io.FileInputStream(f)) {
            byte[] b = new byte[(int) f.length()];
            int n = in.read(b);
            return n > 0 && new String(b, 0, n, java.nio.charset.StandardCharsets.UTF_8).contains("Windows のプログラム (Wine で動かす)");
        } catch (IOException e) {
            return false;
        }
    }

    private void showRegistered() {
        final File[] files = binDir.listFiles();
        if (files == null || files.length == 0) {
            Toast.makeText(this, "登録済みの実行ファイルはありません", Toast.LENGTH_SHORT).show();
            return;
        }
        Arrays.sort(files);
        String[] names = new String[files.length];
        for (int i = 0; i < files.length; i++) {
            names[i] = files[i].getName() + "  (" + (files[i].length() / 1024) + " KB)";
        }
        new AlertDialog.Builder(this)
                .setTitle("登録済みの実行ファイル")
                .setItems(names, (d, which) -> showRegisteredItem(files[which]))
                .setNegativeButton("閉じる", null)
                .show();
    }

    private void showRegisteredItem(final File f) {
        // glibc 用は bin 側が起動スクリプトなので、説明には本体の方を使う
        final File real = new File(glibcBinDir(), f.getName());
        // 圧縮ファイルから展開したものも bin 側は起動スクリプトで、本体は展開先にある
        final File packed = Archive.packageExe(getFilesDir(), f.getName());
        ElfInfo info;
        try {
            File emulated = new File(Emu.binDir(this), f.getName());
            info = ElfInfo.read(packed != null ? packed : emulated.isFile() ? emulated
                    : real.isFile() ? real : f);
        } catch (IOException e) {
            info = new ElfInfo();
        }
        final EditText argsField = dialogField("引数 (省略可)", "");
        new AlertDialog.Builder(this)
                .setTitle(f.getName())
                .setView(dialogBody(describe(info), argsField))
                .setPositiveButton("実行", (d, w) -> run(f, argsField.getText().toString()))
                .setNeutralButton("削除", (d, w) -> {
                    real.delete();
                    new File(Emu.binDir(this), f.getName()).delete();
                    Archive.deletePackage(getFilesDir(), f.getName());
                    Icons.delete(this, f.getName());
                    if (f.delete()) note("削除しました: " + f.getName());
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }

    // -------------------------------------------------------------- APK 導入

    // ------------------------------------------------------ APK と Windows Script File の確認

    /** ファイルの SHA-256 (16 進)。読めなければ空 */
    static String fileSha256(File f) {
        try (InputStream in = new java.io.FileInputStream(f)) {
            java.security.MessageDigest md = java.security.MessageDigest.getInstance("SHA-256");
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) md.update(buf, 0, n);
            StringBuilder sb = new StringBuilder();
            for (byte b : md.digest()) sb.append(String.format("%02x", b & 0xff));
            return sb.toString();
        } catch (IOException | java.security.NoSuchAlgorithmException e) {
            return "";
        }
    }

    /**
     * 「実行ファイル」で選んだ APK を調べてから、インストールの確認へ進む (読み込み用のスレッドで呼ぶ)。
     * 危険な記述があれば赤い警告画面、認識されない APK (初めての発行元) ならスマートスクリーンを先に出す
     */
    private void checkApk(final Uri uri, final File tmp, final String name) {
        ui.post(() -> note("APK を調べています: " + name));
        final ApkCheck.Info info = ApkCheck.inspect(this, tmp);
        ApkCheck.rootScan(tmp, info); // root と擬似 root の記述 (スコアに入れる)
        info.pseudoAllowed = !info.packageName.isEmpty() && Prefs.pseudoRootApps(this).contains(info.packageName);
        final ExeScanner.Report report;
        if (Prefs.scanEnabled(this)) {
            File work = new File(getCacheDir(), "apkscan-" + System.nanoTime());
            try {
                report = ApkCheck.scan(this, tmp, work);
            } finally {
                Archive.deleteTree(work);
            }
        } else {
            report = null;
        }
        final String sha = fileSha256(tmp);
        ui.post(() -> {
            String display = info.label.isEmpty() ? name : info.label + " (" + name + ")";
            // このアプリ自身の、同じ署名の更新: 中に検査のための記述 (危険な操作の見本) を持っているので、
            // 記述の検査では止めない (ウイルスの定義に一致したときだけ止める)
            boolean selfUpdate = info.sameSignerInstalled && getPackageName().equals(info.packageName);
            // 権限などから見たリスクのスコア (インストールの確認でいつも見せる)
            final ApkCheck.Score score = ApkCheck.score(info, report, selfUpdate);
            appendOutput("[APK の検査] " + display + ": リスクのスコア " + score.points + " / 100 " + score.level() + "\n");
            final Runnable install = () -> confirmApkInstall(uri, tmp, name, info, score);
            boolean danger = false;
            if (report != null) {
                for (ExeScanner.Finding f : report.findings) {
                    if (!selfUpdate || f.title.startsWith("ウイルスの定義")) danger = true;
                }
            }
            if (!selfUpdate && score.points >= RED_SMART_POINTS) {
                // リスクのスコアがとても高い: 赤いスマートスクリーン (前に許可していても、毎回出す)
                StringBuilder d = new StringBuilder();
                d.append("アプリ: ").append(info.label.isEmpty() ? "(読めませんでした)" : info.label).append('\n')
                        .append("パッケージ: ").append(info.packageName).append("  版: ").append(info.versionName).append('\n');
                if (info.otherSignerInstalled) {
                    d.append("⚠ 同じパッケージのアプリが別の署名で入っています (発行元が違います)。偽物の可能性があります\n");
                }
                d.append(score.text()).append("\n");
                if (report != null && !report.findings.isEmpty()) {
                    d.append("\n見つかった危険な操作:\n");
                    for (ExeScanner.Finding f : report.findings) d.append("● ").append(f.title).append("\n   記述: ").append(f.evidence).append('\n');
                }
                if (!info.risky.isEmpty()) {
                    d.append("\n⚠ 注意が必要な権限:\n");
                    for (String r : info.risky) d.append("・").append(r).append('\n');
                }
                d.append("\n署名の証明書の SHA-256: ").append(info.signerSha256.isEmpty() ? "(なし)" : info.signerSha256);
                showRedSmartScreen(name, "アプリ (APK)", "インストール",
                        info.signer.isEmpty() ? "不明な発行元 (署名を読めませんでした)" : info.signer,
                        sha, score, d.toString(), install, () -> {
                            tmp.delete();
                            note("インストールをやめました: " + name);
                        });
            } else if (danger) {
                showDangerScreen(tmp, display, report, null, install, "このアプリ (APK)", "インストール");
            } else if (info.sameSignerInstalled || Prefs.smartAllowed(this, sha)) {
                install.run(); // 同じ発行元の更新か、前に許可した同じ中身の APK
            } else {
                StringBuilder d = new StringBuilder();
                d.append("アプリ: ").append(info.label.isEmpty() ? "(読めませんでした)" : info.label).append('\n')
                        .append("パッケージ: ").append(info.packageName).append("  版: ").append(info.versionName)
                        .append('\n');
                if (info.otherSignerInstalled) {
                    d.append("⚠ 同じパッケージのアプリが別の署名で入っています (発行元が違います)。"
                            + "インストールは失敗するか、偽物の可能性があります\n");
                }
                d.append(score.text()).append("\n\n");
                d.append(report == null ? "検査: 設定で切っています\n"
                        : "検査 (中の dex・.so・スクリプト): 危険な記述は見つかりませんでした"
                        + (report.truncated ? " (大きすぎる部分は省きました)" : "") + "\n");
                if (!info.risky.isEmpty()) {
                    d.append("\n⚠ 注意が必要な権限:\n");
                    for (String r : info.risky) d.append("・").append(r).append('\n');
                }
                if (!info.permissions.isEmpty()) {
                    d.append("\n求める権限 (").append(info.permissions.size()).append(" 個): ")
                            .append(String.join(", ", info.permissions)).append('\n');
                }
                d.append("\n署名の証明書の SHA-256: ").append(info.signerSha256.isEmpty() ? "(なし)" : info.signerSha256);
                showSmartScreen(name, "アプリ (APK)", "インストール",
                        info.signer.isEmpty() ? "不明な発行元 (署名を読めませんでした)" : info.signer + " (確認されていない発行元)",
                        sha, d.toString(), install, () -> {
                            tmp.delete();
                            note("インストールをやめました: " + name);
                        });
            }
        });
    }

    /**
     * スマートスクリーン (青い画面): 認識されないファイル (このアプリで初めて見る中身・発行元) の実行や
     * インストールを、いったん止めて確かめる。「詳細情報」で中身 (発行元・SHA-256・検査の結果) を見てから
     * 「それでも〜する」を押したときだけ onRun を行い、同じ中身のファイルは次から出さない (SHA-256 を覚える)。
     * kind は「アプリ (APK)」など、verb は「実行」「インストール」
     */
    private void showSmartScreen(String fileName, String kind, final String verb, String publisher,
                                 final String sha, String details, final Runnable onRun, final Runnable onCancel) {
        final android.app.Dialog dialog =
                new android.app.Dialog(this, android.R.style.Theme_Material_NoActionBar);
        final boolean[] proceed = {false};
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setBackgroundColor(0xFF0B5CAD);
        col.setPadding(dp(24), dp(40), dp(24), dp(24));

        TextView title = new TextView(this);
        title.setText("スマホが保護されました");
        title.setTextSize(26);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(Color.WHITE);
        col.addView(title);

        TextView body = new TextView(this);
        body.setText("Bionic Runner のスマートスクリーンは、認識されない" + kind + "の" + verb + "を止めました。この"
                + kind + "を" + verb + "すると、スマホに問題が起こる可能性があります。");
        body.setTextSize(15);
        body.setTextColor(Color.WHITE);
        body.setPadding(0, dp(16), 0, dp(8));
        col.addView(body);

        final TextView more = new TextView(this);
        more.setText("詳細情報");
        more.setTextSize(15);
        more.setTextColor(0xFFBFDBFE);
        more.setPaintFlags(more.getPaintFlags() | android.graphics.Paint.UNDERLINE_TEXT_FLAG);
        more.setPadding(0, dp(4), 0, dp(4));
        col.addView(more);

        final TextView detail = new TextView(this);
        detail.setText("ファイル: " + fileName + "\n発行元: " + publisher + "\nSHA-256: "
                + (sha.isEmpty() ? "(計算できませんでした)" : sha) + "\n\n" + details);
        detail.setTextSize(13);
        detail.setTextColor(Color.WHITE);
        detail.setTextIsSelectable(true);
        detail.setBackgroundColor(0x33000000);
        detail.setPadding(dp(12), dp(10), dp(12), dp(10));
        detail.setVisibility(View.GONE);
        ScrollView sv = new ScrollView(this);
        sv.addView(detail);
        LinearLayout.LayoutParams svp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        svp.topMargin = dp(12);
        col.addView(sv, svp);

        final Button run = dangerButton("それでも" + verb + "する", 0x33000000, 0xFFFFFFFF);
        run.setVisibility(View.GONE);
        run.setOnClickListener(v -> {
            proceed[0] = true;
            Prefs.addSmartAllowed(this, sha);
            dialog.dismiss();
            onRun.run();
        });
        final Button stop = dangerButton(verb + "しない", 0xFFFFFFFF, 0xFF0B5CAD);
        stop.setOnClickListener(v -> dialog.dismiss());
        more.setOnClickListener(v -> {
            detail.setVisibility(View.VISIBLE);
            more.setVisibility(View.GONE);
            run.setVisibility(View.VISIBLE);
        });
        col.addView(run);
        col.addView(stop);
        dialog.setContentView(col);
        // 戻るボタンなどで閉じたときも「しない」と同じ
        dialog.setOnDismissListener(d -> {
            if (!proceed[0]) onCancel.run();
        });
        dialog.show();
    }

    /** この点 (リスクのスコア) 以上の APK は、赤いスマートスクリーンで止める */
    private static final int RED_SMART_POINTS = 80;

    /**
     * 赤いスマートスクリーン: 危険の見込みがとても高いもの (APK のリスクのスコアが 80 点以上) を止める。
     * Windows の赤い SmartScreen のように、ふだんは「しない」しか見せず、「詳細情報」を開いたときだけ
     * 「Bionic Runner のマルウェア警告を無視して〜する」を出す。押すと、もう一度確かめてから onRun を行う。
     * 青い画面と違い、許可を覚えない (同じファイルでも毎回出す)
     */
    private void showRedSmartScreen(String fileName, String kind, final String verb, String publisher, final String sha,
                                    ApkCheck.Score score, String details, final Runnable onRun, final Runnable onCancel) {
        final android.app.Dialog dialog = new android.app.Dialog(this, android.R.style.Theme_Material_NoActionBar);
        final boolean[] proceed = {false};
        final int red = 0xFFA4262C;
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setBackgroundColor(red);
        col.setPadding(dp(24), dp(40), dp(24), dp(24));

        TextView mark = new TextView(this);
        mark.setText("⛔");
        mark.setTextSize(48);
        mark.setTextColor(Color.WHITE);
        col.addView(mark);

        TextView title = new TextView(this);
        title.setText("このアプリは、保護のためにブロックされました");
        title.setTextSize(24);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(Color.WHITE);
        title.setPadding(0, dp(8), 0, 0);
        col.addView(title);

        TextView body = new TextView(this);
        body.setText("Bionic Runner のスマートスクリーンは、危険の見込みがとても高い" + kind + "の" + verb + "を止めました"
                + " (リスクのスコア " + score.points + " / 100)。\nこの" + kind + "を" + verb + "すると、個人の情報を盗まれたり、"
                + "スマホを勝手に操作されたり、お金を取られたりするおそれがあります。");
        body.setTextSize(15);
        body.setTextColor(Color.WHITE);
        body.setPadding(0, dp(16), 0, dp(8));
        col.addView(body);

        final TextView more = new TextView(this);
        more.setText("詳細情報");
        more.setTextSize(15);
        more.setTextColor(0xFFFECACA);
        more.setPaintFlags(more.getPaintFlags() | android.graphics.Paint.UNDERLINE_TEXT_FLAG);
        more.setPadding(0, dp(4), 0, dp(4));
        col.addView(more);

        final TextView detail = new TextView(this);
        detail.setText("ファイル: " + fileName + "\n発行元: " + publisher + "\nSHA-256: "
                + (sha.isEmpty() ? "(計算できませんでした)" : sha) + "\n\n" + details);
        detail.setTextSize(13);
        detail.setTextColor(Color.WHITE);
        detail.setTextIsSelectable(true);
        detail.setBackgroundColor(0x33000000);
        detail.setPadding(dp(12), dp(10), dp(12), dp(10));
        detail.setVisibility(View.GONE);
        ScrollView sv = new ScrollView(this);
        sv.addView(detail);
        LinearLayout.LayoutParams svp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        svp.topMargin = dp(12);
        col.addView(sv, svp);

        final Button run = dangerButton("Bionic Runner のマルウェア警告を無視して" + verb + "する", 0x33000000, 0xFFFFFFFF);
        run.setVisibility(View.GONE);
        run.setOnClickListener(v -> new AlertDialog.Builder(this)
                .setTitle("警告を無視して" + verb + "しますか?")
                .setMessage("Bionic Runner は、この" + kind + "を危険の見込みがとても高いと判断しています"
                        + " (リスクのスコア " + score.points + " / 100)。\n" + verb + "して起きたことは、元に戻せないことがあります。"
                        + "発行元を本当に信頼できるときだけ進んでください。")
                .setPositiveButton("無視して" + verb + "する", (d, w) -> {
                    proceed[0] = true;
                    dialog.dismiss();
                    onRun.run();
                })
                .setNegativeButton("やめる", null)
                .show());
        final Button stop = dangerButton(verb + "しない (おすすめ)", 0xFFFFFFFF, red);
        stop.setOnClickListener(v -> dialog.dismiss());
        more.setOnClickListener(v -> {
            detail.setVisibility(View.VISIBLE);
            more.setVisibility(View.GONE);
            run.setVisibility(View.VISIBLE);
        });
        col.addView(stop);
        col.addView(run);
        dialog.setContentView(col);
        dialog.setOnDismissListener(d -> {
            if (!proceed[0]) onCancel.run();
        });
        dialog.show();
    }

    /** Windows Script File (.wsf) を調べる (読み込み用のスレッドで呼ぶ) */
    private void openWsf(final File tmp, final String name) {
        final WsfFile w;
        try {
            w = WsfFile.read(tmp);
        } catch (IOException e) {
            tmp.delete();
            ui.post(() -> note("Windows Script File (.wsf) として読めませんでした: " + name + "\n" + e.getMessage()));
            return;
        }
        ExeScanner.Report report = null;
        if (Prefs.scanEnabled(this)) {
            try {
                report = ExeScanner.scan(tmp);
            } catch (IOException e) {
                report = new ExeScanner.Report();
            }
            Yara.addFindings(this, report, tmp, null);
            addDefinitionHit(report, tmp, null);
            for (String[] d : w.dangers()) report.findings.add(new ExeScanner.Finding("スクリプト: " + d[0], d[1]));
        }
        final ExeScanner.Report fr = report;
        final String sha = fileSha256(tmp);
        ui.post(() -> {
            final Runnable next = () -> chooseWsfJob(tmp, name, w);
            if (fr != null && fr.dangerous()) {
                showDangerScreen(tmp, name, fr, null, next, "このスクリプト (Windows Script File)", "実行");
            } else if (Prefs.smartAllowed(this, sha)) {
                next.run();
            } else {
                StringBuilder d = new StringBuilder("job (").append(w.jobs.size()).append(" 個):\n");
                for (WsfFile.Job j : w.jobs) {
                    d.append("・").append(j.id.isEmpty() ? "(名前なし)" : j.id).append(": ")
                            .append(String.join(" + ", j.kinds())).append('\n');
                }
                List<String> objs = w.objectNames();
                if (!objs.isEmpty()) d.append("使うオブジェクト: ").append(String.join(", ", objs)).append('\n');
                d.append(fr == null ? "検査: 設定で切っています" : "検査: 危険な記述は見つかりませんでした");
                d.append("\n\nWine の cscript (画面を使うものは wscript) で動かします。"
                        + "Windows の環境 (C: と D:) の中で、アプリの権限で動きます。");
                showSmartScreen(name, "スクリプト (Windows Script File)", "実行",
                        "不明な発行元 (スクリプトには署名がありません)", sha, d.toString(), next, () -> {
                            tmp.delete();
                            note("実行をやめました: " + name);
                        });
            }
        });
    }

    /** job が複数あれば選んでもらう */
    private void chooseWsfJob(final File tmp, final String name, final WsfFile w) {
        if (w.jobs.size() == 1) {
            runWsf(tmp, name, w.jobs.get(0));
            return;
        }
        String[] items = new String[w.jobs.size()];
        for (int i = 0; i < items.length; i++) {
            WsfFile.Job j = w.jobs.get(i);
            items[i] = (j.id.isEmpty() ? "(名前なし)" : j.id) + "  — " + String.join(" + ", j.kinds());
        }
        final boolean[] picked = {false};
        new AlertDialog.Builder(this)
                .setTitle("動かす job を選択 (" + name + ")")
                .setItems(items, (d, which) -> {
                    picked[0] = true;
                    runWsf(tmp, name, w.jobs.get(which));
                })
                .setNegativeButton("キャンセル", null)
                .setOnDismissListener(d -> {
                    if (!picked[0]) tmp.delete();
                })
                .show();
    }

    /** job を .js / .vbs にして D: ドライブに置き、Wine の cscript (または wscript) で動かす */
    private void runWsf(File tmp, String name, WsfFile.Job job) {
        WsfFile.Runnable r;
        try {
            r = WsfFile.toRunnable(job);
        } catch (IOException e) {
            tmp.delete();
            note("この Windows Script File は動かせません: " + name + "\n" + e.getMessage());
            return;
        }
        if (!wineReady()) {
            tmp.delete();
            return;
        }
        String base = safeName(name).replaceAll("(?i)\\.wsf$", "");
        String id = job.id.isEmpty() ? "job" : safeName(job.id);
        File out = new File(Wine.shared(this), base + "-" + id + r.ext);
        try {
            Wine.shared(this).mkdirs();
            try (OutputStream os = new FileOutputStream(out)) {
                os.write(WsfFile.bytes(r, WineFonts.japaneseLocale(this)));
            }
        } catch (IOException e) {
            note("D: ドライブに置けませんでした: " + e.getMessage());
            return;
        } finally {
            tmp.delete();
        }
        String host = r.gui ? "wscript" : "cscript";
        note("Windows Script File の job「" + (job.id.isEmpty() ? "(名前なし)" : job.id) + "」を " + out.getName()
                + " にして D: に置き、Wine の " + host + " で動かします"
                + (WineFonts.japaneseLocale(this) ? ""
                : "\n(日本語を出すスクリプトは、追加機能の Wine の「日本語の環境で動かす」をオンにすると正しく出ます)"));
        sendWine("wine " + host + " //nologo " + sq("D:\\" + out.getName()));
    }

    /** Wine が使えて入っているか。入っていなければ案内を出して false */
    private boolean wineReady() {
        if (!Wine.usable(this)) {
            note("Wine は使えません (この端末では Box64 が使えないためです)");
            return false;
        }
        if (Wine.installed(this)) return true;
        new AlertDialog.Builder(this)
                .setTitle("Wine が入っていません")
                .setMessage("Windows のスクリプトを動かすには、先に Wine を入れてください (約 "
                        + Wine.downloadMegabytes() + "MB のダウンロード)。追加機能の画面を開きますか？")
                .setPositiveButton("開く", (d, w) -> startActivity(new Intent(this, LinuxAddonsActivity.class)))
                .setNegativeButton("キャンセル", null)
                .show();
        return false;
    }

    /** 初回の確認を出してから、コマンドプロンプトに wine のコマンドを送る */
    private void sendWine(final String command) {
        if (!Wine.agreed(this)) {
            new AlertDialog.Builder(this)
                    .setTitle("Windows のプログラムを動かします")
                    .setMessage("Windows のプログラムはアプリの権限で動きます。信頼できないものは動かさないでください。")
                    .setPositiveButton("動かす", (d, w) -> {
                        Wine.setAgreed(this);
                        sendLine(command);
                    })
                    .setNegativeButton("やめる", null)
                    .show();
            return;
        }
        sendLine(command);
    }

    private void confirmApkInstall(final Uri source, final File tmp, final String name, ApkCheck.Info info,
                                   ApkCheck.Score score) {
        final boolean root = shell != null && shell.isAlive() && shell.isRoot();
        String how = root
                ? "root 権限の pm install で、確認画面なしにインストールします (同じアプリがあれば上書き更新)。"
                : "root が無いため、Android 標準のインストール画面を開きます。";
        String about = "";
        if (info != null && !info.packageName.isEmpty()) {
            about = (info.label.isEmpty() ? "" : info.label + "  ") + info.packageName + "  版 " + info.versionName
                    + (info.sameSignerInstalled ? "\n(入っている版 " + info.installedVersion + " と同じ発行元の更新)" : "")
                    + (info.signer.isEmpty() ? "" : "\n発行元 (署名): " + info.signer) + "\n";
        }
        // 32bit の部品 (lib/armeabi-v7a など) しか無く、この端末が 64bit 専用なら、直して入れる道を出す
        java.util.Set<String> abis = new java.util.TreeSet<>();
        try {
            abis.addAll(ApkAbi.libs(tmp).keySet());
        } catch (IOException ignored) {
            // 読めなければ調べない
        }
        final boolean fix32 = !abis.isEmpty() && !ApkAbi.anySupported(abis, Build.SUPPORTED_ABIS)
                && ApkAbi.only32(abis) && Build.SUPPORTED_64_BIT_ABIS.length > 0;
        String abiNote = abis.isEmpty() ? ""
                : ApkAbi.anySupported(abis, Build.SUPPORTED_ABIS) ? ""
                : fix32 ? "⚠ このアプリは 32bit の部品 (" + String.join("・", abis) + ") しか持っていません。"
                + "この端末は 32bit のアプリを入れられないので、そのままでは入りません。"
                + "「64bit 用に直す」で、32bit の部品を 64bit に翻訳して入れるか (試験中)、"
                + "部品を外して入れることができます。\n\n"
                : "⚠ このアプリの部品 (" + String.join("・", abis) + ") は、この端末の CPU ("
                + String.join("・", Build.SUPPORTED_ABIS) + ") に合わないので、入らないか、動きません。\n\n";
        AlertDialog.Builder ab = new AlertDialog.Builder(this)
                .setTitle("APK をインストール")
                .setMessage(about + name + "\n" + (tmp.length() / 1024) + " KB\n\n" + abiNote
                        + (score != null ? score.text() + "\n\n" : "") + how
                        + "\n\n信頼できる入手元の APK だけをインストールしてください。")
                .setPositiveButton("インストール", (d, w) -> {
                    if (root) {
                        // pm (system_server) はアプリのデータ領域を直接読めないことがあるため、
                        // root 側で cat してパイプで渡す。-S はパイプ入力時に必須のサイズ指定。
                        String p = sq(tmp.getAbsolutePath());
                        sendLine("cat " + p + " | pm install -r -S " + tmp.length()
                                + "; rm -f " + p);
                    } else {
                        tmp.delete();
                        installWithSystemInstaller(source);
                    }
                })
                .setNegativeButton("キャンセル", (d, w) -> tmp.delete())
                .setOnCancelListener(d -> tmp.delete());
        if (fix32) ab.setNeutralButton("64bit 用に直す", (d, w) -> chooseFix32(tmp, name, info, abis));
        ab.show();
    }

    // ------------------------------------------------------ 32bit の部品しか無い APK を 64bit 用に直す

    /** 直し方を選ぶ: 翻訳する (ARM の 32bit の部品で、この端末が arm64 のとき) か、外すか */
    private void chooseFix32(final File tmp, final String name, final ApkCheck.Info info, final java.util.Set<String> abis) {
        boolean arm64 = java.util.Arrays.asList(Build.SUPPORTED_64_BIT_ABIS).contains("arm64-v8a");
        File conv = new File(getApplicationInfo().nativeLibraryDir, "libbr32conv.so");
        final boolean canXl = arm64 && Br32Apk.sourceAbi(abis) != null && conv.isFile();
        if (!canXl) {
            checkFix32(tmp, name, info, abis);
            return;
        }
        String[] items = {"64bit に翻訳して入れる (試験中)", "32bit の部品を外して入れる"};
        new AlertDialog.Builder(this)
                .setTitle("64bit 用に直す")
                .setItems(items, (d, w) -> {
                    if (w == 0) confirmTranslate32(tmp, name, info);
                    else checkFix32(tmp, name, info, abis);
                })
                .setNegativeButton("キャンセル", (d, w) -> tmp.delete())
                .setOnCancelListener(d -> tmp.delete())
                .show();
    }

    private void confirmTranslate32(final File tmp, final String name, final ApkCheck.Info info) {
        String msg = "32bit の ARM の部品 (.so) の命令を、前もってすべて 64bit (arm64) の命令に翻訳して、"
                + "64bit のアプリとして入れます。翻訳した部品は、一緒に入れる「実行の仕組み」(libbr32rt.so) の上で動きます。\n\n"
                + "試験中の機能です。動かないアプリもあります。わかっている制限:\n"
                + "・NEON の命令の一部と、めずらしい命令は、1 つずつ真似をするので遅くなります\n"
                + "・シグナル (異常のときの処理) は使えません\n"
                + "・音 (OpenSL ES・AAudio)、NativeActivity だけのアプリ、Vulkan は使えません\n"
                + "・OpenGL ES は一部だけです\n"
                + "・部品が多い・大きいと、翻訳に数分かかり、APK も大きくなります\n\n"
                + "直すと元の署名がこわれるので、この端末の鍵で署名し直します。そのため、元の発行元のアプリとは"
                + "別の扱いになります (同じアプリが入っていれば、先に削除が要ります)。"
                + "直したものは Download フォルダにも「…-arm64.apk」で残します。";
        new AlertDialog.Builder(this)
                .setTitle("64bit に翻訳して入れる (試験中)")
                .setMessage(msg)
                .setPositiveButton("翻訳して入れる", (d, w) -> translate32AndInstall(tmp, name, info))
                .setNegativeButton("キャンセル", (d, w) -> tmp.delete())
                .setOnCancelListener(d -> tmp.delete())
                .show();
    }

    private void translate32AndInstall(final File tmp, final String name, final ApkCheck.Info info) {
        note("32bit の部品を 64bit に翻訳します…");
        new Thread(() -> {
            File work = new File(getCacheDir(), "apkxl-" + System.nanoTime());
            File fixed = new File(work, "fixed.apk");
            String err = null;
            File saved = null;
            java.util.Map<String, String> notes = null;
            try {
                if (!work.mkdirs()) throw new IOException("作業用のフォルダを作れません");
                File lib = new File(getApplicationInfo().nativeLibraryDir);
                java.security.KeyStore ks = AiMake.key("bionicrunner-apkfix", "CN=Bionic Runner APK fix, O=springcat");
                java.security.PrivateKey key = (java.security.PrivateKey) ks.getKey("bionicrunner-apkfix", null);
                java.security.cert.X509Certificate cert = (java.security.cert.X509Certificate) ks.getCertificate("bionicrunner-apkfix");
                notes = Br32Apk.translate(tmp, fixed, new File(lib, "libbr32conv.so"), new File(lib, "libbr32rt.so"),
                        work, key, cert, t -> ui.post(() -> note(t)));
                File dl = new File(Environment.getExternalStorageDirectory(), "Download");
                String base = name.replaceFirst("(?i)\\.apk$", "").replaceAll("[^\\p{L}\\p{N}._-]", "_");
                File copy = new File(dl, base + "-arm64.apk");
                try {
                    copyFile(fixed, copy);
                    saved = copy;
                } catch (IOException | RuntimeException e) {
                    saved = null;
                }
            } catch (Exception e) {
                err = e.getMessage() == null ? e.toString() : e.getMessage();
            } finally {
                tmp.delete();
            }
            final String e2 = err;
            final File s2 = saved != null && saved.isFile() ? saved : null;
            final java.util.Map<String, String> n2 = notes;
            ui.post(() -> {
                if (e2 != null) {
                    Archive.deleteTree(work);
                    note("翻訳できませんでした: " + e2);
                    return;
                }
                StringBuilder sb = new StringBuilder("✔ 64bit に翻訳しました");
                if (s2 != null) sb.append(" (").append(s2.getAbsolutePath()).append(" にも残しました)");
                sb.append("。インストールします");
                if (n2 != null) for (java.util.Map.Entry<String, String> e : n2.entrySet()) sb.append("\n  ").append(e.getKey()).append(": ").append(e.getValue());
                note(sb.toString());
                installFixedApk(fixed, work, info != null ? info.packageName : "");
            });
        }, "apk-xl32").start();
    }

    /** 直した APK を入れる (root なら pm、無ければ Android のインストールの仕組み) */
    private void installFixedApk(File fixed, File work, String pkg) {
        boolean root = shell != null && shell.isAlive() && shell.isRoot();
        if (root) {
            String p = sq(fixed.getAbsolutePath());
            sendLine("cat " + p + " | pm install -r -S " + fixed.length() + "; rm -rf " + sq(work.getAbsolutePath()));
        } else {
            installBundleSession(fixed, java.util.Collections.singletonList(fixed), work, pkg, new java.util.ArrayList<>());
        }
    }

    /** 外す部品を、アプリのコードが使っていそうかを調べてから、もう一度確かめる (読み込み用のスレッドで調べる) */
    private void checkFix32(final File tmp, final String name, final ApkCheck.Info info, final java.util.Set<String> abis) {
        note("外す部品を、アプリが使っているかを調べています…");
        new Thread(() -> {
            java.util.List<String> all = new java.util.ArrayList<>(), used;
            try {
                java.util.Map<String, java.util.List<String>> libs = ApkAbi.libs(tmp);
                java.util.Set<String> seen = new java.util.TreeSet<>();
                for (java.util.List<String> l : libs.values()) seen.addAll(l);
                all.addAll(seen);
                used = ApkAbi.mentioned(tmp, all);
            } catch (IOException | RuntimeException e) {
                used = null;
            }
            final java.util.List<String> u = used;
            ui.post(() -> {
                StringBuilder sb = new StringBuilder();
                sb.append("32bit の部品 (").append(all.size()).append(" 個) を外し、部品の無いアプリとして入れます。"
                        + "部品の無いアプリは、Android が 64bit で動かします。\n\n");
                sb.append("部品 (.so) は CPU の命令そのものなので、64bit に変換することはできません。"
                        + "そのため、アプリが部品を使っていると、起動したときか、その機能を使ったときに止まります。\n\n");
                if (u == null) {
                    sb.append("アプリが部品を使っているかは、調べられませんでした。\n");
                } else if (u.isEmpty()) {
                    sb.append("✔ アプリのコードに、部品の名前は見つかりませんでした。動く見込みがあります。\n");
                } else {
                    sb.append("⚠ アプリのコードに、次の部品の名前があります (使っている見込みが高く、動かないかもしれません):\n");
                    for (String s : u) sb.append("・").append(s).append('\n');
                }
                sb.append("\n外すと元の署名がこわれるので、この端末の鍵で署名し直します。そのため、元の発行元のアプリとは"
                        + "別の扱いになります (同じアプリが入っていれば、先に削除が要ります)。"
                        + "直したものは Download フォルダにも「…-64bit.apk」で残します。");
                new AlertDialog.Builder(this)
                        .setTitle("64bit 用に直して入れる")
                        .setMessage(sb.toString())
                        .setPositiveButton("直して入れる", (d, w) -> fix32AndInstall(tmp, name, info, abis))
                        .setNegativeButton("キャンセル", (d, w) -> tmp.delete())
                        .setOnCancelListener(d -> tmp.delete())
                        .show();
            });
        }, "apk-fix32-check").start();
    }

    private void fix32AndInstall(final File tmp, final String name, final ApkCheck.Info info, final java.util.Set<String> abis) {
        note("32bit の部品を外して、署名し直しています…");
        new Thread(() -> {
            File work = new File(getCacheDir(), "apkfix-" + System.nanoTime());
            File fixed = new File(work, "fixed.apk");
            String err = null;
            File saved = null;
            try {
                if (!work.mkdirs()) throw new IOException("作業用のフォルダを作れません");
                java.security.KeyStore ks = AiMake.key("bionicrunner-apkfix", "CN=Bionic Runner APK fix, O=springcat");
                java.security.PrivateKey key = (java.security.PrivateKey) ks.getKey("bionicrunner-apkfix", null);
                java.security.cert.X509Certificate cert = (java.security.cert.X509Certificate) ks.getCertificate("bionicrunner-apkfix");
                ApkAbi.stripAbis(tmp, fixed, abis, key, cert);
                // あとで使えるように Download にも残す (書けなければ残さない)
                File dl = new File(Environment.getExternalStorageDirectory(), "Download");
                String base = name.replaceFirst("(?i)\\.apk$", "").replaceAll("[^\\p{L}\\p{N}._-]", "_");
                File copy = new File(dl, base + "-64bit.apk");
                try {
                    copyFile(fixed, copy);
                    saved = copy;
                } catch (IOException | RuntimeException e) {
                    saved = null;
                }
            } catch (Exception e) {
                err = e.getMessage() == null ? e.toString() : e.getMessage();
            } finally {
                tmp.delete();
            }
            final String e2 = err;
            final File s2 = saved != null && saved.isFile() ? saved : null;
            ui.post(() -> {
                if (e2 != null) {
                    Archive.deleteTree(work);
                    note("直せませんでした: " + e2);
                    return;
                }
                note("✔ 64bit 用に直しました" + (s2 != null ? " (" + s2.getAbsolutePath() + " にも残しました)" : "")
                        + "。インストールします");
                installFixedApk(fixed, work, info != null ? info.packageName : "");
            });
        }, "apk-fix32").start();
    }

    private void installWithSystemInstaller(Uri source) {
        Intent i = new Intent(Intent.ACTION_VIEW);
        i.setDataAndType(source, "application/vnd.android.package-archive");
        i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
        // 自分自身も APK を開けるアプリなので、選択肢に出て堂々巡りにならないよう除外する
        Intent chooser = Intent.createChooser(i, "インストーラを選択");
        chooser.putExtra(Intent.EXTRA_EXCLUDE_COMPONENTS,
                new android.content.ComponentName[]{getComponentName()});
        try {
            startActivity(chooser);
        } catch (ActivityNotFoundException | SecurityException e) {
            note("標準インストーラを開けませんでした: " + e.getMessage());
        }
    }

    // ------------------------------------------------------------------ 権限

    private void requestStorageAccess() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            if (Environment.isExternalStorageManager()) {
                Toast.makeText(this, "全ファイルへのアクセスは許可済みです",
                        Toast.LENGTH_SHORT).show();
                return;
            }
            try {
                startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                        Uri.parse("package:" + getPackageName())));
            } catch (ActivityNotFoundException e) {
                startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            }
        } else {
            requestPermissions(new String[]{
                    Manifest.permission.READ_EXTERNAL_STORAGE,
                    Manifest.permission.WRITE_EXTERNAL_STORAGE}, REQ_STORAGE);
        }
    }
}
