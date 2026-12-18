import 'package:material_ui/material_ui.dart';

import 'app_state.dart';
import 'ui/cias_page.dart';
import 'ui/games_page.dart';
import 'ui/my3ds_page.dart';
import 'ui/theme.dart';

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();
  await AppState.instance.init();
  runApp(const VCkitApp());
}

class VCkitApp extends StatelessWidget {
  const VCkitApp({super.key});

  @override
  Widget build(BuildContext context) => MaterialApp(
        title: 'VCkit',
        debugShowCheckedModeBanner: false,
        theme: VC.theme(),
        builder: (context, child) => StripedBackground(child: child!),
        home: const HomePage(),
      );
}

class HomePage extends StatefulWidget {
  const HomePage({super.key});

  @override
  State<HomePage> createState() => _HomePageState();
}

class _HomePageState extends State<HomePage> {
  int tab = 0;

  @override
  Widget build(BuildContext context) => Scaffold(
        body: SafeArea(child: [const GamesPage(), const CiasPage(), const My3dsPage()][tab]),
        bottomNavigationBar: NavigationBar(
          selectedIndex: tab,
          onDestinationSelected: (i) => setState(() => tab = i),
          destinations: const [
            NavigationDestination(icon: Icon(Icons.videogame_asset_outlined), label: 'Games'),
            NavigationDestination(icon: Icon(Icons.inventory_2_outlined), label: 'My CIAs'),
            NavigationDestination(icon: Icon(Icons.wifi_tethering), label: 'My 3DS'),
          ],
        ),
      );
}
