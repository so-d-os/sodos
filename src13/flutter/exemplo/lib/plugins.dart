// plugins.dart - teste dos plugins no FLUTTER.EXE (F6): shared_preferences
// (contador que sobrevive ao fechar), path_provider (as pastas), url_launcher
// (Firefox e duplo clique) e file_selector (dialogos do Explorer).
//
//   FLUTC plugins.dart PLUGINS
//   D:\FLUTTER\BIN\FLUTTER.EXE PLUGINS
import 'dart:io';

import 'package:file_selector/file_selector.dart';
import 'package:flutter/material.dart';
import 'package:path_provider/path_provider.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:url_launcher/url_launcher.dart';

void main() {
  print('plugins: main() no SODOS');
  runApp(const MaterialApp(title: 'Plugins no SODOS', home: Tela()));
}

class Tela extends StatefulWidget {
  const Tela({super.key});
  @override
  State<Tela> createState() => _TelaState();
}

class _TelaState extends State<Tela> {
  int _vezes = 0;
  String _pastas = 'lendo...';
  final List<String> _log = <String>[];

  void _diz(String s) {
    print('plugins: $s');
    setState(() => _log.insert(0, s));
  }

  @override
  void initState() {
    super.initState();
    _inicia();
  }

  Future<void> _inicia() async {
    try {
      final SharedPreferences p = await SharedPreferences.getInstance();
      final int n = (p.getInt('aberturas') ?? 0) + 1;
      await p.setInt('aberturas', n);
      setState(() => _vezes = n);
      _diz('shared_preferences: aberturas = $n');
    } catch (e) {
      _diz('shared_preferences falhou: $e');
    }
    final StringBuffer b = StringBuffer();
    Future<void> pasta(String nome, Future<Directory?> Function() f) async {
      try {
        final Directory? d = await f();
        b.writeln('$nome: ${d?.path ?? '(nenhuma)'}');
      } catch (e) {
        b.writeln('$nome: erro $e');
      }
    }

    await pasta('suporte', getApplicationSupportDirectory);
    await pasta('documentos', getApplicationDocumentsDirectory);
    await pasta('downloads', getDownloadsDirectory);
    await pasta('temporaria', getTemporaryDirectory);
    await pasta('cache', getApplicationCacheDirectory);
    setState(() => _pastas = b.toString().trim());
    print('plugins: pastas\n$_pastas');
  }

  Future<void> _abreUrl(String u) async {
    try {
      final bool ok = await launchUrl(Uri.parse(u));
      _diz('url_launcher $u: ${ok ? 'aberto' : 'nao abriu'}');
    } catch (e) {
      _diz('url_launcher $u: erro $e');
    }
  }

  Future<void> _abreArquivo() async {
    try {
      const XTypeGroup textos = XTypeGroup(label: 'Textos', extensions: <String>['txt', 'md']);
      const XTypeGroup todos = XTypeGroup(label: 'Todos');
      final XFile? f = await openFile(acceptedTypeGroups: <XTypeGroup>[textos, todos]);
      if (f == null) {
        _diz('file_selector: cancelou');
        return;
      }
      final int tam = await f.length();
      _diz('file_selector: ${f.path} ($tam bytes)');
    } catch (e) {
      _diz('file_selector abrir: erro $e');
    }
  }

  Future<void> _salva() async {
    try {
      final FileSaveLocation? onde = await getSaveLocation(suggestedName: 'FLUTTER.TXT');
      if (onde == null) {
        _diz('file_selector salvar: cancelou');
        return;
      }
      await File(onde.path).writeAsString('Gravado pelo Flutter no SODOS em ${DateTime.now()}\n');
      _diz('file_selector salvar: ${onde.path}');
    } catch (e) {
      _diz('file_selector salvar: erro $e');
    }
  }

  Future<void> _pasta() async {
    try {
      final String? d = await getDirectoryPath();
      if (d == null) {
        _diz('file_selector pasta: cancelou');
        return;
      }
      final int n = Directory(d).listSync().length;
      _diz('file_selector pasta: $d ($n itens)');
    } catch (e) {
      _diz('file_selector pasta: erro $e');
    }
  }

  @override
  Widget build(BuildContext context) {
    return Scaffold(
      appBar: AppBar(title: const Text('Plugins no SODOS')),
      body: Padding(
        padding: const EdgeInsets.all(16),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: <Widget>[
            Text('Aberturas deste app (shared_preferences): $_vezes',
                style: Theme.of(context).textTheme.titleLarge),
            const SizedBox(height: 8),
            Text(_pastas, style: const TextStyle(fontFamily: 'DejaVu Sans Mono')),
            const SizedBox(height: 12),
            Wrap(spacing: 8, runSpacing: 8, children: <Widget>[
              FilledButton(
                  onPressed: () => _abreUrl('https://flutter.dev'),
                  child: const Text('Abrir flutter.dev')),
              OutlinedButton(
                  onPressed: () => _abreUrl('file:///D/TEMP/'), child: const Text('Abrir D:\\TEMP')),
              OutlinedButton(onPressed: _abreArquivo, child: const Text('Abrir arquivo...')),
              OutlinedButton(onPressed: _salva, child: const Text('Salvar como...')),
              OutlinedButton(onPressed: _pasta, child: const Text('Escolher pasta...')),
            ]),
            const SizedBox(height: 12),
            const Divider(),
            Expanded(
              child: ListView(children: <Widget>[for (final String s in _log) Text(s)]),
            ),
          ],
        ),
      ),
    );
  }
}
