package site.ragdollp.devlens

import android.content.Context
import android.graphics.PixelFormat
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager

/**
 * Full-screen transparent overlay used during pick-mode.
 * Captures touch coordinates and reports back to the panel.
 */
class PickOverlay(
    private val context: Context,
    private val wm: WindowManager,
    private val onPick: (Int, Int) -> Unit
) {
    private var view: View? = null

    fun show() {
        val v = View(context).apply {
            setBackgroundColor(0x01000000) // nearly invisible but intercepts touches
        }
        v.setOnTouchListener { _, ev ->
            if (ev.action == MotionEvent.ACTION_UP) {
                dismiss()
                onPick(ev.rawX.toInt(), ev.rawY.toInt())
            }
            true
        }

        val lp = WindowManager.LayoutParams(
            WindowManager.LayoutParams.MATCH_PARENT,
            WindowManager.LayoutParams.MATCH_PARENT,
            WindowManager.LayoutParams.TYPE_ACCESSIBILITY_OVERLAY,
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or
                WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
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
}
