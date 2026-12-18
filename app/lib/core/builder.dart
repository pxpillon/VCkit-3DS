import 'dart:io';

import 'package:archive/archive.dart' show getCrc32;
import 'package:flutter/services.dart';
import 'package:path_provider/path_provider.dart';

import 'library.dart';
import 'start_settings.dart';
import 'roms.dart';
import 'saves.dart';

class BuildRequest {
  BuildRequest({
    required this.rom,
    required this.title,
    required this.subtitle,
    required this.publisher,
    required this.year,
    required this.iconPng,
    required this.bannerPng,
    this.start = const StartSettings(),
    this.save,
  });

  final RomEntry rom;
  final String title, subtitle, publisher, year;
  final Uint8List iconPng, bannerPng;
  final StartSettings start;

  /// A battery save to copy onto the 3DS the first time this build starts.
  final Uint8List? save;
}

class BuildError implements Exception {
  BuildError(this.message);
  final String message;
  @override
  String toString() => message;
}

/// Builds a CIA on the device: template emulator + ROM + art -> bannertool -> makerom.
class CiaBuilder {
  CiaBuilder(this.library);

  final CiaLibrary library;
  static const _native = MethodChannel('vckit/native');

  /// Bump to force a refresh. The copy is also refreshed whenever the bundled emulator's size changes.
  static const templateVersion = '4';

  String? _toolDir;

  Future<String> _tools() async =>
      _toolDir ??= (await _native.invokeMethod<String>('nativeLibDir'))!;

  /// Copy the emulator template out of the app's assets so the tools can read it.
  Future<Directory> _template(String name) async {
    final support = await getApplicationSupportDirectory();
    final dir = Directory('${support.path}/templates/$name');
    final marker = File('${dir.path}/.version');
    final elf = await rootBundle.load('assets/templates/$name/$name.elf');
    final stamp = '$templateVersion:${elf.lengthInBytes}';
    if (await marker.exists() && await marker.readAsString() == stamp) return dir;

    if (await dir.exists()) await dir.delete(recursive: true);
    final manifest = await AssetManifest.loadFromAssetBundle(rootBundle);
    final prefix = 'assets/templates/$name/';
    for (final asset in manifest.listAssets().where((a) => a.startsWith(prefix))) {
      final out = File('${dir.path}/${asset.substring(prefix.length)}');
      await out.parent.create(recursive: true);
      final data = await rootBundle.load(asset);
      await out.writeAsBytes(data.buffer.asUint8List(data.offsetInBytes, data.lengthInBytes));
    }
    await marker.writeAsString(stamp);
    return dir;
  }

  Future<void> _run(String tool, List<String> args, String workDir) async {
    final dir = await _tools();
    final r = await Process.run('$dir/lib$tool.so', args,
        workingDirectory: workDir, environment: {'LD_LIBRARY_PATH': dir});
    if (r.exitCode != 0) {
      throw BuildError('$tool failed (code ${r.exitCode}):\n${r.stdout}\n${r.stderr}'.trim());
    }
  }

  static Future<void> _copyDir(Directory from, Directory to) async {
    await to.create(recursive: true);
    await for (final e in from.list(recursive: true)) {
      final rel = e.path.substring(from.path.length);
      if (e is Directory) {
        await Directory('${to.path}$rel').create(recursive: true);
      } else if (e is File) {
        await File('${to.path}$rel').parent.create(recursive: true);
        await e.copy('${to.path}$rel');
      }
    }
  }

  /// Title ID comes from the ROM's checksum, so rebuilding the same game
  /// gives the same ID and installs over the old one as an update.
  static int uniqueIdFor(Uint8List rom) => _baseId(getCrc32(rom));
  static int _baseId(int crc) => 0xC0000 + (crc % 0x30000);

  /// Same game (same checksum) keeps its ID. A different game that happens to land
  /// on a taken ID moves to the next free one, so it never overwrites another game.
  static int pickUniqueId(int crc, List<BuiltCia> existing, {String? romName}) {
    for (final c in existing) {
      if (c.romCrc == crc) return c.uniqueId;
    }
    // Builds from before checksums were saved: same ROM file name on its original ID.
    for (final c in existing) {
      if (c.romCrc == null && c.romName == romName && c.uniqueId == _baseId(crc)) return c.uniqueId;
    }
    final taken = {for (final c in existing) c.uniqueId};
    var id = _baseId(crc);
    while (taken.contains(id)) {
      id = id + 1 >= 0xF0000 ? 0xC0000 : id + 1;
    }
    return id;
  }

  /// Build number -> title version. Build 0 is 1.0.0, build 1 is 1.0.1, ...
  /// (micro goes to 15, minor to 63, as the 3DS allows).
  static (int, int, int) versionFor(int build) => (1 + build ~/ 1024, (build ~/ 16) % 64, build % 16);

  static String _slug(String s) {
    final slug = s.toLowerCase().replaceAll(RegExp(r'[^a-z0-9]+'), '-').replaceAll(RegExp(r'^-+|-+$'), '');
    return slug.isEmpty ? 'game' : (slug.length > 40 ? slug.substring(0, 40) : slug);
  }

  Future<BuiltCia> build(BuildRequest req, {void Function(String step)? onStep}) async {
    onStep?.call('Preparing emulator…');
    final tpl = await _template(req.rom.system.template);

    final tmp = await getTemporaryDirectory();
    final work = Directory('${tmp.path}/build_${DateTime.now().millisecondsSinceEpoch}');
    await work.create(recursive: true);
    try {
      onStep?.call('Packing the game…');
      final romBytes = await req.rom.readBytes();
      final crc = getCrc32(romBytes);
      final all = await library.list();
      final uid = pickUniqueId(crc, all, romName: req.rom.romFileName);
      final romfs = Directory('${work.path}/romfs');
      await _copyDir(Directory('${tpl.path}/romfs'), romfs);
      final romName = req.rom.romFileName;
      await File('${romfs.path}/vckit/$romName').create(recursive: true).then((f) => f.writeAsBytes(romBytes));
      final defaults = req.start.toDefaultsFile();
      if (defaults != null) await File('${romfs.path}/vckit/defaults.txt').writeAsString(defaults);
      final save = req.save;
      if (save != null) {
        await File('${romfs.path}/vckit/save.srm').writeAsBytes(save);
        await File('${romfs.path}/vckit/save.txt').writeAsString('Stamp=${saveStamp(save)}\n');
      }

      onStep?.call('Making icon and banner…');
      await File('${work.path}/icon.png').writeAsBytes(req.iconPng);
      await File('${work.path}/banner.png').writeAsBytes(req.bannerPng);
      await _run('bannertool', [
        'makesmdh', '-s', req.title, '-l', req.subtitle.isEmpty ? req.title : req.subtitle,
        '-p', req.publisher.isEmpty ? 'VCkit' : req.publisher, '-i', 'icon.png', '-o', 'icon.smdh',
      ], work.path);
      await _run('bannertool', [
        'makebanner', '-i', 'banner.png', '-a', '${tpl.path}/banner.wav', '-o', 'banner.bnr',
      ], work.path);

      // Each rebuild gets a higher version so the HOME Menu refreshes its cached icon.
      final previous = all.where((c) => c.uniqueId == uid).toList();
      final build = previous.isEmpty ? 0 : previous.map((c) => c.build).reduce((a, b) => a > b ? a : b) + 1;
      final (major, minor, micro) = versionFor(build);

      onStep?.call('Building CIA…');
      final hex = uid.toRadixString(16).toUpperCase().padLeft(5, '0');
      final id = '${_slug(req.title)}-$hex';
      final out = library.ciaFile(id);
      await _run('makerom', [
        '-f', 'cia', '-o', out.path, '-rsf', '${tpl.path}/app.rsf', '-target', 't', '-exefslogo',
        '-elf', '${tpl.path}/${req.rom.system.template}.elf', '-icon', 'icon.smdh', '-banner', 'banner.bnr',
        '-DAPP_TITLE=VCKIT', '-DAPP_PRODUCT_CODE=CTR-P-V${hex.substring(hex.length - 4)}',
        '-DAPP_UNIQUE_ID=0x$hex', '-DAPP_ROMFS=${romfs.path}',
        '-DAPP_SYSTEM_MODE=64MB', '-DAPP_SYSTEM_MODE_EXT=Legacy', '-DAPP_ENCRYPTED=false',
        '-major', '$major', '-minor', '$minor', '-micro', '$micro',
      ], work.path);

      if (!await out.exists()) throw BuildError('makerom finished but no CIA was written.');
      // Drop older builds of the same game (e.g. when the name changed).
      for (final old in previous) {
        if (old.id != id) await library.delete(old);
      }
      await library.iconFile(id).writeAsBytes(req.iconPng);
      final cia = BuiltCia(
        id: id, title: req.title, subtitle: req.subtitle, publisher: req.publisher, year: req.year,
        system: req.rom.system.label, uniqueId: uid, romName: romName, builtAt: DateTime.now(),
        build: build, romCrc: crc, start: req.start,
      );
      await library.save(cia);
      return cia;
    } finally {
      await work.delete(recursive: true).catchError((_) => work);
    }
  }
}
