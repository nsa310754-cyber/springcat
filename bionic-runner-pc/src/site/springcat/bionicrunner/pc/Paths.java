package site.springcat.bionicrunner.pc;

import java.io.File;

/** このアプリが使う場所。Windows では %LOCALAPPDATA%\BionicRunnerPC、ほかでは ~/.bionicrunner-pc */
final class Paths {

    private Paths() {
    }

    static boolean windows() {
        return System.getProperty("os.name", "").toLowerCase().startsWith("windows");
    }

    static File base() {
        String over = System.getenv("BRPC_HOME");
        if (over != null && !over.isEmpty()) return mk(new File(over));
        String local = System.getenv("LOCALAPPDATA");
        if (windows() && local != null && !local.isEmpty()) return mk(new File(local, "BionicRunnerPC"));
        return mk(new File(System.getProperty("user.home"), ".bionicrunner-pc"));
    }

    /** 取ってきたもの (ISO・QEMU のインストーラなど) */
    static File downloads() {
        return mk(new File(base(), "downloads"));
    }

    /** 仮想マシンの置き場所 (1 台に 1 つのフォルダ) */
    static File vms() {
        return mk(new File(base(), "vms"));
    }

    /** アプリが入れる QEMU の場所 */
    static File ownQemu() {
        return new File(base(), "qemu");
    }

    static File settings() {
        return new File(base(), "settings.properties");
    }

    private static File mk(File f) {
        f.mkdirs();
        return f;
    }
}
