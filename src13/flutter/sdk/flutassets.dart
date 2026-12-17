// flutassets.dart - monta o flutter_assets de um app dentro do SODOS, como o
// "flutter build" (flutter_tools: AssetBundle), sem o flutter_tools.
//
//   DARTAOT FLUTASSETS.AOT PASTA [projeto]
//
// O projeto (padrao: a pasta atual) tem o pubspec.yaml; PASTA e a saida do
// FLUTC (o app.so vai nela), e o resultado vai em PASTA/flutter_assets:
//
//   - os assets do pubspec (flutter: assets:), arquivos ou pastas ("img/"),
//     com as variantes de resolucao (img/2.0x/a.png ao lado de img/a.png)
//   - as fontes do pubspec (flutter: fonts:)
//   - fonts/MaterialIcons-Regular.otf, com "uses-material-design: true" ou
//     sem pubspec (do D:\FLUTTER\fonts)
//   - AssetManifest.bin (StandardMessageCodec, lido pelo framework),
//     FontManifest.json (lido pelo engine) e NOTICES.Z (a LicensePage)
//
//   - os assets e fontes que os pacotes declaram (packages/<pacote>/...),
//     lidos do package_config.json do projeto (o do prepara-app.sh), do
//     .dart_tool ou do SDK
//
// Ainda nao: flavors e
// transformers, e o corte da fonte de icones (o flutter_tools deixa so os
// icones usados; aqui ela vai inteira, 1,6 MB).
//
// O resultado vai pelo print e para PASTA/FLUTASSETS.LOG (a saida do DARTAOT
// nem sempre aparece no Command). Erros saem
// com exitCode 1, sem exit(): no SODOS o exit() numa thread que
// nao e a principal so encerra a thread, e o DARTAOT ficaria parado.
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:yaml/yaml.dart';

const String kSdkFontes = '/d/FLUTTER/fonts';

void main(List<String> args) {
  if (args.isEmpty) {
    print('uso: FLUTASSETS PASTA [projeto]');
    exitCode = 1;
    return;
  }
  String msg;
  try {
    final int n = monta(args[0], args.length > 1 ? args[1] : '.');
    msg = 'FLUTASSETS: $n arquivos em ${args[0]}/flutter_assets'
        '${g_tentativas > 0 ? ' ($g_tentativas falhas de E/S vencidas)' : ''}';
  } on Erro catch (e) {
    msg = 'FLUTASSETS: ${e.msg}';
    exitCode = 1;
  } catch (e, st) {
    msg = 'FLUTASSETS: $e\n$st';
    exitCode = 1;
  }
  msg = '$msg\n$g_diag';
  print(msg);
  // a saida do DARTAOT nem sempre aparece no Command: fica tambem num arquivo
  try {
    tenta(() => File(junta(absoluto(args[0]), 'FLUTASSETS.LOG')).writeAsStringSync('$msg\n'));
  } catch (_) {}
}

class Erro implements Exception {
  Erro(this.msg);
  final String msg;
}

String junta(String a, String b) => a.endsWith('/') ? '$a$b' : '$a/$b';

// A pasta atual, para trabalhar so com caminhos absolutos. No SODOS uma
// thread de programa (o Dart roda o main() numa) as vezes resolve caminho
// relativo pela pasta de outro Command (15/12/2026: video/visual.c,
// gui_thread_drv nao acha a tarefa quando o WIN volta ao laco dele com
// task_cur ainda nela; ~5% das chamadas). Caminho absoluto nao passa por
// isso. A pasta atual vem da mesma fonte: le 9 vezes e fica a que mais vem.
String g_pasta = '';

String pastaAtual() {
  if (g_pasta.isNotEmpty) {
    return g_pasta;
  }
  final Map<String, int> votos = <String, int>{};
  for (int i = 0; i < 9; i++) {
    final String p = Directory.current.path;
    votos[p] = (votos[p] ?? 0) + 1;
  }
  g_pasta = votos.entries.reduce((MapEntry<String, int> a, MapEntry<String, int> b) => a.value >= b.value ? a : b).key;
  return g_pasta;
}

String absoluto(String p) {
  p = p.replaceAll('\\', '/');
  if (p.startsWith('/')) {
    return p;
  }
  while (p.startsWith('./')) {
    p = p.substring(2);
  }
  return p == '.' || p.isEmpty ? pastaAtual() : junta(pastaAtual(), p);
}

// Novas tentativas. Antes dos caminhos absolutos (pastaAtual, acima), a E/S
// falhava as vezes: ENOENT ao ler um arquivo que existe, EIO ao criar um
// arquivo numa pasta nova, ENOENT no mkdir logo depois do mkdir da mae. Fica
// como reserva; cada falha vencida conta em g_tentativas (vai para o
// FLUTASSETS.LOG).
int g_tentativas = 0;
String g_diag = '';

T tenta<T>(T Function() f) {
  for (int t = 0;; t++) {
    try {
      return f();
    } on FileSystemException {
      if (t >= 50) {
        rethrow;
      }
      g_tentativas++;
      sleep(const Duration(milliseconds: 20));
    }
  }
}

// Cria a pasta e as de cima, uma por vez, com novas tentativas. No SODOS o
// Directory.createSync(recursive: true) do port falha as vezes logo depois de
// criar a pasta de cima ("Creation failed ... errno = 2": o mkdir da filha
// ainda nao enxerga a mae).
void criaPasta(String caminho) {
  final List<String> partes = caminho.split('/');
  String atual = '';
  for (int i = 0; i < partes.length; i++) {
    atual = i == 0 ? partes[0] : '$atual/${partes[i]}';
    if (atual.isEmpty || Directory(atual).existsSync()) {
      continue;
    }
    final String p = atual;
    tenta(() {
      if (!Directory(p).existsSync()) {
        Directory(p).createSync();
      }
    });
  }
}

YamlMap? flutterDo(String raiz) {
  final File pub = File(junta(raiz, 'pubspec.yaml'));
  if (!pub.existsSync()) {
    return null;
  }
  final Object? doc = loadYaml(tenta(() => pub.readAsStringSync()));
  return doc is YamlMap && doc['flutter'] is YamlMap ? doc['flutter'] as YamlMap : null;
}

// Os pacotes do package_config (o do projeto, o do .dart_tool ou o do SDK):
// nome -> raiz, sem o proprio app.
Map<String, String> pacotes(String projeto) {
  for (final String c in <String>[
    junta(projeto, 'package_config.json'),
    junta(projeto, '.dart_tool/package_config.json'),
    '/d/FLUTTER/package_config.json',
  ]) {
    final File f = File(c);
    if (!f.existsSync()) continue;
    final Map<String, Object?> cfg = jsonDecode(tenta(() => f.readAsStringSync())) as Map<String, Object?>;
    final Uri base = Uri.file(absoluto(c));
    final Map<String, String> out = <String, String>{};
    for (final Object? p in cfg['packages'] as List<Object?>) {
      final Map<String, Object?> m = p as Map<String, Object?>;
      String raiz = base.resolve(m['rootUri'] as String).toFilePath();
      while (raiz.length > 1 && raiz.endsWith('/')) {
        raiz = raiz.substring(0, raiz.length - 1);
      }
      if (Uri.directory(raiz).normalizePath() == Uri.directory(projeto).normalizePath()) {
        continue; // o app
      }
      out[m['name'] as String] = raiz;
    }
    return out;
  }
  return <String, String>{};
}

int monta(String saida, String projeto) {
  saida = absoluto(saida);
  projeto = absoluto(projeto);
  final String destino = junta(saida, 'flutter_assets');
  criaPasta(destino);

  final File pub = File(junta(projeto, 'pubspec.yaml'));
  final YamlMap? flutter = flutterDo(projeto);
  final String nomeApp = pub.existsSync()
      ? RegExp(r'^name:\s*(\S+)', multiLine: true).firstMatch(tenta(() => pub.readAsStringSync()))?.group(1) ?? '?'
      : '(sem pubspec)';
  g_diag = 'projeto $projeto, app $nomeApp';
  final bool material = !pub.existsSync() || flutter?['uses-material-design'] == true;

  // chave do manifesto -> variantes (caminho, dpr; null = a natural)
  final Map<String, List<(String, double?)>> manifesto = <String, List<(String, double?)>>{};
  final Map<String, String> copiar = <String, String>{}; // destino relativo -> origem
  final List<Map<String, Object>> fontes = <Map<String, Object>>[];

  // Um asset: rel e relativo a raiz; no flutter_assets ele vai como
  // prefixo + rel (prefixo "" no app, "packages/<pacote>/" nos pacotes).
  void asset(String raiz, String prefixo, String rel) {
    final String chave = '$prefixo$rel';
    final List<(String, double?)> variantes = <(String, double?)>[];
    if (File(junta(raiz, rel)).existsSync()) {
      variantes.add((chave, null));
      copiar[chave] = junta(raiz, rel);
    }
    // variantes: <pasta>/<N>x/<nome> ao lado do arquivo
    final int barra = rel.lastIndexOf('/');
    final String pasta = barra < 0 ? '' : rel.substring(0, barra);
    final String nome = barra < 0 ? rel : rel.substring(barra + 1);
    final Directory d = Directory(pasta.isEmpty ? raiz : junta(raiz, pasta));
    if (d.existsSync()) {
      for (final FileSystemEntity e in tenta(() => d.listSync())) {
        if (e is! Directory) continue;
        final String sub = e.path.split(RegExp(r'[/\\]')).last;
        final RegExpMatch? m = RegExp(r'^(\d+(?:\.\d+)?)x$').firstMatch(sub);
        if (m == null) continue;
        final String vrel = pasta.isEmpty ? '$sub/$nome' : '$pasta/$sub/$nome';
        if (!File(junta(raiz, vrel)).existsSync()) continue;
        final double dpr = double.parse(m.group(1)!);
        if (dpr == 1.0 && variantes.any(((String, double?) v) => v.$2 == null)) continue;
        variantes.add(('$prefixo$vrel', dpr));
        copiar['$prefixo$vrel'] = junta(raiz, vrel);
      }
    }
    if (variantes.isEmpty) {
      throw Erro('asset $chave nao existe');
    }
    manifesto[chave] = variantes;
  }

  // flutter: assets: e fonts: de um pubspec (o do app ou o de um pacote)
  void secao(String raiz, String prefixo, YamlMap? fl) {
    final Object? assets = fl?['assets'];
    if (assets is YamlList) {
      for (final Object? a in assets) {
        String? rel;
        if (a is String) {
          rel = a;
        } else if (a is YamlMap && a['path'] is String) {
          rel = a['path'] as String;
        }
        if (rel == null) continue;
        rel = rel.replaceAll('\\', '/');
        if (rel.startsWith('packages/')) continue; // asset de pacote: vem com o pacote
        if (rel.endsWith('/')) {
          final Directory d = Directory(junta(raiz, rel));
          if (!d.existsSync()) {
            throw Erro('pasta de assets $prefixo$rel nao existe');
          }
          final List<String> nomes = <String>[
            for (final FileSystemEntity e in tenta(() => d.listSync()))
              if (e is File) e.path.split(RegExp(r'[/\\]')).last
          ]..sort();
          for (final String n in nomes) {
            asset(raiz, prefixo, '$rel$n');
          }
        } else {
          asset(raiz, prefixo, rel);
        }
      }
    }
    final Object? fs = fl?['fonts'];
    if (fs is YamlList) {
      for (final Object? f in fs) {
        if (f is! YamlMap || f['family'] is! String || f['fonts'] is! YamlList) continue;
        final List<Object> lista = <Object>[];
        for (final Object? x in f['fonts'] as YamlList) {
          if (x is! YamlMap || x['asset'] is! String) continue;
          final String rel = (x['asset'] as String).replaceAll('\\', '/');
          if (!File(junta(raiz, rel)).existsSync()) {
            throw Erro('fonte $prefixo$rel nao existe');
          }
          copiar['$prefixo$rel'] = junta(raiz, rel);
          manifesto['$prefixo$rel'] = <(String, double?)>[('$prefixo$rel', null)];
          lista.add(<String, Object>{
            'asset': '$prefixo$rel',
            if (x['weight'] is int) 'weight': x['weight'] as int,
            if (x['style'] is String) 'style': x['style'] as String,
          });
        }
        // fonte de pacote: a familia e "packages/<pacote>/<familia>", como o
        // IconData(fontPackage:) e o TextStyle(package:) pedem
        fontes.add(<String, Object>{'family': '$prefixo${f['family']}', 'fonts': lista});
      }
    }
  }

  if (material) {
    final File mi = File('$kSdkFontes/MaterialIcons-Regular.otf');
    if (!mi.existsSync()) {
      throw Erro('falta ${mi.path} (stage-sdk.sh)');
    }
    copiar['fonts/MaterialIcons-Regular.otf'] = mi.path;
    manifesto['fonts/MaterialIcons-Regular.otf'] = <(String, double?)>[
      ('fonts/MaterialIcons-Regular.otf', null)
    ];
    fontes.add(<String, Object>{
      'family': 'MaterialIcons',
      'fonts': <Object>[
        <String, Object>{'asset': 'fonts/MaterialIcons-Regular.otf'}
      ],
    });
  }
  secao(projeto, '', flutter);
  // os pacotes que declaram assets ou fontes (cupertino_icons,
  // font_awesome_flutter...)
  if (pub.existsSync()) {
    final Map<String, String> ps = pacotes(projeto);
    for (final String nome in ps.keys.toList()..sort()) {
      secao(ps[nome]!, 'packages/$nome/', flutterDo(ps[nome]!));
    }
  }

  // copia
  for (final MapEntry<String, String> e in copiar.entries) {
    final File alvo = File(junta(destino, e.key));
    criaPasta(alvo.parent.path);
    // ler e gravar: o copySync do port falhou as vezes no SODOS
    final List<int> dados = tenta(() => File(e.value).readAsBytesSync());
    tenta(() => alvo.writeAsBytesSync(dados));
  }

  // AssetManifest.bin: {chave: [{"asset": caminho, "dpr": 2.0}, ...]}
  final Map<Object?, Object?> mapa = <Object?, Object?>{
    for (final MapEntry<String, List<(String, double?)>> e in manifesto.entries)
      e.key: <Object?>[
        for (final (String, double?) v in e.value)
          <Object?, Object?>{'asset': v.$1, if (v.$2 != null) 'dpr': v.$2},
      ],
  };
  final Uint8List bin = Codec().codifica(mapa);
  tenta(() => File(junta(destino, 'AssetManifest.bin')).writeAsBytesSync(bin));
  tenta(() => File(junta(destino, 'FontManifest.json')).writeAsStringSync(jsonEncode(fontes)));
  final List<int> notices =
      zlib.encode(utf8.encode('Flutter no SODOS: veja as licencas em D:\\FLUTTER.\n'));
  tenta(() => File(junta(destino, 'NOTICES.Z')).writeAsBytesSync(notices));
  return copiar.length + 3;
}

// StandardMessageCodec (so o que o manifesto usa): nulo, texto, double,
// inteiro, lista e mapa.
class Codec {
  final BytesBuilder _b = BytesBuilder();

  Uint8List codifica(Object? v) {
    _valor(v);
    return _b.takeBytes();
  }

  void _tamanho(int n) {
    if (n < 254) {
      _b.addByte(n);
    } else if (n <= 0xffff) {
      _b.addByte(254);
      _b.add((ByteData(2)..setUint16(0, n, Endian.little)).buffer.asUint8List());
    } else {
      _b.addByte(255);
      _b.add((ByteData(4)..setUint32(0, n, Endian.little)).buffer.asUint8List());
    }
  }

  void _valor(Object? v) {
    if (v == null) {
      _b.addByte(0);
    } else if (v is bool) {
      _b.addByte(v ? 1 : 2);
    } else if (v is int) {
      _b.addByte(4);
      _b.add((ByteData(8)..setInt64(0, v, Endian.little)).buffer.asUint8List());
    } else if (v is double) {
      _b.addByte(6);
      while (_b.length % 8 != 0) {
        _b.addByte(0);
      }
      _b.add((ByteData(8)..setFloat64(0, v, Endian.little)).buffer.asUint8List());
    } else if (v is String) {
      final List<int> u = utf8.encode(v);
      _b.addByte(7);
      _tamanho(u.length);
      _b.add(u);
    } else if (v is List) {
      _b.addByte(12);
      _tamanho(v.length);
      v.forEach(_valor);
    } else if (v is Map) {
      _b.addByte(13);
      _tamanho(v.length);
      v.forEach((Object? k, Object? x) {
        _valor(k);
        _valor(x);
      });
    } else {
      throw Erro('valor sem codigo: $v');
    }
  }
}
