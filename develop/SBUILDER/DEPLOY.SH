# DEPLOY.SH - instala o que foi compilado, com backup do que estava la.
# O SBUILDER.EXE chama (F3); roda na VM do WSL e volta na hora (segue ao fundo):
#   sh DEPLOY.SH --ve  ID                 so confere: o que precisa atualizar
#   sh DEPLOY.SH --faz ID KERNEL WINE APPS   faz o backup e troca os arquivos
# O resultado vai para Z:\SBUILD.DEP (o SBUILDER le) e o que foi feito, arquivo
# por arquivo, para D:\TEMP\SBDEPLOY.LOG.
#
#   KERNEL  src13/kernel_multiboot.elf  -> D:\BOOT\KERNEL.ELF (vale no reboot).
#           O anterior fica tambem em D:\BOOT\KERNEL<build>.ELF.
#   WINE    src13/wine/build/WINE.DLL   -> D:\SODOS\DRV\WINE.DLL
#           (vale para programas abertos depois de "troca wine", ou no reboot)
#   APPS    src13/c_compiler/out: cada EXE/DLL/OBJ/IMP que JA esta instalado em
#           D:\, D:\SODOS, D:\SODOS\BIN ou D:\WINE\BIN, e out/DRV/*.DLL em
#           D:\SODOS\DRV. So atualiza: nao instala programa novo.
#
# "Precisa atualizar" = o compilado e diferente do instalado E mais novo que
# ele. Se o instalado e mais novo (feito por outro caminho), nao troca.
# Backup: D:\BACKUP\SBUILD\AAAAMMDD-HHMMSS\<mesma pasta>, com um LEIA.TXT e um
# RESTAURA.BAT que desfaz. Cada copia e conferida com cmp; se a troca falha, o
# arquivo do backup volta.
#
# Teste sem tocar no sistema: SB_RAIZ=/tmp/raiz SB_DEP=/tmp/x.dep sh DEPLOY.SH ...
RAIZ=${SB_RAIZ:-/d}
FONTE=/d/SOURCE/SODOS/src13
DEP=${SB_DEP:-/z/SBUILD.DEP}
LOG=/tmp/sbdeploy.log
BS='\'

if [ "$1" != --roda ]; then
  case "$1" in --ve | --faz) ;; *) echo "uso: DEPLOY.SH --ve ID | --faz ID KERNEL|WINE|APPS ..."; exit 1 ;; esac
  if [ -n "$SB_FRENTE" ]; then exec sh "$0" --roda "$@"; fi
  setsid sh "$0" --roda "$@" </dev/null >/dev/null 2>&1 &
  echo "deploy: $*"
  exit 0
fi
shift
MODO=$1
ID=$2
shift 2

exec 9>/tmp/sbdeploy.lock
flock 9

build_de() {   # "SODOS 1.0 build N" dentro de um arquivo
  strings "$1" 2>/dev/null | sed -n 's/.*SODOS 1\.0 build \([0-9][0-9]*\).*/\1/p' | head -1
}

# 1 precisa, 0 igual, 2 o instalado e mais novo, 3 nao instalado, -1 nao compilado
compara() {   # compilado instalado
  [ -f "$1" ] || { echo -1; return; }
  [ -f "$2" ] || { echo 3; return; }
  if [ "$1" -nt "$2" ]; then
    if cmp -s "$1" "$2"; then echo 0; else echo 1; fi
  elif cmp -s "$1" "$2"; then echo 0
  else echo 2
  fi
}

# pares "compilado<TAB>instalado" dos APPS que precisam atualizar
lista_apps() {
  O=$FONTE/c_compiler/out
  for f in "$O"/*.EXE "$O"/*.DLL "$O"/*.OBJ "$O"/*.IMP; do
    [ -f "$f" ] || continue
    n=$(basename "$f")
    [ "$n" = TEST.EXE ] && continue
    for d in "" SODOS/ SODOS/BIN/ WINE/BIN/; do
      i=$RAIZ/$d$n
      [ -f "$i" ] && [ "$f" -nt "$i" ] && ! cmp -s "$f" "$i" && printf '%s\t%s\n' "$f" "$i"
    done
  done
  for f in "$O"/DRV/*.DLL; do
    [ -f "$f" ] || continue
    n=$(basename "$f")
    [ "$n" = WINE.DLL ] && continue     # e do componente WINE
    i=$RAIZ/SODOS/DRV/$n
    [ -f "$i" ] && [ "$f" -nt "$i" ] && ! cmp -s "$f" "$i" && printf '%s\t%s\n' "$f" "$i"
  done
}

KSRC=$FONTE/kernel_multiboot.elf
KDST=$RAIZ/BOOT/KERNEL.ELF
WSRC=$FONTE/wine/build/WINE.DLL
WDST=$RAIZ/SODOS/DRV/WINE.DLL

confere() {
  kn=$(build_de "$KSRC"); ko=$(build_de "$KDST")
  case $(compara "$KSRC" "$KDST") in
    1 | 3) CK="1 build ${kn:-?} compilado; no BOOT esta o ${ko:-?}" ;;
    0) CK="0 o build ${ko:-?} do BOOT e igual ao compilado" ;;
    2) CK="2 o do BOOT (build ${ko:-?}) e mais novo que o compilado (${kn:-?})" ;;
    *) CK="-1 nao compilado (falta o kernel_multiboot.elf)" ;;
  esac
  case $(compara "$WSRC" "$WDST") in
    1 | 3) CW="1 WINE.DLL compilado e diferente do instalado" ;;
    0) CW="0 o WINE.DLL instalado e igual ao compilado" ;;
    2) CW="2 o instalado e mais novo que o compilado" ;;
    *) CW="-1 nao compilado (falta o wine/build/WINE.DLL)" ;;
  esac
  lista_apps > /tmp/sbdep.apps
  na=$(wc -l < /tmp/sbdep.apps)
  if [ ! -d "$FONTE/c_compiler/out" ]; then CA="-1 nao compilado (falta o c_compiler/out)"
  elif [ "$na" -gt 0 ]; then
    nomes=$(cut -f2 /tmp/sbdep.apps | sed 's|.*/||' | head -8 | tr '\n' ' ')
    CA="1 $na arquivo(s): $nomes"
    [ "$na" -gt 8 ] && CA="$CA..."
  else CA="0 nenhum programa instalado mudou"
  fi
}

RK=""; RW=""; RA=""; BKW=""
grava() {   # estado
  {
    printf 'SBDEP 1\r\nid=%s\r\nestado=%s\r\nbackup=%s\r\n' "$ID" "$1" "$BKW"
    printf 'c.KERNEL=%s\r\nc.WINE=%s\r\nc.APPS=%s\r\n' "$CK" "$CW" "$CA"
    [ -n "$RK" ] && printf 'r.KERNEL=%s\r\n' "$RK"
    [ -n "$RW" ] && printf 'r.WINE=%s\r\n' "$RW"
    [ -n "$RA" ] && printf 'r.APPS=%s\r\n' "$RA"
    printf 'FIM\r\n'
  } > "$DEP"
}

# caminho da VM -> caminho do SODOS: /d/BOOT/X -> D:\BOOT\X
win() {
  p=${1#"$RAIZ"/}
  printf 'D:%s%s' "$BS" "$(printf '%s' "$p" | tr '/' '\\')"
}

# troca um arquivo: backup conferido, copia conferida, volta se falhar. 0 = ok
troca() {   # compilado instalado
  rel=${2#"$RAIZ"/}
  b=$BK/$rel
  mkdir -p "$(dirname "$b")" || return 1
  if [ -f "$2" ]; then
    cp -p "$2" "$b" && cmp -s "$2" "$b" || { echo "ERRO no backup de $2" >> "$LOG"; return 1; }
    printf 'copy %s %s\r\n' "$(win "$b")" "$(win "$2")" >> "$BK/RESTAURA.BAT"
  fi
  if cp -p "$1" "$2" && cmp -s "$1" "$2"; then
    printf '%s\n' "trocado  $(win "$2")   (anterior em $(win "$b"))" >> "$LOG"
    return 0
  fi
  echo "ERRO ao gravar $2; voltando o anterior" >> "$LOG"
  [ -f "$b" ] && cp -p "$b" "$2"
  return 1
}

: > "$LOG"
confere
if [ "$MODO" = --ve ]; then
  grava visto
  exit 0
fi

# ---- --faz ----
BK=$RAIZ/BACKUP/SBUILD/$(date +%Y%m%d-%H%M%S)
BKW=$(win "$BK")
grava copiando
mkdir -p "$BK" || { RK="1 nao consegui criar o backup"; grava fim; exit 1; }
printf '@echo off\r\nrem Desfaz o deploy do SBUILDER de %s: volta os arquivos deste backup.\r\n' "$(date '+%d/%m/%Y %H:%M')" > "$BK/RESTAURA.BAT"
printf '%s\n' "deploy de $(date '+%d/%m/%Y %H:%M:%S'): $*   backup em $BKW" >> "$LOG"

for c in "$@"; do
  case "$c" in
    KERNEL)
      case "$CK" in
        1*)
          # ELF de verdade e de tamanho plausivel antes de por no BOOT
          t=$(wc -c < "$KSRC")
          if [ "$(head -c 4 "$KSRC" | od -An -c | tr -d ' ')" != '177ELF' ] || [ "$t" -lt 500000 ]; then
            RK="1 o kernel_multiboot.elf nao parece um kernel ($t bytes): nao instalado"
          else
            ko=$(build_de "$KDST")
            # o anterior tambem no BOOT, com o numero dele (como sempre se fez)
            if [ -n "$ko" ] && [ -f "$KDST" ] && [ ! -f "$RAIZ/BOOT/KERNEL$ko.ELF" ]; then
              cp -p "$KDST" "$RAIZ/BOOT/KERNEL$ko.ELF" && printf '%s\n' "anterior tambem em $(win "$RAIZ/BOOT/KERNEL$ko.ELF")" >> "$LOG"
            fi
            if troca "$KSRC" "$KDST"; then RK="0 build $(build_de "$KSRC") no BOOT (anterior: ${ko:-?}); vale no reboot"
            else RK="1 falhou; o kernel anterior continua no BOOT"
            fi
          fi ;;
        *) RK="0 nada a fazer (${CK#* })" ;;
      esac ;;
    WINE)
      case "$CW" in
        1*)
          if troca "$WSRC" "$WDST"; then RW="0 WINE.DLL trocado; vale apos troca wine ou no reboot"
          else RW="1 falhou; o WINE.DLL anterior continua"
          fi ;;
        *) RW="0 nada a fazer (${CW#* })" ;;
      esac ;;
    APPS)
      ok=0; ruim=0
      while IFS="$(printf '\t')" read -r f i; do
        [ -n "$f" ] || continue
        if troca "$f" "$i"; then ok=$((ok + 1)); else ruim=$((ruim + 1)); fi
      done < /tmp/sbdep.apps
      if [ $ruim -gt 0 ]; then RA="1 $ok trocado(s), $ruim com ERRO"
      elif [ $ok -gt 0 ]; then RA="0 $ok arquivo(s) trocado(s)"
      else RA="0 nada a fazer"
      fi ;;
  esac
  grava copiando
done

{
  printf 'Backup feito pelo SBUILDER (deploy) em %s.\r\n' "$(date '+%d/%m/%Y %H:%M:%S')"
  printf 'Componentes pedidos: %s\r\n\r\n' "$*"
  printf 'Aqui estao os arquivos que foram substituidos, na mesma arvore de pastas\r\n'
  printf 'do D:. Para desfazer tudo: RESTAURA.BAT (nesta pasta). Kernel: vale no\r\n'
  printf 'reboot; se o sistema nao subir, copie BOOT%sKERNEL.ELF daqui para D:%sBOOT.\r\n\r\n' "$BS" "$BS"
  sed 's/$/\r/' "$LOG"
} > "$BK/LEIA.TXT"
confere        # depois da troca: o que ainda falta
grava fim
cp "$LOG" "$RAIZ/TEMP/SBDEPLOY.LOG" 2>/dev/null
