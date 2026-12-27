package site.springcat.bionicrunner;

import java.util.ArrayList;
import java.util.List;

/**
 * &lt;localbase&gt; の rule {…}。受け取った側で、合言葉の合ったデータを受け取るかどうかを決める。
 *
 * 今の決まり:
 *   - rule {} (空) か、rule が無いとき: すべて受け取る
 *   - 中身の書き方はまだ決めていない。書いてあっても、知らない書き方の行は無視して (すべて受け取る)、
 *     そのことを {@link #notes()} で知らせる
 *
 * 書き方を足すとき: {@link #parseLine} で行を読んで {@link Check} を 1 つ作り、{@link #checks} に入れる。
 * {@link #accept} は、すべての Check が受け取ってよいと言ったときだけ受け取る。
 */
final class LocalBaseRule {

    /** 受け取ってよいかを決める決まり 1 つ */
    interface Check {
        boolean accept(String name, String json, String from);
    }

    private final List<Check> checks = new ArrayList<>();
    private final List<String> notes = new ArrayList<>();

    private LocalBaseRule() {
    }

    /** すべて受け取る rule */
    static LocalBaseRule all() {
        return new LocalBaseRule();
    }

    /** rule { の中身 } を読む。null か空なら、すべて受け取る */
    static LocalBaseRule parse(String body) {
        LocalBaseRule r = new LocalBaseRule();
        if (body == null) return r;
        for (String raw : body.split("[\\r\\n;]+")) {
            String line = raw.trim();
            if (line.isEmpty() || line.startsWith("#") || line.startsWith("//")) continue;
            Check c = r.parseLine(line);
            if (c != null) r.checks.add(c);
            else r.notes.add("rule の「" + line + "」は、まだ使えない書き方なので無視しました");
        }
        return r;
    }

    /** 1 行を読んで決まりにする。まだ書き方が無いので、今はいつも null (= 知らない書き方) */
    private Check parseLine(String line) {
        return null;
    }

    boolean accept(String name, String json, String from) {
        for (Check c : checks) {
            if (!c.accept(name, json, from)) return false;
        }
        return true;
    }

    /** 読んだときに気づいたこと (ページのコンソールに出す) */
    List<String> notes() {
        return notes;
    }
}
