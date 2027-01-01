package site.springcat.bionicrunner;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.graphics.Bitmap;
import android.graphics.PixelFormat;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.Image;
import android.media.ImageReader;
import android.media.projection.MediaProjection;
import android.media.projection.MediaProjectionManager;
import android.net.Credentials;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.os.SystemClock;
import android.util.DisplayMetrics;
import android.view.Display;
import android.view.KeyEvent;
import android.view.WindowManager;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * パソコンとつなぐ: スマホの画面をパソコン (Bionic Runner PC) に出し、パソコンのマウスとキーボードで操作する。
 *
 * 画面は、利用者が許可した画面の録画 (MediaProjection) で取り、JPEG にして USB (adb) でパソコンへ送る。
 * パソコンからの操作は、ユーザー補助 ({@link BrAccessibilityService}) で指の動きにし、文字は
 * Bionic Runner のキーボード (選んでいれば) か、ユーザー補助で入力欄に入れる。
 * つなげるのは adb (USB デバッグを許可したパソコン) だけ。インターネットには何も送らない。
 * 打った文字は渡すだけで、保存も記録もしない。動いているあいだは通知を出し、通知の「止める」で終わる。
 */
public class PcLinkService extends Service {

    static final String EXTRA_CODE = "code", EXTRA_DATA = "data", EXTRA_HIGH = "high", EXTRA_WIFI = "wifi";
    private static final String ACTION_STOP = "site.springcat.bionicrunner.PCLINK_STOP";
    private static final String CHANNEL = "pclink";
    private static final int NOTE_ID = 7301;

    private static volatile PcLinkService instance;
    /** 画面の状態の知らせ (PcLinkActivity が表示する) */
    static volatile String status = "";

    private MediaProjection projection;
    private VirtualDisplay display;
    private ImageReader reader;
    private HandlerThread thread;
    private Handler h;
    private LocalServerSocket server;
    private volatile PcLink.Conn conn;
    private volatile java.io.Closeable socket;
    /** Wi-Fi (テザリング) の待ち受け (設定でオンのときだけ) */
    private volatile PcLinkWifi wifi;
    private final AtomicInteger inflight = new AtomicInteger();
    private final ExecutorService gestures = Executors.newSingleThreadExecutor();
    private volatile boolean stopped;
    private int maxSide = 1280;
    private int vw, vh;

    // 画面の絵 (いちばん新しいもの。手元だけ)
    private Bitmap frame;
    private int frameW, frameH;
    private boolean dirty, sendQueued;
    private long lastSend;
    private final ByteArrayOutputStream jpeg = new ByteArrayOutputStream(1 << 18);

    // 指の動き (マウスのボタンを押しているあいだの点)
    private final float[] xs = new float[400], ys = new float[400];
    private int points;
    private long downAt;
    private boolean down;
    private boolean warnedA11y, warnedText;

    static boolean running() {
        return instance != null;
    }

    /** Wi-Fi の待ち受けの説明 (接続コードとスマホの場所)。待っていなければ空 */
    static String wifiInfo() {
        PcLinkService s = instance;
        PcLinkWifi w = s == null ? null : s.wifi;
        return w == null || s.conn != null ? "" : w.describe();
    }

    static void stop(Context c) {
        c.stopService(new Intent(c, PcLinkService.class));
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && ACTION_STOP.equals(intent.getAction())) {
            stopSelf();
            return START_NOT_STICKY;
        }
        if (projection != null) return START_NOT_STICKY;
        // Android 14 以降: 画面の録画を始める前に、前面サービスにしておく決まり
        Notification n = notification("パソコンからの接続を待っています");
        if (Build.VERSION.SDK_INT >= 29) {
            startForeground(NOTE_ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION);
        } else {
            startForeground(NOTE_ID, n);
        }
        if (intent == null) {
            stopSelf();
            return START_NOT_STICKY;
        }
        maxSide = intent.getBooleanExtra(EXTRA_HIGH, false) ? 1920 : 1280;
        MediaProjectionManager mpm = (MediaProjectionManager) getSystemService(MEDIA_PROJECTION_SERVICE);
        Intent data = intent.getParcelableExtra(EXTRA_DATA);
        try {
            projection = mpm == null || data == null ? null
                    : mpm.getMediaProjection(intent.getIntExtra(EXTRA_CODE, 0), data);
        } catch (RuntimeException e) {
            projection = null;
        }
        if (projection == null) {
            status = "画面の録画を始められませんでした";
            stopSelf();
            return START_NOT_STICKY;
        }
        instance = this;
        thread = new HandlerThread("pclink-capture");
        thread.start();
        h = new Handler(thread.getLooper());
        projection.registerCallback(new MediaProjection.Callback() {
            @Override
            public void onStop() {
                // 利用者が「共有を止める」を押した・ほかのアプリが録画を始めたなど
                status = "画面の共有が止められました";
                stopSelf();
            }
        }, h);
        h.post(this::createDisplay);
        new Thread(this::serve, "pclink-server").start();
        if (intent.getBooleanExtra(EXTRA_WIFI, false)) {
            wifi = new PcLinkWifi(PcLink.MODE_PHONE_SCREEN, Build.MANUFACTURER + " " + Build.MODEL, new PcLinkWifi.Handler() {
                @Override
                public boolean busy() {
                    return conn != null || stopped;
                }

                @Override
                public void handle(java.io.InputStream in, java.io.OutputStream out, java.io.Closeable sock) {
                    PcLinkService.this.handle(in, out, sock);
                }
            });
            wifi.start();
        }
        status = "パソコンからの接続を待っています";
        return START_NOT_STICKY;
    }

    @Override
    public void onDestroy() {
        stopped = true;
        instance = null;
        PcLink.Conn c = conn;
        if (c != null) {
            try {
                c.send(PcLink.T_BYE);
            } catch (IOException ignored) {
                // もう切れている
            }
        }
        closeQuietly();
        if (wifi != null) wifi.stop();
        try {
            if (server != null) server.close();
        } catch (IOException ignored) {
            // 閉じるだけ
        }
        if (h != null) {
            h.post(() -> {
                if (display != null) display.release();
                if (reader != null) reader.close();
                if (projection != null) projection.stop();
                thread.quitSafely();
            });
        }
        gestures.shutdownNow();
        if (status.startsWith("つながっています") || status.startsWith("パソコンからの接続")) status = "止めました";
        super.onDestroy();
    }

    // ------------------------------------------------------------------ 画面

    private DisplayMetrics real() {
        DisplayMetrics m = new DisplayMetrics();
        WindowManager wm = (WindowManager) getSystemService(WINDOW_SERVICE);
        //noinspection deprecation
        Display d = wm.getDefaultDisplay();
        //noinspection deprecation
        d.getRealMetrics(m);
        return m;
    }

    /** 録画の大きさ (長い辺を maxSide 以下に。幅は 16 の倍数) */
    private int[] size() {
        DisplayMetrics m = real();
        float s = Math.min(1f, maxSide / (float) Math.max(m.widthPixels, m.heightPixels));
        int w = Math.max(16, Math.round(m.widthPixels * s / 16f) * 16);
        int hh = Math.max(16, Math.round(m.heightPixels * s / 2f) * 2);
        return new int[]{w, hh, m.densityDpi};
    }

    private void createDisplay() {
        int[] s = size();
        vw = s[0];
        vh = s[1];
        reader = ImageReader.newInstance(vw, vh, PixelFormat.RGBA_8888, 2);
        reader.setOnImageAvailableListener(this::onImage, h);
        try {
            display = projection.createVirtualDisplay("Bionic Runner パソコンとつなぐ", vw, vh, s[2],
                    DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR, reader.getSurface(), null, h);
        } catch (RuntimeException e) {
            status = "画面の録画を始められませんでした: " + e.getMessage();
            stopSelf();
            return;
        }
        h.postDelayed(this::watchRotation, 700);
    }

    /** 画面の向きが変わったら、録画の大きさも変える */
    private void watchRotation() {
        if (stopped || display == null) return;
        int[] s = size();
        if ((s[0] > s[1]) != (vw > vh)) {
            ImageReader old = reader;
            vw = s[0];
            vh = s[1];
            reader = ImageReader.newInstance(vw, vh, PixelFormat.RGBA_8888, 2);
            reader.setOnImageAvailableListener(this::onImage, h);
            display.resize(vw, vh, s[2]);
            display.setSurface(reader.getSurface());
            old.close();
        }
        h.postDelayed(this::watchRotation, 700);
    }

    private void onImage(ImageReader r) {
        Image img;
        try {
            img = r.acquireLatestImage();
        } catch (RuntimeException e) {
            return;
        }
        if (img == null) return;
        try {
            Image.Plane p = img.getPlanes()[0];
            int w = img.getWidth(), hh = img.getHeight();
            int stridePx = p.getRowStride() / p.getPixelStride();
            if (frame == null || frame.getWidth() != stridePx || frame.getHeight() != hh) {
                frame = Bitmap.createBitmap(stridePx, hh, Bitmap.Config.ARGB_8888);
            }
            ByteBuffer buf = p.getBuffer();
            buf.rewind();
            frame.copyPixelsFromBuffer(buf);
            frameW = w;
            frameH = hh;
            dirty = true;
        } catch (RuntimeException ignored) {
            // 向きが変わった直後など
        } finally {
            img.close();
        }
        trySend();
    }

    /** 送れる (返事待ちが 2 枚未満) なら、いちばん新しい絵を送る。1 秒に 30 枚まで */
    private void trySend() {
        PcLink.Conn c = conn;
        if (c == null || !dirty || frame == null || inflight.get() >= 2) return;
        long wait = 33 - (SystemClock.uptimeMillis() - lastSend);
        if (wait > 0) {
            if (!sendQueued) {
                sendQueued = true;
                h.postDelayed(() -> {
                    sendQueued = false;
                    trySend();
                }, wait);
            }
            return;
        }
        Bitmap b = frame.getWidth() == frameW ? frame : Bitmap.createBitmap(frame, 0, 0, frameW, frameH);
        jpeg.reset();
        b.compress(Bitmap.CompressFormat.JPEG, 70, jpeg);
        if (b != frame) b.recycle();
        dirty = false;
        lastSend = SystemClock.uptimeMillis();
        inflight.incrementAndGet();
        try {
            c.send(PcLink.T_FRAME, jpeg.toByteArray());
        } catch (IOException e) {
            closeQuietly();
        }
    }

    // ------------------------------------------------------------------ 接続

    private void serve() {
        try {
            server = new LocalServerSocket(PcLink.SOCKET);
        } catch (IOException e) {
            status = "待ち受けを始められませんでした (「パソコンの画面をスマホで操作」が開いていれば閉じてください)";
            stopSelf();
            return;
        }
        while (!stopped) {
            LocalSocket s;
            try {
                s = server.accept();
            } catch (IOException e) {
                break;
            }
            if (!fromAdb(s) || conn != null) {
                try {
                    s.close();
                } catch (IOException ignored) {
                    // 断るだけ
                }
                continue;
            }
            try {
                handle(s.getInputStream(), s.getOutputStream(), s);
            } catch (IOException e) {
                try {
                    s.close();
                } catch (IOException ignored) {
                    // 閉じるだけ
                }
            }
        }
    }

    /** つないできたのが adb (USB デバッグを許可したパソコン) か */
    static boolean fromAdb(LocalSocket s) {
        try {
            Credentials c = s.getPeerCredentials();
            return c != null && (c.getUid() == 2000 || c.getUid() == 0);
        } catch (IOException e) {
            return false;
        }
    }

    /** つながった相手 (USB の adb か、Wi-Fi で接続コードを確かめた相手) とのやりとり。同時には 1 つだけ */
    private synchronized void handle(java.io.InputStream in, java.io.OutputStream out, java.io.Closeable s) {
        try {
            PcLink.Conn c = new PcLink.Conn(in, out);
            c.helloAsPhone(PcLink.MODE_PHONE_SCREEN, Build.MANUFACTURER + " " + Build.MODEL);
            socket = s;
            inflight.set(0);
            warnedA11y = false;
            warnedText = false;
            conn = c;
            status = "つながっています。パソコンの画面で操作できます";
            note(status);
            if (BrAccessibilityService.get() == null) {
                c.text(PcLink.T_INFO, "見るだけです。パソコンから操作するには、スマホの設定の「ユーザー補助」で"
                        + "「Bionic Runner 自動操作」をオンにしてください");
                warnedA11y = true;
            }
            h.post(() -> {
                dirty = frame != null;
                trySend();
            });
            while (!stopped) {
                PcLink.Msg m = c.read();
                switch (m.type) {
                    case PcLink.T_ACK:
                        inflight.decrementAndGet();
                        h.post(this::trySend);
                        break;
                    case PcLink.T_POINTER:
                        if (m.data.length >= 6) pointer(c, m.u8(0), m.u8(1), m.u16(2), m.u16(4));
                        break;
                    case PcLink.T_WHEEL:
                        if (m.data.length >= 6) wheel(c, m.u16(0), m.u16(2), m.s16(4));
                        break;
                    case PcLink.T_TEXT:
                        text(c, m.text());
                        break;
                    case PcLink.T_KEY:
                        if (m.data.length >= 5) key(c, m.u8(0), m.s32(1));
                        break;
                    case PcLink.T_BYE:
                        throw new IOException("切りました");
                    default:
                        break;
                }
            }
        } catch (IOException e) {
            // 切れた
        } finally {
            closeQuietly();
            if (!stopped) {
                status = "パソコンからの接続を待っています";
                note(status);
            }
        }
    }

    private void closeQuietly() {
        conn = null;
        java.io.Closeable s = socket;
        socket = null;
        if (s != null) {
            try {
                s.close();
            } catch (IOException ignored) {
                // 閉じるだけ
            }
        }
    }

    // ------------------------------------------------------------------ 操作

    private BrAccessibilityService a11y(PcLink.Conn c) {
        BrAccessibilityService a = BrAccessibilityService.get();
        if (a == null && !warnedA11y) {
            warnedA11y = true;
            try {
                c.text(PcLink.T_INFO, "操作するには、スマホの設定の「ユーザー補助」で「Bionic Runner 自動操作」をオンにしてください");
            } catch (IOException ignored) {
                // 切れた
            }
        }
        return a;
    }

    private void pointer(PcLink.Conn c, int action, int button, int nx, int ny) {
        DisplayMetrics m = real();
        float x = nx / 65535f * (m.widthPixels - 1), y = ny / 65535f * (m.heightPixels - 1);
        final BrAccessibilityService a = a11y(c);
        if (a == null) return;
        if (button == PcLink.RIGHT) {
            // 右クリック = 戻る (中クリック = ホーム)
            if (action == PcLink.DOWN) run(() -> a.key("back"));
            return;
        }
        if (button == PcLink.MIDDLE) {
            if (action == PcLink.DOWN) run(() -> a.key("home"));
            return;
        }
        switch (action) {
            case PcLink.DOWN:
                down = true;
                downAt = SystemClock.uptimeMillis();
                points = 0;
                add(x, y);
                break;
            case PcLink.MOVE:
                if (down) add(x, y);
                break;
            case PcLink.UP:
                if (!down) return;
                down = false;
                add(x, y);
                long held = SystemClock.uptimeMillis() - downAt;
                float moved = 0;
                for (int i = 1; i < points; i++) moved = Math.max(moved, Math.abs(xs[i] - xs[0]) + Math.abs(ys[i] - ys[0]));
                final float[] px, py;
                final int n;
                final long ms;
                if (moved < 12 * m.density) {
                    // タップ (長く押していれば長押し)
                    px = new float[]{xs[0]};
                    py = new float[]{ys[0]};
                    n = 1;
                    ms = held < 350 ? 50 : Math.min(held, 5000);
                } else {
                    px = xs.clone();
                    py = ys.clone();
                    n = points;
                    ms = Math.max(60, Math.min(held, 10_000));
                }
                run(() -> a.path(px, py, n, ms));
                break;
            default:
                break;
        }
    }

    /** 指の動きを順に行う (止めたあとは何もしない) */
    private void run(Runnable r) {
        try {
            gestures.execute(r);
        } catch (java.util.concurrent.RejectedExecutionException ignored) {
            // 止めたあと
        }
    }

    private void add(float x, float y) {
        if (points > 0 && Math.abs(xs[points - 1] - x) < 1 && Math.abs(ys[points - 1] - y) < 1) return;
        if (points == xs.length) {
            // 多すぎるときは間引く (1 つおきに残す)
            for (int i = 0; i < points / 2; i++) {
                xs[i] = xs[i * 2];
                ys[i] = ys[i * 2];
            }
            points /= 2;
        }
        xs[points] = x;
        ys[points] = y;
        points++;
    }

    private void wheel(PcLink.Conn c, int nx, int ny, int amount) {
        if (amount == 0) return;
        DisplayMetrics m = real();
        float x = nx / 65535f * (m.widthPixels - 1), y = ny / 65535f * (m.heightPixels - 1);
        final BrAccessibilityService a = a11y(c);
        if (a == null) return;
        // ホイールを下へ = 指を上へ動かす (ゆっくり動かして、勢いで流れないように)
        float dy = -Math.signum(amount) * Math.min(Math.abs(amount), 5) * m.heightPixels / 10f;
        float y2 = Math.max(1, Math.min(m.heightPixels - 2, y + dy));
        run(() -> a.path(new float[]{x, x}, new float[]{y, y2}, 2, 300));
    }

    private void text(PcLink.Conn c, String s) {
        if (s.isEmpty()) return;
        if (BrKeyboardService.remoteText(s)) return;
        BrAccessibilityService a = a11y(c);
        if (a != null && a.insertText(s)) return;
        warnText(c);
    }

    private void warnText(PcLink.Conn c) {
        if (warnedText) return;
        warnedText = true;
        try {
            c.text(PcLink.T_INFO, "文字を入れられませんでした。入力欄を押してから打ってください。パスワードの欄は、"
                    + "スマホのキーボードを「Bionic Runner のキーボード」にすると入れられます");
        } catch (IOException ignored) {
            // 切れた
        }
    }

    private void key(PcLink.Conn c, int mods, int code) {
        final BrAccessibilityService a;
        switch (code) {
            case PcLink.K_BACK:
            case PcLink.K_HOMESCREEN:
            case PcLink.K_RECENTS:
            case PcLink.K_NOTIFY:
                a = a11y(c);
                if (a == null) return;
                final String name = code == PcLink.K_BACK ? "back" : code == PcLink.K_HOMESCREEN ? "home"
                        : code == PcLink.K_RECENTS ? "recents" : "notifications";
                run(() -> a.key(name));
                return;
            default:
                break;
        }
        int kc = androidKey(code);
        if (kc != 0 && BrKeyboardService.remoteKey(kc, meta(mods))) return;
        if (code == PcLink.K_ESC && mods == 0) {
            // Esc は「戻る」にする (入力欄が無くても効くように)
            a = a11y(c);
            if (a != null) run(() -> a.key("back"));
            return;
        }
        if (mods != 0 && mods != PcLink.SHIFT) {
            warnText(c);
            return;
        }
        a = a11y(c);
        if (a != null && !a.editKey(code)) warnText(c);
    }

    static int meta(int mods) {
        int m = 0;
        if ((mods & PcLink.SHIFT) != 0) m |= KeyEvent.META_SHIFT_ON | KeyEvent.META_SHIFT_LEFT_ON;
        if ((mods & PcLink.CTRL) != 0) m |= KeyEvent.META_CTRL_ON | KeyEvent.META_CTRL_LEFT_ON;
        if ((mods & PcLink.ALT) != 0) m |= KeyEvent.META_ALT_ON | KeyEvent.META_ALT_LEFT_ON;
        if ((mods & PcLink.META) != 0) m |= KeyEvent.META_META_ON | KeyEvent.META_META_LEFT_ON;
        return m;
    }

    /** 送られてきたキーの番号を、Android の keyCode にする (知らないものは 0) */
    static int androidKey(int code) {
        if (code >= 'a' && code <= 'z') return KeyEvent.KEYCODE_A + (code - 'a');
        if (code >= 'A' && code <= 'Z') return KeyEvent.KEYCODE_A + (code - 'A');
        if (code >= '0' && code <= '9') return KeyEvent.KEYCODE_0 + (code - '0');
        if (code >= PcLink.K_F1 && code < PcLink.K_F1 + 12) return KeyEvent.KEYCODE_F1 + (code - PcLink.K_F1);
        switch (code) {
            case ' ': return KeyEvent.KEYCODE_SPACE;
            case PcLink.K_ENTER: return KeyEvent.KEYCODE_ENTER;
            case PcLink.K_BACKSPACE: return KeyEvent.KEYCODE_DEL;
            case PcLink.K_DELETE: return KeyEvent.KEYCODE_FORWARD_DEL;
            case PcLink.K_TAB: return KeyEvent.KEYCODE_TAB;
            case PcLink.K_ESC: return KeyEvent.KEYCODE_ESCAPE;
            case PcLink.K_LEFT: return KeyEvent.KEYCODE_DPAD_LEFT;
            case PcLink.K_RIGHT: return KeyEvent.KEYCODE_DPAD_RIGHT;
            case PcLink.K_UP: return KeyEvent.KEYCODE_DPAD_UP;
            case PcLink.K_DOWN: return KeyEvent.KEYCODE_DPAD_DOWN;
            case PcLink.K_HOME: return KeyEvent.KEYCODE_MOVE_HOME;
            case PcLink.K_END: return KeyEvent.KEYCODE_MOVE_END;
            case PcLink.K_PGUP: return KeyEvent.KEYCODE_PAGE_UP;
            case PcLink.K_PGDN: return KeyEvent.KEYCODE_PAGE_DOWN;
            default: return 0;
        }
    }

    // ------------------------------------------------------------------ 通知

    private Notification notification(String text) {
        NotificationManager nm = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
        if (Build.VERSION.SDK_INT >= 26 && nm != null && nm.getNotificationChannel(CHANNEL) == null) {
            nm.createNotificationChannel(new NotificationChannel(CHANNEL, "パソコンとつなぐ", NotificationManager.IMPORTANCE_LOW));
        }
        int pf = Build.VERSION.SDK_INT >= 23 ? PendingIntent.FLAG_IMMUTABLE : 0;
        PendingIntent stop = PendingIntent.getService(this, 0,
                new Intent(this, PcLinkService.class).setAction(ACTION_STOP), pf);
        PendingIntent open = PendingIntent.getActivity(this, 0,
                new Intent(this, PcLinkActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK), pf);
        Notification.Builder b = Build.VERSION.SDK_INT >= 26 ? new Notification.Builder(this, CHANNEL)
                : new Notification.Builder(this);
        //noinspection deprecation
        return b.setSmallIcon(android.R.drawable.ic_menu_share)
                .setContentTitle("スマホの画面をパソコンに出しています")
                .setContentText(text)
                .setOngoing(true)
                .setContentIntent(open)
                .addAction(new Notification.Action.Builder(null, "止める", stop).build())
                .build();
    }

    private void note(String text) {
        NotificationManager nm = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
        if (nm != null && !stopped) nm.notify(NOTE_ID, notification(text));
    }
}
