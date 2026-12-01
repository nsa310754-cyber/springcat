package site.springcat.bionicrunner;

import android.view.View;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.RejectedExecutionException;

/**
 * 文字端末の画面で動くプログラム 1 つ (= タスク 1 つ)。
 *
 * パソコンと同じく、プログラムは窓 (画面) ではなくアプリ全体が持つ。窓は中身を映すだけなので、
 * 窓を閉じたり、Android の □ (最近使ったアプリ) で別のアプリに切り替えたり、一覧から消したりしても、
 * プログラムは動き続ける。止まるのは「タスクの終了」を押したときと、プログラムが自分で終わったとき。
 * 動いているあいだは常駐 ({@link KeepAliveService}) を出して、Android にアプリを止められないようにする。
 */
final class TermTask {

    private static final List<TermTask> ALL = new ArrayList<>();
    private static int counter;

    /** 窓とタスクを結ぶ番号 (窓の Intent の data に入れる) */
    final String id;
    final String title;
    final long started = System.currentTimeMillis();
    final VtScreen screen;
    private final ExecutorService sender = Executors.newSingleThreadExecutor();
    private volatile Process process;
    private volatile OutputStream toProgram;
    private volatile boolean exited;
    private volatile int exitCode;
    /** いま中身を映している窓の画面 (無ければ null) */
    private volatile View view;

    private TermTask(String id, String title, int cols, int rows) {
        this.id = id;
        this.title = title;
        this.screen = new VtScreen(cols, rows, this::send);
    }

    /** 新しい窓のための番号 */
    static synchronized String newId() {
        return System.currentTimeMillis() + "-" + (++counter);
    }

    static TermTask create(String id, String title, int cols, int rows) {
        TermTask t = new TermTask(id, title, cols, rows);
        synchronized (ALL) {
            ALL.add(t);
        }
        return t;
    }

    static TermTask get(String id) {
        if (id == null) return null;
        synchronized (ALL) {
            for (TermTask t : ALL) if (t.id.equals(id)) return t;
        }
        return null;
    }

    static List<TermTask> list() {
        synchronized (ALL) {
            return new ArrayList<>(ALL);
        }
    }

    /** 動いている (終わっていない) ものの数 */
    static int running() {
        int n = 0;
        for (TermTask t : list()) if (!t.exited) n++;
        return n;
    }

    boolean exited() {
        return exited;
    }

    int exitCode() {
        return exitCode;
    }

    void setView(View v) {
        view = v;
    }

    /** 窓が閉じたとき。そのとき映していた窓だけを外す */
    void clearView(View v) {
        if (view == v) view = null;
    }

    private void repaint() {
        View v = view;
        if (v != null) v.postInvalidate();
    }

    /** プログラムを起動して、出力を画面に流し続ける (起動できなければ IOException) */
    void start(ProcessBuilder pb, android.content.Context c) throws IOException {
        final android.content.Context app = c.getApplicationContext();
        final Process p = pb.start();
        process = p;
        toProgram = p.getOutputStream();
        new Thread(() -> {
            byte[] buf = new byte[8192];
            try (InputStream in = p.getInputStream()) {
                int n;
                while ((n = in.read(buf)) > 0) {
                    n = takeMarkers(app, buf, n);
                    if (n > 0) screen.feed(buf, n);
                    repaint();
                }
            } catch (IOException ignored) {
                // 終了した
            }
            int code;
            try {
                code = p.waitFor();
            } catch (InterruptedException e) {
                code = -1;
            }
            exitCode = code;
            exited = true;
            screen.feed("\u001B[0m\u001B[?25l\r\n\u001B[7m プログラムが終了しました (exit " + code
                    + ")。「✕ 閉じる」で窓を閉じます \u001B[0m");
            repaint();
            KeepAliveService.tasksChanged(app);
        }, "task-" + id).start();
    }

    // 出力に混ざって届く、アプリへの合図 (RS と US で挟まれた "BRX11|open" など。wine や x11 の命令が出す)
    private final java.io.ByteArrayOutputStream marker = new java.io.ByteArrayOutputStream();
    private boolean inMarker;

    /** buf から合図を抜き取って実行し、残りを前に詰める。残りの長さを返す */
    private int takeMarkers(android.content.Context app, byte[] buf, int n) {
        int w = 0;
        for (int i = 0; i < n; i++) {
            byte b = buf[i];
            if (inMarker) {
                if (b == 0x1F) {
                    inMarker = false;
                    final String m = new String(marker.toByteArray(), StandardCharsets.UTF_8);
                    marker.reset();
                    new android.os.Handler(android.os.Looper.getMainLooper()).post(() -> onMarker(app, m));
                } else if (marker.size() < 8192) {
                    marker.write(b);
                }
            } else if (b == 0x1E) {
                inMarker = true;
            } else {
                buf[w++] = b;
            }
        }
        return w;
    }

    /** X11 の合図だけを扱う (Windows のプログラムの画面を出すなど)。ほかの合図はコマンドプロンプト用 */
    private static void onMarker(android.content.Context app, String m) {
        if (!m.startsWith("BRX11|")) return;
        android.content.Intent x11 = new android.content.Intent(app, X11Activity.class)
                .addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK);
        if (m.endsWith("|stop")) {
            X11Activity.stopSession(app);
        } else if (m.endsWith("|addons")) {
            app.startActivity(new android.content.Intent(app, LinuxAddonsActivity.class)
                    .addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK));
        } else if (m.endsWith("|start")) {
            // 裏で X サーバーを起動する。初回の準備が要るときだけ X11 の画面を開く
            new Thread(() -> {
                if (!X11Activity.startInBackground(app)) {
                    new android.os.Handler(android.os.Looper.getMainLooper()).post(() -> app.startActivity(x11));
                }
            }, "x11-background").start();
        } else {
            app.startActivity(x11);
        }
    }

    /** プログラムへ文字を送る (キー入力・端末への問い合わせの答え)。詰まっても画面が固まらないよう別スレッドで */
    void send(final String text) {
        final OutputStream out = toProgram;
        if (out == null || exited) return;
        try {
            sender.execute(() -> {
                try {
                    out.write(text.getBytes(StandardCharsets.UTF_8));
                    out.flush();
                } catch (IOException ignored) {
                    // プログラムが終了している
                }
            });
        } catch (RejectedExecutionException ignored) {
            // 終了したあと
        }
    }

    /** タスクの終了: プログラムを止めて、一覧から消す */
    void end(android.content.Context c) {
        remove(c);
        final Process p = process;
        if (p == null) return;
        new Thread(() -> {
            try {
                // 入力を閉じると、間に挟んだ疑似端末がプログラムへ「端末が閉じた」と伝えて終わらせる
                p.getOutputStream().close();
            } catch (IOException ignored) {
                // 既に閉じている
            }
            p.destroy();
            try {
                if (!p.waitFor(3, java.util.concurrent.TimeUnit.SECONDS)) p.destroyForcibly();
            } catch (InterruptedException ignored) {
                p.destroyForcibly();
            }
        }, "task-end").start();
    }

    /** 一覧から消す (終わったタスクの窓を閉じたとき) */
    void remove(android.content.Context c) {
        synchronized (ALL) {
            ALL.remove(this);
        }
        sender.shutdownNow();
        KeepAliveService.tasksChanged(c.getApplicationContext());
    }

    /** すべて終了 (「すべて終了」から)。止めた数を返す */
    static int endAll(android.content.Context c) {
        int n = 0;
        for (TermTask t : list()) {
            if (!t.exited) n++;
            t.end(c);
        }
        return n;
    }
}
