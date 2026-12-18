import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:archive/archive.dart' show getCrc32;
import 'package:path_provider/path_provider.dart';

import 'library.dart';
import 'link.dart';
import 'roms.dart';
import 'saves.dart';

/// How the two copies of a game's save compare.
///
/// The app remembers the save's checksum after every sync (the "base"), like Syncthing or
/// Dropbox do. That tells "only one side changed" apart from "both sides changed",
/// which dates alone can't: a newer tablet save may still wipe progress made on the 3DS.
enum SyncStatus {
  none, // no save anywhere
  onlyTablet,
  only3ds,
  same,
  tabletNewer, // only the tablet changed since the last sync
  threeDsNewer, // only the 3DS changed since the last sync
  conflict, // both changed, or both had a save before the first sync
}

SyncStatus classify({int? threeDs, int? tablet, int? base}) {
  if (threeDs == null && tablet == null) return SyncStatus.none;
  if (threeDs == null) return SyncStatus.onlyTablet;
  if (tablet == null) return SyncStatus.only3ds;
  if (threeDs == tablet) return SyncStatus.same;
  if (base == tablet) return SyncStatus.threeDsNewer;
  if (base == threeDs) return SyncStatus.tabletNewer;
  return SyncStatus.conflict;
}

int saveCrc(Uint8List bytes) => getCrc32(bytes);

/// Where the tablet copy of a game's save is, or would go.
class TabletSave {
  TabletSave(this.path, {this.bytes, this.modified});
  final String path;
  final Uint8List? bytes; // null: no save on the tablet yet
  final DateTime? modified;
  int? get crc => bytes == null ? null : saveCrc(bytes!);
}

/// A copy kept before a save was replaced.
class HistoryEntry {
  HistoryEntry(this.file, this.at, this.from);
  final File file;
  final DateTime at;
  final String from; // '3ds' or 'tablet': where this copy was
}

const _retroArchSaves = '/storage/emulated/0/RetroArch/saves';
const _keepPerGame = 30;

String _stripExt(String n) {
  final i = n.lastIndexOf('.');
  return i > 0 ? n.substring(0, i) : n;
}

/// The name Snes9x 3DS uses for this game's save: the ROM file name without its extension.
String threeDsSaveName(BuiltCia c) => _stripExt(c.romName);

/// Find the tablet's save for a game (newest match), or where a new one should go:
/// RetroArch's save folder, named after the file RetroArch would open (the zip for zipped games).
Future<TabletSave> findTabletSave(BuiltCia c, RomEntry? rom) async {
  if (rom != null) {
    final found = await findSaves(rom);
    if (found.isNotEmpty) {
      final f = File(found.first.path);
      return TabletSave(f.path, bytes: await f.readAsBytes(), modified: found.first.modified);
    }
  }
  final opened = rom == null ? c.romName : rom.path.split(RegExp(r'[/\\]')).last;
  return TabletSave('$_retroArchSaves/${_stripExt(opened)}.srm');
}

/// Remembers the last synced checksum per game and keeps a history of replaced saves.
class SaveSyncStore {
  late Directory _dir;
  Map<String, dynamic> _state = {};

  Future<void> init({Directory? dir}) async {
    _dir = dir ?? Directory('${(await getApplicationDocumentsDirectory()).path}/save_sync');
    await _dir.create(recursive: true);
    final f = File('${_dir.path}/state.json');
    if (await f.exists()) {
      try {
        _state = jsonDecode(await f.readAsString()) as Map<String, dynamic>;
      } catch (_) {}
    }
  }

  int? baseCrc(int uniqueId) => (_state['$uniqueId'] as Map?)?['crc'] as int?;

  Future<void> setBase(int uniqueId, int crc) async {
    _state['$uniqueId'] = {'crc': crc, 'at': DateTime.now().toIso8601String()};
    await File('${_dir.path}/state.json').writeAsString(jsonEncode(_state), flush: true);
  }

  Directory _historyDir(int uniqueId) => Directory('${_dir.path}/history/$uniqueId');

  Future<void> keep(int uniqueId, Uint8List bytes, String from) async {
    final d = _historyDir(uniqueId);
    await d.create(recursive: true);
    final stamp = DateTime.now().toIso8601String().replaceAll(':', '-').split('.').first;
    await File('${d.path}/${stamp}__$from.srm').writeAsBytes(bytes, flush: true);
    final all = await history(uniqueId);
    for (final old in all.skip(_keepPerGame)) {
      await old.file.delete();
    }
  }

  Future<List<HistoryEntry>> history(int uniqueId) async {
    final d = _historyDir(uniqueId);
    if (!await d.exists()) return [];
    final out = <HistoryEntry>[];
    await for (final f in d.list()) {
      if (f is! File || !f.path.endsWith('.srm')) continue;
      final name = f.path.split('/').last.replaceAll('.srm', '');
      final parts = name.split('__');
      final at = DateTime.tryParse(parts.first.replaceFirstMapped(RegExp(r'T(\d+)-(\d+)-(\d+)'), (m) => 'T${m[1]}:${m[2]}:${m[3]}'));
      out.add(HistoryEntry(f, at ?? (await f.stat()).modified, parts.length > 1 ? parts[1] : '?'));
    }
    out.sort((a, b) => b.at.compareTo(a.at));
    return out;
  }
}

/// The copy operations. Every save that gets replaced goes into the history first.
class SaveSync {
  SaveSync(this.store);
  final SaveSyncStore store;

  Future<void> toTablet(LinkClient link, BuiltCia c, TabletSave tablet, {Uint8List? bytes}) async {
    final data = bytes ?? await link.getSave(threeDsSaveName(c));
    final warn = checkSnesSave(data);
    if (data.isEmpty || (warn != null && data.length > 0x20000 + 512)) throw Exception(warn ?? 'Empty save');
    if (tablet.bytes != null) await store.keep(c.uniqueId, tablet.bytes!, 'tablet');
    final f = File(tablet.path);
    await f.parent.create(recursive: true);
    await f.writeAsBytes(data, flush: true);
    if (bytes == null) await store.setBase(c.uniqueId, saveCrc(data));
  }

  Future<void> to3ds(LinkClient link, BuiltCia c, TabletSave tablet, {Uint8List? bytes}) async {
    final data = bytes ?? tablet.bytes;
    if (data == null) throw Exception('No tablet save to send');
    final name = threeDsSaveName(c);
    final current = await link.saveStat(name);
    if (current.exists) await store.keep(c.uniqueId, await link.getSave(name), '3ds');
    final after = await link.putSave(name, data);
    if (after.crc != saveCrc(data)) throw Exception("The 3DS didn't store the save correctly");
    if (bytes == null) await store.setBase(c.uniqueId, saveCrc(data));
  }
}
