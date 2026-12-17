// icones.dart - teste dos icones do Material e dos assets do pubspec no
// FLUTTER.EXE. O projeto de teste tem um pubspec.yaml com:
//
//   flutter:
//     uses-material-design: true
//     assets:
//       - imagens/            (logo.png vermelho 64x64, 2.0x/logo.png verde 128x128, faixa.png)
//     fonts:
//       - family: Titulo
//         fonts:
//           - asset: fontes/Montserrat.ttf
//
//   FLUTC icones.dart ICONES      (na pasta do pubspec.yaml)
//   D:\FLUTTER\BIN\FLUTTER.EXE ICONES
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

void main() {
  print('icones: main() no SODOS');
  runApp(const MaterialApp(title: 'Icones no SODOS', home: Tela()));
}

class Tela extends StatefulWidget {
  const Tela({super.key});
  @override
  State<Tela> createState() => _TelaState();
}

class _TelaState extends State<Tela> {
  int _aba = 0;
  bool _marcado = true;

  @override
  void initState() {
    super.initState();
    // o que o framework achou no AssetManifest.bin
    AssetManifest.loadFromAssetBundle(rootBundle).then((AssetManifest m) {
      for (final String a in m.listAssets()) {
        final List<AssetMetadata>? v = m.getAssetVariants(a);
        print('icones: asset $a: ${v?.map((AssetMetadata x) => x.targetDevicePixelRatio ?? 1.0).toList()}');
      }
    }, onError: (Object e) => print('icones: AssetManifest falhou: $e'));
  }

  @override
  Widget build(BuildContext context) {
    const List<IconData> icones = <IconData>[
      Icons.home, Icons.search, Icons.settings, Icons.favorite, Icons.delete,
      Icons.folder, Icons.print, Icons.email, Icons.phone, Icons.calendar_month,
      Icons.person, Icons.shopping_cart, Icons.lock, Icons.cloud, Icons.star,
      Icons.warning_amber, Icons.check_circle, Icons.info_outline, Icons.edit, Icons.share,
    ];
    return Scaffold(
      appBar: AppBar(
        leading: const Icon(Icons.menu),
        title: const Text('Ícones e assets no SODOS', style: TextStyle(fontFamily: 'Titulo')),
        actions: <Widget>[
          IconButton(icon: const Icon(Icons.refresh), onPressed: () => print('icones: refresh')),
          IconButton(icon: const Icon(Icons.more_vert), onPressed: () {}),
        ],
      ),
      body: ListView(
        padding: const EdgeInsets.all(16),
        children: <Widget>[
          const Text('Fonte do pubspec (Titulo = Montserrat)',
              style: TextStyle(fontFamily: 'Titulo', fontSize: 26)),
          const SizedBox(height: 12),
          Wrap(spacing: 16, runSpacing: 12, children: <Widget>[
            for (final IconData i in icones) Icon(i, size: 36, color: Colors.indigo),
          ]),
          const SizedBox(height: 16),
          const Row(children: <Widget>[
            Image(image: AssetImage('imagens/logo.png'), width: 64, height: 64),
            SizedBox(width: 12),
            Text('logo.png: vermelho = 1x, verde = 2.0x'),
          ]),
          const SizedBox(height: 8),
          Image.asset('imagens/faixa.png', width: 200, height: 20, alignment: Alignment.centerLeft),
          const Divider(),
          CheckboxListTile(
            value: _marcado,
            onChanged: (bool? v) => setState(() => _marcado = v ?? false),
            title: const Text('Caixa de marcar'),
            secondary: const Icon(Icons.check_box),
          ),
          const ListTile(leading: Icon(Icons.wifi), title: Text('Rede'), trailing: Icon(Icons.chevron_right)),
          const ListTile(leading: Icon(Icons.bluetooth), title: Text('Bluetooth'), trailing: Icon(Icons.chevron_right)),
        ],
      ),
      floatingActionButton: FloatingActionButton(
        onPressed: () => print('icones: +'),
        child: const Icon(Icons.add),
      ),
      bottomNavigationBar: NavigationBar(
        selectedIndex: _aba,
        onDestinationSelected: (int i) => setState(() => _aba = i),
        destinations: const <Widget>[
          NavigationDestination(icon: Icon(Icons.home_outlined), selectedIcon: Icon(Icons.home), label: 'Início'),
          NavigationDestination(icon: Icon(Icons.inbox_outlined), selectedIcon: Icon(Icons.inbox), label: 'Entrada'),
          NavigationDestination(icon: Icon(Icons.person_outline), selectedIcon: Icon(Icons.person), label: 'Perfil'),
        ],
      ),
    );
  }
}
