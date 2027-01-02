package site.springcat.bionicrunner;

import android.app.Activity;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.RectF;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.IOException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * パソコンとつなぐ: パソコン (Bionic Runner PC) の画面をスマホに出し、スマホで操作する。
 *
 * 指 1 本: その場所をクリック (動かすとドラッグ、長く押すと右クリック)。指 2 本: 広げて大きく・動かして見る場所を変える。
 * 「スクロール」をオンにすると、指 1 本で上下に動かしてスクロールする。文字は下の欄で打つ。
 * つなげるのは adb (USB デバッグを許可したパソコン) だけ。打った文字はパソコンに渡すだけで、
 * 保存も記録もしない (欄の中身も、画面を閉じたら残らない)。
 */
public class PcViewActivity extends Activity {

    private Screen screen;
    private TextView status;
    private EditText typing;
    private Button scrollButton, rightButton, ctrlButton, altButton, winButton, shiftButton;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final ExecutorService out = Executors.newSingleThreadExecutor();
    private volatile LocalServerSocket server;
    private volatile java.io.Closeable socket;
    /** Wi-Fi (テザリング) の待ち受け (設定でオンのときだけ) */
    private PcLinkWifi wifi;
    private static final String WAITING = "待っています。パソコンの Bionic Runner PC の「スマホとつなぐ」で「つなぐ」を押してください";
    /** 待っているあいだ、Wi-Fi の接続コードを出し直す (間違えると変わるため) */
    private final Runnable wifiTick = new Runnable() {
        @Override
        public void run() {
            if (closed) return;
            if (conn == null && wifi != null) setStatus(WAITING + "\n\n" + wifi.describe());
            ui.postDelayed(this, 1000);
        }
    };
    private volatile PcLink.Conn conn;
    private volatile boolean closed;
    private boolean scrollMode, rightNext;
    /** 次の 1 キーだけの修飾 (Ctrl・Alt・Win・Shift) */
    private int mods;

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setBackgroundColor(0xFF000000);

        FrameLayout frame = new FrameLayout(this);
        screen = new Screen(this);
        frame.addView(screen);
        status = new TextView(this);
        status.setTextColor(0xFFFFFFFF);
        status.setBackgroundColor(0xCC111827);
        status.setPadding(dp(10), dp(6), dp(10), dp(6));
        status.setTextSize(13);
        frame.addView(status, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP));
        col.addView(frame, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        // 文字を打つ欄 (確定した字を、すぐパソコンへ送って欄を空にする)
        typing = new EditText(this);
        typing.setSaveEnabled(false);
        typing.setHint("ここで打った字をパソコンに送ります");
        typing.setTextColor(0xFFFFFFFF);
        typing.setHintTextColor(0xFF9CA3AF);
        typing.setBackgroundColor(0xFF1F2937);
        typing.setTextSize(15);
        typing.setSingleLine(true);
        typing.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        typing.setImeOptions(EditorInfo.IME_ACTION_SEND | EditorInfo.IME_FLAG_NO_EXTRACT_UI
                | (Build.VERSION.SDK_INT >= 26 ? EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING : 0));
        typing.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int st, int c, int a) {
            }

            @Override
            public void onTextChanged(CharSequence s, int st, int bf, int c) {
            }

            @Override
            public void afterTextChanged(Editable e) {
                // 変換中 (下線のある字) は待つ。確定したら送る
                if (e.length() == 0 || BaseInputConnection.getComposingSpanStart(e) >= 0) return;
                String t = e.toString();
                e.clear();
                sendText(t);
            }
        });
        typing.setOnEditorActionListener((v, id, ev) -> {
            sendKey(PcLink.K_ENTER);
            return true;
        });
        typing.setOnKeyListener((v, code, ev) -> {
            if (ev.getAction() != KeyEvent.ACTION_DOWN) return false;
            if (code == KeyEvent.KEYCODE_DEL && typing.length() == 0) {
                sendKey(PcLink.K_BACKSPACE);
                return true;
            }
            return false;
        });
        col.addView(typing, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(44)));

        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.addView(button("キーボード", v -> showKeyboard()));
        scrollButton = button("スクロール", v -> {
            scrollMode = !scrollMode;
            refreshButtons();
        });
        bar.addView(scrollButton);
        rightButton = button("右クリック", v -> {
            rightNext = !rightNext;
            refreshButtons();
        });
        bar.addView(rightButton);
        ctrlButton = button("Ctrl", v -> toggleMod(PcLink.CTRL));
        bar.addView(ctrlButton);
        altButton = button("Alt", v -> toggleMod(PcLink.ALT));
        bar.addView(altButton);
        winButton = button("Win", v -> toggleMod(PcLink.META));
        bar.addView(winButton);
        shiftButton = button("Shift", v -> toggleMod(PcLink.SHIFT));
        bar.addView(shiftButton);
        bar.addView(button("Esc", v -> sendKey(PcLink.K_ESC)));
        bar.addView(button("Tab", v -> sendKey(PcLink.K_TAB)));
        bar.addView(button("⌫", v -> sendKey(PcLink.K_BACKSPACE)));
        bar.addView(button("Del", v -> sendKey(PcLink.K_DELETE)));
        bar.addView(button("Enter", v -> sendKey(PcLink.K_ENTER)));
        bar.addView(button("←", v -> sendKey(PcLink.K_LEFT)));
        bar.addView(button("↑", v -> sendKey(PcLink.K_UP)));
        bar.addView(button("↓", v -> sendKey(PcLink.K_DOWN)));
        bar.addView(button("→", v -> sendKey(PcLink.K_RIGHT)));
        bar.addView(button("等倍", v -> screen.resetZoom()));
        bar.addView(button("切る", v -> finish()));
        HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.setBackgroundColor(0xFF111827);
        hs.addView(bar);
        col.addView(hs, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(46)));
        setContentView(col);
        refreshButtons();
        setStatus(WAITING);
        new Thread(this::serve, "pcview-server").start();
        if (Prefs.pcLinkWifi(this)) {
            wifi = new PcLinkWifi(PcLink.MODE_PC_SCREEN, Build.MANUFACTURER + " " + Build.MODEL, new PcLinkWifi.Handler() {
                @Override
                public boolean busy() {
                    return conn != null || closed;
                }

                @Override
                public void handle(java.io.InputStream in, java.io.OutputStream o, java.io.Closeable sock) {
                    PcViewActivity.this.handle(in, o, sock);
                }
            });
            wifi.start();
            ui.post(wifiTick);
        }
    }

    @Override
    protected void onDestroy() {
        closed = true;
        PcLink.Conn c = conn;
        if (c != null) {
            out.execute(() -> {
                try {
                    c.send(PcLink.T_BYE);
                } catch (IOException ignored) {
                    // もう切れている
                }
                closeSocket();
            });
        }
        out.shutdown();
        ui.removeCallbacks(wifiTick);
        if (wifi != null) wifi.stop();
        try {
            if (server != null) server.close();
        } catch (IOException ignored) {
            // 閉じるだけ
        }
        super.onDestroy();
    }

    private void closeSocket() {
        java.io.Closeable s = socket;
        socket = null;
        conn = null;
        if (s != null) {
            try {
                s.close();
            } catch (IOException ignored) {
                // 閉じるだけ
            }
        }
    }

    // ------------------------------------------------------------------ 接続

    private void serve() {
        try {
            server = new LocalServerSocket(PcLink.SOCKET);
        } catch (IOException e) {
            setStatus("待ち受けを始められませんでした。「スマホの画面をパソコンに出す」を止めてから、もう一度開いてください");
            return;
        }
        while (!closed) {
            LocalSocket s;
            try {
                s = server.accept();
            } catch (IOException e) {
                break;
            }
            if (!PcLinkService.fromAdb(s) || conn != null) {
                try {
                    s.close();
                } catch (IOException ignored) {
                    // 断る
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

    /** つながった相手 (USB の adb か、Wi-Fi で接続コードを確かめた相手) とのやりとり。同時には 1 つだけ */
    private synchronized void handle(java.io.InputStream in, java.io.OutputStream os, java.io.Closeable s) {
        try {
            PcLink.Conn c = new PcLink.Conn(in, os);
            c.helloAsPhone(PcLink.MODE_PC_SCREEN, Build.MANUFACTURER + " " + Build.MODEL);
            socket = s;
            conn = c;
            setStatus(null);
            BitmapFactory.Options o = new BitmapFactory.Options();
            o.inMutable = true;
            while (!closed) {
                PcLink.Msg m = c.read();
                if (m.type == PcLink.T_FRAME) {
                    Bitmap bmp = BitmapFactory.decodeByteArray(m.data, 0, m.data.length, o);
                    if (bmp != null) ui.post(() -> screen.show(bmp));
                    send(() -> c.send(PcLink.T_ACK));
                } else if (m.type == PcLink.T_INFO) {
                    final String t = m.text();
                    ui.post(() -> android.widget.Toast.makeText(this, t, android.widget.Toast.LENGTH_LONG).show());
                } else if (m.type == PcLink.T_BYE) {
                    break;
                }
            }
        } catch (IOException e) {
            // 切れた
        } finally {
            closeSocket();
            if (!closed) setStatus("切れました。パソコンでもう一度「つなぐ」を押すと、またつながります");
        }
    }

    private interface Io {
        void run() throws IOException;
    }

    /** 送るのは 1 本の裏の流れで、順番どおりに (画面の動きを止めないように) */
    private void send(Io r) {
        if (conn == null) return;
        try {
            out.execute(() -> {
                try {
                    r.run();
                } catch (IOException e) {
                    closeSocket();
                }
            });
        } catch (java.util.concurrent.RejectedExecutionException ignored) {
            // 閉じたあと
        }
    }

    private void sendText(String t) {
        final PcLink.Conn c = conn;
        if (c == null) return;
        if (mods != 0 && mods != PcLink.SHIFT) {
            // Ctrl などが付いているときは、1 字ずつキーとして送る (Ctrl+C など)
            final int m = mods;
            send(() -> {
                for (int i = 0; i < t.length(); i = t.offsetByCodePoints(i, 1)) c.key(m, t.codePointAt(i));
            });
            clearMods();
            return;
        }
        send(() -> c.text(PcLink.T_TEXT, t));
    }

    private void sendKey(int code) {
        final PcLink.Conn c = conn;
        if (c == null) return;
        final int m = mods;
        send(() -> c.key(m, code));
        clearMods();
    }

    // ------------------------------------------------------------------ 画面の部品

    private void setStatus(String s) {
        ui.post(() -> {
            status.setVisibility(s == null ? View.GONE : View.VISIBLE);
            if (s != null) status.setText(s);
        });
    }

    private void showKeyboard() {
        typing.requestFocus();
        InputMethodManager imm = (InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
        if (imm != null) imm.showSoftInput(typing, InputMethodManager.SHOW_IMPLICIT);
    }

    private void toggleMod(int m) {
        mods ^= m;
        refreshButtons();
    }

    private void clearMods() {
        if (mods == 0) return;
        mods = 0;
        ui.post(this::refreshButtons);
    }

    private void refreshButtons() {
        tint(scrollButton, scrollMode);
        tint(rightButton, rightNext);
        tint(ctrlButton, (mods & PcLink.CTRL) != 0);
        tint(altButton, (mods & PcLink.ALT) != 0);
        tint(winButton, (mods & PcLink.META) != 0);
        tint(shiftButton, (mods & PcLink.SHIFT) != 0);
    }

    private static void tint(Button b, boolean on) {
        b.setBackgroundColor(on ? 0xFF2563EB : 0xFF374151);
    }

    private Button button(String label, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(0xFFFFFFFF);
        b.setTextSize(13);
        b.setBackgroundColor(0xFF374151);
        b.setPadding(dp(10), 0, dp(10), 0);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setOnClickListener(l);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(40));
        lp.setMargins(dp(2), dp(3), dp(2), dp(3));
        b.setLayoutParams(lp);
        return b;
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    /** パソコンの画面を描き、指の動きをマウスの操作にする */
    private final class Screen extends View {
        private Bitmap bmp;
        private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
        /** 利用者が決めた大きさと位置 (1 = 画面に合わせた大きさ) */
        private float zoom = 1f, panX, panY;
        private final RectF shown = new RectF();
        private final Matrix matrix = new Matrix();
        // 指 1 本の操作
        private float downX, downY;
        private long downAt;
        private boolean pressed, moved, longDone, twoFingers;
        private float lastScrollY;
        // 指 2 本
        private float startDist, startZoom, startMidX, startMidY, startPanX, startPanY;
        private final Runnable longPress = () -> {
            if (!pressed || moved || twoFingers) return;
            longDone = true;
            click(PcLink.RIGHT, downX, downY);
            performHapticFeedback(android.view.HapticFeedbackConstants.LONG_PRESS);
        };

        Screen(Context c) {
            super(c);
            setBackgroundColor(Color.BLACK);
        }

        void show(Bitmap b) {
            bmp = b;
            invalidate();
        }

        void resetZoom() {
            zoom = 1f;
            panX = panY = 0;
            invalidate();
        }

        @Override
        protected void onDraw(Canvas c) {
            if (bmp == null) return;
            float fit = Math.min(getWidth() / (float) bmp.getWidth(), getHeight() / (float) bmp.getHeight());
            float s = fit * zoom;
            float w = bmp.getWidth() * s, h = bmp.getHeight() * s;
            // はみ出さないように位置を直す
            float maxX = Math.max(0, (w - getWidth()) / 2), maxY = Math.max(0, (h - getHeight()) / 2);
            panX = Math.max(-maxX, Math.min(maxX, panX));
            panY = Math.max(-maxY, Math.min(maxY, panY));
            float left = (getWidth() - w) / 2 + panX, top = (getHeight() - h) / 2 + panY;
            shown.set(left, top, left + w, top + h);
            matrix.setScale(s, s);
            matrix.postTranslate(left, top);
            c.drawBitmap(bmp, matrix, paint);
        }

        private int nx(float x) {
            return PcLink.norm(shown.width() <= 0 ? 0 : (x - shown.left) / shown.width());
        }

        private int ny(float y) {
            return PcLink.norm(shown.height() <= 0 ? 0 : (y - shown.top) / shown.height());
        }

        private void click(int button, float x, float y) {
            final PcLink.Conn c = conn;
            if (c == null) return;
            final int px = nx(x), py = ny(y);
            send(() -> {
                c.pointer(PcLink.DOWN, button, px, py);
                c.pointer(PcLink.UP, button, px, py);
            });
        }

        private void pointer(int action, float x, float y) {
            final PcLink.Conn c = conn;
            if (c == null) return;
            final int px = nx(x), py = ny(y);
            send(() -> c.pointer(action, PcLink.LEFT, px, py));
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            float slop = 10 * getResources().getDisplayMetrics().density;
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    downX = e.getX();
                    downY = e.getY();
                    lastScrollY = downY;
                    downAt = SystemClock.uptimeMillis();
                    pressed = true;
                    moved = longDone = twoFingers = false;
                    if (!scrollMode && !rightNext) postDelayed(longPress, 550);
                    return true;
                case MotionEvent.ACTION_POINTER_DOWN:
                    if (e.getPointerCount() == 2) {
                        removeCallbacks(longPress);
                        if (moved && !scrollMode && !twoFingers) pointer(PcLink.UP, e.getX(0), e.getY(0));
                        twoFingers = true;
                        startDist = dist(e);
                        startZoom = zoom;
                        startMidX = (e.getX(0) + e.getX(1)) / 2;
                        startMidY = (e.getY(0) + e.getY(1)) / 2;
                        startPanX = panX;
                        startPanY = panY;
                    }
                    return true;
                case MotionEvent.ACTION_MOVE:
                    if (twoFingers) {
                        if (e.getPointerCount() >= 2) {
                            float d = dist(e);
                            zoom = Math.max(1f, Math.min(6f, startZoom * (startDist > 0 ? d / startDist : 1f)));
                            panX = startPanX + (e.getX(0) + e.getX(1)) / 2 - startMidX;
                            panY = startPanY + (e.getY(0) + e.getY(1)) / 2 - startMidY;
                            invalidate();
                        }
                        return true;
                    }
                    if (longDone) return true;
                    if (!moved && Math.hypot(e.getX() - downX, e.getY() - downY) > slop) {
                        moved = true;
                        removeCallbacks(longPress);
                        if (!scrollMode) pointer(PcLink.DOWN, downX, downY);
                    }
                    if (moved) {
                        if (scrollMode) {
                            float step = 40 * getResources().getDisplayMetrics().density;
                            int n = (int) ((lastScrollY - e.getY()) / step);
                            if (n != 0) {
                                lastScrollY -= n * step;
                                final PcLink.Conn c = conn;
                                final int px = nx(downX), py = ny(downY), amt = n;
                                if (c != null) send(() -> c.wheel(px, py, amt));
                            }
                        } else {
                            pointer(PcLink.MOVE, e.getX(), e.getY());
                        }
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                    removeCallbacks(longPress);
                    pressed = false;
                    if (twoFingers || longDone) return true;
                    if (moved) {
                        if (!scrollMode) pointer(PcLink.UP, e.getX(), e.getY());
                    } else if (rightNext) {
                        rightNext = false;
                        refreshButtons();
                        click(PcLink.RIGHT, downX, downY);
                    } else if (!scrollMode || SystemClock.uptimeMillis() - downAt < 300) {
                        click(PcLink.LEFT, downX, downY);
                    }
                    return true;
                case MotionEvent.ACTION_CANCEL:
                    removeCallbacks(longPress);
                    if (pressed && moved && !scrollMode && !twoFingers) pointer(PcLink.UP, e.getX(), e.getY());
                    pressed = false;
                    return true;
                default:
                    return true;
            }
        }

        private float dist(MotionEvent e) {
            return (float) Math.hypot(e.getX(0) - e.getX(1), e.getY(0) - e.getY(1));
        }
    }
}
