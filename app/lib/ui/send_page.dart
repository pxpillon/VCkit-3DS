import 'package:material_ui/material_ui.dart';
import 'package:qr_flutter/qr_flutter.dart';

import '../app_state.dart';
import '../core/library.dart';
import '../core/sender.dart';

class SendPage extends StatefulWidget {
  SendPage({super.key, required BuiltCia cia})
      : fileName = '${cia.id}.cia',
        title = cia.title,
        subtitle = 'Title ID ${cia.titleIdHex}',
        icon = Image.file(AppState.instance.library.iconFile(cia.id), width: 48, filterQuality: FilterQuality.none);

  /// Any CIA file in the library folder, e.g. VCkit Link.
  const SendPage.file({super.key, required this.fileName, required this.title, required this.subtitle, required this.icon});

  final String fileName, title, subtitle;
  final Widget icon;

  @override
  State<SendPage> createState() => _SendPageState();
}

class _SendPageState extends State<SendPage> {
  String? url;
  late final ip = TextEditingController(text: AppState.instance.threeDsIp);
  String status = '';
  bool sending = false;

  @override
  void initState() {
    super.initState();
    AppState.instance.server.urlFor(widget.fileName).then((u) => setState(() => url = u));
  }

  @override
  void dispose() {
    ip.dispose();
    super.dispose();
  }

  Future<void> _push() async {
    final target = ip.text.trim();
    if (target.isEmpty || url == null) return;
    AppState.instance.threeDsIp = target;
    setState(() { sending = true; status = 'Sending to FBI… keep this screen open until the 3DS finishes.'; });
    try {
      await pushToFbi(target, [url!]);
      status = 'Done! Check FBI on your 3DS.';
    } catch (e) {
      status = 'Couldn\'t reach the 3DS at $target. Is FBI on "Receive URLs over the network", on the same Wi-Fi?';
    }
    if (mounted) setState(() => sending = false);
  }

  @override
  Widget build(BuildContext context) {
    return Scaffold(
      appBar: AppBar(title: const Text('Send to 3DS')),
      body: ListView(padding: const EdgeInsets.all(12), children: [
        Card(
          child: ListTile(
            leading: ClipRRect(borderRadius: BorderRadius.circular(6), child: widget.icon),
            title: Text(widget.title),
            subtitle: Text(widget.subtitle),
          ),
        ),
        Card(
          child: Padding(
            padding: const EdgeInsets.all(16),
            child: Column(children: [
              const Text('Scan with FBI', style: TextStyle(fontWeight: FontWeight.bold, fontSize: 16)),
              const Text('FBI → Remote Install → Scan QR Code', textAlign: TextAlign.center),
              const SizedBox(height: 12),
              if (url == null)
                const Text('Not connected to Wi-Fi. Connect the tablet and the 3DS to the same Wi-Fi.')
              else ...[
                // Big, plain, high-contrast code: the 3DS camera is weak.
                Container(
                  color: Colors.white,
                  padding: const EdgeInsets.all(16),
                  child: QrImageView(data: url!, size: 300, backgroundColor: Colors.white,
                      errorCorrectionLevel: QrErrorCorrectLevel.L),
                ),
                const SizedBox(height: 8),
                SelectableText(url!, style: const TextStyle(fontFamily: 'monospace')),
              ],
            ]),
          ),
        ),
        Card(
          child: Padding(
            padding: const EdgeInsets.all(16),
            child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
              const Text('Or send it directly', style: TextStyle(fontWeight: FontWeight.bold, fontSize: 16)),
              const Text('On the 3DS: FBI → Remote Install → Receive URLs over the network. '
                  'Type the IP address FBI shows.'),
              const SizedBox(height: 10),
              Row(children: [
                Expanded(
                  child: TextField(
                    controller: ip,
                    keyboardType: const TextInputType.numberWithOptions(decimal: true),
                    decoration: const InputDecoration(labelText: '3DS IP address', hintText: '192.168.1.50',
                        filled: true, fillColor: Colors.white, border: OutlineInputBorder()),
                  ),
                ),
                const SizedBox(width: 8),
                FilledButton(onPressed: sending || url == null ? null : _push, child: const Text('Send')),
              ]),
              if (status.isNotEmpty) Padding(padding: const EdgeInsets.only(top: 10), child: Text(status)),
            ]),
          ),
        ),
        const Padding(
          padding: EdgeInsets.all(8),
          child: Text('Keep VCkit open while the 3DS downloads: the tablet is the server.',
              textAlign: TextAlign.center, style: TextStyle(color: Colors.black54)),
        ),
      ]),
    );
  }
}
