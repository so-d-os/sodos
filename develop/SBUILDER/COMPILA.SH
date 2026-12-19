# COMPILA.SH - compila os componentes pedidos pelo SBUILDER, na VM do WSL.
# O SBUILDER.EXE chama (F2):
#   WSL exec sh /d/SOURCE/SODOS/develop/SBUILDER/COMPILA.SH KERNEL WINE APPS
# O script volta na hora e segue ao fundo, um componente depois do outro, na
# arvore de verdade (/d/SOURCE/SODOS/src13). O estado do pedido vai para
# Z:\SBUILD.JOB (o SBUILDER mostra na linha "Pedido") e a saida do make para
# /tmp/sbuild.log, copiada no fim para D:\TEMP\SBUILD.LOG.
#
#   KERNEL  make kernel_multiboot.elf. Sobe a versao: kernel/BUILD passa a ser
#           o maior entre ele e o build do D:\BOOT\KERNEL.ELF, e o make soma 1.
#   WINE    make -C wine build/WINE.DLL
#   APPS    make -C c_compiler all (LIBC, drivers e programas do SODOS)
#   WIN     o visual sem o nucleo: os programas do WIN (GUI.DLL, IMG.DLL,
#           EXPLORER, TASKMGR, NOTEPAD, TEMAS, WINMENU, WINTAB...; lista em
#           WIN.LST) e o "make install-gerados" (os .ICN dos temas e as
#           miniaturas). O nucleo do WIN (video/visual.c) esta no KERNEL.
#   PAK     o pacote de boot: make sodos.pak (compila o FAT32.DLL e o
#           DISKSYNC.EXE se mudaram e junta com o tools/mkpak; a lista e o
#           PAK_FILES do src13/Makefile). O kernel poe esses arquivos no Z:
#           a cada boot (kernel/bootpak.c).
# So compila: nao instala nada no BOOT nem em D:\SODOS.
S=/d/SOURCE/SODOS/src13
JOB=/z/SBUILD.JOB
[ -d /z ] || JOB=/d/TEMP/SBUILD.JOB
LOG=/tmp/sbuild.log

if [ "$1" != --roda ]; then
  [ $# -gt 0 ] || { echo "uso: COMPILA.SH KERNEL|WINE|APPS|WIN|PAK ..."; exit 1; }
  setsid sh "$0" --roda "$@" </dev/null >/dev/null 2>&1 &
  echo "compilacao pedida: $*"
  exit 0
fi
shift

exec 9>/tmp/sbuild.lock
flock -n 9 || exit 0     # ja ha um pedido rodando

# o gcc nao pode gravar temporario em D:\WINE\TEMP pelo 9p (prende a CPU0)
export TMPDIR=/tmp TMP=/tmp TEMP=/tmp
LISTA="$*"
N=$#
INICIO=$(date +%s)
RES=""
: > "$LOG"

grava() {   # estado atual indice
  printf 'SBJOB 1\r\nestado=%s\r\nlista=%s\r\natual=%s\r\ni=%s\r\nn=%s\r\ninicio=%s\r\nfim=%s\r\nres=%s\r\nFIM\r\n' \
    "$1" "$LISTA" "$2" "$3" "$N" "$INICIO" "$(date +%s)" "$RES" > "$JOB"
}

build_de() {   # numero de build dentro de um arquivo (ELF ou version.h)
  strings "$1" 2>/dev/null | sed -n 's/.*SODOS 1\.0 build \([0-9][0-9]*\).*/\1/p' | head -1
}

i=0
for c in "$@"; do
  i=$((i + 1))
  grava rodando "$c" "$i"
  echo "===== $c ($(date '+%H:%M:%S')) =====" >> "$LOG"
  extra=""
  case "$c" in
    KERNEL)
      # versao: nunca abaixo do kernel instalado no BOOT
      b=$(tr -d ' \r\n' < "$S/kernel/BUILD" 2>/dev/null); case "$b" in '' | *[!0-9]*) b=0 ;; esac
      k=$(build_de /d/BOOT/KERNEL.ELF); case "$k" in '' | *[!0-9]*) k=0 ;; esac
      if [ "$k" -gt "$b" ]; then
        echo "kernel/BUILD $b -> $k (o do BOOT); o make soma 1" >> "$LOG"
        printf '%s\n' "$k" > "$S/kernel/BUILD"
      fi
      make -C "$S" kernel_multiboot.elf >> "$LOG" 2>&1
      rc=$?
      extra=":$(build_de "$S/kernel/version.h")"
      ;;
    WINE)
      make -C "$S/wine" build/WINE.DLL >> "$LOG" 2>&1
      rc=$?
      ;;
    APPS)
      make -C "$S/c_compiler" all >> "$LOG" 2>&1
      rc=$?
      ;;
    WIN)
      alvos=$(sed -e 's/#.*//' -e 's/\r//' "$(dirname "$0")/WIN.LST" | awk 'NF { print "out/" $1 }' | tr '\n' ' ')
      echo "make -C c_compiler $alvos" >> "$LOG"
      make -C "$S/c_compiler" $alvos >> "$LOG" 2>&1
      rc=$?
      if [ $rc = 0 ]; then
        echo "make install-gerados (.ICN dos temas, miniaturas)" >> "$LOG"
        make -C "$S" install-gerados >> "$LOG" 2>&1
        rc=$?
      fi
      ;;
    PAK)
      make -C "$S" sodos.pak >> "$LOG" 2>&1
      rc=$?
      # um pak sem o cabecalho nao serve para o boot
      if [ $rc = 0 ] && [ "$(head -c 8 "$S/sodos.pak" 2>/dev/null)" != SODOSPAK ]; then
        echo "sodos.pak sem o cabecalho SODOSPAK" >> "$LOG"
        rc=98
      fi
      ;;
    *)
      echo "componente desconhecido: $c" >> "$LOG"
      rc=99
      ;;
  esac
  echo "===== $c terminou com codigo $rc =====" >> "$LOG"
  RES="$RES$c:$rc$extra "
done
grava fim "" "$N"
cp "$LOG" /d/TEMP/SBUILD.LOG 2>/dev/null
