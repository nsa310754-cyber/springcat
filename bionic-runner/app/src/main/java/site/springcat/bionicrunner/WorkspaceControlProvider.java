package site.springcat.bionicrunner;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.widget.Toast;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.TimeUnit;

/**
 * 権限の制限を外したアプリ (制限なし) が使う、強い機能の入り口。
 *
 *   Bundle out = getContentResolver().call(Uri.parse("content://site.springcat.bionicrunner.control"),
 *           "exec", null, extras);
 *
 * method:
 * - status: このアプリの許可の状態 (だれでも呼べる。ほかのアプリのことは答えない)
 * - exec: シェルのコマンドを実行する (command・root・timeout)。Bionic Runner のシェルと同じ環境 (PATH・HOME など)
 * - run: 実行ファイル・スクリプトを実行する (path・args・root・timeout・wait)。実行できる印 (chmod 755) も付ける
 * - uninstall: アプリをアンインストールする (package)。root があれば確認なしで、無ければ Android の確認の画面
 * - files: 端末全体のファイルを読み書きできる URI をもらう (Storage Access Framework のツリーの URI)
 *
 * 「AI に作らせる」(権限の制限を外していなくても使える):
 * - aiprompt: AI へ渡す指示の文を作る (type・name・request)。だれでも呼べる。ふつうは AI にできあがったファイルを
 *   作らせる指示。problem (起きたこと) を付けると、直して作り直してもらう指示。mode=source なら、aimake へ渡す
 *   ソースを書かせる指示
 * - aimake: ソース (または AI の答え) から APK・Belf・Gelf・EXE を作る (type・name・label・source / answer)。
 *   作業領域へのアクセスを「読み書き」で許可されたアプリだけ。できたものは作業領域の ai/ に置き、
 *   その document URI (path・uri) を返す。数秒〜数分かかるので、UI のスレッドから呼ばないこと。
 *   作るのは 1 つずつ (ほかを作っているあいだは、すぐに exit 1 と error を返す)
 *
 * どれも、設定で「権限の制限」を外したアプリだけが使える (確認の画面からは外せない)。
 * 使うたびに記録し、画面の下に短く知らせる (Magisk のトーストのように)。
 */
public class WorkspaceControlProvider extends ContentProvider {

    static final String AUTHORITY = "site.springcat.bionicrunner.control";
    private static final int MAX_OUTPUT = 1024 * 1024;
    private static final Handler UI = new Handler(Looper.getMainLooper());

    @Override
    public boolean onCreate() {
        return true;
    }

    @Override
    public Bundle call(String method, String arg, Bundle extras) {
        Context c = getContext();
        Bundle out = new Bundle();
        String pkg;
        try {
            pkg = getCallingPackage();
        } catch (SecurityException e) {
            pkg = null;
        }
        if (pkg == null) return error(out, "呼んだアプリが分かりません");
        Bundle in = extras == null ? new Bundle() : extras;
        if ("status".equals(method)) {
            out.putBoolean("enabled", WorkspaceAccess.enabled(c));
            out.putString("access", WorkspaceAccess.grant(c, pkg));
            out.putBoolean("unrestricted", WorkspaceAccess.unrestricted(c, pkg));
            RootCheck.Result r = RootCheck.last();
            out.putBoolean("root", r != null && r.state == RootCheck.State.GRANTED);
            out.putInt("version", 1);
            return out;
        }
        if ("aiprompt".equals(method)) {
            AiMake.Kind k = AiMake.Kind.of(in.getString("type", arg));
            if (k == null) return error(out, "type は apk・belf・gelf・self・self32・macho・exe・fapp・swift・com・html・bhtml のどれかです");
            boolean src = "source".equals(in.getString("mode"));
            String nm = in.getString("name", "app"), req = in.getString("request", "");
            String problem = in.getString("problem");
            if (problem != null && problem.length() > 16 * 1024) problem = problem.substring(0, 16 * 1024);
            // ふつうは、AI にできあがったファイルを作らせる指示 (problem があれば、直して作り直してもらう指示)。
            // mode=source なら、aimake へ渡すソースを書かせる指示
            out.putString("prompt", src ? AiMake.prompt(c, k, nm, req) : AiMake.filePrompt(c, k, nm, req, problem));
            String why = src ? AiMake.unavailable(c, k) : null;
            if (why != null) out.putString("warning", why);
            out.putInt("exit", 0);
            return out;
        }
        if ("aimake".equals(method)) return aiMake(c, pkg, arg, in, out);
        if (!pkg.equals(c.getPackageName()) && !WorkspaceAccess.unrestricted(c, pkg)) {
            WorkspaceAccess.log(c, pkg, method == null ? "?" : method, "", "拒否 (権限の制限)");
            throw new SecurityException("Bionic Runner: この機能は、設定で「権限の制限」を外したアプリだけが使えます");
        }
        String label = WorkspaceAccess.label(c, pkg);
        switch (method == null ? "" : method) {
            case "exec": {
                String cmd = in.getString("command", arg);
                if (cmd == null || cmd.isEmpty()) return error(out, "command がありません");
                boolean root = in.getBoolean("root", false);
                int timeout = clamp(in.getInt("timeout", 60));
                if (TmpNoexec.on(c) && TmpNoexec.touchesTmpMount(cmd)) {
                    WorkspaceAccess.log(c, pkg, root ? "コマンド (root)" : "コマンド", oneLine(cmd), "拒否 (/tmp は実行禁止)");
                    return error(out, "/tmp は設定で実行禁止 (noexec) にしてあるので、/tmp のマウントは変えられません");
                }
                WorkspaceAccess.log(c, pkg, root ? "コマンド (root)" : "コマンド", oneLine(cmd), "実行");
                toast(c, label + " がコマンドを実行しました" + (root ? " (root)" : ""));
                return run(c, cmd, root, timeout, true, out);
            }
            case "run": {
                String path = in.getString("path", arg);
                if (path == null) return error(out, "path がありません");
                File f = new File(path);
                if (!f.isFile()) return error(out, "ファイルがありません: " + path);
                if (TmpNoexec.on(c) && TmpNoexec.inTmp(c, f)) {
                    WorkspaceAccess.log(c, pkg, "実行", path, "拒否 (/tmp は実行禁止)");
                    return error(out, "/tmp は設定で実行禁止 (noexec) にしてあるので、/tmp の中のファイルは実行できません");
                }
                boolean root = in.getBoolean("root", false);
                StringBuilder cmd = new StringBuilder("chmod 755 " + RootSession.sq(f.getAbsolutePath())
                        + " 2>/dev/null; " + RootSession.sq(f.getAbsolutePath()));
                String[] args = in.getStringArray("args");
                if (args != null) for (String a : args) cmd.append(' ').append(RootSession.sq(a));
                boolean wait = in.getBoolean("wait", true);
                WorkspaceAccess.log(c, pkg, root ? "実行 (root)" : "実行", path, wait ? "実行" : "実行 (待たない)");
                toast(c, label + " が " + f.getName() + " を実行しました" + (root ? " (root)" : ""));
                return run(c, cmd.toString(), root, clamp(in.getInt("timeout", 60)), wait, out);
            }
            case "uninstall": {
                String target = in.getString("package", arg);
                if (target == null || target.isEmpty()) return error(out, "package がありません");
                if (target.equals(c.getPackageName())) return error(out, "Bionic Runner 自身はアンインストールできません");
                RootCheck.Result r = RootCheck.last();
                if (r == null) r = RootCheck.check();
                if (r.state == RootCheck.State.GRANTED) {
                    WorkspaceAccess.log(c, pkg, "アンインストール (root)", target, "実行");
                    toast(c, label + " が " + WorkspaceAccess.label(c, target) + " をアンインストールしました");
                    return run(c, "pm uninstall --user 0 " + RootSession.sq(target), true, 120, true, out);
                }
                // root が無ければ、Android の確認の画面を出す (勝手には消せない)
                WorkspaceAccess.log(c, pkg, "アンインストール", target, "確認の画面");
                Intent del = new Intent(Intent.ACTION_DELETE, Uri.parse("package:" + target))
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                try {
                    c.startActivity(del);
                } catch (RuntimeException e) {
                    return error(out, "確認の画面を出せません: " + e.getMessage());
                }
                out.putInt("exit", -1);
                out.putString("output", "root が無いため、Android の確認の画面を出しました");
                return out;
            }
            case "files": {
                Uri tree = WorkspaceAccess.fullTreeUri();
                int flags = Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                        | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION;
                c.grantUriPermission(pkg, tree, flags);
                c.getContentResolver().notifyChange(android.provider.DocumentsContract.buildRootsUri(WorkspaceAccess.AUTHORITY), null);
                WorkspaceAccess.log(c, pkg, "端末全体のファイル", "/", "URI を渡しました");
                out.putParcelable("uri", tree);
                out.putString("output", tree.toString());
                return out;
            }
            default:
                return error(out, "知らない method です: " + method + " (status・exec・run・uninstall・files)");
        }
    }

    /** aimake: 作業領域の読み書きを許可されたアプリ (か、制限なしのアプリ) だけ */
    private static Bundle aiMake(Context c, String pkg, String arg, Bundle in, Bundle out) {
        boolean self = pkg.equals(c.getPackageName());
        if (!self && !(WorkspaceAccess.enabled(c) && WorkspaceAccess.allows(WorkspaceAccess.grant(c, pkg), true))
                && !WorkspaceAccess.unrestricted(c, pkg)) {
            WorkspaceAccess.log(c, pkg, "AI に作らせる", "", "拒否 (作業領域の読み書きの許可がありません)");
            throw new SecurityException("Bionic Runner: aimake は、作業領域へのアクセスを「読み書き」で許可されたアプリだけが使えます");
        }
        AiMake.Kind k = AiMake.Kind.of(in.getString("type", arg));
        if (k == null) return error(out, "type は apk・belf・gelf・self・self32・macho・exe・fapp・swift・com・html・bhtml のどれかです");
        String source = in.getString("source");
        if (source == null && in.getString("answer") != null) source = AiMake.extract(k, in.getString("answer"));
        if (source == null || source.trim().isEmpty()) return error(out, "source (または answer) がありません");
        if (source.length() > 4 * 1024 * 1024) return error(out, "source が大きすぎます (4MB まで)");
        String name = in.getString("name", "app");
        String n = AiMake.safeName(name);
        String label = WorkspaceAccess.label(c, pkg);
        WorkspaceAccess.log(c, pkg, "AI に作らせる (" + k.ext + ")", "ai/" + n, "作成");
        toast(c, label + " が " + n + "." + k.ext + " を作っています");
        // ビルドの出力は別のスレッドからも届くので、log を触るときは必ず log で同期する
        final StringBuilder log = new StringBuilder();
        try {
            File f = AiMake.make(c, k, name, in.getString("label"), source, s -> {
                synchronized (log) {
                    if (log.length() < MAX_OUTPUT) log.append(s).append('\n');
                }
            });
            String rel = WorkspaceAccess.home(c).toPath().relativize(f.toPath()).toString();
            out.putString("path", rel);
            out.putParcelable("uri", android.provider.DocumentsContract.buildDocumentUriUsingTree(
                    WorkspaceAccess.treeUri(), WorkspaceAccess.ROOT + ":" + rel));
            out.putInt("exit", 0);
        } catch (Exception e) {
            synchronized (log) {
                log.append("✖ ").append(e.getMessage()).append('\n');
            }
            out.putInt("exit", 1);
            out.putString("error", e.getMessage());
        }
        synchronized (log) {
            out.putString("output", log.toString());
        }
        return out;
    }

    private static int clamp(int sec) {
        return Math.max(1, Math.min(600, sec));
    }

    private static String oneLine(String s) {
        String t = s.replace('\n', ' ');
        return t.length() > 200 ? t.substring(0, 200) + "…" : t;
    }

    private static Bundle error(Bundle out, String msg) {
        out.putInt("exit", -1);
        out.putString("error", msg);
        out.putString("output", msg);
        return out;
    }

    private static void toast(Context c, String s) {
        UI.post(() -> Toast.makeText(c, "Bionic Runner: " + s, Toast.LENGTH_SHORT).show());
    }

    /** Bionic Runner のシェルと同じ環境でコマンドを実行する (root なら su で) */
    private static Bundle run(Context c, String cmd, boolean root, int timeout, boolean wait, Bundle out) {
        String script = MainActivity.shellEnv(c) + "; cd \"$HOME\" 2>/dev/null; " + cmd;
        List<String> argv = new ArrayList<>();
        if (root) {
            argv.add(RootCheck.su());
            argv.add("-c");
        } else {
            argv.add("/system/bin/sh");
            argv.add("-c");
        }
        argv.add(wait ? script : "(" + script + ") </dev/null >/dev/null 2>&1 &");
        Process p = null;
        try {
            p = new ProcessBuilder(argv).redirectErrorStream(true).directory(new File(c.getFilesDir(), "home")).start();
            p.getOutputStream().close();
            final InputStream is = p.getInputStream();
            final ByteArrayOutputStream buf = new ByteArrayOutputStream();
            Thread reader = new Thread(() -> {
                byte[] b = new byte[8192];
                int n;
                try {
                    while ((n = is.read(b)) > 0) {
                        synchronized (buf) {
                            if (buf.size() < MAX_OUTPUT) buf.write(b, 0, Math.min(n, MAX_OUTPUT - buf.size()));
                        }
                    }
                } catch (IOException ignored) {
                    // 終わった
                }
            }, "control-out");
            reader.start();
            boolean done = p.waitFor(timeout, TimeUnit.SECONDS);
            if (!done) {
                p.destroyForcibly();
                out.putBoolean("timeout", true);
            }
            reader.join(2000);
            out.putInt("exit", done ? p.exitValue() : 124);
            synchronized (buf) {
                out.putString("output", buf.toString("UTF-8"));
            }
            return out;
        } catch (IOException e) {
            return error(out, "実行できません: " + e.getMessage());
        } catch (InterruptedException e) {
            if (p != null) p.destroyForcibly();
            return error(out, "中断しました");
        }
    }

    // ------------------------------------------------------------------ 使わない

    @Override
    public Cursor query(Uri uri, String[] projection, String selection, String[] selectionArgs, String sortOrder) {
        return null;
    }

    @Override
    public String getType(Uri uri) {
        return null;
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) {
        return null;
    }

    @Override
    public int delete(Uri uri, String selection, String[] selectionArgs) {
        return 0;
    }

    @Override
    public int update(Uri uri, ContentValues values, String selection, String[] selectionArgs) {
        return 0;
    }
}
