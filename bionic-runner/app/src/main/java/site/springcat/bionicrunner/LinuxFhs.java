package site.springcat.bionicrunner;

import android.content.Context;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashSet;
import java.util.Set;

/**
 * 追加機能「Linux のフォルダ一式」: Linux のパソコンと同じ一番上のフォルダ (/usr・/home・/var・/tmp・/etc など) と、
 * その中の基本のファイル (/etc/os-release・/etc/passwd・/etc/resolv.conf・/usr/bin のコマンドなど) を一斉に用意する。
 *
 * 中身は files/fhs に作り、補助ライブラリ libbrpath.so (native/brpath.c) が「重ね合わせ」で見せる:
 * Android に本物があるもの (/etc/hosts・/bin/sh など) は本物を、無いもの (/usr/bin/env・/bin/bash・/tmp など) は
 * files/fhs の中のものを使う。コマンドプロンプトで動かす Android 用 (bionic)・glibc 用・Box64・QEMU の
 * プログラムから使える。#!/bin/bash や #!/usr/bin/env python3 で始まるスクリプトも動く。
 *
 * /usr/bin には、Android のコマンド (/system/bin)・アプリ同梱のコマンド (bash・python3・wget など)・
 * BusyBox のコマンド (Android に無いもの) へのリンクを並べる。/bin・/sbin・/usr/sbin は /usr/bin と同じ
 * (今の Linux と同じ「/usr にまとめた」形)。ダウンロードは無い。
 */
final class LinuxFhs {

    /** 中身の作り方を変えたら上げる (作り直す) */
    private static final int LAYOUT = 1;

    private LinuxFhs() {
    }

    static boolean enabled(Context c) {
        return c.getSharedPreferences("settings", Context.MODE_PRIVATE).getBoolean("fhs", false);
    }

    static void setEnabled(Context c, boolean on) {
        c.getSharedPreferences("settings", Context.MODE_PRIVATE).edit().putBoolean("fhs", on).apply();
    }

    static File dir(Context c) {
        return new File(c.getFilesDir(), "fhs");
    }

    /** 一番上に足すフォルダ (brpath.c の FHS と同じもの。root と opt は別に用意している) */
    static final String[] TOP = {"bin", "boot", "etc", "home", "lib", "lib32", "lib64", "libx32", "media", "mnt",
            "run", "sbin", "srv", "tmp", "usr", "var"};

    private static String stamp(Context c) {
        long v;
        try {
            v = c.getPackageManager().getPackageInfo(c.getPackageName(), 0).versionCode;
        } catch (Exception e) {
            v = 0;
        }
        return LAYOUT + " " + v + " " + Build_FINGERPRINT();
    }

    private static String Build_FINGERPRINT() {
        return android.os.Build.FINGERPRINT;
    }

    /** 用意する (済んでいて、アプリも端末も変わっていなければ何もしない)。作ったリンクの数を返す (-1: 済み) */
    static synchronized int ensure(Context c) {
        File d = dir(c);
        File st = new File(d, ".bionic-runner");
        String want = stamp(c);
        try {
            if (st.isFile() && want.equals(new String(java.nio.file.Files.readAllBytes(st.toPath()),
                    StandardCharsets.UTF_8).trim())) {
                writeResolv(c, d); // 名前解決の相手はネットによって変わるので、毎回書く
                return -1;
            }
        } catch (IOException ignored) {
            // 作り直す
        }
        int n = build(c, d);
        try {
            Glibc.writeText(st, want + "\n");
        } catch (IOException ignored) {
            // 次にまた作る
        }
        return n;
    }

    private static int build(Context c, File d) {
        for (String s : new String[]{"usr/bin", "usr/lib", "usr/include", "usr/share/doc", "usr/src",
                "usr/local/bin", "usr/local/lib", "usr/local/share", "usr/local/include", "usr/local/src",
                "etc/ssl/certs", "etc/profile.d", "home", "tmp", "var/tmp", "var/log", "var/cache", "var/lib",
                "var/spool", "var/mail", "run", "srv", "media", "mnt", "boot", "lib32", "libx32"}) {
            //noinspection ResultOfMethodCallIgnored
            new File(d, s).mkdirs();
        }
        // 今の Linux と同じく、/bin・/sbin・/lib は /usr の中にまとめる
        link(new File(d, "bin"), "usr/bin");
        link(new File(d, "sbin"), "usr/bin");
        link(new File(d, "usr/sbin"), "bin");
        link(new File(d, "lib"), "usr/lib");
        link(new File(d, "lib64"), "usr/lib");
        // 利用者のホーム: /home/user = アプリの作業領域 (/root と同じ場所)
        link(new File(d, "home/user"), LinuxPaths.rootDir(c).getAbsolutePath());
        writeEtc(c, d);
        return linkCommands(c, new File(d, "usr/bin"));
    }

    private static void writeEtc(Context c, File d) {
        File etc = new File(d, "etc");
        int uid = android.os.Process.myUid();
        String home = "/home/user";
        try {
            Glibc.writeText(new File(etc, "os-release"), ""
                    + "NAME=\"Bionic Runner Linux\"\n"
                    + "PRETTY_NAME=\"Bionic Runner Linux (Android " + android.os.Build.VERSION.RELEASE + ")\"\n"
                    + "ID=bionicrunner\n"
                    + "ID_LIKE=linux\n"
                    + "VERSION_ID=\"" + LAYOUT + "\"\n"
                    + "HOME_URL=\"https://springcat.site/\"\n");
            link(new File(d, "usr/lib/os-release"), "../../etc/os-release");
            Glibc.writeText(new File(etc, "hostname"), "localhost\n");
            Glibc.writeText(new File(etc, "passwd"), ""
                    + "root:x:0:0:root:/root:/bin/sh\n"
                    + "user:x:" + uid + ":" + uid + ":Bionic Runner:" + home + ":/bin/sh\n"
                    + "nobody:x:65534:65534:nobody:/:/bin/false\n");
            Glibc.writeText(new File(etc, "group"), ""
                    + "root:x:0:\n"
                    + "user:x:" + uid + ":\n"
                    + "nogroup:x:65534:\n");
            Glibc.writeText(new File(etc, "shells"), "/bin/sh\n/bin/bash\n/system/bin/sh\n");
            Glibc.writeText(new File(etc, "profile"), ""
                    + "# Bionic Runner: Linux のフォルダ一式の /etc/profile (bash -l などが読む)\n"
                    + "for f in /etc/profile.d/*.sh; do [ -r \"$f\" ] && . \"$f\"; done\n");
            File mid = new File(etc, "machine-id");
            if (!mid.isFile()) {
                StringBuilder sb = new StringBuilder();
                java.security.SecureRandom r = new java.security.SecureRandom();
                for (int i = 0; i < 16; i++) sb.append(String.format("%02x", r.nextInt(256)));
                Glibc.writeText(mid, sb + "\n");
            }
            File ca = Tools.caFile(c);
            if (ca != null) {
                link(new File(etc, "ssl/certs/ca-certificates.crt"), ca.getAbsolutePath());
                link(new File(etc, "ssl/cert.pem"), ca.getAbsolutePath());
            }
            writeResolv(c, d);
        } catch (IOException ignored) {
            // 書けなかったものは次に作り直す
        }
    }

    /** /etc/resolv.conf (glibc 用のプログラムの名前解決が読む。Android には無い) */
    private static void writeResolv(Context c, File d) {
        StringBuilder rc = new StringBuilder("# Bionic Runner: 端末の今の DNS\n");
        for (String dns : Linux.dnsServers(c)) rc.append("nameserver ").append(dns).append('\n');
        try {
            File f = new File(d, "etc/resolv.conf");
            if (!f.isFile() || !rc.toString().equals(new String(java.nio.file.Files.readAllBytes(f.toPath()),
                    StandardCharsets.UTF_8))) {
                Glibc.writeText(f, rc.toString());
            }
        } catch (IOException ignored) {
            // 次に書く
        }
    }

    /**
     * /usr/bin のコマンド: アプリ同梱のもの (bash・python3 など) > Android のもの (/system/bin) >
     * BusyBox のもの (Android に無いものだけ) の順に、同じ名前は先のものを使う
     */
    private static int linkCommands(Context c, File bin) {
        // 前に作ったリンクを消す (自分で置いたふつうのファイルは残す)
        File[] old = bin.listFiles();
        if (old != null) for (File f : old) if (isLink(f)) //noinspection ResultOfMethodCallIgnored
            f.delete();
        Set<String> done = new LinkedHashSet<>();
        File[] present = bin.listFiles();
        if (present != null) for (File f : present) done.add(f.getName());
        int n = 0;
        File tools = Tools.install(c);
        String[] tl = tools.list();
        if (tl != null) for (String name : tl) n += add(bin, done, name, new File(tools, name).getAbsolutePath());
        for (String sys : new String[]{"/system/bin", "/system/xbin", "/vendor/bin"}) {
            String[] sl = new File(sys).list();
            if (sl != null) for (String name : sl) n += add(bin, done, name, sys + "/" + name);
        }
        File bb = new File(tools, "busybox");
        if (bb.exists()) {
            for (String name : busyboxApplets(bb)) n += add(bin, done, name, bb.getAbsolutePath());
        }
        return n;
    }

    private static int add(File bin, Set<String> done, String name, String target) {
        if (name.isEmpty() || name.startsWith(".") || name.contains("/") || !done.add(name)) return 0;
        return link(new File(bin, name), target) ? 1 : 0;
    }

    private static Set<String> busyboxApplets(File bb) {
        Set<String> out = new LinkedHashSet<>();
        try {
            Process p = new ProcessBuilder(bb.getAbsolutePath(), "--list").redirectErrorStream(true).start();
            p.getOutputStream().close();
            StringBuilder sb = new StringBuilder();
            byte[] buf = new byte[8192];
            try (InputStream in = p.getInputStream()) {
                int k;
                while ((k = in.read(buf)) > 0) sb.append(new String(buf, 0, k, StandardCharsets.UTF_8));
            }
            p.waitFor();
            for (String s : sb.toString().split("\n")) {
                s = s.trim();
                if (s.matches("[A-Za-z0-9._+\\[\\]-]+")) out.add(s);
            }
        } catch (IOException | InterruptedException e) {
            // BusyBox のコマンドは足さない
        }
        return out;
    }

    private static boolean isLink(File f) {
        try {
            return android.system.Os.lstat(f.getAbsolutePath()).st_mode / 0x1000 == 0xA; // S_IFLNK
        } catch (android.system.ErrnoException e) {
            return false;
        }
    }

    /** at にリンクを作る (同じ先を指していれば何もしない)。作れたら (済んでいたら) true */
    private static boolean link(File at, String target) {
        try {
            String now = null;
            try {
                now = android.system.Os.readlink(at.getAbsolutePath());
            } catch (android.system.ErrnoException ignored) {
                // まだ無い
            }
            if (target.equals(now)) return true;
            if (now != null) //noinspection ResultOfMethodCallIgnored
                at.delete();
            if (at.exists()) return false; // ふつうのファイル・フォルダがある (自分で置いたもの) なら、そのまま
            android.system.Os.symlink(target, at.getAbsolutePath());
            return true;
        } catch (android.system.ErrnoException e) {
            return false;
        }
    }
}
