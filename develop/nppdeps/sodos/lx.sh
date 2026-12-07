#!/bin/sh
# lx.sh header... : tenta compilar cada header da libc++ com o cc da VM
C=/d/SOURCE/SODOS/src13/c_compiler/build/cc
L=/d/SOURCE/SODOS/develop/nppdeps/llvm/libcxx/include
X=/d/SOURCE/SODOS/develop/nppdeps/sodos
D="$CCSTD"   # as definicoes estao em sodos/cxx/__config; CCSTD=-std=c++17 muda o padrao
mkdir -p /tmp/ccp
for h in "$@"; do
  printf '#include <%s>\nint main(void) { return 0; }\n' $h > /tmp/ccp/l.cpp
  echo "== <$h>"
  $C -w $D -I $X/cxx -I $L -c /tmp/ccp/l.cpp -o /tmp/ccp/l.obj 2>&1 | head -5
done
