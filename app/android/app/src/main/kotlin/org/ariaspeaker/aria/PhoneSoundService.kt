package org.ariaspeaker.aria

import android.annotation.SuppressLint
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioPlaybackCaptureConfiguration
import android.media.AudioRecord
import android.media.AudioTimestamp
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager
import android.net.wifi.WifiManager
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import android.os.Process
import android.os.SystemClock
import android.util.Log
import android.widget.RemoteViews
import androidx.annotation.RequiresApi
import java.io.Closeable
import java.io.IOException
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetSocketAddress
import java.net.Socket
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.random.Random

/**
 * Sends what the phone's apps play to a speaker. Apps can forbid it; then they are silent there.
 * Meanwhile the phone itself is turned down. There are two ways: raw PCM to its TCP port
 * (tcp_stream.c), half a second late and safe from gaps, or small packets over UDP (live.c), as soon
 * as possible. A speaker that cannot do the second, or leads a group, gets the first.
 */
@RequiresApi(29)
class PhoneSoundService : Service() {
    private val main = Handler(Looper.getMainLooper())
    private var projection: MediaProjection? = null
    @Volatile private var record: AudioRecord? = null   // of the sending thread, which releases it
    private var socket: Closeable? = null
    private var host = ""
    private var awake: PowerManager.WakeLock? = null
    private var wifi: List<WifiManager.WifiLock> = emptyList()
    private var speaker: SpeakerVolume? = null
    private var turnedDown = false
    private var volume = 0          // of the phone, before
    private var name = ""
    @Volatile private var ended = false
    @Volatile private var lastSent = 0L

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent == null || intent.action == STOP) {
            end(null)
            return START_NOT_STICKY
        }
        if (intent.action == VOLUME) {
            val v = speaker
            if (v == null) stopSelf()       // a notification from before
            else if (v.level >= 0) {
                val all = intent.getBooleanExtra("all", false)
                val to = intent.getIntExtra("level", (if (all) v.group else v.level) + intent.getIntExtra("by", 0))
                if (all) v.setGroup(to) else v.set(to)
            }
            return START_NOT_STICKY
        }
        // Another speaker than before.
        running?.takeIf { it === this && to != null }?.release()
        ended = false
        running = this
        name = intent.getStringExtra("name")!!
        host = intent.getStringExtra("host")!!
        try {
            startForeground(1101, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION)
            capture(intent)
            play(intent.getBooleanExtra("low", false))
        } catch (e: Exception) {
            Log.w(TAG, "cannot capture", e)
            end("This phone does not let its sound be sent")
            return START_NOT_STICKY
        }
        to = intent.getStringExtra("address")
        val port = to!!.removePrefix(host).removePrefix(":").toIntOrNull() ?: 80
        val screen = getSystemService(PowerManager::class.java)
        speaker = SpeakerVolume(host, port, { screen.isInteractive }) {
            getSystemService(NotificationManager::class.java).notify(1101, notification())
        }
        changed?.invoke(to, null)
        return START_NOT_STICKY
    }

    @Suppress("DEPRECATION")
    private fun capture(intent: Intent) {
        val data = intent.getParcelableExtra<Intent>("data")!!
        val p = getSystemService(MediaProjectionManager::class.java).getMediaProjection(intent.getIntExtra("answer", 0), data)!!
        projection = p
        p.registerCallback(object : MediaProjection.Callback() {
            override fun onStop() {
                if (projection === p) end("Android has stopped sending the phone's sound")
            }
        }, main)
        awake = getSystemService(PowerManager::class.java)
            .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "aria:phone-sound").also { it.acquire() }
        val manager = applicationContext.getSystemService(Context.WIFI_SERVICE) as WifiManager
        wifi = listOf(WifiManager.WIFI_MODE_FULL_HIGH_PERF, WifiManager.WIFI_MODE_FULL_LOW_LATENCY)
            .map { mode -> manager.createWifiLock(mode, "aria:phone-sound").also { it.acquire() } }
    }

    /** Starts sending, one way or the other. */
    private fun play(low: Boolean) {
        val from = recorder(projection!!, low)
        record = from
        Thread({ if (low) sendLow(from) else send(from) }, "phone sound").start()
    }

    /** On the main thread: the other way from now on. Android need not be asked again. */
    fun setLow(low: Boolean) {
        val before = record ?: return
        record = null
        hangUp(before)
        try {
            play(low)
        } catch (e: Exception) {
            Log.w(TAG, "cannot capture", e)
            end("This phone does not let its sound be sent")
        }
    }

    @SuppressLint("MissingPermission")   // PhoneSound has asked for it
    private fun recorder(p: MediaProjection, low: Boolean): AudioRecord {
        val rate = if (low) LOW_RATE else RATE
        val what = AudioPlaybackCaptureConfiguration.Builder(p)
            .addMatchingUsage(AudioAttributes.USAGE_MEDIA)
            .addMatchingUsage(AudioAttributes.USAGE_GAME)
            .addMatchingUsage(AudioAttributes.USAGE_UNKNOWN)
            .build()
        val format = AudioFormat.Builder()
            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
            .setSampleRate(rate)
            .setChannelMask(AudioFormat.CHANNEL_IN_STEREO)
            .build()
        return AudioRecord.Builder()
            .setAudioPlaybackCaptureConfig(what)
            .setAudioFormat(format)
            .setBufferSizeInBytes(rate * FRAME * 2)     // for when we are held up; it is empty otherwise
            .build()
            .also { check(it.state == AudioRecord.STATE_INITIALIZED) }
    }

    private fun send(from: AudioRecord) {
        val s = Socket()
        socket = s
        var connected = false
        try {
            s.tcpNoDelay = true
            s.connect(InetSocketAddress(host, PORT), 5000)
            connected = true
            lastSent = SystemClock.elapsedRealtime()
            main.post { if (from === record) begun() }
            val out = s.getOutputStream()
            // Silence that nearly fills the speaker's buffer (500 ms): the sound comes no faster than
            // it is played, so this is all it has against gaps in the Wi-Fi.
            out.write(ByteArray(RATE * 45 / 100 * FRAME))
            from.startRecording()
            val part = ByteArray(RATE * FRAME / 50)
            while (from === record) {
                val n = from.read(part, 0, part.size)
                if (n < 0) throw IOException("record: $n")
                out.write(part, 0, n)
                lastSent = SystemClock.elapsedRealtime()
            }
        } catch (e: Exception) {
            Log.i(TAG, "ends: $e")
            val why = if (connected) "$name plays something else or is gone" else "$name does not answer"
            main.post { if (from === record) end(why) }
        } finally {
            from.release()
            try {
                s.close()
            } catch (_: IOException) {
            }
        }
    }

    /** live_proto.h in the firmware: a packet every 5 ms, and an answer five times a second. */
    private fun sendLow(from: AudioRecord) {
        Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO)
        val s = DatagramSocket()
        socket = s
        val session = Random.nextInt(1, Int.MAX_VALUE)
        val started = SystemClock.elapsedRealtime()
        val answers = Answers(s, session)
        var why: String? = null
        try {
            s.trafficClass = 0xB8                       // voice, for the Wi-Fi
            s.connect(InetSocketAddress(host, LOW_PORT))
            Thread(answers, "phone sound answers").start()
            from.startRecording()
            val packet = ByteBuffer.allocate(HEADER + LOW_FRAMES * FRAME).order(ByteOrder.LITTLE_ENDIAN)
            val out = DatagramPacket(packet.array(), packet.capacity())
            val stamp = AudioTimestamp()
            var frame = 0L
            var known = false
            while (from === record) {
                val n = from.read(packet.array(), HEADER, LOW_FRAMES * FRAME)
                if (n < 0) throw IOException("record: $n")
                val now = System.nanoTime()
                // How long ago it was played, now and then: only for showing the delay. About 80 ms, since
                // Android keeps 59 ms in a queue on purpose (MonoPipe's setpoint in the remote submix).
                val age = if (frame / LOW_FRAMES % 20 == 0L && from.getTimestamp(stamp, AudioTimestamp.TIMEBASE_MONOTONIC) == AudioRecord.SUCCESS) {
                    now - stamp.nanoTime - (frame - stamp.framePosition) * 1_000_000_000 / LOW_RATE
                } else 0
                packet.clear()
                packet.putShort(MAGIC).put(1).put(0).putInt(session).putInt(frame.toInt()).putShort((n / FRAME).toShort())
                packet.putShort((age / 100_000).coerceIn(0, 9999).toShort()).putShort(answers.trip().toShort()).putShort(0)
                packet.putInt((now / 1000).toInt())
                out.length = HEADER + n
                frame += n / FRAME
                try {
                    s.send(out)
                } catch (e: IOException) {
                    if (s.isClosed) throw e             // else the Wi-Fi is away, or nobody listens there
                }
                when (answers.state) {
                    PLAYING -> if (!known) {
                        known = true
                        main.post { if (from === record) begun() }
                    }
                    TAKEN_OVER -> {
                        why = "$name plays something else or is gone"
                        break
                    }
                    GROUP -> break
                    else -> if (SystemClock.elapsedRealtime() - started > 1500) break
                }
            }
        } catch (e: Exception) {
            Log.i(TAG, "ends: $e")
            why = "$name plays something else or is gone"
        } finally {
            if (from !== record && !s.isClosed) {       // stopped here: the speaker need not wait
                val bye = ByteBuffer.allocate(HEADER).order(ByteOrder.LITTLE_ENDIAN).putShort(MAGIC).put(1).put(1).putInt(session)
                try {
                    s.send(DatagramPacket(bye.array(), HEADER))
                } catch (_: IOException) {
                }
            }
            s.close()
            from.release()
        }
        main.post { if (from === record) why?.let { end(it) } ?: setLow(false) }
    }

    /** What the speaker says about a session. */
    private inner class Answers(private val socket: DatagramSocket, private val session: Int) : Runnable {
        @Volatile var state = -1
        private val trips = java.util.concurrent.ConcurrentLinkedDeque<Int>()

        /** The shortest of the last round trips, in 0.1 ms: others have waited for the phone's Wi-Fi to wake up. */
        fun trip(): Int = trips.minOrNull() ?: 0

        override fun run() {
            val answer = ByteBuffer.allocate(64).order(ByteOrder.LITTLE_ENDIAN)
            val packet = DatagramPacket(answer.array(), 64)
            while (!socket.isClosed) {
                try {
                    packet.length = 64
                    socket.receive(packet)
                } catch (_: IOException) {
                    if (!socket.isClosed) SystemClock.sleep(50)     // nobody listens there
                    continue
                }
                if (packet.length < 16 || answer.getShort(0) != MAGIC || answer.getInt(4) != session) continue
                trips.add((((System.nanoTime() / 1000).toInt() - answer.getInt(8)) / 100).coerceIn(1, 9999))
                if (trips.size > 10) trips.poll()
                lastSent = SystemClock.elapsedRealtime()
                state = answer.get(3).toInt()
            }
        }
    }

    private fun begun() {
        if (turnedDown) return
        turnedDown = true
        val audio = getSystemService(AudioManager::class.java)
        volume = audio.getStreamVolume(AudioManager.STREAM_MUSIC)
        audio.setStreamVolume(AudioManager.STREAM_MUSIC, 0, 0)
        main.postDelayed(watch, 5000)
    }

    /** Out of reach, writing would hang for many minutes. */
    private val watch = object : Runnable {
        override fun run() {
            if (SystemClock.elapsedRealtime() - lastSent > 15_000) end("$name is out of reach")
            else main.postDelayed(this, 5000)
        }
    }

    /** On the main thread. [problem]: what to tell the user, unless the user wanted it. */
    fun end(problem: String?) {
        if (ended) return
        ended = true
        release()
        running = null
        to = null
        changed?.invoke(null, problem)
        stopForeground(STOP_FOREGROUND_REMOVE)
        stopSelf()
    }

    private fun release() {
        main.removeCallbacks(watch)
        turnedDown = false
        speaker?.close()
        speaker = null
        val r = record
        val p = projection
        record = null
        projection = null
        r?.let { hangUp(it) }
        p?.stop()
        awake?.release()
        wifi.forEach { it.release() }
        awake = null
        wifi = emptyList()
        val audio = getSystemService(AudioManager::class.java)
        if (volume > 0 && audio.getStreamVolume(AudioManager.STREAM_MUSIC) == 0) {
            audio.setStreamVolume(AudioManager.STREAM_MUSIC, volume, 0)
        }
        volume = 0
    }

    /** Ends the thread that sends what [from] records, once it is no longer [record]. */
    private fun hangUp(from: AudioRecord) {
        val s = socket
        socket = null
        if (s is Socket) {      // it may hang in writing; the other kind never does, and says goodbye itself
            try {
                s.close()
            } catch (_: IOException) {
            }
        }
        try {
            from.stop()         // the thread returns from reading
        } catch (_: IllegalStateException) {
        }
    }

    override fun onDestroy() {
        end(null)
        super.onDestroy()
    }

    private fun notification(): Notification {
        val channel = NotificationChannel("phone_sound", "This phone's sound", NotificationManager.IMPORTANCE_LOW)
        getSystemService(NotificationManager::class.java).createNotificationChannel(channel)
        val open = PendingIntent.getActivity(this, 0,
            Intent(this, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP), PendingIntent.FLAG_IMMUTABLE)
        val stop = PendingIntent.getService(this, 0,
            Intent(this, PhoneSoundService::class.java).setAction(STOP), PendingIntent.FLAG_IMMUTABLE)
        val volumes = speaker?.takeIf { it.level >= 0 }
        val builder = Notification.Builder(this, channel.id)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle("This phone's sound plays on $name")
            .setContentIntent(open)
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .addAction(Notification.Action.Builder(null, "Stop", stop).build())
        if (volumes != null) {
            val group = volumes.speakers > 1        // then the small one is for all of them
            builder.setStyle(Notification.DecoratedCustomViewStyle())
                .setCustomContentView(volumeView(R.layout.notification_small,
                    if (group) "On ${volumes.speakers} speakers" else "On $name", if (group) volumes.group else volumes.level, group))
                .setCustomBigContentView(if (!group) bar("This phone's sound on $name", volumes.level, false)
                    else RemoteViews(packageName, R.layout.notification_group).apply {
                        removeAllViews(R.id.rows)
                        addView(R.id.rows, bar("All ${volumes.speakers} speakers", volumes.group, true))
                        addView(R.id.rows, bar(name, volumes.level, false))
                    })
        }
        return builder.build()
    }

    /** A bar to tap on, between the two buttons. */
    private fun bar(title: String, level: Int, all: Boolean) = volumeView(R.layout.notification_big, title, level, all).apply {
        setProgressBar(R.id.bar, 100, level, false)
        removeAllViews(R.id.cells)
        for (to in STEP..100 step STEP) {
            addView(R.id.cells, RemoteViews(packageName, R.layout.volume_cell).apply {
                setOnClickPendingIntent(R.id.cell, volume(100 + to, "level", to, all))
                setContentDescription(R.id.cell, "Volume $to")
            })
        }
    }

    /** Android has no slider for notifications without a media session, which would take over the phone's
     *  volume keys. So there is a bar to tap on, and two buttons for small steps. */
    private fun volumeView(layout: Int, title: String, level: Int, all: Boolean) = RemoteViews(packageName, layout).apply {
        setTextViewText(R.id.title, title)
        setTextViewText(R.id.level, "$level")
        setOnClickPendingIntent(R.id.minus, volume(1, "by", -2, all))
        setOnClickPendingIntent(R.id.plus, volume(2, "by", 2, all))
    }

    private fun volume(code: Int, key: String, value: Int, all: Boolean) = PendingIntent.getService(this, if (all) 1000 + code else code,
        Intent(this, PhoneSoundService::class.java).setAction(VOLUME).putExtra(key, value).putExtra("all", all),
        PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)

    companion object {
        private const val TAG = "PhoneSound"
        private const val STOP = "stop"
        private const val VOLUME = "volume"
        private const val STEP = 5          // of the volume bar
        private const val PORT = 7777
        private const val RATE = 44100
        private const val FRAME = 4         // bytes: 16 bits, two channels

        private const val LOW_PORT = 7776
        private const val LOW_RATE = 48000  // what Android mixes at, so that it does not convert
        private const val LOW_FRAMES = 240
        private const val HEADER = 24
        private const val MAGIC: Short = 0x4c41
        private const val PLAYING = 0       // the speaker's answers
        private const val TAKEN_OVER = 1
        private const val GROUP = 2

        /** Address of the speaker it goes to. */
        var to: String? = null
            private set
        var running: PhoneSoundService? = null
            private set
        var changed: ((to: String?, problem: String?) -> Unit)? = null
    }
}
