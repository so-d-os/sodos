#!/bin/sh
# BUILD.SH - bibliotecas do FFmpeg para programas nativos do SODOS 64 bits
# (SOX2/LP64, x86_64-sodos-gcc64 do port do Firefox): libavformat,
# libavcodec, libswscale, libswresample e libavutil, estaticas.
#
# Quem usa: o player de video (VLC/ na raiz do repositorio) e, depois,
# qualquer programa que precise abrir, decodificar ou converter midia.
#
# Uso, no Linux do WSL:
#   sh /d/SOURCE/SODOS/develop/FFMPEG/SODOS64/BUILD.SH
# Saida: develop/FFMPEG/SODOS64/OUT/{include,lib} (fora do git: e gerado).
# Fontes e build em $FF_TMP (padrao /root/ffbuild64), fora do D:.
#
# O conjunto de formatos esta em SEL abaixo: os containers e codecs comuns
# (MP4/MKV/AVI/TS/WebM/OGG/FLV/MP3/...; H.264, HEVC, VP8/9, MPEG-1/2/4,
# MJPEG, WMV, Theora; AAC, MP3, AC3, Opus, Vorbis, FLAC, PCM...). Sem rede
# (protocolo file apenas) e sem codificadores.
#
# Diferencas para o FFmpeg normal: --target-os=none (o SODOS nao e Linux
# para o configure) e o erf() do proprio FFmpeg (a libc do SODOS declara mas
# nao tem), como no src13/firefox/sodos/scripts/build-ffmpeg.sh.
set -e
export TMPDIR=/tmp
FFVER=${FFVER:-9.1}
AQUI=$(cd "$(dirname "$0")" && pwd)
SRC13=$(cd "$AQUI/../../../src13" && pwd)
export PATH="$SRC13/firefox/toolchain/bin:$PATH"
T=${FF_TMP:-/root/ffbuild64}
OUT=$AQUI/OUT
mkdir -p "$T"
cd "$T"

[ -f ffmpeg-$FFVER.tar.xz ] || { [ -f /root/ffbuild/ffmpeg-$FFVER.tar.xz ] && cp /root/ffbuild/ffmpeg-$FFVER.tar.xz . ; } || true
[ -f ffmpeg-$FFVER.tar.xz ] || curl -sSL -o ffmpeg-$FFVER.tar.xz https://ffmpeg.org/releases/ffmpeg-$FFVER.tar.xz
if [ ! -f src/configure ]; then
  rm -rf src && mkdir src && tar xJf ffmpeg-$FFVER.tar.xz -C src --strip-components=1
  # So nas versoes que ainda tem o libm.h (a do Firefox); a 9.1 nao tem.
  if [ -f src/libavutil/libm.h ]; then
    sed -i 's/^static inline double erf(double z)/#define erf ff_sodos_erf\nstatic inline double erf(double z)/' \
      src/libavutil/libm.h
  fi
fi

SEL="--disable-everything
  --enable-protocol=file
  --enable-demuxer=mov,matroska,avi,mpegts,mpegps,flv,ogg,wav,mp3,aac,flac,asf,h264,hevc,m4v,mjpeg,mpegvideo,webm_dash_manifest,ac3,eac3
  --enable-decoder=h264,hevc,vp8,vp9,mpeg1video,mpeg2video,mpeg4,msmpeg4v1,msmpeg4v2,msmpeg4v3,h263,mjpeg,theora,wmv1,wmv2,wmv3,vc1,flv,rawvideo,png
  --enable-decoder=aac,aac_latm,mp3,mp3float,mp2,mp2float,ac3,eac3,opus,vorbis,flac,alac,wmav1,wmav2,dca,pcm_s16le,pcm_s16be,pcm_s24le,pcm_u8,pcm_f32le,pcm_alaw,pcm_mulaw
  --enable-parser=h264,hevc,vp8,vp9,mpegvideo,mpeg4video,mjpeg,aac,aac_latm,mpegaudio,ac3,opus,vorbis,flac,vc1,dca
  --enable-bsf=vp9_superframe_split,h264_mp4toannexb,hevc_mp4toannexb
  --enable-swscale --enable-swresample"

mkdir -p build && cd build
if [ ! -f ffbuild/config.mak ] || [ "$0" -nt ffbuild/config.mak ]; then
  ../src/configure --enable-cross-compile --target-os=none --arch=x86_64 \
    --cc=x86_64-sodos-gcc64 --ar=ar --ranlib=ranlib --nm=nm --strip=strip \
    --x86asmexe=nasm --extra-cflags="-O2" --prefix="$OUT" \
    --disable-programs --disable-doc --disable-avdevice --disable-avfilter \
    --disable-network --disable-autodetect --disable-iconv --disable-hwaccels \
    --disable-debug --enable-pic --enable-pthreads --enable-static --disable-shared \
    $SEL
fi
make -j"$(nproc)" >make.log 2>&1 || { tail -30 make.log; exit 1; }
make install >/dev/null
ls -la "$OUT/lib"
