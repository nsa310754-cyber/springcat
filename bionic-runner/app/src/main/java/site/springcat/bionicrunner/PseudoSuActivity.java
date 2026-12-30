package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.widget.Toast;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.InputStream;
import java.util.concurrent.TimeUnit;

/**
 * ほかのアプリが、Bionic Runner の擬似 root でコマンドを 1 つ動かしてもらうための窓口
 * (root 管理アプリの「su を許可するアプリ」と同じ考え)。
 *
 * 呼び方 (呼ぶアプリの側):
 *   Intent i = new Intent("site.springcat.bionicrunner.action.PSEUDO_SU");
 *   i.setPackage("site.springcat.bionicrunner");
 *   i.putExtra("command", "id -u; cat /system/etc/hosts");
 *   startActivityForResult(i, 1);
 *   // 結果: RESULT_OK なら extras の "output" (出力。最大 1MB) と "exit_code"。だめなら "error"
 *
 * 呼んだアプリは getCallingPackage で確かめる (startActivityForResult でないと分からないので断る)。
 * 設定で許可したアプリだけが使える。許可していないアプリからは、コマンドを見せてから許可を聞く。
 * 本物の Android のファイルは変えない (変更は擬似 root の専用領域に入る)。
 * コマンドは Bionic Runner の権限で動くので、許可するのは信頼できるアプリだけにしてもらう。
 */
public class PseudoSuActivity extends Activity {

    static final String ACTION = "site.springcat.bionicrunner.action.PSEUDO_SU";
    static final String EXTRA_COMMAND = "command";
    static final String EXTRA_OUTPUT = "output";
    static final String EXTRA_EXIT = "exit_code";
    static final String EXTRA_ERROR = "error";
    private static final int MAX_OUTPUT = 1 << 20;
    private static final long TIMEOUT_SEC = 120;

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        final String caller = getCallingPackage();
        final String cmd = getIntent().getStringExtra(EXTRA_COMMAND);
        if (caller == null) {
            fail("startActivityForResult で呼んでください (呼んだアプリを確かめるため)");
            return;
        }
        if (caller.equals(getPackageName())) {
            fail("Bionic Runner 自身からは、コマンドプロンプトの psu を使ってください");
            return;
        }
        if (cmd == null || cmd.trim().isEmpty()) {
            fail("command (動かすコマンド) がありません");
            return;
        }
        if (!Prefs.pseudoRoot(this)) {
            fail("Bionic Runner の擬似 root がオフです (Bionic Runner の設定 →「擬似 root」)");
            return;
        }
        if (!LinuxPaths.on(this)) {
            fail("Bionic Runner の設定「/root と /opt (プログラムからも使う)」がオフなので、擬似 root を使えません");
            return;
        }
        if (Prefs.pseudoRootApps(this).contains(caller)) {
            run(caller, cmd);
            return;
        }
        String label = label(caller);
        new AlertDialog.Builder(this)
                .setTitle("🛡 擬似 root を許可しますか?")
                .setMessage("「" + label + "」(" + caller + ") が、Bionic Runner の擬似 root でコマンドを動かそうとしています。\n\n"
                        + "コマンド:\n" + (cmd.length() > 800 ? cmd.substring(0, 800) + " …" : cmd) + "\n\n"
                        + "許可すると、このアプリは Bionic Runner の権限 (Bionic Runner のファイル、許可していれば内部ストレージ全体) で"
                        + "コマンドを動かせます。本物の Android のシステムのファイルは変わりません (変更は擬似 root の専用領域に入ります)。\n"
                        + "信頼できるアプリだけを許可してください。許可はあとで設定から外せます。")
                .setPositiveButton("許可", (d, w) -> {
                    Prefs.addPseudoRootApp(this, caller);
                    Toast.makeText(this, "「" + label + "」に擬似 root を許可しました", Toast.LENGTH_SHORT).show();
                    run(caller, cmd);
                })
                .setNeutralButton("今回だけ許可", (d, w) -> run(caller, cmd))
                .setNegativeButton("拒否", (d, w) -> fail("利用者が拒否しました"))
                .setOnCancelListener(d -> fail("利用者が拒否しました"))
                .show();
    }

    private String label(String pkg) {
        try {
            PackageManager pm = getPackageManager();
            ApplicationInfo ai = pm.getApplicationInfo(pkg, 0);
            return String.valueOf(ai.loadLabel(pm));
        } catch (Exception e) {
            return pkg;
        }
    }

    private void fail(String why) {
        setResult(RESULT_CANCELED, new Intent().putExtra(EXTRA_ERROR, why));
        finish();
    }

    /** 擬似 root (コマンドプロンプトの psu と同じ) でコマンドを動かし、出力を返す */
    private void run(final String caller, final String cmd) {
        Toast.makeText(this, "擬似 root で実行中…", Toast.LENGTH_SHORT).show();
        final android.content.Context app = getApplicationContext();
        new Thread(() -> {
            Intent res = new Intent();
            int code;
            try {
                File rc = MainActivity.writeShellRc(app);
                String env = MainActivity.shellEnv(app);
                String pre = env + (rc == null ? "" : "; . " + MainActivity.sq(rc.getAbsolutePath()));
                String script = pre + "\nexport BR_SUDO_PRE=" + MainActivity.sq(pre)
                        + "\ncd \"$HOME\" 2>/dev/null\nBR_PSEUDO_ONLY=1 asroot " + MainActivity.sq(cmd) + "\n";
                ProcessBuilder pb = new ProcessBuilder("/system/bin/sh", "-c", script).redirectErrorStream(true);
                pb.environment().putAll(LinuxPaths.env(app));
                Process p = pb.start();
                p.getOutputStream().close();
                ByteArrayOutputStream out = new ByteArrayOutputStream();
                Thread reader = new Thread(() -> {
                    byte[] buf = new byte[8192];
                    try (InputStream in = p.getInputStream()) {
                        int n;
                        while ((n = in.read(buf)) > 0) {
                            synchronized (out) {
                                if (out.size() < MAX_OUTPUT) out.write(buf, 0, Math.min(n, MAX_OUTPUT - out.size()));
                            }
                        }
                    } catch (java.io.IOException ignored) {
                        // 終わった
                    }
                }, "pseudo-su-out");
                reader.start();
                if (!p.waitFor(TIMEOUT_SEC, TimeUnit.SECONDS)) {
                    p.destroyForcibly();
                    res.putExtra(EXTRA_ERROR, "時間切れ (" + TIMEOUT_SEC + " 秒) で止めました");
                }
                reader.join(2000);
                code = p.isAlive() ? -1 : p.exitValue();
                synchronized (out) {
                    res.putExtra(EXTRA_OUTPUT, out.toString("UTF-8"));
                }
                res.putExtra(EXTRA_EXIT, code);
            } catch (Exception e) {
                res.putExtra(EXTRA_ERROR, "実行できませんでした: " + e.getMessage());
                code = -1;
            }
            final int resultCode = res.hasExtra(EXTRA_EXIT) ? RESULT_OK : RESULT_CANCELED;
            runOnUiThread(() -> {
                setResult(resultCode, res);
                finish();
            });
        }, "pseudo-su").start();
    }
}
