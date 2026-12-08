#!/bin/sh
# g3-mint.sh - continua o build da G3 (LLVM com AMDGPU + Mesa com radeonsi,
# docs/GPU.md) no Linux Mint do proprio PC, com todas as CPUs, em vez da VM
# do SODOS (que tem uma CPU so). Rode como root, de dentro do Mint:
#
#   sudo sh <onde o Mint montou o D:>/SOURCE/SODOS/src13/firefox/sodos/scripts/g3-mint.sh
#
# O build ja comecado na VM usa caminhos absolutos (/d/... e /mnt/linux/...),
# gravados no CMakeCache e no build.ninja. Para o ninja retomar de onde parou,
# este script recria os mesmos caminhos no Mint:
#   /d          -> o FAT32 SODOSHD (o D: do SODOS), por bind
#   /mnt/linux  -> o / do Mint (a mesma particao que a VM monta como /dev/vdb)
# Log: /sodos-build/home/ffsrc/g3-mint.log
set -e
AQUI=$(cd "$(dirname "$0")" && pwd)                 # .../SOURCE/SODOS/src13/firefox/sodos/scripts
RAIZ_D=$(cd "$AQUI/../../../../../.." && pwd)       # raiz do D:
[ "$(id -u)" = 0 ] || { echo "rode com sudo" >&2; exit 1; }
[ -d "$RAIZ_D/SOURCE/SODOS/src13" ] || { echo "nao achei o D: em $RAIZ_D" >&2; exit 1; }
[ -d /sodos-build/home/ffsrc ] || { echo "nao achei /sodos-build/home/ffsrc neste Linux" >&2; exit 1; }

# /d: o D: do SODOS
if [ ! -d /d/SOURCE/SODOS/src13 ]; then
  mkdir -p /d
  mount --bind "$RAIZ_D" /d
fi
# /mnt/linux: o proprio /
if [ ! -d /mnt/linux/sodos-build/home/ffsrc ]; then
  mkdir -p /mnt/linux
  mount --bind / /mnt/linux
fi

export DEBIAN_FRONTEND=noninteractive
for c in g++ make cmake ninja patch pkg-config bison flex m4 python3; do
  command -v "$c" >/dev/null 2>&1 || NEED=1
done
if [ "${NEED:-0}" = 1 ]; then
  apt-get update -qq
  apt-get install -y -qq g++ make flex bison m4 bzip2 xz-utils unzip zip pkg-config file patch \
    cmake ninja-build python3-venv python3-pip
fi

F=/mnt/linux/sodos-build/home/ffsrc
# temporarios do gcc no disco do Linux (na VM eles iam para o D:, em FAT32)
export TMPDIR=/tmp
# o venv do meson foi feito com o python da VM (Debian 12); se o deste Linux
# for outro, refaz (o build-mesa.sh instala meson e mako de novo)
if ! "$F/mesa-venv/bin/meson" --version >/dev/null 2>&1; then
  rm -rf "$F/mesa-venv"
fi

echo "CPUs: $(nproc); log em $F/g3-mint.log"
cd "$F"
HOME=/mnt/linux/sodos-build/home MESA_DRIVER=radeonsi MESA_OUT="$F/mesa-build/mesa_radeonsi.o" \
  sh /d/SOURCE/SODOS/src13/firefox/sodos/scripts/build-mesa.sh > "$F/g3-mint.log" 2>&1 &&
  echo "G3: build terminou (mesa_radeonsi.o)" ||
  { echo "G3: build falhou; fim do log:"; tail -30 "$F/g3-mint.log"; exit 1; }
ls -l "$F/mesa-build/mesa_radeonsi.o"
