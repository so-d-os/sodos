#!/bin/sh
# BUILD.SH - compila o MPLAY.EXE (player de video do SODOS, 64 bits).
#
# O .EXE e de 64 bits de proposito: o carregador abre o programa acima de
# 4 GB e o main.c define __so_malloc_high_min, que manda o heap para a RAM
# acima de 4 GB (cota do SET HIMEM) em vez da arena baixa (~1,5 GB, dividida
# com o WIN e o WINE). Junto com a leitura do arquivo em pedacos (demux.c,
# k_fread), e o que deixa tocar video de centenas de MB.
#
# Uso, no Linux do WSL:
#   sh /d/SOURCE/SODOS/VLC/BUILD.SH
# Precisa das bibliotecas do FFmpeg para o SODOS 64 bits:
#   sh /d/SOURCE/SODOS/develop/FFMPEG/SODOS64/BUILD.SH   (uma vez)
# Saida: VLC/MPLAY.EXE (copie para /d/ ou rode de onde esta).
#
# Se o kernel que vai rodar o player for mais velho que o KERNEL.IMP do
# c_compiler, aponte SODOS_KERNEL_IMP para a lista dele (src13/firefox/
# toolchain/sodos-gcc.py explica).
set -e
export TMPDIR=/tmp
AQUI=$(cd "$(dirname "$0")" && pwd)
FF=$AQUI/../develop/FFMPEG/SODOS64/OUT
export PATH="$AQUI/../src13/firefox/toolchain/bin:$PATH"
[ -f "$FF/lib/libavformat.a" ] || { echo "falta o FFmpeg: rode develop/FFMPEG/SODOS64/BUILD.SH"; exit 1; }
# compila em /tmp (o D: e lento) e copia o .EXE pronto
B=/tmp/mplay-build
rm -rf "$B" && mkdir -p "$B"
cp "$AQUI"/src/*.c "$AQUI"/src/*.h "$B/"
cd "$B"
x86_64-sodos-gcc64 -O2 -Wall -Wno-unused-result -I "$FF/include" -o MPLAY.EXE \
  main.c demux.c audio.c video.c ui.c \
  "$FF/lib/libavformat.a" "$FF/lib/libavcodec.a" "$FF/lib/libswscale.a" \
  "$FF/lib/libswresample.a" "$FF/lib/libavutil.a"
cp MPLAY.EXE "$AQUI/MPLAY.EXE"
ls -la "$AQUI/MPLAY.EXE"
