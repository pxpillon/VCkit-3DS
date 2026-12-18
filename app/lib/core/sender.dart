import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'hotspot.dart';

/// Tiny web server that lets FBI download CIAs from this device over Wi-Fi.
/// Runs only while the app is open.
class CiaServer {
  HttpServer? _server;
  late Directory _root;

  int? get port => _server?.port;

  Future<void> start(Directory root) async {
    _root = root;
    for (var p = 8080; p < 8090 && _server == null; p++) {
      try {
        _server = await HttpServer.bind(InternetAddress.anyIPv4, p);
      } on SocketException {
        // port busy, try the next one
      }
    }
    _server?.listen(_handle);
  }

  Future<void> _handle(HttpRequest req) async {
    final name = Uri.decodeComponent(req.uri.path.replaceFirst('/', ''));
    final res = req.response;
    final file = File('${_root.path}/$name');
    if (req.method != 'GET' && req.method != 'HEAD' ||
        name.contains('/') || name.contains('..') || !name.endsWith('.cia') || !await file.exists()) {
      res.statusCode = HttpStatus.notFound;
      await res.close();
      return;
    }
    res.headers.contentType = ContentType('application', 'octet-stream');
    res.headers.contentLength = await file.length();
    if (req.method == 'GET') await res.addStream(file.openRead());
    await res.close();
  }

  /// This device's address on the local Wi-Fi.
  static Future<String?> localIp() async {
    final hs = await Hotspot.address(); // VCkit Wi-Fi on: the 3DS is on that network
    if (hs != null) return hs;
    final ifaces = await NetworkInterface.list(type: InternetAddressType.IPv4);
    String? fallback;
    for (final i in ifaces) {
      for (final a in i.addresses) {
        if (a.isLoopback) continue;
        if (i.name.startsWith('wlan')) return a.address;
        fallback ??= a.address;
      }
    }
    return fallback;
  }

  Future<String?> urlFor(String fileName) async {
    final ip = await localIp();
    if (ip == null || port == null) return null;
    return 'http://$ip:$port/${Uri.encodeComponent(fileName)}';
  }
}

/// Push download links to FBI's "Receive URLs over the network" screen (port 5000).
/// Returns when FBI says it is done, or on timeout.
Future<void> pushToFbi(String threeDsIp, List<String> urls) async {
  final sock = await Socket.connect(threeDsIp, 5000, timeout: const Duration(seconds: 5));
  try {
    final payload = utf8.encode(urls.join('\n'));
    final len = ByteData(4)..setUint32(0, payload.length);
    sock.add(len.buffer.asUint8List());
    sock.add(payload);
    await sock.flush();
    // FBI sends one byte back once it has finished downloading. If it just closes
    // the connection instead, the links were still delivered, so that counts too.
    try {
      await sock.first.timeout(const Duration(minutes: 15), onTimeout: () => Uint8List(0));
    } on StateError {
      // closed without a reply byte
    }
  } finally {
    sock.destroy();
  }
}
