#!/bin/sh
# build-pe.sh - EXEs de teste do Windows sem zig nem mingw: gcc + o ld do
# Debian (emulacoes i386pep e i386pe). Os imports saem de DLLs de mentira
# (uma funcao vazia por nome) que so servem para o ld montar a tabela de
# importacao; no SODOS o WINE usa as DLLs embutidas dele.
#
# Uso: sh tests/build-pe.sh tests/whttp.c WHTTP "kernel32:A,B winhttp:C,D"
#   gera build/tests/WHTTP64.EXE e build/tests/WHTTP32.EXE
set -e
src=$1
name=$2
dlls=$3
here=$(cd "$(dirname "$0")/.." && pwd)
out=$here/build/tests
tmp=$(mktemp -d)
mkdir -p "$out"
CF="-O2 -fno-ident -ffreestanding -fshort-wchar -fno-asynchronous-unwind-tables -fno-stack-protector -fno-builtin"
for bits in 64 32; do
  # i386pe: nomes com '_' na frente, como o MSVC (o gcc ELF nao poe)
  # x64: -fpie (enderecos relativos ao RIP): o WINE carrega o EXE acima de 4 GB
  if [ $bits = 64 ]; then emu=i386pep; m="-m64 -fpie"; ent=start; else emu=i386pe; m="-m32 -fno-pic -fleading-underscore"; ent=_start; fi
  echo 'void stub(void) {}' > "$tmp/stub.c"
  gcc $m $CF -c "$tmp/stub.c" -o "$tmp/stub$bits.o"
  libs=""
  for d in $dlls; do
    dll=${d%%:*}
    fns=$(echo "${d#*:}" | tr ',' ' ')
    def=$tmp/$dll$bits.def
    echo "LIBRARY $dll.dll" > "$def"
    echo "EXPORTS" >> "$def"
    for f in $fns; do echo "$f=stub" >> "$def"; done
    mkdir -p "$tmp/$dll$bits"
    ld -m $emu -s --dll -e 0 -o "$tmp/$dll$bits/$dll.dll" "$tmp/stub$bits.o" "$def"
    libs="$libs $tmp/$dll$bits/$dll.dll"
  done
  gcc $m $CF -c "$src" -o "$tmp/main$bits.o"
  ld -m $emu -s --subsystem console --image-base 0x400000 --dynamicbase -e $ent --enable-stdcall-fixup \
    -o "$out/$name$bits.EXE" "$tmp/main$bits.o" $libs
  echo "$out/$name$bits.EXE"
done
rm -rf "$tmp"
