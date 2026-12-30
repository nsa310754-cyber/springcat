package site.springcat.bionicrunner;

import android.content.Context;

import java.io.File;
import java.io.IOException;

/**
 * 擬似 root。root が無い端末 (または、銀行アプリなどのために root を外した端末) でも、
 * root のように Android のシステムのファイルを「変えた」状態で使えるようにする。
 *
 * 本物の Android のファイルは決して変えない。設定でオンにすると、アプリの中に「擬似 root の専用領域」
 * (files/pseudoroot) を作り、アプリが変えられない場所への書き込みは、そこの同じ場所 (例: /system/etc/hosts →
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

    /** 専用領域 (オフでも場所は同じ) */
    static File area(Context c) {
        return new File(c.getFilesDir(), "pseudoroot");
    }

    /** 専用領域を作る (オンのときだけ)。作れなければ null */
    static File ensure(Context c) {
        if (!on(c)) return null;
        File a = area(c);
        if (!a.isDirectory() && !a.mkdirs()) return null;
        File note = new File(a, "README-削除しないでください.txt");
        if (!note.isFile()) {
            try {
                Glibc.writeText(note, "このフォルダは Bionic Runner の「擬似 root」の専用領域です。\n"
                        + "Android のシステムのファイルを擬似 root で変えたときの写しが、同じ場所の形で入っています。\n"
                        + "本物の Android のファイルは変わっていません。このフォルダは削除しないでください。\n"
                        + "変更を元に戻すには、エクスプローラーでその写しを消してください。\n");
            } catch (IOException ignored) {
                // 説明が無くても動く
            }
        }
        return a;
    }
}
