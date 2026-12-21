package site.ragdollp.waybackdl;

import android.Manifest;
import android.app.Activity;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.MediaStore;
import android.util.Base64;
import android.webkit.JavascriptInterface;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Toast;

import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

public class MainActivity extends Activity {
    private WebView web;
    private boolean pageReady = false;
    private String pendingUrl = null;

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        web = new WebView(this);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        web.addJavascriptInterface(new Bridge(), "Native");
        web.setWebViewClient(new WebViewClient() {
            @Override
            public void onPageFinished(WebView v, String url) {
                pageReady = true;
                if (pendingUrl != null) { pushUrl(pendingUrl); pendingUrl = null; }
            }
            @Override
            public boolean shouldOverrideUrlLoading(WebView v, String url) {
                openExternal(url);
                return true;
            }
        });
        setContentView(web);
        pendingUrl = urlFromIntent(getIntent());
        web.loadUrl("file:///android_asset/index.html");
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        String u = urlFromIntent(intent);
        if (u == null) return;
        if (pageReady) pushUrl(u); else pendingUrl = u;
    }

    @Override
    public void onBackPressed() {
        if (web.canGoBack()) web.goBack(); else super.onBackPressed();
    }

    private void pushUrl(String u) {
        web.evaluateJavascript("window.setUrlAndGo(" + JSONObject.quote(u) + ")", null);
    }

    private static String urlFromIntent(Intent it) {
        if (it == null || !Intent.ACTION_SEND.equals(it.getAction())) return null;
        String text = it.getStringExtra(Intent.EXTRA_TEXT);
        if (text == null) return null;
        Matcher m = Pattern.compile("https?://\\S+").matcher(text);
        String first = null;
        while (m.find()) {
            String u = m.group();
            if (first == null) first = u;
            if (u.contains("archive.org/web/")) return u;
        }
        return first != null ? first : text.trim();
    }

    private void openExternal(String url) {
        try { startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url))); }
        catch (Exception e) { toast("開けません: " + e.getMessage()); }
    }

    private void toast(final String msg) {
        runOnUiThread(new Runnable() { public void run() {
            Toast.makeText(MainActivity.this, msg, Toast.LENGTH_LONG).show();
        }});
    }

    private void js(final String code) {
        runOnUiThread(new Runnable() { public void run() { web.evaluateJavascript(code, null); }});
    }

    /** ネイティブで取得するのでブラウザのCORS制限を受けない */
    static Object[] httpGet(String url) throws Exception {
        String cur = url;
        for (int hop = 0; hop < 12; hop++) {
            HttpURLConnection c = (HttpURLConnection) new URL(cur).openConnection();
            c.setInstanceFollowRedirects(false);
            c.setConnectTimeout(20000);
            c.setReadTimeout(60000);
            c.setRequestProperty("User-Agent",
                "Mozilla/5.0 (Linux; Android) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120 Mobile Safari/537.36 WaybackDL/1.0");
            c.setRequestProperty("Accept", "text/html,*/*");
            int code = c.getResponseCode();
            if (code >= 300 && code < 400) {
                String loc = c.getHeaderField("Location");
                c.disconnect();
                if (loc == null) throw new Exception("HTTP " + code + " (リダイレクト先なし)");
                cur = new URL(new URL(cur), loc).toString();
                continue;
            }
            InputStream in = code >= 400 ? c.getErrorStream() : c.getInputStream();
            if (code >= 400) {
                if (in != null) in.close();
                c.disconnect();
                throw new Exception("HTTP " + code + (code == 404 ? "（アーカイブが見つかりません）" : ""));
            }
            ByteArrayOutputStream bo = new ByteArrayOutputStream();
            byte[] buf = new byte[16384];
            int n;
            while ((n = in.read(buf)) > 0) bo.write(buf, 0, n);
            in.close();
            String ct = c.getContentType();
            c.disconnect();
            return new Object[]{bo.toByteArray(), ct == null ? "" : ct, cur};
        }
        throw new Exception("リダイレクトが多すぎます");
    }

    String saveToDownloads(String name, byte[] data, String mime) throws Exception {
        if (Build.VERSION.SDK_INT >= 29) {
            ContentResolver cr = getContentResolver();
            ContentValues v = new ContentValues();
            v.put(MediaStore.MediaColumns.DISPLAY_NAME, name);
            v.put(MediaStore.MediaColumns.MIME_TYPE, mime);
            v.put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS + "/WaybackDL");
            Uri uri = cr.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, v);
            if (uri == null) throw new Exception("保存先を作れません");
            OutputStream os = cr.openOutputStream(uri);
            os.write(data);
            os.close();
            return "Download/WaybackDL/" + name;
        } else {
            if (Build.VERSION.SDK_INT >= 23 &&
                checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) != PackageManager.PERMISSION_GRANTED) {
                runOnUiThread(new Runnable() { public void run() {
                    requestPermissions(new String[]{Manifest.permission.WRITE_EXTERNAL_STORAGE}, 1);
                }});
                throw new Exception("ストレージ権限を許可してから、もう一度ダウンロードを押してください");
            }
            File dir = new File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS), "WaybackDL");
            dir.mkdirs();
            File f = new File(dir, name);
            FileOutputStream fo = new FileOutputStream(f);
            fo.write(data);
            fo.close();
            return f.getAbsolutePath();
        }
    }

    class Bridge {
        @JavascriptInterface
        public void fetch(final String url, final String cbId) {
            new Thread(new Runnable() { public void run() {
                try {
                    Object[] r = httpGet(url);
                    String b64 = Base64.encodeToString((byte[]) r[0], Base64.NO_WRAP);
                    js("window.__nativeDone(" + JSONObject.quote(cbId) + ",true,'" + b64 + "',"
                        + JSONObject.quote((String) r[1]) + "," + JSONObject.quote((String) r[2]) + ",'')");
                } catch (Throwable e) {
                    String m = e.getMessage() == null ? e.toString() : e.getMessage();
                    js("window.__nativeDone(" + JSONObject.quote(cbId) + ",false,'','',''," + JSONObject.quote(m) + ")");
                }
            }}).start();
        }

        @JavascriptInterface
        public String save(String name, String b64, String mime) {
            try {
                String where = saveToDownloads(name.replaceAll("[\\\\/:*?\"<>|]", "_"), Base64.decode(b64, Base64.DEFAULT), mime);
                toast("保存しました: " + where);
                return "OK:" + where;
            } catch (Throwable e) {
                String m = e.getMessage() == null ? e.toString() : e.getMessage();
                toast("保存失敗: " + m);
                return "NG:" + m;
            }
        }

        @JavascriptInterface
        public void open(String url) { openExternal(url); }
    }
}
