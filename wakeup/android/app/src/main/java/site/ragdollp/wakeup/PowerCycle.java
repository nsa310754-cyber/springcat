package site.ragdollp.wakeup;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;

/**
 * 鳴動中の「再起動」と「電源オフ」を見分ける。
 *  - 再起動 → 二度寝できてしまうので、起動後にまた MAX で鳴らす
 *  - 電源オフ → 自動では起動しないので、そのまま止める (起動後も鳴らさない)
 * ACTION_SHUTDOWN は動的登録のレシーバーにしか届かないため、鳴動中の AlarmService が登録する。
 */
final class PowerCycle {
    static final String KIND_REBOOT = "reboot";
    static final String KIND_SHUTDOWN = "shutdown";
    static final String KIND_UNKNOWN = "unknown";

    /** 電源オフ記録からの経過がこれ以内なら再起動とみなす (種類を判定できなかった時の最終手段)。 */
    private static final long REBOOT_GAP_MS = 2 * 60_000L;

    private PowerCycle() {}

    /** 鳴動中に登録するシャットダウン検知。 */
    static final class ShutdownReceiver extends BroadcastReceiver {
        @Override
        public void onReceive(Context c, Intent intent) {
            SharedPreferences p = Store.prefs(c);
            p.edit().putLong("shutdownAt", System.currentTimeMillis()).putString("shutdownKind", KIND_UNKNOWN).commit();
            PendingResult pr = goAsync();
            Context app = c.getApplicationContext();
            new Thread(() -> {
                // ShutdownThread がブロードキャスト前に "1<理由>"(再起動) / "0<理由>"(電源オフ) を設定する
                String v = getprop("sys.shutdown.requested");
                if (v.isEmpty() && Store.rootEnabled(app)) {
                    v = RootShell.run("getprop sys.shutdown.requested").out;
                }
                String kind = v.startsWith("1") ? KIND_REBOOT : v.startsWith("0") ? KIND_SHUTDOWN : KIND_UNKNOWN;
                Store.prefs(app).edit().putString("shutdownKind", kind).commit();
                pr.finish();
            }).start();
        }
    }

    static void clear(Context c) {
        Store.prefs(c).edit().remove("shutdownAt").remove("shutdownKind").commit();
    }

    /** 鳴動中の状態で起動した時、鳴動を再開すべきか。バックグラウンドスレッドから呼ぶこと。 */
    static boolean shouldResumeAfterBoot(Context c) {
        SharedPreferences p = Store.prefs(c);
        long at = p.getLong("shutdownAt", 0);
        String kind = p.getString("shutdownKind", null);
        String bootReason = Store.rootEnabled(c) ? RootShell.run("getprop sys.boot.reason").out.trim() : "";

        if (at == 0) {
            // シャットダウン通知なしで落ちた (強制再起動・フリーズなど) → 逃げ道にさせず鳴らす。
            // ただし電池切れは自分で電源を入れて起きているので止める。
            return !bootReason.contains("battery");
        }
        if (KIND_REBOOT.equals(kind)) return true;
        if (KIND_SHUTDOWN.equals(kind)) return false;
        // 種類不明: 起動理由 → 経過時間の順で判定
        if (bootReason.startsWith("reboot")) return true;
        if (bootReason.startsWith("shutdown") || bootReason.startsWith("cold")) return false;
        return System.currentTimeMillis() - at <= REBOOT_GAP_MS;
    }

    private static String getprop(String name) {
        try {
            Process pr = Runtime.getRuntime().exec(new String[]{"getprop", name});
            ByteArrayOutputStream buf = new ByteArrayOutputStream();
            try (InputStream in = pr.getInputStream()) {
                byte[] b = new byte[256];
                int n;
                while ((n = in.read(b)) > 0) buf.write(b, 0, n);
            }
            pr.waitFor();
            return buf.toString("UTF-8").trim();
        } catch (Exception e) {
            return "";
        }
    }
}
