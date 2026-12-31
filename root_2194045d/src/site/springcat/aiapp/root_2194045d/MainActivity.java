package site.springcat.aiapp.root_2194045d;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.text.InputType;
import android.util.TypedValue;
import android.view.View;
import android.widget.*;

import java.util.ArrayList;
import java.util.List;
import java.util.regex.Pattern;

/**
 * 擬似root ファイル探検 & hosts エディタ。
 * Bionic Runner の「擬似 root」でシェルのコマンドを1つずつ動かしてもらい、
 * Android のシステムのファイル(の見え方)を調べたり、hosts の写しを書き換えたりする。
 * 本物の Android のファイルは変わらない。
 */
public class MainActivity extends Activity {
    static final String BR = "site.springcat.bionicrunner";
    static final String ACTION = "site.springcat.bionicrunner.action.PSEUDO_SU";
    static final String SYS = "/root/Androidsysfile";            // システムのファイルが見える場所
    static final String HOSTS = SYS + "/system/etc/hosts";
    static final String MARK = "# root_2194045d";                 // このアプリが足した行の目印
    static final int REQ = 1;
    static final Pattern IPV4 = Pattern.compile("^((25[0-5]|2[0-4]\\d|1\\d\\d|[1-9]?\\d)\\.){3}(25[0-5]|2[0-4]\\d|1\\d\\d|[1-9]?\\d)$");
    static final Pattern IPV6 = Pattern.compile("^[0-9A-Fa-f:]{2,39}$");
    static final Pattern HOST = Pattern.compile("^(?=.{1,253}$)([A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?)(\\.[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?)*$");

    interface Done { void ok(String out, int code); }

    TextView status, browsePath, fileView, hostsView;
    LinearLayout browseList;
    EditText ipIn, hostIn;
    boolean dark, busy;
    String cwd = "/system/etc";
    String hostsText;           // 最後に読んだ hosts
    Done pending;
    SharedPreferences sp;

    // ------------------------------------------------------------ 擬似 root 呼び出し

    /** シェル用に ' で囲む (中の ' は '\'' に) */
    static String q(String s) { return "'" + s.replace("'", "'\\''") + "'"; }

    boolean bionicRunnerInstalled() {
        try { getPackageManager().getPackageInfo(BR, 0); return true; }
        catch (PackageManager.NameNotFoundException e) { return false; }
    }

    void su(String command, Done done) {
        if (busy) { toast("前の処理が終わるまでお待ちください"); return; }
        if (!bionicRunnerInstalled()) { setStatus("Bionic Runner が入っていません。先に Bionic Runner をインストールしてください。", true); return; }
        Intent i = new Intent(ACTION);
        i.setPackage(BR);
        i.putExtra("command", command);
        try {
            busy = true; pending = done;
            setStatus("Bionic Runner に依頼中… (初回は許可を聞かれます)", false);
            startActivityForResult(i, REQ);
        } catch (ActivityNotFoundException | SecurityException e) {
            busy = false; pending = null;
            setStatus("Bionic Runner がこの機能に対応していません (更新してください): " + e.getMessage(), true);
        }
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req != REQ) return;
        busy = false;
        Done d = pending; pending = null;
        if (res == RESULT_OK && data != null) {
            String out = data.getStringExtra("output");
            int code = data.getIntExtra("exit_code", -1);
            setStatus("完了 (終了コード " + code + ")", false);
            if (d != null) d.ok(out == null ? "" : out, code);
        } else {
            String err = data != null ? data.getStringExtra("error") : null;
            setStatus("実行できませんでした: " + (err != null ? err : "キャンセルまたは拒否されました")
                + "\n※ Bionic Runner の設定で「擬似 root を使う」がオンか確認してください。", true);
        }
    }

    // ------------------------------------------------------------ 画面

    int dp(float v) { return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()); }
    int fg() { return dark ? 0xFFE6E8EB : 0xFF1B1F24; }
    int muted() { return dark ? 0xFF9AA3AD : 0xFF667080; }
    int acc() { return dark ? 0xFF60A5FA : 0xFF2563EB; }
    int line() { return dark ? 0xFF2E333A : 0xFFD9DDE3; }

    TextView text(float sp, int color, boolean bold) {
        TextView t = new TextView(this);
        t.setTextSize(sp); t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    TextView mono() {
        TextView t = text(12, fg(), false);
        t.setTypeface(Typeface.MONOSPACE);
        t.setTextIsSelectable(true);
        t.setPadding(dp(8), dp(8), dp(8), dp(8));
        GradientDrawable g = new GradientDrawable();
        g.setColor(dark ? 0xFF121417 : 0xFFF3F4F6); g.setCornerRadius(dp(6));
        t.setBackground(g);
        return t;
    }

    LinearLayout card(LinearLayout parent, String title, String sub) {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setPadding(dp(14), dp(12), dp(14), dp(14));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(dark ? 0xFF1B1E23 : Color.WHITE); bg.setCornerRadius(dp(10)); bg.setStroke(1, line());
        c.setBackground(bg);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.bottomMargin = dp(12);
        parent.addView(c, lp);
        TextView t = text(16, fg(), true); t.setText(title); c.addView(t);
        if (sub != null) { TextView s = text(13, muted(), false); s.setText(sub); s.setPadding(0, dp(2), 0, dp(6)); c.addView(s); }
        return c;
    }

    Button button(String label, boolean primary, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(label); b.setAllCaps(false); b.setTextSize(14);
        GradientDrawable g = new GradientDrawable();
        g.setCornerRadius(dp(8));
        if (primary) { g.setColor(acc()); b.setTextColor(Color.WHITE); }
        else { g.setColor(Color.TRANSPARENT); g.setStroke(dp(1), acc()); b.setTextColor(acc()); }
        b.setBackground(g);
        b.setOnClickListener(l);
        return b;
    }

    void row(LinearLayout parent, Button... bs) {
        LinearLayout r = new LinearLayout(this);
        for (int i = 0; i < bs.length; i++) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(46), 1);
            if (i > 0) lp.leftMargin = dp(8);
            r.addView(bs[i], lp);
        }
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = dp(8);
        parent.addView(r, lp);
    }

    EditText input(String hint, int type) {
        EditText e = new EditText(this);
        e.setHint(hint); e.setSingleLine(true); e.setTextSize(15);
        e.setInputType(type); e.setTextColor(fg()); e.setHintTextColor(muted());
        return e;
    }

    void setStatus(String s, boolean bad) {
        status.setText(s);
        status.setTextColor(bad ? (dark ? 0xFFF87171 : 0xFFB91C1C) : fg());
    }

    void toast(String s) { Toast.makeText(this, s, Toast.LENGTH_SHORT).show(); }

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        sp = getSharedPreferences("hosts", MODE_PRIVATE);
        dark = (getResources().getConfiguration().uiMode & android.content.res.Configuration.UI_MODE_NIGHT_MASK)
                == android.content.res.Configuration.UI_MODE_NIGHT_YES;

        ScrollView sv = new ScrollView(this);
        sv.setBackgroundColor(dark ? 0xFF121417 : 0xFFF6F7F9);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(16), dp(20), dp(16), dp(28));
        sv.addView(root);

        TextView title = text(22, fg(), true); title.setText("擬似root ファイル探検"); root.addView(title);
        TextView lead = text(13, muted(), false);
        lead.setText("Bionic Runner の「擬似 root」で、システムのファイルをのぞいたり hosts の写しを書き換えたりします。本物の Android のファイルは変わりません。");
        lead.setPadding(0, dp(4), 0, dp(14));
        root.addView(lead);

        // --- 状態
        LinearLayout c1 = card(root, "状態", null);
        status = text(14, fg(), false);
        c1.addView(status);
        row(c1, button("擬似 root を確かめる", true, new View.OnClickListener() { public void onClick(View v) { checkRoot(); } }));

        // --- ファイル探検
        LinearLayout c2 = card(root, "システムのファイルを見る", "タップでフォルダを開く / ファイルを表示 (読むだけ)");
        browsePath = text(14, acc(), true);
        browsePath.setPadding(0, dp(4), 0, dp(4));
        c2.addView(browsePath);
        row(c2,
            button("↑ 上へ", false, new View.OnClickListener() { public void onClick(View v) { up(); } }),
            button("/system/etc", false, new View.OnClickListener() { public void onClick(View v) { open("/system/etc"); } }),
            button("/", false, new View.OnClickListener() { public void onClick(View v) { open("/"); } }));
        browseList = new LinearLayout(this);
        browseList.setOrientation(LinearLayout.VERTICAL);
        browseList.setPadding(0, dp(8), 0, 0);
        c2.addView(browseList);
        fileView = mono();
        fileView.setVisibility(View.GONE);
        LinearLayout.LayoutParams flp = new LinearLayout.LayoutParams(-1, -2);
        flp.topMargin = dp(8);
        c2.addView(fileView, flp);

        // --- hosts
        LinearLayout c3 = card(root, "hosts を書き換える",
            "/system/etc/hosts の写しを編集します。Bionic Runner の中で動くものだけに効きます。");
        hostsView = mono();
        hostsView.setText("(まだ読み込んでいません)");
        c3.addView(hostsView);
        row(c3, button("読み込む", true, new View.OnClickListener() { public void onClick(View v) { loadHosts(null); } }));
        ipIn = input("IPアドレス (例: 0.0.0.0)", InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        ipIn.setText("0.0.0.0");
        hostIn = input("ホスト名 (例: ads.example.com)", InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        c3.addView(ipIn);
        c3.addView(hostIn);
        row(c3,
            button("行を追加", true, new View.OnClickListener() { public void onClick(View v) { addHost(); } }),
            button("追加した行を消す", false, new View.OnClickListener() { public void onClick(View v) { removeMine(); } }));
        row(c3, button("最初の内容に戻す", false, new View.OnClickListener() { public void onClick(View v) { confirmRestore(); } }));

        TextView help = text(12, muted(), false);
        help.setText("使い方: Bionic Runner の設定で「擬似 root を使う」をオンにしてから「擬似 root を確かめる」を押します。"
            + "初回は Bionic Runner が許可を聞きます。どのコマンドも、1回ずつ Bionic Runner に依頼して動かします。");
        root.addView(help);
        setContentView(sv);

        browsePath.setText(cwd);
        if (bionicRunnerInstalled()) setStatus("Bionic Runner: 入っています。「擬似 root を確かめる」を押してください。", false);
        else setStatus("Bionic Runner が入っていません。このアプリは Bionic Runner の擬似 root を使います。", true);
    }

    // ------------------------------------------------------------ 状態確認

    void checkRoot() {
        su("echo \"uid=$(id -u)\"; id; uname -m; ls -d " + q(SYS) + " 2>&1", new Done() { public void ok(String out, int code) {
            boolean zero = out.contains("uid=0");
            boolean sys = !out.contains("No such file");
            String msg = (zero ? "擬似 root: 働いています (id -u が 0 に見えます)" : "擬似 root: オフのようです (id -u が 0 ではありません)。Bionic Runner の設定を確認してください。")
                + (sys ? "" : "\nシステムのファイルの見え方 (" + SYS + ") が見つかりません。")
                + "\n\n" + out.trim();
            setStatus(msg, !zero);
        }});
    }

    // ------------------------------------------------------------ ファイル探検

    void up() {
        if (cwd.equals("/")) return;
        int i = cwd.lastIndexOf('/');
        open(i <= 0 ? "/" : cwd.substring(0, i));
    }

    void open(final String path) {
        su("ls -1Ap " + q(SYS + (path.equals("/") ? "" : path)) + " 2>&1 | head -n 500", new Done() { public void ok(String out, int code) {
            if (code != 0 && out.trim().isEmpty()) { toast("開けません"); return; }
            if (code != 0 && (out.contains("No such file") || out.contains("Permission denied") || out.contains("Not a directory"))) {
                toast(out.trim()); return;
            }
            cwd = path;
            browsePath.setText(cwd);
            fileView.setVisibility(View.GONE);
            browseList.removeAllViews();
            String[] names = out.split("\n");
            int shown = 0;
            for (String n : names) {
                n = n.trim();
                if (n.isEmpty() || n.equals("./") || n.equals("../")) continue;
                final boolean dir = n.endsWith("/");
                final String name = dir ? n.substring(0, n.length() - 1) : n;
                if (name.contains("/")) continue; // 念のため
                TextView t = text(15, fg(), false);
                t.setText((dir ? "📁 " : "📄 ") + name);
                t.setPadding(dp(4), dp(10), dp(4), dp(10));
                t.setOnClickListener(new View.OnClickListener() { public void onClick(View v) {
                    String p = (cwd.equals("/") ? "" : cwd) + "/" + name;
                    if (dir) open(p); else view(p);
                }});
                browseList.addView(t);
                View sep = new View(MainActivity.this);
                sep.setBackgroundColor(line());
                browseList.addView(sep, new LinearLayout.LayoutParams(-1, 1));
                shown++;
            }
            if (shown == 0) { TextView t = text(14, muted(), false); t.setText("(空、または中を見られません)"); browseList.addView(t); }
        }});
    }

    void view(final String path) {
        String p = q(SYS + path);
        // 文字以外のファイルは中身を出さず、種類と大きさだけ見せる
        su("f=" + p + "; ls -l \"$f\"; echo ----; "
            + "a=$(head -c 4096 \"$f\" 2>/dev/null | wc -c); b=$(head -c 4096 \"$f\" 2>/dev/null | tr -d '\\000' | wc -c); "
            + "if [ \"$a\" != \"$b\" ]; then echo '(バイナリのため表示しません)'; else head -c 65536 \"$f\"; fi",
            new Done() { public void ok(String out, int code) {
                fileView.setText(path + "\n\n" + out);
                fileView.setVisibility(View.VISIBLE);
            }});
    }

    // ------------------------------------------------------------ hosts

    void loadHosts(final Runnable after) {
        su("cat " + q(HOSTS), new Done() { public void ok(String out, int code) {
            if (code != 0) { hostsView.setText("読めませんでした:\n" + out); return; }
            hostsText = out;
            if (!sp.contains("original")) sp.edit().putString("original", out).apply(); // 最初の内容を控えておく
            hostsView.setText(out.isEmpty() ? "(空です)" : out);
            if (after != null) after.run();
        }});
    }

    void writeHosts(final String content, final String done) {
        // 内容は ' で囲んで渡す (利用者が打った文字もここを通る)
        su("printf '%s' " + q(content) + " > " + q(HOSTS) + " && cat " + q(HOSTS), new Done() { public void ok(String out, int code) {
            if (code != 0) { toast("書き込めませんでした"); hostsView.setText(out); return; }
            hostsText = out;
            hostsView.setText(out.isEmpty() ? "(空です)" : out);
            toast(done);
        }});
    }

    void addHost() {
        final String ip = ipIn.getText().toString().trim();
        final String host = hostIn.getText().toString().trim().toLowerCase(java.util.Locale.ROOT);
        if (!IPV4.matcher(ip).matches() && !(ip.contains(":") && IPV6.matcher(ip).matches())) { toast("IPアドレスの形が正しくありません"); return; }
        if (!HOST.matcher(host).matches()) { toast("ホスト名に使えない文字があります"); return; }
        Runnable go = new Runnable() { public void run() {
            for (String l : hostsText.split("\n")) {
                String[] f = l.replaceAll("#.*", "").trim().split("\\s+");
                for (int i = 1; i < f.length; i++) if (f[i].equalsIgnoreCase(host)) { toast(host + " はすでにあります"); return; }
            }
            String base = hostsText.isEmpty() || hostsText.endsWith("\n") ? hostsText : hostsText + "\n";
            writeHosts(base + ip + " " + host + " " + MARK + "\n", host + " を追加しました");
            hostIn.setText("");
        }};
        if (hostsText == null) loadHosts(go); else go.run();
    }

    void removeMine() {
        Runnable go = new Runnable() { public void run() {
            List<String> keep = new ArrayList<>();
            int removed = 0;
            for (String l : hostsText.split("\n", -1)) {
                if (l.endsWith(MARK)) removed++; else keep.add(l);
            }
            if (removed == 0) { toast("このアプリが追加した行はありません"); return; }
            writeHosts(join(keep), removed + "行を消しました");
        }};
        if (hostsText == null) loadHosts(go); else go.run();
    }

    void confirmRestore() {
        final String orig = sp.getString("original", null);
        if (orig == null) { toast("最初の内容を記録していません (先に「読み込む」を押してください)"); return; }
        new AlertDialog.Builder(this).setTitle("最初の内容に戻しますか？")
            .setMessage("このアプリで最初に読み込んだときの hosts に戻します。")
            .setPositiveButton("戻す", new android.content.DialogInterface.OnClickListener() {
                public void onClick(android.content.DialogInterface d, int w) { writeHosts(orig, "最初の内容に戻しました"); }
            }).setNegativeButton("やめる", null).show();
    }

    static String join(List<String> l) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < l.size(); i++) { if (i > 0) b.append('\n'); b.append(l.get(i)); }
        return b.toString();
    }
}
