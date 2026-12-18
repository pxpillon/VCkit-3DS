import 'package:material_ui/material_ui.dart';

import '../app_state.dart';
import '../core/library.dart';
import 'send_page.dart';

class CiasPage extends StatelessWidget {
  const CiasPage({super.key});

  Future<void> _delete(BuildContext context, BuiltCia c) async {
    final ok = await showDialog<bool>(
      context: context,
      builder: (_) => AlertDialog(
        title: Text('Delete ${c.title}?'),
        content: const Text('This only removes it from VCkit, not from your 3DS.'),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context, false), child: const Text('Cancel')),
          TextButton(onPressed: () => Navigator.pop(context, true), child: const Text('Delete')),
        ],
      ),
    );
    if (ok == true) {
      await AppState.instance.library.delete(c);
      await AppState.instance.refreshCias();
    }
  }

  @override
  Widget build(BuildContext context) {
    final s = AppState.instance;
    return ListenableBuilder(
      listenable: s,
      builder: (context, _) => CustomScrollView(slivers: [
        const SliverAppBar(title: Text('My CIAs', style: TextStyle(fontWeight: FontWeight.w800)), floating: true),
        if (s.cias.isEmpty)
          const SliverToBoxAdapter(
            child: Padding(padding: EdgeInsets.all(24), child: Text('Nothing built yet. Pick a game on the Games tab.', textAlign: TextAlign.center)),
          )
        else
          SliverList.builder(
            itemCount: s.cias.length,
            itemBuilder: (context, i) {
              final c = s.cias[i];
              return Card(
                margin: const EdgeInsets.symmetric(horizontal: 12, vertical: 3),
                child: ListTile(
                  leading: ClipRRect(
                    borderRadius: BorderRadius.circular(6),
                    child: Image.file(s.library.iconFile(c.id), width: 48, filterQuality: FilterQuality.none),
                  ),
                  title: Text(c.title),
                  subtitle: Text('${c.system} · ${c.romName}', maxLines: 1, overflow: TextOverflow.ellipsis),
                  trailing: IconButton(icon: const Icon(Icons.delete_outline), onPressed: () => _delete(context, c)),
                  onTap: () => Navigator.push(context, MaterialPageRoute(builder: (_) => SendPage(cia: c))),
                ),
              );
            },
          ),
      ]),
    );
  }
}
