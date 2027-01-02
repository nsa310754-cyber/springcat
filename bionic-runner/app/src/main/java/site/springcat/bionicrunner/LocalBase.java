package site.springcat.bionicrunner;

import android.content.Context;
import android.net.ConnectivityManager;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.Network;
import android.net.wifi.WifiManager;
import android.os.Handler;
import android.os.Looper;
import android.webkit.JavascriptInterface;
import android.webkit.WebView;

import java.io.IOException;
import java.net.DatagramSocket;
import java.net.InetAddress;
import java.net.Socket;

/**
 * &lt;localbase&gt; のあるページと、通信の本体 ({@link LocalNet}) をつなぐ。
 *
 * - ページには window.BRLOCAL (送る・合言葉を入れる だけ) と、assets/run/localbase.js の window.localbase を渡す。
 *   ファイル・シェル・root の機能は渡さない
 * - ページを閉じたら ({@link #stop}) 通信も止める
 * - テザリングの相手へのソケットは、そのアドレスを持つネットワーク (Wi‑Fi) に結び付ける。
 *   つないだテザリングにインターネットが無いとき、Android はモバイル回線を使おうとするため
 */
final class LocalBase {

    /** ページに最初に読み込ませるもの (localbase.js)。設定 (合言葉を入れる欄を出すか・合い札) は前に書く */
    String tags() {
        String mode = tag.mode == LocalBaseTag.Mode.INPUT ? "input" : tag.mode == LocalBaseTag.Mode.FIXED ? "on" : "off";
        StringBuilder notes = new StringBuilder("[");
        for (String n : tag.rule.notes()) {
            if (notes.length() > 1) notes.append(',');
            notes.append(js(n));
        }
        notes.append(']');
        return "<script>window.__brLocalConf={mode:" + js(mode) + ",key:" + js(key) + ",notes:" + notes + "};</script>"
                + "<script charset=\"utf-8\" src=\"file:///android_asset/run/localbase.js\"></script>";
    }

    private final Context app;
    private final WebView web;
    private final LocalBaseTag tag;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private LocalNet net;
    private WifiManager.MulticastLock lock;
    private volatile boolean stopped;
    /**
     * 合い札: このページ (&lt;localbase&gt; を書いたページ) にだけ書き込み、窓口を使うときに出してもらう。
     * ページの中のリンクでほかのページへ移ったとき、そのページから窓口を使えないようにするためのもの
     * (合言葉とは別物。合言葉はそのまま比べる)
     */
    private final String key;

    private LocalBase(Context c, WebView web, LocalBaseTag tag) {
        this.app = c.getApplicationContext();
        this.web = web;
        this.tag = tag;
        byte[] b = new byte[16];
        new java.security.SecureRandom().nextBytes(b);
        StringBuilder sb = new StringBuilder();
        for (byte x : b) sb.append(String.format(java.util.Locale.ROOT, "%02x", x & 0xff));
        key = sb.toString();
    }

    private boolean ok(String k) {
        return k != null && java.security.MessageDigest.isEqual(k.getBytes(java.nio.charset.StandardCharsets.US_ASCII),
                key.getBytes(java.nio.charset.StandardCharsets.US_ASCII));
    }

    /**
     * ページを読み込む前に呼ぶ (窓口は読み込みの前につなぐ必要があるため)。通信は、ページの準備ができてから
     * (localbase.js が ready を呼んでから) 始める。合言葉が無いか空のときは、窓口をつながず、通信もしない (null を返す)
     */
    @android.annotation.SuppressLint("AddJavascriptInterface")
    static LocalBase attach(Context c, WebView web, LocalBaseTag tag) {
        if (tag.mode == LocalBaseTag.Mode.OFF) return null;
        LocalBase lb = new LocalBase(c, web, tag);
        web.addJavascriptInterface(lb.new Bridge(), "BRLOCAL");
        return lb;
    }

    private synchronized void begin(String pass) {
        if (stopped || net != null) return;
        WifiManager wm = (WifiManager) app.getSystemService(Context.WIFI_SERVICE);
        if (wm != null) {
            try {
                // Wi‑Fi のブロードキャスト (相手を探す合図) を、画面が消えていても受け取れるようにする
                lock = wm.createMulticastLock("localbase");
                lock.setReferenceCounted(false);
                lock.acquire();
            } catch (RuntimeException e) {
                lock = null;
            }
        }
        final LocalNet n = new LocalNet(pass, tag.rule, new LocalNet.Events() {
            @Override
            public void onData(String name, String json, String from) {
                call("__brLocal._recv(" + js(name) + "," + js(json) + "," + js(from) + ")");
            }

            @Override
            public void onPeer(String id, boolean joined, int count) {
                call("__brLocal._peer(" + js(id) + "," + joined + "," + count + ")");
            }

            @Override
            public void onLog(String message) {
                call("__brLocal._log(" + js(message) + ")");
            }
        }, new AndroidBinder(app));
        net = n;
        new Thread(() -> {
            try {
                n.start();
                call("__brLocal._ready(" + js(n.id) + ")");
            } catch (IOException e) {
                call("__brLocal._log(" + js("通信を始められませんでした: " + e.getMessage()) + ")");
            }
        }, "localbase-start").start();
    }

    /** ページを閉じるときに呼ぶ */
    synchronized void stop() {
        stopped = true;
        if (net != null) {
            final LocalNet n = net;
            net = null;
            new Thread(n::stop, "localbase-stop").start();
        }
        if (lock != null) {
            try {
                lock.release();
            } catch (RuntimeException e) {
                // もう放してある
            }
            lock = null;
        }
    }

    private void call(final String script) {
        if (stopped) return;
        ui.post(() -> {
            if (!stopped) web.evaluateJavascript("window.__brLocal&&" + script, null);
        });
    }

    /** ページから見える window.BRLOCAL。送ることと、合言葉を入れることだけ */
    final class Bridge {
        @JavascriptInterface
        public int send(String k, String name, String json) {
            LocalNet n = net;
            if (!ok(k) || n == null || name == null || json == null) return 0;
            return n.send(name, json);
        }

        /**
         * ページの準備ができた (ページの中のスクリプトが on・onPeer を登録し終えた) ときに呼ばれる。
         * 合言葉が決まっていれば通信を始める。もう始めていれば (ページを読み直したときなど)、今の状態を知らせ直す
         */
        @JavascriptInterface
        public void ready(String k) {
            if (!ok(k)) return;
            LocalNet n = net;
            if (n != null) {
                if (n.running()) {
                    call("__brLocal._ready(" + js(n.id) + ")");
                    for (String id : n.peerIds()) call("__brLocal._peer(" + js(id) + ",true," + n.peerCount() + ")");
                }
                return;
            }
            if (tag.mode == LocalBaseTag.Mode.FIXED) begin(tag.pass);
        }

        /** pass: input のとき、入力欄で入れた合言葉で始める (前後の空白は無視。空なら何もしない) */
        @JavascriptInterface
        public boolean start(String k, String pass) {
            if (!ok(k) || tag.mode != LocalBaseTag.Mode.INPUT || pass == null || pass.trim().isEmpty()) return false;
            begin(pass.trim());
            return true;
        }
    }

    /** JavaScript の文字列 ("…") にする */
    static String js(String s) {
        StringBuilder b = new StringBuilder(s.length() + 2).append('"');
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            switch (c) {
                case '"': b.append("\\\""); break;
                case '\\': b.append("\\\\"); break;
                case '\n': b.append("\\n"); break;
                case '\r': b.append("\\r"); break;
                case '<': b.append("\\u003c"); break;
                default:
                    if (c < 0x20 || c == 0x2028 || c == 0x2029) b.append(String.format("\\u%04x", (int) c));
                    else b.append(c);
            }
        }
        return b.append('"').toString();
    }

    /** ソケットを、そのアドレスを持つ Android のネットワーク (Wi‑Fi など) に結び付ける */
    private static final class AndroidBinder implements LocalNet.Binder {
        private final ConnectivityManager cm;

        AndroidBinder(Context c) {
            cm = (ConnectivityManager) c.getSystemService(Context.CONNECTIVITY_SERVICE);
        }

        private Network find(InetAddress local) {
            if (cm == null || local == null) return null;
            try {
                for (Network n : cm.getAllNetworks()) {
                    LinkProperties lp = cm.getLinkProperties(n);
                    if (lp == null) continue;
                    for (LinkAddress la : lp.getLinkAddresses()) {
                        if (local.equals(la.getAddress())) return n;
                    }
                }
            } catch (RuntimeException e) {
                return null;
            }
            // テザリングを出している側のアドレスは、Android の「ネットワーク」には無い。結び付けなくても届く
            return null;
        }

        @Override
        public void bind(Socket s, InetAddress local) {
            Network n = find(local);
            if (n == null) return;
            try {
                n.bindSocket(s);
            } catch (IOException | RuntimeException e) {
                // 結び付けられなくても、そのまま試す
            }
        }

        @Override
        public void bind(DatagramSocket s, InetAddress local) {
            Network n = find(local);
            if (n == null) return;
            try {
                n.bindSocket(s);
            } catch (IOException | RuntimeException e) {
                // 結び付けられなくても、そのまま試す
            }
        }
    }
}
