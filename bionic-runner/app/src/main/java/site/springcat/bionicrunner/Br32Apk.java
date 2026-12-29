package site.springcat.bionicrunner;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.io.OutputStreamWriter;
import java.io.Writer;
import java.nio.charset.StandardCharsets;
import java.security.PrivateKey;
import java.security.cert.X509Certificate;
import java.util.Enumeration;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.concurrent.TimeUnit;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * 32bit の ARM の部品 (lib/armeabi-v7a/*.so) しか無い APK を、前もって 64bit に翻訳して入れられる形にする。
 * <p>
 * 部品ごとに翻訳の道具 (libbr32conv.so) を動かし、AArch64 のコードにした .so を lib/arm64-v8a/ に入れる。
 * 翻訳した .so は、実行の仕組み (libbr32rt.so) を使うので、それも一緒に入れる。32bit の部品は外す。
 * Java から呼ばれる関数 (Java_...) の引数の形は、dex の native のメソッドから調べて道具に渡す。
 * 署名がこわれるので、このアプリの鍵で署名し直す (v2)。
 * Android に頼らない部分だけなので、PC の Java でも確かめられる。
 */
final class Br32Apk {

    interface Progress {
        void step(String text);
    }

    private Br32Apk() {
    }

    /** 翻訳できる 32bit の CPU (この順に探す) */
    static String sourceAbi(java.util.Set<String> abis) {
        if (abis.contains("armeabi-v7a")) return "armeabi-v7a";
        if (abis.contains("armeabi")) return "armeabi";
        return null;
    }

    /**
     * in を翻訳して out を作る。conv = 翻訳の道具、rt = 実行の仕組み (libbr32rt.so)、work = 作業用のフォルダ。
     * 戻り値: 翻訳した部品の名前と、道具が出した一言 (命令の数など)
     */
    static Map<String, String> translate(File in, File out, File conv, File rt, File work, PrivateKey key,
                                         X509Certificate cert, Progress pr) throws Exception {
        Map<String, List<String>> libs = ApkAbi.libs(in);
        String abi = sourceAbi(libs.keySet());
        if (abi == null) throw new IOException("ARM の 32bit の部品 (armeabi-v7a) がありません");
        File src = new File(work, "in");
        File dst = new File(work, "out");
        if (!src.isDirectory() && !src.mkdirs()) throw new IOException("作業用のフォルダを作れません");
        if (!dst.isDirectory() && !dst.mkdirs()) throw new IOException("作業用のフォルダを作れません");
        // Java から呼ばれる関数の形
        pr.step("アプリのコードから、部品の関数の形を調べています…");
        File sh = new File(work, "shorty.txt");
        try (Writer w = new OutputStreamWriter(new FileOutputStream(sh), StandardCharsets.UTF_8)) {
            for (Map.Entry<String, String> e : nativeShorties(in).entrySet()) w.write(e.getKey() + " " + e.getValue() + "\n");
        }
        Map<String, File> add = new LinkedHashMap<>();
        Map<String, String> notes = new TreeMap<>();
        List<String> names = libs.get(abi);
        int i = 0;
        try (ZipFile z = new ZipFile(in)) {
            for (String so : names) {
                i++;
                pr.step("部品を翻訳しています (" + i + "/" + names.size() + ") " + so);
                File a = new File(src, so), b = new File(dst, so);
                ZipEntry e = z.getEntry("lib/" + abi + "/" + so);
                try (InputStream is = z.getInputStream(e); OutputStream os = new FileOutputStream(a)) {
                    byte[] buf = new byte[1 << 16];
                    int n;
                    while ((n = is.read(buf)) > 0) os.write(buf, 0, n);
                }
                notes.put(so, run(conv, a, b, sh));
                a.delete();
                add.put("lib/arm64-v8a/" + so, b);
            }
        }
        if (!add.containsKey("lib/arm64-v8a/libbr32rt.so")) add.put("lib/arm64-v8a/libbr32rt.so", rt);
        pr.step("APK にまとめて、署名し直しています…");
        ApkAbi.replaceAbis(in, out, ApkAbi.ABI32, add, key, cert);
        return notes;
    }

    /** 道具を動かす。うまくいかなければ、道具の言葉で IOException */
    private static String run(File conv, File a, File b, File sh) throws IOException, InterruptedException {
        ProcessBuilder pb = new ProcessBuilder(conv.getAbsolutePath(), a.getAbsolutePath(), b.getAbsolutePath(), sh.getAbsolutePath());
        pb.redirectErrorStream(true);
        Process p = pb.start();
        StringBuilder sb = new StringBuilder();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8))) {
            String line;
            while ((line = r.readLine()) != null) {
                if (sb.length() < 4000) sb.append(line).append('\n');
            }
        }
        if (!p.waitFor(10, TimeUnit.MINUTES)) {
            p.destroy();
            throw new IOException(a.getName() + ": 翻訳が終わりません");
        }
        String msg = sb.toString().trim();
        if (p.exitValue() != 0 || !b.isFile()) throw new IOException(a.getName() + ": " + (msg.isEmpty() ? "翻訳できません" : msg));
        return msg.replaceFirst("^br32conv: ", "");
    }

    // ------------------------------------------------------------------ dex の native のメソッド

    /**
     * classes*.dex の native のメソッドの、JNI の名前 (Java_クラス_メソッド と、引数つきの長い名前) → shorty
     * (戻り値の型と引数の型を 1 文字ずつ。L は物)
     */
    static Map<String, String> nativeShorties(File apk) throws IOException {
        Map<String, String> m = new TreeMap<>();
        try (ZipFile z = new ZipFile(apk)) {
            Enumeration<? extends ZipEntry> es = z.entries();
            while (es.hasMoreElements()) {
                ZipEntry e = es.nextElement();
                if (!e.getName().matches("classes\\d*\\.dex")) continue;
                byte[] d;
                try (InputStream in = z.getInputStream(e)) {
                    d = AiApk.readAll(in);
                }
                try {
                    dexNatives(d, m);
                } catch (RuntimeException ex) {
                    // こわれた dex は飛ばす (その関数は引数の形がわからないまま)
                }
            }
        }
        return m;
    }

    private static void dexNatives(byte[] d, Map<String, String> out) {
        if (d.length < 0x70 || d[0] != 'd' || d[1] != 'e' || d[2] != 'x') return;
        int strOff = u32(d, 0x3C), typeOff = u32(d, 0x44), protoOff = u32(d, 0x4C);
        int methOff = u32(d, 0x5C), nclass = u32(d, 0x60), classOff = u32(d, 0x64);
        for (int c = 0; c < nclass; c++) {
            int cd = classOff + c * 32;
            int dataOff = u32(d, cd + 24);
            if (dataOff == 0) continue;
            String cls = null;
            int[] p = {dataOff};
            int sf = uleb(d, p), inf = uleb(d, p), dm = uleb(d, p), vm = uleb(d, p);
            for (int k = 0; k < sf + inf; k++) {
                uleb(d, p);
                uleb(d, p);
            }
            for (int list = 0; list < 2; list++) {
                int n = list == 0 ? dm : vm, idx = 0;
                for (int k = 0; k < n; k++) {
                    idx += uleb(d, p);
                    int acc = uleb(d, p);
                    uleb(d, p);
                    if ((acc & 0x100) == 0) continue;
                    if (cls == null) {
                        String desc = str(d, strOff, u32(d, typeOff + 4 * u32(d, cd)));
                        cls = mangle(desc.substring(1, desc.length() - 1));
                    }
                    int mo = methOff + idx * 8;
                    int proto = u16(d, mo + 2);
                    String name = str(d, strOff, u32(d, mo + 4));
                    int po = protoOff + proto * 12;
                    String shorty = str(d, strOff, u32(d, po));
                    int params = u32(d, po + 8);
                    StringBuilder sig = new StringBuilder();
                    if (params != 0) {
                        int np = u32(d, params);
                        for (int q = 0; q < np; q++) sig.append(str(d, strOff, u32(d, typeOff + 4 * u16(d, params + 4 + 2 * q))));
                    }
                    String base = "Java_" + cls + "_" + mangle(name);
                    out.put(base, shorty);
                    out.put(base + "__" + mangle(sig.toString()), shorty);
                }
            }
        }
    }

    /** JNI の名前の決まりで書き換える */
    static String mangle(String s) {
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < s.length(); i++) {
            char ch = s.charAt(i);
            if (ch == '/') sb.append('_');
            else if (ch == '_') sb.append("_1");
            else if (ch == ';') sb.append("_2");
            else if (ch == '[') sb.append("_3");
            else if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) sb.append(ch);
            else sb.append(String.format(java.util.Locale.ROOT, "_0%04x", (int) ch));
        }
        return sb.toString();
    }

    private static int u32(byte[] d, int o) {
        return (d[o] & 0xff) | (d[o + 1] & 0xff) << 8 | (d[o + 2] & 0xff) << 16 | (d[o + 3] & 0xff) << 24;
    }

    private static int u16(byte[] d, int o) {
        return (d[o] & 0xff) | (d[o + 1] & 0xff) << 8;
    }

    private static int uleb(byte[] d, int[] p) {
        int r = 0, sh = 0;
        while (true) {
            int b = d[p[0]++] & 0xff;
            r |= (b & 0x7f) << sh;
            if (b < 0x80) return r;
            sh += 7;
        }
    }

    /** dex の文字列 (MUTF-8) */
    private static String str(byte[] d, int strOff, int idx) {
        int[] p = {u32(d, strOff + 4 * idx)};
        int len = uleb(d, p);
        StringBuilder sb = new StringBuilder(len);
        int o = p[0];
        while (sb.length() < len) {
            int b = d[o++] & 0xff;
            if (b < 0x80) sb.append((char) b);
            else if ((b & 0xe0) == 0xc0) sb.append((char) ((b & 0x1f) << 6 | (d[o++] & 0x3f)));
            else {
                int b2 = d[o++] & 0x3f, b3 = d[o++] & 0x3f;
                sb.append((char) ((b & 0x0f) << 12 | b2 << 6 | b3));
            }
        }
        return sb.toString();
    }

    /** 試し用 (PC の Java): 名前と shorty を出す */
    public static void main(String[] a) throws Exception {
        for (Map.Entry<String, String> e : nativeShorties(new File(a[0])).entrySet()) System.out.println(e.getKey() + " " + e.getValue());
    }
}
