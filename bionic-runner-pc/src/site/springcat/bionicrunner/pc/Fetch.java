package site.springcat.bionicrunner.pc;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URI;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;

/**
 * 取ってくる処理。取ったものは必ず決めておいた大きさと SHA-256 で照合し、合わないものは消して使わない。
 * 場所は複数書いておけて、順に試す (公式の保管場所へ移ったときのため)。
 */
final class Fetch {

    /** 進み具合の受け取り手。done / total はバイト (total が分からなければ -1) */
    interface Progress {
        void update(long done, long total);

        /** 途中でやめるなら true */
        boolean cancelled();
    }

    private Fetch() {
    }

    /** 取ってくるもの 1 つ */
    static final class Item {
        final String name, file, sha256;
        final long size;
        final String[] urls;

        Item(String name, String file, long size, String sha256, String... urls) {
            this.name = name;
            this.file = file;
            this.size = size;
            this.sha256 = sha256;
            this.urls = urls;
        }
    }

    /**
     * dir/item.file に取ってくる。すでにあり、照合が合えばそのまま使う。照合が合わなければ消して取り直す。
     * 戻り値は出来たファイル
     */
    static File get(Item item, File dir, Progress p) throws IOException {
        dir.mkdirs();
        File out = new File(dir, item.file);
        if (out.isFile() && out.length() == item.size && sha256(out, null).equals(item.sha256)) return out;
        if (out.exists() && !out.delete()) throw new IOException(out + " を消せません");
        IOException last = null;
        for (String url : item.urls) {
            File part = new File(dir, item.file + ".part");
            try {
                download(url, part, item.size, p);
                if (part.length() != item.size) {
                    throw new IOException("大きさが違います (" + part.length() + " バイト。正しくは " + item.size + ")");
                }
                String got = sha256(part, p);
                if (!got.equals(item.sha256)) {
                    throw new IOException("SHA-256 が合いません。壊れているか、別のものです (" + got + ")");
                }
                if (!part.renameTo(out)) throw new IOException(out + " を作れません");
                return out;
            } catch (IOException e) {
                part.delete();
                last = new IOException(item.name + ": " + e.getMessage(), e);
                if (p != null && p.cancelled()) throw new IOException("やめました");
            }
        }
        throw last != null ? last : new IOException(item.name + ": 取ってくる場所がありません");
    }

    private static void download(String url, File part, long size, Progress p) throws IOException {
        HttpURLConnection c = null;
        String u = url;
        // 転送 (リダイレクト) は https のものだけ、何度かまでたどる
        for (int hop = 0; hop < 8; hop++) {
            if (!u.startsWith("https://")) throw new IOException("https でない場所は使いません: " + u);
            c = (HttpURLConnection) URI.create(u).toURL().openConnection();
            c.setInstanceFollowRedirects(false);
            c.setConnectTimeout(30000);
            c.setReadTimeout(60000);
            c.setRequestProperty("User-Agent", "BionicRunnerPC");
            int code = c.getResponseCode();
            if (code >= 300 && code < 400) {
                String loc = c.getHeaderField("Location");
                c.disconnect();
                if (loc == null) throw new IOException("転送先がありません");
                u = URI.create(u).resolve(loc).toString();
                continue;
            }
            if (code != 200) {
                c.disconnect();
                throw new IOException("取れませんでした (HTTP " + code + ")");
            }
            break;
        }
        if (c == null) throw new IOException("転送が多すぎます");
        long done = 0;
        try (InputStream in = c.getInputStream(); OutputStream o = new FileOutputStream(part)) {
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) {
                o.write(buf, 0, n);
                done += n;
                if (done > size) throw new IOException("決めておいた大きさより大きいので、やめました");
                if (p != null) {
                    p.update(done, size);
                    if (p.cancelled()) throw new IOException("やめました");
                }
            }
        } finally {
            c.disconnect();
        }
    }

    static String sha256(File f, Progress p) throws IOException {
        MessageDigest md;
        try {
            md = MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
        try (InputStream in = new FileInputStream(f)) {
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) md.update(buf, 0, n);
        }
        StringBuilder sb = new StringBuilder();
        for (byte b : md.digest()) sb.append(String.format("%02x", b & 0xff));
        return sb.toString();
    }
}
