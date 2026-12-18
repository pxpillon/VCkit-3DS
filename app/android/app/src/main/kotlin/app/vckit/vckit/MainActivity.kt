package app.vckit.vckit

import android.net.wifi.WifiManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import io.flutter.embedding.android.FlutterActivity
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.plugin.common.MethodChannel

class MainActivity : FlutterActivity() {
    private var hotspot: WifiManager.LocalOnlyHotspotReservation? = null
    private var channel: MethodChannel? = null

    override fun configureFlutterEngine(flutterEngine: FlutterEngine) {
        super.configureFlutterEngine(flutterEngine)
        val ch = MethodChannel(flutterEngine.dartExecutor.binaryMessenger, "vckit/native")
        channel = ch
        ch.setMethodCallHandler { call, result ->
            when (call.method) {
                // Where Android unpacked makerom/bannertool (bundled as lib*.so).
                "nativeLibDir" -> result.success(applicationInfo.nativeLibraryDir)
                "startHotspot" -> startHotspot(result)
                "stopHotspot" -> {
                    hotspot?.close()
                    hotspot = null
                    result.success(null)
                }
                else -> result.notImplemented()
            }
        }
    }

    // A local-only hotspot: a private Wi-Fi network from the tablet, no internet, that the 3DS
    // can join when the home router keeps devices apart. Android picks its name, password and band.
    @Suppress("DEPRECATION")
    private fun startHotspot(result: MethodChannel.Result) {
        hotspot?.let {
            result.success(describe(it))
            return
        }
        val wifi = applicationContext.getSystemService(WIFI_SERVICE) as WifiManager
        var answered = false
        try {
            wifi.startLocalOnlyHotspot(object : WifiManager.LocalOnlyHotspotCallback() {
                override fun onStarted(reservation: WifiManager.LocalOnlyHotspotReservation) {
                    hotspot = reservation
                    if (!answered) { answered = true; result.success(describe(reservation)) }
                }

                override fun onStopped() {
                    hotspot = null
                    channel?.invokeMethod("hotspotStopped", null)
                }

                override fun onFailed(reason: Int) {
                    val why = when (reason) {
                        ERROR_NO_CHANNEL -> "no free Wi-Fi channel"
                        ERROR_TETHERING_DISALLOWED -> "hotspots aren't allowed on this device"
                        ERROR_INCOMPATIBLE_MODE -> "turn off the normal hotspot first"
                        else -> "error $reason"
                    }
                    if (!answered) { answered = true; result.error("failed", why, null) }
                }
            }, Handler(Looper.getMainLooper()))
        } catch (e: Exception) {
            if (!answered) { answered = true; result.error("failed", e.message ?: e.toString(), null) }
        }
    }

    @Suppress("DEPRECATION")
    private fun describe(r: WifiManager.LocalOnlyHotspotReservation): Map<String, Any?> {
        if (Build.VERSION.SDK_INT >= 30) {
            val c = r.softApConfiguration
            val ssid = if (Build.VERSION.SDK_INT >= 33) c.wifiSsid?.toString() else c.ssid
            return mapOf("ssid" to ssid?.trim('"'), "password" to c.passphrase, "security" to c.securityType)
        }
        val c = r.wifiConfiguration
        return mapOf("ssid" to c?.SSID?.trim('"'), "password" to c?.preSharedKey?.trim('"'), "security" to -1)
    }

    override fun onDestroy() {
        hotspot?.close()
        hotspot = null
        super.onDestroy()
    }
}
