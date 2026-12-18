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
    // Hotspot interfaces are usually named swlan0 / ap0 / softap0 / wlan1. Phones differ, so
    // failing that, take any private-network address that isn't the normal Wi-Fi (wlan0),
    // mobile data (rmnet, ccmni) or a VPN (tun).
    String? guess;
    for (final i in ifaces) {
      for (final a in i.addresses) {
        if (a.isLoopback) continue;
        if (RegExp(r'^(swlan|ap|softap|wlan[1-9])').hasMatch(i.name)) return a.address;
        if (!RegExp(r'^(wlan0|rmnet|ccmni|tun|dummy|lo)').hasMatch(i.name) && _isPrivate(a.address)) {
          guess ??= a.address;
        }
      }
    }
    return guess;
  }

  static bool _isPrivate(String ip) =>
      ip.startsWith('192.168.') || ip.startsWith('10.') || RegExp(r'^172\.(1[6-9]|2\d|3[01])\.').hasMatch(ip);

  /// Every network address the tablet has, e.g. "swlan0 192.168.43.1", for the help text.
  static Future<List<String>> allAddresses() async {
    final ifaces = await NetworkInterface.list(type: InternetAddressType.IPv4);
    return [
      for (final i in ifaces)
        for (final a in i.addresses)
          if (!a.isLoopback) '${i.name} ${a.address}'
    ];
  }
}
