package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.OpenableColumns;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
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
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * 標準アプリ「AI に作らせる」。APK・Belf・Gelf・Self・Mach-O・EXE・FApp・HTML・拡張 HTML・MS-DOS などから選び、作りたいものを書いて AI への指示をコピーする。
 * AI が自分の環境でビルドして渡したファイルを選ぶ (か共有で受け取る) と、作業領域の ai/名前/received/ に写して
 * 形式を確かめ ({@link AiCheck})、APK はこの端末の鍵で署名し直してから、ファイルを開いたときと同じ流れ
 * (検査 → インストール・登録) へ渡す。頼んだものと違えば、AI に直してもらう指示を作る。
 * 書いた文は保存しない (この画面を閉じると消える)。
 */
public class AiMakeActivity extends Activity {

    private static final int REQ_OPEN = 1;
    private static final int REQ_SAVE = 2;
    /** 「保存する」で選んでいる途中のファイル (保存先を選ぶ画面から戻ったときに使う) */
    private File saving;
    /** 受け取るファイルの大きさの上限 */
    private static final long MAX_RECEIVE = 512L * 1024 * 1024;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private AiMake.Kind kind = AiMake.Kind.APK;
    /** 使う人が種類を選んだか (共有で開かれたばかりなら、頼んだ種類は分からない) */
    private boolean chosen;
    /** 「▼作りたい種類を選ぶ」のボタン (押すと一覧が開く) */
    private Button kindButton;
    private TextView kindNote, nameHint, toolsStatus;
    private EditText nameField, wantField, problemField;
    private LinearLayout examples, toolsBox;
    private boolean busy;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (savedInstanceState != null) {
            String sv = savedInstanceState.getString("saving");
            if (sv != null) saving = new File(sv);
        }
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
        // 種類は 1 つのボタンにまとめ、押すと一覧から選ぶ (横に並べると、増えたときに画面からはみ出すため)
        kindButton = button("▼作りたい種類を選ぶ", v -> chooseKind());
        kindButton.setGravity(android.view.Gravity.CENTER_VERTICAL | android.view.Gravity.START);
        kindButton.setPadding(dp(14), 0, dp(14), 0);
        kindButton.setBackground(bg(0xFF2563EB));
        col.addView(kindButton);
        kindNote = body("", 0xFF94A3B8, 12);
        col.addView(kindNote);

        col.addView(heading("2. 名前と、作りたいもの"));
        nameField = field("名前 (例: メモ帳)", false);
        col.addView(nameField);
        nameHint = body("", 0xFF6B7280, 11);
        col.addView(nameHint);
        wantField = field("作りたいもの (例: 買い物リスト。チェックを付けられて、閉じても残る)", true);
        col.addView(wantField);
        pseudoBox = new android.widget.CheckBox(this);
        pseudoBox.setText("擬似 root の使い方も AI に伝える (任意)");
        pseudoBox.setTextColor(0xFFE5E7EB);
        col.addView(pseudoBox);
        examples = new LinearLayout(this);
        col.addView(scroll(examples));
        col.addView(button("指示をコピー", v -> copy(prompt(null))));
        col.addView(button("AI アプリへ送る", v -> send(prompt(null))));
        col.addView(link("ほかの形 (シェルスクリプト・Python など) で作ってもらう指示をコピー", v -> copyOtherPrompt()));
        nameField.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int a, int b, int c) {
            }

            @Override
            public void onTextChanged(CharSequence s, int a, int b, int c) {
            }

            @Override
            public void afterTextChanged(Editable s) {
                updateNameHint();
            }
        });

        col.addView(heading("3. できたファイルを開く"));
        col.addView(body("AI から受け取ったファイルをダウンロードして、ここで選びます。AI のアプリの「共有」から "
                + "「Bionic Runner で開く (AI が作ったもの)」を選んでも開けます。開く前に、頼んだ形になっているか確かめ、"
                + "ふだんのファイルと同じ検査をします。APK は、この端末の鍵で署名し直してから入れます。", 0xFF94A3B8, 12));
        Button open = button("できたファイルを選ぶ", v -> pickFile());
        open.setTextColor(0xFF86EFAC);
        col.addView(open);
        Button saved = button("この端末で作った実行ファイルを保存する", v -> pickBuilt());
        saved.setTextColor(0xFF93C5FD);
        col.addView(saved);

        col.addView(heading("4. うまく動かないとき"));
        col.addView(body("起きたこと (エラーの文・おかしなところ) を書くと、AI に直して作り直してもらう指示を作ります。"
                + "同じ AI の会話に貼ると、話の続きとして直してくれます。", 0xFF94A3B8, 12));
        problemField = field("起きたこと (例: 開くとすぐ止まる / ボタンを押しても何も起きない)", true);
        col.addView(problemField);
        LinearLayout fix = new LinearLayout(this);
        fix.addView(small("直してもらう指示をコピー", v -> copyFixPrompt()));
        fix.addView(small("AI アプリへ送る", v -> {
            String p = fixPrompt();
            if (p != null) send(p);
        }));
        col.addView(scroll(fix));

        col.addView(heading("この端末の上で作る道具"));
        col.addView(body("AI がファイルではなくソースを渡してきたときや、ほかのアプリが aimake で作るときは、この端末の上でビルドします。"
                + "APK (1 枚の HTML)・Belf・Gelf はそのまま作れます。EXE には amd64 の環境と mingw-w64 が要ります。", 0xFF94A3B8, 12));
        toolsStatus = body("", 0xFFCBD5E1, 12);
        col.addView(toolsStatus);
        toolsBox = new LinearLayout(this);
        toolsBox.setOrientation(LinearLayout.VERTICAL);
        col.addView(toolsBox);

        col.addView(heading("ほかのアプリから使う"));
        col.addView(body("ほかのアプリも、Bionic Runner に指示文を作らせたり (aiprompt)、ソースを渡して作らせたり (aimake) できます。"
                + "使い方は 設定 → 作業領域へのアクセス の「アプリを作る人へ」。", 0xFF94A3B8, 12));

        select(AiMake.Kind.APK);
        updateTools();
        handleShare(getIntent());
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        handleShare(intent);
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

    private HorizontalScrollView scroll(View v) {
        HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.setHorizontalScrollBarEnabled(false);
        hs.addView(v);
        return hs;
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

    /** 作りたい種類の一覧を出して選ばせる */
    private void chooseKind() {
        AiMake.Kind[] all = AiMake.Kind.values();
        String[] labels = new String[all.length];
        for (int i = 0; i < all.length; i++) labels[i] = all[i].label;
        new android.app.AlertDialog.Builder(this)
                .setTitle("作りたい種類を選ぶ")
                .setSingleChoiceItems(labels, kind.ordinal(), (d, which) -> {
                    chosen = true;
                    select(all[which]);
                    d.dismiss();
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private void select(AiMake.Kind k) {
        kind = k;
        kindButton.setText(chosen ? "▼ " + k.label : "▼作りたい種類を選ぶ (いま: " + k.label + ")");
        RootCheck.Result rc = RootCheck.last();
        boolean root = rc != null && rc.state == RootCheck.State.GRANTED;
        String what;
        switch (k) {
            case APK:
                what = "Android アプリ。AI に APK を作ってもらい、この端末の鍵で署名し直してインストールします。";
                break;
            case BELF:
                what = "Android 用の実行ファイル。コマンドプロンプト・デスクトップから動かせます。"
                        + (root ? "" : "\nroot が無いので、AI には Android NDK で作ってもらいます "
                        + "(NDK を使えない AI なら、Gelf を選ぶと作ってもらいやすい)。");
                break;
            case GELF:
                what = "Linux (glibc) 用の実行ファイル。同梱の glibc で動かします (root は要りません)。"
                        + "AI は zig cc などで作りやすい形です。";
                break;
            case MACHO:
                what = "Mac (Apple シリコン・arm64) のコマンドのプログラム。この端末と CPU が同じなので、自作のローダーで本当に動かします "
                        + "(コマンドプロンプトで動きます)。AI には zig cc などで Mac 用にビルドしてもらいます (本物の Mac は要りません)。"
                        + (MachORun.available(this) ? "" : "\nこの端末は arm64 ではないので動かせません。");
                break;
            case SELF:
                what = "Bionic Runner 独自の CPU「splibic」の実行ファイル (.Self)。splibic は架空の CPU なので、AI には C のソースを"
                        + "書いてもらい、この端末の上で mkexe -t spr64 で作ります。コマンドプロンプトから動かせます。";
                break;
            case SELF32:
                what = "splibic の 32bit 版「SPR32」の実行ファイル (.Self32)。AI に C のソースを書いてもらい、この端末で作ります。"
                        + (AiMake.can32() ? "" : "\nこの端末は 32bit のプログラムを動かせないので、SPR32 は動きません (Self を選んでください)。");
                break;
            case HTML:
                what = "1 つの HTML のページ。ゲームモード (画面いっぱい) で開きます。<localbase> を使えば、"
                        + "近くの人とテザリングだけで対戦・協力できるものも頼めます (例の左の 2 つ)。";
                break;
            case BHTML:
                what = "拡張 HTML (.bhtml)。数が Infinity にならない (1e200 × 1e200 = 1e+400) ページです。"
                        + "クリッカー・放置ゲーム向け。ゲームモードで開きます。"
                        + (BigJs.enabled(this) ? "" : "\n追加機能の「プログラミング言語」で「拡張 HTML・JS・JSX」をオンにしてください。");
                break;
            case FAPP:
                what = "Mac に似せた、Bionic Runner 独自のアプリ (.fapp)。Mac 風の専用の画面 (メニューバー・窓・Dock) で動きます。"
                        + "中身は HTML と JavaScript です。";
                break;
            case SWIFT:
                what = "Swift で書いた FApp (.fapp)。AI が Swift を Android 用にビルドして、Mac の .app と同じく "
                        + "Contents/MacOS/ に入れます。Mac 風の画面の窓の中の文字端末 (ゲームモードと同じ) で動きます。"
                        + "AI が Swift の Android 用の道具 (Swift SDK for Android) を使える必要があります。";
                break;
            case DOS:
                what = "MS-DOS のプログラム (.com)。DOSBox で動かします (Linux の追加機能の「DOSBox」が要ります)。"
                        + "AI が作れないときは、アセンブリ (NASM) のソースをもらえば、この端末の Linux の環境で作れます。"
                        + "DOSBox は日本語を出せないので、画面の文字は英語になります。";
                break;
            default:
                what = "Windows のプログラム (x86_64)。Wine で動かします。";
        }
        kindNote.setText(k.label + "\n" + what);
        examples.removeAllViews();
        TextView ex = body("例:", 0xFF6B7280, 12);
        ex.setPadding(0, dp(6), dp(8), 0);
        examples.addView(ex);
        for (String[] e : AiMake.examples(k)) {
            examples.addView(small(e[0], v -> {
                nameField.setText(e[0]);
                wantField.setText(e[1]);
            }));
        }
        updateNameHint();
        if (pseudoBox != null) {
            boolean can = AiMake.pseudoNote(kind) != null;
            pseudoBox.setEnabled(can);
            if (!can) pseudoBox.setChecked(false);
            pseudoBox.setText(can ? "擬似 root の使い方も AI に伝える (任意)" : "擬似 root の使い方も AI に伝える (この種類では使えません)");
        }
    }

    private void updateNameHint() {
        String n = AiMake.safeName(nameField.getText().toString());
        String file = kind == AiMake.Kind.APK ? n + ".apk" : kind == AiMake.Kind.EXE ? n + ".exe"
                : kind == AiMake.Kind.DOS ? n + ".com"
                : kind == AiMake.Kind.SELF || kind == AiMake.Kind.SELF32 ? n + "." + kind.ext + "  (AI からは main.c をもらいます)"
                : kind == AiMake.Kind.MACHO ? n + "  (拡張子なし)"
                : kind == AiMake.Kind.HTML || kind == AiMake.Kind.BHTML ? n + "." + kind.ext
                : kind == AiMake.Kind.FAPP || kind == AiMake.Kind.SWIFT ? n + ".fapp" : n;
        nameHint.setText("ファイル名: " + file + (kind == AiMake.Kind.APK ? "  ・  パッケージ名: " + AiMake.packageName(n) : ""));
    }

    // ------------------------------------------------------------------ 指示

    private android.widget.CheckBox pseudoBox;

    private String prompt(String problem) {
        String p = AiMake.filePrompt(this, kind, nameField.getText().toString(), wantField.getText().toString(), problem);
        String note = pseudoBox != null && pseudoBox.isChecked() ? AiMake.pseudoNote(kind) : null;
        return note == null ? p : p.trim() + "\n\n" + note;
    }

    private void copy(String text) {
        ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        cm.setPrimaryClip(ClipData.newPlainText("指示", text));
        Toast.makeText(this, "指示をコピーしました。AI に貼り付けてください", Toast.LENGTH_LONG).show();
    }

    private void send(String text) {
        Intent i = new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, text);
        try {
            startActivity(Intent.createChooser(i, "指示を送るアプリ"));
        } catch (RuntimeException e) {
            Toast.makeText(this, "送れるアプリがありません", Toast.LENGTH_LONG).show();
        }
    }

    private String fixPrompt() {
        String p = problemField.getText().toString().trim();
        if (p.isEmpty()) {
            Toast.makeText(this, "起きたことを書いてください", Toast.LENGTH_SHORT).show();
            problemField.requestFocus();
            return null;
        }
        return prompt(p);
    }

    private void copyFixPrompt() {
        String p = fixPrompt();
        if (p != null) copy(p);
    }

    /** 今までの「AI に作らせる」の指示 (シェルスクリプト・静的リンクの ELF など) */
    private void copyOtherPrompt() {
        RootCheck.Result r = RootCheck.last();
        copy(AiPrompt.build(wantField.getText().toString(), Build.SUPPORTED_ABIS[0], Build.MANUFACTURER + " " + Build.MODEL,
                Build.VERSION.RELEASE, Build.VERSION.SDK_INT, MainActivity.pageSize(),
                r != null && r.state == RootCheck.State.GRANTED));
    }

    // ------------------------------------------------------------------ 受け取る

    private void pickFile() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        try {
            startActivityForResult(i, REQ_OPEN);
        } catch (RuntimeException e) {
            Toast.makeText(this, "ファイルを選ぶ画面を開けません", Toast.LENGTH_SHORT).show();
        }
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        if (saving != null) out.putString("saving", saving.getAbsolutePath());
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req == REQ_SAVE) {
            File f = saving;
            saving = null;
            if (res == RESULT_OK && data != null && data.getData() != null && f != null) writeTo(f, data.getData());
            return;
        }
        if (req != REQ_OPEN || res != RESULT_OK || data == null || data.getData() == null) return;
        receive(data.getData(), kind);
    }

    // ------------------------------------------------------------------ 作ったものを保存する

    /** できたファイルを、端末の好きな場所 (ダウンロードなど) へ写す。保存先は Android のファイルの画面で選ぶ */
    private void save(File f) {
        if (f == null || !f.isFile()) {
            Toast.makeText(this, "ファイルが見つかりません", Toast.LENGTH_SHORT).show();
            return;
        }
        saving = f;
        Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
                .setType("application/octet-stream").putExtra(Intent.EXTRA_TITLE, f.getName());
        try {
            startActivityForResult(i, REQ_SAVE);
        } catch (RuntimeException e) {
            saving = null;
            Toast.makeText(this, "保存先を選ぶ画面を開けません", Toast.LENGTH_SHORT).show();
        }
    }

    private void writeTo(File f, Uri u) {
        final android.content.Context app = getApplicationContext();
        final AlertDialog wait = new AlertDialog.Builder(this).setMessage("保存しています…").setCancelable(false).show();
        new Thread(() -> {
            String err = null;
            try (InputStream in = new java.io.FileInputStream(f);
                 OutputStream out = app.getContentResolver().openOutputStream(u, "wt")) {
                if (out == null) throw new IOException("保存先を開けません");
                byte[] buf = new byte[1 << 16];
                int n;
                while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            } catch (IOException | RuntimeException e) {
                err = e.getMessage() == null ? e.toString() : e.getMessage();
            }
            final String fe = err;
            ui.post(() -> {
                dismiss(wait);
                if (isFinishing()) return;
                Toast.makeText(this, fe == null ? f.getName() + " を保存しました" : "保存できませんでした: " + fe,
                        Toast.LENGTH_LONG).show();
            });
        }, "aimake-save").start();
    }

    /** ~/ai/ の中の、この端末で作った実行ファイル (新しい順) */
    private java.util.List<File> builtFiles() {
        java.util.List<File> out = new java.util.ArrayList<>();
        File[] dirs = AiMake.dir(this).listFiles();
        if (dirs == null) return out;
        java.util.Set<String> exts = new java.util.HashSet<>(java.util.Arrays.asList(
                "belf", "gelf", "self", "self32", "exe", "com", "apk", "fapp", "macho"));
        for (File d : dirs) {
            File[] fs = d.isDirectory() ? d.listFiles() : null;
            if (fs == null) continue;
            for (File f : fs) {
                String nm = f.getName(), e = nm.lastIndexOf('.') < 0 ? "" : nm.substring(nm.lastIndexOf('.') + 1);
                if (f.isFile() && exts.contains(e.toLowerCase(java.util.Locale.ROOT))) out.add(f);
            }
        }
        out.sort((a, b) -> Long.compare(b.lastModified(), a.lastModified()));
        return out;
    }

    private void pickBuilt() {
        java.util.List<File> fs = builtFiles();
        if (fs.isEmpty()) {
            Toast.makeText(this, "まだ、この端末で作った実行ファイルがありません", Toast.LENGTH_LONG).show();
            return;
        }
        String[] items = new String[fs.size()];
        for (int i = 0; i < items.length; i++) {
            File f = fs.get(i);
            items[i] = f.getParentFile().getName() + " / " + f.getName() + "  (" + size(f.length()) + "・"
                    + android.text.format.DateFormat.format("MM/dd HH:mm", f.lastModified()) + ")";
        }
        new AlertDialog.Builder(this).setTitle("保存するファイルを選ぶ")
                .setItems(items, (d, w) -> save(fs.get(w)))
                .setNegativeButton("やめる", null).show();
    }

    private static String size(long n) {
        return n >= 1048576 ? String.format(java.util.Locale.ROOT, "%.1f MB", n / 1048576.0)
                : String.format(java.util.Locale.ROOT, "%.1f KB", n / 1024.0);
    }

    /** 端末の上で作れたとき: 開く・保存するを選ぶ */
    private void built(File f, AiMake.Kind k) {
        new AlertDialog.Builder(this).setTitle("✅ できました")
                .setMessage(k.label + "\n\n~/ai/" + f.getParentFile().getName() + "/" + f.getName() + " (" + size(f.length()) + ")\n\n"
                        + "「保存する」で、ダウンロードなど好きな場所へ写せます。あとからでも、この画面の"
                        + "「この端末で作った実行ファイルを保存する」で保存できます。")
                .setPositiveButton("開く", (d, w) -> open(f))
                .setNeutralButton("保存する", (d, w) -> save(f))
                .setNegativeButton("閉じる", null).show();
    }

    /** AI のアプリの「共有」で送られてきたファイル */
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
        // 共有で開かれたばかりなら、何を頼んだかは分からない (形と CPU だけ確かめる)
        receive(u, chosen ? kind : null);
    }

    /**
     * 受け取ったファイルを作業領域の ai/名前/received/ に写して確かめ、よければ開く。
     * すぐに写すので、共有元の読む許可がこの画面と一緒に切れても困らない
     */
    private void receive(Uri u, AiMake.Kind expected) {
        if (busy) {
            Toast.makeText(this, "いま前のファイルを確かめています", Toast.LENGTH_SHORT).show();
            return;
        }
        busy = true;
        final String typed = nameField.getText().toString();
        final AlertDialog wait = new AlertDialog.Builder(this).setMessage("受け取ったファイルを確かめています…")
                .setCancelable(false).show();
        final android.content.Context app = getApplicationContext();
        new Thread(() -> {
            File saved = null;
            AiCheck.Result r = null;
            String err = null;
            // 名前が書いてなければ、受け取ったファイルの名前を使う
            String name = typed;
            try {
                String display = displayName(u);
                if (typed.trim().isEmpty()) name = stripExt(fileName(display));
                File dir = AiMake.receivedDir(app, name);
                if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("フォルダを作れません: " + dir);
                saved = new File(dir, fileName(display));
                copyTo(u, saved);
                RootCheck.Result rc = RootCheck.last();
                r = AiCheck.inspect(saved, expected, Build.SUPPORTED_ABIS, MainActivity.pageSize(),
                        rc != null && rc.state == RootCheck.State.GRANTED);
                if (r.type == AiCheck.Type.APK) {
                    AiCheck.apkManifest(app, saved, r, typed.trim().isEmpty() ? null : AiMake.packageName(AiMake.safeName(typed)));
                }
            } catch (Exception e) {
                err = e.getMessage() == null ? e.toString() : e.getMessage();
            }
            final File f = saved;
            final AiCheck.Result fr = r;
            final String fe = err;
            final String n = name;
            ui.post(() -> {
                busy = false;
                dismiss(wait);
                if (isFinishing()) return;
                if (fe != null) {
                    new AlertDialog.Builder(this).setTitle("受け取れませんでした").setMessage(fe)
                            .setPositiveButton("閉じる", null).show();
                } else if (fr.ok()) {
                    Toast.makeText(this, "確かめました: " + fr.what, Toast.LENGTH_SHORT).show();
                    proceed(f, fr, n);
                } else {
                    showProblems(f, fr, n, expected);
                }
            });
        }, "aimake-receive").start();
    }

    /** 頼んだものと違う・動かないところがあったとき */
    private void showProblems(File f, AiCheck.Result r, String name, AiMake.Kind expected) {
        AlertDialog.Builder b = new AlertDialog.Builder(this)
                .setTitle("⚠ 確かめてください")
                .setMessage(r.report() + (r.source() ? "\n\nソースなので、この端末の上で作ることもできます。" : ""))
                .setNeutralButton("直してもらう指示をコピー", (d, w) -> {
                    if (expected != null && expected != kind) select(expected);
                    else if (expected == null && r.kind != null) select(r.kind);
                    problemField.setText(r.problemText());
                    copy(prompt(r.problemText()));
                })
                .setNegativeButton("やめる", null);
        if (r.source() && expected != AiMake.Kind.MACHO) {
            b.setPositiveButton("この端末で作る", (d, w) -> buildFromSource(r, name, expected));
        } else if (r.kind != null || r.type == AiCheck.Type.ZIP || r.type == AiCheck.Type.SCRIPT || r.type == AiCheck.Type.MACHO) {
            b.setPositiveButton("それでも開く", (d, w) -> proceed(f, r, name));
        }
        b.show();
    }

    /** 開く。APK はこの端末の鍵で署名し直してから */
    private void proceed(File f, AiCheck.Result r, String name) {
        if (r.source() && r.kind != null && r.kind.sourceOnly()) {
            // Self は端末の上でビルド、HTML・拡張 HTML は名前を付けて置いてからゲームモードで開く
            buildFromSource(r, name, r.kind);
            return;
        }
        if (r.type == AiCheck.Type.DOS && !f.getName().toLowerCase(java.util.Locale.ROOT).matches(".*\\.(com|exe)")) {
            // DOSBox で動かすのは名前で決まるので、.com を付ける
            File named = new File(f.getParentFile(), AiMake.safeName(name) + (r.what.contains(".exe") ? ".exe" : ".com"));
            open(f.renameTo(named) ? named : f);
            return;
        }
        if (r.type != AiCheck.Type.APK) {
            open(f);
            return;
        }
        final android.content.Context app = getApplicationContext();
        final File out = new File(new File(AiMake.dir(app), AiMake.safeName(name)), AiMake.safeName(name) + ".apk");
        final AlertDialog wait = new AlertDialog.Builder(this).setMessage("この端末の鍵で署名し直しています…")
                .setCancelable(false).show();
        new Thread(() -> {
            String err = null;
            try {
                AiMake.resign(f, out);
            } catch (Exception e) {
                err = e.getMessage() == null ? e.toString() : e.getMessage();
            }
            final String fe = err;
            ui.post(() -> {
                dismiss(wait);
                if (isFinishing()) return;
                if (fe == null) {
                    open(out);
                } else {
                    new AlertDialog.Builder(this).setTitle("署名し直せませんでした")
                            .setMessage(fe + "\n\n受け取ったままの APK を開きますか? (署名が無い・古い形だけなら、インストールに失敗します)")
                            .setPositiveButton("そのまま開く", (d, w) -> open(f))
                            .setNegativeButton("やめる", null).show();
                }
            });
        }, "aimake-resign").start();
    }

    /** HTML・拡張 HTML のページを、ゲームモード (画面いっぱい) で開く */
    private void openPage(File f) {
        startActivity(new Intent(this, WebGameActivity.class)
                .putExtra(WebGameActivity.EXTRA_FILE, f.getAbsolutePath())
                .putExtra(WebGameActivity.EXTRA_ORIGIN, f.getAbsolutePath()));
        Toast.makeText(this, "~/ai/" + f.getParentFile().getName() + "/" + f.getName() + " に置きました。エクスプローラーからも開けます",
                Toast.LENGTH_LONG).show();
    }

    /** コマンドプロンプトの「実行ファイル」と同じ流れ (検査 → インストール・登録) へ渡す */
    private void open(File f) {
        Uri u = AiOutputProvider.uri(this, f);
        MainActivity.setPending(MainActivity.ACTION_OPEN_URI, u.toString(), null);
        startActivity(new Intent(this, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    // ------------------------------------------------------------------ ソースから作る (AI がファイルを作れなかったとき)

    private void buildFromSource(AiCheck.Result r, String name, AiMake.Kind expected) {
        final AiMake.Kind k = r.type == AiCheck.Type.HTML
                ? (expected == AiMake.Kind.FAPP || expected == AiMake.Kind.SWIFT ? AiMake.Kind.FAPP
                : expected == AiMake.Kind.HTML || expected == AiMake.Kind.BHTML ? expected : AiMake.Kind.APK)
                : r.type == AiCheck.Type.C_SOURCE && (expected == AiMake.Kind.SELF || expected == AiMake.Kind.SELF32
                || expected == AiMake.Kind.MACHO) ? expected
                : r.type == AiCheck.Type.ASM_SOURCE ? AiMake.Kind.DOS
                : expected == AiMake.Kind.GELF || expected == AiMake.Kind.EXE ? expected : AiMake.Kind.BELF;
        String why = AiMake.unavailable(this, k);
        if (why != null) {
            new AlertDialog.Builder(this).setTitle("この端末では作れません").setMessage(why)
                    .setPositiveButton("閉じる", null).show();
            return;
        }
        final String label = nameField.getText().toString().trim();
        LogDialog log = new LogDialog(k.label + " を作っています…");
        final android.content.Context app = getApplicationContext();
        new Thread(() -> {
            File out = null;
            String err = null;
            try {
                out = r.text == null && r.sourceFile != null
                        ? AiMake.makeFromFile(app, k, name, r.sourceFile, log::line) // 大きな C のソース (ファイルのまま)
                        : AiMake.make(app, k, name, label.isEmpty() ? null : label, r.text, log::line);
            } catch (Exception e) {
                err = e.getMessage() == null ? e.toString() : e.getMessage();
            }
            final File fo = out;
            final String fe = err;
            ui.post(() -> {
                log.dismiss();
                if (isFinishing()) return;
                if (fe == null) {
                    if (k == AiMake.Kind.HTML || k == AiMake.Kind.BHTML) openPage(fo);
                    else built(fo, k);
                    return;
                }
                String tail = log.tail(3000);
                new AlertDialog.Builder(this).setTitle("作れませんでした")
                        .setMessage(fe + (tail.isEmpty() ? "" : "\n\n" + tail))
                        .setNeutralButton("直してもらう指示をコピー", (d, w) -> {
                            String p = "この端末の上でビルドしたら、エラーになりました:\n" + fe + (tail.isEmpty() ? "" : "\n" + tail);
                            if (kind != k) select(k);
                            problemField.setText(p);
                            copy(prompt(p));
                        })
                        .setPositiveButton("閉じる", null).show();
            });
        }, "aimake-build").start();
    }

    // ------------------------------------------------------------------ EXE を作る道具

    private void updateTools() {
        toolsBox.removeAllViews();
        if (AiMake.tccWin64(this)) {
            // スマホの上で直接作れる (QEMU・mingw-w64 は要らない)。mingw-w64 は、TCC で作れないときの予備
            toolsStatus.setText("EXE: ✅ スマホの上の TCC で作れます (QEMU も追加の道具も要りません)"
                    + (AiMake.exeToolsReady(this) ? "。TCC で作れないときは mingw-w64 で作り直します" : ""));
            return;
        }
        if (!Amd64.ready(this)) {
            toolsStatus.setText("EXE: amd64 の環境がありません (設定 → 追加機能 → Linux の「amd64 (x86_64)」を入れると使えます)");
        } else if (AiMake.exeToolsReady(this)) {
            toolsStatus.setText("EXE: ✅ mingw-w64 が入っています");
        } else {
            toolsStatus.setText("EXE: mingw-w64 が入っていません");
            toolsBox.addView(button("EXE を作る道具 (mingw-w64・約 230MB) を入れる", v -> installTools()));
        }
    }

    private void installTools() {
        new AlertDialog.Builder(this)
                .setTitle("EXE を作る道具を入れる")
                .setMessage("amd64 の環境に mingw-w64 (Windows 用の gcc。約 230MB) を入れます。QEMU を通すので、"
                        + "数分〜十数分かかります。Wi-Fi での利用をおすすめします。")
                .setPositiveButton("入れる", (d, w) -> {
                    LogDialog log = new LogDialog("EXE を作る道具を入れています…");
                    final android.content.Context app = getApplicationContext();
                    new Thread(() -> {
                        String err = null;
                        try {
                            AiMake.installExeTools(app, log::line);
                        } catch (Exception e) {
                            err = e.getMessage() == null ? e.toString() : e.getMessage();
                        }
                        final String fe = err;
                        ui.post(() -> {
                            log.dismiss();
                            if (isFinishing()) return;
                            updateTools();
                            Toast.makeText(this, fe == null ? "入れました" : "入れられませんでした: " + fe, Toast.LENGTH_LONG).show();
                        });
                    }, "aimake-tools").start();
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }

    /** 進み具合の記録を出す画面 (閉じられない。終わったら dismiss) */
    private final class LogDialog {
        private final StringBuilder text = new StringBuilder();
        private final TextView view;
        private final ScrollView scroll;
        private final AlertDialog dialog;

        LogDialog(String title) {
            view = body("", 0xFFE5E7EB, 11);
            view.setTypeface(Typeface.MONOSPACE);
            scroll = new ScrollView(AiMakeActivity.this);
            scroll.setPadding(dp(16), dp(8), dp(16), dp(8));
            scroll.addView(view);
            dialog = new AlertDialog.Builder(AiMakeActivity.this).setTitle(title).setView(scroll).setCancelable(false).show();
        }

        void line(String s) {
            ui.post(() -> {
                text.append(s).append('\n');
                if (text.length() > 20000) text.delete(0, text.length() - 20000);
                view.setText(text);
                scroll.post(() -> scroll.fullScroll(View.FOCUS_DOWN));
            });
        }

        String tail(int max) {
            String t = text.toString().trim();
            return t.length() > max ? "…" + t.substring(t.length() - max) : t;
        }

        void dismiss() {
            AiMakeActivity.dismiss(dialog);
        }
    }

    // ------------------------------------------------------------------ 小さな道具

    private static void dismiss(AlertDialog d) {
        try {
            if (d.isShowing()) d.dismiss();
        } catch (RuntimeException ignored) {
            // 画面がもう無い
        }
    }

    private String displayName(Uri u) {
        try (Cursor c = getContentResolver().query(u, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst() && !c.isNull(0)) return c.getString(0);
        } catch (RuntimeException ignored) {
            // 名前が分からない
        }
        String last = u.getLastPathSegment();
        return last == null ? "received" : last.substring(last.lastIndexOf('/') + 1);
    }

    /** 保存に使えるファイル名 (区切りや制御文字を除き、隠しファイルにしない) */
    static String fileName(String display) {
        String s = display == null ? "" : display.replaceAll("[/\\\\:*?\"<>|\\p{Cntrl}]", "_").trim();
        while (s.contains("..")) s = s.replace("..", "."); // 「..」を含む名前は AiOutputProvider が開かない
        while (s.startsWith(".")) s = s.substring(1);
        if (s.length() > 100) s = s.substring(s.length() - 100);
        return s.isEmpty() ? "received" : s;
    }

    private static String stripExt(String name) {
        String n = name == null ? "" : name;
        int dot = n.lastIndexOf('.');
        return dot > 0 ? n.substring(0, dot) : n;
    }

    private void copyTo(Uri u, File out) throws IOException {
        File tmp = new File(out.getParentFile(), out.getName() + ".part");
        try (InputStream in = getContentResolver().openInputStream(u); OutputStream os = new FileOutputStream(tmp)) {
            if (in == null) throw new IOException("開けませんでした");
            byte[] buf = new byte[65536];
            long total = 0;
            int n;
            while ((n = in.read(buf)) > 0) {
                total += n;
                if (total > MAX_RECEIVE) throw new IOException("大きすぎます (" + MAX_RECEIVE / 1024 / 1024 + "MB まで)");
                os.write(buf, 0, n);
            }
        } catch (IOException | RuntimeException e) {
            tmp.delete();
            throw e instanceof IOException ? (IOException) e : new IOException(e.getMessage(), e);
        }
        if (out.exists() && !out.delete()) throw new IOException("前のファイルを消せません: " + out.getName());
        if (!tmp.renameTo(out)) throw new IOException("保存できませんでした: " + out.getName());
    }
}
