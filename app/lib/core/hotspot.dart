import 'dart:io';

import 'package:flutter/services.dart';
import 'package:permission_handler/permission_handler.dart';

/// VCkit Wi-Fi: a private network from the tablet (Android "local-only hotspot") for when the
/// home router won't let the tablet and the 3DS talk. No internet on it; Android picks the
/// name, password and band.
class HotspotInfo {
  HotspotInfo(this.ssid, this.password, this.security);
  final String ssid, password;
  final int security; // 0 open, 1 WPA2, 2 WPA3/WPA2 mixed, 3 WPA3 only, -1 unknown

  /// The 3DS can join WPA2 networks (and WPA3/WPA2 mixed ones as WPA2), not WPA3-only ones.
  bool get threeDsCanJoin => security != 3;
  String get securityText => switch (security) {
        0 => 'Open',
        1 => 'WPA2',
        2 => 'WPA2/WPA3',
        3 => 'WPA3 only',
        _ => 'WPA2',
      };
}

class Hotspot {
  static const _ch = MethodChannel('vckit/native');
  static HotspotInfo? current;
  static void Function()? onStopped;

  static void _listen() {
    _ch.setMethodCallHandler((call) async {
      if (call.method == 'hotspotStopped') {
        current = null;
        onStopped?.call();
      }
    });
  }

  /// Ask for the permission Android needs, then start. Returns an error text, or null.
  static Future<String?> start() async {
    _listen();
    final perm = await _permission();
    if (perm != null) return perm;
    try {
      final m = await _ch.invokeMapMethod<String, dynamic>('startHotspot');
      current = HotspotInfo(m?['ssid'] as String? ?? '?', m?['password'] as String? ?? '', m?['security'] as int? ?? -1);
      return null;
    } on PlatformException catch (e) {
      return "Couldn't start VCkit Wi-Fi: ${e.message}";
    }
  }

  static Future<void> stop() async {
    await _ch.invokeMethod('stopHotspot');
    current = null;
  }

  static Future<String?> _permission() async {
    // Android 13+: "Nearby devices". Older: location (and location must be switched on).
    if ((await Permission.nearbyWifiDevices.request()).isGranted) return null;
    if ((await Permission.locationWhenInUse.request()).isGranted) return null;
    return 'VCkit needs the "Nearby devices" permission to make its own Wi-Fi.';
  }

  /// The tablet's address on its own hotspot, if it's running.
  static Future<String?> address() async {
    if (current == null) return null;
    final ifaces = await NetworkInterface.list(type: InternetAddressType.IPv4);
    // Hotspot interfaces are usually swlan0 / ap0 / softap0 / wlan1, and the tablet is x.x.x.1.
    for (final i in ifaces) {
      if (RegExp(r'^(swlan|ap|softap|wlan1)').hasMatch(i.name)) {
        for (final a in i.addresses) {
          if (!a.isLoopback) return a.address;
        }
      }
    }
    return null;
  }
}
