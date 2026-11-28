package site.ragdollp.wakeup;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

public class BootReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context c, Intent intent) {
        String action = intent.getAction();
        boolean boot = Intent.ACTION_BOOT_COMPLETED.equals(action)
                || Intent.ACTION_LOCKED_BOOT_COMPLETED.equals(action);
        if (!AlarmService.isRinging(c)) {
            // 電源オフ中に過ぎたアラームは鳴らさず、次の時刻だけ予約する
            Scheduler.scheduleNext(c);
            return;
        }
        if (!boot) {
            // アップデート・時刻変更では鳴動を続ける
            resume(c);
            return;
        }
        PendingResult pr = goAsync();
        Context app = c.getApplicationContext();
        new Thread(() -> {
            if (PowerCycle.shouldResumeAfterBoot(app)) {
                // 鳴動中に再起動 → 二度寝防止で消音も解除して MAX で鳴らし直す
                Store.prefs(app).edit().remove("muteUntil").commit();
                resume(app);
            } else {
                // 鳴動中に電源オフ → そのまま止める
                AlarmService.clearRinging(app);
                Scheduler.onDismissed(app, Store.prefs(app).getInt("ringingId", 0));
            }
            PowerCycle.clear(app);
            pr.finish();
        }).start();
    }

    private static void resume(Context c) {
        c.startForegroundService(new Intent(c, AlarmService.class).setAction(AlarmService.ACTION_RESUME));
    }
}
