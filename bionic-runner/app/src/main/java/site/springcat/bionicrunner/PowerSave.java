package site.springcat.bionicrunner;

import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.PowerManager;
import android.provider.Settings;

/**
 * バッテリー最適化モード (設定 → システム)。電池の減りを抑えるため、このアプリが裏で続けていることを減らす:
 *   - 常駐 (通知の「◯ 個のタスクが動いています」) を、タスクのためには出さない。裏に回ったタスクは
 *     Android に一時停止・終了されることがある (前に出ている間は動く)
 *   - root の「止めない」の見張り (10 秒ごと) を止める。「止めない」にしたアプリも、ふつうに止められるようになる
 *   - 画面の自動の更新をゆっくりにする (タスク マネージャー・設定の CPU 表示は 3 倍の間隔、X11・仮想マシンの画面は 1 秒に約 15 回まで)
 * 入れる作業 (Wine・追加機能など) の常駐は、途中で止まると壊れるので、このモードでも出す。
 */
final class PowerSave {

    private static volatile Boolean on;

    private PowerSave() {
    }

    private static android.content.SharedPreferences prefs(Context c) {
        return c.getSharedPreferences("power", Context.MODE_PRIVATE);
    }

    static boolean on(Context c) {
        Boolean v = on;
        if (v == null) {
            v = prefs(c).getBoolean("save", false);
            on = v;
        }
        return v;
    }

    /** 読み込み済みの設定 (まだなら切れているとみなす) */
    static boolean onNow() {
        Boolean v = on;
        return v != null && v;
    }

    /** 切り替えて、すぐに反映する */
    static void set(Context c, boolean value) {
        final Context app = c.getApplicationContext();
        on = value;
        prefs(app).edit().putBoolean("save", value).apply();
        if (value) {
            KeepAliveService.tasksChanged(app);
        } else {
            KeepAliveService.ensureForTasks(app);
        }
        // 「止めない」の見張りは root で動くので、裏で止める・始める
        new Thread(() -> {
            if (value) AppKeeper.stopLoop(app);
            else if (!AppKeeper.kept(app).isEmpty()) AppKeeper.ensureLoop(app);
        }, "power-save").start();
    }

    /** 画面の自動の更新の間隔 (このモードでは 3 倍) */
    static int interval(int ms) {
        return onNow() ? ms * 3 : ms;
    }

    /** Android の「バッテリーの最適化」の対象外になっているか (対象外 = 裏でも止められにくいが、電池を使う) */
    static boolean ignoringSystemOptimization(Context c) {
        PowerManager pm = (PowerManager) c.getSystemService(Context.POWER_SERVICE);
        return pm != null && pm.isIgnoringBatteryOptimizations(c.getPackageName());
    }

    /** Android の電池の設定を開く (このアプリの「バッテリー」の画面。開けなければ最適化の一覧) */
    static void openSystemSettings(Context c) {
        Intent app = new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:" + c.getPackageName()));
        Intent list = new Intent(Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS);
        for (Intent i : new Intent[]{list, app}) {
            try {
                c.startActivity(i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
                return;
            } catch (RuntimeException ignored) {
                // 次を試す
            }
        }
    }

    /** 電池の残り (%)。分からなければ -1 */
    static int batteryPercent(Context c) {
        if (Build.VERSION.SDK_INT < 21) return -1;
        android.os.BatteryManager bm = (android.os.BatteryManager) c.getSystemService(Context.BATTERY_SERVICE);
        return bm == null ? -1 : bm.getIntProperty(android.os.BatteryManager.BATTERY_PROPERTY_CAPACITY);
    }
}
