import 'package:flutter_test/flutter_test.dart';
import 'package:vckit/core/builder.dart';
import 'package:vckit/core/roms.dart';
import 'dart:typed_data';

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
}
