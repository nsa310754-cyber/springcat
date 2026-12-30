package jp.springcat.filebridge;

import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.media.MediaScannerConnection;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.os.ParcelFileDescriptor;
import android.provider.MediaStore;
import android.provider.OpenableColumns;

import java.io.*;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;

import jp.springcat.filebridge.core.Core;

/** 受信ファイルは「ダウンロード/FileBridge」へチャンク単位で直接書く(全体をメモリに載せない) */
class Storage implements Core.Storage {
    static final String DIR = "FileBridge";

    /** MTP取り込み用: 書き込み先のファイル記述子 */
    interface FdSink { ParcelFileDescriptor fd(); }
    final Context ctx;
    Storage(Context ctx) { this.ctx = ctx; }

    @Override
    public Core.Sink create(String name, long size, String mime) throws IOException {
        name = name.replaceAll("[\\\\/:*?\"<>|\\x00-\\x1f]", "_").trim();
        if (name.isEmpty() || name.equals(".") || name.equals("..")) name = "file";
        if (mime == null || mime.isEmpty()) mime = "application/octet-stream";
        if (Build.VERSION.SDK_INT >= 29) return new MediaSink(ctx.getContentResolver(), name, mime);
        return new FileSink(ctx, name);
    }

    static void pwrite(FileChannel fc, long pos, byte[] b, int off, int len) throws IOException {
        ByteBuffer bb = ByteBuffer.wrap(b, off, len);
        while (bb.hasRemaining()) fc.write(bb, pos + (bb.position() - off));
    }

    static class MediaSink implements Core.Sink, FdSink {
        final ContentResolver cr; final Uri uri; final ParcelFileDescriptor pfd; final FileChannel fc;
        MediaSink(ContentResolver cr, String name, String mime) throws IOException {
            this.cr = cr;
            ContentValues v = new ContentValues();
            v.put(MediaStore.MediaColumns.DISPLAY_NAME, name);
            v.put(MediaStore.MediaColumns.MIME_TYPE, mime);
            v.put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS + "/" + DIR);
            v.put(MediaStore.MediaColumns.IS_PENDING, 1);
            Uri u = cr.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, v);
            if (u == null) throw new IOException("保存先を作れません");
            uri = u;
            pfd = cr.openFileDescriptor(u, "rw");
            if (pfd == null) throw new IOException("保存先を開けません");
            fc = new FileOutputStream(pfd.getFileDescriptor()).getChannel();
        }
        public ParcelFileDescriptor fd() { return pfd; }
        public void write(long pos, byte[] b, int off, int len) throws IOException { pwrite(fc, pos, b, off, len); }
        public String finish() throws IOException {
            fc.close(); pfd.close();
            ContentValues v = new ContentValues();
            v.put(MediaStore.MediaColumns.IS_PENDING, 0);
            cr.update(uri, v, null, null);
            String shown = null;
            Cursor c = cr.query(uri, new String[]{MediaStore.MediaColumns.DISPLAY_NAME}, null, null, null);
            if (c != null) { if (c.moveToFirst()) shown = c.getString(0); c.close(); }
            return "Download/" + DIR + "/" + (shown != null ? shown : "");
        }
        public void abort() {
            try { fc.close(); pfd.close(); } catch (IOException ignore) {}
            try { cr.delete(uri, null, null); } catch (Throwable ignore) {}
        }
    }

    static class FileSink implements Core.Sink, FdSink {
        final Context ctx; final File f; final RandomAccessFile raf; final FileChannel fc;
        FileSink(Context ctx, String name) throws IOException {
            this.ctx = ctx;
            File dir = new File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS), DIR);
            if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("フォルダを作れません(ストレージ権限を確認)");
            File t = new File(dir, name);
            int dot = name.lastIndexOf('.');
            String base = dot > 0 ? name.substring(0, dot) : name, ext = dot > 0 ? name.substring(dot) : "";
            for (int i = 1; t.exists(); i++) t = new File(dir, base + " (" + i + ")" + ext);
            f = t;
            raf = new RandomAccessFile(f, "rw");
            fc = raf.getChannel();
        }
        ParcelFileDescriptor dup;
        public ParcelFileDescriptor fd() {
            try { if (dup == null) dup = ParcelFileDescriptor.dup(raf.getFD()); } catch (IOException ex) { throw new RuntimeException(ex); }
            return dup;
        }
        public void write(long pos, byte[] b, int off, int len) throws IOException { pwrite(fc, pos, b, off, len); }
        public String finish() throws IOException {
            if (dup != null) dup.close();
            fc.close(); raf.close();
            MediaScannerConnection.scanFile(ctx, new String[]{f.getAbsolutePath()}, null, null);
            return f.getAbsolutePath();
        }
        public void abort() {
            try { fc.close(); raf.close(); } catch (IOException ignore) {}
            f.delete();
        }
    }

    /** 送信元。普通のファイルなら位置指定で並列に読む。パイプ等なら一旦キャッシュへコピー。 */
    static class UriSource implements Core.Source {
        final FileChannel fc; final Closeable owner; final File tmp; final long size;
        UriSource(FileChannel fc, Closeable owner, File tmp, long size) { this.fc = fc; this.owner = owner; this.tmp = tmp; this.size = size; }

        static UriSource open(Context ctx, Uri u, long knownSize) throws IOException {
            ContentResolver cr = ctx.getContentResolver();
            ParcelFileDescriptor pfd = cr.openFileDescriptor(u, "r");
            if (pfd != null) {
                FileChannel fc = new FileInputStream(pfd.getFileDescriptor()).getChannel();
                try {
                    long sz = fc.size();
                    fc.read(ByteBuffer.allocate(1), 0);
                    if (sz > 0 || knownSize == 0) return new UriSource(fc, pfd, null, sz);
                } catch (IOException ignore) {}
                try { fc.close(); pfd.close(); } catch (IOException ignore) {}
            }
            File tmp = File.createTempFile("send", ".bin", ctx.getCacheDir());
            InputStream is = cr.openInputStream(u);
            if (is == null) throw new IOException("ファイルを開けません");
            OutputStream os = new FileOutputStream(tmp);
            byte[] b = new byte[1 << 16]; int n;
            try { while ((n = is.read(b)) > 0) os.write(b, 0, n); } finally { is.close(); os.close(); }
            RandomAccessFile raf = new RandomAccessFile(tmp, "r");
            return new UriSource(raf.getChannel(), raf, tmp, tmp.length());
        }

        public void read(long pos, byte[] b, int off, int len) throws IOException {
            ByteBuffer bb = ByteBuffer.wrap(b, off, len);
            while (bb.hasRemaining()) {
                if (fc.read(bb, pos + (bb.position() - off)) < 0) throw new EOFException("ファイルが途中で終わりました");
            }
        }

        public void close() throws IOException {
            try { fc.close(); owner.close(); } finally { if (tmp != null) tmp.delete(); }
        }
    }

    static String[] nameSizeMime(Context ctx, Uri u) {
        String name = null; long size = -1;
        try {
            Cursor c = ctx.getContentResolver().query(u, new String[]{OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE}, null, null, null);
            if (c != null) {
                if (c.moveToFirst()) { name = c.getString(0); if (!c.isNull(1)) size = c.getLong(1); }
                c.close();
            }
        } catch (Throwable ignore) {}
        if (name == null) { name = u.getLastPathSegment(); if (name == null) name = "file"; }
        String mime = ctx.getContentResolver().getType(u);
        return new String[]{name, String.valueOf(size), mime == null ? "" : mime};
    }
}
