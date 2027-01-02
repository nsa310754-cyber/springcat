package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.OpenableColumns;
import android.text.InputType;
import android.text.format.Formatter;
import android.util.TypedValue;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.List;
import java.util.Locale;

/**
 * マルウェア解析の画面。検体 (調べるファイル) を選び、ネットワークから切り離した使い捨ての仮想マシンの中で
 * 動かして、何をしたか (通信・プロセス・ファイル・システムコール) を記録する。
 * 通信は、仮想マシンの中の「偽のインターネット」がすべて受け、成功したふりの返事をする ({@link Lab})。
 */
public class LabActivity extends Activity {

    private static final int REQ_PICK = 1;
    private static final int[] TIMES = {60, 120, 300, 600};
    private static final int[] MEMORY = {512, 1024, 2048};

    private final Handler ui = new Handler(Looper.getMainLooper());
    private TextView sampleInfo;
    private TextView archNote;
    private RadioGroup archGroup;
    private RadioGroup timeGroup;
    private RadioGroup memGroup;
    private CheckBox trace;
    private CheckBox slow;
    private CheckBox root;
    private CheckBox stay;
    private CheckBox keep;
    private EditText args;
    private LinearLayout results;
    private String sampleName;
    private Lab.Kind sampleKind;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setTitle("マルウェア解析");
        setContentView(buildUi());
    }

    @Override
    protected void onResume() {
        super.onResume();
        // 半日より前の解析の検体の写しは、もう要らないので消す
        new Thread(() -> Lab.cleanInputs(this, 12L * 3600 * 1000), "lab-clean").start();
        refresh();
    }

    private int dp(float v) {
        return Math.round(TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()));
    }

    private void toast(String s) {
        Toast.makeText(this, s, Toast.LENGTH_LONG).show();
    }

    // ------------------------------------------------------------------ 画面

    private View buildUi() {
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(16), dp(14), dp(16), dp(24));

        TextView title = new TextView(this);
        title.setText("マルウェア解析");
        title.setTextColor(Color.WHITE);
        title.setTextSize(20);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        col.addView(title);
        col.addView(note("怪しい Linux のプログラム (検体) を、端末から切り離した使い捨ての仮想マシンの中で動かし、"
                + "何をしたかを記録します。\n"
                + "・本物のネットワークはつなぎません。中に「偽のインターネット」を作り、通信をすべてそこで受けます\n"
                + "・C2 (遠隔操作の指令の通信) らしいものは「C2 の疑い」として記録し、つながったふり・成功したふりの"
                + "返事 (DNS・HTTP 200・HTTPS・FTP・SMTP・IRC など) をします。失敗で検体が終わってしまい、"
                + "解析が止まらないようにするためです。本物の相手には一度も届きません\n"
                + "・プロセス・ファイル (永続化の場所には印)・システムコールを記録し、最後にまとめと点数の目安を出します\n"
                + "・デバッガの検出・長い待ち・再起動など、解析をじゃまする動きは、成功したふりをしてかわします\n"
                + "・記録は、アプリの作業領域の malware-lab に保存します\n"
                + "・電源を切ると、仮想マシンの中で起きたことはすべて消えます\n"
                + "注意: 調べられるのは Linux のプログラム (とスクリプト) です。Windows のプログラムは動かせません。"
                + "自動の目安は安全の保証ではありません。"));

        if (!Vm.supported(this)) {
            col.addView(note("この端末では仮想マシンを使えません。"));
            return wrap(col);
        }

        col.addView(heading("1. 検体を選ぶ"));
        sampleInfo = note("");
        sampleInfo.setTextColor(0xFFE5E7EB);
        col.addView(sampleInfo);
        col.addView(button("ファイルを選ぶ…", 0xFF2563EB, v -> pick()));

        col.addView(heading("2. 仮想マシンの CPU"));
        archGroup = new RadioGroup(this);
        String[] archLabels = {"ARM64 (端末と同じ CPU。速め)", "x86_64 (PC 用の Linux のプログラム。遅め)"};
        for (int i = 0; i < archLabels.length; i++) {
            RadioButton r = radio(archLabels[i]);
            r.setId(100 + i);
            archGroup.addView(r);
        }
        archGroup.check(100);
        archGroup.setOnCheckedChangeListener((g, id) -> refresh());
        col.addView(archGroup);
        archNote = note("");
        col.addView(archNote);

        col.addView(heading("3. 設定"));
        col.addView(small("動かす時間 (過ぎたら止めます。先に終われば、そこで終わります)"));
        timeGroup = new RadioGroup(this);
        timeGroup.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < TIMES.length; i++) {
            RadioButton r = radio(TIMES[i] < 120 ? TIMES[i] + " 秒" : (TIMES[i] / 60) + " 分");
            r.setId(200 + i);
            timeGroup.addView(r);
        }
        timeGroup.check(201);
        col.addView(hscroll(timeGroup));
        col.addView(small("仮想マシンのメモリ"));
        memGroup = new RadioGroup(this);
        memGroup.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < MEMORY.length; i++) {
            RadioButton r = radio(MEMORY[i] + "MB");
            r.setId(300 + i);
            memGroup.addView(r);
        }
        memGroup.check(301);
        col.addView(hscroll(memGroup));
        trace = check("システムコールを見張る (おすすめ)", true);
        col.addView(trace);
        col.addView(small("execve・ファイル・通信などを記録し、どの宛先への接続も偽のインターネットへ回します。"
                + "見張りに気づいて動きを変える検体もあります。"));
        slow = check("長い待ち (sleep) をちぢめる", true);
        col.addView(slow);
        root = check("root で動かす (既定は普通のユーザー)", false);
        col.addView(root);
        stay = check("終わったあと、仮想マシンの中に残る (中を調べる)", false);
        col.addView(stay);
        keep = check("検体が作ったファイルを持ち帰る (tar。実行はしません)", false);
        col.addView(keep);
        col.addView(small("持ち帰ったファイルは本物のマルウェアかもしれません。開いたり動かしたりしないでください。"));
        col.addView(small("検体に渡す引数 (なくてもよい)"));
        args = new EditText(this);
        args.setSingleLine(true);
        args.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        args.setTextColor(Color.WHITE);
        args.setHintTextColor(0x66FFFFFF);
        args.setHint("例: --install");
        col.addView(args);

        col.addView(heading("4. 解析を始める"));
        col.addView(button("解析を始める (ネットワーク無し)", 0xFFDC2626, v -> start()));
        col.addView(note("仮想マシンの起動に 1〜数分かかります (KVM を使えれば速くなります)。"
                + "記録は画面にも出ます。終わると仮想マシンは自動で切れます。"));

        col.addView(heading("これまでの結果"));
        results = new LinearLayout(this);
        results.setOrientation(LinearLayout.VERTICAL);
        col.addView(results);
        return wrap(col);
    }

    private View wrap(View v) {
        ScrollView sv = new ScrollView(this);
        sv.setBackgroundColor(0xFF111827);
        sv.addView(v);
        return sv;
    }

    private View hscroll(View v) {
        HorizontalScrollView h = new HorizontalScrollView(this);
        h.addView(v);
        return h;
    }

    private TextView heading(String text) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextColor(0xFF93C5FD);
        t.setTextSize(16);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setPadding(0, dp(20), 0, dp(6));
        return t;
    }

    private TextView note(String text) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextColor(0x99FFFFFF);
        t.setTextSize(12);
        t.setPadding(0, dp(4), 0, dp(4));
        t.setTextIsSelectable(true);
        return t;
    }

    private TextView small(String text) {
        TextView t = note(text);
        t.setTextSize(11);
        return t;
    }

    private RadioButton radio(String label) {
        RadioButton r = new RadioButton(this);
        r.setText(label);
        r.setTextColor(0xFFE5E7EB);
        r.setTextSize(13);
        return r;
    }

    private CheckBox check(String label, boolean on) {
        CheckBox c = new CheckBox(this);
        c.setText(label);
        c.setTextColor(0xFFE5E7EB);
        c.setTextSize(13);
        c.setChecked(on);
        return c;
    }

    private Button button(String label, int color, View.OnClickListener l) {
        Button b = new Button(this, null, android.R.attr.borderlessButtonStyle);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(14);
        b.setTextColor(Color.WHITE);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(color);
        bg.setCornerRadius(dp(8));
        b.setBackground(bg);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(48));
        lp.topMargin = dp(6);
        b.setLayoutParams(lp);
        b.setOnClickListener(l);
        return b;
    }

    private Vm.Arch arch() {
        return archGroup.getCheckedRadioButtonId() == 101 ? Vm.Arch.X86_64 : Vm.Arch.AARCH64;
    }

    private void refresh() {
        if (sampleInfo == null) return;
        File s = Lab.pendingSample(this);
        if (!s.isFile()) {
            sampleInfo.setText("まだ選んでいません。");
        } else if (sampleKind == null) {
            if (sampleName == null) sampleName = Lab.readHead(new File(Lab.pendingDir(this), "name.txt"), 1024).trim();
            sampleInfo.setText("選んだ検体: " + (sampleName == null ? "?" : sampleName));
        }
        Vm.Arch a = arch();
        archNote.setText(Vm.ready(this, a)
                ? "準備できています (Alpine Linux " + Vm.version(this, a) + ")"
                : "この CPU の仮想マシンはまだ準備していません。「仮想マシン」の画面で Alpine Linux をダウンロードしてください。");
        archNote.setTextColor(Vm.ready(this, a) ? 0x99FFFFFF : 0xFFFCA5A5);
        showResults();
    }

    // ------------------------------------------------------------------ 検体を選ぶ

    private void pick() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        try {
            startActivityForResult(i, REQ_PICK);
        } catch (ActivityNotFoundException e) {
            toast("ファイル選択アプリが見つかりません");
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != REQ_PICK || result != RESULT_OK || data == null || data.getData() == null) return;
        final Uri u = data.getData();
        final String name = displayName(u);
        sampleInfo.setText("読み込んでいます…");
        new Thread(() -> {
            File dir = Lab.pendingDir(this);
            Archive.deleteTree(dir);
            dir.mkdirs();
            File out = Lab.pendingSample(this);
            try {
                Glibc.writeText(new File(dir, "name.txt"), name);
            } catch (IOException ignored) {
                // 名前が残らないだけ
            }
            String err = null;
            String sha = null;
            long size = 0;
            try (InputStream in = getContentResolver().openInputStream(u);
                 OutputStream os = new FileOutputStream(out)) {
                if (in == null) throw new IOException("開けません");
                byte[] buf = new byte[65536];
                int n;
                while ((n = in.read(buf)) > 0) {
                    os.write(buf, 0, n);
                    size += n;
                    if (size > 512L << 20) throw new IOException("大きすぎます (512MB まで)");
                }
            } catch (IOException | SecurityException e) {
                err = e.getMessage();
            }
            if (err == null) {
                try {
                    sha = Lab.sha256(out);
                } catch (IOException e) {
                    err = e.getMessage();
                }
            } else {
                out.delete();
            }
            final Lab.Kind k = err == null ? Lab.kind(out) : null;
            final String e2 = err, sha2 = sha;
            final long size2 = size;
            ui.post(() -> {
                if (e2 != null) {
                    sampleKind = null;
                    sampleInfo.setText("✖ 読み込めませんでした: " + e2);
                    return;
                }
                sampleName = name;
                sampleKind = k;
                sampleInfo.setText("選んだ検体: " + name + "\n大きさ: " + Formatter.formatFileSize(this, size2)
                        + "\n種類: " + k.label + "\nSHA-256: " + sha2
                        + (k.windows ? "\n✖ Windows のプログラムは、この環境では動かせません。" : ""));
                if (k.arch != null) archGroup.check(k.arch == Vm.Arch.X86_64 ? 101 : 100);
                refresh();
            });
        }, "lab-pick").start();
    }

    private String displayName(Uri uri) {
        try (Cursor c = getContentResolver().query(uri,
                new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst() && !c.isNull(0)) return c.getString(0);
        } catch (RuntimeException ignored) {
            // 名前を教えてくれない提供元もある
        }
        String last = uri.getLastPathSegment();
        return last == null ? "sample" : last;
    }

    // ------------------------------------------------------------------ 始める

    private Lab.Options options() {
        Lab.Options o = new Lab.Options();
        o.name = sampleName == null ? "sample" : sampleName;
        o.timeoutSec = TIMES[Math.max(0, Math.min(TIMES.length - 1, timeGroup.getCheckedRadioButtonId() - 200))];
        o.memoryMb = MEMORY[Math.max(0, Math.min(MEMORY.length - 1, memGroup.getCheckedRadioButtonId() - 300))];
        o.trace = trace.isChecked();
        o.slow = slow.isChecked();
        o.root = root.isChecked();
        o.stay = stay.isChecked();
        o.keepDropped = keep.isChecked();
        o.args = args.getText().toString().trim();
        return o;
    }

    private void start() {
        if (!Lab.pendingSample(this).isFile()) {
            toast("先に検体を選んでください");
            return;
        }
        if (sampleKind != null && sampleKind.windows) {
            toast("Windows のプログラムは、この環境では動かせません");
            return;
        }
        final Vm.Arch a = arch();
        if (!Vm.ready(this, a)) {
            new AlertDialog.Builder(this)
                    .setTitle("仮想マシンの準備")
                    .setMessage("先に「仮想マシン」の画面で、" + a.label + " の Alpine Linux をダウンロードしてください。")
                    .setPositiveButton("仮想マシンの画面を開く", (d, w) -> startActivity(new Intent(this, VmActivity.class)))
                    .setNegativeButton("閉じる", null)
                    .show();
            return;
        }
        if (sampleKind != null && sampleKind.arch != null && sampleKind.arch != a) {
            toast("検体の CPU (" + sampleKind.arch.label + ") と仮想マシンの CPU が違います。動かないかもしれません");
        }
        final Lab.Options o = options();
        sampleInfo.append("\n準備しています…");
        new Thread(() -> {
            String err = null;
            List<String> argv = null;
            boolean kvmOk = false;
            try {
                Vm.ensureEngine(this, a);
                KvmCheck.Plan kvm = a == Vm.Arch.AARCH64 ? KvmCheck.saved(this) : null;
                if (kvm != null) {
                    int[] code = new int[1];
                    KvmCheck.probe(this, false, kvm.cpus, code);
                    kvmOk = code[0] == 0;
                }
                Lab.Run run = Lab.prepare(this, a, o);
                argv = Lab.argv(this, a, run, o, kvmOk ? kvm : null);
            } catch (IOException e) {
                err = e.getMessage();
            }
            final String e2 = err;
            final List<String> argv2 = argv;
            final boolean kvm2 = kvmOk;
            ui.post(() -> {
                refresh();
                if (e2 != null) {
                    sampleInfo.append("\n✖ 始められませんでした: " + e2);
                    return;
                }
                startActivity(TermGameActivity.newWindow(this)
                        .putExtra(TermGameActivity.EXTRA_ARGV, argv2.toArray(new String[0]))
                        .putExtra(TermGameActivity.EXTRA_ENV, Vm.env(this, kvm2, false))
                        .putExtra(TermGameActivity.EXTRA_TITLE, "マルウェア解析 " + o.name + " (" + a.label + ")"));
            });
        }, "lab-start").start();
    }

    // ------------------------------------------------------------------ 結果

    private void showResults() {
        results.removeAllViews();
        File[] runs = Lab.results(this);
        if (runs.length == 0) {
            results.addView(note("まだありません。"));
            return;
        }
        SimpleDateFormat f = new SimpleDateFormat("yyyy/MM/dd HH:mm", Locale.JAPAN);
        for (File r : runs) {
            String verdict = Lab.verdict(r);
            String n = r.getName();
            int us = n.indexOf('_');
            TextView t = note(f.format(new Date(r.lastModified())) + "  " + (us > 0 ? n.substring(us + 1) : n)
                    + "\n" + (verdict == null ? "(記録なし)" : verdict)
                    + (new File(r, "dropped-files.tar").length() > 0 ? "\n持ち帰ったファイルあり (dropped-files.tar)" : ""));
            t.setTextColor(0xFFE5E7EB);
            results.addView(t);
            LinearLayout row = new LinearLayout(this);
            Button view = button("記録を見る", 0xFF2563EB, v -> showLog(r));
            Button del = button("削除", 0xFF475569, v -> confirmDelete(r));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(44), 1f);
            lp.topMargin = dp(4);
            lp.rightMargin = dp(4);
            row.addView(view, lp);
            LinearLayout.LayoutParams lp2 = new LinearLayout.LayoutParams(0, dp(44), 1f);
            lp2.topMargin = dp(4);
            row.addView(del, lp2);
            results.addView(row);
        }
        results.addView(note("保存場所: アプリの作業領域 (ホーム) の malware-lab"));
    }

    private void showLog(File run) {
        String info = Lab.readHead(new File(run, "info.txt"), 64 << 10);
        String log = Lab.readHead(new File(run, "log.txt"), 2 << 20);
        // まとめを先に見せる
        int s = log.indexOf("まとめ: ====");
        String text = (s >= 0 ? "――― まとめ ―――\n" + summaryOnly(log.substring(s)) + "\n\n――― すべての記録 ―――\n" : "")
                + info + "\n" + (log.isEmpty() ? "(記録はまだありません)" : log);
        TextView t = note(text);
        t.setTypeface(Typeface.MONOSPACE);
        t.setTextSize(11);
        t.setTextColor(0xFFE5E7EB);
        ScrollView sv = new ScrollView(this);
        sv.setPadding(dp(12), dp(8), dp(12), dp(8));
        sv.addView(t);
        new AlertDialog.Builder(this)
                .setTitle(run.getName())
                .setView(sv)
                .setPositiveButton("閉じる", null)
                .setNeutralButton("コピー", (d, w) -> {
                    android.content.ClipboardManager cm = (android.content.ClipboardManager)
                            getSystemService(CLIPBOARD_SERVICE);
                    if (cm != null) {
                        cm.setPrimaryClip(android.content.ClipData.newPlainText("マルウェア解析の記録", text));
                        toast("コピーしました");
                    }
                })
                .show();
    }

    /** 記録の「まとめ:」の行だけを、時刻と種類を除いて */
    private static String summaryOnly(String s) {
        StringBuilder sb = new StringBuilder();
        for (String line : s.split("\n")) {
            int i = line.indexOf("] まとめ: ");
            if (i < 0) continue;
            String body = line.substring(i + 7);
            if (body.startsWith("====")) continue;
            sb.append(body).append('\n');
        }
        return sb.toString().trim();
    }

    private void confirmDelete(File run) {
        new AlertDialog.Builder(this)
                .setTitle("結果を削除")
                .setMessage(run.getName() + " の記録 (と持ち帰ったファイル) を削除します。")
                .setPositiveButton("削除", (d, w) -> {
                    Archive.deleteTree(run);
                    refresh();
                })
                .setNegativeButton("キャンセル", null)
                .show();
    }
}
