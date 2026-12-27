package site.springcat.bionicrunner.pc;

import javax.swing.BorderFactory;
import javax.swing.JButton;
import javax.swing.JDialog;
import javax.swing.JLabel;
import javax.swing.JOptionPane;
import javax.swing.JPanel;
import javax.swing.JProgressBar;
import javax.swing.JScrollPane;
import javax.swing.JTextArea;
import javax.swing.SwingUtilities;
import java.awt.BorderLayout;
import java.awt.Component;
import java.awt.Dimension;
import java.awt.FlowLayout;
import java.awt.Window;

/** 画面の小さな部品 (確認・知らせ・時間のかかる処理の進み具合) */
final class Ui {

    private Ui() {
    }

    interface Job {
        void run(Fetch.Progress p) throws Exception;
    }

    static void error(Component parent, String msg) {
        JOptionPane.showMessageDialog(parent, wrap(msg), "Bionic Runner PC", JOptionPane.ERROR_MESSAGE);
    }

    static void info(Component parent, String msg) {
        JOptionPane.showMessageDialog(parent, wrap(msg), "Bionic Runner PC", JOptionPane.INFORMATION_MESSAGE);
    }

    static boolean confirm(Component parent, String msg) {
        return JOptionPane.showConfirmDialog(parent, wrap(msg), "Bionic Runner PC", JOptionPane.OK_CANCEL_OPTION)
                == JOptionPane.OK_OPTION;
    }

    /** 長い文は、選んでコピーできる文字の欄に入れる */
    static Component wrap(String msg) {
        JTextArea t = new JTextArea(msg);
        t.setEditable(false);
        t.setLineWrap(true);
        t.setWrapStyleWord(false);
        t.setOpaque(false);
        t.setBorder(BorderFactory.createEmptyBorder());
        t.setColumns(46);
        int rows = Math.min(24, Math.max(2, msg.length() / 40 + msg.split("\n", -1).length));
        t.setRows(rows);
        if (rows < 24) return t;
        JScrollPane sp = new JScrollPane(t);
        sp.setPreferredSize(new Dimension(560, 420));
        return sp;
    }

    /**
     * 時間のかかる処理を、進み具合の窓を出しながら別のスレッドで動かす。done は画面のスレッドで、
     * 成功したときだけ呼ぶ
     */
    static void progress(Component parent, String title, Job job, Runnable done) {
        Window owner = parent == null ? null : SwingUtilities.getWindowAncestor(parent);
        JDialog d = new JDialog(owner, title, java.awt.Dialog.ModalityType.APPLICATION_MODAL);
        JLabel label = new JLabel(title);
        JProgressBar bar = new JProgressBar(0, 1000);
        bar.setIndeterminate(true);
        bar.setStringPainted(true);
        JButton cancel = new JButton("やめる");
        final boolean[] stop = {false};
        cancel.addActionListener(e -> {
            stop[0] = true;
            cancel.setEnabled(false);
            label.setText("やめています…");
        });
        JPanel p = new JPanel(new BorderLayout(8, 8));
        p.setBorder(BorderFactory.createEmptyBorder(12, 12, 12, 12));
        p.add(label, BorderLayout.NORTH);
        p.add(bar, BorderLayout.CENTER);
        JPanel bp = new JPanel(new FlowLayout(FlowLayout.RIGHT));
        bp.add(cancel);
        p.add(bp, BorderLayout.SOUTH);
        d.setContentPane(p);
        d.setSize(460, 150);
        d.setLocationRelativeTo(parent);
        d.setDefaultCloseOperation(JDialog.DO_NOTHING_ON_CLOSE);
        Fetch.Progress pr = new Fetch.Progress() {
            long last;

            @Override
            public void update(long done, long total) {
                long now = System.currentTimeMillis();
                if (now - last < 150 && done != total) return;
                last = now;
                SwingUtilities.invokeLater(() -> {
                    if (total > 0) {
                        bar.setIndeterminate(false);
                        bar.setValue((int) (done * 1000 / total));
                        bar.setString(mb(done) + " / " + mb(total));
                    } else {
                        bar.setString(mb(done));
                    }
                });
            }

            @Override
            public boolean cancelled() {
                return stop[0];
            }
        };
        Thread t = new Thread(() -> {
            Exception err = null;
            try {
                job.run(pr);
            } catch (Exception e) {
                err = e;
            }
            final Exception fe = err;
            SwingUtilities.invokeLater(() -> {
                d.dispose();
                if (fe != null) {
                    if (!stop[0]) error(parent, fe.getMessage() == null ? fe.toString() : fe.getMessage());
                } else if (done != null) {
                    done.run();
                }
            });
        }, "job");
        t.setDaemon(true);
        t.start();
        d.setVisible(true);
    }

    static String mb(long b) {
        return String.format("%.1f MB", b / 1024.0 / 1024.0);
    }
}
