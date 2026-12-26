package org.ariaspeaker.aria

import android.os.Handler
import android.os.HandlerThread
import android.os.Looper
import android.util.Log
import java.io.IOException
import java.net.InetSocketAddress
import java.net.Socket

/**
 * The volume of a speaker, by its HTTP API (volume_get() in control.c), for a notification: the app
 * itself may be closed. [changed] gets it on the main thread, whoever has changed it.
 */
class SpeakerVolume(private val host: String, private val port: Int, private val watching: () -> Boolean, private val changed: (Int) -> Unit) {
    private val main = Handler(Looper.getMainLooper())
    private val thread = HandlerThread("speaker volume").also { it.start() }
    private val worker = Handler(thread.looper)

    /** -1: not known yet. */
    var level = -1
        private set
    @Volatile private var wanted = -1       // still to be sent
    @Volatile private var closed = false

    private val send = Runnable {
        val to = wanted
        if (to < 0) return@Runnable
        ask("/volume?level=$to")
        if (wanted == to) wanted = -1
    }
    private val look = object : Runnable {
        override fun run() {
            if (watching() || level < 0) ask("/volume")?.let { v -> main.post { if (wanted < 0) show(v) } }
            if (!closed) worker.postDelayed(this, 3000)
        }
    }

    init {
        worker.post(look)
    }

    /** On the main thread, as all that follow. Of several in a row only the last is sent. */
    fun set(to: Int) {
        wanted = to.coerceIn(0, 100)
        show(wanted)
        worker.removeCallbacks(send)
        worker.post(send)
    }

    fun close() {
        closed = true
        worker.removeCallbacks(look)
        thread.quitSafely()
    }

    private fun show(to: Int) {
        if (closed || to == level) return
        level = to
        changed(to)
    }

    /** Without HttpURLConnection: Android lets that speak only HTTPS. */
    private fun ask(path: String): Int? = try {
        Socket().use { s ->
            s.connect(InetSocketAddress(host, port), 3000)
            s.soTimeout = 3000
            s.getOutputStream().write("GET $path HTTP/1.1\r\nHost: $host\r\nConnection: close\r\n\r\n".toByteArray())
            val answer = StringBuilder()
            val part = ByteArray(1024)
            var found: Int? = null
            while (found == null && answer.length < 8192) {
                val n = s.getInputStream().read(part)
                if (n < 0) break
                answer.append(String(part, 0, n, Charsets.ISO_8859_1))
                found = VOLUME.find(answer)?.groupValues?.get(1)?.toIntOrNull()
            }
            found
        }
    } catch (e: IOException) {
        Log.i("SpeakerVolume", "$e")
        null
    }

    private companion object {
        val VOLUME = Regex("\"volume\":\\s*(\\d{1,3})\\s*\\}")
    }
}
