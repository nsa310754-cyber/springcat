package site.springcat.bionicrunner.pc;

import javax.swing.BorderFactory;
import javax.swing.DefaultComboBoxModel;
import javax.swing.JButton;
import javax.swing.JComboBox;
import javax.swing.JLabel;
import javax.swing.JPanel;
import javax.swing.SwingUtilities;
import java.awt.BorderLayout;
import java.awt.FlowLayout;
import java.awt.GridBagConstraints;
import java.awt.GridBagLayout;
import java.awt.Insets;
import java.io.IOException;
import java.net.InetAddress;
import java.net.Socket;
import java.util.List;
import java.util.function.Consumer;

/**
 * 「スマホとつなぐ」のタブ。USB ケーブル + USB デバッグ (adb) か、Wi-Fi (スマホのテザリング・同じ Wi-Fi) で、
 * スマホの Bionic Runner とつなぐ。
 *   ・スマホで「スマホの画面をパソコンに出す」→ ここで「つなぐ」: スマホの画面の窓が開き、マウスとキーボードで操作できる
 *   ・スマホで「パソコンの画面をスマホに出す」→ ここで「つなぐ」: 確かめてから、スマホでこのパソコンを操作できる
 * adb は Google の配布元から取ってきて、SHA-256 で照合してから使う。USB のときはネットワークを使わない。
 * Wi-Fi のときは、スマホに出る接続コードを打ってもらい、鍵を交換して、中身をすべて暗号にする ({@link LinkCrypto})。
 * 接続コードは保存しない。インターネットには何も送らない (同じネットワークの中だけ)。
 */
final class PhonePanel extends JPanel {

    private final Consumer<String> log;
    private final JLabel adbState = new JLabel();
    private final JButton installAdb = new JButton("adb を入れる");
    private final JComboBox<Adb.Device> phones = new JComboBox<>();
    private final JButton refresh = new JButton("探し直す");
    private final JButton connect = new JButton("つなぐ");
    private final JLabel state = new JLabel(" ");
    private final JComboBox<String> wifiAddr = new JComboBox<>();
    private final JButton wifiFind = new JButton("探す");
    private final javax.swing.JPasswordField wifiCode = new javax.swing.JPasswordField(14);
    private final JButton wifiConnect = new JButton("Wi-Fi でつなぐ");
    private volatile boolean busy;

    PhonePanel(Consumer<String> log) {
        super(new BorderLayout(0, 8));
        this.log = log;
        setBorder(BorderFactory.createEmptyBorder(10, 10, 10, 10));
        JPanel f = new JPanel(new GridBagLayout());
        GridBagConstraints c = new GridBagConstraints();
        c.insets = new Insets(4, 4, 4, 4);
        c.anchor = GridBagConstraints.WEST;
        c.gridx = 0;
        c.gridy = 0;
        c.gridwidth = 3;
        c.fill = GridBagConstraints.HORIZONTAL;
        c.weightx = 1;
        f.add(new JLabel("<html><div style='width:560px'>USB ケーブルでスマホとつなぎ、スマホのアプリをこのパソコンの画面と"
                + "マウス・キーボードで使います (反対に、スマホからこのパソコンを操作することもできます)。<br><br>"
                + "① スマホで USB デバッグをオンにする (「設定」→「デバイス情報」の「ビルド番号」を 7 回押す →"
                + "「開発者向けオプション」→「USB デバッグ」)<br>"
                + "② スマホの Bionic Runner で「パソコンとつなぐ」を開き、どちらかのボタンを押す<br>"
                + "③ ここで「つなぐ」を押す (はじめてのときは、スマホに出る「USB デバッグを許可しますか?」で「許可」)<br><br>"
                + "スマホが見つからないときは、ケーブルを挿し直すか、スマホの「USB の設定」を「ファイル転送」にしてみてください。"
                + "</div></html>"), c);
        c.gridy = 1;
        c.gridwidth = 1;
        c.weightx = 0;
        f.add(new JLabel("adb"), c);
        c.gridx = 1;
        c.weightx = 1;
        f.add(adbState, c);
        c.gridx = 2;
        c.weightx = 0;
        f.add(installAdb, c);
        c.gridx = 0;
        c.gridy = 2;
        f.add(new JLabel("スマホ"), c);
        c.gridx = 1;
        c.weightx = 1;
        f.add(phones, c);
        c.gridx = 2;
        c.weightx = 0;
        f.add(refresh, c);
        c.gridx = 1;
        c.gridy = 3;
        c.fill = GridBagConstraints.NONE;
        JPanel row = new JPanel(new FlowLayout(FlowLayout.LEFT, 0, 0));
        row.add(connect);
        f.add(row, c);
        // Wi-Fi でつなぐ
        c.gridx = 0;
        c.gridy = 4;
        c.gridwidth = 3;
        c.fill = GridBagConstraints.HORIZONTAL;
        f.add(new JLabel("<html><div style='width:560px'><br><b>Wi-Fi でつなぐ (ケーブル無し)</b><br>"
                + "このパソコンを、スマホのテザリング (アクセスポイント) か、スマホと同じ Wi-Fi につなぎます。"
                + "スマホの「パソコンとつなぐ」で「Wi-Fi でもつなぐ」をオンにして、どちらかのボタンを押すと、"
                + "スマホに「接続コード」(10 文字) と場所が出ます。「探す」でスマホを選ぶか場所を打ち、コードを打って「Wi-Fi でつなぐ」。"
                + "中身はすべて暗号にして送ります。コードは 1 回ごと (間違えたときも) に変わります。</div></html>"), c);
        c.gridy = 5;
        c.gridwidth = 1;
        c.fill = GridBagConstraints.HORIZONTAL;
        f.add(new JLabel("スマホの場所"), c);
        c.gridx = 1;
        c.weightx = 1;
        wifiAddr.setEditable(true);
        f.add(wifiAddr, c);
        c.gridx = 2;
        c.weightx = 0;
        f.add(wifiFind, c);
        c.gridx = 0;
        c.gridy = 6;
        f.add(new JLabel("接続コード"), c);
        c.gridx = 1;
        c.fill = GridBagConstraints.NONE;
        JPanel crow = new JPanel(new FlowLayout(FlowLayout.LEFT, 6, 0));
        crow.add(wifiCode);
        crow.add(wifiConnect);
        f.add(crow, c);
        c.gridx = 0;
        c.gridy = 7;
        c.gridwidth = 3;
        c.fill = GridBagConstraints.HORIZONTAL;
        f.add(state, c);
        add(f, BorderLayout.NORTH);
        wifiFind.addActionListener(e -> findWifi());
        wifiConnect.addActionListener(e -> connectWifi());
        wifiCode.addActionListener(e -> connectWifi());

        installAdb.addActionListener(e -> Ui.progress(this, "adb (Google の Platform-Tools) を取ってきて照合しています",
                Adb::install, () -> {
                    log.accept("adb を入れました: " + Adb.find());
                    showAdb();
                    findPhones();
                }));
        refresh.addActionListener(e -> findPhones());
        connect.addActionListener(e -> connect());
        showAdb();
        findPhones();
    }

    private void showAdb() {
        String a = Adb.find();
        adbState.setText(a == null ? "入っていません (「adb を入れる」で、Google の配布元から約 8MB 取ってきます)" : a);
        installAdb.setText(a == null ? "adb を入れる" : "adb を入れ直す");
    }

    private void findPhones() {
        String adb = Adb.find();
        if (adb == null) {
            phones.setModel(new DefaultComboBoxModel<>());
            setState("先に「adb を入れる」を押してください");
            return;
        }
        refresh.setEnabled(false);
        new Thread(() -> {
            String msg;
            List<Adb.Device> l = null;
            try {
                l = Adb.devices(adb);
                msg = l.isEmpty() ? "スマホが見つかりません。USB デバッグをオンにして、USB ケーブルでつないでください" : " ";
            } catch (IOException e) {
                msg = "adb を動かせませんでした: " + e.getMessage();
            }
            final List<Adb.Device> got = l;
            final String m = msg;
            SwingUtilities.invokeLater(() -> {
                refresh.setEnabled(true);
                DefaultComboBoxModel<Adb.Device> model = new DefaultComboBoxModel<>();
                if (got != null) for (Adb.Device d : got) model.addElement(d);
                phones.setModel(model);
                setState(m);
            });
        }, "adb-devices").start();
    }

    private void setState(String s) {
        state.setText(s);
    }

    private void connect() {
        String adb = Adb.find();
        Adb.Device d = (Adb.Device) phones.getSelectedItem();
        if (adb == null || d == null) {
            findPhones();
            return;
        }
        if (!"device".equals(d.state)) {
            Ui.info(this, Adb.stateText(d.state));
            findPhones();
            return;
        }
        if (busy) return;
        busy = true;
        connect.setEnabled(false);
        setState("つないでいます…");
        new Thread(() -> {
            int port = -1;
            Socket s = null;
            try {
                port = Adb.forward(adb, d.serial);
                s = new Socket(InetAddress.getLoopbackAddress(), port);
                s.setTcpNoDelay(true);
                Link.Conn c = new Link.Conn(s.getInputStream(), s.getOutputStream());
                final Socket sock = s;
                final int p = port;
                session(c, () -> {
                    try {
                        sock.close();
                    } catch (IOException ignored) {
                        // 閉じるだけ
                    }
                    Adb.removeForward(adb, d.serial, p);
                }, connect);
            } catch (Exception e) {
                if (s != null) {
                    try {
                        s.close();
                    } catch (IOException ignored) {
                        // 閉じるだけ
                    }
                }
                if (port > 0) Adb.removeForward(adb, d.serial, port);
                busy = false;
                String msg = e.getMessage() == null ? e.toString() : e.getMessage();
                SwingUtilities.invokeLater(() -> {
                    connect.setEnabled(true);
                    setState(" ");
                    Ui.error(this, msg);
                });
            }
        }, "phone-connect").start();
    }

    /**
     * つながったあとのやりとり (USB と Wi-Fi で同じ)。closeTransport は接続を閉じるもの、button は終わったら戻すボタン。
     * 始められなければ例外 (呼んだ側が closeTransport を呼ぶ)
     */
    private void session(Link.Conn c, Runnable closeTransport, JButton button) throws Exception {
        Object[] hello;
        try {
            hello = c.helloAsPc();
        } catch (java.io.EOFException e) {
            throw new IOException("スマホが待っていません。スマホの Bionic Runner で「パソコンとつなぐ」を開き、"
                    + "「スマホの画面をパソコンに出す」か「パソコンの画面をスマホに出す」を押してから、もう一度「つなぐ」を押してください");
        }
        int mode = (Integer) hello[0];
        String name = (String) hello[1];
        Runnable end = () -> {
            closeTransport.run();
            busy = false;
            SwingUtilities.invokeLater(() -> {
                button.setEnabled(true);
                setState("切りました");
            });
            log.accept("スマホ (" + name + ") との接続を切りました");
        };
        if (mode == Link.MODE_PHONE_SCREEN) {
            log.accept("スマホ (" + name + ") の画面を出します");
            SwingUtilities.invokeLater(() -> {
                setState("つながっています: " + name + " (スマホの画面の窓を閉じると切れます)");
                new PhoneWindow(name, c, log, end).setVisible(true);
            });
        } else if (mode == Link.MODE_PC_SCREEN) {
            final boolean[] ok = {false};
            SwingUtilities.invokeAndWait(() -> ok[0] = Ui.confirm(this, "スマホ (" + name + ") から、このパソコンを"
                    + "操作できるようにします。\nスマホにこのパソコンの画面が出て、マウスとキーボードを動かせます。"
                    + "\n(管理者の確認の画面など、Windows が守っている画面は操作できません)\nよいですか?"));
            if (!ok[0]) {
                c.send(Link.T_BYE);
                end.run();
                return;
            }
            PcControl pc = new PcControl(c, log, end);
            log.accept("スマホ (" + name + ") から操作できるようにしました");
            SwingUtilities.invokeLater(() -> setState("スマホ (" + name + ") から操作されています。"
                    + "右上の「切る」か、スマホの「切る」で終わります"));
            pc.start(name);
        } else {
            throw new IOException("スマホの Bionic Runner と版が合いません");
        }
    }

    // ------------------------------------------------------------------ Wi-Fi

    /** 同じネットワークのスマホを探す (UDP で「BRLK?」を送ると、待っている Bionic Runner が「BRLK!」+ 向き + 名前で答える) */
    private void findWifi() {
        wifiFind.setEnabled(false);
        setState("探しています…");
        new Thread(() -> {
            java.util.LinkedHashMap<String, String> found = new java.util.LinkedHashMap<>();
            try (java.net.DatagramSocket ds = new java.net.DatagramSocket()) {
                ds.setBroadcast(true);
                ds.setSoTimeout(400);
                byte[] q = {'B', 'R', 'L', 'K', '?'};
                java.util.List<InetAddress> targets = new java.util.ArrayList<>();
                targets.add(InetAddress.getByName("255.255.255.255"));
                for (java.net.NetworkInterface ni : java.util.Collections.list(java.net.NetworkInterface.getNetworkInterfaces())) {
                    if (!ni.isUp() || ni.isLoopback()) continue;
                    for (java.net.InterfaceAddress ia : ni.getInterfaceAddresses()) {
                        if (ia.getBroadcast() != null) targets.add(ia.getBroadcast());
                    }
                }
                long end = System.currentTimeMillis() + 2500;
                int round = 0;
                byte[] buf = new byte[512];
                while (System.currentTimeMillis() < end) {
                    if (round++ < 3) {
                        for (InetAddress t : targets) {
                            try {
                                ds.send(new java.net.DatagramPacket(q, q.length, t, LinkCrypto.UDP_PORT));
                            } catch (IOException ignored) {
                                // 送れない場所は飛ばす
                            }
                        }
                    }
                    java.net.DatagramPacket p = new java.net.DatagramPacket(buf, buf.length);
                    try {
                        ds.receive(p);
                    } catch (java.net.SocketTimeoutException e) {
                        continue;
                    }
                    if (p.getLength() < 6 || buf[0] != 'B' || buf[1] != 'R' || buf[2] != 'L' || buf[3] != 'K' || buf[4] != '!') continue;
                    if (!LinkCrypto.privateAddress(p.getAddress())) continue;
                    int mode = buf[5] & 255;
                    String name = new String(buf, 6, p.getLength() - 6, java.nio.charset.StandardCharsets.UTF_8);
                    String how = mode == Link.MODE_PHONE_SCREEN ? "スマホの画面を出す" : mode == Link.MODE_PC_SCREEN ? "このパソコンを操作する" : "?";
                    found.put(p.getAddress().getHostAddress(), name + " (" + how + ")");
                }
            } catch (IOException e) {
                final String m = e.getMessage();
                SwingUtilities.invokeLater(() -> setState("探せませんでした: " + m + " (スマホに出ている場所を打ってください)"));
            }
            SwingUtilities.invokeLater(() -> {
                wifiFind.setEnabled(true);
                DefaultComboBoxModel<String> model = new DefaultComboBoxModel<>();
                for (java.util.Map.Entry<String, String> e : found.entrySet()) model.addElement(e.getKey() + "  " + e.getValue());
                wifiAddr.setModel(model);
                setState(found.isEmpty() ? "見つかりません。スマホで「Wi-Fi でもつなぐ」をオンにしてボタンを押したか、同じネットワークか確かめてください"
                        + " (見つからなくても、スマホに出ている場所を打てばつながることがあります)"
                        : found.size() + " 台見つかりました。接続コードを打って「Wi-Fi でつなぐ」を押してください");
            });
        }, "wifi-find").start();
    }

    private void connectWifi() {
        Object sel = wifiAddr.getEditor().getItem();
        String addr = sel == null ? "" : sel.toString().trim();
        int sp = addr.indexOf(' ');
        if (sp > 0) addr = addr.substring(0, sp);
        // 「(テザリング)」などの説明が付いていれば外す
        int paren = addr.indexOf('(');
        if (paren > 0) addr = addr.substring(0, paren).trim();
        char[] cc = wifiCode.getPassword();
        String code = LinkCrypto.normalize(new String(cc));
        java.util.Arrays.fill(cc, '\0');
        if (addr.isEmpty()) {
            Ui.info(this, "スマホの場所 (スマホの画面に出ている 192.168.… など) を打つか、「探す」で選んでください");
            return;
        }
        if (code.length() != 10) {
            Ui.info(this, "接続コードは 10 文字です (スマホの画面に出ている ABCDE-FGHJK の形のもの)");
            return;
        }
        if (busy) return;
        busy = true;
        wifiConnect.setEnabled(false);
        setState("つないでいます…");
        final String host = addr;
        new Thread(() -> {
            Socket s = null;
            try {
                InetAddress ia = InetAddress.getByName(host);
                if (!LinkCrypto.privateAddress(ia)) {
                    throw new IOException("家庭・テザリングのネットワークの中の場所 (192.168.…・10.… など) を打ってください");
                }
                s = new Socket();
                s.connect(new java.net.InetSocketAddress(ia, LinkCrypto.TCP_PORT), 8000);
                s.setTcpNoDelay(true);
                s.setSoTimeout(30000);
                LinkCrypto.Channel ch = LinkCrypto.pc(s.getInputStream(), s.getOutputStream(), code);
                s.setSoTimeout(0);
                Link.Conn c = new Link.Conn(ch.in, ch.out);
                final Socket sock = s;
                SwingUtilities.invokeLater(() -> wifiCode.setText(""));
                session(c, () -> {
                    try {
                        sock.close();
                    } catch (IOException ignored) {
                        // 閉じるだけ
                    }
                }, wifiConnect);
            } catch (Exception e) {
                if (s != null) {
                    try {
                        s.close();
                    } catch (IOException ignored) {
                        // 閉じるだけ
                    }
                }
                busy = false;
                String msg = e instanceof java.net.ConnectException || e instanceof java.net.SocketTimeoutException
                        ? "スマホにつながりません。スマホで「Wi-Fi でもつなぐ」をオンにしてボタンを押したか、場所と、同じネットワークかを確かめてください"
                        : e.getMessage() == null ? e.toString() : e.getMessage();
                SwingUtilities.invokeLater(() -> {
                    wifiConnect.setEnabled(true);
                    wifiCode.setText("");
                    setState(" ");
                    Ui.error(this, msg);
                });
            }
        }, "wifi-connect").start();
    }
}
