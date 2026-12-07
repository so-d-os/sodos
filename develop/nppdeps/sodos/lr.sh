#!/bin/sh
# lr.sh arquivo.cpp [n] : compila um teste com a libc++ e roda no soxrun (n = linhas de erro)
cd /d/SOURCE/SODOS/src13/c_compiler || exit 1
export TMPDIR=/tmp
make build/cc 2>&1 | grep -E ' error |warning: imp'
C=build/cc
L=/d/SOURCE/SODOS/develop/nppdeps/llvm/libcxx/include
X=/d/SOURCE/SODOS/develop/nppdeps/sodos
D="$CCSTD"   # as definicoes estao em sodos/cxx/__config; CCSTD=-std=c++17 muda o padrao
mkdir -p /tmp/ccp
rm -f /tmp/ccp/lr.obj
$C -w $CCX $D -I $X/cxx -I $L -c "$1" -o /tmp/ccp/lr.obj 2>&1 | head -${2:-6}
[ -f /tmp/ccp/lr.obj ] || exit 1
build/link /out:/tmp/ccp/lr.exe out/CRT0.OBJ /tmp/ccp/lr.obj $([ -f $X/out/LIBCXX.LIB ] && echo $X/out/LIBCXX.LIB) out/LIBC.DLL out/KERNEL.IMP 2>&1 | head -5
cp /tmp/ccp/lr.exe out/TEST.EXE && build/soxrun -C out TEST.EXE 2>&1 | tail -12
