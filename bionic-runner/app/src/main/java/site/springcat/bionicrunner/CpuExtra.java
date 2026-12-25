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
 * QEMU を、追加機能から入れたときだけ使えるようにする (1.94 で Termux に無い CPU、1.95 から全部)。
 * QEMU の本体はアプリの中 (assets の zip。native/pack-qemu.sh) に圧縮して持ち、入れるときに
 * files/qemu-bin/<パック>/ へ広げる (使わない人の端末の場所をとらないように。インターネットからは取らない)。
 * 64bit の ARM の端末用だけ。QEMU 自身が使うライブラリ (glib など) は {@link Emu#libDir} のもの。
 * files の中のプログラムは、Android 10 からはそのままは実行できないので、Android のローダ
 * ({@link CpuPacks#runPrefix}) に読み込ませて動かす。
 */
final class CpuExtra {

    static final class Pack {
        final String id, asset, title, note;
        /** {名前 (lib/ の中と同じ), 人に見せる名前} */
        final String[][] tools;
        final int megabytes;

        Pack(String id, String asset, String title, String note, int megabytes, String[][] tools) {
            this.id = id;
            this.asset = asset;
            this.title = title;
            this.note = note;
            this.megabytes = megabytes;
            this.tools = tools;
        }
    }

    static final Pack USER = new Pack("user", "qemu-user.zip", "よく使う CPU (QEMU)",
            "Termux が Android 用にビルドしている QEMU と、自分でビルドした MIPS 用。"
                    + "PC 用の 64bit (x86_64) は、Linux の追加機能の「x86_64 の Linux 環境」でも使います。", 36,
            new String[][]{
                    {"libqemuarm.so", "32bit の ARM"},
                    {"libqemux8664.so", "PC 用の 64bit (x86_64)"},
                    {"libqemui386.so", "PC 用の 32bit (x86)"},
                    {"libqemuriscv64.so", "RISC-V (64bit)"},
                    {"libqemuriscv32.so", "RISC-V (32bit)"},
                    {"libqemuppc.so", "PowerPC (32bit。昔の Mac の CPU)"},
                    {"libqemuppc64.so", "PowerPC64"},
                    {"libqemum68k.so", "m68k (さらに昔の Mac の CPU)"},
                    {"libqemumips.so", "MIPS"},
                    {"libqemumipsel.so", "MIPS (リトルエンディアン)"},
                    {"libqemumips64.so", "MIPS64"},
                    {"libqemumips64el.so", "MIPS64 (リトルエンディアン)"},
                    {"libqemumipsn32.so", "MIPS (n32)"},
                    {"libqemumipsn32el.so", "MIPS (n32、リトルエンディアン)"},
            });
    static final Pack EXTRA = new Pack("extra", "cpu-extra.zip", "Termux に無い CPU (18 種類)",
            "QEMU 11.1.4 を自分でビルドしたもの (native/build-qemu-extra.sh)。", 55,
            new String[][]{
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
            });
    static final Pack VM = new Pack("vm", "qemu-vm.zip", "仮想マシンのエンジン (QEMU)",
            "PC 全体を真似る QEMU (qemu-system)。「仮想マシン」の Alpine Linux・Windows で使います。", 57,
            new String[][]{
                    {"libqemusys.so", "64bit の ARM の PC"},
                    {"libqemusysx86.so", "PC (x86_64)"},
            });
    static final Pack[] ALL = {USER, EXTRA, VM};

    private CpuExtra() {
    }

    static File dir(Context c, Pack p) {
        return new File(new File(c.getFilesDir(), "qemu-bin"), p.id);
    }

    /** 入れ終わった印 (中身はアプリを入れた・新しくした時刻。アプリを新しくしたら入れ直す) */
    private static File mark(Context c, Pack p) {
        return new File(dir(c, p), ".installed");
    }

    /** この端末で使えるか (アプリの中に入っているか。64bit の ARM の端末用だけ) */
    static boolean available(Context c, Pack p) {
        if (!android.os.Build.SUPPORTED_ABIS[0].equals("arm64-v8a")) return false;
        try (InputStream in = c.getAssets().open(p.asset)) {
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

    static boolean installed(Context c, Pack p) {
        return mark(c, p).isFile();
    }

    /** アプリを新しくしたあとで、入れ直しが要るか */
    static boolean outdated(Context c, Pack p) {
        if (!installed(c, p)) return false;
        try {
            String v = new String(java.nio.file.Files.readAllBytes(mark(c, p).toPath()), "UTF-8").trim();
            return !v.equals(appVersion(c));
        } catch (IOException e) {
            return true;
        }
    }

    /** その名前のエミュレータが入っているパック (どれにも無い名前なら null) */
    static Pack packOf(String name) {
        for (Pack p : ALL) for (String[] t : p.tools) if (t[0].equals(name)) return p;
        return null;
    }

    static boolean has(String name) {
        return name != null && packOf(name) == EXTRA;
    }

    /** そのエミュレータの場所 (入っていなければ null) */
    static File tool(Context c, String name) {
        Pack p = name == null ? null : packOf(name);
        if (p == null || !installed(c, p)) return null;
        File f = new File(dir(c, p), name);
        return f.isFile() ? f : null;
    }

    /** 動かすときに前に付けるもの (Android 10 からは Android のローダ。無ければ空) を含めた、コマンドの頭 */
    static java.util.List<String> command(File tool) {
        java.util.List<String> a = new java.util.ArrayList<>();
        String pre = CpuPacks.runPrefix();
        if (!pre.isEmpty() && !tool.getAbsolutePath().startsWith("/data/app")) a.add(pre);
        a.add(tool.getAbsolutePath());
        return a;
    }

    /** アプリの中の圧縮したものを広げる。UI スレッド以外で呼ぶ */
    static void install(Context c, Pack p) throws IOException {
        File d = dir(c, p);
        remove(c, p);
        if (!d.mkdirs() && !d.isDirectory()) throw new IOException("フォルダを作れません: " + d);
        byte[] buf = new byte[1 << 16];
        int n = 0;
        try (ZipInputStream z = new ZipInputStream(c.getAssets().open(p.asset))) {
            ZipEntry e;
            while ((e = z.getNextEntry()) != null) {
                String name = e.getName();
                if (e.isDirectory() || packOf(name) != p) continue;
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
        if (n != p.tools.length) throw new IOException("中身が足りません (" + n + " / " + p.tools.length + ")");
        Emu.installQemuLibs(c);
        Glibc.writeText(mark(c, p), appVersion(c));
    }

    static void remove(Context c, Pack p) {
        File d = dir(c, p);
        File[] fs = d.listFiles();
        if (fs != null) for (File f : fs) f.delete();
        d.delete();
    }

    /** 1.94 で files/cpu-extra に広げたもの (場所を変えたので消す) */
    static void cleanOld(Context c) {
        File d = new File(c.getFilesDir(), "cpu-extra");
        File[] fs = d.listFiles();
        if (fs == null) return;
        for (File f : fs) f.delete();
        d.delete();
    }
}
