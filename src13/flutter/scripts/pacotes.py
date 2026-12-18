#!/usr/bin/env python3
# pacotes.py - monta os pacotes Dart de um app (ou do SDK) para compilar
# dentro do SODOS, a partir do package_config.json de um "pub get" na VM.
#
#   pacotes.py sdk CFG SAIDA          (stage-sdk.sh: o D:\FLUTTER)
#   pacotes.py app CFG SAIDA [SDK]    (prepara-app.sh: a pasta de um app)
#
# Em SAIDA:
#   pkg/<pacote>/lib e pubspec.yaml, com os assets e fontes que o pacote
#     declara (o FLUTASSETS os poe no flutter_assets como packages/<pacote>/...)
#   pkg/sodos_plugins/lib/registrant.dart: os plugins com parte em Dart para
#     Linux (dartPluginClass), que o engine chama antes do main()
#   package_config.json com caminhos relativos
#
# No modo app, o proprio app fica na raiz de SAIDA (lib/, pubspec.yaml e os
# assets do pubspec), e os pacotes que vem do Flutter (flutter, sky_engine...)
# apontam para o SDK do SODOS (SDK, padrao /d/FLUTTER) quando ele os tem.
#
# Remendos: o que nao existe no SODOS (/proc/self/exe, o programa
# xdg-user-dir) e o que pacotes antigos fazem e o Flutter 3.47 nao aceita
# (veja REMENDOS).
import json
import os
import re
import shutil
import sys
from urllib.parse import unquote, urlparse

import yaml


def raiz_do(cfg, p):
    uri = p["rootUri"]
    if uri.startswith("file:"):
        r = unquote(urlparse(uri).path)
    else:
        r = os.path.join(os.path.dirname(cfg), uri)
    return os.path.realpath(r)


def flutter_do(pubspec):
    """A secao flutter: do pubspec.yaml (dict vazio se nao tem)."""
    if not os.path.exists(pubspec):
        return {}
    try:
        doc = yaml.safe_load(open(pubspec, encoding="utf-8")) or {}
    except yaml.YAMLError:
        return {}
    f = doc.get("flutter") if isinstance(doc, dict) else None
    return f if isinstance(f, dict) else {}


def declarados(raiz):
    """Arquivos e pastas que o pubspec do pacote declara (assets e fontes),
    relativos a raiz."""
    fl = flutter_do(os.path.join(raiz, "pubspec.yaml"))
    out = []
    for a in fl.get("assets") or []:
        if isinstance(a, dict):
            a = a.get("path")
        if isinstance(a, str):
            out.append(a)
    for fam in fl.get("fonts") or []:
        for x in (fam or {}).get("fonts") or []:
            if isinstance(x, dict) and isinstance(x.get("asset"), str):
                out.append(x["asset"])
    return out


def copia_declarados(raiz, destino):
    for rel in declarados(raiz):
        rel = rel.replace("\\", "/")
        if rel.startswith("packages/"):
            continue  # asset de outro pacote: vem com ele
        o = os.path.join(raiz, rel)
        d = os.path.join(destino, rel)
        if rel.endswith("/"):
            # a pasta (so os arquivos dela) e as variantes N.Nx/ dentro
            if not os.path.isdir(o):
                continue
            os.makedirs(d, exist_ok=True)
            for n in os.listdir(o):
                on = os.path.join(o, n)
                if os.path.isfile(on):
                    shutil.copy2(on, os.path.join(d, n))
                elif re.match(r"^\d+(\.\d+)?x$", n):
                    shutil.copytree(on, os.path.join(d, n), dirs_exist_ok=True)
        elif os.path.isfile(o):
            os.makedirs(os.path.dirname(d), exist_ok=True)
            shutil.copy2(o, d)
            # variantes N.Nx/ ao lado
            pasta = os.path.dirname(o)
            for n in os.listdir(pasta):
                v = os.path.join(pasta, n, os.path.basename(o))
                if re.match(r"^\d+(\.\d+)?x$", n) and os.path.isfile(v):
                    dv = os.path.join(os.path.dirname(d), n)
                    os.makedirs(dv, exist_ok=True)
                    shutil.copy2(v, dv)


CONTA = {"copiados": 0, "apagados": 0}
# Registro das copias: no /d (9p) o copy2 nao guarda a data (o arquivo fica
# com a hora da copia), e a comparacao por data recopiava tudo. O registro
# guarda, por destino, o tamanho e a data da origem quando foi copiado.
REGISTRO = {"arq": None, "dados": {}}


def registro_abre(saida):
    REGISTRO["arq"] = os.path.join(saida, ".sincroniza.json")
    try:
        REGISTRO["dados"] = json.load(open(REGISTRO["arq"]))
    except (OSError, ValueError):
        REGISTRO["dados"] = {}


def registro_grava():
    if REGISTRO["arq"]:
        json.dump(REGISTRO["dados"], open(REGISTRO["arq"], "w"))


def sincroniza(orig, dest):
    """dest fica igual a orig, gravando so os arquivos novos ou mudados e
    apagando os que sairam de orig. No --fontes, recopiar tudo pelo /d (9p)
    levava ~5 min no app_clinica (4700 arquivos); um stat por arquivo leva
    segundos. Mudou = tamanho do destino diferente, ou origem com tamanho ou
    data diferentes dos do registro (sem registro: data do destino, com os
    2 s do FAT)."""
    reg = REGISTRO["dados"]
    vistos = set()
    for d, pastas, arqs in os.walk(orig):
        rel = os.path.relpath(d, orig)
        alvo = os.path.normpath(os.path.join(dest, rel))
        os.makedirs(alvo, exist_ok=True)
        vistos.add(alvo)
        for n in arqs:
            o, a = os.path.join(d, n), os.path.join(alvo, n)
            vistos.add(a)
            so = os.stat(o)
            marca = [so.st_size, int(so.st_mtime)]
            try:
                sa = os.stat(a)
                if sa.st_size == so.st_size and (
                        reg.get(a) == marca if a in reg else abs(sa.st_mtime - so.st_mtime) <= 2):
                    reg[a] = marca
                    continue
            except FileNotFoundError:
                pass
            shutil.copy2(o, a)
            reg[a] = marca
            CONTA["copiados"] += 1
    for d, pastas, arqs in os.walk(dest, topdown=False):
        for n in arqs:
            a = os.path.normpath(os.path.join(d, n))
            if a not in vistos:
                os.remove(a)
                reg.pop(a, None)
                CONTA["apagados"] += 1
        if os.path.normpath(d) not in vistos:
            shutil.rmtree(d, ignore_errors=True)


def copia_pacote(raiz, destino, package_uri="lib/"):
    os.makedirs(destino, exist_ok=True)
    if os.path.isdir(os.path.join(raiz, package_uri)):  # cupertino_icons nao tem lib/
        sincroniza(os.path.join(raiz, package_uri), os.path.join(destino, package_uri.rstrip("/")))
    if os.path.exists(os.path.join(raiz, "pubspec.yaml")):
        shutil.copy2(os.path.join(raiz, "pubspec.yaml"), destino)
    copia_declarados(raiz, destino)


def plugin_linux(raiz):
    """A dartPluginClass de Linux do plugin, ou None."""
    pub = os.path.join(raiz, "pubspec.yaml")
    if not os.path.exists(pub):
        return None
    try:
        doc = yaml.safe_load(open(pub, encoding="utf-8")) or {}
        cls = doc["flutter"]["plugin"]["platforms"]["linux"]["dartPluginClass"]
        return cls if isinstance(cls, str) else None
    except (KeyError, TypeError, yaml.YAMLError):
        return None


# ---- remendos ---------------------------------------------------------------

def remenda(base, rel, velho, novo, regex=False):
    f = os.path.join(base, rel)
    if not os.path.exists(f):
        return
    s = open(f, encoding="utf-8").read()
    if regex:
        s2, n = re.subn(velho, novo, s)
        if n == 0:
            return
    else:
        if novo in s:
            return
        assert velho in s, (rel, velho)
        s2 = s.replace(velho, novo)
    open(f, "w", encoding="utf-8").write(s2)
    print("remendado:", rel)


SODOS_FILE_PICKER = r'''

// ---- SODOS (flutter/scripts/pacotes.py) ----------------------------------
// O seletor do zenity pelo canal sodos/file_picker do FLUTTER.EXE (Explorer).
Future<String?> _sodosExecuta(String executable, List<String> arguments) async {
  if (executable == 'which') {
    return '/usr/bin/${arguments.isEmpty ? 'zenity' : arguments.first}';
  }
  int tipo = 0;
  bool varios = false;
  String titulo = '';
  String pasta = '';
  String nome = '';
  final List<String> extensoes = <String>[];
  for (int i = 0; i < arguments.length; i++) {
    final String a = arguments[i];
    if (a == '--save') {
      tipo = 2;
    } else if (a == '--directory') {
      tipo = 1;
    } else if (a == '--multiple') {
      varios = true;
    } else if (a == '--title' && i + 1 < arguments.length) {
      titulo = arguments[++i];
    } else if (a.startsWith('--filename=')) {
      final String f = a.substring(11);
      if (f.endsWith('/') || FileSystemEntity.isDirectorySync(f)) {
        pasta = f;
      } else {
        final int barra = f.lastIndexOf('/');
        pasta = barra > 0 ? f.substring(0, barra) : '';
        nome = barra >= 0 ? f.substring(barra + 1) : f;
      }
    } else if (a.startsWith('--file-filter=')) {
      // "Image Files | *.[Pp][Nn][Gg] *.jpg ..."
      final String pats = a.contains('|') ? a.substring(a.indexOf('|') + 1) : a.substring(14);
      for (final String p in pats.split(' ')) {
        if (!p.startsWith('*.')) continue;
        final String e = p.substring(2).replaceAllMapped(
            RegExp(r'\[(.)(.)\]'), (Match m) => m.group(1)!.toLowerCase()).toLowerCase();
        if (e.isNotEmpty && e != '*' && !extensoes.contains(e)) extensoes.add(e);
      }
    }
  }
  final List<dynamic>? r = await const sodos_svc.MethodChannel(
          'sodos/file_picker', sodos_svc.JSONMethodCodec())
      .invokeMethod<List<dynamic>>('escolhe', <String, dynamic>{
    'tipo': tipo,
    'titulo': titulo,
    'pasta': pasta,
    'nome': nome,
    'varios': varios,
    'extensoes': extensoes,
  });
  if (r == null || r.isEmpty) return null;
  return r.cast<String>().join('|');
}
'''


def remendos(pkg):
    # F6: o nome do app e as pastas do usuario vem do ambiente que o
    # FLUTTER.EXE monta (runner/plugins_sodos.cc)
    remenda(pkg, "path_provider_linux/lib/src/path_provider_linux.dart",
            "_applicationId ??= getApplicationId();",
            "_applicationId ??= _environment['FLUTTER_APP_ID'] ?? getApplicationId();")
    remenda(pkg, "path_provider_linux/lib/src/path_provider_linux.dart",
            "_executableName ??= path.basenameWithoutExtension(",
            "_executableName ??= _environment['FLUTTER_APP_ID'] ?? path.basenameWithoutExtension(")
    remenda(pkg, "xdg_directories/lib/xdg_directories.dart",
            "Directory? getUserDirectory(String dirName) {\n",
            "Directory? getUserDirectory(String dirName) {\n"
            "  // SODOS: sem o xdg-user-dir; o FLUTTER.EXE poe XDG_<NOME>_DIR no ambiente\n"
            "  final String? sodos = _getenv('XDG_${dirName}_DIR');\n"
            "  if (sodos != null && sodos.isNotEmpty) {\n"
            "    return Directory(sodos);\n"
            "  }\n")
    # Flutter 3.47: IconData virou final class. O font_awesome_flutter 10
    # estende IconData (IconDataSolid...); os icones viram IconData com a
    # familia (o mesmo que o construtor fazia).
    remenda(pkg, "font_awesome_flutter/lib/font_awesome_flutter.dart",
            r"IconData(Brands|Solid|Regular|Light|Thin)\(\s*(0x[0-9a-fA-F]+),?\s*\)",
            r"IconData(\2, fontFamily: 'FontAwesome\1', fontPackage: 'font_awesome_flutter')",
            regex=True)
    f = os.path.join(pkg, "font_awesome_flutter/lib/src/icon_data.dart")
    if os.path.exists(f) and "extends IconData" in open(f, encoding="utf-8").read():
        # as subclasses saem (ninguem mais as usa depois do remendo acima)
        open(f, "w", encoding="utf-8").write(
            "// SODOS (pacotes.py): IconData e final no Flutter 3.47; as subclasses\n"
            "// IconDataSolid... sairam, e os icones sao IconData com a familia.\n")
        print("remendado: font_awesome_flutter/lib/src/icon_data.dart")
    # file_picker (Linux): roda which/qarma/kdialog/zenity por Process.run, e
    # um app do SODOS nao roda processos ("ProcessException ... which zenity").
    # O runner atende o canal sodos/file_picker com o Explorer (o mesmo seletor
    # do file_selector): o which "acha" o zenity e os argumentos do zenity viram
    # o pedido ao canal; a resposta volta no formato do zenity ("/a|/b").
    # (regex com a volta barrada: outra versao sem a linha nao quebra, e o
    # --fontes, que nao recopia os pacotes do pub, nao remenda duas vezes)
    remenda(pkg, "file_picker/lib/src/utils.dart",
            r"^import 'dart:io';\n(?!import 'package:flutter/services.dart' as sodos_svc)",
            "import 'dart:io';\n"
            "import 'package:flutter/services.dart' as sodos_svc; // SODOS (pacotes.py)\n",
            regex=True)
    remenda(pkg, "file_picker/lib/src/utils.dart",
            r"(Future<String\?> runExecutableWithArguments\(\s*String executable,\s*List<String> arguments,?\s*\) async \{\n)"
            r"(?!  if \(Platform\.isLinux\) return _sodosExecuta)",
            r"\1  if (Platform.isLinux) return _sodosExecuta(executable, arguments);\n",
            regex=True)
    f = os.path.join(pkg, "file_picker/lib/src/utils.dart")
    if os.path.exists(f) and "_sodosExecuta(String" not in open(f, encoding="utf-8").read():
        with open(f, "a", encoding="utf-8") as o:
            o.write(SODOS_FILE_PICKER)
        print("remendado: file_picker/lib/src/utils.dart (seletor do SODOS)")
    # Flutter 3.47: TextInputClient.onFocusReceived (appflowy_editor 2.x)
    remenda(pkg, "appflowy_editor/lib/src/editor/editor_component/service/ime/delta_input_service.dart",
            "class DeltaTextInputService extends TextInputService with DeltaTextInputClient {\n",
            "class DeltaTextInputService extends TextInputService with DeltaTextInputClient {\n"
            "  // SODOS: membro novo do TextInputClient no Flutter 3.47 (pacotes.py)\n"
            "  @override\n  bool onFocusReceived() => false;\n\n")


def registrant(pkg, plugins, de_onde):
    reg = os.path.join(pkg, "sodos_plugins", "lib")
    os.makedirs(reg, exist_ok=True)
    with open(os.path.join(reg, "registrant.dart"), "w") as f:
        f.write("// Gerado pelo flutter/scripts/pacotes.py (%s): os plugins com\n"
                "// parte em Dart para Linux.\n\n" % de_onde)
        f.write("import 'dart:io';\n\n")
        for nome, _ in plugins:
            f.write("import 'package:%s/%s.dart' as %s;\n" % (nome, nome, nome))
        f.write("\n@pragma('vm:entry-point')\nclass _PluginRegistrant {\n"
                "  @pragma('vm:entry-point')\n  static void register() {\n    if (Platform.isLinux) {\n")
        for nome, classe in plugins:
            f.write("      try {\n        %s.%s.registerWith();\n      } catch (err) {\n"
                    "        print('`%s` falhou ao registrar: $err');\n      }\n" % (nome, classe, nome))
        f.write("    }\n  }\n}\n")
    print("plugins:", " ".join("%s(%s)" % x for x in plugins))


def remenda_no_lugar(cfg):
    """pacotes.py remenda CFG: os remendos direto nos pacotes do CFG (o
    "flutter build web" da VM le do PUB_CACHE; o prepara-app.sh --web usa um
    cache so dele). Os REMENDOS veem os pacotes por links pkg/<nome>."""
    import tempfile
    # ao lado do CFG (ext4 da VM): o TMPDIR pode ser o D: (FAT, sem links)
    t = tempfile.mkdtemp(dir=os.path.dirname(os.path.abspath(cfg)))
    for p in json.load(open(cfg))["packages"]:
        os.symlink(raiz_do(cfg, p), os.path.join(t, p["name"]))
    remendos(t)
    for n in os.listdir(t):
        os.unlink(os.path.join(t, n))  # so os links, nunca o que eles apontam
    os.rmdir(t)


def main():
    if sys.argv[1] == "remenda":
        remenda_no_lugar(sys.argv[2])
        return
    modo, cfg, out = sys.argv[1], sys.argv[2], sys.argv[3]
    sdk = sys.argv[4] if len(sys.argv) > 4 else "/d/FLUTTER"
    base = os.path.realpath(os.path.dirname(os.path.dirname(cfg)))
    pkg = os.path.join(out, "pkg")
    registro_abre(out)
    os.makedirs(pkg, exist_ok=True)
    flutter_root = os.environ.get("FLUTTER_ROOT")
    flutter_root = os.path.realpath(flutter_root) if flutter_root else None
    sdk_pkgs = {}
    if modo == "app" and os.path.exists(os.path.join(sdk, "package_config.json")):
        for p in json.load(open(os.path.join(sdk, "package_config.json")))["packages"]:
            sdk_pkgs[p["name"]] = p
    # PACOTES_SO_LOCAIS=1 (prepara-app.sh --fontes): so o app e os pacotes
    # path: (os que estao na pasta de trabalho, ao lado do app) sao copiados
    # de novo; os do pub ja estao em SAIDA/pkg desde o prepara-app completo.
    so_locais = os.environ.get("PACOTES_SO_LOCAIS") == "1"
    trabalho = os.path.dirname(base) + "/"
    pkgs = []
    plugins = []
    for p in json.load(open(cfg))["packages"]:
        raiz = raiz_do(cfg, p)
        lv = p.get("languageVersion", "3.0")
        local = (raiz + "/").startswith(trabalho)
        if raiz == base:
            if modo == "sdk":
                continue  # o app de exemplo
            copia_pacote(raiz, out, p.get("packageUri", "lib/"))
            pkgs.append({"name": p["name"], "rootUri": "./", "packageUri": "lib/", "languageVersion": lv})
            continue
        do_flutter = flutter_root and (raiz + "/").startswith(flutter_root + "/")
        if modo == "app" and do_flutter and p["name"] in sdk_pkgs:
            # flutter, sky_engine...: os do SDK do SODOS
            pkgs.append({"name": p["name"], "rootUri": "file://%s/%s" % (sdk, sdk_pkgs[p["name"]]["rootUri"]),
                         "packageUri": "lib/", "languageVersion": lv})
        else:
            destino = os.path.join(pkg, p["name"])
            if not so_locais or local or not os.path.isdir(destino):
                copia_pacote(raiz, destino, p.get("packageUri", "lib/"))
            pkgs.append({"name": p["name"], "rootUri": "pkg/" + p["name"], "packageUri": "lib/",
                         "languageVersion": lv})
        cls = plugin_linux(raiz)
        if cls:
            plugins.append((p["name"], cls))
    remendos(pkg)
    registrant(pkg, plugins, modo)
    pkgs.append({"name": "sodos_plugins", "rootUri": "pkg/sodos_plugins", "packageUri": "lib/",
                 "languageVersion": "3.0"})
    json.dump({"configVersion": 2, "packages": pkgs},
              open(os.path.join(out, "package_config.json"), "w"), indent=2)
    print("pacotes:", len(pkgs))
    registro_grava()
    if so_locais:
        print("codigo: %d arquivo(s) gravado(s), %d apagado(s)" % (CONTA["copiados"], CONTA["apagados"]))


main()
