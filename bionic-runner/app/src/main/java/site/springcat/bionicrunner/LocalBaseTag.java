package site.springcat.bionicrunner;

import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * HTML の中の &lt;localbase&gt;…&lt;/localbase&gt; を読む (Android の部品は使わない)。
 *
 *   &lt;localbase&gt;
 *   pass: 123456
 *   rule {}
 *   &lt;/localbase&gt;
 *
 * - pass: の値が合言葉 (前後の空白は無視。大文字と小文字は区別する)。pass: input なら、ページを開いたときに入力欄を出す
 * - pass が無いか空なら通信しない
 * - タグは HTML から取り除く (画面に出さない)。行番号がずれないよう、同じ数の改行に置き換える
 * - タグがいくつかあれば、最初のものを使い、すべて取り除く
 */
final class LocalBaseTag {

    enum Mode { OFF, FIXED, INPUT }

    private static final Pattern TAG = Pattern.compile("<localbase\\b[^>]*>([\\s\\S]*?)</localbase\\s*>",
            Pattern.CASE_INSENSITIVE);
    private static final Pattern PASS = Pattern.compile("^[ \\t]*pass[ \\t]*:(.*)$", Pattern.MULTILINE);
    private static final Pattern RULE = Pattern.compile("\\brule[ \\t]*\\{([\\s\\S]*)\\}");

    final Mode mode;
    /** 合言葉 (mode が FIXED のときだけ) */
    final String pass;
    final LocalBaseRule rule;
    /** タグを取り除いた HTML */
    final String html;

    private LocalBaseTag(Mode mode, String pass, LocalBaseRule rule, String html) {
        this.mode = mode;
        this.pass = pass;
        this.rule = rule;
        this.html = html;
    }

    /** タグが無ければ null */
    static LocalBaseTag find(String html) {
        Matcher m = TAG.matcher(html);
        if (!m.find()) return null;
        String body = m.group(1);
        StringBuilder out = new StringBuilder();
        int last = 0;
        m.reset();
        while (m.find()) {
            out.append(html, last, m.start());
            String all = m.group();
            for (int i = 0; i < all.length(); i++) if (all.charAt(i) == '\n') out.append('\n');
            last = m.end();
        }
        out.append(html.substring(last));

        Mode mode = Mode.OFF;
        String pass = null;
        Matcher p = PASS.matcher(body);
        if (p.find()) {
            String v = p.group(1).trim();
            if (v.equals("input")) mode = Mode.INPUT;
            else if (!v.isEmpty()) {
                mode = Mode.FIXED;
                pass = v;
            }
        }
        Matcher r = RULE.matcher(body);
        LocalBaseRule rule = r.find() ? LocalBaseRule.parse(r.group(1)) : LocalBaseRule.all();
        return new LocalBaseTag(mode, pass, rule, out.toString());
    }
}
