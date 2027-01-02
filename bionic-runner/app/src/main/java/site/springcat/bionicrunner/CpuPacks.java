package site.springcat.bionicrunner;

import android.content.Context;
import android.os.Build;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Deque;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.zip.GZIPInputStream;

/**
 * 追加機能の「CPU エミュレータ」: ほかの CPU 用のプログラムを動かす QEMU (ユーザーモード) を、
 * この端末の CPU に合ったものを後からダウンロードして入れる。
 * <p>
 * アプリに同梱しているエミュレータは 64bit の ARM の端末用だけなので、ほかの端末 (x86_64 の Chromebook・
 * PC の Android エミュレータなど) では、ここから入れる。取ってくるのは Termux が Android 用 (bionic) に
 * ビルドしたもの (packages.termux.dev)。一覧 (Packages.gz) に載っている大きさと SHA-256 で照合し、
 * 合わないものは使わない。Termux が QEMU のユーザーモードを配っているのは 64bit の ARM と x86_64 の端末用だけ
 * (32bit の ARM・x86 の端末用は無い)。
 * <p>
 * 入れる場所は files/cpu/ (bin/ に本体、lib/ に本体が使うライブラリ。ライブラリは全部の本体で共有)。
 * 本体は、使うライブラリ (DT_NEEDED) をたどって、要るものだけを残す。
 * Android 10 以降は、アプリが書いたファイルを直接は実行できないので、Android のローダ
 * (/system/bin/linker64) に読み込ませて動かす ({@link #runPrefix})。
 */
final class CpuPacks {

    static final String REPO = "https://packages.termux.dev/apt/termux-main";
    /** Termux のパッケージの中の、ファイルの置き場所 */
    private static final String PREFIX = "data/data/com.termux/files/usr";
    /** Android が元から持っているライブラリ (取ってこない) */
    private static final Set<String> SYSTEM = new HashSet<>(Arrays.asList(
            "libc.so", "libm.so", "libdl.so", "liblog.so", "libandroid.so"));
    /** 依存をたどるとき、ライブラリを含まない (実行に関係ない) ので取らないパッケージ */
    private static final Set<String> SKIP = new HashSet<>(Arrays.asList(
            "python", "resolv-conf", "ca-certificates", "bash", "coreutils", "qemu-common", "termux-tools",
            "dash", "termux-am", "termux-exec"));

    /** 1 つのエミュレータ */
    static final class Pack {
        /** 人に見せる名前 (動かせるプログラムの CPU) */
        final String title;
        /** Termux のパッケージ名 */
        final String pkg;
        /** パッケージの中の実行ファイルの名前 (bin/ の中) */
        final String bin;
        /** アプリの中での名前 ({@link Emu} の表と同じ。同梱のものと同じ名前) */
        final String tool;
        /** その CPU の Android の ABI 名 (この端末がその CPU なら、エミュレータは要らない)。無ければ null */
        final String abi;

        Pack(String title, String pkg, String bin, String tool, String abi) {
            this.title = title;
            this.pkg = pkg;
            this.bin = bin;
            this.tool = tool;
            this.abi = abi;
        }
    }

    static final Pack[] ALL = {
            new Pack("64bit の ARM (arm64・aarch64)", "qemu-user-aarch64", "qemu-aarch64", "libqemuaarch64.so",
                    "arm64-v8a"),
            new Pack("32bit の ARM (armeabi-v7a)", "qemu-user-arm", "qemu-arm", "libqemuarm.so", "armeabi-v7a"),
            new Pack("PC 用の 64bit (x86_64)", "qemu-user-x86-64", "qemu-x86_64", "libqemux8664.so", "x86_64"),
            new Pack("PC 用の 32bit (x86・i386)", "qemu-user-i386", "qemu-i386", "libqemui386.so", "x86"),
            new Pack("RISC-V (64bit)", "qemu-user-riscv64", "qemu-riscv64", "libqemuriscv64.so", null),
            new Pack("RISC-V (32bit)", "qemu-user-riscv32", "qemu-riscv32", "libqemuriscv32.so", null),
            new Pack("PowerPC (32bit)", "qemu-user-ppc", "qemu-ppc", "libqemuppc.so", null),
            new Pack("PowerPC64 (ビッグエンディアン)", "qemu-user-ppc64", "qemu-ppc64", "libqemuppc64.so", null),
            new Pack("m68k (68000 系)", "qemu-user-m68k", "qemu-m68k", "libqemum68k.so", null),
    };

    private CpuPacks() {
    }

    /** この端末用のエミュレータを Termux から取れるなら、その Termux の CPU 名。取れなければ null */
    static String termuxArch() {
        String abi = Build.SUPPORTED_ABIS.length > 0 ? Build.SUPPORTED_ABIS[0] : "";
        switch (abi) {
            case "arm64-v8a": return "aarch64";
            case "x86_64": return "x86_64";
            default: return null;
        }
    }

    static File dir(Context c) {
        return new File(c.getFilesDir(), "cpu");
    }

    static File binDir(Context c) {
        return new File(dir(c), "bin");
    }

    static File libDir(Context c) {
        return new File(dir(c), "lib");
    }

    private static File versionsFile(Context c) {
        return new File(dir(c), "versions.txt");
    }

    /** ダウンロードして入れた本体 (無ければ存在しないファイル) */
    static File tool(Context c, String tool) {
        return new File(binDir(c), tool);
    }

    static boolean installed(Context c, Pack p) {
        return tool(c, p.tool).isFile();
    }

    /** f がここで入れた本体か */
    static boolean isDownloaded(Context c, File f) {
        return f != null && binDir(c).equals(f.getParentFile());
    }

    /** この端末の CPU が、そのエミュレータの対象の CPU そのものか (それなら要らない) */
    static boolean nativeCpu(Pack p) {
        if (p.abi == null) return false;
        for (String s : Build.SUPPORTED_ABIS) if (s.equals(p.abi)) return true;
        return false;
    }

    /** アプリに同梱されているか */
    static boolean bundled(Context c, Pack p) {
        return new File(c.getApplicationInfo().nativeLibraryDir, p.tool).isFile();
    }

    /**
     * ダウンロードした本体を動かすときに前に付けるもの。Android 10 以降は、アプリが書いたファイルを
     * 直接は実行できないので、Android のローダに読み込ませる。それより前は、そのまま実行できる
     */
    static String runPrefix() {
        if (Build.VERSION.SDK_INT < 29) return "";
        return Build.SUPPORTED_64_BIT_ABIS.length > 0 ? "/system/bin/linker64" : "/system/bin/linker";
    }

    /** 入っているものの版 (案内用)。tool → 版 */
    static Map<String, String> versions(Context c) {
        Map<String, String> m = new HashMap<>();
        File f = versionsFile(c);
        if (!f.isFile()) return m;
        try (InputStream in = new FileInputStream(f)) {
            for (String line : new String(Icons.readAll(in), StandardCharsets.UTF_8).split("\n")) {
                int sp = line.indexOf(' ');
                if (sp > 0) m.put(line.substring(0, sp), line.substring(sp + 1));
            }
        } catch (IOException ignored) {
            // 版が分からないだけ
        }
        return m;
    }

    static long size(Context c) {
        return Archive.treeSize(dir(c));
    }

    /** 1 つを削除する。最後の 1 つなら、共有のライブラリも消す */
    static void remove(Context c, Pack p) throws IOException {
        File t = tool(c, p.tool);
        if (t.exists() && !t.delete()) throw new IOException("削除できませんでした");
        Map<String, String> v = versions(c);
        v.remove(p.tool);
        String[] left = binDir(c).list();
        if (left == null || left.length == 0) {
            Archive.deleteTree(dir(c));
            return;
        }
        writeVersions(c, v);
    }

    private static void writeVersions(Context c, Map<String, String> v) throws IOException {
        StringBuilder sb = new StringBuilder();
        for (Map.Entry<String, String> e : v.entrySet()) sb.append(e.getKey()).append(' ').append(e.getValue()).append('\n');
        Glibc.writeText(versionsFile(c), sb.toString());
    }

    // ------------------------------------------------------------------ 入れる

    /**
     * Termux の一覧から本体のパッケージと、要るライブラリの入ったパッケージを取ってきて、照合してから入れる。
     * 入れたあと、動くか (--version) を確かめる。UI スレッド以外で呼ぶ
     */
    static void install(Context c, Pack p, Vm.Progress progress, Amd64.LogSink log) throws IOException {
        String arch = termuxArch();
        if (arch == null) {
            throw new IOException("この端末の CPU (" + (Build.SUPPORTED_ABIS.length > 0 ? Build.SUPPORTED_ABIS[0] : "?")
                    + ") 用のエミュレータは、配布元 (Termux) にありません");
        }
        File work = new File(dir(c), "tmp");
        Archive.deleteTree(work);
        if (!work.mkdirs()) throw new IOException("作業用のフォルダを作れません");
        try {
            log.line("配布元 (Termux, " + arch + ") の一覧を取得しています…");
            Map<String, Map<String, String>> index = parseIndex(gunzip(
                    Vm.fetchSmall(REPO + "/dists/stable/main/binary-" + arch + "/Packages.gz")));
            Map<String, String> top = index.get(p.pkg);
            if (top == null) throw new IOException("配布元の一覧に " + p.pkg + " がありません");
            Resolver r = new Resolver(index, work, libDir(c), (name, info, deb, dest) -> {
                long size = Long.parseLong(info.get("Size").trim());
                log.line("  " + name + " " + info.get("Version") + " を取得しています (" + kb(size) + ")…");
                Vm.download(REPO + "/" + info.get("Filename").replace(":", "%3a"), deb, size,
                        info.get("SHA256").trim(), (m, pc) -> progress.update(name + " " + pc + "%", pc));
                Wine.extractDeb(c, deb, dest);
            });
            File exe = r.unpackTop(p.pkg);
            File bin = new File(exe, PREFIX + "/bin/" + p.bin);
            if (!bin.isFile()) throw new IOException(p.pkg + " の中に " + p.bin + " がありません");
            Map<String, File> libs = r.resolve(bin);
            File lib = libDir(c);
            if (!lib.isDirectory() && !lib.mkdirs()) throw new IOException("保存先を作れません");
            for (Map.Entry<String, File> e : libs.entrySet()) copy(e.getValue(), new File(lib, e.getKey()), false);
            File bd = binDir(c);
            if (!bd.isDirectory() && !bd.mkdirs()) throw new IOException("保存先を作れません");
            File out = tool(c, p.tool);
            copy(bin, out, true);
            Map<String, String> v = versions(c);
            v.put(p.tool, p.pkg + " " + top.get("Version") + " (termux, " + arch + ")");
            writeVersions(c, v);
            log.line("取得したもの: " + r.downloaded + " 個のパッケージ (" + kb(r.bytes) + ")。残したライブラリ "
                    + libs.size() + " 個");
            log.line("動くか確かめます…");
            String ver = check(c, out);
            if (ver == null) {
                out.delete();
                throw new IOException("入れましたが、この端末では動きませんでした");
            }
            log.line(ver);
        } finally {
            Archive.deleteTree(work);
        }
    }

    /** 本体を --version で動かしてみる。動けば 1 行目、動かなければ null */
    private static String check(Context c, File exe) {
        List<String> cmd = new ArrayList<>();
        String pre = runPrefix();
        if (!pre.isEmpty()) cmd.add(pre);
        cmd.add(exe.getAbsolutePath());
        cmd.add("--version");
        try {
            ProcessBuilder pb = new ProcessBuilder(cmd).redirectErrorStream(true);
            pb.environment().put("LD_LIBRARY_PATH", libDir(c).getAbsolutePath());
            pb.environment().remove("LD_PRELOAD");
            Process pr = pb.start();
            pr.getOutputStream().close();
            String out;
            try (InputStream in = pr.getInputStream()) {
                out = new String(Icons.readAll(in), StandardCharsets.UTF_8);
            }
            int code = pr.waitFor();
            String first = out.trim().split("\n", 2)[0];
            return code == 0 && first.toLowerCase(java.util.Locale.ROOT).contains("qemu") ? first : null;
        } catch (IOException | InterruptedException e) {
            return null;
        }
    }

    private static String kb(long n) {
        return n >= 1024 * 1024 ? String.format(java.util.Locale.ROOT, "%.1fMB", n / 1048576.0) : (n / 1024) + "KB";
    }

    /** パッケージを 1 つ取ってきて、照合してから dest に展開する */
    interface Fetcher {
        void fetch(String name, Map<String, String> info, File deb, File dest) throws IOException;
    }

    /**
     * 本体が使うライブラリ (DT_NEEDED) をたどり、それを含むパッケージを、依存 (Depends) の近い順に
     * 必要な分だけ取ってくる。すでに lib/ にあるライブラリは取り直さない
     */
    static final class Resolver {
        private final Map<String, Map<String, String>> index;
        private final File work, have;
        private final Fetcher fetcher;
        private final Map<String, File> unpacked = new HashMap<>();
        /** 見つかったライブラリ: 名前 → 展開した場所の中のファイル */
        private final Map<String, File> available = new HashMap<>();
        private final Set<String> seen = new HashSet<>();
        private final Deque<Object[]> pending = new ArrayDeque<>();
        int downloaded;
        long bytes;

        Resolver(Map<String, Map<String, String>> index, File work, File have, Fetcher fetcher) {
            this.index = index;
            this.work = work;
            this.have = have;
            this.fetcher = fetcher;
        }

        File unpack(String name) throws IOException {
            File x = unpacked.get(name);
            if (x != null) return x;
            Map<String, String> info = index.get(name);
            if (info == null) throw new IOException("配布元の一覧に " + name + " がありません");
            String fn = info.get("Filename");
            if (fn == null || fn.contains("..") || fn.startsWith("/") || info.get("SHA256") == null
                    || info.get("Size") == null) {
                throw new IOException("配布元の一覧の " + name + " の項目がおかしいです");
            }
            x = new File(work, "x-" + name);
            File deb = new File(work, name + ".deb");
            fetcher.fetch(name, info, deb, x);
            bytes += deb.length();
            deb.delete();
            downloaded++;
            unpacked.put(name, x);
            seen.add(name);
            collect(x);
            return x;
        }

        /** 本体のパッケージを展開し、その依存を探す候補に入れる */
        File unpackTop(String name) throws IOException {
            File x = unpack(name);
            for (String d : depends(index.get(name))) pending.add(new Object[]{d, 0});
            return x;
        }

        /** 展開した中の lib/ にあるライブラリを覚える */
        private void collect(File x) {
            File lib = new File(x, PREFIX + "/lib");
            String[] names = lib.list();
            if (names == null) return;
            for (String n : names) {
                if (!n.contains(".so")) continue;
                File f = new File(lib, n);
                if (!available.containsKey(n)) available.put(n, f);
            }
        }

        private void scanNext() throws IOException {
            Object[] e = pending.removeFirst();
            String name = (String) e[0];
            int depth = (Integer) e[1];
            if (seen.contains(name) || !index.containsKey(name) || SKIP.contains(name)) return;
            seen.add(name);
            Map<String, String> info = index.get(name);
            unpack(name);
            if (depth < 6) {
                for (String d : depends(info)) pending.add(new Object[]{d, depth + 1});
            }
        }

        /** bin が使うライブラリを集める (名前 → 実体)。すでに lib/ にあるものは含めない */
        Map<String, File> resolve(File bin) throws IOException {
            Map<String, File> out = new LinkedHashMap<>();
            Deque<String> queue = new ArrayDeque<>(needed(bin));
            Set<String> done = new HashSet<>();
            while (!queue.isEmpty()) {
                String lib = queue.removeFirst();
                if (!done.add(lib) || SYSTEM.contains(lib)) continue;
                if (new File(have, lib).isFile() && !available.containsKey(lib)) continue;
                while (!available.containsKey(lib) && !pending.isEmpty()) scanNext();
                File f = available.get(lib);
                if (f == null) throw new IOException("要るライブラリが配布元に見つかりません: " + lib);
                File real = realFile(f);
                out.put(lib, real);
                queue.addAll(needed(real));
            }
            return out;
        }

        /** リンクなら、たどった先の本物のファイル (展開した中で) */
        private File realFile(File f) throws IOException {
            for (int i = 0; i < 16; i++) {
                String target;
                try {
                    target = android.system.Os.readlink(f.getAbsolutePath());
                } catch (android.system.ErrnoException e) {
                    return f; // リンクではない
                }
                if (target.startsWith("/")) {
                    // Termux の場所を指していれば、展開した中の同じ場所に置き換える
                    int k = target.indexOf("/" + PREFIX + "/");
                    if (k != 0) throw new IOException("ライブラリのリンクが外を指しています: " + f.getName());
                    File root = f;
                    while (root != null && !root.getName().startsWith("x-")) root = root.getParentFile();
                    if (root == null) throw new IOException("ライブラリのリンクをたどれません: " + f.getName());
                    f = new File(root, target.substring(1));
                } else {
                    if (target.contains("..")) throw new IOException("ライブラリのリンクが外を指しています: " + f.getName());
                    f = new File(f.getParentFile(), target);
                }
            }
            if (!f.isFile()) throw new IOException("ライブラリのリンクをたどれません: " + f.getName());
            return f;
        }
    }

    static List<String> needed(File elf) throws IOException {
        return ElfInfo.read(elf).needed;
    }

    static List<String> depends(Map<String, String> info) {
        List<String> out = new ArrayList<>();
        String d = info.get("Depends");
        if (d == null) return out;
        for (String part : d.split(",")) {
            String s = part.trim();
            int bar = s.indexOf('|');
            if (bar >= 0) s = s.substring(0, bar).trim();
            int sp = s.indexOf(' ');
            if (sp >= 0) s = s.substring(0, sp);
            if (!s.isEmpty()) out.add(s);
        }
        return out;
    }

    static byte[] gunzip(byte[] gz) throws IOException {
        try (InputStream in = new GZIPInputStream(new ByteArrayInputStream(gz))) {
            ByteArrayOutputStream bo = new ByteArrayOutputStream();
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) {
                bo.write(buf, 0, n);
                if (bo.size() > 64 * 1024 * 1024) throw new IOException("一覧が大きすぎます");
            }
            return bo.toByteArray();
        }
    }

    /** Debian 形式の一覧 (Packages) を読む。パッケージ名 → 項目 */
    static Map<String, Map<String, String>> parseIndex(byte[] text) {
        Map<String, Map<String, String>> out = new HashMap<>();
        Map<String, String> cur = new HashMap<>();
        for (String line : new String(text, StandardCharsets.UTF_8).split("\n")) {
            if (line.isEmpty()) {
                if (cur.containsKey("Package")) out.put(cur.get("Package"), cur);
                cur = new HashMap<>();
                continue;
            }
            if (line.startsWith(" ") || line.startsWith("\t")) continue;
            int colon = line.indexOf(": ");
            if (colon > 0) cur.put(line.substring(0, colon), line.substring(colon + 2));
        }
        if (cur.containsKey("Package")) out.put(cur.get("Package"), cur);
        return out;
    }

    private static void copy(File from, File to, boolean exec) throws IOException {
        File tmp = new File(to.getPath() + ".new");
        try (InputStream in = new FileInputStream(from); OutputStream os = new FileOutputStream(tmp)) {
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) os.write(buf, 0, n);
        }
        tmp.setReadable(true, false);
        if (exec) tmp.setExecutable(true, false);
        if (!tmp.renameTo(to)) {
            tmp.delete();
            throw new IOException("保存できません: " + to.getName());
        }
    }
}
