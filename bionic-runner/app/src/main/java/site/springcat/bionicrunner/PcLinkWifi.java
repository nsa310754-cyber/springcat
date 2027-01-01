package site.springcat.bionicrunner;

import java.io.Closeable;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.NetworkInterface;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * 「パソコンとつなぐ」の Wi-Fi の待ち受け (スマホのテザリング・同じ Wi-Fi のパソコンから)。
 * 設定でオンにして、「パソコンとつなぐ」の画面で始めたあいだだけ待つ。
 *
 * 守り:
 *   ・つなげるのは、家庭・テザリングのネットワークの中の相手だけ (インターネットの向こうや、このスマホの中のほかのアプリは断る)
 *   ・スマホの画面に出す接続コード (10 文字) を打ったパソコンだけ。間違えたら、すぐ新しいコードにして 2 秒待つ
 *     (当てずっぽうで何度も試せない)。1 回つないだら、次は新しいコード
 *   ・中身はすべて暗号にする ({@link LinkCrypto})。接続コードは保存しない
 */
final class PcLinkWifi {

    /** つながったときに呼ぶもの */
    interface Handler {
        /** 今つながっているか (つながっていれば、新しい相手は断る) */
        boolean busy();

        /** つながった相手とのやりとり (切れるまで戻らない) */
        void handle(InputStream in, OutputStream out, Closeable socket);
    }

    private final int mode;
    private final String name;
    private final Handler handler;
    private volatile boolean stopped;
    private volatile ServerSocket server;
    private volatile DatagramSocket udp;
    private volatile String code = LinkCrypto.newCode();
    /** 知らせ (間違えたコードなど) */
    volatile String note = "";

    PcLinkWifi(int mode, String name, Handler handler) {
        this.mode = mode;
        this.name = name;
        this.handler = handler;
    }

    /** 今の接続コード (見せる形) */
    String code() {
        return LinkCrypto.pretty(code);
    }

    void start() {
        new Thread(this::serve, "pclink-wifi").start();
        new Thread(this::answer, "pclink-wifi-find").start();
    }

    void stop() {
        stopped = true;
        try {
            ServerSocket s = server;
            if (s != null) s.close();
        } catch (IOException ignored) {
            // 閉じるだけ
        }
        DatagramSocket d = udp;
        if (d != null) d.close();
    }

    /** 待ち受けの説明 (画面に出す): このスマホの場所と接続コード */
    String describe() {
        if (server == null) return "Wi-Fi: 待ち受けを始められませんでした" + (note.isEmpty() ? "" : " (" + note + ")");
        List<String> a = addresses();
        return "Wi-Fi で待っています。パソコンの「スマホとつなぐ」→「Wi-Fi でつなぐ」で、\n"
                + "  接続コード: " + code() + "\n"
                + "  スマホの場所: " + (a.isEmpty() ? "(Wi-Fi・テザリングにつながっていません)" : String.join("、", a))
                + (note.isEmpty() ? "" : "\n  " + note);
    }

    private void serve() {
        try {
            ServerSocket s = new ServerSocket();
            s.setReuseAddress(true);
            s.bind(new InetSocketAddress(LinkCrypto.TCP_PORT));
            server = s;
        } catch (IOException e) {
            note = "番号 " + LinkCrypto.TCP_PORT + " を使えません: " + e.getMessage();
            return;
        }
        while (!stopped) {
            Socket s;
            try {
                s = server.accept();
            } catch (IOException e) {
                break;
            }
            InetAddress from = s.getInetAddress();
            if (from == null || from.isLoopbackAddress() || !LinkCrypto.privateAddress(from) || handler.busy()) {
                close(s);
                continue;
            }
            String use = code;
            // 1 回ごとにコードを変える (成功しても、間違えても)
            code = LinkCrypto.newCode();
            try {
                s.setTcpNoDelay(true);
                s.setSoTimeout(30000); // あいさつが終わるまで
                LinkCrypto.Channel ch = LinkCrypto.phone(s.getInputStream(), s.getOutputStream(), use);
                s.setSoTimeout(0);
                note = "";
                handler.handle(ch.in, ch.out, s);
            } catch (LinkCrypto.BadCodeException e) {
                note = "接続コードが違う相手 (" + from.getHostAddress() + ") を断りました。新しいコードにしました";
                close(s);
                sleep(2000);
            } catch (IOException e) {
                close(s);
            } finally {
                close(s);
            }
        }
    }

    /** パソコンの「探す」(UDP の「BRLK?」) に答える: 「BRLK!」+ 向き + 名前 */
    private void answer() {
        DatagramSocket d;
        try {
            d = new DatagramSocket(null);
            d.setReuseAddress(true);
            d.setBroadcast(true);
            d.bind(new InetSocketAddress(LinkCrypto.UDP_PORT));
            udp = d;
        } catch (IOException e) {
            return; // 探せないだけ (場所を打てばつながる)
        }
        byte[] buf = new byte[64];
        byte[] nm = name.getBytes(StandardCharsets.UTF_8);
        while (!stopped) {
            DatagramPacket p = new DatagramPacket(buf, buf.length);
            try {
                d.receive(p);
            } catch (IOException e) {
                break;
            }
            if (p.getLength() < 5 || buf[0] != 'B' || buf[1] != 'R' || buf[2] != 'L' || buf[3] != 'K' || buf[4] != '?') continue;
            InetAddress from = p.getAddress();
            if (from == null || from.isLoopbackAddress() || !LinkCrypto.privateAddress(from)) continue;
            byte[] r = new byte[6 + Math.min(nm.length, 200)];
            r[0] = 'B';
            r[1] = 'R';
            r[2] = 'L';
            r[3] = 'K';
            r[4] = '!';
            r[5] = (byte) mode;
            System.arraycopy(nm, 0, r, 6, r.length - 6);
            try {
                d.send(new DatagramPacket(r, r.length, p.getSocketAddress()));
            } catch (IOException ignored) {
                // 答えられないだけ
            }
        }
        d.close();
    }

    /** このスマホの、家庭・テザリングのネットワークでの場所 (IPv4) */
    static List<String> addresses() {
        List<String> out = new ArrayList<>();
        try {
            for (NetworkInterface ni : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                if (!ni.isUp() || ni.isLoopback()) continue;
                for (InetAddress a : Collections.list(ni.getInetAddresses())) {
                    if (a instanceof Inet4Address && LinkCrypto.privateAddress(a) && !a.isLoopbackAddress()) {
                        String n = ni.getName();
                        String kind = n.startsWith("ap") || n.startsWith("swlan") || n.contains("softap") ? " (テザリング)"
                                : n.startsWith("wlan") ? " (Wi-Fi)" : n.startsWith("rndis") || n.startsWith("usb") ? " (USB テザリング)" : "";
                        out.add(a.getHostAddress() + kind);
                    }
                }
            }
        } catch (IOException | RuntimeException ignored) {
            // 分からなければ空
        }
        return out;
    }

    private static void close(Socket s) {
        try {
            s.close();
        } catch (IOException ignored) {
            // 閉じるだけ
        }
    }

    private static void sleep(long ms) {
        try {
            Thread.sleep(ms);
        } catch (InterruptedException ignored) {
            Thread.currentThread().interrupt();
        }
    }
}
