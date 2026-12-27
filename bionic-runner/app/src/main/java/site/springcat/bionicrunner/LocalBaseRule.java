package site.springcat.bionicrunner;

import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;

/**
 * &lt;localbase&gt; の rule {…}。受け取った側で、合言葉の合ったデータを受け取るかどうかを決める
 * (Android の部品は使わない。PC でも試せる)。書き方は Firebase のルールに似せた、小さな独自の言語。
 *
 * <pre>
 * rule {
 *   chat {                         # 送るときの名前 (localbase.send("chat", …)) ごとに書く
 *     allow: data.text is string &amp;&amp; data.text.length &lt;= 200
 *     deny:  data.text.contains("NG")
 *     limit: 5 / 1                 # 同じ相手から 1 秒に 5 回まで
 *     size:  1000                  # JSON で 1000 バイトまで
 *   }
 *   game.* { allow: data.x is int }   # * は何でも (0 文字以上)
 *   * { allow: true }              # ほかの名前もすべて受け取る
 * }
 * </pre>
 *
 * 決まり:
 *   - rule {} (空) か、rule が無いとき: すべて受け取る
 *   - 名前の欄を 1 つでも書いたら、どの欄にも当てはまらない名前は受け取らない (書いていないものは通さない)
 *   - 当てはまる欄: 名前がそのまま同じ欄を先に、無ければ * を使った欄を書いた順に探し、最初の 1 つだけを使う
 *   - 欄の中: size → limit → deny (1 つでも真なら断る) → allow (書いてあれば、どれか 1 つが真なら受け取る。
 *     書いてなければ受け取る) の順に調べる
 *   - 式の途中で困ったこと (数でないものの大きさ比べなど) が起きたら、allow は偽、deny は真 (断る) とする
 *   - 書き方の誤りがあれば、何も受け取らない (誤りは {@link #notes()} でページのコンソールに出す)
 *
 * 式で使えるもの:
 *   data (届いたデータ)・name (名前)・from (送った相手の番号)・now (今の時刻、1970 年からのミリ秒)
 *   数・"文字" / '文字'・true・false・null・[ … ] (並び)
 *   data.a.b・data["a"]・data.list[0] (無いところは null になる。エラーにはならない)
 *   ! &amp;&amp; || (not and or も可)・== != &lt; &lt;= &gt; &gt;=・+ - * / %・( )
 *   x is string / number / int / boolean / null / array / object / any
 *   x in [ … ] (並びの中にあるか)・x in data.list
 *   x.length (文字の数・並びの数・中身の数)・x.contains(y)・x.startsWith(y)・x.endsWith(y)・x.has("鍵")
 */
final class LocalBaseRule {

    /** 受け取ってよいかを決める (書き方を足すときに使う形) */
    interface Check {
        boolean accept(String name, String json, String from);
    }

    private final List<Block> blocks = new ArrayList<>();
    private final List<String> notes = new ArrayList<>();
    /** 書き方の誤りがあった (何も受け取らない) */
    private boolean broken;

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
        try {
            new Parser(body, r).rules();
        } catch (RuleError e) {
            r.broken = true;
            r.blocks.clear();
            r.notes.add("rule の書き方に誤りがあるので、何も受け取りません: " + e.getMessage());
        }
        return r;
    }

    boolean accept(String name, String json, String from) {
        if (broken) return false;
        if (blocks.isEmpty()) return true;
        Block b = find(name);
        return b != null && b.accept(name, json, from);
    }

    /** 読んだときに気づいたこと (ページのコンソールに出す) */
    List<String> notes() {
        return notes;
    }

    private Block find(String name) {
        for (Block b : blocks) if (!b.glob && b.pattern.equals(name)) return b;
        for (Block b : blocks) if (b.glob && globMatch(b.pattern, name)) return b;
        return null;
    }

    /** * (0 文字以上) だけを使う名前の型 */
    static boolean globMatch(String pat, String s) {
        int p = 0, i = 0, star = -1, mark = 0;
        while (i < s.length()) {
            if (p < pat.length() && pat.charAt(p) == '*') {
                star = p++;
                mark = i;
            } else if (p < pat.length() && pat.charAt(p) == s.charAt(i)) {
                p++;
                i++;
            } else if (star >= 0) {
                p = star + 1;
                i = ++mark;
            } else {
                return false;
            }
        }
        while (p < pat.length() && pat.charAt(p) == '*') p++;
        return p == pat.length();
    }

    // ------------------------------------------------------------------ 名前ごとの欄

    private static final class Block implements Check {
        final String pattern;
        final boolean glob;
        final List<Expr> allow = new ArrayList<>();
        final List<Expr> deny = new ArrayList<>();
        int size = -1;
        int limitCount = -1;
        long limitMs;
        /** 相手ごとの、受け取った時刻 (limit 用) */
        private final Map<String, ArrayDeque<Long>> seen = new HashMap<>();

        Block(String pattern) {
            this.pattern = pattern;
            this.glob = pattern.indexOf('*') >= 0;
        }

        @Override
        public boolean accept(String name, String json, String from) {
            if (size >= 0 && json.getBytes(StandardCharsets.UTF_8).length > size) return false;
            Object data;
            try {
                data = Json.parse(json);
            } catch (RuleError e) {
                return false;
            }
            Env env = new Env(data, name, from, System.currentTimeMillis());
            for (Expr d : deny) {
                try {
                    if (truthy(d.eval(env))) return false;
                } catch (RuleError e) {
                    return false;
                }
            }
            if (!allow.isEmpty()) {
                boolean ok = false;
                for (Expr a : allow) {
                    try {
                        if (truthy(a.eval(env))) {
                            ok = true;
                            break;
                        }
                    } catch (RuleError e) {
                        // 偽とみなす
                    }
                }
                if (!ok) return false;
            }
            // 回数は、ほかの決まりを通ったものだけ数える
            if (limitCount >= 0 && !takeSlot(from, env.now)) return false;
            return true;
        }

        private synchronized boolean takeSlot(String from, long now) {
            ArrayDeque<Long> q = seen.get(from);
            if (q == null) {
                q = new ArrayDeque<>();
                seen.put(from, q);
            }
            while (!q.isEmpty() && now - q.peekFirst() >= limitMs) q.pollFirst();
            if (q.size() >= limitCount) return false;
            q.addLast(now);
            return true;
        }
    }

    // ------------------------------------------------------------------ 式

    private static final class Env {
        final Object data;
        final String name, from;
        final long now;

        Env(Object data, String name, String from, long now) {
            this.data = data;
            this.name = name;
            this.from = from;
            this.now = now;
        }
    }

    /** 式の途中や読むときの誤り */
    static final class RuleError extends Exception {
        RuleError(String m) {
            super(m);
        }
    }

    private interface Expr {
        Object eval(Env e) throws RuleError;
    }

    /** null を表す (Map の値などで null と区別するため) */
    private static final Object NULL = new Object() {
        @Override
        public String toString() {
            return "null";
        }
    };

    private static boolean truthy(Object v) {
        return v instanceof Boolean && (Boolean) v;
    }

    private static String typeOf(Object v) {
        if (v == NULL) return "null";
        if (v instanceof Boolean) return "boolean";
        if (v instanceof Double) return "number";
        if (v instanceof String) return "string";
        if (v instanceof List) return "array";
        return "object";
    }

    private static boolean same(Object a, Object b) {
        if (a instanceof Double && b instanceof Double) return ((Double) a).doubleValue() == (Double) b;
        return Objects.equals(a, b);
    }

    private static double num(Object v, String what) throws RuleError {
        if (v instanceof Double) return (Double) v;
        throw new RuleError(what + " は数ではありません");
    }

    private static String str(Object v, String what) throws RuleError {
        if (v instanceof String) return (String) v;
        throw new RuleError(what + " は文字ではありません");
    }

    @SuppressWarnings("unchecked")
    private static Object member(Object obj, Object key) {
        if (obj instanceof Map && key instanceof String) {
            Object v = ((Map<String, Object>) obj).get(key);
            // .length は、その名前の中身が無ければ中身の数
            if (v == null && "length".equals(key)) return (double) ((Map<?, ?>) obj).size();
            return v == null ? NULL : v;
        }
        if (obj instanceof List && key instanceof Double) {
            double d = (Double) key;
            List<Object> l = (List<Object>) obj;
            if (d == Math.floor(d) && d >= 0 && d < l.size()) return l.get((int) d);
            return NULL;
        }
        if (key instanceof String && "length".equals(key)) {
            if (obj instanceof String) return (double) ((String) obj).codePointCount(0, ((String) obj).length());
            if (obj instanceof List) return (double) ((List<?>) obj).size();
        }
        return NULL;
    }

    @SuppressWarnings("unchecked")
    private static Object method(Object self, String m, List<Object> args) throws RuleError {
        if (args.size() != 1) throw new RuleError(m + " には 1 つ渡してください");
        Object a = args.get(0);
        switch (m) {
            case "contains":
                if (self instanceof String) return ((String) self).contains(str(a, "contains の中身"));
                if (self instanceof List) {
                    for (Object x : (List<Object>) self) if (same(x, a)) return true;
                    return false;
                }
                throw new RuleError("contains は文字か並びに使います");
            case "startsWith":
                return str(self, "startsWith の前").startsWith(str(a, "startsWith の中身"));
            case "endsWith":
                return str(self, "endsWith の前").endsWith(str(a, "endsWith の中身"));
            case "has":
                if (self instanceof Map) return ((Map<String, Object>) self).containsKey(str(a, "has の中身"));
                return false;
            default:
                throw new RuleError("知らない使い方: ." + m + "()");
        }
    }

    // ------------------------------------------------------------------ 読む

    private static final class Tok {
        final String kind; // id num str op end
        final String text;
        final double num;
        final int line;

        Tok(String kind, String text, double num, int line) {
            this.kind = kind;
            this.text = text;
            this.num = num;
            this.line = line;
        }

        boolean is(String t) {
            return (kind.equals("op") || kind.equals("id")) && text.equals(t);
        }
    }

    private static final class Parser {
        private final List<Tok> toks = new ArrayList<>();
        private int pos;
        private final LocalBaseRule rule;

        Parser(String src, LocalBaseRule rule) throws RuleError {
            this.rule = rule;
            lex(src);
        }

        private void lex(String s) throws RuleError {
            int i = 0, line = 1;
            while (i < s.length()) {
                char c = s.charAt(i);
                if (c == '\n') {
                    toks.add(new Tok("op", "\n", 0, line));
                    line++;
                    i++;
                } else if (c == ';') {
                    toks.add(new Tok("op", "\n", 0, line));
                    i++;
                } else if (Character.isWhitespace(c)) {
                    i++;
                } else if (c == '#' || (c == '/' && i + 1 < s.length() && s.charAt(i + 1) == '/')) {
                    while (i < s.length() && s.charAt(i) != '\n') i++;
                } else if (c == '"' || c == '\'') {
                    StringBuilder b = new StringBuilder();
                    i++;
                    while (true) {
                        if (i >= s.length() || s.charAt(i) == '\n') throw new RuleError(line + " 行目: 文字の終わりの " + c + " がありません");
                        char d = s.charAt(i++);
                        if (d == c) break;
                        if (d == '\\' && i < s.length()) {
                            char e = s.charAt(i++);
                            b.append(e == 'n' ? '\n' : e == 't' ? '\t' : e);
                        } else {
                            b.append(d);
                        }
                    }
                    toks.add(new Tok("str", b.toString(), 0, line));
                } else if (Character.isDigit(c)) {
                    int st = i;
                    while (i < s.length() && (Character.isDigit(s.charAt(i)) || s.charAt(i) == '.')) i++;
                    try {
                        toks.add(new Tok("num", s.substring(st, i), Double.parseDouble(s.substring(st, i)), line));
                    } catch (NumberFormatException e) {
                        throw new RuleError(line + " 行目: 数の書き方が違います: " + s.substring(st, i));
                    }
                } else if (Character.isLetter(c) || c == '_' || c == '$') {
                    int st = i;
                    while (i < s.length() && (Character.isLetterOrDigit(s.charAt(i)) || "_$".indexOf(s.charAt(i)) >= 0)) i++;
                    toks.add(new Tok("id", s.substring(st, i), 0, line));
                } else {
                    String two = i + 1 < s.length() ? s.substring(i, i + 2) : "";
                    if (two.equals("&&") || two.equals("||") || two.equals("==") || two.equals("!=")
                            || two.equals("<=") || two.equals(">=")) {
                        toks.add(new Tok("op", two, 0, line));
                        i += 2;
                    } else if ("!<>+-*/%()[]{}.,:".indexOf(c) >= 0) {
                        toks.add(new Tok("op", String.valueOf(c), 0, line));
                        i++;
                    } else {
                        throw new RuleError(line + " 行目: 使えない文字: " + c);
                    }
                }
            }
            toks.add(new Tok("end", "", 0, line));
        }

        private Tok peek() {
            return toks.get(pos);
        }

        private Tok next() {
            return toks.get(pos++);
        }

        private void skipNl() {
            while (peek().is("\n")) pos++;
        }

        private RuleError err(String m) {
            return new RuleError(peek().line + " 行目: " + m);
        }

        private void expect(String t) throws RuleError {
            if (!peek().is(t)) throw err("「" + t + "」がありません");
            pos++;
        }

        /** 欄を並べたもの */
        void rules() throws RuleError {
            skipNl();
            while (!peek().kind.equals("end")) {
                block();
                skipNl();
            }
        }

        /** 名前 { … } 。名前は、続けて書いた文字と . (例: game.move・game.*) か "…" */
        private void block() throws RuleError {
            StringBuilder name = new StringBuilder();
            if (peek().kind.equals("str")) {
                name.append(next().text);
            } else {
                while (peek().kind.equals("id") || peek().kind.equals("num") || peek().is(".") || peek().is("*")
                        || peek().is("-") || peek().is(":") || peek().is("/")) {
                    name.append(next().text);
                }
            }
            if (name.length() == 0) throw err("名前 (例: chat {) を書いてください");
            Block b = new Block(name.toString());
            expect("{");
            skipNl();
            while (!peek().is("}")) {
                if (peek().kind.equals("end")) throw err("「}」がありません");
                statement(b);
                skipNl();
            }
            pos++;
            rule.blocks.add(b);
        }

        private void statement(Block b) throws RuleError {
            Tok t = next();
            if (!t.kind.equals("id")) throw err("allow: deny: limit: size: のどれかを書いてください");
            expect(":");
            switch (t.text) {
                case "allow":
                    b.allow.add(expr());
                    break;
                case "deny":
                    b.deny.add(expr());
                    break;
                case "size": {
                    Tok n = next();
                    if (!n.kind.equals("num")) throw err("size: のあとはバイト数 (例: size: 1000)");
                    b.size = (int) Math.min(Integer.MAX_VALUE, n.num);
                    break;
                }
                case "limit": {
                    Tok n = next();
                    if (!n.kind.equals("num")) throw err("limit: のあとは 回数 / 秒数 (例: limit: 5 / 1)");
                    expect("/");
                    Tok sec = next();
                    if (!sec.kind.equals("num") || sec.num <= 0) throw err("limit: の秒数が正しくありません");
                    if (peek().kind.equals("id") && (peek().text.equals("秒") || peek().text.equals("s"))) pos++;
                    b.limitCount = (int) n.num;
                    b.limitMs = (long) (sec.num * 1000);
                    break;
                }
                default:
                    throw new RuleError(t.line + " 行目: 知らない書き方: " + t.text + ":");
            }
            if (!peek().is("\n") && !peek().is("}") && !peek().kind.equals("end")) throw err("行の終わりに余計なものがあります");
        }

        // 式: or → and → not → 比べる → 足す → 掛ける → 前に付くもの → 後ろに付くもの → もと
        private Expr expr() throws RuleError {
            Expr l = and();
            while (peek().is("||") || peek().is("or")) {
                pos++;
                final Expr a = l, b = and();
                l = e -> truthy(a.eval(e)) || truthy(b.eval(e));
            }
            return l;
        }

        private Expr and() throws RuleError {
            Expr l = not();
            while (peek().is("&&") || peek().is("and")) {
                pos++;
                final Expr a = l, b = not();
                l = e -> truthy(a.eval(e)) && truthy(b.eval(e));
            }
            return l;
        }

        private Expr not() throws RuleError {
            if (peek().is("!") || peek().is("not")) {
                pos++;
                final Expr a = not();
                return e -> !truthy(a.eval(e));
            }
            return compare();
        }

        private Expr compare() throws RuleError {
            Expr l = add();
            Tok t = peek();
            if (t.is("is")) {
                pos++;
                Tok ty = next();
                if (!ty.kind.equals("id")) throw err("is のあとは型 (string number int boolean null array object any)");
                final String type = ty.text;
                if (!java.util.Arrays.asList("string", "number", "int", "boolean", "null", "array", "object", "any").contains(type)) {
                    throw new RuleError(ty.line + " 行目: 知らない型: " + type);
                }
                final Expr a = l;
                return e -> {
                    Object v = a.eval(e);
                    if (type.equals("any")) return v != NULL;
                    if (type.equals("int")) return v instanceof Double && (Double) v == Math.floor((Double) v)
                            && !Double.isInfinite((Double) v);
                    return typeOf(v).equals(type);
                };
            }
            if (t.is("in")) {
                pos++;
                final Expr a = l, b = add();
                return e -> {
                    Object v = a.eval(e), list = b.eval(e);
                    if (!(list instanceof List)) throw new RuleError("in のあとは並びです");
                    for (Object x : (List<?>) list) if (same(x, v)) return true;
                    return false;
                };
            }
            if (t.is("==") || t.is("!=") || t.is("<") || t.is("<=") || t.is(">") || t.is(">=")) {
                pos++;
                final String op = t.text;
                final Expr a = l, b = add();
                return e -> {
                    Object x = a.eval(e), y = b.eval(e);
                    if (op.equals("==")) return same(x, y);
                    if (op.equals("!=")) return !same(x, y);
                    int c;
                    if (x instanceof Double && y instanceof Double) c = Double.compare((Double) x, (Double) y);
                    else if (x instanceof String && y instanceof String) c = ((String) x).compareTo((String) y);
                    else throw new RuleError("数どうしか文字どうしでないと、大きさを比べられません");
                    switch (op) {
                        case "<": return c < 0;
                        case "<=": return c <= 0;
                        case ">": return c > 0;
                        default: return c >= 0;
                    }
                };
            }
            return l;
        }

        private Expr add() throws RuleError {
            Expr l = mul();
            while (peek().is("+") || peek().is("-")) {
                final boolean plus = next().text.equals("+");
                final Expr a = l, b = mul();
                l = e -> {
                    Object x = a.eval(e), y = b.eval(e);
                    if (plus && (x instanceof String || y instanceof String)) return String.valueOf(show(x)) + show(y);
                    double p = num(x, "+ - の左"), q = num(y, "+ - の右");
                    return plus ? p + q : p - q;
                };
            }
            return l;
        }

        private Expr mul() throws RuleError {
            Expr l = unary();
            while (peek().is("*") || peek().is("/") || peek().is("%")) {
                final String op = next().text;
                final Expr a = l, b = unary();
                l = e -> {
                    double p = num(a.eval(e), op + " の左"), q = num(b.eval(e), op + " の右");
                    if (op.equals("*")) return p * q;
                    if (q == 0) throw new RuleError("0 で割りました");
                    return op.equals("/") ? p / q : p % q;
                };
            }
            return l;
        }

        private Expr unary() throws RuleError {
            if (peek().is("-")) {
                pos++;
                final Expr a = unary();
                return e -> -num(a.eval(e), "- のあと");
            }
            return postfix();
        }

        private Expr postfix() throws RuleError {
            Expr l = primary();
            while (true) {
                if (peek().is(".")) {
                    pos++;
                    Tok n = next();
                    if (!n.kind.equals("id")) throw err(". のあとは名前です");
                    final String key = n.text;
                    final Expr a = l;
                    if (peek().is("(")) {
                        pos++;
                        final List<Expr> args = new ArrayList<>();
                        if (!peek().is(")")) {
                            args.add(expr());
                            while (peek().is(",")) {
                                pos++;
                                args.add(expr());
                            }
                        }
                        expect(")");
                        l = e -> {
                            List<Object> v = new ArrayList<>();
                            for (Expr x : args) v.add(x.eval(e));
                            return method(a.eval(e), key, v);
                        };
                    } else {
                        l = e -> member(a.eval(e), key);
                    }
                } else if (peek().is("[")) {
                    pos++;
                    final Expr a = l, k = expr();
                    expect("]");
                    l = e -> member(a.eval(e), k.eval(e));
                } else {
                    return l;
                }
            }
        }

        private Expr primary() throws RuleError {
            Tok t = next();
            switch (t.kind) {
                case "num": {
                    final Double v = t.num;
                    return e -> v;
                }
                case "str": {
                    final String v = t.text;
                    return e -> v;
                }
                case "id":
                    switch (t.text) {
                        case "true": return e -> Boolean.TRUE;
                        case "false": return e -> Boolean.FALSE;
                        case "null": return e -> NULL;
                        case "data": return e -> e.data;
                        case "name": return e -> e.name;
                        case "from": return e -> e.from;
                        case "now": return e -> (double) e.now;
                        default: throw new RuleError(t.line + " 行目: 知らない名前: " + t.text
                                + " (使えるのは data name from now true false null)");
                    }
                default:
                    if (t.is("(")) {
                        Expr a = expr();
                        expect(")");
                        return a;
                    }
                    if (t.is("[")) {
                        final List<Expr> items = new ArrayList<>();
                        if (!peek().is("]")) {
                            items.add(expr());
                            while (peek().is(",")) {
                                pos++;
                                items.add(expr());
                            }
                        }
                        expect("]");
                        return e -> {
                            List<Object> v = new ArrayList<>();
                            for (Expr x : items) v.add(x.eval(e));
                            return v;
                        };
                    }
                    pos--;
                    throw err("式が途中で終わっています");
            }
        }
    }

    private static String show(Object v) {
        if (v instanceof Double) {
            double d = (Double) v;
            if (d == Math.floor(d) && Math.abs(d) < 1e15) return String.valueOf((long) d);
        }
        return String.valueOf(v);
    }

    // ------------------------------------------------------------------ JSON を読む (外部のライブラリは使わない)

    static final class Json {
        private final String s;
        private int i;
        private int depth;

        private Json(String s) {
            this.s = s;
        }

        static Object parse(String s) throws RuleError {
            Json j = new Json(s);
            j.ws();
            Object v = j.value();
            j.ws();
            if (j.i != s.length()) throw new RuleError("JSON の後ろに余計なものがあります");
            return v;
        }

        private void ws() {
            while (i < s.length() && " \t\r\n".indexOf(s.charAt(i)) >= 0) i++;
        }

        private Object value() throws RuleError {
            if (i >= s.length()) throw new RuleError("JSON が途中で終わっています");
            char c = s.charAt(i);
            if (c == '{') return object();
            if (c == '[') return array();
            if (c == '"') return string();
            if (s.startsWith("true", i)) {
                i += 4;
                return Boolean.TRUE;
            }
            if (s.startsWith("false", i)) {
                i += 5;
                return Boolean.FALSE;
            }
            if (s.startsWith("null", i)) {
                i += 4;
                return NULL;
            }
            int st = i;
            while (i < s.length() && "+-0123456789.eE".indexOf(s.charAt(i)) >= 0) i++;
            try {
                return Double.parseDouble(s.substring(st, i));
            } catch (NumberFormatException e) {
                throw new RuleError("JSON の書き方が違います");
            }
        }

        private Object object() throws RuleError {
            if (++depth > 64) throw new RuleError("JSON が深すぎます");
            Map<String, Object> m = new LinkedHashMap<>();
            i++;
            ws();
            if (i < s.length() && s.charAt(i) == '}') {
                i++;
                depth--;
                return m;
            }
            while (true) {
                ws();
                if (i >= s.length() || s.charAt(i) != '"') throw new RuleError("JSON の鍵がありません");
                String k = string();
                ws();
                if (i >= s.length() || s.charAt(i) != ':') throw new RuleError("JSON の : がありません");
                i++;
                ws();
                m.put(k, value());
                ws();
                if (i < s.length() && s.charAt(i) == ',') {
                    i++;
                    continue;
                }
                if (i < s.length() && s.charAt(i) == '}') {
                    i++;
                    depth--;
                    return m;
                }
                throw new RuleError("JSON の } がありません");
            }
        }

        private Object array() throws RuleError {
            if (++depth > 64) throw new RuleError("JSON が深すぎます");
            List<Object> l = new ArrayList<>();
            i++;
            ws();
            if (i < s.length() && s.charAt(i) == ']') {
                i++;
                depth--;
                return l;
            }
            while (true) {
                ws();
                l.add(value());
                ws();
                if (i < s.length() && s.charAt(i) == ',') {
                    i++;
                    continue;
                }
                if (i < s.length() && s.charAt(i) == ']') {
                    i++;
                    depth--;
                    return Collections.unmodifiableList(l);
                }
                throw new RuleError("JSON の ] がありません");
            }
        }

        private String string() throws RuleError {
            StringBuilder b = new StringBuilder();
            i++;
            while (true) {
                if (i >= s.length()) throw new RuleError("JSON の文字が途中で終わっています");
                char c = s.charAt(i++);
                if (c == '"') return b.toString();
                if (c != '\\') {
                    b.append(c);
                    continue;
                }
                if (i >= s.length()) throw new RuleError("JSON の文字が途中で終わっています");
                char e = s.charAt(i++);
                switch (e) {
                    case 'n': b.append('\n'); break;
                    case 't': b.append('\t'); break;
                    case 'r': b.append('\r'); break;
                    case 'b': b.append('\b'); break;
                    case 'f': b.append('\f'); break;
                    case 'u':
                        if (i + 4 > s.length()) throw new RuleError("JSON の \\u が途中です");
                        try {
                            b.append((char) Integer.parseInt(s.substring(i, i + 4), 16));
                        } catch (NumberFormatException x) {
                            throw new RuleError("JSON の \\u が違います");
                        }
                        i += 4;
                        break;
                    default: b.append(e);
                }
            }
        }
    }
}
