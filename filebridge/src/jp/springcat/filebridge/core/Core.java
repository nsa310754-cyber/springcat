package jp.springcat.filebridge.core;

import java.io.*;
import java.util.*;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.zip.CRC32;

/**
 * 複数の通信路(USB・テザリング等)を束ねて1つのファイルを送る。
 * ファイルを1MBのチャンクに分け、各通信路が空き次第次のチャンクを取る(速い経路ほど多く運ぶ)。
 * 通信路が切れたら未確認チャンクは他の経路で再送。各チャンクはCRC32で検証。
 */
public class Core {
    public static final int CHUNK = 1 << 20;
    static final int WINDOW = 4;
    static final byte T_NOP = 0, T_OFFER = 1, T_CHUNK = 2, T_ACK = 3, T_PING = 4, T_CANCEL = 5, T_HELLO = 9;
    static final int HDR = 1 + 8 + 4 + 4 + 4;

    public interface Source extends Closeable { void read(long pos, byte[] b, int off, int len) throws IOException; }
    public interface Sink {
        void write(long pos, byte[] b, int off, int len) throws IOException;
        /** @return 保存場所の表示用文字列 */
        String finish() throws IOException;
        void abort();
    }
    public interface Storage { Sink create(String name, long size, String mime) throws IOException; }
    public interface Log { void log(String s); }

    public final long myId;
    public final String myName;
    final Storage storage;
    final Log log;
    public final List<Channel> channels = new CopyOnWriteArrayList<>();
    final Map<Long, Incoming> incoming = new ConcurrentHashMap<>();
    volatile Outgoing current;
    private final Random rnd = new Random();

    public Core(long myId, String myName, Storage storage, Log log) {
        this.myId = myId; this.myName = myName; this.storage = storage; this.log = log;
    }

    // ---------------------------------------------------------------- channels

    public void addChannel(final Channel ch) {
        channels.add(ch);
        thread("fb-r", new Runnable() { public void run() { reader(ch); } });
        thread("fb-w", new Runnable() { public void run() { ch.writerLoop(); } });
        thread("fb-p", new Runnable() { public void run() { pinger(ch); } });
        ch.sendCtrl(frame(T_HELLO, myId, myName));
    }

    private void pinger(Channel ch) {
        while (ch.alive) {
            sleep(2000);
            long idle = System.currentTimeMillis() - ch.lastRx;
            // USBは相手アプリが開くまで待つことがあるので、HELLO前はタイムアウトしない
            long limit = ch.registered ? 30000 : ("usb".equals(ch.kind) ? Long.MAX_VALUE : 15000);
            if (idle > limit) {
                if (ch.registered) log.log("応答なし: " + ch.label);
                ch.close();
                break;
            }
            ch.sendCtrl(new byte[]{T_PING});
        }
    }

    private void reader(Channel ch) {
        try {
            DataInputStream in = ch.in;
            while (ch.alive) {
                int t = in.read();
                if (t < 0) throw new EOFException("切断されました");
                switch (t) {
                    case T_NOP: case T_PING: break;
                    case T_HELLO: onHello(ch, in.readLong(), in.readUTF()); break;
                    case T_OFFER: {
                        long tid = in.readLong(); String name = in.readUTF(); long size = in.readLong();
                        int chunk = in.readInt(); String mime = in.readUTF();
                        onOffer(ch, tid, name, size, chunk, mime);
                        break;
                    }
                    case T_CHUNK: {
                        long tid = in.readLong(); int idx = in.readInt(); int len = in.readInt(); int crc = in.readInt();
                        if (len < 0 || len > CHUNK) throw new IOException("不正なデータ長 " + len);
                        in.readFully(ch.rbuf, 0, len);
                        onChunk(ch, tid, idx, len, crc);
                        break;
                    }
                    case T_ACK: {
                        long tid = in.readLong(); int idx = in.readInt(); boolean ok = in.readBoolean();
                        Outgoing o = current;
                        if (o != null && o.tid == tid) o.onAck(ch, idx, ok);
                        break;
                    }
                    case T_CANCEL: onCancel(in.readLong()); break;
                    default: throw new IOException("不明なフレーム " + t);
                }
            }
        } catch (Throwable e) {
            if (ch.alive && ch.registered) log.log("切断: " + ch.label + " (" + e.getMessage() + ")");
        } finally {
            ch.close();
            channels.remove(ch);
            Outgoing o = current;
            if (o != null) o.detach(ch);
        }
    }

    private synchronized void onHello(Channel ch, long id, String name) {
        ch.peerId = id; ch.peerName = name;
        boolean preferInit = myId > id; // 同じ経路の重複接続は、IDが大きい側が張ったものを残す
        for (Channel o : channels) {
            if (o == ch || !o.registered || !o.alive || o.peerId != id || !o.linkKey.equals(ch.linkKey)) continue;
            boolean oGood = o.initiator == preferInit, chGood = ch.initiator == preferInit;
            if (oGood || !chGood) { ch.close(); return; }
            o.close();
        }
        ch.registered = true;
        log.log("接続: " + ch.label + " ⇄ " + name);
        Outgoing out = current;
        if (out != null) out.attach(ch);
    }

    // ---------------------------------------------------------------- receive

    public static class Incoming {
        public final long tid; public final String name; public final long size;
        final int chunk, total; final Sink sink;
        final BitSet got = new BitSet(), claimed = new BitSet();
        int count; public volatile long bytes; public volatile boolean done, aborted;
        public final long started = System.currentTimeMillis();
        public volatile long finished;
        Incoming(long tid, String name, long size, int chunk, Sink sink) {
            this.tid = tid; this.name = name; this.size = size; this.chunk = chunk; this.sink = sink;
            this.total = (int) Math.max(1, (size + chunk - 1) / chunk);
        }
        int lenOf(int idx) { return (int) Math.min(chunk, size - (long) idx * chunk); }
    }

    private void onOffer(Channel ch, long tid, String name, long size, int chunk, String mime) {
        synchronized (incoming) {
            if (incoming.containsKey(tid)) return;
            if (chunk <= 0 || chunk > CHUNK || size < 0) { ch.sendCtrl(frame(T_CANCEL, tid)); return; }
            Sink s;
            try { s = storage.create(name, size, mime); }
            catch (Throwable e) {
                log.log("受信できません: " + name + " (" + e.getMessage() + ")");
                ch.sendCtrl(frame(T_CANCEL, tid));
                return;
            }
            incoming.put(tid, new Incoming(tid, name, size, chunk, s));
            log.log("受信開始: " + name + " (" + human(size) + ")");
        }
    }

    private void onChunk(Channel ch, long tid, int idx, int len, int crc) {
        Incoming inc = incoming.get(tid);
        boolean ok = false;
        if (inc != null && !inc.aborted && idx >= 0 && idx < inc.total && len == inc.lenOf(idx)) {
            CRC32 c = new CRC32();
            c.update(ch.rbuf, 0, len);
            if ((int) c.getValue() == crc) {
                try { put(inc, idx, ch.rbuf, len); ok = true; }
                catch (IOException e) {
                    log.log("書き込み失敗: " + inc.name + " (" + e.getMessage() + ")");
                    abortIncoming(inc);
                    for (Channel o : channels) o.sendCtrl(frame(T_CANCEL, tid));
                }
            }
        }
        ch.sendCtrl(frame(T_ACK, tid, idx, ok));
    }

    private void put(Incoming inc, int idx, byte[] b, int len) throws IOException {
        synchronized (inc) {
            if (inc.done || inc.got.get(idx) || inc.claimed.get(idx)) return; // 重複は書かずにOK
            inc.claimed.set(idx);
        }
        try {
            inc.sink.write((long) idx * inc.chunk, b, 0, len);
        } catch (IOException e) {
            synchronized (inc) { inc.claimed.clear(idx); }
            throw e;
        }
        boolean fin;
        synchronized (inc) {
            inc.got.set(idx); inc.count++; inc.bytes += len;
            fin = inc.count == inc.total;
            if (fin) inc.done = true;
        }
        if (fin) {
            String where = inc.sink.finish();
            inc.finished = System.currentTimeMillis();
            log.log("受信完了: " + inc.name + " → " + where + " (" + speed(inc.size, inc.finished - inc.started) + ")");
        }
    }

    private void abortIncoming(Incoming inc) {
        synchronized (inc) { if (inc.done || inc.aborted) return; inc.aborted = true; }
        inc.sink.abort();
    }

    private void onCancel(long tid) {
        Incoming inc = incoming.get(tid);
        if (inc != null && !inc.done && !inc.aborted) {
            abortIncoming(inc);
            log.log("相手が送信を中止: " + inc.name);
        }
        Outgoing o = current;
        if (o != null && o.tid == tid) o.fail("相手が受信できませんでした");
    }

    public List<Incoming> receiving() {
        List<Incoming> l = new ArrayList<>();
        for (Incoming i : incoming.values()) if (!i.done && !i.aborted) l.add(i);
        return l;
    }

    // ---------------------------------------------------------------- send

    public class Outgoing {
        public final long tid; public final String name; public final long size;
        final String mime; final int total; final Source src;
        final ArrayDeque<Integer> queue = new ArrayDeque<>();
        final BitSet acked = new BitSet();
        final Map<Channel, Set<Integer>> inflight = new HashMap<>();
        final long[] sentAt;
        int ackedCount; public volatile long ackedBytes;
        public volatile boolean done, failed; volatile String error;
        public final long started = System.currentTimeMillis();

        Outgoing(long tid, String name, long size, String mime, Source src) {
            this.tid = tid; this.name = name; this.size = size; this.mime = mime; this.src = src;
            this.total = (int) Math.max(1, (size + CHUNK - 1) / CHUNK);
            this.sentAt = new long[total];
            for (int i = 0; i < total; i++) queue.add(i);
        }
        int lenOf(int idx) { return (int) Math.min(CHUNK, size - (long) idx * CHUNK); }

        synchronized void attach(final Channel ch) {
            if (done || failed || inflight.containsKey(ch) || !ch.alive) return;
            inflight.put(ch, new HashSet<Integer>());
            thread("fb-s", new Runnable() { public void run() { pump(ch); } });
        }

        synchronized void detach(Channel ch) {
            Set<Integer> mine = inflight.remove(ch);
            if (mine != null) requeue(mine);
            notifyAll();
        }

        private void requeue(Set<Integer> s) {
            for (int idx : s) if (!acked.get(idx) && !queue.contains(idx) && !inOther(idx, null)) queue.addFirst(idx);
        }

        private boolean inOther(int idx, Set<Integer> except) {
            for (Set<Integer> s : inflight.values()) if (s != except && s.contains(idx)) return true;
            return false;
        }

        /** 他の経路で3秒以上確認が取れないチャンクを重複送信する(最後の詰まり対策) */
        private int pickStale(Set<Integer> mine) {
            long now = System.currentTimeMillis();
            for (Set<Integer> s : inflight.values()) {
                if (s == mine) continue;
                for (int idx : s) if (!acked.get(idx) && now - sentAt[idx] > 3000) { sentAt[idx] = now; return idx; }
            }
            return -1;
        }

        public synchronized int channelCount() { return inflight.size(); }

        void fail(String why) {
            synchronized (this) { if (done || failed) return; failed = true; error = why; notifyAll(); }
        }

        synchronized void onAck(Channel ch, int idx, boolean ok) {
            if (idx < 0 || idx >= total) return;
            Set<Integer> mine = inflight.get(ch);
            if (mine != null) mine.remove(idx);
            if (ok) {
                if (!acked.get(idx)) {
                    acked.set(idx); ackedCount++; ackedBytes += lenOf(idx);
                    for (Set<Integer> s : inflight.values()) s.remove(idx);
                    queue.remove(idx);
                    if (ackedCount == total) done = true;
                }
            } else if (!acked.get(idx) && !queue.contains(idx)) {
                queue.addFirst(idx);
            }
            notifyAll();
        }

        private void pump(Channel ch) {
            byte[] buf = new byte[HDR + CHUNK + 1];
            CRC32 crc = new CRC32();
            try {
                byte[] offer = frame(T_OFFER, tid, name, size, CHUNK, mime == null ? "" : mime);
                ch.sendData(offer, offer.length);
                while (true) {
                    int idx;
                    synchronized (this) {
                        while (true) {
                            if (done || failed || !ch.alive) return;
                            Set<Integer> mine = inflight.get(ch);
                            if (mine == null) return;
                            int pick = -1;
                            if (mine.size() < WINDOW) {
                                Integer q = queue.pollFirst();
                                if (q != null) pick = q;
                                else if (mine.isEmpty()) pick = pickStale(mine);
                            }
                            if (pick >= 0) { idx = pick; mine.add(idx); sentAt[idx] = System.currentTimeMillis(); break; }
                            wait(250);
                        }
                    }
                    int len = lenOf(idx);
                    try {
                        src.read((long) idx * CHUNK, buf, HDR, len);
                    } catch (IOException e) {
                        fail("ファイルを読めません: " + e.getMessage());
                        return;
                    }
                    crc.reset();
                    crc.update(buf, HDR, len);
                    buf[0] = T_CHUNK;
                    putLong(buf, 1, tid); putInt(buf, 9, idx); putInt(buf, 13, len); putInt(buf, 17, (int) crc.getValue());
                    ch.sendData(buf, HDR + len);
                }
            } catch (InterruptedException | IOException e) {
                ch.close();
            } finally {
                detach(ch);
            }
        }
    }

    public Outgoing sending() { return current; }

    /** 送信が終わるまでブロック。接続が無い間は接続を待つ。 */
    public boolean sendFile(Source src, String name, long size, String mime) {
        Outgoing o = new Outgoing(rnd.nextLong(), name, size, mime, src);
        current = o;
        log.log("送信開始: " + name + " (" + human(size) + ")");
        for (Channel ch : channels) if (ch.isReady()) o.attach(ch);
        try {
            synchronized (o) { while (!o.done && !o.failed) o.wait(500); }
        } catch (InterruptedException e) {
            o.fail("中断");
        } finally {
            current = null;
            try { src.close(); } catch (IOException ignore) {}
        }
        if (o.done) log.log("送信完了: " + name + " (" + speed(size, System.currentTimeMillis() - o.started) + ")");
        else log.log("送信失敗: " + name + " (" + o.error + ")");
        return o.done;
    }

    public void cancel() {
        Outgoing o = current;
        if (o == null) return;
        o.fail("中止しました");
        for (Channel ch : channels) ch.sendCtrl(frame(T_CANCEL, o.tid));
    }

    // ---------------------------------------------------------------- utils

    static byte[] frame(byte type, Object... parts) {
        try {
            ByteArrayOutputStream bo = new ByteArrayOutputStream();
            DataOutputStream d = new DataOutputStream(bo);
            d.writeByte(type);
            for (Object p : parts) {
                if (p instanceof Long) d.writeLong((Long) p);
                else if (p instanceof Integer) d.writeInt((Integer) p);
                else if (p instanceof Boolean) d.writeBoolean((Boolean) p);
                else d.writeUTF(String.valueOf(p));
            }
            return bo.toByteArray();
        } catch (IOException e) { throw new RuntimeException(e); }
    }

    static void putInt(byte[] b, int o, int v) { b[o] = (byte) (v >>> 24); b[o + 1] = (byte) (v >>> 16); b[o + 2] = (byte) (v >>> 8); b[o + 3] = (byte) v; }
    static void putLong(byte[] b, int o, long v) { putInt(b, o, (int) (v >>> 32)); putInt(b, o + 4, (int) v); }

    static void thread(String name, Runnable r) { Thread t = new Thread(r, name); t.setDaemon(true); t.start(); }
    static void sleep(long ms) { try { Thread.sleep(ms); } catch (InterruptedException ignore) {} }

    public static String human(long b) {
        if (b < 1024) return b + " B";
        if (b < 1024 * 1024) return String.format(Locale.US, "%.1f KB", b / 1024.0);
        if (b < 1024L * 1024 * 1024) return String.format(Locale.US, "%.1f MB", b / 1048576.0);
        return String.format(Locale.US, "%.2f GB", b / 1073741824.0);
    }

    public static String speed(long bytes, long ms) {
        return human((long) (bytes * 1000.0 / Math.max(1, ms))) + "/s";
    }
}
