package site.ragdollp.wakeup;

import android.content.Context;

import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.UUID;

/**
 * root で動く常駐スクリプト。アプリのプロセスとは別 (uid 0) で動くため、
 * アプリを強制停止しても生き残り、次のことを行う:
 *  - wait: 鳴動時刻を過ぎても AlarmManager から鳴らなかった場合 (強制停止でアラームが消えた等) に鳴らす
 *  - watch: 鳴動中にアプリが殺されたら即座に再起動し、設定音量・おやすみモード解除を強制する
 * 古いスクリプトは token が変わると自分から終了する。
 */
final class RootGuard {
    private RootGuard() {}

    private static final String SCRIPT =
            // Android の sh (mksh) は整数演算が 32bit なので、ミリ秒 (13 桁) の計算は壊れる。
            // 秒 (S) は Java 側で計算して渡し、T (ミリ秒) は文字列としてだけ扱う。
            "D=\"$1\"; PKG=\"$2\"; MODE=\"$3\"; T=\"$4\"; ID=\"$5\"; TOKEN=\"$6\"; MAXV=\"$7\"; S=\"$8\"\n"
            + "mine() { [ \"$(cat \"$D/token\" 2>/dev/null)\" = \"$TOKEN\" ]; }\n"
            + "if [ \"$MODE\" = wait ]; then\n"
            + "  while [ \"$(date +%s)\" -lt \"$S\" ]; do mine || exit 0; sleep 10; done\n"
            + "  sleep 15\n"
            + "  mine || exit 0\n"
            + "  if [ ! -f \"$D/ringing\" ] && [ \"$(cat \"$D/fired\" 2>/dev/null)\" != \"$T\" ]; then\n"
            + "    am start-foreground-service -n \"$PKG/.AlarmService\" -a \"$PKG.action.FIRE\" --el at \"$T\" --ei id \"$ID\"\n"
            + "    sleep 5\n"
            + "  fi\n"
            + "fi\n"
            + "n=0\n"
            + "while [ -f \"$D/ringing\" ] && mine; do\n"
            + "  if ! pidof \"$PKG\" >/dev/null; then\n"
            + "    am start-foreground-service -n \"$PKG/.AlarmService\" -a \"$PKG.action.RESUME\"\n"
            + "    cmd media_session volume --stream 4 --set \"$MAXV\" >/dev/null 2>&1\n"
            + "  fi\n"
            + "  if [ $((n % 5)) -eq 0 ]; then\n"
            + "    cmd notification set_dnd off >/dev/null 2>&1 || settings put global zen_mode 0\n"
            + "  fi\n"
            + "  n=$((n + 1))\n"
            + "  sleep 2\n"
            + "done\n";

    /** 次回アラームの保険を root で仕掛ける。 */
    static void arm(Context c, long at, int id) {
        start(c, "wait", at, id);
    }

    /** 鳴動中の見張りを root で開始する。 */
    static void watch(Context c) {
        start(c, "watch", 0, 0);
    }

    /** token を変えて、動いているスクリプトをすべて終了させる。 */
    static void disarm(Context c) {
        writeToken(c, "none-" + UUID.randomUUID());
    }

    /** AlarmService が鳴らし始めた時刻を記録 (wait スクリプトの二重鳴動防止)。 */
    static void markFired(Context c, long at) {
        write(new File(Store.guardDir(c), "fired"), String.valueOf(at));
    }

    private static void start(Context c, String mode, long at, int id) {
        String token = UUID.randomUUID().toString();
        writeToken(c, token);
        if (!Store.rootEnabled(c)) return;
        Context app = c.getApplicationContext();
        new Thread(() -> {
            File dir = Store.guardDir(app);
            File script = new File(dir, "guard.sh");
            write(script, SCRIPT);
            int maxV = Store.alarmVolume(app);
            String args = q(dir.getAbsolutePath()) + " " + app.getPackageName() + " " + mode + " " + at + " "
                    + id + " " + token + " " + maxV + " " + (at / 1000);
            RootShell.run("command -v setsid >/dev/null 2>&1 && S=setsid || S=\n"
                    + "nohup $S sh " + q(script.getAbsolutePath()) + " " + args
                    + " >/dev/null 2>&1 </dev/null &");
        }).start();
    }

    private static void writeToken(Context c, String token) {
        write(new File(Store.guardDir(c), "token"), token);
    }

    private static String q(String s) {
        return "'" + s.replace("'", "'\\''") + "'";
    }

    static void write(File f, String s) {
        try (FileOutputStream out = new FileOutputStream(f)) {
            out.write(s.getBytes(StandardCharsets.UTF_8));
        } catch (Exception ignored) {
        }
    }

    /** root で権限・最適化除外を一括設定。結果のログを返す。バックグラウンドスレッドから呼ぶこと。 */
    static String grantAll(Context c) {
        String p = c.getPackageName();
        RootShell.Result r = RootShell.run(
                "P=" + p + "\n"
                + "for perm in POST_NOTIFICATIONS; do pm grant $P android.permission.$perm 2>&1 && echo \"OK pm grant $perm\"; done\n"
                + "for op in SCHEDULE_EXACT_ALARM USE_FULL_SCREEN_INTENT SYSTEM_ALERT_WINDOW RUN_IN_BACKGROUND RUN_ANY_IN_BACKGROUND START_FOREGROUND; do\n"
                + "  appops set $P $op allow 2>/dev/null && echo \"OK appops $op\"\n"
                + "done\n"
                + "dumpsys deviceidle whitelist +$P >/dev/null 2>&1 && echo 'OK 電池の最適化から除外'\n"
                + "am set-standby-bucket $P active 2>/dev/null && echo 'OK 待機バケット active'\n"
                + "cmd notification allow_dnd $P 2>/dev/null && echo 'OK おやすみモードの操作を許可'\n"
                + "id -u");
        return r.out;
    }
}
