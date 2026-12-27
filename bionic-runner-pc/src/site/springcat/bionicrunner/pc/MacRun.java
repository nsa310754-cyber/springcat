package site.springcat.bionicrunner.pc;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.zip.GZIPInputStream;

/**
 * Mac (Apple シリコン・arm64) のコマンドのプログラムを動かす。
 *
 * この PC (x86_64) では arm64 の機械語は直接動かないので、QEMU で ARM64 の小さな仮想マシンを作り、その中で
 * Android 版と同じローダー (machorun。bionic を静的にリンクしたもの) を動かす。仮想マシンに渡すのは:
 *   - カーネル: 照合済みの Alpine Linux (aarch64 virt) の ISO の中の /boot/vmlinuz-virt (zboot の中身を出したもの)
 *   - initramfs: その場で作る。brpcinit (/init)・machorun・作業フォルダの中身・動かすもの
 * 端末はシリアル (QEMU の標準入出力) で、この画面につながる。終わったら、作業フォルダの中で増えたものと
 * 変わったものだけを戻す (消えたものは消さない)。ネットワークの部品は付けない。
 */
final class MacRun {

    /** 作業フォルダの大きさの上限 (仮想マシンのメモリに入れるため) */
    static final long WORK_MAX = 256L * 1024 * 1024;

    interface Output {
        void text(String s);
    }

    private MacRun() {
    }

    // ------------------------------------------------------------------ 調べる

    /** Mac の arm64 のプログラムか。違えば、その理由。合っていれば null */
    static String check(File f) {
        byte[] h = new byte[4096];
        int n;
        try (InputStream in = new FileInputStream(f)) {
            n = in.readNBytes(h, 0, h.length);
        } catch (IOException e) {
            return "読めません: " + e.getMessage();
        }
        if (n < 32) return "Mac のプログラムではありません (小さすぎます)";
        long magicLe = le32(h, 0);
        long magicBe = be32(h, 0);
        if (magicLe == 0xfeedfacfL) {
            long cpu = le32(h, 4);
            long sub = le32(h, 8) & 0xffffff;
            long type = le32(h, 12);
            if (cpu == 0x01000007L) return "Intel の Mac 用 (x86_64) のプログラムです。動かせるのは Apple シリコン用 (arm64) だけです";
            if (cpu != 0x0100000cL) return "Mac の arm64 のプログラムではありません (CPU の番号 " + Long.toHexString(cpu) + ")";
            if (sub == 2) return "arm64e (Apple の中の部品用) のプログラムです。ふつうの arm64 のものだけ動かせます";
            if (type != 2) return "実行ファイルではありません (ライブラリなど。種類 " + type + ")";
            return null;
        }
        if (magicBe == 0xcafebabeL || magicBe == 0xcafebabfL) {
            long count = be32(h, 4);
            boolean wide = magicBe == 0xcafebabfL;
            int step = wide ? 32 : 20;
            for (int i = 0; i < count && 8 + (i + 1) * step <= n; i++) {
                long cpu = be32(h, 8 + i * step);
                long sub = be32(h, 12 + i * step) & 0xffffff;
                if (cpu == 0x0100000cL && sub != 2) return null;
            }
            return "Apple シリコン用 (arm64) の部分が入っていません (Intel 用だけ、など)";
        }
        if (magicLe == 0xfeedfaceL || magicLe == 0xfeedfacfL) return "Mac の 32bit のプログラムは動かせません";
        return "Mac のプログラム (Mach-O) ではありません";
    }

    private static long le32(byte[] b, int at) {
        return (b[at] & 0xffL) | (b[at + 1] & 0xffL) << 8 | (b[at + 2] & 0xffL) << 16 | (b[at + 3] & 0xffL) << 24;
    }

    private static long be32(byte[] b, int at) {
        return (b[at + 3] & 0xffL) | (b[at + 2] & 0xffL) << 8 | (b[at + 1] & 0xffL) << 16 | (b[at] & 0xffL) << 24;
    }

    // ------------------------------------------------------------------ 準備

    static File macDir() {
        File d = new File(Paths.base(), "mac");
        d.mkdirs();
        return d;
    }

    /** はじめから使う作業フォルダ */
    static File defaultWork() {
        File d = new File(macDir(), "work");
        d.mkdirs();
        return d;
    }

    static Catalog.LinuxIso kernelIso() {
        for (Catalog.LinuxIso i : Catalog.LINUX) {
            if (i.arch == Arch.AARCH64 && i.item.file.startsWith("alpine-virt-")) return i;
        }
        throw new IllegalStateException("aarch64 の Alpine virt が表にありません");
    }

    /** カーネル (zboot の中の Image)。無ければ ISO を取ってきて (照合して)、そこから作る */
    static File kernel(Fetch.Progress p) throws IOException {
        Catalog.LinuxIso iso = kernelIso();
        File out = new File(macDir(), "kernel-" + iso.item.sha256.substring(0, 16) + ".Image");
        if (out.isFile() && out.length() > 0) return out;
        File isoFile = Fetch.get(iso.item, Paths.downloads(), p);
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        Iso9660.extract(isoFile, "boot/vmlinuz-virt", b);
        byte[] z = b.toByteArray();
        byte[] image = unzboot(z);
        File tmp = new File(macDir(), out.getName() + ".tmp");
        Files.write(tmp.toPath(), image);
        if (!tmp.renameTo(out)) throw new IOException(out + " を作れません");
        return out;
    }

    /**
     * Linux の arm64 の「zboot」(EFI のプログラムの形で、中に縮めたカーネルが入っている) から中身を出す。
     * 中身が gzip のものだけ (Alpine はこれ)。zboot でなければ、そのまま返す
     */
    static byte[] unzboot(byte[] z) throws IOException {
        if (z.length < 64 || z[0] != 'M' || z[1] != 'Z' || z[4] != 'z' || z[5] != 'i' || z[6] != 'm' || z[7] != 'g') return z;
        int off = (int) le32(z, 8);
        int size = (int) le32(z, 12);
        String comp = new String(z, 24, 4, StandardCharsets.US_ASCII);
        if (!comp.equals("gzip")) throw new IOException("カーネルの縮め方 (" + comp.trim() + ") に対応していません");
        if (off < 0 || size <= 0 || (long) off + size > z.length) throw new IOException("カーネルの形がおかしいです");
        try (GZIPInputStream in = new GZIPInputStream(new java.io.ByteArrayInputStream(z, off, size))) {
            return in.readAllBytes();
        }
    }

    /** jar の中の部品 (machorun・brpcinit) */
    static byte[] resource(String name) throws IOException {
        try (InputStream in = MacRun.class.getResourceAsStream("/resources/" + name)) {
            if (in == null) throw new IOException("部品 " + name + " が入っていません");
            return in.readAllBytes();
        }
    }

    // ------------------------------------------------------------------ 動かす

    /** 動いている 1 回分 */
    static final class Session {
        private final Process process;
        private final OutputStream stdin;

        Session(Process process) {
            this.process = process;
            this.stdin = process.getOutputStream();
        }

        /** 打った文字を送る (保存も記録もしない) */
        void send(String s) {
            try {
                stdin.write(s.getBytes(StandardCharsets.UTF_8));
                stdin.flush();
            } catch (IOException ignored) {
            }
        }

        void ctrlC() {
            send("\u0003");
        }

        void kill() {
            process.destroyForcibly();
        }

        boolean alive() {
            return process.isAlive();
        }
    }

    /**
     * 動かす。終わったら作業フォルダへ戻したファイルの一覧を done に渡す (別のスレッドから呼ばれる)
     */
    static Session start(File program, List<String> args, File work, Output out,
                         java.util.function.Consumer<List<String>> done, Fetch.Progress p) throws IOException {
        String why = check(program);
        if (why != null) throw new IOException(why);
        File kernel = kernel(p);
        File runDir = new File(macDir(), "run");
        runDir.mkdirs();
        File initrd = new File(runDir, "initramfs.cpio");
        File ret = new File(runDir, "return.tar");
        ret.delete();
        Map<String, byte[]> before = new HashMap<>();
        long total = 0;
        String progPath;
        String rel = relative(work, program);
        try (Cpio c = new Cpio(initrd)) {
            c.file("init", resource("brpcinit-aarch64"), true);
            c.dir("brpc");
            c.file("brpc/machorun", resource("machorun-aarch64"), true);
            if (rel != null) {
                progPath = "/work/" + rel;
            } else {
                c.dir("brpc/prog");
                c.file("brpc/prog/" + safeName(program.getName()), program, true);
                progPath = "/brpc/prog/" + safeName(program.getName());
            }
            c.dir("work");
            total += addTree(c, work, "work", "", before, rel);
            if (total > WORK_MAX) throw new IOException("作業フォルダが大きすぎます (" + Ui.mb(total) + "。"
                    + Ui.mb(WORK_MAX) + " まで)");
            ByteArrayOutputStream a = new ByteArrayOutputStream();
            List<String> all = new ArrayList<>();
            all.add(progPath);
            all.addAll(args);
            for (String s : all) {
                a.write(s.getBytes(StandardCharsets.UTF_8));
                a.write(0);
            }
            c.file("brpc/args", a.toByteArray(), false);
            for (String d : new String[]{"dev", "proc", "sys", "tmp"}) c.dir(d);
        }
        int memMb = (int) Math.max(1024, Math.min(4096, 768 + (initrd.length() * 3) / (1024 * 1024)));
        List<String> cmd = new ArrayList<>(Arrays.asList(Qemu.consoleSystem(Arch.AARCH64),
                "-nodefaults", "-M", "virt", "-cpu", "max", "-smp", "2", "-m", String.valueOf(memMb),
                "-accel", "tcg,thread=multi",
                "-kernel", kernel.getAbsolutePath(), "-initrd", initrd.getAbsolutePath(),
                "-append", "console=ttyAMA0 quiet loglevel=1 rdinit=/init",
                "-display", "none", "-serial", "stdio", "-nic", "none", "-no-reboot",
                "-device", "virtio-serial-pci",
                "-chardev", "file,id=ret,path=" + ret.getAbsolutePath().replace(",", ",,"),
                "-device", "virtconsole,chardev=ret"));
        Process pr = new ProcessBuilder(cmd).directory(runDir).redirectErrorStream(true).start();
        Session s = new Session(pr);
        Thread t = new Thread(() -> {
            try (java.io.Reader r = new java.io.InputStreamReader(pr.getInputStream(), StandardCharsets.UTF_8)) {
                char[] buf = new char[4096];
                int n;
                StringBuilder held = new StringBuilder();
                while ((n = r.read(buf)) > 0) {
                    held.append(new String(buf, 0, n).replace("\r", ""));
                    out.text(takeShown(held, false));
                }
                out.text(takeShown(held, true));
            } catch (IOException ignored) {
            }
            try {
                pr.waitFor();
            } catch (InterruptedException ignored) {
            }
            List<String> changed = new ArrayList<>();
            try {
                if (ret.isFile() && ret.length() > 0) changed = Tar.restore(ret, work, before);
            } catch (IOException e) {
                out.text("\n[作業フォルダへ戻せませんでした: " + e.getMessage() + "]\n");
            }
            ret.delete();
            initrd.delete();
            done.accept(changed);
        }, "mac");
        t.setDaemon(true);
        t.start();
        return s;
    }

    /**
     * 出力のうち、画面に出すもの。カーネルの知らせ (「[   11.75] reboot: Power down」のような行) は出さない。
     * 「[」で始まる行は、行の終わりが届くまで (end でなければ) 手元に残す
     */
    static String takeShown(StringBuilder held, boolean end) {
        StringBuilder shown = new StringBuilder();
        while (held.length() > 0) {
            int nl = held.indexOf("\n");
            // カーネルの知らせは「[ 秒.6 桁] 」で始まる。ここまでがその形に合うときだけ、続きを待つ
            String head = held.length() > 80 ? held.substring(0, 80) : held.toString();
            boolean maybeKernel = head.matches("\\[ *\\d*(\\.\\d{0,6})?") || head.matches("\\[ *\\d+\\.\\d{6}\\].*");
            if (nl < 0) {
                if (maybeKernel && !end && held.length() < 200) break;
                shown.append(held);
                held.setLength(0);
                break;
            }
            String line = held.substring(0, nl + 1);
            held.delete(0, nl + 1);
            if (!line.matches("\\[ *\\d+\\.\\d{6}\\] .*\\n")) shown.append(line);
        }
        return shown.toString();
    }

    /** work の中なら、work からの相対の名前 (/ 区切り)。外なら null */
    static String relative(File work, File f) throws IOException {
        String w = work.getCanonicalPath() + File.separator;
        String p = f.getCanonicalPath();
        if (!p.startsWith(w)) return null;
        return p.substring(w.length()).replace(File.separatorChar, '/');
    }

    private static String safeName(String n) {
        String s = n.replaceAll("[^\\p{L}\\p{N}._-]", "_");
        return s.isEmpty() ? "program" : s;
    }

    /** 作業フォルダの中身を入れる。戻すときに比べるため、元のファイルの SHA-256 を before に覚える */
    private static long addTree(Cpio c, File dir, String inCpio, String rel, Map<String, byte[]> before, String prog)
            throws IOException {
        File[] fs = dir.listFiles();
        if (fs == null) return 0;
        Arrays.sort(fs);
        long total = 0;
        for (File f : fs) {
            if (Files.isSymbolicLink(f.toPath())) continue;
            String r = rel.isEmpty() ? f.getName() : rel + "/" + f.getName();
            if (f.isDirectory()) {
                c.dir(inCpio + "/" + r);
                total += addTree(c, f, inCpio, r, before, prog);
            } else if (f.isFile()) {
                total += f.length();
                if (total > WORK_MAX) return total;
                // Mac のプログラム (と、拡張子の無いファイル) は、動かせるようにしておく
                boolean exec = r.equals(prog) || !f.getName().contains(".");
                c.file(inCpio + "/" + r, f, exec);
                before.put(r, sha(f));
            }
        }
        return total;
    }

    static byte[] sha(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            MessageDigest md = MessageDigest.getInstance("SHA-256");
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) md.update(buf, 0, n);
            return md.digest();
        } catch (java.security.NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
    }
}
