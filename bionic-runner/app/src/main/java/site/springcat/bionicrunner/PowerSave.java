package site.springcat.bionicrunner;

import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.PowerManager;
import android.provider.Settings;

/**
 * バッテリー最適化モード (設定 → システム)。電池の減りを抑えるため、このアプリがすることを減らす:
 *   - タスク マネージャーに残すもの (窓を閉じても動き続けるタスク・「止めない」のアプリ・スクリプトで始めたもの) を
 *     すべて解除し、新しく登録もできない (タスク マネージャーはいつも一時停止の状態)。窓の無いタスクは終了する
 *   - 常駐 (通知) をタスクのためには出さない。root の「止めない」の見張りも止める
 *   - ダウンロードはすべてできない (追加機能・Wine・Linux 環境・仮想マシンの ISO・ウイルスの定義の更新など。
 *     Wi-Fi で使うのがおすすめのもの)。入っているものを削除することはできる
 *   - X11・仮想マシンは、入っているものだけを、ネットワーク無しで使える。ウイルス対策はリアルタイム保護と
 *     クイックスキャンだけ (今ある定義で、端末の中だけで調べる)
 *   - 画面の自動の更新をゆっくりにする (タスク マネージャー・設定の CPU 表示は 3 倍の間隔、X11・仮想マシンの画面は 1 秒に約 15 回まで)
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
            // タスク マネージャーに残しているものを、すべて解除する
            TermTask.releaseAll(app);
            MainActivity.releaseParked(app);
            ScriptStop.clear(app);
            KeepAliveService.tasksChanged(app);
        } else {
            KeepAliveService.ensureForTasks(app);
        }
        // 「止めない」は root で外す (見張りも止める)
        new Thread(() -> {
            if (value) {
                for (String pkg : AppKeeper.keptList(app)) {
                    try {
                        AppKeeper.setKept(app, pkg, false);
                    } catch (java.io.IOException ignored) {
                        // root が無いなど。一覧からは外れなくても、見張りは止める
                    }
                }
                AppKeeper.stopLoop(app);
            }
        }, "power-save").start();
    }

    static final String NO_DOWNLOAD = "バッテリー最適化モードでは、ダウンロードはできません"
            + " (設定 → システムで切ってから、Wi-Fi で行ってください)";

    /** ダウンロードの前に呼ぶ。バッテリー最適化モードなら IOException */
    static void checkDownload() throws java.io.IOException {
        if (onNow()) throw new java.io.IOException(NO_DOWNLOAD);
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
