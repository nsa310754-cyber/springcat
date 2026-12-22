package jp.springcat.filebridge;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.*;

import java.util.*;

import jp.springcat.filebridge.core.Channel;
import jp.springcat.filebridge.core.Core;

public class MainActivity extends Activity {
    static final int PICK = 1;
    Engine eng;
    final Handler h = new Handler(Looper.getMainLooper());
    TextView me, chans, sendLbl, recvLbl, logv;
    ProgressBar sendBar, recvBar;
    final Map<Channel, long[]> last = new WeakHashMap<>();
    long lastTick;
    boolean dark;

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        dark = (getResources().getConfiguration().uiMode & android.content.res.Configuration.UI_MODE_NIGHT_MASK)
                == android.content.res.Configuration.UI_MODE_NIGHT_YES;
        eng = Engine.get(this);
        buildUi();
        if (Build.VERSION.SDK_INT < 29 && checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) != PackageManager.PERMISSION_GRANTED)
            requestPermissions(new String[]{Manifest.permission.WRITE_EXTERNAL_STORAGE}, 2);
        handleShare(getIntent());
    }

    @Override protected void onNewIntent(Intent i) { super.onNewIntent(i); setIntent(i); handleShare(i); eng.usb.scan(); }
    @Override protected void onResume() { super.onResume(); eng.usb.scan(); h.post(tick); }
    @Override protected void onPause() { super.onPause(); h.removeCallbacks(tick); }

    // ------------------------------------------------------------ UI

    int dp(float v) { return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()); }
    int fg() { return dark ? 0xFFE6E8EB : 0xFF1B1F24; }
    int muted() { return dark ? 0xFF9AA3AD : 0xFF667080; }
    int card() { return dark ? 0xFF1B1E23 : 0xFFFFFFFF; }
    int acc() { return dark ? 0xFF60A5FA : 0xFF2563EB; }

    TextView text(float sp, int color, boolean bold) {
        TextView t = new TextView(this);
        t.setTextSize(sp); t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    LinearLayout card(LinearLayout parent, String title) {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setPadding(dp(14), dp(12), dp(14), dp(12));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(card()); bg.setCornerRadius(dp(10)); bg.setStroke(1, dark ? 0xFF2E333A : 0xFFD9DDE3);
        c.setBackground(bg);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.bottomMargin = dp(12);
        parent.addView(c, lp);
        if (title != null) { TextView t = text(13, muted(), true); t.setText(title); c.addView(t); }
        return c;
    }

    Button button(String label, boolean primary, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(label); b.setAllCaps(false); b.setTextSize(14);
        GradientDrawable bg = new GradientDrawable();
        bg.setCornerRadius(dp(8));
        if (primary) { bg.setColor(acc()); b.setTextColor(Color.WHITE); }
        else { bg.setColor(Color.TRANSPARENT); bg.setStroke(dp(1), acc()); b.setTextColor(acc()); }
        b.setBackground(bg);
        b.setOnClickListener(l);
        return b;
    }

    LinearLayout row(LinearLayout parent, Button... bs) {
        LinearLayout r = new LinearLayout(this);
        r.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < bs.length; i++) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(46), 1);
            if (i > 0) lp.leftMargin = dp(8);
            r.addView(bs[i], lp);
        }
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = dp(8);
        parent.addView(r, lp);
        return r;
    }

    ProgressBar bar(LinearLayout parent) {
        ProgressBar p = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        p.setMax(1000);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, dp(10));
        lp.topMargin = dp(6);
        parent.addView(p, lp);
        return p;
    }

    void buildUi() {
        ScrollView sv = new ScrollView(this);
        sv.setBackgroundColor(dark ? 0xFF121417 : 0xFFF6F7F9);
        sv.setFillViewport(true);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(16), dp(20), dp(16), dp(24));
        sv.addView(root);

        TextView title = text(22, fg(), true);
        title.setText("FileBridge");
        root.addView(title);
        me = text(13, muted(), false);
        me.setPadding(0, dp(2), 0, dp(14));
        root.addView(me);

        LinearLayout c1 = card(root, "接続中の経路");
        chans = text(15, fg(), false);
        chans.setPadding(0, dp(6), 0, 0);
        c1.addView(chans);
        row(c1,
            button("USB再検索", false, new View.OnClickListener() { public void onClick(View v) { eng.usb.rescan(); toast("USBを再検索します"); } }),
            button("IPで接続", false, new View.OnClickListener() { public void onClick(View v) { askIp(); } }));

        LinearLayout c2 = card(root, "送信");
        sendLbl = text(14, fg(), false);
        sendLbl.setPadding(0, dp(6), 0, 0);
        c2.addView(sendLbl);
        sendBar = bar(c2);
        row(c2,
            button("ファイルを選んで送る", true, new View.OnClickListener() { public void onClick(View v) { pick(); } }),
            button("中止", false, new View.OnClickListener() { public void onClick(View v) { eng.cancelAll(); } }));

        LinearLayout c3 = card(root, "受信 (保存先: ダウンロード/FileBridge)");
        recvLbl = text(14, fg(), false);
        recvLbl.setPadding(0, dp(6), 0, 0);
        c3.addView(recvLbl);
        recvBar = bar(c3);

        LinearLayout c4 = card(root, "つなぎ方");
        TextView help = text(13, muted(), false);
        help.setText("両方の端末でこのアプリを開いておきます。\n"
            + "① USB: OTGアダプタ等でケーブル接続 → 許可ダイアログで「OK」。相手側に「FileBridge を開きますか」と出たら「OK」。\n"
            + "② テザリング: 片方でWi-Fiテザリング(アクセスポイント)をON、もう片方をそのWi-Fiに接続。\n"
            + "両方つながると、2本の経路を同時に使って送ります(速い経路ほど多く運びます)。片方が切れても残りで送り切ります。\n"
            + "自動で見つからないときは、相手画面のIPを「IPで接続」に入れてください。");
        c4.addView(help);

        LinearLayout c5 = card(root, "ログ");
        logv = text(12, fg(), false);
        logv.setTypeface(Typeface.MONOSPACE);
        c5.addView(logv);

        setContentView(sv);
    }

    final Runnable tick = new Runnable() {
        public void run() { refresh(); h.postDelayed(this, 500); }
    };

    void refresh() {
        long now = System.currentTimeMillis();
        double dt = lastTick == 0 ? 0.5 : (now - lastTick) / 1000.0;
        lastTick = now;

        StringBuilder m = new StringBuilder("この端末: " + Build.MODEL);
        for (String a : Net.myAddresses()) m.append("\n").append(a);
        me.setText(m);

        StringBuilder sb = new StringBuilder();
        for (Channel c : eng.core.channels) {
            long t = c.tx.get() + c.rx.get();
            long[] prev = last.get(c);
            double sp = prev == null ? 0 : (t - prev[0]) / dt;
            last.put(c, new long[]{t});
            if (sb.length() > 0) sb.append('\n');
            sb.append(c.isReady() ? "● " : "○ ").append(c.label);
            if (c.isReady()) sb.append("  ⇄ ").append(c.peerName).append("  ").append(Core.human((long) sp)).append("/s");
            else sb.append("  (相手の応答待ち)");
        }
        chans.setText(sb.length() == 0 ? "まだ接続がありません" : sb);

        Core.Outgoing o = eng.core.sending();
        int q = eng.queued.get();
        if (o != null) {
            long el = Math.max(1, now - o.started);
            double bps = o.ackedBytes * 1000.0 / el;
            String eta = bps > 0 ? fmtTime((long) ((o.size - o.ackedBytes) / bps)) : "--";
            sendLbl.setText(o.name + "\n" + Core.human(o.ackedBytes) + " / " + Core.human(o.size)
                + "   " + Core.human((long) bps) + "/s   残り " + eta
                + "\n使用中の経路: " + o.channelCount() + (q > 1 ? "   待ち: " + (q - 1) + "件" : "")
                + (o.channelCount() == 0 ? "\n接続を待っています…" : ""));
            sendBar.setProgress(o.size == 0 ? 1000 : (int) (o.ackedBytes * 1000 / o.size));
        } else {
            sendLbl.setText(q > 0 ? "準備中…" : "送信していません (共有メニューからも送れます)");
            sendBar.setProgress(0);
        }

        List<Core.Incoming> rs = eng.core.receiving();
        if (!rs.isEmpty()) {
            StringBuilder r = new StringBuilder();
            long sum = 0, tot = 0;
            for (Core.Incoming i : rs) {
                double bps = i.bytes * 1000.0 / Math.max(1, now - i.started);
                if (r.length() > 0) r.append('\n');
                r.append(i.name).append("\n").append(Core.human(i.bytes)).append(" / ").append(Core.human(i.size))
                 .append("   ").append(Core.human((long) bps)).append("/s");
                sum += i.bytes; tot += i.size;
            }
            recvLbl.setText(r);
            recvBar.setProgress(tot == 0 ? 0 : (int) (sum * 1000 / tot));
        } else {
            recvLbl.setText("受信待ち");
            recvBar.setProgress(0);
        }
        logv.setText(eng.logText());
    }

    static String fmtTime(long s) {
        if (s < 60) return s + "秒";
        if (s < 3600) return (s / 60) + "分" + (s % 60) + "秒";
        return (s / 3600) + "時間" + (s % 3600 / 60) + "分";
    }

    void toast(String s) { Toast.makeText(this, s, Toast.LENGTH_SHORT).show(); }

    void askIp() {
        final EditText et = new EditText(this);
        et.setHint("例: 192.168.43.1");
        et.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        et.setGravity(Gravity.CENTER);
        new AlertDialog.Builder(this).setTitle("相手のIPアドレス").setView(et)
            .setPositiveButton("接続", new DialogInterface.OnClickListener() {
                public void onClick(DialogInterface d, int w) {
                    String ip = et.getText().toString().trim();
                    if (!ip.isEmpty()) { eng.net.connect(ip, true); toast("接続中: " + ip); }
                }
            }).setNegativeButton("キャンセル", null).show();
    }

    // ------------------------------------------------------------ files

    void pick() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        startActivityForResult(i, PICK);
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req != PICK || res != RESULT_OK || data == null) return;
        List<Uri> l = new ArrayList<>();
        ClipData cd = data.getClipData();
        if (cd != null) for (int i = 0; i < cd.getItemCount(); i++) l.add(cd.getItemAt(i).getUri());
        else if (data.getData() != null) l.add(data.getData());
        if (!l.isEmpty()) { eng.sendUris(l); toast(l.size() + "件を送信キューに追加"); }
    }

    void handleShare(Intent i) {
        if (i == null) return;
        List<Uri> l = new ArrayList<>();
        if (Intent.ACTION_SEND.equals(i.getAction())) {
            Uri u = i.getParcelableExtra(Intent.EXTRA_STREAM);
            if (u != null) l.add(u);
        } else if (Intent.ACTION_SEND_MULTIPLE.equals(i.getAction())) {
            ArrayList<Uri> us = i.getParcelableArrayListExtra(Intent.EXTRA_STREAM);
            if (us != null) l.addAll(us);
        }
        if (!l.isEmpty()) {
            eng.sendUris(l);
            toast(l.size() + "件を送信キューに追加");
            i.setAction(Intent.ACTION_MAIN); // 再表示で二重送信しない
        }
    }
}
