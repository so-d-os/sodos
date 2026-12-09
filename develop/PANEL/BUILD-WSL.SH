#!/bin/sh
# build-wsl.sh - compila o PANEL.EXE no Linux/WSL, a partir do repositorio.
#
# Uso (no WSL, de qualquer pasta):
#   sh /mnt/d/SOURCE/SODOS/DEVELOP/PANEL/BUILD-WSL.SH
# ou, do Windows, quando o pwsh estiver funcionando:
#   wsl.exe -e bash /mnt/d/SOURCE/SODOS/DEVELOP/PANEL/BUILD-WSL.SH
#
# O PANEL.C inclui o ai_client.c; o -I agent/ da regra do c_compiler/Makefile
# acha o arquivo. Nada precisa ser copiado para compilar no host.

set -e

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)

echo "repositorio: $root"

if ! command -v make >/dev/null 2>&1; then
  echo "falta make" >&2
  exit 1
fi
if ! command -v gcc >/dev/null 2>&1; then
  echo "falta gcc" >&2
  exit 1
fi
if ! command -v nasm >/dev/null 2>&1; then
  echo "aviso: nasm nao esta no PATH; o cc usa o NASM.EXE da pasta kbuild," >&2
  echo "       entao o build pode falhar ao montar o -m64." >&2
fi

cd "$root/src13"
make -C c_compiler out/PANEL.EXE

echo "ok: $root/src13/c_compiler/out/PANEL.EXE"
