package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.List;

/**
 * 個別検査の画面。ファイルを 1 つ選ぶ (または ほかのアプリから「共有」で受け取る) と、
 * アプリにある検知の仕組みすべてで調べて、エンジンごとの結果とまとめの判定を出す。
 * ファイルは端末の外へ送らない。
 */
public class FileCheckActivity extends Activity {

    private static final int REQ_PICK = 1;
    /** 取り込める大きさの上限 */
    private static final long MAX_COPY = 1024L * 1024 * 1024;

    /** 調べたファイルの元 (検知したときに隔離・削除するため)。画面を作り直しても残す */
    private static volatile File sourceFile;
    private static volatile Uri sourceUri;
    private static volatile boolean copying;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private LinearLayout body;
    private boolean destroyed;
    private String shown = "";

    private final Runnable poll = new Runnable() {
        @Override
        public void run() {
            if (destroyed) return;
            String key = state();
            if (!key.equals(shown)) {
                shown = key;
                rebuild();
            }
            ui.postDelayed(this, 400);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setTitle("個別検査");
        ScrollView sv = new ScrollView(this);
        sv.setBackgroundColor(0xFF0F172A);
        body = new LinearLayout(this);
        body.setOrientation(LinearLayout.VERTICAL);
        int p = dp(12);
        body.setPadding(p, p, p, p);
        sv.addView(body);
        setContentView(sv);
        handleShare(getIntent());
        rebuild();
        ui.post(poll);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        handleShare(intent);
    }

    @Override
    protected void onDestroy() {
        destroyed = true;
        super.onDestroy();
    }

    /** ほかのアプリの「共有」から受け取ったファイル */
    private void handleShare(Intent in) {
        if (in == null || !Intent.ACTION_SEND.equals(in.getAction())) return;
        Uri u = in.getParcelableExtra(Intent.EXTRA_STREAM);
        if (u != null) startFromUri(u);
    }

    private int dp(float v) {
        return GameKeys.dp(this, v);
    }

    /** 画面を作り直すかどうかの目印 */
    private String state() {
        StringBuilder sb = new StringBuilder();
        sb.append(copying).append(FileCheck.running).append(FileCheck.sha256);
        for (FileCheck.Result r : FileCheck.results()) sb.append(r.done).append(r.state).append(r.level);
        return sb.toString();
    }

    // ------------------------------------------------------------------ 部品

    private LinearLayout card(String title) {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setPadding(dp(12), dp(10), dp(12), dp(12));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xFF1E293B);
        bg.setCornerRadius(dp(10));
        c.setBackground(bg);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(10);
        c.setLayoutParams(lp);
        if (title != null) {
            TextView t = text(title, 16, 0xFFFFFFFF);
            t.setTypeface(Typeface.DEFAULT_BOLD);
            c.addView(t);
        }
        body.addView(c);
        return c;
    }

    private TextView text(String s, float size, int color) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(size);
        t.setTextColor(color);
        t.setPadding(0, dp(2), 0, dp(2));
        return t;
    }

    private Button button(String label, int color, View.OnClickListener l) {
        Button b = GameKeys.button(this, label);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(color);
        bg.setCornerRadius(dp(8));
        b.setBackground(bg);
        b.setTextSize(14);
        b.setOnClickListener(l);
        return b;
    }

    private LinearLayout row() {
        LinearLayout r = new LinearLayout(this);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(0, dp(6), 0, 0);
        return r;
    }

    /** 色の付いた小さな札 (「検知あり レベル 3」など) */
    private TextView chip(String s, int color) {
        TextView t = text(s, 12, 0xFFFFFFFF);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setPadding(dp(8), dp(3), dp(8), dp(3));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(color);
        bg.setCornerRadius(dp(6));
        t.setBackground(bg);
        return t;
    }

    // ------------------------------------------------------------------ 画面

    private void rebuild() {
        body.removeAllViews();
        LinearLayout top = card("個別検査");
        top.addView(text("ファイルを 1 つ選ぶと、アプリにある検知の仕組み (エンジン) すべてで調べて、"
                + "エンジンごとに「検知あり (レベル 1〜5)」「安全」「検知不可」を出します。"
                + "調べるのは端末の中だけで、ファイルを外へ送りません。", 13, 0xFFCBD5E1));
        if (copying) {
            top.addView(text("ファイルを取り込んでいます…", 14, 0xFFFDE68A));
        } else if (FileCheck.running) {
            LinearLayout r = row();
            r.addView(button("中止", 0xFF7F1D1D, v -> FileCheck.stop()));
            top.addView(r);
        } else {
            LinearLayout r = row();
            r.addView(button("ファイルを選ぶ", 0xFF2563EB, v -> pick()));
            r.addView(button("場所を入力", 0xFF374151, v -> askPath()));
            top.addView(r);
            top.addView(text("ほかのアプリの「共有」から「個別検査」を選んでも調べられます。", 12, 0xFF94A3B8));
        }
        List<FileCheck.Result> rs = FileCheck.results();
        if (rs.isEmpty()) return;

        // まとめ
        FileCheck.Summary s = FileCheck.summarize(rs);
        LinearLayout sum = card(null);
        sum.addView(text(FileCheck.fileName, 15, 0xFFFFFFFF));
        if (!FileCheck.fileInfo.isEmpty()) sum.addView(text(FileCheck.fileInfo, 12, 0xFF94A3B8));
        if (!FileCheck.sha256.isEmpty()) {
            TextView h = text("SHA-256: " + FileCheck.sha256, 11, 0xFF94A3B8);
            h.setTextIsSelectable(true);
            sum.addView(h);
        }
        int done = 0;
        for (FileCheck.Result r : rs) if (r.done) done++;
        if (FileCheck.running) {
            sum.addView(text("調べています… (" + done + " / " + rs.size() + ")", 14, 0xFFFDE68A));
        }
        LinearLayout big = row();
        TextView verdict = chip(s.title(), s.color());
        verdict.setTextSize(17);
        big.addView(verdict);
        sum.addView(big);
        sum.addView(text(s.line(), 13, 0xFFCBD5E1));
        if (!FileCheck.running) {
            sum.addView(text(explain(s), 12, 0xFF94A3B8));
            if (s.state == FileCheck.State.DETECTED && (sourceFile != null || sourceUri != null)) {
                LinearLayout r = row();
                if (sourceFile != null) {
                    r.addView(button("隔離", 0xFF991B1B, v -> quarantine()));
                }
                r.addView(button("元のファイルを削除", 0xFF7F1D1D, v -> deleteSource()));
                sum.addView(r);
            }
        }

        // エンジンごと
        LinearLayout list = card("エンジンごとの結果");
        for (FileCheck.Result r : rs) {
            LinearLayout one = new LinearLayout(this);
            one.setOrientation(LinearLayout.VERTICAL);
            one.setPadding(0, dp(8), 0, dp(4));
            LinearLayout head = new LinearLayout(this);
            head.setOrientation(LinearLayout.HORIZONTAL);
            head.setGravity(Gravity.CENTER_VERTICAL);
            TextView name = text(r.engine, 14, 0xFFFFFFFF);
            name.setLayoutParams(new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            head.addView(name);
            if (!r.done) {
                head.addView(chip(FileCheck.running ? "調べています…" : "—", 0xFF334155));
            } else if (r.state == FileCheck.State.DETECTED) {
                head.addView(chip("検知あり " + FileCheck.levelLabel(r.level), FileCheck.levelColor(r.level)));
            } else if (r.state == FileCheck.State.SAFE) {
                head.addView(chip("安全", 0xFF166534));
            } else {
                head.addView(chip("検知不可", 0xFF475569));
            }
            one.addView(head);
            one.addView(text(r.about, 11, 0xFF64748B));
            if (r.done && !r.detail.isEmpty()) {
                TextView d = text(r.detail, 12, r.state == FileCheck.State.DETECTED ? 0xFFFCA5A5 : 0xFF94A3B8);
                d.setTextIsSelectable(true);
                one.addView(d);
            }
            list.addView(one);
        }
        LinearLayout help = card("判定の見方");
        help.addView(text("・検知あり レベル 1: 動作確認用の文字列や、権限が多めなど。ほぼ心配ない\n"
                + "・レベル 2: 望ましくないアプリ・中身を隠す作りなど。用途を確かめて\n"
                + "・レベル 3: 危険な操作の記述・名前の偽装など。知らないファイルなら開かない\n"
                + "・レベル 4: 危険な記述が複数・YARA ルールに一致・危険な構造\n"
                + "・レベル 5: ウイルスの定義に一致 (既知の脅威)\n"
                + "・安全: 調べられたエンジンのどれも検知しなかった (安全の保証ではありません)\n"
                + "・検知不可: そのエンジンの対象外か、定義・ルールが無いなどで調べられなかった\n"
                + "まとめの判定は、検知したエンジンの中でいちばん高いレベルです。", 12, 0xFFCBD5E1));
    }

    private static String explain(FileCheck.Summary s) {
        if (s.state == FileCheck.State.DETECTED) {
            if (s.level >= 5) return "既知の脅威と一致しました。開かずに隔離か削除をおすすめします。";
            if (s.level >= 3) return "危険な可能性があります。出どころが分からないなら開かないでください。";
            return "危険とは限りません。内容を見て、心当たりがあれば使ってかまいません。";
        }
        if (s.state == FileCheck.State.SAFE) return "検知はありませんでした。ただし、すべての脅威を見つけられるわけではありません。";
        return "このファイルの形に合うエンジンが無いか、定義がありません。セキュリティの「定義の更新」を試してください。";
    }

    // ------------------------------------------------------------------ 選ぶ・取り込む

    private void pick() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        try {
            startActivityForResult(i, REQ_PICK);
        } catch (RuntimeException e) {
            Toast.makeText(this, "ファイルを選ぶ画面を開けません", Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req == REQ_PICK && res == RESULT_OK && data != null && data.getData() != null) {
            startFromUri(data.getData());
        }
    }

    private void askPath() {
        final EditText e = new EditText(this);
        e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        e.setText(Environment.getExternalStorageDirectory().getAbsolutePath() + "/Download/");
        new AlertDialog.Builder(this)
                .setTitle("調べるファイルの場所")
                .setView(e)
                .setPositiveButton("調べる", (d, w) -> {
                    File f = new File(e.getText().toString().trim());
                    if (!f.isFile() || !f.canRead()) {
                        Toast.makeText(this, "ファイルを読めません: " + f, Toast.LENGTH_LONG).show();
                        return;
                    }
                    sourceFile = f;
                    sourceUri = null;
                    if (!FileCheck.start(this, f, f.getName(), false)) busy();
                    rebuild();
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private void busy() {
        Toast.makeText(this, "検査はすでに動いています", Toast.LENGTH_SHORT).show();
    }

    private void startFromUri(final Uri uri) {
        if (FileCheck.running || copying) {
            busy();
            return;
        }
        copying = true;
        final String name = displayName(uri);
        rebuild();
        new Thread(() -> {
            File dir = new File(getCacheDir(), "file-check-in");
            FileCheck.deleteTree(dir);
            dir.mkdirs();
            File out = new File(dir, MainActivity.safeName(name));
            String err = null;
            try (InputStream in = getContentResolver().openInputStream(uri);
                 OutputStream os = new FileOutputStream(out)) {
                if (in == null) throw new IOException("開けません");
                byte[] buf = new byte[65536];
                long n = 0;
                int r;
                while ((r = in.read(buf)) > 0) {
                    n += r;
                    if (n > MAX_COPY) throw new IOException("1GB より大きいファイルは調べられません");
                    os.write(buf, 0, r);
                }
            } catch (IOException | RuntimeException e) {
                err = e.getMessage() == null ? e.toString() : e.getMessage();
            }
            final String fe = err;
            ui.post(() -> {
                copying = false;
                if (fe != null) {
                    out.delete();
                    Toast.makeText(this, "取り込めませんでした: " + fe, Toast.LENGTH_LONG).show();
                } else {
                    sourceUri = uri;
                    sourceFile = null;
                    if (!FileCheck.start(this, out, name, true)) busy();
                }
                if (!destroyed) rebuild();
            });
        }, "file-check-copy").start();
    }

    private String displayName(Uri uri) {
        String name = null;
        try (Cursor c = getContentResolver().query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst() && !c.isNull(0)) name = c.getString(0);
        } catch (RuntimeException ignored) {
            // 名前を教えてくれない提供元もある
        }
        if (name == null) name = uri.getLastPathSegment();
        return name == null ? "file" : name;
    }

    // ------------------------------------------------------------------ 処置

    private String threatName() {
        for (FileCheck.Result r : FileCheck.results()) {
            if (r.state == FileCheck.State.DETECTED) return r.engine + ": " + r.detail.split("\n")[0];
        }
        return "個別検査で検知";
    }

    private void quarantine() {
        final File f = sourceFile;
        if (f == null) return;
        new AlertDialog.Builder(this)
                .setTitle("隔離")
                .setMessage(f.getAbsolutePath() + "\n\nを隔離場所へ移します (セキュリティの「隔離したもの」から復元できます)。")
                .setPositiveButton("隔離", (d, w) -> {
                    try {
                        AvScanner.quarantine(this, f, threatName());
                        sourceFile = null;
                        Toast.makeText(this, "隔離しました", Toast.LENGTH_SHORT).show();
                    } catch (IOException e) {
                        Toast.makeText(this, "隔離できませんでした: " + e.getMessage(), Toast.LENGTH_LONG).show();
                    }
                    rebuild();
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private void deleteSource() {
        final File f = sourceFile;
        final Uri u = sourceUri;
        new AlertDialog.Builder(this)
                .setTitle("元のファイルを削除")
                .setMessage(FileCheck.fileName + "\n\nを削除します。元に戻せません。")
                .setPositiveButton("削除", (d, w) -> {
                    boolean ok = false;
                    try {
                        if (f != null) ok = f.delete();
                        else if (u != null) ok = DocumentsContract.deleteDocument(getContentResolver(), u);
                    } catch (RuntimeException | java.io.FileNotFoundException e) {
                        ok = false;
                    }
                    if (ok) {
                        AvScanner.history(this, "削除", FileCheck.fileName, threatName());
                        sourceFile = null;
                        sourceUri = null;
                        Toast.makeText(this, "削除しました", Toast.LENGTH_SHORT).show();
                    } else {
                        Toast.makeText(this, "削除できませんでした (共有で受け取ったファイルは、元のアプリで消してください)",
                                Toast.LENGTH_LONG).show();
                    }
                    rebuild();
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }
}
