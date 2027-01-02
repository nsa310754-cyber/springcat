package site.springcat.bionicrunner;

import android.content.Context;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipOutputStream;

/**
 * FApp (.fapp。fake app): Bionic Runner 独自の、Mac のアプリ (.app) に似せた形のアプリ。
 * 中身は zip で、Mac の .app と同じように「Contents の中に、説明 (Info) と部品 (Resources)」がある:
 * <pre>
 *   mimetype                       … 「application/x-fapp」(最初に、圧縮しないで置く。EPUB と同じ見分け方)
 *   Contents/Info.json             … 名前・識別子・版・最初に開く HTML・アイコン・窓の大きさ・メニュー
 *   Contents/Resources/index.html  … 画面 (HTML・CSS・JavaScript)。ほかの部品 (画像など) もここに置く
 *   Contents/MacOS/<名前>          … (HTML の代わりに) 実行ファイル。Swift で書いて Android 用 (aarch64) に
 *                                    ビルドしたものなど。Info.json の executable で名前を決める。窓の中の文字端末に映す
 *   Contents/Frameworks/*.so       … 実行ファイルが使う共有ライブラリ (あれば)
 * </pre>
 * 動かすのは {@link FAppActivity} (Mac 風の専用の画面)。アプリごとに別の場所 (オリジン) で動かすので、
 * 保存したもの (localStorage) はアプリごとに分かれる。インターネットにはつながない。
 */
final class FApp {

    static final String MIMETYPE = "application/x-fapp";
    static final String FORMAT = "fapp-1";
    static final String INFO = "Contents/Info.json";
    static final String RESOURCES = "Contents/Resources/";
    static final String MACOS = "Contents/MacOS/";
    static final String FRAMEWORKS = "Contents/Frameworks/";
    /** 1 つの .fapp の大きさの上限 */
    static final long MAX_SIZE = 64L * 1024 * 1024;

    static final class Info {
        String id, name, version, main, icon, description;
        /** Contents/MacOS/ の中の実行ファイルの名前 (HTML の FApp なら null) */
        String executable;
        int width, height;
        /** メニュー (Info.json の menus をそのまま) */
        JSONArray menus;
        File file;

        /** この FApp が動く場所 (オリジン) の名前。識別子から作るので、アプリごとに違う */
        String host() {
            return hostFor(id);
        }

        JSONObject toJson() throws JSONException {
            JSONObject o = new JSONObject();
            o.put("id", id).put("name", name).put("version", version).put("icon", icon)
                    .put("description", description == null ? "" : description)
                    .put("width", width).put("height", height).put("menus", menus)
                    .put("origin", "https://" + host());
            return o;
        }
    }

    private FApp() {
    }

    /** 識別子から、動く場所の名前 (xxxxxxxx.fapp.local) を作る */
    static String hostFor(String id) {
        try {
            byte[] d = MessageDigest.getInstance("SHA-256").digest(id.getBytes(StandardCharsets.UTF_8));
            StringBuilder sb = new StringBuilder();
            for (int i = 0; i < 10; i++) sb.append(String.format(Locale.ROOT, "%02x", d[i]));
            return "a" + sb + ".fapp.local";
        } catch (Exception e) {
            throw new IllegalStateException(e);
        }
    }

    /** FApp か (中の mimetype で見分ける。名前は見ない) */
    static boolean isFApp(File f) {
        if (f == null || !f.isFile() || f.length() < 30) return false;
        try (ZipFile z = new ZipFile(f)) {
            ZipEntry e = z.getEntry("mimetype");
            if (e == null || e.getSize() > 64) return false;
            try (InputStream in = z.getInputStream(e)) {
                return MIMETYPE.equals(new String(readAll(in, 64), StandardCharsets.UTF_8).trim());
            }
        } catch (IOException | RuntimeException e) {
            return false;
        }
    }

    /** 中の説明を読んで確かめる。おかしなところがあれば、わけを書いた IOException */
    static Info read(File f) throws IOException {
        if (f.length() > MAX_SIZE) throw new IOException("大きすぎます (" + MAX_SIZE / 1024 / 1024 + "MB まで)");
        if (!isFApp(f)) throw new IOException("FApp ではありません (中の mimetype が " + MIMETYPE + " ではない)");
        try (ZipFile z = new ZipFile(f)) {
            ZipEntry e = z.getEntry(INFO);
            if (e == null) throw new IOException(INFO + " がありません");
            JSONObject o;
            try (InputStream in = z.getInputStream(e)) {
                o = new JSONObject(new String(readAll(in, 256 * 1024), StandardCharsets.UTF_8));
            } catch (JSONException x) {
                throw new IOException(INFO + " が JSON として読めません: " + x.getMessage());
            }
            String format = o.optString("format", FORMAT);
            if (!FORMAT.equals(format)) throw new IOException("この形式 (" + format + ") には対応していません (" + FORMAT + " だけ)");
            Info i = new Info();
            i.file = f;
            i.id = o.optString("id", "").trim();
            if (!i.id.matches("[A-Za-z0-9][A-Za-z0-9._-]{0,99}")) {
                throw new IOException("識別子 (id) は英数字と . _ - の 100 文字までにしてください: " + i.id);
            }
            i.name = clip(o.optString("name", i.id), 40);
            i.version = clip(o.optString("version", "1.0"), 20);
            i.description = clip(o.optString("description", ""), 300);
            String exe = o.optString("executable", "").trim();
            if (!exe.isEmpty()) {
                if (!exe.matches("[A-Za-z0-9._-]{1,100}") || z.getEntry(MACOS + exe) == null) {
                    throw new IOException("実行ファイル (" + MACOS + exe + ") がありません");
                }
                i.executable = exe;
            }
            i.main = o.optString("main", "index.html").replaceFirst("^/+", "");
            if (i.executable == null && (!safePath(i.main) || z.getEntry(RESOURCES + i.main) == null)) {
                throw new IOException("最初に開く HTML (" + RESOURCES + i.main + ") がありません");
            }
            i.icon = clip(o.optString("icon", "🐱"), 100);
            JSONObject w = o.optJSONObject("window");
            i.width = clamp(w == null ? 480 : w.optInt("width", 480), 200, 2000);
            i.height = clamp(w == null ? 360 : w.optInt("height", 360), 150, 2000);
            i.menus = cleanMenus(o.optJSONArray("menus"));
            // 中の名前に「..」などが無いか (ここから外を読まないように)
            Enumeration<? extends ZipEntry> en = z.entries();
            while (en.hasMoreElements()) {
                String n = en.nextElement().getName();
                if (n.startsWith("/") || n.contains("\\") || n.contains("../") || n.equals("..")) {
                    throw new IOException("中に、おかしな名前のファイルがあります: " + n);
                }
            }
            return i;
        }
    }

    /** メニューを、決まった形 (見出しと、項目の title・action・key) だけにする */
    private static JSONArray cleanMenus(JSONArray in) {
        JSONArray out = new JSONArray();
        if (in == null) return out;
        try {
            for (int m = 0; m < in.length() && m < 8; m++) {
                JSONObject src = in.optJSONObject(m);
                if (src == null) continue;
                JSONArray items = new JSONArray();
                JSONArray si = src.optJSONArray("items");
                for (int k = 0; si != null && k < si.length() && k < 30; k++) {
                    JSONObject it = si.optJSONObject(k);
                    if (it == null) continue;
                    String t = clip(it.optString("title", ""), 40);
                    if (t.isEmpty()) continue;
                    items.put(new JSONObject().put("title", t).put("action", clip(it.optString("action", t), 60))
                            .put("key", clip(it.optString("key", ""), 1)));
                }
                String title = clip(src.optString("title", ""), 20);
                if (!title.isEmpty()) out.put(new JSONObject().put("title", title).put("items", items));
            }
        } catch (JSONException e) {
            return new JSONArray();
        }
        return out;
    }

    static boolean safePath(String p) {
        return !p.isEmpty() && !p.startsWith("/") && !p.contains("\\") && !p.contains("..") && p.length() < 300;
    }

    private static String clip(String s, int max) {
        s = s == null ? "" : s.replaceAll("[\\p{Cntrl}]", " ").trim();
        return s.length() > max ? s.substring(0, max) : s;
    }

    private static int clamp(int v, int lo, int hi) {
        return Math.max(lo, Math.min(hi, v));
    }

    static byte[] readAll(InputStream in, int max) throws IOException {
        ByteArrayOutputStream bo = new ByteArrayOutputStream();
        byte[] buf = new byte[8192];
        int r;
        while ((r = in.read(buf)) > 0) {
            bo.write(buf, 0, r);
            if (bo.size() > max) throw new IOException("大きすぎます");
        }
        return bo.toByteArray();
    }

    // ------------------------------------------------------------------ 入っている FApp

    /** 入れた FApp を置く場所 (Mac の「アプリケーション」フォルダのつもり) */
    static File appsDir(Context c) {
        return new File(new File(c.getFilesDir(), "fapp"), "Applications");
    }

    static File installedFile(Context c, String id) {
        return new File(appsDir(c), id + ".fapp");
    }

    /** 確かめてから、アプリケーションのフォルダに写す (同じ識別子のものは置き換える) */
    static Info install(Context c, File src) throws IOException {
        Info i = read(src);
        File d = appsDir(c);
        if (!d.isDirectory() && !d.mkdirs()) throw new IOException("フォルダを作れません");
        File out = installedFile(c, i.id);
        File tmp = new File(d, i.id + ".fapp.tmp");
        java.nio.file.Files.copy(src.toPath(), tmp.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
        if (!tmp.renameTo(out)) {
            tmp.delete();
            throw new IOException("置けません");
        }
        i.file = out;
        return i;
    }

    /** 入っている FApp の一覧 (読めないものは飛ばす)。はじめてなら、見本を入れる */
    static List<Info> installed(Context c) {
        installSamples(c);
        List<Info> list = new ArrayList<>();
        File[] fs = appsDir(c).listFiles();
        if (fs == null) return list;
        java.util.Arrays.sort(fs);
        for (File f : fs) {
            if (!f.getName().endsWith(".fapp")) continue;
            try {
                list.add(read(f));
            } catch (IOException ignored) {
                // 壊れたものは出さない
            }
        }
        return list;
    }

    static void remove(Context c, String id) {
        if (!id.matches("[A-Za-z0-9][A-Za-z0-9._-]{0,99}")) return;
        installedFile(c, id).delete();
        deleteTree(new File(runRoot(c), id));
    }

    private static File runRoot(Context c) {
        return new File(new File(c.getFilesDir(), "fapp"), "run");
    }

    /** 実行ファイルの FApp の「ホーム」(書き込める場所。アプリごと) */
    static File homeOf(Context c, Info i) {
        File h = new File(new File(new File(c.getFilesDir(), "fapp"), "home"), i.id);
        h.mkdirs();
        return h;
    }

    /**
     * 実行ファイル (と Frameworks) を取り出す。.fapp が新しくなったときだけ取り出し直す。
     * 返すのは Contents/MacOS/<名前> を取り出した場所
     */
    static File extractExecutable(Context c, Info i) throws IOException {
        File d = new File(runRoot(c), i.id);
        File stamp = new File(d, ".stamp");
        String want = i.file.lastModified() + ":" + i.file.length();
        File exe = new File(new File(d, "MacOS"), i.executable);
        try {
            if (stamp.isFile() && exe.isFile()
                    && new String(java.nio.file.Files.readAllBytes(stamp.toPath()), StandardCharsets.UTF_8).equals(want)) {
                return exe;
            }
        } catch (IOException ignored) {
            // 取り出し直す
        }
        deleteTree(d);
        if (!new File(d, "MacOS").mkdirs()) throw new IOException("フォルダを作れません");
        new File(d, "Frameworks").mkdirs();
        try (ZipFile z = new ZipFile(i.file)) {
            Enumeration<? extends ZipEntry> en = z.entries();
            while (en.hasMoreElements()) {
                ZipEntry e = en.nextElement();
                String n = e.getName();
                File out;
                if (n.equals(MACOS + i.executable)) out = exe;
                else if (n.startsWith(FRAMEWORKS) && n.substring(FRAMEWORKS.length()).matches("[A-Za-z0-9._+-]+\\.so[0-9.]*"))
                    out = new File(new File(d, "Frameworks"), n.substring(FRAMEWORKS.length()));
                else continue;
                try (InputStream in = z.getInputStream(e)) {
                    java.nio.file.Files.copy(in, out.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
                }
                out.setExecutable(true, true);
            }
        }
        ElfInfo ei = ElfInfo.read(exe);
        if (!ei.isElf()) throw new IOException("実行ファイルが ELF ではありません (Android 用 aarch64 の ELF が要ります)");
        if (!ei.cpuMatches(android.os.Build.SUPPORTED_ABIS)) {
            throw new IOException("実行ファイルの CPU (" + ei.machineName() + ") が、この端末に合いません");
        }
        Glibc.writeText(stamp, want);
        return exe;
    }

    private static void deleteTree(File f) {
        File[] fs = f.listFiles();
        if (fs != null) for (File x : fs) deleteTree(x);
        f.delete();
    }

    /** 見本 (assets/fapp/samples/名前/ の Info.json と Resources) を、はじめての 1 回だけ入れる */
    private static void installSamples(Context c) {
        File mark = new File(appsDir(c).getParentFile(), ".samples");
        if (mark.isFile()) return;
        try {
            String[] names = c.getAssets().list("fapp/samples");
            if (names != null) {
                for (String n : names) {
                    File tmp = new File(c.getCacheDir(), "sample-" + n + ".fapp");
                    try {
                        packAssets(c, "fapp/samples/" + n, tmp);
                        install(c, tmp);
                    } finally {
                        tmp.delete();
                    }
                }
            }
            appsDir(c).mkdirs();
            Glibc.writeText(mark, "1\n");
        } catch (IOException ignored) {
            // 見本が無くても動く
        }
    }

    private static void packAssets(Context c, String base, File out) throws IOException {
        try (ZipOutputStream z = new ZipOutputStream(new FileOutputStream(out))) {
            putMimetype(z);
            try (InputStream in = c.getAssets().open(base + "/Info.json")) {
                put(z, INFO, readAll(in, 256 * 1024));
            }
            String[] res = c.getAssets().list(base + "/Resources");
            if (res != null) {
                for (String r : res) {
                    try (InputStream in = c.getAssets().open(base + "/Resources/" + r)) {
                        put(z, RESOURCES + r, readAll(in, 16 * 1024 * 1024));
                    }
                }
            }
        }
    }

    // ------------------------------------------------------------------ 作る (AI に作らせる・mkfapp)

    /** 1 枚の HTML から FApp を作る。メニューは HTML の中の <meta name="fapp-menus" content='JSON'> があれば使う */
    static void make(File out, String id, String name, String html) throws IOException {
        JSONObject info = new JSONObject();
        try {
            info.put("format", FORMAT).put("id", id).put("name", name).put("version", "1.0")
                    .put("main", "index.html").put("icon", metaContent(html, "fapp-icon", "🐱"))
                    .put("window", new JSONObject().put("width", 480).put("height", 400));
            String menus = metaContent(html, "fapp-menus", null);
            if (menus != null) {
                try {
                    info.put("menus", new JSONArray(menus));
                } catch (JSONException ignored) {
                    // 読めなければメニューなし
                }
            }
        } catch (JSONException e) {
            throw new IOException(e.getMessage());
        }
        try (ZipOutputStream z = new ZipOutputStream(new FileOutputStream(out))) {
            putMimetype(z);
            put(z, INFO, info.toString().getBytes(StandardCharsets.UTF_8));
            put(z, RESOURCES + "index.html", html.getBytes(StandardCharsets.UTF_8));
        }
        read(out);
    }

    private static String metaContent(String html, String name, String def) {
        java.util.regex.Matcher m = java.util.regex.Pattern.compile(
                "<meta\\s+name=[\"']" + name + "[\"']\\s+content=(\"([^\"]*)\"|'([^']*)')", java.util.regex.Pattern.CASE_INSENSITIVE)
                .matcher(html);
        if (!m.find()) return def;
        String v = m.group(2) != null ? m.group(2) : m.group(3);
        return v.replace("&quot;", "\"").replace("&amp;", "&");
    }

    /** mimetype を、最初に・圧縮しないで入れる */
    private static void putMimetype(ZipOutputStream z) throws IOException {
        byte[] m = MIMETYPE.getBytes(StandardCharsets.US_ASCII);
        ZipEntry e = new ZipEntry("mimetype");
        e.setMethod(ZipEntry.STORED);
        e.setSize(m.length);
        CRC32 crc = new CRC32();
        crc.update(m);
        e.setCrc(crc.getValue());
        z.putNextEntry(e);
        z.write(m);
        z.closeEntry();
    }

    private static void put(ZipOutputStream z, String name, byte[] data) throws IOException {
        z.putNextEntry(new ZipEntry(name));
        z.write(data);
        z.closeEntry();
    }

    /** 中のファイルを読む (Resources の中だけ)。無ければ null */
    static byte[] resource(ZipFile z, String path) throws IOException {
        if (!safePath(path)) return null;
        ZipEntry e = z.getEntry(RESOURCES + path);
        if (e == null || e.isDirectory()) return null;
        try (InputStream in = z.getInputStream(e)) {
            return readAll(in, 32 * 1024 * 1024);
        }
    }

    static String mimeOf(String path) {
        String p = path.toLowerCase(Locale.ROOT);
        if (p.endsWith(".html") || p.endsWith(".htm")) return "text/html";
        if (p.endsWith(".js") || p.endsWith(".mjs")) return "text/javascript";
        if (p.endsWith(".css")) return "text/css";
        if (p.endsWith(".json")) return "application/json";
        if (p.endsWith(".svg")) return "image/svg+xml";
        if (p.endsWith(".png")) return "image/png";
        if (p.endsWith(".jpg") || p.endsWith(".jpeg")) return "image/jpeg";
        if (p.endsWith(".gif")) return "image/gif";
        if (p.endsWith(".webp")) return "image/webp";
        if (p.endsWith(".mp3")) return "audio/mpeg";
        if (p.endsWith(".ogg")) return "audio/ogg";
        if (p.endsWith(".wav")) return "audio/wav";
        if (p.endsWith(".wasm")) return "application/wasm";
        if (p.endsWith(".txt")) return "text/plain";
        if (p.endsWith(".woff2")) return "font/woff2";
        return "application/octet-stream";
    }

    static void writeFile(File f, byte[] data) throws IOException {
        try (OutputStream o = new FileOutputStream(f)) {
            o.write(data);
        }
    }
}
