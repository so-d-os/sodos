#!/bin/bash
# ambiente.sh - confere (e conserta o que da) o lado da VM do WSL que o
# "flutter" do SODOS usa: o disco do Linux montado em /mnt/linux, os links do
# /root, o PyYAML, o Dart do checkout do Flutter e o pub-cache.
#
#   ambiente.sh [--quieto] [--web]
#
# A raiz da VM nao guarda nada entre um boot e outro: uma VM nova vem sem o
# /mnt/linux montado, sem os links e sem os pacotes do apt. Este script
# refaz isso. O prepara-app.sh o chama no comeco (--quieto: so mostra o que
# consertou ou o que falta); o "FLUTTER doctor" chama sem --quieto.
#
# Saida 0 = tudo pronto; 1 = falta algo que precisa do usuario (a linha
# "FALTA" diz o que fazer).
QUIETO=0
WEB=0
for a in "$@"; do
  case "$a" in
    --quieto) QUIETO=1 ;;
    --web) WEB=1 ;;
  esac
done
DISCO=${FLUTTER_DISCO:-/dev/vdb}
M=/mnt/linux
B=$M/sodos-build
R=${FLUTTER_SRC:-$HOME/fluttersrc}
FW=${FLUTTER_WEB:-$B/flutter-web}
FALTA=0
ok() { [ $QUIETO = 1 ] || echo "  ok         $*"; }
fez() { echo "  consertado $*"; }
falta() { echo "  FALTA      $*"; FALTA=1; }

# 1. o disco do Linux (o ext4 com o checkout do Flutter, o pub-cache e as
# copias dos apps). Sem ele montado, o prepara-app gravaria na raiz da VM.
if mountpoint -q $M; then
  ok "disco do Linux em $M"
elif [ ! -b "$DISCO" ]; then
  falta "a VM nao tem o disco do Linux ($DISCO): suba o WSL com o NVMe do ext4 (D:\\WSL.EXE restart)"
else
  # sobra de uma tentativa com o disco desmontado (o prepara-app cria as
  # pastas de trabalho): so pastas vazias, para o mount nao esconder nada
  [ -d $B ] && ! mountpoint -q $M && find $B -depth -type d -empty -delete 2>/dev/null
  mkdir -p $M
  e2fsck -f -p "$DISCO" >/tmp/ambiente-fsck.log 2>&1
  rc=$?
  if [ $rc -ge 4 ]; then
    falta "o e2fsck achou erros que nao corrigiu sozinho em $DISCO (log em /tmp/ambiente-fsck.log): rode e2fsck -f $DISCO na VM"
  elif mount "$DISCO" $M 2>/tmp/ambiente-mount.log; then
    fez "disco do Linux montado em $M$([ $rc -ge 1 ] && echo ' (o e2fsck corrigiu o ext4)')"
  else
    falta "nao montou $DISCO em $M: $(cat /tmp/ambiente-mount.log)"
  fi
fi

if mountpoint -q $M; then
  # 2. /dev/shm e o swap (o pub e o build do engine usam; sem eles, so avisa)
  if ! mountpoint -q /dev/shm; then
    mkdir -p /dev/shm && mount -t tmpfs -o mode=1777 shm /dev/shm && fez "/dev/shm (tmpfs)"
  fi
  if [ -f $B/swapfile ] && ! grep -q "$B/swapfile" /proc/swaps; then
    swapon $B/swapfile 2>/dev/null && fez "swap em $B/swapfile"
  fi

  # 3. links do /root para o checkout (o prepara-app usa $HOME/fluttersrc)
  for n in fluttersrc dartsrc; do
    if [ -d $B/$n ]; then
      if [ "$(readlink /root/$n)" = "$B/$n" ]; then ok "/root/$n"
      else ln -sfn $B/$n /root/$n && fez "link /root/$n -> $B/$n"; fi
    fi
  done
  [ -d $B/home/ffsrc ] && [ "$(readlink /root/ffsrc)" != "$B/home/ffsrc" ] && ln -sfn $B/home/ffsrc /root/ffsrc

  # 4. o Dart do checkout (faz o pub get)
  if [ -x "$R/engine/src/flutter/prebuilts/linux-x64/dart-sdk/bin/dart" ]; then
    ok "Dart do Flutter em $R"
  else
    falta "o Dart do checkout do Flutter ($R/engine/src/flutter/prebuilts/linux-x64/dart-sdk): rode src13/flutter/scripts/fetch-engine.sh na VM"
  fi
  mkdir -p "${PUB_CACHE:-$B/pub-cache}" "${APPS_WORK:-$B/apps}"

  # 5. o Flutter oficial da web (so para build web / run -d chrome)
  if [ $WEB = 1 ]; then
    if [ -x "$FW/bin/flutter" ]; then ok "Flutter da web em $FW"
    else falta "o Flutter da web em $FW: rode src13/flutter/scripts/flutter-web.sh na VM"; fi
  elif [ $QUIETO = 0 ]; then
    if [ -x "$FW/bin/flutter" ]; then ok "Flutter da web em $FW (build web, run -d chrome)"
    else echo "  aviso      sem o Flutter da web em $FW: build web e run -d chrome nao funcionam (src13/flutter/scripts/flutter-web.sh)"; fi
  fi
fi

# 6. pacotes do Debian que os scripts usam (a VM nova vem sem eles). O cache
# do apt fica no disco do Linux, para nao baixar de novo a cada boot.
PRECISA=""
python3 -c 'import yaml' 2>/dev/null || PRECISA="$PRECISA python3-yaml"
command -v curl >/dev/null || PRECISA="$PRECISA curl"
if [ -n "$PRECISA" ]; then
  CACHE=""
  mountpoint -q $M && { mkdir -p $B/aptcache/partial; CACHE="-o Dir::Cache::archives=$B/aptcache"; }
  if apt-get $CACHE install -y -q $PRECISA >/tmp/ambiente-apt.log 2>&1 ||
     { apt-get update -q >>/tmp/ambiente-apt.log 2>&1 && apt-get $CACHE install -y -q $PRECISA >>/tmp/ambiente-apt.log 2>&1; }; then
    fez "instalado$PRECISA (apt)"
  else
    falta "nao instalou$PRECISA pelo apt (sem rede na VM? log em /tmp/ambiente-apt.log): na VM, apt-get update && apt-get install$PRECISA"
  fi
else
  ok "python3 com PyYAML"
fi

# 7. rede (o pub get baixa do pub.dev): so avisa
if [ $QUIETO = 0 ]; then
  if curl -sfI -m 8 https://pub.dev >/dev/null 2>&1; then ok "rede ate o pub.dev"
  else echo "  aviso      a VM nao alcancou o https://pub.dev: o pub get so vai funcionar com o que ja esta no pub-cache"; fi
fi

if [ $FALTA = 1 ]; then
  echo "ambiente: a VM nao esta pronta para o flutter (veja as linhas FALTA)"
  exit 1
fi
[ $QUIETO = 1 ] || echo "ambiente: a VM esta pronta"
exit 0
