package site.ragdollp.wakeup;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Bundle;
import android.text.InputType;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import java.util.Random;

/** 鳴動画面。計算問題を規定数解くまでアラームを止められない。 */
public class AlarmActivity extends Activity {
    /** AlarmService が「画面から逃げたか」を判定するのに使う。 */
    static volatile boolean visible;

    private final Random rnd = new Random();
    private TextView progress;
    private TextView question;
    private TextView feedback;
    private EditText answer;
    private int solved;
    private int total;
    private int expected;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        setShowWhenLocked(true);
        setTurnScreenOn(true);
        total = Math.max(1, Store.problems(this));

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.CENTER_HORIZONTAL);
        root.setBackgroundColor(0xFFB71C1C);
        int pad = dp(24);
        root.setPadding(pad, dp(48), pad, pad);

        TextView clock = text(new SimpleDateFormat("H:mm", Locale.JAPAN).format(new Date()), 64, true);
        root.addView(clock);
        root.addView(text("起きる時間です！", 22, true));
        root.addView(text("問題を解くまでアラームは止まりません。音量ボタンも効きません。", 14, false));

        progress = text("", 18, true);
        progress.setPadding(0, dp(32), 0, dp(8));
        root.addView(progress);
        question = text("", 40, true);
        root.addView(question);

        answer = new EditText(this);
        answer.setInputType(InputType.TYPE_CLASS_NUMBER);
        answer.setTextSize(32);
        answer.setGravity(Gravity.CENTER);
        answer.setTextColor(Color.WHITE);
        answer.setHint("答え");
        answer.setHintTextColor(0x88FFFFFF);
        answer.setImeOptions(EditorInfo.IME_ACTION_DONE);
        answer.setOnEditorActionListener((v, id, e) -> { check(); return true; });
        root.addView(answer, new LinearLayout.LayoutParams(dp(220), -2));

        Button ok = new Button(this);
        ok.setText("回答する");
        ok.setTextSize(20);
        ok.setOnClickListener(v -> check());
        root.addView(ok, new LinearLayout.LayoutParams(dp(220), -2));

        feedback = text("", 16, false);
        root.addView(feedback);

        setContentView(root);
        nextQuestion();
    }

    private TextView text(String s, int sp, boolean bold) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(Color.WHITE);
        t.setGravity(Gravity.CENTER);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    private void nextQuestion() {
        int a = 12 + rnd.nextInt(38);
        int b = 3 + rnd.nextInt(7);
        int c = 10 + rnd.nextInt(90);
        expected = a * b + c;
        question.setText(a + " × " + b + " + " + c);
        progress.setText("問題 " + (solved + 1) + " / " + total);
        answer.setText("");
    }

    private void check() {
        String s = answer.getText().toString().trim();
        if (s.isEmpty()) return;
        int v;
        try { v = Integer.parseInt(s); } catch (NumberFormatException e) { v = Integer.MIN_VALUE; }
        if (v != expected) {
            feedback.setText("✗ 不正解。別の問題です");
            nextQuestion();
            return;
        }
        solved++;
        if (solved >= total) {
            feedback.setText("✓ おはようございます！");
            startService(new Intent(this, AlarmService.class).setAction(AlarmService.ACTION_DISMISS));
            visible = false;
            finishAndRemoveTask();
            return;
        }
        feedback.setText("✓ 正解！");
        nextQuestion();
    }

    @Override
    protected void onResume() {
        super.onResume();
        visible = true;
        if (!AlarmService.isRinging(this)) finishAndRemoveTask();
    }

    @Override
    protected void onPause() {
        super.onPause();
        visible = false;
    }

    @Override
    public void onBackPressed() {
        // 戻るボタンでは閉じない
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        switch (keyCode) {
            case KeyEvent.KEYCODE_VOLUME_UP:
            case KeyEvent.KEYCODE_VOLUME_DOWN:
            case KeyEvent.KEYCODE_VOLUME_MUTE:
                return true; // 音量ボタンを無効化
            default:
                return super.onKeyDown(keyCode, event);
        }
    }
}
