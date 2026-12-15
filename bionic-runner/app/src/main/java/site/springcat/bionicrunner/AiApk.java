package site.springcat.bionicrunner;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.security.PrivateKey;
import java.security.Signature;
import java.security.cert.X509Certificate;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

/**
 * 「AI に作らせる」の APK を、端末の上で作る (外部の道具は使わない)。
 *
 * 1. ひな形 (assets/aimake/template.apk。WebView で assets/index.html を出すだけのアプリ) を読む
 * 2. AndroidManifest.xml (バイナリ XML) の文字列の表を書き換える: パッケージ名と、アプリの名前 (AIAPPLABEL)
 * 3. AI が書いた index.html を assets/ に入れ、zip を作り直す (無圧縮のものは 4 バイト境界にそろえる)
 * 4. APK 署名方式 v2 で署名する (minSdk 24 なので v2 だけでよい)
 *
 * AI がほかの場所で作った APK を、この端末の鍵で署名し直すこともできる ({@link #resign})。
 *
 * Android に頼らない部分だけなので、PC の Java でも確かめられる。
 */
final class AiApk {

    static final String TEMPLATE_PACKAGE = "site.springcat.aiapp.template";
    static final String TEMPLATE_LABEL = "AIAPPLABEL";

    private AiApk() {
    }

    /** ひな形と中身から、署名する前の APK (zip) を作る */
    static byte[] build(InputStream template, String pkg, String label, Map<String, byte[]> assets) throws IOException {
        Map<String, byte[]> entries = new LinkedHashMap<>();
        Map<String, Boolean> stored = new LinkedHashMap<>();
        try (ZipInputStream zin = new ZipInputStream(template)) {
            ZipEntry e;
            while ((e = zin.getNextEntry()) != null) {
                String n = e.getName();
                if (e.isDirectory() || n.startsWith("META-INF/") || n.startsWith("assets/")) continue;
                entries.put(n, readAll(zin));
                stored.put(n, e.getMethod() == ZipEntry.STORED || n.equals("resources.arsc"));
            }
        }
        byte[] manifest = entries.get("AndroidManifest.xml");
        if (manifest == null) throw new IOException("ひな形に AndroidManifest.xml がありません");
        Map<String, String> rep = new LinkedHashMap<>();
        rep.put(TEMPLATE_PACKAGE, pkg);
        rep.put(TEMPLATE_LABEL, label);
        entries.put("AndroidManifest.xml", replaceStrings(manifest, rep));
        for (Map.Entry<String, byte[]> a : assets.entrySet()) {
            entries.put("assets/" + a.getKey(), a.getValue());
            stored.put("assets/" + a.getKey(), false);
        }
        return zip(entries, stored);
    }

    /** 署名し直せる APK の大きさの上限 (全部をメモリに読むため) */
    static final long MAX_RESIGN = 64L * 1024 * 1024;
    /** 署名し直すときの、中身を全部広げた大きさの上限 (圧縮の爆弾よけ) */
    static final long MAX_RESIGN_UNPACKED = 192L * 1024 * 1024;

    /**
     * ほかで作られた APK (AI が作ったもの) の署名を外して、key で署名し直す (v2)。中身の順番と圧縮のしかたは
     * そのまま。ただし resources.arsc は無圧縮にする (Android 11 からの決まり)。無圧縮の .so は 16KB の境界に、
     * ほかの無圧縮のものは 4 バイトの境界にそろえる (zipalign -p と同じ)
     */
    static byte[] resign(File apk, PrivateKey key, X509Certificate cert) throws Exception {
        if (apk.length() > MAX_RESIGN) {
            throw new IOException("APK が大きすぎて署名し直せません (" + MAX_RESIGN / 1024 / 1024 + "MB まで)");
        }
        Map<String, byte[]> entries = new LinkedHashMap<>();
        Map<String, Boolean> stored = new HashMap<>();
        long total = 0;
        try (ZipFile z = new ZipFile(apk)) {
            Enumeration<? extends ZipEntry> en = z.entries();
            while (en.hasMoreElements()) {
                ZipEntry e = en.nextElement();
                String name = e.getName();
                if (e.isDirectory() || isSignatureFile(name) || entries.containsKey(name)) continue;
                byte[] data;
                try (InputStream in = z.getInputStream(e)) {
                    data = readLimited(in, MAX_RESIGN_UNPACKED - total);
                }
                total += data.length;
                entries.put(name, data);
                stored.put(name, e.getMethod() == ZipEntry.STORED || name.equals("resources.arsc"));
            }
        }
        if (!entries.containsKey("AndroidManifest.xml")) throw new IOException("AndroidManifest.xml がありません (APK ではありません)");
        return signV2(zip(entries, stored), key, cert);
    }

    /** 古い形 (v1) の署名のファイルか (META-INF/MANIFEST.MF・*.SF・*.RSA・*.DSA・*.EC) */
    static boolean isSignatureFile(String name) {
        if (!name.startsWith("META-INF/")) return false;
        String n = name.substring(9).toUpperCase(Locale.ROOT);
        if (n.contains("/")) return false;
        return n.equals("MANIFEST.MF") || n.endsWith(".SF") || n.endsWith(".RSA") || n.endsWith(".DSA") || n.endsWith(".EC");
    }

    /** 新しい形 (v2 以上) の署名のブロックがあるか (中央ディレクトリのすぐ前の「APK Sig Block 42」) */
    static boolean hasSigningBlock(File apk) {
        try (java.io.RandomAccessFile raf = new java.io.RandomAccessFile(apk, "r")) {
            long len = raf.length();
            if (len < 22) return false;
            int tail = (int) Math.min(len, 22 + 65535);
            byte[] t = new byte[tail];
            raf.seek(len - tail);
            raf.readFully(t);
            for (int i = tail - 22; i >= 0; i--) {
                if (t[i] == 0x50 && t[i + 1] == 0x4b && t[i + 2] == 0x05 && t[i + 3] == 0x06) {
                    long cd = ByteBuffer.wrap(t, i + 16, 4).order(ByteOrder.LITTLE_ENDIAN).getInt() & 0xffffffffL;
                    if (cd < 16 || cd > len) return false;
                    byte[] magic = new byte[16];
                    raf.seek(cd - 16);
                    raf.readFully(magic);
                    return new String(magic, StandardCharsets.US_ASCII).equals("APK Sig Block 42");
                }
            }
        } catch (IOException ignored) {
            // 読めない
        }
        return false;
    }

    private static byte[] readLimited(InputStream in, long limit) throws IOException {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        byte[] buf = new byte[65536];
        int n;
        while ((n = in.read(buf)) > 0) {
            o.write(buf, 0, n);
            if (o.size() > limit) throw new IOException("APK の中身が大きすぎて署名し直せません");
        }
        return o.toByteArray();
    }

    // ------------------------------------------------------------------ バイナリ XML の文字列の表

    /**
     * バイナリ XML (AndroidManifest.xml) の文字列の表 (ResStringPool) で、rep の左と同じ文字列を右に置き換える。
     * 表を作り直すので、長さが変わってもよい (要素は番号で文字列を指すので、番号は変えない)
     */
    static byte[] replaceStrings(byte[] axml, Map<String, String> rep) throws IOException {
        ByteBuffer b = ByteBuffer.wrap(axml).order(ByteOrder.LITTLE_ENDIAN);
        if (b.getShort(0) != 0x0003) throw new IOException("バイナリ XML ではありません");
        int poolAt = b.getShort(2) & 0xffff; // XML の頭の大きさ (ふつう 8)
        if (b.getShort(poolAt) != 0x0001) throw new IOException("文字列の表が見つかりません");
        int headerSize = b.getShort(poolAt + 2) & 0xffff;
        int chunkSize = b.getInt(poolAt + 4);
        int count = b.getInt(poolAt + 8);
        int styles = b.getInt(poolAt + 12);
        int flags = b.getInt(poolAt + 16);
        int stringsStart = b.getInt(poolAt + 20);
        if (styles != 0) throw new IOException("飾りの付いた文字列には対応していません");
        boolean utf8 = (flags & 0x100) != 0;
        List<String> strings = new ArrayList<>();
        for (int i = 0; i < count; i++) {
            int off = poolAt + stringsStart + b.getInt(poolAt + headerSize + i * 4);
            strings.add(utf8 ? readUtf8(b, off) : readUtf16(b, off));
        }
        boolean changed = false;
        for (int i = 0; i < count; i++) {
            String r = rep.get(strings.get(i));
            if (r != null) {
                strings.set(i, r);
                changed = true;
            }
        }
        if (!changed) throw new IOException("ひな形の書き換える場所が見つかりません");
        // 表を作り直す
        ByteArrayOutputStream data = new ByteArrayOutputStream();
        int[] offsets = new int[count];
        for (int i = 0; i < count; i++) {
            offsets[i] = data.size();
            byte[] enc = utf8 ? encUtf8(strings.get(i)) : encUtf16(strings.get(i));
            data.write(enc, 0, enc.length);
        }
        while (data.size() % 4 != 0) data.write(0);
        int newStart = headerSize + count * 4;
        int newSize = newStart + data.size();
        ByteBuffer pool = ByteBuffer.allocate(newSize).order(ByteOrder.LITTLE_ENDIAN);
        pool.putShort((short) 0x0001).putShort((short) headerSize).putInt(newSize).putInt(count).putInt(0)
                .putInt(flags).putInt(newStart).putInt(0);
        for (int i = 28; i < headerSize; i++) pool.put((byte) 0);
        for (int o : offsets) pool.putInt(o);
        pool.put(data.toByteArray());
        // 前 (XML の頭)・新しい表・後ろ (要素) をつなげ、全体の大きさを直す
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        out.write(axml, 0, poolAt);
        out.write(pool.array(), 0, newSize);
        out.write(axml, poolAt + chunkSize, axml.length - poolAt - chunkSize);
        byte[] r = out.toByteArray();
        ByteBuffer.wrap(r).order(ByteOrder.LITTLE_ENDIAN).putInt(4, r.length);
        return r;
    }

    private static String readUtf16(ByteBuffer b, int off) {
        int len = b.getShort(off) & 0xffff;
        int p = off + 2;
        if ((len & 0x8000) != 0) {
            len = ((len & 0x7fff) << 16) | (b.getShort(off + 2) & 0xffff);
            p += 2;
        }
        char[] cs = new char[len];
        for (int i = 0; i < len; i++) cs[i] = (char) b.getShort(p + i * 2);
        return new String(cs);
    }

    private static String readUtf8(ByteBuffer b, int off) {
        int p = off;
        int u16 = b.get(p++) & 0xff;
        if ((u16 & 0x80) != 0) p++;
        int len = b.get(p++) & 0xff;
        if ((len & 0x80) != 0) len = ((len & 0x7f) << 8) | (b.get(p++) & 0xff);
        byte[] bs = new byte[len];
        for (int i = 0; i < len; i++) bs[i] = b.get(p + i);
        return new String(bs, StandardCharsets.UTF_8);
    }

    private static byte[] encUtf16(String s) {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        int len = s.length();
        if (len > 0x7fff) {
            le16(o, 0x8000 | (len >> 16));
            le16(o, len & 0xffff);
        } else {
            le16(o, len);
        }
        for (int i = 0; i < len; i++) le16(o, s.charAt(i));
        le16(o, 0);
        return o.toByteArray();
    }

    private static byte[] encUtf8(String s) {
        byte[] bs = s.getBytes(StandardCharsets.UTF_8);
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        int u16 = s.length();
        if (u16 > 0x7f) {
            o.write(0x80 | (u16 >> 8));
            o.write(u16 & 0xff);
        } else {
            o.write(u16);
        }
        if (bs.length > 0x7f) {
            o.write(0x80 | (bs.length >> 8));
            o.write(bs.length & 0xff);
        } else {
            o.write(bs.length);
        }
        o.write(bs, 0, bs.length);
        o.write(0);
        return o.toByteArray();
    }

    private static void le16(ByteArrayOutputStream o, int v) {
        o.write(v & 0xff);
        o.write((v >> 8) & 0xff);
    }

    // ------------------------------------------------------------------ zip

    /** 数えながら書く (無圧縮の中身を 4 バイト境界にそろえるため) */
    private static final class Counting extends OutputStream {
        final ByteArrayOutputStream out = new ByteArrayOutputStream();

        @Override
        public void write(int b) {
            out.write(b);
        }

        @Override
        public void write(byte[] b, int off, int len) {
            out.write(b, off, len);
        }

        int size() {
            return out.size();
        }
    }

    /** 無圧縮の中身をそろえる境界。.so は 16KB (メモリのページが 16KB の端末でも、そのまま読み込めるように) */
    private static int alignment(String name) {
        return name.endsWith(".so") ? 16384 : 4;
    }

    private static byte[] zip(Map<String, byte[]> entries, Map<String, Boolean> stored) throws IOException {
        Counting c = new Counting();
        try (ZipOutputStream z = new ZipOutputStream(c)) {
            // AndroidManifest.xml を先頭に
            List<String> order = new ArrayList<>(entries.keySet());
            order.remove("AndroidManifest.xml");
            order.add(0, "AndroidManifest.xml");
            for (String name : order) {
                byte[] data = entries.get(name);
                ZipEntry e = new ZipEntry(name);
                e.setTime(315532800000L + 86400000L); // 1980-01-02 (日付を毎回同じにする)
                if (Boolean.TRUE.equals(stored.get(name))) {
                    CRC32 crc = new CRC32();
                    crc.update(data);
                    e.setMethod(ZipEntry.STORED);
                    e.setSize(data.length);
                    e.setCompressedSize(data.length);
                    e.setCrc(crc.getValue());
                    // 中身が始まる位置 = 今の位置 + 30 + 名前 + 付加情報。境界の倍数になるよう付加情報で調整する
                    int nameLen = name.getBytes(StandardCharsets.UTF_8).length;
                    int align = alignment(name);
                    int at = c.size() + 30 + nameLen;
                    int pad = (align - ((at + 6) % align)) % align;
                    byte[] extra = new byte[6 + pad];
                    // zipalign と同じ形 (ID 0xD935・長さ・境界)
                    extra[0] = (byte) 0x35;
                    extra[1] = (byte) 0xD9;
                    extra[2] = (byte) ((2 + pad) & 0xff);
                    extra[3] = (byte) ((2 + pad) >> 8);
                    extra[4] = (byte) (align & 0xff);
                    extra[5] = (byte) (align >> 8);
                    e.setExtra(extra);
                } else {
                    e.setMethod(ZipEntry.DEFLATED);
                }
                z.putNextEntry(e);
                z.write(data);
                z.closeEntry();
            }
        }
        return c.out.toByteArray();
    }

    // ------------------------------------------------------------------ APK 署名方式 v2

    private static final int SIG_RSA_PKCS1_SHA256 = 0x0103;
    private static final int SIG_ECDSA_SHA256 = 0x0201;
    private static final int APK_SIG_V2_ID = 0x7109871a;
    private static final int CHUNK = 1024 * 1024;

    /** zip に v2 の署名を付ける。key は RSA か EC (Android の鍵の保管庫の鍵でもよい) */
    static byte[] signV2(byte[] apk, PrivateKey key, X509Certificate cert) throws Exception {
        ByteBuffer b = ByteBuffer.wrap(apk).order(ByteOrder.LITTLE_ENDIAN);
        int eocd = findEocd(apk);
        int cdOffset = b.getInt(eocd + 16);
        int cdSize = b.getInt(eocd + 12);
        boolean ec = key.getAlgorithm().equals("EC");
        int algo = ec ? SIG_ECDSA_SHA256 : SIG_RSA_PKCS1_SHA256;

        // 1. 中身の要約 (3 つの部分を 1MB ごとに要約し、それをまとめて要約する)
        byte[] eocdCopy = new byte[apk.length - eocd];
        System.arraycopy(apk, eocd, eocdCopy, 0, eocdCopy.length);
        byte[] digest = digest(new byte[][]{slice(apk, 0, cdOffset), slice(apk, cdOffset, cdOffset + cdSize), eocdCopy});

        // 2. 署名するデータ: 要約の一覧・証明書の一覧・追加の属性 (なし)
        byte[] digests = lp(lp(concat(le32(algo), lp(digest))));
        byte[] certs = lp(lp(cert.getEncoded()));
        byte[] signedData = concat(digests, certs, lp(new byte[0]));

        Signature s = Signature.getInstance(ec ? "SHA256withECDSA" : "SHA256withRSA");
        s.initSign(key);
        s.update(signedData);
        byte[] sig = s.sign();

        byte[] signer = concat(lp(signedData), lp(lp(concat(le32(algo), lp(sig)))), lp(cert.getPublicKey().getEncoded()));
        byte[] v2 = lp(lp(signer));

        // 3. 署名ブロック: 大きさ・(長さ・ID・中身)・大きさ・印
        byte[] pair = concat(le64(4 + v2.length), le32(APK_SIG_V2_ID), v2);
        long blockSize = pair.length + 8 + 16;
        byte[] block = concat(le64(blockSize), pair, le64(blockSize), "APK Sig Block 42".getBytes(StandardCharsets.US_ASCII));

        // 4. 中央ディレクトリの前に入れ、EOCD の「中央ディレクトリの位置」を直す
        ByteArrayOutputStream out = new ByteArrayOutputStream(apk.length + block.length);
        out.write(apk, 0, cdOffset);
        out.write(block, 0, block.length);
        out.write(apk, cdOffset, apk.length - cdOffset);
        byte[] r = out.toByteArray();
        ByteBuffer.wrap(r).order(ByteOrder.LITTLE_ENDIAN).putInt(eocd + block.length + 16, cdOffset + block.length);
        return r;
    }

    private static int findEocd(byte[] a) throws IOException {
        for (int i = a.length - 22; i >= Math.max(0, a.length - 22 - 65535); i--) {
            if (a[i] == 0x50 && a[i + 1] == 0x4b && a[i + 2] == 0x05 && a[i + 3] == 0x06) return i;
        }
        throw new IOException("zip の終わりが見つかりません");
    }

    private static byte[] digest(byte[][] parts) throws NoSuchAlgorithmException {
        List<byte[]> chunks = new ArrayList<>();
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        for (byte[] p : parts) {
            for (int off = 0; off < p.length; off += CHUNK) {
                int len = Math.min(CHUNK, p.length - off);
                md.reset();
                md.update((byte) 0xa5);
                md.update(le32(len));
                md.update(p, off, len);
                chunks.add(md.digest());
            }
        }
        md.reset();
        md.update((byte) 0x5a);
        md.update(le32(chunks.size()));
        for (byte[] ch : chunks) md.update(ch);
        return md.digest();
    }

    private static byte[] slice(byte[] a, int from, int to) {
        byte[] r = new byte[to - from];
        System.arraycopy(a, from, r, 0, r.length);
        return r;
    }

    /** 長さ (4 バイト) を前に付ける */
    private static byte[] lp(byte[] d) {
        return concat(le32(d.length), d);
    }

    private static byte[] le32(int v) {
        return ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN).putInt(v).array();
    }

    private static byte[] le64(long v) {
        return ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN).putLong(v).array();
    }

    private static byte[] concat(byte[]... parts) {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        for (byte[] p : parts) o.write(p, 0, p.length);
        return o.toByteArray();
    }

    static byte[] readAll(InputStream in) throws IOException {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        byte[] buf = new byte[65536];
        int n;
        while ((n = in.read(buf)) > 0) o.write(buf, 0, n);
        return o.toByteArray();
    }
}
