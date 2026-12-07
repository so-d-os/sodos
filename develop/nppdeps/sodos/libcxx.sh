#!/bin/sh
# libcxx.sh [arquivo...] : compila a parte da libc++ que vem em .cpp (llvm/libcxx/src)
# com o cc da VM e junta em sodos/out/LIBCXX.LIB. Sem argumento: a lista abaixo.
#   sh develop/nppdeps/sodos/libcxx.sh
# Um programa que usa shared_ptr, excecoes da biblioteca etc. liga com essa LIB.
R=/d/SOURCE/SODOS
C=$R/src13/c_compiler/build/cc
K=$R/src13/c_compiler/build/link
X=$R/develop/nppdeps/sodos
L=$R/develop/nppdeps/llvm/libcxx
export TMPDIR=/tmp
mkdir -p /tmp/lcxx $X/out
[ $# -gt 0 ] || set -- memory stdexcept exception new typeinfo utility optional hash vector string charconv algorithm
objs=""
ok=0; bad=0
for f in "$@"; do
  if timeout 300 $C -w -std=c++17 -D_LIBCPP_BUILDING_LIBRARY -I $X/cxx -I $L/include -I $L/src -c $L/src/$f.cpp -o /tmp/lcxx/$f.obj > /tmp/lcxx/$f.log 2>&1; then
    ok=$((ok + 1)); echo "ok    $f"; objs="$objs /tmp/lcxx/$f.obj"
  else
    bad=$((bad + 1)); echo "FALHA $f: $(grep -m1 erro /tmp/lcxx/$f.log | sed 's|.*/libcxx/||' | cut -c1-170)"
  fi
done
echo "---- compilaram: $ok   falharam: $bad"
if [ -n "$objs" ]; then
  $K /lib /out:$X/out/LIBCXX.LIB $objs 2>&1 | head -5
  ls -la $X/out/LIBCXX.LIB | awk '{print $5, $9}'
fi
