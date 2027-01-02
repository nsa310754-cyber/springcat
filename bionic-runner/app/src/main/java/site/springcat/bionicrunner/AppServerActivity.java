package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.EnumMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * 1 つのアプリ専用の画面サーバーと、その画面。X11 (Xサーバー) とは別に動く。
 *
 * - Mc サーバー (古い Mac): QEMU (qemu-system-ppc) 自身の画面サーバー (VNC) を使う。X は使わない。
 *   Mac の画面 (1024x768) がそのまま映る
 * - DsBx サーバー (DOSBox): DOSBox だけを映す専用の X サーバー (Xvnc の :2、800x600)。窓の枠は無く、
 *   DOSBox の窓が画面いっぱいになる
 *
 * どちらも、中のアプリが終わるとサーバーも止まる。ネットワークは付けない (QEMU は -nic none、
 * DOSBox は NE2000 を切る)。画面との接続は、アプリだけが入れる場所の UNIX ソケット。
 */
public abstract class AppServerActivity extends Activity {

    enum Server {
        MC("Mc サーバー", "古い Mac (PowerMac G4)", "oldmac", "/tmp/.br-mc", "/usr/local/bin/br-mc-server", 0xFF1E3A5F),
        DSBX("DsBx サーバー", "DOSBox", "dosbox", "/tmp/.br-dsbx", "/usr/local/bin/br-dsbx-server", 0xFF3F2A00);

        final String title, appName, addon, socket, script;
        final int color;

        Server(String title, String appName, String addon, String socket, String script, int color) {
            this.title = title;
            this.appName = appName;
            this.addon = addon;
            this.socket = socket;
            this.script = script;
            this.color = color;
        }

        static Server ofAddon(String id) {
            for (Server s : values()) if (s.addon.equals(id)) return s;
            return null;
        }
    }

    /**
     * 起動するときに渡すもの (Linux 環境の中の場所)。DsBx: 動かす .com・.exe、Mc: 入れる CD (ISO)。
     * アプリが写した /root/dos・/root/oldmac の中のものだけ受け付ける
     */
    static final String EXTRA_ARG = "arg";

    static Intent intent(Context c, Server s, String arg) {
        Intent i = new Intent(c, s == Server.MC ? McServerActivity.class : DsbxServerActivity.class)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        if (arg != null) i.putExtra(EXTRA_ARG, arg);
        return i;
    }

    // ------------------------------------------------------------------ サーバー (画面を閉じても動き続ける)

    private static final class Session {
        Process process;
        final StringBuilder log = new StringBuilder();
    }

    private static final Map<Server, Session> sessions = new EnumMap<>(Server.class);

    static synchronized boolean running(Server s) {
        Session ss = sessions.get(s);
        if (ss == null || ss.process == null) return false;
        try {
            ss.process.exitValue();
            return false;
        } catch (IllegalThreadStateException e) {
            return true;
        }
    }

    /** どれかのサーバーが動いているか */
    static boolean anyRunning() {
        for (Server s : Server.values()) if (running(s)) return true;
        return false;
    }

    static synchronized void stop(Server s) {
        Session ss = sessions.get(s);
        if (ss != null && ss.process != null) ss.process.destroy();
        if (ss != null) ss.process = null;
    }

    static void stopAll() {
        for (Server s : Server.values()) stop(s);
    }

    private static String logOf(Server s) {
        Session ss;
        synchronized (AppServerActivity.class) {
            ss = sessions.get(s);
        }
        if (ss == null) return "";
        synchronized (ss.log) {
            return ss.log.toString();
        }
    }

    /** 中のアプリ (追加機能) が入っているか */
    static boolean installed(Context c, Server s) {
        File r = Linux.rootfs(c);
        if (s == Server.MC) return new File(r, "usr/bin/qemu-system-ppc").exists() && new File(r, "usr/bin/qemu-img").exists();
        return new File(r, "usr/bin/dosbox").exists();
    }

    /** Mc サーバー: QEMU が自分で画面サーバー (VNC) になる */
    static String mcScript() {
        return "#!/bin/sh\n"
                + "# Bionic Runner: Mc サーバー。古い Mac (PowerMac G4) を QEMU で動かし、QEMU 自身の画面サーバー (VNC) で映す。\n"
                + "# X は使わない。ネットワークは付けない。使い方: br-mc-server (ディスクから起動) / br-mc-server CD.iso\n"
                + "D=/root/oldmac\n"
                + "mkdir -p \"$D\"\n"
                + "[ -f \"$D/disk.qcow2\" ] || qemu-img create -f qcow2 \"$D/disk.qcow2\" 10G >/dev/null || exit 1\n"
                + "rm -f " + Server.MC.socket + "\n"
                + "if [ -n \"$1\" ]; then set -- -cdrom \"$1\" -boot d; else set -- -boot c; fi\n"
                + "echo BR_SERVER_READY\n"
                + "exec qemu-system-ppc -M mac99,via=pmu -m 512 -g 1024x768x32 -display none"
                + " -vnc unix:" + Server.MC.socket + " -nic none -audio none -device usb-tablet"
                + " -drive file=\"$D/disk.qcow2\",format=qcow2,media=disk \"$@\"\n";
    }

    /** DsBx サーバー: DOSBox だけを映す、専用の X サーバー (:2) */
    static String dsbxScript() {
        String opts = "-set \"sdl output=texture\" -set \"sdl texture_renderer=software\""
                + " -set \"sdl windowresolution=800x600\" -set \"mouse mouse_capture=nomouse\""
                + " -set \"ethernet ne2000=false\"";
        String sock = Server.DSBX.socket;
        return "#!/bin/sh\n"
                + "# Bionic Runner: DsBx サーバー。DOSBox だけを映す専用の X サーバー (Xvnc の :2)。窓の枠は無い。\n"
                + "# DOSBox が終わったら、サーバーも止める。使い方: br-dsbx-server (DOS の画面) / br-dsbx-server GAME.COM\n"
                + "rm -f /tmp/.X2-lock /tmp/.X11-unix/X2 " + sock + "\n"
                + "mkdir -p /tmp/.X11-unix && chmod 1777 /tmp/.X11-unix\n"
                + "Xvnc :2 -geometry 800x600 -depth 24 -SecurityTypes None -rfbunixpath " + sock
                + " -rfbunixmode 0600 -rfbport -1 -nolisten tcp -AlwaysShared &\n"
                + "XPID=$!\n"
                + "i=0\n"
                + "while [ ! -S " + sock + " ] && [ $i -lt 200 ]; do sleep 0.1; i=$((i + 1)); done\n"
                // TigerVNC の Xvnc には GLX が無く、DOSBox Staging (SDL) が窓を作れずに止まる。EGL (mesa-egl) を使わせる
                + "[ -e /usr/lib/libEGL.so.1 ] || { echo 'mesa-egl を入れています (初回だけ)…'; apk --wait 600 add -q mesa-egl; }\n"
                + "export DISPLAY=:2 SDL_RENDER_DRIVER=software SDL_AUDIODRIVER=dummy SDL_VIDEO_X11_FORCE_EGL=1\n"
                + "xsetroot -solid black 2>/dev/null\n"
                + "mkdir -p /root/dos\n"
                + "cd /root/dos\n"
                + "echo BR_SERVER_READY\n"
                + "if [ -n \"$1\" ]; then /usr/bin/dosbox " + opts + " \"$1\" -exit\n"
                + "else /usr/bin/dosbox " + opts + " -c \"mount c /root/dos\" -c \"c:\"; fi\n"
                + "echo \"BR_APP_EXIT $?\"\n"
                + "kill $XPID 2>/dev/null\n"
                + "wait $XPID 2>/dev/null\n";
    }

    private static synchronized void start(Context c, Server s, String arg) throws IOException {
        if (running(s)) return;
        File root = Linux.rootfs(c);
        File script = new File(root, s.script.substring(1));
        script.getParentFile().mkdirs();
        Glibc.writeText(script, s == Server.MC ? mcScript() : dsbxScript());
        // 前回の接続口が残っていると、準備ができる前につなぎに行ってしまう
        new File(root, s.socket.substring(1)).delete();
        List<String> cmd = new ArrayList<>(Arrays.asList("/bin/sh", s.script));
        if (arg != null) cmd.add(arg);
        ProcessBuilder pb = new ProcessBuilder(Linux.argv(c, cmd)).redirectErrorStream(true).directory(Linux.dir(c));
        Linux.env(c, pb.environment());
        final Process p = pb.start();
        p.getOutputStream().close();
        final Session ss = new Session();
        ss.process = p;
        sessions.put(s, ss);
        new Thread(() -> {
            byte[] buf = new byte[4096];
            try (InputStream in = p.getInputStream()) {
                int n;
                while ((n = in.read(buf)) > 0) {
                    synchronized (ss.log) {
                        ss.log.append(new String(buf, 0, n, StandardCharsets.UTF_8));
                        if (ss.log.length() > 16000) ss.log.delete(0, ss.log.length() - 12000);
                    }
                }
            } catch (IOException ignored) {
                // 終わった
            }
        }, "appserver-log").start();
    }

    // ------------------------------------------------------------------ 画面

    private final Handler ui = new Handler(Looper.getMainLooper());
    private Server server;
    private VncView vnc;
    private LinearLayout panel;
    private TextView status, log;
    private ScrollView logScroll;
    private Button retry, addons;
    private Button ctrlButton, altButton;
    private volatile boolean destroyed;
    private boolean starting;
    private String pendingArg;

    private static final int REQ_PICK = 1;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        server = this instanceof McServerActivity ? Server.MC : Server.DSBX;
        pendingArg = safeArg(getIntent().getStringExtra(EXTRA_ARG));
        StopAll.register(this);
        setTitle(server.title);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setBackgroundColor(0xFF000000);
        FrameLayout stage = new FrameLayout(this);
        vnc = new VncView(this);
        stage.addView(vnc);
        stage.addView(buildPanel(), new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        col.addView(stage, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        col.addView(buildBar());
        setContentView(col);
        vnc.onModifiersUsed = this::refreshToggles;
        vnc.listener = new VncView.Listener() {
            @Override
            public void onConnected(int width, int height, String name) {
                panel.setVisibility(View.GONE);
                setTitle(server.title + " " + width + "×" + height);
            }

            @Override
            public void onDisconnected(String reason) {
                if (destroyed) return;
                // 中のアプリが終わると、サーバーも止まって接続が切れる
                ui.postDelayed(() -> {
                    if (destroyed) return;
                    if (running(server)) showPanel("画面との接続が切れました: " + reason, true);
                    else showPanel(server.appName + " が終わりました。", true);
                    appendLog(logOf(server));
                }, 400);
            }
        };
        vnc.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            if (r - l > 0 && b - t > 0 && !starting && !vnc.connected() && panel.getVisibility() == View.VISIBLE
                    && retry.getVisibility() != View.VISIBLE) {
                begin();
            }
        });
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        String arg = safeArg(intent.getStringExtra(EXTRA_ARG));
        if (arg == null) return;
        // 新しく渡されたもので動かし直す (前に動いていたものは終わる)
        restartWith(arg);
    }

    /** 受け付けるのは、アプリが写した場所 (/root/dos・/root/oldmac) の中のものだけ */
    private String safeArg(String a) {
        if (a == null) return null;
        String dir = server == Server.MC ? "/root/oldmac/" : "/root/dos/";
        if (!a.startsWith(dir) || a.contains("..") || a.contains("\n") || a.contains("'")) return null;
        return a;
    }

    private void restartWith(String arg) {
        pendingArg = arg;
        vnc.disconnect();
        stop(server);
        new Thread(() -> {
            for (int i = 0; i < 30 && running(server); i++) {
                try {
                    Thread.sleep(100);
                } catch (InterruptedException e) {
                    break;
                }
            }
            post(() -> {
                starting = false;
                begin();
            });
        }, "appserver-restart").start();
    }

    private View buildPanel() {
        panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackgroundColor(0xF0101826);
        int p = GameKeys.dp(this, 14);
        panel.setPadding(p, p, p, p);
        TextView head = new TextView(this);
        head.setText(server.title + " (" + server.appName + ")");
        head.setTextColor(0xFFFFFFFF);
        head.setTextSize(18);
        head.setTypeface(Typeface.DEFAULT_BOLD);
        panel.addView(head);
        TextView about = new TextView(this);
        about.setText(server == Server.MC
                ? "古い Mac 専用の画面です。X11 とは別に、QEMU の画面をそのまま映します。ネットワークは付けません。"
                + "Mac OS は入っていないので、自分で持っている CD (ISO) を「CD から起動」で選んで入れます。"
                : "DOSBox 専用の画面です。X11 とは別に、DOSBox だけを映します。ネットワークは付けません。音は出ません。"
                + "「プログラムを開く」で .com・.exe を選ぶと、そのまま動かします。");
        about.setTextColor(0xFF9CA3AF);
        about.setTextSize(13);
        panel.addView(about);
        status = new TextView(this);
        status.setTextColor(0xFFBFDBFE);
        status.setTextSize(14);
        status.setPadding(0, GameKeys.dp(this, 6), 0, GameKeys.dp(this, 6));
        panel.addView(status);
        LinearLayout actions = new LinearLayout(this);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        retry = GameKeys.button(this, "もう一度起動");
        retry.setVisibility(View.GONE);
        retry.setOnClickListener(v -> {
            if (running(server)) {
                starting = false;
                begin();
            } else restartWith(pendingArg);
        });
        actions.addView(retry);
        addons = GameKeys.button(this, "追加機能を開く");
        addons.setVisibility(View.GONE);
        addons.setOnClickListener(v -> startActivity(new Intent(this, LinuxAddonsActivity.class)));
        actions.addView(addons);
        panel.addView(actions);
        logScroll = new ScrollView(this);
        log = new TextView(this);
        log.setTextColor(0xFFD1D5DB);
        log.setTextSize(11);
        log.setTypeface(Typeface.MONOSPACE);
        log.setTextIsSelectable(true);
        logScroll.addView(log);
        panel.addView(logScroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        return panel;
    }

    private View buildBar() {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        int p = GameKeys.dp(this, 6);
        row.setPadding(p, p, p, p);
        if (server == Server.MC) {
            add(row, "CD から起動", v -> pick());
            add(row, "ディスクから起動", v -> restartWith(null));
        } else {
            add(row, "プログラムを開く", v -> pick());
            add(row, "DOS の画面", v -> restartWith(null));
        }
        add(row, "⌨", v -> vnc.showKeyboard());
        Button kb = add(row, "⌨ 専用キーボード", v -> KeyboardSwitch.pick(this, () -> vnc.showKeyboard()));
        kb.setOnLongClickListener(v -> {
            startActivity(new Intent(this, KeyboardSettingsActivity.class));
            return true;
        });
        add(row, "Enter", v -> vnc.tapKey(VncView.XK_RETURN, false, false));
        add(row, "Esc", v -> vnc.tapKey(VncView.XK_ESCAPE, false, false));
        add(row, "Tab", v -> vnc.tapKey(VncView.XK_TAB, false, false));
        ctrlButton = add(row, "Ctrl", v -> {
            vnc.ctrlNext = !vnc.ctrlNext;
            refreshToggles();
        });
        altButton = add(row, server == Server.MC ? "⌘ (Alt)" : "Alt", v -> {
            vnc.altNext = !vnc.altNext;
            refreshToggles();
        });
        add(row, "←", v -> vnc.tapKey(VncView.XK_LEFT, false, false));
        add(row, "↑", v -> vnc.tapKey(VncView.XK_UP, false, false));
        add(row, "↓", v -> vnc.tapKey(VncView.XK_DOWN, false, false));
        add(row, "→", v -> vnc.tapKey(VncView.XK_RIGHT, false, false));
        add(row, "全体", v -> vnc.resetZoom());
        add(row, "終了", v -> confirmStop());
        add(row, "✕ 閉じる", v -> finish());
        HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.setHorizontalScrollBarEnabled(false);
        hs.setBackgroundColor(server.color);
        hs.addView(row);
        return hs;
    }

    private Button add(LinearLayout row, String label, View.OnClickListener l) {
        Button b = GameKeys.button(this, label);
        b.setOnClickListener(l);
        b.setFocusable(false);
        row.addView(b);
        return b;
    }

    private void refreshToggles() {
        tint(ctrlButton, vnc.ctrlNext);
        tint(altButton, vnc.altNext);
    }

    private void tint(Button b, boolean on) {
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(on ? 0xFF2563EB : 0xFF374151);
        bg.setCornerRadius(GameKeys.dp(this, 8));
        b.setBackground(bg);
    }

    private void confirmStop() {
        new AlertDialog.Builder(this)
                .setTitle(server.title + " を終了")
                .setMessage(server == Server.MC
                        ? "古い Mac の電源を切ります。保存していない Mac の中の作業は消えます。"
                        : "DOSBox と、その中で動いているプログラムを終了します。")
                .setPositiveButton("終了", (d, w) -> {
                    vnc.disconnect();
                    stop(server);
                    finish();
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }

    // ------------------------------------------------------------------ ファイルを選ぶ

    private void pick() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        try {
            startActivityForResult(i, REQ_PICK);
        } catch (RuntimeException e) {
            Toast.makeText(this, "ファイルを選ぶ画面を開けません", Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onActivityResult(int req, int result, Intent data) {
        super.onActivityResult(req, result, data);
        Uri u = result == RESULT_OK && data != null ? data.getData() : null;
        if (req != REQ_PICK || u == null) return;
        String name = displayName(u);
        String lower = name.toLowerCase(Locale.ROOT);
        if (server == Server.DSBX && !lower.matches(".*\\.(com|exe|bat)")) {
            Toast.makeText(this, ".com・.exe・.bat を選んでください", Toast.LENGTH_LONG).show();
            return;
        }
        if (server == Server.MC && !lower.matches(".*\\.(iso|cdr|toast|img)")) {
            Toast.makeText(this, "CD の形 (.iso・.cdr・.toast・.img) を選んでください。.dmg は先に dmg2img で直します",
                    Toast.LENGTH_LONG).show();
            return;
        }
        final Context app = getApplicationContext();
        showPanel("ファイルを写しています…", false);
        new Thread(() -> {
            String dest;
            try {
                File root = Linux.rootfs(app);
                if (server == Server.MC) {
                    dest = "/root/oldmac/cd" + lower.substring(lower.lastIndexOf('.'));
                } else {
                    dest = "/root/dos/" + ExtraRunners.dosName(ExtraRunners.safeFileName(name));
                }
                File f = new File(root, dest.substring(1));
                f.getParentFile().mkdirs();
                try (InputStream in = getContentResolver().openInputStream(u)) {
                    if (in == null) throw new IOException("読めません");
                    java.nio.file.Files.copy(in, f.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
                }
            } catch (IOException | RuntimeException e) {
                final String m = e.getMessage();
                post(() -> showPanel("写せませんでした: " + m, true));
                return;
            }
            final String d2 = dest;
            post(() -> restartWith(d2));
        }, "appserver-copy").start();
    }

    private String displayName(Uri u) {
        try (android.database.Cursor c = getContentResolver().query(u,
                new String[]{android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst() && c.getString(0) != null) return c.getString(0);
        } catch (RuntimeException ignored) {
            // 名前が分からなくても続ける
        }
        return "file";
    }

    // ------------------------------------------------------------------ 起動

    private void showPanel(String message, boolean failed) {
        panel.setVisibility(View.VISIBLE);
        status.setText(message);
        retry.setVisibility(failed ? View.VISIBLE : View.GONE);
    }

    private void appendLog(String text) {
        if (text == null || text.isEmpty()) return;
        log.setText(text.length() > 15000 ? text.substring(text.length() - 15000) : text);
        logScroll.post(() -> logScroll.fullScroll(View.FOCUS_DOWN));
    }

    private void post(Runnable r) {
        ui.post(() -> {
            if (!destroyed) r.run();
        });
    }

    private void begin() {
        if (starting) return;
        starting = true;
        addons.setVisibility(View.GONE);
        showPanel("準備しています…", false);
        final Context app = getApplicationContext();
        final String arg = pendingArg;
        new Thread(() -> {
            try {
                if (!Linux.supported(app)) throw new IOException("この端末の CPU には対応していません");
                if (!Linux.ready(app) || !installed(app, server)) {
                    post(() -> {
                        starting = false;
                        showPanel(server.appName + " がまだ入っていません。設定 → 追加機能 → Linux の「"
                                + (server == Server.MC ? "古い Mac (PowerMac G4)" : "DOSBox (昔の PC のゲーム)")
                                + "」を入れてください。", true);
                        retry.setVisibility(View.GONE);
                        addons.setVisibility(View.VISIBLE);
                    });
                    return;
                }
                Linux.configure(app);
                if (server == Server.DSBX && !Linux.hasX(app)) {
                    // 専用の X サーバー (Xvnc) は、X11 と同じもの (TigerVNC) を使う
                    if (PowerSave.on(app)) throw new IOException("画面サーバー (TigerVNC) がまだ入っていません。" + PowerSave.NO_DOWNLOAD);
                    post(() -> status.setText("画面サーバー (TigerVNC) を入れています (初回だけ)…"));
                    Process p = X11Activity.startSetup(app);
                    int code = p.waitFor();
                    if (code != 0 || !Linux.hasX(app)) {
                        throw new IOException("画面サーバーを入れられませんでした (終了コード " + code + ")");
                    }
                }
                if (!running(server)) {
                    post(() -> status.setText(server.title + " を起動しています…"));
                    start(app, server, arg);
                }
                File sock = new File(Linux.rootfs(app), server.socket.substring(1));
                long until = System.currentTimeMillis() + 90_000;
                while (!sock.exists()) {
                    if (!running(server)) throw new IOException(server.title + " が起動しませんでした");
                    if (System.currentTimeMillis() > until) throw new IOException(server.title + " の準備が終わりません");
                    Thread.sleep(200);
                }
                KeepAliveService.ensureStarted(app);
                post(() -> {
                    starting = false;
                    status.setText("接続しています…");
                    vnc.connect(sock.getAbsolutePath());
                });
            } catch (IOException | RuntimeException e) {
                final String msg = e.getMessage() == null ? e.toString() : e.getMessage();
                post(() -> {
                    starting = false;
                    showPanel(msg, true);
                    appendLog(logOf(server));
                });
            } catch (InterruptedException e) {
                post(() -> starting = false);
            }
        }, "appserver-start").start();
    }

    @Override
    protected void onDestroy() {
        destroyed = true;
        // サーバーは止めない (開き直せば、そのまま続きが見える)
        if (vnc != null) vnc.disconnect();
        super.onDestroy();
    }
}
