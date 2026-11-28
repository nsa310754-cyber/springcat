package site.ragdollp.wakeup;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.util.ArrayList;
import java.util.Calendar;
import java.util.List;

/**
 * アラーム一覧と設定。再起動直後(ロック解除前)でも読めるよう端末保護ストレージに置く。
 */
final class Store {
    static final class Alarm {
        int id;
        int hour;
        int minute;
        /** bit0=日 … bit6=土。0 なら 1 回だけ。 */
        int days;
        boolean enabled = true;

        String timeText() { return String.format("%02d:%02d", hour, minute); }

        String daysText() {
            if (days == 0) return "1回のみ";
            if (days == 0x7F) return "毎日";
            if (days == 0x3E) return "平日";
            if (days == 0x41) return "土日";
            String[] n = {"日", "月", "火", "水", "木", "金", "土"};
            StringBuilder sb = new StringBuilder();
            for (int i = 0; i < 7; i++) if ((days & (1 << i)) != 0) sb.append(n[i]);
            return sb.toString();
        }

        /** now より後の次回鳴動時刻 (ミリ秒)。 */
        long nextAfter(long now) {
            Calendar c = Calendar.getInstance();
            c.setTimeInMillis(now);
            c.set(Calendar.HOUR_OF_DAY, hour);
            c.set(Calendar.MINUTE, minute);
            c.set(Calendar.SECOND, 0);
            c.set(Calendar.MILLISECOND, 0);
            if (c.getTimeInMillis() <= now) c.add(Calendar.DAY_OF_MONTH, 1);
            if (days != 0) {
                for (int i = 0; i < 7 && (days & (1 << (c.get(Calendar.DAY_OF_WEEK) - 1))) == 0; i++) {
                    c.add(Calendar.DAY_OF_MONTH, 1);
                }
            }
            return c.getTimeInMillis();
        }
    }

    static final String SOUND_BEEP = "beep";
    static final String SOUND_SYSTEM = "system";

    private Store() {}

    static Context de(Context c) {
        return c.createDeviceProtectedStorageContext();
    }

    static SharedPreferences prefs(Context c) {
        return de(c).getSharedPreferences("wakeup", Context.MODE_PRIVATE);
    }

    /** root のガードスクリプトと共有するファイルの置き場所 (/data/user_de/<user>/<pkg>/guard)。 */
    static File guardDir(Context c) {
        File d = new File(de(c).getDataDir(), "guard");
        if (!d.isDirectory()) d.mkdirs();
        return d;
    }

    static List<Alarm> load(Context c) {
        List<Alarm> list = new ArrayList<>();
        try {
            JSONArray a = new JSONArray(prefs(c).getString("alarms", "[]"));
            for (int i = 0; i < a.length(); i++) {
                JSONObject o = a.getJSONObject(i);
                Alarm al = new Alarm();
                al.id = o.getInt("id");
                al.hour = o.getInt("h");
                al.minute = o.getInt("m");
                al.days = o.optInt("d", 0);
                al.enabled = o.optBoolean("on", true);
                list.add(al);
            }
        } catch (Exception ignored) {
        }
        list.sort((x, y) -> (x.hour * 60 + x.minute) - (y.hour * 60 + y.minute));
        return list;
    }

    static void save(Context c, List<Alarm> list) {
        JSONArray a = new JSONArray();
        try {
            for (Alarm al : list) {
                a.put(new JSONObject().put("id", al.id).put("h", al.hour).put("m", al.minute)
                        .put("d", al.days).put("on", al.enabled));
            }
        } catch (Exception ignored) {
        }
        prefs(c).edit().putString("alarms", a.toString()).commit();
    }

    static int newId(Context c) {
        int id = prefs(c).getInt("nextId", 1);
        prefs(c).edit().putInt("nextId", id + 1).commit();
        return id;
    }

    static int problems(Context c) { return prefs(c).getInt("problems", 3); }
    static String sound(Context c) { return prefs(c).getString("sound", SOUND_BEEP); }
    static boolean rootEnabled(Context c) { return prefs(c).getBoolean("root", false); }

    /** 設定された鳴動音量 (アラーム音量の段階)。未設定・最大以上なら MAX。 */
    static int alarmVolume(Context c) {
        android.media.AudioManager am = c.getSystemService(android.media.AudioManager.class);
        int max = am.getStreamMaxVolume(android.media.AudioManager.STREAM_ALARM);
        int v = prefs(c).getInt("volume", -1);
        return v < 1 || v > max ? max : v;
    }

    static boolean isMaxVolume(Context c) {
        android.media.AudioManager am = c.getSystemService(android.media.AudioManager.class);
        return alarmVolume(c) >= am.getStreamMaxVolume(android.media.AudioManager.STREAM_ALARM);
    }

    /** 画面表示用: "MAX" または "5 / 7"。 */
    static String volumeText(Context c) {
        android.media.AudioManager am = c.getSystemService(android.media.AudioManager.class);
        return isMaxVolume(c) ? "MAX" : alarmVolume(c) + " / " + am.getStreamMaxVolume(android.media.AudioManager.STREAM_ALARM);
    }
}
