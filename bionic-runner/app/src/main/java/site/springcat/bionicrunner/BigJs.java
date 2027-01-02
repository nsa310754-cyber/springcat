package site.springcat.bionicrunner;

import android.content.Context;

/**
 * 追加機能 →「拡張 HTML・JS・JSX (とても大きな数)」。
 *
 * 拡張子 .bhtml・.bjs・.bjsx のファイルを、数が Infinity にならない (1e200 * 1e200 が 1e+400 になる)
 * JavaScript で動かす。中身は assets/run/bignum.js (大きな数の計算と、ソースの書き換え) で、アプリに
 * 入っているのでダウンロードは無い。「入れる」はこの機能をオンにするだけ。
 */
final class BigJs {

    private BigJs() {
    }

    static boolean enabled(Context c) {
        return c.getSharedPreferences("settings", Context.MODE_PRIVATE).getBoolean("bigJs", false);
    }

    static void setEnabled(Context c, boolean on) {
        c.getSharedPreferences("settings", Context.MODE_PRIVATE).edit().putBoolean("bigJs", on).apply();
    }

    /** その言語が、この追加機能を必要とするか */
    static boolean needs(Lang lang) {
        return lang != null && (lang.id.equals("bhtml") || lang.id.equals("bjs") || lang.id.equals("bjsx"));
    }

    static final String NOT_INSTALLED = "拡張 HTML・JS・JSX (とても大きな数) は入っていません。"
            + "x11 addons (追加機能) の「プログラミング言語」で入れてください (ダウンロードはありません)";
}
