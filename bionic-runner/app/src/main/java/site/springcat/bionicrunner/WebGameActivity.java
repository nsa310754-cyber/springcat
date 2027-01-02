package site.springcat.bionicrunner;

import android.app.Activity;
import android.os.Bundle;
import android.view.ViewGroup;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;

/**
 * ゲームモード (HTML・JavaScript・TypeScript): ファイルをアプリの中のブラウザ部品で動かして、
 * 画面いっぱいに表示する。下に操作ボタンを並べ、キーで操作するゲームも遊べるようにする。
 * プログラムに誤りがあれば、ページ側の補助スクリプトがエラーとコードを画面に表示する。
 */
public class WebGameActivity extends Activity {

    /** 読み込むファイル (アプリが読める場所にある写し) */
    static final String EXTRA_FILE = "file";
    /** 元のファイルの場所 (同じフォルダの画像などを読むためと、表示用) */
    static final String EXTRA_ORIGIN = "origin";
    /** これより大きいファイルは開かない (ブラウザ部品へ文字列で渡すため) */
    static final int MAX_SOURCE = 8 * 1024 * 1024;

    private WebView web;
    /** ページに <localbase> があるときの、近くの端末との通信 (無ければ null) */
    private LocalBase local;
    private WebFiles files;

    @Override
    protected void onActivityResult(int requestCode, int resultCode, android.content.Intent data) {
        if (files != null && files.onResult(requestCode, resultCode, data)) return;
        super.onActivityResult(requestCode, resultCode, data);
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        StopAll.register(this); // 「すべて終了」で閉じる
        String file = getIntent().getStringExtra(EXTRA_FILE);
        String origin = getIntent().getStringExtra(EXTRA_ORIGIN);
        if (file == null) {
            finish();
            return;
        }
        if (origin == null) origin = file;
        Lang lang = Lang.of(origin);
        String source;
        try {
            source = readText(new File(file));
        } catch (IOException e) {
            Toast.makeText(this, "読み込めませんでした: " + e.getMessage(), Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        if (lang == null || lang.type != Lang.Type.WEB) {
            finish();
            return;
        }
        if (BigJs.needs(lang) && !BigJs.enabled(this)) {
            Toast.makeText(this, BigJs.NOT_INSTALLED, Toast.LENGTH_LONG).show();
            finish();
            return;
        }

        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setBackgroundColor(0xFF000000);
        web = new WebView(this);
        web.setBackgroundColor(0xFF000000);
        web.setWebViewClient(new WebViewClient());
        // ファイルの選択 (<input type="file">) とダウンロードを使えるようにする
        files = WebFiles.attach(this, web);
        final boolean hta = RunBridge.isHta(origin);
        RunBridge bridge = new RunBridge(lang.id, "game", new File(origin).getName(), source,
                new RunBridge.Listener() {
                    @Override
                    public void onOutput(String text, boolean error) {
                        // ゲームモードでは出力は使わない (エラーはページの上に表示される)
                    }

                    @Override
                    public void onExit(int code) {
                        // ゲームモードのページは自分からは終わらない。HTA の window.close() だけは、閉じる
                        if (hta) runOnUiThread(() -> finish());
                    }
                });
        bridge.track(WebStore.dir(this), new File(origin).getAbsolutePath());
        RunBridge.attach(web, bridge);
        col.addView(web, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        Button close = GameKeys.button(this, "✕ 閉じる");
        close.setOnClickListener(v -> finish());
        final String path = new File(origin).getAbsolutePath();
        Button reset = GameKeys.button(this, "⟲ 初期化");
        reset.setOnClickListener(v -> confirmReset(path));
        col.addView(GameKeys.bar(this, (k, down) -> web.evaluateJavascript(
                "window.__brKey&&__brKey('" + (down ? "keydown" : "keyup") + "','" + k.key + "','"
                        + k.code + "'," + k.keyCode + ")", null), reset, close));
        setContentView(col);
        setTitle(new File(origin).getName());
        local = RunBridge.load(web, bridge, new File(origin).getParentFile());
    }

    /** このゲームの保存 (localStorage のうち、このゲームが使ったキー) を消して、始めから動かす */
    private void confirmReset(final String path) {
        final WebStore.Game g = WebStore.gameFor(this, path);
        if (g == null || g.keys.isEmpty()) {
            new android.app.AlertDialog.Builder(this)
                    .setTitle("このゲームを初期化")
                    .setMessage("このゲームが保存に使ったキーの記録が、まだありません (保存をしないゲームか、まだ保存していません)。"
                            + "「localStorage の管理」で、キーを選んで消すこともできます。")
                    .setPositiveButton("管理を開く", (d, w) -> startActivity(new android.content.Intent(this, StorageActivity.class)
                            .putExtra(StorageActivity.EXTRA_PATH, path)))
                    .setNegativeButton("閉じる", null)
                    .show();
            return;
        }
        new android.app.AlertDialog.Builder(this)
                .setTitle("このゲームを初期化")
                .setMessage("このゲームの保存 (localStorage のキー " + g.keys.size() + " 個) を消して、始めから動かします。"
                        + "元には戻せません (「localStorage の管理」で先に書き出しておけます)。")
                .setPositiveButton("初期化する", (d, w) -> reset(g.keys))
                .setNeutralButton("管理を開く", (d, w) -> startActivity(new android.content.Intent(this, StorageActivity.class)
                        .putExtra(StorageActivity.EXTRA_PATH, path)))
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private void reset(final java.util.List<String> keys) {
        if (web == null) return;
        // 先にゲームのページを閉じる (閉じるときに保存するゲームがあるため)。それから同じ場所 (file://) の空のページで消す
        web.setWebViewClient(new WebViewClient() {
            private boolean done;

            @Override
            public void onPageFinished(WebView view, String url) {
                if (done) return;
                done = true;
                view.evaluateJavascript(WebStore.removeScript(keys), v -> {
                    Toast.makeText(WebGameActivity.this, "初期化しました", Toast.LENGTH_SHORT).show();
                    recreate();
                });
            }
        });
        web.loadDataWithBaseURL("file:///android_asset/run/", "<!doctype html><html><body style=\"background:#000\"></body></html>",
                "text/html", "UTF-8", null);
    }

    static String readText(File f) throws IOException {
        if (f.length() > MAX_SOURCE) throw new IOException("ファイルが大きすぎます");
        try (InputStream in = new FileInputStream(f)) {
            java.io.ByteArrayOutputStream bo = new java.io.ByteArrayOutputStream();
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) bo.write(buf, 0, n);
            return new String(bo.toByteArray(), StandardCharsets.UTF_8);
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        if (web != null) web.onPause(); // 裏に回ったらゲームを止める (音も止まる)
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (web != null) web.onResume();
    }

    @Override
    protected void onDestroy() {
        // <localbase> の通信は、ページを閉じたら止める
        if (local != null) {
            local.stop();
            local = null;
        }
        if (web != null) {
            ((ViewGroup) web.getParent()).removeView(web);
            web.destroy();
        }
        super.onDestroy();
    }
}
