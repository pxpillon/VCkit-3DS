import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'hotspot.dart';

/// Talks to VCkit Link, the companion app running on the 3DS.
/// Discovery: UDP `VCKIT?` broadcast to port 17501; the 3DS answers `VCKIT! <http port> <api>`.
const discoveryPort = 17501;

class Found3ds {
  Found3ds(this.ip, this.port);
  final String ip;
  final int port;
}

/// Ask the local network for 3DSes running VCkit Link.
Future<List<Found3ds>> discover3ds({Duration wait = const Duration(seconds: 2)}) async {
  final found = <String, Found3ds>{};
  final socks = <RawDatagramSocket>[];
  final subs = <StreamSubscription>[];

  // One socket per network the tablet is on (home Wi-Fi, VCkit Wi-Fi, ...). A socket that
  // isn't tied to one sends only on Android's main network, which may not be the 3DS's.
  final local = <String>{};
  for (final i in await NetworkInterface.list(type: InternetAddressType.IPv4)) {
    if (RegExp(r'^(rmnet|ccmni|tun|dummy|lo)').hasMatch(i.name)) continue; // mobile data, VPN
    for (final a in i.addresses) {
      if (!a.isLoopback) local.add(a.address);
    }
  }
  for (final addr in [null, ...local]) {
    try {
      final s = await RawDatagramSocket.bind(addr == null ? InternetAddress.anyIPv4 : InternetAddress(addr), 0);
      s.broadcastEnabled = true;
      socks.add(s);
      subs.add(s.listen((e) {
        if (e != RawSocketEvent.read) return;
        final d = s.receive();
        if (d == null) return;
        final parts = utf8.decode(d.data, allowMalformed: true).trim().split(' ');
        if (parts.length >= 2 && parts[0] == 'VCKIT!') {
          found[d.address.address] = Found3ds(d.address.address, int.tryParse(parts[1]) ?? 17500);
        }
      }));
    } catch (_) {}
  }

  final msg = utf8.encode('VCKIT?');
  void send(RawDatagramSocket s, String to) {
    try {
      s.send(msg, InternetAddress(to), discoveryPort);
    } catch (_) {}
  }

  final hotspot = await Hotspot.address();
  // a few tries: Wi-Fi drops broadcast packets now and then
  for (var round = 0; round < 3; round++) {
    for (final s in socks) {
      send(s, '255.255.255.255');
      final me = s.address.address;
      if (me != '0.0.0.0') send(s, me.replaceFirst(RegExp(r'\.\d+$'), '.255')); // most Wi-Fi is /24
      // On VCkit Wi-Fi only a handful of addresses exist: ask each one directly too, in case
      // broadcasts don't get through.
      if (round == 0 && me == hotspot) {
        final base = me.replaceFirst(RegExp(r'\.\d+$'), '.');
        for (var h = 1; h < 255; h++) {
          if ('$base$h' != me) send(s, '$base$h');
        }
      }
    }
    await Future.delayed(wait ~/ 3);
  }
  for (final sub in subs) {
    await sub.cancel();
  }
  for (final s in socks) {
    s.close();
  }
  return found.values.toList();
}

/// A title installed on the 3DS SD card.
class InstalledTitle {
  InstalledTitle({required this.id, required this.version, required this.product,
      required this.name, required this.longName, required this.publisher});

  factory InstalledTitle.fromJson(Map<String, dynamic> j) => InstalledTitle(
        id: int.parse(j['id'] as String, radix: 16),
        version: j['version'] as int? ?? 0,
        product: j['product'] as String? ?? '',
        name: j['name'] as String? ?? '',
        longName: j['long'] as String? ?? '',
        publisher: j['publisher'] as String? ?? '',
      );

  final int id, version;
  final String product, name, longName, publisher;

  int get uniqueId => (id >> 8) & 0xFFFFF;
  String get idHex => id.toRadixString(16).toUpperCase().padLeft(16, '0');

  /// Built by VCkit: our product code and our ID range.
  bool get isVckit => product.startsWith('CTR-P-V') && uniqueId >= 0xC0000 && uniqueId < 0xF0000;

  String get versionText => 'v${version >> 10}.${(version >> 4) & 63}.${version & 15}';
}

/// A save file on the 3DS (snes9x_3ds/saves/NAME.srm).
class SaveStat {
  SaveStat({required this.exists, this.size = 0, this.modified, this.crc});

  factory SaveStat.fromJson(Map<String, dynamic> j, Duration clockOffset) {
    final m = j['mtime'] as int?;
    // Before 2010 means the 3DS didn't give a real date.
    final modified = m == null || m < 1262304000
        ? null
        : DateTime.fromMillisecondsSinceEpoch(m * 1000, isUtc: true).subtract(clockOffset).toLocal();
    return SaveStat(exists: j['exists'] == true, size: j['size'] as int? ?? 0, modified: modified, crc: j['crc'] as int?);
  }

  final bool exists;
  final int size;
  final DateTime? modified;
  final int? crc;
}

/// Title version as the 3DS stores it, from (major, minor, micro).
int titleVersion((int, int, int) v) => (v.$1 << 10) | (v.$2 << 4) | v.$3;

class LinkClient {
  LinkClient(this.ip, [this.port = 17500]);
  final String ip;
  final int port;

  Future<Uint8List> _get(String path, {Map<String, String>? query, Duration timeout = const Duration(seconds: 20)}) =>
      _request('GET', path, query: query, timeout: timeout);

  Future<Uint8List> _request(String method, String path,
      {Map<String, String>? query, Uint8List? body, Duration timeout = const Duration(seconds: 20)}) async {
    final http = HttpClient()..connectionTimeout = const Duration(seconds: 5);
    try {
      final req = await http.openUrl(method, Uri(scheme: 'http', host: ip, port: port, path: path, queryParameters: query));
      if (body != null) {
        req.contentLength = body.length;
        req.add(body);
      }
      final res = await req.close().timeout(timeout);
      final bytes = await res.fold<BytesBuilder>(BytesBuilder(), (b, d) => b..add(d)).timeout(timeout);
      if (res.statusCode != 200) throw HttpException('3DS answered ${res.statusCode} for $path');
      return bytes.takeBytes();
    } finally {
      http.close(force: true);
    }
  }

  /// VCkit Link's API version (1 = game list only, 2 = saves too).
  int api = 0;

  /// The 3DS clock has no time zone: its "now" minus the real now, rounded to 15 minutes.
  Duration clockOffset = Duration.zero;

  Future<bool> ping() async {
    try {
      final j = jsonDecode(utf8.decode(await _get('/info', timeout: const Duration(seconds: 4))));
      if (j is! Map || j['app'] != 'VCkit Link') return false;
      api = j['api'] as int? ?? 1;
      final t = j['time'] as int?;
      if (t != null) {
        final diff = t - DateTime.now().millisecondsSinceEpoch ~/ 1000;
        clockOffset = Duration(seconds: (diff / 900).round() * 900);
      }
      return true;
    } catch (_) {
      return false;
    }
  }

  bool get hasSaves => api >= 2;

  Future<SaveStat> saveStat(String name) async {
    final j = jsonDecode(utf8.decode(await _get('/save/stat', query: {'name': name})));
    return SaveStat.fromJson(j as Map<String, dynamic>, clockOffset);
  }

  Future<Uint8List> getSave(String name) => _get('/save', query: {'name': name});

  Future<SaveStat> putSave(String name, Uint8List bytes) async {
    final j = jsonDecode(utf8.decode(await _request('PUT', '/save', query: {'name': name}, body: bytes)));
    return SaveStat.fromJson(j as Map<String, dynamic>, clockOffset);
  }

  Future<List<InstalledTitle>> titles() async {
    final j = jsonDecode(utf8.decode(await _get('/titles', timeout: const Duration(seconds: 60)), allowMalformed: true));
    return [for (final t in j as List) InstalledTitle.fromJson(t as Map<String, dynamic>)];
  }

  // VCkit Link answers one request at a time, so icons are fetched one after another.
  Future<void> _iconQueue = Future.value();

  /// The title's 48x48 icon as a BMP, or null (a few tries, one request at a time).
  Future<Uint8List?> icon(InstalledTitle t) {
    final done = Completer<Uint8List?>();
    _iconQueue = _iconQueue.then((_) async {
      Uint8List? bmp;
      for (var attempt = 0; attempt < 3 && bmp == null; attempt++) {
        try {
          bmp = smdhIconBmp(await _get('/smdh/${t.idHex}', timeout: const Duration(seconds: 10)));
          if (bmp == null) break; // title has no readable icon: don't ask again
        } catch (_) {
          await Future.delayed(Duration(milliseconds: 300 * (attempt + 1)));
        }
      }
      done.complete(bmp);
    });
    return done.future;
  }
}

/// Decode the large icon of an SMDH (48x48 RGB565, 8x8 tiles in Z-order) into a BMP file.
Uint8List? smdhIconBmp(Uint8List smdh) {
  const off = 0x24C0, w = 48, h = 48;
  if (smdh.length < off + w * h * 2 || String.fromCharCodes(smdh.sublist(0, 4)) != 'SMDH') return null;
  final src = ByteData.sublistView(smdh, off, off + w * h * 2);
  final rgb = Uint8List(w * h * 4); // BGRA, top row first
  var i = 0;
  for (var ty = 0; ty < h ~/ 8; ty++) {
    for (var tx = 0; tx < w ~/ 8; tx++) {
      for (var k = 0; k < 64; k++) {
        final x = tx * 8 + ((k & 1) | ((k >> 1) & 2) | ((k >> 2) & 4));
        final y = ty * 8 + (((k >> 1) & 1) | ((k >> 2) & 2) | ((k >> 3) & 4));
        final v = src.getUint16(i++ * 2, Endian.little);
        final p = (y * w + x) * 4;
        rgb[p] = (v & 31) * 255 ~/ 31;
        rgb[p + 1] = ((v >> 5) & 63) * 255 ~/ 63;
        rgb[p + 2] = (v >> 11) * 255 ~/ 31;
        rgb[p + 3] = 255;
      }
    }
  }
  final bmp = ByteData(54 + rgb.length);
  bmp
    ..setUint8(0, 0x42)
    ..setUint8(1, 0x4D)
    ..setUint32(2, 54 + rgb.length, Endian.little)
    ..setUint32(10, 54, Endian.little)
    ..setUint32(14, 40, Endian.little)
    ..setInt32(18, w, Endian.little)
    ..setInt32(22, -h, Endian.little) // negative height: rows go top to bottom
    ..setUint16(26, 1, Endian.little)
    ..setUint16(28, 32, Endian.little);
  final out = bmp.buffer.asUint8List();
  out.setRange(54, out.length, rgb);
  return out;
}
