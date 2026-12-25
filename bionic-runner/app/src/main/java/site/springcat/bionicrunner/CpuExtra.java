package site.springcat.bionicrunner;

import android.content.Context;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Termux が配っていない CPU 用の QEMU (ユーザーモード) を、追加機能から入れる (1.94)。
 * ppc64le・LoongArch64・s390x・SPARC・Alpha・HP PA-RISC・SuperH・MicroBlaze・OpenRISC・Xtensa・Hexagon・
 * ビッグエンディアンの ARM の 18 個。native/build-qemu-extra.sh で自分でビルドしたもの。
 * アプリの中 (assets/cpu-extra.zip) に圧縮して持ち、入れるときに files/cpu-extra/ へ広げる
 * (使わない人の端末の場所をとらないように。インターネットからは取らない)。64bit の ARM の端末用だけ。
 * QEMU 自身が使うライブラリ (glib など) は、同梱の QEMU と同じもの ({@link Emu#libDir}) を使う。
 */
final class CpuExtra {
    static final String ASSET = "cpu-extra.zip";
    /** 名前 (Emu の表のエミュレータの名前と同じ) と、人に見せる名前 */
    static final String[][] TOOLS = {
            {"libqemuppc64le.so", "PowerPC64 (リトルエンディアン)"},
            {"libqemuloongarch64.so", "LoongArch64"},
            {"libqemus390x.so", "IBM s390x"},
            {"libqemusparc.so", "SPARC (32bit)"},
            {"libqemusparc32plus.so", "SPARC (v8plus)"},
            {"libqemusparc64.so", "SPARC64"},
            {"libqemualpha.so", "Alpha"},
            {"libqemuhppa.so", "HP PA-RISC"},
            {"libqemush4.so", "SuperH (SH-4)"},
            {"libqemush4eb.so", "SuperH (SH-4、ビッグエンディアン)"},
            {"libqemumicroblaze.so", "MicroBlaze"},
            {"libqemumicroblazeel.so", "MicroBlaze (リトルエンディアン)"},
            {"libqemuor1k.so", "OpenRISC"},
            {"libqemuxtensa.so", "Xtensa"},
            {"libqemuxtensaeb.so", "Xtensa (ビッグエンディアン)"},
            {"libqemuhexagon.so", "Qualcomm Hexagon"},
            {"libqemuarmeb.so", "32bit の ARM (ビッグエンディアン)"},
            {"libqemuaarch64be.so", "64bit の ARM (ビッグエンディアン)"},
    };

    private CpuExtra() {
    }

    static File dir(Context c) {
        return new File(c.getFilesDir(), "cpu-extra");
    }

    /** 入れ終わった印 (中身はアプリを入れた・新しくした時刻。アプリを新しくしたら入れ直す) */
    private static File mark(Context c) {
        return new File(dir(c), ".installed");
    }

    /** この端末で使えるか (アプリの中に入っているか。64bit の ARM の端末用だけ) */
    static boolean available(Context c) {
        if (!android.os.Build.SUPPORTED_ABIS[0].equals("arm64-v8a")) return false;
        try (InputStream in = c.getAssets().open(ASSET)) {
            return in != null;
        } catch (IOException e) {
            return false;
        }
    }

    private static String appVersion(Context c) {
        try {
            return String.valueOf(c.getPackageManager().getPackageInfo(c.getPackageName(), 0).lastUpdateTime);
        } catch (Exception e) {
            return "?";
        }
    }

    static boolean installed(Context c) {
        return mark(c).isFile();
    }

    /** アプリを新しくしたあとで、入れ直しが要るか */
    static boolean outdated(Context c) {
        if (!installed(c)) return false;
        try {
            String v = new String(java.nio.file.Files.readAllBytes(mark(c).toPath()), "UTF-8").trim();
            return !v.equals(appVersion(c));
        } catch (IOException e) {
            return true;
        }
    }

    /** そのエミュレータの場所 (入っていなければ null) */
    static File tool(Context c, String name) {
        if (name == null || !installed(c)) return null;
        File f = new File(dir(c), name);
        return f.isFile() ? f : null;
    }

    static boolean has(String name) {
        for (String[] t : TOOLS) if (t[0].equals(name)) return true;
        return false;
    }

    /** アプリの中の圧縮したものを広げる。UI スレッド以外で呼ぶ */
    static void install(Context c) throws IOException {
        File d = dir(c);
        remove(c);
        if (!d.mkdirs() && !d.isDirectory()) throw new IOException("フォルダを作れません: " + d);
        byte[] buf = new byte[1 << 16];
        int n = 0;
        try (ZipInputStream z = new ZipInputStream(c.getAssets().open(ASSET))) {
            ZipEntry e;
            while ((e = z.getNextEntry()) != null) {
                String name = e.getName();
                if (e.isDirectory() || !has(name)) continue;
                File out = new File(d, name);
                File tmp = new File(d, name + ".tmp");
                try (OutputStream o = new FileOutputStream(tmp)) {
                    int r;
                    while ((r = z.read(buf)) > 0) o.write(buf, 0, r);
                }
                tmp.setExecutable(true, true);
                tmp.setReadable(true, true);
                if (!tmp.renameTo(out)) throw new IOException("置けません: " + name);
                n++;
            }
        }
        if (n != TOOLS.length) throw new IOException("中身が足りません (" + n + " / " + TOOLS.length + ")");
        Emu.installQemuLibs(c);
        Glibc.writeText(mark(c), appVersion(c));
    }

    static void remove(Context c) {
        File d = dir(c);
        File[] fs = d.listFiles();
        if (fs != null) for (File f : fs) f.delete();
        d.delete();
    }

    /** 全部の大きさ (広げたあと、MB) の目安 */
    static final int MEGABYTES = 55;
}
