#!/bin/sh
# progs.sh : compila e roda os programas de progs/ com a libc++ (C++17) e
# compara a saida com progs/<nome>.out. Sem o .out, grava a saida como esperada.
#   sh develop/nppdeps/sodos/progs.sh          todos
#   sh develop/nppdeps/sodos/progs.sh m3 sc    so esses
X=/d/SOURCE/SODOS/develop/nppdeps/sodos
cd $X/progs || exit 1
[ $# -gt 0 ] || set -- $(ls *.cpp | sed 's/\.cpp$//')
ok=0; bad=0
for p in "$@"; do
  out=$(CCSTD=-std=c++17 sh $X/lr.sh $X/progs/$p.cpp 8 2>&1 | sed 's|.*/include/||')
  if [ ! -f $p.out ]; then
    printf '%s\n' "$out" > $p.out
    echo "novo  $p"
  elif [ "$out" = "$(cat $p.out)" ]; then
    ok=$((ok + 1)); echo "ok    $p"
  else
    bad=$((bad + 1)); echo "FALHA $p"; printf '%s\n' "$out" | head -4
  fi
done
echo "---- iguais: $ok   diferentes: $bad"
