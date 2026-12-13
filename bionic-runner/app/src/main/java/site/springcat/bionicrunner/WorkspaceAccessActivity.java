package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Map;

/**
 * 設定 → 作業領域へのアクセス。ほかのアプリに作業領域 (files/home) を使わせるかを、アプリごとに決める
 * (Magisk の「スーパーユーザー」の一覧のような画面)。記録と、アプリを作る人向けの使い方も出す。
 */
public class WorkspaceAccessActivity extends Activity {

    private LinearLayout col;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setTitle("作業領域へのアクセス");
        ScrollView sv = new ScrollView(this);
        sv.setBackgroundColor(0xFF111827);
        col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(16), dp(8), dp(16), dp(24));
        sv.addView(col);
        setContentView(sv);
    }

    @Override
    protected void onResume() {
        super.onResume();
        rebuild();
    }

    private int dp(float v) {
        return GameKeys.dp(this, v);
    }

    private Button button(String label, View.OnClickListener l) {
        Button b = new Button(this, null, android.R.attr.borderlessButtonStyle);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(14);
        b.setTextColor(Color.WHITE);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xFF1F2937);
        bg.setCornerRadius(dp(8));
        bg.setStroke(dp(1), 0x33FFFFFF);
        b.setBackground(bg);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(46));
        lp.topMargin = dp(8);
        b.setLayoutParams(lp);
        b.setOnClickListener(l);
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

    private TextView body(String text, int color, float size) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextColor(color);
        t.setTextSize(size);
        t.setLineSpacing(0, 1.2f);
        return t;
    }

    private static String what(String g) {
        return WorkspaceAccess.RW.equals(g) ? "✅ 読み書き" : WorkspaceAccess.READ.equals(g) ? "👁 読み取りだけ" : "⛔ 拒否";
    }

    private void rebuild() {
        col.removeAllViews();
        boolean on = WorkspaceAccess.enabled(this);
        col.addView(heading("ほかのアプリからのアクセス"));
        col.addView(body("ほかのアプリが、このアプリの作業領域 (エクスプローラーの「アプリの作業領域」= files/home) の"
                + "ファイルを直接 読み書きできるようにします。Magisk のスーパーユーザーのように、アプリごとに許可します。"
                + "初めてのアプリが使おうとすると確認の画面が出ます (20 秒 決めなければ拒否)。\n"
                + "「.」で始まる隠しファイル (シェルの設定など) は、ほかのアプリには見せません。", 0xFFCBD5E1, 14));
        Button main = button(on ? "🔓 受け付ける (押すと止める)" : "止めている (押すと受け付ける)", v -> {
            WorkspaceAccess.setEnabled(this, !on);
            rebuild();
        });
        main.setTextColor(on ? 0xFF86EFAC : Color.WHITE);
        col.addView(main);
        if (on) {
            col.addView(body("Android の「ファイル」アプリや、ファイルを選ぶ画面の一覧に「Bionic Runner」として出ます。",
                    0xFF94A3B8, 12));
        }

        // 確認の画面を出すための許可
        boolean overlay = Build.VERSION.SDK_INT < 23 || Settings.canDrawOverlays(this);
        col.addView(heading("確認の画面"));
        col.addView(body(overlay ? "✅ ほかのアプリを使っている最中でも、確認の画面を出せます"
                : "⚠ 「ほかのアプリの上に重ねて表示」の許可が無いため、確認の画面をすぐには出せません。"
                + "その場合は通知で知らせ、その回は拒否します (通知から許可を決められます)", 0xFFE5E7EB, 14));
        if (!overlay) {
            col.addView(button("「ほかのアプリの上に重ねて表示」を許可する", v -> {
                try {
                    startActivity(new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:" + getPackageName())));
                } catch (RuntimeException e) {
                    Toast.makeText(this, "設定を開けません", Toast.LENGTH_SHORT).show();
                }
            }));
        }

        // アプリの一覧
        Map<String, String> gs = WorkspaceAccess.grants(this);
        col.addView(heading("アプリ (" + gs.size() + ")"));
        if (gs.isEmpty()) col.addView(body("まだありません", 0xFF94A3B8, 14));
        for (Map.Entry<String, String> e : gs.entrySet()) {
            final String pkg = e.getKey();
            Button b = button(WorkspaceAccess.label(this, pkg) + "  " + what(e.getValue()), v -> change(pkg));
            b.setTextColor(WorkspaceAccess.DENY.equals(e.getValue()) ? 0xFFFCA5A5 : 0xFF86EFAC);
            col.addView(b);
        }
        col.addView(button("＋ アプリを選んで先に決める", v -> addApp()));

        // 記録
        List<String[]> log = WorkspaceAccess.log(this, 40);
        col.addView(heading("記録 (新しい順)"));
        if (log.isEmpty()) {
            col.addView(body("まだありません", 0xFF94A3B8, 14));
        } else {
            StringBuilder sb = new StringBuilder();
            for (String[] l : log) {
                sb.append(l[0]).append("  ").append(WorkspaceAccess.label(this, l[1])).append("  ").append(l[2])
                        .append(l[3].isEmpty() ? "" : " " + l[3]).append(" → ").append(l[4]).append('\n');
            }
            TextView t = body(sb.toString().trim(), 0xFFCBD5E1, 12);
            t.setTextIsSelectable(true);
            col.addView(t);
            col.addView(button("記録を消す", v -> {
                WorkspaceAccess.clearLog(this);
                rebuild();
            }));
        }

        // アプリを作る人向け
        col.addView(heading("アプリを作る人へ (使い方)"));
        TextView code = body("1. 許可をもらう (確認の画面が出て、許可されると作業領域の URI が返る):\n\n"
                + "Intent i = new Intent(\"" + WorkspaceAccess.ACTION_REQUEST + "\");\n"
                + "// 読み取りだけなら: i.putExtra(\"" + WorkspaceAccess.EXTRA_READ_ONLY + "\", true);\n"
                + "startActivityForResult(i, 1);\n\n"
                + "2. 受け取る:\n\n"
                + "protected void onActivityResult(int req, int res, Intent data) {\n"
                + "  if (req == 1 && res == RESULT_OK) {\n"
                + "    Uri tree = data.getData();\n"
                + "    getContentResolver().takePersistableUriPermission(tree,\n"
                + "        Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);\n"
                + "    // 保存しておけば、次からは聞かずに使える\n"
                + "  }\n"
                + "}\n\n"
                + "3. 保存する (ふつうの Storage Access Framework と同じ):\n\n"
                + "Uri dir = DocumentsContract.buildDocumentUriUsingTree(tree,\n"
                + "    DocumentsContract.getTreeDocumentId(tree));\n"
                + "Uri file = DocumentsContract.createDocument(getContentResolver(), dir,\n"
                + "    \"text/plain\", \"memo.txt\");\n"
                + "try (OutputStream os = getContentResolver().openOutputStream(file)) {\n"
                + "  os.write(\"こんにちは\".getBytes(StandardCharsets.UTF_8));\n"
                + "}\n\n"
                + "・ファイルを選ぶ画面 (ACTION_CREATE_DOCUMENT・ACTION_OPEN_DOCUMENT_TREE など) で「Bionic Runner」を"
                + "選んでもよい (読み書きのときに、同じ確認の画面が出る)\n"
                + "・確認の画面の答えを待つあいだ (最大 20 秒) 呼び出しが止まるので、読み書きは画面のスレッド以外で\n"
                + "・許可を取り消されると SecurityException になる\n"
                + "・ツリーの URI: " + WorkspaceAccess.treeUri(), 0xFFE5E7EB, 12);
        code.setTypeface(Typeface.MONOSPACE);
        code.setTextIsSelectable(true);
        col.addView(code);
    }

    private void change(final String pkg) {
        String[] items = {"✅ 読み書きを許可", "👁 読み取りだけ許可", "⛔ 拒否", "🗑 決めたことを消す (次に使うときにまた聞く)"};
        new AlertDialog.Builder(this)
                .setTitle(WorkspaceAccess.label(this, pkg) + "\n" + pkg)
                .setItems(items, (d, which) -> {
                    switch (which) {
                        case 0: WorkspaceAccess.setGrant(this, pkg, WorkspaceAccess.RW, 0); break;
                        case 1: WorkspaceAccess.setGrant(this, pkg, WorkspaceAccess.READ, 0); revoke(pkg, true); break;
                        case 2: WorkspaceAccess.setGrant(this, pkg, WorkspaceAccess.DENY, 0); revoke(pkg, false); break;
                        default: WorkspaceAccess.forget(this, pkg); revoke(pkg, false); break;
                    }
                    rebuild();
                })
                .setNegativeButton("閉じる", null)
                .show();
    }

    /** 渡してあった URI の権限も取り消す (keepRead なら読み取りは残す) */
    private void revoke(String pkg, boolean keepRead) {
        if (Build.VERSION.SDK_INT < 26) return;
        try {
            revokeUriPermission(pkg, WorkspaceAccess.treeUri(), keepRead ? Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                    : Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        } catch (RuntimeException ignored) {
            // 渡していなかった
        }
    }

    private void addApp() {
        final PackageManager pm = getPackageManager();
        final List<String[]> apps = new ArrayList<>();
        for (ApplicationInfo ai : pm.getInstalledApplications(0)) {
            if (ai.packageName.equals(getPackageName())) continue;
            if (pm.getLaunchIntentForPackage(ai.packageName) == null) continue;
            apps.add(new String[]{String.valueOf(ai.loadLabel(pm)), ai.packageName});
        }
        Collections.sort(apps, (a, b) -> a[0].compareToIgnoreCase(b[0]));
        String[] labels = new String[apps.size()];
        for (int i = 0; i < labels.length; i++) labels[i] = apps.get(i)[0] + "\n" + apps.get(i)[1];
        new AlertDialog.Builder(this)
                .setTitle("アプリを選ぶ")
                .setItems(labels, (d, which) -> change(apps.get(which)[1]))
                .setNegativeButton("キャンセル", null)
                .show();
    }
}
