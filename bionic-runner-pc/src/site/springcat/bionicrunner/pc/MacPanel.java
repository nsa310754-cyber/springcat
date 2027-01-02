package site.springcat.bionicrunner.pc;

import javax.swing.BorderFactory;
import javax.swing.JButton;
import javax.swing.JFileChooser;
import javax.swing.JLabel;
import javax.swing.JPanel;
import javax.swing.JScrollPane;
import javax.swing.JTextArea;
import javax.swing.JTextField;
import javax.swing.SwingUtilities;
import java.awt.BorderLayout;
import java.awt.Font;
import java.awt.GridBagConstraints;
import java.awt.GridBagLayout;
import java.awt.Insets;
import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.function.Consumer;

/**
 * 「Mac のコマンド」のタブ。Mac (Apple シリコン) のコマンドのプログラムを選んで、引数を付けて動かす。
 * 出力は下の欄に出て、入力は下の 1 行の欄から送る。打った文字は仮想マシンに送るだけで、保存も記録もしない
 */
final class MacPanel extends JPanel {

    private final Consumer<String> log;
    private final JTextField program = new JTextField(34);
    private final JTextField args = new JTextField(34);
    private final JTextField work = new JTextField(34);
    private final JTextArea screen = new JTextArea();
    private final JTextField input = new JTextField();
    private final JButton run = new JButton("動かす");
    private final JButton send = new JButton("送る");
    private final JButton ctrlC = new JButton("Ctrl-C");
    private final JButton stop = new JButton("止める");
    private MacRun.Session session;

    MacPanel(Consumer<String> log) {
        super(new BorderLayout(0, 6));
        this.log = log;
        setBorder(BorderFactory.createEmptyBorder(6, 6, 6, 6));
        JPanel f = new JPanel(new GridBagLayout());
        GridBagConstraints c = new GridBagConstraints();
        c.insets = new Insets(3, 3, 3, 3);
        c.anchor = GridBagConstraints.WEST;
        c.fill = GridBagConstraints.HORIZONTAL;
        JButton pickProgram = new JButton("選ぶ…");
        JButton pickWork = new JButton("選ぶ…");
        work.setText(MacRun.defaultWork().getAbsolutePath());
        addRow(f, c, 0, "Mac のプログラム", program, pickProgram);
        addRow(f, c, 1, "引数 (空白で区切る)", args, null);
        addRow(f, c, 2, "作業フォルダ", work, pickWork);
        c.gridx = 1;
        c.gridy = 3;
        c.gridwidth = 2;
        c.weightx = 1;
        f.add(new JLabel("<html><div style='width:600px'>Apple シリコン用 (arm64) のコマンドのプログラムを、ARM64 の小さな仮想マシンの中で動かします"
                + " (CPU を真似るので、はじめの起動に数十秒かかります)。<br>作業フォルダの中身 (" + (MacRun.WORK_MAX / 1024 / 1024) + "MB"
                + " まで) が中に見え、終わったら、増えたものと変わったものだけを戻します。ネットワークはありません。</div></html>"), c);
        c.gridy = 4;
        c.fill = GridBagConstraints.NONE;
        f.add(run, c);

        screen.setEditable(false);
        screen.setFont(new Font(Font.MONOSPACED, Font.PLAIN, 13));
        screen.setLineWrap(true);
        JPanel bottom = new JPanel(new BorderLayout(4, 0));
        bottom.add(input, BorderLayout.CENTER);
        JPanel bb = new JPanel(new java.awt.FlowLayout(java.awt.FlowLayout.RIGHT, 4, 0));
        bb.add(send);
        bb.add(ctrlC);
        bb.add(stop);
        bottom.add(bb, BorderLayout.EAST);

        add(f, BorderLayout.NORTH);
        add(new JScrollPane(screen), BorderLayout.CENTER);
        add(bottom, BorderLayout.SOUTH);

        pickProgram.addActionListener(e -> {
            JFileChooser ch = new JFileChooser(program.getText().isEmpty() ? work.getText() : program.getText());
            if (ch.showOpenDialog(this) == JFileChooser.APPROVE_OPTION) program.setText(ch.getSelectedFile().getAbsolutePath());
        });
        pickWork.addActionListener(e -> {
            JFileChooser ch = new JFileChooser(work.getText());
            ch.setFileSelectionMode(JFileChooser.DIRECTORIES_ONLY);
            if (ch.showOpenDialog(this) == JFileChooser.APPROVE_OPTION) work.setText(ch.getSelectedFile().getAbsolutePath());
        });
        run.addActionListener(e -> start());
        send.addActionListener(e -> sendLine());
        input.addActionListener(e -> sendLine());
        ctrlC.addActionListener(e -> {
            if (session != null) session.ctrlC();
        });
        stop.addActionListener(e -> {
            if (session != null && Ui.confirm(this, "止めます。作業フォルダへは何も戻りません。")) session.kill();
        });
        running(false);
    }

    private static void addRow(JPanel f, GridBagConstraints c, int y, String label, JTextField field, JButton b) {
        c.gridy = y;
        c.gridx = 0;
        c.gridwidth = 1;
        c.weightx = 0;
        f.add(new JLabel(label), c);
        c.gridx = 1;
        c.weightx = 1;
        f.add(field, c);
        c.weightx = 0;
        if (b != null) {
            c.gridx = 2;
            f.add(b, c);
        }
    }

    private void running(boolean on) {
        run.setEnabled(!on);
        send.setEnabled(on);
        ctrlC.setEnabled(on);
        stop.setEnabled(on);
        input.setEnabled(on);
    }

    private void sendLine() {
        if (session == null) return;
        // 打ったものは送るだけ (画面には、仮想マシンの端末が返す文字が出る)
        session.send(input.getText() + "\n");
        input.setText("");
    }

    private void start() {
        if (!Qemu.found()) {
            Ui.error(this, "QEMU が入っていません。上の「QEMU を入れる」を押してください");
            return;
        }
        File prog = new File(program.getText().trim());
        File w = new File(work.getText().trim());
        if (!prog.isFile()) {
            Ui.error(this, "Mac のプログラムを選んでください");
            return;
        }
        if (!w.isDirectory()) {
            Ui.error(this, "作業フォルダがありません");
            return;
        }
        String why = MacRun.check(prog);
        if (why != null) {
            Ui.error(this, why);
            return;
        }
        List<String> a = new ArrayList<>();
        for (String s : args.getText().trim().split("\\s+")) if (!s.isEmpty()) a.add(s);
        screen.setText("");
        running(true);
        final MacRun.Session[] got = new MacRun.Session[1];
        Ui.progress(this, "仮想マシンを用意しています", p -> got[0] = MacRun.start(prog, a, w, this::show, changed -> {
            SwingUtilities.invokeLater(() -> {
                session = null;
                running(false);
                if (!changed.isEmpty()) {
                    show("\n[作業フォルダへ戻したもの: " + String.join(", ", changed) + "]\n");
                }
            });
            log.accept("[Mac] " + prog.getName() + " が終わりました" + (changed.isEmpty() ? "" : " (戻したもの " + changed.size() + " 個)"));
        }, p), () -> {
            session = got[0];
            input.requestFocusInWindow();
            log.accept("[Mac] " + prog.getName() + " を動かしています");
        });
        if (got[0] == null) running(false);
    }

    private void show(String s) {
        SwingUtilities.invokeLater(() -> {
            screen.append(s);
            if (screen.getDocument().getLength() > 400000) screen.replaceRange("", 0, 100000);
            screen.setCaretPosition(screen.getDocument().getLength());
        });
    }
}
