package site.springcat.bionicrunner;

import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.regex.Pattern;

/**
 * 「スクリプト stop」で止める形のスクリプト (画面翻訳の screen-translate.sh など) を、アプリから止める。
 *
 * こういうスクリプトは、起動すると裏で何か (ユーザー補助のサービス・常駐など) を始めて、スクリプト自身は
 * すぐ終わる。そのため窓やタスクとしては残らず、「タスクの終了」では止められない。そこで:
 *   - デスクトップのアイコンの長押しに「⏹ 停止 (stop)」を出す
 *   - デスクトップから起動したら覚えておき、タスク マネージャーに「スクリプトで開始したもの」として出す。
 *     「タスクの終了」で「スクリプト stop」を動かす (root が要るスクリプトは管理者として)
 */
final class ScriptStop {

    /** 調べるのはスクリプトの初めの部分だけ (後ろに埋め込まれたデータは読まない) */
    private static final int HEAD = 64 * 1024;

    /** case の「stop)」や、使い方の「… stop」 */
    private static final Pattern STOP = command("stop");
    /** case の「uninstall)」や、使い方の「… uninstall」 */
    private static final Pattern UNINSTALL = command("uninstall");

    /** スクリプトがその引数 (stop・uninstall など) を受け付けるかを見る式 */
    private static Pattern command(String word) {
        return Pattern.compile("(?m)(^[ \\t]*(\"?[A-Za-z_-]+\"?[ \\t]*\\|[ \\t]*)*\"?" + word
                + "\"?[ \\t]*(\\|[^)\\n]*)?\\)|(\\$0|\\$SELF|\\.sh|\\$\\{0##\\*/\\})[\"']?[ \\t]+" + word + "\\b)");
    }
    /** 自分が root かを確かめているか (id -u を 0 と比べる) */
    private static final Pattern ROOT = Pattern.compile(
            "id[ \\t]+-u[^\\n]{0,8}?(=|-eq|!=|-ne)[ \\t]*[\"']?0[\"']?|EUID[^\\n]{0,4}?(-ne|-eq|!=|=)[ \\t]*[\"']?0");

    private ScriptStop() {
    }

    private static String head(File f) {
        byte[] buf = new byte[HEAD];
        int n = 0;
        try (InputStream in = new FileInputStream(f)) {
            int r;
            while (n < buf.length && (r = in.read(buf, n, buf.length - n)) > 0) n += r;
        } catch (IOException e) {
            return null;
        }
        if (n < 2 || buf[0] != '#' || buf[1] != '!') return null; // スクリプトではない
        return new String(buf, 0, n, StandardCharsets.UTF_8);
    }

    /** 「スクリプト stop」で止める形か */
    static boolean supportsStop(File f) {
        String h = head(f);
        return h != null && STOP.matcher(h).find();
    }

    /** 「スクリプト uninstall」で、スクリプトが入れたもの (アプリ・ユーザー補助など) を片付けられるか */
    static boolean supportsUninstall(File f) {
        String h = head(f);
        return h != null && UNINSTALL.matcher(h).find();
    }

    /**
     * 「スクリプト uninstall」を動かして終わるのを待つ (root が要るものは root で)。UI スレッド以外で呼ぶ。
     * 戻り値は {終了コード, 出力}
     */
    static String[] runUninstall(Context c, File f) {
        String h = head(f);
        if (h == null) return new String[]{"1", "スクリプトを読めません"};
        int nl = h.indexOf('\n');
        String shebang = (nl < 0 ? h : h.substring(0, nl)).substring(2).trim();
        String[] how = Scripts.interpreter(c, shebang);
        String interp = how == null ? "/system/bin/sh" : how[0];
        StringBuilder cmd = new StringBuilder(KvmCheck.q(interp));
        if (how != null && !how[1].isEmpty()) {
            for (String a : how[1].split("\\s+")) cmd.append(' ').append(KvmCheck.q(a));
        }
        cmd.append(' ').append(KvmCheck.q(f.getAbsolutePath())).append(" uninstall");
        int[] code = {0};
        String out;
        if (needsRoot(f)) {
            out = KvmCheck.run(java.util.Arrays.asList(RootCheck.su(), "-c", cmd.toString()), null, 180, code);
        } else {
            out = KvmCheck.run(java.util.Arrays.asList("/system/bin/sh", "-c", cmd.toString()), null, 180, code);
        }
        prefs(c).edit().remove(f.getName()).apply();
        return new String[]{String.valueOf(code[0]), out == null ? "" : out.trim()};
    }

    /** root で動かす必要があるスクリプトか */
    static boolean needsRoot(File f) {
        String h = head(f);
        return h != null && ROOT.matcher(h).find();
    }

    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences("script-started", Context.MODE_PRIVATE);
    }

    /**
     * デスクトップから起動したとき。stop で止める形のスクリプトを、引数なし (か start) で起動したら覚え、
     * stop で起動したら忘れる
     */
    static void noteRun(Context c, String name, String args, boolean admin) {
        if (name == null || name.contains("/")) return;
        if (PowerSave.on(c)) return; // バッテリー最適化モードでは、タスク マネージャーに登録しない
        File f = new File(new File(c.getFilesDir(), "bin"), name);
        if (!f.isFile() || !supportsStop(f)) return;
        String a = args == null ? "" : args.trim();
        String first = a.isEmpty() ? "" : a.split("\\s+")[0];
        if (first.equals("stop") || first.equals("uninstall")) {
            prefs(c).edit().remove(name).apply();
        } else if (first.isEmpty() || first.equals("start") || first.equals("on")) {
            prefs(c).edit().putBoolean(name, admin || needsRoot(f)).apply();
        }
    }

    /** すべて忘れる (バッテリー最適化モードにしたとき) */
    static void clear(Context c) {
        prefs(c).edit().clear().apply();
    }

    /** タスク マネージャーに出すもの: 登録名 → root で止めるか */
    static Map<String, Boolean> started(Context c) {
        Map<String, Boolean> out = new TreeMap<>();
        List<String> gone = new ArrayList<>();
        for (Map.Entry<String, ?> e : prefs(c).getAll().entrySet()) {
            File f = new File(new File(c.getFilesDir(), "bin"), e.getKey());
            if (!f.isFile()) {
                gone.add(e.getKey()); // アンインストールされた
                continue;
            }
            out.put(e.getKey(), Boolean.TRUE.equals(e.getValue()));
        }
        if (!gone.isEmpty()) {
            SharedPreferences.Editor ed = prefs(c).edit();
            for (String g : gone) ed.remove(g);
            ed.apply();
        }
        return out;
    }

    /** 「スクリプト stop」をコマンドプロンプトで動かす (root が要るものは管理者として) */
    static void stop(Context c, String name) {
        File f = new File(new File(c.getFilesDir(), "bin"), name);
        boolean root = prefs(c).getBoolean(name, false) || needsRoot(f);
        prefs(c).edit().remove(name).apply();
        MainActivity.setPending(root ? MainActivity.ACTION_RUN_ADMIN : MainActivity.ACTION_RUN, name, "stop");
        c.startActivity(new Intent(c, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }
}
