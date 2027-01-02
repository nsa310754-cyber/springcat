package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ContentResolver;
import android.content.Intent;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Set;

/**
 * ソースコードの復元 (逆コンパイル): ファイルを選び、保存先のフォルダを選んで、ソースコードの形を作る。
 *
 * ファイルは Linux 環境の中 (/root/decompile) に写して、追加機能で入れた道具 (jadx・ILSpy・radare2) で
 * 復元し、できたものを選んだフォルダへ写す。ファイルは端末の外へは送らない。
 */
public class DecompileActivity extends Activity {

    private static final int REQ_FILE = 1;
    private static final int REQ_DIR = 2;
    private static final String PREFS = "decompile";
    private static final String KEY_DIR = "dir";

    private final Handler ui = new Handler(Looper.getMainLooper());
    private TextView fileLabel, dirLabel, log;
    private ScrollView logScroll;
    private Button startButton, cancelButton;
    /** 選んだファイル (アプリのキャッシュに写したもの) と、元の名前 */
    private File picked;
    private String pickedName;
    private Decompilers.Kind kind;
    private volatile Process running;
    private volatile boolean cancelled;
    private boolean destroyed;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setTitle("ソースコードの復元");
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setBackgroundColor(0xFF0F172A);
        col.setPadding(dp(12), dp(12), dp(12), dp(12));

        TextView head = new TextView(this);
        head.setText("ソースコードの復元");
        head.setTextColor(0xFFFFFFFF);
        head.setTextSize(20);
        head.setTypeface(Typeface.DEFAULT_BOLD);
        col.addView(head);

        TextView about = new TextView(this);
        about.setText("実行の形のファイルから、読めるソースコードの形を作ります (逆コンパイル)。\n"
                + "・APK・dex・jar・class → Java (jadx)\n"
                + "・.NET の exe・dll (C# などで作ったもの) → C# (ILSpy)\n"
                + "・ネイティブの exe・ELF・.so (C・C++ などで作ったもの) → C に近い形 (radare2)\n"
                + "元のソースそのものは戻りません。コメントや変数の名前は消えていて、ネイティブのものは C に近い"
                + "読み物 (そのままではコンパイルできない) になります。C# にできるのは .NET で作ったものだけです。\n"
                + "他の人のソフトの解析は、利用規約で禁止されていることがあります。自分で作ったものや、"
                + "許可のあるものに使ってください。ファイルは端末の外へは送りません。");
        about.setTextColor(0xFFCBD5E1);
        about.setTextSize(13);
        about.setPadding(0, dp(6), 0, dp(10));
        col.addView(about);

        Button pickFile = button("① ファイルを選ぶ", 0xFF2563EB);
        pickFile.setOnClickListener(v -> startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), REQ_FILE));
        col.addView(pickFile, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(48)));
        fileLabel = label("ファイル: (まだ選んでいません)");
        col.addView(fileLabel);

        Button pickDir = button("② ソースコードの保存先を選ぶ", 0xFF2563EB);
        pickDir.setOnClickListener(v -> startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
                .addFlags(Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                        | Intent.FLAG_GRANT_READ_URI_PERMISSION), REQ_DIR));
        col.addView(pickDir, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(48)));
        dirLabel = label("");
        col.addView(dirLabel);
        showDir();

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        startButton = button("③ 復元を始める", 0xFF16A34A);
        startButton.setOnClickListener(v -> start());
        cancelButton = button("中止", 0xFF991B1B);
        cancelButton.setEnabled(false);
        cancelButton.setOnClickListener(v -> cancel());
        row.addView(startButton, new LinearLayout.LayoutParams(0, dp(48), 2f));
        row.addView(cancelButton, new LinearLayout.LayoutParams(0, dp(48), 1f));
        col.addView(row);

        log = new TextView(this);
        log.setTextColor(0xFFE5E7EB);
        log.setTypeface(Typeface.MONOSPACE);
        log.setTextSize(11);
        log.setTextIsSelectable(true);
        logScroll = new ScrollView(this);
        logScroll.setBackgroundColor(0xFF020617);
        logScroll.addView(log);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        lp.topMargin = dp(8);
        col.addView(logScroll, lp);
        setContentView(col);
    }

    // ------------------------------------------------------------------ 選ぶ

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (resultCode != RESULT_OK || data == null || data.getData() == null) return;
        final Uri uri = data.getData();
        if (requestCode == REQ_DIR) {
            try {
                getContentResolver().takePersistableUriPermission(uri,
                        Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
            } catch (SecurityException ignored) {
                // 覚えられなくても、今回は使える
            }
            prefs().edit().putString(KEY_DIR, uri.toString()).apply();
            showDir();
            return;
        }
        if (requestCode == REQ_FILE) {
            final String name = displayName(uri);
            fileLabel.setText("ファイル: " + name + " (読み込み中…)");
            new Thread(() -> {
                File dir = new File(getCacheDir(), "decompile");
                File dst = new File(dir, "input");
                String err = null;
                Decompilers.Kind k = null;
                try {
                    if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("作業の場所を作れません");
                    try (InputStream in = getContentResolver().openInputStream(uri);
                         OutputStream out = new FileOutputStream(dst)) {
                        if (in == null) throw new IOException("開けません");
                        copy(in, out);
                    }
                    k = Decompilers.kind(dst, name);
                } catch (IOException | SecurityException e) {
                    err = e.getMessage();
                }
                final String e2 = err;
                final Decompilers.Kind k2 = k;
                ui.post(() -> {
                    if (destroyed) return;
                    if (e2 != null) {
                        fileLabel.setText("ファイル: 読み込めませんでした (" + e2 + ")");
                        picked = null;
                        return;
                    }
                    picked = dst;
                    pickedName = name;
                    kind = k2;
                    fileLabel.setText("ファイル: " + name + "\n" + (k2 == null
                            ? "→ この形のファイルは復元できません (APK・dex・jar・class・exe・dll・ELF・.so に対応)"
                            : "→ " + k2.input + " なので、" + k2.output + " にします"));
                });
            }, "decompile-pick").start();
        }
    }

    private void showDir() {
        Uri d = savedDir();
        dirLabel.setText("保存先: " + (d == null ? "(まだ選んでいません)" : readableTree(d)));
    }

    private Uri savedDir() {
        String s = prefs().getString(KEY_DIR, null);
        if (s == null) return null;
        Uri u = Uri.parse(s);
        // 許可が切れていたら (フォルダを消したなど)、選び直してもらう
        for (android.content.UriPermission p : getContentResolver().getPersistedUriPermissions()) {
            if (p.getUri().equals(u) && p.isWritePermission()) return u;
        }
        return null;
    }

    private static String readableTree(Uri tree) {
        String id = DocumentsContract.getTreeDocumentId(tree);
        if (id.startsWith("primary:")) return "内部ストレージ/" + id.substring(8);
        return id;
    }

    // ------------------------------------------------------------------ 復元

    private void start() {
        if (running != null) return;
        if (picked == null || kind == null) {
            toast(picked == null ? "先に「① ファイルを選ぶ」で選んでください" : "このファイルは復元できない形です");
            return;
        }
        final Uri dir = savedDir();
        if (dir == null) {
            toast("先に「② ソースコードの保存先を選ぶ」で、保存するフォルダを選んでください");
            return;
        }
        if (!Linux.ready(this)) {
            needAddon("Linux 環境がまだありません。Linux の追加機能の画面で、先に「" + addonTitle(kind) + "」を入れてください。");
            return;
        }
        Set<String> pkgs = LinuxAddons.installedPackages(this);
        for (LinuxAddons.Addon a : LinuxAddons.ALL) {
            if (a.id.equals(kind.addon) && !LinuxAddons.installed(a, pkgs)) {
                needAddon("この復元には、Linux の追加機能の「" + a.title + "」(約 " + a.megabytes
                        + "MB) が要ります。入れてから、もう一度「③ 復元を始める」を押してください。");
                return;
            }
        }
        final Decompilers.Kind k = kind;
        final String name = pickedName;
        final File src = picked;
        log.setText("");
        cancelled = false;
        startButton.setEnabled(false);
        cancelButton.setEnabled(true);
        // 大きいファイルは時間がかかるので、裏に回っても止められないよう常駐する
        KeepAliveService.ensureStarted(getApplicationContext());
        new Thread(() -> run(k, src, name, dir), "decompile").start();
    }

    private void run(Decompilers.Kind k, File src, String name, Uri tree) {
        File root = Linux.rootfs(this);
        // メモリの実行を禁じた端末でも Java (jadx) が動くよう、補助ライブラリと java の包みを用意する
        JvmWrap.ensure(this, root);
        File work = new File(root, "root/decompile");
        String stamp = String.valueOf(System.currentTimeMillis());
        String safe = ExtraRunners.safeFileName(name);
        String base = safe.contains(".") ? safe.substring(0, safe.lastIndexOf('.')) : safe;
        if (base.isEmpty()) base = "program";
        File inDir = new File(work, "in-" + stamp), outDir = new File(work, "out-" + stamp);
        boolean ok = false;
        try {
            if (!inDir.mkdirs()) throw new IOException("作業の場所を作れません");
            File in = new File(inDir, safe);
            try (InputStream i = new FileInputStream(src); OutputStream o = new FileOutputStream(in)) {
                copy(i, o);
            }
            line(">>> " + name + " を復元します (" + k.output + ")");
            String inside = Decompilers.command(k, "/root/decompile/in-" + stamp + "/" + safe,
                    "/root/decompile/out-" + stamp, base);
            File rc = MainActivity.writeShellRc(this);
            String script = MainActivity.shellEnv(this) + "; "
                    + (rc == null ? "" : ". " + MainActivity.sq(rc.getAbsolutePath()) + "; ")
                    + "echo $$ > " + MainActivity.sq(new File(getCacheDir(), "decompile/pid").getAbsolutePath()) + "; "
                    + "linux sh -c " + MainActivity.sq(inside);
            Process p = new ProcessBuilder("/system/bin/sh", "-c", script).redirectErrorStream(true).start();
            running = p;
            p.getOutputStream().close();
            byte[] buf = new byte[8192];
            boolean pax = false;
            try (InputStream out = p.getInputStream()) {
                int n;
                StringBuilder pending = new StringBuilder();
                while ((n = out.read(buf)) > 0) {
                    String got = new String(buf, 0, n, StandardCharsets.UTF_8);
                    if (got.contains("grsecurity/PaX")) pax = true;
                    pending.append(got);
                    int nl = pending.lastIndexOf("\n");
                    if (nl >= 0) {
                        line(pending.substring(0, nl));
                        pending.delete(0, nl + 1);
                    }
                }
                if (pending.length() > 0) line(pending.toString());
            }
            int code = p.waitFor();
            if (cancelled) {
                line(">>> 中止しました");
            } else if (!hasFiles(outDir)) {
                line(">>> 復元できませんでした (終了コード " + code + ")。上の表示に原因が出ています");
                if (pax) {
                    line(">>> この端末は、アプリがメモリを実行できる形にすることを禁じています。補助ライブラリでも"
                            + "回避できませんでした" + (new File(getApplicationInfo().nativeLibraryDir, "libbrwx.so").isFile()
                            ? "" : " (補助ライブラリは 64bit の端末だけです)")
                            + "。GrapheneOS などでは、このアプリの設定の「メモリ内の動的なコードの読み込み」を許可すると動きます");
                }
            } else {
                if (code != 0) line(">>> 一部に失敗したところがあります (終了コード " + code + ")。できたところまで保存します");
                line(">>> 保存先へ写しています…");
                int[] count = {0};
                Uri parent = DocumentsContract.buildDocumentUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree));
                Uri top = DocumentsContract.createDocument(getContentResolver(), parent,
                        DocumentsContract.Document.MIME_TYPE_DIR, base + "_source");
                if (top == null) throw new IOException("保存先にフォルダを作れません");
                copyTree(outDir, top, count);
                line(">>> 完了しました: " + readableTree(tree) + "/" + base + "_source (" + count[0] + " 個のファイル)");
                if (k == Decompilers.Kind.NATIVE) {
                    line(">>> " + base + ".c は、元のソースではなく「C に近い形の読み物」です。そのままでは実行ファイルにできません。"
                            + "実行ファイルにするには、「AI に作らせる」で形 (Self・Belf など) を選び、この .c を AI に渡して、"
                            + "「同じ動きをする、コンパイルできる C のソースに書き直して」と頼んでください (この .c を開くと、"
                            + "頼む指示を作れます)");
                }
                ok = true;
            }
        } catch (IOException | SecurityException | IllegalArgumentException e) {
            line(">>> 失敗しました: " + e.getMessage());
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        } finally {
            running = null;
            deleteTree(inDir);
            deleteTree(outDir);
            final boolean done = ok;
            ui.post(() -> {
                KeepAliveService.stop(getApplicationContext());
                if (destroyed) return;
                startButton.setEnabled(true);
                cancelButton.setEnabled(false);
                if (done) toast("ソースコードを保存しました");
            });
        }
    }

    private void cancel() {
        Process p = running;
        if (p == null) return;
        cancelled = true;
        // シェルの子 (proot と、その中の道具) まで止める
        new Thread(() -> {
            try {
                String s = new String(readSmall(new File(getCacheDir(), "decompile/pid")), StandardCharsets.UTF_8).trim();
                killTree(Integer.parseInt(s));
            } catch (IOException | NumberFormatException ignored) {
                // 番号が分からない
            }
            p.destroy();
        }, "decompile-cancel").start();
    }

    /** そのプロセスと子孫を止める (このアプリの権限のものだけ) */
    private static void killTree(int pid) {
        java.util.List<Integer> all = new java.util.ArrayList<>();
        all.add(pid);
        File[] procs = new File("/proc").listFiles();
        boolean grew = true;
        while (grew && procs != null) {
            grew = false;
            for (File f : procs) {
                int c;
                try {
                    c = Integer.parseInt(f.getName());
                } catch (NumberFormatException e) {
                    continue;
                }
                if (all.contains(c)) continue;
                try {
                    String st = new String(readSmall(new File(f, "stat")), StandardCharsets.UTF_8);
                    String[] parts = st.substring(st.lastIndexOf(')') + 2).split(" ");
                    if (all.contains(Integer.parseInt(parts[1]))) {
                        all.add(c);
                        grew = true;
                    }
                } catch (IOException | RuntimeException ignored) {
                    // もう無い
                }
            }
        }
        for (int p : all) {
            try {
                android.system.Os.kill(p, android.system.OsConstants.SIGKILL);
            } catch (android.system.ErrnoException ignored) {
                // もう終わっている
            }
        }
    }

    private void copyTree(File dir, Uri target, int[] count) throws IOException {
        File[] list = dir.listFiles();
        if (list == null) return;
        ContentResolver cr = getContentResolver();
        for (File f : list) {
            if (f.isDirectory()) {
                Uri sub = DocumentsContract.createDocument(cr, target, DocumentsContract.Document.MIME_TYPE_DIR, f.getName());
                if (sub == null) throw new IOException("フォルダを作れません: " + f.getName());
                copyTree(f, sub, count);
            } else if (f.isFile()) {
                // 名前に拡張子を足されないよう、種類は「中身の分からないもの」にする
                Uri doc = DocumentsContract.createDocument(cr, target, "application/octet-stream", f.getName());
                if (doc == null) throw new IOException("ファイルを作れません: " + f.getName());
                try (InputStream in = new FileInputStream(f); OutputStream out = cr.openOutputStream(doc)) {
                    if (out == null) throw new IOException("書けません: " + f.getName());
                    copy(in, out);
                }
                count[0]++;
                if (count[0] % 200 == 0) line("    " + count[0] + " 個…");
            }
        }
    }

    private static boolean hasFiles(File dir) {
        File[] list = dir.listFiles();
        if (list == null) return false;
        for (File f : list) {
            if (f.isFile() && f.length() > 0) return true;
            if (f.isDirectory() && hasFiles(f)) return true;
        }
        return false;
    }

    private static void deleteTree(File f) {
        File[] list = f.listFiles();
        if (list != null) for (File c : list) deleteTree(c);
        //noinspection ResultOfMethodCallIgnored
        f.delete();
    }

    // ------------------------------------------------------------------ 道具

    private void needAddon(String message) {
        new AlertDialog.Builder(this)
                .setTitle("追加機能が要ります")
                .setMessage(message)
                .setPositiveButton("Linux の追加機能を開く", (d, w) ->
                        startActivity(new Intent(this, LinuxAddonsActivity.class)))
                .setNegativeButton("閉じる", null)
                .show();
    }

    private static String addonTitle(Decompilers.Kind k) {
        for (LinuxAddons.Addon a : LinuxAddons.ALL) if (a.id.equals(k.addon)) return a.title;
        return k.addon;
    }

    private void line(final String text) {
        ui.post(() -> {
            if (destroyed) return;
            log.append(text + "\n");
            CharSequence t = log.getText();
            if (t.length() > 200_000) log.setText(t.subSequence(t.length() - 150_000, t.length()));
            logScroll.post(() -> logScroll.fullScroll(ScrollView.FOCUS_DOWN));
        });
    }

    private String displayName(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                String n = c.getString(0);
                if (n != null && !n.isEmpty()) return n;
            }
        } catch (RuntimeException ignored) {
            // 名前が分からない
        }
        String last = uri.getLastPathSegment();
        return last == null ? "file" : last.substring(last.lastIndexOf('/') + 1);
    }

    private SharedPreferences prefs() {
        return getSharedPreferences(PREFS, MODE_PRIVATE);
    }

    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buf = new byte[65536];
        int n;
        while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
    }

    private static byte[] readSmall(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            byte[] b = new byte[4096];
            int n = in.read(b);
            return n <= 0 ? new byte[0] : java.util.Arrays.copyOf(b, n);
        }
    }

    private TextView label(String text) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextColor(0xFF94A3B8);
        t.setTextSize(13);
        t.setPadding(0, dp(4), 0, dp(10));
        return t;
    }

    private Button button(String label, int color) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(0xFFFFFFFF);
        b.setTextSize(14);
        b.setBackgroundColor(color);
        return b;
    }

    private void toast(String s) {
        android.widget.Toast.makeText(this, s, android.widget.Toast.LENGTH_LONG).show();
    }

    private int dp(int v) {
        return (int) (v * getResources().getDisplayMetrics().density + 0.5f);
    }

    @Override
    protected void onDestroy() {
        destroyed = true;
        super.onDestroy();
    }
}
