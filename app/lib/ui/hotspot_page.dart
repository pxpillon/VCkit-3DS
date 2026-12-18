import 'package:material_ui/material_ui.dart';

import '../core/hotspot.dart';

/// VCkit Wi-Fi: the tablet makes its own network, and the 3DS joins it.
class HotspotPage extends StatefulWidget {
  const HotspotPage({super.key});

  @override
  State<HotspotPage> createState() => _HotspotPageState();
}

class _HotspotPageState extends State<HotspotPage> {
  bool busy = false;
  String? error;
  String? address;
  List<String> all = [];

  @override
  void initState() {
    super.initState();
    Hotspot.onStopped = () { if (mounted) setState(() {}); };
    _refreshAddress();
  }

  Future<void> _refreshAddress() async {
    // the hotspot's address can appear a moment after it starts
    for (var i = 0; i < 5; i++) {
      final a = await Hotspot.address();
      final l = await Hotspot.allAddresses();
      if (mounted) setState(() { address = a; all = l; });
      if (a != null || Hotspot.current == null) break;
      await Future.delayed(const Duration(seconds: 1));
    }
  }

  Future<void> _start() async {
    setState(() { busy = true; error = null; });
    final e = await Hotspot.start();
    if (!mounted) return;
    setState(() { busy = false; error = e; });
    _refreshAddress();
  }

  Future<void> _stop() async {
    await Hotspot.stop();
    if (mounted) setState(() => address = null);
  }

  Widget _big(String label, String value) => Padding(
        padding: const EdgeInsets.symmetric(vertical: 6),
        child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
          Text(label, style: const TextStyle(color: Colors.black54)),
          SelectableText(value, style: const TextStyle(fontSize: 26, fontWeight: FontWeight.bold, fontFamily: 'monospace')),
        ]),
      );

  @override
  Widget build(BuildContext context) {
    final h = Hotspot.current;
    return Scaffold(
      appBar: AppBar(title: const Text('VCkit Wi-Fi')),
      body: ListView(padding: const EdgeInsets.all(12), children: [
        const Card(
          child: Padding(
            padding: EdgeInsets.all(14),
            child: Text('For when your Wi-Fi won\'t let the tablet and the 3DS talk. The tablet makes its own small '
                'network (no internet on it) and the 3DS joins it. Keep this screen open while you use it.'),
          ),
        ),
        if (h == null) ...[
          const SizedBox(height: 8),
          FilledButton.icon(
            onPressed: busy ? null : _start,
            icon: const Icon(Icons.wifi_tethering),
            label: const Padding(padding: EdgeInsets.all(12), child: Text('Start VCkit Wi-Fi')),
          ),
          if (error != null)
            Padding(padding: const EdgeInsets.only(top: 10), child: Text(error!, style: const TextStyle(color: Colors.red))),
        ] else ...[
          Card(
            child: Padding(
              padding: const EdgeInsets.all(14),
              child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
                _big('Network name', h.ssid),
                _big('Password', h.password.isEmpty ? '(none)' : h.password),
                Text('Security: ${h.securityText}${address == null ? '' : ' · Tablet: $address'}',
                    style: const TextStyle(color: Colors.black54)),
                if (all.isNotEmpty)
                  SelectableText('Tablet networks: ${all.join(', ')}',
                      style: const TextStyle(color: Colors.black38, fontSize: 12)),
                if (!h.threeDsCanJoin)
                  const Padding(
                    padding: EdgeInsets.only(top: 6),
                    child: Text('This network uses WPA3 only, which the 3DS can\'t join.', style: TextStyle(color: Colors.red)),
                  ),
              ]),
            ),
          ),
          const Card(
            child: Padding(
              padding: EdgeInsets.all(14),
              child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
                Text('On the 3DS', style: TextStyle(fontWeight: FontWeight.bold)),
                SizedBox(height: 6),
                Text('1. System Settings → Internet Settings → Connection Settings → New Connection → Manual Setup.\n'
                    '2. Search for an Access Point, and pick the network name above.\n'
                    '3. Type the password and save.\n'
                    '4. The connection test will fail because there\'s no internet. That\'s expected: keep the settings.\n'
                    '5. Open VCkit Link (or FBI). On the My 3DS tab, tap Find my 3DS, or scan a QR code as usual.'),
                SizedBox(height: 8),
                Text('Can\'t see the network on the 3DS? The tablet may have made it on 5 GHz, which the 3DS can\'t use. '
                    'Try stopping and starting again.', style: TextStyle(color: Colors.black54)),
              ]),
            ),
          ),
          OutlinedButton(onPressed: _stop, child: const Text('Stop VCkit Wi-Fi')),
        ],
      ]),
    );
  }
}
