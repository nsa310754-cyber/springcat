package site.springcat.bionicrunner;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.view.View;

/**
 * 使い方を案内する黄色いネコ (正面の姿)。拡大してもぼやけないよう、絵ではなく図形で描く。
 * 黄色の体・こげ茶のふち・ピンクの耳の内側・おでこの白い 3 本線・ω の口・巻いたしっぽ。
 *
 * 動き: 小さく弾む・ときどきまばたき・しゃべる (口を開け閉め)・片手を上げて、案内する場所を指す。
 * 図は横 100・縦 140 の座標で描き、部品の大きさに合わせて縮める。
 */
final class CatView extends View {

    private static final int BODY = 0xFFFCE156;
    private static final int LINE = 0xFF4A3B2A;
    private static final int EAR = 0xFFF8C8E8;
    private static final int EYE = 0xFF43280A;
    private static final int NOSE = 0xFFF49AC1;

    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private final RectF oval = new RectF();
    private final long born = System.currentTimeMillis();
    /** 指す向き (度。0 = 右、90 = 下)。NaN なら指さない */
    private float pointDeg = Float.NaN;
    private boolean talking;

    CatView(Context c) {
        super(c);
        stroke.setStyle(Paint.Style.STROKE);
        stroke.setStrokeCap(Paint.Cap.ROUND);
        stroke.setStrokeJoin(Paint.Join.ROUND);
        stroke.setColor(LINE);
    }

    /** 案内する場所の向きを指す (度。NaN で手を下ろす) */
    void pointAt(float degrees) {
        pointDeg = degrees;
        invalidate();
    }

    /** しゃべっている間 (文が変わってしばらく) 口を動かす */
    void talk(boolean on) {
        talking = on;
        invalidate();
    }

    @Override
    protected void onDraw(Canvas c) {
        float t = (System.currentTimeMillis() - born) / 1000f;
        float s = Math.min(getWidth() / 100f, getHeight() / 140f);
        c.save();
        c.translate((getWidth() - 100 * s) / 2f, (getHeight() - 140 * s) / 2f);
        c.scale(s, s);
        float bob = (float) Math.sin(t * 3.2) * 1.6f;
        stroke.setStrokeWidth(2.4f);

        // 足もとの影
        fill.setColor(0x22000000);
        oval.set(20, 131, 80, 138);
        c.drawOval(oval, fill);
        c.translate(0, bob);

        // しっぽ (右後ろで上に巻く)
        path.reset();
        path.moveTo(66, 118);
        path.cubicTo(92, 116, 90, 92, 94, 80);
        stroke.setStrokeWidth(11);
        c.drawPath(path, stroke);
        Paint tail = new Paint(stroke);
        tail.setColor(BODY);
        tail.setStrokeWidth(6.5f);
        c.drawPath(path, tail);
        stroke.setStrokeWidth(2.4f);

        // 体
        path.reset();
        path.moveTo(27, 62);
        path.cubicTo(15, 90, 15, 120, 29, 128);
        path.lineTo(71, 128);
        path.cubicTo(85, 120, 85, 90, 73, 62);
        path.close();
        fillAndLine(c, path, BODY);
        // 足
        oval.set(27, 121, 47, 133);
        fillOval(c, oval, BODY);
        oval.set(53, 121, 73, 133);
        fillOval(c, oval, BODY);

        // 腕: 左は胸の前に、右は指すときに上げる
        stroke.setStrokeWidth(2.2f);
        path.reset();
        path.moveTo(39, 78);
        path.quadTo(31, 86, 38, 93);
        c.drawPath(path, stroke);
        if (Float.isNaN(pointDeg)) {
            path.reset();
            path.moveTo(61, 78);
            path.quadTo(69, 86, 62, 93);
            c.drawPath(path, stroke);
        }

        // 耳 (頭より先に描いて、付け根を頭で隠す)
        stroke.setStrokeWidth(2.4f);
        path.reset();
        path.moveTo(20, 34);
        path.lineTo(23, 6);
        path.lineTo(44, 18);
        path.close();
        fillAndLine(c, path, BODY);
        path.reset();
        path.moveTo(80, 34);
        path.lineTo(77, 6);
        path.lineTo(56, 18);
        path.close();
        fillAndLine(c, path, BODY);
        // 頭
        oval.set(17, 15, 83, 70);
        fillOval(c, oval, BODY);
        // 耳の内側
        fill.setColor(EAR);
        path.reset();
        path.moveTo(25, 26);
        path.lineTo(26.5f, 11);
        path.lineTo(38, 19);
        path.close();
        c.drawPath(path, fill);
        path.reset();
        path.moveTo(75, 26);
        path.lineTo(73.5f, 11);
        path.lineTo(62, 19);
        path.close();
        c.drawPath(path, fill);
        // おでこの白い 3 本線
        Paint white = new Paint(stroke);
        white.setColor(0xFFFFFFFF);
        white.setStrokeWidth(2.6f);
        for (int i = 0; i < 3; i++) c.drawLine(52 + i * 5, 18, 52 + i * 5, 26, white);

        // 目 (ときどきまばたき)
        boolean blink = (t % 4.2f) < 0.13f;
        if (blink) {
            stroke.setStrokeWidth(2.2f);
            c.drawLine(36, 42, 42, 42, stroke);
            c.drawLine(58, 42, 64, 42, stroke);
        } else {
            fill.setColor(EYE);
            c.drawCircle(39, 42, 3.4f, fill);
            c.drawCircle(61, 42, 3.4f, fill);
            fill.setColor(0xFFFFFFFF);
            c.drawCircle(40.1f, 40.8f, 1.1f, fill);
            c.drawCircle(62.1f, 40.8f, 1.1f, fill);
        }
        // 鼻と口 (ω)。しゃべっているときは開け閉めする
        fill.setColor(NOSE);
        c.drawCircle(50, 47.5f, 1.4f, fill);
        stroke.setStrokeWidth(1.8f);
        boolean open = talking && ((int) (t * 7)) % 2 == 0;
        if (open) {
            fill.setColor(0xFFB4533A);
            oval.set(46.5f, 49, 53.5f, 55.5f);
            c.drawOval(oval, fill);
            c.drawOval(oval, stroke);
        } else {
            path.reset();
            path.moveTo(45, 50);
            path.quadTo(47.5f, 53.5f, 50, 50);
            path.quadTo(52.5f, 53.5f, 55, 50);
            c.drawPath(path, stroke);
        }
        // ひげ
        stroke.setStrokeWidth(1.4f);
        c.drawLine(18, 46, 27, 47, stroke);
        c.drawLine(19, 51, 27, 50, stroke);
        c.drawLine(82, 46, 73, 47, stroke);
        c.drawLine(81, 51, 73, 50, stroke);

        // 指す手: 肩から、指す向きへ伸ばす (上半分の向きだけ。下を指すときは横に出す)
        if (!Float.isNaN(pointDeg)) {
            float deg = pointDeg + (float) Math.sin(t * 6) * 4;
            double r = Math.toRadians(deg);
            float sx = 64, sy = 76;
            float ex = sx + (float) Math.cos(r) * 22, ey = sy + (float) Math.sin(r) * 22;
            Paint arm = new Paint(stroke);
            arm.setStrokeWidth(10);
            c.drawLine(sx, sy, ex, ey, arm);
            arm.setColor(BODY);
            arm.setStrokeWidth(5.6f);
            c.drawLine(sx, sy, ex, ey, arm);
            oval.set(ex - 5, ey - 5, ex + 5, ey + 5);
            fillOval(c, oval, BODY);
        }
        c.restore();
        postInvalidateOnAnimation();
    }

    private void fillAndLine(Canvas c, Path p, int color) {
        fill.setColor(color);
        c.drawPath(p, fill);
        c.drawPath(p, stroke);
    }

    private void fillOval(Canvas c, RectF r, int color) {
        fill.setColor(color);
        c.drawOval(r, fill);
        c.drawOval(r, stroke);
    }
}
