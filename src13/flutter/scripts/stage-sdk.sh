#!/bin/bash
# stage-sdk.sh - monta o Flutter do SODOS em flutter/build/sdk/FLUTTER (copie
# para D:\FLUTTER), para compilar e rodar apps dentro do SODOS:
#
#   BIN/GENSNAP.EXE        gen_snapshot do engine compilado para o SODOS
#   BIN/FLUTTER.EXE        runner: o app numa janela do WIN (mouse, teclado)
#   BIN/FLUTMIN.EXE        teste sem janela (primeiro quadro em BMP)
#   BIN/icudtl.dat
#   BIN/snapshots/frontend_server_aot.dart.snapshot   (roda no D:\DART\DARTAOT.EXE)
#   lib/flutter_patched_sdk/platform_strong.dill
#   pkg/<pacote>/lib       flutter, sky_engine e as dependencias do pub
#   package_config.json    caminhos relativos a D:\FLUTTER
#   FLUTC.BAT              (flutter/sdk)
#
# Precisa do build-engine.sh e do D:\DART do port do Dart (DARTAOT.EXE). As
# dependencias do pub saem do package_config do app de exemplo
# (flutter/exemplo, "pub get" feito aqui com o FLUTTER_ROOT do checkout).
# Com "instala", copia tambem para /d/FLUTTER.
set -e
D=$(cd "$(dirname "$0")/.." && pwd)
R=${FLUTTER_SRC:-$HOME/fluttersrc}
OUT=$R/engine/src/out/sodos_release
DART_SDK=$R/engine/src/flutter/prebuilts/linux-x64/dart-sdk
PUB_CACHE=${PUB_CACHE:-/mnt/linux/sodos-build/pub-cache}
export PATH=$HOME/dartsrc/depot_tools:$PATH DEPOT_TOOLS_UPDATE=0

# ferramentas: gen_snapshot do alvo, frontend_server, SDK patched, sky_engine
/usr/bin/ninja -C "$OUT" gen_snapshot frontend_server_aot_product flutter_patched_sdk \
  sky_engine clang_x64/gen_snapshot

# FLUTTER_ROOT para o pub: sky_engine e a versao (o flutter_tools faria isso)
mkdir -p "$R/bin/cache/pkg"
ln -sfn "$OUT/gen/dart-pkg/sky_engine" "$R/bin/cache/pkg/sky_engine"
[ -f "$R/version" ] || echo "$(git -C "$R" describe --tags)" > "$R/version"
if [ ! -f "$R/bin/cache/flutter.version.json" ]; then
  V=$(cat "$R/version"); H=$(git -C "$R" rev-parse HEAD)
  printf '{"frameworkVersion":"%s","channel":"stable","repositoryUrl":"https://github.com/flutter/flutter.git","frameworkRevision":"%s","engineRevision":"%s","dartSdkVersion":"%s","flutterVersion":"%s"}\n' \
    "$V" "$H" "$H" "$("$DART_SDK/bin/dart" --version 2>&1 | awk '{print $4}')" "$V" \
    > "$R/bin/cache/flutter.version.json"
fi

# pub get do exemplo: lista dos pacotes e onde estao
W=$(mktemp -d)
cp -r "$D/exemplo/." "$W/"
(cd "$W" && FLUTTER_ROOT=$R PUB_CACHE=$PUB_CACHE "$DART_SDK/bin/dart" pub get >/dev/null)

O=$D/build/sdk/FLUTTER
rm -rf "$O"
mkdir -p "$O/BIN/snapshots" "$O/lib/flutter_patched_sdk" "$O/pkg"
cp "$OUT/gen_snapshot" "$O/BIN/GENSNAP.EXE"
cp "$OUT/frontend_server_aot_product.dart.snapshot" "$O/BIN/snapshots/frontend_server_aot.dart.snapshot"
cp "$OUT/icudtl.dat" "$O/BIN/"
for x in FLUTTER.EXE FLUTMIN.EXE; do
  [ -f "$D/build/$x" ] && cp "$D/build/$x" "$O/BIN/"
done
cp "$OUT/flutter_patched_sdk/platform_strong.dill" "$O/lib/flutter_patched_sdk/"
cp "$D/sdk/FLUTC.BAT" "$O/"
# o comando flutter (sdk/flutcli.c: pub get pela VM, build e run no SODOS),
# com o prepara-app.sh e o pacotes.py que ele chama pelo WSL exec e os
# remendos por app (apps/<nome>: overrides.yaml, hook.sh)
(cd "$D/../c_compiler" && ./build/cc -o "$O/FLUTTER.EXE" ../flutter/sdk/flutcli.c)
mkdir -p "$O/scripts"
cp "$D/scripts/prepara-app.sh" "$D/scripts/pacotes.py" "$D/scripts/ambiente.sh" "$O/scripts/"
cp -r "$D/apps" "$O/"
# assets (FLUTC): o FLUTASSETS (fonte; o FLUTC compila na primeira vez) e a
# fonte dos icones do Material, a da versao do Flutter
# (bin/internal/material_fonts.version, o "flutter precache" baixaria)
cp "$D/sdk/flutassets.dart" "$O/BIN/"
# o servidor do "flutter run -d chrome" (sdk/websrv.c): EXE do Windows, pelo
# WINE (o listen/accept so existe no WINE.DLL)
sh "$D/../wine/tests/build-pe.sh" "$D/sdk/websrv.c" WEBSRV \
  "kernel32:GetStdHandle,WriteFile,ReadFile,ExitProcess,GetLastError,GetCommandLineA,CreateFileA,GetFileSize,GetFileAttributesA,CloseHandle,CreateThread,HeapAlloc,HeapFree,GetProcessHeap ws2_32:WSAStartup,socket,bind,listen,accept,recv,send,closesocket,WSAGetLastError" >/dev/null
cp "$D/../wine/build/tests/WEBSRV64.EXE" "$O/BIN/WEBSRV.EXE"
cp "$D/sdk/WEBSRV.BAT" "$O/BIN/"
MF=${MATERIAL_FONTS:-/mnt/linux/sodos-build/material_fonts}
mkdir -p "$MF" "$O/fonts"
[ -f "$MF/fonts.zip" ] || wget -q "https://storage.googleapis.com/$(cat "$R/bin/internal/material_fonts.version")" -O "$MF/fonts.zip"
python3 -c "import zipfile,sys;z=zipfile.ZipFile(sys.argv[1]);[open(sys.argv[2]+'/'+n,'wb').write(z.read(n)) for n in ('MaterialIcons-Regular.otf','MaterialIcons_LICENSE.txt')]" "$MF/fonts.zip" "$O/fonts"

# pacotes (pacotes.py): o lib/ de cada um (menos o app de exemplo), os
# remendos, o registrant dos plugins e o package_config relativo ao D:\FLUTTER
FLUTTER_ROOT=$R python3 "$D/scripts/pacotes.py" sdk "$W/.dart_tool/package_config.json" "$O"
rm -rf "$W"
du -sh "$O"
if [ "$1" = instala ]; then
  mkdir -p /d/FLUTTER
  # por cima: D:\FLUTTER\BUILD (os apps do comando flutter) fica
  cp -r "$O/." /d/FLUTTER/
  # "flutter" no prompt de qualquer pasta (a raiz do D: entra na busca)
  cp "$O/FLUTTER.EXE" /d/FLUTTER.EXE
  # o FLUTC e o flutter recompilam do .dart novo
  rm -f /d/FLUTTER/BIN/FLUTASSETS.AOT
  echo "stage-sdk: instalado em D:\\FLUTTER"
fi
