package site.ragdollp.wakeup;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ServiceInfo;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.media.MediaPlayer;
import android.media.RingtoneManager;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.os.VibrationEffect;
import android.os.Vibrator;

import java.io.File;

/**
 * 鳴動本体。問題を解いて ACTION_DISMISS が来るまで、音量を設定値 (既定は MAX) に固定して鳴らし続ける。
 * 時刻になった時にスマホを操作中なら、鳴らさずに「朝になりました」の通知だけ出す。
 * 殺されても START_STICKY / root ガードで鳴動を再開する。
 * 鳴動中に再起動したら起動後にまた鳴らし、電源オフした場合は止める (PowerCycle)。
 */
public class AlarmService extends Service {
    static final String ACTION_FIRE = "site.ragdollp.wakeup.action.FIRE";
    static final String ACTION_RESUME = "site.ragdollp.wakeup.action.RESUME";
    static final String ACTION_DISMISS = "site.ragdollp.wakeup.action.DISMISS";
    static final String ACTION_MUTE = "site.ragdollp.wakeup.action.MUTE";

    /** 「音量を0にする」で黙る時間。過ぎても問題が解かれていなければ再び設定音量。 */
    static final long MUTE_MS = 5 * 60_000L;

    private static final String CHANNEL = "alarm";
    private static final String CHANNEL_CHECK = "check";
    private static final String CHANNEL_MORNING = "morning";
    private static final int NOTIFY_ID = 1;
    private static final int CHECK_ID = 2;
    private static final int MORNING_ID = 3;
    private static final long TICK_MS = 1000;
    /** 予定時刻よりこれ以上早い発動は誤発動として無視する。 */
    private static final long EARLY_TOLERANCE_MS = 60_000L;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private MediaPlayer player;
    private PowerManager.WakeLock wakeLock;
    private AudioManager audio;
    private AudioFocusRequest focus;
    private boolean ringing;
    private boolean checking;
    private boolean muted;
    private int ticks;
    private PowerCycle.ShutdownReceiver shutdownReceiver;

    static File ringingFlag(Context c) {
        return new File(Store.guardDir(c), "ringing");
    }

    static boolean isRinging(Context c) {
        return ringingFlag(c).exists();
    }

    static void clearRinging(Context c) {
        ringingFlag(c).delete();
        Store.prefs(c).edit().remove("muteUntil").commit();
    }

    /** 消音中なら解除時刻 (ms)、そうでなければ 0。 */
    static long muteUntil(Context c) {
        long t = Store.prefs(c).getLong("muteUntil", 0);
        return t > System.currentTimeMillis() ? t : 0;
    }

    @Override
    public IBinder onBind(Intent intent) { return null; }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent != null ? intent.getAction() : null;
        // 以下 2 つは鳴動画面 (前面) から startService で届くので前面化は不要
        if (ACTION_DISMISS.equals(action)) {
            dismiss();
            return START_NOT_STICKY;
        }
        if (ACTION_MUTE.equals(action)) {
            if (isRinging(this)) {
                Store.prefs(this).edit().putLong("muteUntil", System.currentTimeMillis() + MUTE_MS).commit();
                applyMute();
            }
            return START_STICKY;
        }

        if (ACTION_FIRE.equals(action) && !isRinging(this)) {
            if (checking) return START_STICKY;
            long at = intent.getLongExtra(Scheduler.EXTRA_AT, 0);
            int id = intent.getIntExtra(Scheduler.EXTRA_ID, 0);
            // 判定中は静かな通知で前面化 (startForegroundService から 10 秒以内の義務)
            startForegroundWith(CHECK_ID, checkNotification());
            if (at > 0 && Store.prefs(this).getLong("lastFiredAt", 0) == at) {
                // root ガードからの重複起動 (既に鳴らして止めた) は無視
                stopIfIdle();
                return START_NOT_STICKY;
            }
            if (at - System.currentTimeMillis() > EARLY_TOLERANCE_MS) {
                // 予定より明らかに早い発動 (原因を問わず) は鳴らさず、予約し直す
                Scheduler.scheduleNext(this);
                stopIfIdle();
                return START_NOT_STICKY;
            }
            Store.prefs(this).edit().putLong("lastFiredAt", at).putInt("ringingId", id)
                    .remove("muteUntil").commit();
            PowerCycle.clear(this);
            RootGuard.markFired(this, at);
            checking = true;
            new Thread(() -> {
                boolean active = UserActivity.isActive(this);
                handler.post(() -> {
                    checking = false;
                    if (active) {
                        // 操作中 = もう起きている。鳴らさず通知だけ
                        showMorningNotification();
                        Scheduler.onDismissed(this, id);
                        stopIfIdle();
                    } else {
                        RootGuard.write(ringingFlag(this), String.valueOf(System.currentTimeMillis()));
                        startRinging();
                    }
                });
            }).start();
            return START_STICKY;
        }

        if (!isRinging(this)) {
            // RESUME / 再生成 (intent == null) だが鳴動中ではない
            startForegroundWith(CHECK_ID, checkNotification());
            stopIfIdle();
            return START_NOT_STICKY;
        }
        startRinging();
        return START_STICKY;
    }

    private void stopIfIdle() {
        if (!ringing && !checking) {
            stopForeground(STOP_FOREGROUND_REMOVE);
            stopSelf();
        }
    }

    // ---------------------------------------------------------------- 通知

    private void createChannels() {
        NotificationManager nm = getSystemService(NotificationManager.class);
        NotificationChannel ch = new NotificationChannel(CHANNEL, "アラーム鳴動", NotificationManager.IMPORTANCE_HIGH);
        ch.setSound(null, null);
        ch.setBypassDnd(true);
        ch.setLockscreenVisibility(Notification.VISIBILITY_PUBLIC);
        nm.createNotificationChannel(ch);
        NotificationChannel check = new NotificationChannel(CHANNEL_CHECK, "アラーム準備", NotificationManager.IMPORTANCE_MIN);
        check.setSound(null, null);
        nm.createNotificationChannel(check);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL_MORNING, "朝のお知らせ",
                NotificationManager.IMPORTANCE_HIGH));
    }

    private Notification checkNotification() {
        createChannels();
        return new Notification.Builder(this, CHANNEL_CHECK)
                .setSmallIcon(android.R.drawable.ic_lock_idle_alarm)
                .setContentTitle("アラームの時刻です")
                .build();
    }

    private void startForegroundWith(int id, Notification n) {
        if (Build.VERSION.SDK_INT >= 29) {
            startForeground(id, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
        } else {
            startForeground(id, n);
        }
    }

    private void startAlarmForeground() {
        createChannels();
        Intent open = new Intent(this, AlarmActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        PendingIntent pi = PendingIntent.getActivity(this, 0, open,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        Notification n = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(android.R.drawable.ic_lock_idle_alarm)
                .setContentTitle("⏰ 起きる時間です")
                .setContentText("問題を解くまで止まりません")
                .setCategory(Notification.CATEGORY_ALARM)
                .setVisibility(Notification.VISIBILITY_PUBLIC)
                .setOngoing(true)
                .setContentIntent(pi)
                .setFullScreenIntent(pi, true)
                .build();
        // 別 ID で出し直すことで全画面通知として扱われる
        startForegroundWith(NOTIFY_ID, n);
        getSystemService(NotificationManager.class).cancel(CHECK_ID);
    }

    private void showMorningNotification() {
        createChannels();
        PendingIntent pi = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class),
                PendingIntent.FLAG_IMMUTABLE);
        Notification n = new Notification.Builder(this, CHANNEL_MORNING)
                .setSmallIcon(android.R.drawable.ic_lock_idle_alarm)
                .setContentTitle("朝になりました")
                .setContentText("スマホを操作中だったのでアラームは鳴らしませんでした")
                .setCategory(Notification.CATEGORY_REMINDER)
                .setContentIntent(pi)
                .setAutoCancel(true)
                .build();
        getSystemService(NotificationManager.class).notify(MORNING_ID, n);
    }

    // ---------------------------------------------------------------- 鳴動

    private void startRinging() {
        if (ringing) return;
        ringing = true;
        startAlarmForeground();
        shutdownReceiver = new PowerCycle.ShutdownReceiver();
        IntentFilter shutdown = new IntentFilter(Intent.ACTION_SHUTDOWN);
        if (Build.VERSION.SDK_INT >= 33) {
            registerReceiver(shutdownReceiver, shutdown, Context.RECEIVER_NOT_EXPORTED);
        } else {
            registerReceiver(shutdownReceiver, shutdown);
        }
        audio = getSystemService(AudioManager.class);

        PowerManager pm = getSystemService(PowerManager.class);
        wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "wakeup:ring");
        wakeLock.acquire();

        if (Store.rootEnabled(this)) {
            new Thread(() -> RootShell.run(
                    "cmd notification set_dnd off >/dev/null 2>&1 || settings put global zen_mode 0")).start();
            RootGuard.watch(this);
        }
        AudioAttributes attrs = alarmAttrs();
        focus = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                .setAudioAttributes(attrs)
                .setOnAudioFocusChangeListener(f -> { /* フォーカスを失っても鳴らし続ける */ })
                .build();
        audio.requestAudioFocus(focus);
        startPlayer(attrs);
        // 消音中に再起動された場合 (アプリが殺されて root が復活させた等) は消音を引き継ぐ
        muted = false;
        if (muteUntil(this) > 0) applyMute();
        else unmute();
        launchActivity();
        handler.post(tick);
    }

    private static AudioAttributes alarmAttrs() {
        return new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_ALARM)
                .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                .build();
    }

    private void startPlayer(AudioAttributes attrs) {
        Uri beep = Uri.parse("android.resource://" + getPackageName() + "/" + R.raw.beep);
        Uri[] candidates = Store.SOUND_SYSTEM.equals(Store.sound(this))
                ? new Uri[]{RingtoneManager.getDefaultUri(RingtoneManager.TYPE_ALARM),
                            RingtoneManager.getDefaultUri(RingtoneManager.TYPE_RINGTONE), beep}
                : new Uri[]{beep};
        for (Uri u : candidates) {
            if (u == null) continue;
            MediaPlayer mp = new MediaPlayer();
            try {
                mp.setAudioAttributes(attrs);
                mp.setDataSource(this, u);
                mp.setLooping(true);
                float v = muted ? 0f : 1f;
                mp.setVolume(v, v);
                mp.prepare();
                mp.start();
                player = mp;
                return;
            } catch (Exception e) {
                mp.release(); // ロック解除前で読めない着信音などは内蔵音にフォールバック
            }
        }
    }

    /** 音もバイブも止める (再生は続けるので解除すると即座に鳴る)。 */
    private void applyMute() {
        muted = true;
        if (player != null) player.setVolume(0f, 0f);
        Vibrator v = getSystemService(Vibrator.class);
        if (v != null) v.cancel();
    }

    private void unmute() {
        muted = false;
        forceVolume();
        if (player != null) player.setVolume(1f, 1f);
        Vibrator v = getSystemService(Vibrator.class);
        if (v != null && v.hasVibrator()) {
            v.vibrate(VibrationEffect.createWaveform(new long[]{0, 800, 400}, 0),
                    new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ALARM).build());
        }
    }

    private void forceVolume() {
        try {
            audio.setStreamVolume(AudioManager.STREAM_ALARM, Store.alarmVolume(this), 0);
        } catch (SecurityException ignored) {
            // おやすみモード中で音量変更が拒否された (root なら解除される)
        }
    }

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            if (!ringing) return;
            ticks++;
            if (muted) {
                // 5 分たっても問題が解かれていなければ再び設定音量
                if (muteUntil(AlarmService.this) == 0) unmute();
            } else {
                // ボタンで音量を変えても 1 秒以内に設定音量へ戻す
                forceVolume();
            }
            if (player == null || !player.isPlaying()) {
                if (player != null) player.release();
                player = null;
                startPlayer(alarmAttrs());
            }
            // 鳴動画面から逃げたら 3 秒ごとに前面へ戻す
            if (!AlarmActivity.visible && ticks % 3 == 0) launchActivity();
            handler.postDelayed(this, TICK_MS);
        }
    };

    private void launchActivity() {
        try {
            startActivity(new Intent(this, AlarmActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT));
        } catch (Exception ignored) {
        }
        if (Store.rootEnabled(this) && !AlarmActivity.visible) {
            // バックグラウンドからの画面起動が OS に止められる場合の保険
            new Thread(() -> RootShell.run("am start -n " + getPackageName() + "/.AlarmActivity")).start();
        }
    }

    private void dismiss() {
        int id = Store.prefs(this).getInt("ringingId", 0);
        clearRinging(this);
        PowerCycle.clear(this);
        stopRinging();
        Scheduler.onDismissed(this, id);
        stopForeground(STOP_FOREGROUND_REMOVE);
        stopSelf();
    }

    private void stopRinging() {
        ringing = false;
        handler.removeCallbacks(tick);
        if (shutdownReceiver != null) {
            unregisterReceiver(shutdownReceiver);
            shutdownReceiver = null;
        }
        if (player != null) {
            try { player.stop(); } catch (Exception ignored) {}
            player.release();
            player = null;
        }
        Vibrator v = getSystemService(Vibrator.class);
        if (v != null) v.cancel();
        if (audio != null && focus != null) audio.abandonAudioFocusRequest(focus);
        if (wakeLock != null && wakeLock.isHeld()) wakeLock.release();
    }

    @Override
    public void onDestroy() {
        stopRinging();
        super.onDestroy();
    }
}
