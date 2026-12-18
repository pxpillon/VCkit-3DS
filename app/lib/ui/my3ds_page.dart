import 'dart:io';
import 'dart:typed_data';

import 'package:material_ui/material_ui.dart';

import '../app_state.dart';
import '../core/builder.dart';
import '../core/hotspot.dart';
import '../core/library.dart';
import '../core/link.dart';
import 'hotspot_page.dart';
import 'saves_page.dart';
import 'send_page.dart';

/// Shows what's installed on the 3DS, via VCkit Link running there.
class My3dsPage extends StatefulWidget {
  const My3dsPage({super.key});

  @override
  State<My3dsPage> createState() => _My3dsPageState();
}

class _My3dsPageState extends State<My3dsPage> {
  LinkClient? link;
  List<InstalledTitle>? titles;
  final icons = <int, Future<Uint8List?>>{};
  bool busy = false;
  String? message;

  String get _savedIp => AppState.instance.prefs.getString('linkIp') ?? '';

  @override
  void initState() {
    super.initState();
    if (_savedIp.isNotEmpty) _connect(_savedIp, quiet: true);
  }

  Future<void> _find() async {
    setState(() { busy = true; message = 'Looking for your 3DS…'; });
    final found = await discover3ds();
    if (!mounted) return;
    if (found.isEmpty) {
      final nets = (await Hotspot.allAddresses()).join(', ');
      if (!mounted) return;
      setState(() {
        busy = false;
        message = "Couldn't find it. Is VCkit Link open on the 3DS, on the same Wi-Fi? "
            'You can also type the address it shows. If your Wi-Fi keeps devices apart, use VCkit Wi-Fi below.\n\n'
            'Searched on: $nets\n'
            'Check "Searches heard" on the 3DS: 0 means the search never reached it.';
      });
      return;
    }
    await _connect(found.first.ip, port: found.first.port);
  }

  Future<void> _connect(String ip, {int port = 17500, bool quiet = false}) async {
    setState(() { busy = true; if (!quiet) message = 'Connecting to $ip…'; });
    final c = LinkClient(ip, port);
    if (!await c.ping()) {
      final why = quiet ? '' : await _whyUnreachable(ip, port);
      if (!mounted) return;
      setState(() { busy = false; message = quiet ? null : "Couldn't reach $ip.\n$why"; });
      return;
    }
    try {
      final t = await c.titles();
      await AppState.instance.prefs.setString('linkIp', ip);
      if (!mounted) return;
      setState(() { link = c; titles = t; icons.clear(); busy = false; message = null; });
    } catch (e) {
      if (!mounted) return;
      setState(() {
        busy = false;
        message = 'Found the 3DS at $ip, but reading its game list failed. '
            'If VCkit Link on the 3DS is older than v${AppState.instance.linkVersion}, update it below.\n$e';
      });
    }
  }

  /// A plain-words reason why the 3DS didn't answer, plus the tablet's networks, so one
  /// screenshot is enough to tell what's wrong.
  Future<String> _whyUnreachable(String ip, int port) async {
    String reason;
    try {
      final sock = await Socket.connect(ip, port, timeout: const Duration(seconds: 4));
      sock.destroy();
      reason = 'The 3DS answered, but not like VCkit Link. Is something else using the 3DS?';
    } on SocketException catch (e) {
      final m = '${e.message} ${e.osError?.message ?? ''}'.toLowerCase();
      if (m.contains('refused')) {
        reason = 'The 3DS is there, but VCkit Link isn\'t open on it.';
      } else if (m.contains('unreachable') || m.contains('no route')) {
        reason = 'The tablet has no way to that address: the 3DS is on a different network, or the address is wrong.';
      } else if (m.contains('timed out') || m.contains('timeout')) {
        reason = 'No reply. The address may be wrong, or the Wi-Fi is keeping the devices apart.';
      } else {
        reason = 'Error: ${e.message} ${e.osError?.message ?? ''}';
      }
    } catch (e) {
      reason = 'Error: $e';
    }
    final nets = await Hotspot.allAddresses();
    final prefix = ip.replaceFirst(RegExp(r'\.\d+$'), '.');
    final same = nets.any((n) => n.split(' ').last.startsWith(prefix));
    return '$reason\n\nTablet networks: ${nets.join(', ')}'
        '${same ? '' : '\nNone of them starts with $prefix, so the 3DS isn\'t on a network the tablet is on.'}';
  }

  Future<void> _typeIp() async {
    final ctl = TextEditingController(text: _savedIp);
    final ip = await showDialog<String>(
      context: context,
      builder: (_) => AlertDialog(
        title: const Text("3DS address"),
        content: TextField(controller: ctl, keyboardType: TextInputType.number,
            decoration: const InputDecoration(hintText: 'e.g. 192.168.1.42')),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
          TextButton(onPressed: () => Navigator.pop(context, ctl.text.trim()), child: const Text('Connect')),
        ],
      ),
    );
    if (ip != null && ip.isNotEmpty) _connect(ip);
  }

  Widget _icon(InstalledTitle t) => SizedBox(
        width: 48, height: 48,
        child: FutureBuilder<Uint8List?>(
          future: icons.putIfAbsent(t.id, () => link!.icon(t)),
          builder: (_, s) => s.data == null
              ? const Icon(Icons.videogame_asset, color: Colors.black26)
              : ClipRRect(borderRadius: BorderRadius.circular(6),
                  child: Image.memory(s.data!, filterQuality: FilterQuality.none, gaplessPlayback: true)),
        ),
      );

  /// How the 3DS copy compares with the newest build in VCkit.
  (String, Color, BuiltCia?) _status(InstalledTitle t, List<BuiltCia> cias) {
    final c = cias.where((c) => c.uniqueId == t.uniqueId).firstOrNull;
    if (c == null) return ('Not built on this device', Colors.black54, null);
    final latest = titleVersion(CiaBuilder.versionFor(c.build));
    if (t.version == latest) return ('Up to date', Colors.green.shade700, c);
    if (t.version < latest) return ('Newer build in VCkit, tap to send', Colors.deepOrange, c);
    return ('3DS has a newer build', Colors.black54, c);
  }

  Widget _header(String text) => Padding(
        padding: const EdgeInsets.fromLTRB(16, 14, 16, 4),
        child: Text(text, style: const TextStyle(fontWeight: FontWeight.bold)),
      );

  @override
  Widget build(BuildContext context) {
    final s = AppState.instance;
    final all = titles ?? [];
    final ours = all.where((t) => t.isVckit).toList()..sort((a, b) => a.name.toLowerCase().compareTo(b.name.toLowerCase()));
    final others = all.where((t) => !t.isVckit).toList()..sort((a, b) => a.name.toLowerCase().compareTo(b.name.toLowerCase()));
    final installedIds = {for (final t in ours) t.uniqueId};
    final missing = s.cias.where((c) => !installedIds.contains(c.uniqueId)).toList();
    final installedLink = all.where((t) => t.id == 0x000400000F7C1000).firstOrNull;
    final linkOutdated = installedLink != null && installedLink.version < s.linkTitleVersion;

    return ListenableBuilder(
      listenable: s,
      builder: (context, _) => CustomScrollView(slivers: [
        SliverAppBar(
          title: const Text('My 3DS', style: TextStyle(fontWeight: FontWeight.w800)),
          floating: true,
          actions: [
            if (link != null)
              IconButton(tooltip: 'Refresh', icon: const Icon(Icons.refresh),
                  onPressed: busy ? null : () => _connect(link!.ip, port: link!.port)),
          ],
        ),
        SliverToBoxAdapter(
          child: Card(
            margin: const EdgeInsets.all(12),
            child: Padding(
              padding: const EdgeInsets.all(14),
              child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
                Text(link == null ? 'Not connected' : 'Connected to ${link!.ip}',
                    style: const TextStyle(fontWeight: FontWeight.bold)),
                const SizedBox(height: 4),
                SelectableText(message ?? (link == null
                    ? 'Open VCkit Link on your 3DS (same Wi-Fi), then tap Find my 3DS.'
                    : '${ours.length} VCkit games, ${others.length} other games installed.'),
                    style: const TextStyle(color: Colors.black54)),
                const SizedBox(height: 10),
                Wrap(spacing: 8, runSpacing: 8, children: [
                  FilledButton.icon(
                    onPressed: busy ? null : _find,
                    icon: busy
                        ? const SizedBox(width: 16, height: 16, child: CircularProgressIndicator(strokeWidth: 2, color: Colors.white))
                        : const Icon(Icons.wifi_find),
                    label: const Text('Find my 3DS'),
                  ),
                  OutlinedButton(onPressed: busy ? null : _typeIp, child: const Text('Type address')),
                  if (link != null && link!.hasSaves)
                    FilledButton.tonalIcon(
                      onPressed: () => Navigator.push(context,
                          MaterialPageRoute(builder: (_) => SavesPage(link: link!, titles: titles ?? []))),
                      icon: const Icon(Icons.sync),
                      label: const Text('Sync saves'),
                    ),
                ]),
                if (link != null && !link!.hasSaves)
                  const Padding(padding: EdgeInsets.only(top: 8),
                      child: Text('Update VCkit Link to sync saves.', style: TextStyle(color: Colors.deepOrange))),
                if (link == null)
                  TextButton.icon(
                    onPressed: () => Navigator.push(context, MaterialPageRoute(builder: (_) => const HotspotPage())),
                    icon: const Icon(Icons.wifi_tethering),
                    label: const Text("Can't connect? Use VCkit Wi-Fi"),
                  ),
                if (link == null || linkOutdated) ...[
                  const SizedBox(height: 12),
                  Text(
                      linkOutdated
                          ? 'VCkit Link on your 3DS is out of date (${installedLink.versionText}). Update it to v${s.linkVersion}:'
                          : "No VCkit Link on your 3DS yet, or it's older than v${s.linkVersion}?",
                      style: TextStyle(color: linkOutdated ? Colors.deepOrange : Colors.black54)),
                  TextButton.icon(
                    onPressed: () => Navigator.push(context, MaterialPageRoute(builder: (_) => SendPage.file(
                          fileName: s.linkCiaName,
                          title: 'VCkit Link v${s.linkVersion}',
                          subtitle: 'The 3DS app that connects to VCkit. Close it on the 3DS before installing.',
                          icon: Image.asset('assets/companion/vckit-link.png', width: 48, filterQuality: FilterQuality.none),
                        ))),
                    icon: const Icon(Icons.qr_code),
                    label: Text(linkOutdated || link != null ? 'Update VCkit Link' : 'Install or update VCkit Link'),
                  ),
                ],
              ]),
            ),
          ),
        ),
        if (link != null) ...[
          SliverToBoxAdapter(child: _header('VCkit games on your 3DS')),
          if (ours.isEmpty)
            const SliverToBoxAdapter(child: Padding(padding: EdgeInsets.symmetric(horizontal: 16), child: Text('None yet.'))),
          SliverList.builder(
            itemCount: ours.length,
            itemBuilder: (context, i) {
              final t = ours[i];
              final (label, color, cia) = _status(t, s.cias);
              return Card(
                margin: const EdgeInsets.symmetric(horizontal: 12, vertical: 3),
                child: ListTile(
                  leading: _icon(t),
                  title: Text(t.name),
                  subtitle: Text('${t.versionText} · $label', style: TextStyle(color: color)),
                  onTap: cia == null ? null : () => Navigator.push(context, MaterialPageRoute(builder: (_) => SendPage(cia: cia))),
                ),
              );
            },
          ),
          if (missing.isNotEmpty) ...[
            SliverToBoxAdapter(child: _header('Built here, not on your 3DS')),
            SliverList.builder(
              itemCount: missing.length,
              itemBuilder: (context, i) {
                final c = missing[i];
                return Card(
                  margin: const EdgeInsets.symmetric(horizontal: 12, vertical: 3),
                  child: ListTile(
                    leading: ClipRRect(borderRadius: BorderRadius.circular(6),
                        child: Image.file(s.library.iconFile(c.id), width: 48, filterQuality: FilterQuality.none)),
                    title: Text(c.title),
                    subtitle: const Text('Tap to send'),
                    onTap: () => Navigator.push(context, MaterialPageRoute(builder: (_) => SendPage(cia: c))),
                  ),
                );
              },
            ),
          ],
          if (others.isNotEmpty)
            SliverToBoxAdapter(
              child: ExpansionTile(
                title: Text('Other games (${others.length})', style: const TextStyle(fontWeight: FontWeight.bold)),
                children: [
                  for (final t in others)
                    ListTile(leading: _icon(t), title: Text(t.name.isEmpty ? t.idHex : t.name),
                        subtitle: Text('${t.publisher} · ${t.versionText}')),
                ],
              ),
            ),
          const SliverToBoxAdapter(child: SizedBox(height: 24)),
        ],
      ]),
    );
  }
}
