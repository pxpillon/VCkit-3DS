import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:material_ui/material_ui.dart';

/// Draws the 48x48 icon and 256x128 banner as PNGs.
/// With no custom image, makes a simple colored placeholder from the title.
class ArtMaker {
  static Color _colorFor(String s) {
    final h = s.codeUnits.fold<int>(7, (a, c) => (a * 31 + c) & 0xFFFFFF);
    return HSLColor.fromAHSL(1, (h % 360).toDouble(), 0.6, 0.45).toColor();
  }

  static String _initials(String title) {
    final words = title.split(RegExp(r'\s+')).where((w) => w.isNotEmpty).toList();
    if (words.isEmpty) return '?';
    return words.take(3).map((w) => w[0].toUpperCase()).join();
  }

  static Future<ui.Image> _decode(Uint8List bytes) async {
    final codec = await ui.instantiateImageCodec(bytes);
    return (await codec.getNextFrame()).image;
  }

  /// Draw [img] filling [dst], cropping the center (like "cover").
  static void _drawCover(Canvas c, ui.Image img, Rect dst) {
    final srcAspect = img.width / img.height;
    final dstAspect = dst.width / dst.height;
    Rect src;
    if (srcAspect > dstAspect) {
      final w = img.height * dstAspect;
      src = Rect.fromLTWH((img.width - w) / 2, 0, w, img.height.toDouble());
    } else {
      final h = img.width / dstAspect;
      src = Rect.fromLTWH(0, (img.height - h) / 2, img.width.toDouble(), h);
    }
    c.drawImageRect(img, src, dst, Paint()..filterQuality = FilterQuality.high);
  }

  static void _text(Canvas c, String s, Offset center, double size,
      {Color color = Colors.white, double maxWidth = 240, FontWeight weight = FontWeight.bold, TextAlign align = TextAlign.center, int maxLines = 2}) {
    final tp = TextPainter(
      text: TextSpan(text: s, style: TextStyle(fontSize: size, color: color, fontWeight: weight, height: 1.1)),
      textAlign: align,
      textDirection: TextDirection.ltr,
      maxLines: maxLines,
      ellipsis: '…',
    )..layout(maxWidth: maxWidth);
    final dx = switch (align) {
      TextAlign.left => center.dx,
      TextAlign.right => center.dx - tp.width,
      _ => center.dx - tp.width / 2,
    };
    tp.paint(c, Offset(dx, center.dy - tp.height / 2));
  }

  static Future<Uint8List> _png(ui.PictureRecorder rec, int w, int h) async {
    final img = await rec.endRecording().toImage(w, h);
    final data = await img.toByteData(format: ui.ImageByteFormat.png);
    return data!.buffer.asUint8List();
  }

  static Future<Uint8List> icon({required String title, Uint8List? custom}) async {
    final rec = ui.PictureRecorder();
    final c = Canvas(rec);
    const r = Rect.fromLTWH(0, 0, 48, 48);
    if (custom != null) {
      _drawCover(c, await _decode(custom), r);
    } else {
      final base = _colorFor(title);
      c.drawRect(r, Paint()..shader = LinearGradient(
        begin: Alignment.topCenter, end: Alignment.bottomCenter,
        colors: [HSLColor.fromColor(base).withLightness(0.6).toColor(), base],
      ).createShader(r));
      c.drawRRect(RRect.fromRectAndRadius(r.deflate(3), const Radius.circular(6)),
          Paint()..style = PaintingStyle.stroke..strokeWidth = 2..color = Colors.white70);
      final ini = _initials(title);
      _text(c, ini, const Offset(24, 24), ini.length > 2 ? 15 : 20, maxWidth: 44, maxLines: 1);
    }
    return _png(rec, 48, 48);
  }

  /// VC-style banner: art on top, light plate at the bottom with system and year.
  static Future<Uint8List> banner({
    required String title,
    required String subtitle,
    required String system,
    required String year,
    Uint8List? custom,
  }) async {
    final rec = ui.PictureRecorder();
    final c = Canvas(rec);
    const art = Rect.fromLTWH(0, 0, 256, 96);
    if (custom != null) {
      _drawCover(c, await _decode(custom), art);
    } else {
      final base = _colorFor(title);
      c.drawRect(art, Paint()..shader = LinearGradient(
        begin: Alignment.topCenter, end: Alignment.bottomCenter,
        colors: [HSLColor.fromColor(base).withLightness(0.35).toColor(), base],
      ).createShader(art));
      if (subtitle.isEmpty) {
        _text(c, title, const Offset(128, 48), 24);
      } else {
        _text(c, title, const Offset(128, 36), 22, maxLines: 1);
        _text(c, subtitle, const Offset(128, 66), 13, maxLines: 2);
      }
    }
    c.drawRect(const Rect.fromLTWH(0, 96, 256, 32), Paint()..color = const Color(0xFFEBEBEB));
    _text(c, system, const Offset(8, 112), 12, color: const Color(0xFF282828), align: TextAlign.left, maxLines: 1);
    _text(c, year, const Offset(248, 112), 12, color: const Color(0xFF282828), align: TextAlign.right, maxLines: 1);
    return _png(rec, 256, 128);
  }
}
