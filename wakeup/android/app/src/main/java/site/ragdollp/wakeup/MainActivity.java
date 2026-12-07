package site.ragdollp.wakeup;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.app.TimePickerDialog;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.media.AudioAttributes;
import android.media.AudioManager;
import android.media.MediaPlayer;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.List;
import java.util.Locale;

public class MainActivity extends Activity {
    private final Handler main = new Handler(Looper.getMainLooper());
    private TextView nextText;
    private TextView rootText;
    private LinearLayout permView;
    private LinearLayout listView;
    private Button problemsButton;
    private Button soundButton;
    private Button volumeButton;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        int pad = dp(16);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("⏰ 絶対起きるアラーム");
        title.setTextSize(22);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);

        nextText = new TextView(this);
        nextText.setTextSize(16);
        nextText.setPadding(0, dp(8), 0, dp(8));
        root.addView(nextText);

        // 権限チェック: 足りないものだけ赤字 + 設定ボタンで表示
        permView = new LinearLayout(this);
        permView.setOrientation(LinearLayout.VERTICAL);
        root.addView(permView);

        listView = new LinearLayout(this);
        listView.setOrientation(LinearLayout.VERTICAL);
        root.addView(listView);

        root.addView(button("＋ アラームを追加", v -> addAlarm()));
        root.addView(button("🔔 テスト (10 秒後に鳴らす)", v -> testAlarm()));

        TextView settings = new TextView(this);
        settings.setText("設定");
        settings.setTypeface(Typeface.DEFAULT_BOLD);
        settings.setPadding(0, dp(16), 0, 0);
        root.addView(settings);
        problemsButton = button("", v -> chooseProblems());
        soundButton = button("", v -> chooseSound());
        root.addView(problemsButton);
        root.addView(soundButton);
        volumeButton = button("", v -> chooseVolume());
        root.addView(volumeButton);

        rootText = new TextView(this);
        rootText.setPadding(0, dp(16), 0, dp(4));
        root.addView(rootText);
        root.addView(button("# root で権限を一括設定して有効化", v -> setupRoot()));
        Button off = button("root 機能を無効にする", v -> {
            Store.prefs(this).edit().putBoolean("root", false).commit();
            Scheduler.scheduleNext(this);
            refresh();
        });
        root.addView(off);

        TextView help = new TextView(this);
        help.setTextSize(12);
        help.setPadding(0, dp(16), 0, 0);
        help.setText("鳴動中は音量が 1 秒ごとに設定音量 (既定は MAX) へ戻され、計算問題を解くまで止まりません。"
                + "「音量を 0 にする」で 5 分だけ黙らせられますが、解かないとまた設定音量で鳴ります。\n"
                + "時刻になった時にスマホを操作中なら、鳴らさずに「朝になりました」の通知だけ出します。"
                + "画面がついていても、直前 5 分間触られていなければ普通に鳴ります"
                + "(root なしの場合は「画面オン かつ ロック解除中」を操作中とみなします)。\n"
                + "root を有効にすると: おやすみモードの強制解除、アプリを強制停止されても root の見張りが"
                + "数秒で鳴動を再開、強制停止でアラーム予約が消えても設定時刻に鳴らす保険、"
                + "鳴動画面を閉じても前面に戻す、などが働きます。\n"
                + "鳴動中に再起動すると、起動後にまた設定音量で鳴ります。鳴動中に電源を切った場合は止まります"
                + "(電源オフ中に過ぎた時刻のアラームも、起動後には鳴らしません)。");
        root.addView(help);

        ScrollView sv = new ScrollView(this);
        sv.setFillViewport(true);
        sv.addView(root);
        setContentView(sv);

        if (Build.VERSION.SDK_INT >= 33
                && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, 0);
        }
        askBatteryExemption();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (AlarmService.isRinging(this)) {
            startActivity(new Intent(this, AlarmActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        }
        refresh();
    }

    private void askBatteryExemption() {
        PowerManager pm = getSystemService(PowerManager.class);
        if (!pm.isIgnoringBatteryOptimizations(getPackageName())) {
            try {
                startActivity(new Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
                        Uri.parse("package:" + getPackageName())));
            } catch (Exception ignored) {
            }
        }
    }

    // ---------------------------------------------------------------- 一覧

    private void refresh() {
        refreshPermissions();
        long[] n = Scheduler.next(this);
        if (n == null) {
            nextText.setText("次のアラーム: なし");
        } else {
            long mins = (n[0] - System.currentTimeMillis() + 59_999) / 60_000;
            nextText.setText("次のアラーム: "
                    + new SimpleDateFormat("M/d(E) H:mm", Locale.JAPAN).format(new Date(n[0]))
                    + String.format(Locale.JAPAN, "  (あと %d時間%d分)", mins / 60, mins % 60));
        }

        listView.removeAllViews();
        List<Store.Alarm> list = Store.load(this);
        if (list.isEmpty()) {
            TextView empty = new TextView(this);
            empty.setText("アラームがありません");
            empty.setPadding(0, dp(8), 0, dp(8));
            listView.addView(empty);
        }
        for (Store.Alarm a : list) listView.addView(row(a));

        problemsButton.setText("止めるのに必要な問題数: " + Store.problems(this) + " 問");
        soundButton.setText("アラーム音: " + (Store.SOUND_SYSTEM.equals(Store.sound(this))
                ? "端末のアラーム音" : "内蔵ビープ (大きめ)"));
        volumeButton.setText("鳴動時の音量: " + Store.volumeText(this));
        rootText.setText(Store.rootEnabled(this) ? "root: ✅ 有効" : "root: 無効 (root なしでも設定音量で鳴ります)");
    }

    private void refreshPermissions() {
        permView.removeAllViews();
        List<Permissions.Item> items = Permissions.check(this);
        boolean allOk = true;
        for (Permissions.Item it : items) allOk &= it.ok;
        TextView head = new TextView(this);
        head.setTypeface(Typeface.DEFAULT_BOLD);
        head.setPadding(0, dp(4), 0, dp(4));
        head.setText(allOk ? "権限チェック: ✅ すべて OK" : "権限チェック: ⚠️ 足りない権限があります (時間どおりに鳴らない原因になります)");
        head.setTextColor(allOk ? 0xFF2E7D32 : 0xFFD32F2F);
        permView.addView(head);
        for (Permissions.Item it : items) {
            if (it.ok) continue;
            permView.addView(button("❌ " + it.name + " → 設定する", v -> it.fix.run()));
        }
    }

    private View row(Store.Alarm a) {
        LinearLayout r = new LinearLayout(this);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(0, dp(6), 0, dp(6));

        TextView time = new TextView(this);
        time.setText(a.timeText());
        time.setTextSize(36);
        time.setAlpha(a.enabled ? 1f : 0.4f);
        r.addView(time);

        TextView days = new TextView(this);
        days.setText("  " + a.daysText());
        days.setTextSize(16);
        r.addView(days, new LinearLayout.LayoutParams(0, -2, 1f));

        Switch sw = new Switch(this);
        sw.setChecked(a.enabled);
        sw.setOnCheckedChangeListener((b, on) -> update(a.id, x -> x.enabled = on));
        r.addView(sw);

        r.setOnClickListener(v -> editAlarm(a));
        return r;
    }

    private interface Edit { void apply(Store.Alarm a); }

    private void update(int id, Edit e) {
        List<Store.Alarm> list = Store.load(this);
        for (Store.Alarm a : list) if (a.id == id) e.apply(a);
        Store.save(this, list);
        Scheduler.scheduleNext(this);
        refresh();
    }

    // ---------------------------------------------------------------- 追加・編集

    private void addAlarm() {
        new TimePickerDialog(this, (tp, h, m) -> chooseDays(0, d -> {
            Store.Alarm a = new Store.Alarm();
            a.id = Store.newId(this);
            a.hour = h;
            a.minute = m;
            a.days = d;
            List<Store.Alarm> list = Store.load(this);
            list.add(a);
            Store.save(this, list);
            Scheduler.scheduleNext(this);
            refresh();
            long mins = (a.nextAfter(System.currentTimeMillis()) - System.currentTimeMillis() + 59_999) / 60_000;
            Toast.makeText(this, String.format(Locale.JAPAN, "%d時間%d分後に鳴ります", mins / 60, mins % 60),
                    Toast.LENGTH_LONG).show();
        }), 7, 0, true).show();
    }

    private void editAlarm(Store.Alarm a) {
        new AlertDialog.Builder(this)
                .setTitle(a.timeText() + "  " + a.daysText())
                .setItems(new String[]{"時刻を変更", "曜日を変更", "削除"}, (d, which) -> {
                    if (which == 0) {
                        new TimePickerDialog(this, (tp, h, m) -> update(a.id, x -> {
                            x.hour = h;
                            x.minute = m;
                            x.enabled = true;
                        }), a.hour, a.minute, true).show();
                    } else if (which == 1) {
                        chooseDays(a.days, days -> update(a.id, x -> x.days = days));
                    } else {
                        List<Store.Alarm> list = Store.load(this);
                        list.removeIf(x -> x.id == a.id);
                        Store.save(this, list);
                        Scheduler.scheduleNext(this);
                        refresh();
                    }
                })
                .show();
    }

    private interface DaysResult { void done(int days); }

    private void chooseDays(int initial, DaysResult cb) {
        String[] names = {"日", "月", "火", "水", "木", "金", "土"};
        boolean[] checked = new boolean[7];
        for (int i = 0; i < 7; i++) checked[i] = (initial & (1 << i)) != 0;
        new AlertDialog.Builder(this)
                .setTitle("繰り返す曜日 (何も選ばなければ 1 回のみ)")
                .setMultiChoiceItems(names, checked, (d, i, on) -> checked[i] = on)
                .setPositiveButton("OK", (d, w) -> {
                    int days = 0;
                    for (int i = 0; i < 7; i++) if (checked[i]) days |= 1 << i;
                    cb.done(days);
                })
                .setNeutralButton("毎日", (d, w) -> cb.done(0x7F))
                .show();
    }

    private void testAlarm() {
        new AlertDialog.Builder(this)
                .setTitle("テスト")
                .setMessage("10 秒後に鳴ります。\n"
                        + "・画面を消して待つ (または 5 分以上触らない) → 設定音量で鳴動。テストでも問題を解かないと止まりません\n"
                        + "・スマホを操作したまま待つ → 鳴らさず「朝になりました」の通知だけ")
                .setPositiveButton("鳴らす", (d, w) -> {
                    Scheduler.scheduleTest(this, System.currentTimeMillis() + 10_000);
                    Toast.makeText(this, "10 秒後にアラームの時刻になります", Toast.LENGTH_LONG).show();
                })
                .setNegativeButton("やめる", null)
                .show();
    }

    // ---------------------------------------------------------------- 設定

    private void chooseProblems() {
        String[] items = {"1 問", "3 問", "5 問", "10 問"};
        int[] values = {1, 3, 5, 10};
        new AlertDialog.Builder(this)
                .setTitle("止めるのに必要な問題数")
                .setItems(items, (d, i) -> {
                    Store.prefs(this).edit().putInt("problems", values[i]).commit();
                    refresh();
                })
                .show();
    }

    private void chooseSound() {
        new AlertDialog.Builder(this)
                .setTitle("アラーム音")
                .setItems(new String[]{"内蔵ビープ (大きめ)", "端末のアラーム音"}, (d, i) -> {
                    Store.prefs(this).edit()
                            .putString("sound", i == 0 ? Store.SOUND_BEEP : Store.SOUND_SYSTEM).commit();
                    refresh();
                })
                .show();
    }

    /** 鳴動時の音量をスライダーで選ぶ。「試聴」で実際の大きさを 2 秒鳴らす。 */
    private void chooseVolume() {
        AudioManager am = getSystemService(AudioManager.class);
        int max = am.getStreamMaxVolume(AudioManager.STREAM_ALARM);
        int[] value = {Store.alarmVolume(this)};

        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(24), dp(8), dp(24), 0);
        TextView label = new TextView(this);
        label.setTextSize(18);
        box.addView(label);
        SeekBar bar = new SeekBar(this);
        bar.setMax(max - 1); // 0 は選ばせない (1〜max)
        bar.setProgress(value[0] - 1);
        box.addView(bar);
        Runnable show = () -> label.setText(value[0] >= max ? "音量: MAX (" + max + " / " + max + ")"
                : "音量: " + value[0] + " / " + max);
        show.run();
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            public void onProgressChanged(SeekBar s, int p, boolean user) { value[0] = p + 1; show.run(); }
            public void onStartTrackingTouch(SeekBar s) {}
            public void onStopTrackingTouch(SeekBar s) {}
        });

        AlertDialog d = new AlertDialog.Builder(this)
                .setTitle("鳴動時の音量")
                .setView(box)
                .setPositiveButton("保存", (x, w) -> {
                    Store.prefs(this).edit().putInt("volume", value[0]).commit();
                    refresh();
                })
                .setNeutralButton("試聴", null)
                .setNegativeButton("キャンセル", null)
                .create();
        d.setOnShowListener(x -> d.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(v -> preview(value[0])));
        d.show();
    }

    /** アラーム音量を一時的に level にして内蔵音を 2 秒鳴らし、元の音量に戻す。 */
    private void preview(int level) {
        AudioManager am = getSystemService(AudioManager.class);
        int before = am.getStreamVolume(AudioManager.STREAM_ALARM);
        MediaPlayer mp = new MediaPlayer();
        try {
            am.setStreamVolume(AudioManager.STREAM_ALARM, level, 0);
            mp.setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ALARM)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build());
            mp.setDataSource(this, Uri.parse("android.resource://" + getPackageName() + "/" + R.raw.beep));
            mp.setLooping(true);
            mp.prepare();
            mp.start();
        } catch (Exception e) {
            mp.release();
            Toast.makeText(this, "試聴できません: " + e.getMessage(), Toast.LENGTH_LONG).show();
            return;
        }
        main.postDelayed(() -> {
            try { mp.stop(); } catch (Exception ignored) {}
            mp.release();
            try { am.setStreamVolume(AudioManager.STREAM_ALARM, before, 0); } catch (Exception ignored) {}
        }, 2000);
    }

    private void setupRoot() {
        rootText.setText("root: 確認中… (su の許可ダイアログが出たら「許可」)");
        new Thread(() -> {
            boolean ok = RootShell.available();
            String log = ok ? RootGuard.grantAll(this) : "";
            main.post(() -> {
                if (!ok) {
                    Toast.makeText(this, "root を取得できません (Magisk / KernelSU で許可してください)",
                            Toast.LENGTH_LONG).show();
                    refresh();
                    return;
                }
                Store.prefs(this).edit().putBoolean("root", true).commit();
                Scheduler.scheduleNext(this);
                refresh();
                new AlertDialog.Builder(this).setTitle("root 設定結果").setMessage(log)
                        .setPositiveButton("OK", null).show();
            });
        }).start();
    }

    private Button button(String label, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setOnClickListener(l);
        return b;
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }
}
