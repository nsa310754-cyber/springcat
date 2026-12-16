package site.springcat.bionicrunner;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.lang.ref.WeakReference;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;
import java.util.WeakHashMap;

/**
 * 「Bionic Runner の使い方」: 黄色いネコが、本物の画面の上で「ここを押してね」「ここに打ってね」と案内する。
 * 利用者は実際にタップしたりキーボードで打ったりして進む。
 *
 * 案内中は画面の上に薄い幕をかけ、押す場所だけを明るく抜いて枠で示す。幕のほかの場所を押すと
 * 「使い方の途中です」と出て、「続ける」か「やめる」を選べる。案内していない画面に移ったときも同じ。
 *
 * 画面のほうは、押す場所に名前を付け ({@link #mark})、onResume で {@link #attach} を呼び、
 * 押したことが画面の切り替えで分からないもの (スタートメニュー・コマンドの送信) は {@link #event} で知らせる。
 */
final class Tutorial {

    enum Kind { INFO, TAP, TYPE }

    static final class Step {
        final String screen, target, text, doneOn;
        final Kind kind;

        /**
         * @param screen この手順を行う画面 (Activity のクラスの名前)
         * @param target 押す・打つ場所の名前 ({@link #mark})。無ければ null
         * @param doneOn この画面が開いたら、またはこの知らせ ({@link #event}) が来たら次へ。INFO は「次へ」で進む
         */
        Step(String screen, Kind kind, String target, String doneOn, String text) {
            this.screen = screen;
            this.kind = kind;
            this.target = target;
            this.doneOn = doneOn;
            this.text = text;
        }
    }

    private static final String DESKTOP = "DesktopActivity", MAIN = "MainActivity",
            TASKS = "TaskManagerActivity", FILES = "FilesActivity";

    static final Step[] STEPS = {
            new Step(DESKTOP, Kind.INFO, null, null,
                    "こんにちは！ ぼくが Bionic Runner の使い方を案内するよ。\n文を読むだけじゃなくて、"
                            + "本当に押したり打ったりしながら覚えよう。準備ができたら「次へ」を押してね。"),
            new Step(DESKTOP, Kind.TAP, "desktop.start", "startmenu.open",
                    "まずは、左下の光っている「▦ スタート」を押してみよう。"),
            new Step(DESKTOP, Kind.TAP, "desktop.start", "startmenu.close",
                    "スタートメニューが開いたね！ ここから、アプリや設定を開けるよ。\n"
                            + "もう一度「▦ スタート」を押して閉じよう。"),
            new Step(DESKTOP, Kind.TAP, "desktop.term", MAIN,
                    "次は「C:\\ コマンド」を押して、コマンドプロンプトを開こう。\n"
                            + "ここでプログラムを動かすんだ。"),
            new Step(MAIN, Kind.TYPE, "main.input", "command",
                    "下の入力欄をタップして、キーボードで\n  echo hello\nと打って、キーボードの送信 (Enter) を押してね。"),
            new Step(MAIN, Kind.INFO, null, null,
                    "画面に hello と出たね！ よくできました。\nここでは help・dir・cd などの命令や、"
                            + "登録したプログラムが使えるよ。"),
            new Step(MAIN, Kind.TAP, "main.tasks", TASKS,
                    "上のボタンの列にある「▤ タスク」を押して、タスク マネージャーを開こう。"),
            new Step(TASKS, Kind.INFO, null, null,
                    "ここには、動いているものが並ぶよ。\n窓を閉じても、□ で切り替えても止まらないんだ。"
                            + "止めたいときは「タスクの終了」を押すよ (パソコンと同じ)。"),
            new Step(TASKS, Kind.TAP, "tasks.desktop", DESKTOP,
                    "下の「デスクトップ」を押して、デスクトップに戻ろう。"),
            new Step(DESKTOP, Kind.TAP, "desktop.files", FILES,
                    "最後に「📁 ファイル」を押して、ファイルマネージャーを開いてみよう。"),
            new Step(FILES, Kind.INFO, null, null,
                    "ここで端末のファイルを見たり、開いたり、実行したりできるよ。\n"
                            + "これで使い方はおしまい！ わからなくなったら、いつでもデスクトップの"
                            + "「Bionic Runner の使い方」から、またぼくを呼んでね。"),
    };

    private static int step = -1;
    private static final Map<String, WeakReference<View>> marks = new HashMap<>();
    private static final Map<Activity, Overlay> overlays = new WeakHashMap<>();

    private Tutorial() {
    }

    static boolean running() {
        return step >= 0;
    }

    /** 使い方を始める (デスクトップから) */
    static void start(Activity a) {
        step = 0;
        if (!a.getClass().getSimpleName().equals(DESKTOP)) {
            a.startActivity(new Intent(a, DesktopActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        } else {
            attach(a);
        }
    }

    static void stop() {
        step = -1;
        refreshAll();
    }

    /** 押す場所に名前を付ける (画面を作ったときに呼ぶ) */
    static void mark(String name, View v) {
        marks.put(name, new WeakReference<>(v));
    }

    /** 画面が前に出たとき (onResume) に呼ぶ */
    static void attach(Activity a) {
        if (step < 0) {
            Overlay o = overlays.get(a);
            if (o != null) o.update();
            return;
        }
        String name = a.getClass().getSimpleName();
        Step s = STEPS[step];
        // 次の画面が開いたら、その手順は済み
        if (s.doneOn != null && s.doneOn.equals(name) && !s.screen.equals(name)) next();
        Overlay o = overlays.get(a);
        if (o == null) {
            ViewGroup content = a.findViewById(android.R.id.content);
            if (content == null) return;
            o = new Overlay(a);
            content.addView(o, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.MATCH_PARENT));
            overlays.put(a, o);
        } else {
            o.bringToFront();
        }
        o.update();
        if (step >= 0 && !STEPS[step].screen.equals(name)) {
            // 案内していない画面に来た (戻るボタンなど)
            wander(a);
        }
    }

    /** 画面の切り替えで分からない動き (スタートメニューの開け閉め・コマンドの送信) を知らせる */
    static void event(String name, String detail) {
        if (step < 0) return;
        Step s = STEPS[step];
        if (!name.equals(s.doneOn)) return;
        if (name.equals("command")) {
            Overlay o = currentOverlay();
            if (detail == null || !detail.trim().toLowerCase(Locale.ROOT).startsWith("echo")) {
                if (o != null) o.say("おしい！ 「echo hello」と打ってから、送信 (Enter) を押してね。");
                return;
            }
        }
        next();
    }

    private static void next() {
        step++;
        if (step >= STEPS.length) step = -1;
        refreshAll();
    }

    private static void refreshAll() {
        for (Overlay o : overlays.values()) if (o != null) o.update();
    }

    private static Overlay currentOverlay() {
        if (step < 0) return null;
        for (Map.Entry<Activity, Overlay> e : overlays.entrySet()) {
            if (e.getKey().getClass().getSimpleName().equals(STEPS[step].screen)) return e.getValue();
        }
        return null;
    }

    /** 案内にない動きをした: 続けるか、やめるかを聞く */
    private static void wander(final Activity a) {
        if (step < 0) return;
        final Step s = STEPS[step];
        new AlertDialog.Builder(a)
                .setTitle("使い方の途中です")
                .setMessage("いまは、次のことを案内しています。\n\n" + s.text.replace("\n", " "))
                .setCancelable(false)
                .setPositiveButton("続ける", (d, w) -> {
                    // 案内している画面へ戻る
                    if (!a.getClass().getSimpleName().equals(s.screen)) {
                        Class<?> cls = classOf(s.screen);
                        if (cls != null) a.startActivity(new Intent(a, cls).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
                    }
                })
                .setNegativeButton("やめる", (d, w) -> stop())
                .show();
    }

    private static Class<?> classOf(String screen) {
        switch (screen) {
            case DESKTOP:
                return DesktopActivity.class;
            case MAIN:
                return MainActivity.class;
            case TASKS:
                return TaskManagerActivity.class;
            case FILES:
                return FilesActivity.class;
            default:
                return null;
        }
    }

    // ------------------------------------------------------------------ 画面の上の幕

    /** 幕・押す場所の枠・ネコと吹き出し */
    private static final class Overlay extends FrameLayout {
        private final Activity activity;
        private final Paint dim = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint ring = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path hole = new Path();
        private final RectF target = new RectF();
        private final int[] here = new int[2], there = new int[2];
        private final LinearLayout card;
        private final CatView cat;
        private final TextView text, counter;
        private final Button nextButton;
        private boolean hasTarget;
        private int shownStep = -2;
        private final Runnable quiet = () -> getCat().talk(false);

        Overlay(Activity a) {
            super(a);
            activity = a;
            setWillNotDraw(false);
            dim.setColor(0x99000000);
            ring.setStyle(Paint.Style.STROKE);
            ring.setColor(0xFFFCE156);

            card = new LinearLayout(a);
            card.setOrientation(LinearLayout.HORIZONTAL);
            card.setGravity(Gravity.BOTTOM);
            card.setPadding(dp(8), dp(8), dp(8), dp(8));
            cat = new CatView(a);
            card.addView(cat, new LinearLayout.LayoutParams(dp(84), dp(118)));

            LinearLayout bubble = new LinearLayout(a);
            bubble.setOrientation(LinearLayout.VERTICAL);
            GradientDrawable bg = new GradientDrawable();
            bg.setColor(0xFFFFFDF4);
            bg.setCornerRadius(dp(14));
            bg.setStroke(dp(2), 0xFF4A3B2A);
            bubble.setBackground(bg);
            bubble.setPadding(dp(12), dp(10), dp(12), dp(8));
            counter = new TextView(a);
            counter.setTextColor(0xFF8A7A5A);
            counter.setTextSize(11);
            bubble.addView(counter);
            text = new TextView(a);
            text.setTextColor(0xFF2A2116);
            text.setTextSize(15);
            text.setLineSpacing(0, 1.15f);
            bubble.addView(text);
            LinearLayout buttons = new LinearLayout(a);
            buttons.setOrientation(LinearLayout.HORIZONTAL);
            buttons.setGravity(Gravity.END);
            Button quit = small("やめる", 0xFF64748B);
            quit.setOnClickListener(v -> new AlertDialog.Builder(activity)
                    .setTitle("使い方をやめますか？")
                    .setMessage("あとで、デスクトップの「Bionic Runner の使い方」から、また始められます。")
                    .setPositiveButton("やめる", (d, w) -> stop())
                    .setNegativeButton("続ける", null)
                    .show());
            nextButton = small("次へ", 0xFF16A34A);
            nextButton.setOnClickListener(v -> next());
            buttons.addView(quit);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.setMarginStart(dp(8));
            buttons.addView(nextButton, lp);
            bubble.addView(buttons);
            LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            blp.setMarginStart(dp(4));
            blp.bottomMargin = dp(10);
            card.addView(bubble, blp);
            addView(card, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM));
        }

        private CatView getCat() {
            return cat;
        }

        private Button small(String label, int color) {
            Button b = new Button(getContext());
            b.setText(label);
            b.setAllCaps(false);
            b.setTextColor(0xFFFFFFFF);
            b.setTextSize(13);
            b.setMinHeight(0);
            b.setMinimumHeight(0);
            b.setPadding(dp(14), dp(6), dp(14), dp(6));
            GradientDrawable g = new GradientDrawable();
            g.setColor(color);
            g.setCornerRadius(dp(18));
            b.setBackground(g);
            return b;
        }

        private int dp(int v) {
            return (int) (v * getResources().getDisplayMetrics().density + 0.5f);
        }

        /** 今の手順に合わせて出す・隠す */
        void update() {
            boolean mine = step >= 0 && STEPS[step].screen.equals(activity.getClass().getSimpleName());
            setVisibility(mine ? VISIBLE : GONE);
            if (!mine) return;
            Step s = STEPS[step];
            if (shownStep != step) {
                shownStep = step;
                say(s.text);
                counter.setText("使い方 " + (step + 1) + " / " + STEPS.length);
                nextButton.setVisibility(s.kind == Kind.INFO ? VISIBLE : GONE);
                nextButton.setText(step == STEPS.length - 1 ? "おわる" : "次へ");
                // 押す場所が画面の外 (横に流せる帯の先など) なら、見える所まで動かす
                View v = targetView();
                if (v != null) v.post(() -> v.requestRectangleOnScreen(new Rect(0, 0, v.getWidth(), v.getHeight()), true));
            }
            invalidate();
        }

        void say(String s) {
            text.setText(s);
            cat.talk(true);
            removeCallbacks(quiet);
            postDelayed(quiet, Math.min(6000, 600 + s.length() * 45L));
        }

        private View targetView() {
            if (step < 0 || STEPS[step].target == null) return null;
            WeakReference<View> r = marks.get(STEPS[step].target);
            View v = r == null ? null : r.get();
            return v != null && v.isShown() ? v : null;
        }

        @Override
        protected void dispatchDraw(Canvas c) {
            View v = targetView();
            hasTarget = v != null;
            float pad = dp(6);
            if (hasTarget) {
                getLocationInWindow(here);
                v.getLocationInWindow(there);
                target.set(there[0] - here[0] - pad, there[1] - here[1] - pad,
                        there[0] - here[0] + v.getWidth() + pad, there[1] - here[1] + v.getHeight() + pad);
                hole.reset();
                hole.setFillType(Path.FillType.EVEN_ODD);
                hole.addRect(0, 0, getWidth(), getHeight(), Path.Direction.CW);
                hole.addRoundRect(target, dp(12), dp(12), Path.Direction.CW);
                c.drawPath(hole, dim);
                // 枠を脈打たせる
                float t = (System.currentTimeMillis() % 1200) / 1200f;
                ring.setStrokeWidth(dp(3));
                ring.setAlpha(255);
                c.drawRoundRect(target, dp(12), dp(12), ring);
                float grow = t * dp(10);
                ring.setAlpha((int) (255 * (1 - t)));
                c.drawRoundRect(new RectF(target.left - grow, target.top - grow, target.right + grow,
                        target.bottom + grow), dp(14), dp(14), ring);
                // 吹き出しは、押す場所と反対の側に出す
                boolean lower = target.centerY() > getHeight() / 2f;
                LayoutParams lp = (LayoutParams) card.getLayoutParams();
                int g = lower ? Gravity.TOP : Gravity.BOTTOM;
                if (lp.gravity != g) {
                    lp.gravity = g;
                    card.setLayoutParams(lp);
                }
                // ネコの手で指す
                float cx = card.getLeft() + cat.getLeft() + cat.getWidth() * 0.64f;
                float cy = card.getTop() + cat.getTop() + cat.getHeight() * 0.54f;
                float deg = (float) Math.toDegrees(Math.atan2(target.centerY() - cy, target.centerX() - cx));
                cat.pointAt(deg);
            } else {
                c.drawRect(0, 0, getWidth(), getHeight(), dim);
                cat.pointAt(Float.NaN);
                LayoutParams lp = (LayoutParams) card.getLayoutParams();
                if (lp.gravity != Gravity.BOTTOM) {
                    lp.gravity = Gravity.BOTTOM;
                    card.setLayoutParams(lp);
                }
            }
            super.dispatchDraw(c);
            postInvalidateOnAnimation();
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            // 光っている場所は、下の画面へそのまま通す
            if (hasTarget && target.contains(e.getX(), e.getY())) return false;
            if (e.getActionMasked() == MotionEvent.ACTION_DOWN) {
                Step s = step >= 0 ? STEPS[step] : null;
                if (s != null && s.kind == Kind.INFO) {
                    say(s.text + "\n(読んだら「次へ」を押してね)");
                } else {
                    wander(activity);
                }
            }
            return true;
        }
    }
}
