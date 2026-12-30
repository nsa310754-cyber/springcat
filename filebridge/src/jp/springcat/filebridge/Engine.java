package jp.springcat.filebridge;

import android.content.Context;
import android.content.SharedPreferences;
import android.net.Uri;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.PowerManager;

import java.util.*;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicInteger;

import jp.springcat.filebridge.core.Core;

/** アプリ全体で1つ。画面回転やActivity再生成をまたいで接続を保持する。 */
class Engine implements Core.Log {
    private static Engine inst;
    static synchronized Engine get(Context c) {
        if (inst == null) inst = new Engine(c.getApplicationContext());
        return inst;
    }

    final Context ctx;
    final Core core;
    final Net net;
    final UsbLink usb;
    final Storage storage;
    final MtpLink mtp;
    final WebShare web;
    final LinkedList<String> logs = new LinkedList<>();
    final ExecutorService sender = Executors.newSingleThreadExecutor();
    final AtomicInteger queued = new AtomicInteger();
    final AtomicInteger generation = new AtomicInteger();

    private Engine(Context ctx) {
        this.ctx = ctx;
        SharedPreferences sp = ctx.getSharedPreferences("fb", 0);
        long id = sp.getLong("id", 0);
        if (id == 0) { id = new Random().nextLong() & Long.MAX_VALUE; sp.edit().putLong("id", id).apply(); }
        storage = new Storage(ctx);
        core = new Core(id, Build.MODEL, storage, this);
        net = new Net(this);
        usb = new UsbLink(this);
        mtp = new MtpLink(this);
        web = new WebShare(this);
        try {
            WifiManager wm = (WifiManager) ctx.getSystemService(Context.WIFI_SERVICE);
            WifiManager.MulticastLock ml = wm.createMulticastLock("fb");
            ml.setReferenceCounted(false); ml.acquire();
            WifiManager.WifiLock wl = wm.createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "fb");
            wl.setReferenceCounted(false); wl.acquire();
            PowerManager pm = (PowerManager) ctx.getSystemService(Context.POWER_SERVICE);
            PowerManager.WakeLock k = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "fb:transfer");
            k.setReferenceCounted(false); k.acquire();
        } catch (Throwable ignore) {}
        net.start();
        usb.start();
        web.start();
        log("起動: " + Build.MODEL);
    }

    @Override public void log(String s) {
        String t = new java.text.SimpleDateFormat("HH:mm:ss", Locale.JAPAN).format(new Date());
        synchronized (logs) { logs.addFirst(t + "  " + s); while (logs.size() > 120) logs.removeLast(); }
    }

    String logText() {
        StringBuilder sb = new StringBuilder();
        synchronized (logs) { for (String s : logs) sb.append(s).append('\n'); }
        return sb.toString();
    }

    void sendUris(List<Uri> uris) {
        final int gen = generation.get();
        for (final Uri u : uris) {
            queued.incrementAndGet();
            sender.execute(new Runnable() { public void run() {
                try { if (generation.get() == gen) sendOne(u); }
                finally { queued.decrementAndGet(); }
            }});
        }
    }

    private void sendOne(Uri u) {
        String[] nsm = Storage.nameSizeMime(ctx, u);
        try {
            Storage.UriSource src = Storage.UriSource.open(ctx, u, Long.parseLong(nsm[1]));
            core.sendFile(src, nsm[0], src.size, nsm[2]);
        } catch (Throwable ex) {
            log("送信できません: " + nsm[0] + " (" + ex.getMessage() + ")");
        }
    }

    /** 相手側でもFileBridgeが動いているか(どれかの経路でつながっているか) */
    boolean peerHasApp() {
        for (jp.springcat.filebridge.core.Channel c : core.channels) if (c.isReady()) return true;
        return false;
    }

    void cancelAll() {
        generation.incrementAndGet();
        core.cancel();
    }

    static void thread(String n, Runnable r) { Thread t = new Thread(r, n); t.setDaemon(true); t.start(); }
    static void sleep(long ms) { try { Thread.sleep(ms); } catch (InterruptedException ignore) {} }
}
