package site.ragdollp.wakeup;

import android.Manifest;
import android.app.Activity;
import android.app.AlarmManager;
import android.app.NotificationManager;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.PowerManager;
import android.provider.Settings;

import java.util.ArrayList;
import java.util.List;

/** アラームが時間どおり・確実に鳴るために必要な権限の確認と、設定画面への案内。 */
final class Permissions {
    static final class Item {
        final String name;
        final boolean ok;
        final Runnable fix;
        Item(String name, boolean ok, Runnable fix) { this.name = name; this.ok = ok; this.fix = fix; }
    }

    private Permissions() {}

    static List<Item> check(Activity a) {
        List<Item> list = new ArrayList<>();
        String pkg = "package:" + a.getPackageName();

        AlarmManager am = a.getSystemService(AlarmManager.class);
        boolean exact = Build.VERSION.SDK_INT < 31 || am.canScheduleExactAlarms();
        list.add(new Item("アラームとリマインダー (正確な時刻で鳴らす)", exact, () ->
                open(a, new Intent(Settings.ACTION_REQUEST_SCHEDULE_EXACT_ALARM, Uri.parse(pkg)))));

        boolean notify = Build.VERSION.SDK_INT < 33
                || a.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED;
        list.add(new Item("通知", notify, () -> {
            if (Build.VERSION.SDK_INT >= 33) a.requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, 0);
            open(a, new Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS)
                    .putExtra(Settings.EXTRA_APP_PACKAGE, a.getPackageName()));
        }));

        NotificationManager nm = a.getSystemService(NotificationManager.class);
        boolean fullScreen = Build.VERSION.SDK_INT < 34 || nm.canUseFullScreenIntent();
        list.add(new Item("全画面通知 (ロック画面に鳴動画面を出す)", fullScreen, () ->
                open(a, new Intent(Settings.ACTION_MANAGE_APP_USE_FULL_SCREEN_INTENT, Uri.parse(pkg)))));

        PowerManager pm = a.getSystemService(PowerManager.class);
        list.add(new Item("電池の最適化の対象外 (スリープ中も止めない)", pm.isIgnoringBatteryOptimizations(a.getPackageName()),
                () -> open(a, new Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS, Uri.parse(pkg)))));

        list.add(new Item("他のアプリの上に表示 (鳴動画面を前面に戻す)", Settings.canDrawOverlays(a), () ->
                open(a, new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse(pkg)))));
        return list;
    }

    private static void open(Activity a, Intent i) {
        try {
            a.startActivity(i);
        } catch (Exception e) {
            a.startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                    Uri.parse("package:" + a.getPackageName())));
        }
    }
}
