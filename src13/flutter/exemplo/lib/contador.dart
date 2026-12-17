// contador.dart - app de teste do FLUTTER.EXE (F3): botao, campo de texto,
// lista rolavel e realce sob o mouse, com o Material de sempre.
//
//   D:\FLUTTER\FLUTC.BAT contador.dart APP
//   D:\FLUTTER\BIN\FLUTTER.EXE APP
//
// Sem icones: a fonte MaterialIcons ainda nao vem no D:\FLUTTER.
import 'package:flutter/material.dart';

void main() {
  print('contador: main() no SODOS');
  runApp(const Contador());
}

class Contador extends StatelessWidget {
  const Contador({super.key});

  @override
  Widget build(BuildContext context) {
    return MaterialApp(
      title: 'Contador',
      debugShowCheckedModeBanner: false,
      theme: ThemeData(colorSchemeSeed: const Color(0xFF1E40AF)),
      home: const Tela(),
    );
  }
}

class Tela extends StatefulWidget {
  const Tela({super.key});

  @override
  State<Tela> createState() => _TelaState();
}

class _TelaState extends State<Tela> {
  int _n = 0;
  final _campo = TextEditingController();
  final _itens = <String>[];

  void _adiciona() {
    final t = _campo.text.trim();
    if (t.isEmpty) return;
    setState(() => _itens.insert(0, t));
    _campo.clear();
    print('item: $t');
  }

  @override
  Widget build(BuildContext context) {
    final cs = Theme.of(context).colorScheme;
    return Scaffold(
      appBar: AppBar(
        title: const Text('Flutter no SODOS'),
        backgroundColor: cs.primaryContainer,
      ),
      body: Padding(
        padding: const EdgeInsets.all(16),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Row(
              children: [
                Text('Cliques: $_n', style: Theme.of(context).textTheme.headlineMedium),
                const SizedBox(width: 16),
                FilledButton(
                  onPressed: () => setState(() => _n++),
                  child: const Text('+1'),
                ),
                const SizedBox(width: 8),
                OutlinedButton(
                  onPressed: () => setState(() => _n = 0),
                  child: const Text('Zerar'),
                ),
              ],
            ),
            const SizedBox(height: 16),
            Row(
              children: [
                Expanded(
                  child: TextField(
                    controller: _campo,
                    decoration: const InputDecoration(
                      labelText: 'Novo item (Enter adiciona)',
                      border: OutlineInputBorder(),
                    ),
                    onSubmitted: (_) => _adiciona(),
                  ),
                ),
                const SizedBox(width: 8),
                FilledButton.tonal(onPressed: _adiciona, child: const Text('Adicionar')),
              ],
            ),
            const SizedBox(height: 16),
            Expanded(
              child: Card(
                child: ListView.builder(
                  itemCount: _itens.length + 40,
                  itemBuilder: (context, i) {
                    final t = i < _itens.length ? _itens[i] : 'Linha ${i - _itens.length + 1}';
                    return ListTile(
                      title: Text(t),
                      subtitle: Text(i < _itens.length ? 'digitado' : 'exemplo'),
                      onTap: () => ScaffoldMessenger.of(context)
                          .showSnackBar(SnackBar(content: Text('Clicou em "$t"'))),
                    );
                  },
                ),
              ),
            ),
          ],
        ),
      ),
    );
  }
}
