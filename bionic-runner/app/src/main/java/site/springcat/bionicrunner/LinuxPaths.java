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
        // Windows・Mac の標準のフォルダ (/root/Windows・/root/Mac)
        StdFolders.ensure(root);
        link(new File(emu, "root"), canonical(root));
        link(new File(emu, "opt"), canonical(opt));
        // 追加機能「Linux のフォルダ一式」: QEMU にも /usr・/etc などを見せる (無いものは本物へ)
        boolean fhs = LinuxFhs.enabled(c);
        if (fhs) LinuxFhs.ensure(c);
        String fd = canonical(LinuxFhs.dir(c));
        for (String n : LinuxFhs.TOP) {
            File at = new File(emu, n);
            if (fhs) {
                link(at, fd + "/" + n);
            } else {
                //noinspection ResultOfMethodCallIgnored
                at.delete();
            }
        }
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

    /** 内部ストレージのプログラムを ./ で動かすときに写す場所 (Android は内部ストレージの中を実行させない) */
    static File execCache(Context c) {
        File d = new File(c.getCacheDir(), "exec");
        //noinspection ResultOfMethodCallIgnored
        d.mkdirs();
        return d;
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
        m.put("BR_MAC_DIR", canonical(StdFolders.mac(rootDir(c))));
        if (LinuxFhs.enabled(c)) m.put("BR_FHS_DIR", canonical(LinuxFhs.dir(c)));
        m.put("BR_NATIVE", c.getApplicationInfo().nativeLibraryDir);
        m.put("BR_EXEC_CACHE", execCache(c).getAbsolutePath());
        File g = glibcLib(c);
        if (g != null) m.put("BR_GLIBC_LIB", g.getAbsolutePath());
        // 擬似 root: /root/Androidsysfile の中への書き込みを専用領域へ入れる
        File pr = PseudoRoot.ensure(c);
        if (pr != null) m.put("BR_PSEUDO_DIR", canonical(pr));
        if (pr != null && PseudoRoot.replacesRoot(c)) m.put("BR_PSEUDO_ONLY", "1");
        if (pr != null && Prefs.pseudoForSu(c)) m.put("BR_PSEUDO_SU", "1");
        return m;
    }

    /**
     * ./a.out のように直接実行した glibc 用のプログラムを動かすための、この端末の CPU 用の glibc の場所
     * (補助ライブラリが見る)。まだ展開していなければ、裏で展開しておく
     */
    static File glibcLib(Context c) {
        String abi = android.os.Build.SUPPORTED_ABIS.length > 0 ? android.os.Build.SUPPORTED_ABIS[0] : null;
        if (Glibc.loaderName(abi) == null) return null;
        if (!Glibc.loader(c, abi).isFile()) {
            final Context app = c.getApplicationContext();
            new Thread(() -> {
                try {
                    Glibc.ensureInstalled(app, abi);
                } catch (java.io.IOException ignored) {
                    // glibc 用のプログラムを ./ で動かせないだけ
                }
            }, "glibc").start();
        }
        return Glibc.libDir(c, abi);
    }

    private static String pseudoExport(Context c) {
        File pr = PseudoRoot.ensure(c);
        if (pr == null) return "; unset BR_PSEUDO_DIR BR_PSEUDO_ONLY BR_PSEUDO_SU";
        // 本物の root の代わりに擬似 root を使う設定なら、sudo・asroot・su も擬似 root にする
        return "; export BR_PSEUDO_DIR=" + MainActivity.sq(canonical(pr))
                + (PseudoRoot.replacesRoot(c) ? "; export BR_PSEUDO_ONLY=1" : "; unset BR_PSEUDO_ONLY")
                // プログラムが su を呼んだら擬似 root を渡す (補助ライブラリが見る)
                + (Prefs.pseudoForSu(c) ? "; export BR_PSEUDO_SU=1" : "; unset BR_PSEUDO_SU");
    }

    /** シェルの環境 (1 行)。オンなら補助ライブラリを読み込ませる。オフなら外す */
    static String shellExports(Context c) {
        String lib = new File(c.getApplicationInfo().nativeLibraryDir, "libbrpath.so").getAbsolutePath();
        if (!on(c) || !new File(lib).isFile()) {
            return "unset BR_ROOT_DIR BR_OPT_DIR BR_EMU_ROOT BR_FHS_DIR BR_MAC_DIR BR_PSEUDO_DIR BR_PSEUDO_ALL BR_PSEUDO_ONLY BR_PSEUDO_SU; [ \"$LD_PRELOAD\" = " + MainActivity.sq(lib)
                    + " ] && unset LD_PRELOAD";
        }
        prepare(c);
        return "export BR_ROOT_DIR=" + MainActivity.sq(canonical(rootDir(c)))
                + "; export BR_OPT_DIR=" + MainActivity.sq(canonical(optDir(c)))
                + "; export BR_EMU_ROOT=" + MainActivity.sq(canonical(emuRoot(c)))
                + "; export LD_PRELOAD=" + MainActivity.sq(lib)
                // Mac のプログラムに見せる /Applications・/Users など (作業領域の Mac フォルダ)
                + "; export BR_MAC_DIR=" + MainActivity.sq(canonical(StdFolders.mac(rootDir(c))))
                + "; export BR_EXEC_CACHE=" + MainActivity.sq(execCache(c).getAbsolutePath())
                + (glibcLib(c) != null ? "; export BR_GLIBC_LIB=" + MainActivity.sq(glibcLib(c).getAbsolutePath()) : "")
                // 擬似 root (設定でオンのときだけ)。BR_PSEUDO_ALL は擬似 root の sudo の中だけで付ける
                + pseudoExport(c) + "; unset BR_PSEUDO_ALL"
                // Linux のフォルダ一式: /usr/bin などをコマンドを探す場所の最後に足す (Android のコマンドが先)
                + (LinuxFhs.enabled(c) ? "; export BR_FHS_DIR=" + MainActivity.sq(canonical(LinuxFhs.dir(c)))
                + "; case \":$PATH:\" in *:/usr/bin:*) ;; *) export PATH=\"$PATH:/usr/local/bin:/usr/bin\" ;; esac"
                : "; unset BR_FHS_DIR");
    }
}
