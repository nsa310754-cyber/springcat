package site.springcat.bionicrunner;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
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

/**
 * 標準アプリ「AI に作らせる」。APK・Belf・Gelf・EXE を選び、作りたいものを書いて AI への指示をコピーする。
 * AI が自分の環境でビルドして渡したファイルを選ぶと、ファイルを開いたときと同じ流れ (検査 → インストール・登録) へ渡す。
 * 書いた文は保存しない (この画面を閉じると消える)。
 */
public class AiMakeActivity extends Activity {

    private static final int REQ_OPEN = 1;

    private AiMake.Kind kind = AiMake.Kind.APK;
    private final Button[] kindButtons = new Button[AiMake.Kind.values().length];
    private TextView kindNote;
    private EditText nameField, wantField;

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

        col.addView(body("作りたいものを書いて、AI (ChatGPT・Claude・Gemini など、コードを実行できる AI) への指示をコピーします。"
                + "AI が自分の環境でビルドして、できあがったファイル (APK・実行ファイル) を渡してくれます。"
                + "AI はこのアプリに入っていないので、API キーは要りません。", 0xFFCBD5E1, 13));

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

        col.addView(heading("2. 名前と、作りたいもの"));
        nameField = field("名前 (例: メモ帳。ファイル名は英数字にします)", false);
        col.addView(nameField);
        wantField = field("作りたいもの (例: 買い物リスト。チェックを付けられて、閉じても残る)", true);
        col.addView(wantField);
        col.addView(button("指示をコピー", v -> copyPrompt()));
        col.addView(button("AI アプリへ送る", v -> sendPrompt()));
        col.addView(link("ほかの形 (シェルスクリプト・Python など) で作ってもらう指示をコピー", v -> copyOtherPrompt()));

        col.addView(heading("3. できたファイルを開く"));
        col.addView(body("AI から受け取ったファイルをダウンロードして、ここで選びます。AI のアプリの「共有」から "
                + "Bionic Runner へ送っても開けます。開く前に、ふだんのファイルと同じ検査をします。", 0xFF94A3B8, 12));
        Button open = button("できたファイルを選ぶ", v -> pickFile());
        open.setTextColor(0xFF86EFAC);
        col.addView(open);

        col.addView(heading("ほかのアプリから使う"));
        col.addView(body("ほかのアプリも、Bionic Runner に指示文を作らせることができます (aiprompt)。"
                + "使い方は 設定 → 作業領域へのアクセス の「アプリを作る人へ」。", 0xFF94A3B8, 12));
        select(AiMake.Kind.APK);
        handleShare(getIntent());
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        handleShare(intent);
    }

    /** AI のアプリの「共有」で送られてきたファイルを開く */
    @SuppressWarnings("deprecation")
    private void handleShare(Intent i) {
        if (i == null || !Intent.ACTION_SEND.equals(i.getAction())) return;
        Uri u = i.getParcelableExtra(Intent.EXTRA_STREAM);
        setIntent(new Intent(this, AiMakeActivity.class)); // 画面の作り直しで二重に開かない
        // このアプリ自身の窓口 (作業領域など) の URI は受け取らない (ほかのアプリに中を読ませないため)
        if (u == null || !"content".equals(u.getScheme())
                || (u.getAuthority() != null && u.getAuthority().startsWith(getPackageName()))) {
            Toast.makeText(this, "ファイルが送られてきませんでした", Toast.LENGTH_SHORT).show();
            return;
        }
        open(u);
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
            kindButtons[x.ordinal()].setBackground(bg(x == k ? 0xFF2563EB : 0xFF1F2937));
        }
        String what;
        switch (k) {
            case APK:
                what = "Android アプリ。AI に署名済みの APK を作ってもらい、インストールします。";
                break;
            case BELF:
                what = "Android 用の実行ファイル (aarch64・静的リンク)。コマンドプロンプト・デスクトップから動かせます。";
                break;
            case GELF:
                what = "Linux (glibc) 用の実行ファイル (aarch64)。同梱の glibc で動かします。";
                break;
            default:
                what = "Windows のプログラム (x86_64)。Wine で動かします。";
        }
        kindNote.setText(k.label + "\n" + what);
    }

    // ------------------------------------------------------------------ 指示

    private String prompt() {
        return AiMake.filePrompt(this, kind, nameField.getText().toString(), wantField.getText().toString());
    }

    private void copy(String text) {
        ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        cm.setPrimaryClip(ClipData.newPlainText("指示", text));
        Toast.makeText(this, "指示をコピーしました。AI に貼り付けてください", Toast.LENGTH_LONG).show();
    }

    private void copyPrompt() {
        copy(prompt());
    }

    private void sendPrompt() {
        Intent i = new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, prompt());
        try {
            startActivity(Intent.createChooser(i, "指示を送るアプリ"));
        } catch (RuntimeException e) {
            Toast.makeText(this, "送れるアプリがありません", Toast.LENGTH_LONG).show();
        }
    }

    /** 今までの「AI に作らせる」の指示 (シェルスクリプト・静的リンクの ELF など) */
    private void copyOtherPrompt() {
        RootCheck.Result r = RootCheck.last();
        long page;
        try {
            page = android.system.Os.sysconf(android.system.OsConstants._SC_PAGESIZE);
        } catch (RuntimeException e) {
            page = 4096;
        }
        copy(AiPrompt.build(wantField.getText().toString(), Build.SUPPORTED_ABIS[0], Build.MANUFACTURER + " " + Build.MODEL,
                Build.VERSION.RELEASE, Build.VERSION.SDK_INT, page, r != null && r.state == RootCheck.State.GRANTED));
    }

    // ------------------------------------------------------------------ 開く

    private void pickFile() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        try {
            startActivityForResult(i, REQ_OPEN);
        } catch (RuntimeException e) {
            Toast.makeText(this, "ファイルを選ぶ画面を開けません", Toast.LENGTH_SHORT).show();
        }
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req != REQ_OPEN || res != RESULT_OK || data == null || data.getData() == null) return;
        open(data.getData());
    }

    /** コマンドプロンプトの「実行ファイル」と同じ流れ (検査 → インストール・登録) へ渡す */
    private void open(Uri u) {
        MainActivity.setPending(MainActivity.ACTION_OPEN_URI, u.toString(), null);
        startActivity(new Intent(this, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }
}
