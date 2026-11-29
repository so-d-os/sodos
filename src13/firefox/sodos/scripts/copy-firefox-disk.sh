#!/bin/sh
# copy-firefox-disk.sh <disco> - copia o FIREFOX.EXE e dependencias para D:\APPS\FIREFOX.
#
# Chamado por "make disk-files". Sem build do browser, avisa e nao falha.
#
# Vai a arvore solta de dist/bin (chrome, modules, res, ...), com nomes longos:
# o build nao empacota o omni.ja. Os links simbolicos de dist/bin sao seguidos.
DISK=$(realpath "$1")  # o script muda de diretorio
S=$(cd "$(dirname "$0")/../.." && pwd)
O=${FIREFOX_OBJ:-$HOME/ffsrc/obj-browser64}
BIN=$O/dist/bin
EXE=${FIREFOX_EXE:-$BIN/FIREFOX.EXE}  # FIREFOX_EXE: outro link (ex.: o de um worktree)

if [ ! -f "$EXE" ]; then
  echo "Firefox: $EXE nao existe; rode sodos/scripts/link-firefox64.sh. Pulando."
  exit 0
fi

need=$(( $(stat -L -c %s "$EXE") + 64 * 1024 * 1024 ))
have=$(stat -L -c %s "$DISK")
# Pasta = FAT32 montada (make send, tools/dirfs): o espaco e o da particao.
[ -d "$DISK" ] && have=$(( $(df -k --output=avail "$DISK" | tail -1) * 1024 + $(stat -L -c %s "$EXE") ))
if [ "$have" -lt "$need" ]; then
  echo "Firefox: $DISK ($((have / 1048576)) MB) nao comporta o FIREFOX.EXE; rode make grow-disk. Pulando."
  exit 0
fi

mkdir_d() {
  mdir -i "$DISK@@512" "::/$1" >/dev/null 2>&1 || mmd -i "$DISK@@512" "::/$1" || exit 1
}

mkdir_d APPS
mkdir_d APPS/FIREFOX
mcopy -o -i "$DISK@@512" "$EXE" ::/APPS/FIREFOX/FIREFOX.EXE || exit 1

# mcopy nao segue links: monta uma copia de verdade e manda a arvore inteira.
T=$(mktemp -d /tmp/sodos-ffdisk-XXXXXX)
trap 'rm -rf "$T"' EXIT
(cd "$BIN" && tar -ch --exclude='*.elf' --exclude=FIREFOX.EXE --exclude=nsinstall \
   --exclude=pingsender --exclude='gmp-*' . 2>/dev/null) | tar -x -C "$T"
n=$(find "$T" -type f | wc -l)
if [ "$n" -gt 0 ]; then
  (cd "$T" && mcopy -s -o -Q -i "$DISK@@512" * ::/APPS/FIREFOX/) || exit 1
fi
# As prefs do port vao em browser/defaults/preferences: essa pasta e lida
# DEPOIS de defaults/pref, entao sobrepoe o firefox.js do upstream (que fixa
# browser.startup.homepage=about:home, por exemplo). Os arquivos entram em
# ordem alfabetica: "sodos.js" vem depois de "firefox.js".
mkdir_d APPS/FIREFOX/BROWSER/DEFAULTS
mkdir_d APPS/FIREFOX/BROWSER/DEFAULTS/PREFERENCES
mcopy -o -i "$DISK@@512" "$S/sodos/prefs/sodos.js" \
  ::/APPS/FIREFOX/BROWSER/DEFAULTS/PREFERENCES/SODOS.JS || exit 1
echo "Firefox: FIREFOX.EXE e $n arquivos de recursos em D:\\APPS\\FIREFOX."
echo "Firefox: preferencias padrao em D:\\APPS\\FIREFOX\\browser\\defaults\\preferences\\sodos.js."
[ "$n" -lt 5000 ] && echo "Firefox: poucos recursos; rode build-browser64.sh build misc e depois build libs."
exit 0
