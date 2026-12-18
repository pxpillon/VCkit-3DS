import 'dart:async';
import 'dart:typed_data';

import 'package:file_picker/file_picker.dart';
import 'package:material_ui/material_ui.dart';

import '../app_state.dart';
import '../core/art.dart';
import '../core/builder.dart';
import '../core/roms.dart';
import 'send_page.dart';

class BuildPage extends StatefulWidget {
  const BuildPage({super.key, required this.rom});
  final RomEntry rom;

  @override
  State<BuildPage> createState() => _BuildPageState();
}

class _BuildPageState extends State<BuildPage> {
  late final title = TextEditingController(text: widget.rom.title);
  late final subtitle = TextEditingController(text: widget.rom.subtitle);
  final publisher = TextEditingController();
  final year = TextEditingController();

  Uint8List? customIcon, customBanner;
  Uint8List? iconPng, bannerPng;
  Timer? _debounce;
  bool building = false;
  String step = '';

  @override
  void initState() {
    super.initState();
    final prev = AppState.instance.builtFor(widget.rom);
    if (prev != null) {
      title.text = prev.title;
      subtitle.text = prev.subtitle;
      publisher.text = prev.publisher;
      year.text = prev.year;
    }
    for (final c in [title, subtitle, year]) {
      c.addListener(_scheduleArt);
    }
    _renderArt();
  }

  @override
  void dispose() {
    _debounce?.cancel();
    for (final c in [title, subtitle, publisher, year]) {
      c.dispose();
    }
    super.dispose();
  }

  void _scheduleArt() {
    _debounce?.cancel();
    _debounce = Timer(const Duration(milliseconds: 250), _renderArt);
  }

  Future<void> _renderArt() async {
    try {
      final i = await ArtMaker.icon(title: title.text, custom: customIcon);
      final b = await ArtMaker.banner(
        title: title.text, subtitle: subtitle.text, system: widget.rom.system.fullName,
        year: year.text, custom: customBanner,
      );
      if (mounted) setState(() { iconPng = i; bannerPng = b; });
    } catch (_) {
      // A picture we can't read: drop it and fall back to the generated art.
      customIcon = null;
      customBanner = null;
      if (mounted) {
        ScaffoldMessenger.of(context).showSnackBar(
            const SnackBar(content: Text("Couldn't read that picture. Try a PNG or JPG.")));
      }
      _renderArt();
    }
  }

  Future<Uint8List?> _pickImage() async {
    final f = await FilePicker.pickFile(type: FileType.image, dialogTitle: 'Choose a picture');
    return f == null ? null : await f.readAsBytes();
  }

  Future<void> _build() async {
    setState(() { building = true; step = 'Starting…'; });
    final s = AppState.instance;
    try {
      final cia = await s.builder.build(
        BuildRequest(
          rom: widget.rom, title: title.text.trim(), subtitle: subtitle.text.trim(),
          publisher: publisher.text.trim(), year: year.text.trim(), iconPng: iconPng!, bannerPng: bannerPng!,
        ),
        onStep: (t) { if (mounted) setState(() => step = t); },
      );
      await s.refreshCias();
      if (!mounted) return;
      Navigator.pushReplacement(context, MaterialPageRoute(builder: (_) => SendPage(cia: cia)));
    } catch (e) {
      if (!mounted) return;
      setState(() => building = false);
      showDialog(context: context, builder: (_) => AlertDialog(
        title: const Text('Build failed'),
        content: SingleChildScrollView(child: SelectableText('$e')),
        actions: [TextButton(onPressed: () => Navigator.pop(context), child: const Text('OK'))],
      ));
    }
  }

  Widget _field(TextEditingController c, String label, {int? max, TextInputType? type}) => Padding(
        padding: const EdgeInsets.only(bottom: 10),
        child: TextField(
          controller: c, maxLength: max, keyboardType: type,
          decoration: InputDecoration(labelText: label, filled: true, fillColor: Colors.white, border: const OutlineInputBorder()),
        ),
      );

  @override
  Widget build(BuildContext context) => Scaffold(
        appBar: AppBar(title: Text(widget.rom.cleanName, maxLines: 1, overflow: TextOverflow.ellipsis)),
        body: ListView(padding: const EdgeInsets.all(12), children: [
          Card(
            child: Padding(
              padding: const EdgeInsets.all(14),
              child: Column(children: [
                const Text('Preview (approximate)', style: TextStyle(fontWeight: FontWeight.bold)),
                const SizedBox(height: 10),
                if (bannerPng != null)
                  ClipRRect(
                    borderRadius: BorderRadius.circular(6),
                    child: Image.memory(bannerPng!, width: 256 * 1.4, filterQuality: FilterQuality.none, gaplessPlayback: true),
                  ),
                const SizedBox(height: 12),
                Row(mainAxisAlignment: MainAxisAlignment.center, children: [
                  if (iconPng != null)
                    ClipRRect(
                      borderRadius: BorderRadius.circular(8),
                      child: Image.memory(iconPng!, width: 72, filterQuality: FilterQuality.none, gaplessPlayback: true),
                    ),
                  const SizedBox(width: 12),
                  Flexible(
                    child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
                      Text(title.text, style: const TextStyle(fontWeight: FontWeight.bold)),
                      if (subtitle.text.isNotEmpty) Text(subtitle.text),
                      Text(publisher.text.isEmpty ? 'VCkit' : publisher.text, style: const TextStyle(color: Colors.black54)),
                    ]),
                  ),
                ]),
                const SizedBox(height: 10),
                Wrap(spacing: 8, runSpacing: 8, alignment: WrapAlignment.center, children: [
                  OutlinedButton(onPressed: () async { customIcon = await _pickImage() ?? customIcon; _renderArt(); }, child: const Text('Custom icon')),
                  OutlinedButton(onPressed: () async { customBanner = await _pickImage() ?? customBanner; _renderArt(); }, child: const Text('Custom banner')),
                  if (customIcon != null || customBanner != null)
                    TextButton(onPressed: () { customIcon = null; customBanner = null; _renderArt(); }, child: const Text('Reset art')),
                ]),
              ]),
            ),
          ),
          const SizedBox(height: 8),
          _field(title, 'Name', max: 64),
          _field(subtitle, 'Subtitle (second line)', max: 128),
          _field(publisher, 'Publisher', max: 64),
          _field(year, 'Release year', max: 4, type: TextInputType.number),
          const SizedBox(height: 6),
          FilledButton.icon(
            onPressed: building || iconPng == null || title.text.trim().isEmpty ? null : _build,
            icon: building
                ? const SizedBox(width: 18, height: 18, child: CircularProgressIndicator(strokeWidth: 2, color: Colors.white))
                : const Icon(Icons.build),
            label: Padding(padding: const EdgeInsets.all(12), child: Text(building ? step : 'Build CIA')),
          ),
        ]),
      );
}
