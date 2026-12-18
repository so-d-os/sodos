#!/bin/bash
# prepara-app.sh - prepara um app Flutter de verdade (com pacotes do pub) para
# compilar dentro do SODOS com o FLUTC. Roda na VM do WSL; no SODOS o
# "flutter pub get" e o "flutter build" (D:\FLUTTER\FLUTTER.EXE, sdk/flutcli.c)
# o chamam pelo WSL exec.
#
#   prepara-app.sh [--fontes] PROJETO SAIDA [OVERRIDES.yaml|- [HOOK.sh]]
#
# PROJETO e a pasta do app (com pubspec.yaml); as dependencias "path:" dele
# (e as delas) vem junto. Tudo e copiado para uma pasta de trabalho na VM
# ($APPS_WORK/<nome>, sem android/ios/build...), onde roda o "pub get" com o
# Flutter do checkout. O PROJETO nao e alterado.
#
# OVERRIDES vira o pubspec_overrides.yaml do app (dependency_overrides para
# pacotes que nao resolvem com o Flutter 3.47, como o intl). HOOK (ou
# PREP_HOOK=script) roda na pasta de trabalho do app depois da copia
# (remendos do proprio app, como trocar um import de dart:html).
#
# --fontes: so copia de novo o codigo do app e dos pacotes path: (e roda o
# HOOK), sem o "pub get" e sem recopiar os pacotes do pub: o "flutter build"
# depois de mudar o codigo. Precisa de um prepara-app completo antes.
#
# SAIDA (no D:, por exemplo /d/FLUTTER/BUILD/app_clinica) recebe o app (lib/,
# pubspec.yaml, assets), pkg/<pacote> com os remendos do pacotes.py, o
# registrant dos plugins e o package_config.json. No SODOS:
#
#   cd SAIDA
#   D:\FLUTTER\FLUTC.BAT package:<nome>/main.dart APP package_config.json
#   D:\FLUTTER\BIN\FLUTTER.EXE APP
#
# --web: compila para a web com o Flutter oficial (o mesmo 3.47.2, numa copia
# do checkout sem o engine: FLUTTER_WEB, montada pelo "flutter precache
# --web" com as estatisticas desligadas) e grava o site em SAIDA/WEB, para o
# "flutter run -d chrome" do SODOS servir (sdk/webserve.dart). Usa um
# PUB_CACHE proprio, onde os remendos do pacotes.py vao direto nos pacotes, e
# gera a pasta web/ (flutter create) na copia se o app nao tem.
set -e -o pipefail
# com o set -e, um passo que falha sem mensagem deixaria so o "falhou" do
# flutter: diga onde parou
trap 'rc=$?; echo "prepara-app: parou (codigo $rc) na linha $LINENO: $BASH_COMMAND" >&2' ERR
# FLUTTER --verbose (SODOS_VERBOSE=1): cada comando deste script e a saida
# inteira do pub get (sem o tail)
V=${SODOS_VERBOSE:-0}
cauda() { if [ "$V" = 1 ]; then cat; else tail -"$1"; fi; }
if [ "$V" = 1 ]; then PS4='+ prepara-app:$LINENO: '; set -x; fi
FONTES=0
WEB=0
while :; do
  case "$1" in
    --fontes) FONTES=1; shift ;;
    --web) WEB=1; shift ;;
    *) break ;;
  esac
done
D=$(cd "$(dirname "$0")/.." && pwd)
# a VM perde a montagem do disco do Linux, os links e os pacotes a cada boot:
# o ambiente.sh refaz o que da e para aqui, dizendo o que falta, se nao der
bash "$D/scripts/ambiente.sh" --quieto $([ $WEB = 1 ] && echo --web) || exit 1
R=${FLUTTER_SRC:-$HOME/fluttersrc}
DART_SDK=$R/engine/src/flutter/prebuilts/linux-x64/dart-sdk
PUB_CACHE=${PUB_CACHE:-/mnt/linux/sodos-build/pub-cache}
APPS_WORK=${APPS_WORK:-/mnt/linux/sodos-build/apps}
[ -n "$1" ] && [ -f "$1/pubspec.yaml" ] && [ -n "$2" ] || {
  echo "uso: prepara-app.sh [--fontes] PROJETO SAIDA [OVERRIDES.yaml|- [HOOK.sh]]"; exit 1; }
PROJ=$(cd "$1" && pwd)
SAIDA=$2
OVR=${3:--}
HOOK=${4:-$PREP_HOOK}
NOME=$(sed -n 's/^name:[[:space:]]*\([A-Za-z0-9_]*\).*/\1/p' "$PROJ/pubspec.yaml" | head -1)
W=$APPS_WORK/$NOME
FW=${FLUTTER_WEB:-/mnt/linux/sodos-build/flutter-web}
if [ $WEB = 1 ]; then
  W=$APPS_WORK/$NOME-web
  PUB_CACHE=${PUB_CACHE_WEB:-/mnt/linux/sodos-build/pub-cache-web}
fi
A=$W/$(basename "$PROJ")
if [ $FONTES = 1 ] && { [ ! -f "$A/.dart_tool/package_config.json" ] || [ ! -f "$SAIDA/package_config.json" ]; }; then
  # build/run sem pub get antes (ou a copia da VM se perdeu): faz o completo
  echo "prepara-app: $NOME ainda nao tem o pub get nesta VM; fazendo agora"
  FONTES=0
fi

# copia o app e as dependencias path: (cada uma vai para o mesmo lugar
# relativo, para os "../pacote" do pubspec continuarem valendo). Com --fontes,
# a copia de cada pasta e refeita, mas o .dart_tool, o pubspec.lock e o
# pubspec_overrides.yaml do "pub get" ficam.
[ $FONTES = 1 ] || { rm -rf "$W"; mkdir -p "$W"; }
python3 - "$PROJ" "$W" "$WEB" <<'EOF'
import os, shutil, sys, yaml
proj, w, web = sys.argv[1], sys.argv[2], sys.argv[3] == "1"
plataformas = ["android", "ios", "macos", "windows", "linux"] + ([] if web else ["web"])
fora = {"build", ".dart_tool", ".git", ".idea", *plataformas}
fica = (".dart_tool", "pubspec.lock", "pubspec_overrides.yaml")
base = os.path.dirname(proj)
feitos = set()
conta = [0, 0]
# a copia fica igual a pasta do projeto, gravando so o que mudou (tamanho ou
# data): ler e gravar todos os arquivos pelo /d (9p) a cada run era lento
def sincroniza(o, d):
    vistos = set()
    for pasta, subs, arqs in os.walk(o):
        subs[:] = [s for s in subs if s not in fora]
        alvo = os.path.normpath(os.path.join(d, os.path.relpath(pasta, o)))
        os.makedirs(alvo, exist_ok=True)
        vistos.add(alvo)
        for n in arqs:
            if n.endswith(".iml"):
                continue
            x, y = os.path.join(pasta, n), os.path.join(alvo, n)
            vistos.add(y)
            sx = os.stat(x)
            try:
                sy = os.stat(y)
                if sy.st_size == sx.st_size and abs(sy.st_mtime - sx.st_mtime) <= 2:
                    continue
            except FileNotFoundError:
                pass
            shutil.copy2(x, y)
            conta[0] += 1
    topo = os.path.normpath(d)
    for pasta, subs, arqs in os.walk(d, topdown=False):
        pasta = os.path.normpath(pasta)
        if pasta == topo:
            subs = [s for s in subs if s not in fica]
        elif os.path.relpath(pasta, topo).split(os.sep)[0] in fica:
            continue
        for n in arqs:
            y = os.path.join(pasta, n)
            if y not in vistos and not (pasta == topo and n in fica):
                os.remove(y)
                conta[1] += 1
        if pasta not in vistos:
            shutil.rmtree(pasta, ignore_errors=True)
def copia(p):
    p = os.path.realpath(p)
    if p in feitos:
        return
    feitos.add(p)
    rel = os.path.relpath(p, base)
    assert not rel.startswith(".."), "dependencia path fora de %s: %s" % (base, p)
    sincroniza(p, os.path.join(w, rel))
    doc = yaml.safe_load(open(os.path.join(p, "pubspec.yaml"), encoding="utf-8")) or {}
    for sec in ("dependencies", "dependency_overrides"):
        for nome, v in (doc.get(sec) or {}).items():
            if isinstance(v, dict) and isinstance(v.get("path"), str):
                copia(os.path.join(p, v["path"]))
copia(proj)
print("copiado:", " ".join(sorted(os.path.relpath(x, base) for x in feitos)),
      "(%d arquivo(s) novo(s) ou mudado(s), %d apagado(s))" % tuple(conta))
EOF
# pubspec_overrides.yaml da copia: o Dart IGNORA os dependency_overrides do
# pubspec.yaml quando ele existe. Entao junta: os do proprio projeto (pubspec.yaml
# e pubspec_overrides.yaml dele) mandam; o OVERRIDES do SODOS so completa os
# pacotes que o projeto nao fixou (e avisa quando um dele fica de fora).
python3 - "$PROJ" "$OVR" "$A/pubspec_overrides.yaml" <<'EOF'
import os, sys, yaml
proj, ovr, saida = sys.argv[1:4]
def le(p):
    if p == "-" or not os.path.isfile(p):
        return {}
    return (yaml.safe_load(open(p, encoding="utf-8")) or {}).get("dependency_overrides") or {}
sodos = le(ovr)
projeto = dict(le(os.path.join(proj, "pubspec.yaml")))
projeto.update(le(os.path.join(proj, "pubspec_overrides.yaml")))
final = dict(sodos)
final.update(projeto)
usados = sorted(n for n in sodos if n not in projeto)
ignorados = sorted(n for n in sodos if n in projeto and sodos[n] != projeto[n])
if usados:
    print("overrides do SODOS:", " ".join(usados))
if ignorados:
    print("overrides do SODOS trocados pelos do projeto:",
          " ".join("%s (%s -> %s)" % (n, sodos[n], projeto[n]) for n in ignorados))
if final:
    yaml.safe_dump({"dependency_overrides": final}, open(saida, "w", encoding="utf-8"),
                   sort_keys=True, default_flow_style=False)
elif os.path.exists(saida):
    os.remove(saida)
EOF
if [ -n "$HOOK" ]; then
  (cd "$A" && bash "$HOOK") || { rc=$?; trap - ERR; echo "prepara-app: o remendo $HOOK falhou (codigo $rc): confira se ele ainda vale para o codigo atual do app" >&2; exit 1; }
fi

if [ $WEB = 1 ]; then
  [ -x "$FW/bin/flutter" ] || { echo "prepara-app: falta o Flutter da web em $FW (rode flutter/scripts/flutter-web.sh)"; exit 1; }
  export FLUTTER_SUPPRESS_ANALYTICS=true PUB_CACHE
  cd "$A"
  [ -f web/index.html ] || "$FW/bin/flutter" create --platforms=web --project-name "$NOME" --no-pub . | tail -1
  "$FW/bin/flutter" pub get | cauda 2
  python3 "$D/scripts/pacotes.py" remenda .dart_tool/package_config.json
  # --no-pub: o pub get de novo trocaria o package_config (os remendos ficam
  # no cache); sem CDN: o CanvasKit vem do proprio site
  "$FW/bin/flutter" build web --release --no-pub --no-web-resources-cdn --no-wasm-dry-run \
    -t "${WEB_ALVO:-lib/main.dart}" -o "$SAIDA/WEB" 2>&1 | grep -v "Woah\|superuser\|^  /\|📎" | grep -A3 "Error\|error:\|Built\|Compiling"
  du -sh "$SAIDA/WEB"
  echo "prepara-app: site em $SAIDA/WEB"
  exit 0
fi

if [ $FONTES = 0 ]; then
  (cd "$A" && FLUTTER_ROOT=$R PUB_CACHE=$PUB_CACHE "$DART_SDK/bin/dart" pub get $([ "$V" = 1 ] && echo --verbose) | cauda 3)
  rm -rf "$SAIDA"
  mkdir -p "$SAIDA"
fi
PACOTES_SO_LOCAIS=$FONTES FLUTTER_ROOT=$R python3 "$D/scripts/pacotes.py" app "$A/.dart_tool/package_config.json" "$SAIDA"
du -sh "$SAIDA"
echo "prepara-app: no SODOS, na pasta $SAIDA:"
echo "  D:\\FLUTTER\\FLUTC.BAT package:$NOME/main.dart APP package_config.json"
