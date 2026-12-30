package jp.springcat.arm32;

import android.app.Activity;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.util.TypedValue;
import android.view.GestureDetector;
import android.view.MotionEvent;
import android.view.View;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.Arrays;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public class MainActivity extends Activity {
    double cx = -0.6, cy = 0, scale = 0; // scale = 1ピクセルあたりの複素平面の幅 (0 = 未初期化)
    int maxIter = 256;
    boolean neon = true;
    String nativeInfo;
    FractalView view;
    TextView hud;
    Button neonBtn;
    final Handler h = new Handler(Looper.getMainLooper());
    final ExecutorService worker = Executors.newSingleThreadExecutor();
    volatile int gen;

    int dp(float v) { return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()); }

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        String err = null;
        try { nativeInfo = Native.info(); }
        catch (Throwable t) { err = t.toString(); }

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        if (err != null) {
            TextView t = new TextView(this);
            t.setTextColor(Color.WHITE); t.setTextSize(15); t.setPadding(dp(16), dp(40), dp(16), dp(16));
            t.setText("ARM32 ネイティブライブラリを読み込めませんでした。\nこの端末は32bitアプリに対応していない可能性があります。\n\n"
                + "対応ABI: " + Arrays.toString(Build.SUPPORTED_ABIS) + "\n\n" + err);
            root.addView(t);
            setContentView(root);
            return;
        }
        view = new FractalView(this);
        root.addView(view);

        LinearLayout panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setPadding(dp(12), dp(10), dp(12), dp(10));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xB0000000); bg.setCornerRadius(dp(10));
        panel.setBackground(bg);
        hud = new TextView(this);
        hud.setTextColor(Color.WHITE); hud.setTextSize(12);
        panel.addView(hud);
        LinearLayout row = new LinearLayout(this);
        row.setPadding(0, dp(8), 0, 0);
        neonBtn = button("NEON: ON", new View.OnClickListener() { public void onClick(View v) { neon = !neon; redraw(); } });
        row.addView(neonBtn);
        row.addView(button("反復 ×2", new View.OnClickListener() { public void onClick(View v) { maxIter = maxIter >= 8192 ? 256 : maxIter * 2; redraw(); } }));
        row.addView(button("リセット", new View.OnClickListener() { public void onClick(View v) { cx = -0.6; cy = 0; scale = 0; maxIter = 256; redraw(); } }));
        panel.addView(row);
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(-1, -2);
        lp.setMargins(dp(10), dp(28), dp(10), 0);
        root.addView(panel, lp);
        setContentView(root);
    }

    Button button(String s, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(s); b.setAllCaps(false); b.setTextSize(13); b.setTextColor(Color.WHITE);
        GradientDrawable d = new GradientDrawable();
        d.setColor(0x402563EB); d.setStroke(dp(1), 0xFF60A5FA); d.setCornerRadius(dp(8));
        b.setBackground(d);
        b.setOnClickListener(l);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(40), 1);
        lp.rightMargin = dp(6);
        b.setLayoutParams(lp);
        return b;
    }

    void redraw() { if (view != null) view.render(); }

    class FractalView extends View {
        Bitmap shown;
        final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
        final GestureDetector gd;

        FractalView(Context c) {
            super(c);
            gd = new GestureDetector(c, new GestureDetector.SimpleOnGestureListener() {
                @Override public boolean onDown(MotionEvent e) { return true; }
                @Override public boolean onSingleTapUp(MotionEvent e) { zoomAt(e.getX(), e.getY(), 0.4); return true; }
                @Override public void onLongPress(MotionEvent e) { zoomAt(e.getX(), e.getY(), 2.5); }
                @Override public boolean onScroll(MotionEvent a, MotionEvent e, float dx, float dy) {
                    cx += dx * scale; cy += dy * scale; render(); return true;
                }
            });
        }

        void zoomAt(float x, float y, double f) {
            cx += (x - getWidth() / 2.0) * scale;
            cy += (y - getHeight() / 2.0) * scale;
            scale *= f;
            render();
        }

        @Override public boolean onTouchEvent(MotionEvent e) { return gd.onTouchEvent(e); }
        @Override protected void onSizeChanged(int w, int hh, int ow, int oh) { render(); }

        void render() {
            final int w = getWidth(), hh = getHeight();
            if (w <= 0 || hh <= 0) return;
            if (scale == 0) scale = 3.2 / Math.min(w, hh);
            final double fcx = cx, fcy = cy, fs = scale;
            final int it = maxIter;
            final boolean useNeon = neon && fs > 2e-6; // NEONはfloat32なので深い拡大では倍精度に切替
            final int my = ++gen;
            neonBtn.setText(neon ? "NEON: ON" : "NEON: OFF");
            worker.execute(new Runnable() { public void run() {
                if (my != gen) return; // 新しい要求があれば古いものは捨てる
                Process.setThreadPriority(Process.THREAD_PRIORITY_DISPLAY);
                final Bitmap bmp = Bitmap.createBitmap(w, hh, Bitmap.Config.ARGB_8888);
                final long us = Native.render(bmp, fcx, fcy, fs, it, useNeon);
                h.post(new Runnable() { public void run() {
                    if (my != gen) return;
                    shown = bmp;
                    invalidate();
                    double zoom = (3.2 / Math.min(w, hh)) / fs;
                    hud.setText(nativeInfo + "\n"
                        + String.format(Locale.JAPAN, "描画: %.1f ms  (%d×%d, 反復%d, %s)\n倍率: ×%.3g   タップ=拡大 / 長押し=縮小 / ドラッグ=移動",
                            us / 1000.0, w, hh, it, useNeon ? "NEON float32×4" : (neon ? "倍精度(深い拡大のため)" : "スカラー倍精度"), zoom));
                }});
            }});
        }

        @Override protected void onDraw(Canvas c) {
            if (shown != null) c.drawBitmap(shown, 0, 0, paint);
        }
    }
}
