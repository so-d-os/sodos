#!/bin/bash
# link.sh SAIDA.EXE objetos... - liga um programa C++ com excecoes (SOX2).
. "$(dirname "$0")/env.sh"
OUT=$1; shift
T=$W/obj/link; mkdir -p $T
# Script padrao do ld, com os simbolos que a libunwind procura (bare metal).
ld -pie --verbose | sed '1,/^=====/d;/^=====/,$d' | sed -e \
 's@^\( *\.eh_frame_hdr *:\).*@  .eh_frame_hdr : { __eh_frame_hdr_start = .; KEEP(*(.eh_frame_hdr)) *(.eh_frame_entry .eh_frame_entry.*) __eh_frame_hdr_end = .; }@' -e \
 's@^ *\.eh_frame  *: ONLY_IF_RO .*@  .eh_frame : ONLY_IF_RO { __eh_frame_start = .; KEEP (*(.eh_frame)) *(.eh_frame.*) __eh_frame_end = .; }@' > $T/sodos.ld
grep -q __eh_frame_start $T/sodos.ld && grep -q __eh_frame_hdr_start $T/sodos.ld || { echo "script do ld mudou"; exit 1; }
PORT=$(ls $SDK/port/*.o | grep -v -e cxx_runtime -e init_array -e rtti -e t_stl -e sodos_mesa -e sodos_linux_abi)
LIBS="$W/obj/rt/*.o $PORT $SDK/cobj/x64_ctors64.o $(ls $SDK/cobj/x64_*.o | grep -v ctors64) $(gcc -print-libgcc-file-name)"
LD="ld -pie --no-dynamic-linker -z notext -z norelro -z max-page-size=0x1000 -z noexecstack --eh-frame-hdr -T $T/sodos.ld
 --gc-sections --strip-debug --allow-multiple-definition -e _start --defsym=__sodos_stack_size=0x1000000"
# 1a passada: quais k_* do kernel faltam. So eles viram import: o loader recusa
# o EXE se o kernel no ar nao tiver algum da lista.
$LD -o $T/p1.elf $SDK/cobj/x_crt0_64.o "$@" --start-group $LIBS --end-group --unresolved-symbols=report-all --noinhibit-exec > $T/p1.log 2>&1
grep -o "undefined reference to \`[^']*'" $T/p1.log | sed "s/.*\`//;s/'//" | sort -u > $T/und.txt
sed 's/\r//;s/ //g' $SDK/KERNEL.IMP | sort -u > $T/imp.txt
comm -12 $T/und.txt $T/imp.txt > $T/kimp.txt
comm -23 $T/und.txt $T/imp.txt > $T/miss.txt
[ -s $T/miss.txt ] && { echo "FALTAM $(wc -l < $T/miss.txt):"; c++filt < $T/miss.txt | head -60; exit 1; }
{ echo .text; while read n; do printf '.globl %s\n.type %s,@function\n%s: jmp *__sodos_imp_%s(%%rip)\n' $n $n $n $n; done < $T/kimp.txt
  echo .data; echo .balign 8; while read n; do printf '.globl __sodos_imp_%s\n__sodos_imp_%s: .quad 0\n' $n $n; done < $T/kimp.txt
  echo '.section .note.GNU-stack,"",@progbits'; } > $T/kstubs.s
gcc -c $T/kstubs.s -o $T/kstubs.o || exit 1
$LD -Map $OUT.map -o $OUT.elf $SDK/cobj/x_crt0_64.o $T/kstubs.o "$@" --start-group $LIBS --end-group || exit 1
python3 $SDK/elf2sox2.py $OUT.elf $OUT
