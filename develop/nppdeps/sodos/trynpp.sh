#!/bin/sh
# trynpp.sh [pasta...] : tenta compilar cada fonte do Notepad++ com o cc da VM
# e resume os erros. Sem argumento: lexlib, lexilla/src, scintilla/src.
#   sh develop/nppdeps/sodos/trynpp.sh lexilla/lexlib
# Saida: /tmp/npp/<arquivo>.log e um resumo por mensagem de erro.
R=/d/SOURCE/SODOS
N=$R/develop/npp
C=$R/src13/c_compiler/build/cc
X=$R/develop/nppdeps/sodos
L=$R/develop/nppdeps/llvm/libcxx/include
M=$R/develop/nppdeps/mingw/mingw-w64-headers
INC="-I $X/win -I $X/cxx -I $L -I $N/lexilla/include -I $N/lexilla/lexlib -I $N/scintilla/include -I $N/scintilla/src -I $N/scintilla/win32"
# PowerEditor: cada pasta de fontes e tambem pasta de include
for d in $(find $N/PowerEditor/src -type d); do INC="$INC -I $d"; done
INC="$INC -I $M/include -DUNICODE -D_UNICODE"
export TMPDIR=/tmp
mkdir -p /tmp/npp
[ $# -gt 0 ] || set -- lexilla/lexlib lexilla/src scintilla/src
ok=0; bad=0
: > /tmp/npp/resumo.txt
for d in "$@"; do
  for f in $(find $N/$d -name '*.cxx' -o -name '*.cpp' | sort); do
    [ -f "$f" ] || continue
    b=$(basename $f)
    d=$(dirname $f | sed "s|$N/||")
    if timeout 120 $C -w -std=c++17 -DNO_CXX11_REGEX $INC -c $f -o /tmp/npp/$b.obj > /tmp/npp/$b.log 2>&1; then
      ok=$((ok + 1)); echo "ok    $d/$b"
    else
      bad=$((bad + 1))
      e=$(grep -m1 'erro' /tmp/npp/$b.log | sed 's|.*/include/||; s|^/d/SOURCE/SODOS/develop/npp/||')
      [ -n "$e" ] || e="(sem mensagem: $(tail -1 /tmp/npp/$b.log))"
      echo "FALHA $d/$b: $e"
      echo "$e" >> /tmp/npp/resumo.txt
    fi
    rm -f /tmp/npp/$b.obj
  done
done
echo "---- compilaram: $ok   falharam: $bad"
echo "---- erros mais comuns:"
sort /tmp/npp/resumo.txt | uniq -c | sort -rn | head -12
