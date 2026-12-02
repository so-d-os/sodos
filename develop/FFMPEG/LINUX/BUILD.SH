#!/bin/sh
# BUILD.SH - ffmpeg e ffprobe estaticos para o Linux do WSL do SODOS, com
# x264 (H.264) e AAC: e o ffmpeg que os programas do SODOS chamam pela VM
# (o RECVID para virar MP4, o PLAY para decodificar).
#
# Uso, no Linux do WSL (ou no Bash do Claude):
#   sh /d/develop/ffmpeg/linux/BUILD.SH            # o conjunto do SODOS
#   FF_COMPLETO=1 sh /d/develop/ffmpeg/linux/BUILD.SH   # tudo do ffmpeg
#
# Precisa: gcc, make, nasm, curl, xz, bzip2 (apt-get install -y gcc make
# nasm curl xz-utils bzip2 libc6-dev). Leva ~15 min numa CPU (o conjunto
# do SODOS); o completo, mais de uma hora.
#
# Saida: develop/FFMPEG/LINUX/BIN/ffmpeg e ffprobe (x86_64, estaticos).
# Fontes e build ficam em $FF_TMP (padrao /root/ffbuild), fora do D: (o
# disco do SODOS na VM e lento e FAT: sem bit de execucao).
#
# Licenca: com x264 o binario e GPL (--enable-gpl).
set -e
# O TMPDIR herdado do SODOS fica no D: (FAT, sem bit de execucao): o
# configure nao consegue rodar os testes dele la.
export TMPDIR=/tmp
FFVER=${FFVER:-9.1}
AQUI=$(cd "$(dirname "$0")" && pwd)
T=${FF_TMP:-/root/ffbuild}
P=$T/prefix
J=$(nproc)
mkdir -p "$T" "$P" "$AQUI/BIN"
cd "$T"

# --- x264 (biblioteca estatica) ---
if [ ! -f "$P/lib/libx264.a" ]; then
  [ -f x264.tar.bz2 ] || curl -sSL -o x264.tar.bz2 \
    https://code.videolan.org/videolan/x264/-/archive/stable/x264-stable.tar.bz2
  rm -rf x264 && mkdir x264 && tar xjf x264.tar.bz2 -C x264 --strip-components=1
  cd x264
  ./configure --prefix="$P" --enable-static --enable-pic --disable-cli \
    --disable-opencl --disable-lavf --disable-swscale --disable-ffms --disable-gpac
  make -j"$J" && make install
  cd "$T"
  rm -rf x264
fi

# --- ffmpeg ---
[ -f ffmpeg-$FFVER.tar.xz ] || curl -sSL -o ffmpeg-$FFVER.tar.xz \
  https://ffmpeg.org/releases/ffmpeg-$FFVER.tar.xz
rm -rf ffmpeg && mkdir ffmpeg && tar xJf ffmpeg-$FFVER.tar.xz -C ffmpeg --strip-components=1
cd ffmpeg

if [ -n "$FF_COMPLETO" ]; then
  SEL=""
else
  # O que os programas do SODOS usam hoje. Para mais formatos, acrescente
  # aqui (e anote no LEIA.TXT) ou use FF_COMPLETO=1.
  SEL="--disable-everything
    --enable-protocol=file,pipe
    --enable-demuxer=avi,mov,matroska,mjpeg,image2,wav,mp3,aac,h264
    --enable-muxer=mp4,mov,matroska,avi,mjpeg,image2,wav,null,h264
    --enable-decoder=mjpeg,h264,vp9,pcm_s16le,pcm_u8,aac,mp3,mp3float,png,rawvideo
    --enable-encoder=libx264,aac,mjpeg,pcm_s16le,png,rawvideo,wrapped_avframe
    --enable-parser=h264,vp9,aac,mjpeg,mpegaudio
    --enable-bsf=vp9_superframe_split,h264_mp4toannexb,aac_adtstoasc
    --enable-filter=buffer,buffersink,abuffer,abuffersink,format,aformat,null,anull,scale,fps,aresample,crop,pad,setpts,asetpts,trim,atrim,concat
    --enable-swscale --enable-swresample"
fi

PKG_CONFIG_PATH="$P/lib/pkgconfig" ./configure \
  --prefix="$P" --enable-gpl --enable-libx264 \
  --enable-static --disable-shared --extra-ldflags="-static -L$P/lib" \
  --extra-cflags="-I$P/include" --pkg-config-flags=--static \
  --disable-doc --disable-ffplay --disable-debug --disable-autodetect \
  --disable-network --disable-iconv --disable-zlib $SEL
make -j"$J" ffmpeg ffprobe
strip ffmpeg ffprobe
cp ffmpeg ffprobe "$AQUI/BIN/"
cd "$T"
rm -rf ffmpeg
echo "pronto: $AQUI/BIN/ffmpeg e ffprobe"
"$AQUI/BIN/ffmpeg" -hide_banner -version | head -1
