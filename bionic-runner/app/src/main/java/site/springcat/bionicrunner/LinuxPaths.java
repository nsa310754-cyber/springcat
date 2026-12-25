package site.springcat.bionicrunner;

import android.content.Context;

import java.io.File;
import java.io.IOException;

/**
 * Linux に近づけるための /root と /opt。Android には無いので、アプリの中の場所につなぐ:
 *   /root = アプリの作業領域 (files/home。コマンドプロンプトの HOME)
 *   /opt  = files/opt
 * エクスプローラーは一番上 (/) にこの 2 つを見せる ({@link FilesActivity})。コマンドプロンプトで動かす
 * プログラムには、補助ライブラリ libbrpath.so (native/brpath.c) を LD_PRELOAD で読み込ませ、
 * ファイルを扱う関数で場所を書き換える (Android 用 = bionic・glibc 用・Box64)。
 * ほかの CPU 用のプログラム (QEMU) には、-L で files/emu-root (中に root・opt のリンク) を渡す。
 * 設定でオフにできる (オフでもエクスプローラーの表示はそのまま)。
 */
final class LinuxPaths {

    private LinuxPaths() {
    }

    static boolean on(Context c) {
        return c.getSharedPreferences("settings", Context.MODE_PRIVATE).getBoolean("linuxPaths", true);
    }

    static void set(Context c, boolean on) {
        c.getSharedPreferences("settings", Context.MODE_PRIVATE).edit().putBoolean("linuxPaths", on).apply();
    }

    private static String canonical(File f) {
        try {
            return f.getCanonicalPath();
        } catch (IOException e) {
            return f.getAbsolutePath();
        }
    }

    static File rootDir(Context c) {
        return new File(c.getFilesDir(), "home");
    }

    static File optDir(Context c) {
        return new File(c.getFilesDir(), "opt");
    }

    /** QEMU の -L に渡す場所。中に root と opt のリンクを置く */
    static File emuRoot(Context c) {
        return new File(c.getFilesDir(), "emu-root");
    }

    /** 場所とリンクを用意する */
    static void prepare(Context c) {
        File root = rootDir(c), opt = optDir(c), emu = emuRoot(c);
        //noinspection ResultOfMethodCallIgnored
        root.mkdirs();
        //noinspection ResultOfMethodCallIgnored
        opt.mkdirs();
        //noinspection ResultOfMethodCallIgnored
        emu.mkdirs();
        link(new File(emu, "root"), canonical(root));
        link(new File(emu, "opt"), canonical(opt));
    }

    private static void link(File at, String target) {
        try {
            String now = null;
            try {
                now = android.system.Os.readlink(at.getAbsolutePath());
            } catch (android.system.ErrnoException ignored) {
                // まだ無い
            }
            if (target.equals(now)) return;
            //noinspection ResultOfMethodCallIgnored
            at.delete();
            android.system.Os.symlink(target, at.getAbsolutePath());
        } catch (android.system.ErrnoException ignored) {
            // 作れなくても、ほかの部分は動く
        }
    }

    /** シェルを起動するときの環境変数 (オフなら空) */
    static java.util.Map<String, String> env(Context c) {
        java.util.Map<String, String> m = new java.util.HashMap<>();
        File lib = new File(c.getApplicationInfo().nativeLibraryDir, "libbrpath.so");
        if (!on(c) || !lib.isFile()) return m;
        prepare(c);
        m.put("BR_ROOT_DIR", canonical(rootDir(c)));
        m.put("BR_OPT_DIR", canonical(optDir(c)));
        m.put("BR_EMU_ROOT", canonical(emuRoot(c)));
        m.put("LD_PRELOAD", lib.getAbsolutePath());
        return m;
    }

    /** シェルの環境 (1 行)。オンなら補助ライブラリを読み込ませる。オフなら外す */
    static String shellExports(Context c) {
        String lib = new File(c.getApplicationInfo().nativeLibraryDir, "libbrpath.so").getAbsolutePath();
        if (!on(c) || !new File(lib).isFile()) {
            return "unset BR_ROOT_DIR BR_OPT_DIR BR_EMU_ROOT; [ \"$LD_PRELOAD\" = " + MainActivity.sq(lib)
                    + " ] && unset LD_PRELOAD";
        }
        prepare(c);
        return "export BR_ROOT_DIR=" + MainActivity.sq(canonical(rootDir(c)))
                + "; export BR_OPT_DIR=" + MainActivity.sq(canonical(optDir(c)))
                + "; export BR_EMU_ROOT=" + MainActivity.sq(canonical(emuRoot(c)))
                + "; export LD_PRELOAD=" + MainActivity.sq(lib);
    }
}
