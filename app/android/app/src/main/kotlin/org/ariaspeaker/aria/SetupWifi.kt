package org.ariaspeaker.aria

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.net.wifi.WifiNetworkSpecifier
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.PatternMatcher
import io.flutter.plugin.common.BinaryMessenger
import io.flutter.plugin.common.MethodChannel

/**
 * Connects the app to a new speaker's open network "Aria-Setup-XXXX" (lib/setup_wifi.dart).
 * That network has no internet, so the app's sockets must be bound to it: otherwise Android
 * sends them over mobile data.
 */
class SetupWifi(context: Context, messenger: BinaryMessenger) {
    private val connectivity = context.getSystemService(ConnectivityManager::class.java)
    private val main = Handler(Looper.getMainLooper())
    private var callback: ConnectivityManager.NetworkCallback? = null

    init {
        MethodChannel(messenger, "aria/setup_wifi").setMethodCallHandler { call, result ->
            when (call.method) {
                "pick" -> if (Build.VERSION.SDK_INT >= 29) pick(result) else result.success(false)
                "useCurrent" -> request(wifi().build(), 10_000, result)
                "leave" -> {
                    leave()
                    result.success(null)
                }
                else -> result.notImplemented()
            }
        }
    }

    private fun wifi() = NetworkRequest.Builder()
        .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
        .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)

    @androidx.annotation.RequiresApi(29)
    private fun pick(result: MethodChannel.Result) {
        val networks = WifiNetworkSpecifier.Builder()
            .setSsidPattern(PatternMatcher("Aria-Setup-", PatternMatcher.PATTERN_PREFIX))
            .build()
        // Android's dialog stays open while it looks; it ends when the user cancels it.
        request(wifi().setNetworkSpecifier(networks).build(), 120_000, result)
    }

    private fun request(request: NetworkRequest, timeoutMs: Int, result: MethodChannel.Result) {
        leave()
        var answered = false
        val cb = object : ConnectivityManager.NetworkCallback() {
            override fun onAvailable(network: Network) = answer(true, network)
            override fun onUnavailable() = answer(false, null)

            private fun answer(ok: Boolean, network: Network?) {
                main.post {
                    if (callback !== this) return@post
                    if (ok) connectivity.bindProcessToNetwork(network) else callback = null
                    if (!answered) result.success(ok)
                    answered = true
                }
            }
        }
        callback = cb
        connectivity.requestNetwork(request, cb, timeoutMs)
    }

    fun leave() {
        connectivity.bindProcessToNetwork(null)
        callback?.let { connectivity.unregisterNetworkCallback(it) }
        callback = null
    }
}
