package site.springcat.bionicrunner;

import android.content.Context;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.TreeSet;

/**
 * HTML・JavaScript のファイル (ゲームなど) が使った localStorage のキーの記録。
 * <p>
 * アプリの中のブラウザ部品では、ファイルから開いたページはすべて同じ場所 (file://) の localStorage を
 * 分け合う。そのため、どのキーがどのゲームのものかは、localStorage だけではわからない。
 * そこで、ページの補助スクリプト (harness.js) が、そのページが書いた・消したキーの名前を知らせ、ここで
 * ファイルの場所ごとに残す。中身 (値) は残さない。「このゲームを初期化」は、このキーを消すこと。
 */
final class WebStore {

    /** 1 つのゲームに残すキーの数の上限 */
    private static final int MAX_KEYS = 2000;

    static final class Game {
        final File record;
        final String path, name;
        final long time;
        final List<String> keys;

        Game(File record, String path, String name, long time, List<String> keys) {
            this.record = record;
            this.path = path;
            this.name = name;
            this.time = time;
            this.keys = keys;
        }
    }

    private WebStore() {
    }

    static File dir(Context c) {
        return new File(c.getFilesDir(), "webstore");
    }

    private static File recordFor(File dir, String path) {
        try {
            byte[] h = MessageDigest.getInstance("SHA-256").digest(path.getBytes(StandardCharsets.UTF_8));
            StringBuilder sb = new StringBuilder();
            for (int i = 0; i < 16; i++) sb.append(String.format(java.util.Locale.ROOT, "%02x", h[i] & 0xff));
            return new File(dir, sb + ".json");
        } catch (java.security.NoSuchAlgorithmException e) {
            throw new IllegalStateException(e);
        }
    }

    /** ページから知らされたキー (JSON の配列) を、前の記録に足して残す */
    static synchronized void note(File dir, String path, String name, String json) {
        if (path == null || path.isEmpty()) return;
        try {
            JSONArray a = new JSONArray(json);
            File f = recordFor(dir, path);
            TreeSet<String> keys = new TreeSet<>();
            Game old = read(f);
            if (old != null) keys.addAll(old.keys);
            int before = keys.size();
            for (int i = 0; i < a.length() && keys.size() < MAX_KEYS; i++) {
                String k = a.optString(i, null);
                if (k != null && k.length() <= 512) keys.add(k);
            }
            if (old != null && keys.size() == before) return; // 新しいキーが無い
            if (!dir.isDirectory() && !dir.mkdirs()) return;
            JSONObject o = new JSONObject().put("path", path).put("name", name == null ? "" : name)
                    .put("time", System.currentTimeMillis()).put("keys", new JSONArray(keys));
            File tmp = new File(dir, f.getName() + ".tmp");
            try (FileOutputStream os = new FileOutputStream(tmp)) {
                os.write(o.toString().getBytes(StandardCharsets.UTF_8));
            }
            if (!tmp.renameTo(f)) tmp.delete();
        } catch (Exception ignored) {
            // 記録できなくても、ゲームは動かす
        }
    }

    private static Game read(File f) {
        if (!f.isFile()) return null;
        try {
            JSONObject o;
            try (java.io.InputStream in = new java.io.FileInputStream(f)) {
                o = new JSONObject(new String(FApp.readAll(in, 1 << 20), StandardCharsets.UTF_8));
            }
            JSONArray a = o.optJSONArray("keys");
            List<String> keys = new ArrayList<>();
            if (a != null) for (int i = 0; i < a.length(); i++) keys.add(a.optString(i));
            return new Game(f, o.optString("path"), o.optString("name"), o.optLong("time"), keys);
        } catch (Exception e) {
            return null;
        }
    }

    /** 記録のあるゲーム (新しく使った順) */
    static List<Game> games(Context c) {
        List<Game> out = new ArrayList<>();
        File[] fs = dir(c).listFiles();
        if (fs != null) for (File f : fs) {
            if (!f.getName().endsWith(".json")) continue;
            Game g = read(f);
            if (g != null) out.add(g);
        }
        Collections.sort(out, (a, b) -> Long.compare(b.time, a.time));
        return out;
    }

    /** そのファイルの記録 (無ければ null) */
    static Game gameFor(Context c, String path) {
        return read(recordFor(dir(c), path));
    }

    /** 記録を消す (localStorage の中身は消さない) */
    static void forget(Game g) {
        if (g != null) g.record.delete();
    }

    /** localStorage の keys を消す JavaScript */
    static String removeScript(List<String> keys) {
        return "(function(ks){for(var i=0;i<ks.length;i++){try{localStorage.removeItem(ks[i]);}catch(e){}}})("
                + new JSONArray(keys) + ")";
    }

    static void checkDir(File dir) throws IOException {
        if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("記録の場所を作れません");
    }
}
