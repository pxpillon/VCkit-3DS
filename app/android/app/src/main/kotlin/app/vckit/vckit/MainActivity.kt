package app.vckit.vckit

import io.flutter.embedding.android.FlutterActivity
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.plugin.common.MethodChannel

class MainActivity : FlutterActivity() {
    override fun configureFlutterEngine(flutterEngine: FlutterEngine) {
        super.configureFlutterEngine(flutterEngine)
        // Tells the app where Android unpacked makerom/bannertool (bundled as lib*.so).
        MethodChannel(flutterEngine.dartExecutor.binaryMessenger, "vckit/native").setMethodCallHandler { call, result ->
            when (call.method) {
                "nativeLibDir" -> result.success(applicationInfo.nativeLibraryDir)
                else -> result.notImplemented()
            }
        }
    }
}
