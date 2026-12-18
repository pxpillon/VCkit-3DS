import 'package:material_ui/material_ui.dart';

import '../app_state.dart';
import '../core/roms.dart';
import 'build_page.dart';
import 'theme.dart';

class GamesPage extends StatelessWidget {
  const GamesPage({super.key});

  Future<void> _do(BuildContext context, Future<String?> Function() action) async {
    final err = await action();
    if (err != null && context.mounted) {
      ScaffoldMessenger.of(context).showSnackBar(SnackBar(content: Text(err)));
    }
  }

  @override
  Widget build(BuildContext context) {
    final s = AppState.instance;
    return ListenableBuilder(
      listenable: s,
      builder: (context, _) => CustomScrollView(slivers: [
        const SliverAppBar(title: Text('VCkit', style: TextStyle(fontWeight: FontWeight.w800)), floating: true),
        SliverToBoxAdapter(
          child: Card(
            margin: const EdgeInsets.fromLTRB(12, 4, 12, 8),
            child: Padding(
              padding: const EdgeInsets.all(14),
              child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
                const Text('ROM library', style: TextStyle(fontWeight: FontWeight.bold, fontSize: 16)),
                const SizedBox(height: 4),
                Text(s.romFolder ?? 'No folder chosen yet. Pick the folder where your ROMs live.',
                    style: const TextStyle(color: VC.ink)),
                const SizedBox(height: 10),
                Wrap(spacing: 8, runSpacing: 8, children: [
                  FilledButton.icon(
                    onPressed: () => _do(context, s.chooseFolder),
                    icon: const Icon(Icons.folder_open),
                    label: Text(s.romFolder == null ? 'Choose ROM folder' : 'Change folder'),
                  ),
                  OutlinedButton.icon(
                    onPressed: () => _do(context, s.importFile),
                    icon: const Icon(Icons.file_open),
                    label: const Text('Import one file'),
                  ),
                  if (s.romFolder != null)
                    OutlinedButton.icon(
                      onPressed: s.scanning ? null : s.rescan,
                      icon: const Icon(Icons.refresh),
                      label: const Text('Rescan'),
                    ),
                ]),
              ]),
            ),
          ),
        ),
        if (s.scanning)
          const SliverToBoxAdapter(child: Padding(padding: EdgeInsets.all(24), child: Center(child: CircularProgressIndicator())))
        else if (s.games.isEmpty)
          const SliverToBoxAdapter(
            child: Padding(
              padding: EdgeInsets.all(24),
              child: Text('No supported games found yet.\nRight now VCkit builds SNES games (.sfc / .smc, zipped or not).',
                  textAlign: TextAlign.center),
            ),
          )
        else
          SliverList.builder(
            itemCount: s.games.length,
            itemBuilder: (context, i) => _GameTile(rom: s.games[i]),
          ),
      ]),
    );
  }
}

class _GameTile extends StatelessWidget {
  const _GameTile({required this.rom});
  final RomEntry rom;

  @override
  Widget build(BuildContext context) {
    final built = AppState.instance.builtFor(rom);
    return Card(
      margin: const EdgeInsets.symmetric(horizontal: 12, vertical: 3),
      child: ListTile(
        leading: Container(
          padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 4),
          decoration: BoxDecoration(color: const Color(0xFF6A5ACD), borderRadius: BorderRadius.circular(6)),
          child: Text(rom.system.label, style: const TextStyle(color: Colors.white, fontWeight: FontWeight.bold, fontSize: 12)),
        ),
        title: Text(rom.cleanName),
        subtitle: Text(rom.zipEntry != null ? 'in ${rom.path.split('/').last}' : rom.romFileName,
            maxLines: 1, overflow: TextOverflow.ellipsis),
        trailing: built != null ? const Icon(Icons.check_circle, color: Colors.green) : const Icon(Icons.chevron_right),
        onTap: () => Navigator.push(context, MaterialPageRoute(builder: (_) => BuildPage(rom: rom))),
      ),
    );
  }
}
