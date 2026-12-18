import 'dart:convert';
import 'dart:io';

import 'package:path_provider/path_provider.dart';

import 'start_settings.dart';

/// A CIA that VCkit built. Stored as `id.cia`, `id.json` and `id.png` in the library folder.
class BuiltCia {
  BuiltCia({
    required this.id,
    required this.title,
    required this.subtitle,
    required this.publisher,
    required this.year,
    required this.system,
    required this.uniqueId,
    required this.romName,
    required this.builtAt,
    this.build = 0,
    this.romCrc,
    this.start = const StartSettings(),
  });

  final String id; // also the file name stem, safe for URLs
  final String title, subtitle, publisher, year, system, romName;
  final int uniqueId;
  final DateTime builtAt;
  final int build; // rebuild counter, sets the title version
  final int? romCrc; // checksum of the ROM, identifies the game
  final StartSettings start; // starting video settings packed into the CIA

  String get titleIdHex => '00040000${(uniqueId << 8).toRadixString(16).padLeft(8, '0').toUpperCase()}';

  Map<String, dynamic> toJson() => {
        'id': id, 'title': title, 'subtitle': subtitle, 'publisher': publisher, 'year': year,
        'system': system, 'uniqueId': uniqueId, 'romName': romName, 'builtAt': builtAt.toIso8601String(), 'build': build, 'romCrc': romCrc, 'start': start.toJson(),
      };

  factory BuiltCia.fromJson(Map<String, dynamic> j) => BuiltCia(
        id: j['id'], title: j['title'], subtitle: j['subtitle'] ?? '', publisher: j['publisher'] ?? '',
        year: j['year'] ?? '', system: j['system'] ?? '', uniqueId: j['uniqueId'], romName: j['romName'] ?? '',
        builtAt: DateTime.parse(j['builtAt']), build: j['build'] ?? 0,
        romCrc: j['romCrc'],
        start: StartSettings.fromJson(j['start']),
      );
}

class CiaLibrary {
  late Directory dir;

  Future<void> init() async {
    final base = await getApplicationDocumentsDirectory();
    dir = Directory('${base.path}/cias');
    await dir.create(recursive: true);
  }

  File ciaFile(String id) => File('${dir.path}/$id.cia');
  File iconFile(String id) => File('${dir.path}/$id.png');
  File _meta(String id) => File('${dir.path}/$id.json');

  Future<List<BuiltCia>> list() async {
    final out = <BuiltCia>[];
    await for (final f in dir.list()) {
      if (f is File && f.path.endsWith('.json')) {
        try {
          out.add(BuiltCia.fromJson(jsonDecode(await f.readAsString())));
        } catch (_) {}
      }
    }
    out.sort((a, b) => b.builtAt.compareTo(a.builtAt));
    return out;
  }

  Future<void> save(BuiltCia c) => _meta(c.id).writeAsString(jsonEncode(c.toJson()));

  Future<void> delete(BuiltCia c) async {
    for (final f in [ciaFile(c.id), iconFile(c.id), _meta(c.id)]) {
      if (await f.exists()) await f.delete();
    }
  }
}
