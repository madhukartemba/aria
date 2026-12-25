package org.ariaspeaker.aria

import android.app.Activity
import android.content.ActivityNotFoundException
import android.content.Intent
import androidx.core.content.FileProvider
import io.flutter.plugin.common.BinaryMessenger
import io.flutter.plugin.common.MethodChannel
import java.io.File

/** Tells this app's version and hands a downloaded update to Android's installer (lib/updater.dart). */
class Updater(private val activity: Activity, messenger: BinaryMessenger) {
    init {
        MethodChannel(messenger, "aria/updater").setMethodCallHandler { call, result ->
            when (call.method) {
                "about" -> result.success(mapOf(
                    "version" to activity.packageManager.getPackageInfo(activity.packageName, 0).versionName,
                    "folder" to File(activity.cacheDir, "updates").path))   // the one in res/xml/shared_files.xml
                "install" -> install(File(call.arguments as String), result)
                else -> result.notImplemented()
            }
        }
    }

    /** The first time, Android asks whether this app may install apps. */
    private fun install(apk: File, result: MethodChannel.Result) {
        val uri = FileProvider.getUriForFile(activity, "${activity.packageName}.files", apk)
        try {
            activity.startActivity(Intent(Intent.ACTION_VIEW)
                .setDataAndType(uri, "application/vnd.android.package-archive")
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION))
            result.success(null)
        } catch (_: ActivityNotFoundException) {
            result.error("installer", "This phone does not install apps from files", null)
        }
    }
}
