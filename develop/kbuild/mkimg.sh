#!/bin/sh
# mkimg.sh - monta um os.img (boot.bin + stage2 + kernel + app + sodos.pak)
# para um kernel qualquer, com as mesmas receitas do src13/Makefile.
#
#   sh mkimg.sh KERNEL.ELF KERNEL.BIN saida.img
#
# Usa o app.bin e o sodos.pak do src13 (rode antes "make app.bin sodos.pak"
# la) e o nasm do PATH. O stage2 leva a entrada e o fim do .bss do ELF dado.
set -e
ELF=$1
BIN=$2
OUT=$3
[ -n "$OUT" ] || { echo "uso: sh mkimg.sh KERNEL.ELF KERNEL.BIN saida.img"; exit 2; }
SRC=/d/SOURCE/SODOS/src13
W=$(mktemp -d /tmp/mkimg-XXXXXX)
trap 'rm -rf "$W"' EXIT

KERNEL_LOAD=0x01000000
KERNEL_MAX_SIZE=0x0E000000
APP_LOAD=0x00058000
APP_MAX_SIZE=0x00008000
BOOTINFO_ADDR=0x00005000
E820_ADDR=0x00005200
BOOT_PARAM_ADDR=0x00004FF0

KERNEL_SIZE=$(wc -c < "$BIN")
KERNEL_SECTORS=$(( (KERNEL_SIZE + 511) / 512 ))
BSS_END=$(nm "$ELF" | awk '$3=="__bss_end"{print $1; exit}')
KERNEL_ENTRY=$(nm "$ELF" | awk '$3=="kernel_entry"{print $1; exit}')
[ -n "$BSS_END" ] && [ -n "$KERNEL_ENTRY" ] || { echo "sem __bss_end/kernel_entry em $ELF"; exit 1; }
KERNEL_RESERVED=$(( $(printf '%d' 0x$BSS_END) - KERNEL_LOAD ))
[ "$KERNEL_RESERVED" -ge "$KERNEL_SIZE" ] || KERNEL_RESERVED=$KERNEL_SIZE
[ "$KERNEL_RESERVED" -ge "$(( KERNEL_SECTORS * 512 ))" ] || KERNEL_RESERVED=$(( KERNEL_SECTORS * 512 ))
APP_SIZE=$(wc -c < $SRC/app.bin)
APP_SECTORS=$(( (APP_SIZE + 511) / 512 ))

nasm -f bin -DKERNEL_LOAD=$KERNEL_LOAD -DKERNEL_ENTRY=0x$KERNEL_ENTRY \
  -DKERNEL_SECTORS=$KERNEL_SECTORS -DKERNEL_SIZE=$KERNEL_SIZE \
  -DKERNEL_RESERVED=$KERNEL_RESERVED -DKERNEL_MAX_SIZE=$KERNEL_MAX_SIZE \
  -DAPP_LOAD=$APP_LOAD -DAPP_SECTORS=$APP_SECTORS -DAPP_SIZE=$APP_SIZE \
  -DAPP_MAX_SIZE=$APP_MAX_SIZE -DBOOTINFO_ADDR=$BOOTINFO_ADDR -DE820_ADDR=$E820_ADDR \
  -DBOOT_PARAM_ADDR=$BOOT_PARAM_ADDR -I$SRC/kernel/ $SRC/kernel/stage2.asm -o $W/stage2.bin
STAGE2_SECTORS=$(( ($(wc -c < $W/stage2.bin) + 511) / 512 ))
PART_SECTORS=$(( STAGE2_SECTORS + KERNEL_SECTORS + APP_SECTORS ))
nasm -f bin -DSTAGE2_SECTORS=$STAGE2_SECTORS -DPART_SECTORS=$PART_SECTORS \
  -I$SRC/kernel/ $SRC/kernel/boot.asm -o $W/boot.bin
[ "$(wc -c < $W/boot.bin)" -eq 512 ] || { echo "boot.bin nao tem 512 bytes"; exit 1; }

KERNEL_SEEK=$(( 1 + STAGE2_SECTORS ))
APP_SEEK=$(( KERNEL_SEEK + KERNEL_SECTORS ))
PAK_SEEK=$(( APP_SEEK + APP_SECTORS ))
PAK_SECTORS=$(( ($(wc -c < $SRC/sodos.pak) + 511) / 512 ))
TOTAL=$(( PAK_SEEK + PAK_SECTORS ))
[ "$TOTAL" -ge 128 ] || TOTAL=128
dd if=/dev/zero of="$OUT" bs=512 count=$TOTAL status=none
dd if=$W/boot.bin   of="$OUT" bs=512 seek=0           conv=notrunc status=none
dd if=$W/stage2.bin of="$OUT" bs=512 seek=1           conv=notrunc status=none
dd if="$BIN"        of="$OUT" bs=512 seek=$KERNEL_SEEK conv=notrunc status=none
dd if=$SRC/app.bin  of="$OUT" bs=512 seek=$APP_SEEK    conv=notrunc status=none
dd if=$SRC/sodos.pak of="$OUT" bs=512 seek=$PAK_SEEK   conv=notrunc status=none
echo "$OUT: kernel $KERNEL_SIZE bytes (entrada 0x$KERNEL_ENTRY, bss ate 0x$BSS_END), $TOTAL setores"
