package site.ragdollp.wakeup;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

public class BootReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context c, Intent intent) {
        if (AlarmService.isRinging(c)) {
            // 鳴動中に再起動・アップデートして逃げても、起動したらまた鳴る
            c.startForegroundService(new Intent(c, AlarmService.class).setAction(AlarmService.ACTION_RESUME));
        } else {
            Scheduler.scheduleNext(c);
        }
    }
}
