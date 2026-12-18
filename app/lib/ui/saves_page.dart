import 'package:material_ui/material_ui.dart';

import '../app_state.dart';
import '../core/library.dart';
import '../core/link.dart';
import '../core/save_sync.dart';

const _months = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];

String fmtDate(DateTime? d) {
  if (d == null) return 'date unknown';
  final h = d.hour % 12 == 0 ? 12 : d.hour % 12;
  return '${_months[d.month - 1]} ${d.day}, $h:${d.minute.toString().padLeft(2, '0')} ${d.hour < 12 ? 'AM' : 'PM'}';
}

/// One game's two saves, compared.
class _GameSaves {
  _GameSaves(this.cia, this.threeDs, this.tablet, this.status);
  final BuiltCia cia;
  final SaveStat threeDs;
  final TabletSave tablet;
  final SyncStatus status;
}

/// Compare and copy saves of VCkit games between the 3DS and this tablet.
class SavesPage extends StatefulWidget {
  const SavesPage({super.key, required this.link, required this.titles});
  final LinkClient link;
  final List<InstalledTitle> titles;

  @override
  State<SavesPage> createState() => _SavesPageState();
}

class _SavesPageState extends State<SavesPage> {
  List<_GameSaves>? games;
  String? error;
  final busy = <int>{};

  @override
  void initState() {
    super.initState();
    _load();
  }

  Future<_GameSaves> _compare(BuiltCia c) async {
    final s = AppState.instance;
    final threeDs = await widget.link.saveStat(threeDsSaveName(c));
    final tablet = await findTabletSave(c, s.romFor(c));
    final base = s.saveStore.baseCrc(c.uniqueId);
    final status = classify(threeDs: threeDs.exists ? threeDs.crc : null, tablet: tablet.crc, base: base);
    // Same on both sides: remember it, so a later change on one side reads as "newer".
    if (status == SyncStatus.same && base != tablet.crc) await s.saveStore.setBase(c.uniqueId, tablet.crc!);
    return _GameSaves(c, threeDs, tablet, status);
  }

  Future<void> _load() async {
    final s = AppState.instance;
    final installed = {for (final t in widget.titles) t.uniqueId};
    final cias = s.cias.where((c) => installed.contains(c.uniqueId)).toList()
      ..sort((a, b) => a.title.toLowerCase().compareTo(b.title.toLowerCase()));
    try {
      final out = <_GameSaves>[];
      for (final c in cias) {
        out.add(await _compare(c));
      }
      if (mounted) setState(() { games = out; error = null; });
    } catch (e) {
      if (mounted) setState(() => error = "Couldn't read saves from the 3DS:\n$e");
    }
  }

  Future<void> _refreshOne(int i) async {
    final g = await _compare(games![i].cia);
    if (mounted) setState(() => games![i] = g);
  }

  Future<bool> _confirm(String title, String body, String action, {bool danger = false}) async =>
      await showDialog<bool>(
        context: context,
        builder: (_) => AlertDialog(
          title: Text(title),
          content: Text(body),
          actions: [
            TextButton(onPressed: () => Navigator.pop(context, false), child: const Text('Cancel')),
            FilledButton(
              style: danger ? FilledButton.styleFrom(backgroundColor: Colors.red.shade700) : null,
              onPressed: () => Navigator.pop(context, true),
              child: Text(action),
            ),
          ],
        ),
      ) ==
      true;

  Future<void> _copy(int i, {required bool to3ds}) async {
    final g = games![i];
    final s = AppState.instance;
    final target = to3ds ? '3DS' : 'tablet';
    final source = to3ds ? 'tablet' : '3DS';
    final targetHasSave = to3ds ? g.threeDs.exists : g.tablet.bytes != null;
    final targetIsAhead = g.status == SyncStatus.conflict ||
        (to3ds ? g.status == SyncStatus.threeDsNewer : g.status == SyncStatus.tabletNewer);
    if (targetIsAhead) {
      final when = fmtDate(to3ds ? g.threeDs.modified : g.tablet.modified);
      final ok = await _confirm(
        'Replace the $target save?',
        g.status == SyncStatus.conflict
            ? 'Both saves have progress the other one doesn\'t. The $target save ($when) will be replaced by the '
                '$source save, so the $target progress goes away.\n\nIt will be kept in History, so you can put it back.'
            : 'The $target save ($when) is newer. Replacing it with the older $source save loses that progress.\n\n'
                'It will be kept in History, so you can put it back.',
        'Replace',
        danger: true,
      );
      if (!ok) return;
    } else if (targetHasSave && g.status != SyncStatus.same) {
      final ok = await _confirm('Copy to the $target?',
          'The $target save will be replaced. The old one is kept in History.', 'Copy');
      if (!ok) return;
    }
    setState(() => busy.add(i));
    try {
      if (to3ds) {
        await s.saveSync.to3ds(widget.link, g.cia, g.tablet);
      } else {
        await s.saveSync.toTablet(widget.link, g.cia, g.tablet);
      }
      _snack('Copied to the $target.');
    } catch (e) {
      _snack('Copy failed: $e');
    }
    await _refreshOne(i);
    if (mounted) setState(() => busy.remove(i));
  }

  void _snack(String t) {
    if (mounted) ScaffoldMessenger.of(context).showSnackBar(SnackBar(content: Text(t)));
  }

  Future<void> _history(int i) async {
    final g = games![i];
    final s = AppState.instance;
    final entries = await s.saveStore.history(g.cia.uniqueId);
    if (!mounted) return;
    final picked = await showModalBottomSheet<(HistoryEntry, bool)>(
      context: context,
      builder: (context) => SafeArea(
        child: ListView(shrinkWrap: true, children: [
          ListTile(title: Text('${g.cia.title}: save history', style: const TextStyle(fontWeight: FontWeight.bold)),
              subtitle: const Text('Saves that were replaced. Tap one to put it back.')),
          if (entries.isEmpty) const ListTile(title: Text('Nothing here yet.')),
          for (final e in entries)
            ListTile(
              leading: Icon(e.from == '3ds' ? Icons.videogame_asset : Icons.tablet_android),
              title: Text(fmtDate(e.at)),
              subtitle: Text('Was on the ${e.from == '3ds' ? '3DS' : 'tablet'} · ${(e.file.lengthSync() / 1024).toStringAsFixed(0)} KB'),
              trailing: Wrap(spacing: 4, children: [
                TextButton(onPressed: () => Navigator.pop(context, (e, true)), child: const Text('To 3DS')),
                TextButton(onPressed: () => Navigator.pop(context, (e, false)), child: const Text('To tablet')),
              ]),
            ),
        ]),
      ),
    );
    if (picked == null) return;
    final (entry, to3ds) = picked;
    final target = to3ds ? '3DS' : 'tablet';
    if (!await _confirm('Put this save on the $target?',
        'The save from ${fmtDate(entry.at)} replaces the current $target save. The current one is kept in History.',
        'Put it back')) {
      return;
    }
    setState(() => busy.add(i));
    try {
      final bytes = await entry.file.readAsBytes();
      if (to3ds) {
        await s.saveSync.to3ds(widget.link, g.cia, g.tablet, bytes: bytes);
      } else {
        await s.saveSync.toTablet(widget.link, g.cia, g.tablet, bytes: bytes);
      }
      _snack('Put back on the $target.');
    } catch (e) {
      _snack('Failed: $e');
    }
    await _refreshOne(i);
    if (mounted) setState(() => busy.remove(i));
  }

  Widget _badge(String text, Color color) => Container(
        padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 2),
        decoration: BoxDecoration(color: color.withValues(alpha: 0.15), borderRadius: BorderRadius.circular(10)),
        child: Text(text, style: TextStyle(color: color, fontWeight: FontWeight.bold, fontSize: 12)),
      );

  /// Badge for one side: which copy is newer, older, the same, or in conflict.
  Widget _sideBadge(SyncStatus st, {required bool is3ds}) {
    final green = Colors.green.shade700, grey = Colors.blueGrey, red = Colors.red.shade700;
    switch (st) {
      case SyncStatus.same:
        return _badge('Same', green);
      case SyncStatus.conflict:
        return _badge('Has progress', red);
      case SyncStatus.tabletNewer:
        return is3ds ? _badge('Older', grey) : _badge('Newer', green);
      case SyncStatus.threeDsNewer:
        return is3ds ? _badge('Newer', green) : _badge('Older', grey);
      case SyncStatus.onlyTablet:
        return is3ds ? _badge('No save', grey) : _badge('Only copy', green);
      case SyncStatus.only3ds:
        return is3ds ? _badge('Only copy', green) : _badge('No save', grey);
      case SyncStatus.none:
        return _badge('No save', grey);
    }
  }

  Widget _side(IconData icon, String label, String detail, Widget badge) => Padding(
        padding: const EdgeInsets.symmetric(vertical: 3),
        child: Row(children: [
          Icon(icon, size: 20, color: Colors.black54),
          const SizedBox(width: 8),
          SizedBox(width: 52, child: Text(label, style: const TextStyle(fontWeight: FontWeight.w600))),
          Expanded(child: Text(detail, style: const TextStyle(color: Colors.black87))),
          badge,
        ]),
      );

  String _statusText(SyncStatus st) => switch (st) {
        SyncStatus.same => 'In sync.',
        SyncStatus.tabletNewer => 'The tablet has newer progress. Copy it to the 3DS to catch up.',
        SyncStatus.threeDsNewer => 'The 3DS has newer progress. Copy it to the tablet to catch up.',
        SyncStatus.onlyTablet => 'Only the tablet has a save.',
        SyncStatus.only3ds => 'Only the 3DS has a save.',
        SyncStatus.conflict => 'Both have progress the other doesn\'t. Pick which one to keep; '
            'the other is saved in History.',
        SyncStatus.none => 'No save on either side yet.',
      };

  Widget _card(int i) {
    final g = games![i];
    final st = g.status;
    final lib = AppState.instance.library;
    final working = busy.contains(i);
    final recommend3ds = st == SyncStatus.tabletNewer || st == SyncStatus.onlyTablet;
    final recommendTablet = st == SyncStatus.threeDsNewer || st == SyncStatus.only3ds;
    final can3ds = g.tablet.bytes != null && st != SyncStatus.same && !working;
    final canTablet = g.threeDs.exists && st != SyncStatus.same && !working;

    Widget button(String text, IconData icon, bool enabled, bool recommended, VoidCallback onTap) => recommended
        ? FilledButton.icon(onPressed: enabled ? onTap : null, icon: Icon(icon), label: Text(text))
        : OutlinedButton.icon(onPressed: enabled ? onTap : null, icon: Icon(icon), label: Text(text));

    return Card(
      margin: const EdgeInsets.symmetric(horizontal: 12, vertical: 5),
      shape: st == SyncStatus.conflict
          ? RoundedRectangleBorder(side: BorderSide(color: Colors.red.shade700, width: 2), borderRadius: BorderRadius.circular(12))
          : null,
      child: Padding(
        padding: const EdgeInsets.all(12),
        child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
          Row(children: [
            ClipRRect(borderRadius: BorderRadius.circular(6),
                child: Image.file(lib.iconFile(g.cia.id), width: 36, filterQuality: FilterQuality.none)),
            const SizedBox(width: 10),
            Expanded(child: Text(g.cia.title, style: const TextStyle(fontWeight: FontWeight.bold, fontSize: 16))),
            if (working) const SizedBox(width: 18, height: 18, child: CircularProgressIndicator(strokeWidth: 2)),
          ]),
          const SizedBox(height: 8),
          _side(Icons.videogame_asset, '3DS',
              g.threeDs.exists ? fmtDate(g.threeDs.modified) : '—', _sideBadge(st, is3ds: true)),
          _side(Icons.tablet_android, 'Tablet',
              g.tablet.bytes != null ? fmtDate(g.tablet.modified) : '—', _sideBadge(st, is3ds: false)),
          const SizedBox(height: 4),
          Text(_statusText(st),
              style: TextStyle(color: st == SyncStatus.conflict ? Colors.red.shade700 : Colors.black54,
                  fontWeight: st == SyncStatus.conflict ? FontWeight.bold : FontWeight.normal)),
          if (g.tablet.bytes != null || st == SyncStatus.only3ds)
            Text('Tablet file: ${g.tablet.path}', style: const TextStyle(color: Colors.black38, fontSize: 11)),
          const SizedBox(height: 8),
          Wrap(spacing: 8, runSpacing: 8, children: [
            button('Copy to 3DS', Icons.upload, can3ds, recommend3ds, () => _copy(i, to3ds: true)),
            button('Copy to tablet', Icons.download, canTablet, recommendTablet, () => _copy(i, to3ds: false)),
            TextButton.icon(onPressed: working ? null : () => _history(i), icon: const Icon(Icons.history), label: const Text('History')),
          ]),
        ]),
      ),
    );
  }

  @override
  Widget build(BuildContext context) => Scaffold(
        appBar: AppBar(
          title: const Text('Saves'),
          actions: [IconButton(tooltip: 'Refresh', icon: const Icon(Icons.refresh), onPressed: () {
            setState(() => games = null);
            _load();
          })],
        ),
        body: error != null
            ? Padding(padding: const EdgeInsets.all(24), child: SelectableText(error!))
            : games == null
                ? const Center(child: CircularProgressIndicator())
                : ListView(children: [
                    const Padding(
                      padding: EdgeInsets.fromLTRB(16, 12, 16, 4),
                      child: Text('Close the game in RetroArch before copying. Nothing copies on its own, and every '
                          'replaced save is kept in History.', style: TextStyle(color: Colors.black54)),
                    ),
                    if (games!.isEmpty)
                      const Padding(padding: EdgeInsets.all(16),
                          child: Text('No VCkit games on this 3DS that were built on this tablet.')),
                    for (var i = 0; i < games!.length; i++) _card(i),
                    const SizedBox(height: 24),
                  ]),
      );
}
