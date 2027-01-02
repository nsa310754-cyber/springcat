package site.springcat.bionicrunner.pc;

import javax.imageio.ImageIO;
import javax.swing.JButton;
import javax.swing.JFrame;
import javax.swing.JLabel;
import javax.swing.JPanel;
import javax.swing.SwingUtilities;
import java.awt.BorderLayout;
import java.awt.Color;
import java.awt.Dimension;
import java.awt.FlowLayout;
import java.awt.Graphics;
import java.awt.Graphics2D;
import java.awt.Rectangle;
import java.awt.RenderingHints;
import java.awt.Toolkit;
import java.awt.event.KeyAdapter;
import java.awt.event.KeyEvent;
import java.awt.event.MouseAdapter;
import java.awt.event.MouseEvent;
import java.awt.event.MouseWheelEvent;
import java.awt.event.WindowAdapter;
import java.awt.event.WindowEvent;
import java.awt.image.BufferedImage;
import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.Consumer;

/**
 * スマホの画面を出す窓。マウスで押す・動かす、右クリックで「戻る」、ホイールでスクロール、キーボードで文字を打つ。
 * 打った文字とキーはスマホに渡すだけで、保存も記録もしない (パスワードも打つため)。
 */
final class PhoneWindow extends JFrame {

    private final Link.Conn conn;
    private final Runnable onClose;
    private final Consumer<String> log;
    private final Screen screen = new Screen();
    private final JLabel info = new JLabel(" ");
    private final ExecutorService out = Executors.newSingleThreadExecutor();
    private volatile boolean closed;
    private int pressedButton = -1;

    PhoneWindow(String name, Link.Conn conn, Consumer<String> log, Runnable onClose) {
        super("スマホの画面 — " + name);
        this.conn = conn;
        this.log = log;
        this.onClose = onClose;
        setDefaultCloseOperation(DISPOSE_ON_CLOSE);
        JPanel bar = new JPanel(new FlowLayout(FlowLayout.CENTER, 4, 2));
        bar.add(keyButton("◀ 戻る", Link.K_BACK));
        bar.add(keyButton("● ホーム", Link.K_HOMESCREEN));
        bar.add(keyButton("■ アプリ一覧", Link.K_RECENTS));
        bar.add(keyButton("通知", Link.K_NOTIFY));
        info.setForeground(new Color(0xB45309));
        JPanel south = new JPanel(new BorderLayout());
        south.add(bar, BorderLayout.CENTER);
        south.add(info, BorderLayout.SOUTH);
        add(screen, BorderLayout.CENTER);
        add(south, BorderLayout.SOUTH);
        Dimension d = Toolkit.getDefaultToolkit().getScreenSize();
        setSize(Math.min(520, d.width), Math.min((int) (d.height * 0.88), 1000));
        setLocationByPlatform(true);
        addWindowListener(new WindowAdapter() {
            @Override
            public void windowClosed(WindowEvent e) {
                close();
            }

            @Override
            public void windowOpened(WindowEvent e) {
                screen.requestFocusInWindow();
            }
        });
        new Thread(this::receive, "phone-receive").start();
    }

    private JButton keyButton(String label, int code) {
        JButton b = new JButton(label);
        b.setFocusable(false);
        b.addActionListener(e -> send(() -> conn.key(0, code)));
        return b;
    }

    private interface Io {
        void run() throws IOException;
    }

    private void send(Io r) {
        if (closed) return;
        try {
            out.execute(() -> {
                try {
                    r.run();
                } catch (IOException e) {
                    SwingUtilities.invokeLater(this::dispose);
                }
            });
        } catch (java.util.concurrent.RejectedExecutionException ignored) {
            // 閉じたあと
        }
    }

    private void close() {
        if (closed) return;
        closed = true;
        out.execute(() -> {
            try {
                conn.send(Link.T_BYE);
            } catch (IOException ignored) {
                // 切れている
            }
            onClose.run();
        });
        out.shutdown();
    }

    private void receive() {
        try {
            while (!closed) {
                Link.Msg m = conn.read();
                if (m.type == Link.T_FRAME) {
                    BufferedImage img = ImageIO.read(new ByteArrayInputStream(m.data));
                    if (img != null) SwingUtilities.invokeLater(() -> screen.show(img));
                    send(() -> conn.send(Link.T_ACK));
                } else if (m.type == Link.T_INFO) {
                    String t = m.text();
                    SwingUtilities.invokeLater(() -> info.setText(t));
                    log.accept("[スマホ] " + t);
                } else if (m.type == Link.T_BYE) {
                    break;
                }
            }
        } catch (IOException e) {
            // 切れた
        }
        if (!closed) {
            log.accept("スマホとの接続が切れました");
            SwingUtilities.invokeLater(this::dispose);
        }
    }

    /** スマホの画面を描き、マウスとキーボードを受け取る */
    private final class Screen extends JPanel {
        private BufferedImage img;
        private final Rectangle shown = new Rectangle();
        private boolean sized;

        Screen() {
            setBackground(Color.BLACK);
            setFocusable(true);
            setFocusTraversalKeysEnabled(false); // Tab もスマホへ送る
            enableInputMethods(true);
            MouseAdapter m = new MouseAdapter() {
                @Override
                public void mousePressed(MouseEvent e) {
                    requestFocusInWindow();
                    if (pressedButton >= 0 || !inside(e)) return;
                    pressedButton = button(e);
                    pointer(Link.DOWN, e);
                }

                @Override
                public void mouseDragged(MouseEvent e) {
                    if (pressedButton == Link.LEFT) pointer(Link.MOVE, e);
                }

                @Override
                public void mouseReleased(MouseEvent e) {
                    if (pressedButton < 0 || button(e) != pressedButton) return;
                    pointer(Link.UP, e);
                    pressedButton = -1;
                }

                @Override
                public void mouseWheelMoved(MouseWheelEvent e) {
                    if (!inside(e)) return;
                    int n = e.getWheelRotation();
                    if (n == 0) return;
                    int x = nx(e.getX()), y = ny(e.getY());
                    send(() -> conn.wheel(x, y, n));
                }
            };
            addMouseListener(m);
            addMouseMotionListener(m);
            addMouseWheelListener(m);
            addKeyListener(new KeyAdapter() {
                @Override
                public void keyPressed(KeyEvent e) {
                    int code = special(e.getKeyCode());
                    int mods = mods(e);
                    if (code != 0) {
                        send(() -> conn.key(mods, code));
                        e.consume();
                    } else if ((mods & (Link.CTRL | Link.ALT | Link.META)) != 0) {
                        // Ctrl+C などは、文字のキーとして送る
                        int k = e.getKeyCode();
                        int ch = k >= KeyEvent.VK_A && k <= KeyEvent.VK_Z ? 'a' + (k - KeyEvent.VK_A)
                                : k >= KeyEvent.VK_0 && k <= KeyEvent.VK_9 ? '0' + (k - KeyEvent.VK_0) : 0;
                        if (ch != 0) {
                            send(() -> conn.key(mods, ch));
                            e.consume();
                        }
                    }
                }

                @Override
                public void keyTyped(KeyEvent e) {
                    char c = e.getKeyChar();
                    if (c == KeyEvent.CHAR_UNDEFINED || c < 0x20 || c == 0x7f) return;
                    if ((mods(e) & (Link.CTRL | Link.ALT | Link.META)) != 0) return;
                    String s = String.valueOf(c);
                    send(() -> conn.text(Link.T_TEXT, s));
                }
            });
        }

        void show(BufferedImage i) {
            img = i;
            if (!sized) {
                sized = true;
                fitWindow(i.getWidth(), i.getHeight());
            }
            repaint();
        }

        /** はじめの 1 枚で、窓をスマホの画面の形にする */
        private void fitWindow(int w, int h) {
            Dimension d = Toolkit.getDefaultToolkit().getScreenSize();
            int extraH = PhoneWindow.this.getHeight() - getHeight(), extraW = PhoneWindow.this.getWidth() - getWidth();
            double s = Math.min(d.height * 0.85 / h, d.width * 0.85 / w);
            PhoneWindow.this.setSize((int) (w * s) + extraW, (int) (h * s) + extraH);
        }

        @Override
        protected void paintComponent(Graphics g) {
            super.paintComponent(g);
            if (img == null) {
                g.setColor(Color.LIGHT_GRAY);
                g.drawString("スマホの画面を待っています…", 20, 30);
                return;
            }
            double s = Math.min(getWidth() / (double) img.getWidth(), getHeight() / (double) img.getHeight());
            int w = (int) Math.round(img.getWidth() * s), h = (int) Math.round(img.getHeight() * s);
            shown.setBounds((getWidth() - w) / 2, (getHeight() - h) / 2, w, h);
            Graphics2D g2 = (Graphics2D) g;
            g2.setRenderingHint(RenderingHints.KEY_INTERPOLATION, RenderingHints.VALUE_INTERPOLATION_BILINEAR);
            g2.drawImage(img, shown.x, shown.y, w, h, null);
        }

        private boolean inside(MouseEvent e) {
            return img != null && shown.contains(e.getPoint());
        }

        private int nx(int x) {
            return Link.norm(shown.width <= 0 ? 0 : (x - shown.x) / (float) shown.width);
        }

        private int ny(int y) {
            return Link.norm(shown.height <= 0 ? 0 : (y - shown.y) / (float) shown.height);
        }

        private void pointer(int action, MouseEvent e) {
            int b = pressedButton < 0 ? Link.LEFT : pressedButton;
            int x = nx(e.getX()), y = ny(e.getY());
            send(() -> conn.pointer(action, b, x, y));
        }
    }

    static int button(MouseEvent e) {
        if (SwingUtilities.isRightMouseButton(e)) return Link.RIGHT;
        if (SwingUtilities.isMiddleMouseButton(e)) return Link.MIDDLE;
        return Link.LEFT;
    }

    static int mods(KeyEvent e) {
        int m = 0;
        if (e.isShiftDown()) m |= Link.SHIFT;
        if (e.isControlDown()) m |= Link.CTRL;
        if (e.isAltDown()) m |= Link.ALT;
        if (e.isMetaDown()) m |= Link.META;
        return m;
    }

    /** 文字ではないキー (Enter・矢印など) の番号。文字のキーなら 0 */
    static int special(int vk) {
        if (vk >= KeyEvent.VK_F1 && vk <= KeyEvent.VK_F12) return Link.K_F1 + (vk - KeyEvent.VK_F1);
        switch (vk) {
            case KeyEvent.VK_ENTER: return Link.K_ENTER;
            case KeyEvent.VK_BACK_SPACE: return Link.K_BACKSPACE;
            case KeyEvent.VK_TAB: return Link.K_TAB;
            case KeyEvent.VK_ESCAPE: return Link.K_ESC;
            case KeyEvent.VK_LEFT: return Link.K_LEFT;
            case KeyEvent.VK_RIGHT: return Link.K_RIGHT;
            case KeyEvent.VK_UP: return Link.K_UP;
            case KeyEvent.VK_DOWN: return Link.K_DOWN;
            case KeyEvent.VK_DELETE: return Link.K_DELETE;
            case KeyEvent.VK_HOME: return Link.K_HOME;
            case KeyEvent.VK_END: return Link.K_END;
            case KeyEvent.VK_PAGE_UP: return Link.K_PGUP;
            case KeyEvent.VK_PAGE_DOWN: return Link.K_PGDN;
            default: return 0;
        }
    }
}
