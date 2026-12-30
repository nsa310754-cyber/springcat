package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.JavascriptInterface;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.EditText;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONObject;

import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;

/**
 * localStorage の管理: アプリの中のブラウザ部品が残した localStorage を見る・直す・消す・書き出す・読み込む。
 * <p>
 * 場所 (origin) は 2 種類ある:
 * - HTML・JavaScript のファイル (ゲームモード・実行モード): みんなで 1 つ (file://) を分け合う。
 *   ゲームごとに分けるため、ページが使ったキーの記録 ({@link WebStore}) から「このゲームを初期化」できる
 * - FApp: アプリごとに別の場所 (https://….fapp.local)
 * 見えないブラウザ部品をその場所で開き、そこの localStorage を JavaScript で読み書きする。
 * 値は端末の外へは出さない (書き出しは、利用者が選んだファイルにだけ)。
 */
public class StorageActivity extends Activity {

    /** 開いたときに選んでおくゲームのファイルの場所 (無くてもよい) */
    static final String EXTRA_PATH = "path";

    private static final int REQ_EXPORT = 1, REQ_IMPORT = 2;
    private static final String FILE_ORIGIN = "file:///android_asset/run/";
    /** 一度に並べるキーの数 */
    private static final int MAX_ROWS = 300;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private WebView web;
    private boolean ready;
    private final List<String[]> origins = new ArrayList<>(); // {表示, 開く場所}
    private int originIdx;
    private TreeMap<String, String> data = new TreeMap<>();
    private List<WebStore.Game> games = new ArrayList<>();
    /** いま絞り込んでいるゲーム (null なら全部) */
    private WebStore.Game only;
    private String wantPath;
    /** 書き出す中身 (ファイルを選んでもらっている間) */
    private String pendingExport;

    private LinearLayout list;
    private TextView summary;
    private EditText search;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setTitle("localStorage の管理");
        wantPath = getIntent().getStringExtra(EXTRA_PATH);
        origins.add(new String[]{"HTML・JavaScript のファイル (ゲームなど)", FILE_ORIGIN});
        try {
            for (FApp.Info i : FApp.installed(this)) origins.add(new String[]{"FApp: " + i.name, "https://" + i.host() + "/"});
        } catch (RuntimeException ignored) {
            // FApp が読めなくても、ほかは使える
        }
        setContentView(buildUi());
        web = new WebView(this);
        android.webkit.WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setAllowFileAccess(true);
        web.addJavascriptInterface(new Js(), "BRS");
        web.setWebViewClient(new WebViewClient() {
            @Override
            public void onPageFinished(WebView view, String url) {
                ready = true;
                reload();
            }
        });
        openOrigin(0);
    }

    @Override
    protected void onDestroy() {
        if (web != null) web.destroy();
        super.onDestroy();
    }

    private int dp(float v) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()));
    }

    private void toast(String s) {
        Toast.makeText(this, s, Toast.LENGTH_LONG).show();
    }

    // ------------------------------------------------------------------ 見えないページ (その場所の localStorage)

    private void openOrigin(int i) {
        originIdx = i;
        ready = false;
        only = null;
        data = new TreeMap<>();
        render();
        web.loadDataWithBaseURL(origins.get(i)[1], "<!doctype html><html><body></body></html>", "text/html", "UTF-8", null);
    }

    private boolean isFileOrigin() {
        return originIdx == 0;
    }

    /** 中身を読み直す (Js.put に届く) */
    private void reload() {
        if (!ready) return;
        web.evaluateJavascript("(function(){var o={};try{for(var i=0;i<localStorage.length;i++){var k=localStorage.key(i);"
                + "o[k]=localStorage.getItem(k);}}catch(e){BRS.fail(String(e));return;}BRS.put(JSON.stringify(o));})()", null);
    }

    /** localStorage を変える JavaScript を動かして、読み直す */
    private void change(String js) {
        if (!ready) return;
        web.evaluateJavascript("(function(){try{" + js + ";}catch(e){BRS.fail(String(e));}})()", v -> reload());
    }

    private final class Js {
        @JavascriptInterface
        public void put(String json) {
            ui.post(() -> {
                TreeMap<String, String> m = new TreeMap<>();
                try {
                    JSONObject o = new JSONObject(json);
                    java.util.Iterator<String> it = o.keys();
                    while (it.hasNext()) {
                        String k = it.next();
                        m.put(k, o.optString(k));
                    }
                } catch (Exception e) {
                    toast("読めませんでした: " + e.getMessage());
                }
                data = m;
                render();
            });
        }

        @JavascriptInterface
        public void fail(String why) {
            ui.post(() -> toast("localStorage を使えませんでした: " + why));
        }
    }

    // ------------------------------------------------------------------ 画面

    private View buildUi() {
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(14), dp(12), dp(14), dp(24));
        col.setBackgroundColor(0xFF0F172A);

        TextView title = new TextView(this);
        title.setText("localStorage の管理");
        title.setTextColor(Color.WHITE);
        title.setTextSize(20);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        col.addView(title);
        col.addView(note("HTML のゲームなどが保存したもの (localStorage) を、見る・直す・消すことができます。"
                + "「このゲームを初期化」で、そのゲームの保存だけを消して、始めからにできます。\n"
                + "ファイルから開いたページは、みんなで 1 つの localStorage を使います。ゲームごとに分けるため、"
                + "ゲームを動かしたときに、そのゲームが使ったキーの名前を記録しています (値は記録しません)。"
                + "この機能より前に遊んだゲームは、一度動かすと記録されます。"));

        Spinner sp = new Spinner(this);
        List<String> labels = new ArrayList<>();
        for (String[] o : origins) labels.add(o[0]);
        ArrayAdapter<String> ad = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, labels);
        ad.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        sp.setAdapter(ad);
        sp.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override
            public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
                if (pos != originIdx) openOrigin(pos);
            }

            @Override
            public void onNothingSelected(AdapterView<?> p) {
            }
        });
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xFFE5E7EB);
        bg.setCornerRadius(dp(6));
        sp.setBackground(bg);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(44));
        lp.topMargin = dp(8);
        col.addView(sp, lp);

        LinearLayout row = new LinearLayout(this);
        row.addView(small("書き出す", 0xFF2563EB, v -> export(null)));
        row.addView(small("読み込む", 0xFF0F766E, v -> pickImport()));
        row.addView(small("読み直す", 0xFF475569, v -> reload()));
        row.addView(small("すべて消す", 0xFFB91C1C, v -> confirmClear()));
        HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.addView(row);
        col.addView(hs);

        search = new EditText(this);
        search.setHint("キーや値で探す");
        search.setSingleLine(true);
        search.setTextColor(Color.WHITE);
        search.setHintTextColor(0x88FFFFFF);
        search.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int a, int b, int c) {
            }

            @Override
            public void onTextChanged(CharSequence s, int a, int b, int c) {
            }

            @Override
            public void afterTextChanged(Editable s) {
                render();
            }
        });
        col.addView(search);

        summary = note("");
        summary.setTextColor(0xFFE5E7EB);
        col.addView(summary);
        list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        col.addView(list);

        ScrollView sv = new ScrollView(this);
        sv.setBackgroundColor(0xFF0F172A);
        sv.addView(col);
        return sv;
    }

    private TextView heading(String text) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextColor(0xFF93C5FD);
        t.setTextSize(16);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setPadding(0, dp(16), 0, dp(4));
        return t;
    }

    private TextView note(String text) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextColor(0x99FFFFFF);
        t.setTextSize(12);
        t.setPadding(0, dp(4), 0, dp(4));
        return t;
    }

    private Button small(String label, int color, View.OnClickListener l) {
        Button b = new Button(this, null, android.R.attr.borderlessButtonStyle);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(13);
        b.setTextColor(Color.WHITE);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(color);
        bg.setCornerRadius(dp(8));
        b.setBackground(bg);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setPadding(dp(12), 0, dp(12), 0);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(40));
        lp.topMargin = dp(6);
        lp.rightMargin = dp(6);
        b.setLayoutParams(lp);
        b.setOnClickListener(l);
        return b;
    }

    private static String size(long n) {
        if (n < 1024) return n + " B";
        if (n < 1024 * 1024) return String.format(java.util.Locale.ROOT, "%.1f KB", n / 1024.0);
        return String.format(java.util.Locale.ROOT, "%.1f MB", n / 1048576.0);
    }

    /** localStorage の大きさの目安 (文字は 2 バイトで数える。ブラウザの上限は 5MB くらい) */
    private static long bytes(String k, String v) {
        return 2L * (k.length() + (v == null ? 0 : v.length()));
    }

    private static String clip(String s, int n) {
        s = s.replace('\n', ' ');
        return s.length() > n ? s.substring(0, n) + "…" : s;
    }

    private void render() {
        if (list == null) return;
        list.removeAllViews();
        if (!ready) {
            summary.setText("読み込んでいます…");
            return;
        }
        long total = 0;
        for (Map.Entry<String, String> e : data.entrySet()) total += bytes(e.getKey(), e.getValue());
        summary.setText("キー " + data.size() + " 個・およそ " + size(total));

        // キー → それを使ったゲーム
        Map<String, List<String>> owner = new HashMap<>();
        if (isFileOrigin()) {
            games = WebStore.games(this);
            if (wantPath != null) {
                for (WebStore.Game g : games) if (g.path.equals(wantPath)) only = g;
                wantPath = null;
            }
            for (WebStore.Game g : games) for (String k : g.keys) {
                List<String> l = owner.get(k);
                if (l == null) owner.put(k, l = new ArrayList<>());
                l.add(g.name);
            }
            list.addView(heading("ゲームごと"));
            if (games.isEmpty()) list.addView(note("まだ記録がありません。HTML のゲームを一度動かすと、ここに出ます。"));
            for (WebStore.Game g : games) list.addView(gameRow(g));
        }

        String q = search.getText().toString();
        List<String> keys = new ArrayList<>();
        for (Map.Entry<String, String> e : data.entrySet()) {
            if (only != null && !only.keys.contains(e.getKey())) continue;
            if (!q.isEmpty() && !e.getKey().contains(q) && (e.getValue() == null || !e.getValue().contains(q))) continue;
            keys.add(e.getKey());
        }
        list.addView(heading(only != null ? "「" + only.name + "」のキー" : "キー"));
        if (only != null) list.addView(small("ほかのキーも見る", 0xFF475569, v -> {
            only = null;
            render();
        }));
        if (keys.isEmpty()) list.addView(note(data.isEmpty() ? "何も保存されていません。" : "当てはまるキーはありません。"));
        int shown = 0;
        for (String k : keys) {
            if (shown++ >= MAX_ROWS) {
                list.addView(note("ほか " + (keys.size() - MAX_ROWS) + " 個 (探すと絞り込めます)"));
                break;
            }
            list.addView(keyRow(k, data.get(k), owner.get(k)));
        }
        if (!keys.isEmpty() && (only != null || !q.isEmpty())) {
            final List<String> sel = keys;
            list.addView(small("この " + keys.size() + " 個を消す", 0xFFB91C1C, v -> confirmDelete(sel, "見えているキー")));
        }
    }

    private View gameRow(WebStore.Game g) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(10), dp(8), dp(10), dp(8));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xFF1E293B);
        bg.setCornerRadius(dp(8));
        box.setBackground(bg);
        int have = 0;
        long b = 0;
        for (String k : g.keys) if (data.containsKey(k)) {
            have++;
            b += bytes(k, data.get(k));
        }
        TextView t = new TextView(this);
        t.setText(g.name.isEmpty() ? g.path : g.name);
        t.setTextColor(Color.WHITE);
        t.setTextSize(15);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        box.addView(t);
        box.addView(note(g.path + "\nいま保存されているキー " + have + " 個 (" + size(b) + ")・使ったことのあるキー " + g.keys.size()
                + " 個・最後に記録 " + android.text.format.DateFormat.format("yyyy-MM-dd HH:mm", g.time)));
        LinearLayout row = new LinearLayout(this);
        row.addView(small("このゲームを初期化", 0xFFB91C1C, v -> confirmReset(g)));
        row.addView(small("キーを見る", 0xFF475569, v -> {
            only = g;
            render();
        }));
        row.addView(small("書き出す", 0xFF2563EB, v -> export(g)));
        row.addView(small("記録を忘れる", 0xFF334155, v -> new AlertDialog.Builder(this)
                .setTitle("記録を忘れる")
                .setMessage("「" + g.name + "」が使ったキーの記録だけを消します。保存の中身 (localStorage) は消しません。")
                .setPositiveButton("忘れる", (d, w) -> {
                    WebStore.forget(g);
                    if (only != null && only.path.equals(g.path)) only = null;
                    render();
                })
                .setNegativeButton("キャンセル", null)
                .show()));
        HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.addView(row);
        box.addView(hs);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(6);
        box.setLayoutParams(lp);
        return box;
    }

    private View keyRow(String k, String v, List<String> who) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(8), dp(6), dp(8), dp(6));
        TextView t = new TextView(this);
        t.setText(k + "  (" + size(bytes(k, v)) + ")");
        t.setTextColor(0xFFE5E7EB);
        t.setTextSize(14);
        box.addView(t);
        TextView val = note(clip(v == null ? "" : v, 120) + (who != null && isFileOrigin() ? "\nゲーム: " + String.join("・", who) : ""));
        val.setTypeface(Typeface.MONOSPACE);
        box.addView(val);
        box.setOnClickListener(x -> editKey(k, v));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xFF111827);
        bg.setCornerRadius(dp(6));
        box.setBackground(bg);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(4);
        box.setLayoutParams(lp);
        return box;
    }

    // ------------------------------------------------------------------ 直す・消す

    private void editKey(String k, String v) {
        final EditText e = new EditText(this);
        e.setText(v);
        e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        e.setTypeface(Typeface.MONOSPACE);
        e.setTextSize(13);
        e.setMaxLines(12);
        new AlertDialog.Builder(this)
                .setTitle(k)
                .setView(e)
                .setPositiveButton("保存", (d, w) -> change("localStorage.setItem(" + JSONObject.quote(k) + "," + JSONObject.quote(e.getText().toString()) + ")"))
                .setNeutralButton("消す", (d, w) -> change("localStorage.removeItem(" + JSONObject.quote(k) + ")"))
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private void confirmReset(WebStore.Game g) {
        List<String> keys = new ArrayList<>();
        for (String k : g.keys) if (data.containsKey(k)) keys.add(k);
        if (keys.isEmpty()) {
            toast("「" + g.name + "」の保存は、いまはありません");
            return;
        }
        // ほかのゲームも同じキーを使っていれば知らせる
        Set<String> others = new LinkedHashSet<>();
        for (WebStore.Game o : games) {
            if (o == g) continue;
            for (String k : keys) if (o.keys.contains(k)) others.add(o.name);
        }
        StringBuilder sb = new StringBuilder("「" + g.name + "」の保存 (キー " + keys.size() + " 個) を消して、始めからにします。"
                + "元には戻せません (先に「書き出す」で残しておけます)。\n\n");
        for (int i = 0; i < keys.size() && i < 15; i++) sb.append("・").append(keys.get(i)).append('\n');
        if (keys.size() > 15) sb.append("ほか ").append(keys.size() - 15).append(" 個\n");
        if (!others.isEmpty()) sb.append("\n⚠ 同じ名前のキーを、ほかのゲームも使っています (").append(String.join("・", others))
                .append(")。そのゲームの保存も消えます。");
        sb.append("\n\nそのゲームを開いているなら、先に閉じてください。");
        new AlertDialog.Builder(this)
                .setTitle("このゲームを初期化")
                .setMessage(sb.toString())
                .setPositiveButton("初期化する", (d, w) -> {
                    change(WebStore.removeScript(keys));
                    toast("「" + g.name + "」を初期化しました");
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private void confirmDelete(List<String> keys, String what) {
        new AlertDialog.Builder(this)
                .setTitle("消す")
                .setMessage(what + " (" + keys.size() + " 個) を消します。元には戻せません。")
                .setPositiveButton("消す", (d, w) -> change(WebStore.removeScript(keys)))
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private void confirmClear() {
        new AlertDialog.Builder(this)
                .setTitle("すべて消す")
                .setMessage("「" + origins.get(originIdx)[0] + "」の localStorage (キー " + data.size() + " 個) をすべて消します。"
                        + (isFileOrigin() ? "ファイルから開いたすべてのゲームの保存が消えます。" : "")
                        + "元には戻せません。")
                .setPositiveButton("すべて消す", (d, w) -> change("localStorage.clear()"))
                .setNegativeButton("キャンセル", null)
                .show();
    }

    // ------------------------------------------------------------------ 書き出す・読み込む

    private void export(WebStore.Game g) {
        try {
            JSONObject d = new JSONObject();
            for (Map.Entry<String, String> e : data.entrySet()) {
                if (g != null && !g.keys.contains(e.getKey())) continue;
                d.put(e.getKey(), e.getValue());
            }
            JSONObject o = new JSONObject().put("format", "bionicrunner-localstorage").put("origin", origins.get(originIdx)[0])
                    .put("game", g != null ? g.path : "").put("data", d);
            pendingExport = o.toString(1);
        } catch (Exception e) {
            toast("書き出せませんでした: " + e.getMessage());
            return;
        }
        String base = g != null ? g.name.replaceFirst("\\.[^.]*$", "") : "localStorage";
        Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
                .setType("application/json").putExtra(Intent.EXTRA_TITLE, base.replaceAll("[\\\\/:*?\"<>|]", "_") + "-保存.json");
        try {
            startActivityForResult(i, REQ_EXPORT);
        } catch (RuntimeException e) {
            toast("ファイルを選ぶ画面を開けませんでした");
        }
    }

    private void pickImport() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        try {
            startActivityForResult(i, REQ_IMPORT);
        } catch (RuntimeException e) {
            toast("ファイルを選ぶ画面を開けませんでした");
        }
    }

    @Override
    protected void onActivityResult(int req, int res, Intent intent) {
        super.onActivityResult(req, res, intent);
        Uri u = intent != null ? intent.getData() : null;
        if (res != RESULT_OK || u == null) {
            pendingExport = null;
            return;
        }
        if (req == REQ_EXPORT && pendingExport != null) {
            try (OutputStream os = getContentResolver().openOutputStream(u)) {
                if (os == null) throw new java.io.IOException("書けません");
                os.write(pendingExport.getBytes(StandardCharsets.UTF_8));
                toast("書き出しました");
            } catch (Exception e) {
                toast("書き出せませんでした: " + e.getMessage());
            }
            pendingExport = null;
        } else if (req == REQ_IMPORT) {
            try (InputStream is = getContentResolver().openInputStream(u)) {
                if (is == null) throw new java.io.IOException("読めません");
                JSONObject o = new JSONObject(new String(FApp.readAll(is, 16 << 20), StandardCharsets.UTF_8));
                final JSONObject d = o.has("data") && o.optJSONObject("data") != null ? o.getJSONObject("data") : o;
                int n = d.length();
                new AlertDialog.Builder(this)
                        .setTitle("読み込む")
                        .setMessage("キー " + n + " 個を「" + origins.get(originIdx)[0] + "」の localStorage に入れます。"
                                + "同じ名前のキーは上書きします。")
                        .setPositiveButton("読み込む", (dd, w) -> {
                            JSONObject s = new JSONObject();
                            java.util.Iterator<String> it = d.keys();
                            try {
                                while (it.hasNext()) {
                                    String k = it.next();
                                    s.put(k, d.isNull(k) ? "" : String.valueOf(d.get(k)));
                                }
                            } catch (Exception e) {
                                toast("読めませんでした: " + e.getMessage());
                                return;
                            }
                            change("var d=" + s + ";for(var k in d)localStorage.setItem(k,d[k])");
                        })
                        .setNegativeButton("キャンセル", null)
                        .show();
            } catch (Exception e) {
                toast("読めませんでした (JSON の形ではありません): " + e.getMessage());
            }
        }
    }
}
