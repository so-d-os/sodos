#!/bin/sh
# tw.sh arquivo [n] [opcoes do cc]: compila um fonte que usa windows.h (headers do mingw-w64)
R=/d/SOURCE/SODOS
N=$R/develop/npp
X=$R/develop/nppdeps/sodos
L=$R/develop/nppdeps/llvm/libcxx/include
M=$R/develop/nppdeps/mingw/mingw-w64-headers
P=$N/PowerEditor/src
export TMPDIR=/tmp
mkdir -p /tmp/npp
f=$1; n=${2:-6}; shift; shift
INC="-I $X/win -I $X/cxx -I $L -I $N/lexilla/include -I $N/lexilla/lexlib -I $N/scintilla/include -I $N/scintilla/src -I $N/scintilla/win32 -I $M/include"
$R/src13/c_compiler/build/cc -w -std=c++17 -DNO_CXX11_REGEX -DUNICODE -D_UNICODE $WINC $INC "$@" -c $f -o /tmp/npp/tw.obj 2>&1 | grep -v '^#' | head -$n | cut -c1-240
