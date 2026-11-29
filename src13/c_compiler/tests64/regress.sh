#!/bin/sh
# regress.sh - testes do cc -m64 (gen64) e do kld na VM do SODOS.
#
#   sh src13/c_compiler/tests64/regress.sh
#
# 1. t_basic / t_asm / ms_abi: compilados pelo cc -m64, ligados com a glibc
#    (linux_shim.c faz a ponte dos headers do SODOS) e conferidos contra o gcc.
# 2. bootstrap: o cc compilado pelo proprio gen64 gera o mesmo .asm que o cc
#    do gcc, para todos os fontes do cc.
# 3. kernel: todos os .c com cc -m64 -mno-sse; layout de cada struct conferido
#    pelo gcc (-dump-layout -> _Static_assert).
# 4. kld x ld: kernel.bin identico, mesmos simbolos, relocacoes (-q)
#    equivalentes; idem para o kernel_multiboot.elf.
set -u
SRC=/d/SOURCE/SODOS/src13
CCD=$SRC/c_compiler
T=/tmp/regress64
rm -rf $T
mkdir -p $T/k $T/a $T/lay $T/self
falhas=0
ok() { echo "ok    $1"; }
ruim() { echo "FALHA $1"; falhas=$((falhas + 1)); }

# o cc da VM acha ../include relativo a ele; o 9p nao guarda o bit x
cp $CCD/build/cc $T/cc && chmod +x $T/cc
ln -sfn $CCD/include /tmp/include
CC=$T/cc
gcc -O2 -o $T/kld $CCD/link/kld.c || exit 1
gcc -c $CCD/tests64/linux_shim.c -o $T/shim.o || exit 1

# ---- 1. testes de linguagem ----
for t in t_basic t_asm t_opt; do
  if $CC -m64 -std=c99 -c $CCD/tests64/$t.c -o $T/$t.o 2>$T/$t.err &&
     gcc -no-pie $T/$t.o $T/shim.o -o $T/$t 2>/dev/null && $T/$t > $T/$t.out; then
    ok "$t: $(tail -1 $T/$t.out)"
  else
    ruim "$t"; cat $T/$t.err $T/$t.out 2>/dev/null | head -5
  fi
done

# ---- 2. bootstrap ----
SELF="main util lex pp type parse gen gen64"
b=0
for f in $SELF; do
  $CC -m64 -std=c99 -I$CCD/cc -I$CCD -c $CCD/cc/$f.c -o $T/self/$f.o || b=1
done
gcc -no-pie $T/self/*.o $T/shim.o -o $T/cc2 2>/dev/null || b=1
for f in $SELF; do
  $CC -m64 -std=c99 -I$CCD/cc -I$CCD -I/tmp/include -S $CCD/cc/$f.c -o $T/a/$f.1.asm
  $T/cc2 -m64 -std=c99 -I$CCD/cc -I$CCD -I/tmp/include -S $CCD/cc/$f.c -o $T/a/$f.2.asm
  cmp -s $T/a/$f.1.asm $T/a/$f.2.asm || { b=1; echo "  difere: $f"; }
done
[ $b = 0 ] && ok "bootstrap: cc compilado pelo gen64 gera o mesmo asm" || ruim "bootstrap"

# ---- 3. kernel ----
cd $SRC
SHC=$(make -s -p -n kernel.elf 2>/dev/null | grep -E '^(SHELL_CMD_C|DISKS_CMD_C) :?=' | sed 's/^[A-Z_]* :\?= //' | tr '\n' ' ')
KSRC=$(sed -n 's/^kernel.elf: //p' Makefile | tr ' ' '\n' | grep '\.c$' | tr '\n' ' ')
KSRC="$KSRC $SHC kernel/efistub.c"
KF="-m64 -mno-sse -std=c99 -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler"
CF="-ffreestanding -fno-pic -fno-stack-protector -fno-pie -nostdlib -O2 -fno-jump-tables -m64 -mcmodel=small -mno-red-zone -march=x86-64 -mno-sse -mno-mmx -I. -Ikernel -Ifs -Inet -Ivideo"
nk=0; kb=0; lb=0
for f in $KSRC; do
  o=$T/k/$(echo $f | tr / _).o
  nk=$((nk + 1))
  $CC $KF -c $f -o $o 2>$T/k/err || { kb=$((kb + 1)); echo "  nao compilou: $f: $(grep -m1 erro $T/k/err)"; continue; }
  li=$T/lay/$(echo $f | tr / _)
  $CC $KF -dump-layout $f 2>/dev/null | grep -v max_align_t > $li.inc
  printf '#include "%s"\n#include "%s.inc"\n' "$SRC/$f" "$li" > $li.c
  gcc $CF -fsyntax-only -w $li.c 2>$li.err || { lb=$((lb + 1)); echo "  layout difere: $f"; grep -m3 error $li.err; }
done
[ $kb = 0 ] && ok "kernel: $nk fontes compilados com cc -m64 -mno-sse" || ruim "kernel: $kb nao compilaram"
[ $lb = 0 ] && ok "layout: structs iguais as do gcc em $nk fontes ($(cat $T/lay/*.inc | wc -l) asserts)" || ruim "layout: $lb fontes"

# ---- 4. kld x ld ----
mkdir -p $T/s
for f in kernel/kernel_entry kernel/isr_stubs kernel/irq_stubs kernel/modrun shell/cmd_shutdown kernel/ap_blob kernel/multiboot_header; do
  nasm -f elf64 $f.asm -o $T/s/$(basename $f).o || ruim "nasm $f"
done
CMDO=$(echo $SHC | sed 's/\.c/.o/g')
ORD=$(sed -n 's/.*-T kernel\/linker.ld -o \$@ //p' Makefile | sed "s#\$(CMD_O)#$CMDO#")
L=""
for o in $ORD; do
  case $o in
    kernel/kernel_entry.o|kernel/isr_stubs.o|kernel/irq_stubs.o|kernel/modrun.o|shell/cmd_shutdown.o|kernel/ap_blob.o)
      L="$L $T/s/$(basename $o)";;
    *) L="$L $T/k/$(echo ${o%.o}.c | tr / _).o";;
  esac
done
DEFS="-D format_buf_region=0x80800 -D KERNEL_LOAD=0x01000000 -D FORMAT_BUF_ADDR=0x00080800"
relocs() {
  python3 - "$1" <<'EOF'
import sys,struct
b=open(sys.argv[1],'rb').read()
shoff=struct.unpack_from('<Q',b,40)[0]; shnum,shstr=struct.unpack_from('<HH',b,60)
sh=[struct.unpack_from('<IIQQQQIIQQ',b,shoff+i*64) for i in range(shnum)]
st=[s for s in sh if s[1]==2][0]
syms=[struct.unpack_from('<IBBHQQ',b,st[4]+i*24) for i in range(st[5]//24)]
out=[]
for s in sh:
    if s[1] & 0x7fffffff != 4: continue
    for i in range(s[5]//24):
        off,info,add=struct.unpack_from('<QQq',b,s[4]+i*24)
        out.append('%x %d %x'%(off,info&0xffffffff,(syms[info>>32][4]+add)&(2**64-1)))
print('\n'.join(sorted(out)))
EOF
}
for modo in normal multiboot; do
  if [ $modo = normal ]; then
    ld -m elf_x86_64 -z max-page-size=0x1000 -q -T kernel/linker.ld -o $T/ref.elf $L || { ruim "ld"; continue; }
    $T/kld -q $DEFS -o $T/kld.elf $L || { ruim "kld"; continue; }
  else
    ld -m elf_x86_64 -z max-page-size=0x1000 -q -T kernel/linker_multiboot.ld -o $T/ref.elf \
      $T/s/multiboot_header.o $T/k/kernel_efistub.c.o $L || { ruim "ld multiboot"; continue; }
    $T/kld -multiboot -oculta -q -e multiboot_entry $DEFS -o $T/kld.elf \
      $T/s/multiboot_header.o $T/k/kernel_efistub.c.o $L || { ruim "kld multiboot"; continue; }
  fi
  objcopy -O binary $T/ref.elf $T/ref.bin
  objcopy -O binary $T/kld.elf $T/kld.bin
  nm $T/ref.elf | sort > $T/ref.nm
  nm $T/kld.elf | sort > $T/kld.nm
  relocs $T/ref.elf > $T/ref.rel
  relocs $T/kld.elf > $T/kld.rel
  e1=$(readelf -h $T/ref.elf | grep Entry); e2=$(readelf -h $T/kld.elf | grep Entry)
  if cmp -s $T/ref.bin $T/kld.bin && cmp -s $T/ref.nm $T/kld.nm && cmp -s $T/ref.rel $T/kld.rel && [ "$e1" = "$e2" ]; then
    ok "kld $modo: imagem, $(wc -l < $T/kld.nm) simbolos e $(wc -l < $T/kld.rel) relocacoes iguais ao ld"
  else
    ruim "kld $modo"
    cmp $T/ref.bin $T/kld.bin; diff $T/ref.nm $T/kld.nm | head -3; diff $T/ref.rel $T/kld.rel | head -3
  fi
done

echo "---- $falhas falha(s)"
exit $falhas
