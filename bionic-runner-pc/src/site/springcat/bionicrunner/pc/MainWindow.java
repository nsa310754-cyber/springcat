package site.springcat.bionicrunner.pc;

import javax.swing.BorderFactory;
import javax.swing.DefaultListModel;
import javax.swing.JButton;
import javax.swing.JFileChooser;
import javax.swing.JFrame;
import javax.swing.JLabel;
import javax.swing.JList;
import javax.swing.JPanel;
import javax.swing.JScrollPane;
import javax.swing.JSplitPane;
import javax.swing.JTabbedPane;
import javax.swing.JTextArea;
import javax.swing.ListSelectionModel;
import javax.swing.SwingUtilities;
import javax.swing.UIManager;
import java.awt.BorderLayout;
import java.awt.Dimension;
import java.awt.FlowLayout;
import java.awt.GridLayout;
import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.util.Comparator;
import java.util.stream.Stream;

/** はじめの窓。上に QEMU の状態、左に仮想マシンの一覧、右にその仮想マシンの操作、下に記録 */
final class MainWindow extends JFrame {

    static final String VERSION = "1.2.0";

    private final JLabel qemuState = new JLabel();
    private final JButton qemuInstall = new JButton("QEMU を入れる");
    private final DefaultListModel<Vm> model = new DefaultListModel<>();
    private final JList<Vm> list = new JList<>(model);
    private final JTextArea detail = new JTextArea();
    private final JTextArea log = new JTextArea();
    private final JButton start = new JButton("起動");
    private final JButton power = new JButton("電源ボタン");
    private final JButton kill = new JButton("強制終了");
    private final JButton iso = new JButton("ISO を替える…");
    private final JButton eject = new JButton("ISO を外す");
    private final JButton net = new JButton("ネットワークを切り替え");
    private final JButton delete = new JButton("削除…");
    private final JButton winHelp = new JButton("Windows 11 の入れ方");

    MainWindow() {
        super("Bionic Runner PC " + VERSION);
        setDefaultCloseOperation(EXIT_ON_CLOSE);

        JPanel top = new JPanel(new BorderLayout(8, 0));
        top.setBorder(BorderFactory.createEmptyBorder(8, 8, 8, 8));
        top.add(qemuState, BorderLayout.CENTER);
        top.add(qemuInstall, BorderLayout.EAST);
        qemuInstall.addActionListener(e -> installQemu());

        list.setSelectionMode(ListSelectionModel.SINGLE_SELECTION);
        list.addListSelectionListener(e -> showSelected());
        JButton add = new JButton("新しい仮想マシン…");
        add.addActionListener(e -> new NewVmDialog(this, vm -> {
            reload(vm.name);
            log("作りました: " + vm.name);
        }).setVisible(true));
        JPanel left = new JPanel(new BorderLayout(0, 6));
        left.add(new JScrollPane(list), BorderLayout.CENTER);
        left.add(add, BorderLayout.SOUTH);
        left.setPreferredSize(new Dimension(230, 300));

        detail.setEditable(false);
        detail.setLineWrap(true);
        JPanel buttons = new JPanel(new GridLayout(0, 2, 6, 6));
        for (JButton b : new JButton[]{start, power, kill, iso, eject, net, winHelp, delete}) buttons.add(b);
        JPanel right = new JPanel(new BorderLayout(0, 8));
        right.add(new JScrollPane(detail), BorderLayout.CENTER);
        right.add(buttons, BorderLayout.SOUTH);

        start.addActionListener(e -> startVm());
        power.addActionListener(e -> powerVm());
        kill.addActionListener(e -> killVm());
        iso.addActionListener(e -> changeIso());
        eject.addActionListener(e -> edit(v -> v.iso = null));
        net.addActionListener(e -> edit(v -> v.network = !v.network));
        delete.addActionListener(e -> deleteVm());
        winHelp.addActionListener(e -> Ui.info(this, WINDOWS_HELP));

        JSplitPane split = new JSplitPane(JSplitPane.HORIZONTAL_SPLIT, left, right);
        split.setResizeWeight(0.3);
        log.setEditable(false);
        log.setRows(8);
        JScrollPane logPane = new JScrollPane(log);
        logPane.setBorder(BorderFactory.createTitledBorder("記録"));

        JPanel vmTab = new JPanel(new BorderLayout(0, 6));
        vmTab.setBorder(BorderFactory.createEmptyBorder(6, 6, 6, 6));
        vmTab.add(split, BorderLayout.CENTER);
        vmTab.add(logPane, BorderLayout.SOUTH);

        JTabbedPane tabs = new JTabbedPane();
        tabs.addTab("仮想マシン", vmTab);
        tabs.addTab("Mac のコマンド", new MacPanel(this::log));
        tabs.addTab("スマホとつなぐ", new PhonePanel(this::log));

        getContentPane().add(top, BorderLayout.NORTH);
        getContentPane().add(tabs, BorderLayout.CENTER);
        setSize(900, 640);
        setLocationRelativeTo(null);
        refreshQemu();
        reload(null);
    }

    void log(String s) {
        SwingUtilities.invokeLater(() -> {
            log.append(s + "\n");
            // 長くなりすぎないよう、古い方を消す
            if (log.getDocument().getLength() > 200000) log.replaceRange("", 0, 50000);
            log.setCaretPosition(log.getDocument().getLength());
        });
    }

    private void refreshQemu() {
        File d = Qemu.dir();
        if (d == null) {
            qemuState.setText("QEMU が入っていません。仮想マシンを動かすには QEMU が要ります (約 200MB)。");
            qemuInstall.setVisible(Paths.windows());
        } else {
            qemuState.setText("QEMU: " + d.getAbsolutePath());
            qemuInstall.setVisible(false);
            new Thread(() -> {
                String v = Qemu.version();
                SwingUtilities.invokeLater(() -> qemuState.setText("QEMU: " + d.getAbsolutePath() + "  (" + v + ")"));
            }).start();
        }
    }

    private void installQemu() {
        if (!Ui.confirm(this, "QEMU の Windows 用のインストーラ (" + Catalog.QEMU.name + "、約 190MB) を、"
                + "QEMU の公式サイトが案内している配布元 (qemu.weilnetz.de) から取ってきて、SHA-256 で照合してから入れます。\n"
                + "入れる場所: " + Paths.ownQemu() + "\n管理者の確認 (UAC) が出たら「はい」を押してください。")) return;
        Ui.progress(this, "QEMU を入れています", Qemu::install, () -> {
            refreshQemu();
            log("QEMU を入れました");
        });
    }

    private void reload(String select) {
        String keep = select != null ? select : (list.getSelectedValue() == null ? null : list.getSelectedValue().name);
        model.clear();
        for (Vm v : Vm.all()) model.addElement(v);
        if (keep != null) {
            for (int i = 0; i < model.size(); i++) if (model.get(i).name.equals(keep)) list.setSelectedIndex(i);
        }
        if (list.getSelectedIndex() < 0 && !model.isEmpty()) list.setSelectedIndex(0);
        showSelected();
    }

    private void showSelected() {
        Vm v = list.getSelectedValue();
        boolean has = v != null;
        VmProcess p = has ? VmProcess.get(v.name) : null;
        boolean running = p != null;
        start.setEnabled(has && !running);
        power.setEnabled(running);
        kill.setEnabled(running);
        iso.setEnabled(has && !running);
        eject.setEnabled(has && !running && v.iso != null);
        net.setEnabled(has && !running);
        delete.setEnabled(has && !running);
        winHelp.setVisible(has && v.kind != Vm.Kind.LINUX);
        if (!has) {
            detail.setText("仮想マシンがありません。左下の「新しい仮想マシン…」から作れます。\n\n"
                    + "・Windows 11 (ARM64 版) — この PC と違う CPU の Windows\n"
                    + "・Windows (x64 版)\n"
                    + "・Linux など — x86_64・x86・ARM64・RISC-V・PowerPC・IBM Z");
            return;
        }
        long diskBytes = v.disk().length();
        detail.setText(v.name + (running ? "  (動いています)" : "") + "\n\n"
                + "種類: " + v.kind + "\nCPU: " + v.arch
                + (v.arch.sameAsHost() ? " — この PC と同じ CPU (速い)" : " — QEMU が CPU を真似る (遅い)")
                + "\nメモリ: " + v.memoryMb + " MB\nCPU の数: " + v.cpus
                + "\nディスク: " + v.diskGb + " GB (今使っているのは " + Ui.mb(diskBytes) + ")"
                + "\nISO: " + (v.iso == null ? "なし" : v.iso)
                + (v.virtio ? "\nドライバ: virtio-win" : "")
                + "\nネットワーク: " + (v.network ? "あり (中からインターネットへ出られる)" : "なし")
                + "\n場所: " + v.dir());
    }

    private void startVm() {
        Vm v = list.getSelectedValue();
        if (v == null) return;
        if (!Qemu.found()) {
            Ui.error(this, "QEMU が入っていません。上の「QEMU を入れる」を押してください");
            return;
        }
        if (v.iso != null && !new File(v.iso).isFile()) {
            Ui.error(this, "ISO が見つかりません: " + v.iso + "\n「ISO を替える」か「ISO を外す」を押してください");
            return;
        }
        try {
            VmProcess.start(v, s -> log("[" + v.name + "] " + s), code -> {
                log("[" + v.name + "] 終わりました (" + code + ")");
                SwingUtilities.invokeLater(this::showSelected);
            });
            log("[" + v.name + "] 起動しました。画面は QEMU の窓に出ます");
        } catch (IOException e) {
            Ui.error(this, e.getMessage());
        }
        showSelected();
    }

    private void powerVm() {
        Vm v = list.getSelectedValue();
        VmProcess p = v == null ? null : VmProcess.get(v.name);
        if (p == null) return;
        try {
            p.powerButton();
            log("[" + v.name + "] 電源ボタンを押しました");
        } catch (IOException e) {
            Ui.error(this, "電源ボタンを送れませんでした: " + e.getMessage());
        }
    }

    private void killVm() {
        Vm v = list.getSelectedValue();
        VmProcess p = v == null ? null : VmProcess.get(v.name);
        if (p == null) return;
        if (!Ui.confirm(this, v.name + " をすぐに止めます。保存していないものは消えます。")) return;
        p.kill();
    }

    private interface Change {
        void apply(Vm v);
    }

    private void edit(Change c) {
        Vm v = list.getSelectedValue();
        if (v == null) return;
        c.apply(v);
        try {
            v.save();
        } catch (IOException e) {
            Ui.error(this, e.getMessage());
        }
        reload(v.name);
    }

    private void changeIso() {
        JFileChooser ch = new JFileChooser();
        if (ch.showOpenDialog(this) != JFileChooser.APPROVE_OPTION) return;
        String path = ch.getSelectedFile().getAbsolutePath();
        edit(v -> v.iso = path);
    }

    private void deleteVm() {
        Vm v = list.getSelectedValue();
        if (v == null) return;
        if (!Ui.confirm(this, v.name + " を消します。中のディスク (" + Ui.mb(v.disk().length()) + ") も消えて、元に戻せません。\n"
                + "取ってきた ISO は消しません。")) return;
        File d = v.dir();
        try (Stream<java.nio.file.Path> s = Files.walk(d.toPath())) {
            // このアプリの vms の中だけを消す
            if (!d.getCanonicalPath().startsWith(Paths.vms().getCanonicalPath() + File.separator)) {
                throw new IOException("消す場所がおかしいので、やめました");
            }
            for (java.nio.file.Path q : (Iterable<java.nio.file.Path>) s.sorted(Comparator.reverseOrder())::iterator) {
                Files.delete(q);
            }
        } catch (IOException e) {
            Ui.error(this, "消せませんでした: " + e.getMessage());
        }
        reload(null);
    }

    static final String WINDOWS_HELP = "Windows 11 を入れる手順\n\n"
            + "1. Microsoft の公式サイトから ISO を取ってくる\n"
            + "   ・ARM64 版: https://www.microsoft.com/software-download/windows11arm64\n"
            + "   ・x64 版: https://www.microsoft.com/software-download/windows11\n"
            + "2. 仮想マシンを作るときにその ISO を選び、「起動」を押す。\n"
            + "   「Press any key to boot from CD」と出たら、QEMU の窓をクリックしてから何かキーを押す。\n"
            + "3. この仮想マシンには TPM (セキュリティの部品) が無いので、そのままだと\n"
            + "   「この PC では Windows 11 を実行できません」と出る。最初の画面 (言語を選ぶところ) で\n"
            + "   Shift + F10 を押してコマンドプロンプトを開き、次の 3 行を打ってから窓を閉じて進める:\n\n"
            + "   reg add HKLM\\SYSTEM\\Setup\\LabConfig /v BypassTPMCheck /t REG_DWORD /d 1 /f\n"
            + "   reg add HKLM\\SYSTEM\\Setup\\LabConfig /v BypassSecureBootCheck /t REG_DWORD /d 1 /f\n"
            + "   reg add HKLM\\SYSTEM\\Setup\\LabConfig /v BypassRAMCheck /t REG_DWORD /d 1 /f\n\n"
            + "4. ネットワークなしで入れるとき: 「ネットワークに接続しましょう」で止まったら、Shift + F10 で\n"
            + "   OOBE\\BYPASSNRO と打つ (再起動のあと「インターネットに接続していません」を選べる)。\n"
            + "5. 入れ終わったら「ISO を外す」を押す。\n\n"
            + "ARM64 版は、この PC と CPU が違うので、QEMU が CPU を真似ます。とても遅く、インストールに何時間もかかります。\n"
            + "ネットワークや画面のドライバ (virtio-win) を使うときは、作るときに「Windows 用のドライバ」をオンにしてください。";

    public static void main(String[] args) {
        try {
            UIManager.setLookAndFeel(UIManager.getSystemLookAndFeelClassName());
        } catch (Exception ignored) {
        }
        SwingUtilities.invokeLater(() -> new MainWindow().setVisible(true));
    }
}
