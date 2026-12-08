package site.ragdollp.devlens

import android.accessibilityservice.AccessibilityService
import android.accessibilityservice.AccessibilityServiceInfo
import android.content.Intent
import android.graphics.PixelFormat
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.view.accessibility.AccessibilityEvent
import android.view.accessibility.AccessibilityNodeInfo
import android.view.accessibility.AccessibilityWindowInfo
import android.widget.FrameLayout
import android.widget.TextView

class DevLensService : AccessibilityService() {

    companion object {
        var instance: DevLensService? = null
            private set
    }

    private lateinit var wm: WindowManager
    private val handler = Handler(Looper.getMainLooper())

    /* DEV button */
    private var btnView: View? = null
    private var btnParams: WindowManager.LayoutParams? = null

    /* DevTools panel */
    private var panel: DevToolsPanel? = null

    /* Highlight overlay */
    private var highlightOverlay: HighlightOverlay? = null

    /* Current target */
    var targetPkg: String? = null
        private set
    var targetPid: Int = -1
        private set

    override fun onServiceConnected() {
        super.onServiceConnected()
        instance = this
        wm = getSystemService(WINDOW_SERVICE) as WindowManager

        serviceInfo = serviceInfo.apply {
            flags = flags or
                AccessibilityServiceInfo.FLAG_REPORT_VIEW_IDS or
                AccessibilityServiceInfo.FLAG_RETRIEVE_INTERACTIVE_WINDOWS or
                AccessibilityServiceInfo.FLAG_INCLUDE_NOT_IMPORTANT_VIEWS
        }

        showDevButton()
    }

    override fun onAccessibilityEvent(event: AccessibilityEvent?) {
        if (event == null) return
        when (event.eventType) {
            AccessibilityEvent.TYPE_WINDOW_STATE_CHANGED -> {
                val pkg = event.packageName?.toString() ?: return
                if (pkg != packageName && pkg != "com.android.systemui" && pkg != targetPkg) {
                    if (panel?.isAttached == true) {
                        closePanel()
                    }
                }
            }
        }
    }

    override fun onInterrupt() {}

    override fun onDestroy() {
        closePanel()
        removeDevButton()
        instance = null
        super.onDestroy()
    }

    /* ---- DEV button ---- */

    private fun showDevButton() {
        if (btnView != null) return
        val density = resources.displayMetrics.density
        val w = (46 * density).toInt()
        val h = (28 * density).toInt()

        val tv = TextView(this).apply {
            text = "DEV"
            textSize = 11f
            setTextColor(0xFFFFFFFF.toInt())
            setBackgroundColor(0x59000000)  // 35 % opacity
            gravity = Gravity.CENTER
            setPadding(0, 0, 0, 0)
        }
        // rounded corners via outline
        tv.clipToOutline = true
        tv.outlineProvider = RoundOutline(6 * density)

        val lp = WindowManager.LayoutParams(
            w, h,
            WindowManager.LayoutParams.TYPE_ACCESSIBILITY_OVERLAY,
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or
                WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
            PixelFormat.TRANSLUCENT
        ).apply {
            gravity = Gravity.TOP or Gravity.START
            x = (16 * density).toInt()
            y = (200 * density).toInt()
        }

        // drag + tap
        var startX = 0f; var startY = 0f; var startParamX = 0; var startParamY = 0
        var moved = false
        tv.setOnTouchListener { _, ev ->
            when (ev.action) {
                MotionEvent.ACTION_DOWN -> {
                    startX = ev.rawX; startY = ev.rawY
                    startParamX = lp.x; startParamY = lp.y
                    moved = false
                    true
                }
                MotionEvent.ACTION_MOVE -> {
                    val dx = ev.rawX - startX; val dy = ev.rawY - startY
                    if (dx * dx + dy * dy > 25) moved = true
                    if (moved) {
                        lp.x = startParamX + dx.toInt()
                        lp.y = startParamY + dy.toInt()
                        wm.updateViewLayout(tv, lp)
                    }
                    true
                }
                MotionEvent.ACTION_UP -> {
                    if (!moved) togglePanel()
                    true
                }
                else -> false
            }
        }

        wm.addView(tv, lp)
        btnView = tv
        btnParams = lp
    }

    private fun removeDevButton() {
        btnView?.let { try { wm.removeView(it) } catch (_: Exception) {} }
        btnView = null
    }

    /* ---- Panel ---- */

    fun togglePanel() {
        if (panel?.isAttached == true) {
            closePanel()
        } else {
            openPanel()
        }
    }

    private fun openPanel() {
        resolveTarget()
        if (targetPkg == null) return
        panel = DevToolsPanel(this, wm)
        panel!!.show()
    }

    fun closePanel() {
        panel?.dismiss()
        panel = null
        clearHighlight()
    }

    /* ---- Target resolution ---- */

    private fun resolveTarget() {
        val wins = windows ?: return
        var best: AccessibilityWindowInfo? = null
        for (w in wins) {
            if (w.type == AccessibilityWindowInfo.TYPE_APPLICATION) {
                val root = w.root ?: continue
                val pkg = root.packageName?.toString()
                root.recycle()
                if (pkg != null && pkg != packageName) {
                    best = w
                    break
                }
            }
        }
        if (best == null) { targetPkg = null; targetPid = -1; return }
        val root = best.root
        targetPkg = root?.packageName?.toString()
        root?.recycle()
        targetPid = if (targetPkg != null) getPid(targetPkg!!) else -1
    }

    private fun getPid(pkg: String): Int {
        return try {
            val p = Runtime.getRuntime().exec(arrayOf("su", "-c", "pidof $pkg"))
            val out = p.inputStream.bufferedReader().readText().trim()
            p.waitFor()
            out.split("\\s+".toRegex()).firstOrNull()?.toIntOrNull() ?: -1
        } catch (_: Exception) { -1 }
    }

    /* ---- Accessibility tree ---- */

    fun getTargetRoot(): AccessibilityNodeInfo? {
        val wins = windows ?: return null
        for (w in wins) {
            if (w.type == AccessibilityWindowInfo.TYPE_APPLICATION) {
                val root = w.root ?: continue
                if (root.packageName?.toString() == targetPkg) return root
                root.recycle()
            }
        }
        return null
    }

    /* ---- Highlight ---- */

    fun showHighlight(bounds: android.graphics.Rect, label: String) {
        clearHighlight()
        highlightOverlay = HighlightOverlay(this, wm)
        highlightOverlay!!.show(bounds, label)
    }

    fun clearHighlight() {
        highlightOverlay?.dismiss()
        highlightOverlay = null
    }

    /* ---- Pick mode ---- */

    fun findNodeAtPoint(root: AccessibilityNodeInfo, x: Int, y: Int): AccessibilityNodeInfo? {
        val rect = android.graphics.Rect()
        var best: AccessibilityNodeInfo? = null
        var bestArea = Int.MAX_VALUE
        fun walk(node: AccessibilityNodeInfo) {
            node.getBoundsInScreen(rect)
            if (rect.contains(x, y)) {
                val area = rect.width() * rect.height()
                if (area < bestArea) {
                    best?.recycle()
                    best = AccessibilityNodeInfo.obtain(node)
                    bestArea = area
                }
            }
            for (i in 0 until node.childCount) {
                val child = node.getChild(i) ?: continue
                walk(child)
                child.recycle()
            }
        }
        walk(root)
        return best
    }
}
