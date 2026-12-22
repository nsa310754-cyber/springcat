package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.DownloadManager;
import android.content.ActivityNotFoundException;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.provider.MediaStore;
import android.webkit.CookieManager;
import android.webkit.JavascriptInterface;
import android.webkit.MimeTypeMap;
import android.webkit.URLUtil;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;

/**
 * ゲームモードのページ (HTML・JS など) で、ファイルの選択 (&lt;input type="file"&gt;) と
 * ダウンロードを使えるようにする。
 *
 * - ファイルの選択: Android のファイルを選ぶ画面を開き、選んだものをページへ渡す (複数・種類の指定にも対応)
 * - ダウンロード: http / https のものは Android のダウンロード (通知付き) で「ダウンロード」フォルダへ。
 *   ページの中で作ったもの (blob: と data: の URL。a.download で保存するゲームのセーブデータなど) は、
 *   ページから受け取って「ダウンロード」フォルダへ書く。ページ側のしかけは harness.js (window.BRFILES を使う)
 */
final class WebFiles {

    static final int REQUEST_CHOOSE = 0x5eb1;
    /** ページから受け取るファイルの上限 */
    private static final int MAX_BYTES = 100 * 1024 * 1024;

    private final Activity activity;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private ValueCallback<Uri[]> pending;

    private WebFiles(Activity activity) {
        this.activity = activity;
    }

    /** web につなぐ。activity の onActivityResult から {@link #onResult} を呼ぶこと */
    @android.annotation.SuppressLint("AddJavascriptInterface")
    static WebFiles attach(Activity activity, WebView web) {
        final WebFiles w = new WebFiles(activity);
        web.setWebChromeClient(new WebChromeClient() {
            @Override
            public boolean onShowFileChooser(WebView view, ValueCallback<Uri[]> callback, FileChooserParams params) {
                return w.choose(callback, params);
            }
        });
        web.setDownloadListener((url, userAgent, disposition, mime, length) -> {
            String name = URLUtil.guessFileName(url, disposition, mime);
            if (url.startsWith("blob:")) {
                // 多くはページ側 (harness.js) で先に受け取るが、そこで取れなかったもの
                web.evaluateJavascript("window.__brSaveBlob&&__brSaveBlob(" + jsString(url) + ","
                        + jsString(name) + ")", null);
            } else if (url.startsWith("data:")) {
                w.saveDataUrl(name, url);
            } else {
                w.download(url, name, userAgent, mime);
            }
        });
        web.addJavascriptInterface(w.new Bridge(), "BRFILES");
        return w;
    }

    private static String jsString(String s) {
        StringBuilder sb = new StringBuilder("\"");
        for (char c : s.toCharArray()) {
            if (c == '"' || c == '\\') sb.append('\\').append(c);
            else if (c < 0x20 || c == 0x2028 || c == 0x2029) sb.append(String.format("\\u%04x", (int) c));
            else sb.append(c);
        }
        return sb.append('"').toString();
    }

    // ------------------------------------------------------------- ファイルの選択

    private boolean choose(ValueCallback<Uri[]> callback, WebChromeClient.FileChooserParams params) {
        if (pending != null) pending.onReceiveValue(null);
        pending = callback;
        Intent i = new Intent(Intent.ACTION_GET_CONTENT).addCategory(Intent.CATEGORY_OPENABLE);
        List<String> mimes = new ArrayList<>();
        for (String a : params.getAcceptTypes()) {
            for (String t : a.split(",")) {
                t = t.trim().toLowerCase(java.util.Locale.ROOT);
                if (t.isEmpty()) continue;
                if (t.startsWith(".")) {
                    // 拡張子 (.json など) は種類に直す。分からなければ、すべてから選んでもらう
                    String m = MimeTypeMap.getSingleton().getMimeTypeFromExtension(t.substring(1));
                    t = m != null ? m : "*/*";
                }
                if (!mimes.contains(t)) mimes.add(t);
            }
        }
        if (mimes.isEmpty() || mimes.contains("*/*")) {
            i.setType("*/*");
        } else if (mimes.size() == 1) {
            i.setType(mimes.get(0));
        } else {
            i.setType("*/*");
            i.putExtra(Intent.EXTRA_MIME_TYPES, mimes.toArray(new String[0]));
        }
        if (params.getMode() == WebChromeClient.FileChooserParams.MODE_OPEN_MULTIPLE) {
            i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        }
        try {
            activity.startActivityForResult(Intent.createChooser(i, "ファイルを選ぶ"), REQUEST_CHOOSE);
            return true;
        } catch (ActivityNotFoundException e) {
            pending = null;
            toast("ファイルを選ぶ画面を開けませんでした");
            return false;
        }
    }

    /** onActivityResult から呼ぶ。このクラスの結果なら true */
    boolean onResult(int requestCode, int resultCode, Intent data) {
        if (requestCode != REQUEST_CHOOSE) return false;
        ValueCallback<Uri[]> cb = pending;
        pending = null;
        if (cb == null) return true;
        Uri[] result = null;
        if (resultCode == Activity.RESULT_OK && data != null) {
            if (data.getClipData() != null) {
                int n = data.getClipData().getItemCount();
                result = new Uri[n];
                for (int k = 0; k < n; k++) result[k] = data.getClipData().getItemAt(k).getUri();
            } else if (data.getData() != null) {
                result = new Uri[]{data.getData()};
            }
        }
        cb.onReceiveValue(result); // 取り消したときも null を渡す (渡さないと、次から選べなくなる)
        return true;
    }

    // ------------------------------------------------------------- ダウンロード

    /** http / https: Android のダウンロード (通知が出る) に任せる */
    private void download(String url, String name, String userAgent, String mime) {
        if (!url.startsWith("http://") && !url.startsWith("https://")) {
            toast("この形のダウンロードには対応していません: " + url);
            return;
        }
        if (PowerSave.on(activity)) {
            toast("バッテリー最適化モードなので、ダウンロードはできません (設定 → システムで切れます)");
            return;
        }
        try {
            DownloadManager.Request r = new DownloadManager.Request(Uri.parse(url));
            String cookie = CookieManager.getInstance().getCookie(url);
            if (cookie != null) r.addRequestHeader("Cookie", cookie);
            if (userAgent != null) r.addRequestHeader("User-Agent", userAgent);
            if (mime != null && !mime.isEmpty()) r.setMimeType(mime);
            r.setTitle(safeName(name));
            r.setNotificationVisibility(DownloadManager.Request.VISIBILITY_VISIBLE_NOTIFY_COMPLETED);
            r.setDestinationInExternalPublicDir(Environment.DIRECTORY_DOWNLOADS, safeName(name));
            DownloadManager dm = (DownloadManager) activity.getSystemService(Context.DOWNLOAD_SERVICE);
            dm.enqueue(r);
            toast("ダウンロードを始めました: " + safeName(name));
        } catch (RuntimeException e) {
            toast("ダウンロードできませんでした: " + e.getMessage());
        }
    }

    private void saveDataUrl(String name, String url) {
        int comma = url.indexOf(',');
        if (comma < 0) return;
        String head = url.substring(5, comma);
        String body = url.substring(comma + 1);
        byte[] bytes;
        try {
            if (head.endsWith(";base64")) {
                bytes = android.util.Base64.decode(body, android.util.Base64.DEFAULT);
            } else {
                bytes = Uri.decode(body).getBytes(java.nio.charset.StandardCharsets.UTF_8);
            }
        } catch (IllegalArgumentException e) {
            toast("保存できませんでした (データの形が正しくありません)");
            return;
        }
        String mime = head.replace(";base64", "");
        save(name, mime.isEmpty() ? null : mime, bytes);
    }

    /** ダウンロードのフォルダに書く。Android 10 からは許可なしで書ける場所 (MediaStore) を使う */
    private void save(String name, String mime, byte[] bytes) {
        name = safeName(name);
        if (mime == null || mime.isEmpty()) {
            int dot = name.lastIndexOf('.');
            String m = dot > 0 ? MimeTypeMap.getSingleton().getMimeTypeFromExtension(
                    name.substring(dot + 1).toLowerCase(java.util.Locale.ROOT)) : null;
            mime = m != null ? m : "application/octet-stream";
        }
        try {
            if (Build.VERSION.SDK_INT >= 29) {
                ContentValues v = new ContentValues();
                v.put(MediaStore.MediaColumns.DISPLAY_NAME, name);
                v.put(MediaStore.MediaColumns.MIME_TYPE, mime);
                v.put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS);
                Uri u = activity.getContentResolver().insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, v);
                if (u == null) throw new IOException("保存先を作れませんでした");
                try (OutputStream os = activity.getContentResolver().openOutputStream(u)) {
                    if (os == null) throw new IOException("保存先を開けませんでした");
                    os.write(bytes);
                }
            } else {
                File dir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS);
                dir.mkdirs();
                File f = new File(dir, name);
                int dot = name.lastIndexOf('.');
                for (int k = 1; f.exists(); k++) {
                    f = new File(dir, dot > 0 ? name.substring(0, dot) + " (" + k + ")" + name.substring(dot)
                            : name + " (" + k + ")");
                }
                try (OutputStream os = new FileOutputStream(f)) {
                    os.write(bytes);
                }
            }
            toast("「ダウンロード」に保存しました: " + name);
        } catch (IOException | RuntimeException e) {
            toast("保存できませんでした: " + e.getMessage());
        }
    }

    /** ファイル名に使えない文字を除く */
    static String safeName(String name) {
        String n = name == null ? "" : name.replaceAll("[\\\\/:*?\"<>|\\p{Cntrl}]", "_").trim();
        while (n.startsWith(".")) n = n.substring(1);
        if (n.isEmpty()) n = "download";
        if (n.length() > 120) n = n.substring(n.length() - 120);
        return n;
    }

    private void toast(String s) {
        ui.post(() -> Toast.makeText(activity, s, Toast.LENGTH_LONG).show());
    }

    /** ページ (harness.js) から見える窓口 window.BRFILES */
    final class Bridge {
        /** ページの中で作ったファイル (base64 で受け取る) を保存する */
        @JavascriptInterface
        public void save(String name, String mime, String base64) {
            if (base64 == null || base64.length() > MAX_BYTES / 3 * 4 + 4) {
                toast("大きすぎるので保存できません (100MB まで)");
                return;
            }
            byte[] bytes;
            try {
                bytes = android.util.Base64.decode(base64, android.util.Base64.DEFAULT);
            } catch (IllegalArgumentException e) {
                toast("保存できませんでした (データの形が正しくありません)");
                return;
            }
            WebFiles.this.save(name, mime, bytes);
        }

        @JavascriptInterface
        public void saveDataUrl(String name, String url) {
            if (url != null && url.startsWith("data:") && url.length() < MAX_BYTES / 3 * 4 + 1024) {
                WebFiles.this.saveDataUrl(name, url);
            }
        }

        /** a download の http / https のリンク */
        @JavascriptInterface
        public void download(String url, String name) {
            ui.post(() -> WebFiles.this.download(url, name == null || name.isEmpty()
                    ? URLUtil.guessFileName(url, null, null) : name, null, null));
        }
    }
}
