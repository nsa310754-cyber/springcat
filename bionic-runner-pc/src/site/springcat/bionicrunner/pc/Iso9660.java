package site.springcat.bionicrunner.pc;

import java.io.File;
import java.io.IOException;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;

/**
 * ISO (CD の形のファイル) から、ファイルを 1 つ取り出す小さな読み手。ISO 9660 と、
 * その上の Rock Ridge の名前 (NM) を読む。Mac のコマンドの仮想マシンのカーネルを、照合済みの Alpine の ISO から出すのに使う
 */
final class Iso9660 {

    private static final int SECTOR = 2048;

    private Iso9660() {
    }

    /** path ("boot/vmlinuz-virt" のような形) を out へ書き出す。見つからなければ IOException */
    static void extract(File iso, String path, OutputStream out) throws IOException {
        try (RandomAccessFile f = new RandomAccessFile(iso, "r")) {
            byte[] pvd = read(f, 16L * SECTOR, SECTOR);
            if (pvd[0] != 1 || !new String(pvd, 1, 5, StandardCharsets.US_ASCII).equals("CD001")) {
                throw new IOException("ISO 9660 の形ではありません");
            }
            // 一番上のフォルダの記録 (156 バイト目から)
            long extent = u32(pvd, 156 + 2);
            long size = u32(pvd, 156 + 10);
            boolean dir = true;
            for (String part : path.split("/")) {
                if (!dir) throw new IOException(path + " が見つかりません");
                long[] hit = find(f, extent, size, part);
                if (hit == null) throw new IOException(path + " が見つかりません (" + part + ")");
                extent = hit[0];
                size = hit[1];
                dir = hit[2] != 0;
            }
            if (dir) throw new IOException(path + " はフォルダです");
            f.seek(extent * SECTOR);
            byte[] buf = new byte[1 << 16];
            long left = size;
            while (left > 0) {
                int n = f.read(buf, 0, (int) Math.min(buf.length, left));
                if (n <= 0) throw new IOException("ISO が途中で切れています");
                out.write(buf, 0, n);
                left -= n;
            }
        }
    }

    /** フォルダの中から名前で探す。{場所, 大きさ, フォルダなら 1} */
    private static long[] find(RandomAccessFile f, long extent, long size, String name) throws IOException {
        if (size > 64L * 1024 * 1024) throw new IOException("フォルダが大きすぎます");
        byte[] d = read(f, extent * SECTOR, (int) size);
        int pos = 0;
        while (pos < d.length) {
            int len = d[pos] & 0xff;
            if (len == 0) {
                // 記録はセクタをまたがない。次のセクタへ
                pos = (pos / SECTOR + 1) * SECTOR;
                continue;
            }
            if (pos + len > d.length || len < 34) break;
            int nameLen = d[pos + 32] & 0xff;
            boolean isDir = (d[pos + 25] & 2) != 0;
            String isoName = new String(d, pos + 33, nameLen, StandardCharsets.ISO_8859_1);
            int su = pos + 33 + nameLen + ((nameLen & 1) == 0 ? 1 : 0);
            String rr = rockRidgeName(d, su, pos + len);
            boolean match;
            if (rr != null) {
                match = rr.equals(name);
            } else {
                String n = isoName;
                int semi = n.indexOf(';');
                if (semi >= 0) n = n.substring(0, semi);
                if (n.endsWith(".")) n = n.substring(0, n.length() - 1);
                match = n.equalsIgnoreCase(name) || n.equalsIgnoreCase(name.replace('-', '_'));
            }
            if (match && nameLen > 0 && !(nameLen == 1 && (d[pos + 33] == 0 || d[pos + 33] == 1))) {
                return new long[]{u32(d, pos + 2), u32(d, pos + 10), isDir ? 1 : 0};
            }
            pos += len;
        }
        return null;
    }

    /** システムの使う欄 (SUSP) の中の NM (Rock Ridge の名前)。無ければ null */
    private static String rockRidgeName(byte[] d, int from, int to) {
        StringBuilder sb = null;
        int p = from;
        while (p + 4 <= to) {
            int len = d[p + 2] & 0xff;
            if (len < 4 || p + len > to) break;
            if (d[p] == 'N' && d[p + 1] == 'M' && len >= 5) {
                if (sb == null) sb = new StringBuilder();
                sb.append(new String(d, p + 5, len - 5, StandardCharsets.UTF_8));
            }
            p += len;
        }
        return sb == null ? null : sb.toString();
    }

    private static byte[] read(RandomAccessFile f, long at, int n) throws IOException {
        byte[] b = new byte[n];
        f.seek(at);
        f.readFully(b);
        return b;
    }

    private static long u32(byte[] b, int at) {
        return (b[at] & 0xffL) | (b[at + 1] & 0xffL) << 8 | (b[at + 2] & 0xffL) << 16 | (b[at + 3] & 0xffL) << 24;
    }
}
