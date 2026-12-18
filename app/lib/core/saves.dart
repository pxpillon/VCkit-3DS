import 'dart:io';
import 'dart:typed_data';

import 'package:archive/archive.dart';

import 'roms.dart';

/// A battery save (.srm) found for a game, e.g. from RetroArch on this device.
class SaveFile {
  SaveFile(this.path, this.size, this.modified);
  final String path;
  final int size;
  final DateTime modified;

  String get name => path.split('/').last;
  String get folder {
    final parts = path.split('/');
    return parts.length < 2 ? '' : parts[parts.length - 2];
  }
}

/// Where RetroArch on Android usually keeps saves. Android/data is usually
/// blocked to other apps on Android 11+, so that one may simply not be readable.
const _saveRoots = [
  '/storage/emulated/0/RetroArch/saves',
  '/storage/emulated/0/Android/data/com.retroarch/files/saves',
  '/storage/emulated/0/Android/data/com.retroarch.aarch64/files/saves',
];

String _stripExt(String name) {
  final dot = name.lastIndexOf('.');
  return dot > 0 ? name.substring(0, dot) : name;
}

/// Save names that could belong to [rom]. RetroArch names a save after the file it
/// opened, so a zipped game's save is named after the zip.
Set<String> saveNamesFor(RomEntry rom) => {
      '${_stripExt(rom.romFileName)}.srm'.toLowerCase(),
      '${_stripExt(rom.path.split(RegExp(r'[/\\]')).last)}.srm'.toLowerCase(),
    };

/// Look next to the ROM and in RetroArch's save folders (one level of core
/// subfolders deep). Newest first.
Future<List<SaveFile>> findSaves(RomEntry rom) async {
  final names = saveNamesFor(rom);
  final found = <String, SaveFile>{};
  Future<void> look(Directory dir, int depth) async {
    try {
      await for (final e in dir.list(followLinks: false)) {
        if (e is File && names.contains(e.path.split('/').last.toLowerCase())) {
          final st = await e.stat();
          found[e.path] = SaveFile(e.path, st.size, st.modified);
        } else if (e is Directory && depth > 0) {
          await look(e, depth - 1);
        }
      }
    } catch (_) {
      // Folder missing or not readable: nothing there for us.
    }
  }

  await look(File(rom.path).parent, 0);
  for (final r in _saveRoots) {
    await look(Directory(r), 1);
  }
  return found.values.toList()..sort((a, b) => b.modified.compareTo(a.modified));
}

/// SNES save memory is 2 KB to 128 KB in powers of two; some tools add a
/// 512-byte header, which Snes9x skips. Returns a warning, or null if it looks right.
String? checkSnesSave(Uint8List bytes) {
  final n = bytes.length;
  if (n == 0) return 'This save file is empty.';
  if (n > 0x20000 + 512) return "This file is too big to be a SNES save.";
  bool pow2(int v) => v >= 0x800 && v <= 0x20000 && (v & (v - 1)) == 0;
  if (pow2(n) || pow2(n - 512)) return null;
  return "This file's size is unusual for a SNES save. It might still work.";
}

/// Changes whenever the save's contents change; the 3DS copies a save in once per stamp.
int saveStamp(Uint8List bytes) => getCrc32(bytes) & 0x7fffffff;
