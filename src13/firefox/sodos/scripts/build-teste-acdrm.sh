#!/bin/sh
# build-teste-acdrm.sh - GPUACDRM.EXE: a camada ac_linux_drm_sodos.c (G2e) com
# o gerenciador de VA da libdrm, sem o resto do Mesa (etapa G2f, docs/GPU.md).
# Usa as fontes do Mesa e da libdrm que o build-mesa.sh baixa em ~/ffsrc.
#
#   sh build-teste-acdrm.sh [saida]      (padrao: /d/GPUACDRM.EXE)
set -e
S=$(cd "$(dirname "$0")/../.." && pwd)        # src13/firefox
F=${FFSRC:-$HOME/ffsrc}
M=$F/mesa-src/mesa-25.0.7
D=$F/mesa-src/libdrm-2.4.124
OUT=${1:-/d/GPUACDRM.EXE}
OV=$S/sodos/mesa/include
[ -d "$M" ] && [ -d "$D" ] || { echo "faltam as fontes em $F/mesa-src (rode o build-mesa.sh)" >&2; exit 1; }
sh "$S/toolchain/bin/x86_64-sodos-gcc64" -std=gnu11 -O2 -Wall -Wno-unused-parameter \
  -isystem "$OV" -include "$OV/sodos_mesa_compat.h" \
  -DHAVE_LIBDRM_ATOMIC_PRIMITIVES=1 -I"$M/include" -I"$M/src/amd/common" -I"$M/src" -I"$D" -I"$D/amdgpu" -I"$D/include/drm" \
  -o "$OUT" "$S/sodos/mesa/teste_ac_drm.c" "$S/sodos/mesa/ac_linux_drm_sodos.c" "$D/amdgpu/amdgpu_vamgr.c"
ls -l "$OUT"
