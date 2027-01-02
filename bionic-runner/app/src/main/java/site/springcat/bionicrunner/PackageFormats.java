package site.springcat.bionicrunner;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.Locale;

/**
 * Linux のプログラムの配り方 (パッケージ) の形を見分けて、中のプログラムの一式 (tar・cpio・SquashFS) を
 * 取り出す。取り出したものは、ふつうの圧縮ファイルと同じ流れで展開・登録する。
 *
 *   .deb      Debian・Ubuntu のパッケージ。ar の形の中の data.tar.* が本体
 *   .rpm      Fedora・openSUSE などのパッケージ。見出しのあとに、圧縮した cpio が続く
 *   AppImage  1 ファイルで動くアプリ。小さな起動用の ELF のあとに、SquashFS が付いている
 *             (FUSE を使わずに中身を取り出して動かす)
 *
 * どれも読むだけで、インストールの手順 (スクリプト) は動かさない。
 */
final class PackageFormats {

    enum Kind {
        DEB("Debian / Ubuntu のパッケージ (.deb)"),
        RPM("Fedora / openSUSE などのパッケージ (.rpm)"),
        APPIMAGE("AppImage (1 ファイルで動く Linux のアプリ)");

        final String label;

        Kind(String label) {
            this.label = label;
        }
    }

    private PackageFormats() {
    }

    /** ファイルの頭を見て見分ける (当てはまらなければ null) */
    static Kind kind(File f, String name) {
        byte[] h = new byte[64];
        int n;
        try (InputStream in = new FileInputStream(f)) {
            n = readFully(in, h);
        } catch (IOException e) {
            return null;
        }
        String head = new String(h, 0, Math.max(0, n), StandardCharsets.ISO_8859_1);
        if (head.startsWith("!<arch>\n") && head.contains("debian-binary")) return Kind.DEB;
        if (n >= 4 && (h[0] & 255) == 0xed && (h[1] & 255) == 0xab && (h[2] & 255) == 0xee && (h[3] & 255) == 0xdb) {
            return Kind.RPM;
        }
        // AppImage (第 2 版): ELF の 8 バイト目からが 'A' 'I' 2
        if (n >= 11 && h[0] == 0x7f && h[1] == 'E' && h[2] == 'L' && h[3] == 'F'
                && h[8] == 'A' && h[9] == 'I' && h[10] == 2) {
            return Kind.APPIMAGE;
        }
        // 第 1 版の AppImage は ISO 9660 の形なので、名前でだけ見分ける
        if (name.toLowerCase(Locale.ROOT).endsWith(".appimage") && n >= 11 && h[8] == 'A' && h[9] == 'I') {
            return Kind.APPIMAGE;
        }
        return null;
    }

    /**
     * 中の一式を work に取り出し、その場所を返す。.deb は data.tar.*、.rpm は圧縮した cpio、
     * AppImage は SquashFS。どれも、ふつうの圧縮ファイルとして展開できる
     */
    static File payload(Kind k, File src, File work) throws IOException {
        if (!work.isDirectory() && !work.mkdirs()) throw new IOException("作業の場所を作れません");
        switch (k) {
            case DEB:
                return debData(src, work);
            case RPM:
                return rpmPayload(src, work);
            case APPIMAGE:
                return appImageSquashfs(src, work);
            default:
                throw new IOException("知らない形式です");
        }
    }

    // ------------------------------------------------------------------ .deb

    /** ar の中から data.tar.* を探して取り出す */
    static File debData(File deb, File work) throws IOException {
        try (InputStream in = new BufferedInputStream(new FileInputStream(deb), 65536)) {
            byte[] magic = new byte[8];
            if (readFully(in, magic) != 8 || !new String(magic, StandardCharsets.US_ASCII).equals("!<arch>\n")) {
                throw new IOException("Debian のパッケージの形ではありません");
            }
            byte[] h = new byte[60];
            while (readFully(in, h) == 60) {
                String name = new String(h, 0, 16, StandardCharsets.US_ASCII).trim();
                if (name.endsWith("/")) name = name.substring(0, name.length() - 1);
                long size;
                try {
                    size = Long.parseLong(new String(h, 48, 10, StandardCharsets.US_ASCII).trim());
                } catch (NumberFormatException e) {
                    throw new IOException("Debian のパッケージが壊れています");
                }
                if (name.startsWith("data.tar") && name.matches("data\\.tar(\\.(gz|xz|bz2|zst|lzma))?")) {
                    File out = new File(work, name);
                    copyN(in, out, size);
                    return out;
                }
                skip(in, size + (size & 1));
            }
        }
        throw new IOException("パッケージの中に data.tar がありません");
    }

    // ------------------------------------------------------------------ .rpm

    /** 先頭 (96 バイト)・署名の見出し・本体の見出しを読み飛ばし、その後ろの圧縮した cpio を取り出す */
    static File rpmPayload(File rpm, File work) throws IOException {
        long off;
        try (RandomAccessFile raf = new RandomAccessFile(rpm, "r")) {
            off = 96;
            off = skipHeader(raf, off, true);
            off = skipHeader(raf, off, false);
            raf.seek(off);
            byte[] m = new byte[6];
            raf.readFully(m);
            String ext;
            if ((m[0] & 255) == 0x1f && (m[1] & 255) == 0x8b) ext = "gz";
            else if ((m[0] & 255) == 0xfd && m[1] == '7' && m[2] == 'z' && m[3] == 'X' && m[4] == 'Z') ext = "xz";
            else if ((m[0] & 255) == 0x28 && (m[1] & 255) == 0xb5 && (m[2] & 255) == 0x2f && (m[3] & 255) == 0xfd) ext = "zst";
            else if (m[0] == 'B' && m[1] == 'Z' && m[2] == 'h') ext = "bz2";
            else if (m[0] == '0' && m[1] == '7' && m[2] == '0' && m[3] == '7') ext = "";
            else throw new IOException("RPM の中身の圧縮の形が分かりません");
            File out = new File(work, "payload.cpio" + (ext.isEmpty() ? "" : "." + ext));
            raf.seek(off);
            try (OutputStream os = new FileOutputStream(out)) {
                byte[] buf = new byte[65536];
                int n;
                while ((n = raf.read(buf)) > 0) os.write(buf, 0, n);
            }
            return out;
        }
    }

    /** RPM の見出し (8E AD E8 01) 1 つを読み飛ばす。署名の見出しは 8 バイトの区切りまで詰め物がある */
    private static long skipHeader(RandomAccessFile raf, long off, boolean pad) throws IOException {
        raf.seek(off);
        byte[] h = new byte[16];
        raf.readFully(h);
        if ((h[0] & 255) != 0x8e || (h[1] & 255) != 0xad || (h[2] & 255) != 0xe8 || h[3] != 1) {
            throw new IOException("RPM の見出しが壊れています");
        }
        long count = be32(h, 8), size = be32(h, 12);
        if (count > 1_000_000 || size > 512L * 1024 * 1024) throw new IOException("RPM の見出しが大きすぎます");
        long end = off + 16 + count * 16 + size;
        if (pad) end = (end + 7) & ~7L;
        return end;
    }

    // ------------------------------------------------------------------ AppImage

    /**
     * 起動用の ELF の終わり (= 節の見出しの表の終わり) から後ろが SquashFS。そこから後ろを写す。
     * 写した先頭が SquashFS の印 (hsqs) でなければ IOException
     */
    static File appImageSquashfs(File app, File work) throws IOException {
        try (RandomAccessFile raf = new RandomAccessFile(app, "r")) {
            byte[] h = new byte[64];
            raf.readFully(h);
            boolean is64 = h[4] == 2, le = h[5] == 1;
            long shoff;
            int shentsize, shnum;
            if (is64) {
                shoff = num(h, 0x28, 8, le);
                shentsize = (int) num(h, 0x3a, 2, le);
                shnum = (int) num(h, 0x3c, 2, le);
            } else {
                shoff = num(h, 0x20, 4, le);
                shentsize = (int) num(h, 0x2e, 2, le);
                shnum = (int) num(h, 0x30, 2, le);
            }
            long off = shoff + (long) shentsize * shnum;
            if (off <= 0 || off >= raf.length()) throw new IOException("AppImage の中身の場所が分かりません");
            raf.seek(off);
            byte[] m = new byte[4];
            raf.readFully(m);
            if (!(m[0] == 'h' && m[1] == 's' && m[2] == 'q' && m[3] == 's')) {
                throw new IOException("AppImage の中身が SquashFS ではありません (DwarFS などの新しい形かもしれません)");
            }
            File out = new File(work, "appimage.squashfs");
            raf.seek(off);
            try (OutputStream os = new FileOutputStream(out)) {
                byte[] buf = new byte[65536];
                int n;
                while ((n = raf.read(buf)) > 0) os.write(buf, 0, n);
            }
            return out;
        }
    }

    // ------------------------------------------------------------------ 道具

    private static long be32(byte[] b, int i) {
        return ((long) (b[i] & 255) << 24) | ((b[i + 1] & 255) << 16) | ((b[i + 2] & 255) << 8) | (b[i + 3] & 255);
    }

    private static long num(byte[] b, int at, int len, boolean le) {
        long v = 0;
        for (int i = 0; i < len; i++) {
            int x = b[at + (le ? len - 1 - i : i)] & 255;
            v = (v << 8) | x;
        }
        return v;
    }

    private static int readFully(InputStream in, byte[] b) throws IOException {
        int got = 0;
        while (got < b.length) {
            int r = in.read(b, got, b.length - got);
            if (r < 0) break;
            got += r;
        }
        return got;
    }

    private static void skip(InputStream in, long n) throws IOException {
        while (n > 0) {
            long s = in.skip(n);
            if (s <= 0) {
                if (in.read() < 0) throw new IOException("途中で切れています");
                s = 1;
            }
            n -= s;
        }
    }

    private static void copyN(InputStream in, File out, long n) throws IOException {
        try (OutputStream os = new FileOutputStream(out)) {
            byte[] buf = new byte[65536];
            while (n > 0) {
                int r = in.read(buf, 0, (int) Math.min(buf.length, n));
                if (r < 0) throw new IOException("途中で切れています");
                os.write(buf, 0, r);
                n -= r;
            }
        }
    }
}
