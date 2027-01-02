package site.springcat.bionicrunner;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Android の「実行の形」を調べる (Android の API は使わないので、PC でも試せる):
 *   - .dex (と、中に classes.dex がある .jar): 中から、実行の入口 (public static void main(String[])) を持つクラスを探す
 *   - .so (共有ライブラリ): 外から呼べる関数の名前の一覧を読む
 *   - 分割 APK のまとめ (.apks・.xapk・.apkm): 中の APK の一覧
 */
final class AndroidFormats {

    private AndroidFormats() {
    }

    // ------------------------------------------------------------------ dex

    static boolean isDex(File f) {
        byte[] h = head(f, 8);
        return h.length == 8 && h[0] == 'd' && h[1] == 'e' && h[2] == 'x' && h[3] == '\n' && h[7] == 0;
    }

    /** zip (.jar・.zip) で、中に classes.dex があるもの (Android の d8 などで作ったもの) */
    static boolean isDexJar(File f) {
        try (ZipFile z = new ZipFile(f)) {
            return z.getEntry("classes.dex") != null && z.getEntry("AndroidManifest.xml") == null;
        } catch (IOException e) {
            return false;
        }
    }

    /** dex の中の、main を持つクラスの名前 (「com.example.Main」の形)。jar なら classes*.dex をすべて見る */
    static List<String> dexMainClasses(File f) throws IOException {
        List<String> out = new ArrayList<>();
        if (isDex(f)) {
            mains(readAll(new FileInputStream(f), 256L * 1024 * 1024), out);
            return out;
        }
        try (ZipFile z = new ZipFile(f)) {
            Enumeration<? extends ZipEntry> es = z.entries();
            while (es.hasMoreElements()) {
                ZipEntry e = es.nextElement();
                if (e.getName().matches("classes\\d*\\.dex")) mains(readAll(z.getInputStream(e), 256L * 1024 * 1024), out);
            }
        }
        return out;
    }

    /** method_ids から、名前が main で、引数が String[] 1 つ・戻りが void のものを持つクラスを集める */
    private static void mains(byte[] d, List<String> out) throws IOException {
        if (d.length < 0x70 || d[0] != 'd' || d[1] != 'e' || d[2] != 'x') throw new IOException("dex の形ではありません");
        int stringIdsSize = u32(d, 0x38), stringIdsOff = u32(d, 0x3c);
        int typeIdsOff = u32(d, 0x44);
        int protoIdsOff = u32(d, 0x4c);
        int methodIdsSize = u32(d, 0x58), methodIdsOff = u32(d, 0x5c);
        for (int i = 0; i < methodIdsSize; i++) {
            int m = methodIdsOff + i * 8;
            if (m + 8 > d.length) break;
            int classIdx = u16(d, m), protoIdx = u16(d, m + 2), nameIdx = u32(d, m + 4);
            if (nameIdx >= stringIdsSize || !"main".equals(string(d, stringIdsOff, nameIdx))) continue;
            int p = protoIdsOff + protoIdx * 12;
            int returnType = u32(d, p + 4), paramsOff = u32(d, p + 8);
            if (!"V".equals(type(d, stringIdsOff, typeIdsOff, returnType)) || paramsOff == 0) continue;
            int n = u32(d, paramsOff);
            if (n != 1 || !"[Ljava/lang/String;".equals(type(d, stringIdsOff, typeIdsOff, u16(d, paramsOff + 4)))) continue;
            String cls = type(d, stringIdsOff, typeIdsOff, classIdx);
            if (cls.startsWith("L") && cls.endsWith(";")) {
                String name = cls.substring(1, cls.length() - 1).replace('/', '.');
                if (!out.contains(name)) out.add(name);
            }
        }
    }

    private static String type(byte[] d, int stringIdsOff, int typeIdsOff, int typeIdx) {
        return string(d, stringIdsOff, u32(d, typeIdsOff + typeIdx * 4));
    }

    /** string_data: uleb128 の長さのあとに MUTF-8 の文字列 (ここで使う名前は ASCII なので、そのまま読む) */
    private static String string(byte[] d, int stringIdsOff, int idx) {
        int off = u32(d, stringIdsOff + idx * 4);
        while (off < d.length && (d[off] & 0x80) != 0) off++;
        off++;
        int end = off;
        while (end < d.length && d[end] != 0) end++;
        return new String(d, off, end - off, StandardCharsets.UTF_8);
    }

    // ------------------------------------------------------------------ .so

    /** 共有ライブラリの、外から呼べる関数の名前 (定義されている FUNC の GLOBAL・WEAK) */
    static List<String> soExports(File f) throws IOException {
        List<String> out = new ArrayList<>();
        try (RandomAccessFile raf = new RandomAccessFile(f, "r")) {
            byte[] h = new byte[64];
            raf.readFully(h);
            if (h[0] != 0x7f || h[1] != 'E' || h[2] != 'L' || h[3] != 'F') throw new IOException("ELF の形ではありません");
            boolean is64 = h[4] == 2, le = h[5] == 1;
            long shoff = is64 ? num(h, 0x28, 8, le) : num(h, 0x20, 4, le);
            int shentsize = (int) num(h, is64 ? 0x3a : 0x2e, 2, le), shnum = (int) num(h, is64 ? 0x3c : 0x30, 2, le);
            if (shoff <= 0 || shnum <= 0 || shnum > 10000) throw new IOException("節の見出しがありません");
            byte[] sh = new byte[shentsize * shnum];
            raf.seek(shoff);
            raf.readFully(sh);
            for (int i = 0; i < shnum; i++) {
                int b = i * shentsize;
                int type = (int) num(sh, b + 4, 4, le);
                if (type != 11) continue; // SHT_DYNSYM
                long off = is64 ? num(sh, b + 0x18, 8, le) : num(sh, b + 0x10, 4, le);
                long size = is64 ? num(sh, b + 0x20, 8, le) : num(sh, b + 0x14, 4, le);
                int link = (int) num(sh, b + (is64 ? 0x28 : 0x18), 4, le);
                long ent = is64 ? num(sh, b + 0x38, 8, le) : num(sh, b + 0x24, 4, le);
                int lb = link * shentsize;
                long stroff = is64 ? num(sh, lb + 0x18, 8, le) : num(sh, lb + 0x10, 4, le);
                long strsize = is64 ? num(sh, lb + 0x20, 8, le) : num(sh, lb + 0x14, 4, le);
                if (size > 64L * 1024 * 1024 || strsize > 64L * 1024 * 1024 || ent <= 0) break;
                byte[] syms = new byte[(int) size], strs = new byte[(int) strsize];
                raf.seek(off);
                raf.readFully(syms);
                raf.seek(stroff);
                raf.readFully(strs);
                for (int s = 0; s + ent <= size; s += ent) {
                    long name = num(syms, s, 4, le);
                    int info = syms[s + (is64 ? 4 : 12)] & 255;
                    int shndx = (int) num(syms, s + (is64 ? 6 : 14), 2, le);
                    int bind = info >> 4, stype = info & 15;
                    if (stype != 2 || shndx == 0 || (bind != 1 && bind != 2) || name <= 0 || name >= strsize) continue;
                    int e = (int) name;
                    while (e < strs.length && strs[e] != 0) e++;
                    String n = new String(strs, (int) name, e - (int) name, StandardCharsets.UTF_8);
                    if (!n.isEmpty() && !out.contains(n)) out.add(n);
                }
                break;
            }
        }
        java.util.Collections.sort(out);
        return out;
    }

    /** JNI の関数 (Java から呼ぶもの。ここから呼ぶと JNIEnv が無いので落ちる) */
    static boolean isJni(String symbol) {
        return symbol.startsWith("Java_") || symbol.equals("JNI_OnLoad") || symbol.equals("JNI_OnUnload");
    }

    // ------------------------------------------------------------------ 分割 APK のまとめ

    /**
     * 分割 APK のまとめ (.apks: bundletool の出力・.xapk・.apkm) なら、入れる APK の名前の一覧。違えば null。
     * .apks は splits/ の中を (standalones/ は古い端末用なので使わない)、ほかは一番上の .apk を使う
     */
    static List<String> bundleApks(File f, String name) {
        String n = name.toLowerCase(Locale.ROOT);
        if (!(n.endsWith(".apks") || n.endsWith(".xapk") || n.endsWith(".apkm"))) return null;
        List<String> splits = new ArrayList<>(), top = new ArrayList<>();
        try (ZipFile z = new ZipFile(f)) {
            if (z.getEntry("AndroidManifest.xml") != null) return null; // ふつうの APK
            Enumeration<? extends ZipEntry> es = z.entries();
            while (es.hasMoreElements()) {
                String e = es.nextElement().getName();
                if (!e.toLowerCase(Locale.ROOT).endsWith(".apk") || e.contains("..")) continue;
                if (e.startsWith("splits/")) splits.add(e);
                else if (!e.contains("/")) top.add(e);
            }
        } catch (IOException e) {
            return null;
        }
        List<String> out = splits.isEmpty() ? top : splits;
        return out.isEmpty() ? null : out;
    }

    /** まとめの中の、ゲームなどの追加データ (Android/obb/<パッケージ>/…) の名前 */
    static List<String> bundleObbs(File f) {
        List<String> out = new ArrayList<>();
        try (ZipFile z = new ZipFile(f)) {
            Enumeration<? extends ZipEntry> es = z.entries();
            while (es.hasMoreElements()) {
                String e = es.nextElement().getName();
                if (e.startsWith("Android/obb/") && !e.endsWith("/") && !e.contains("..")) out.add(e);
            }
        } catch (IOException ignored) {
            // 無し
        }
        return out;
    }

    /** 中の APK のうち、本体 (base) を選ぶ: base.apk・base-master.apk・パッケージ名の .apk の順 */
    static String baseApk(List<String> apks) {
        for (String a : apks) {
            String b = a.substring(a.lastIndexOf('/') + 1).toLowerCase(Locale.ROOT);
            if (b.equals("base.apk") || b.equals("base-master.apk")) return a;
        }
        for (String a : apks) {
            String b = a.substring(a.lastIndexOf('/') + 1).toLowerCase(Locale.ROOT);
            if (!b.startsWith("split_") && !b.startsWith("config.") && !b.contains("-")) return a;
        }
        return apks.get(0);
    }

    // ------------------------------------------------------------------ 道具

    private static byte[] head(File f, int n) {
        byte[] b = new byte[n];
        try (InputStream in = new FileInputStream(f)) {
            int got = 0;
            while (got < n) {
                int r = in.read(b, got, n - got);
                if (r < 0) break;
                got += r;
            }
            return got == n ? b : new byte[0];
        } catch (IOException e) {
            return new byte[0];
        }
    }

    private static byte[] readAll(InputStream in, long limit) throws IOException {
        try (InputStream i = in) {
            java.io.ByteArrayOutputStream bo = new java.io.ByteArrayOutputStream();
            byte[] buf = new byte[65536];
            int n;
            long total = 0;
            while ((n = i.read(buf)) > 0) {
                total += n;
                if (total > limit) throw new IOException("大きすぎます");
                bo.write(buf, 0, n);
            }
            return bo.toByteArray();
        }
    }

    private static int u16(byte[] b, int i) {
        return (b[i] & 255) | ((b[i + 1] & 255) << 8);
    }

    private static int u32(byte[] b, int i) {
        return (b[i] & 255) | ((b[i + 1] & 255) << 8) | ((b[i + 2] & 255) << 16) | ((b[i + 3] & 255) << 24);
    }

    private static long num(byte[] b, int at, int len, boolean le) {
        long v = 0;
        for (int i = 0; i < len; i++) v = (v << 8) | (b[at + (le ? len - 1 - i : i)] & 255);
        return v;
    }
}
