package site.springcat.bionicrunner.pc;

import javax.swing.BorderFactory;
import javax.swing.ButtonGroup;
import javax.swing.JButton;
import javax.swing.JCheckBox;
import javax.swing.JComboBox;
import javax.swing.JDialog;
import javax.swing.JFileChooser;
import javax.swing.JFrame;
import javax.swing.JLabel;
import javax.swing.JPanel;
import javax.swing.JRadioButton;
import javax.swing.JSpinner;
import javax.swing.JTextField;
import javax.swing.SpinnerNumberModel;
import javax.swing.filechooser.FileNameExtensionFilter;
import java.awt.BorderLayout;
import java.awt.FlowLayout;
import java.awt.GridBagConstraints;
import java.awt.GridBagLayout;
import java.awt.Insets;
import java.io.File;

/** 新しい仮想マシンを作る窓。作ったら onCreated に渡す */
final class NewVmDialog extends JDialog {

    interface Created {
        void created(Vm vm);
    }

    private final JTextField name = new JTextField(20);
    private final JComboBox<Vm.Kind> kind = new JComboBox<>(Vm.Kind.values());
    private final JComboBox<Arch> arch = new JComboBox<>(Arch.values());
    private final JRadioButton useCatalog = new JRadioButton("公式の配布を取ってくる:");
    private final JRadioButton useFile = new JRadioButton("自分の ISO を選ぶ:");
    private final JRadioButton noIso = new JRadioButton("ISO なし (あとで選ぶ)");
    private final JComboBox<Catalog.LinuxIso> catalog = new JComboBox<>();
    private final JTextField isoPath = new JTextField(26);
    private final JButton browse = new JButton("選ぶ…");
    private final JSpinner memory = new JSpinner(new SpinnerNumberModel(2048, 256, 65536, 256));
    private final JSpinner cpus = new JSpinner(new SpinnerNumberModel(2, 1, 64, 1));
    private final JSpinner disk = new JSpinner(new SpinnerNumberModel(32, 1, 2048, 1));
    private final JCheckBox network = new JCheckBox("ネットワークを付ける (中からインターネットへ出られるようになる)");
    private final JCheckBox virtio = new JCheckBox("Windows 用のドライバ (virtio-win、840MB) をつなぐ");
    private final JLabel note = new JLabel();
    private final Created onCreated;

    NewVmDialog(JFrame owner, Created onCreated) {
        super(owner, "新しい仮想マシン", true);
        this.onCreated = onCreated;
        ButtonGroup g = new ButtonGroup();
        g.add(useCatalog);
        g.add(useFile);
        g.add(noIso);

        JPanel f = new JPanel(new GridBagLayout());
        f.setBorder(BorderFactory.createEmptyBorder(12, 12, 12, 12));
        GridBagConstraints c = new GridBagConstraints();
        c.insets = new Insets(4, 4, 4, 4);
        c.anchor = GridBagConstraints.WEST;
        c.fill = GridBagConstraints.HORIZONTAL;
        int y = 0;
        row(f, c, y++, "名前", name);
        row(f, c, y++, "種類", kind);
        row(f, c, y++, "CPU", arch);
        c.gridx = 0;
        c.gridy = y++;
        f.add(new JLabel("インストールに使う ISO"), c);
        JPanel a = new JPanel(new FlowLayout(FlowLayout.LEFT, 0, 0));
        a.add(useCatalog);
        a.add(catalog);
        c.gridx = 1;
        f.add(a, c);
        JPanel b = new JPanel(new FlowLayout(FlowLayout.LEFT, 0, 0));
        b.add(useFile);
        b.add(isoPath);
        b.add(browse);
        c.gridx = 1;
        c.gridy = y++;
        f.add(b, c);
        c.gridy = y++;
        f.add(noIso, c);
        row(f, c, y++, "メモリ (MB)", memory);
        row(f, c, y++, "CPU の数", cpus);
        row(f, c, y++, "ディスク (GB、使った分だけ増える)", disk);
        c.gridx = 1;
        c.gridy = y++;
        f.add(network, c);
        c.gridy = y++;
        f.add(virtio, c);
        c.gridx = 0;
        c.gridy = y;
        c.gridwidth = 2;
        f.add(note, c);

        JButton ok = new JButton("作る");
        JButton cancel = new JButton("やめる");
        JPanel bp = new JPanel(new FlowLayout(FlowLayout.RIGHT));
        bp.add(cancel);
        bp.add(ok);
        getContentPane().add(f, BorderLayout.CENTER);
        getContentPane().add(bp, BorderLayout.SOUTH);

        kind.addActionListener(e -> kindChanged());
        arch.addActionListener(e -> archChanged());
        browse.addActionListener(e -> browse());
        cancel.addActionListener(e -> dispose());
        ok.addActionListener(e -> create());
        name.setText(freeName("Linux"));
        kindChanged();
        pack();
        setLocationRelativeTo(owner);
    }

    private static void row(JPanel f, GridBagConstraints c, int y, String label, java.awt.Component comp) {
        c.gridx = 0;
        c.gridy = y;
        c.gridwidth = 1;
        f.add(new JLabel(label), c);
        c.gridx = 1;
        f.add(comp, c);
    }

    private static String freeName(String base) {
        String n = base;
        for (int i = 2; new File(Paths.vms(), n).exists(); i++) n = base + " " + i;
        return n;
    }

    private void kindChanged() {
        Vm.Kind k = (Vm.Kind) kind.getSelectedItem();
        boolean win = k != Vm.Kind.LINUX;
        arch.setEnabled(!win);
        virtio.setVisible(win);
        String oldName = name.getText();
        boolean auto = oldName.isEmpty() || oldName.startsWith("Linux") || oldName.startsWith("Windows");
        if (k == Vm.Kind.WINDOWS_ARM64) {
            arch.setSelectedItem(Arch.AARCH64);
            memory.setValue(4096);
            cpus.setValue(4);
            disk.setValue(64);
            if (auto) name.setText(freeName("Windows ARM64"));
            note.setText("<html>Windows の ISO は Microsoft の公式サイトから自分で取ってきてください (ARM64 版:"
                    + " microsoft.com/software-download/windows11arm64)。<br>この PC とは CPU が違うので、QEMU が CPU を真似ます。"
                    + "とても遅く、インストールに何時間もかかります。</html>");
        } else if (k == Vm.Kind.WINDOWS_X64) {
            arch.setSelectedItem(Arch.X86_64);
            memory.setValue(4096);
            cpus.setValue(4);
            disk.setValue(64);
            if (auto) name.setText(freeName("Windows x64"));
            note.setText("<html>Windows の ISO は Microsoft の公式サイトから自分で取ってきてください"
                    + " (microsoft.com/software-download/windows11)。<br>Windows の機能「Windows ハイパーバイザー プラットフォーム」を"
                    + "オンにしておくと速く動きます (無ければ CPU を真似るので遅い)。</html>");
        } else {
            memory.setValue(2048);
            cpus.setValue(2);
            disk.setValue(32);
            if (auto) name.setText(freeName("Linux"));
            note.setText("<html>公式の Alpine Linux は、取ってきたあと SHA-256 で照合します。"
                    + "ログインは root (パスワードなし)。setup-alpine でディスクに入れられます。</html>");
        }
        archChanged();
        pack();
    }

    private void archChanged() {
        Vm.Kind k = (Vm.Kind) kind.getSelectedItem();
        Arch a = (Arch) arch.getSelectedItem();
        catalog.removeAllItems();
        if (k == Vm.Kind.LINUX) {
            for (Catalog.LinuxIso i : Catalog.LINUX) if (i.arch == a) catalog.addItem(i);
        }
        boolean hasCatalog = catalog.getItemCount() > 0;
        useCatalog.setEnabled(hasCatalog);
        catalog.setEnabled(hasCatalog);
        if (hasCatalog) useCatalog.setSelected(true);
        else useFile.setSelected(true);
    }

    private void browse() {
        JFileChooser ch = new JFileChooser();
        ch.setFileFilter(new FileNameExtensionFilter("ディスクの形のファイル (*.iso, *.img)", "iso", "img"));
        if (ch.showOpenDialog(this) == JFileChooser.APPROVE_OPTION) {
            isoPath.setText(ch.getSelectedFile().getAbsolutePath());
            useFile.setSelected(true);
        }
    }

    private void create() {
        String n = name.getText();
        if (!Vm.validName(n)) {
            Ui.error(this, "名前には、文字・数字・空白・「_」「.」「-」だけを使ってください (40 文字まで)");
            return;
        }
        if (new File(Paths.vms(), n).exists()) {
            Ui.error(this, "同じ名前の仮想マシンがあります");
            return;
        }
        Vm v = new Vm(n);
        v.kind = (Vm.Kind) kind.getSelectedItem();
        v.arch = (Arch) arch.getSelectedItem();
        v.memoryMb = (Integer) memory.getValue();
        v.cpus = (Integer) cpus.getValue();
        v.diskGb = (Integer) disk.getValue();
        v.network = network.isSelected();
        v.virtio = v.kind != Vm.Kind.LINUX && virtio.isSelected();
        Catalog.LinuxIso fromCatalog = null;
        if (useFile.isSelected()) {
            File iso = new File(isoPath.getText().trim());
            if (!iso.isFile()) {
                Ui.error(this, "ISO のファイルが見つかりません");
                return;
            }
            v.iso = iso.getAbsolutePath();
        } else if (useCatalog.isSelected() && catalog.getSelectedItem() != null) {
            fromCatalog = (Catalog.LinuxIso) catalog.getSelectedItem();
            v.iso = new File(Paths.downloads(), fromCatalog.item.file).getAbsolutePath();
        }
        final Catalog.LinuxIso get = fromCatalog;
        Ui.progress(this, "準備しています", p -> {
            if (get != null) Fetch.get(get.item, Paths.downloads(), p);
            if (v.virtio) Fetch.get(Catalog.VIRTIO_WIN, Paths.downloads(), p);
            v.save();
            v.prepare();
        }, () -> {
            dispose();
            onCreated.created(v);
        });
    }
}
