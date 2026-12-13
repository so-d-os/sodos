#!/bin/sh
# build-bash.sh - o bash do Claude Code como programa do Windows: o
# busybox-w32 (ash e uns 150 comandos: ls, grep, sed, awk, find, tar, wget...)
# num EXE so, que o WINE.DLL roda como qualquer outro. Vai para
# D:\WINE\BIN\BASH.EXE (install/componentes/claude.lst; a release
# "distribution" do tools/mkpacote.sh para o STARTUP.BAT).
#
# Com ele a ferramenta Bash do Claude Code roda no proprio SODOS, sem a VM do
# WSL: ve o D:\ direto (D:\X, D:/X ou /d/X), roda os EXEs do SODOS e nao
# depende do SET WSL=1 nem da imagem do Debian. O que so existe no Linux (gcc,
# make) segue pela VM: D:/WSL.EXE exec "comando".
#
#   sh wine/scripts/build-bash.sh        -> wine/build/bash/BASH.EXE
#   BBW_REF=<commit>                     outra versao do busybox-w32
#   BBW_SRC=/pasta                       fontes ja baixados (nao clona)
#
# Precisa do git e do MinGW-w64 (apt-get install mingw-w64). O commit fica
# fixo: foi o testado no QEMU (wine/tests/bashpar.c e os scripts de shell do
# wine/docs/09-bash.md). O busybox e GPLv2: os fontes sao os desse commit de
# https://github.com/rmyorston/busybox-w32, sem mudancas.
set -e
S=$(cd "$(dirname "$0")/.." && pwd)   # src13/wine
OUT=$S/build/bash
REF=${BBW_REF:-ce2786d80bd5bf6eae0ad724c6a314fa8d8ca391}
SRC=${BBW_SRC:-$OUT/busybox-w32}
command -v x86_64-w64-mingw32-gcc >/dev/null ||
  { echo "build-bash: falta o MinGW-w64 (apt-get install mingw-w64)"; exit 1; }
mkdir -p "$OUT"
if [ -z "$BBW_SRC" ]; then
  if [ ! -d "$SRC/.git" ]; then
    rm -rf "$SRC"
    git init -q "$SRC"
    git -C "$SRC" remote add origin https://github.com/rmyorston/busybox-w32
  fi
  git -C "$SRC" fetch -q --depth 1 origin "$REF"
  git -C "$SRC" checkout -q FETCH_HEAD
fi
# mingw64_defconfig: x64 com o msvcrt.dll (o WINE.DLL tem o msvcrt e o ucrt)
make -C "$SRC" mingw64_defconfig >/dev/null
make -C "$SRC" CROSS_COMPILE=x86_64-w64-mingw32- -j"$(nproc)" >"$OUT/build.log" 2>&1 ||
  { tail -20 "$OUT/build.log"; echo "build-bash: o make falhou ($OUT/build.log)"; exit 1; }
cp "$SRC/busybox.exe" "$OUT/BASH.EXE"
ls -l "$OUT/BASH.EXE"
