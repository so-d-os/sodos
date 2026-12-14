#!/bin/sh
# Cresce o FAT32 do D: do SODOS (SODOSHD) ate o fim da particao 3 do WD.
# Rodar no Linux Mint do SSD SPCC, como root:
#     sudo sh /sodos-build/fatgrow/FAZER.sh
# Antes de gravar: confere disco, particao e FAT32, roda fsck.fat -n e guarda
# os primeiros 32 GB da particao (o FAT32 de hoje inteiro) em D-antes.img.
# Para desfazer: veja o fim deste arquivo.
set -e
AQUI=$(dirname "$(readlink -f "$0")")
INICIO=2318876672       # setor de inicio da particao 3 (GPTLS/SPART)
SETORES=976564224       # tamanho dela
echo "==== $(date)"

[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }

# Grava o que esta pendente e joga fora o cache do dispositivo, para cada
# leitura ver o disco de verdade.
limpa_cache() {
  sync
  blockdev --flushbufs $P 2>/dev/null || true
  echo 3 > /proc/sys/vm/drop_caches
}

if [ -n "$P_TESTE" ]; then
  P=$P_TESTE            # so para testar o roteiro numa imagem (loop)
else
  # 1. o WD (pelo modelo, nao pelo nome nvme0/nvme1)
  DISCO=
  for b in /sys/block/nvme*n1; do
    m=$(cat $b/device/model 2>/dev/null | tr -s ' ')
    case "$m" in *WD_BLACK*SN850X*) DISCO=$(basename $b) ;; esac
  done
  [ -n "$DISCO" ] || { echo "nao achei o WD_BLACK SN850X"; exit 1; }
  P=/dev/${DISCO}p3
  echo "disco do SODOS: /dev/$DISCO, particao $P"

  # 2. a particao certa: inicio e tamanho
  s=$(cat /sys/block/$DISCO/${DISCO}p3/start)
  n=$(blockdev --getsz $P)
  echo "inicio $s (esperado $INICIO), tamanho $n (esperado $SETORES)"
  [ "$s" = "$INICIO" ] && [ "$n" = "$SETORES" ] || { echo "particao diferente do esperado: parei"; exit 1; }
fi
blkid $P || true

# 3. desmontada
if findmnt -S $P >/dev/null 2>&1; then
  echo "desmontando $P"
  umount $P
fi

# 4. o que o FAT32 diz hoje
limpa_cache
"$AQUI/fatgrow" $P
echo "---- fsck.fat -n (so le)"
fsck.fat -n $P || true
echo "----"
printf "O fsck acima tem erro grave (cadeias cruzadas, pastas estragadas)? Se tiver, responda n. Continuar [s/n]? "
read r
[ "$r" = s ] || exit 1

# 5. copia de seguranca dos 32 GB atuais
IMG=$AQUI/D-antes.img
livre=$(df -B1M --output=avail "$AQUI" | tail -1)
[ "$livre" -gt 40000 ] || { echo "menos de 40 GB livres em $AQUI"; exit 1; }
if [ ! -f "$IMG" ]; then
  echo "copiando os primeiros 32 GB de $P para $IMG"
  dd if=$P of="$IMG.tmp" bs=1M count=32800 conv=fsync status=progress
  mv "$IMG.tmp" "$IMG"
fi
echo "conferindo a copia"
cmp -n $((32800 * 1048576)) $P "$IMG" && echo "copia identica"

# 6. crescer
printf "Digite GRAVAR para crescer o FAT32 de %s: " $P
read r
[ "$r" = GRAVAR ] || { echo "nada gravado"; exit 1; }
limpa_cache
"$AQUI/fatgrow" $P GRAVAR
sync
# a libparted pode gravar por fora do cache (O_DIRECT): sem isto o fsck abaixo
# leria o FAT32 antigo que o cmp deixou no cache
limpa_cache

# 7. conferir
echo "---- fsck.fat -n depois"
fsck.fat -n $P || true
mkdir -p /mnt/sodosd
mount -t vfat -o ro $P /mnt/sodosd
df -h /mnt/sodosd
ls /mnt/sodosd | head -40
umount /mnt/sodosd
echo "PRONTO. Pode voltar ao SODOS. A copia fica em $IMG (32 GB): apague quando o D: estiver bom."

# PARA DESFAZER (so se o SODOS nao montar o D: depois):
#   sudo dd if=/sodos-build/fatgrow/D-antes.img of=/dev/<disco do WD>p3 bs=1M conv=fsync status=progress
# Isso volta o FAT32 de 32 GB exatamente como estava.
