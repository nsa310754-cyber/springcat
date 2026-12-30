package jp.springcat.filebridge;

import android.content.SharedPreferences;
import android.net.Uri;

import java.io.*;
import java.net.*;
import java.nio.charset.Charset;
import java.util.*;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.atomic.AtomicInteger;

import jp.springcat.filebridge.core.Core;

/**
 * 相手にアプリが無いときのWi-Fi経路。相手はブラウザで http://<この端末のIP>:47880/<合言葉> を開く。
 * アップロード(相手→この端末)と、公開したファイルのダウンロード(この端末→相手)ができる。
 */
class WebShare {
    static final int PORT = 47880;
    static final Charset UTF8 = Charset.forName("UTF-8");
    final Engine e;
    final String key;
    final List<Shared> shared = new CopyOnWriteArrayList<>();
    final AtomicInteger ids = new AtomicInteger(1);
    final List<Transfer> active = new CopyOnWriteArrayList<>();

    static class Shared { int id; Uri uri; String name, mime; long size; }
    static class Transfer {
        final String name; final boolean up; final long total; volatile long done; final long start = System.currentTimeMillis();
        Transfer(String n, boolean up, long t) { name = n; this.up = up; total = t; }
    }

    WebShare(Engine e) {
        this.e = e;
        SharedPreferences sp = e.ctx.getSharedPreferences("fb", 0);
        String k = sp.getString("webkey", null);
        if (k == null) { k = String.format(Locale.US, "%04d", new Random().nextInt(10000)); sp.edit().putString("webkey", k).apply(); }
        key = k;
    }

    void start() {
        Engine.thread("fb-web", new Runnable() { public void run() {
            while (true) {
                try {
                    ServerSocket ss = new ServerSocket();
                    ss.setReuseAddress(true);
                    ss.bind(new InetSocketAddress(PORT));
                    while (true) {
                        final Socket s = ss.accept();
                        Engine.thread("fb-http", new Runnable() { public void run() { handle(s); } });
                    }
                } catch (IOException ex) {
                    e.log("Web待受エラー: " + ex.getMessage());
                    Engine.sleep(3000);
                }
            }
        }});
    }

    void publish(List<Uri> uris) {
        for (Uri u : uris) {
            String[] nsm = Storage.nameSizeMime(e.ctx, u);
            Shared s = new Shared();
            s.id = ids.getAndIncrement(); s.uri = u; s.name = nsm[0]; s.size = Long.parseLong(nsm[1]); s.mime = nsm[2];
            shared.add(s);
        }
        e.log("ブラウザに公開: " + uris.size() + "件");
    }

    // ------------------------------------------------------------ HTTP

    private void handle(Socket s) {
        try {
            s.setSoTimeout(60000);
            s.setSendBufferSize(1 << 20);
            InputStream in = new BufferedInputStream(s.getInputStream(), 65536);
            OutputStream out = new BufferedOutputStream(s.getOutputStream(), 65536);
            String req = line(in);
            if (req == null) return;
            Map<String, String> h = new HashMap<>();
            for (String l; (l = line(in)) != null && !l.isEmpty(); ) {
                int c = l.indexOf(':');
                if (c > 0) h.put(l.substring(0, c).trim().toLowerCase(Locale.US), l.substring(c + 1).trim());
            }
            String[] p = req.split(" ");
            if (p.length < 2) return;
            String method = p[0], target = p[1], query = "";
            int q = target.indexOf('?');
            if (q >= 0) { query = target.substring(q + 1); target = target.substring(0, q); }
            String prefix = "/" + key;
            if (!target.equals(prefix) && !target.startsWith(prefix + "/")) {
                respond(out, 403, "text/html; charset=utf-8", "<meta name=viewport content='width=device-width'><h3>URLの合言葉が違います</h3><p>FileBridgeの画面に出ているURLを開いてください。</p>".getBytes(UTF8));
                return;
            }
            String sub = target.substring(prefix.length());
            if (sub.isEmpty()) { // 末尾スラッシュに揃える
                out.write(("HTTP/1.1 302 Found\r\nLocation: " + prefix + "/\r\nContent-Length: 0\r\nConnection: close\r\n\r\n").getBytes(UTF8));
                out.flush();
            } else if (sub.equals("/")) {
                respond(out, 200, "text/html; charset=utf-8", page().getBytes(UTF8));
            } else if (sub.equals("/api/list")) {
                StringBuilder j = new StringBuilder("[");
                for (Shared f : shared) {
                    if (j.length() > 1) j.append(',');
                    j.append("{\"id\":").append(f.id).append(",\"name\":").append(json(f.name)).append(",\"size\":").append(f.size).append('}');
                }
                respond(out, 200, "application/json; charset=utf-8", j.append(']').toString().getBytes(UTF8));
            } else if (sub.startsWith("/dl/")) {
                download(out, sub.substring(4));
            } else if (sub.equals("/up") && "PUT".equals(method)) {
                upload(in, out, h, param(query, "name"));
            } else {
                respond(out, 404, "text/plain; charset=utf-8", "not found".getBytes(UTF8));
            }
        } catch (Throwable ignore) {
        } finally {
            try { s.close(); } catch (IOException ignore) {}
        }
    }

    private void download(OutputStream out, String idStr) throws IOException {
        Shared f = null;
        try { int id = Integer.parseInt(idStr.split("/")[0]); for (Shared x : shared) if (x.id == id) f = x; } catch (NumberFormatException ignore) {}
        if (f == null) { respond(out, 404, "text/plain; charset=utf-8", "公開が終了しています".getBytes(UTF8)); return; }
        InputStream is;
        try { is = e.ctx.getContentResolver().openInputStream(f.uri); } catch (Exception ex) { is = null; }
        if (is == null) { respond(out, 500, "text/plain; charset=utf-8", ("ファイルを開けません: " + f.name).getBytes(UTF8)); return; }
        Transfer t = new Transfer(f.name, false, f.size);
        active.add(t);
        try {
            String ascii = f.name.replaceAll("[^\\x20-\\x7e]", "_").replace("\"", "_");
            StringBuilder hd = new StringBuilder("HTTP/1.1 200 OK\r\n");
            hd.append("Content-Type: ").append(f.mime.isEmpty() ? "application/octet-stream" : f.mime).append("\r\n");
            if (f.size >= 0) hd.append("Content-Length: ").append(f.size).append("\r\n");
            hd.append("Content-Disposition: attachment; filename=\"").append(ascii).append("\"; filename*=UTF-8''")
              .append(URLEncoder.encode(f.name, "UTF-8").replace("+", "%20")).append("\r\n");
            hd.append("Connection: close\r\n\r\n");
            out.write(hd.toString().getBytes(UTF8));
            byte[] b = new byte[1 << 16]; int n;
            while ((n = is.read(b)) > 0) { out.write(b, 0, n); t.done += n; }
            out.flush();
            e.log("ブラウザへ送信完了: " + f.name + " (" + Core.speed(t.done, System.currentTimeMillis() - t.start) + ")");
        } finally {
            is.close();
            active.remove(t);
        }
    }

    private void upload(InputStream in, OutputStream out, Map<String, String> h, String name) throws IOException {
        long len;
        try { len = Long.parseLong(h.get("content-length")); } catch (Exception ex) { respond(out, 411, "text/plain", "length required".getBytes(UTF8)); return; }
        if (name == null || name.isEmpty()) name = "upload.bin";
        Core.Sink sink = e.storage.create(name, len, h.containsKey("x-mime") ? h.get("x-mime") : "");
        Transfer t = new Transfer(name, true, len);
        active.add(t);
        boolean ok = false;
        try {
            byte[] b = new byte[1 << 16];
            long pos = 0;
            while (pos < len) {
                int n = in.read(b, 0, (int) Math.min(b.length, len - pos));
                if (n < 0) throw new EOFException("途中で切断されました");
                sink.write(pos, b, 0, n);
                pos += n; t.done = pos;
            }
            String where = sink.finish();
            ok = true;
            e.log("ブラウザから受信完了: " + name + " → " + where + " (" + Core.speed(len, System.currentTimeMillis() - t.start) + ")");
            respond(out, 200, "application/json; charset=utf-8", ("{\"ok\":true,\"where\":" + json(where) + "}").getBytes(UTF8));
        } finally {
            active.remove(t);
            if (!ok) { sink.abort(); e.log("ブラウザから受信失敗: " + name); }
        }
    }

    private static void respond(OutputStream out, int code, String type, byte[] body) throws IOException {
        String st = code == 200 ? "OK" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" : "Error";
        out.write(("HTTP/1.1 " + code + " " + st + "\r\nContent-Type: " + type + "\r\nContent-Length: " + body.length
                + "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n").getBytes(UTF8));
        out.write(body);
        out.flush();
    }

    private static String line(InputStream in) throws IOException {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        int c;
        while ((c = in.read()) >= 0) {
            if (c == '\n') break;
            if (c != '\r') b.write(c);
            if (b.size() > 8192) throw new IOException("header too long");
        }
        if (c < 0 && b.size() == 0) return null;
        return new String(b.toByteArray(), UTF8);
    }

    private static String param(String q, String k) {
        for (String kv : q.split("&")) {
            int i = kv.indexOf('=');
            if (i > 0 && kv.substring(0, i).equals(k)) {
                try { return URLDecoder.decode(kv.substring(i + 1), "UTF-8"); } catch (Exception ex) { return null; }
            }
        }
        return null;
    }

    static String json(String s) {
        StringBuilder b = new StringBuilder("\"");
        for (char c : s.toCharArray()) {
            if (c == '"' || c == '\\') b.append('\\').append(c);
            else if (c < 0x20) b.append(String.format(Locale.US, "\\u%04x", (int) c));
            else b.append(c);
        }
        return b.append('"').toString();
    }

    List<String> urls() {
        List<String> l = new ArrayList<>();
        try {
            for (NetworkInterface ni : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                if (!ni.isUp() || ni.isLoopback()) continue;
                String n = ni.getName();
                if (n.startsWith("rmnet") || n.startsWith("ccmni") || n.startsWith("dummy") || n.startsWith("tun")) continue; // モバイル回線等は除外
                for (InetAddress a : Collections.list(ni.getInetAddresses()))
                    if (a instanceof Inet4Address) l.add("http://" + a.getHostAddress() + ":" + PORT + "/" + key);
            }
        } catch (Throwable ignore) {}
        return l;
    }

    private String page() {
        return "<!doctype html><html lang=ja><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
            + "<title>FileBridge</title><style>"
            + ":root{--bg:#f6f7f9;--fg:#1b1f24;--card:#fff;--line:#d9dde3;--mu:#667;--acc:#2563eb}"
            + "@media(prefers-color-scheme:dark){:root{--bg:#121417;--fg:#e6e8eb;--card:#1b1e23;--line:#2e333a;--mu:#9aa3ad;--acc:#60a5fa}}"
            + "*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);font:15px/1.6 system-ui,sans-serif}"
            + "main{max-width:640px;margin:0 auto;padding:20px 16px 40px}h1{font-size:21px;margin:0 0 4px}.sub{color:var(--mu);font-size:13px;margin:0 0 16px}"
            + ".card{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:14px;margin-bottom:14px}h2{font-size:14px;color:var(--mu);margin:0 0 8px}"
            + "button,.btn{border:1px solid var(--acc);background:var(--acc);color:#fff;padding:9px 16px;border-radius:8px;font-size:14px;text-decoration:none;display:inline-block}"
            + ".btn.s{background:transparent;color:var(--acc);padding:5px 12px;font-size:13px}"
            + "progress{width:100%;height:10px}.f{display:flex;justify-content:space-between;align-items:center;gap:8px;padding:8px 0;border-top:1px solid var(--line);word-break:break-all}"
            + ".f:first-child{border-top:0}.m{color:var(--mu);font-size:12px}#st{font-size:13px;margin-top:8px;white-space:pre-wrap}</style></head><body><main>"
            + "<h1>FileBridge</h1><p class=sub>" + esc(e.core.myName) + " とつながっています</p>"
            + "<div class=card><h2>この端末から送る → " + esc(e.core.myName) + "</h2>"
            + "<input type=file id=fi multiple><div style='margin-top:10px'><button id=go>送信</button></div><progress id=pg max=1000 value=0></progress><div id=st></div></div>"
            + "<div class=card><h2>" + esc(e.core.myName) + " から受け取る</h2><div id=ls class=m>読み込み中…</div></div>"
            + "<script>"
            + "function H(b){if(b<1024)return b+' B';if(b<1048576)return(b/1024).toFixed(1)+' KB';if(b<1073741824)return(b/1048576).toFixed(1)+' MB';return(b/1073741824).toFixed(2)+' GB'}"
            + "var st=document.getElementById('st'),pg=document.getElementById('pg');"
            + "function up(fs,i){if(i>=fs.length){st.textContent+='\\nすべて送信しました';return}var f=fs[i],x=new XMLHttpRequest(),t0=Date.now();"
            + "x.open('PUT','up?name='+encodeURIComponent(f.name));if(f.type)x.setRequestHeader('X-Mime',f.type);"
            + "x.upload.onprogress=function(e){pg.value=e.loaded*1000/f.size;st.textContent=(i+1)+'/'+fs.length+' '+f.name+'\\n'+H(e.loaded)+' / '+H(f.size)+'  '+H(e.loaded*1000/Math.max(1,Date.now()-t0))+'/s'};"
            + "x.onload=function(){if(x.status==200){up(fs,i+1)}else st.textContent='失敗: '+f.name+' ('+x.status+')'};"
            + "x.onerror=function(){st.textContent='通信エラー: '+f.name};x.send(f)}"
            + "document.getElementById('go').onclick=function(){var fs=document.getElementById('fi').files;if(!fs.length){st.textContent='ファイルを選んでください';return}st.textContent='';up(fs,0)};"
            + "function ls(){fetch('api/list').then(function(r){return r.json()}).then(function(a){var d=document.getElementById('ls');"
            + "if(!a.length){d.textContent='公開されているファイルはありません（"+ esc(e.core.myName) +" 側で「ブラウザに公開」を押してください）';return}"
            + "d.innerHTML='';a.forEach(function(f){var r=document.createElement('div');r.className='f';var n=document.createElement('div');n.textContent=f.name;"
            + "var m=document.createElement('div');m.className='m';m.textContent=f.size>=0?H(f.size):'';n.appendChild(m);var b=document.createElement('a');b.className='btn s';"
            + "b.href='dl/'+f.id+'/'+encodeURIComponent(f.name);b.textContent='保存';r.appendChild(n);r.appendChild(b);d.appendChild(r)})}).catch(function(){})}"
            + "ls();setInterval(ls,3000)</script></main></body></html>";
    }

    private static String esc(String s) { return s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace("'", "&#39;").replace("\"", "&quot;"); }
}
