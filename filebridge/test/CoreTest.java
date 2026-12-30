import jp.springcat.filebridge.core.*;

import java.io.*;
import java.net.*;
import java.util.concurrent.atomic.*;

/** JVM上で Core を検証: 2本の経路(速度違い)で500MB、途中で1本切断、双方向同時送信 */
public class CoreTest {
    static long gen(long block) { long z = block * 0x9E3779B97F4A7C15L + 12345; z = (z ^ (z >>> 30)) * 0xBF58476D1CE4E5B9L; z = (z ^ (z >>> 27)) * 0x94D049BB133111EBL; return z ^ (z >>> 31); }
    static byte at(long seed, long pos) { return (byte) (gen((pos >>> 3) ^ seed) >>> ((pos & 7) * 8)); }

    static class GenSource implements Core.Source {
        final long seed; GenSource(long s) { seed = s; }
        public void read(long pos, byte[] b, int off, int len) { for (int i = 0; i < len; i++) b[off + i] = at(seed, pos + i); }
        public void close() {}
    }

    static class VerifySink implements Core.Sink {
        final long seed; final AtomicLong bad = new AtomicLong(), written = new AtomicLong(); volatile boolean finished;
        VerifySink(long s) { seed = s; }
        public void write(long pos, byte[] b, int off, int len) {
            for (int i = 0; i < len; i++) if (b[off + i] != at(seed, pos + i)) { bad.incrementAndGet(); break; }
            written.addAndGet(len);
        }
        public String finish() { finished = true; return "verify"; }
        public void abort() {}
    }

    static class Throttle extends FilterOutputStream {
        final double bps; final long t0 = System.nanoTime(); long sent;
        Throttle(OutputStream o, double bps) { super(o); this.bps = bps; }
        @Override public void write(byte[] b, int off, int len) throws IOException {
            out.write(b, off, len); sent += len;
            long wantNs = (long) (sent / bps * 1e9), el = System.nanoTime() - t0;
            if (wantNs > el) try { Thread.sleep((wantNs - el) / 1000000); } catch (InterruptedException ignored) {}
        }
    }

    static Channel[] link(String key, double bps) throws Exception {
        ServerSocket ss = new ServerSocket(0);
        Socket a = new Socket("127.0.0.1", ss.getLocalPort());
        Socket b = ss.accept(); ss.close();
        Channel ca = new Channel("tcp", key + "-A", key, "b", true, a.getInputStream(), new Throttle(a.getOutputStream(), bps), a);
        Channel cb = new Channel("tcp", key + "-B", key, "a", false, b.getInputStream(), new Throttle(b.getOutputStream(), bps), b);
        return new Channel[]{ca, cb};
    }

    public static void main(String[] args) throws Exception {
        final VerifySink[] sinks = new VerifySink[2];
        final Core A = new Core(200, "A", (n, s, m) -> sinks[0] = new VerifySink(n.equals("fromB") ? 2 : 1), s -> System.out.println("[A] " + s));
        final Core B = new Core(100, "B", (n, s, m) -> sinks[1] = new VerifySink(n.equals("fromA") ? 1 : 2), s -> System.out.println("[B] " + s));
        Channel[] l1 = link("usb", 90e6), l2 = link("wifi", 45e6);
        A.addChannel(l1[0]); B.addChannel(l1[1]);
        A.addChannel(l2[0]); B.addChannel(l2[1]);
        Thread.sleep(300);

        // --- テスト1: 500MB、2経路、2秒後にusb経路を切断
        long size = 500L * 1024 * 1024 + 12345;
        Thread killer = new Thread(() -> { try { Thread.sleep(2000); } catch (InterruptedException e) {}
            System.out.println("*** usb経路を切断 (usb tx=" + l1[0].tx.get() / 1048576 + "MB, wifi tx=" + l2[0].tx.get() / 1048576 + "MB)"); l1[0].close(); });
        killer.start();
        boolean ok = A.sendFile(new GenSource(1), "fromA", size, "application/octet-stream");
        Thread.sleep(200);
        System.out.println("TEST1 ok=" + ok + " finished=" + sinks[1].finished + " bad=" + sinks[1].bad.get() + " bytes=" + sinks[1].written.get() + " expected=" + size);
        if (!ok || !sinks[1].finished || sinks[1].bad.get() != 0) System.exit(1);

        // --- テスト2: 経路を張り直して双方向同時送信 (デッドロックしないこと)
        Channel[] l3 = link("usb2", 90e6);
        A.addChannel(l3[0]); B.addChannel(l3[1]);
        Thread.sleep(300);
        final boolean[] r = new boolean[2];
        Thread ta = new Thread(() -> r[0] = A.sendFile(new GenSource(1), "fromA", 80L << 20, ""));
        Thread tb = new Thread(() -> r[1] = B.sendFile(new GenSource(2), "fromB", 60L << 20, ""));
        ta.start(); tb.start(); ta.join(60000); tb.join(60000);
        System.out.println("TEST2 A->B=" + r[0] + " B->A=" + r[1] + " badB=" + sinks[1].bad.get() + " badA=" + sinks[0].bad.get());
        if (!r[0] || !r[1] || sinks[0].bad.get() != 0 || sinks[1].bad.get() != 0) System.exit(1);

        // --- テスト3: 0バイトファイル
        boolean z = A.sendFile(new GenSource(1), "fromA", 0, "");
        Thread.sleep(200);
        System.out.println("TEST3 empty ok=" + z + " finished=" + sinks[1].finished);
        if (!z || !sinks[1].finished) System.exit(1);
        System.out.println("ALL PASS");
        System.exit(0);
    }
}
