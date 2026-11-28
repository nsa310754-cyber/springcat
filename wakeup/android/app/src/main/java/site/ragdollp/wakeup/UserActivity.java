package site.ragdollp.wakeup;

import android.app.KeyguardManager;
import android.content.Context;
import android.os.PowerManager;
import android.os.SystemClock;

import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** アラーム時刻に「スマホを操作中か」を判定する。バックグラウンドスレッドから呼ぶこと。 */
final class UserActivity {
    /** 鳴動前にこの時間以上触られていなければ「操作中ではない」とみなす。 */
    static final long IDLE_MS = 5 * 60_000L;

    private static final Pattern LAST =
            Pattern.compile("(?i)lastUserActivityTime(?:NoChangeLights)?=(\\d+)");

    private UserActivity() {}

    static boolean isActive(Context c) {
        PowerManager pm = c.getSystemService(PowerManager.class);
        if (!pm.isInteractive()) return false; // 画面オフ = 寝ている
        if (Store.rootEnabled(c)) {
            Long idle = idleMsByRoot();
            if (idle != null) return idle < IDLE_MS;
        }
        // root なし: 最後に触った時刻は取れないので「画面オン かつ ロック解除中」を操作中とみなす
        KeyguardManager km = c.getSystemService(KeyguardManager.class);
        return !km.isKeyguardLocked();
    }

    /** dumpsys power の最後の操作時刻 (uptime ms) から、触られていない時間を求める。取れなければ null。 */
    private static Long idleMsByRoot() {
        RootShell.Result r = RootShell.run("dumpsys power | grep -i lastuseractivitytime");
        long now = SystemClock.uptimeMillis();
        if (!r.ok()) return null;
        Matcher m = LAST.matcher(r.out);
        long last = -1;
        while (m.find()) {
            try { last = Math.max(last, Long.parseLong(m.group(1))); } catch (NumberFormatException ignored) {}
        }
        if (last <= 0 || last > now) return null;
        return now - last;
    }
}
