#!/bin/sh
# AVI2MP4.SH - converte um video do SODOS (o AVI MJPEG + PCM do RECVID, ou
# qualquer outro que o ffmpeg leia) em MP4 H.264 + AAC, que toca em todo
# lugar (celular, navegador, WhatsApp, YouTube).
#
# Uso, no Linux do WSL:
#   sh /d/develop/ffmpeg/linux/AVI2MP4.SH /d/TEMP/RC123456.AVI [saida.mp4] [crf]
# Sem saida: o mesmo nome com .MP4. crf: 18 (otimo) .. 28 (pequeno), padrao 23.
#
# O ffmpeg vem de BIN/ (BUILD.SH). Como o D: e FAT (sem bit de execucao), ele
# e copiado para /tmp a cada boot da VM.
set -e
AQUI=$(cd "$(dirname "$0")" && pwd)
ENT=$1
[ -n "$ENT" ] || { echo "uso: AVI2MP4.SH ENTRADA.AVI [SAIDA.MP4] [crf]"; exit 2; }
SAI=${2:-${ENT%.*}.MP4}
CRF=${3:-23}
FF=/tmp/sodos-ffmpeg
if [ ! -x $FF ] || [ "$AQUI/BIN/ffmpeg" -nt $FF ]; then
  [ -f "$AQUI/BIN/ffmpeg" ] || { echo "falta $AQUI/BIN/ffmpeg: rode BUILD.SH"; exit 1; }
  cp "$AQUI/BIN/ffmpeg" $FF && chmod +x $FF
fi
# yuv420p e largura/altura pares: o H.264 que os players aceitam.
# +faststart: o indice vai para o comeco (o video comeca a tocar antes de baixar).
# O MP4 e gerado em /tmp e so depois copiado: o +faststart reescreve o arquivo
# no lugar, e direto no D: (o disco do SODOS na VM) o MP4 saia corrompido
# ("Invalid NAL unit size" ao tocar; medido em 02/12/26).
TMP=/tmp/avi2mp4.$$.mp4
trap 'rm -f $TMP' EXIT
$FF -hide_banner -loglevel warning -stats -y -i "$ENT" \
  -c:v libx264 -preset veryfast -crf "$CRF" -pix_fmt yuv420p \
  -vf "scale=trunc(iw/2)*2:trunc(ih/2)*2" \
  -c:a aac -b:a 128k -movflags +faststart -f mp4 $TMP
cp $TMP "$SAI"
cmp -s $TMP "$SAI" || { echo "a copia para $SAI saiu diferente"; exit 1; }
echo "pronto: $SAI"
