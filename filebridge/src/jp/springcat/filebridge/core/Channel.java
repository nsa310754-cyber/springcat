package jp.springcat.filebridge.core;

import java.io.*;
import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.concurrent.atomic.AtomicLong;

/**
 * 1本の通信路 (TCP / USB)。
 * 書き込みは専用スレッドが行う: 制御フレーム(ACK/PING)を優先し、データフレームは1つずつ受け渡す。
 * 読み込みスレッドが書き込み待ちで止まらないので、双方向同時送信でもデッドロックしない。
 */
public class Channel {
    public final String kind, label, linkKey, remote;
    public final boolean initiator;
    final DataInputStream in;
    private final OutputStream out;
    private final Closeable closer;

    public volatile long peerId;
    public volatile String peerName = "?";
    public volatile boolean alive = true;
    volatile boolean registered;
    public final AtomicLong tx = new AtomicLong(), rx = new AtomicLong();
    volatile long lastRx = System.currentTimeMillis();
    final long created = System.currentTimeMillis();
    final byte[] rbuf = new byte[Core.CHUNK];

    private final Object lock = new Object();
    private final ArrayDeque<byte[]> ctrl = new ArrayDeque<>();
    private byte[] dataBuf;
    private int dataLen;
    private boolean dataPending;

    public Channel(String kind, String label, String linkKey, String remote, boolean initiator,
                   final InputStream rawIn, OutputStream out, Closeable closer) {
        this.kind = kind; this.label = label; this.linkKey = linkKey; this.remote = remote;
        this.initiator = initiator; this.out = out; this.closer = closer;
        InputStream counting = new InputStream() {
            public int read() throws IOException { int b = rawIn.read(); if (b >= 0) touch(1); return b; }
            public int read(byte[] b, int o, int l) throws IOException {
                int n = rawIn.read(b, o, l); if (n > 0) touch(n); return n;
            }
        };
        this.in = new DataInputStream(new BufferedInputStream(counting, 65536));
    }

    private void touch(int n) { rx.addAndGet(n); lastRx = System.currentTimeMillis(); }

    public boolean isReady() { return registered && alive; }

    void sendCtrl(byte[] frame) {
        synchronized (lock) { ctrl.addLast(frame); lock.notifyAll(); }
    }

    /** データフレームを渡し、書き終わるまで待つ (bufは書き終わるまで再利用しないこと) */
    void sendData(byte[] b, int len) throws IOException {
        synchronized (lock) {
            try {
                while (dataPending && alive) lock.wait();
                if (!alive) throw new IOException("closed");
                dataBuf = b; dataLen = len; dataPending = true;
                lock.notifyAll();
                while (dataPending && alive) lock.wait();
            } catch (InterruptedException e) { throw new InterruptedIOException(); }
            if (dataPending) throw new IOException("closed");
        }
    }

    void writerLoop() {
        try {
            while (alive) {
                byte[] c = null; byte[] d = null; int dl = 0;
                synchronized (lock) {
                    while (alive && ctrl.isEmpty() && !dataPending) lock.wait();
                    if (!alive) break;
                    if (!ctrl.isEmpty()) c = ctrl.pollFirst();
                    else { d = dataBuf; dl = dataLen; }
                }
                if (c != null) { writeRaw(c, c.length); continue; }
                writeRaw(d, dl);
                synchronized (lock) { dataPending = false; dataBuf = null; lock.notifyAll(); }
            }
        } catch (Throwable e) {
            close();
        }
    }

    /**
     * USBバルク転送では、最後のパケットが最大パケット長(64/512)の倍数だと
     * 受信側の読み取りが完了しないことがあるので、その場合はNOPを1バイト足して短パケットにする。
     */
    private void writeRaw(byte[] b, int len) throws IOException {
        if (len % 64 == 0) {
            if (b.length <= len) b = Arrays.copyOf(b, len + 1);
            b[len] = Core.T_NOP;
            len++;
        }
        out.write(b, 0, len);
        out.flush();
        tx.addAndGet(len);
    }

    public void close() {
        synchronized (lock) { alive = false; lock.notifyAll(); }
        try { closer.close(); } catch (Throwable ignore) {}
    }
}
