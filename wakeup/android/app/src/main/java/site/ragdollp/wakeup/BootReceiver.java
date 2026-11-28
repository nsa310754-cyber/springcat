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
        if (AlarmService.isRinging(c)) {
            if (boot) {
                // 電源を切って起動した = 電源ボタンを長押しして起きているので、鳴動は終了扱い
                AlarmService.clearRinging(c);
                Scheduler.onDismissed(c, Store.prefs(c).getInt("ringingId", 0));
            } else {
                // アップデート・時刻変更では鳴動を続ける
                c.startForegroundService(new Intent(c, AlarmService.class).setAction(AlarmService.ACTION_RESUME));
            }
        } else {
            Scheduler.scheduleNext(c);
        }
    }
}
