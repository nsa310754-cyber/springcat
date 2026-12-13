package site.springcat.workspacedemo;

import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/**
 * 見本のアプリ (アプリ A)。Bionic Runner に作業領域へのアクセスを求め、許可されたら
 * 書いた文を Bionic Runner の作業領域 (files/home) に保存する。
 */
public class MainActivity extends Activity {

    private static final String ACTION_REQUEST = "site.springcat.bionicrunner.action.REQUEST_WORKSPACE";
    private static final int REQ = 1;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private TextView out;
    private EditText text;

    private SharedPreferences prefs() {
        return getSharedPreferences("demo", MODE_PRIVATE);
    }

    private Uri tree() {
        String s = prefs().getString("tree", null);
        return s == null ? null : Uri.parse(s);
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        int p = (int) (16 * getResources().getDisplayMetrics().density);
        col.setPadding(p, p, p, p);

        TextView title = new TextView(this);
        title.setText("Bionic Runner の作業領域に保存する見本");
        title.setTextSize(18);
        col.addView(title);

        Button ask = new Button(this);
        ask.setText("1. 許可をもらう");
        ask.setOnClickListener(v -> {
            try {
                startActivityForResult(new Intent(ACTION_REQUEST), REQ);
            } catch (RuntimeException e) {
                show("Bionic Runner (1.69.0 以降) が入っていません");
            }
        });
        col.addView(ask);

        text = new EditText(this);
        text.setHint("保存する文");
        text.setText("こんにちは、Bionic Runner!");
        col.addView(text);

        Button save = new Button(this);
        save.setText("2. 作業領域に保存する");
        save.setOnClickListener(v -> save());
        col.addView(save);

        Button list = new Button(this);
        list.setText("3. 作業領域の一覧");
        list.setOnClickListener(v -> list());
        col.addView(list);

        Button exec = new Button(this);
        exec.setText("4. コマンドを実行 (権限の制限を外したときだけ)");
        exec.setOnClickListener(v -> exec());
        col.addView(exec);

        out = new TextView(this);
        out.setTextIsSelectable(true);
        out.setPadding(0, p, 0, 0);
        col.addView(out);

        ScrollView sv = new ScrollView(this);
        sv.addView(col);
        setContentView(sv);
        show(tree() == null ? "まだ許可をもらっていません" : "許可をもらってあります: " + tree());
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req != REQ) return;
        if (res != RESULT_OK || data == null || data.getData() == null) {
            show("拒否されました");
            return;
        }
        Uri t = data.getData();
        int flags = data.getFlags() & (Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        try {
            // 端末を起動しなおしても使えるように、権限を残しておく
            getContentResolver().takePersistableUriPermission(t, flags);
        } catch (SecurityException e) {
            show("権限を残せませんでした: " + e.getMessage());
        }
        prefs().edit().putString("tree", t.toString()).apply();
        show("許可されました (" + data.getStringExtra("access") + ")\n" + t);
    }

    private void save() {
        final Uri t = tree();
        if (t == null) {
            show("先に「許可をもらう」を押してください");
            return;
        }
        final String body = text.getText().toString();
        // Bionic Runner が確認の画面の答えを待つことがあるので、画面のスレッドでは読み書きしない
        new Thread(() -> {
            try {
                Uri dir = DocumentsContract.buildDocumentUriUsingTree(t, DocumentsContract.getTreeDocumentId(t));
                String name = "memo-" + new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(new Date()) + ".txt";
                Uri file = DocumentsContract.createDocument(getContentResolver(), dir, "text/plain", name);
                if (file == null) throw new IllegalStateException("作れませんでした");
                try (OutputStream os = getContentResolver().openOutputStream(file)) {
                    os.write(body.getBytes(StandardCharsets.UTF_8));
                }
                show("保存しました: ~/" + name + "\n(Bionic Runner のエクスプローラー →「アプリの作業領域」で見られます)");
            } catch (Exception e) {
                show("保存できませんでした: " + e);
            }
        }).start();
    }

    private void list() {
        final Uri t = tree();
        if (t == null) {
            show("先に「許可をもらう」を押してください");
            return;
        }
        new Thread(() -> {
            StringBuilder sb = new StringBuilder("作業領域の中:\n");
            Uri kids = DocumentsContract.buildChildDocumentsUriUsingTree(t, DocumentsContract.getTreeDocumentId(t));
            try (Cursor c = getContentResolver().query(kids, new String[]{
                    DocumentsContract.Document.COLUMN_DISPLAY_NAME, DocumentsContract.Document.COLUMN_SIZE}, null, null, null)) {
                while (c != null && c.moveToNext()) {
                    sb.append("・").append(c.getString(0));
                    if (!c.isNull(1)) sb.append(" (").append(c.getLong(1)).append(" バイト)");
                    sb.append('\n');
                }
                show(sb.toString());
            } catch (Exception e) {
                show("読めませんでした: " + e);
            }
        }).start();
    }

    /** 権限の制限を外したときだけ使える機能を試す (状態を見て、コマンドを実行する) */
    private void exec() {
        new Thread(() -> {
            Uri ctl = Uri.parse("content://site.springcat.bionicrunner.control");
            try {
                Bundle st = getContentResolver().call(ctl, "status", null, null);
                if (st == null || !st.getBoolean("unrestricted")) {
                    show("権限の制限があります。Bionic Runner の 設定 → 作業領域へのアクセス で、"
                            + "このアプリの「権限の制限を外す」を選ぶと使えます"
                            + (st == null ? "" : "\n(いまの許可: " + st.getString("access") + ")"));
                    return;
                }
                Bundle in = new Bundle();
                in.putString("command", "id; uname -m; echo; ls");
                in.putBoolean("root", false);
                Bundle r = getContentResolver().call(ctl, "exec", null, in);
                show("終了コード " + r.getInt("exit") + "\n" + r.getString("output"));
            } catch (Exception e) {
                show("使えませんでした: " + e);
            }
        }).start();
    }

    private void show(String s) {
        ui.post(() -> out.setText(s));
    }
}
