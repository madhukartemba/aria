package org.ariaspeaker.aria

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.media.projection.MediaProjectionConfig
import android.media.projection.MediaProjectionManager
import android.os.Build
import io.flutter.plugin.common.BinaryMessenger
import io.flutter.plugin.common.MethodChannel

/**
 * Starts and stops playing this phone's sound on a speaker (lib/phone_sound.dart): asks for what
 * Android wants to be asked, then PhoneSoundService does the work.
 */
class PhoneSound(private val activity: Activity, messenger: BinaryMessenger) {
    private val channel = MethodChannel(messenger, "aria/phone_sound")
    private var waiting: MethodChannel.Result? = null
    private var wanted: Intent? = null

    init {
        channel.setMethodCallHandler { call, result ->
            when (call.method) {
                "supported" -> result.success(Build.VERSION.SDK_INT >= 29)
                "to" -> result.success(PhoneSoundService.to)
                "stop" -> {
                    PhoneSoundService.running?.end(null)
                    result.success(null)
                }
                "low" -> {
                    PhoneSoundService.running?.setLow(call.arguments as Boolean)
                    result.success(null)
                }
                "start" -> if (Build.VERSION.SDK_INT < 29 || waiting != null) result.success(false) else {
                    waiting = result
                    wanted = Intent(activity, PhoneSoundService::class.java)
                    for (key in listOf("address", "host", "name")) wanted!!.putExtra(key, call.argument<String>(key))
                    wanted!!.putExtra("low", call.argument<Boolean>("low") ?: false)
                    askToRecord()
                }
                else -> result.notImplemented()
            }
        }
        PhoneSoundService.changed = { to, problem ->
            channel.invokeMethod("changed", mapOf("to" to to, "problem" to problem))
        }
    }

    private fun askToRecord() {
        val want = mutableListOf(Manifest.permission.RECORD_AUDIO)
        if (Build.VERSION.SDK_INT >= 33) want += Manifest.permission.POST_NOTIFICATIONS
        val missing = want.filter { activity.checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
        if (missing.isEmpty()) askToCapture() else activity.requestPermissions(missing.toTypedArray(), ASK_RECORD)
    }

    fun onRequestPermissionsResult(code: Int): Boolean {
        if (code != ASK_RECORD) return false
        // It also works without the notification.
        if (activity.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) {
            askToCapture()
        } else {
            val result = waiting
            waiting = null
            result?.error("permission", "Allow Aria to record audio in the phone's settings", null)
        }
        return true
    }

    @Suppress("DEPRECATION")
    private fun askToCapture() {
        val manager = activity.getSystemService(MediaProjectionManager::class.java)
        // Not the choice of a single app: the sound is that of all of them.
        val ask = if (Build.VERSION.SDK_INT >= 34) {
            manager.createScreenCaptureIntent(MediaProjectionConfig.createConfigForDefaultDisplay())
        } else {
            manager.createScreenCaptureIntent()
        }
        activity.startActivityForResult(ask, ASK_CAPTURE)
    }

    fun onActivityResult(code: Int, answer: Int, data: Intent?): Boolean {
        if (code != ASK_CAPTURE) return false
        val result = waiting
        waiting = null
        if (answer == Activity.RESULT_OK && data != null) {
            activity.startForegroundService(wanted!!.putExtra("answer", answer).putExtra("data", data))
            result?.success(true)
        } else {
            result?.success(false)
        }
        return true
    }

    private companion object {
        const val ASK_RECORD = 7101
        const val ASK_CAPTURE = 7102
    }
}
