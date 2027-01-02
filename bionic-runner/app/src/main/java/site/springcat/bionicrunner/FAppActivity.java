package site.springcat.bionicrunner;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Base64;
import android.view.View;
import android.view.WindowManager;
import android.webkit.WebMessage;
import android.webkit.WebMessagePort;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebStorage;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.zip.ZipFile;

/**
 * FApp (.fapp) を動かす、Mac に似せた専用の画面 (Wine の画面のようなもの)。
 * 上にメニューバー、真ん中に窓、下に Dock がある「デスクトップ」を HTML で描き (assets/fapp/shell.html)、
 * 窓の中で FApp を動かす。
 *
 * - HTML の FApp: アプリごとに別の場所 (https://<識別子から作った名前>.fapp.local/) で開く。中身は .fapp の
 *   Contents/Resources/ から直接読む (取り出さない)。インターネットにはつながない (ほかの場所への読み込みは全部断る)
 * - Swift などで作った FApp (Contents/MacOS/<実行ファイル>): その実行ファイル (Android 用の ELF) を動かし、
 *   窓の中の文字端末に映す (ゲームモードと同じ。色・カーソル移動も使える)
 *
 * デスクトップ (shell.html) とだけ、専用の通り道 (WebMessagePort) で話す。FApp の中からは、この通り道に
 * 触れない (FApp ができるのは、デスクトップに頼むことだけ: メニュー・知らせ・ファイルの保存と読み込み)。
 */
public class FAppActivity extends Activity {

    /** 開く .fapp (確かめてから「アプリケーション」に入れて開く) */
    static final String EXTRA_FILE = "file";

    static final String SHELL_HOST = "shell.fapp.local";
    private static final String SHELL = "https://" + SHELL_HOST;
    private static final int REQ_SAVE = 1, REQ_OPEN = 2, REQ_INSTALL = 3, REQ_MAC = 4;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private WebView web;
    private WebMessagePort port;
    /** 動かす場所の名前 → FApp */
    private final Map<String, FApp.Info> byHost = new ConcurrentHashMap<>();
    private final Map<String, ZipFile> zips = new ConcurrentHashMap<>();
    /** 窓の番号 → 動いているプログラム */
    private final Map<String, Process> procs = new ConcurrentHashMap<>();
    private String launchId;
    private String pendingReq, pendingName, pendingText;
    private volatile boolean destroyed;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
        if (getActionBar() != null) getActionBar().hide();
        web = new WebView(this);
        web.setBackgroundColor(0xFF1E3A5F);
        setContentView(web);
        web.setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setAllowFileAccess(false);
        s.setAllowContentAccess(false);
        s.setSupportMultipleWindows(false);
        s.setJavaScriptCanOpenWindowsAutomatically(false);
        s.setMediaPlaybackRequiresUserGesture(false);
        s.setCacheMode(WebSettings.LOAD_NO_CACHE);
        web.setWebViewClient(new Client());
        web.setWebChromeClient(new android.webkit.WebChromeClient());

        String file = getIntent().getStringExtra(EXTRA_FILE);
        final android.content.Context app = getApplicationContext();
        new Thread(() -> {
            String err = null;
            if (file != null) {
                try {
                    launchId = FApp.install(app, new File(file)).id;
                } catch (IOException e) {
                    err = e.getMessage();
                }
            }
            refreshApps();
            final String e2 = err;
            ui.post(() -> {
                if (destroyed) return;
                if (e2 != null) Toast.makeText(this, "開けませんでした: " + e2, Toast.LENGTH_LONG).show();
                web.loadUrl(SHELL + "/");
            });
        }, "fapp-load").start();
    }

    private void refreshApps() {
        List<FApp.Info> list = FApp.installed(getApplicationContext());
        Map<String, FApp.Info> m = new HashMap<>();
        for (FApp.Info i : list) m.put(i.host(), i);
        for (String h : byHost.keySet()) {
            FApp.Info old = byHost.get(h), now = m.get(h);
            if (now == null || old == null || old.file.lastModified() != now.file.lastModified()) closeZip(h);
        }
        byHost.keySet().retainAll(m.keySet());
        byHost.putAll(m);
    }

    private void closeZip(String host) {
        ZipFile z = zips.remove(host);
        if (z != null) {
            try {
                z.close();
            } catch (IOException ignored) {
                // 閉じられなくても続ける
            }
        }
    }

    @Override
    protected void onDestroy() {
        destroyed = true;
        for (Process p : procs.values()) p.destroy();
        procs.clear();
        for (String h : zips.keySet()) closeZip(h);
        if (port != null) port.close();
        web.destroy();
        super.onDestroy();
    }

    @Override
    public void onBackPressed() {
        if (port == null) {
            super.onBackPressed();
            return;
        }
        send(obj("t", "back"));
    }

    // ------------------------------------------------------------------ 読み込み (インターネットにはつながない)

    private final class Client extends WebViewClient {
        @Override
        public WebResourceResponse shouldInterceptRequest(WebView view, WebResourceRequest req) {
            Uri u = req.getUrl();
            String host = u.getHost() == null ? "" : u.getHost();
            if (!"https".equals(u.getScheme())) return deny();
            try {
                if (host.equals(SHELL_HOST)) return shell(u.getPath());
                FApp.Info info = byHost.get(host);
                if (info != null) return appFile(info, u.getPath());
            } catch (IOException | RuntimeException e) {
                return deny();
            }
            return deny();
        }

        @Override
        public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest req) {
            // ページの移動は、アプリの中の場所だけ (外のサイトへは行かない)
            String h = req.getUrl().getHost();
            return h == null || !(h.equals(SHELL_HOST) || byHost.containsKey(h));
        }

        @Override
        public void onPageFinished(WebView view, String url) {
            if (url != null && url.startsWith(SHELL)) connect();
        }
    }

    private static WebResourceResponse deny() {
        return new WebResourceResponse("text/plain", "utf-8", 403, "Forbidden", new HashMap<>(),
                new ByteArrayInputStream(new byte[0]));
    }

    private static Map<String, String> headers() {
        Map<String, String> h = new HashMap<>();
        // 外への通信 (WebSocket なども) を断る。インラインのスクリプトと data: の画像は使える
        h.put("Content-Security-Policy", "default-src 'self' 'unsafe-inline' 'unsafe-eval' data: blob:; "
                + "connect-src 'self' data: blob:; frame-ancestors " + SHELL);
        h.put("Cache-Control", "no-store");
        return h;
    }

    private WebResourceResponse shell(String path) throws IOException {
        String p = path == null || path.equals("/") ? "shell.html" : path.replaceFirst("^/+", "");
        if (!p.matches("[a-z0-9_-]+\\.(html|js|css)")) return deny();
        InputStream in = getAssets().open("fapp/" + p);
        Map<String, String> h = headers();
        h.put("Content-Security-Policy", "default-src 'self' 'unsafe-inline' data: blob: https://*.fapp.local; "
                + "connect-src 'self'");
        return new WebResourceResponse(FApp.mimeOf(p), "utf-8", 200, "OK", h, in);
    }

    private WebResourceResponse appFile(FApp.Info info, String path) throws IOException {
        String p = path == null ? "" : path.replaceFirst("^/+", "");
        if (p.equals(".fapp/fapp.js")) {
            return new WebResourceResponse("text/javascript", "utf-8", 200, "OK", headers(), getAssets().open("fapp/fapp.js"));
        }
        if (p.isEmpty()) p = info.main;
        ZipFile z = zips.get(info.host());
        if (z == null) {
            z = new ZipFile(info.file);
            zips.put(info.host(), z);
        }
        byte[] data = FApp.resource(z, p);
        if (data == null) {
            return new WebResourceResponse("text/plain", "utf-8", 404, "Not Found", headers(),
                    new ByteArrayInputStream(new byte[0]));
        }
        String mime = FApp.mimeOf(p);
        if (mime.equals("text/html")) data = injectRuntime(new String(data, StandardCharsets.UTF_8)).getBytes(StandardCharsets.UTF_8);
        return new WebResourceResponse(mime, mime.startsWith("text/") ? "utf-8" : null, 200, "OK", headers(),
                new ByteArrayInputStream(data));
    }

    /** HTML の頭に、デスクトップと話すための部品 (fapp.js) を入れる */
    private static String injectRuntime(String html) {
        String tag = "<script src=\"/.fapp/fapp.js\"></script>";
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("<head[^>]*>", java.util.regex.Pattern.CASE_INSENSITIVE).matcher(html);
        if (m.find()) return html.substring(0, m.end()) + tag + html.substring(m.end());
        return tag + html;
    }

    // ------------------------------------------------------------------ デスクトップとの通り道

    private void connect() {
        if (port != null) port.close();
        WebMessagePort[] ch = web.createWebMessageChannel();
        port = ch[0];
        port.setWebMessageCallback(new WebMessagePort.WebMessageCallback() {
            @Override
            public void onMessage(WebMessagePort p, WebMessage message) {
                String d = message.getData();
                ui.post(() -> {
                    try {
                        onShell(new JSONObject(d == null ? "{}" : d));
                    } catch (JSONException e) {
                        // 形の違うものは捨てる
                    }
                });
            }
        });
        web.postWebMessage(new WebMessage("fapp-port", new WebMessagePort[]{ch[1]}), Uri.parse(SHELL));
    }

    private void send(JSONObject o) {
        if (port != null && !destroyed) port.postMessage(new WebMessage(o.toString()));
    }

    private static JSONObject obj(Object... kv) {
        JSONObject o = new JSONObject();
        try {
            for (int i = 0; i + 1 < kv.length; i += 2) o.put((String) kv[i], kv[i + 1]);
        } catch (JSONException ignored) {
            // 決まった形だけなので起きない
        }
        return o;
    }

    private void sendApps() {
        JSONArray list = new JSONArray();
        for (FApp.Info i : FApp.installed(getApplicationContext())) {
            try {
                list.put(i.toJson().put("terminal", i.executable != null));
            } catch (JSONException ignored) {
                // 飛ばす
            }
        }
        send(obj("t", "apps", "list", list, "launch", launchId == null ? "" : launchId));
        launchId = null;
    }

    private void onShell(JSONObject m) {
        switch (m.optString("t")) {
            case "apps":
                new Thread(() -> {
                    refreshApps();
                    ui.post(this::sendApps);
                }, "fapp-apps").start();
                break;
            case "quit":
                finish();
                break;
            case "toast":
                Toast.makeText(this, m.optString("text"), Toast.LENGTH_SHORT).show();
                break;
            case "save": {
                pendingReq = m.optString("req");
                pendingText = m.optString("text");
                pendingName = m.optString("name", "名称未設定.txt");
                Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
                        .setType("text/plain").putExtra(Intent.EXTRA_TITLE, pendingName);
                start(i, REQ_SAVE);
                break;
            }
            case "open": {
                pendingReq = m.optString("req");
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
                start(i, REQ_OPEN);
                break;
            }
            case "install": {
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
                start(i, REQ_INSTALL);
                break;
            }
            case "convertMac": {
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
                start(i, REQ_MAC);
                break;
            }
            case "remove": {
                String id = m.optString("id");
                FApp.Info info = null;
                for (FApp.Info i : byHost.values()) if (i.id.equals(id)) info = i;
                if (info != null) {
                    closeZip(info.host());
                    WebStorage.getInstance().deleteOrigin("https://" + info.host());
                    FApp.remove(this, id);
                }
                new Thread(() -> {
                    refreshApps();
                    ui.post(this::sendApps);
                }, "fapp-apps").start();
                break;
            }
            case "run":
                run(m.optString("wid"), m.optString("id"), m.optInt("cols", 80), m.optInt("rows", 24));
                break;
            case "stdin": {
                Process p = procs.get(m.optString("wid"));
                if (p != null) {
                    byte[] b = m.optString("data").getBytes(StandardCharsets.UTF_8);
                    new Thread(() -> {
                        try {
                            OutputStream o = p.getOutputStream();
                            o.write(b);
                            o.flush();
                        } catch (IOException ignored) {
                            // 終わっていれば捨てる
                        }
                    }, "fapp-stdin").start();
                }
                break;
            }
            case "kill": {
                Process p = procs.remove(m.optString("wid"));
                if (p != null) p.destroy();
                break;
            }
            default:
                break;
        }
    }

    private void start(Intent i, int req) {
        try {
            startActivityForResult(i, req);
        } catch (RuntimeException e) {
            Toast.makeText(this, "ファイルを選ぶ画面を開けません", Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onActivityResult(int req, int result, Intent data) {
        super.onActivityResult(req, result, data);
        Uri u = result == RESULT_OK && data != null ? data.getData() : null;
        final String r = pendingReq;
        if (req == REQ_SAVE) {
            if (u == null) {
                send(obj("t", "file", "req", r, "ok", false));
                return;
            }
            try (OutputStream o = getContentResolver().openOutputStream(u)) {
                if (o == null) throw new IOException("書けません");
                o.write(pendingText.getBytes(StandardCharsets.UTF_8));
                send(obj("t", "file", "req", r, "ok", true, "name", pendingName));
            } catch (IOException e) {
                send(obj("t", "file", "req", r, "ok", false, "error", e.getMessage()));
            }
            pendingText = null;
        } else if (req == REQ_OPEN) {
            if (u == null) {
                send(obj("t", "file", "req", r, "ok", false));
                return;
            }
            try (InputStream in = getContentResolver().openInputStream(u)) {
                if (in == null) throw new IOException("読めません");
                String text = new String(FApp.readAll(in, 8 * 1024 * 1024), StandardCharsets.UTF_8);
                send(obj("t", "file", "req", r, "ok", true, "text", text, "name", displayName(u)));
            } catch (IOException e) {
                send(obj("t", "file", "req", r, "ok", false, "error", e.getMessage()));
            }
        } else if ((req == REQ_INSTALL || req == REQ_MAC) && u != null) {
            final boolean mac = req == REQ_MAC;
            final String name = displayName(u);
            send(obj("t", "busy", "text", mac ? "Mac のアプリを調べて、変換しています…" : "FApp を確かめています…"));
            final android.content.Context app = getApplicationContext();
            new Thread(() -> {
                File tmp = new File(getCacheDir(), "fapp-in-" + System.nanoTime());
                String msg;
                String id = null;
                try {
                    try (InputStream in = getContentResolver().openInputStream(u)) {
                        if (in == null) throw new IOException("読めません");
                        java.nio.file.Files.copy(in, tmp.toPath());
                    }
                    if (mac) {
                        MacConvert.Result res = MacConvert.convert(app, tmp, name);
                        msg = res.report;
                        if (res.fapp != null) {
                            id = FApp.install(app, res.fapp).id;
                            res.fapp.delete();
                        }
                    } else {
                        FApp.Info i = FApp.install(app, tmp);
                        id = i.id;
                        msg = "「" + i.name + "」を入れました";
                    }
                } catch (IOException | RuntimeException e) {
                    msg = (mac ? "変換できませんでした: " : "入れられませんでした: ") + e.getMessage();
                } finally {
                    tmp.delete();
                }
                refreshApps();
                final String m2 = msg, id2 = id;
                ui.post(() -> {
                    launchId = id2;
                    sendApps();
                    send(obj("t", "report", "title", mac ? "Mac のアプリの変換" : "FApp を入れる", "text", m2));
                });
            }, "fapp-install").start();
        }
    }

    private String displayName(Uri u) {
        try (android.database.Cursor c = getContentResolver().query(u,
                new String[]{android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getString(0);
        } catch (RuntimeException ignored) {
            // 名前が分からなくても続ける
        }
        return "file";
    }

    // ------------------------------------------------------------------ Swift などの実行ファイルの FApp

    private void run(final String wid, final String id, final int cols, final int rows) {
        FApp.Info info = null;
        for (FApp.Info i : byHost.values()) if (i.id.equals(id)) info = i;
        if (info == null || info.executable == null) return;
        final FApp.Info in = info;
        new Thread(() -> {
            Process p;
            try {
                File exe = FApp.extractExecutable(getApplicationContext(), in);
                String lib = getApplicationInfo().nativeLibraryDir;
                java.util.List<String> cmd = new java.util.ArrayList<>();
                File pty = new File(lib, "libptyrun.so");
                if (pty.isFile()) cmd.add(pty.getAbsolutePath());
                if (MachORun.looksLike(exe)) {
                    // 中身が本物の Mac のプログラム (Mach-O) なら、Mach-O のローダーで動かす
                    MachORun.Info mi = MachORun.probe(exe);
                    if (!MachORun.canRun(getApplicationContext(), mi)) {
                        String why = MachORun.whyNot(getApplicationContext(), mi);
                        throw new IOException("中身が Mac のプログラムですが、この端末では動かせません"
                                + (why != null ? " (" + why + ")" : ""));
                    }
                    cmd.addAll(MachORun.command(getApplicationContext(), exe));
                } else {
                    cmd.addAll(CpuExtra.command(exe));
                }
                ProcessBuilder pb = new ProcessBuilder(cmd).redirectErrorStream(true);
                Map<String, String> env = pb.environment();
                env.putAll(MachORun.x86Env(getApplicationContext()));
                env.put("BR_COLS", String.valueOf(cols));
                android.util.DisplayMetrics dm = getResources().getDisplayMetrics();
                env.put("MACHORUN_SCREEN", dm.widthPixels + "x" + dm.heightPixels);
                env.put("BR_ROWS", String.valueOf(rows));
                env.put("COLUMNS", String.valueOf(cols));
                env.put("LINES", String.valueOf(rows));
                env.put("TERM", "xterm-256color");
                env.put("BR_TERM", "xterm-256color");
                File home = FApp.homeOf(getApplicationContext(), in);
                env.put("HOME", home.getAbsolutePath());
                env.put("TMPDIR", getCacheDir().getAbsolutePath());
                env.put("LANG", "C.UTF-8");
                File fw = new File(exe.getParentFile().getParentFile(), "Frameworks");
                env.put("LD_LIBRARY_PATH", fw.getAbsolutePath());
                env.remove("LD_PRELOAD");
                pb.directory(home);
                p = pb.start();
            } catch (IOException | RuntimeException e) {
                final String err = e.getMessage();
                ui.post(() -> send(obj("t", "exit", "wid", wid, "code", -1, "error", err)));
                return;
            }
            procs.put(wid, p);
            byte[] buf = new byte[8192];
            try (InputStream o = p.getInputStream()) {
                int r;
                while ((r = o.read(buf)) > 0) {
                    final String b64 = Base64.encodeToString(buf, 0, r, Base64.NO_WRAP);
                    ui.post(() -> send(obj("t", "stdout", "wid", wid, "data", b64)));
                }
            } catch (IOException ignored) {
                // 終わった
            }
            int code;
            try {
                code = p.waitFor();
            } catch (InterruptedException e) {
                code = -1;
            }
            procs.remove(wid);
            final int c2 = code;
            ui.post(() -> send(obj("t", "exit", "wid", wid, "code", c2)));
        }, "fapp-run").start();
    }
}
