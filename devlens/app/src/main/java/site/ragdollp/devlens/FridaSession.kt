package site.ragdollp.devlens

import android.content.Context
import android.util.Log
import org.json.JSONObject
import java.io.File
import java.io.OutputStream

class FridaSession(
    private val context: Context,
    private val pid: Int,
    private val onMessage: (String) -> Unit
) {
    companion object {
        private const val TAG = "FridaSession"
        private const val DIR = "/data/local/tmp/devlens"
    }

    private var process: Process? = null
    private var stdin: OutputStream? = null
    @Volatile private var running = false
    private var evalId = 0

    fun start() {
        prepare()

        val cmd = arrayOf("su", "-c", "exec $DIR/frida-inject -p $pid -s $DIR/agent.js -e")
        Log.i(TAG, "Starting frida-inject for PID $pid")
        val proc = Runtime.getRuntime().exec(cmd)
        process = proc
        stdin = proc.outputStream
        running = true

        Thread {
            try {
                proc.inputStream.bufferedReader().forEachLine { line ->
                    if (!running) return@forEachLine
                    if (line.isBlank()) return@forEachLine
                    try {
                        val outer = JSONObject(line)
                        when (outer.optString("type", "")) {
                            "send" -> {
                                val payload = outer.opt("payload")
                                if (payload != null) {
                                    onMessage(payload.toString())
                                }
                            }
                            "log" -> {
                                val level = outer.optString("level", "info")
                                val p = outer.optString("payload", "")
                                val escaped = p.replace("\"", "\\\"")
                                onMessage("{\"type\":\"log\",\"level\":\"$level\",\"payload\":\"$escaped\"}")
                            }
                            "error" -> {
                                val desc = outer.optString("description", outer.optString("message", line))
                                val escaped = desc.replace("\"", "\\\"")
                                onMessage("{\"type\":\"log\",\"level\":\"error\",\"payload\":\"$escaped\"}")
                            }
                            else -> {
                                val escaped = line.replace("\"", "\\\"")
                                onMessage("{\"type\":\"log\",\"level\":\"info\",\"payload\":\"$escaped\"}")
                            }
                        }
                    } catch (_: Exception) {
                        if (line.isNotBlank()) {
                            val escaped = line.replace("\"", "\\\"").replace("\n", "\\n")
                            onMessage("{\"type\":\"log\",\"level\":\"info\",\"payload\":\"$escaped\"}")
                        }
                    }
                }
            } catch (e: Exception) {
                if (running) Log.e(TAG, "stdout read error", e)
            }
            if (running) {
                onMessage("{\"type\":\"exit\"}")
                running = false
            }
        }.apply { isDaemon = true }.start()

        Thread {
            try {
                proc.errorStream.bufferedReader().forEachLine { line ->
                    if (!running) return@forEachLine
                    if (line.isNotBlank()) {
                        val escaped = line.replace("\"", "\\\"").replace("\n", "\\n")
                        onMessage("{\"type\":\"log\",\"level\":\"warn\",\"payload\":\"$escaped\"}")
                    }
                }
            } catch (_: Exception) {}
        }.apply { isDaemon = true }.start()
    }

    fun send(code: String) {
        if (!running) return
        val id = ++evalId
        val payload = JSONObject().apply {
            put("id", id)
            put("code", code)
        }
        val msg = org.json.JSONArray().apply {
            put("frida:rpc")
            put(id)
            put("post")
            put("input")
            put(JSONObject().apply { put("payload", payload) })
        }
        val line = msg.toString() + "\n"
        try {
            stdin?.write(line.toByteArray())
            stdin?.flush()
        } catch (e: Exception) {
            Log.e(TAG, "stdin write error", e)
        }
    }

    fun stop() {
        running = false
        try { stdin?.close() } catch (_: Exception) {}
        try { process?.destroy() } catch (_: Exception) {}
        try {
            Runtime.getRuntime().exec(arrayOf("su", "-c", "pkill -f 'frida-inject -p $pid '"))
        } catch (_: Exception) {}
        process = null
        stdin = null
    }

    private fun prepare() {
        shell("mkdir -p $DIR")

        val libDir = context.applicationInfo.nativeLibraryDir
        val src = "$libDir/libfridainject.so"
        val dst = "$DIR/frida-inject"
        val same = shell("cmp -s $src $dst && echo same || echo diff").trim()
        if (same != "same") {
            shell("cp $src $dst && chmod 755 $dst")
        }

        val agentDst = "$DIR/agent.js"
        val agentBytes = context.assets.open("agent.js").readBytes()
        val tmpFile = File(context.cacheDir, "agent.js")
        tmpFile.writeBytes(agentBytes)
        shell("cp ${tmpFile.absolutePath} $agentDst && chmod 644 $agentDst")
        tmpFile.delete()
    }

    private fun shell(cmd: String): String {
        return try {
            val p = Runtime.getRuntime().exec(arrayOf("su", "-c", cmd))
            val out = p.inputStream.bufferedReader().readText()
            p.waitFor()
            out
        } catch (e: Exception) { "Error: ${e.message}" }
    }
}
