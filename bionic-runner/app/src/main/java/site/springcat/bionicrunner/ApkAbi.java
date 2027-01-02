package site.springcat.bionicrunner;

import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FilterOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.PrivateKey;
import java.security.Signature;
import java.security.cert.X509Certificate;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Enumeration;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipOutputStream;

/**
 * APK の中の「CPU ごとの部品」(lib/ABI/*.so) を調べ、32bit の部品しか無いアプリを、64bit 専用の端末に
 * 入れられる形に直す。
 * <p>
 * .so は CPU の命令そのものなので、32bit のものを 64bit に「変換」することはできない。できるのは、
 * 32bit の部品を外して、部品の無いアプリとして入れること。部品の無いアプリは、Android が 64bit で動かす。
 * そのアプリが部品を本当に使っていなければ (おまけの機能だけ・使っていない部品が残っているだけ)、そのまま動く。
 * 使っていれば、起動したときか、その機能を使ったときに止まる。使っているかは、アプリのコード (classes*.dex) に
 * その部品の名前があるかで見当を付ける ({@link #mentioned})。
 * <p>
 * 外すと署名がこわれるので、このアプリの鍵で署名し直す (v2)。そのため、元のアプリとは別の発行元の扱いになり、
 * 元の署名のアプリの上書き更新はできない。
 * Android に頼らない部分だけなので、PC の Java でも確かめられる。
 */
final class ApkAbi {

    /** 1981-01-01 (zip の時刻として使える一番古いあたり) */
    private static final long T1981 = 347155200000L;

    static final Set<String> ABI32 = new HashSet<>(Arrays.asList("armeabi", "armeabi-v7a", "x86", "mips"));

    private ApkAbi() {
    }

    /** CPU (ABI) ごとの部品の名前 (lib/ABI/ の下の .so)。部品が無ければ空 */
    static Map<String, List<String>> libs(File apk) throws IOException {
        Map<String, List<String>> m = new TreeMap<>();
        try (ZipFile z = new ZipFile(apk)) {
            Enumeration<? extends ZipEntry> es = z.entries();
            while (es.hasMoreElements()) {
                String n = es.nextElement().getName();
                if (!n.startsWith("lib/") || !n.endsWith(".so")) continue;
                String[] p = n.split("/");
                if (p.length != 3) continue;
                List<String> l = m.get(p[1]);
                if (l == null) m.put(p[1], l = new ArrayList<>());
                l.add(p[2]);
            }
        }
        return m;
    }

    /** 分割 APK の名前 (config.armeabi_v7a.apk・split_config.arm64_v8a.apk など) から、その CPU の名前。CPU の分割でなければ null */
    static String splitAbi(String fileName) {
        String n = fileName.toLowerCase(Locale.ROOT).replaceFirst("^\\d+-", "");
        for (String abi : new String[]{"arm64_v8a", "armeabi_v7a", "armeabi", "x86_64", "x86", "mips64", "mips"}) {
            if (n.endsWith("config." + abi + ".apk")) return abi.replace('_', '-');
        }
        return null;
    }

    /** 端末がそのまま動かせる CPU が 1 つでもあるか */
    static boolean anySupported(Set<String> abis, String[] supported) {
        for (String s : supported) if (abis.contains(s)) return true;
        return false;
    }

    /** 32bit の部品だけを持っているか (64bit の部品は無い) */
    static boolean only32(Set<String> abis) {
        if (abis.isEmpty()) return false;
        for (String a : abis) if (!ABI32.contains(a)) return false;
        return true;
    }

    /**
     * 部品 (libfoo.so) のうち、アプリのコードに名前 (foo) が出てくるもの。出てくるなら、使っている見込みが高い
     * (System.loadLibrary("foo") の形で読み込むため)
     */
    static List<String> mentioned(File apk, List<String> soNames) throws IOException {
        List<String> out = new ArrayList<>();
        List<byte[]> keys = new ArrayList<>();
        for (String so : soNames) {
            String base = so.replaceFirst("^lib", "").replaceFirst("\\.so$", "");
            keys.add(base.getBytes(StandardCharsets.UTF_8));
        }
        boolean[] hit = new boolean[keys.size()];
        try (ZipFile z = new ZipFile(apk)) {
            Enumeration<? extends ZipEntry> es = z.entries();
            while (es.hasMoreElements()) {
                ZipEntry e = es.nextElement();
                if (!e.getName().matches("classes\\d*\\.dex")) continue;
                byte[] d;
                try (InputStream in = z.getInputStream(e)) {
                    d = AiApk.readAll(in);
                }
                for (int i = 0; i < keys.size(); i++) if (!hit[i] && containsString(d, keys.get(i))) hit[i] = true;
            }
        }
        for (int i = 0; i < hit.length; i++) if (hit[i]) out.add(soNames.get(i));
        return out;
    }

    /** dex の文字列として key がそのまま (前後が文字列の区切り) 入っているか。長さ 1 バイトの印 + 中身 + 0 の形 */
    private static boolean containsString(byte[] d, byte[] key) {
        outer:
        for (int i = 1; i + key.length < d.length; i++) {
            for (int j = 0; j < key.length; j++) if (d[i + j] != key[j]) continue outer;
            // dex の文字列は「長さ (ULEB128)・中身・0」。前の 1 バイトが長さで、後ろが 0 のときだけ数える
            if (d[i + key.length] == 0 && (d[i - 1] & 0xff) == key.length) return true;
        }
        return false;
    }

    // ------------------------------------------------------------------ 部品を外して署名し直す

    /**
     * in から、remove の CPU の部品 (lib/ABI/) と古い署名を外した APK を out に作り、key で署名する (v2)。
     * 無圧縮の中身の境界は zipalign -p と同じにする。大きい APK でもメモリに全部は載せない
     */
    static void stripAbis(File in, File out, Set<String> remove, PrivateKey key, X509Certificate cert) throws Exception {
        File unsigned = new File(out.getPath() + ".unsigned");
        try {
            writeStripped(in, unsigned, remove);
            signV2(unsigned, out, key, cert);
        } finally {
            unsigned.delete();
        }
    }

    /**
     * in から、remove の CPU の部品と古い署名を外し、add (APK の中の名前 → ファイル) を足した APK を out に作り、
     * key で署名する (v2)。足すものは無圧縮で、.so は 16KB の境界に置く
     */
    static void replaceAbis(File in, File out, Set<String> remove, Map<String, File> add, PrivateKey key, X509Certificate cert) throws Exception {
        File unsigned = new File(out.getPath() + ".unsigned");
        try {
            writeStripped(in, unsigned, remove, add);
            signV2(unsigned, out, key, cert);
        } finally {
            unsigned.delete();
        }
    }

    private static void writeStripped(File in, File out, Set<String> remove) throws IOException {
        writeStripped(in, out, remove, java.util.Collections.<String, File>emptyMap());
    }

    private static void writeStripped(File in, File out, Set<String> remove, Map<String, File> add) throws IOException {
        try (ZipFile z = new ZipFile(in);
             Counting c = new Counting(new BufferedOutputStream(new FileOutputStream(out), 1 << 16));
             ZipOutputStream zo = new ZipOutputStream(c)) {
            if (z.getEntry("AndroidManifest.xml") == null) throw new IOException("AndroidManifest.xml がありません (APK ではありません)");
            Set<String> done = new HashSet<>();
            Enumeration<? extends ZipEntry> es = z.entries();
            byte[] buf = new byte[1 << 16];
            while (es.hasMoreElements()) {
                ZipEntry e = es.nextElement();
                String name = e.getName();
                if (e.isDirectory() || AiApk.isSignatureFile(name) || !done.add(name)) continue;
                if (name.startsWith("lib/")) {
                    String[] p = name.split("/");
                    if (p.length >= 3 && remove.contains(p[1])) continue;
                }
                ZipEntry ne = new ZipEntry(name);
                // 1980 年より前の時刻だと、Java が見出しに別の欄を足すので、境界の計算がずれる
                ne.setTime(Math.max(e.getTime(), T1981));
                boolean stored = e.getMethod() == ZipEntry.STORED || name.equals("resources.arsc");
                if (stored) {
                    long size = 0;
                    CRC32 crc = new CRC32();
                    try (InputStream is = z.getInputStream(e)) {
                        int n;
                        while ((n = is.read(buf)) > 0) {
                            crc.update(buf, 0, n);
                            size += n;
                        }
                    }
                    stored(ne, name, size, crc.getValue(), c.count);
                } else {
                    ne.setMethod(ZipEntry.DEFLATED);
                }
                zo.putNextEntry(ne);
                try (InputStream is = z.getInputStream(e)) {
                    int n;
                    while ((n = is.read(buf)) > 0) zo.write(buf, 0, n);
                }
                zo.closeEntry();
            }
            for (Map.Entry<String, File> a : add.entrySet()) {
                String name = a.getKey();
                if (!done.add(name)) throw new IOException("同じ名前が 2 つあります: " + name);
                long size = 0;
                CRC32 crc = new CRC32();
                try (InputStream is = new java.io.FileInputStream(a.getValue())) {
                    int n;
                    while ((n = is.read(buf)) > 0) {
                        crc.update(buf, 0, n);
                        size += n;
                    }
                }
                ZipEntry ne = new ZipEntry(name);
                ne.setTime(T1981);
                stored(ne, name, size, crc.getValue(), c.count);
                zo.putNextEntry(ne);
                try (InputStream is = new java.io.FileInputStream(a.getValue())) {
                    int n;
                    while ((n = is.read(buf)) > 0) zo.write(buf, 0, n);
                }
                zo.closeEntry();
            }
        }
    }

    /** 無圧縮にして、中身の始まりを境界 (.so は 16KB、ほかは 4) にそろえる。at = いまの書いた位置 */
    private static void stored(ZipEntry ne, String name, long size, long crc, long at0) {
        ne.setMethod(ZipEntry.STORED);
        ne.setSize(size);
        ne.setCompressedSize(size);
        ne.setCrc(crc);
        int nameLen = name.getBytes(StandardCharsets.UTF_8).length;
        int align = name.endsWith(".so") ? 16384 : 4;
        long at = at0 + 30 + nameLen;
        int pad = (int) ((align - ((at + 6) % align)) % align);
        byte[] extra = new byte[6 + pad];
        extra[0] = (byte) 0x35;
        extra[1] = (byte) 0xD9;
        extra[2] = (byte) ((2 + pad) & 0xff);
        extra[3] = (byte) ((2 + pad) >> 8);
        extra[4] = (byte) (align & 0xff);
        extra[5] = (byte) (align >> 8);
        ne.setExtra(extra);
    }

    /** 書いたバイト数を数える */
    private static final class Counting extends FilterOutputStream {
        long count;

        Counting(OutputStream out) {
            super(out);
        }

        @Override
        public void write(int b) throws IOException {
            out.write(b);
            count++;
        }

        @Override
        public void write(byte[] b, int off, int len) throws IOException {
            out.write(b, off, len);
            count += len;
        }
    }

    private static final int SIG_RSA_PKCS1_SHA256 = 0x0103;
    private static final int SIG_ECDSA_SHA256 = 0x0201;
    private static final int CHUNK = 1024 * 1024;

    /** zip (署名なし) に v2 の署名を付けて out に書く。ファイルを少しずつ読むので、大きくてもよい */
    static void signV2(File apk, File out, PrivateKey key, X509Certificate cert) throws Exception {
        try (RandomAccessFile raf = new RandomAccessFile(apk, "r")) {
            long len = raf.length();
            int tail = (int) Math.min(len, 22 + 65535);
            byte[] t = new byte[tail];
            raf.seek(len - tail);
            raf.readFully(t);
            int at = -1;
            for (int i = tail - 22; i >= 0; i--) {
                if (t[i] == 0x50 && t[i + 1] == 0x4b && t[i + 2] == 0x05 && t[i + 3] == 0x06) {
                    at = i;
                    break;
                }
            }
            if (at < 0) throw new IOException("zip の終わりが見つかりません");
            long eocd = len - tail + at;
            ByteBuffer eb = ByteBuffer.wrap(t, at, tail - at).slice().order(ByteOrder.LITTLE_ENDIAN);
            long cdSize = eb.getInt(12) & 0xffffffffL;
            long cdOffset = eb.getInt(16) & 0xffffffffL;
            if (cdOffset + cdSize != eocd) throw new IOException("zip の形がおかしいです");
            byte[] eocdBytes = Arrays.copyOfRange(t, at, tail);

            boolean ec = key.getAlgorithm().equals("EC");
            int algo = ec ? SIG_ECDSA_SHA256 : SIG_RSA_PKCS1_SHA256;
            // 1. 中身の要約 (前の部分・中央ディレクトリ・終わりの記録を 1MB ごとに要約し、まとめて要約する)
            MessageDigest md = MessageDigest.getInstance("SHA-256");
            List<byte[]> chunks = new ArrayList<>();
            byte[] buf = new byte[CHUNK];
            for (long[] part : new long[][]{{0, cdOffset}, {cdOffset, cdOffset + cdSize}}) {
                for (long off = part[0]; off < part[1]; off += CHUNK) {
                    int n = (int) Math.min(CHUNK, part[1] - off);
                    raf.seek(off);
                    raf.readFully(buf, 0, n);
                    chunks.add(chunk(md, buf, 0, n));
                }
            }
            chunks.add(chunk(md, eocdBytes, 0, eocdBytes.length));
            md.reset();
            md.update((byte) 0x5a);
            md.update(le32(chunks.size()));
            for (byte[] ch : chunks) md.update(ch);
            byte[] digest = md.digest();

            // 2. 署名するデータと署名
            byte[] signedData = concat(lp(lp(concat(le32(algo), lp(digest)))), lp(lp(cert.getEncoded())), lp(new byte[0]));
            Signature s = Signature.getInstance(ec ? "SHA256withECDSA" : "SHA256withRSA");
            s.initSign(key);
            s.update(signedData);
            byte[] sig = s.sign();
            byte[] signer = concat(lp(signedData), lp(lp(concat(le32(algo), lp(sig)))), lp(cert.getPublicKey().getEncoded()));
            byte[] v2 = lp(lp(signer));
            byte[] pair = concat(le64(4 + v2.length), le32(0x7109871a), v2);
            long blockSize = pair.length + 8 + 16;
            byte[] block = concat(le64(blockSize), pair, le64(blockSize), "APK Sig Block 42".getBytes(StandardCharsets.US_ASCII));

            // 3. 前の部分・署名ブロック・中央ディレクトリ・終わりの記録 (中央ディレクトリの位置を直す)
            try (OutputStream os = new BufferedOutputStream(new FileOutputStream(out), 1 << 16)) {
                copy(raf, 0, cdOffset, os, buf);
                os.write(block);
                copy(raf, cdOffset, eocd, os, buf);
                ByteBuffer.wrap(eocdBytes).order(ByteOrder.LITTLE_ENDIAN).putInt(16, (int) (cdOffset + block.length));
                os.write(eocdBytes);
            }
        }
    }

    private static byte[] chunk(MessageDigest md, byte[] b, int off, int n) {
        md.reset();
        md.update((byte) 0xa5);
        md.update(le32(n));
        md.update(b, off, n);
        return md.digest();
    }

    private static void copy(RandomAccessFile raf, long from, long to, OutputStream os, byte[] buf) throws IOException {
        raf.seek(from);
        long left = to - from;
        while (left > 0) {
            int n = raf.read(buf, 0, (int) Math.min(buf.length, left));
            if (n <= 0) throw new IOException("読み込めません");
            os.write(buf, 0, n);
            left -= n;
        }
    }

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
        int n = 0;
        for (byte[] p : parts) n += p.length;
        byte[] r = new byte[n];
        int at = 0;
        for (byte[] p : parts) {
            System.arraycopy(p, 0, r, at, p.length);
            at += p.length;
        }
        return r;
    }
}
