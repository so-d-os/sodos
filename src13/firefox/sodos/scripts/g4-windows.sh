#!/bin/sh
# g4-windows.sh - rodada da etapa G4 (docs/GPU.md) na WSL do Windows, onde
# ficam o LLVM com AMDGPU e o build do Firefox:
#
#   1. patch 0021 (WebRender pela placa) na arvore do Firefox, se faltar;
#   2. Mesa com radeonsi + llvmpipe no mesa_sodos.o (o do FIREFOX.EXE); o
#      llvmpipe sozinho de antes fica em mesa_sodos.llvmpipe.o;
#   3. Firefox: export e compile (o moz.build mudou: o backend se regenera e o
#      RenderCompositorSodos.o entra no libxul_so.list);
#   4. link e copia do FIREFOX.EXE para o SODOS (o anterior vira FIREFOX.G3).
#
#   sh src13/firefox/sodos/scripts/g4-windows.sh
#
# Variaveis: SODOS_DISCO (o SODOSHD no Windows; padrao /mnt/e), FFSRC,
# FIREFOX_DIR, FIREFOX_OBJ (os mesmos do build-browser64.sh). Tudo vai tambem
# para $SODOS_DISCO/TEMP/G4.LOG, que o SODOS le depois.
set -e
S=$(cd "$(dirname "$0")/../.." && pwd)        # src13/firefox
F=${FFSRC:-$HOME/ffsrc}
SRC=${FIREFOX_DIR:-$F/firefox-153.6.0esr}
O=${FIREFOX_OBJ:-$F/obj-browser64}
DISCO=${SODOS_DISCO:-/mnt/e}
P21=$S/patches/0021-firefox-sodos-webrender-placa.patch
M=$F/mesa-build/mesa_sodos.o
LOG=$DISCO/TEMP/G4.LOG

[ -d "$DISCO/FIREFOX" ] || { echo "nao achei $DISCO/FIREFOX (SODOS_DISCO=?)" >&2; exit 1; }
mkdir -p "$DISCO/TEMP"
# Daqui em diante a saida vai para a tela e para o G4.LOG.
if [ -z "$G4_NO_LOG" ]; then
  G4_NO_LOG=1 sh "$0" "$@" 2>&1 | tee "$LOG"
  exit "$(tail -1 "$LOG" | sed -n 's/^== saida \([0-9]*\)$/\1/p' | grep . || echo 1)"
fi
trap 'echo "== saida $?"' EXIT
etapa() { echo "== $(date +%H:%M:%S) $*"; }
etapa "G4 em $S (git $(git -C "$S" log -1 --format=%h 2>/dev/null))"

etapa "1. patch 0021"
# A arvore guarda uma copia do 0021 que esta aplicado nela. Se o do repositorio
# mudou, o antigo sai (patch -R) e o novo entra. Arvore sem a copia mas com o
# 0021: e o da primeira rodada (commit 555b98e), que sai do git.
A21=$SRC/.sodos-0021.aplicado
if [ -f "$A21" ] && cmp -s "$A21" "$P21"; then
  echo "ja aplicado (o mesmo do repositorio)"
else
  if grep -q RenderCompositorSodos "$SRC/gfx/webrender_bindings/RenderCompositor.cpp"; then
    VELHO=$A21
    if [ ! -f "$VELHO" ]; then
      VELHO=$(mktemp)
      git -C "$S" cat-file -p 555b98e:src13/firefox/patches/0021-firefox-sodos-webrender-placa.patch > "$VELHO"
    fi
    echo "tirando o 0021 antigo"
    if command -v patch >/dev/null 2>&1; then
      patch -d "$SRC" -p1 -R --batch < "$VELHO"
    else
      (cd "$SRC" && git apply -R "$VELHO")
    fi
  fi
  echo "aplicando o 0021"
  if command -v patch >/dev/null 2>&1; then
    patch -d "$SRC" -p1 --batch < "$P21"
  else
    (cd "$SRC" && git apply "$P21")
  fi
  cp "$P21" "$A21"
fi

etapa "1b. port 64 (build/libcxx64: o dup de pipe da G3 e o resto do sodos/port)"
# O FIREFOX.EXE liga os objetos do port que estiverem em build/libcxx64; sem
# refazer, fica o port de antes (sem o dup do fd do render node, o radeonsi
# nao cria a tela e o Gecko cai no llvmpipe).
make -C "$S" libcxx64

etapa "2. Mesa com radeonsi + llvmpipe"
if [ -f "$M" ] && [ ! -f "$F/mesa-build/mesa_sodos.llvmpipe.o" ]; then
  cp -p "$M" "$F/mesa-build/mesa_sodos.llvmpipe.o"
fi
MESA_DRIVER=radeonsi,llvmpipe sh "$S/sodos/scripts/build-mesa.sh"
nm -u "$M" | grep -q ' k_gpu$' || { echo "o $M saiu sem o radeonsi" >&2; exit 1; }

etapa "3. Firefox: export e compile"
sh "$S/sodos/scripts/build-browser64.sh" build pre-export export
# O compile termina com erro nos links das .so e do "firefox" (o check_binary
# nao le o readelf delas; o SODOS liga tudo no FIREFOX.EXE): so para se houver
# erro de compilacao de verdade.
if ! sh "$S/sodos/scripts/build-browser64.sh" build compile; then
  if grep -qE ' error: |fatal error' "$O/build.log"; then
    echo "erro de compilacao: veja $O/build.log" >&2
    exit 1
  fi
  echo "compile: so os links das .so falharam (esperado no SODOS)"
fi
grep -q 'RenderCompositorSodos\.o' "$O/toolkit/library/build/libxul_so.list" || {
  echo "o libxul_so.list nao tem o RenderCompositorSodos.o: rode" >&2
  echo "  sh $S/sodos/scripts/build-browser64.sh configure" >&2
  echo "e este script de novo" >&2
  exit 1
}

etapa "4. link e copia"
sh "$S/sodos/scripts/link-firefox64.sh"
[ -f "$DISCO/FIREFOX/FIREFOX.G3" ] || cp -p "$DISCO/FIREFOX/FIREFOX.EXE" "$DISCO/FIREFOX/FIREFOX.G3"
cp "$O/dist/bin/FIREFOX.EXE" "$DISCO/FIREFOX/FIREFOX.EXE"
[ -f "$O/dist/bin/FIREFOX.EXE.elf" ] && cp "$O/dist/bin/FIREFOX.EXE.elf" "$DISCO/FIREFOX/FIREFOX.EXE.elf"
(cd "$DISCO/FIREFOX" && sha256sum FIREFOX.EXE && ls -la FIREFOX.EXE FIREFOX.G3)
etapa "pronto"
