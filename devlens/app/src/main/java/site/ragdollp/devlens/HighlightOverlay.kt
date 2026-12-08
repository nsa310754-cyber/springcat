package site.ragdollp.devlens

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.PixelFormat
import android.graphics.Rect
import android.view.Gravity
import android.view.View
import android.view.WindowManager

class HighlightOverlay(
    private val context: Context,
    private val wm: WindowManager
) {
    private var view: View? = null

    fun show(bounds: Rect, label: String) {
        dismiss()
        val density = context.resources.displayMetrics.density
        val v = HighlightView(context, bounds, label, density)
        val lp = WindowManager.LayoutParams(
            WindowManager.LayoutParams.MATCH_PARENT,
            WindowManager.LayoutParams.MATCH_PARENT,
            WindowManager.LayoutParams.TYPE_ACCESSIBILITY_OVERLAY,
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or
                WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE or
                WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN or
                WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
            PixelFormat.TRANSLUCENT
        ).apply {
            gravity = Gravity.TOP or Gravity.START
        }
        wm.addView(v, lp)
        view = v
    }

    fun dismiss() {
        view?.let { try { wm.removeView(it) } catch (_: Exception) {} }
        view = null
    }

    private class HighlightView(
        ctx: Context,
        private val bounds: Rect,
        private val label: String,
        private val density: Float
    ) : View(ctx) {
        private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = 0xFF4FC3F7.toInt()
            style = Paint.Style.STROKE
            strokeWidth = 2f * density
        }
        private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = 0x224FC3F7
            style = Paint.Style.FILL
        }
        private val textBgPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = 0xFF4FC3F7.toInt()
            style = Paint.Style.FILL
        }
        private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = 0xFF000000.toInt()
            textSize = 10f * density
        }

        override fun onDraw(canvas: Canvas) {
            super.onDraw(canvas)
            val r = bounds
            canvas.drawRect(r.left.toFloat(), r.top.toFloat(), r.right.toFloat(), r.bottom.toFloat(), fillPaint)
            canvas.drawRect(r.left.toFloat(), r.top.toFloat(), r.right.toFloat(), r.bottom.toFloat(), borderPaint)

            val sizeLabel = "$label  ${r.width()}×${r.height()}"
            val tw = textPaint.measureText(sizeLabel) + 8 * density
            val th = textPaint.textSize + 4 * density
            val tx = r.left.toFloat()
            val ty = (r.top - th).coerceAtLeast(0f)
            canvas.drawRect(tx, ty, tx + tw, ty + th, textBgPaint)
            canvas.drawText(sizeLabel, tx + 4 * density, ty + textPaint.textSize, textPaint)
        }
    }
}
