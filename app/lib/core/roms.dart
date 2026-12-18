import 'dart:io';
import 'dart:typed_data';

import 'package:archive/archive_io.dart';

/// Systems VCkit can build for. Systems without a 3DS template never show up.
enum RomSystem { snes }

extension RomSystemInfo on RomSystem {
  String get label => switch (this) { RomSystem.snes => 'SNES' };
  String get fullName => switch (this) { RomSystem.snes => 'Super Nintendo' };
  String get template => switch (this) { RomSystem.snes => 'snes9x' };
}

const _snesExts = {'.sfc', '.smc', '.fig', '.swc'};

String? _ext(String name) {
  final i = name.lastIndexOf('.');
  return i < 0 ? null : name.substring(i).toLowerCase();
}

String _base(String path) => path.split(RegExp(r'[/\\]')).last;

/// A game found on disk: a loose ROM file, or a ROM inside a .zip.
class RomEntry {
  RomEntry({required this.path, this.zipEntry, required this.system});

  final String path;
  final String? zipEntry;
  final RomSystem system;

  /// File name of the ROM itself (inside the zip if zipped).
  String get romFileName => _base(zipEntry ?? path);

  /// "Super Mario RPG - Legend of the Seven Stars (USA).sfc" -> "Super Mario RPG - Legend of the Seven Stars"
  String get cleanName {
    var n = romFileName;
    final dot = n.lastIndexOf('.');
    if (dot > 0) n = n.substring(0, dot);
    n = n.replaceAll(RegExp(r'\s*[\(\[][^\)\]]*[\)\]]'), '');
    return n.replaceAll('_', ' ').trim();
  }

  String get title {
    final i = cleanName.indexOf(' - ');
    return i < 0 ? cleanName : cleanName.substring(0, i).trim();
  }

  String get subtitle {
    final i = cleanName.indexOf(' - ');
    return i < 0 ? '' : cleanName.substring(i + 3).trim();
  }

  Future<Uint8List> readBytes() async {
    if (zipEntry == null) return File(path).readAsBytes();
    final input = InputFileStream(path);
    try {
      final archive = ZipDecoder().decodeStream(input);
      final f = archive.files.firstWhere((f) => f.name == zipEntry);
      return Uint8List.fromList(f.content);
    } finally {
      await input.close();
    }
  }
}

/// Look at one file and say whether it is a game we support.
Future<RomEntry?> inspectFile(String path) async {
  final ext = _ext(path);
  if (_snesExts.contains(ext)) return RomEntry(path: path, system: RomSystem.snes);
  if (ext == '.zip') {
    InputFileStream? input;
    try {
      input = InputFileStream(path);
      final archive = ZipDecoder().decodeStream(input);
      for (final f in archive.files) {
        if (f.isFile && _snesExts.contains(_ext(f.name))) {
          return RomEntry(path: path, zipEntry: f.name, system: RomSystem.snes);
        }
      }
    } catch (_) {
      // Not a readable zip: skip it.
    } finally {
      await input?.close();
    }
  }
  return null;
}

/// Scan a ROM folder (and its subfolders) for supported games.
Future<List<RomEntry>> scanFolder(String dir) async {
  final found = <RomEntry>[];
  final d = Directory(dir);
  if (!await d.exists()) return found;
  await for (final e in d.list(recursive: true, followLinks: false).handleError((_) {})) {
    if (e is! File) continue;
    final rom = await inspectFile(e.path);
    if (rom != null) found.add(rom);
  }
  found.sort((a, b) => a.cleanName.toLowerCase().compareTo(b.cleanName.toLowerCase()));
  return found;
}
