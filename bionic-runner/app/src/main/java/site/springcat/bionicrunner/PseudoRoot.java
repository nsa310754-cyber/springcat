package site.springcat.bionicrunner;

import android.content.Context;

import java.io.File;
import java.io.IOException;

/**
 * 擬似 root。root が無い端末 (または、銀行アプリなどのために root を外した端末) でも、
 * root のように Android のシステムのファイルを「変えた」状態で使えるようにする。
 *
 * 本物の Android のファイルは決して変えない。設定でオンにすると「擬似 root の専用領域」を作り
 * (内部ストレージの root/Androidsysfile。書けなければアプリの中の files/pseudoroot)、アプリが変えられない場所への書き込みは、そこの同じ場所 (例: /system/etc/hosts →
 * 専用領域/system/etc/hosts) に入れる。読むときは、専用領域にあればそちらを見せる。
 * 見えるのはこのアプリの中 (エクスプローラー・コマンドプロンプト) だけで、ほかのアプリや Android 自身には効かない。
 * 専用領域そのものは削除できない (中の写しは消せる。消すと本物の中身に戻る)。
 */
final class PseudoRoot {

    /** エクスプローラーとコマンドプロンプトで、Android のシステムのファイルを見せる場所 */
    static final String SYS_DIR = "/root/Androidsysfile";

    private PseudoRoot() {
    }

    static boolean on(Context c) {
        return Prefs.pseudoRoot(c);
    }

    /** 本物の root の代わりに擬似 root を使うか (設定。擬似 root と「/root と /opt」もオンのときだけ働く) */
    static boolean replacesRoot(Context c) {
        return Prefs.pseudoRoot(c) && Prefs.rootAsPseudo(c) && LinuxPaths.on(c);
    }

    /** 内部ストレージの root フォルダ (ファイルアプリからも見える)。内部ストレージが無ければ null */
    static File storageRoot() {
        File sd = android.os.Environment.getExternalStorageDirectory();
        return sd == null ? null : new File(sd, "root");
    }

    /** Linux のフォルダの形 (内部ストレージの root フォルダの中に作る) */
    static final String[] LINUX_DIRS = {"bin", "etc", "home", "lib", "opt", "srv", "tmp", "usr", "var"};

    /**
     * 擬似 root の専用領域。内部ストレージの root フォルダ (root/Androidsysfile) に作れればそこ。
     * 内部ストレージに書けない (「全ファイルへのアクセス」が無い) ときは、アプリの中 (files/pseudoroot)
     */
    static File area(Context c) {
        File r = storageRoot();
        if (r != null && (new File(r, "Androidsysfile").isDirectory() || canWrite(r))) return new File(r, "Androidsysfile");
        return new File(c.getFilesDir(), "pseudoroot");
    }

    private static boolean canWrite(File root) {
        File p = root.getParentFile();
        return root.isDirectory() ? root.canWrite() : p != null && p.canWrite();
    }

    /** 専用領域が内部ストレージにあるか */
    static boolean onStorage(Context c) {
        File r = storageRoot();
        return r != null && area(c).getAbsolutePath().equals(new File(r, "Androidsysfile").getAbsolutePath());
    }

    /** 専用領域を作る (オンのときだけ)。作れなければ null */
    static File ensure(Context c) {
        if (!on(c)) return null;
        File a = area(c);
        if (!a.isDirectory() && !a.mkdirs()) {
            a = new File(c.getFilesDir(), "pseudoroot");
            if (!a.isDirectory() && !a.mkdirs()) return null;
        }
        File top = a.getParentFile();
        if (onStorage(c) && top != null) {
            // 内部ストレージの root フォルダ: Linux のフォルダの形も作る (ここに Linux のファイルを置ける)
            for (String d : LINUX_DIRS) new File(top, d).mkdirs();
            note(new File(top, "README-root.txt"), "このフォルダは Bionic Runner の「擬似 root」のフォルダです (root が無い端末用)。\n"
                    + "Androidsysfile … Android のシステムのファイルを擬似 root で変えたときの写し (本物は変わっていません)\n"
                    + "bin・etc・home・usr など … Linux のファイルを置くためのフォルダ\n"
                    + "Androidsysfile は削除しないでください (消すと、擬似 root で変えたものがすべて元に戻ります)。\n");
        }
        note(new File(a, "README-削除しないでください.txt"), "このフォルダは Bionic Runner の「擬似 root」の専用領域です。\n"
                + "Android のシステムのファイルを擬似 root で変えたときの写しが、同じ場所の形で入っています。\n"
                + "本物の Android のファイルは変わっていません。このフォルダは削除しないでください。\n"
                + "変更を元に戻すには、Bionic Runner のエクスプローラーで、その写しを消してください。\n");
        return a;
    }

    private static void note(File f, String text) {
        if (f.isFile()) return;
        try {
            Glibc.writeText(f, text);
        } catch (IOException ignored) {
            // 説明が無くても動く
        }
    }
}
