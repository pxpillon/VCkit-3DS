import 'dart:io';

import 'package:file_picker/file_picker.dart';
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path_provider/path_provider.dart';
import 'package:permission_handler/permission_handler.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'core/builder.dart';
import 'core/library.dart';
import 'core/roms.dart';
import 'core/save_sync.dart';
import 'core/sender.dart';

/// Everything the screens share: settings, found games, built CIAs, the web server.
class AppState extends ChangeNotifier {
  AppState._();
  static final instance = AppState._();

  late SharedPreferences prefs;
  final library = CiaLibrary();
  late final builder = CiaBuilder(library);
  final server = CiaServer();
  final saveStore = SaveSyncStore();
  late final saveSync = SaveSync(saveStore);
  late Directory importsDir;

  String? romFolder;
  List<RomEntry> games = [];
  List<BuiltCia> cias = [];
  bool scanning = false;

  String get threeDsIp => prefs.getString('threeDsIp') ?? '';
  set threeDsIp(String v) => prefs.setString('threeDsIp', v);

  Future<void> init() async {
    prefs = await SharedPreferences.getInstance();
    await library.init();
    await saveStore.init();
    importsDir = Directory('${(await getApplicationDocumentsDirectory()).path}/imports');
    await importsDir.create(recursive: true);
    await _unpackLink();
    await server.start(library.dir);
    romFolder = prefs.getString('romFolder');
    await refreshCias();
    rescan();
  }

  /// VCkit Link (the 3DS companion) ships inside the app, so it can be sent by QR like any CIA.
  /// Its file name carries the version, so a 3DS installer never reuses an old download.
  String linkVersion = '0.0.0';
  String get linkCiaName => 'vckit-link-$linkVersion.cia';

  /// The bundled VCkit Link version as the 3DS stores it.
  int get linkTitleVersion {
    final p = [for (final s in linkVersion.split('.')) int.tryParse(s) ?? 0, 0, 0];
    return (p[0] << 10) | (p[1] << 4) | p[2];
  }

  Future<void> _unpackLink() async {
    try {
      linkVersion = (await rootBundle.loadString('assets/companion/version.txt')).trim();
      final data = await rootBundle.load('assets/companion/vckit-link.cia');
      await for (final e in library.dir.list()) {
        final n = e.path.split('/').last;
        if (e is File && n.startsWith('vckit-link') && n.endsWith('.cia') && n != linkCiaName) await e.delete();
      }
      final f = File('${library.dir.path}/$linkCiaName');
      if (!await f.exists() || await f.length() != data.lengthInBytes) {
        await f.writeAsBytes(data.buffer.asUint8List(data.offsetInBytes, data.lengthInBytes), flush: true);
      }
    } catch (_) {
      // Not fatal: only the "install VCkit Link" button needs it.
    }
  }

  Future<void> refreshCias() async {
    cias = await library.list();
    notifyListeners();
  }

  Future<void> rescan() async {
    scanning = true;
    notifyListeners();
    final found = <RomEntry>[];
    if (romFolder != null) found.addAll(await scanFolder(romFolder!));
    found.addAll(await scanFolder(importsDir.path));
    games = found;
    scanning = false;
    notifyListeners();
  }

  /// Ask for storage access (needed to read a whole ROM folder), then pick the folder.
  Future<String?> chooseFolder() async {
    if (Platform.isAndroid && !await Permission.manageExternalStorage.isGranted) {
      final st = await Permission.manageExternalStorage.request();
      if (!st.isGranted) return 'VCkit needs "All files access" to read your ROM folder.';
    }
    // A plain path is fine here: "All files access" lets us read it directly.
    // ignore: deprecated_member_use
    final path = await FilePicker.getDirectoryPath(dialogTitle: 'Choose your ROM folder');
    if (path == null) return null;
    romFolder = path;
    await prefs.setString('romFolder', path);
    await rescan();
    return null;
  }

  /// Import one ROM (or zip) by copying it into the app.
  Future<String?> importFile() async {
    final f = await FilePicker.pickFile(dialogTitle: 'Import a ROM');
    if (f == null) return null;
    final dest = File('${importsDir.path}/${f.name}');
    await dest.writeAsBytes(await f.readAsBytes());
    final rom = await inspectFile(dest.path);
    if (rom == null) {
      await dest.delete();
      return '"${f.name}" isn\'t a supported game (SNES .sfc/.smc, or a .zip with one inside).';
    }
    await rescan();
    return null;
  }

  /// The game in the ROM list that a built CIA came from, if it's still there.
  RomEntry? romFor(BuiltCia c) {
    for (final g in games) {
      if (g.romFileName == c.romName) return g;
    }
    return null;
  }

  BuiltCia? builtFor(RomEntry rom) {
    for (final c in cias) {
      if (c.romName == rom.romFileName) return c;
    }
    return null;
  }
}
