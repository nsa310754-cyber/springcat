package site.springcat.bionicrunner;

import android.content.Context;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/**
 * 本物の Mac のアプリ (.app を zip にしたもの・.dmg) を FApp (.fapp) に変換する。
 *
 * Mac のアプリの多くは、中身 (Contents/MacOS/ の実行ファイル) が Mac の CPU の命令 (Mach-O) なので、
 * そのままは変換できない (命令を置き換えることはできない)。変換できるのは、画面が HTML と JavaScript で
 * できているアプリ (Electron で作ったもの: Contents/Resources/app.asar か app/) だけ。その HTML・JS・画像を
 * FApp の Resources に入れ、名前・識別子・版・アイコン (Info.plist と .icns から) を写す。
 * Node.js の機能 (require・ファイル・Electron の API) を使うところは動かない。
 * もう 1 つ、中身が Apple シリコン (arm64) 用で画面の部品 (AppKit) を使わないプログラムなら、Mach-O をそのまま
 * Contents/MacOS に入れた実行ファイルの FApp にする (この端末と CPU が同じなので、MachORun のローダーで動く)。
 *
 * 変換できないアプリも、Info.plist と実行ファイルを調べて、わけを知らせる。
 */
final class MacConvert {

    static final class Result {
        /** できた .fapp (変換できなければ null) */
        File fapp;
        String report;
    }

    /** 取り出す大きさの上限 */
    private static final long MAX_INPUT = 2L * 1024 * 1024 * 1024;
    private static final long MAX_OUTPUT = 60L * 1024 * 1024;

    private MacConvert() {
    }

    static Result convert(Context c, File in, String name) throws IOException {
        if (in.length() > MAX_INPUT) throw new IOException("大きすぎます (2GB まで)");
        File work = new File(c.getCacheDir(), "macconv-" + System.nanoTime());
        try {
            SevenZip.init(c.getApplicationInfo().nativeLibraryDir);
            File x = new File(work, "x");
            if (!x.mkdirs()) throw new IOException("作業用のフォルダを作れません");
            SevenZip.extract(in, x, null);
            File app = findApp(x, 0);
            // .dmg は、中にディスクの形 (hfs・apfs など) が入っていることがあるので、もう 1 段取り出す
            for (int round = 0; app == null && round < 2; round++) {
                File inner = findDiskImage(x, 0);
                if (inner == null) break;
                File y = new File(work, "y" + round);
                y.mkdirs();
                SevenZip.extract(inner, y, null);
                inner.delete();
                x = y;
                app = findApp(x, 0);
            }
            if (app == null) {
                throw new IOException("中に Mac のアプリ (〜.app の中の Contents/Info.plist) が見つかりませんでした。"
                        + ".app のフォルダを zip にしたものか、.dmg を選んでください");
            }
            return convertApp(c.getCacheDir(), app, work);
        } finally {
            deleteTree(work);
        }
    }

    // ------------------------------------------------------------------ 探す

    private static File findApp(File d, int depth) {
        File[] fs = d.listFiles();
        if (fs == null || depth > 6) return null;
        for (File f : fs) {
            if (f.isDirectory() && f.getName().endsWith(".app") && new File(f, "Contents/Info.plist").isFile()) return f;
        }
        for (File f : fs) {
            if (f.isDirectory() && !f.getName().endsWith(".app")) {
                File r = findApp(f, depth + 1);
                if (r != null) return r;
            }
        }
        return null;
    }

    private static File findDiskImage(File d, int depth) {
        File[] fs = d.listFiles();
        if (fs == null || depth > 3) return null;
        for (File f : fs) {
            String n = f.getName().toLowerCase(Locale.ROOT);
            if (f.isFile() && (n.endsWith(".hfs") || n.endsWith(".hfsx") || n.endsWith(".apfs") || n.endsWith(".img")
                    || n.endsWith(".dmg") || n.matches("\\d+\\.(hfs|apfs)") || f.length() > 4 * 1024 * 1024 && !n.contains("."))) {
                return f;
            }
        }
        for (File f : fs) {
            if (f.isDirectory()) {
                File r = findDiskImage(f, depth + 1);
                if (r != null) return r;
            }
        }
        return null;
    }

    // ------------------------------------------------------------------ 変換

    static Result convertApp(File cacheDir, File app, File work) throws IOException {
        File contents = new File(app, "Contents");
        Map<String, Object> plist = Plist.read(new File(contents, "Info.plist"));
        String bundleName = str(plist, "CFBundleDisplayName", str(plist, "CFBundleName", app.getName().replaceFirst("\\.app$", "")));
        String id = str(plist, "CFBundleIdentifier", "mac." + bundleName.replaceAll("[^A-Za-z0-9]", ""));
        String version = str(plist, "CFBundleShortVersionString", str(plist, "CFBundleVersion", "1.0"));
        String exeName = str(plist, "CFBundleExecutable", "");
        String minOs = str(plist, "LSMinimumSystemVersion", "");
        StringBuilder rep = new StringBuilder();
        rep.append("名前: ").append(bundleName).append("\n識別子: ").append(id).append("\n版: ").append(version);
        if (!minOs.isEmpty()) rep.append("\n必要な macOS: ").append(minOs).append(" 以上");
        File exe = exeName.isEmpty() ? null : new File(contents, "MacOS/" + exeName);
        String cpu = exe != null && exe.isFile() ? MachO.describe(exe) : "見つかりません";
        rep.append("\n中身の実行ファイル: ").append(cpu).append("\n\n");

        // Electron (画面が HTML と JavaScript) か
        File res = new File(contents, "Resources");
        File asar = new File(res, "app.asar");
        File appDir = new File(res, "app");
        Map<String, byte[]> files = new LinkedHashMap<>();
        if (asar.isFile()) {
            Asar.readAll(asar, new File(res, "app.asar.unpacked"), files, MAX_OUTPUT);
        } else if (new File(appDir, "package.json").isFile()) {
            readDir(appDir, "", files, new long[]{0});
        } else if (exe != null && exe.isFile() && isRunnableMachO(exe)) {
            return convertMachO(cacheDir, work, app, contents, plist, rep, bundleName, id, version, exe);
        } else {
            rep.append("✖ 変換できませんでした。\n\nこのアプリは、中身が Mac の CPU の命令で書かれた、ふつうの Mac のアプリです "
                    + "(Swift・Objective-C などで作り、ビルドしたもの)。CPU の命令は、FApp (HTML) にも Android の命令にも "
                    + "置き換えられません。\n\n変換できるのは、画面が HTML と JavaScript でできているアプリ (Electron で作ったもの。"
                    + "中に Contents/Resources/app.asar がある) と、中身が Apple シリコン (arm64) 用の、画面の部品を使わない"
                    + "コマンドのプログラムのもの (Mach-O のローダーで本当に動かす) だけです。\n\nSwift で書いたアプリは、ソースがあれば、"
                    + "「AI に作らせる」の FApp (Swift) で作り直せます。");
            Result r = new Result();
            r.report = rep.toString();
            return r;
        }
        String main = findMainHtml(files);
        if (main == null) {
            Result r = new Result();
            r.report = rep + "✖ Electron のアプリですが、最初に開く HTML が見つかりませんでした (画面を JavaScript だけで作っているか、"
                    + "インターネットのページを開くアプリです)。";
            return r;
        }
        // アイコン (.icns の中の PNG)
        String icon = "🖥";
        String iconFile = str(plist, "CFBundleIconFile", "");
        if (!iconFile.isEmpty()) {
            File icns = new File(res, iconFile.endsWith(".icns") ? iconFile : iconFile + ".icns");
            byte[] png = icns.isFile() ? Icns.bestPng(icns) : null;
            if (png != null) {
                files.put("_fapp_icon.png", png);
                icon = "_fapp_icon.png";
            }
        }
        boolean node = false;
        for (Map.Entry<String, byte[]> e : files.entrySet()) {
            if (e.getKey().endsWith(".js") || e.getKey().endsWith(".html")) {
                String s = new String(e.getValue(), StandardCharsets.UTF_8);
                if (s.contains("require(\"electron\")") || s.contains("require('electron')") || s.contains("ipcRenderer")) node = true;
            }
        }
        String safeId = id.replaceAll("[^A-Za-z0-9._-]", "_");
        if (safeId.isEmpty() || !Character.isLetterOrDigit(safeId.charAt(0))) safeId = "mac" + safeId;
        if (safeId.length() > 100) safeId = safeId.substring(0, 100);
        JSONObject info = new JSONObject();
        try {
            info.put("format", FApp.FORMAT).put("id", safeId).put("name", bundleName).put("version", version)
                    .put("description", "Mac のアプリ「" + app.getName() + "」から変換したもの (Electron の HTML・JavaScript)")
                    .put("main", main).put("icon", icon)
                    .put("window", new JSONObject().put("width", 800).put("height", 560))
                    .put("menus", new JSONArray());
        } catch (JSONException e) {
            throw new IOException(e.getMessage());
        }
        File keep = pack(cacheDir, work, safeId, info, files, null, null);
        Result r = new Result();
        r.fapp = keep;
        r.report = rep + "✔ 変換して、Dock に入れました (" + files.size() + " 個のファイル。最初に開く画面: " + main + ")。\n\n"
                + (node ? "⚠ このアプリは Electron・Node.js の機能 (ipcRenderer・require) を使っています。"
                + "FApp には Node.js が無いので、その部分 (ファイルの読み書き・ほかの窓など) は動きません。画面だけ表示されることがあります。"
                : "Node.js の機能は使っていないようなので、動く見込みがあります。")
                + "\nインターネットにはつながらないので、ネットを使う機能も動きません。";
        return r;
    }

    /** 本物の Mac のプログラム (arm64 の Mach-O) で、画面の部品を使わないものか */
    static boolean isRunnableMachO(File exe) {
        if (!MachORun.looksLike(exe)) return false;
        MachORun.Info mi = MachORun.probe(exe);
        return mi.arm64Exe && mi.problem == null;
    }

    /**
     * 本物 → 擬似: 中身が arm64 のコマンドのプログラムの .app を、実行ファイルの FApp にする。
     * Mach-O はそのまま Contents/MacOS に入れ、FApp の窓の中の文字端末で、Mach-O のローダーで動かす。
     */
    private static Result convertMachO(File cacheDir, File work, File app, File contents, Map<String, Object> plist,
                                       StringBuilder rep, String bundleName, String id, String version, File exe)
            throws IOException {
        MachORun.Info mi = MachORun.probe(exe);
        Map<String, byte[]> files = new LinkedHashMap<>();
        String icon = "🖥";
        String iconFile = str(plist, "CFBundleIconFile", "");
        if (!iconFile.isEmpty()) {
            File icns = new File(new File(contents, "Resources"), iconFile.endsWith(".icns") ? iconFile : iconFile + ".icns");
            byte[] png = icns.isFile() ? Icns.bestPng(icns) : null;
            if (png != null) {
                files.put("_fapp_icon.png", png);
                icon = "_fapp_icon.png";
            }
        }
        String exeName = exe.getName().replaceAll("[^A-Za-z0-9._-]", "_");
        if (exeName.isEmpty() || exeName.length() > 100) exeName = "main";
        String safeId = id.replaceAll("[^A-Za-z0-9._-]", "_");
        if (safeId.isEmpty() || !Character.isLetterOrDigit(safeId.charAt(0))) safeId = "mac" + safeId;
        if (safeId.length() > 100) safeId = safeId.substring(0, 100);
        JSONObject info = new JSONObject();
        try {
            info.put("format", FApp.FORMAT).put("id", safeId).put("name", bundleName).put("version", version)
                    .put("description", "Mac のアプリ「" + app.getName() + "」の中身 (arm64 のプログラム) をそのまま入れたもの。"
                            + "Mach-O のローダーで動かします")
                    .put("executable", exeName).put("icon", icon)
                    .put("window", new JSONObject().put("width", 720).put("height", 460))
                    .put("menus", new JSONArray());
        } catch (JSONException e) {
            throw new IOException(e.getMessage());
        }
        File keep = pack(cacheDir, work, safeId, info, files, exeName, exe);
        Result r = new Result();
        r.fapp = keep;
        java.util.List<String> extra = MachORun.extraLibs(mi);
        r.report = rep + "✔ 変換して、Dock に入れました。\n\n中身は Apple シリコン (arm64) 用の、画面の部品 (AppKit) を使わない"
                + "プログラムでした。この端末と CPU が同じなので、Mac の機械語のまま、Mach-O のローダーで本当に動かします "
                + "(FApp の窓の中の文字端末に映ります)。\n\n"
                + (extra.isEmpty() ? "使う部品は libSystem だけなので、動く見込みがあります。足りない関数を使うと、"
                + "「未対応の Mac の関数」と出て止まります。"
                : "⚠ libSystem 以外の部品 (" + String.join("・", extra) + ") を使います。その部品の関数は入っていないので、"
                + "途中で止まるかもしれません。");
        return r;
    }

    /** FApp の zip を作る。exe があれば Contents/MacOS/exeName に入れる */
    private static File pack(File cacheDir, File work, String safeId, JSONObject info, Map<String, byte[]> files,
                             String exeName, File exe) throws IOException {
        File out = new File(work, safeId + ".fapp");
        try (ZipOutputStream z = new ZipOutputStream(new FileOutputStream(out))) {
            byte[] m = FApp.MIMETYPE.getBytes(StandardCharsets.US_ASCII);
            ZipEntry me = new ZipEntry("mimetype");
            me.setMethod(ZipEntry.STORED);
            me.setSize(m.length);
            CRC32 crc = new CRC32();
            crc.update(m);
            me.setCrc(crc.getValue());
            z.putNextEntry(me);
            z.write(m);
            z.closeEntry();
            z.putNextEntry(new ZipEntry(FApp.INFO));
            z.write(info.toString().getBytes(StandardCharsets.UTF_8));
            z.closeEntry();
            for (Map.Entry<String, byte[]> e : files.entrySet()) {
                z.putNextEntry(new ZipEntry(FApp.RESOURCES + e.getKey()));
                z.write(e.getValue());
                z.closeEntry();
            }
            if (exe != null) {
                z.putNextEntry(new ZipEntry(FApp.MACOS + exeName));
                java.nio.file.Files.copy(exe.toPath(), z);
                z.closeEntry();
            }
        }
        File keep = new File(cacheDir, "macconv-out-" + System.nanoTime() + ".fapp");
        java.nio.file.Files.copy(out.toPath(), keep.toPath());
        FApp.read(keep);
        return keep;
    }

    private static void readDir(File d, String prefix, Map<String, byte[]> out, long[] total) throws IOException {
        File[] fs = d.listFiles();
        if (fs == null) return;
        for (File f : fs) {
            String n = prefix + f.getName();
            if (skip(n)) continue;
            if (f.isDirectory()) readDir(f, n + "/", out, total);
            else if (f.isFile()) {
                total[0] += f.length();
                if (total[0] > MAX_OUTPUT) throw new IOException("中身が大きすぎます (" + MAX_OUTPUT / 1024 / 1024 + "MB まで)");
                out.put(n, java.nio.file.Files.readAllBytes(f.toPath()));
            }
        }
    }

    /** FApp に入れないもの (Node.js の部品・ネイティブのモジュール・開発用のもの) */
    static boolean skip(String path) {
        return path.startsWith("node_modules/") || path.contains("/node_modules/") || path.endsWith(".node")
                || path.endsWith(".map") || path.endsWith(".dylib") || !FApp.safePath(path);
    }

    /** 最初に開く HTML: package.json の main の JS の loadFile('…') / loadURL(…'….html') から。無ければ index.html */
    static String findMainHtml(Map<String, byte[]> files) {
        String mainJs = null;
        byte[] pkg = files.get("package.json");
        if (pkg != null) {
            try {
                mainJs = new JSONObject(new String(pkg, StandardCharsets.UTF_8)).optString("main", "index.js");
            } catch (JSONException ignored) {
                // 読めなければ探すだけ
            }
        }
        if (mainJs != null) {
            mainJs = mainJs.replaceFirst("^\\./", "");
            if (!files.containsKey(mainJs) && files.containsKey(mainJs + ".js")) mainJs += ".js";
            byte[] js = files.get(mainJs);
            if (js != null) {
                String s = new String(js, StandardCharsets.UTF_8);
                String base = mainJs.contains("/") ? mainJs.substring(0, mainJs.lastIndexOf('/') + 1) : "";
                Matcher m = Pattern.compile("['\"`]([^'\"`]*?\\.html?)['\"`]").matcher(s);
                while (m.find()) {
                    String h = m.group(1).replaceFirst("^file://", "").replaceFirst("^\\$\\{__dirname\\}/?", "")
                            .replaceFirst("^\\./", "").replaceFirst("^/", "");
                    for (String cand : new String[]{base + h, h}) {
                        String norm = normalize(cand);
                        if (norm != null && files.containsKey(norm)) return norm;
                    }
                }
            }
        }
        String best = null;
        for (String k : files.keySet()) {
            if (k.endsWith("index.html") && (best == null || k.length() < best.length())) best = k;
        }
        if (best != null) return best;
        for (String k : files.keySet()) if (k.endsWith(".html")) return k;
        return null;
    }

    private static String normalize(String p) {
        List<String> out = new ArrayList<>();
        for (String s : p.split("/")) {
            if (s.isEmpty() || s.equals(".")) continue;
            if (s.equals("..")) {
                if (out.isEmpty()) return null;
                out.remove(out.size() - 1);
            } else out.add(s);
        }
        return String.join("/", out);
    }

    private static String str(Map<String, Object> m, String k, String def) {
        Object v = m.get(k);
        return v instanceof String && !((String) v).trim().isEmpty() ? ((String) v).trim() : def;
    }

    private static void deleteTree(File f) {
        File[] fs = f.listFiles();
        if (fs != null) for (File x : fs) deleteTree(x);
        f.delete();
    }

    // ------------------------------------------------------------------ Info.plist (XML と、バイナリの bplist00)

    static final class Plist {
        static Map<String, Object> read(File f) throws IOException {
            byte[] d = java.nio.file.Files.readAllBytes(f.toPath());
            if (d.length > 8 && new String(d, 0, 8, StandardCharsets.US_ASCII).equals("bplist00")) return binary(d);
            return xml(new String(d, StandardCharsets.UTF_8));
        }

        /** XML の plist (いちばん上の dict の、文字の値だけ) */
        static Map<String, Object> xml(String s) {
            Map<String, Object> m = new LinkedHashMap<>();
            Matcher x = Pattern.compile("<key>([^<]*)</key>\\s*<string>([^<]*)</string>").matcher(s);
            while (x.find()) m.putIfAbsent(unescape(x.group(1)), unescape(x.group(2)));
            return m;
        }

        private static String unescape(String s) {
            return s.replace("&lt;", "<").replace("&gt;", ">").replace("&quot;", "\"").replace("&apos;", "'").replace("&amp;", "&");
        }

        /** バイナリの plist (いちばん上の dict の、文字の値だけ) */
        static Map<String, Object> binary(byte[] d) throws IOException {
            if (d.length < 40) throw new IOException("Info.plist が短すぎます");
            int t = d.length - 32;
            int offSize = d[t + 6] & 0xff, refSize = d[t + 7] & 0xff;
            long numObjects = be(d, t + 8, 8), top = be(d, t + 16, 8), table = be(d, t + 24, 8);
            if (offSize < 1 || offSize > 8 || refSize < 1 || refSize > 8 || numObjects > 1_000_000 || table >= d.length) {
                throw new IOException("Info.plist (バイナリ) が壊れています");
            }
            long[] offs = new long[(int) numObjects];
            for (int i = 0; i < numObjects; i++) offs[i] = be(d, (int) (table + (long) i * offSize), offSize);
            Map<String, Object> m = new LinkedHashMap<>();
            int p = (int) offs[(int) top];
            int marker = d[p] & 0xff;
            if ((marker >> 4) != 0xD) throw new IOException("Info.plist の形が違います");
            int[] cnt = count(d, p, marker);
            int n = cnt[0], q = cnt[1];
            for (int i = 0; i < n; i++) {
                int kr = (int) be(d, q + i * refSize, refSize), vr = (int) be(d, q + (n + i) * refSize, refSize);
                String k = string(d, (int) offs[kr]);
                String v = string(d, (int) offs[vr]);
                if (k != null && v != null) m.put(k, v);
            }
            return m;
        }

        /** {数, 中身の始まり} */
        private static int[] count(byte[] d, int p, int marker) {
            int n = marker & 0xf, q = p + 1;
            if (n == 0xf) {
                int im = d[q] & 0xff;
                int len = 1 << (im & 0xf);
                n = (int) be(d, q + 1, len);
                q += 1 + len;
            }
            return new int[]{n, q};
        }

        private static String string(byte[] d, int p) {
            int marker = d[p] & 0xff, type = marker >> 4;
            if (type != 5 && type != 6) return null;
            int[] c = count(d, p, marker);
            if (type == 5) return new String(d, c[1], c[0], StandardCharsets.US_ASCII);
            return new String(d, c[1], c[0] * 2, StandardCharsets.UTF_16BE);
        }

        private static long be(byte[] d, int p, int n) {
            long v = 0;
            for (int i = 0; i < n; i++) v = (v << 8) | (d[p + i] & 0xff);
            return v;
        }
    }

    // ------------------------------------------------------------------ アイコン (.icns)

    static final class Icns {
        /** .icns の中の PNG のうち、ちょうどよい大きさのもの (無ければ null) */
        static byte[] bestPng(File f) throws IOException {
            byte[] d = java.nio.file.Files.readAllBytes(f.toPath());
            if (d.length < 8 || d[0] != 'i' || d[1] != 'c' || d[2] != 'n' || d[3] != 's') return null;
            byte[] best = null;
            int p = 8;
            while (p + 8 <= d.length) {
                int len = (int) ((d[p + 4] & 0xffL) << 24 | (d[p + 5] & 0xff) << 16 | (d[p + 6] & 0xff) << 8 | (d[p + 7] & 0xff));
                if (len < 8 || p + len > d.length) break;
                if (len > 16 && (d[p + 8] & 0xff) == 0x89 && d[p + 9] == 'P' && d[p + 10] == 'N' && d[p + 11] == 'G') {
                    byte[] png = java.util.Arrays.copyOfRange(d, p + 8, p + len);
                    int w = png.length > 24 ? (png[16] & 0xff) << 24 | (png[17] & 0xff) << 16 | (png[18] & 0xff) << 8 | (png[19] & 0xff) : 0;
                    // 256 にいちばん近いものを選ぶ
                    if (best == null || Math.abs(w - 256) < Math.abs(width(best) - 256)) best = png;
                }
                p += len;
            }
            return best;
        }

        private static int width(byte[] png) {
            return (png[16] & 0xff) << 24 | (png[17] & 0xff) << 16 | (png[18] & 0xff) << 8 | (png[19] & 0xff);
        }
    }

    // ------------------------------------------------------------------ Mac の実行ファイル (Mach-O)

    static final class MachO {
        static String describe(File f) {
            byte[] h = new byte[4096];
            int n;
            try (RandomAccessFile r = new RandomAccessFile(f, "r")) {
                n = r.read(h);
            } catch (IOException e) {
                return "読めません";
            }
            if (n < 8) return "短すぎるファイル";
            if (h[0] == '#' && h[1] == '!') return "スクリプト (" + new String(h, 0, Math.min(n, 60), StandardCharsets.UTF_8).split("\n")[0] + ")";
            long magicBe = (h[0] & 0xffL) << 24 | (h[1] & 0xff) << 16 | (h[2] & 0xff) << 8 | (h[3] & 0xff);
            if (magicBe == 0xcafebabeL) {
                int count = (h[4] & 0xff) << 24 | (h[5] & 0xff) << 16 | (h[6] & 0xff) << 8 | (h[7] & 0xff);
                List<String> cpus = new ArrayList<>();
                for (int i = 0; i < count && i < 8 && 8 + i * 20 + 4 <= n; i++) {
                    int o = 8 + i * 20;
                    cpus.add(cpu((h[o] & 0xff) << 24 | (h[o + 1] & 0xff) << 16 | (h[o + 2] & 0xff) << 8 | (h[o + 3] & 0xff)));
                }
                return "Mac の実行ファイル (Mach-O・ユニバーサル: " + String.join(" と ", cpus) + ")";
            }
            long magicLe = (h[3] & 0xffL) << 24 | (h[2] & 0xff) << 16 | (h[1] & 0xff) << 8 | (h[0] & 0xff);
            if (magicLe == 0xfeedfacfL || magicLe == 0xfeedfaceL) {
                int ct = (h[7] & 0xff) << 24 | (h[6] & 0xff) << 16 | (h[5] & 0xff) << 8 | (h[4] & 0xff);
                return "Mac の実行ファイル (Mach-O・" + cpu(ct) + ")";
            }
            return "形式の分からないファイル";
        }

        private static String cpu(int t) {
            switch (t) {
                case 0x0100000c: return "Apple シリコン (arm64)";
                case 0x01000007: return "Intel (x86_64)";
                case 7: return "Intel (32bit)";
                case 18: return "PowerPC";
                case 0x01000012: return "PowerPC64";
                default: return "CPU 0x" + Integer.toHexString(t);
            }
        }
    }

    // ------------------------------------------------------------------ Electron の app.asar

    static final class Asar {
        /** app.asar の中のファイルを全部読む (unpacked にあるものはそこから) */
        static void readAll(File asar, File unpackedDir, Map<String, byte[]> out, long max) throws IOException {
            try (RandomAccessFile r = new RandomAccessFile(asar, "r")) {
                byte[] h = new byte[16];
                r.readFully(h);
                long headerPickle = le(h, 4);
                long jsonLen = le(h, 12);
                if (headerPickle <= 0 || headerPickle > 64L * 1024 * 1024 || jsonLen > headerPickle) {
                    throw new IOException("app.asar が壊れています");
                }
                byte[] json = new byte[(int) jsonLen];
                r.seek(16);
                r.readFully(json);
                long base = 8 + headerPickle;
                JSONObject root;
                try {
                    root = new JSONObject(new String(json, StandardCharsets.UTF_8));
                } catch (JSONException e) {
                    throw new IOException("app.asar の目次が読めません");
                }
                walk(r, base, root.optJSONObject("files"), "", unpackedDir, out, new long[]{0}, max);
            }
        }

        private static void walk(RandomAccessFile r, long base, JSONObject files, String prefix, File unpacked,
                                 Map<String, byte[]> out, long[] total, long max) throws IOException {
            if (files == null) return;
            java.util.Iterator<String> it = files.keys();
            while (it.hasNext()) {
                String name = it.next();
                JSONObject e = files.optJSONObject(name);
                if (e == null || name.contains("/") || name.equals("..")) continue;
                String path = prefix + name;
                if (e.has("files")) {
                    if (!skip(path + "/x")) walk(r, base, e.optJSONObject("files"), path + "/", unpacked, out, total, max);
                    continue;
                }
                if (e.has("link") || skip(path)) continue;
                long size = e.optLong("size", -1);
                if (size < 0) continue;
                total[0] += size;
                if (total[0] > max) throw new IOException("中身が大きすぎます (" + max / 1024 / 1024 + "MB まで)");
                byte[] d;
                if (e.optBoolean("unpacked", false)) {
                    File f = new File(unpacked, path);
                    if (!f.isFile()) continue;
                    d = java.nio.file.Files.readAllBytes(f.toPath());
                } else {
                    long off = Long.parseLong(e.optString("offset", "0"));
                    d = new byte[(int) size];
                    r.seek(base + off);
                    r.readFully(d);
                }
                out.put(path, d);
            }
        }

        private static long le(byte[] b, int p) {
            return (b[p] & 0xffL) | (b[p + 1] & 0xffL) << 8 | (b[p + 2] & 0xffL) << 16 | (b[p + 3] & 0xffL) << 24;
        }
    }
}
