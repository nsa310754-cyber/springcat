package site.springcat.bionicrunner;

import android.content.Context;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.zip.GZIPOutputStream;

/**
 * マルウェア解析の環境 ({@link LabActivity}) の準備と起動のコマンド。
 *
 * 仮想マシン ({@link Vm}) をネットワーク無しで起動し、中の Alpine Linux に「解析の設定」(apkovl) を渡す。
 * 中では brlab (native/brlab.c) が偽のインターネットを作り、検体を動かして記録する。
 * 記録は仮想マシンの中から virtconsole (/dev/hvc0) で、端末の files/home/malware-lab/日時_名前/log.txt に
 * 直接書かれる (仮想マシンの中から端末のほかのファイルには届かない)。
 *
 * 検体そのものは、アプリの一時フォルダ (cache/lab-in) に置き、ホーム (Linux 環境から見える場所) には置かない。
 */
final class Lab {

    private Lab() {
    }

    /** 解析の設定 */
    static final class Options {
        String name = "sample";
        int timeoutSec = 120;
        boolean trace = true;
        boolean slow = true;
        boolean root;
        boolean stay;
        boolean keepDropped;
        String args = "";
        int memoryMb = 1024;
    }

    /** 記録 (結果) の置き場所 */
    static File resultsDir(Context c) {
        return new File(new File(c.getFilesDir(), "home"), "malware-lab");
    }

    /** 選んだ検体の置き場所 (1 つだけ) */
    static File pendingDir(Context c) {
        return new File(new File(c.getCacheDir(), "lab-in"), "pending");
    }

    static File pendingSample(Context c) {
        return new File(pendingDir(c), "sample.bin");
    }

    // ------------------------------------------------------------------ 検体を調べる

    /** 検体の種類 (ELF の CPU など)。見せる文字と、合う CPU (分からなければ null) */
    static final class Kind {
        final String label;
        final Vm.Arch arch;
        final boolean windows;

        Kind(String label, Vm.Arch arch, boolean windows) {
            this.label = label;
            this.arch = arch;
            this.windows = windows;
        }
    }

    static Kind kind(File f) {
        byte[] h = new byte[64];
        int n;
        try (InputStream in = new FileInputStream(f)) {
            n = in.read(h);
        } catch (IOException e) {
            return new Kind("読めません", null, false);
        }
        if (n >= 20 && h[0] == 0x7f && h[1] == 'E' && h[2] == 'L' && h[3] == 'F') {
            boolean le = h[5] == 1;
            int machine = le ? (h[18] & 255) | (h[19] & 255) << 8 : (h[19] & 255) | (h[18] & 255) << 8;
            String bits = h[4] == 2 ? "64bit" : "32bit";
            switch (machine) {
                case 62:
                    return new Kind("Linux の実行ファイル (x86_64)", Vm.Arch.X86_64, false);
                case 3:
                    return new Kind("Linux の実行ファイル (x86 32bit)", Vm.Arch.X86_64, false);
                case 183:
                    return new Kind("Linux の実行ファイル (ARM64)", Vm.Arch.AARCH64, false);
                case 40:
                    return new Kind("Linux の実行ファイル (ARM 32bit。この環境では動かないことがあります)", Vm.Arch.AARCH64, false);
                case 8:
                    return new Kind("Linux の実行ファイル (MIPS " + bits + "。この環境では動きません)", null, false);
                default:
                    return new Kind("Linux の実行ファイル (CPU の番号 " + machine + "。この環境では動かないかもしれません)", null, false);
            }
        }
        if (n >= 2 && h[0] == 'M' && h[1] == 'Z') return new Kind("Windows の実行ファイル", null, true);
        if (n >= 2 && h[0] == '#' && h[1] == '!') {
            int end = 2;
            while (end < n && h[end] != '\n') end++;
            return new Kind("スクリプト (" + new String(h, 2, end - 2, StandardCharsets.UTF_8).trim() + ")", null, false);
        }
        return new Kind("実行ファイルではないようです (sh のスクリプトとして動かします)", null, false);
    }

    static String sha256(File f) throws IOException {
        MessageDigest md;
        try {
            md = MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
        try (InputStream in = new FileInputStream(f)) {
            byte[] b = new byte[65536];
            int n;
            while ((n = in.read(b)) > 0) md.update(b, 0, n);
        }
        StringBuilder sb = new StringBuilder();
        for (byte x : md.digest()) sb.append(String.format("%02x", x));
        return sb.toString();
    }

    // ------------------------------------------------------------------ 準備

    /** 1 回の解析の場所 */
    static final class Run {
        final File in;
        final File out;

        Run(File in, File out) {
            this.in = in;
            this.out = out;
        }
    }

    /** 名前を、フォルダの名前と仮想マシンの中で困らない形にする */
    static String safeName(String s) {
        String t = s.replaceAll("[\\\\/:*?\"<>|\\x00-\\x1f=]", "_").trim();
        if (t.isEmpty() || t.equals(".") || t.equals("..")) t = "sample";
        return t.length() > 80 ? t.substring(0, 80) : t;
    }

    /** 選んだ検体と設定から、仮想マシンに渡すディスクの中身と、記録の場所を作る */
    static Run prepare(Context c, Vm.Arch arch, Options o) throws IOException {
        File sample = pendingSample(c);
        if (!sample.isFile()) throw new IOException("検体が選ばれていません");
        String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date());
        String name = safeName(o.name);
        File in = new File(new File(c.getCacheDir(), "lab-in"), stamp);
        File out = new File(resultsDir(c), stamp + "_" + name);
        Archive.deleteTree(in);
        if (!in.mkdirs() || !(out.isDirectory() || out.mkdirs())) throw new IOException("フォルダを作れません");
        copy(sample, new File(in, "sample.bin"));
        try (InputStream is = c.getAssets().open("lab/brlab-" + (arch == Vm.Arch.X86_64 ? "x86_64" : "aarch64"));
             OutputStream os = new FileOutputStream(new File(in, "brlab"))) {
            byte[] b = new byte[65536];
            int n;
            while ((n = is.read(b)) > 0) os.write(b, 0, n);
        }
        String conf = "name=" + name + "\n"
                + "timeout=" + o.timeoutSec + "\n"
                + "trace=" + (o.trace ? 1 : 0) + "\n"
                + "slow=" + (o.slow ? 1 : 0) + "\n"
                + "root=" + (o.root ? 1 : 0) + "\n"
                + "stay=" + (o.stay ? 1 : 0) + "\n"
                + "keep=" + (o.keepDropped ? 1 : 0) + "\n"
                + "args=" + o.args.replaceAll("[\\r\\n]", " ") + "\n";
        Glibc.writeText(new File(in, "lab.conf"), conf);
        writeOverlay(new File(in, "brlab.apkovl.tar.gz"));
        String sha = sha256(sample);
        Glibc.writeText(new File(out, "info.txt"), "検体: " + name + "\nSHA-256: " + sha + "\nCPU: " + arch.label
                + "\n時間: " + o.timeoutSec + " 秒\nシステムコールの見張り: " + (o.trace ? "あり" : "なし")
                + "\n長い待ちをちぢめる: " + (o.slow ? "あり" : "なし") + "\n" + (o.root ? "root" : "普通のユーザー") + " で動かす\n"
                + "引数: " + o.args + "\n");
        // 前の結果の残りを消す (記録は追記ではなく、この解析のものだけにする)
        new File(out, "log.txt").delete();
        new File(out, "dropped-files.tar").delete();
        return new Run(in, out);
    }

    /** 終わった (または古い) 解析の、検体の写しを消す。動いている解析のものは残す */
    static void cleanInputs(Context c, long keepNewerThanMs) {
        File[] runs = new File(c.getCacheDir(), "lab-in").listFiles();
        if (runs == null) return;
        long now = System.currentTimeMillis();
        for (File r : runs) {
            if (r.getName().equals("pending")) continue;
            if (now - r.lastModified() > keepNewerThanMs) Archive.deleteTree(r);
        }
    }

    private static void copy(File from, File to) throws IOException {
        try (InputStream in = new FileInputStream(from); OutputStream out = new FileOutputStream(to)) {
            byte[] b = new byte[65536];
            int n;
            while ((n = in.read(b)) > 0) out.write(b, 0, n);
        }
    }

    // ------------------------------------------------------------------ 仮想マシンの中の設定 (apkovl)

    /** 起動したら解析を始める (brlab-boot) */
    static final String BOOT_SCRIPT = "#!/bin/sh\n"
            + "# Bionic Runner のマルウェア解析: 仮想マシンが起動したら、解析を始める\n"
            + "exec </dev/console >/dev/console 2>&1\n"
            + "mkdir -p /run/brlab-in\n"
            + "for d in /dev/vdb1 /dev/vdb /dev/vdc1 /dev/vdc; do\n"
            + "    [ -b \"$d\" ] || continue\n"
            + "    mount -t vfat -o ro \"$d\" /run/brlab-in 2>/dev/null || continue\n"
            + "    [ -f /run/brlab-in/lab.conf ] && break\n"
            + "    umount /run/brlab-in\n"
            + "done\n"
            + "if [ ! -f /run/brlab-in/lab.conf ]; then\n"
            + "    echo \"解析の設定が見つかりません\"\n"
            + "    sleep 5\n"
            + "    poweroff -f\n"
            + "fi\n"
            + "cp /run/brlab-in/brlab /usr/local/sbin/brlab\n"
            + "chmod 755 /usr/local/sbin/brlab\n"
            + "/usr/local/sbin/brlab run /run/brlab-in/lab.conf\n"
            + "if grep -q '^stay=1' /run/brlab-in/lab.conf; then\n"
            + "    echo\n"
            + "    echo \"仮想マシンの中に残ります (root)。ネットワークは無いままです。exit で仮想マシンを切ります\"\n"
            + "    cd /root\n"
            + "    /bin/sh -l\n"
            + "fi\n"
            + "sync\n"
            + "poweroff -f\n";

    static final String INITTAB = "::sysinit:/sbin/openrc sysinit\n"
            + "::sysinit:/sbin/openrc boot\n"
            + "::wait:/sbin/openrc default\n"
            + "::once:/usr/local/sbin/brlab-boot\n"
            + "::shutdown:/sbin/openrc shutdown\n";

    /** Alpine Linux の起動のときに読み込まれる設定 (apkovl, tar.gz) を作る */
    static void writeOverlay(File out) throws IOException {
        ByteArrayOutputStream tar = new ByteArrayOutputStream();
        long now = System.currentTimeMillis() / 1000;
        String[] dirs = {"etc/", "etc/apk/", "usr/", "usr/local/", "usr/local/sbin/"};
        for (String d : dirs) tarEntry(tar, d, new byte[0], 0755, now, true);
        tarEntry(tar, "etc/inittab", INITTAB.getBytes(StandardCharsets.UTF_8), 0644, now, false);
        // 偽の HTTPS の相手に openssl を使う (仮想マシンの ISO の中のものを入れる。ネットワークは要らない)
        tarEntry(tar, "etc/apk/world", "alpine-base\nopenssl\n".getBytes(StandardCharsets.UTF_8), 0644, now, false);
        tarEntry(tar, "etc/hostname", "brlab\n".getBytes(StandardCharsets.UTF_8), 0644, now, false);
        tarEntry(tar, "etc/.default_boot_services", new byte[0], 0644, now, false);
        tarEntry(tar, "usr/local/sbin/brlab-boot", BOOT_SCRIPT.getBytes(StandardCharsets.UTF_8), 0755, now, false);
        tar.write(new byte[1024]);
        try (OutputStream os = new GZIPOutputStream(new FileOutputStream(out))) {
            tar.writeTo(os);
        }
    }

    private static void tarEntry(ByteArrayOutputStream tar, String name, byte[] data, int mode, long mtime, boolean dir)
            throws IOException {
        byte[] h = new byte[512];
        put(h, 0, name, 100);
        octal(h, 100, 8, mode);
        octal(h, 108, 8, 0);
        octal(h, 116, 8, 0);
        octal(h, 124, 12, dir ? 0 : data.length);
        octal(h, 136, 12, mtime);
        Arrays.fill(h, 148, 156, (byte) ' ');
        h[156] = (byte) (dir ? '5' : '0');
        put(h, 257, "ustar", 6);
        put(h, 263, "00", 2);
        put(h, 265, "root", 32);
        put(h, 297, "root", 32);
        int sum = 0;
        for (byte b : h) sum += b & 255;
        octal(h, 148, 7, sum);
        h[155] = ' ';
        tar.write(h);
        if (!dir) {
            tar.write(data);
            int pad = (512 - data.length % 512) % 512;
            tar.write(new byte[pad]);
        }
    }

    private static void put(byte[] h, int off, String s, int max) {
        byte[] b = s.getBytes(StandardCharsets.UTF_8);
        System.arraycopy(b, 0, h, off, Math.min(b.length, max));
    }

    /** 8 進数で、最後を NUL にして書く (幅 width) */
    private static void octal(byte[] h, int off, int width, long v) {
        String s = Long.toOctalString(v);
        StringBuilder sb = new StringBuilder();
        for (int i = s.length(); i < width - 1; i++) sb.append('0');
        sb.append(s);
        put(h, off, sb.toString(), width - 1);
        h[off + width - 1] = 0;
    }

    // ------------------------------------------------------------------ 起動のコマンド

    /**
     * 仮想マシンを起動するコマンド。ふつうの仮想マシン ({@link Vm#argv}) をもとに、ネットワークは必ず無しにし、
     * 共有フォルダの代わりに解析の設定のディスクをつなぎ、記録の出口 (virtconsole) を足す。
     */
    static List<String> argv(Context c, Vm.Arch arch, Run run, Options o, KvmCheck.Plan kvm) throws IOException {
        List<String> a = new ArrayList<>(Vm.argv(c, arch, false, o.memoryMb, kvm));
        String share = "fat:ro:" + Vm.shareDir(c).getAbsolutePath();
        boolean replaced = false;
        for (int i = 0; i < a.size(); i++) {
            String s = a.get(i);
            if (s.equals("-append") && i + 1 < a.size()) {
                a.set(i + 1, a.get(i + 1) + " apkovl=/dev/vdb1:vfat:brlab.apkovl.tar.gz");
            } else if (s.contains(share)) {
                a.set(i, s.replace(share, "fat:ro:" + run.in.getAbsolutePath()));
                replaced = true;
            } else if (s.startsWith("user,") || s.startsWith("virtio-net")) {
                throw new IOException("ネットワーク有りでは起動しません");
            }
        }
        if (!replaced || !a.contains("none")) throw new IOException("仮想マシンの起動のコマンドを作れません");
        a.addAll(Arrays.asList(
                "-device", "virtio-serial-pci",
                "-chardev", "file,id=brlog,path=" + new File(run.out, "log.txt").getAbsolutePath(),
                "-device", "virtconsole,chardev=brlog",
                "-chardev", o.keepDropped
                        ? "file,id=brdrop,path=" + new File(run.out, "dropped-files.tar").getAbsolutePath()
                        : "null,id=brdrop",
                "-device", "virtconsole,chardev=brdrop"));
        return a;
    }

    // ------------------------------------------------------------------ 結果

    /** 結果の一覧 (新しい順) */
    static File[] results(Context c) {
        File[] f = resultsDir(c).listFiles(File::isDirectory);
        if (f == null) return new File[0];
        Arrays.sort(f, (x, y) -> y.getName().compareTo(x.getName()));
        return f;
    }

    /** 記録の「目安:」の行 (まだ無ければ null) */
    static String verdict(File run) {
        String log = readHead(new File(run, "log.txt"), 4 << 20);
        int i = log.lastIndexOf("目安: ");
        if (i < 0) return log.isEmpty() ? null : "(途中で終わったか、まだ動いています)";
        int e = log.indexOf('\n', i);
        String line = log.substring(i + 4, e < 0 ? log.length() : e);
        int cut = line.indexOf("。自動の目安");
        return cut > 0 ? line.substring(0, cut) : line;
    }

    static String readHead(File f, int max) {
        if (!f.isFile()) return "";
        try (InputStream in = new FileInputStream(f)) {
            ByteArrayOutputStream b = new ByteArrayOutputStream();
            byte[] buf = new byte[65536];
            int n;
            while (b.size() < max && (n = in.read(buf, 0, Math.min(buf.length, max - b.size()))) > 0) b.write(buf, 0, n);
            return new String(b.toByteArray(), StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }
}
