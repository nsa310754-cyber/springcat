package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.os.Bundle;
import android.os.CountDownTimer;
import android.view.Gravity;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.TextView;

/**
 * 作業領域へのアクセスの確認の画面 (Magisk の「スーパーユーザーのリクエスト」のようなもの)。
 *
 * 開き方は 2 つ:
 * - ほかのアプリが {@link WorkspaceAccess#ACTION_REQUEST} を startActivityForResult で開く。許可したら、
 *   作業領域のツリーの URI を、読み書き (または読み取り) の権限付きで返す
 * - このアプリが、許可を決めていないアプリから読み書きされたときに開く (EXTRA_PACKAGE)
 */
public class WorkspaceGrantActivity extends Activity {

    static final String EXTRA_PACKAGE = "pkg";
    static final String EXTRA_WRITE = "write";

    private String pkg;
    private boolean fromRequest, decided;
    private CountDownTimer timer;
    private AlertDialog dialog;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        fromRequest = WorkspaceAccess.ACTION_REQUEST.equals(getIntent().getAction());
        boolean write;
        if (fromRequest) {
            // 求めたアプリは Android が教えてくれる (startActivityForResult で開いたときだけ)
            pkg = getCallingPackage();
            write = !getIntent().getBooleanExtra(WorkspaceAccess.EXTRA_READ_ONLY, false);
            if (pkg == null) {
                new AlertDialog.Builder(this)
                        .setTitle("作業領域へのアクセス")
                        .setMessage("どのアプリからのお願いか分かりません。アプリは startActivityForResult で開いてください")
                        .setPositiveButton("閉じる", (d, w) -> finish())
                        .setOnCancelListener(d -> finish())
                        .show();
                return;
            }
            if (!WorkspaceAccess.enabled(this)) {
                setResult(RESULT_CANCELED);
                finish();
                return;
            }
            // もう決めてあれば聞かない (Magisk と同じ)
            String g = WorkspaceAccess.grant(this, pkg);
            if (g != null) {
                if (WorkspaceAccess.allows(g, write)) result(g);
                else setResult(RESULT_CANCELED);
                WorkspaceAccess.log(this, pkg, "許可のお願い", "", WorkspaceAccess.allows(g, write) ? "許可 (決めてある)" : "拒否 (決めてある)");
                finish();
                return;
            }
        } else {
            pkg = getIntent().getStringExtra(EXTRA_PACKAGE);
            write = getIntent().getBooleanExtra(EXTRA_WRITE, true);
            if (pkg == null) {
                finish();
                return;
            }
        }
        show(write);
    }

    private void show(boolean write) {
        int p = GameKeys.dp(this, 16);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(p, p, p, 0);
        LinearLayout head = new LinearLayout(this);
        head.setGravity(Gravity.CENTER_VERTICAL);
        ImageView icon = new ImageView(this);
        try {
            Drawable d = getPackageManager().getApplicationIcon(pkg);
            icon.setImageDrawable(d);
        } catch (PackageManager.NameNotFoundException ignored) {
            icon.setImageResource(R.drawable.ic_launcher);
        }
        int s = GameKeys.dp(this, 48);
        head.addView(icon, new LinearLayout.LayoutParams(s, s));
        LinearLayout names = new LinearLayout(this);
        names.setOrientation(LinearLayout.VERTICAL);
        names.setPadding(GameKeys.dp(this, 12), 0, 0, 0);
        TextView label = new TextView(this);
        label.setText(WorkspaceAccess.label(this, pkg));
        label.setTextSize(18);
        label.setTypeface(Typeface.DEFAULT_BOLD);
        names.addView(label);
        TextView id = new TextView(this);
        id.setText(pkg);
        id.setTextSize(12);
        names.addView(id);
        head.addView(names);
        box.addView(head);

        TextView msg = new TextView(this);
        msg.setText("\nこのアプリが、Bionic Runner の作業領域 (アプリの作業領域・files/home) の"
                + (write ? "ファイルの読み書き" : "ファイルの読み取り") + "を求めています。\n\n"
                + "許可すると、このアプリは作業領域のファイルを" + (write ? "読み・作り・書き換え・消せます" : "読めます")
                + "。「.」で始まる隠しファイル (シェルの設定など) には触れません。知らないアプリなら拒否してください。");
        msg.setTextSize(14);
        box.addView(msg);

        final RadioGroup span = new RadioGroup(this);
        RadioButton forever = new RadioButton(this);
        forever.setText("ずっと (設定 → 作業領域へのアクセス で変えられます)");
        forever.setId(1);
        RadioButton ten = new RadioButton(this);
        ten.setText("10 分だけ");
        ten.setId(2);
        span.addView(forever);
        span.addView(ten);
        span.check(1);
        box.addView(span);

        AlertDialog.Builder b = new AlertDialog.Builder(this)
                .setTitle("作業領域へのアクセスのリクエスト")
                .setView(box)
                .setCancelable(false)
                .setNegativeButton("拒否 (" + WorkspaceAccess.ASK_SECONDS + ")", (d, w) -> decide(WorkspaceAccess.DENY, span.getCheckedRadioButtonId() == 2))
                .setPositiveButton(write ? "許可 (読み書き)" : "許可 (読み取り)",
                        (d, w) -> decide(write ? WorkspaceAccess.RW : WorkspaceAccess.READ, span.getCheckedRadioButtonId() == 2));
        if (write) {
            b.setNeutralButton("読み取りだけ", (d, w) -> decide(WorkspaceAccess.READ, span.getCheckedRadioButtonId() == 2));
        }
        dialog = b.show();
        // Magisk のように、決めないまま時間がたったら拒否する (覚えない)
        timer = new CountDownTimer(WorkspaceAccess.ASK_SECONDS * 1000L, 1000) {
            @Override
            public void onTick(long left) {
                if (dialog.isShowing()) {
                    dialog.getButton(AlertDialog.BUTTON_NEGATIVE).setText("拒否 (" + ((left + 999) / 1000) + ")");
                }
            }

            @Override
            public void onFinish() {
                timeout();
            }
        }.start();
    }

    private void decide(String what, boolean tenMinutes) {
        if (decided) return;
        decided = true;
        if (timer != null) timer.cancel();
        // 拒否の「10 分だけ」は、10 分のあいだ聞き直さない
        WorkspaceAccess.setGrant(this, pkg, what, tenMinutes ? 10 : 0);
        WorkspaceAccess.answered(pkg, what);
        if (fromRequest) {
            if (what.equals(WorkspaceAccess.DENY)) setResult(RESULT_CANCELED);
            else result(what);
        }
        finish();
    }

    private void timeout() {
        if (decided) return;
        decided = true;
        WorkspaceAccess.answered(pkg, null);
        WorkspaceAccess.log(this, pkg, "許可のお願い", "", "拒否 (時間切れ)");
        if (fromRequest) setResult(RESULT_CANCELED);
        if (dialog != null && dialog.isShowing()) dialog.dismiss();
        finish();
    }

    /** 許可したアプリに、作業領域のツリーの URI を権限付きで返す */
    private void result(String what) {
        int flags = Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
                | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION;
        if (what.equals(WorkspaceAccess.RW)) flags |= Intent.FLAG_GRANT_WRITE_URI_PERMISSION;
        Intent data = new Intent().setData(WorkspaceAccess.treeUri()).addFlags(flags)
                .putExtra("access", what);
        setResult(RESULT_OK, data);
    }

    @Override
    protected void onDestroy() {
        if (timer != null) timer.cancel();
        // 決めずに閉じられた (戻るボタンなど) ときは、拒否として扱う (覚えない)
        if (!decided && pkg != null) WorkspaceAccess.answered(pkg, null);
        if (dialog != null && dialog.isShowing()) dialog.dismiss();
        super.onDestroy();
    }
}
