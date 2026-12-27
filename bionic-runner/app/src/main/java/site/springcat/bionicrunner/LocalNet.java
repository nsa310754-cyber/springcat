package site.springcat.bionicrunner;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.InterfaceAddress;
import java.net.NetworkInterface;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.SocketException;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.regex.Pattern;

/**
 * &lt;localbase&gt; の通信の本体 (Android の部品は使わない。PC でも動かして試せる)。
 *
 * 近くの端末同士が、テザリング (同じローカルネットワーク) だけで直接やり取りする。サーバー・ホスト役は無く、
 * どの端末も同じ立場。
 *
 *   探す: UDP のブロードキャスト (ポート {@link #PORT}) で「LB1 自分の番号 TCPのポート」を 2 秒ごとに送る。
 *         送り先は、使ってよいネットワーク (下) のそれぞれのブロードキャストの宛先
 *   つなぐ: 見つけた相手と TCP でつなぐ。両方が見つけ合うので、番号の小さいほうからだけつなぐ
 *   合言葉: つないだら最初に「あいさつ」(番号と合言葉) を送り合う。受け取った側が自分の合言葉と比べ、
 *         違えば切る。データの 1 つずつにも合言葉を付け、受け取った側が比べる (違えば捨てる)
 *   rule: 合言葉の合ったデータを、受け取った側の {@link LocalBaseRule} で判定する
 *
 * 使ってよいネットワーク: 名前がモバイル回線のもの (rmnet・ccmni など) ではなく、プライベートの IPv4
 * (10.x・172.16〜31.x・192.168.x) を持つもの。テザリングを出している端末の「出している側」(ap0・swlan0 など) と、
 * つないでいる端末の Wi‑Fi (wlan0) の両方が当てはまる。そこ以外 (モバイル回線側など) から来た UDP・TCP は受け付けない。
 *
 * やり取りの形 (TCP): 種類 (1 バイト) のあとに、文字列を「長さ (4 バイト)・UTF-8」で並べる。
 *   1 あいさつ: 番号・合言葉   2 データ: 合言葉・名前・JSON   3 生きている合図: なし
 * JSON の中身はここでは解かない (ページの側で JSON.parse する)。
 */
final class LocalNet {

    /** 探すのに使う UDP のポート */
    static final int PORT = 47391;
    private static final int BEACON_MS = 2000;
    private static final int PING_MS = 5000;
    /** この間なにも届かなければ、相手は居なくなったとみなす */
    private static final int TIMEOUT_MS = 15000;
    private static final int MAX_STRING = 4 * 1024 * 1024;
    private static final byte HELLO = 1, DATA = 2, PING = 3;

    /** モバイル回線などの、使わないネットワークの名前 */
    private static final Pattern NOT_LOCAL = Pattern.compile(
            "^(rmnet|r_rmnet|ccmni|ccemni|cc2mni|pdp|v4-|clat|tun|ppp|dummy|lo|wwan|seth|sipa|radio|ip6|sit|ifb|bond)",
            Pattern.CASE_INSENSITIVE);

    interface Events {
        /** 合言葉と rule の合ったデータが届いた */
        void onData(String name, String json, String from);

        /** 相手がつながった (joined = true)・切れた。count は今つながっている数 */
        void onPeer(String id, boolean joined, int count);

        void onLog(String message);
    }

    /**
     * ソケットを、そのアドレスのネットワークに結び付ける (Android 用。テザリングの相手につなぐとき、
     * モバイル回線のほうへ出て行かないように)。PC で試すときは何もしなくてよい
     */
    interface Binder {
        void bind(Socket s, InetAddress local);

        void bind(DatagramSocket s, InetAddress local);
    }

    private final String pass;
    private final LocalBaseRule rule;
    private final Events events;
    private final Binder binder;
    final String id;

    private volatile boolean running;
    private ServerSocket server;
    private DatagramSocket listen;
    private final List<Thread> threads = Collections.synchronizedList(new ArrayList<>());
    private final Map<String, Peer> peers = new HashMap<>();
    /** つなぎに行っている途中の相手 (同じ相手へ何度もつながないため) */
    private final Map<String, Long> dialing = new HashMap<>();
    /** 合言葉が合わなかった相手 (しばらくつなぎ直さない・何度も知らせない) */
    private final Map<String, Long> refused = new HashMap<>();
    private static final int REFUSED_MS = 30000;

    LocalNet(String pass, LocalBaseRule rule, Events events, Binder binder) {
        this.pass = pass;
        this.rule = rule;
        this.events = events;
        this.binder = binder;
        byte[] b = new byte[6];
        new SecureRandom().nextBytes(b);
        StringBuilder sb = new StringBuilder();
        for (byte x : b) sb.append(String.format(Locale.ROOT, "%02x", x & 0xff));
        id = sb.toString();
    }

    // ------------------------------------------------------------------ 始める・止める

    synchronized void start() throws IOException {
        if (running) return;
        running = true;
        server = new ServerSocket();
        server.setReuseAddress(true);
        server.bind(new InetSocketAddress((InetAddress) null, 0));
        listen = new DatagramSocket(null);
        listen.setReuseAddress(true);
        listen.setBroadcast(true);
        listen.bind(new InetSocketAddress((InetAddress) null, PORT));
        thread("localbase-accept", this::acceptLoop);
        thread("localbase-listen", this::listenLoop);
        thread("localbase-beacon", this::beaconLoop);
        events.onLog("待ち受けを始めました (番号 " + id + "・TCP " + server.getLocalPort() + ")");
    }

    void stop() {
        List<Peer> all;
        synchronized (this) {
            if (!running) return;
            running = false;
            closeQuietly(server);
            if (listen != null) listen.close();
            synchronized (peers) {
                all = new ArrayList<>(peers.values());
                peers.clear();
            }
        }
        for (Peer p : all) p.close();
        synchronized (threads) {
            for (Thread t : threads) t.interrupt();
            threads.clear();
        }
    }

    boolean running() {
        return running;
    }

    private void thread(String name, Runnable r) {
        Thread t = new Thread(() -> {
            try {
                r.run();
            } catch (RuntimeException e) {
                if (running) events.onLog("止まりました (" + name + "): " + e);
            }
        }, name);
        t.setDaemon(true);
        threads.add(t);
        t.start();
    }

    // ------------------------------------------------------------------ 送る

    /** つながっているすべての相手へ送る (つながっていなければ何もしない)。送った相手の数を返す */
    int send(String name, String json) {
        List<Peer> all;
        synchronized (peers) {
            all = new ArrayList<>(peers.values());
        }
        for (Peer p : all) p.queue(new String[]{name, json});
        return all.size();
    }

    List<String> peerIds() {
        synchronized (peers) {
            return new ArrayList<>(peers.keySet());
        }
    }

    int peerCount() {
        synchronized (peers) {
            return peers.size();
        }
    }

    // ------------------------------------------------------------------ 使ってよいネットワーク

    /** 使ってよいネットワークの 1 つ (自分のアドレス・ブロードキャストの宛先・前置きの長さ) */
    static final class Lan {
        final String name;
        final Inet4Address address;
        final InetAddress broadcast;
        final int prefix;

        Lan(String name, Inet4Address address, InetAddress broadcast, int prefix) {
            this.name = name;
            this.address = address;
            this.broadcast = broadcast;
            this.prefix = prefix;
        }

        boolean contains(InetAddress a) {
            if (!(a instanceof Inet4Address)) return false;
            int mask = prefix <= 0 ? 0 : -1 << (32 - prefix);
            return (toInt(a) & mask) == (toInt(address) & mask);
        }
    }

    static List<Lan> lans() {
        List<Lan> out = new ArrayList<>();
        try {
            for (NetworkInterface ni : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                try {
                    if (!ni.isUp() || ni.isLoopback() || NOT_LOCAL.matcher(ni.getName()).find()) continue;
                } catch (SocketException e) {
                    continue;
                }
                for (InterfaceAddress ia : ni.getInterfaceAddresses()) {
                    InetAddress a = ia.getAddress();
                    if (!(a instanceof Inet4Address) || !isPrivate(a)) continue;
                    int prefix = ia.getNetworkPrefixLength();
                    if (prefix < 8 || prefix > 30) continue;
                    InetAddress bc = ia.getBroadcast();
                    if (bc == null) bc = broadcastOf((Inet4Address) a, prefix);
                    out.add(new Lan(ni.getName(), (Inet4Address) a, bc, prefix));
                }
            }
        } catch (SocketException e) {
            // 一覧を取れないときは、どこも使わない
        }
        return out;
    }

    static boolean isPrivate(InetAddress a) {
        if (!(a instanceof Inet4Address)) return false;
        byte[] b = a.getAddress();
        int x = b[0] & 0xff, y = b[1] & 0xff;
        return x == 10 || (x == 172 && y >= 16 && y <= 31) || (x == 192 && y == 168)
                || Boolean.getBoolean("localbase.test.anyIPv4"); // PC で試すときだけ
    }

    private static int toInt(InetAddress a) {
        byte[] b = a.getAddress();
        return (b[0] & 0xff) << 24 | (b[1] & 0xff) << 16 | (b[2] & 0xff) << 8 | (b[3] & 0xff);
    }

    private static InetAddress broadcastOf(Inet4Address a, int prefix) {
        int v = toInt(a) | ~(-1 << (32 - prefix));
        try {
            return InetAddress.getByAddress(new byte[]{(byte) (v >>> 24), (byte) (v >>> 16), (byte) (v >>> 8), (byte) v});
        } catch (IOException e) {
            return null;
        }
    }

    /** そのアドレスが、使ってよいネットワークの中か。中なら、そのネットワークを返す */
    private static Lan lanOf(InetAddress a, List<Lan> lans) {
        for (Lan l : lans) if (l.contains(a)) return l;
        return null;
    }

    // ------------------------------------------------------------------ 探す (UDP)

    private void beaconLoop() {
        Map<String, DatagramSocket> socks = new HashMap<>();
        try {
            while (running) {
                byte[] msg = ("LB1 " + id + " " + server.getLocalPort()).getBytes(StandardCharsets.US_ASCII);
                List<Lan> lans = lans();
                for (Lan l : lans) {
                    if (l.broadcast == null) continue;
                    String key = l.name + "/" + l.address.getHostAddress();
                    try {
                        DatagramSocket s = socks.get(key);
                        if (s == null) {
                            s = new DatagramSocket(null);
                            s.setBroadcast(true);
                            binder.bind(s, l.address);
                            s.bind(new InetSocketAddress(l.address, 0));
                            socks.put(key, s);
                        }
                        s.send(new DatagramPacket(msg, msg.length, l.broadcast, PORT));
                    } catch (IOException e) {
                        DatagramSocket s = socks.remove(key);
                        if (s != null) s.close();
                    }
                }
                try {
                    Thread.sleep(BEACON_MS);
                } catch (InterruptedException e) {
                    return;
                }
            }
        } finally {
            for (DatagramSocket s : socks.values()) s.close();
        }
    }

    private void listenLoop() {
        byte[] buf = new byte[256];
        while (running) {
            DatagramPacket p = new DatagramPacket(buf, buf.length);
            try {
                listen.receive(p);
            } catch (IOException e) {
                if (!running) return;
                continue;
            }
            String[] f = new String(p.getData(), 0, p.getLength(), StandardCharsets.US_ASCII).trim().split(" ");
            if (f.length != 3 || !f[0].equals("LB1") || !f[1].matches("[0-9a-f]{12}") || f[1].equals(id)) continue;
            int port;
            try {
                port = Integer.parseInt(f[2]);
            } catch (NumberFormatException e) {
                continue;
            }
            if (port <= 0 || port > 65535) continue;
            InetAddress from = p.getAddress();
            Lan lan = lanOf(from, lans());
            if (lan == null) continue; // 使ってよいネットワークの外 (モバイル回線側など) からのもの
            final String other = f[1];
            // 両方が見つけ合うので、番号の小さいほうからだけつなぐ
            if (id.compareTo(other) > 0) continue;
            synchronized (peers) {
                if (peers.containsKey(other)) continue;
                Long r = refused.get(other);
                if (r != null && System.currentTimeMillis() - r < REFUSED_MS) continue;
                Long t = dialing.get(other);
                if (t != null && System.currentTimeMillis() - t < TIMEOUT_MS) continue;
                dialing.put(other, System.currentTimeMillis());
            }
            final InetAddress addr = from;
            final InetAddress local = lan.address;
            thread("localbase-dial", () -> dial(other, addr, port, local));
        }
    }

    // ------------------------------------------------------------------ つなぐ (TCP)

    private void dial(String other, InetAddress addr, int port, InetAddress local) {
        Socket s = new Socket();
        try {
            binder.bind(s, local);
            s.connect(new InetSocketAddress(addr, port), 5000);
            handshake(s, true);
        } catch (IOException e) {
            closeQuietly(s);
            // つながったのにあいさつが返らない = 相手に断られた (合言葉が違う) ことが多い。しばらく待つ
            if (s.isConnected()) refuse(other, null);
        } finally {
            synchronized (peers) {
                dialing.remove(other);
            }
        }
    }

    private void acceptLoop() {
        while (running) {
            final Socket s;
            try {
                s = server.accept();
            } catch (IOException e) {
                if (!running) return;
                continue;
            }
            if (lanOf(s.getInetAddress(), lans()) == null) {
                // 使ってよいネットワークの外 (モバイル回線側など) からのものは受け付けない
                closeQuietly(s);
                continue;
            }
            thread("localbase-in", () -> {
                try {
                    handshake(s, false);
                } catch (IOException e) {
                    closeQuietly(s);
                }
            });
        }
    }

    /** あいさつを送り合い、合言葉が合えば相手として加える。合わなければ切る */
    private void handshake(Socket s, boolean outgoing) throws IOException {
        s.setTcpNoDelay(true);
        s.setKeepAlive(true);
        s.setSoTimeout(TIMEOUT_MS);
        DataInputStream in = new DataInputStream(new BufferedInputStream(s.getInputStream()));
        DataOutputStream out = new DataOutputStream(new BufferedOutputStream(s.getOutputStream()));
        if (outgoing) writeHello(out);
        if (in.readByte() != HELLO) throw new IOException("あいさつではありません");
        String other = readString(in);
        String theirPass = readString(in);
        if (!other.matches("[0-9a-f]{12}") || other.equals(id)) throw new IOException("番号が正しくありません");
        if (!pass.equals(theirPass)) {
            // 合言葉が違う: 受け付けない
            refuse(other, s.getInetAddress().getHostAddress());
            throw new IOException("合言葉が違います");
        }
        if (!outgoing) writeHello(out);
        Peer p = new Peer(other, s, in, out);
        int count;
        synchronized (peers) {
            if (!running || peers.containsKey(other)) {
                p.close();
                return;
            }
            peers.put(other, p);
            count = peers.size();
        }
        events.onLog("つながりました: " + other + " (" + s.getInetAddress().getHostAddress() + ")");
        events.onPeer(other, true, count);
        p.start();
    }

    /** 合言葉の合わなかった相手を覚える。知らせるのは、しばらくぶりのときだけ */
    private void refuse(String other, String where) {
        boolean fresh;
        synchronized (peers) {
            Long t = refused.get(other);
            fresh = t == null || System.currentTimeMillis() - t >= REFUSED_MS;
            refused.put(other, System.currentTimeMillis());
        }
        if (fresh && where != null) events.onLog("合言葉の違う相手を断りました (" + where + ")");
    }

    private void writeHello(DataOutputStream out) throws IOException {
        out.writeByte(HELLO);
        writeString(out, id);
        writeString(out, pass);
        out.flush();
    }

    private void lost(Peer p) {
        int count;
        synchronized (peers) {
            if (peers.get(p.id) != p) return;
            peers.remove(p.id);
            count = peers.size();
        }
        events.onLog("切れました: " + p.id);
        events.onPeer(p.id, false, count);
    }

    /** つながっている相手 1 つ。読む係と書く係のスレッドを持つ */
    private final class Peer {
        final String id;
        final Socket socket;
        final DataInputStream in;
        final DataOutputStream out;
        final LinkedBlockingQueue<String[]> q = new LinkedBlockingQueue<>(1000);
        volatile boolean closed;

        Peer(String id, Socket socket, DataInputStream in, DataOutputStream out) {
            this.id = id;
            this.socket = socket;
            this.in = in;
            this.out = out;
        }

        void start() {
            thread("localbase-read", this::readLoop);
            thread("localbase-write", this::writeLoop);
        }

        void queue(String[] m) {
            if (!closed && !q.offer(m)) events.onLog("送るものが多すぎるので捨てました (" + id + ")");
        }

        void readLoop() {
            try {
                while (running && !closed) {
                    byte t = in.readByte();
                    if (t == PING) continue;
                    if (t != DATA) throw new IOException("知らない種類: " + t);
                    String theirPass = readString(in);
                    String name = readString(in);
                    String json = readString(in);
                    // 受け取った側で比べる: 合言葉が違うものは捨てる。rule に合わないものも捨てる
                    if (!pass.equals(theirPass)) continue;
                    if (!rule.accept(name, json, id)) continue;
                    events.onData(name, json, id);
                }
            } catch (IOException e) {
                // 切れた・時間切れ
            } finally {
                close();
                lost(this);
            }
        }

        void writeLoop() {
            try {
                while (running && !closed) {
                    String[] m = q.poll(PING_MS, TimeUnit.MILLISECONDS);
                    if (m == null) {
                        out.writeByte(PING);
                    } else {
                        out.writeByte(DATA);
                        writeString(out, pass);
                        writeString(out, m[0]);
                        writeString(out, m[1]);
                    }
                    if (q.isEmpty()) out.flush();
                }
            } catch (IOException | InterruptedException e) {
                // 切れた
            } finally {
                close();
            }
        }

        void close() {
            closed = true;
            closeQuietly(socket);
        }
    }

    // ------------------------------------------------------------------ 細かいもの

    private static void writeString(DataOutputStream out, String s) throws IOException {
        byte[] b = s.getBytes(StandardCharsets.UTF_8);
        out.writeInt(b.length);
        out.write(b);
    }

    private static String readString(DataInputStream in) throws IOException {
        int n = in.readInt();
        if (n < 0 || n > MAX_STRING) throw new IOException("大きすぎます: " + n);
        byte[] b = new byte[n];
        in.readFully(b);
        return new String(b, StandardCharsets.UTF_8);
    }

    private static void closeQuietly(java.io.Closeable c) {
        if (c == null) return;
        try {
            c.close();
        } catch (IOException e) {
            // 閉じるときの失敗は気にしない
        }
    }
}
