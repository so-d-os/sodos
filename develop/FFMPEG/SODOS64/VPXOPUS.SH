#!/bin/sh
# VPXOPUS.SH - libvpx (VP8/VP9) e libopus para programas nativos do SODOS 64
# bits, para o OUT/ ao lado do FFmpeg (o BUILD.SH daqui nao tem codificadores).
#
# Nao compila nada: o port do Firefox ja compila as duas com o mesmo
# x86_64-sodos-gcc64 (media/libvpx e media/libopus). Aqui os .o viram .a e os
# .h publicos sao copiados. Quem usa: o RECVID (MKV com VP9 e Opus).
#
# Uso, no Linux do WSL, com o ext4 do port montado (somente leitura serve):
#   mkdir -p /mnt/linux; mount -o ro,noload /dev/vdb /mnt/linux
#   sh /d/SOURCE/SODOS/develop/FFMPEG/SODOS64/VPXOPUS.SH
set -e
export TMPDIR=/tmp
AQUI=$(cd "$(dirname "$0")" && pwd)
FFSRC=${FFSRC:-/mnt/linux/sodos-build/home/ffsrc}
OBJ=$FFSRC/obj-browser64/media
SRC=$(ls -d "$FFSRC"/firefox-*esr | head -1)/media
[ -f "$OBJ/libvpx/vp9_encoder.o" ] || { echo "falta $OBJ/libvpx (monte o ext4 do port)"; exit 1; }
T=/tmp/vpxopus
rm -rf $T && mkdir -p $T "$AQUI/OUT/lib" "$AQUI/OUT/include/vpx" "$AQUI/OUT/include/opus"
ar rcs $T/libvpx.a $(find "$OBJ/libvpx" -name '*.o')
ar rcs $T/libopus.a $(find "$OBJ/libopus" -name '*.o')
cp $T/*.a "$AQUI/OUT/lib/"
cp "$SRC"/libvpx/libvpx/vpx/*.h "$AQUI/OUT/include/vpx/"
cp "$SRC"/libopus/include/*.h "$AQUI/OUT/include/opus/"
ls -la "$AQUI/OUT/lib"
