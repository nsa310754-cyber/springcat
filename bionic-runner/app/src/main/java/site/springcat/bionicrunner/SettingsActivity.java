package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.StatFs;
import android.os.SystemClock;
import android.provider.Settings;
import android.text.format.Formatter;
import android.util.TypedValue;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * パソコンの「設定 / コントロールパネル」にあたる画面。
 * システム情報 (CPU・メモリ・ストレージ)、タスクマネージャー、プログラムのインストールと
 * アンインストール、個人設定 (壁紙・検知の入切) をタブで切り替える。
 */
public class SettingsActivity extends Activity {

    /** 開くタブを指定する Intent の extra 名 */
    static final String EXTRA_TAB = "tab";
    static final int TAB_SYSTEM = 0;
    static final int TAB_TASKS = 1;
    static final int TAB_PROGRAMS = 2;
    static final int TAB_PERSONAL = 3;

    private static final int REFRESH_MS = 2500;
    private static final int TOP_PROCESSES = 25;

    /** タスクマネージャーの 1 行 */
    private static final class Task {
        int pid;
        String name;
        double cpu;
        long bytes;
    }

    private final Handler ui = new Handler(Looper.getMainLooper());
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final RootSession session = new RootSession();
    private volatile boolean sessionReady;
    private boolean resumed;
    private ProcStats.Sample lastSample; // 計測スレッドだけが触る
    private volatile long pageSize = 4096;

    private final View[] pages = new View[4];
    private final Button[] tabs = new Button[4];
    private int currentTab;

    private TextView noexecText;
    private TextView infoText;
    private TextView cpuText;
    private ProgressBar cpuBar;
    private TextView memText;
    private ProgressBar memBar;
    private LinearLayout storageBox;
    private TextView tasksHint;
    private LinearLayout tasksBox;
    private LinearLayout programsBox;
    private LinearLayout yaraBox;
    private TextView controlStatus;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(0xFF111827);

        LinearLayout tabRow = new LinearLayout(this);
        String[] names = {"システム", "タスク", "プログラム", "個人設定"};
        for (int i = 0; i < names.length; i++) {
            final int index = i;
            tabs[i] = flatButton(names[i], v -> showTab(index));
            tabRow.addView(tabs[i]);
        }
        HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.setHorizontalScrollBarEnabled(false);
        hs.setBackgroundColor(0xFF1F2937);
        hs.addView(tabRow);
        root.addView(hs);

        FrameLayout area = new FrameLayout(this);
        pages[TAB_SYSTEM] = buildSystemPage();
        pages[TAB_TASKS] = buildTasksPage();
        pages[TAB_PROGRAMS] = buildProgramsPage();
        pages[TAB_PERSONAL] = buildPersonalPage();
        for (View p : pages) area.addView(p);
        root.addView(area, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        setContentView(root);
        showTab(getIntent().getIntExtra(EXTRA_TAB, TAB_SYSTEM));

        worker.execute(() -> {
            try {
                session.start();
                RootSession.Result r = session.exec("getconf PAGESIZE 2>/dev/null");
                try {
                    pageSize = Long.parseLong(r.output.trim());
                } catch (NumberFormatException ignored) {
                    // 取れなければ一般的な 4096 のまま
                }
            } catch (IOException e) {
                return; // CPU とタスクは「取得できません」のままになる
            }
            sessionReady = true;
        });
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        showTab(intent.getIntExtra(EXTRA_TAB, currentTab));
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        refreshPrograms();
        refreshPseudoApps();
        refreshYara();
        refreshControlStatus();
        showPower();
        showData();
        tick.run();
    }

    @Override
    protected void onPause() {
        resumed = false;
        ui.removeCallbacks(tick);
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        worker.execute(session::close);
        worker.shutdown();
        super.onDestroy();
    }

    private int dp(float v) {
        return Math.round(TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()));
    }

    private boolean rmGuardBusy;

    private boolean pseudoBusy;

    /**
     * 「擬似 root」。アプリの専用領域を使う許可のように、オンにするときに許可を聞く。
     * 本物の Android のファイルは変えず、変更はアプリの中の専用領域に入る
     */
    private View pseudoRootSwitch() {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        final Switch sw = new Switch(this);
        sw.setText("擬似 root を使う (内部ストレージに root フォルダを作る)");
        sw.setTextColor(0xFFE5E7EB);
        sw.setTextSize(14);
        sw.setChecked(Prefs.pseudoRoot(this));
        box.addView(sw);
        TextView note = body("root が無い端末や、銀行アプリなどのために root を外した端末でも、root のように "
                + "Android のシステムのファイル (/root/Androidsysfile の中) を書き換えられるようにします。\n"
                + "オンにすると、内部ストレージ (ファイルアプリから見える場所) に「root」フォルダを作ります。中身:\n"
                + "・Androidsysfile … 擬似 root で変えたシステムのファイルの写し\n"
                + "・bin・etc・home・usr など … Linux のファイルを置くフォルダ\n"
                + "本物の Android のファイルは変えません。写しは、このアプリ (エクスプローラー・コマンドプロンプト) の中だけで、"
                + "本物の代わりに見えます。ほかのアプリや Android 自身には効きません。"
                + "写しを消すと、本物の中身に戻ります。このアプリ自身の領域は、写しではなく本当に書き換わります。\n"
                + "内部ストレージに書くには「全ファイルへのアクセス」の許可が要ります (無ければアプリの中に作ります)。"
                + "Bionic Runner の中からは Androidsysfile を削除できませんが、ほかのファイルアプリからは消せてしまうので、"
                + "消さないでください。\n"
                + "コマンドプロンプトでは、次に開いたものから効きます (sudo も、su が無ければ擬似 root で動きます。"
                + "下の「/root と /opt」がオンのときだけ)。psu と打つと、擬似 root のシェルに入ります");
        note.setTextSize(12);
        note.setTextColor(0x99FFFFFF);
        box.addView(note);
        sw.setOnCheckedChangeListener((v, on) -> {
            if (pseudoBusy) return;
            if (!on) {
                Prefs.setPseudoRoot(this, false);
                toast("擬似 root をオフにしました (専用領域の写しは残しています)");
                return;
            }
            new AlertDialog.Builder(this)
                    .setTitle("擬似 root を許可しますか?")
                    .setMessage("Bionic Runner に、内部ストレージの root フォルダを root の領域として使うことを許可します。\n\n"
                            + "・Android のシステムのファイルは変わりません (変更は専用領域の写しに入ります)\n"
                            + "・写しが見えるのは、このアプリの中だけです\n"
                            + "・専用領域は削除できません")
                    .setPositiveButton("許可", (d, w) -> {
                        Prefs.setPseudoRoot(this, true);
                        new Thread(() -> {
                            final java.io.File a = PseudoRoot.ensure(this);
                            final boolean st = PseudoRoot.onStorage(this);
                            runOnUiThread(() -> toast(a == null ? "専用領域を作れませんでした"
                                    : st ? "擬似 root をオンにしました (内部ストレージの root フォルダ)。新しいコマンドプロンプトから効きます"
                                    : "擬似 root をオンにしました。内部ストレージに書けないので、アプリの中に作りました"
                                    + " (「全ファイルへのアクセス」を許可すると、内部ストレージの root フォルダになります)"));
                        }, "pseudo-root").start();
                    })
                    .setNegativeButton("許可しない", (d, w) -> {
                        pseudoBusy = true;
                        sw.setChecked(false);
                        pseudoBusy = false;
                    })
                    .setOnCancelListener(d -> {
                        pseudoBusy = true;
                        sw.setChecked(false);
                        pseudoBusy = false;
                    })
                    .show();
        });
        return box;
    }

    /** 「プログラムが root を求めたら擬似 root を渡す」 */
    private View pseudoForSuSwitch() {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(0, dp(10), 0, 0);
        final Switch sw = new Switch(this);
        sw.setText("プログラムが root を求めたら、擬似 root を渡す");
        sw.setTextColor(0xFFE5E7EB);
        sw.setTextSize(14);
        sw.setChecked(Prefs.pseudoForSu(this));
        sw.setOnCheckedChangeListener((v, on) -> {
            Prefs.setPseudoForSu(this, on);
            toast("新しいコマンドプロンプトから効きます");
        });
        box.addView(sw);
        TextView note = body("Bionic Runner の中で動くプログラム (スクリプト・Linux のプログラム・AI に作らせたものなど) が、"
                + "root を求めて su (su -c コマンド など) を呼んだときに、本物の root の代わりに擬似 root で動かします。"
                + "本物の su がある端末では、本物を使います (上の「本物の root の代わりに擬似 root を使う」がオンなら、いつも擬似 root)。\n"
                + "ほかのアプリ (インストールしたアプリ) が自分で su を呼んだときは、Android の仕組みで置き換えられません。"
                + "そのアプリには、下の「擬似 root を許可するアプリ」で許可してください (アプリが Bionic Runner の擬似 root に対応している必要があります)");
        note.setTextSize(12);
        note.setTextColor(0x99FFFFFF);
        box.addView(note);
        return box;
    }

    /** 「本物の root の代わりに擬似 root を使う」 */
    private View rootAsPseudoSwitch() {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(0, dp(10), 0, 0);
        final Switch sw = new Switch(this);
        sw.setText("本物の root の代わりに擬似 root を使う");
        sw.setTextColor(0xFFE5E7EB);
        sw.setTextSize(14);
        sw.setChecked(Prefs.rootAsPseudo(this));
        sw.setOnCheckedChangeListener((v, on) -> {
            Prefs.setRootAsPseudo(this, on);
            if (on && !Prefs.pseudoRoot(this)) toast("使うには、上の「擬似 root を使う」もオンにしてください");
            else toast(on ? "新しいコマンドプロンプト・エクスプローラーから、root の代わりに擬似 root を使います"
                    : "新しいコマンドプロンプト・エクスプローラーから、本物の root (あれば) を使います");
        });
        box.addView(sw);
        TextView note = body("本物の root がある端末でも、このアプリの中では root を使わず、擬似 root にします。"
                + "/su・sudo・asroot・su・root モードのコマンドプロンプト (@ になります)・エクスプローラーでの書き込みが、"
                + "すべて擬似 root の専用領域に入るので、本物の Android のファイルを誤って壊すことがありません。\n"
                + "APK のインストールなど、アプリが裏で使う root の機能はそのままです。"
                + "上の「擬似 root を使う」と、下の「/root と /opt」がオンのときだけ働きます");
        note.setTextSize(12);
        note.setTextColor(0x99FFFFFF);
        box.addView(note);
        return box;
    }

    private LinearLayout pseudoApps;

    /** 擬似 root を許可するアプリの一覧と、追加・外すボタン */
    private View pseudoAppsBox() {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(0, dp(10), 0, 0);
        TextView t = body("擬似 root を許可するアプリ");
        t.setTextColor(0xFFE5E7EB);
        box.addView(t);
        TextView note = body("ここで選んだアプリは、Bionic Runner の擬似 root でコマンドを動かせます"
                + " (アクション site.springcat.bionicrunner.action.PSEUDO_SU、extra の command にコマンド。"
                + "startActivityForResult で呼ぶと、output と exit_code が返ります)。"
                + "選んでいないアプリから頼まれたときは、コマンドを見せてから許可を聞きます。\n"
                + "許可したアプリは Bionic Runner の権限でコマンドを動かせるので、信頼できるアプリだけを選んでください。"
                + "本物の Android のファイルは変わりません");
        note.setTextSize(12);
        note.setTextColor(0x99FFFFFF);
        box.addView(note);
        pseudoApps = new LinearLayout(this);
        pseudoApps.setOrientation(LinearLayout.VERTICAL);
        box.addView(pseudoApps);
        box.addView(boxButton("アプリを選んで追加", v -> choosePseudoApp()));
        refreshPseudoApps();
        return box;
    }

    private void refreshPseudoApps() {
        if (pseudoApps == null) return;
        pseudoApps.removeAllViews();
        java.util.Set<String> apps = Prefs.pseudoRootApps(this);
        if (apps.isEmpty()) {
            TextView none = body("(まだありません)");
            none.setTextSize(12);
            none.setTextColor(0x99FFFFFF);
            pseudoApps.addView(none);
            return;
        }
        PackageManager pm = getPackageManager();
        for (final String pkg : apps) {
            String label = pkg;
            try {
                label = String.valueOf(pm.getApplicationInfo(pkg, 0).loadLabel(pm));
            } catch (Exception ignored) {
                // 消されたアプリ: パッケージ名だけを出す
            }
            LinearLayout row = new LinearLayout(this);
            row.setGravity(android.view.Gravity.CENTER_VERTICAL);
            TextView name = body("🛡 " + label + "\n" + pkg);
            name.setTextSize(13);
            row.addView(name, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            final String shown = label;
            Button remove = new Button(this, null, android.R.attr.borderlessButtonStyle);
            remove.setText("外す");
            remove.setAllCaps(false);
            remove.setTextColor(0xFFF87171);
            remove.setOnClickListener(v -> {
                Prefs.removePseudoRootApp(this, pkg);
                toast("「" + shown + "」の擬似 root の許可を外しました");
                refreshPseudoApps();
            });
            row.addView(remove);
            pseudoApps.addView(row);
        }
    }

    /** 端末のアプリ (起動できるもの) から選んで、擬似 root を許可する */
    private void choosePseudoApp() {
        final PackageManager pm = getPackageManager();
        final List<String[]> apps = new ArrayList<>(); // {表示名, パッケージ名}
        java.util.Set<String> have = Prefs.pseudoRootApps(this);
        for (ApplicationInfo ai : pm.getInstalledApplications(0)) {
            if (ai.packageName.equals(getPackageName()) || have.contains(ai.packageName)) continue;
            if (pm.getLaunchIntentForPackage(ai.packageName) == null) continue;
            apps.add(new String[]{String.valueOf(ai.loadLabel(pm)), ai.packageName});
        }
        if (apps.isEmpty()) {
            toast("追加できるアプリが見つかりません");
            return;
        }
        Collections.sort(apps, (a, b) -> a[0].compareToIgnoreCase(b[0]));
        String[] labels = new String[apps.size()];
        for (int i = 0; i < labels.length; i++) labels[i] = apps.get(i)[0] + "\n" + apps.get(i)[1];
        new AlertDialog.Builder(this)
                .setTitle("擬似 root を許可するアプリ")
                .setItems(labels, (d, which) -> {
                    final String[] a = apps.get(which);
                    new AlertDialog.Builder(this)
                            .setTitle("「" + a[0] + "」に擬似 root を許可しますか?")
                            .setMessage("このアプリは、Bionic Runner の権限 (Bionic Runner のファイル、許可していれば内部ストレージ全体) で"
                                    + "コマンドを動かせるようになります。本物の Android のシステムのファイルは変わりません。"
                                    + "信頼できるアプリだけを許可してください。")
                            .setPositiveButton("許可", (d2, w2) -> {
                                Prefs.addPseudoRootApp(this, a[1]);
                                if (!Prefs.pseudoRoot(this)) toast("許可しました。使うには、上の「擬似 root を使う」もオンにしてください");
                                refreshPseudoApps();
                            })
                            .setNegativeButton("キャンセル", null)
                            .show();
                })
                .setNegativeButton("閉じる", null)
                .show();
    }

    /** 「破損の恐れがあるコードは禁止する」。オフにするときは 10 秒待ってもらう */
    private View rmGuardSwitch() {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        Switch sw = new Switch(this);
        sw.setText("破損の恐れがあるコードは禁止する");
        sw.setTextColor(0xFFE5E7EB);
        sw.setTextSize(14);
        sw.setChecked(Prefs.dangerGuard(this));
        box.addView(sw);
        TextView note = body("コマンドプロンプトに打った (貼り付けた) 行が、端末やデータを壊すおそれのある命令なら、"
                + "実行せずに止めます。止めるものの例:\n"
                + "・フォーク爆弾 (:(){ :|:& };: のような、自分を増やし続けて端末を固まらせるもの)\n"
                + "・ストレージへの直接の書き込み (dd of=/dev/block/… など)・フォーマット (mkfs など)・パーティションの書き換え\n"
                + "・/ や /system・/sdcard などをまとめて消す・権限をまとめて書き換える (rm -rf /・chmod -R 777 / など)\n"
                + "・すべてのプログラムの強制終了 (kill -9 -1)・/proc/sysrq-trigger・端末の初期化\n"
                + "・Android に欠かせないアプリ (systemui・Google Play 開発者サービスなど) の削除\n"
                + "・ストレージを使い切る書き込み (count の無い dd if=/dev/zero など)\n"
                + "加えて、root で動いているとき (root のシェル・sudo・asroot) は、rm -rf のような「フォルダを中身ごと、"
                + "確認なしで消す」命令も止めます (busybox rm・del・erase も)。\n"
                + "うっかり打つのを防ぐためのものです。/system/bin/rm のように場所を書いたものや、スクリプトのファイルの"
                + "中の命令は止められません (スクリプトは「実行ファイルを開くときに検査する」で調べます)。"
                + "打った内容はどこにも残しません。\n"
                + "オフにするときは、10 秒待ってから決めます。root の rm -rf は、次に開いたコマンドプロンプトから効きます");
        note.setTextSize(12);
        note.setTextColor(0x99FFFFFF);
        box.addView(note);
        sw.setOnCheckedChangeListener((v, on) -> {
            if (rmGuardBusy) return;
            if (on) {
                setRmGuard(true);
                toast("破損の恐れがあるコードを止めます (root の rm -rf は、次に開いたコマンドプロンプトから)");
                return;
            }
            // すぐにはオフにしない。いったんオンに戻し、10 秒待ってから決めてもらう
            rmGuardBusy = true;
            sw.setChecked(true);
            rmGuardBusy = false;
            confirmRmGuardOff(sw);
        });
        return box;
    }

    private void setRmGuard(boolean on) {
        Prefs.setDangerGuard(this, on);
        // sudo などが読み直す設定ファイルも、すぐに書き直しておく
        final android.content.Context app = getApplicationContext();
        worker.execute(() -> MainActivity.writeShellRc(app));
    }

    private void confirmRmGuardOff(Switch sw) {
        final int[] left = {10};
        final AlertDialog dlg = new AlertDialog.Builder(this)
                .setTitle("「破損の恐れがあるコードは禁止する」をオフにしますか?")
                .setMessage("オフにすると、フォーク爆弾・ストレージへの直接の書き込み・root での rm -rf などを止めなくなります。"
                        + "打ち間違いや、意味の分からない命令を貼り付けただけで、端末が固まったり、大事なファイルが消えて"
                        + "元に戻せなくなったり、起動しなくなったりすることがあります。\n"
                        + "よく考えるために、10 秒たつまで「オフにする」は押せません。")
                .setNegativeButton("やめる (オンのまま)", null)
                .setPositiveButton("オフにする (10)", (d, w) -> {
                    setRmGuard(false);
                    rmGuardBusy = true;
                    sw.setChecked(false);
                    rmGuardBusy = false;
                    toast("止めなくなりました (root の rm -rf は、次に開いたコマンドプロンプトから)");
                })
                .create();
        final Runnable tick = new Runnable() {
            @Override
            public void run() {
                if (!dlg.isShowing()) return;
                Button ok = dlg.getButton(AlertDialog.BUTTON_POSITIVE);
                left[0]--;
                if (left[0] > 0) {
                    ok.setText("オフにする (" + left[0] + ")");
                    ui.postDelayed(this, 1000);
                } else {
                    ok.setText("オフにする");
                    ok.setEnabled(true);
                }
            }
        };
        dlg.setOnShowListener(d -> {
            dlg.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(false);
            ui.postDelayed(tick, 1000);
        });
        dlg.setOnDismissListener(d -> ui.removeCallbacks(tick));
        dlg.show();
    }

    private void toast(String text) {
        Toast.makeText(this, text, Toast.LENGTH_LONG).show();
    }

    private void showTab(int index) {
        currentTab = Math.max(0, Math.min(pages.length - 1, index));
        for (int i = 0; i < pages.length; i++) {
            pages[i].setVisibility(i == currentTab ? View.VISIBLE : View.GONE);
            tabs[i].setTextColor(i == currentTab ? 0xFF60A5FA : Color.WHITE);
        }
    }

    // ------------------------------------------------------------- 部品

    private Button flatButton(String label, View.OnClickListener l) {
        Button b = new Button(this, null, android.R.attr.borderlessButtonStyle);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(14);
        b.setTextColor(Color.WHITE);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setPadding(dp(14), 0, dp(14), 0);
        b.setOnClickListener(l);
        return b;
    }

    /** 枠付きのはっきりしたボタン (ページ内の操作用) */
    private Button boxButton(String label, View.OnClickListener l) {
        Button b = flatButton(label, l);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xFF1F2937);
        bg.setCornerRadius(dp(8));
        bg.setStroke(dp(1), 0x33FFFFFF);
        b.setBackground(bg);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(46));
        lp.topMargin = dp(8);
        b.setLayoutParams(lp);
        return b;
    }

    private TextView heading(String text) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextColor(0xFF60A5FA);
        t.setTextSize(15);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setPadding(0, dp(18), 0, dp(6));
        return t;
    }

    private TextView body(String text) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextColor(0xFFE5E7EB);
        t.setTextSize(14);
        t.setLineSpacing(0, 1.2f);
        return t;
    }

    private ProgressBar bar() {
        ProgressBar p = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        p.setMax(100);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(10));
        lp.topMargin = dp(4);
        lp.bottomMargin = dp(6);
        p.setLayoutParams(lp);
        return p;
    }

    private LinearLayout column() {
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(16), 0, dp(16), dp(24));
        return col;
    }

    private View scrolling(View content) {
        ScrollView sv = new ScrollView(this);
        sv.addView(content);
        return sv;
    }

    private String size(long bytes) {
        return Formatter.formatFileSize(this, bytes);
    }

    // ------------------------------------------------------- システムのページ

    private Button powerButton;
    private TextView powerText;
    private TextView dataText;

    /** 通信量の制限の短い説明 */
    private void showData() {
        if (dataText == null) return;
        if (!DataLimit.enabled(this)) {
            dataText.setText("制限は切っています。SIM のデータ通信・Wi-Fi に、1 か月・1 日の上限を決められます");
            return;
        }
        StringBuilder sb = new StringBuilder("制限: 入");
        for (DataLimit.Net n : DataLimit.Net.values()) {
            long m = DataLimit.monthLimit(this, n), d = DataLimit.dayLimit(this, n);
            sb.append("\n").append(n.label).append(": 1 か月 ").append(m > 0 ? DataLimit.gb(m) : "なし")
                    .append("・1 日 ").append(d > 0 ? DataLimit.gb(d) : "なし")
                    .append(DataLimit.adjusting(this, n) ? " (使い方で調整)" : "");
            if (!DataLimit.prefs(this).getString(n.key + ".stoppedBy", "").isEmpty()) sb.append(" (⛔ 止めています)");
        }
        dataText.setText(sb.toString());
    }

    private View buildSystemPage() {
        LinearLayout col = column();
        col.addView(heading("擬似 root (root が無い端末用)"));
        col.addView(pseudoRootSwitch());
        col.addView(rootAsPseudoSwitch());
        col.addView(pseudoForSuSwitch());
        col.addView(pseudoAppsBox());
        col.addView(heading("バッテリー最適化モード"));
        powerText = body("");
        col.addView(powerText);
        powerButton = boxButton("", v -> {
            if (PowerSave.on(this)) {
                PowerSave.set(this, false);
                showPower();
                toast("バッテリー最適化モードを切りました");
                return;
            }
            new android.app.AlertDialog.Builder(this)
                    .setTitle("バッテリー最適化モードにしますか?")
                    .setMessage("・タスク マネージャーに残しているもの (窓を閉じても動くタスク・「止めない」のアプリ・"
                            + "スクリプトで始めたもの) をすべて解除します。窓の無いタスクは終了します\n"
                            + "・ダウンロードはできなくなります (追加機能・Wine・ウイルスの定義の更新など)\n"
                            + "・X11・仮想マシンはネットワーク無しで、ウイルス対策はリアルタイム保護とクイックスキャンだけになります")
                    .setPositiveButton("バッテリー最適化モードにする", (d, w) -> {
                        PowerSave.set(this, true);
                        showPower();
                        toast("バッテリー最適化モードにしました");
                    })
                    .setNegativeButton("キャンセル", null)
                    .show();
        });
        col.addView(powerButton);
        col.addView(boxButton("Android の電池の設定を開く", v -> PowerSave.openSystemSettings(this)));
        showPower();

        col.addView(heading("通信量"));
        dataText = body("");
        col.addView(dataText);
        col.addView(boxButton("通信量の設定を開く", v -> startActivity(new Intent(this, DataLimitActivity.class))));

        col.addView(heading("作業領域へのアクセス"));
        col.addView(body("ほかのアプリが、このアプリの作業領域 (files/home) のファイルを直接 読み書きできるようにします。"
                + "Magisk のように、アプリごとに許可します"));
        col.addView(boxButton("作業領域へのアクセスを開く", v -> startActivity(new Intent(this, WorkspaceAccessActivity.class))));

        col.addView(heading("/root と /opt (Linux の場所)"));
        Switch lp = new Switch(this);
        lp.setText("プログラムからも /root と /opt を使う");
        lp.setTextColor(0xFFE5E7EB);
        lp.setTextSize(14);
        lp.setChecked(LinuxPaths.on(this));
        col.addView(lp);
        TextView lpNote = body("Android には無い /root と /opt を、Linux のように使えるようにします。"
                + "/root はアプリの作業領域 (コマンドプロンプトの HOME)、/opt はアプリの中の files/opt です。"
                + "エクスプローラーの一番上 (/) に出ているものと同じです。\n"
                + "オンにすると、コマンドプロンプトで動かすプログラム (Android 用・glibc 用・Box64・CPU エミュレータの QEMU) も、"
                + "cd /root や cat /opt/… のように使えます (補助ライブラリ libbrpath.so が場所を書き換えます)。"
                + "静的リンクのプログラム (busybox など) と Go のプログラムには効きません。Linux 環境 (linux・amd64) の中の "
                + "/root・/opt は、Linux 環境の中のものです。\n"
                + "コマンドプロンプトの動きがおかしくなったときは、オフにしてください。次に開いたコマンドプロンプトから効きます");
        lpNote.setTextSize(12);
        lpNote.setTextColor(0x99FFFFFF);
        col.addView(lpNote);
        lp.setOnCheckedChangeListener((v, on) -> {
            LinuxPaths.set(this, on);
            toast(on ? "次に開いたコマンドプロンプトから、/root と /opt が使えます" : "次に開いたコマンドプロンプトから外れます");
        });

        col.addView(heading("/tmp の実行禁止 (noexec)"));
        Switch noexec = new Switch(this);
        noexec.setText("/tmp を実行禁止にする (noexec・nosuid・nodev)");
        noexec.setTextColor(0xFFE5E7EB);
        noexec.setTextSize(14);
        noexec.setChecked(TmpNoexec.on(this));
        col.addView(noexec);
        TextView noexecNote = body("Linux 環境 (linux・amd64) の /tmp に置いたファイルを、実行できないようにします。"
                + "Linux の「mount -o remount,noexec,nosuid,nodev /tmp」と同じで、root があれば /tmp を実行禁止の"
                + "場所 (メモリ上) にマウントします。root が無い・マウントできないときは、/tmp そのものが使えなくなります"
                + " (一時ファイルは /var/tmp。X11 の画面も使えなくなります)。\n"
                + "「権限の制限」を外したほかのアプリも、/tmp の中のファイルの実行と /tmp のマウントのし直しはできません。"
                + "この設定は、この画面からしか変えられません。オン・オフは、次に linux・X11 を始めたときから効きます"
                + " (動いている X11 は x11 stop で一度止めてください)。sh /tmp/a.sh のように、シェルなどに読ませる"
                + "スクリプトは止められません (Linux の noexec と同じ)");
        noexecNote.setTextSize(12);
        noexecNote.setTextColor(0x99FFFFFF);
        col.addView(noexecNote);
        noexecText = body("");
        noexecText.setTextSize(12);
        noexecText.setTextIsSelectable(true);
        col.addView(noexecText);
        noexec.setOnCheckedChangeListener((v, on) -> {
            TmpNoexec.set(this, on);
            noexecText.setText(on ? "設定しています…" : "外しています…");
            final android.content.Context app = getApplicationContext();
            worker.execute(() -> {
                String why = on ? TmpNoexec.ensure(app) : null;
                if (!on) TmpNoexec.release(app);
                String st = TmpNoexec.status(app);
                ui.post(() -> {
                    noexecText.setText(st);
                    if (why != null) toast(why);
                });
            });
        });
        worker.execute(() -> {
            String st = TmpNoexec.status(getApplicationContext());
            ui.post(() -> noexecText.setText(st));
        });

        col.addView(heading("この端末"));
        infoText = body("");
        infoText.setTextIsSelectable(true);
        col.addView(infoText);

        col.addView(heading("CPU"));
        cpuText = body("計測中…");
        col.addView(cpuText);
        cpuBar = bar();
        col.addView(cpuBar);

        col.addView(heading("メモリ"));
        memText = body("");
        col.addView(memText);
        memBar = bar();
        col.addView(memBar);

        col.addView(heading("ストレージ"));
        storageBox = new LinearLayout(this);
        storageBox.setOrientation(LinearLayout.VERTICAL);
        col.addView(storageBox);
        col.addView(boxButton("エクスプローラーで開く", v -> startActivity(
                new Intent(this, FilesActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))));
        return scrolling(col);
    }

    /** バッテリー最適化モードの表示 */
    private void showPower() {
        boolean on = PowerSave.on(this);
        int pct = PowerSave.batteryPercent(this);
        powerButton.setText(on ? "🔋 入 (押すと切る)" : "切 (押すとバッテリー最適化モードにする)");
        powerButton.setTextColor(on ? 0xFF86EFAC : Color.WHITE);
        powerText.setText((pct >= 0 ? "電池の残り: " + pct + "%\n" : "")
                + (on ? "いまはバッテリー最適化モードです。" : "いまはふつうのモードです。")
                + "\nバッテリー最適化モードでは、電池を長持ちさせるために:\n"
                + "・タスク マネージャーに残すもの (窓を閉じても動くタスク・「止めない」・スクリプトで始めたもの) をすべて解除し、"
                + "新しく登録もできません。常駐の通知も出しません\n"
                + "・ダウンロードはできません。追加機能・Wine・Linux 環境・仮想マシンの ISO・ウイルスの定義の更新など、"
                + "Wi-Fi で使うのがおすすめのものは入れられません (入っているものは使えます・削除もできます)\n"
                + "・X11・仮想マシンは、入っているものをネットワーク無しで使えます\n"
                + "・ウイルス対策は、リアルタイム保護とクイックスキャンだけ (今ある定義で、端末の中だけで調べます)\n"
                + "・タスク マネージャーなどの自動の更新をゆっくりにし、X11・仮想マシンの画面の更新を 1 秒に約 15 回までにします\n\n"
                + "Android のバッテリーの最適化: "
                + (PowerSave.ignoringSystemOptimization(this)
                        ? "このアプリは対象外 (制限なし) です。電池を優先するなら、下のボタンから「最適化」に戻せます"
                        : "このアプリも最適化の対象です (裏では Android が電池を節約します)"));
    }

    private void updateStaticInfo() {
        long up = SystemClock.elapsedRealtime() / 1000;
        infoText.setText("機種: " + Build.MANUFACTURER + " " + Build.MODEL
                + "\nAndroid: " + Build.VERSION.RELEASE + " (API " + Build.VERSION.SDK_INT + ")"
                + "\nCPU の種類: " + Arrays.toString(Build.SUPPORTED_ABIS)
                + "\nチップ: " + Build.HARDWARE
                + "\nカーネル: " + System.getProperty("os.version")
                + "\nroot: " + (!sessionReady ? "確認中" : session.isRoot() ? "あり" : "なし")
                + "\n起動してから: " + (up / 3600) + " 時間 " + (up % 3600 / 60) + " 分");

        ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
        ((ActivityManager) getSystemService(ACTIVITY_SERVICE)).getMemoryInfo(mi);
        long used = mi.totalMem - mi.availMem;
        memText.setText("使用中 " + size(used) + " / 全体 " + size(mi.totalMem)
                + "  (空き " + size(mi.availMem) + ")");
        memBar.setProgress(mi.totalMem > 0 ? (int) (used * 100 / mi.totalMem) : 0);

        storageBox.removeAllViews();
        addStorage("内部ストレージ", Environment.getDataDirectory());
        File[] ext = getExternalFilesDirs(null);
        for (int i = 1; i < ext.length; i++) {
            if (ext[i] != null) addStorage("SD カード", ext[i]);
        }
    }

    private void addStorage(String label, File path) {
        try {
            StatFs fs = new StatFs(path.getPath());
            long total = fs.getTotalBytes(), free = fs.getAvailableBytes();
            if (total <= 0) return;
            storageBox.addView(body(label + ": 使用中 " + size(total - free) + " / 全体 " + size(total)
                    + "  (空き " + size(free) + ")"));
            ProgressBar b = bar();
            b.setProgress((int) ((total - free) * 100 / total));
            storageBox.addView(b);
        } catch (IllegalArgumentException ignored) {
            // 取り外されたなどで調べられない
        }
    }

    // ----------------------------------------------- タスクマネージャーのページ

    private View buildTasksPage() {
        LinearLayout col = column();
        col.addView(heading("実行中のプロセス (CPU を使っている順)"));
        tasksHint = body("計測中…");
        tasksHint.setTextColor(0x99FFFFFF);
        tasksHint.setTextSize(12);
        col.addView(tasksHint);
        tasksBox = new LinearLayout(this);
        tasksBox.setOrientation(LinearLayout.VERTICAL);
        col.addView(tasksBox);
        return scrolling(col);
    }

    /** 一定間隔で CPU とプロセスを測り直す。画面が見えている間だけ動く */
    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            if (!resumed) return;
            updateStaticInfo();
            if (sessionReady) worker.execute(SettingsActivity.this::measure);
            ui.postDelayed(this, PowerSave.interval(REFRESH_MS));
        }
    };

    /** 別スレッドで実行: /proc を読み、前回との差から使用率を求めて画面に反映する */
    private void measure() {
        final ProcStats.Sample now;
        final List<Task> top = new ArrayList<>();
        final int cpu;
        try {
            now = ProcStats.parse(session.exec(ProcStats.COMMAND).output);
            ProcStats.Sample before = lastSample;
            lastSample = now;
            cpu = ProcStats.cpuPercent(before, now);
            double[] pct = ProcStats.procPercent(before, now);
            for (int i = 0; i < now.procs.size(); i++) {
                ProcStats.Proc p = now.procs.get(i);
                Task t = new Task();
                t.pid = p.pid;
                t.name = p.name;
                t.cpu = pct[i];
                t.bytes = p.rssPages * pageSize;
                top.add(t);
            }
            Collections.sort(top, (a, b) -> a.cpu != b.cpu ? Double.compare(b.cpu, a.cpu)
                    : Long.compare(b.bytes, a.bytes));
            while (top.size() > TOP_PROCESSES) top.remove(top.size() - 1);
            fillNames(top);
        } catch (IOException e) {
            return;
        }
        ui.post(() -> showMeasurement(cpu, now.procs.size(), top));
    }

    /** 上位のプロセスだけ、短い名前の代わりにコマンドライン (アプリならパッケージ名) を調べる */
    private void fillNames(List<Task> top) throws IOException {
        if (top.isEmpty()) return;
        StringBuilder pids = new StringBuilder();
        for (Task t : top) pids.append(' ').append(t.pid);
        RootSession.Result r = session.exec("for p in" + pids + "; do tr '\\0' ' ' "
                + "< /proc/$p/cmdline 2>/dev/null | head -c 70; echo; done");
        String[] lines = r.output.split("\n", -1);
        for (int i = 0; i < top.size() && i < lines.length; i++) {
            String name = lines[i].trim();
            if (!name.isEmpty()) top.get(i).name = name;
        }
    }

    private void showMeasurement(int cpu, int processCount, List<Task> top) {
        int cores = Runtime.getRuntime().availableProcessors();
        if (cpu < 0) {
            cpuText.setText("コア数: " + cores + "\n使用率: "
                    + (session.isRoot() ? "計測中…" : "取得できません (root が必要です)"));
            cpuBar.setProgress(0);
        } else {
            cpuText.setText("コア数: " + cores + "\n使用率: " + cpu + " %");
            cpuBar.setProgress(cpu);
        }
        tasksHint.setText("プロセス数: " + processCount + "  ·  タップで終了できます"
                + (session.isRoot() ? "" : "  ·  root が無いためこのアプリの分だけ表示"));
        tasksBox.removeAllViews();
        for (final Task t : top) {
            TextView row = body(String.format(Locale.US, "%5.1f %%  %8s   %s  (PID %d)",
                    t.cpu, size(t.bytes), t.name, t.pid));
            row.setTypeface(Typeface.MONOSPACE);
            row.setTextSize(12);
            row.setPadding(0, dp(9), 0, dp(9));
            row.setOnClickListener(v -> confirmKill(t));
            tasksBox.addView(row);
        }
    }

    private void confirmKill(final Task t) {
        new AlertDialog.Builder(this)
                .setTitle("プロセスを終了")
                .setMessage(t.name + "\nPID " + t.pid + "\n\nシステムのプロセスを終了すると、"
                        + "画面が固まったり端末が再起動したりすることがあります。")
                .setPositiveButton("終了", (d, w) -> kill(t, false))
                .setNeutralButton("強制終了", (d, w) -> kill(t, true))
                .setNegativeButton("キャンセル", null)
                .show();
    }

    private void kill(final Task t, final boolean force) {
        worker.execute(() -> {
            String msg;
            try {
                RootSession.Result r = session.exec("kill " + (force ? "-9 " : "") + t.pid);
                msg = r.ok() ? "終了を送りました: " + t.name : "終了できませんでした: " + r.output;
            } catch (IOException e) {
                msg = e.getMessage();
            }
            final String m = msg;
            ui.post(() -> toast(m));
        });
    }

    // ----------------------------------------------------- プログラムのページ

    private View buildProgramsPage() {
        LinearLayout col = column();
        col.addView(heading("インストール"));
        col.addView(boxButton("実行ファイル (exe) をインストール",
                v -> openTerminal(MainActivity.ACTION_PICK_EXEC)));
        col.addView(boxButton("Android アプリ (APK) をインストール",
                v -> openTerminal(MainActivity.ACTION_PICK_APK)));
        col.addView(heading("インストール済みの実行ファイル"));
        programsBox = new LinearLayout(this);
        programsBox.setOrientation(LinearLayout.VERTICAL);
        col.addView(programsBox);
        col.addView(heading("Android アプリ"));
        col.addView(boxButton("Android アプリをアンインストール…", v -> chooseAppToUninstall()));
        col.addView(boxButton("Android アプリを強制終了…", v -> chooseAppToForceStop()));
        return scrolling(col);
    }

    private void openTerminal(String action) {
        MainActivity.setPending(action, null, null);
        startActivity(new Intent(this, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    /** 自動操作と画面上の表示に必要な許可が、いまどうなっているか */
    private void refreshControlStatus() {
        if (controlStatus == null) return;
        boolean overlay = Settings.canDrawOverlays(this);
        boolean a11y = BrAccessibilityService.get() != null;
        controlStatus.setText((overlay ? "✔" : "✖") + " 他のアプリの上に重ねて表示: "
                + (overlay ? "許可済み" : "未許可") + "\n" + (a11y ? "✔" : "✖") + " ユーザー補助: "
                + (a11y ? "有効" : "無効 (root が使える端末では、無効でもタップは動きます)"));
        controlStatus.setTextColor(overlay && a11y ? 0xFF4ADE80 : 0xFFFACC15);
    }

    /** 検知に追加してある YARA ルールの一覧 */
    private void refreshYara() {
        if (yaraBox == null) return;
        yaraBox.removeAllViews();
        for (final File f : Yara.rules(this)) {
            LinearLayout row = new LinearLayout(this);
            row.setGravity(android.view.Gravity.CENTER_VERTICAL);
            row.addView(body(f.getName() + "\n" + size(f.length())),
                    new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            Button remove = flatButton("外す", v -> {
                f.delete();
                refreshYara();
            });
            remove.setTextColor(0xFFF87171);
            row.addView(remove);
            yaraBox.addView(row);
        }
    }

    private void refreshPrograms() {
        programsBox.removeAllViews();
        File[] files = new File(getFilesDir(), "bin").listFiles();
        if (files == null || files.length == 0) {
            programsBox.addView(body("まだありません。上のボタンからインストールできます。"));
            return;
        }
        Arrays.sort(files);
        for (final File f : files) {
            // glibc 用は bin 側が小さな起動スクリプトなので、本体の大きさを表示する
            final File real = new File(new File(getFilesDir(), "glibc-bin"), f.getName());
            // 圧縮ファイルから展開したものは、展開先の一式の大きさを表示する
            final File pkg = Archive.pkgDir(getFilesDir(), f.getName());
            long bytes = pkg.isDirectory() ? Archive.treeSize(pkg)
                    : real.isFile() ? real.length() : f.length();
            LinearLayout row = new LinearLayout(this);
            row.setGravity(android.view.Gravity.CENTER_VERTICAL);
            TextView name = body(f.getName() + "\n" + size(bytes) + (pkg.isDirectory() ? "  ·  圧縮ファイルから展開"
                    : real.isFile() ? "  ·  glibc 用" : ""));
            row.addView(name, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            Button remove = flatButton("アンインストール", v -> new AlertDialog.Builder(this)
                    .setTitle("アンインストール")
                    .setMessage(f.getName() + " を削除します。デスクトップのアイコンも消えます。")
                    .setPositiveButton("アンインストール", (d, w) -> {
                        real.delete();
                        new File(Emu.binDir(this), f.getName()).delete();
                        Icons.delete(this, f.getName());
                        Archive.deletePackage(getFilesDir(), f.getName());
                        f.delete();
                        refreshPrograms();
                    })
                    .setNegativeButton("キャンセル", null)
                    .show());
            remove.setTextColor(0xFFF87171);
            row.addView(remove);
            row.setPadding(0, dp(6), 0, dp(6));
            programsBox.addView(row);
        }
    }

    /** 利用者が入れた Android アプリ (システムアプリ以外) の一覧から選んで削除する */
    private void chooseAppToUninstall() {
        final PackageManager pm = getPackageManager();
        final List<String[]> apps = new ArrayList<>(); // {表示名, パッケージ名}
        for (ApplicationInfo ai : pm.getInstalledApplications(0)) {
            if ((ai.flags & ApplicationInfo.FLAG_SYSTEM) != 0) continue;
            if (ai.packageName.equals(getPackageName())) continue;
            apps.add(new String[]{String.valueOf(ai.loadLabel(pm)), ai.packageName});
        }
        if (apps.isEmpty()) {
            toast("アンインストールできるアプリが見つかりません");
            return;
        }
        Collections.sort(apps, (a, b) -> a[0].compareToIgnoreCase(b[0]));
        String[] labels = new String[apps.size()];
        for (int i = 0; i < labels.length; i++) labels[i] = apps.get(i)[0] + "\n" + apps.get(i)[1];
        new AlertDialog.Builder(this)
                .setTitle("アンインストールするアプリ")
                .setItems(labels, (d, which) -> uninstallApp(apps.get(which)[0], apps.get(which)[1]))
                .setNegativeButton("閉じる", null)
                .show();
    }

    /** 強制終了するアプリを選んでもらう */
    private void chooseAppToForceStop() {
        final PackageManager pm = getPackageManager();
        final List<String[]> apps = new ArrayList<>(); // {表示名, パッケージ名}
        for (ApplicationInfo ai : pm.getInstalledApplications(0)) {
            if (ai.packageName.equals(getPackageName())) continue;
            // 起動できるアプリだけを並べる (システムの部品を誤って止めないように)
            if (pm.getLaunchIntentForPackage(ai.packageName) == null) continue;
            apps.add(new String[]{String.valueOf(ai.loadLabel(pm)), ai.packageName});
        }
        if (apps.isEmpty()) {
            toast("アプリが見つかりません");
            return;
        }
        Collections.sort(apps, (a, b) -> a[0].compareToIgnoreCase(b[0]));
        String[] labels = new String[apps.size()];
        for (int i = 0; i < labels.length; i++) labels[i] = apps.get(i)[0] + "\n" + apps.get(i)[1];
        new AlertDialog.Builder(this)
                .setTitle("強制終了するアプリ")
                .setItems(labels, (d, which) -> forceStopApp(apps.get(which)[0], apps.get(which)[1]))
                .setNegativeButton("キャンセル", null)
                .show();
    }

    /**
     * アプリを強制終了する。root があればその場で止める。無ければ Android の「アプリ情報」を開き、
     * そこの「強制停止」を押してもらう (root なしでは、ほかのアプリを止める手段がそれしか無い)。
     */
    private void forceStopApp(final String label, final String pkg) {
        if (!sessionReady || !session.isRoot()) {
            toast("root が無いため、次の画面の「強制停止」を押してください");
            try {
                startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                        Uri.parse("package:" + pkg)));
            } catch (ActivityNotFoundException e) {
                toast("アプリ情報を開けませんでした");
            }
            return;
        }
        worker.execute(() -> {
            String msg;
            try {
                RootSession.Result r = session.exec("am force-stop " + RootSession.sq(pkg));
                msg = r.ok() ? "強制終了しました: " + label : "失敗しました: " + r.output;
            } catch (IOException e) {
                msg = e.getMessage();
            }
            final String m = msg;
            ui.post(() -> toast(m));
        });
    }

    private void uninstallApp(final String label, final String pkg) {
        if (!sessionReady || !session.isRoot()) {
            // root が無ければ Android 標準の確認画面に任せる
            try {
                startActivity(new Intent(Intent.ACTION_DELETE, Uri.parse("package:" + pkg)));
            } catch (ActivityNotFoundException e) {
                toast("アンインストール画面を開けませんでした");
            }
            return;
        }
        new AlertDialog.Builder(this)
                .setTitle("アンインストール")
                .setMessage(label + "\n" + pkg + "\n\nアプリとそのデータを削除します。元に戻せません。")
                .setPositiveButton("アンインストール", (d, w) -> worker.execute(() -> {
                    String msg;
                    try {
                        RootSession.Result r = session.exec("pm uninstall " + RootSession.sq(pkg));
                        msg = r.ok() && r.output.contains("Success")
                                ? "アンインストールしました: " + label
                                : "失敗しました: " + r.output;
                    } catch (IOException e) {
                        msg = e.getMessage();
                    }
                    final String m = msg;
                    ui.post(() -> toast(m));
                }))
                .setNegativeButton("キャンセル", null)
                .show();
    }

    // ------------------------------------------------------- 個人設定のページ

    private View buildPersonalPage() {
        LinearLayout col = column();
        col.addView(heading("デスクトップの壁紙"));
        LinearLayout colors = new LinearLayout(this);
        for (int i = 0; i < Prefs.WALLPAPERS.length; i++) {
            final int index = i;
            Object[] w = Prefs.WALLPAPERS[i];
            Button b = flatButton((String) w[0], v -> {
                Prefs.setWallpaper(this, index);
                toast("壁紙を「" + Prefs.WALLPAPERS[index][0] + "」にしました");
            });
            GradientDrawable bg = new GradientDrawable(GradientDrawable.Orientation.TL_BR,
                    new int[]{(Integer) w[1], (Integer) w[2], (Integer) w[3]});
            bg.setCornerRadius(dp(8));
            b.setBackground(bg);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, dp(48));
            lp.rightMargin = dp(8);
            colors.addView(b, lp);
        }
        HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.setHorizontalScrollBarEnabled(false);
        hs.addView(colors);
        col.addView(hs);

        col.addView(heading("セキュリティ"));
        Switch scan = new Switch(this);
        scan.setText("実行ファイルを開くときに検査する");
        scan.setTextColor(0xFFE5E7EB);
        scan.setTextSize(14);
        scan.setChecked(Prefs.scanEnabled(this));
        scan.setOnCheckedChangeListener((v, on) -> Prefs.setScanEnabled(this, on));
        col.addView(scan);
        TextView note = body("端末を壊したりデータを消したりする操作の記述がないか調べ、見つかれば赤い警告画面で"
                + "実行を止めます。記述を探すだけの簡易検査なので、すべての危険を見つけられるわけではなく、"
                + "安全なツールを危険と判定することもあります。");
        note.setTextSize(12);
        note.setTextColor(0x99FFFFFF);
        col.addView(note);
        TextView yaraNote = body("YARA ルール (.yar) を追加すると、上の検査でそのルールも使います。"
                + "ルールに一致したファイルは、同じ赤い警告画面で実行を止めます。");
        yaraNote.setTextSize(12);
        yaraNote.setTextColor(0x99FFFFFF);
        col.addView(yaraNote);
        yaraBox = new LinearLayout(this);
        yaraBox.setOrientation(LinearLayout.VERTICAL);
        col.addView(yaraBox);
        col.addView(boxButton("YARA ルール (.yar) を追加",
                v -> openTerminal(MainActivity.ACTION_PICK_EXEC)));

        col.addView(rmGuardSwitch());

        col.addView(heading("自動操作と画面上の表示"));
        Switch control = new Switch(this);
        control.setText("プログラムからの br コマンドを許可する");
        control.setTextColor(0xFFE5E7EB);
        control.setTextSize(14);
        control.setChecked(Prefs.controlEnabled(this));
        control.setOnCheckedChangeListener((v, on) -> {
            Prefs.setControlEnabled(this, on);
            if (!on) {
                Control.stopAll(this);
            } else if (android.os.Build.VERSION.SDK_INT >= 33) {
                // 動いているあいだに出す通知の許可 (断られても機能は動く)
                requestPermissions(new String[]{android.Manifest.permission.POST_NOTIFICATIONS}, 2);
            }
        });
        col.addView(control);
        TextView controlNote = body("オンにすると、実行したプログラムが br コマンドで、ほかのアプリの上に文字を出したり"
                + " (通信速度の表示など)、画面のボタンを探して押したり (自動操作) できます。"
                + "ほかのアプリを勝手に操作できる強い機能なので、信頼できるプログラムを動かすときだけ"
                + "オンにしてください。使い方はコマンドプロンプトで br help。");
        controlNote.setTextSize(12);
        controlNote.setTextColor(0x99FFFFFF);
        col.addView(controlNote);
        controlStatus = body("");
        controlStatus.setTextSize(12);
        col.addView(controlStatus);
        col.addView(boxButton("「他のアプリの上に重ねて表示」を許可 (画面上の表示に必要)", v -> {
            try {
                startActivity(new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION,
                        Uri.parse("package:" + getPackageName())));
            } catch (ActivityNotFoundException e) {
                openSystem(Settings.ACTION_MANAGE_OVERLAY_PERMISSION);
            }
        }));
        col.addView(boxButton("ユーザー補助を有効にする (画面の読み取りとタップに必要)", v -> {
            toast("一覧の「Bionic Runner 自動操作」をオンにしてください。押せないときは、アプリ情報の右上 ⋮ →"
                    + "「制限付き設定を許可」を先に行ってください");
            openSystem(Settings.ACTION_ACCESSIBILITY_SETTINGS);
        }));
        col.addView(boxButton("画面上の表示をすべて消して停止", v -> {
            Control.stopAll(this);
            toast("停止しました");
        }));

        col.addView(heading("x86_64 の実行方法"));
        TextView x86Note = body("PC 用 (x86_64) の Linux のプログラムを動かす方法です。Box64 は x86_64 の命令を ARM の"
                + "命令に変換しながら動かすので、QEMU (CPU エミュレータ) より速く動きます。Box64 がこの端末で"
                + "動かないとき (ページサイズが 16KB の端末など) は、自動で QEMU に切り替えます。"
                + "32bit の x86 (i386) などは、どれを選んでも QEMU です。");
        x86Note.setTextSize(12);
        x86Note.setTextColor(0x99FFFFFF);
        col.addView(x86Note);
        android.widget.RadioGroup x86 = new android.widget.RadioGroup(this);
        String cur = Box64.mode(this);
        for (int i = 0; i < Box64.MODES.length; i++) {
            android.widget.RadioButton rb = new android.widget.RadioButton(this);
            rb.setText(Box64.MODE_LABELS[i]);
            rb.setTextColor(0xFFE5E7EB);
            rb.setId(View.generateViewId());
            rb.setChecked(Box64.MODES[i].equals(cur));
            final String mode = Box64.MODES[i];
            rb.setOnClickListener(v -> {
                try {
                    Box64.setMode(this, mode);
                } catch (java.io.IOException e) {
                    toast("保存できませんでした: " + e.getMessage());
                }
            });
            x86.addView(rb);
        }
        col.addView(x86);
        String probe = Box64.available(this) ? Box64.probeResult(this) : null;
        TextView x86State = body(!Box64.available(this)
                ? "Box64 はこの APK に入っていません (fetch-box64.sh を実行してビルドした APK に入ります)。QEMU で動かします。"
                : probe == null ? "Box64: 入っています (この端末で動くかは、初めて x86_64 のプログラムを実行するときに確かめます)"
                : "Box64: " + probe);
        x86State.setTextSize(12);
        col.addView(x86State);
        col.addView(boxButton("速度を比べる (ネイティブ・Box64・QEMU)", v -> SpeedTest.start(this)));
        TextView benchNote = body("同梱のベンチマークで、整数の計算・メモリの読み書き・libc の関数・起動の速さを"
                + "測り、表で出します。ネイティブ版は同じソースを mkexe (tcc) でビルドします (初回は約 2MB を"
                + "ダウンロード)。全部で 1〜数分かかります。");
        benchNote.setTextSize(12);
        benchNote.setTextColor(0x99FFFFFF);
        col.addView(benchNote);
        if (Box64.available(this)) {
            col.addView(boxButton("Box64 が動くか、次の実行でもう一度確かめる", v -> {
                Box64.resetProbe(this);
                toast("次に x86_64 のプログラムを実行するときに、もう一度確かめます");
            }));
        }

        col.addView(heading("Android の設定"));
        col.addView(boxButton("ホームアプリの切り替え", v -> openSystem(Settings.ACTION_HOME_SETTINGS)));
        col.addView(boxButton("Android の設定を開く", v -> openSystem(Settings.ACTION_SETTINGS)));

        col.addView(heading("オープンソースのライセンス"));
        col.addView(boxButton("このアプリに入っているオープンソースのソフトウェア", v -> showLicenses()));

        col.addView(heading("このアプリについて"));
        String version = "";
        try {
            version = getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (PackageManager.NameNotFoundException ignored) {
            // 自分自身なので起こらない
        }
        col.addView(body("Bionic Runner " + version));
        return scrolling(col);
    }

    private void openSystem(String action) {
        try {
            startActivity(new Intent(action));
        } catch (ActivityNotFoundException e) {
            toast("開けませんでした");
        }
    }

    /** 同梱しているオープンソースのソフトウェアと、そのライセンス */
    private void showLicenses() {
        StringBuilder sb = new StringBuilder();
        sb.append("このアプリは、次のオープンソースのソフトウェアを同梱・利用しています。\n\n");
        String[][] list = {
                {"Box64", "MIT License (Copyright (c) 2020 ptitSeb)", "https://github.com/ptitSeb/box64"},
                {"Wine " + Wine.VERSION + " (「追加機能」から入れたときだけ。Debian の配布物)",
                        "GNU LGPL v2.1 以降 (Copyright (c) Wine の作者たち)",
                        "ソース: https://dl.winehq.org/wine/source/10.0/\n"
                                + "  Debian のソース: https://sources.debian.org/src/wine/" + Wine.VERSION + "/"},
                {"QEMU", "GNU GPL v2", "https://www.qemu.org/"},
                {"glibc", "GNU LGPL v2.1 以降", "https://www.gnu.org/software/libc/"},
                {"SDL2 / SDL2_image / SDL2_mixer / SDL2_ttf", "zlib License", "https://www.libsdl.org/"},
                {"GNU bash", "GNU GPL v3", "https://www.gnu.org/software/bash/"},
                {"curl", "curl License (MIT 系)", "https://curl.se/"},
                {"Mbed TLS", "Apache License 2.0", "https://www.trustedfirmware.org/projects/mbed-tls/"},
                {"7-Zip", "GNU LGPL v2.1 (一部 BSD 3-clause・unRAR の制限付き)", "https://www.7-zip.org/"},
                {"YARA", "BSD 3-Clause License", "https://virustotal.github.io/yara/"},
                {"ClamAV", "GNU GPL v2", "https://www.clamav.net/"},
                {"TCC (Tiny C Compiler)", "GNU LGPL v2.1", "https://bellard.org/tcc/"},
                {"PRoot (Termux 版)", "GNU GPL v2", "https://github.com/termux/proot"},
                {"talloc", "GNU LGPL v3", "https://talloc.samba.org/"},
                {"Lua", "MIT License", "https://www.lua.org/"},
                {"MicroPython", "MIT License", "https://micropython.org/"},
                {"TypeScript", "Apache License 2.0", "https://www.typescriptlang.org/"},
                {"Swift " + SwiftToolchain.VERSION + " (「追加機能」から入れたときだけ。swift.org の配布物)",
                        "Apache License 2.0 (Runtime Library Exception 付き。Copyright (c) Apple Inc. と Swift の作者たち)",
                        "https://github.com/swiftlang/swift"},
                {"PowerShell " + PowerShell.VERSION + " と .NET (「追加機能」から入れたときだけ。Microsoft の配布物)",
                        "MIT License (Copyright (c) Microsoft Corporation)", "https://github.com/PowerShell/PowerShell"},
                {"OpenSSL・ICU (PowerShell と一緒に入れる Debian の部品)",
                        "OpenSSL: Apache License 2.0 / ICU: Unicode License v3", "https://www.openssl.org/ ・ https://icu.unicode.org/"},
        };
        for (String[] l : list) sb.append("■ ").append(l[0]).append("\n  ").append(l[1]).append("\n  ").append(l[2]).append("\n\n");
        sb.append("─── Box64 のライセンス全文 ───\n").append(BOX64_LICENSE);
        // Wine (と glibc・7-Zip・TCC) のライセンス GNU LGPL v2.1 の全文
        try (java.io.InputStream in = getAssets().open("licenses/LGPL-2.1.txt")) {
            sb.append("\n─── Wine などのライセンス (GNU LGPL v2.1) 全文 ───\n")
                    .append(new String(Icons.readAll(in), java.nio.charset.StandardCharsets.UTF_8));
        } catch (java.io.IOException ignored) {
            // 読めなければ一覧だけ出す
        }
        TextView t = body(sb.toString());
        t.setTextSize(12);
        t.setTextIsSelectable(true);
        android.widget.ScrollView sv = new android.widget.ScrollView(this);
        sv.setPadding(dp(16), dp(8), dp(16), dp(8));
        sv.addView(t);
        new android.app.AlertDialog.Builder(this)
                .setTitle("オープンソースのライセンス")
                .setView(sv)
                .setPositiveButton("閉じる", null)
                .show();
    }

    private static final String BOX64_LICENSE = "MIT License\n\n"
            + "Copyright (c) 2020 ptitSeb\n\n"
            + "Permission is hereby granted, free of charge, to any person obtaining a copy of this software and "
            + "associated documentation files (the \"Software\"), to deal in the Software without restriction, "
            + "including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, "
            + "and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, "
            + "subject to the following conditions:\n\n"
            + "The above copyright notice and this permission notice shall be included in all copies or substantial "
            + "portions of the Software.\n\n"
            + "THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT "
            + "LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO "
            + "EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER "
            + "IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR "
            + "THE USE OR OTHER DEALINGS IN THE SOFTWARE.\n";
}
