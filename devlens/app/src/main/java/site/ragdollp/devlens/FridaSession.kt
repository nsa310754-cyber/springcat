package site.ragdollp.devlens

import android.content.Context
import android.util.Log
import java.io.File
import java.io.OutputStream

/**
 * Manages a frida-inject process attached to a target PID.
 * Communication protocol:
 *   stdin  → {"id":N,"code":"..."}      (one JSON per line)
 *   stdout ← \u0001DL{"type":"..."}     (one message per line, prefixed with \u0001DL)
 */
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

        val cmd = arrayOf("su", "-c", "exec $DIR/frida-inject -p $pid -s $DIR/agent.js --interactive")
        Log.i(TAG, "Starting frida-inject for PID $pid")
        val proc = Runtime.getRuntime().exec(cmd)
        process = proc
        stdin = proc.outputStream
        running = true

        // Reader thread
        Thread {
            try {
                proc.inputStream.bufferedReader().forEachLine { line ->
                    if (!running) return@forEachLine
                    val marker = "\u0001DL"
                    if (line.startsWith(marker)) {
                        onMessage(line.removePrefix(marker))
                    } else if (line.isNotBlank()) {
                        // Plain frida output
                        val escaped = line.replace("\"", "\\\"")
                        onMessage("{\"type\":\"log\",\"level\":\"info\",\"payload\":\"$escaped\"}")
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

        // Stderr reader
        Thread {
            try {
                proc.errorStream.bufferedReader().forEachLine { line ->
                    if (!running) return@forEachLine
                    if (line.isNotBlank()) {
                        val escaped = line.replace("\"", "\\\"")
                        onMessage("{\"type\":\"log\",\"level\":\"warn\",\"payload\":\"$escaped\"}")
                    }
                }
            } catch (_: Exception) {}
        }.apply { isDaemon = true }.start()
    }

    fun send(code: String) {
        if (!running) return
        val id = ++evalId
        val json = "{\"id\":$id,\"code\":${quote(code)}}\n"
        try {
            stdin?.write(json.toByteArray())
            stdin?.flush()
        } catch (e: Exception) {
            Log.e(TAG, "stdin write error", e)
        }
    }

    fun stop() {
        running = false
        try { stdin?.close() } catch (_: Exception) {}
        try { process?.destroy() } catch (_: Exception) {}
        // Also kill the su-spawned process
        try {
            Runtime.getRuntime().exec(arrayOf("su", "-c", "pkill -f 'frida-inject -p $pid '"))
        } catch (_: Exception) {}
        process = null
        stdin = null
    }

    /* ---- Setup frida-inject and agent.js ---- */

    private fun prepare() {
        shell("mkdir -p $DIR")

        // Copy frida-inject
        val libDir = context.applicationInfo.nativeLibraryDir
        val src = "$libDir/libfridainject.so"
        val dst = "$DIR/frida-inject"
        val same = shell("cmp -s $src $dst && echo same || echo diff").trim()
        if (same != "same") {
            shell("cp $src $dst && chmod 755 $dst")
        }

        // Copy agent.js from assets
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

    private fun quote(s: String): String {
        val sb = StringBuilder("\"")
        for (c in s) {
            when (c) {
                '"' -> sb.append("\\\"")
                '\\' -> sb.append("\\\\")
                '\n' -> sb.append("\\n")
                '\r' -> sb.append("\\r")
                '\t' -> sb.append("\\t")
                else -> sb.append(c)
            }
        }
        sb.append('"')
        return sb.toString()
    }
}
