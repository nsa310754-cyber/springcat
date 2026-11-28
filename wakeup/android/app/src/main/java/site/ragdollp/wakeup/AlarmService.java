package site.ragdollp.wakeup;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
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
 * 鳴動本体。問題を解いて ACTION_DISMISS が来るまで、音量を MAX に固定して鳴らし続ける。
 * 殺されても START_STICKY / root ガード / 起動時の BootReceiver で鳴動を再開する。
 */
public class AlarmService extends Service {
    static final String ACTION_FIRE = "site.ragdollp.wakeup.action.FIRE";
    static final String ACTION_RESUME = "site.ragdollp.wakeup.action.RESUME";
    static final String ACTION_DISMISS = "site.ragdollp.wakeup.action.DISMISS";

    private static final String CHANNEL = "alarm";
    private static final int NOTIFY_ID = 1;
    private static final long TICK_MS = 1000;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private MediaPlayer player;
    private PowerManager.WakeLock wakeLock;
    private AudioManager audio;
    private AudioFocusRequest focus;
    private boolean ringing;
    private int ticks;

    static File ringingFlag(Context c) {
        return new File(Store.guardDir(c), "ringing");
    }

    static boolean isRinging(Context c) {
        return ringingFlag(c).exists();
    }

    @Override
    public IBinder onBind(Intent intent) { return null; }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent != null ? intent.getAction() : null;
        if (ACTION_DISMISS.equals(action)) {
            // 鳴動画面 (前面) から startService で届くので前面化は不要
            dismiss();
            return START_NOT_STICKY;
        }
        // まず必ず前面化 (startForegroundService から 10 秒以内の義務)
        startForegroundCompat();
        if (ACTION_FIRE.equals(action)) {
            long at = intent.getLongExtra(Scheduler.EXTRA_AT, 0);
            int id = intent.getIntExtra(Scheduler.EXTRA_ID, 0);
            if (!isRinging(this)) {
                if (at > 0 && Store.prefs(this).getLong("lastFiredAt", 0) == at) {
                    // root ガードからの重複起動 (既に鳴らして止めた) は無視
                    stopIfIdle();
                    return START_NOT_STICKY;
                }
                Store.prefs(this).edit().putLong("lastFiredAt", at).putInt("ringingId", id).commit();
                RootGuard.markFired(this, at);
                RootGuard.write(ringingFlag(this), String.valueOf(System.currentTimeMillis()));
            }
        } else if (!isRinging(this)) {
            // RESUME / 再生成 (intent == null) だが鳴動中ではない
            stopIfIdle();
            return START_NOT_STICKY;
        }
        startRinging();
        return START_STICKY;
    }

    private void stopIfIdle() {
        if (!ringing) {
            stopForeground(STOP_FOREGROUND_REMOVE);
            stopSelf();
        }
    }

    private void startForegroundCompat() {
        NotificationManager nm = getSystemService(NotificationManager.class);
        NotificationChannel ch = new NotificationChannel(CHANNEL, "アラーム鳴動", NotificationManager.IMPORTANCE_HIGH);
        ch.setSound(null, null);
        ch.setBypassDnd(true);
        ch.setLockscreenVisibility(Notification.VISIBILITY_PUBLIC);
        nm.createNotificationChannel(ch);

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
        if (Build.VERSION.SDK_INT >= 29) {
            startForeground(NOTIFY_ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
        } else {
            startForeground(NOTIFY_ID, n);
        }
    }

    private void startRinging() {
        if (ringing) return;
        ringing = true;
        audio = getSystemService(AudioManager.class);

        PowerManager pm = getSystemService(PowerManager.class);
        wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "wakeup:ring");
        wakeLock.acquire();

        if (Store.rootEnabled(this)) {
            new Thread(() -> RootShell.run(
                    "cmd notification set_dnd off >/dev/null 2>&1 || settings put global zen_mode 0")).start();
            RootGuard.watch(this);
        }
        forceMaxVolume();
        AudioAttributes attrs = new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_ALARM)
                .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                .build();
        focus = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                .setAudioAttributes(attrs)
                .setOnAudioFocusChangeListener(f -> { /* フォーカスを失っても鳴らし続ける */ })
                .build();
        audio.requestAudioFocus(focus);
        startPlayer(attrs);

        Vibrator v = getSystemService(Vibrator.class);
        if (v != null && v.hasVibrator()) {
            v.vibrate(VibrationEffect.createWaveform(new long[]{0, 800, 400}, 0),
                    new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ALARM).build());
        }
        launchActivity();
        handler.post(tick);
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
                mp.setVolume(1f, 1f);
                mp.prepare();
                mp.start();
                player = mp;
                return;
            } catch (Exception e) {
                mp.release(); // ロック解除前で読めない着信音などは内蔵音にフォールバック
            }
        }
    }

    private void forceMaxVolume() {
        try {
            audio.setStreamVolume(AudioManager.STREAM_ALARM,
                    audio.getStreamMaxVolume(AudioManager.STREAM_ALARM), 0);
        } catch (SecurityException ignored) {
            // おやすみモード中で音量変更が拒否された (root なら解除される)
        }
    }

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            if (!ringing) return;
            ticks++;
            // ボタンで音量を下げても 1 秒以内に MAX へ戻す
            forceMaxVolume();
            if (player == null || !player.isPlaying()) {
                if (player != null) player.release();
                player = null;
                startPlayer(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ALARM)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build());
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
        ringingFlag(this).delete();
        stopRinging();
        if (id != Scheduler.TEST_ID) Scheduler.onDismissed(this, id);
        else Scheduler.scheduleNext(this);
        stopForeground(STOP_FOREGROUND_REMOVE);
        stopSelf();
    }

    private void stopRinging() {
        ringing = false;
        handler.removeCallbacks(tick);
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
