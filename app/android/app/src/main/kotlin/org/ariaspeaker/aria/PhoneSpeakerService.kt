package org.ariaspeaker.aria

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.hardware.usb.UsbManager
import android.media.AudioDeviceCallback
import android.media.AudioDeviceInfo
import android.media.AudioManager
import android.net.wifi.WifiManager
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import android.os.SystemClock
import android.util.Log
import androidx.annotation.RequiresApi
import org.json.JSONObject

/**
 * Plays what the leader of a group sends to this phone, in time with the others. The work is done
 * by the firmware's own code and cpp/phone_speaker.c; this keeps the phone awake for it.
 *
 * It does not ask for the audio focus: that would pause the app whose music goes to the speaker.
 */
@RequiresApi(26)
class PhoneSpeakerService : Service() {
    private val main = Handler(Looper.getMainLooper())
    private lateinit var audio: AudioManager
    private var awake: PowerManager.WakeLock? = null
    private val wifi = mutableListOf<WifiManager.WifiLock>()
    private var name = ""
    private var lastHeard = 0L
    private var ended = false

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        audio = getSystemService(AudioManager::class.java)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent == null || intent.action == STOP) {
            end(null)
            return START_NOT_STICKY
        }
        name = intent.getStringExtra("name")!!
        lastHeard = SystemClock.elapsedRealtime()
        try {
            if (Build.VERSION.SDK_INT >= 29) {
                startForeground(1102, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK)
            } else {
                startForeground(1102, notification())
            }
            System.loadLibrary("aria_speaker")
            check(nativeStart(intent.getStringExtra("id")!!, output())) { "the port is taken" }
        } catch (e: Throwable) {        // also UnsatisfiedLinkError
            Log.w(TAG, "cannot play", e)
            end("This phone cannot play along")
            return START_NOT_STICKY
        }
        if (running == null) stayAwake()
        running = this
        changed?.invoke(null)
        return START_NOT_STICKY
    }

    @Suppress("DEPRECATION")
    private fun stayAwake() {
        awake = getSystemService(PowerManager::class.java)
            .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "aria:phone-speaker").also { it.acquire() }
        // The first works with the app on screen, the second without.
        val manager = applicationContext.getSystemService(Context.WIFI_SERVICE) as WifiManager
        val modes = listOfNotNull(WifiManager.WIFI_MODE_FULL_LOW_LATENCY.takeIf { Build.VERSION.SDK_INT >= 29 },
            WifiManager.WIFI_MODE_FULL_HIGH_PERF)
        for (mode in modes) wifi += manager.createWifiLock(mode, "aria:phone-speaker").also { it.acquire() }
        audio.registerAudioDeviceCallback(devices, main)
        main.postDelayed(watch, 5000)
    }

    private val devices = object : AudioDeviceCallback() {
        override fun onAudioDevicesAdded(added: Array<out AudioDeviceInfo>?) = nativeDevice(output())
        override fun onAudioDevicesRemoved(removed: Array<out AudioDeviceInfo>?) = nativeDevice(output())
    }

    /**
     * Where to play: 0 is where Android plays music. With an Aria on the USB port that would be the
     * Aria, which would get back what it sends; so then the phone's own speaker.
     */
    private fun output(): Int {
        val aria = getSystemService(UsbManager::class.java)?.deviceList?.values?.any {
            it.manufacturerName == "Aria" || (it.vendorId == 0x303A && it.productId == 0x8000)     // CONFIG_UAC_TUSB_*
        } ?: false
        if (!aria) return 0
        val speaker = audio.getDevices(AudioManager.GET_DEVICES_OUTPUTS)
            .firstOrNull { it.type == AudioDeviceInfo.TYPE_BUILTIN_SPEAKER }
        return speaker?.id ?: 0
    }

    /** Ends when the leader has not sent anything for long: it is off, or has given this phone up. */
    private val watch = object : Runnable {
        override fun run() {
            val now = SystemClock.elapsedRealtime()
            if (JSONObject(nativeStats()).getString("leader").isNotEmpty()) lastHeard = now
            if (now - lastHeard > GIVE_UP_MS) end("$name no longer sends to this phone")
            else main.postDelayed(this, 5000)
        }
    }

    fun stats(): String = nativeStats()

    /** On the main thread. [problem]: what to tell the user, unless the user wanted it. */
    fun end(problem: String?) {
        if (ended) return
        ended = true
        main.removeCallbacks(watch)
        if (running != null) {
            nativeStop()
            audio.unregisterAudioDeviceCallback(devices)
        }
        awake?.release()
        wifi.forEach { it.release() }
        awake = null
        wifi.clear()
        running = null
        changed?.invoke(problem)
        stopForeground(STOP_FOREGROUND_REMOVE)
        stopSelf()
    }

    /** The app was swiped away. Without its notification, which Android may hide, nothing else would stop this. */
    override fun onTaskRemoved(rootIntent: Intent?) = end(null)

    override fun onDestroy() {
        end(null)
        super.onDestroy()
    }

    private fun notification(): Notification {
        val channel = NotificationChannel("phone_speaker", "This phone as a speaker", NotificationManager.IMPORTANCE_LOW)
        getSystemService(NotificationManager::class.java).createNotificationChannel(channel)
        val open = PendingIntent.getActivity(this, 0,
            Intent(this, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP), PendingIntent.FLAG_IMMUTABLE)
        val stop = PendingIntent.getService(this, 1,
            Intent(this, PhoneSpeakerService::class.java).setAction(STOP), PendingIntent.FLAG_IMMUTABLE)
        return Notification.Builder(this, channel.id)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle("This phone plays along with $name")
            .setContentIntent(open)
            .setOngoing(true)
            .addAction(Notification.Action.Builder(null, "Stop", stop).build())
            .build()
    }

    private external fun nativeStart(id: String, device: Int): Boolean
    private external fun nativeStop()
    private external fun nativeDevice(device: Int)
    private external fun nativeStats(): String

    companion object {
        private const val TAG = "PhoneSpeaker"
        private const val STOP = "stop"
        private const val GIVE_UP_MS = 120_000L

        var running: PhoneSpeakerService? = null
            private set
        var changed: ((problem: String?) -> Unit)? = null
    }
}
