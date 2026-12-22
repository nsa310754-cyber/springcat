package jp.springcat.filebridge;

import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.hardware.usb.*;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;

import java.io.*;
import java.util.*;

import jp.springcat.filebridge.core.Channel;

/**
 * USBケーブル直結 (Android Open Accessory)。
 * ホスト側(OTGで相手を繋いだ側)が相手をアクセサリモードに切り替え、バルク転送で通信する。
 * アクセサリ側は相手から開かれた UsbAccessory を読み書きする。
 */
class UsbLink {
    static final String ACTION_PERM = "jp.springcat.filebridge.USB_PERMISSION";
    static final String MANUFACTURER = "springcat", MODEL = "FileBridge";
    static final int GOOGLE = 0x18D1;
    static final int PKT = 16384;

    final Engine e;
    final UsbManager um;
    final Handler main = new Handler(Looper.getMainLooper());
    final Set<String> switched = Collections.synchronizedSet(new HashSet<String>());
    final Set<String> asked = Collections.synchronizedSet(new HashSet<String>());
    volatile Channel hostCh, accCh;
    volatile String hostDevName;
    volatile boolean forceAoa;

    UsbLink(Engine e) {
        this.e = e;
        um = (UsbManager) e.ctx.getSystemService(Context.USB_SERVICE);
    }

    void start() {
        IntentFilter f = new IntentFilter();
        f.addAction(ACTION_PERM);
        f.addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED);
        f.addAction(UsbManager.ACTION_USB_DEVICE_DETACHED);
        f.addAction(UsbManager.ACTION_USB_ACCESSORY_DETACHED);
        BroadcastReceiver r = new BroadcastReceiver() {
            @Override public void onReceive(Context c, Intent i) {
                String a = i.getAction();
                if (UsbManager.ACTION_USB_DEVICE_DETACHED.equals(a)) {
                    UsbDevice d = i.getParcelableExtra(UsbManager.EXTRA_DEVICE);
                    if (d != null) { switched.remove(d.getDeviceName()); asked.remove(d.getDeviceName()); e.mtp.closeIf(d.getDeviceName()); }
                    Channel h = hostCh;
                    if (h != null && d != null && d.getDeviceName().equals(hostDevName)) { h.close(); hostCh = null; }
                    return;
                }
                if (UsbManager.ACTION_USB_ACCESSORY_DETACHED.equals(a)) {
                    Channel ac = accCh; if (ac != null) { ac.close(); accCh = null; }
                    asked.clear();
                    return;
                }
                scan();
            }
        };
        if (Build.VERSION.SDK_INT >= 33) e.ctx.registerReceiver(r, f, Context.RECEIVER_EXPORTED);
        else e.ctx.registerReceiver(r, f);
    }

    private PendingIntent permIntent() {
        Intent i = new Intent(ACTION_PERM).setPackage(e.ctx.getPackageName());
        int fl = PendingIntent.FLAG_UPDATE_CURRENT;
        if (Build.VERSION.SDK_INT >= 31) fl |= PendingIntent.FLAG_MUTABLE;
        return PendingIntent.getBroadcast(e.ctx, 0, i, fl);
    }

    void scanFromBackground() { main.post(new Runnable() { public void run() { scan(); } }); }

    void rescan() {
        Channel h = hostCh, a = accCh;
        if (h != null) h.close();
        if (a != null) a.close();
        hostCh = null; accCh = null;
        switched.clear(); asked.clear();
        scan();
    }

    /** 相手にもアプリがあるのにファイル転送モードでつながったとき、アプリ同士の接続に切り替える */
    void useAppLink() {
        forceAoa = true;
        e.mtp.close();
        rescan();
    }

    /** UIスレッドで呼ぶ */
    void scan() {
        if (um == null) return;
        // --- アクセサリ側 (相手がホスト)
        UsbAccessory[] accs = um.getAccessoryList();
        if (accs != null) for (UsbAccessory a : accs) {
            if (!MODEL.equals(a.getModel())) continue;
            Channel c = accCh;
            if (c != null && c.alive) continue;
            if (um.hasPermission(a)) openAccessory(a);
            else if (asked.add("acc")) um.requestPermission(a, permIntent());
        }
        // --- ホスト側 (自分がOTGで相手をつないでいる)
        for (UsbDevice d : um.getDeviceList().values()) {
            String key = d.getDeviceName();
            if (isAoa(d)) {
                Channel c = hostCh;
                if (c != null && c.alive) continue;
                if (um.hasPermission(d)) openHost(d);
                else if (asked.add(key)) um.requestPermission(d, permIntent());
            } else if (maybePhone(d)) {
                // 相手にアプリが無い(どの経路でもFileBridgeが応答しない)ときは、ファイル転送(MTP)で直接読み書き
                boolean useMtp = !forceAoa && MtpLink.hasMtp(d) && !e.peerHasApp();
                if (useMtp) {
                    if (e.mtp.isOpen(key)) continue;
                    if (um.hasPermission(d)) e.mtp.open(um, d);
                    else if (asked.add(key)) um.requestPermission(d, permIntent());
                } else if (!switched.contains(key)) {
                    if (e.mtp.isOpen(key)) { if (e.mtp.busy || e.mtp.queued > 0) continue; e.mtp.close(); }
                    if (um.hasPermission(d)) switchToAccessory(d);
                    else if (asked.add(key)) um.requestPermission(d, permIntent());
                }
            }
        }
    }

    static boolean isAoa(UsbDevice d) {
        int p = d.getProductId();
        return d.getVendorId() == GOOGLE && p >= 0x2D00 && p <= 0x2D05;
    }

    /** キーボード・ハブ・USBメモリ等は対象外 */
    static boolean maybePhone(UsbDevice d) {
        for (int i = 0; i < d.getInterfaceCount(); i++) {
            int c = d.getInterface(i).getInterfaceClass();
            if (c != 1 && c != 3 && c != 8 && c != 9 && c != 14) return true;
        }
        return false;
    }

    private void switchToAccessory(final UsbDevice d) {
        switched.add(d.getDeviceName());
        Engine.thread("fb-aoa", new Runnable() { public void run() {
            UsbDeviceConnection c = um.openDevice(d);
            if (c == null) return;
            try {
                byte[] b = new byte[2];
                int r = c.controlTransfer(0xC0, 51, 0, 0, b, 2, 1000);
                int proto = (b[0] & 0xff) | ((b[1] & 0xff) << 8);
                if (r != 2 || proto < 1) { e.log("USB: " + name(d) + " はアクセサリモード非対応"); return; }
                str(c, 0, MANUFACTURER);
                str(c, 1, MODEL);
                str(c, 2, "FileBridge file transfer");
                str(c, 3, "1.0");
                str(c, 4, "https://github.com/nsa310754-cyber/springcat");
                str(c, 5, "fb" + (e.core.myId & 0xffff));
                c.controlTransfer(0x40, 53, 0, 0, null, 0, 1000);
                e.log("USB: 相手(" + name(d) + ")をアクセサリモードに切替中…");
            } finally {
                c.close();
            }
        }});
    }

    private static void str(UsbDeviceConnection c, int idx, String s) {
        byte[] b;
        try { b = (s + "\0").getBytes("UTF-8"); } catch (UnsupportedEncodingException ex) { b = s.getBytes(); }
        c.controlTransfer(0x40, 52, 0, idx, b, b.length, 1000);
    }

    private static String name(UsbDevice d) {
        String n = Build.VERSION.SDK_INT >= 21 ? d.getProductName() : null;
        return n != null ? n : String.format(Locale.US, "%04x:%04x", d.getVendorId(), d.getProductId());
    }

    private void openHost(UsbDevice d) {
        final UsbDeviceConnection c = um.openDevice(d);
        if (c == null) { e.log("USB: デバイスを開けません"); return; }
        final UsbInterface itf = d.getInterface(0);
        UsbEndpoint in = null, out = null;
        for (int i = 0; i < itf.getEndpointCount(); i++) {
            UsbEndpoint ep = itf.getEndpoint(i);
            if (ep.getType() != UsbConstants.USB_ENDPOINT_XFER_BULK) continue;
            if (ep.getDirection() == UsbConstants.USB_DIR_IN) in = ep; else out = ep;
        }
        if (in == null || out == null || !c.claimInterface(itf, true)) {
            c.close(); e.log("USB: エンドポイントを取得できません"); return;
        }
        final UsbEndpoint epIn = in, epOut = out;
        InputStream is = new PacketInputStream(new PacketInputStream.Src() {
            public int read(byte[] b) { return c.bulkTransfer(epIn, b, b.length, 0); }
        });
        OutputStream os = new OutputStream() {
            public void write(int b) throws IOException { write(new byte[]{(byte) b}, 0, 1); }
            public void write(byte[] b, int off, int len) throws IOException {
                while (len > 0) {
                    int n = Math.min(len, PKT);
                    int r = c.bulkTransfer(epOut, b, off, n, 0);
                    if (r < 0) throw new IOException("USB送信エラー");
                    off += r; len -= r;
                }
            }
        };
        Closeable cl = new Closeable() { public void close() { try { c.releaseInterface(itf); } catch (Throwable ignore) {} c.close(); } };
        hostDevName = d.getDeviceName();
        Channel ch = new Channel("usb", "USBケーブル(ホスト)", "usb", null, true, is, os, cl);
        hostCh = ch;
        e.core.addChannel(ch);
        e.log("USB: 接続を開きました。相手側で「FileBridge を開く」を許可してください");
    }

    private void openAccessory(UsbAccessory a) {
        final ParcelFileDescriptor pfd = um.openAccessory(a);
        if (pfd == null) { e.log("USB: アクセサリを開けません"); return; }
        final FileInputStream fis = new FileInputStream(pfd.getFileDescriptor());
        FileOutputStream fos = new FileOutputStream(pfd.getFileDescriptor());
        InputStream is = new PacketInputStream(new PacketInputStream.Src() {
            public int read(byte[] b) throws IOException { return fis.read(b, 0, b.length); }
        });
        Channel ch = new Channel("usb", "USBケーブル(アクセサリ)", "usb", null, false, is, fos, pfd);
        accCh = ch;
        e.core.addChannel(ch);
    }

    /** USBは1回の読み取りを16KB単位で行う必要があるため、その分をバッファする */
    static class PacketInputStream extends InputStream {
        interface Src { int read(byte[] b) throws IOException; }
        final Src src; final byte[] buf = new byte[PKT]; int pos, lim;
        PacketInputStream(Src s) { src = s; }
        private boolean fill() throws IOException {
            while (pos >= lim) {
                int n = src.read(buf);
                if (n < 0) return false;
                pos = 0; lim = n;
            }
            return true;
        }
        @Override public int read() throws IOException { return fill() ? buf[pos++] & 0xff : -1; }
        @Override public int read(byte[] b, int o, int l) throws IOException {
            if (l == 0) return 0;
            if (!fill()) return -1;
            int n = Math.min(l, lim - pos);
            System.arraycopy(buf, pos, b, o, n);
            pos += n;
            return n;
        }
    }
}
