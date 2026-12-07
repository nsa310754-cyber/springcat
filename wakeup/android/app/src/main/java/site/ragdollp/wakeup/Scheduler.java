package site.ragdollp.wakeup;

import android.app.AlarmManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;

import java.util.List;

/** 次に鳴るアラーム 1 件だけを AlarmManager (+ root ガード) に登録する。 */
final class Scheduler {
    static final String EXTRA_AT = "at";
    static final String EXTRA_ID = "id";
    static final int TEST_ID = -1;

    private Scheduler() {}

    /** 次回のアラーム。無ければ null。[0]=時刻ms, [1]=id */
    static long[] next(Context c) {
        long now = System.currentTimeMillis();
        long[] best = null;
        for (Store.Alarm a : Store.load(c)) {
            if (!a.enabled) continue;
            long t = a.nextAfter(now);
            if (best == null || t < best[0]) best = new long[]{t, a.id};
        }
        return best;
    }

    static void scheduleNext(Context c) {
        AlarmManager am = c.getSystemService(AlarmManager.class);
        PendingIntent fire = fireIntent(c, 0, 0, 0);
        long[] n = next(c);
        if (n == null) {
            am.cancel(fire);
            RootGuard.disarm(c);
            return;
        }
        fire = fireIntent(c, 0, n[0], (int) n[1]);
        PendingIntent show = PendingIntent.getActivity(c, 0, new Intent(c, MainActivity.class),
                PendingIntent.FLAG_IMMUTABLE);
        // setAlarmClock は Doze 中でも正確に鳴り、ステータスバーに時計アイコンが出る
        try {
            am.setAlarmClock(new AlarmManager.AlarmClockInfo(n[0], show), fire);
        } catch (SecurityException e) {
            // 「アラームとリマインダー」が許可されていない。権限チェック欄で案内する
        }
        RootGuard.arm(c, n[0], (int) n[1]);
    }

    static void scheduleTest(Context c, long at) {
        AlarmManager am = c.getSystemService(AlarmManager.class);
        try {
            am.setAlarmClock(new AlarmManager.AlarmClockInfo(at, null), fireIntent(c, 1, at, TEST_ID));
        } catch (SecurityException ignored) {
        }
    }

    private static PendingIntent fireIntent(Context c, int req, long at, int id) {
        Intent i = new Intent(c, AlarmReceiver.class).putExtra(EXTRA_AT, at).putExtra(EXTRA_ID, id);
        return PendingIntent.getBroadcast(c, req, i,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
    }

    /** 1 回のみのアラームが鳴り終わったら無効化。 */
    static void onDismissed(Context c, int id) {
        List<Store.Alarm> list = Store.load(c);
        for (Store.Alarm a : list) if (a.id == id && a.days == 0) a.enabled = false;
        Store.save(c, list);
        scheduleNext(c);
    }
}
