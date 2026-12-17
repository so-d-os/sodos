#!/bin/bash
# flutter-web.sh - monta, na VM, o Flutter oficial que compila apps para a web
# (prepara-app.sh --web, o "flutter build web" e "run -d chrome" do SODOS).
#
# E o mesmo Flutter 3.47.2 do checkout do engine (~/fluttersrc), num
# "git worktree" separado (FLUTTER_WEB, padrao /mnt/linux/sodos-build/
# flutter-web) com sparse-checkout sem o engine/ (so as fontes do engine que o
# build web copia): o checkout do engine e os remendos dele ficam como estao.
# O flutter_tools baixa o SDK do Dart e o SDK web oficiais (o engine.version
# da tag) no bin/cache dele. As estatisticas do flutter_tools ficam
# desligadas antes de qualquer outro comando.
set -e -o pipefail
R=${FLUTTER_SRC:-$HOME/fluttersrc}
FW=${FLUTTER_WEB:-/mnt/linux/sodos-build/flutter-web}
TAG=$(git -C "$R" describe --tags --exact-match 2>/dev/null || echo 3.47.2)
export FLUTTER_SUPPRESS_ANALYTICS=true
if [ ! -d "$FW" ]; then
  git -C "$R" worktree add --no-checkout --detach "$FW" "$TAG"
  git -C "$FW" sparse-checkout set --no-cone '/*' '!/engine/' '/engine/src/flutter/txt/third_party/fonts/'
  # o hook do gclient pede o vpython3 e falha; o checkout fica feito
  git -C "$FW" checkout --quiet "$TAG" || true
fi
"$FW/bin/flutter" --disable-analytics
"$FW/bin/flutter" config --no-cli-animations --no-enable-android --no-enable-ios --no-enable-linux-desktop
"$FW/bin/flutter" precache --web --no-android --no-ios --no-linux
"$FW/bin/flutter" --version
