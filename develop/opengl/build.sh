#!/bin/sh
# Compila o OpenGL do SODOS (TinyGL + GLUT/GLU nossos) com o cc, na VM.
#   sh build.sh            GL.LIB e os demos
#   sh build.sh install    e copia para D:\GL (GL.LIB, GL.H, GLU.H, GLUT.H, TINYGL.H)
#   sh build.sh demo nome  so demos/nome.c -> demos/NOME.EXE
# Os .obj ficam em /tmp/gl/obj (o 9p e lento).
HERE=$(cd "$(dirname "$0")" && pwd)
TG=$HERE/tinygl
CCDIR=/d/SOURCE/SODOS/src13/c_compiler
GLCC=${GLCC:-/tmp/glcc}
LINK=${LINK:-/tmp/link}
[ -x "$GLCC" ] || { cp $CCDIR/build/cc $GLCC; chmod +x $GLCC; }
[ -x "$LINK" ] || { cp $CCDIR/build/link $LINK; chmod +x $LINK; }
export TMPDIR=/tmp
OBJ=/tmp/gl/obj
mkdir -p $OBJ
INC="-I$HERE/sodos -I$TG/src -I$TG/include -I$CCDIR/include"
CFL="-std=c99 -w -DNDEBUG"
err=0

cc1() { # fonte.c
  o=$OBJ/$(basename "${1%.c}").obj
  if [ -z "$FORCE" ] && [ -f "$o" ] && [ "$o" -nt "$1" ]; then return 0; fi
  if ! $GLCC -c $CFL $INC "$1" -o "$o" 2>"$o.err"; then
    echo "== $1"; head -5 "$o.err"; rm -f "$o"; err=1
  else rm -f "$o.err"; fi
}

lib() {
  for f in $TG/src/*.c $HERE/sodos/*.c; do cc1 "$f"; done
  [ $err = 0 ] || exit 1
  $LINK /lib /out:/tmp/gl/GL.LIB $OBJ/*.obj || exit 1
  cp /tmp/gl/GL.LIB $HERE/GL.LIB
  echo "GL.LIB pronta"
}

demo() { # nome
  n=$(echo "$1" | tr a-z A-Z)
  $GLCC $CFL $INC -L/d/ -o /tmp/gl/$n.EXE $HERE/demos/$1.c /tmp/gl/GL.LIB || { err=1; return; }
  cp /tmp/gl/$n.EXE $HERE/demos/$n.EXE && echo "demos/$n.EXE"
}

# ---- versao rapida: gcc -mx32 -O2 (ABI SysV, LIBCX.DLL) ----
# O cc nao otimiza e usa outra convencao de chamada; com gcc, o programa
# inteiro (lib + jogo) tem de ser gcc. A LIBCX nao tem double (-mno-sse):
# math.c, printf.c e fpconv.c da libc entram compilados com SSE2.
XOBJ=/tmp/gl/xobj
GX="gcc -mx32 -march=x86-64 -msse2 -mno-red-zone -ffreestanding -fno-pic -fno-pie \
 -fno-stack-protector -fno-asynchronous-unwind-tables -fno-jump-tables \
 -fno-tree-loop-distribute-patterns -nostdinc -O2 -fno-math-errno -w -std=gnu99 \
 -isystem $CCDIR/include -D__SODOS__ -DNDEBUG"
XLIBS="$CCDIR/out/LIBCX.DLL $CCDIR/out/KERNEL.IMP"

gx1() { # fonte.c [prefixo]
  o=$XOBJ/$2$(basename "${1%.c}").o
  if [ -z "$FORCE" ] && [ -f "$o" ] && [ "$o" -nt "$1" ]; then return 0; fi
  if ! $GX $XDEFS -I$HERE/sodos -I$TG/src -I$TG/include -c "$1" -o "$o" 2>"$o.err"; then
    echo "== $1"; head -5 "$o.err"; rm -f "$o"; err=1
  else rm -f "$o.err"; fi
}

xlib() {
  mkdir -p $XOBJ
  for f in $TG/src/*.c $HERE/sodos/*.c; do gx1 "$f"; done
  for f in math printf fpconv; do gx1 $CCDIR/lib/$f.c libc_; done
  [ $err = 0 ] || exit 1
  $LINK /lib /out:/tmp/gl/GLX.LIB $XOBJ/*.o || exit 1
  cp /tmp/gl/GLX.LIB $HERE/GLX.LIB
  echo "GLX.LIB pronta (gcc)"
}

xdemo() { # nome
  n=$(echo "$1" | tr a-z A-Z)X
  $GX -I$HERE/sodos -c $HERE/demos/$1.c -o /tmp/gl/$1.xo || { err=1; return; }
  $LINK /out:/tmp/gl/$n.EXE $CCDIR/build/x_crt0.o /tmp/gl/$1.xo /tmp/gl/GLX.LIB $XLIBS || { err=1; return; }
  cp /tmp/gl/$n.EXE $HERE/demos/$n.EXE && echo "demos/$n.EXE"
}

xjogo() { # pasta em jogos/ : todos os .c dela -> jogos/pasta/PASTA.EXE
  n=$(echo "$1" | tr a-z A-Z)
  objs=""
  for c in $HERE/jogos/$1/*.c; do
    o=/tmp/gl/jogo_$1_$(basename "${c%.c}").o
    $GX -I$HERE/sodos -c "$c" -o "$o" || { err=1; return; }
    objs="$objs $o"
  done
  $LINK /out:/tmp/gl/$n.EXE $CCDIR/build/x_crt0.o $objs /tmp/gl/GLX.LIB $XLIBS || { err=1; return; }
  cp /tmp/gl/$n.EXE $HERE/jogos/$1/$n.EXE && echo "jogos/$1/$n.EXE"
}

case "$1" in
  jogo) xlib; xjogo "$2" ;;
  x)xlib; for d in $HERE/demos/*.c; do xdemo "$(basename "${d%.c}")"; done ;;
  xdemo) [ -f /tmp/gl/GLX.LIB ] || xlib; xdemo "$2" ;;
  demo) [ -f /tmp/gl/GL.LIB ] || lib; demo "$2" ;;
  *)
    lib
    for d in $HERE/demos/*.c; do demo "$(basename "${d%.c}")"; done
    if [ "$1" = install ]; then
      mkdir -p /d/GL
      cp $HERE/GL.LIB /d/GL/GL.LIB
      cp $HERE/sodos/GL/gl.h /d/GL/GL.H
      cp $HERE/sodos/GL/glu.h /d/GL/GLU.H
      cp $HERE/sodos/GL/glut.h /d/GL/GLUT.H
      cp $HERE/sodos/GL/tinygl.h /d/GL/TINYGL.H
      echo "instalado em D:\\GL"
    fi ;;
esac
exit $err
