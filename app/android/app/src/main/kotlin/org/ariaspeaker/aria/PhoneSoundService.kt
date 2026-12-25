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
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager
import android.net.wifi.WifiManager
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import android.os.SystemClock
import android.util.Log
import androidx.annotation.RequiresApi
import java.io.IOException
import java.net.InetSocketAddress
import java.net.Socket

/**
 * Sends what the phone's apps play to a speaker, as raw PCM to its TCP port (tcp_stream.c). Apps can
 * forbid it; then they are silent there. Meanwhile the phone itself is turned down.
 */
@RequiresApi(29)
class PhoneSoundService : Service() {
    private val main = Handler(Looper.getMainLooper())
    private var projection: MediaProjection? = null
    @Volatile private var record: AudioRecord? = null   // of the sending thread, which releases it
    private var socket: Socket? = null
    private var awake: PowerManager.WakeLock? = null
    private var wifi: WifiManager.WifiLock? = null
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
        // Another speaker than before.
        running?.takeIf { it === this && to != null }?.release()
        ended = false
        running = this
        name = intent.getStringExtra("name")!!
        try {
            startForeground(1101, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION)
            capture(intent)
        } catch (e: Exception) {
            Log.w(TAG, "cannot capture", e)
            end("This phone does not let its sound be sent")
            return START_NOT_STICKY
        }
        to = intent.getStringExtra("address")
        changed?.invoke(to, null)
        val host = intent.getStringExtra("host")!!
        val from = record!!
        Thread({ send(from, host) }, "phone sound").start()
        return START_NOT_STICKY
    }

    @SuppressLint("MissingPermission")   // PhoneSound has asked for it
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
        val what = AudioPlaybackCaptureConfiguration.Builder(p)
            .addMatchingUsage(AudioAttributes.USAGE_MEDIA)
            .addMatchingUsage(AudioAttributes.USAGE_GAME)
            .addMatchingUsage(AudioAttributes.USAGE_UNKNOWN)
            .build()
        val format = AudioFormat.Builder()
            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
            .setSampleRate(RATE)
            .setChannelMask(AudioFormat.CHANNEL_IN_STEREO)
            .build()
        record = AudioRecord.Builder()
            .setAudioPlaybackCaptureConfig(what)
            .setAudioFormat(format)
            .setBufferSizeInBytes(RATE * FRAME * 2)     // what is waiting while the Wi-Fi hangs
            .build()
            .also { check(it.state == AudioRecord.STATE_INITIALIZED) }
        awake = getSystemService(PowerManager::class.java)
            .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "aria:phone-sound").also { it.acquire() }
        wifi = (applicationContext.getSystemService(Context.WIFI_SERVICE) as WifiManager)
            .createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "aria:phone-sound").also { it.acquire() }
    }

    private fun send(from: AudioRecord, host: String) {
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

    private fun begun() {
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
        val r = record
        val p = projection
        record = null
        projection = null
        try {
            socket?.close()
        } catch (_: IOException) {
        }
        try {
            r?.stop()       // the thread returns from reading
        } catch (_: IllegalStateException) {
        }
        p?.stop()
        awake?.release()
        wifi?.release()
        awake = null
        wifi = null
        val audio = getSystemService(AudioManager::class.java)
        if (volume > 0 && audio.getStreamVolume(AudioManager.STREAM_MUSIC) == 0) {
            audio.setStreamVolume(AudioManager.STREAM_MUSIC, volume, 0)
        }
        volume = 0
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
        return Notification.Builder(this, channel.id)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle("This phone's sound plays on $name")
            .setContentIntent(open)
            .setOngoing(true)
            .addAction(Notification.Action.Builder(null, "Stop", stop).build())
            .build()
    }

    companion object {
        private const val TAG = "PhoneSound"
        private const val STOP = "stop"
        private const val PORT = 7777
        private const val RATE = 44100
        private const val FRAME = 4         // bytes: 16 bits, two channels

        /** Address of the speaker it goes to. */
        var to: String? = null
            private set
        var running: PhoneSoundService? = null
            private set
        var changed: ((to: String?, problem: String?) -> Unit)? = null
    }
}
