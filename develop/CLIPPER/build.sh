#!/bin/sh
# Compila o Harbour (develop/clipper/core) com o cc do SODOS, na VM.
#   sh build.sh              tudo: compilador (HARBOUR.EXE) e bibliotecas
#   sh build.sh comp         so o compilador
#   sh build.sh parte ...    so compila essas pastas de core/src (ex.: vm rtl)
# Variaveis: FORCE=1 recompila tudo; ONLY=arq.c so esse arquivo; NERR=n
# linhas de erro por arquivo; JOBS=n processos.
# Os .obj ficam em /tmp/hb/obj/<parte> (o 9p e lento); saem para bin/ e lib/
# o HARBOUR.EXE, o HBPP.EXE e as .LIB. Explicacao no LEIAME.md.
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$HERE/core
T=${T:-/tmp/hb}
OBJ=$T/obj
LIB=$T/lib
CCDIR=/d/SOURCE/SODOS/src13/c_compiler
HCC=${HCC:-/tmp/hcc}
LINK=${LINK:-/tmp/link}
# copia do cc e do link: o 9p perde o bit x e o cc procura o link ao lado
[ -x "$HCC" ] || { cp $CCDIR/build/cc /tmp/hcc; chmod +x /tmp/hcc; }
[ -x "$LINK" ] || { cp $CCDIR/build/link /tmp/link; chmod +x /tmp/link; }
SODOS="sh /d/WSL/SODOS"
SOXRUN=${SOXRUN:-/tmp/soxrun}
[ -x "$SOXRUN" ] || { cp $CCDIR/build/soxrun /tmp/soxrun; chmod +x /tmp/soxrun; }
export TMPDIR=/tmp
INC="-I$HERE/sodos -I$CCDIR/include -I$SRC/include"
DEFS="-std=c99 -w -DHB_OS_SODOS -DHB_OS_UNIX -DHB_NO_FNMATCH -DHB_NO_MODFL -DHB_USE_SHARELOCKS_OFF -Dlstat=stat -DS_ISUID=04000 -DS_ISGID=02000 -DS_ISVTX=01000 $HBDEFS"
JOBS=${JOBS:-2}
mkdir -p "$OBJ" "$LIB" "$HERE/bin" "$HERE/lib"

# arvore do Harbour recem-baixada: aplica as mudancas do SODOS
# (sodos/core.patch) e copia o terminal GTSODOS
if ! grep -q HB_OS_SODOS "$SRC/include/hbinit.h"; then
  ( cd "$SRC" && git apply "$HERE/sodos/core.patch" ) || { echo "core.patch nao aplicou"; exit 1; }
fi
if [ ! -f "$SRC/src/rtl/gtsodos/gtsodos.c" ] || [ "$HERE/sodos/gtsodos/gtsodos.c" -nt "$SRC/src/rtl/gtsodos/gtsodos.c" ]; then
  mkdir -p "$SRC/src/rtl/gtsodos" && cp "$HERE/sodos/gtsodos/"* "$SRC/src/rtl/gtsodos/"
fi

objdir() { echo "$OBJ/$(echo "$1" | tr / _)"; }

# defs/includes a mais por parte
pdefs() {
  case "$1" in
    rtl) echo "-DHB_HAS_PCRE -DPCRE_STATIC -DHB_HAS_ZLIB -I$SRC/src/3rd/pcre -I$SRC/src/3rd/zlib -DHB_SOCKET_OFF -DHB_PROCESS_USEFILES" ;;
    3rd/pcre) echo "-Dregister= -DSUPPORT_UTF -DSUPPORT_UCP -DHAVE_STDINT_H -DHAVE_CONFIG_H -DPCRE_STATIC" ;;
    3rd/zlib) echo "-DHAVE_UNISTD_H" ;;
  esac
}

one() { # parte arquivo.c  (arquivo com / = C gerado de um .prg)
  case "$2" in
    /*) in=$2 ;;
    *) in=$SRC/src/$1/$2 ;;
  esac
  o=$(objdir "$1")/$(basename "${2%.c}").obj
  if $HCC -c $DEFS $(pdefs "$1") $INC -I"$SRC/src/$1" "$in" -o "$o" 2>"$o.err"; then
    rm -f "$o.err"
  else
    echo "== $1/$(basename "$2")"; head -${NERR:-4} "$o.err"; rm -f "$o"
  fi
}
if [ "$1" = "-one" ]; then one "$2" "$3"; exit 0; fi

# nomes .c ou .prg das listas do Makefile da parte
mklist() { # parte ext
  m=$SRC/src/$1/Makefile
  {
    grep -oE "^[[:space:]]+[A-Za-z0-9_]+\.$2( \\\\)?[[:space:]]*\$" "$m" | tr -d ' \\\r'
    if [ "$2" = c ]; then
      # C_MAIN (o programa ou o main da vm) e o .c que vem do yacc
      sed -n 's/^ *C_MAIN := //p' "$m" | tr ' ' '\n' | grep '\.c$'
      sed -n 's/^YACC_SOURCE := \(.*\)\.y$/\1y.c/p' "$m"
    fi
  } | sort -u
}

# .prg -> .c com o HARBOUR.EXE rodando no soxrun (pasta $T/sx, nomes em
# maiusculas como no SODOS)
prgs() { # parte
  p=$1; g=$T/gen/$(echo "$p" | tr / _); mkdir -p "$g" "$T/sx/GEN"
  [ -f "$T/sx/LIBC.DLL" ] || cp /d/LIBC.DLL /d/POSIX.DLL "$T/sx/"
  cp "$HERE/bin/HARBOUR.EXE" "$T/sx/HARBOUR.EXE"
  ln -sfn "$SRC" "$T/sx/core"
  fl="-n1 -q0 -w3 -es2 -kmo -i- -l"
  case "$p" in rtl|rdd) fl="$fl -gc3" ;; esac
  for f in $(mklist "$p" prg); do
    c=$g/${f%.prg}.c
    [ -z "$FORCE" ] && [ -f "$c" ] && [ "$c" -nt "$SRC/src/$p/$f" ] && continue
    U=$(echo "${f%.prg}" | tr a-z A-Z)
    rm -f "$T/sx/GEN/$U.C"
    ( cd "$T/sx" && $SOXRUN HARBOUR.EXE "core/src/$p/$f" $fl -icore/include -icore/src/$p -oGEN/ ) >"$g/$f.log" 2>&1
    if [ -f "$T/sx/GEN/$U.C" ]; then mv "$T/sx/GEN/$U.C" "$c"; rm -f "$g/$f.log"
    else echo "== $p/$f (harbour)"; head -5 "$g/$f.log"; fi
  done
}

# compila os .c (lista do Makefile) e os .prg de core/src/<parte>;
# $2... = arquivos a pular
part() {
  p=$1; shift
  d=$(objdir "$p"); mkdir -p "$d"
  g=$T/gen/$(echo "$p" | tr / _)
  files=$(mklist "$p" c)
  [ -n "$ONLY" ] && files=$ONLY
  [ -z "$ONLY" ] && [ -x "$HERE/bin/HARBOUR.EXE" -o -f "$HERE/bin/HARBOUR.EXE" ] && [ -n "$(mklist "$p" prg)" ] && prgs "$p"
  {
    for f in $files; do
      case " $* " in *" $f "*) continue;; esac
      [ -f "$SRC/src/$p/$f" ] || continue
      o=$d/${f%.c}.obj
      [ -z "$FORCE" ] && [ -f "$o" ] && [ "$o" -nt "$SRC/src/$p/$f" ] && continue
      echo "$p $f"
    done
    [ -z "$ONLY" ] && for c in "$g"/*.c; do
      [ -f "$c" ] || continue
      o=$d/$(basename "${c%.c}").obj
      [ -z "$FORCE" ] && [ -f "$o" ] && [ "$o" -nt "$c" ] && continue
      echo "$p $c"
    done
  } | xargs -r -P "$JOBS" -n 2 sh "$0" -one
  n=$(ls "$d"/*.obj 2>/dev/null | wc -l); e=$(ls "$d"/*.err 2>/dev/null | wc -l)
  echo "[$p] ok=$n falhou=$e"
  [ "$e" -eq 0 ]
}

# mklib NOME parte [obj a deixar de fora ...]
mklib() {
  n=$1; d=$(objdir "$2"); shift 2
  objs=""
  for o in "$d"/*.obj; do
    case " $* " in *" $(basename "$o" .obj) "*) continue;; esac
    objs="$objs $o"
  done
  $LINK /lib /out:"$LIB/$n.LIB" $objs && cp "$LIB/$n.LIB" "$HERE/lib/$n.LIB"
}

# roda uma linha no SODOS com a pasta atual em core/ e devolve a pasta
insodos() {
  old=$($SODOS cd | tr -d "\r\n")
  $SODOS cd "$SRC" >/dev/null
  $SODOS "$@"
  $SODOS -r "cd \\"$old\\"" >/dev/null
}

compiler() {
  cp "$SRC/src/compiler/harbour.yyc" "$SRC/src/compiler/harboury.c"
  cp "$SRC/src/compiler/harbour.yyh" "$SRC/src/compiler/harboury.h"
  part common || return 1
  part nortl || return 1
  mklib HBCOMMON common
  mklib HBNORTL nortl
  # HBPP.EXE gera pptable.c (regras do pre-processador) e hbverbld.h
  ONLY=hbpp.c part pp >/dev/null
  $HCC -L/d/ -o "$T/HBPP.EXE" "$(objdir pp)/hbpp.obj" "$LIB/HBCOMMON.LIB" "$LIB/HBNORTL.LIB" /d/POSIX.DLL || return 1
  cp "$T/HBPP.EXE" "$HERE/bin/HBPP.EXE"
  if [ ! -f "$SRC/src/pp/pptable.c" ] || [ ! -f "$SRC/include/hbverbld.h" ]; then
    insodos '..\bin\HBPP.EXE include/hbstdgen.ch -osrc/pp/pptable.c -q -c./ -vinclude/hbverbld.h'
  fi
  part pp || return 1
  mklib HBPP pp hbpp
  part compiler || return 1
  mklib HBCPLR compiler
  part main || return 1
  $HCC -L/d/ -o "$T/HARBOUR.EXE" "$(objdir main)/harbour.obj" "$LIB/HBCPLR.LIB" "$LIB/HBPP.LIB" \
    "$LIB/HBNORTL.LIB" "$LIB/HBCOMMON.LIB" /d/POSIX.DLL || return 1
  cp "$T/HARBOUR.EXE" "$HERE/bin/HARBOUR.EXE"
  ls -la "$HERE/bin/HARBOUR.EXE"
}

# NOME=parte das bibliotecas de execucao
RTLIBS="HBVM=vm HBRTL=rtl HBMACRO=macro HBCPAGE=codepage HBLANG=lang HBRDD=rdd
RDDNTX=rdd/dbfntx RDDNSX=rdd/dbfnsx RDDCDX=rdd/dbfcdx RDDFPT=rdd/dbffpt HBSIX=rdd/hbsix
HBHSX=rdd/hsx HBUSRRDD=rdd/usrrdd HBNULRDD=rdd/nulsys GTSTD=rtl/gtstd GTCGI=rtl/gtcgi
GTTRM=rtl/gttrm GTPCA=rtl/gtpca GTSODOS=rtl/gtsodos HBPCRE=3rd/pcre HBZLIB=3rd/zlib HBEXTERN=hbextern HBDEBUG=debug"
VMSKIP="hvmall.c mainstd.c mainwin.c"

runtime() {
  cp "$SRC/src/macro/macro.yyc" "$SRC/src/macro/macroy.c"
  cp "$SRC/src/macro/macro.yyh" "$SRC/src/macro/macroy.h"
  bad=0
  for nl in $RTLIBS; do
    LN=${nl%%=*}; LP=${nl#*=}
    sk=""; [ "$LP" = vm ] && sk=$VMSKIP
    part "$LP" $sk || { bad=1; continue; }
    # apoio do SODOS (inicializadores e o que falta na libc) vai na HBVM
    [ "$LP" = vm ] && { one vm "$HERE/sodos/hbsodos.c"; [ -f "$(objdir vm)/hbsodos.obj" ] || { bad=1; continue; }; }
    mklib "$LN" "$LP"
  done
  [ $bad -eq 0 ] || return 1
  # HARBOUR.LIB: tudo junto (o link so tira o que o programa usa), para a
  # linha do cc no SODOS ficar curta. Ficam fora o HBNORTL e o HBNULRDD,
  # que repetem nomes da vm e do rdd.
  objs=""
  for nl in $RTLIBS HBCPLR=compiler HBPP=pp HBCOMMON=common; do
    case "$nl" in HBNULRDD=*) continue;; esac
    d=$(objdir "${nl#*=}")
    for o in "$d"/*.obj; do
      case "$o" in */pp/hbpp.obj) continue;; esac
      objs="$objs $o"
    done
  done
  $LINK /lib /out:"$LIB/HARBOUR.LIB" $objs && cp "$LIB/HARBOUR.LIB" "$HERE/lib/HARBOUR.LIB"
  ls -la "$HERE/lib/HARBOUR.LIB"
}

# copia para D:\HARBOUR (BIN no PATH do AUTOEXEC.BAT); o HBMK.BAT de la
# aponta para D:\HARBOUR e nao e regravado
install() {
  D=/d/HARBOUR
  mkdir -p $D/BIN $D/LIB $D/INCLUDE
  cp "$HERE/bin/HARBOUR.EXE" "$HERE/bin/HBPP.EXE" $D/BIN/ &&
  cp "$HERE/lib/HARBOUR.LIB" $D/LIB/ &&
  cp "$SRC"/include/*.h "$SRC"/include/*.ch "$SRC"/include/*.api $D/INCLUDE/ &&
  cp "$SRC/LICENSE.txt" $D/ && ls -la $D/BIN $D/LIB
}

case "$1" in
  install) install || exit 1 ;;
  "") compiler && runtime || exit 1 ;;
  comp) compiler || exit 1 ;;
  rt) runtime || exit 1 ;;
  *) for p in "$@"; do sk=""; [ "$p" = vm ] && sk=$VMSKIP; part "$p" $sk; done ;;
esac
