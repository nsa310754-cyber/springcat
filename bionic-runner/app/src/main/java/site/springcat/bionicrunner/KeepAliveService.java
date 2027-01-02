package site.springcat.bionicrunner;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.os.IBinder;

/**
 * 画面の上に表示を出しているあいだや、自動操作のプログラムが動いているあいだ、アプリを生かしておく
 * ための常駐サービス。これが無いと、別のアプリを前面にした時点で Android がこのアプリを止めてしまい、
 * 表示が消えたりプログラムが止まったりする。
 *
 * 動いているあいだは通知を出す (Android の決まり)。通知の「停止」で、表示をすべて消して終わる。
 *
 * タスク (コマンドプロンプトや、窓で動くプログラム) があるあいだも動かす。これが無いと、□ (最近使った
 * アプリ) で別のアプリに切り替えたときに、Android がアプリごとプログラムを一時停止してしまう。
 * パソコンと同じく、プログラムは「タスクの終了」を押すまで動き続ける。
 */
public class KeepAliveService extends Service {

    private static final String CHANNEL = "keepalive";
    private static final String ACTION_STOP = "site.springcat.bionicrunner.STOP_KEEPALIVE";
    private static final String ACTION_STOP_ALL = "site.springcat.bionicrunner.STOP_ALL";
    private static volatile boolean running;
    /** タスク以外 (画面の上の表示・自動操作・インストールなど) のために動かしているか */
    private static volatile boolean wantedByOther;

    static boolean isRunning() {
        return running;
    }

    /** 動いていなければ始める。裏からは始められない端末の状態もあるので、失敗しても先へ進む */
    static void ensureStarted(Context c) {
        wantedByOther = true;
        if (running) return;
        start(c);
    }

    /** タスクがあれば始める (無ければ何もしない)。裏からは始められないので、画面が前にあるときに呼ぶ */
    static void ensureForTasks(Context c) {
        if (!keepForTasks(c)) return;
        if (running) {
            update(c);
            return;
        }
        start(c);
    }

    /** タスクが増えた・減った: 通知の文を直し、タスクもほかの用事も無くなったら止める */
    static void tasksChanged(Context c) {
        if (!running) return;
        if (!keepForTasks(c) && !wantedByOther) {
            c.stopService(new Intent(c, KeepAliveService.class));
        } else {
            update(c);
        }
    }

    /** タスクのために常駐を続けるか (バッテリー最適化モードでは続けない) */
    static boolean keepForTasks(Context c) {
        return !PowerSave.on(c) && taskCount() > 0;
    }

    /** 動いているタスクの数 (コマンドプロンプト・窓で動くプログラム・X11) */
    static int taskCount() {
        return TermTask.running() + (MainActivity.promptListed() ? 1 : 0) + (X11Activity.running() ? 1 : 0)
                + (AppServerActivity.anyRunning() ? 1 : 0);
    }

    private static void start(Context c) {
        try {
            Intent i = new Intent(c, KeepAliveService.class);
            if (Build.VERSION.SDK_INT >= 26) c.startForegroundService(i);
            else c.startService(i);
        } catch (RuntimeException ignored) {
            // 始められなかった: アプリが裏に回ると止められるかもしれないが、前面にいる間は動く
        }
    }

    /** 表示や自動操作のための常駐をやめる。タスクが残っていれば、常駐はタスクのために続ける */
    static void stop(Context c) {
        wantedByOther = false;
        if (keepForTasks(c)) {
            if (running) update(c);
            return;
        }
        c.stopService(new Intent(c, KeepAliveService.class));
    }

    private static void update(Context c) {
        NotificationManager nm = (NotificationManager) c.getSystemService(NOTIFICATION_SERVICE);
        if (nm != null) nm.notify(1, build(c));
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && ACTION_STOP_ALL.equals(intent.getAction())) {
            // 実行中のプログラムをすべて終了 (bot などを、そのコマンドプロンプトへ行かずに止める)
            final Context app = getApplicationContext();
            new Thread(() -> {
                final String msg = StopAll.run(app);
                new android.os.Handler(android.os.Looper.getMainLooper()).post(() ->
                        android.widget.Toast.makeText(app, msg, android.widget.Toast.LENGTH_LONG).show());
            }, "stop-all").start();
            return START_NOT_STICKY;
        }
        if (intent != null && ACTION_STOP.equals(intent.getAction())) {
            Control.stopAll(this); // 表示を消す。このサービスも止まる
            return START_NOT_STICKY;
        }
        Notification n = build(this);
        try {
            if (Build.VERSION.SDK_INT >= 34) {
                startForeground(1, n, android.content.pm.ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
            } else {
                startForeground(1, n);
            }
            running = true;
        } catch (RuntimeException e) {
            stopSelf(); // 裏から始めようとして断られた
        }
        return START_NOT_STICKY;
    }

    /** 常駐の通知。タップするとタスク マネージャー (動いているものの一覧・切り替え・終了) を開く */
    private static Notification build(Context c) {
        NotificationManager nm = (NotificationManager) c.getSystemService(NOTIFICATION_SERVICE);
        if (Build.VERSION.SDK_INT >= 26 && nm != null) {
            NotificationChannel ch = new NotificationChannel(CHANNEL, "実行中のプログラム",
                    NotificationManager.IMPORTANCE_LOW);
            ch.setDescription("プログラムや画面の上への表示が動いているあいだ表示します");
            nm.createNotificationChannel(ch);
        }
        PendingIntent open = PendingIntent.getActivity(c, 0,
                new Intent(c, TaskManagerActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
                PendingIntent.FLAG_IMMUTABLE);
        PendingIntent stop = PendingIntent.getService(c, 1,
                new Intent(c, KeepAliveService.class).setAction(ACTION_STOP),
                PendingIntent.FLAG_IMMUTABLE);
        PendingIntent stopAll = PendingIntent.getService(c, 2,
                new Intent(c, KeepAliveService.class).setAction(ACTION_STOP_ALL),
                PendingIntent.FLAG_IMMUTABLE);
        int tasks = taskCount();
        Notification.Builder b = Build.VERSION.SDK_INT >= 26
                ? new Notification.Builder(c, CHANNEL) : new Notification.Builder(c);
        return b.setSmallIcon(R.drawable.ic_launcher)
                .setContentTitle(tasks > 0 ? "Bionic Runner: " + tasks + " 個のタスクが動いています"
                        : "Bionic Runner: プログラムが動いています")
                .setContentText("タップでタスク マネージャー (切り替え・タスクの終了)。「すべて終了」でまとめて止めます")
                .setContentIntent(open)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .addAction(new Notification.Action.Builder(null, "すべて終了", stopAll).build())
                .addAction(new Notification.Action.Builder(null, "表示だけ停止", stop).build())
                .build();
    }

    @Override
    public void onDestroy() {
        running = false;
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
