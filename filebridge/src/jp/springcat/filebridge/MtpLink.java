package jp.springcat.filebridge;

import android.content.Context;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbInterface;
import android.hardware.usb.UsbManager;
import android.mtp.MtpConstants;
import android.mtp.MtpDevice;
import android.mtp.MtpDeviceInfo;
import android.mtp.MtpObjectInfo;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.system.Os;

import java.io.*;
import java.util.*;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

import jp.springcat.filebridge.core.Core;

/**
 * 相手にアプリが無いときのUSB経路。相手のUSB設定を「ファイル転送(MTP)」にしてもらい、
 * こちら(USBホスト側)から相手のストレージへ直接書き込む/読み込む。
 */
class MtpLink {
    static final int ROOT = 0xFFFFFFFF;
    final Engine e;
    final ExecutorService worker = Executors.newSingleThreadExecutor();
    volatile MtpDevice dev;
    volatile UsbDeviceConnection conn;
    volatile String devName, label;
    // 進捗表示用
    volatile boolean busy;
    volatile String jobText = "";
    volatile long jobTotal, jobStart;
    volatile ParcelFileDescriptor jobFd;   // 取り込み中の書き込み先(サイズ監視用)
    volatile int queued;

    MtpLink(Engine e) { this.e = e; }

    static boolean hasMtp(UsbDevice d) {
        for (int i = 0; i < d.getInterfaceCount(); i++) {
            UsbInterface f = d.getInterface(i);
            String n = f.getName();
            if (f.getInterfaceClass() == 6 || (n != null && n.toUpperCase(Locale.US).contains("MTP"))) return true;
        }
        return false;
    }

    boolean isOpen() { return dev != null; }
    boolean isOpen(String name) { return dev != null && name.equals(devName); }

    synchronized boolean open(UsbManager um, UsbDevice d) {
        if (dev != null) return true;
        UsbDeviceConnection c = um.openDevice(d);
        if (c == null) return false;
        MtpDevice m = new MtpDevice(d);
        if (!m.open(c)) { c.close(); e.log("USB(ファイル転送): 開けません。相手のUSB設定を確認してください"); return false; }
        MtpDeviceInfo info = m.getDeviceInfo();
        conn = c; dev = m; devName = d.getDeviceName();
        label = info != null ? info.getModel() : d.getDeviceName();
        e.log("USB(ファイル転送): " + label + " のストレージに接続");
        return true;
    }

    synchronized void close() {
        MtpDevice m = dev;
        dev = null;
        if (m != null) { try { m.close(); } catch (Throwable ignore) {} e.log("USB(ファイル転送): 切断"); }
        UsbDeviceConnection c = conn; conn = null;
        if (c != null) try { c.close(); } catch (Throwable ignore) {}
    }

    void closeIf(String name) { if (name.equals(devName)) close(); }

    // ------------------------------------------------------------ browse

    static class Entry {
        final int handle, storage; final String name; final boolean dir; final long size;
        Entry(int h, int s, String n, boolean d, long z) { handle = h; storage = s; name = n; dir = d; size = z; }
    }

    /** parent==ROOT でストレージのトップ。storage==0 ならストレージ一覧 */
    List<Entry> list(int storage, int parent) throws IOException {
        MtpDevice m = need();
        List<Entry> out = new ArrayList<>();
        if (storage == 0) {
            int[] ids = m.getStorageIds();
            if (ids != null) for (int id : ids) {
                android.mtp.MtpStorageInfo si = m.getStorageInfo(id);
                out.add(new Entry(ROOT, id, si != null && si.getDescription() != null ? si.getDescription() : "ストレージ " + id, true, 0));
            }
            return out;
        }
        int[] hs = m.getObjectHandles(storage, 0, parent);
        if (hs == null) throw new IOException("一覧を取得できません");
        for (int h : hs) {
            MtpObjectInfo oi = m.getObjectInfo(h);
            if (oi == null) continue;
            boolean dir = oi.getFormat() == MtpConstants.FORMAT_ASSOCIATION;
            out.add(new Entry(h, storage, oi.getName(), dir, oi.getCompressedSizeLong()));
        }
        Collections.sort(out, new Comparator<Entry>() { public int compare(Entry a, Entry b) {
            if (a.dir != b.dir) return a.dir ? -1 : 1;
            return a.name.compareToIgnoreCase(b.name);
        }});
        return out;
    }

    private MtpDevice need() throws IOException {
        MtpDevice m = dev;
        if (m == null) throw new IOException("USB(ファイル転送)が接続されていません");
        return m;
    }

    // ------------------------------------------------------------ send / import

    void sendUris(final List<Uri> uris) {
        for (final Uri u : uris) {
            queued++;
            worker.execute(new Runnable() { public void run() {
                try { sendOne(u); } finally { queued--; }
            }});
        }
    }

    private void sendOne(Uri u) {
        Context ctx = e.ctx;
        String[] nsm = Storage.nameSizeMime(ctx, u);
        String name = nsm[0];
        long size = Long.parseLong(nsm[1]);
        File tmp = null;
        ParcelFileDescriptor pfd = null;
        try {
            MtpDevice m = need();
            if (size < 0) { // サイズ不明ならキャッシュにコピーしてから
                tmp = File.createTempFile("mtp", ".bin", ctx.getCacheDir());
                InputStream is = ctx.getContentResolver().openInputStream(u);
                OutputStream os = new FileOutputStream(tmp);
                byte[] b = new byte[1 << 16]; int n;
                try { while ((n = is.read(b)) > 0) os.write(b, 0, n); } finally { is.close(); os.close(); }
                size = tmp.length();
                pfd = ParcelFileDescriptor.open(tmp, ParcelFileDescriptor.MODE_READ_ONLY);
            } else {
                pfd = ctx.getContentResolver().openFileDescriptor(u, "r");
            }
            int[] ids = m.getStorageIds();
            if (ids == null || ids.length == 0) throw new IOException("相手のストレージが見えません(相手の画面ロックを解除してください)");
            int sid = ids[0];
            int parent = findFolder(m, sid, "Download");
            MtpObjectInfo info = new MtpObjectInfo.Builder()
                    .setStorageId(sid).setParent(parent).setFormat(MtpConstants.FORMAT_UNDEFINED)
                    .setName(name).setCompressedSize(size).build();
            begin("USBで送信中: " + name, size, null);
            MtpObjectInfo created = m.sendObjectInfo(info);
            if (created == null) throw new IOException("相手が受け付けませんでした(空き容量・同名ファイルを確認)");
            if (!m.sendObject(created.getObjectHandle(), size, pfd)) throw new IOException("送信に失敗しました");
            e.log("USB送信完了: " + name + " → 相手の " + (parent == ROOT ? "内部ストレージ直下" : "Download") + " (" + Core.speed(size, System.currentTimeMillis() - jobStart) + ")");
        } catch (Throwable ex) {
            e.log("USB送信失敗: " + name + " (" + ex.getMessage() + ")");
        } finally {
            end();
            if (pfd != null) try { pfd.close(); } catch (IOException ignore) {}
            if (tmp != null) tmp.delete();
        }
    }

    private static int findFolder(MtpDevice m, int sid, String name) {
        int[] hs = m.getObjectHandles(sid, 0, ROOT);
        if (hs != null) for (int h : hs) {
            MtpObjectInfo oi = m.getObjectInfo(h);
            if (oi != null && oi.getFormat() == MtpConstants.FORMAT_ASSOCIATION && name.equalsIgnoreCase(oi.getName())) return h;
        }
        return ROOT;
    }

    void importEntry(final Entry en) {
        queued++;
        worker.execute(new Runnable() { public void run() {
            Core.Sink sink = null;
            try {
                MtpDevice m = need();
                sink = e.storage.create(en.name, en.size, "");
                ParcelFileDescriptor fd = ((Storage.FdSink) sink).fd();
                begin("USBで取り込み中: " + en.name, en.size, fd);
                if (!m.importFile(en.handle, fd)) throw new IOException("読み込みに失敗しました");
                String where = sink.finish();
                sink = null;
                e.log("USB取り込み完了: " + en.name + " → " + where + " (" + Core.speed(en.size, System.currentTimeMillis() - jobStart) + ")");
            } catch (Throwable ex) {
                e.log("USB取り込み失敗: " + en.name + " (" + ex.getMessage() + ")");
                if (sink != null) sink.abort();
            } finally { end(); queued--; }
        }});
    }

    private void begin(String text, long total, ParcelFileDescriptor fd) {
        jobText = text; jobTotal = total; jobFd = fd; jobStart = System.currentTimeMillis(); busy = true;
    }
    private void end() { busy = false; jobFd = null; }

    /** 取り込み中なら書けたバイト数、送信中(進捗不明)なら -1 */
    long jobDone() {
        ParcelFileDescriptor fd = jobFd;
        if (fd == null) return -1;
        try { return Os.fstat(fd.getFileDescriptor()).st_size; } catch (Throwable t) { return -1; }
    }
}
