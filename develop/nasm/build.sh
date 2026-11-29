#!/bin/sh
# Compila o NASM com o cc do SODOS (build/cc da VM, mesmo codigo do CC.EXE)
# e liga NASM.EXE. Uso: sh build.sh [arquivo.c ...]  (sem args: tudo)
# M64=1: cc -m64 (gen64, ELF64) em obj64/; LINUX=1 liga com gcc+glibc
# (nasm64-linux, para testar o gen64 na VM).
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$HERE/nasm-3.02
OBJ=$HERE/obj
HCC=${HCC:-/d/SOURCE/SODOS/src13/c_compiler/build/cc}
INC="-I$SRC -I$SRC/include -I$SRC/x86 -I$SRC/asm -I$SRC/output -I$SRC/disasm -I$SRC/nasmlib -I$SRC/config -I$SRC/zlib"
DEFS="-std=c99 -DHAVE_CONFIG_H"
EXT=obj
if [ -n "$M64" ]; then
  OBJ=$HERE/obj64
  DEFS="-m64 $DEFS"
  EXT=o
  # o cc da VM acha os headers em ../include relativo a ele
fi

INSNSA=$(cd "$SRC" && ls x86/sodos_insnsa_*.c | sed "s/\\.c$//" | tr "\\n" " ")
COM="stdlib/snprintf stdlib/vsnprintf stdlib/strlcpy stdlib/strnlen
nasmlib/ver nasmlib/alloc nasmlib/asprintf nasmlib/crc32b nasmlib/crc64 nasmlib/md5c
nasmlib/string nasmlib/nctype nasmlib/file nasmlib/fileio nasmlib/mmap
nasmlib/realpath nasmlib/path nasmlib/ilog2 nasmlib/numstr nasmlib/rlimit
nasmlib/zerobuf nasmlib/bsi nasmlib/rbtree nasmlib/hashtbl nasmlib/raa nasmlib/saa
nasmlib/strlist nasmlib/perfhash nasmlib/badenum nasmlib/readnum
common/common common/errstubs
$INSNSA x86/insnsb x86/insnsn x86/regs x86/regvals x86/regflags x86/iflag
zlib/adler32 zlib/crc32 zlib/infback zlib/inffast zlib/inflate zlib/inftrees zlib/zutil"
ASM="asm/error asm/floats asm/directiv asm/pragma asm/assemble asm/labels asm/parser
asm/preproc asm/quote asm/listing asm/eval asm/exprlib asm/exprdump asm/stdscan
asm/getbool asm/strfunc asm/segalloc asm/rdstrnum asm/srcfile asm/directbl
asm/pptok asm/tokhash asm/uncompress macros/macros asm/warnings
output/outform output/outlib output/nulldbg output/nullout output/outbin
output/outaout output/outcoff output/outelf output/outobj output/outas86
output/outdbg output/outieee output/codeview"
MAIN="asm/nasm"

ALL="$MAIN $COM $ASM"
[ $# -gt 0 ] && ALL="$*"

# config.h escrito para o SODOS (o configure nao roda aqui): fica fora da
# arvore baixada, que nao vai para o git.
cp "$HERE/config.h" "$SRC/config/config.h"
mkdir -p "$OBJ"
fail=0; ok=0
for f in $ALL; do
  f=${f%.c}
  o=$OBJ/$(echo "$f" | tr / _).$EXT
  if $HCC -c $DEFS $INC "$SRC/$f.c" -o "$o" 2>"$o.err"; then
    ok=$((ok+1)); rm -f "$o.err"
  else
    fail=$((fail+1)); echo "== $f"; head -5 "$o.err"
  fi
done
echo "ok=$ok falhou=$fail"
[ $# -gt 0 ] && exit $fail
[ $fail -eq 0 ] || exit 1
objs=""
for f in $MAIN $COM $ASM; do objs="$objs $OBJ/$(echo "$f" | tr / _).$EXT"; done
if [ -n "$M64" ]; then
  if [ -n "$LINUX" ]; then
    gcc -c /d/SOURCE/SODOS/src13/c_compiler/tests64/linux_shim.c -o /tmp/linux_shim.o
    gcc -no-pie -o /tmp/nasm64-linux $objs /tmp/linux_shim.o 2>&1 | grep -v "GNU-stack\|deprecated"
    echo "/tmp/nasm64-linux"
  fi
  exit 0
fi
$HCC -o "$HERE/NASM.EXE" $objs
