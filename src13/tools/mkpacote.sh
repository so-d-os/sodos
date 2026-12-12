#!/bin/sh
# mkpacote.sh - monta o pacote que o D:\STARTUP.BAT (utils/STARTUP.BAT) baixa
# para um SODOS vazio: o WSL (WSL.EXE + imagem Debian) e o Firefox do port.
# Sao binarios que so saem do Linux (gcc, mmdebstrap, toolchain do Firefox), entao
# o SODOS nao compila: baixa prontos de um servidor (por padrao a release
# "pacote" do GitHub, veja SODOSPAK no STARTUP.BAT).
#
#   sh tools/mkpacote.sh [pasta-de-saida]          (padrao: ~/sodos-pacote)
#   IMAGE=/caminho/com/DEBIAN.000 sh tools/mkpacote.sh
#   FIREFOX_OBJ=~/ffsrc/obj-browser64 sh tools/mkpacote.sh
#   SO=wsl sh tools/mkpacote.sh    (so o WSL; SO=firefox so o Firefox)
#
# Saida (tudo numa pasta plana, nomes de asset do GitHub):
#   PAKWSL.BAT  WSL.EXE  VMLINUZ  INITRD.IMG  DEBIAN.000 ...  (partes de 64 MB)
#   PAKFF.BAT   FIREFOX.000 ...  (tar da arvore de D:\APPS\FIREFOX, partes de
#               64 MB; o UNTAR.EXE do SODOS extrai)
# So o que o SODOS nao compila: o resto (WGET, UNTAR, GIT, o atalho
# FFLAUNCH...) o STARTUP.BAT compila do clone do repositorio.
# Os PAK*.BAT sao gerados aqui com a lista exata das partes: o BAT do SODOS
# nao tem FOR, entao o STARTUP.BAT baixa o PAK e faz CALL dele.
#
# Partes de 64 MB: o WGET guarda o arquivo inteiro na memoria antes de gravar
# (o FS do SODOS grava arquivos inteiros). O WSL.EXE aceita partes de qualquer
# multiplo de 2 MB, ate 64 partes.
#
# Publicar (com o gh instalado e logado; confira antes o que vai):
#   gh release create pacote ~/sodos-pacote/* -R so-d-os/sodos \
#     --title "Pacote do STARTUP.BAT" --notes "WSL e Firefox para o SODOS"
#   gh release upload pacote ~/sodos-pacote/* -R so-d-os/sodos --clobber
set -e
S=$(cd "$(dirname "$0")/.." && pwd)   # src13
OUT=${1:-$HOME/sodos-pacote}
SO=${SO:-wsl firefox}
PART=64M
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)

crlf() { sed 's/$/\r/'; }   # BAT do SODOS com fim de linha do DOS

# ---------------------------------------------------------------- WSL
pak_wsl() {
  EXE=$S/wsl/build/WSL.EXE
  IMG=${IMAGE:-$S/wsl/build/image}
  [ -f "$EXE" ] || { echo "WSL: falta $EXE (sh wsl/scripts/build-wsl.sh)"; return 1; }
  [ -f "$IMG/VMLINUZ" ] && [ -f "$IMG/INITRD.IMG" ] ||
    { echo "WSL: falta VMLINUZ/INITRD.IMG em $IMG (sh wsl/scripts/build-image.sh ou IMAGE=...)"; return 1; }
  rm -f "$OUT"/DEBIAN.[0-9][0-9][0-9]
  if [ -f "$IMG/DEBIAN.000" ]; then
    echo "WSL: juntando $IMG/DEBIAN.0* e cortando em $PART"
    cat "$IMG"/DEBIAN.[0-9][0-9][0-9] | split -b $PART -d -a 3 - "$OUT/DEBIAN." || return 1
  elif [ -f "$IMG/DEBIAN.IMG" ]; then
    echo "WSL: cortando $IMG/DEBIAN.IMG em $PART"
    split -b $PART -d -a 3 "$IMG/DEBIAN.IMG" "$OUT/DEBIAN." || return 1
  else
    echo "WSL: falta DEBIAN.000 ou DEBIAN.IMG em $IMG"; return 1
  fi
  n=$(ls "$OUT"/DEBIAN.[0-9][0-9][0-9] | wc -l)
  [ "$n" -le 64 ] || { echo "WSL: $n partes (o WSL.EXE le ate 64); use PART maior"; return 1; }
  cp "$EXE" "$OUT/WSL.EXE" || return 1
  cp "$IMG/VMLINUZ" "$OUT/VMLINUZ" || return 1
  cp "$IMG/INITRD.IMG" "$OUT/INITRD.IMG" || return 1
  {
    echo "@ECHO OFF"
    echo "REM PAKWSL.BAT - gerado por src13/tools/mkpacote.sh em $(date +%Y-%m-%d)."
    echo "REM Chamado pelo STARTUP.BAT (CALL); baixa o WSL de %SODOSPAK%."
    echo "REM Parte que ja existe e pulada (o k_fsave grava o arquivo inteiro"
    echo "REM ou nada): rodar de novo continua de onde parou."
    echo "MD D:\\WSL"
    echo "D:\\WGET.EXE %SODOSPAK%/WSL.EXE D:\\WSL.EXE"
    echo "IF ERRORLEVEL 1 GOTO ERRO"
    for f in VMLINUZ INITRD.IMG; do
      echo "IF NOT EXIST D:\\WSL\\$f D:\\WGET.EXE %SODOSPAK%/$f D:\\WSL\\$f"
      echo "IF NOT EXIST D:\\WSL\\$f GOTO ERRO"
    done
    for p in "$OUT"/DEBIAN.[0-9][0-9][0-9]; do
      b=$(basename "$p")
      echo "IF NOT EXIST D:\\WSL\\$b ECHO WSL: $b ($(( $(stat -c %s "$p") >> 20 )) MB)"
      echo "IF NOT EXIST D:\\WSL\\$b D:\\WGET.EXE %SODOSPAK%/$b D:\\WSL\\$b"
      echo "IF NOT EXIST D:\\WSL\\$b D:\\WGET.EXE %SODOSPAK%/$b D:\\WSL\\$b"   # 2a tentativa
      echo "IF NOT EXIST D:\\WSL\\$b GOTO ERRO"
    done
    echo "ECHO $n > D:\\WSL\\PACOTE.OK"
    echo "ECHO WSL: pronto ($n partes da imagem em D:\\WSL)"
    echo "GOTO FIM"
    echo ":ERRO"
    echo "ECHO WSL: o download parou. Rode o STARTUP de novo: continua de onde parou."
    echo "EXIT 1"
    echo ":FIM"
  } | crlf > "$OUT/PAKWSL.BAT"
  [ "$(wc -l < "$OUT/PAKWSL.BAT")" -le 250 ] || { echo "PAKWSL.BAT passa de 250 linhas (o BAT.EXE antigo le 256): use PART maior"; return 1; }
  echo "WSL: $n partes + WSL.EXE, VMLINUZ, INITRD.IMG, PAKWSL.BAT"
}

# ---------------------------------------------------------------- Firefox
pak_firefox() {
  O=${FIREFOX_OBJ:-$HOME/ffsrc/obj-browser64}
  BIN=$O/dist/bin
  EXE=${FIREFOX_EXE:-$BIN/FIREFOX.EXE}
  [ -f "$EXE" ] || { echo "Firefox: falta $EXE (firefox/sodos/scripts/link-firefox64.sh)"; return 1; }
  T=$(mktemp -d /tmp/sodos-pakff-XXXXXX)
  # mesma arvore do copy-firefox-disk.sh (make disk-files): links seguidos
  (cd "$BIN" && tar -ch --exclude='*.elf' --exclude=FIREFOX.EXE --exclude=nsinstall \
     --exclude=pingsender --exclude='gmp-*' . 2>/dev/null) | tar -x -C "$T"
  cp -L "$EXE" "$T/FIREFOX.EXE" || return 1
  mkdir -p "$T/browser/defaults/preferences"
  cp "$S/firefox/sodos/prefs/sodos.js" "$T/browser/defaults/preferences/sodos.js" || return 1
  nf=$(find "$T" -type f | wc -l)
  rm -f "$OUT"/FIREFOX.[0-9][0-9][0-9]
  (cd "$T" && tar --format=gnu -c .) | split -b $PART -d -a 3 - "$OUT/FIREFOX." || return 1
  rm -rf "$T"
  n=$(ls "$OUT"/FIREFOX.[0-9][0-9][0-9] | wc -l)
  [ "$n" -le 64 ] || { echo "Firefox: $n partes (o UNTAR le ate 64)"; return 1; }
  {
    echo "@ECHO OFF"
    echo "REM PAKFF.BAT - gerado por src13/tools/mkpacote.sh em $(date +%Y-%m-%d)."
    echo "REM Chamado pelo STARTUP.BAT (CALL); baixa o Firefox de %SODOSPAK%,"
    echo "REM $nf arquivos em $n partes de tar, e extrai com o UNTAR.EXE."
    echo "IF NOT EXIST D:\\UNTAR.EXE GOTO SEMUNTAR"
    echo "MD D:\\TEMP"
    echo "MD D:\\TEMP\\FIREFOX"
    for p in "$OUT"/FIREFOX.[0-9][0-9][0-9]; do
      b=$(basename "$p")
      echo "IF NOT EXIST D:\\TEMP\\FIREFOX\\$b ECHO Firefox: $b ($(( $(stat -c %s "$p") >> 20 )) MB)"
      echo "IF NOT EXIST D:\\TEMP\\FIREFOX\\$b D:\\WGET.EXE %SODOSPAK%/$b D:\\TEMP\\FIREFOX\\$b"
      echo "IF NOT EXIST D:\\TEMP\\FIREFOX\\$b D:\\WGET.EXE %SODOSPAK%/$b D:\\TEMP\\FIREFOX\\$b"   # 2a tentativa
      echo "IF NOT EXIST D:\\TEMP\\FIREFOX\\$b GOTO ERRO"
    done
    echo "MD D:\\APPS"
    echo "D:\\UNTAR.EXE D:\\APPS\\FIREFOX D:\\TEMP\\FIREFOX\\FIREFOX.000"
    echo "IF ERRORLEVEL 1 GOTO ERRO"
    echo "DEL D:\\TEMP\\FIREFOX\\FIREFOX.*"
    echo "ECHO $nf > D:\\APPS\\FIREFOX\\PACOTE.OK"
    echo "ECHO Firefox: pronto em D:\\APPS\\FIREFOX ($nf arquivos)"
    echo "GOTO FIM"
    echo ":SEMUNTAR"
    echo "ECHO Firefox: falta D:\\UNTAR.EXE (o STARTUP compila)"
    echo "EXIT 1"
    echo "GOTO FIM"
    echo ":ERRO"
    echo "ECHO Firefox: parou. Rode o STARTUP de novo: as partes baixadas ficam em D:\\TEMP\\FIREFOX."
    echo "EXIT 1"
    echo ":FIM"
  } | crlf > "$OUT/PAKFF.BAT"
  [ "$(wc -l < "$OUT/PAKFF.BAT")" -le 250 ] || { echo "PAKFF.BAT passa de 250 linhas (o BAT.EXE antigo le 256): use PART maior"; return 1; }
  echo "Firefox: $nf arquivos em $n partes + PAKFF.BAT"
}

for c in $SO; do
  case $c in
    wsl) pak_wsl || echo "WSL: fora do pacote" ;;
    firefox) pak_firefox || echo "Firefox: fora do pacote" ;;
    *) echo "SO=$c? use wsl e/ou firefox" ;;
  esac
done
echo
ls -l "$OUT"
echo
echo "Pacote em $OUT. Publique (veja o comeco deste script) e, no SODOS: STARTUP"
