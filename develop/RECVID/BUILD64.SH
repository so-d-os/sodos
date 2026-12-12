#!/bin/sh
# BUILD64.SH - compila o RECVID.EXE de 64 bits: o que grava em MKV leve (VP9 +
# Opus). O BUILD.BAT e o MAKEFILE, com o cc do SODOS, fazem o de 32 bits, que
# so grava AVI.
#
# Uso, no Linux do WSL:
#   sh /d/SOURCE/SODOS/develop/RECVID/BUILD64.SH [SAIDA.EXE]
# Precisa, uma vez, de develop/FFMPEG/SODOS64/BUILD.SH e VPXOPUS.SH.
# Sem SAIDA, grava RECVID.EXE aqui. O src13/c_compiler/Makefile chama este
# script para o out/RECVID.EXE (o do icone) quando as bibliotecas existem.
set -e
export TMPDIR=/tmp
AQUI=$(cd "$(dirname "$0")" && pwd)
FF=$AQUI/../FFMPEG/SODOS64/OUT
SAIDA=${1:-$AQUI/RECVID.EXE}
case $SAIDA in /*) ;; *) SAIDA=$PWD/$SAIDA ;; esac
[ -f "$FF/lib/libvpx.a" ] || { echo "falta o libvpx: rode develop/FFMPEG/SODOS64/VPXOPUS.SH"; exit 1; }
[ -f "$FF/lib/libavcodec.a" ] || { echo "falta o FFmpeg: rode develop/FFMPEG/SODOS64/BUILD.SH"; exit 1; }
# em /tmp, com nomes minusculos: para o gcc, .C e C++
B=/tmp/recvid-build
rm -rf "$B" && mkdir -p "$B"
for f in MAIN CONTROLE GRAVA RECTELA RECWEBCM RECAUDIO RECVIDEO RECMKV RECVP9 JPEG FAIXAS RELOGIO; do
  cp "$AQUI/$f.C" "$B/$(echo $f | tr A-Z a-z).c"
done
cp "$AQUI/RECVID.H" "$B/"
cd "$B"
sh "$AQUI/../../src13/firefox/toolchain/bin/x86_64-sodos-gcc64" -O2 -Wall -Wno-unused-result \
  -DRECVID_MKV -I "$FF/include" -o RECVID.EXE *.c \
  "$FF/lib/libvpx.a" "$FF/lib/libopus.a" "$FF/lib/libavcodec.a" "$FF/lib/libavutil.a"
cp RECVID.EXE "$SAIDA"
ls -la "$SAIDA"
