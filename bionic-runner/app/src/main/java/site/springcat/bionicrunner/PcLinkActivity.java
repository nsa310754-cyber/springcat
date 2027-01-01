package site.springcat.bionicrunner;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Typeface;
import android.media.projection.MediaProjectionManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

/**
 * パソコンとつなぐ (USB ケーブル、または Wi-Fi (スマホのテザリング・同じ Wi-Fi))。2 つの向きがある:
 *   ・スマホの画面をパソコンに出す: 大きな画面とマウス・キーボードで、スマホのアプリを使う ({@link PcLinkService})
 *   ・パソコンの画面をスマホに出す: スマホからパソコンを操作する ({@link PcViewActivity})
 * パソコンの側は Bionic Runner PC (Windows) の「スマホとつなぐ」。USB デバッグ (adb) でつなぐか、
 * Wi-Fi で、スマホに出る接続コードを打ってつなぐ ({@link PcLinkWifi}・{@link LinkCrypto})。
 */
public class PcLinkActivity extends Activity {

    private static final int REQ_CAPTURE = 1;
    private TextView state;
    private CheckBox high, wifi;
    private Button stop;
    private final Handler h = new Handler(Looper.getMainLooper());
    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            refresh();
            h.postDelayed(this, 1000);
        }
    };

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setBackgroundColor(0xFF0F172A);
        col.setPadding(dp(14), dp(14), dp(14), dp(14));

        TextView head = new TextView(this);
        head.setText("パソコンとつなぐ (USB・Wi-Fi)");
        head.setTextColor(0xFFFFFFFF);
        head.setTextSize(20);
        head.setTypeface(Typeface.DEFAULT_BOLD);
        col.addView(head);

        col.addView(text("スマホとパソコンを USB ケーブルでつないで、スマホのアプリをパソコンの大きな画面とマウス・キーボードで"
                + "使えます。反対に、パソコンをスマホから操作することもできます。\n\n"
                + "はじめに (1 回だけ):\n"
                + "① スマホの「設定」→「デバイス情報」(端末情報) の「ビルド番号」を 7 回押して、開発者向けオプションを出す\n"
                + "② 開発者向けオプションの「USB デバッグ」をオンにする\n"
                + "③ パソコンに Bionic Runner PC を入れ、「スマホとつなぐ」のタブで「adb を入れる」を押す\n"
                + "④ USB ケーブルでつなぎ、スマホに「USB デバッグを許可しますか?」と出たら「許可」\n\n"
                + "つながるのは、USB デバッグを許可したパソコンからだけです (ほかのアプリやネットワークからはつなげません)。"
                + "画面と打った文字はパソコンに渡すだけで、インターネットには送らず、保存もしません。", 13, 0xFFCBD5E1));

        col.addView(text("\nWi-Fi でつなぐ (ケーブル無し)", 16, 0xFFFFFFFF));
        col.addView(text("スマホのテザリング (アクセスポイント) にパソコンをつなぐか、スマホとパソコンを同じ Wi-Fi につなぎます。"
                + "USB デバッグは要りません。\n"
                + "① 下の「テザリングの設定を開く」で、スマホのアクセスポイントをオンにし、パソコンをそこにつなぐ "
                + "(同じ Wi-Fi なら、このままでよい)\n"
                + "② 下の「Wi-Fi でもつなぐ」をオンにして、下のどちらかのボタンを押す\n"
                + "③ パソコンの Bionic Runner PC の「スマホとつなぐ」→「Wi-Fi でつなぐ」で、スマホに出る接続コード (10 文字) を打つ\n\n"
                + "つなげるのは、スマホに出た接続コードを打ったパソコンだけです。コードは 1 回ごと (間違えたときも) に変わります。"
                + "中身 (画面・打った文字) はすべて暗号にして送ります。家庭・テザリングのネットワークの中だけで、インターネットの向こうからは"
                + "つなげません。", 13, 0xFFCBD5E1));
        Button tether = button("テザリングの設定を開く", 0xFF475569);
        tether.setOnClickListener(v -> {
            try {
                startActivity(new Intent("android.settings.TETHER_SETTINGS").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            } catch (RuntimeException e) {
                open(new Intent(Settings.ACTION_WIRELESS_SETTINGS), "「設定」→「ネットワークとインターネット」→「アクセスポイントとテザリング」で開いてください");
            }
        });
        col.addView(tether, full(44));
        wifi = new CheckBox(this);
        wifi.setText("Wi-Fi でもつなぐ (テザリング・同じ Wi-Fi)");
        wifi.setTextColor(0xFFE5E7EB);
        wifi.setChecked(Prefs.pcLinkWifi(this));
        wifi.setOnCheckedChangeListener((v, on) -> {
            Prefs.setPcLinkWifi(this, on);
            if (PcLinkService.running()) {
                Toast.makeText(this, "「止める」を押して、もう一度始めると変わります", Toast.LENGTH_LONG).show();
            }
        });
        col.addView(wifi);

        Button dev = button("開発者向けオプションを開く", 0xFF475569);
        dev.setOnClickListener(v -> open(new Intent(Settings.ACTION_APPLICATION_DEVELOPMENT_SETTINGS),
                "「設定」→「デバイス情報」の「ビルド番号」を 7 回押すと出ます"));
        col.addView(dev, full(44));

        col.addView(text("\nスマホの画面をパソコンに出す (パソコンで操作する)", 16, 0xFFFFFFFF));
        col.addView(text("パソコンのマウスでタップ・スワイプ (右クリックは「戻る」、ホイールはスクロール)、キーボードで文字が"
                + "打てます。操作には、ユーザー補助の「Bionic Runner 自動操作」が要ります。パスワードの欄に打つときは、"
                + "スマホのキーボードを「Bionic Runner のキーボード」にしてください。", 13, 0xFFCBD5E1));
        Button a11y = button("ユーザー補助を開く", 0xFF475569);
        a11y.setOnClickListener(v -> open(new Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS), null));
        col.addView(a11y, full(44));
        high = new CheckBox(this);
        high.setText("きれいな画面 (1920。USB 2.0 だと動きが遅くなります)");
        high.setTextColor(0xFFE5E7EB);
        col.addView(high);
        Button share = button("スマホの画面をパソコンに出す", 0xFF16A34A);
        share.setOnClickListener(v -> startShare());
        col.addView(share, full(52));
        stop = button("止める", 0xFF991B1B);
        stop.setOnClickListener(v -> {
            PcLinkService.stop(this);
            refresh();
        });
        col.addView(stop, full(44));

        col.addView(text("\nパソコンの画面をスマホに出す (スマホで操作する)", 16, 0xFFFFFFFF));
        col.addView(text("指でクリック・ドラッグ、長押しで右クリック、指 2 本で拡大できます。パソコンの側で、"
                + "スマホから操作してよいかを確かめてから始まります。", 13, 0xFFCBD5E1));
        Button view = button("パソコンの画面をスマホに出す", 0xFF2563EB);
        view.setOnClickListener(v -> {
            if (PcLinkService.running()) {
                Toast.makeText(this, "先に「止める」で、スマホの画面を出すのを止めてください", Toast.LENGTH_LONG).show();
                return;
            }
            startActivity(new Intent(this, PcViewActivity.class));
        });
        col.addView(view, full(52));

        state = text("", 14, 0xFFFDE68A);
        state.setPadding(0, dp(12), 0, 0);
        col.addView(state);

        ScrollView sv = new ScrollView(this);
        sv.addView(col);
        setContentView(sv);
    }

    @Override
    protected void onResume() {
        super.onResume();
        h.post(tick);
    }

    @Override
    protected void onPause() {
        h.removeCallbacks(tick);
        super.onPause();
    }

    private void refresh() {
        boolean on = PcLinkService.running();
        stop.setEnabled(on);
        String s = on ? PcLinkService.status : (PcLinkService.status.isEmpty() ? "" : "前回: " + PcLinkService.status);
        String w = on ? PcLinkService.wifiInfo() : "";
        if (!w.isEmpty()) s += "\n" + w;
        String a = BrAccessibilityService.get() == null
                ? "\nユーザー補助「Bionic Runner 自動操作」: オフ (パソコンからは見るだけになります)"
                : "\nユーザー補助「Bionic Runner 自動操作」: オン";
        state.setText(s + a);
    }

    private void startShare() {
        if (PcLinkService.running()) {
            Toast.makeText(this, "もう始まっています", Toast.LENGTH_SHORT).show();
            return;
        }
        if (Build.VERSION.SDK_INT >= 33
                && checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS)
                != android.content.pm.PackageManager.PERMISSION_GRANTED) {
            // 動いているあいだの通知 (止めるボタン) を出すため
            requestPermissions(new String[]{android.Manifest.permission.POST_NOTIFICATIONS}, 2);
        }
        MediaProjectionManager mpm = (MediaProjectionManager) getSystemService(MEDIA_PROJECTION_SERVICE);
        if (mpm == null) {
            Toast.makeText(this, "この端末では画面を録画できません", Toast.LENGTH_LONG).show();
            return;
        }
        // Android が「画面の録画を始めますか」と確かめる (毎回)
        startActivityForResult(mpm.createScreenCaptureIntent(), REQ_CAPTURE);
    }

    @Override
    protected void onActivityResult(int req, int result, Intent data) {
        super.onActivityResult(req, result, data);
        if (req != REQ_CAPTURE) return;
        if (result != RESULT_OK || data == null) {
            Toast.makeText(this, "画面の録画が許可されなかったので、始めませんでした", Toast.LENGTH_LONG).show();
            return;
        }
        Intent i = new Intent(this, PcLinkService.class)
                .putExtra(PcLinkService.EXTRA_CODE, result)
                .putExtra(PcLinkService.EXTRA_DATA, data)
                .putExtra(PcLinkService.EXTRA_HIGH, high.isChecked())
                .putExtra(PcLinkService.EXTRA_WIFI, wifi.isChecked());
        if (Build.VERSION.SDK_INT >= 26) startForegroundService(i);
        else startService(i);
        PcLinkService.status = "始めています";
        refresh();
    }

    private void open(Intent i, String fail) {
        try {
            startActivity(i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        } catch (RuntimeException e) {
            Toast.makeText(this, fail != null ? fail : "開けませんでした", Toast.LENGTH_LONG).show();
        }
    }

    private TextView text(String s, int size, int color) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(size);
        t.setTextColor(color);
        t.setPadding(0, dp(4), 0, dp(6));
        return t;
    }

    private Button button(String label, int color) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(0xFFFFFFFF);
        b.setBackgroundColor(color);
        return b;
    }

    private LinearLayout.LayoutParams full(int h) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(h));
        lp.topMargin = dp(6);
        return lp;
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }
}
