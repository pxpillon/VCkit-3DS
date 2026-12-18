import 'package:material_ui/material_ui.dart';

/// Colors and backdrop inspired by the 3DS HOME Menu: light grey stripes, white panels.
class VC {
  static const accent = Color(0xFF1EA0E6);
  static const ink = Color(0xFF3A3A3A);
  static const panel = Colors.white;

  static ThemeData theme() => ThemeData(
        colorScheme: ColorScheme.fromSeed(seedColor: accent, surface: const Color(0xFFF2F2F2)),
        scaffoldBackgroundColor: Colors.transparent,
        appBarTheme: const AppBarTheme(backgroundColor: Colors.transparent, foregroundColor: ink, elevation: 0),
        cardTheme: CardThemeData(
          color: panel,
          elevation: 1.5,
          shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(14)),
        ),
      );
}

class StripedBackground extends StatelessWidget {
  const StripedBackground({super.key, required this.child});
  final Widget child;

  @override
  Widget build(BuildContext context) => CustomPaint(painter: _Stripes(), child: child);
}

class _Stripes extends CustomPainter {
  @override
  void paint(Canvas canvas, Size size) {
    canvas.drawRect(Offset.zero & size, Paint()..color = const Color(0xFFEDEDED));
    final p = Paint()..color = const Color(0xFFE3E3E3);
    for (double y = 0; y < size.height; y += 8) {
      canvas.drawRect(Rect.fromLTWH(0, y, size.width, 4), p);
    }
  }

  @override
  bool shouldRepaint(covariant CustomPainter oldDelegate) => false;
}
