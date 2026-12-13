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
                WorkspaceAccess.log(c, pkg, root ? "コマンド (root)" : "コマンド", oneLine(cmd), "実行");
                toast(c, label + " がコマンドを実行しました" + (root ? " (root)" : ""));
                return run(c, cmd, root, timeout, true, out);
            }
            case "run": {
                String path = in.getString("path", arg);
                if (path == null) return error(out, "path がありません");
                File f = new File(path);
                if (!f.isFile()) return error(out, "ファイルがありません: " + path);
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
