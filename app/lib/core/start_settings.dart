import 'dart:convert';

import 'package:archive/archive.dart' show getCrc32;

/// Video settings VCkit packs into a CIA as its starting choices.
/// null = keep whatever the player's normal Snes9x uses.
/// The 3DS applies them on first launch, and again only when they change.
class StartSettings {
  const StartSettings({this.gameScreen, this.stretch, this.filter});

  final int? gameScreen; // 0 top, 1 bottom
  final int? stretch; // Snes9x ScreenStretch value
  final int? filter; // 0 sharp, 1 smooth, 2 balanced

  static const screens = {0: 'Top screen', 1: 'Bottom screen'};
  static const stretches = {
    0: '1:1 (original pixels)',
    1: '4:3 width',
    2: 'CRT (8:7 pixels)',
    3: '4:3 fit',
    4: '8:7 fit',
    6: 'Fill the screen',
  };
  static const filters = {0: 'Sharp', 1: 'Smooth', 2: 'Balanced'};

  bool get isEmpty => gameScreen == null && stretch == null && filter == null;

  /// Contents of romfs:/vckit/defaults.txt, or null when nothing is chosen.
  /// The stamp only changes when the choices change, so a rebuild with the
  /// same choices doesn't undo tweaks made in-game.
  String? toDefaultsFile() {
    if (isEmpty) return null;
    final body = StringBuffer();
    if (gameScreen != null) body.writeln('GameScreen=$gameScreen');
    if (stretch != null) body.writeln('ScreenStretch=$stretch');
    if (filter != null) body.writeln('ScreenFilter=$filter');
    final stamp = getCrc32(utf8.encode(body.toString())) & 0x7fffffff;
    return 'Stamp=$stamp\n$body';
  }

  Map<String, dynamic> toJson() => {'gameScreen': gameScreen, 'stretch': stretch, 'filter': filter};

  factory StartSettings.fromJson(Map<String, dynamic>? j) => j == null
      ? const StartSettings()
      : StartSettings(gameScreen: j['gameScreen'], stretch: j['stretch'], filter: j['filter']);
}
