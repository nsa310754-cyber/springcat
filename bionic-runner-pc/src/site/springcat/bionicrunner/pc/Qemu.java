package site.springcat.bionicrunner.pc;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.TimeUnit;

/**
 * QEMU (PC 全体を真似るプログラム) を探す・入れる。
 *
 * 探す順: 環境変数 BRPC_QEMU_DIR → このアプリが入れた場所 → C:\Program Files\qemu → PATH。
 * 入れるときは、公式に案内されている Windows 用のインストーラを取ってきて SHA-256 で照合し、
 * このアプリの場所 (%LOCALAPPDATA%\BionicRunnerPC\qemu) へ入れる。管理者の確認 (UAC) が出ることがある。
 */
final class Qemu {

    private Qemu() {
    }

    /** QEMU のフォルダ。見つからなければ null。PATH で見つかったときは "" */
    static File dir() {
        String over = System.getenv("BRPC_QEMU_DIR");
        if (over != null && !over.isEmpty() && has(new File(over))) return new File(over);
        if (has(Paths.ownQemu())) return Paths.ownQemu();
        if (Paths.windows()) {
            for (String env : new String[]{"ProgramFiles", "ProgramW6432"}) {
                String pf = System.getenv(env);
                if (pf != null && has(new File(pf, "qemu"))) return new File(pf, "qemu");
            }
        }
        String path = System.getenv("PATH");
        if (path != null) {
            for (String p : path.split(File.pathSeparator)) {
                if (!p.isEmpty() && has(new File(p))) return new File(p);
            }
        }
        return null;
    }

    private static boolean has(File d) {
        return new File(d, exeName("qemu-img")).isFile();
    }

    static boolean found() {
        return dir() != null;
    }

    private static String exeName(String base) {
        return Paths.windows() ? base + ".exe" : base;
    }

    /** qemu-system-○○ の場所。Windows では黒い窓が出ない版 (…w.exe) を使う */
    static String system(Arch a) throws IOException {
        File d = need();
        if (Paths.windows()) {
            File w = new File(d, "qemu-system-" + a.qemu + "w.exe");
            if (w.isFile()) return w.getAbsolutePath();
        }
        File f = new File(d, exeName("qemu-system-" + a.qemu));
        if (!f.isFile()) throw new IOException("この QEMU には " + f.getName() + " が入っていません");
        return f.getAbsolutePath();
    }

    /** 標準入出力を使う (画面の窓を出さない) ときの qemu-system-○○。こちらは …w.exe でない方 */
    static String consoleSystem(Arch a) throws IOException {
        File f = new File(need(), exeName("qemu-system-" + a.qemu));
        if (!f.isFile()) throw new IOException("この QEMU には " + f.getName() + " が入っていません");
        return f.getAbsolutePath();
    }

    static String img() throws IOException {
        return new File(need(), exeName("qemu-img")).getAbsolutePath();
    }

    /** 起動の仕組み (UEFI など) が入っているフォルダ */
    static File share() throws IOException {
        String over = System.getenv("BRPC_QEMU_SHARE");
        if (over != null && !over.isEmpty()) return new File(over);
        File d = need();
        File s = new File(d, "share");
        if (s.isDirectory()) return s;
        File up = new File(d.getParentFile(), "share/qemu");
        if (up.isDirectory()) return up;
        return s;
    }

    static File firmware(String name) throws IOException {
        File f = new File(share(), name);
        if (!f.isFile()) throw new IOException("QEMU に起動の仕組み " + name + " が見つかりません");
        return f;
    }

    private static File need() throws IOException {
        File d = dir();
        if (d == null) throw new IOException("QEMU が入っていません。「QEMU を入れる」を押してください");
        return d;
    }

    /** 版 (qemu-img --version の 1 行目) */
    static String version() {
        try {
            List<String> cmd = new ArrayList<>();
            cmd.add(img());
            cmd.add("--version");
            String out = Run.capture(cmd, 30);
            String first = out.split("\n", 2)[0].trim();
            return first.isEmpty() ? "?" : first;
        } catch (IOException e) {
            return "?";
        }
    }

    /**
     * 取ってきて入れる (Windows だけ)。インストーラは静かに動かす (/S)。管理者の確認が要る作りなら、
     * Windows が確認の窓 (UAC) を出す
     */
    static void install(Fetch.Progress p) throws IOException {
        if (!Paths.windows()) throw new IOException("QEMU を入れるのは Windows のときだけです。ほかの OS では、その OS の方法で入れてください");
        File setup = Fetch.get(Catalog.QEMU, Paths.downloads(), p);
        File target = Paths.ownQemu();
        target.mkdirs();
        // Start-Process は ShellExecute を使うので、管理者の確認が要るインストーラでも動かせる。
        // NSIS の /D= は最後に、引用符なしで書く決まり
        String ps = "Start-Process -Wait -FilePath " + psq(setup.getAbsolutePath())
                + " -ArgumentList " + psq("/S /D=" + target.getAbsolutePath());
        List<String> cmd = new ArrayList<>();
        cmd.add("powershell.exe");
        cmd.add("-NoProfile");
        cmd.add("-NonInteractive");
        cmd.add("-Command");
        cmd.add(ps);
        Process pr = new ProcessBuilder(cmd).redirectErrorStream(true).start();
        try {
            if (!pr.waitFor(30, TimeUnit.MINUTES)) {
                pr.destroyForcibly();
                throw new IOException("インストーラが終わりません");
            }
        } catch (InterruptedException e) {
            throw new IOException("やめました");
        }
        if (!has(target)) {
            throw new IOException("入れられませんでした (確認の窓で「いいえ」を選んだか、インストーラが止まりました)");
        }
    }

    /** PowerShell の単一引用符の文字列 */
    private static String psq(String s) {
        return "'" + s.replace("'", "''") + "'";
    }
}
