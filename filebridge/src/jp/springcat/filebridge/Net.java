package jp.springcat.filebridge;

import android.content.Context;
import android.net.ConnectivityManager;
import android.net.DhcpInfo;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.Network;
import android.net.wifi.WifiManager;

import java.io.IOException;
import java.net.*;
import java.nio.charset.Charset;
import java.util.*;

import jp.springcat.filebridge.core.Channel;

/**
 * テザリング(Wi-Fi/USB)やLAN上の相手をUDPブロードキャストで見つけ、TCPで接続する。
 * Wi-Fiクライアント側はデフォルトゲートウェイ(=テザリング親機)にも直接つなぎに行く。
 */
class Net {
    static final int TCP = 47800, UDP = 47801;
    final Engine e;
    final ConnectivityManager cm;
    final WifiManager wm;
    final Set<String> connecting = Collections.synchronizedSet(new HashSet<String>());

    Net(Engine e) {
        this.e = e;
        cm = (ConnectivityManager) e.ctx.getSystemService(Context.CONNECTIVITY_SERVICE);
        wm = (WifiManager) e.ctx.getApplicationContext().getSystemService(Context.WIFI_SERVICE);
    }

    void start() {
        Engine.thread("fb-accept", new Runnable() { public void run() { acceptLoop(); } });
        Engine.thread("fb-udp", new Runnable() { public void run() { udpLoop(); } });
        Engine.thread("fb-beacon", new Runnable() { public void run() { beaconLoop(); } });
    }

    private void acceptLoop() {
        while (true) {
            try {
                ServerSocket ss = new ServerSocket();
                ss.setReuseAddress(true);
                ss.setReceiveBufferSize(1 << 20);
                ss.bind(new InetSocketAddress(TCP));
                while (true) {
                    Socket s = ss.accept();
                    try { setup(s, false); } catch (IOException ex) { try { s.close(); } catch (IOException ignore) {} }
                }
            } catch (IOException ex) {
                e.log("待受エラー: " + ex.getMessage());
                Engine.sleep(3000);
            }
        }
    }

    private void setup(Socket s, boolean init) throws IOException {
        s.setTcpNoDelay(true);
        s.setKeepAlive(true);
        try { s.setSendBufferSize(1 << 20); s.setReceiveBufferSize(1 << 20); } catch (SocketException ignore) {}
        InetAddress local = s.getLocalAddress();
        String remote = s.getInetAddress().getHostAddress();
        String label = linkLabel(ifaceName(local)) + " " + remote;
        Channel ch = new Channel("tcp", label, "ip:" + local.getHostAddress(), remote, init,
                s.getInputStream(), s.getOutputStream(), s);
        e.core.addChannel(ch);
    }

    boolean connectedTo(String ip) {
        for (Channel c : e.core.channels) if (c.alive && ip.equals(c.remote)) return true;
        return false;
    }

    void connect(final String ip, final boolean manual) {
        if (connectedTo(ip) || !connecting.add(ip)) return;
        Engine.thread("fb-conn", new Runnable() { public void run() {
            Socket s = new Socket();
            try {
                InetAddress addr = InetAddress.getByName(ip);
                Network n = networkFor(addr);
                if (n != null) n.bindSocket(s);
                s.setReceiveBufferSize(1 << 20);
                s.connect(new InetSocketAddress(addr, TCP), manual ? 5000 : 2000);
                setup(s, true);
            } catch (IOException ex) {
                try { s.close(); } catch (IOException ignore) {}
                if (manual) e.log("接続できません: " + ip + " (" + ex.getMessage() + ")");
            } finally {
                connecting.remove(ip);
            }
        }});
    }

    // ------------------------------------------------------------ discovery

    private byte[] beacon() {
        return ("FB1|" + e.core.myId + "|" + e.core.myName).getBytes(Charset.forName("UTF-8"));
    }

    private void udpLoop() {
        while (true) {
            try {
                DatagramSocket ds = new DatagramSocket(null);
                ds.setReuseAddress(true);
                ds.setBroadcast(true);
                ds.bind(new InetSocketAddress(UDP));
                byte[] b = new byte[512];
                while (true) {
                    DatagramPacket p = new DatagramPacket(b, b.length);
                    ds.receive(p);
                    String[] f = new String(p.getData(), 0, p.getLength(), Charset.forName("UTF-8")).split("\\|", 3);
                    if (f.length < 3 || !"FB1".equals(f[0])) continue;
                    long peer;
                    try { peer = Long.parseLong(f[1]); } catch (NumberFormatException ex) { continue; }
                    if (peer == e.core.myId) continue;
                    InetAddress from = p.getAddress();
                    String ip = from.getHostAddress();
                    if (connectedTo(ip)) continue;
                    if (e.core.myId > peer) connect(ip, false);       // IDが大きい側が接続しに行く
                    else sendBeacon(from, null);                      // 相手に気づかせるためユニキャストで返す
                }
            } catch (IOException ex) {
                Engine.sleep(3000);
            }
        }
    }

    private void beaconLoop() {
        while (true) {
            try {
                for (NetworkInterface ni : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                    if (!ni.isUp() || ni.isLoopback()) continue;
                    for (InterfaceAddress ia : ni.getInterfaceAddresses()) {
                        if (!(ia.getAddress() instanceof Inet4Address) || ia.getBroadcast() == null) continue;
                        sendBeacon(ia.getBroadcast(), ia.getAddress());
                    }
                }
            } catch (Throwable ignore) {}
            try {
                DhcpInfo d = wm != null ? wm.getDhcpInfo() : null;
                if (d != null && d.gateway != 0) {
                    int g = d.gateway;
                    String gw = (g & 0xff) + "." + ((g >> 8) & 0xff) + "." + ((g >> 16) & 0xff) + "." + ((g >>> 24) & 0xff);
                    connect(gw, false); // テザリング親機へ直接
                }
            } catch (Throwable ignore) {}
            try { e.usb.scanFromBackground(); } catch (Throwable ignore) {}
            Engine.sleep(2000);
        }
    }

    private void sendBeacon(InetAddress to, InetAddress fromLocal) {
        DatagramSocket ds = null;
        try {
            ds = fromLocal != null ? new DatagramSocket(new InetSocketAddress(fromLocal, 0)) : new DatagramSocket();
            Network n = networkFor(to);
            if (n != null) n.bindSocket(ds);
            ds.setBroadcast(true);
            byte[] b = beacon();
            ds.send(new DatagramPacket(b, b.length, to, UDP));
        } catch (Throwable ignore) {
        } finally { if (ds != null) ds.close(); }
    }

    /** 宛先と同じサブネットを持つネットワーク(Wi-Fi等)を探す。テザリング親機側のIFは該当なし→null */
    private Network networkFor(InetAddress ip) {
        try {
            for (Network n : cm.getAllNetworks()) {
                LinkProperties lp = cm.getLinkProperties(n);
                if (lp == null) continue;
                for (LinkAddress la : lp.getLinkAddresses())
                    if (sameSubnet(la.getAddress(), ip, la.getPrefixLength())) return n;
            }
        } catch (Throwable ignore) {}
        return null;
    }

    static boolean sameSubnet(InetAddress a, InetAddress b, int prefix) {
        byte[] x = a.getAddress(), y = b.getAddress();
        if (x.length != y.length) return false;
        for (int i = 0; i < x.length && prefix > 0; i++, prefix -= 8) {
            int mask = prefix >= 8 ? 0xff : (0xff << (8 - prefix)) & 0xff;
            if ((x[i] & mask) != (y[i] & mask)) return false;
        }
        return true;
    }

    static String ifaceName(InetAddress local) {
        try { NetworkInterface ni = NetworkInterface.getByInetAddress(local); if (ni != null) return ni.getName(); }
        catch (Throwable ignore) {}
        return "";
    }

    static String linkLabel(String ifn) {
        if (ifn.startsWith("rndis") || ifn.startsWith("usb") || ifn.startsWith("ncm")) return "USBテザリング";
        if (ifn.startsWith("wlan") || ifn.startsWith("ap") || ifn.startsWith("swlan") || ifn.startsWith("softap")) return "Wi-Fi";
        if (ifn.startsWith("eth")) return "有線LAN";
        if (ifn.startsWith("bt")) return "Bluetooth";
        return ifn.isEmpty() ? "ネットワーク" : ifn;
    }

    static List<String> myAddresses() {
        List<String> l = new ArrayList<>();
        try {
            for (NetworkInterface ni : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                if (!ni.isUp() || ni.isLoopback()) continue;
                for (InetAddress a : Collections.list(ni.getInetAddresses()))
                    if (a instanceof Inet4Address) l.add(linkLabel(ni.getName()) + "(" + ni.getName() + ") " + a.getHostAddress());
            }
        } catch (Throwable ignore) {}
        return l;
    }
}
