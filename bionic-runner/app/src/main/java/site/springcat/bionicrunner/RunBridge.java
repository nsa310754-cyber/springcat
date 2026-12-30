package site.springcat.bionicrunner;

import android.webkit.JavascriptInterface;

/**
 * 実行中のページ (assets/run/harness.js) とアプリの間の窓口。ページからは window.BR として見える。
 * ページ側から呼ばれるのはブラウザ部品の専用スレッドなので、受け取る側で UI スレッドへ渡すこと。
 */
final class RunBridge {

    interface Listener {
        void onOutput(String text, boolean error);

        void onExit(int code);
    }

    private final String kind, mode, name, source;
    private final Listener listener;
    /** localStorage のキーの記録 ({@link WebStore})。null なら記録しない */
    private volatile java.io.File storeDir;
    private volatile String path;

    /** kind は "html" / "js" / "ts" / "jsx" / "bhtml" / "bjs" / "bjsx"、mode は "run" / "game" */
    RunBridge(String kind, String mode, String name, String source, Listener listener) {
        this.kind = kind;
        this.mode = mode;
        this.name = name;
        this.source = source;
        this.listener = listener;
    }

    /** このページが使った localStorage のキーを、ファイルの場所ごとに記録する */
    void track(java.io.File dir, String path) {
        this.storeDir = dir;
        this.path = path;
    }

    /** ページ (harness.js) から: このページが書いた・消したキーの名前 (JSON の配列)。値は来ない */
    @JavascriptInterface
    public void storageKeys(String json) {
        java.io.File d = storeDir;
        if (d != null && json != null && json.length() < 1 << 20) WebStore.note(d, path, name, json);
    }

    @JavascriptInterface
    public String kind() {
        return kind;
    }

    @JavascriptInterface
    public String mode() {
        return mode;
    }

    @JavascriptInterface
    public String name() {
        return name;
    }

    @JavascriptInterface
    public String source() {
        return source;
    }

    @JavascriptInterface
    public void out(String text) {
        listener.onOutput(text, false);
    }

    @JavascriptInterface
    public void err(String text) {
        listener.onOutput(text, true);
    }

    @JavascriptInterface
    public void exit(int code) {
        listener.onExit(code);
    }

    /** ページに最初に読み込ませる補助スクリプトのタグ。HTML のファイルには、これを差し込んでから表示する */
    static final String HARNESS_TAG =
            "<script charset=\"utf-8\" src=\"file:///android_asset/run/harness.js\"></script>";
    static final String HOST_PAGE = "file:///android_asset/run/host.html";

    /**
     * HTML に補助スクリプトを差し込む。行番号がずれないよう、改行は足さない。
     * head があればその先頭、無ければ html の直後、それも無ければ文書の先頭に入れる。
     */
    static String inject(String html) {
        return inject(html, HARNESS_TAG);
    }

    private static String inject(String html, String tags) {
        java.util.regex.Matcher m = java.util.regex.Pattern
                .compile("<head(\\s[^>]*)?>", java.util.regex.Pattern.CASE_INSENSITIVE).matcher(html);
        if (m.find()) return html.substring(0, m.end()) + tags + html.substring(m.end());
        m = java.util.regex.Pattern
                .compile("<html(\\s[^>]*)?>", java.util.regex.Pattern.CASE_INSENSITIVE).matcher(html);
        if (m.find()) return html.substring(0, m.end()) + tags + html.substring(m.end());
        return tags + html;
    }

    /** 拡張 HTML で先に読み込むもの: 補助スクリプト・大きな数 (bignum.js)・書き換えに使う TypeScript の変換器 */
    static final String BIG_TAGS = HARNESS_TAG
            + "<script charset=\"utf-8\" src=\"file:///android_asset/run/bignum.js\"></script>"
            + "<script charset=\"utf-8\" src=\"file:///android_asset/run/typescript.js\"></script>";

    private static final java.util.regex.Pattern SCRIPT = java.util.regex.Pattern.compile(
            "<script\\b([^>]*)>([\\s\\S]*?)</script\\s*>", java.util.regex.Pattern.CASE_INSENSITIVE);

    /** タグの属性の値 (無ければ null) */
    private static String attr(String attrs, String name) {
        java.util.regex.Matcher m = java.util.regex.Pattern.compile(
                "(?:^|\\s)" + name + "\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s>]+))",
                java.util.regex.Pattern.CASE_INSENSITIVE).matcher(attrs);
        if (!m.find()) return null;
        return m.group(1) != null ? m.group(1) : m.group(2) != null ? m.group(2) : m.group(3);
    }

    /**
     * 拡張 HTML: ページの JavaScript (中に書いたものと、同じ端末の .js ファイル) を、書き換え待ちの
     * &lt;script type="text/x-br-big"&gt; にする。ページの最後で harness.js の __br.bigHtml() が、
     * 大きな数の計算に書き換えてから順に動かす。ネットから読み込むもの (CDN のライブラリなど) と、
     * data-bignum="off" を付けたものは、そのまま (ふつうの数で) 動く
     */
    static String bigHtml(String html, java.io.File baseDir) {
        return bigHtml(html, baseDir, "");
    }

    private static String bigHtml(String html, java.io.File baseDir, String extraTags) {
        java.util.regex.Matcher m = SCRIPT.matcher(html);
        StringBuilder out = new StringBuilder();
        int last = 0;
        while (m.find()) {
            String attrs = m.group(1), body = m.group(2);
            String type = attr(attrs, "type");
            String t = type == null ? "" : type.trim().toLowerCase(java.util.Locale.ROOT);
            boolean module = t.equals("module");
            boolean jsx = t.equals("text/babel") || t.equals("text/jsx");
            boolean js = t.isEmpty() || module || jsx || t.equals("text/javascript")
                    || t.equals("application/javascript") || t.equals("text/ecmascript");
            String off = attr(attrs, "data-bignum");
            String src = attr(attrs, "src");
            String code = body;
            if (js && (off == null || !off.trim().equalsIgnoreCase("off")) && src != null) {
                code = null;
                String path = src.replaceAll("[?#].*$", "");
                // 同じ端末のファイルだけ取り込む (http:// や // で始まるものは、そのまま)
                if (!path.matches("(?i)^([a-z][a-z0-9+.-]*:|//).*") && baseDir != null) {
                    try {
                        java.io.File f = new java.io.File(baseDir, java.net.URLDecoder.decode(path, "UTF-8"));
                        if (f.isFile() && f.canRead() && f.length() < 8L * 1024 * 1024) {
                            code = new String(java.nio.file.Files.readAllBytes(f.toPath()),
                                    java.nio.charset.StandardCharsets.UTF_8);
                        }
                    } catch (java.io.IOException | IllegalArgumentException e) {
                        code = null;
                    }
                }
            }
            if (!js || code == null || (off != null && off.trim().equalsIgnoreCase("off"))) continue;
            out.append(html, last, m.start());
            out.append("<script type=\"text/x-br-big\"");
            if (jsx) out.append(" data-br-jsx=\"1\"");
            if (module) out.append(" data-br-module=\"1\"");
            if (src != null) out.append(" data-br-src=\"").append(src.replace("&", "&amp;").replace("\"", "&quot;")).append('"');
            out.append('>').append(code.replaceAll("(?i)</script", "<\\\\/script")).append("</script>");
            last = m.end();
        }
        out.append(html.substring(last));
        String page = out.toString();
        String run = "<script>__br.bigHtml();</script>";
        java.util.regex.Matcher b = java.util.regex.Pattern.compile("</body\\s*>", java.util.regex.Pattern.CASE_INSENSITIVE)
                .matcher(page);
        int at = -1;
        while (b.find()) at = b.start();
        page = at >= 0 ? page.substring(0, at) + run + page.substring(at) : page + run;
        return inject(page, BIG_TAGS + extraTags);
    }

    /** ブラウザ部品を、利用者のプログラムを動かす用に設定して、窓口をつなぐ */
    @android.annotation.SuppressLint({"SetJavaScriptEnabled", "AddJavascriptInterface"})
    static void attach(android.webkit.WebView web, RunBridge bridge) {
        android.webkit.WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        // 同じフォルダの画像やスクリプトを読めるようにする (HTML のファイルを開いたとき)
        s.setAllowFileAccess(true);
        s.setMediaPlaybackRequiresUserGesture(false);
        web.addJavascriptInterface(bridge, "BR");
    }

    /**
     * 読み込みを始める。html は中身に補助スクリプトを差し込んで表示し、js / ts は土台のページを開く
     * (土台のページが窓口から中身を受け取って実行する)。baseDir は元のファイルがあるフォルダ。
     * HTML に &lt;localbase&gt; があれば、近くの端末との通信 ({@link LocalBase}) をつないで返す
     * (呼んだ側は、ページを閉じるときに stop すること)。無ければ null。
     */
    static LocalBase load(android.webkit.WebView web, RunBridge bridge, java.io.File baseDir) {
        boolean svg = bridge.name.toLowerCase(java.util.Locale.ROOT).endsWith(".svg");
        String source = bridge.source;
        LocalBase local = null;
        String extra = "";
        if (!svg && (bridge.kind.equals("bhtml") || bridge.kind.equals("html"))) {
            LocalBaseTag tag = LocalBaseTag.find(source);
            if (tag != null) {
                source = tag.html; // タグの中身は画面に出さない
                local = LocalBase.attach(web.getContext(), web, tag);
                if (local != null) extra = local.tags();
            }
        }
        if (bridge.kind.equals("bhtml")) {
            String base = baseDir != null && baseDir.canRead()
                    ? android.net.Uri.fromFile(baseDir).toString() + "/" : "file:///android_asset/run/";
            web.loadDataWithBaseURL(base, bigHtml(source, baseDir, extra), "text/html", "UTF-8", null);
        } else if (bridge.kind.equals("html")) {
            String base = baseDir != null && baseDir.canRead()
                    ? android.net.Uri.fromFile(baseDir).toString() + "/" : "file:///android_asset/run/";
            // SVG は絵そのものなので、HTML の中に入れて表示する
            String html = svg
                    ? "<!doctype html><html><head><meta charset=\"utf-8\"></head>"
                    + "<body style=\"margin:0;background:#fff\">" + source + "</body></html>"
                    : source;
            web.loadDataWithBaseURL(base, inject(html, HARNESS_TAG + extra), "text/html", "UTF-8", null);
        } else {
            web.loadUrl(HOST_PAGE);
        }
        return local;
    }
}
