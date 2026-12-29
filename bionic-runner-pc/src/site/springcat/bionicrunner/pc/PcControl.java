package site.springcat.bionicrunner.pc;

import javax.imageio.IIOImage;
import javax.imageio.ImageIO;
import javax.imageio.ImageWriteParam;
import javax.imageio.ImageWriter;
import javax.imageio.stream.MemoryCacheImageOutputStream;
import javax.swing.JButton;
import javax.swing.JFrame;
import javax.swing.JLabel;
import javax.swing.JPanel;
import javax.swing.SwingUtilities;
import java.awt.AWTException;
import java.awt.BorderLayout;
import java.awt.Color;
import java.awt.Graphics2D;
import java.awt.GraphicsEnvironment;
import java.awt.MouseInfo;
import java.awt.Point;
import java.awt.PointerInfo;
import java.awt.Polygon;
import java.awt.Rectangle;
import java.awt.RenderingHints;
import java.awt.Robot;
import java.awt.event.InputEvent;
import java.awt.event.KeyEvent;
import java.awt.image.BufferedImage;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.OutputStream;
import java.io.Writer;
import java.nio.charset.StandardCharsets;
import java.util.function.Consumer;

/**
 * スマホからこのパソコンを操作する: 画面を写して JPEG でスマホへ送り、スマホからのマウスとキーボードを動かす。
 * 動いているあいだは、画面の上に「スマホから操作されています」の小さな窓を出す (いつでも切れる)。
 * 文字は Windows では brinput.exe (同梱。Unicode の文字をキーとして入れる) で入れる。クリップボードは使わない
 * (パスワードが残らないように)。打った文字は渡すだけで、保存も記録もしない。
 */
final class PcControl {

    private final Link.Conn conn;
    private final Consumer<String> log;
    private final Runnable onEnd;
    private final Robot robot;
    private final Rectangle bounds;
    private final Object lock = new Object();
    private int inflight;
    private volatile boolean stopped;
    private JFrame banner;
    private Process helper;
    private Writer helperIn;
    private boolean warnedText;

    PcControl(Link.Conn conn, Consumer<String> log, Runnable onEnd) throws AWTException {
        this.conn = conn;
        this.log = log;
        this.onEnd = onEnd;
        robot = new Robot();
        robot.setAutoDelay(0);
        bounds = GraphicsEnvironment.getLocalGraphicsEnvironment().getDefaultScreenDevice()
                .getDefaultConfiguration().getBounds();
    }

    void start(String phone) {
        SwingUtilities.invokeLater(() -> {
            banner = new JFrame("Bionic Runner PC");
            banner.setAlwaysOnTop(true);
            banner.setUndecorated(true);
            JPanel p = new JPanel(new BorderLayout(8, 0));
            p.setBackground(new Color(0xB91C1C));
            JLabel l = new JLabel("  スマホ (" + phone + ") から操作されています  ");
            l.setForeground(Color.WHITE);
            JButton cut = new JButton("切る");
            cut.addActionListener(e -> stop());
            p.add(l, BorderLayout.CENTER);
            p.add(cut, BorderLayout.EAST);
            banner.add(p);
            banner.pack();
            banner.setLocation(bounds.x + bounds.width - banner.getWidth() - 20, bounds.y + 8);
            banner.setVisible(true);
        });
        new Thread(this::capture, "pc-capture").start();
        new Thread(this::receive, "pc-receive").start();
    }

    synchronized void stop() {
        if (stopped) return;
        stopped = true;
        try {
            conn.send(Link.T_BYE);
        } catch (IOException ignored) {
            // 切れている
        }
        synchronized (lock) {
            lock.notifyAll();
        }
        if (helper != null) helper.destroy();
        SwingUtilities.invokeLater(() -> {
            if (banner != null) banner.dispose();
        });
        onEnd.run();
    }

    // ------------------------------------------------------------------ 画面

    private void capture() {
        long lastSum = 0;
        long lastSent = 0;
        try {
            ImageWriter w = ImageIO.getImageWritersByFormatName("jpeg").next();
            ImageWriteParam prm = w.getDefaultWriteParam();
            prm.setCompressionMode(ImageWriteParam.MODE_EXPLICIT);
            prm.setCompressionQuality(0.6f);
            ByteArrayOutputStream b = new ByteArrayOutputStream(1 << 18);
            while (!stopped) {
                synchronized (lock) {
                    while (inflight >= 2 && !stopped) lock.wait(500);
                }
                if (stopped) break;
                long t0 = System.currentTimeMillis();
                BufferedImage shot = robot.createScreenCapture(bounds);
                BufferedImage img = scaled(shot);
                drawCursor(img);
                long sum = checksum(img);
                // 変わっていなければ送らない (1 秒に 1 回は送る)
                if (sum != lastSum || t0 - lastSent > 1000) {
                    b.reset();
                    try (MemoryCacheImageOutputStream o = new MemoryCacheImageOutputStream(b)) {
                        w.setOutput(o);
                        w.write(null, new IIOImage(img, null, null), prm);
                    }
                    synchronized (lock) {
                        inflight++;
                    }
                    conn.send(Link.T_FRAME, b.toByteArray());
                    lastSum = sum;
                    lastSent = t0;
                }
                long wait = 70 - (System.currentTimeMillis() - t0);
                if (wait > 0) Thread.sleep(wait);
            }
            w.dispose();
        } catch (IOException | InterruptedException e) {
            // 切れた
        } catch (RuntimeException e) {
            log.accept("画面を写せませんでした: " + e);
        }
        stop();
    }

    /** 長い辺を 1600 までにする */
    private static BufferedImage scaled(BufferedImage src) {
        double s = Math.min(1.0, 1600.0 / Math.max(src.getWidth(), src.getHeight()));
        int w = (int) Math.round(src.getWidth() * s), h = (int) Math.round(src.getHeight() * s);
        BufferedImage out = new BufferedImage(w, h, BufferedImage.TYPE_INT_RGB);
        Graphics2D g = out.createGraphics();
        g.setRenderingHint(RenderingHints.KEY_INTERPOLATION, RenderingHints.VALUE_INTERPOLATION_BILINEAR);
        g.drawImage(src, 0, 0, w, h, null);
        g.dispose();
        return out;
    }

    /** 写した画面にはマウスの矢印が入らないので、描き足す */
    private void drawCursor(BufferedImage img) {
        PointerInfo pi = MouseInfo.getPointerInfo();
        if (pi == null) return;
        Point p = pi.getLocation();
        if (!bounds.contains(p)) return;
        double s = img.getWidth() / (double) bounds.width;
        int x = (int) ((p.x - bounds.x) * s), y = (int) ((p.y - bounds.y) * s);
        Polygon arrow = new Polygon(new int[]{x, x, x + 4, x + 7, x + 9, x + 6, x + 11},
                new int[]{y, y + 16, y + 12, y + 18, y + 17, y + 11, y + 11}, 7);
        Graphics2D g = img.createGraphics();
        g.setRenderingHint(RenderingHints.KEY_ANTIALIASING, RenderingHints.VALUE_ANTIALIAS_ON);
        g.setColor(Color.WHITE);
        g.fillPolygon(arrow);
        g.setColor(Color.BLACK);
        g.drawPolygon(arrow);
        g.dispose();
    }

    private static long checksum(BufferedImage img) {
        long h = 1125899906842597L;
        int w = img.getWidth(), hh = img.getHeight();
        for (int y = 0; y < hh; y += 3) {
            for (int x = (y * 7) % 5; x < w; x += 5) h = 31 * h + img.getRGB(x, y);
        }
        return h;
    }

    // ------------------------------------------------------------------ 操作

    private void receive() {
        int held = -1;
        try {
            while (!stopped) {
                Link.Msg m = conn.read();
                switch (m.type) {
                    case Link.T_ACK:
                        synchronized (lock) {
                            inflight = Math.max(0, inflight - 1);
                            lock.notifyAll();
                        }
                        break;
                    case Link.T_POINTER: {
                        if (m.data.length < 6) break;
                        int action = m.u8(0), button = m.u8(1);
                        robot.mouseMove(x(m.u16(2)), y(m.u16(4)));
                        int mask = button == Link.RIGHT ? InputEvent.BUTTON3_DOWN_MASK
                                : button == Link.MIDDLE ? InputEvent.BUTTON2_DOWN_MASK : InputEvent.BUTTON1_DOWN_MASK;
                        if (action == Link.DOWN) {
                            if (held >= 0) robot.mouseRelease(held);
                            robot.mousePress(mask);
                            held = mask;
                        } else if (action == Link.UP && held >= 0) {
                            robot.mouseRelease(held);
                            held = -1;
                        }
                        break;
                    }
                    case Link.T_WHEEL:
                        if (m.data.length < 6) break;
                        robot.mouseMove(x(m.u16(0)), y(m.u16(2)));
                        robot.mouseWheel(Math.max(-20, Math.min(20, m.s16(4))));
                        break;
                    case Link.T_KEY:
                        if (m.data.length >= 5) key(m.u8(0), m.s32(1));
                        break;
                    case Link.T_TEXT:
                        text(m.text());
                        break;
                    case Link.T_BYE:
                        throw new IOException("切れた");
                    default:
                        break;
                }
            }
        } catch (IOException e) {
            // 切れた
        } finally {
            if (held >= 0) robot.mouseRelease(held);
        }
        stop();
    }

    private int x(int n) {
        return bounds.x + Math.round(n / 65535f * (bounds.width - 1));
    }

    private int y(int n) {
        return bounds.y + Math.round(n / 65535f * (bounds.height - 1));
    }

    private void key(int mods, int code) {
        int vk = vk(code);
        if (vk == 0) return;
        int[] order = {KeyEvent.VK_CONTROL, KeyEvent.VK_ALT, KeyEvent.VK_SHIFT, KeyEvent.VK_WINDOWS};
        int[] bits = {Link.CTRL, Link.ALT, Link.SHIFT, Link.META};
        for (int i = 0; i < 4; i++) if ((mods & bits[i]) != 0) robot.keyPress(order[i]);
        try {
            robot.keyPress(vk);
            robot.keyRelease(vk);
        } catch (IllegalArgumentException ignored) {
            // このキーボードに無いキー
        }
        for (int i = 3; i >= 0; i--) if ((mods & bits[i]) != 0) robot.keyRelease(order[i]);
    }

    static int vk(int code) {
        if (code >= 'a' && code <= 'z') return KeyEvent.VK_A + (code - 'a');
        if (code >= 'A' && code <= 'Z') return KeyEvent.VK_A + (code - 'A');
        if (code >= '0' && code <= '9') return KeyEvent.VK_0 + (code - '0');
        if (code >= Link.K_F1 && code < Link.K_F1 + 12) return KeyEvent.VK_F1 + (code - Link.K_F1);
        switch (code) {
            case ' ': return KeyEvent.VK_SPACE;
            case Link.K_ENTER: return KeyEvent.VK_ENTER;
            case Link.K_BACKSPACE: return KeyEvent.VK_BACK_SPACE;
            case Link.K_TAB: return KeyEvent.VK_TAB;
            case Link.K_ESC: return KeyEvent.VK_ESCAPE;
            case Link.K_LEFT: return KeyEvent.VK_LEFT;
            case Link.K_RIGHT: return KeyEvent.VK_RIGHT;
            case Link.K_UP: return KeyEvent.VK_UP;
            case Link.K_DOWN: return KeyEvent.VK_DOWN;
            case Link.K_DELETE: return KeyEvent.VK_DELETE;
            case Link.K_HOME: return KeyEvent.VK_HOME;
            case Link.K_END: return KeyEvent.VK_END;
            case Link.K_PGUP: return KeyEvent.VK_PAGE_UP;
            case Link.K_PGDN: return KeyEvent.VK_PAGE_DOWN;
            default: return 0;
        }
    }

    /** 文字を入れる。Windows は brinput.exe、ほかは英数字だけ (キーとして) */
    private void text(String s) {
        if (s.isEmpty()) return;
        if (Paths.windows() && helper()) {
            StringBuilder sb = new StringBuilder("U");
            for (int i = 0; i < s.length(); i++) sb.append(' ').append(Integer.toHexString(s.charAt(i)));
            try {
                helperIn.write(sb.append('\n').toString());
                helperIn.flush();
                return;
            } catch (IOException e) {
                helper = null;
            }
        }
        boolean skipped = false;
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            int vk = c == '\n' ? KeyEvent.VK_ENTER : vk(c);
            if (vk == 0 || c > 0x7f) {
                skipped = true;
                continue;
            }
            boolean shift = c >= 'A' && c <= 'Z';
            if (shift) robot.keyPress(KeyEvent.VK_SHIFT);
            robot.keyPress(vk);
            robot.keyRelease(vk);
            if (shift) robot.keyRelease(KeyEvent.VK_SHIFT);
        }
        if (skipped && !warnedText) {
            warnedText = true;
            try {
                conn.text(Link.T_INFO, "英数字以外の文字は、このパソコンには入れられませんでした");
            } catch (IOException ignored) {
                // 切れた
            }
        }
    }

    /** brinput.exe (同梱) を動かしておく。見つからなければ false */
    private boolean helper() {
        if (helper != null && helper.isAlive()) return true;
        try {
            File jar = new File(PcControl.class.getProtectionDomain().getCodeSource().getLocation().toURI());
            File exe = new File(jar.isDirectory() ? jar : jar.getParentFile(), "brinput.exe");
            if (!exe.isFile()) return false;
            helper = new ProcessBuilder(exe.getAbsolutePath()).redirectErrorStream(true)
                    .redirectOutput(ProcessBuilder.Redirect.DISCARD).start();
            OutputStream o = helper.getOutputStream();
            helperIn = new java.io.OutputStreamWriter(o, StandardCharsets.US_ASCII);
            return true;
        } catch (IOException | java.net.URISyntaxException | SecurityException e) {
            return false;
        }
    }
}
