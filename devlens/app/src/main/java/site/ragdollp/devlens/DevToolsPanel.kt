package site.ragdollp.devlens

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.PixelFormat
import android.graphics.Rect
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.view.WindowManager
import android.view.accessibility.AccessibilityNodeInfo
import android.webkit.JavascriptInterface
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.FrameLayout
import org.json.JSONArray
import org.json.JSONObject

@SuppressLint("SetJavaScriptEnabled")
class DevToolsPanel(
    private val service: DevLensService,
    private val wm: WindowManager
) {
    private var container: FrameLayout? = null
    private var webView: WebView? = null
    private var params: WindowManager.LayoutParams? = null
    private val handler = Handler(Looper.getMainLooper())
    var isAttached = false
        private set

    /* Position modes: 0=bottom-half, 1=fullscreen, 2=top-half */
    private var posMode = 0

    /* Frida session */
    private var fridaSession: FridaSession? = null

    fun show() {
        if (isAttached) return
        val dm = service.resources.displayMetrics
        val screenH = dm.heightPixels
        val h = screenH / 2

        container = FrameLayout(service)
        webView = WebView(service).apply {
            settings.javaScriptEnabled = true
            settings.domStorageEnabled = true
            settings.mixedContentMode = WebSettings.MIXED_CONTENT_ALWAYS_ALLOW
            settings.useWideViewPort = false
            settings.setSupportZoom(false)
            addJavascriptInterface(Bridge(), "NativeBridge")
            webViewClient = object : WebViewClient() {}
            loadUrl("file:///android_asset/devtools.html")
        }
        container!!.addView(webView, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT,
            FrameLayout.LayoutParams.MATCH_PARENT
        ))

        params = WindowManager.LayoutParams(
            WindowManager.LayoutParams.MATCH_PARENT,
            h,
            WindowManager.LayoutParams.TYPE_ACCESSIBILITY_OVERLAY,
            WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL or
                WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
            PixelFormat.TRANSLUCENT
        ).apply {
            gravity = Gravity.BOTTOM
            softInputMode = WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE
        }

        wm.addView(container, params)
        isAttached = true
    }

    fun dismiss() {
        fridaSession?.stop()
        fridaSession = null
        if (isAttached) {
            try { wm.removeView(container) } catch (_: Exception) {}
            webView?.destroy()
            webView = null
            container = null
            isAttached = false
        }
    }

    private fun callJs(js: String) {
        handler.post { webView?.evaluateJavascript(js, null) }
    }

    /* ---- Position cycling ---- */

    private fun cyclePosition() {
        posMode = (posMode + 1) % 3
        val dm = service.resources.displayMetrics
        val screenH = dm.heightPixels
        params?.let { lp ->
            when (posMode) {
                0 -> { lp.height = screenH / 2; lp.gravity = Gravity.BOTTOM }
                1 -> { lp.height = WindowManager.LayoutParams.MATCH_PARENT; lp.gravity = Gravity.TOP }
                2 -> { lp.height = screenH / 2; lp.gravity = Gravity.TOP }
            }
            wm.updateViewLayout(container, lp)
        }
    }

    /* ---- Build accessibility tree as JSON ---- */

    private fun buildTree(node: AccessibilityNodeInfo): JSONObject {
        val obj = JSONObject()
        obj.put("cls", node.className?.toString() ?: "")
        obj.put("id", node.viewIdResourceName ?: "")
        obj.put("text", node.text?.toString() ?: "")
        obj.put("desc", node.contentDescription?.toString() ?: "")
        obj.put("hint", node.hintText?.toString() ?: "")
        obj.put("stateDesc", node.stateDescription?.toString() ?: "")

        val rect = Rect()
        node.getBoundsInScreen(rect)
        obj.put("bounds", "${rect.left},${rect.top},${rect.right},${rect.bottom}")
        obj.put("boundsL", rect.left)
        obj.put("boundsT", rect.top)
        obj.put("boundsR", rect.right)
        obj.put("boundsB", rect.bottom)

        var flags = 0
        if (node.isClickable) flags = flags or 1
        if (node.isScrollable) flags = flags or 2
        if (node.isEditable) flags = flags or 4
        if (node.isChecked) flags = flags or 8
        if (node.isFocused) flags = flags or 16
        if (node.isPassword) flags = flags or 32
        if (!node.isEnabled) flags = flags or 64
        if (!node.isVisibleToUser) flags = flags or 128
        if (node.isLongClickable) flags = flags or 256
        if (node.isFocusable) flags = flags or 512
        obj.put("flags", flags)

        val children = JSONArray()
        for (i in 0 until node.childCount) {
            val child = node.getChild(i) ?: continue
            children.put(buildTree(child))
            child.recycle()
        }
        obj.put("children", children)
        return obj
    }

    /* ---- Execute shell commands (root) ---- */

    private fun shellRoot(cmd: String): String {
        return try {
            val p = Runtime.getRuntime().exec(arrayOf("su", "-c", cmd))
            val out = p.inputStream.bufferedReader().readText()
            val err = p.errorStream.bufferedReader().readText()
            p.waitFor()
            (out + err).trim()
        } catch (e: Exception) { "Error: ${e.message}" }
    }

    /* ---- JavaScript bridge ---- */

    inner class Bridge {

        @JavascriptInterface
        fun getTargetInfo(): String {
            val obj = JSONObject()
            obj.put("pkg", service.targetPkg ?: "")
            obj.put("pid", service.targetPid)
            return obj.toString()
        }

        @JavascriptInterface
        fun getTree(): String {
            val root = service.getTargetRoot() ?: return "{}"
            val tree = buildTree(root)
            root.recycle()
            return tree.toString()
        }

        @JavascriptInterface
        fun highlightNode(l: Int, t: Int, r: Int, b: Int, label: String) {
            handler.post { service.showHighlight(Rect(l, t, r, b), label) }
        }

        @JavascriptInterface
        fun clearHighlight() {
            handler.post { service.clearHighlight() }
        }

        @JavascriptInterface
        fun performAction(boundsStr: String, action: String, extra: String) {
            val root = service.getTargetRoot() ?: return
            val parts = boundsStr.split(",").map { it.toInt() }
            val target = Rect(parts[0], parts[1], parts[2], parts[3])
            val node = findNodeByBounds(root, target)
            if (node != null) {
                when (action) {
                    "click" -> {
                        if (node.isClickable) {
                            node.performAction(AccessibilityNodeInfo.ACTION_CLICK)
                        } else {
                            findClickableParent(node)?.performAction(AccessibilityNodeInfo.ACTION_CLICK)
                        }
                    }
                    "longClick" -> node.performAction(AccessibilityNodeInfo.ACTION_LONG_CLICK)
                    "focus" -> node.performAction(AccessibilityNodeInfo.ACTION_FOCUS)
                    "scrollUp" -> node.performAction(AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD)
                    "scrollDown" -> node.performAction(AccessibilityNodeInfo.ACTION_SCROLL_FORWARD)
                    "setText" -> {
                        val args = android.os.Bundle()
                        args.putCharSequence(AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE, extra)
                        node.performAction(AccessibilityNodeInfo.ACTION_SET_TEXT, args)
                    }
                }
                node.recycle()
            }
            root.recycle()
        }

        @JavascriptInterface
        fun cyclePos() {
            handler.post { cyclePosition() }
        }

        @JavascriptInterface
        fun closePanel() {
            handler.post { service.closePanel() }
        }

        /* ---- Logcat ---- */

        @JavascriptInterface
        fun getLogcat(): String {
            val pid = service.targetPid
            if (pid <= 0) return "[]"
            val output = shellRoot("logcat -d -v time --pid=$pid -t 1500")
            val lines = output.split("\n")
            val arr = JSONArray()
            for (line in lines) {
                if (line.isBlank()) continue
                arr.put(line)
            }
            return arr.toString()
        }

        /* ---- App info ---- */

        @JavascriptInterface
        fun getAppInfo(): String {
            val pkg = service.targetPkg ?: return "{}"
            val pid = service.targetPid
            val obj = JSONObject()
            obj.put("pkg", pkg)
            obj.put("pid", pid)

            val dumpsysPkg = shellRoot("dumpsys package $pkg")
            // parse key fields
            obj.put("versionName", extractLine(dumpsysPkg, "versionName="))
            obj.put("versionCode", extractLine(dumpsysPkg, "versionCode="))
            obj.put("codePath", extractLine(dumpsysPkg, "codePath="))
            obj.put("dataDir", extractLine(dumpsysPkg, "dataDir="))
            obj.put("firstInstallTime", extractLine(dumpsysPkg, "firstInstallTime="))
            obj.put("lastUpdateTime", extractLine(dumpsysPkg, "lastUpdateTime="))
            obj.put("installerPackageName", extractLine(dumpsysPkg, "installerPackageName="))
            obj.put("flags", extractLine(dumpsysPkg, "pkgFlags="))

            // current activity
            val actInfo = shellRoot("dumpsys activity activities | grep 'mResumedActivity\\|mFocusedActivity' | head -2")
            obj.put("currentActivity", actInfo)

            // process list
            obj.put("processes", shellRoot("ps -p $pid -o PID,PPID,USER,ARGS 2>/dev/null || ps | grep $pkg"))

            // meminfo
            obj.put("meminfo", shellRoot("dumpsys meminfo $pid | head -40"))

            // native libs
            if (pid > 0) {
                obj.put("nativeLibs", shellRoot("cat /proc/$pid/maps 2>/dev/null | grep '/data/app.*\\.so' | awk '{print \$NF}' | sort -u"))
            }

            // permissions
            val permSection = dumpsysPkg.substringAfter("granted=true", "")
            val perms = JSONArray()
            val permRegex = Regex("android\\.permission\\.[A-Z_]+")
            for (m in permRegex.findAll(dumpsysPkg)) {
                val line = dumpsysPkg.substring(
                    maxOf(0, m.range.first - 100),
                    minOf(dumpsysPkg.length, m.range.last + 50)
                )
                if (line.contains("granted=true")) {
                    perms.put(m.value)
                }
            }
            obj.put("permissions", perms)

            return obj.toString()
        }

        private fun extractLine(text: String, key: String): String {
            val idx = text.indexOf(key)
            if (idx < 0) return ""
            val start = idx + key.length
            val end = text.indexOf('\n', start).let { if (it < 0) text.length else it }
            return text.substring(start, end).trim()
        }

        /* ---- Frida console ---- */

        @JavascriptInterface
        fun fridaConnect() {
            Thread {
                val pid = service.targetPid
                if (pid <= 0) {
                    callJs("window._onFridaMessage('{\"type\":\"log\",\"level\":\"error\",\"payload\":\"PID not found\"}')")
                    return@Thread
                }
                fridaSession?.stop()
                fridaSession = FridaSession(service, pid) { msg ->
                    val escaped = msg.replace("\\", "\\\\").replace("'", "\\'").replace("\n", "\\n")
                    callJs("window._onFridaMessage('$escaped')")
                }
                fridaSession!!.start()
            }.start()
        }

        @JavascriptInterface
        fun fridaDisconnect() {
            Thread { fridaSession?.stop(); fridaSession = null }.start()
        }

        @JavascriptInterface
        fun fridaEval(code: String) {
            Thread { fridaSession?.send(code) }.start()
        }

        @JavascriptInterface
        fun fridaExecInConsole(code: String) {
            callJs("window._insertConsoleInput('${code.replace("'", "\\'")}')")
        }

        /* ---- Pick mode ---- */

        @JavascriptInterface
        fun startPick() {
            handler.post { startPickMode() }
        }
    }

    private fun findNodeByBounds(root: AccessibilityNodeInfo, target: Rect): AccessibilityNodeInfo? {
        val rect = Rect()
        root.getBoundsInScreen(rect)
        if (rect == target) return AccessibilityNodeInfo.obtain(root)
        for (i in 0 until root.childCount) {
            val child = root.getChild(i) ?: continue
            val found = findNodeByBounds(child, target)
            child.recycle()
            if (found != null) return found
        }
        return null
    }

    private fun findClickableParent(node: AccessibilityNodeInfo): AccessibilityNodeInfo? {
        var current = node.parent
        while (current != null) {
            if (current.isClickable) return current
            val next = current.parent
            current.recycle()
            current = next
        }
        return null
    }

    /* ---- Pick mode overlay ---- */

    private fun startPickMode() {
        // Hide panel temporarily
        container?.visibility = android.view.View.GONE

        val pickOverlay = PickOverlay(service, wm) { x, y ->
            container?.visibility = android.view.View.VISIBLE
            val root = service.getTargetRoot()
            if (root != null) {
                val node = service.findNodeAtPoint(root, x, y)
                if (node != null) {
                    val rect = Rect()
                    node.getBoundsInScreen(rect)
                    val cls = node.className?.toString()?.substringAfterLast('.') ?: ""
                    service.showHighlight(rect, cls)
                    val nodeJson = buildTree(node)
                    node.recycle()
                    callJs("window._onPickResult(${nodeJson})")
                }
                root.recycle()
            }
        }
        pickOverlay.show()
    }
}
