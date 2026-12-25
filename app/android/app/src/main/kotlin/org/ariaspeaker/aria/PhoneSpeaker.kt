package org.ariaspeaker.aria

import android.content.Context
import android.content.Intent
import android.os.Build
import android.os.Handler
import android.os.Looper
import io.flutter.plugin.common.BinaryMessenger
import io.flutter.plugin.common.MethodChannel
import java.io.IOException
import java.net.DatagramSocket
import java.net.InetAddress

/**
 * Makes this phone a speaker that can be in a group (lib/phone_speaker.dart). PhoneSpeakerService
 * plays; that the leader sends to this phone is up to the app.
 */
class PhoneSpeaker(private val context: Context, messenger: BinaryMessenger) {
    private val channel = MethodChannel(messenger, "aria/phone_speaker")
    private val main = Handler(Looper.getMainLooper())

    init {
        channel.setMethodCallHandler { call, result ->
            when (call.method) {
                "supported" -> result.success(Build.VERSION.SDK_INT >= 26)
                "running" -> result.success(PhoneSpeakerService.running != null)
                "stats" -> result.success(PhoneSpeakerService.running?.stats())
                "stop" -> {
                    PhoneSpeakerService.running?.end(null)
                    result.success(null)
                }
                "start" -> if (Build.VERSION.SDK_INT < 26) result.success(null) else start(
                    call.argument<String>("id")!!, call.argument<String>("host")!!, call.argument<String>("name")!!, result)
                else -> result.notImplemented()
            }
        }
        PhoneSpeakerService.changed = { problem -> channel.invokeMethod("changed", problem) }
    }

    /** Answers with the address of this phone that the speaker at [host] can reach. */
    private fun start(id: String, host: String, name: String, result: MethodChannel.Result) {
        Thread {
            val address = try {
                DatagramSocket().use {      // sends nothing, only looks up the way there
                    it.connect(InetAddress.getByName(host), 7778)
                    it.localAddress.hostAddress
                }
            } catch (_: IOException) {
                null
            }
            main.post {
                if (address == null) {
                    result.error("address", "This phone is not on the Wi-Fi of $name", null)
                    return@post
                }
                context.startForegroundService(Intent(context, PhoneSpeakerService::class.java)
                    .putExtra("id", id).putExtra("name", name))
                result.success(address)
            }
        }.start()
    }
}
