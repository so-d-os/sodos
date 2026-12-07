#!/bin/sh
# build-teste-radeonsi.sh - GPURSI.EXE: o radeonsi do Mesa criando um contexto
# GL na RX 570 pelo EGL surfaceless (etapa G3, docs/GPU.md).
#
# Precisa do Mesa com o radeonsi num objeto separado do Firefox:
#   MESA_DRIVER=radeonsi MESA_OUT=~/ffsrc/mesa-build/mesa_sodos_radeonsi.o sh build-mesa.sh
# (o MESA_OUT diferente deixa o mesa_sodos.o do llvmpipe para o FIREFOX.EXE)
#
#   sh build-teste-radeonsi.sh [saida]      (padrao: /d/GPURSI.EXE)
set -e
S=$(cd "$(dirname "$0")/../.." && pwd)        # src13/firefox
F=${FFSRC:-$HOME/ffsrc}
M=$F/mesa-src/mesa-25.0.7
MESA=${MESA_RSI:-$F/mesa-build/mesa_sodos_radeonsi.o}
# amdgpu_vamgr.c (gerenciador de VA que o ac_linux_drm_sodos.c usa) fica na
# libdrm_amdgpu, fora do objeto do Mesa
DRMA=$F/mesa-build/sysroot/lib/libdrm_amdgpu.a
OUT=${1:-/d/GPURSI.EXE}
T=${TMPDIR:-/tmp}/gpursi.$$
[ -f "$MESA" ] || { echo "falta $MESA (veja o cabecalho deste script)" >&2; exit 1; }
[ -f "$DRMA" ] || { echo "falta $DRMA (build-mesa.sh com MESA_DRIVER=radeonsi)" >&2; exit 1; }
mkdir -p "$T"
trap 'rm -rf "$T"' EXIT
sh "$S/toolchain/bin/x86_64-sodos-gcc64" -std=gnu11 -O2 -Wall -Wno-unused-parameter -I"$M/include" \
  -c "$S/sodos/mesa/teste_radeonsi.c" -o "$T/teste_radeonsi.o"
# g++: o Mesa traz o LLVM (C++), que pede a libc++ do port
sh "$S/toolchain/bin/x86_64-sodos-g++64" -o "$OUT" "$T/teste_radeonsi.o" "$MESA" "$DRMA"
ls -l "$OUT"
