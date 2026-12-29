package site.springcat.bionicrunner.pc;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * adb (Android の USB デバッグでスマホとつなぐ Google のプログラム) を探す・入れる・使う。
 * 入れるときは Google の配布元から取ってきて SHA-256 で照合し、%LOCALAPPDATA%\BionicRunnerPC\platform-tools に出す。
 */
final class Adb {

    private Adb() {
    }

    /** 1 台のスマホ (serial は adb の番号、state は device・unauthorized など) */
    static final class Device {
        final String serial, state, model;

        Device(String serial, String state, String model) {
            this.serial = serial;
            this.state = state;
            this.model = model;
        }

        @Override
        public String toString() {
            return (model.isEmpty() ? serial : model.replace('_', ' ') + " (" + serial + ")")
                    + ("device".equals(state) ? "" : " — " + stateText(state));
        }
    }

    static String stateText(String s) {
        switch (s) {
            case "unauthorized": return "スマホに出ている「USB デバッグを許可しますか?」で「許可」を押してください";
            case "offline": return "つながりかけています。少し待つか、ケーブルを挿し直してください";
            case "device": return "つながっています";
            default: return s;
        }
    }

    static File ownDir() {
        return new File(Paths.base(), "platform-tools");
    }

    /** 使える adb。BRPC_ADB・アプリが入れたもの・PATH の順。無ければ null */
    static String find() {
        String over = System.getenv("BRPC_ADB");
        if (over != null && !over.isEmpty()) return over;
        File own = new File(ownDir(), Paths.windows() ? "adb.exe" : "adb");
        if (own.isFile()) return own.getAbsolutePath();
        String path = System.getenv("PATH");
        if (path != null) {
            for (String d : path.split(File.pathSeparator)) {
                File f = new File(d, Paths.windows() ? "adb.exe" : "adb");
                if (f.isFile()) return f.getAbsolutePath();
            }
        }
        return null;
    }

    /** Google の配布元から取ってきて、照合してから出す */
    static void install(Fetch.Progress p) throws IOException {
        File zip = Fetch.get(Catalog.PLATFORM_TOOLS, Paths.downloads(), p);
        File dir = ownDir();
        File tmp = new File(dir.getParentFile(), "platform-tools.new");
        deleteTree(tmp);
        try (ZipInputStream z = new ZipInputStream(new java.io.FileInputStream(zip))) {
            ZipEntry e;
            byte[] buf = new byte[1 << 16];
            while ((e = z.getNextEntry()) != null) {
                String name = e.getName().replace('\\', '/');
                if (!name.startsWith("platform-tools/") || name.contains("..")) continue;
                File out = new File(tmp, name.substring("platform-tools/".length()));
                if (e.isDirectory()) {
                    out.mkdirs();
                    continue;
                }
                out.getParentFile().mkdirs();
                try (OutputStream o = new FileOutputStream(out)) {
                    int n;
                    while ((n = z.read(buf)) > 0) o.write(buf, 0, n);
                }
                if (!Paths.windows() && (name.endsWith("/adb") || name.endsWith("/fastboot"))) out.setExecutable(true);
            }
        }
        // 古い adb が動いていると消せないので、止めてから入れ替える
        String old = find();
        if (old != null) {
            try {
                run(old, 10, "kill-server");
            } catch (IOException ignored) {
                // 動いていない
            }
        }
        deleteTree(dir);
        if (!tmp.renameTo(dir)) throw new IOException("adb を置けませんでした: " + dir);
    }

    private static void deleteTree(File f) {
        File[] l = f.listFiles();
        if (l != null) for (File c : l) deleteTree(c);
        //noinspection ResultOfMethodCallIgnored
        f.delete();
    }

    static String run(String adb, int seconds, String... args) throws IOException {
        List<String> cmd = new ArrayList<>();
        cmd.add(adb);
        cmd.addAll(Arrays.asList(args));
        return Run.capture(cmd, seconds);
    }

    /** つながっているスマホ */
    static List<Device> devices(String adb) throws IOException {
        String out = run(adb, 30, "devices", "-l");
        List<Device> l = new ArrayList<>();
        for (String line : out.split("\\r?\\n")) {
            line = line.trim();
            if (line.isEmpty() || line.startsWith("List of") || line.startsWith("*")) continue;
            String[] f = line.split("\\s+");
            if (f.length < 2) continue;
            String model = "";
            for (String x : f) if (x.startsWith("model:")) model = x.substring(6);
            l.add(new Device(f[0], f[1], model));
        }
        return l;
    }

    /** PC の空いている番号から、スマホの中の Bionic Runner の待ち受けにつなぐ。PC の番号を返す */
    static int forward(String adb, String serial) throws IOException {
        String out = run(adb, 20, "-s", serial, "forward", "tcp:0", "localabstract:" + Link.SOCKET).trim();
        try {
            return Integer.parseInt(out.split("\\s+")[0]);
        } catch (NumberFormatException e) {
            throw new IOException("adb forward がうまくいきません: " + out);
        }
    }

    static void removeForward(String adb, String serial, int port) {
        try {
            run(adb, 10, "-s", serial, "forward", "--remove", "tcp:" + port);
        } catch (IOException ignored) {
            // もう無い
        }
    }
}
