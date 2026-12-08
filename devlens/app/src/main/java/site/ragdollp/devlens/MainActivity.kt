package site.ragdollp.devlens

import android.app.Activity
import android.content.Intent
import android.os.Bundle
import android.provider.Settings
import android.view.Gravity
import android.view.View
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView

class MainActivity : Activity() {

    private lateinit var statusTv: TextView

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val density = resources.displayMetrics.density
        val pad = (16 * density).toInt()

        val scroll = ScrollView(this).apply {
            setBackgroundColor(0xFF121212.toInt())
        }
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(pad, pad * 2, pad, pad)
        }
        scroll.addView(root)

        // Title
        root.addView(TextView(this).apply {
            text = "DevLens"
            textSize = 28f
            setTextColor(0xFF4FC3F7.toInt())
            gravity = Gravity.CENTER
        })
        root.addView(TextView(this).apply {
            text = "Developer Inspection Tool"
            textSize = 14f
            setTextColor(0xFF888888.toInt())
            gravity = Gravity.CENTER
            setPadding(0, 0, 0, (24 * density).toInt())
        })

        // Status
        statusTv = TextView(this).apply {
            textSize = 15f
            setPadding(pad, (8 * density).toInt(), pad, (16 * density).toInt())
        }
        root.addView(statusTv)

        // 1. Accessibility settings
        root.addView(sectionTitle("1. ユーザー補助を有効にする"))
        root.addView(desc("DevLensのAccessibilityServiceを有効にしてください。"))
        root.addView(makeBtn("ユーザー補助の設定を開く") {
            startActivity(Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS).apply {
                addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            })
        })

        // 2. Restricted settings
        root.addView(sectionTitle("2. 制限付き設定を許可"))
        root.addView(desc("Android 13+では「制限付き設定」の許可が必要です。\nアプリ情報 → 右上メニュー → 「制限付き設定を許可」"))
        root.addView(makeBtn("アプリ情報を開く") {
            startActivity(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS).apply {
                data = android.net.Uri.parse("package:$packageName")
            })
        })

        // 3. Root + Frida
        root.addView(sectionTitle("3. Rootを確認してFridaを準備"))
        root.addView(desc("Magisk SUが使えるか確認し、frida-injectをセットアップします。"))
        root.addView(makeBtn("Rootを確認 & Frida準備") {
            Thread {
                val results = StringBuilder()
                // Check root
                val rootCheck = shell("su -c 'id'")
                results.append("root: $rootCheck\n")
                // Check frida-inject
                val libDir = applicationInfo.nativeLibraryDir
                val src = "$libDir/libfridainject.so"
                val exists = java.io.File(src).exists()
                results.append("frida-inject in APK: $exists\n")
                if (exists) {
                    shell("mkdir -p /data/local/tmp/devlens")
                    shell("cp $src /data/local/tmp/devlens/frida-inject")
                    shell("chmod 755 /data/local/tmp/devlens/frida-inject")
                    val version = shell("su -c '/data/local/tmp/devlens/frida-inject --version 2>&1'")
                    results.append("frida-inject version: $version\n")
                }
                val msg = results.toString()
                runOnUiThread {
                    statusTv.text = msg
                    statusTv.setTextColor(if (rootCheck.contains("uid=0")) 0xFF4CAF50.toInt() else 0xFFFF5722.toInt())
                }
            }.start()
        })

        // 4. Usage
        root.addView(sectionTitle("4. 使い方"))
        root.addView(desc("""
1. AccessibilityServiceを有効にすると、画面端に半透明の「DEV」ボタンが表示されます
2. 任意のアプリを開いた状態で「DEV」をタップ
3. DevToolsパネルが表示されます
   • Elements — アクセシビリティツリー、ノード検索、🎯ピック
   • Console — Fridaベースの対話式JSコンソール
   • Logcat — 対象PIDのログ
   • App — アプリ情報、パーミッション、メモリ
4. パネル位置は「↕」ボタンで下半分/全画面/上半分を切り替え
5. パネルの外側はタッチが下のアプリに届きます

■ SELinux でFrida注入に失敗する場合:
  su -c "setenforce 0"  で一時的に Permissive にしてください

■ Magisk の Zygisk が有効な場合:
  DevLensを DenyList から除外してください
        """.trimIndent()))

        setContentView(scroll)
    }

    override fun onResume() {
        super.onResume()
        val enabled = isServiceEnabled()
        if (statusTv.text.isNullOrEmpty()) {
            statusTv.text = if (enabled) "✓ DevLens は有効です" else "✗ DevLens は無効です"
            statusTv.setTextColor(if (enabled) 0xFF4CAF50.toInt() else 0xFFFF5722.toInt())
        }
    }

    private fun isServiceEnabled(): Boolean {
        val enabledServices = Settings.Secure.getString(contentResolver, Settings.Secure.ENABLED_ACCESSIBILITY_SERVICES) ?: return false
        return enabledServices.contains("$packageName/")
    }

    private fun sectionTitle(text: String): TextView {
        val density = resources.displayMetrics.density
        return TextView(this).apply {
            this.text = text
            textSize = 17f
            setTextColor(0xFFE0E0E0.toInt())
            setPadding(0, (20 * density).toInt(), 0, (4 * density).toInt())
        }
    }

    private fun desc(text: String): TextView {
        val density = resources.displayMetrics.density
        return TextView(this).apply {
            this.text = text
            textSize = 13f
            setTextColor(0xFF999999.toInt())
            setPadding(0, 0, 0, (8 * density).toInt())
        }
    }

    private fun makeBtn(label: String, onClick: () -> Unit): Button {
        val density = resources.displayMetrics.density
        return Button(this).apply {
            text = label
            textSize = 14f
            setTextColor(0xFF000000.toInt())
            setBackgroundColor(0xFF4FC3F7.toInt())
            setPadding((16 * density).toInt(), (8 * density).toInt(), (16 * density).toInt(), (8 * density).toInt())
            val lp = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            )
            lp.bottomMargin = (8 * density).toInt()
            layoutParams = lp
            setOnClickListener { onClick() }
        }
    }

    private fun shell(cmd: String): String {
        return try {
            val p = Runtime.getRuntime().exec(arrayOf("su", "-c", cmd))
            val out = p.inputStream.bufferedReader().readText().trim()
            p.waitFor()
            out
        } catch (e: Exception) { "Error: ${e.message}" }
    }
}
