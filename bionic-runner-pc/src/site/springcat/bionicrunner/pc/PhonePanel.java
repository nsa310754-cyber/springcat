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
 * 「スマホとつなぐ」のタブ。USB ケーブル + USB デバッグ (adb) で、スマホの Bionic Runner とつなぐ。
 *   ・スマホで「スマホの画面をパソコンに出す」→ ここで「つなぐ」: スマホの画面の窓が開き、マウスとキーボードで操作できる
 *   ・スマホで「パソコンの画面をスマホに出す」→ ここで「つなぐ」: 確かめてから、スマホでこのパソコンを操作できる
 * adb は Google の配布元から取ってきて、SHA-256 で照合してから使う。ネットワークは使わない (USB だけ)。
 */
final class PhonePanel extends JPanel {

    private final Consumer<String> log;
    private final JLabel adbState = new JLabel();
    private final JButton installAdb = new JButton("adb を入れる");
    private final JComboBox<Adb.Device> phones = new JComboBox<>();
    private final JButton refresh = new JButton("探し直す");
    private final JButton connect = new JButton("つなぐ");
    private final JLabel state = new JLabel(" ");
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
        c.gridx = 0;
        c.gridy = 4;
        c.gridwidth = 3;
        c.fill = GridBagConstraints.HORIZONTAL;
        f.add(state, c);
        add(f, BorderLayout.NORTH);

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
                Object[] hello;
                try {
                    hello = c.helloAsPc();
                } catch (java.io.EOFException e) {
                    throw new IOException("スマホが待っていません。スマホの Bionic Runner で「パソコンとつなぐ」を開き、"
                            + "「スマホの画面をパソコンに出す」か「パソコンの画面をスマホに出す」を押してから、もう一度「つなぐ」を押してください");
                }
                int mode = (Integer) hello[0];
                String name = (String) hello[1];
                final Socket sock = s;
                final int p = port;
                Runnable end = () -> {
                    try {
                        sock.close();
                    } catch (IOException ignored) {
                        // 閉じるだけ
                    }
                    Adb.removeForward(adb, d.serial, p);
                    busy = false;
                    SwingUtilities.invokeLater(() -> {
                        connect.setEnabled(true);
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
}
