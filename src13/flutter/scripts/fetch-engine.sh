#!/bin/bash
# fetch-engine.sh - baixa o Flutter (repositorio unico: framework + engine/) na
# versao do host e sincroniza as dependencias do engine (Skia, Dart, ICU...).
#
#   sh flutter/scripts/fetch-engine.sh [versao]      # padrao 3.47.2
#
# O checkout e a propria pasta $FLUTTER_SRC (padrao ~/fluttersrc): o
# engine/scripts/standard.gclient tem "name": ".", e os hooks esperam
# engine/src na raiz do gclient. O Dart que o engine traz
# (engine/src/flutter/third_party/dart) e o 3.13.2 do port do Dart (dart/).
set -e
VER=${1:-3.47.2}
R=${FLUTTER_SRC:-$HOME/fluttersrc}
DT=$HOME/dartsrc/depot_tools
[ -d "$DT" ] || git clone --depth 1 https://chromium.googlesource.com/chromium/tools/depot_tools.git "$DT"
export PATH=$DT:$PATH DEPOT_TOOLS_UPDATE=0 GCLIENT_SUPPRESS_GIT_VERSION_WARNING=1
if [ ! -d "$R/.git" ]; then
  mkdir -p "$(dirname "$R")"
  git clone --depth 1 --branch "$VER" https://github.com/flutter/flutter.git "$R"
fi
cd "$R"
cp engine/scripts/standard.gclient .gclient
gclient sync --no-history -D -j 8
echo "FETCH_OK $(git describe --tags --always)"
du -sh "$R"
