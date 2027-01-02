package site.springcat.bionicrunner.pc;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Map;

/**
 * 仮想マシンから返ってきた tar (ustar) を、作業フォルダへ戻す。戻すのは、増えたファイルと、中身が変わったファイルだけ。
 * 名前に「..」や「/」で始まるもの・リンク・特別なファイルは戻さない (作業フォルダの外に書かないため)
 */
final class Tar {

    private Tar() {
    }

    /** 戻したファイルの名前の一覧を返す */
    static List<String> restore(File tar, File work, Map<String, byte[]> before) throws IOException {
        List<String> changed = new ArrayList<>();
        String root = work.getCanonicalPath() + File.separator;
        long total = 0;
        try (InputStream in = new BufferedInputStream(new FileInputStream(tar), 1 << 16)) {
            byte[] h = new byte[512];
            while (true) {
                if (!readFull(in, h)) break;
                boolean zero = true;
                for (byte b : h) if (b != 0) { zero = false; break; }
                if (zero) break;
                String name = str(h, 0, 100);
                String prefix = str(h, 345, 155);
                if (!prefix.isEmpty()) name = prefix + "/" + name;
                long size = octal(h, 124, 12);
                char type = (char) h[156];
                long padded = (size + 511) / 512 * 512;
                boolean ok = safe(name);
                if (type == '5' && ok) {
                    File d = new File(work, name.replace('/', File.separatorChar));
                    if (d.getCanonicalPath().startsWith(root)) d.mkdirs();
                    skip(in, padded);
                } else if ((type == '0' || type == 0) && ok) {
                    total += size;
                    if (total > 4L * MacRun.WORK_MAX) throw new IOException("返ってきたものが大きすぎます");
                    File f = new File(work, name.replace('/', File.separatorChar));
                    if (!f.getCanonicalPath().startsWith(root)) {
                        skip(in, padded);
                        continue;
                    }
                    File tmp = new File(f.getParentFile(), "." + f.getName() + ".brpc-tmp");
                    f.getParentFile().mkdirs();
                    MessageDigest md;
                    try {
                        md = MessageDigest.getInstance("SHA-256");
                    } catch (java.security.NoSuchAlgorithmException e) {
                        throw new IOException(e);
                    }
                    try (OutputStream o = new FileOutputStream(tmp)) {
                        copy(in, o, size, md);
                    }
                    skip(in, padded - size);
                    byte[] old = before.get(name);
                    if (old != null && Arrays.equals(old, md.digest())) {
                        tmp.delete();
                        continue;
                    }
                    if (f.exists() && !f.delete()) {
                        tmp.delete();
                        throw new IOException(name + " を書きかえられません");
                    }
                    if (!tmp.renameTo(f)) throw new IOException(name + " を作れません");
                    changed.add(name);
                } else {
                    skip(in, padded);
                }
            }
        }
        return changed;
    }

    static boolean safe(String name) {
        if (name.isEmpty() || name.startsWith("/") || name.contains("\\") || name.contains(":")) return false;
        for (String part : name.split("/")) {
            if (part.isEmpty() || part.equals(".") || part.equals("..")) return false;
        }
        return true;
    }

    private static String str(byte[] h, int at, int len) {
        int end = at;
        while (end < at + len && h[end] != 0) end++;
        return new String(h, at, end - at, StandardCharsets.UTF_8);
    }

    private static long octal(byte[] h, int at, int len) {
        long v = 0;
        for (int i = at; i < at + len; i++) {
            int c = h[i];
            if (c == 0 || c == ' ') continue;
            if (c < '0' || c > '7') break;
            v = v * 8 + (c - '0');
        }
        return v;
    }

    private static boolean readFull(InputStream in, byte[] b) throws IOException {
        int off = 0;
        while (off < b.length) {
            int n = in.read(b, off, b.length - off);
            if (n < 0) return false;
            off += n;
        }
        return true;
    }

    private static void copy(InputStream in, OutputStream o, long size, MessageDigest md) throws IOException {
        byte[] buf = new byte[1 << 16];
        long left = size;
        while (left > 0) {
            int n = in.read(buf, 0, (int) Math.min(buf.length, left));
            if (n < 0) throw new IOException("返ってきたものが途中で切れています");
            o.write(buf, 0, n);
            md.update(buf, 0, n);
            left -= n;
        }
    }

    private static void skip(InputStream in, long n) throws IOException {
        while (n > 0) {
            long k = in.skip(n);
            if (k <= 0) {
                if (in.read() < 0) return;
                k = 1;
            }
            n -= k;
        }
    }
}
