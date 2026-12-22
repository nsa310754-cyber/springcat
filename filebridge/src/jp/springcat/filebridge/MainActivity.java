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
    static final int PICK = 1, PICK_WEB = 2, PICK_MTP = 3;
    Engine eng;
    final Handler h = new Handler(Looper.getMainLooper());
    TextView me, chans, sendLbl, recvLbl, logv, webLbl, mtpLbl;
    ProgressBar sendBar, recvBar, mtpBar;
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

        LinearLayout c6 = card(root, "相手にアプリがないとき (この端末だけでOK)");
        TextView webT = text(14, fg(), true); webT.setText("Wi-Fi / テザリング → 相手のブラウザ"); webT.setPadding(0, dp(6), 0, 0);
        c6.addView(webT);
        webLbl = text(14, fg(), false);
        webLbl.setTextIsSelectable(true);
        c6.addView(webLbl);
        row(c6,
            button("ブラウザに公開", true, new View.OnClickListener() { public void onClick(View v) { pick(PICK_WEB); } }),
            button("公開を解除", false, new View.OnClickListener() { public void onClick(View v) { eng.web.shared.clear(); toast("公開を解除しました"); } }));
        TextView mtpT = text(14, fg(), true); mtpT.setText("USB → 相手のストレージ (ファイル転送モード)"); mtpT.setPadding(0, dp(16), 0, 0);
        c6.addView(mtpT);
        mtpLbl = text(14, fg(), false);
        c6.addView(mtpLbl);
        mtpBar = bar(c6);
        row(c6,
            button("USBで相手に送る", true, new View.OnClickListener() { public void onClick(View v) {
                if (!eng.mtp.isOpen()) { toast("USB(ファイル転送)が未接続です"); return; } pick(PICK_MTP); } }),
            button("相手から取り込む", false, new View.OnClickListener() { public void onClick(View v) {
                if (!eng.mtp.isOpen()) { toast("USB(ファイル転送)が未接続です"); return; } browse(0, MtpLink.ROOT, new ArrayList<int[]>()); } }));
        row(c6, button("相手にもアプリがある → アプリ同士で接続", false, new View.OnClickListener() { public void onClick(View v) {
                eng.usb.useAppLink(); toast("アプリ同士のUSB接続に切り替えます"); } }));

        LinearLayout c4 = card(root, "つなぎ方");
        TextView help = text(13, muted(), false);
        help.setText("【相手にアプリがない場合】\n"
            + "・Wi-Fi: 両端末を同じテザリングにつなぎ、相手のブラウザで上のURLを開く。相手からのアップロードも、こちらが公開したファイルの保存もできます。\n"
            + "・USB: この端末にOTGで相手をつなぎ、相手のUSB設定を「ファイル転送」にして画面ロックを解除。相手のDownloadフォルダへ直接送れます。\n"
            + "USBとWi-Fiは別々のファイルなら同時に使えます。\n\n"
            + "【両方にアプリがある場合(1つのファイルを2経路に分けて高速送信)】\n"
            + "両方の端末でこのアプリを開いておきます。\n"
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
        // --- 片方だけモード
        StringBuilder w = new StringBuilder("相手のブラウザで開く:");
        List<String> us = eng.web.urls();
        if (us.isEmpty()) w.append("\n(Wi-Fi/テザリングにつながっていません)");
        for (String u : us) w.append("\n").append(u);
        w.append("\n公開中: ").append(eng.web.shared.size()).append("件");
        for (WebShare.Transfer t : eng.web.active) {
            w.append("\n").append(t.up ? "↓受信 " : "↑送信 ").append(t.name).append("  ").append(Core.human(t.done));
            if (t.total > 0) w.append(" / ").append(Core.human(t.total)).append(" (").append(t.done * 100 / t.total).append("%)");
            w.append("  ").append(Core.speed(t.done, now - t.start));
        }
        webLbl.setText(w);

        MtpLink mt = eng.mtp;
        if (!mt.isOpen()) {
            mtpLbl.setText("未接続 — OTGで相手をつなぎ、相手のUSB設定を「ファイル転送」に");
            mtpBar.setIndeterminate(false); mtpBar.setProgress(0);
        } else if (mt.busy) {
            long d = mt.jobDone();
            String extra = mt.queued > 1 ? "\n待ち: " + (mt.queued - 1) + "件" : "";
            if (d >= 0 && mt.jobTotal > 0) {
                mtpLbl.setText(mt.jobText + "\n" + Core.human(d) + " / " + Core.human(mt.jobTotal) + "  " + Core.speed(d, now - mt.jobStart) + extra);
                mtpBar.setIndeterminate(false); mtpBar.setProgress((int) (d * 1000 / mt.jobTotal));
            } else {
                mtpLbl.setText(mt.jobText + " (" + Core.human(mt.jobTotal) + ")  経過 " + fmtTime((now - mt.jobStart) / 1000) + extra);
                mtpBar.setIndeterminate(true);
            }
        } else {
            mtpLbl.setText("接続中: " + mt.label);
            mtpBar.setIndeterminate(false); mtpBar.setProgress(0);
        }
        logv.setText(eng.logText());
    }

    /** 相手のストレージを1階層ずつ表示し、ファイルを選ぶと取り込む */
    void browse(final int storage, final int parent, final ArrayList<int[]> stack) {
        Engine.thread("fb-browse", new Runnable() { public void run() {
            try {
                final List<MtpLink.Entry> l = eng.mtp.list(storage, parent);
                h.post(new Runnable() { public void run() { showBrowse(storage, parent, stack, l); } });
            } catch (final Exception ex) {
                h.post(new Runnable() { public void run() { toast("読めません: " + ex.getMessage()); } });
            }
        }});
    }

    void showBrowse(final int storage, final int parent, final ArrayList<int[]> stack, final List<MtpLink.Entry> l) {
        final boolean canUp = !stack.isEmpty();
        List<String> items = new ArrayList<>();
        if (canUp) items.add("⬆ 上へ");
        for (MtpLink.Entry en : l) items.add(en.dir ? "📁 " + en.name : "📄 " + en.name + "  (" + Core.human(en.size) + ")");
        if (l.isEmpty()) items.add("(空のフォルダ)");
        new AlertDialog.Builder(this).setTitle(storage == 0 ? "相手のストレージ" : "相手のファイル (タップで取り込み)")
            .setItems(items.toArray(new String[0]), new DialogInterface.OnClickListener() {
                public void onClick(DialogInterface d, int which) {
                    if (canUp && which == 0) {
                        ArrayList<int[]> st = new ArrayList<>(stack);
                        int[] prev = st.remove(st.size() - 1);
                        browse(prev[0], prev[1], st);
                        return;
                    }
                    int i = which - (canUp ? 1 : 0);
                    if (i < 0 || i >= l.size()) return;
                    MtpLink.Entry en = l.get(i);
                    if (en.dir) {
                        ArrayList<int[]> st = new ArrayList<>(stack);
                        st.add(new int[]{storage, parent});
                        browse(en.storage, en.handle, st);
                    } else {
                        eng.mtp.importEntry(en);
                        toast("取り込みます: " + en.name);
                    }
                }
            }).setNegativeButton("閉じる", null).show();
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

    void pick() { pick(PICK); }

    void pick(int code) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        startActivityForResult(i, code);
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (res != RESULT_OK || data == null) return;
        List<Uri> l = new ArrayList<>();
        ClipData cd = data.getClipData();
        if (cd != null) for (int i = 0; i < cd.getItemCount(); i++) l.add(cd.getItemAt(i).getUri());
        else if (data.getData() != null) l.add(data.getData());
        if (l.isEmpty()) return;
        if (req == PICK_WEB) { eng.web.publish(l); toast(l.size() + "件をブラウザに公開"); }
        else if (req == PICK_MTP) { eng.mtp.sendUris(l); toast(l.size() + "件をUSBで送ります"); }
        else { eng.sendUris(l); toast(l.size() + "件を送信キューに追加"); }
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
