import 'dart:async';
import 'dart:io';
import 'dart:typed_data';

import 'package:file_picker/file_picker.dart';
import 'package:material_ui/material_ui.dart';

import '../app_state.dart';
import '../core/art.dart';
import '../core/builder.dart';
import '../core/roms.dart';
import '../core/saves.dart';
import '../core/start_settings.dart';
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
  int? gameScreen, stretch, filter;
  bool building = false;
  List<SaveFile> foundSaves = [];
  Uint8List? save;
  String? saveName, saveWarning;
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
      gameScreen = prev.start.gameScreen;
      stretch = prev.start.stretch;
      filter = prev.start.filter;
    }
    for (final c in [title, subtitle, year]) {
      c.addListener(_scheduleArt);
    }
    _renderArt();
    findSaves(widget.rom).then((f) { if (mounted) setState(() => foundSaves = f); });
  }

  void _useSave(Uint8List bytes, String name) {
    final warning = checkSnesSave(bytes);
    if (bytes.isEmpty || (warning != null && bytes.length > 0x20000 + 512)) {
      ScaffoldMessenger.of(context).showSnackBar(SnackBar(content: Text(warning ?? 'Not a save file.')));
      return;
    }
    setState(() { save = bytes; saveName = name; saveWarning = warning; });
  }

  Future<void> _pickSave() async {
    final f = await FilePicker.pickFile(dialogTitle: 'Choose a save file (.srm)');
    if (f == null) return;
    _useSave(await f.readAsBytes(), f.name);
  }

  Future<void> _useFound(SaveFile f) async {
    try {
      _useSave(await File(f.path).readAsBytes(), f.name);
    } catch (_) {
      if (mounted) {
        ScaffoldMessenger.of(context).showSnackBar(const SnackBar(content: Text("Couldn't read that save.")));
      }
    }
  }

  String _date(DateTime d) => '${d.year}-${d.month.toString().padLeft(2, '0')}-${d.day.toString().padLeft(2, '0')}';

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
          start: StartSettings(gameScreen: gameScreen, stretch: stretch, filter: filter),
          save: save,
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

  Widget _choice(String label, Map<int, String> options, int? value, ValueChanged<int?> onChanged) => Padding(
        padding: const EdgeInsets.only(bottom: 10),
        child: DropdownButtonFormField<int?>(
          initialValue: value,
          decoration: InputDecoration(labelText: label, filled: true, fillColor: Colors.white, border: const OutlineInputBorder()),
          items: [
            const DropdownMenuItem<int?>(value: null, child: Text('Same as my Snes9x')),
            for (final e in options.entries) DropdownMenuItem<int?>(value: e.key, child: Text(e.value)),
          ],
          onChanged: onChanged,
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
          Card(
            child: Padding(
              padding: const EdgeInsets.all(14),
              child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
                const Text('Starting video settings', style: TextStyle(fontWeight: FontWeight.bold)),
                const Text('Used the first time this game opens. You can still change them in-game; '
                    'they only reset if you pick different ones here and rebuild.',
                    style: TextStyle(color: Colors.black54)),
                const SizedBox(height: 10),
                _choice('Screen', StartSettings.screens, gameScreen, (v) => setState(() => gameScreen = v)),
                _choice('Stretch', StartSettings.stretches, stretch, (v) => setState(() => stretch = v)),
                _choice('Filter', StartSettings.filters, filter, (v) => setState(() => filter = v)),
              ]),
            ),
          ),
          Card(
            child: Padding(
              padding: const EdgeInsets.all(14),
              child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
                const Text('Bring a save', style: TextStyle(fontWeight: FontWeight.bold)),
                const Text('Optional. A save from RetroArch or another emulator (.srm) is copied onto the 3DS '
                    'the first time this build starts. A save already on the 3DS is kept as a .bak backup.',
                    style: TextStyle(color: Colors.black54)),
                const SizedBox(height: 10),
                if (save != null) ...[
                  Row(children: [
                    const Icon(Icons.save, size: 20),
                    const SizedBox(width: 8),
                    Expanded(child: Text('Using $saveName (${(save!.length / 1024).toStringAsFixed(1)} KB)')),
                    TextButton(onPressed: () => setState(() { save = null; saveName = null; saveWarning = null; }),
                        child: const Text('Remove')),
                  ]),
                  if (saveWarning != null) Text(saveWarning!, style: const TextStyle(color: Colors.deepOrange)),
                ] else
                  for (final f in foundSaves.take(3))
                    Padding(
                      padding: const EdgeInsets.only(bottom: 6),
                      child: Row(children: [
                        Expanded(child: Text('Found: ${f.name}\nin ${f.folder}, ${_date(f.modified)}')),
                        OutlinedButton(onPressed: () => _useFound(f), child: const Text('Use')),
                      ]),
                    ),
                if (save == null)
                  TextButton.icon(onPressed: _pickSave, icon: const Icon(Icons.folder_open), label: const Text('Pick a save file')),
              ]),
            ),
          ),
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
