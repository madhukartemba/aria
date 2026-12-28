package org.ariaspeaker.aria

import android.os.Handler
import android.os.HandlerThread
import android.os.Looper
import android.util.Log
import java.io.IOException
import java.net.InetSocketAddress
import java.net.Socket
import java.util.concurrent.ConcurrentHashMap

/**
 * The volume of a speaker and of the group it leads, by their HTTP API (volume_get() and group_get() in
 * control.c), for a notification: the app itself may be closed. [changed] is called on the main thread,
 * whoever has changed something.
 */
class SpeakerVolume(host: String, port: Int, private val watching: () -> Boolean, private val changed: () -> Unit) {
    private val own = if (port == 80) host else "$host:$port"
    private val main = Handler(Looper.getMainLooper())
    private val thread = HandlerThread("speaker volume").also { it.start() }
    private val worker = Handler(thread.looper)

    /** By address, this speaker first. Empty: not known yet. */
    @Volatile private var levels: Map<String, Int> = emptyMap()

    // What group() started from and what it made of it: the differences between the speakers stay, also
    // after they were all at one end.
    private var from: Map<String, Int> = emptyMap()
    private var made: Map<String, Int> = emptyMap()
    private val wanted = ConcurrentHashMap<String, Int>()    // still to be sent
    @Volatile private var moves = 0
    @Volatile private var closed = false

    /** -1: not known yet. */
    val level get() = levels[own] ?: -1

    /** How many play together, with this one. */
    val speakers get() = levels.size

    /** The loudest of them. */
    val group get() = levels.values.maxOrNull() ?: -1

    private val send = Runnable {
        for ((address, to) in wanted) {
            volume(address, "?level=$to")
            wanted.remove(address, to)      // unless there is a newer one
        }
    }
    private val look = object : Runnable {
        override fun run() {
            if (watching() || levels.isEmpty()) {
                val before = moves
                val found = LinkedHashMap<String, Int>()
                volume(own)?.let { found[own] = it }
                if (found.isNotEmpty()) for (address in members()) volume(address)?.let { found[address] = it }
                if (found.isNotEmpty()) main.post { if (before == moves && wanted.isEmpty()) show(found) }
            }
            if (!closed) worker.postDelayed(this, 3000)
        }
    }

    init {
        worker.post(look)
    }

    /** On the main thread, as all that follow. Of several in a row only the last is sent. */
    fun set(to: Int) = move(levels + (own to to.coerceIn(0, 100)))

    /** The same for the whole group, as GroupVolume in lib/ui/widgets.dart does it. */
    fun setGroup(to: Int) {
        if (levels != made) from = levels
        made = together(from, to.coerceIn(0, 100))
        move(made)
    }

    fun close() {
        closed = true
        worker.removeCallbacks(look)
        thread.quitSafely()
    }

    private fun move(to: Map<String, Int>) {
        moves++
        for ((address, v) in to) if (levels[address] != v) wanted[address] = v
        show(to)
        worker.removeCallbacks(send)
        worker.post(send)
    }

    private fun show(to: Map<String, Int>) {
        if (closed || to == levels) return
        levels = to
        changed()
    }

    private fun volume(address: String, query: String = "") =
        ask(address, "/volume$query", VOLUME)?.groupValues?.get(1)?.toIntOrNull()

    /** The speakers that play along, as far as they are there. A phone among them has no such volume. */
    private fun members(): List<String> =
        ask(own, "/api/group", MEMBERS)?.groupValues?.get(1).orEmpty().split('}')
            .filter { "\"away\"" !in it }
            .mapNotNull { ADDRESS.find(it)?.groupValues?.get(1) }

    /** Without HttpURLConnection: Android lets that speak only HTTPS. */
    private fun ask(address: String, path: String, wanted: Regex): MatchResult? = try {
        Socket().use { s ->
            s.connect(InetSocketAddress(address.substringBefore(':'), address.substringAfter(':', "80").toInt()), 3000)
            s.soTimeout = 3000
            s.getOutputStream().write("GET $path HTTP/1.1\r\nHost: $address\r\nConnection: close\r\n\r\n".toByteArray())
            val answer = StringBuilder()
            val part = ByteArray(1024)
            var found: MatchResult? = null
            while (found == null && answer.length < 8192) {
                val n = s.getInputStream().read(part)
                if (n < 0) break
                answer.append(String(part, 0, n, Charsets.ISO_8859_1))
                if (answer.length > 12 && !answer.startsWith("200", 9)) break      // older firmware has no groups
                found = wanted.find(answer)
            }
            found
        }
    } catch (e: IOException) {
        Log.i("SpeakerVolume", "$e")
        null
    }

    private companion object {
        val VOLUME = Regex("\"volume\":\\s*(\\d{1,3})\\s*\\}")
        val MEMBERS = Regex("\"members\":\\s*\\[([^\\]]*)\\]")
        val ADDRESS = Regex("\"address\":\\s*\"([0-9.:]+)\"")

        fun together(from: Map<String, Int>, to: Int): Map<String, Int> {
            val top = from.values.maxOrNull() ?: 0
            return from.mapValues { (_, v) ->
                when {
                    to == 0 -> 0
                    top == 0 -> to
                    v == 0 -> 0
                    else -> (v + to - top).coerceIn(1, 100)
                }
            }
        }
    }
}
