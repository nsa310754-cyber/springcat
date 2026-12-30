package site.springcat.bionicrunner;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * エクスプローラーのファイル操作。まず root のシェル (RootSession) で試し、それで出来なければ
 * アプリ自身の権限で行う。root が無い端末や、root のシェルが内部ストレージやアプリの作業領域に
 * 入れない端末でも、アプリが読み書きできる場所 (「全ファイルへのアクセス」を許可した内部ストレージ、
 * SD カード、アプリの作業領域、誰でも読めるシステムのファイル) は扱えるようにするため。
 * Android の API は使っていないので、PC 上の JVM でも単体で検証できる。
 */
final class FileOps {

    private interface Action {
        void run() throws IOException;
    }

    private final RootSession root;
    /** root のシェルを起動できたか (できていなければ最初からアプリの権限だけで行う) */
    private volatile boolean rootStarted;

    /** @param root 使わない (アプリの権限だけで行う) なら null */
    FileOps(RootSession root) {
        this.root = root;
    }

    void setRootStarted(boolean started) {
        rootStarted = started;
    }

    // ------------------------------------------------------------ 擬似 root

    /** 擬似 root の専用領域 (null なら擬似 root はオフ) と、アプリの作業領域 (files) */
    private volatile File pseudo;
    private volatile String appFiles;

    /**
     * 擬似 root をオン (area が null でなければ) にする。オンのときは、アプリが変えられない場所 (Android の
     * システムやほかのアプリの領域) への書き込み・作成を、本物ではなく専用領域の中の同じ場所へ入れる。
     * 読むときは、専用領域にあればそちらを見せる。本物の Android のファイルは決して変えない
     */
    void setPseudo(File area, String appFilesDir) {
        pseudo = area;
        appFiles = appFilesDir;
    }

    /** 擬似 root で、その場所の代わりに使う専用領域の中の場所。代わりにしない (本物を使う) なら null */
    File pseudoFor(String path) {
        File area = pseudo;
        if (area == null || path == null || !path.startsWith("/")) return null;
        String c = canon(path);
        if (RootSession.isEditable(c, appFiles)) return null; // アプリが本当に変えられる場所は、そのまま
        String a = area.getAbsolutePath();
        if (c.equals(a) || c.startsWith(a + "/")) return null;
        for (String skip : new String[]{"/proc", "/sys", "/dev"}) {
            if (c.equals(skip) || c.startsWith(skip + "/")) return null;
        }
        return new File(area, c.substring(1));
    }

    /**
     * dir がこのアプリの領域 (/data/user/0/<パッケージ> など) の上のフォルダなら、次のフォルダの名前を一覧に足す。
     * 一覧を読めなかった (null) なら、その名前だけの一覧を作る
     */
    private RootSession.Listing addAppChain(String dir, RootSession.Listing l) {
        String files = appFiles;
        if (files == null) return l;
        String data = new File(files).getParent();
        if (data == null) return l;
        String pkg = new File(data).getName();
        String d = canon(dir);
        List<String> paths = new ArrayList<>(Arrays.asList(data, "/data/data/" + pkg, "/data/user/0/" + pkg));
        for (String target : paths) {
            if (!target.startsWith(d.equals("/") ? "/" : d + "/")) continue;
            String rest = target.substring(d.equals("/") ? 1 : d.length() + 1);
            String name = rest.contains("/") ? rest.substring(0, rest.indexOf('/')) : rest;
            if (name.isEmpty()) continue;
            if (l == null) {
                l = new RootSession.Listing();
                l.path = d;
            }
            boolean have = false;
            for (RootSession.Entry e : l.entries) if (e.name.equals(name)) have = true;
            if (have) continue;
            RootSession.Entry e = new RootSession.Entry();
            e.name = name;
            e.type = "directory";
            l.entries.add(e);
        }
        return l;
    }

    /** Android の標準のシステムのファイル (フォルダごと)。在るものだけを出す */
    private static final java.util.Map<String, String[]> STANDARD = new java.util.HashMap<>();

    static {
        STANDARD.put("/", new String[]{"acct", "apex", "bin", "bugreports", "cache", "config", "d", "data", "data_mirror",
                "debug_ramdisk", "dev", "etc", "init", "init.environ.rc", "linkerconfig", "lost+found", "metadata", "mnt",
                "odm", "odm_dlkm", "oem", "postinstall", "proc", "product", "sdcard", "second_stage_resources", "storage",
                "sys", "system", "system_dlkm", "system_ext", "vendor", "vendor_dlkm", "efs", "persist", "firmware",
                "cust", "prism", "optics", "carrier", "my_product", "my_bigball", "my_carrier", "my_company",
                "my_engineering", "my_heytap", "my_manifest", "my_preload", "my_region", "my_stock", "my_version",
                "mi_ext", "init.rc", "ueventd.rc", "default.prop", "property_contexts", "file_contexts.bin", "sepolicy"});
        STANDARD.put("/data", new String[]{"adb", "anr", "apex", "app", "app-asec", "app-lib", "app-private",
                "app-staging", "backup", "bootchart", "cache", "dalvik-cache", "data", "drm", "fonts", "gsi",
                "incremental", "local", "lost+found", "media", "mediadrm", "misc", "misc_ce", "misc_de", "nfc",
                "ota", "ota_package", "per_boot", "preloads", "property", "resource-cache", "rollback",
                "rollback-history", "rollback-observer", "server_configurable_flags", "ss", "system", "system_ce",
                "system_de", "tombstones", "unencrypted", "user", "user_de", "vendor", "vendor_ce", "vendor_de"});
        STANDARD.put("/data/local", new String[]{"tmp", "traces"});
        STANDARD.put("/data/user", new String[]{"0"});
        STANDARD.put("/data/user_de", new String[]{"0"});
        STANDARD.put("/data/media", new String[]{"0"});
        STANDARD.put("/data/misc", new String[]{"adb", "apexdata", "bluetooth", "keystore", "net", "profiles",
                "shared_relro", "user", "wifi", "logd", "update_engine"});
        STANDARD.put("/data/system", new String[]{"packages.xml", "packages.list", "users", "dropbox", "usagestats",
                "netstats", "procstats", "sync", "graphicsstats"});
        STANDARD.put("/storage", new String[]{"emulated", "self"});
        STANDARD.put("/storage/emulated", new String[]{"0"});
        STANDARD.put("/mnt", new String[]{"asec", "expand", "media_rw", "obb", "pass_through", "runtime", "secure",
                "user", "vendor", "installer", "androidwritable", "product", "sdcard", "appfuse"});
        STANDARD.put("/system", new String[]{"apex", "app", "bin", "etc", "fonts", "framework", "lib", "lib64",
                "media", "priv-app", "product", "system_ext", "usr", "xbin", "build.prop"});
        STANDARD.put("/vendor", new String[]{"app", "bin", "etc", "firmware", "lib", "lib64", "overlay", "build.prop"});
        STANDARD.put("/dev", new String[]{"block", "null", "zero", "random", "urandom", "tty", "ashmem", "binder",
                "hwbinder", "vndbinder", "kmsg", "pts", "socket", "input", "graphics", "snd"});
        STANDARD.put("/proc", new String[]{"self", "cpuinfo", "meminfo", "version", "uptime", "loadavg", "mounts",
                "filesystems", "stat", "sys", "net", "cmdline"});
    }

    /** マウントされている場所 (/proc/self/mountinfo。アプリから読める)。一度だけ読む */
    private static java.util.List<String> mountPoints;

    private static synchronized java.util.List<String> mountPoints() {
        if (mountPoints != null) return mountPoints;
        java.util.List<String> out = new ArrayList<>();
        try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader("/proc/self/mountinfo"))) {
            String line;
            while ((line = r.readLine()) != null) {
                String[] f = line.split(" ");
                if (f.length > 4) out.add(f[4].replace("\\040", " "));
            }
        } catch (IOException ignored) {
            // 読めない端末: 表の名前だけを使う
        }
        mountPoints = out;
        return out;
    }

    /** dir の中にあるはずの標準の名前とマウントされている場所を、在るものだけ一覧に足す */
    private RootSession.Listing addStandard(String dir, RootSession.Listing l) {
        String d = canon(dir);
        java.util.Set<String> names = new java.util.LinkedHashSet<>();
        String[] std = STANDARD.get(d);
        if (std != null) names.addAll(Arrays.asList(std));
        String pre = d.equals("/") ? "/" : d + "/";
        for (String m : mountPoints()) {
            if (!m.startsWith(pre) || m.length() <= pre.length()) continue;
            String rest = m.substring(pre.length());
            names.add(rest.contains("/") ? rest.substring(0, rest.indexOf('/')) : rest);
        }
        if (names.isEmpty()) return l;
        java.util.Set<String> have = new java.util.HashSet<>();
        if (l != null) for (RootSession.Entry e : l.entries) have.add(e.name);
        for (String n : names) {
            if (n.isEmpty() || have.contains(n)) continue;
            File f = new File(pre + n);
            // 中を読めなくても、在ることは stat (exists) で分かることが多い。マウントの場所は在るものとして出す
            boolean mounted = mountPoints().contains(pre + n);
            if (!f.exists() && !mounted) continue;
            if (l == null) {
                l = new RootSession.Listing();
                l.path = d;
            }
            RootSession.Entry e = new RootSession.Entry();
            e.name = n;
            boolean link = false;
            try {
                link = !f.getCanonicalPath().equals(f.getAbsolutePath());
            } catch (Exception ignored) {
                // 分からなければリンクでないとみなす
            }
            e.type = link ? "symbolic link" : f.isFile() ? "regular file" : "directory";
            e.size = f.isFile() ? f.length() : 0;
            e.mtime = f.lastModified() / 1000;
            l.entries.add(e);
            have.add(n);
        }
        return l;
    }

    /** 専用領域そのもの (と、それを含む上のフォルダ) は、消したり移したりできない */
    private void guardArea(String path) throws IOException {
        if (path == null || canon(path).equals("/")) throw new IOException("一番上 (/) は削除・移動できません");
        File area = pseudo;
        if (area == null) return;
        String c = canon(path), a = area.getAbsolutePath();
        if (a.equals(c) || a.startsWith(c.endsWith("/") ? c : c + "/")) {
            throw new IOException("擬似 root の専用領域は削除できません (削除厳禁)");
        }
    }

    /** リンクをたどった場所 (まだ無い部分は、そのままつなげる) */
    static String canon(String path) {
        File f = new File(path);
        StringBuilder rest = new StringBuilder();
        while (f != null && !f.exists()) {
            rest.insert(0, "/" + f.getName());
            f = f.getParentFile();
        }
        if (f == null) return path;
        try {
            String base = f.getCanonicalPath();
            return base.equals("/") && rest.length() > 0 ? rest.toString() : base + rest;
        } catch (IOException e) {
            return path;
        }
    }

    private static void parentDirs(File f) throws IOException {
        File p = f.getParentFile();
        if (p != null && !p.isDirectory() && !p.mkdirs()) throw new IOException("専用領域にフォルダを作れませんでした");
    }

    /** 専用領域にあれば、その場所。無ければ元の場所 (読むとき・写すときの元) */
    private String effective(String path) {
        File o = pseudoFor(path);
        return o != null && o.exists() ? o.getAbsolutePath() : path;
    }

    private boolean useRoot() {
        return root != null && rootStarted;
    }

    /** フォルダの中身。どちらの方法でも開けなければ null */
    RootSession.Listing list(String dir) {
        RootSession.Listing real = list0(dir);
        File o = pseudoFor(dir);
        // root が無いと /data などは中を見られない。このアプリの領域までは、たどれるように名前を足す
        real = addAppChain(dir, real);
        // root が無いと / や /data は一覧を読めない。Android の標準のシステムのファイルと、マウントされている場所を
        // 名前で調べて (stat で在るか確かめて) 足す
        real = addStandard(dir, real);
        // 擬似 root: 中を見られない場所も、空のフォルダとして開ける (作ったものは専用領域に入る)
        if (real == null && o != null && new File(canon(dir)).exists()) {
            real = new RootSession.Listing();
            real.path = canon(dir);
        }
        if (o == null || !o.isDirectory()) return real;
        // 擬似 root: 専用領域の中身を重ねる (同じ名前は専用領域の側を見せる)
        RootSession.Listing over = localList(o.getAbsolutePath());
        if (over == null) return real;
        if (real == null) {
            real = new RootSession.Listing();
            real.path = canon(dir);
        }
        for (RootSession.Entry e : over.entries) {
            e.pseudo = true;
            for (int i = 0; i < real.entries.size(); i++) {
                if (real.entries.get(i).name.equals(e.name)) {
                    real.entries.remove(i);
                    break;
                }
            }
            real.entries.add(e);
        }
        return real;
    }

    private RootSession.Listing list0(String dir) {
        if (useRoot()) {
            try {
                RootSession.Listing l = root.list(dir);
                if (l != null) return l;
            } catch (IOException ignored) {
                // 下でアプリの権限で試す
            }
        }
        return localList(dir);
    }

    byte[] read(String file, int limit) throws IOException {
        File o = pseudoFor(file);
        if (o != null && o.exists()) return localRead(o.getAbsolutePath(), limit);
        IOException first = null;
        if (useRoot()) {
            try {
                return root.read(file, limit);
            } catch (IOException e) {
                first = e;
            }
        }
        try {
            return localRead(file, limit);
        } catch (IOException e) {
            throw first != null ? first : e;
        }
    }

    void write(final String file, final byte[] data) throws IOException {
        File o = pseudoFor(file);
        if (o != null) {
            parentDirs(o);
            localWrite(o.getAbsolutePath(), data);
            return;
        }
        either(() -> root.write(file, data), () -> localWrite(file, data));
    }

    void makeDir(final String path) throws IOException {
        File o = pseudoFor(path);
        if (o != null) {
            requireAbsent(o);
            requireAbsent(new File(path));
            parentDirs(o);
            if (!o.mkdir()) throw new IOException("フォルダを作成できませんでした");
            return;
        }
        either(() -> root.makeDir(path), () -> {
            File f = new File(path);
            requireAbsent(f);
            if (!f.mkdir()) throw new IOException("フォルダを作成できませんでした");
        });
    }

    void makeFile(final String path) throws IOException {
        File o = pseudoFor(path);
        if (o != null) {
            requireAbsent(o);
            requireAbsent(new File(path));
            parentDirs(o);
            if (!o.createNewFile()) throw new IOException("ファイルを作成できませんでした");
            return;
        }
        either(() -> root.makeFile(path), () -> {
            File f = new File(path);
            requireAbsent(f);
            if (!f.createNewFile()) throw new IOException("ファイルを作成できませんでした");
        });
    }

    void move(final String from, final String to) throws IOException {
        // Windows・Mac の標準のフォルダは、移すことも名前を変えることもできない
        StdFolders.check(from);
        guardArea(from);
        File of = pseudoFor(from), ot = pseudoFor(to);
        if (of != null || ot != null) {
            // 擬似 root: 本物の Android のファイルは動かさない。専用領域のものだけを動かす
            if (of != null && !of.exists()) throw new IOException("本物の Android のファイルは移せません (コピーはできます)");
            File src = of != null ? of : new File(from);
            File dst = ot != null ? ot : new File(to);
            requireAbsent(dst);
            parentDirs(dst);
            if (!src.renameTo(dst)) {
                copyTree(src, dst);
                deleteTree(src);
            }
            return;
        }
        either(() -> root.move(from, to), () -> {
            File src = new File(from), dst = new File(to);
            requireAbsent(dst);
            if (src.renameTo(dst)) return;
            // 別の保存先へは名前の付け替えで移せないので、コピーしてから元を消す
            copyTree(src, dst);
            deleteTree(src);
        });
    }

    void copy(final String from0, final String to) throws IOException {
        final String from = effective(from0);
        File ot = pseudoFor(to);
        if (ot != null) {
            requireAbsent(ot);
            parentDirs(ot);
            copyTree(new File(from), ot);
            return;
        }
        either(() -> root.copy(from, to), () -> {
            File dst = new File(to);
            requireAbsent(dst);
            copyTree(new File(from), dst);
        });
    }

    void delete(final String path) throws IOException {
        StdFolders.check(path);
        guardArea(path);
        File o = pseudoFor(path);
        if (o != null) {
            if (!o.exists()) {
                throw new IOException("本物の Android のファイルは消せません (擬似 root で作った・変えたものだけ消せます)");
            }
            deleteTree(o); // 専用領域の写しを消すと、本物の中身が見えるようになる
            return;
        }
        either(() -> root.delete(path), () -> deleteTree(new File(path)));
    }

    // ------------------------------------------------------------ 圧縮と解凍

    /** root のシェルを経由して圧縮・解凍するときに使う、アプリ自身の一時置き場 */
    private File stageDir;

    void setStageDir(File dir) {
        stageDir = dir;
    }

    /**
     * sources (同じフォルダにあるファイルやフォルダ) を 1 つの圧縮ファイル dest にまとめる。
     * まずアプリの権限で行い、読み書きできない場所なら root のシェルで一時置き場へ写してから行う。
     * kind は {@link Archive#KINDS} のどれか。password が空でなければ暗号化する (zip と 7z のみ)。
     */
    void compress(List<String> sources0, String dest0, String kind, char[] password)
            throws IOException {
        // 擬似 root: 元は専用領域の写しがあればそれを、作るものは専用領域に入れる
        List<String> sources = new ArrayList<>();
        for (String x : sources0) sources.add(effective(x));
        File po = pseudoFor(dest0);
        if (po != null) parentDirs(po);
        String dest = po != null ? po.getAbsolutePath() : dest0;
        File out = new File(dest);
        IOException first;
        try {
            requireAbsent(out);
            List<File> files = new ArrayList<>();
            for (String s : sources) files.add(new File(s));
            Archive.create(files, out, kind, password);
            return;
        } catch (IOException e) {
            first = e;
            if (out.isFile() && !"同じ名前のものが既にあります".equals(e.getMessage())) out.delete();
        }
        if (!useRoot() || stageDir == null) throw first;
        File stage = newStage();
        try {
            File in = new File(stage, "in");
            if (!in.mkdirs()) throw first;
            openToRoot(stage);
            List<File> files = new ArrayList<>();
            for (String s : sources) {
                root.run("cp -R -- " + RootSession.sq(s) + " " + RootSession.sq(in.getPath() + "/"));
                files.add(new File(in, new File(s).getName()));
            }
            root.run("chmod -R a+rX -- " + RootSession.sq(in.getPath()));
            File packed = new File(stage, "out");
            Archive.create(files, packed, kind, password);
            packed.setReadable(true, false);
            root.run(RootSession.notExists(dest) + " && cp -- " + RootSession.sq(packed.getPath())
                    + " " + RootSession.sq(dest));
        } finally {
            dropStage(stage);
        }
    }

    /**
     * 圧縮ファイル archive を解凍して dest に置く。tar や zip なら dest はフォルダになり、
     * 圧縮されただけの 1 個のファイル (.gz など) なら dest はそのファイルになる。
     */
    void extract(String archive, String dest) throws IOException {
        extract(archive, dest, null);
    }

    /**
     * password はパスワード付きの zip 用。要るのに無い、または違うときは
     * {@link ZipCrypt.PasswordException} (呼び出し側で尋ね直す)。
     */
    void extract(String archive0, String dest0, char[] password) throws IOException {
        String archive = effective(archive0);
        File po = pseudoFor(dest0);
        if (po != null) parentDirs(po);
        String dest = po != null ? po.getAbsolutePath() : dest0;
        File src = new File(archive), out = new File(dest);
        IOException first;
        // 途中のものは隣の隠しフォルダに作り、出来上がってから目的の名前にする
        File tmp = new File(out.getParentFile(), ".br-extract-" + System.nanoTime());
        try {
            requireAbsent(out);
            File made = unpack(src, tmp, out.getName(), password);
            if (!made.renameTo(out)) throw new IOException("作成できません: " + out.getName());
            return;
        } catch (ZipCrypt.PasswordException e) {
            throw e; // 読めてはいる。root 経由でやり直しても同じなので、そのまま伝える
        } catch (IOException e) {
            first = e;
        } finally {
            Archive.deleteTree(tmp);
        }
        if (!useRoot() || stageDir == null) throw first;
        File stage = newStage();
        try {
            if (!stage.mkdirs()) throw first;
            openToRoot(stage);
            File copy = new File(stage, "src");
            root.run("cp -- " + RootSession.sq(archive) + " " + RootSession.sq(copy.getPath())
                    + " && chmod a+r -- " + RootSession.sq(copy.getPath()));
            File made = unpack(copy, new File(stage, "out"), out.getName(), password);
            root.run("chmod -R a+rX -- " + RootSession.sq(made.getPath()) + "; "
                    + RootSession.notExists(dest) + " && cp -R -- " + RootSession.sq(made.getPath())
                    + " " + RootSession.sq(dest));
        } finally {
            dropStage(stage);
        }
    }

    /** src を tmp の中へ展開し、出来たもの (フォルダか、1 個のファイル) を返す */
    private static File unpack(File src, File tmp, String name, char[] password)
            throws IOException {
        Archive.Format format;
        try {
            format = Archive.detect(src);
        } catch (IOException e) {
            throw new IOException("読み込めませんでした (権限がありません)");
        }
        if (format == Archive.Format.NONE) {
            throw new IOException(Archive.isWindowsExe(src)
                    ? "この exe は自己解凍形式でもインストーラーでもないので、解凍できません"
                    + " (Windows 用のプログラムを Linux 用に変換することもできません)"
                    : "圧縮ファイルではありません");
        }
        if (format == Archive.Format.UNSUPPORTED) {
            throw new IOException("この圧縮形式 (7z / rar / zstd) は解凍できません");
        }
        File root = new File(tmp, "x");
        Archive.Result r;
        try {
            r = Archive.extract(src, format, root, name, password);
        } catch (java.io.EOFException | java.util.zip.ZipException e) {
            throw new IOException("圧縮ファイルが壊れているか、途中で切れています");
        }
        return r.tree ? root : r.files.get(0).file;
    }

    private File newStage() {
        return new File(stageDir, "br-stage-" + System.nanoTime());
    }

    /** root のシェル (別の利用者) が一時置き場に出入りできるようにする */
    private static void openToRoot(File stage) {
        stage.setReadable(true, false);
        stage.setWritable(true, false);
        stage.setExecutable(true, false);
    }

    /** 一時置き場を消す。root が作ったものはアプリからは消せないので、root のシェルにも消させる */
    private void dropStage(File stage) {
        try {
            root.run("rm -rf -- " + RootSession.sq(stage.getPath()));
        } catch (IOException ignored) {
            // 下でアプリの権限でも消す
        }
        Archive.deleteTree(stage);
    }

    /** root で試し、失敗したらアプリの権限で試す。両方失敗したら、後者の理由を伝える */
    private void either(Action viaRoot, Action local) throws IOException {
        if (useRoot()) {
            try {
                viaRoot.run();
                return;
            } catch (IOException ignored) {
                // 下でアプリの権限で試す
            }
        }
        local.run();
    }

    // -------------------------------------------------------- アプリの権限での操作

    private static void requireAbsent(File f) throws IOException {
        if (f.exists()) throw new IOException("同じ名前のものが既にあります");
    }

    private static RootSession.Listing localList(String dir) {
        File d = new File(dir);
        File[] files = d.listFiles();
        if (files == null) return null; // フォルダでない、または読む権限が無い
        RootSession.Listing l = new RootSession.Listing();
        try {
            l.path = d.getCanonicalPath();
        } catch (IOException e) {
            l.path = d.getAbsolutePath();
        }
        Arrays.sort(files);
        for (File f : files) {
            RootSession.Entry e = new RootSession.Entry();
            e.name = f.getName();
            e.type = f.isDirectory() ? "directory" : f.isFile() ? "regular file" : "other";
            e.size = f.length();
            e.mtime = f.lastModified() / 1000;
            l.entries.add(e);
        }
        return l;
    }

    private static byte[] localRead(String file, int limit) throws IOException {
        File f = new File(file);
        if (f.isDirectory()) throw new IOException("フォルダは開けません");
        try (InputStream in = new FileInputStream(f)) {
            byte[] buf = new byte[limit];
            int total = 0;
            while (total < limit) {
                int n = in.read(buf, total, limit - total);
                if (n < 0) break;
                total += n;
            }
            return Arrays.copyOf(buf, total);
        } catch (IOException e) {
            throw new IOException("読み込めませんでした (権限がありません)");
        }
    }

    private static void localWrite(String file, byte[] data) throws IOException {
        try (OutputStream out = new FileOutputStream(file)) {
            out.write(data);
        } catch (IOException e) {
            throw new IOException("書き込めませんでした (権限がありません)");
        }
    }

    private static void copyTree(File src, File dst) throws IOException {
        if (src.isDirectory()) {
            if (!dst.mkdir()) throw new IOException("フォルダを作成できませんでした: " + dst.getName());
            File[] kids = src.listFiles();
            if (kids == null) throw new IOException("読み込めませんでした: " + src.getName());
            for (File k : kids) copyTree(k, new File(dst, k.getName()));
            return;
        }
        try (InputStream in = new FileInputStream(src); OutputStream out = new FileOutputStream(dst)) {
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        } catch (IOException e) {
            throw new IOException("コピーできませんでした: " + src.getName());
        }
    }

    private static void deleteTree(File f) throws IOException {
        File[] kids = f.isDirectory() ? f.listFiles() : null;
        if (kids != null) for (File k : kids) deleteTree(k);
        if (!f.delete() && f.exists()) throw new IOException("削除できませんでした: " + f.getName());
    }
}
