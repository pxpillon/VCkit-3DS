import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:vckit/core/saves.dart';
import 'package:vckit/core/builder.dart';
import 'package:vckit/core/library.dart';
import 'package:vckit/core/link.dart';
import 'package:vckit/core/roms.dart';
import 'package:vckit/core/save_sync.dart';
import 'package:vckit/core/start_settings.dart';

void main() {
  test('ROM file names become clean titles', () {
    final r = RomEntry(path: '/roms/Super Mario RPG - Legend of the Seven Stars (USA).sfc', system: RomSystem.snes);
    expect(r.title, 'Super Mario RPG');
    expect(r.subtitle, 'Legend of the Seven Stars');
    final z = RomEntry(path: '/roms/x.zip', zipEntry: 'Super Metroid (Japan, USA) (En,Ja) [!].sfc', system: RomSystem.snes);
    expect(z.title, 'Super Metroid');
    expect(z.subtitle, '');
  });

  test('Title IDs are stable per ROM and in VCkit range', () {
    final rom = Uint8List.fromList(List.generate(1024, (i) => i % 251));
    final a = CiaBuilder.uniqueIdFor(rom), b = CiaBuilder.uniqueIdFor(rom);
    expect(a, b);
    expect(a >= 0xC0000 && a < 0xF0000, isTrue);
  });

  test('Rebuild numbers become increasing 3DS versions', () {
    expect(CiaBuilder.versionFor(0), (1, 0, 0));
    expect(CiaBuilder.versionFor(1), (1, 0, 1));
    expect(CiaBuilder.versionFor(16), (1, 1, 0));
    expect(CiaBuilder.versionFor(1024), (2, 0, 0));
  });

  test('Different games never share a title ID', () {
    BuiltCia c(int uid, int crc) => BuiltCia(id: 'x$uid', title: 't', subtitle: '', publisher: '', year: '',
        system: 'SNES', uniqueId: uid, romName: 'r', builtAt: DateTime(2026), romCrc: crc);
    final crcA = 5, crcB = 5 + 0x30000; // both land on the same base ID
    final a = CiaBuilder.pickUniqueId(crcA, []);
    final lib = [c(a, crcA)];
    expect(CiaBuilder.pickUniqueId(crcA, lib), a); // same game keeps its ID
    final b = CiaBuilder.pickUniqueId(crcB, lib);
    expect(b, isNot(a)); // clashing game moves
    expect(CiaBuilder.pickUniqueId(crcB, [...lib, c(b, crcB)]), b); // and keeps its new ID
  });

  test('Games built before checksums were saved keep their ID', () {
    final crc = 1234;
    final old = BuiltCia(id: 'o', title: 't', subtitle: '', publisher: '', year: '', system: 'SNES',
        uniqueId: CiaBuilder.pickUniqueId(crc, []), romName: 'Game.sfc', builtAt: DateTime(2026));
    expect(CiaBuilder.pickUniqueId(crc, [old], romName: 'Game.sfc'), old.uniqueId);
  });

  test('Starting settings file: stable stamp, nothing when empty', () {
    expect(const StartSettings().toDefaultsFile(), isNull);
    final a = const StartSettings(gameScreen: 1, stretch: 3).toDefaultsFile()!;
    expect(a, contains('GameScreen=1\n'));
    expect(a, contains('ScreenStretch=3\n'));
    expect(a, isNot(contains('ScreenFilter')));
    expect(const StartSettings(gameScreen: 1, stretch: 3).toDefaultsFile(), a); // same choices, same stamp
    expect(const StartSettings(gameScreen: 0, stretch: 3).toDefaultsFile()!.split('\n').first,
        isNot(a.split('\n').first)); // new choices, new stamp
  });

  test('Save import: names, size check, stamp', () {
    final zipped = RomEntry(path: '/r/Donkey Kong Country (USA).zip', zipEntry: 'dkc.sfc', system: RomSystem.snes);
    expect(saveNamesFor(zipped), {'dkc.srm', 'donkey kong country (usa).srm'});
    expect(checkSnesSave(Uint8List(0x800)), isNull);
    expect(checkSnesSave(Uint8List(0x2000 + 512)), isNull); // copier header
    expect(checkSnesSave(Uint8List(0)), isNotNull);
    expect(checkSnesSave(Uint8List(1000)), isNotNull);
    final a = Uint8List(0x800), b = Uint8List(0x800)..[5] = 1;
    expect(saveStamp(a), saveStamp(Uint8List(0x800)));
    expect(saveStamp(a), isNot(saveStamp(b)));
  });

  test('3DS titles: VCkit detection and versions', () {
    final t = InstalledTitle.fromJson({'id': '000400000C567900', 'version': 1024 + 16 + 3, 'product': 'CTR-P-V5679', 'name': 'x'});
    expect(t.uniqueId, 0xC5679);
    expect(t.isVckit, isTrue);
    expect(t.versionText, 'v1.1.3');
    expect(titleVersion(CiaBuilder.versionFor(19)), t.version);
    expect(InstalledTitle.fromJson({'id': '000400000F7C1000', 'product': 'CTR-P-VLNK'}).isVckit, isFalse);
  });

  test('Save sync: newer, older, same and conflicts', () {
    expect(classify(), SyncStatus.none);
    expect(classify(tablet: 1), SyncStatus.onlyTablet);
    expect(classify(threeDs: 1), SyncStatus.only3ds);
    expect(classify(threeDs: 5, tablet: 5, base: 1), SyncStatus.same);
    expect(classify(threeDs: 1, tablet: 2, base: 1), SyncStatus.tabletNewer); // only the tablet moved on
    expect(classify(threeDs: 2, tablet: 1, base: 1), SyncStatus.threeDsNewer);
    expect(classify(threeDs: 2, tablet: 3, base: 1), SyncStatus.conflict); // both moved on
    expect(classify(threeDs: 2, tablet: 3), SyncStatus.conflict); // never synced, both have saves
  });

  test('3DS save dates: time zone offset, unknown dates', () {
    final real = DateTime.utc(2026, 12, 18, 16, 12);
    // a 3DS set to UTC-5 reports local time as if it were UTC
    final st = SaveStat.fromJson({'exists': true, 'mtime': real.subtract(const Duration(hours: 5)).millisecondsSinceEpoch ~/ 1000},
        const Duration(hours: -5));
    expect(st.modified!.toUtc(), real);
    expect(SaveStat.fromJson({'exists': true, 'mtime': 946684800}, Duration.zero).modified, isNull);
  });
}
