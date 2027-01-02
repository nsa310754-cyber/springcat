package site.springcat.bionicrunner.pc;

import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;

/** Linux の initramfs に使う cpio (newc の形) を書く */
final class Cpio implements AutoCloseable {

    private final OutputStream out;
    private long written;
    private int ino = 1000;

    Cpio(File f) throws IOException {
        out = new BufferedOutputStream(new FileOutputStream(f), 1 << 16);
    }

    void dir(String name) throws IOException {
        header(name, 040755, 0);
    }

    void file(String name, byte[] data, boolean exec) throws IOException {
        header(name, exec ? 0100755 : 0100644, data.length);
        write(data, data.length);
        pad();
    }

    void file(String name, File src, boolean exec) throws IOException {
        long size = src.length();
        header(name, exec ? 0100755 : 0100644, size);
        try (InputStream in = new FileInputStream(src)) {
            byte[] buf = new byte[1 << 16];
            long left = size;
            while (left > 0) {
                int n = in.read(buf, 0, (int) Math.min(buf.length, left));
                if (n <= 0) throw new IOException(src + " が途中で短くなりました");
                write(buf, n);
                left -= n;
            }
        }
        pad();
    }

    @Override
    public void close() throws IOException {
        header("TRAILER!!!", 0, 0);
        // 512 バイトの区切りまで埋める
        while (written % 512 != 0) write(new byte[]{0}, 1);
        out.close();
    }

    private void header(String name, int mode, long size) throws IOException {
        if (size > 0xffffffffL) throw new IOException(name + " が大きすぎます (4GB まで)");
        byte[] n = name.getBytes(StandardCharsets.UTF_8);
        StringBuilder h = new StringBuilder("070701");
        long now = System.currentTimeMillis() / 1000;
        long[] f = {ino++, mode, 0, 0, 1, now, size, 0, 0, 0, 0, n.length + 1, 0};
        for (long v : f) h.append(String.format("%08x", v));
        byte[] hb = h.toString().getBytes(StandardCharsets.US_ASCII);
        write(hb, hb.length);
        write(n, n.length);
        write(new byte[]{0}, 1);
        pad();
    }

    private void pad() throws IOException {
        while (written % 4 != 0) write(new byte[]{0}, 1);
    }

    private void write(byte[] b, int n) throws IOException {
        out.write(b, 0, n);
        written += n;
    }
}
