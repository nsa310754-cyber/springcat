package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;

/**
 * 標準アプリ「AI に作らせる」。APK・Belf・Gelf・EXE を選び、作りたいものを書いて AI への指示をコピー →
 * AI の答えを貼り戻して「作る」と、端末の上でビルドして作業領域の ai/ に置く ({@link AiMake})。
 * 書いた文は保存しない (この画面を閉じると消える)。
 */
public class AiMakeActivity extends Activity {

    private static final int REQ_LOAD = 1;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private AiMake.Kind kind = AiMake.Kind.APK;
    private final Button[] kindButtons = new Button[AiMake.Kind.values().length];
    private TextView kindNote, logView;
    private EditText nameField, labelField, wantField, answerField;
    private LinearLayout labelRow, resultBox, toolsBox;
    private Button makeButton;
    private volatile boolean busy;
    private final StringBuilder log = new StringBuilder();

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setTitle("AI に作らせる");
        ScrollView sv = new ScrollView(this);
        sv.setBackgroundColor(0xFF111827);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(16), dp(8), dp(16), dp(32));
        sv.addView(col);
        setContentView(sv);

        col.addView(body("作りたいものを書いて、AI (ChatGPT・Claude・Gemini など) への指示をコピーします。AI の答えを"
                + "貼り戻して「作る」を押すと、この端末の上で作ります。AI はこのアプリに入っていないので、"
                + "API キーは要りません。", 0xFFCBD5E1, 13));

        col.addView(heading("1. 作るもの"));
        LinearLayout kinds = new LinearLayout(this);
        for (AiMake.Kind k : AiMake.Kind.values()) {
            Button b = small(k == AiMake.Kind.APK ? "APK" : k == AiMake.Kind.BELF ? "Belf" : k == AiMake.Kind.GELF ? "Gelf" : "EXE",
                    v -> select(k));
            kindButtons[k.ordinal()] = b;
            kinds.addView(b);
        }
        HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.addView(kinds);
        col.addView(hs);
        kindNote = body("", 0xFF94A3B8, 12);
        col.addView(kindNote);
        toolsBox = new LinearLayout(this);
        toolsBox.setOrientation(LinearLayout.VERTICAL);
        col.addView(toolsBox);

        col.addView(heading("2. 名前と、作りたいもの"));
        nameField = field("名前 (英数字。ファイル名になる 例: memo)", false);
        col.addView(nameField);
        labelRow = new LinearLayout(this);
        labelRow.setOrientation(LinearLayout.VERTICAL);
        labelField = field("アプリの名前 (ホーム画面に出る。日本語でもよい 例: メモ帳)", false);
        labelRow.addView(labelField);
        col.addView(labelRow);
        wantField = field("作りたいもの (例: 買い物リスト。チェックを付けられて、閉じても残る)", true);
        col.addView(wantField);
        col.addView(button("指示をコピー", v -> copyPrompt()));
        col.addView(button("AI アプリへ送る", v -> sendPrompt()));
        col.addView(link("ほかの形 (シェルスクリプト・Go・Rust など) で作ってもらう指示をコピー", v -> copyOtherPrompt()));

        col.addView(heading("3. AI の答えを貼る"));
        answerField = field("AI の答え (全部そのまま貼ってよい。コードブロック ``` の中を使います)", true);
        answerField.setMinLines(6);
        answerField.setTypeface(Typeface.MONOSPACE);
        col.addView(answerField);
        LinearLayout r = new LinearLayout(this);
        r.addView(small("貼り付け", v -> pasteAnswer()));
        r.addView(small("ファイルから読む", v -> loadFile()));
        r.addView(small("消す", v -> answerField.setText("")));
        col.addView(r);

        col.addView(heading("4. 作る"));
        makeButton = button("作る", v -> make());
        makeButton.setTextColor(0xFF86EFAC);
        col.addView(makeButton);
        logView = body("", 0xFFE5E7EB, 12);
        logView.setTypeface(Typeface.MONOSPACE);
        logView.setTextIsSelectable(true);
        col.addView(logView);
        resultBox = new LinearLayout(this);
        resultBox.setOrientation(LinearLayout.VERTICAL);
        col.addView(resultBox);

        col.addView(heading("ほかのアプリから使う"));
        col.addView(body("ほかのアプリも、Bionic Runner に指示文を作らせたり、ソースを渡して作らせたりできます"
                + " (作業領域へのアクセスの許可が要ります)。使い方は 設定 → 作業領域へのアクセス の「アプリを作る人へ」。",
                0xFF94A3B8, 12));
        select(AiMake.Kind.APK);
    }

    // ------------------------------------------------------------------ 部品

    private int dp(float v) {
        return GameKeys.dp(this, v);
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

    private TextView body(String text, int color, float size) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextColor(color);
        t.setTextSize(size);
        t.setLineSpacing(0, 1.2f);
        return t;
    }

    private GradientDrawable bg(int color) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(dp(8));
        g.setStroke(dp(1), 0x33FFFFFF);
        return g;
    }

    private Button button(String label, View.OnClickListener l) {
        Button b = new Button(this, null, android.R.attr.borderlessButtonStyle);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(14);
        b.setTextColor(Color.WHITE);
        b.setBackground(bg(0xFF1F2937));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(46));
        lp.topMargin = dp(8);
        b.setLayoutParams(lp);
        b.setOnClickListener(l);
        return b;
    }

    private Button small(String label, View.OnClickListener l) {
        Button b = new Button(this, null, android.R.attr.borderlessButtonStyle);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(14);
        b.setTextColor(Color.WHITE);
        b.setBackground(bg(0xFF1F2937));
        b.setPadding(dp(14), 0, dp(14), 0);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(42));
        lp.setMargins(0, dp(6), dp(8), 0);
        b.setLayoutParams(lp);
        b.setOnClickListener(l);
        return b;
    }

    private TextView link(String text, View.OnClickListener l) {
        TextView t = body(text, 0xFF93C5FD, 13);
        t.setPadding(0, dp(10), 0, dp(4));
        t.setOnClickListener(l);
        return t;
    }

    private EditText field(String hint, boolean multi) {
        EditText e = new EditText(this);
        e.setHint(hint);
        e.setTextColor(Color.WHITE);
        e.setHintTextColor(0xFF6B7280);
        e.setTextSize(14);
        if (multi) {
            e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
            e.setMinLines(3);
            e.setGravity(Gravity.TOP | Gravity.START);
        } else {
            e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
            e.setSingleLine(true);
        }
        return e;
    }

    // ------------------------------------------------------------------ 選ぶ

    private void select(AiMake.Kind k) {
        kind = k;
        for (AiMake.Kind x : AiMake.Kind.values()) {
            Button b = kindButtons[x.ordinal()];
            b.setBackground(bg(x == k ? 0xFF2563EB : 0xFF1F2937));
        }
        labelRow.setVisibility(k == AiMake.Kind.APK ? View.VISIBLE : View.GONE);
        String what;
        switch (k) {
            case APK:
                what = "Android アプリ。AI が書いた 1 つの HTML (画面・動き) を、この端末の上でアプリ (APK) にして、"
                        + "この端末だけの鍵で署名します。インストールしてホーム画面から開けます。";
                break;
            case BELF:
                what = "Android (bionic) 用の実行ファイル。AI が書いた C のソースを、同梱の mkexe (TCC) で作ります。"
                        + "コマンドプロンプト・デスクトップから動かせます。";
                break;
            case GELF:
                what = "Linux (glibc) 用の実行ファイル。AI が書いた C のソースを mkexe -t glibc で作り、同梱の glibc で動かします。";
                break;
            default:
                what = "Windows のプログラム (x86_64)。AI が書いた C のソースを、amd64 の環境の mingw-w64 の gcc でビルドし、"
                        + "Wine で動かします。";
        }
        String why = AiMake.unavailable(this, k);
        kindNote.setText(k.label + "\n" + what + (why == null ? "" : "\n⚠ " + why));
        toolsBox.removeAllViews();
        if (k == AiMake.Kind.EXE && Amd64.ready(this) && !AiMake.exeToolsReady(this)) {
            toolsBox.addView(button("EXE を作る道具 (mingw-w64・約 230MB) を入れる", v -> installTools()));
        }
        makeButton.setEnabled(why == null);
        makeButton.setAlpha(why == null ? 1f : 0.5f);
    }

    // ------------------------------------------------------------------ 指示

    private String prompt() {
        String label = labelField.getText().toString().trim();
        String name = kind == AiMake.Kind.APK && !label.isEmpty() ? label : nameField.getText().toString();
        return AiMake.prompt(this, kind, name, wantField.getText().toString());
    }

    private void copy(String text, String what) {
        ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        cm.setPrimaryClip(ClipData.newPlainText(what, text));
        Toast.makeText(this, what + "をコピーしました。AI に貼り付けてください", Toast.LENGTH_LONG).show();
    }

    private void copyPrompt() {
        copy(prompt(), "指示");
    }

    private void sendPrompt() {
        Intent i = new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, prompt());
        try {
            startActivity(Intent.createChooser(i, "指示を送るアプリ"));
        } catch (RuntimeException e) {
            Toast.makeText(this, "送れるアプリがありません", Toast.LENGTH_LONG).show();
        }
    }

    /** 今までの「AI に作らせる」の指示 (シェルスクリプト・静的リンクの ELF など、PC でビルドするもの) */
    private void copyOtherPrompt() {
        RootCheck.Result r = RootCheck.last();
        long page;
        try {
            page = android.system.Os.sysconf(android.system.OsConstants._SC_PAGESIZE);
        } catch (RuntimeException e) {
            page = 4096;
        }
        copy(AiPrompt.build(wantField.getText().toString(), Build.SUPPORTED_ABIS[0], Build.MANUFACTURER + " " + Build.MODEL,
                Build.VERSION.RELEASE, Build.VERSION.SDK_INT, page, r != null && r.state == RootCheck.State.GRANTED), "指示");
    }

    // ------------------------------------------------------------------ 答え

    private void pasteAnswer() {
        ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        ClipData d = cm.getPrimaryClip();
        if (d == null || d.getItemCount() == 0) {
            Toast.makeText(this, "コピーしたものがありません", Toast.LENGTH_SHORT).show();
            return;
        }
        CharSequence t = d.getItemAt(0).coerceToText(this);
        answerField.setText(t);
    }

    private void loadFile() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        try {
            startActivityForResult(i, REQ_LOAD);
        } catch (RuntimeException e) {
            Toast.makeText(this, "ファイルを選ぶ画面を開けません", Toast.LENGTH_SHORT).show();
        }
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req != REQ_LOAD || res != RESULT_OK || data == null || data.getData() == null) return;
        try (InputStream in = getContentResolver().openInputStream(data.getData())) {
            if (in == null) throw new java.io.IOException("開けません");
            byte[] b = AiApk.readAll(in);
            if (b.length > 4 * 1024 * 1024) throw new java.io.IOException("4MB より大きいファイルは読めません");
            answerField.setText(new String(b, StandardCharsets.UTF_8));
        } catch (Exception e) {
            Toast.makeText(this, "読めませんでした: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    // ------------------------------------------------------------------ 作る

    private void line(String s) {
        ui.post(() -> {
            log.append(s).append('\n');
            if (log.length() > 20000) log.delete(0, log.length() - 20000);
            logView.setText(log);
        });
    }

    private void make() {
        if (busy) return;
        final String source = AiMake.extract(kind, answerField.getText().toString());
        if (source.trim().isEmpty()) {
            Toast.makeText(this, "AI の答えを貼ってください", Toast.LENGTH_SHORT).show();
            return;
        }
        final AiMake.Kind k = kind;
        String nm = nameField.getText().toString().trim();
        final String name = nm.isEmpty() ? "app" : nm;
        final String label = labelField.getText().toString().trim();
        busy = true;
        makeButton.setEnabled(false);
        log.setLength(0);
        resultBox.removeAllViews();
        line("作っています: " + k.label);
        new Thread(() -> {
            File out = null;
            String err = null;
            try {
                out = AiMake.make(getApplicationContext(), k, name, k == AiMake.Kind.APK ? label : null, source, this::line);
            } catch (Exception e) {
                err = e.getMessage() == null ? e.toString() : e.getMessage();
            }
            final File fo = out;
            final String fe = err;
            ui.post(() -> {
                busy = false;
                makeButton.setEnabled(AiMake.unavailable(this, kind) == null);
                if (fe != null) {
                    line("✖ " + fe);
                    return;
                }
                showResult(k, fo);
            });
        }, "aimake").start();
    }

    private void showResult(AiMake.Kind k, File f) {
        resultBox.removeAllViews();
        resultBox.addView(body("✅ できました: ~/" + WorkspaceAccess.home(this).toPath().relativize(f.toPath()), 0xFF86EFAC, 14));
        if (k == AiMake.Kind.APK) {
            resultBox.addView(button("インストールする", v -> open(f)));
        } else {
            resultBox.addView(button(k == AiMake.Kind.EXE ? "登録して Wine で実行する" : "登録して実行する", v -> open(f)));
        }
        resultBox.addView(button("共有する", v -> {
            Intent i = new Intent(Intent.ACTION_SEND).setType(k == AiMake.Kind.APK
                    ? "application/vnd.android.package-archive" : "application/octet-stream")
                    .putExtra(Intent.EXTRA_STREAM, AiOutputProvider.uri(this, f))
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            try {
                startActivity(Intent.createChooser(i, "共有"));
            } catch (RuntimeException e) {
                Toast.makeText(this, "共有できません", Toast.LENGTH_SHORT).show();
            }
        }));
        resultBox.addView(body("ソースと一緒に、エクスプローラーの「アプリの作業領域」→ ai に置いてあります。"
                + (k == AiMake.Kind.APK ? "\nこの端末だけの鍵で署名しています。同じ名前で作り直すと、上書きで更新できます。" : ""),
                0xFF94A3B8, 12));
    }

    /** コマンドプロンプトの「実行ファイル」と同じ流れ (検査 → インストール・登録) へ渡す */
    private void open(File f) {
        Uri u = AiOutputProvider.uri(this, f);
        MainActivity.setPending(MainActivity.ACTION_OPEN_URI, u.toString(), null);
        startActivity(new Intent(this, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    private void installTools() {
        new AlertDialog.Builder(this)
                .setTitle("EXE を作る道具を入れる")
                .setMessage("amd64 の環境に mingw-w64 (Windows 用の gcc。約 230MB) を入れます。QEMU を通すので、"
                        + "数分〜十数分かかります。Wi-Fi での利用をおすすめします。")
                .setPositiveButton("入れる", (d, w) -> {
                    busy = true;
                    log.setLength(0);
                    new Thread(() -> {
                        try {
                            AiMake.installExeTools(getApplicationContext(), this::line);
                        } catch (Exception e) {
                            line("✖ " + e.getMessage());
                        }
                        ui.post(() -> {
                            busy = false;
                            select(kind);
                        });
                    }, "aimake-tools").start();
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }
}
