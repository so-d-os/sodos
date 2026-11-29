# Dispositivos do qemu-system-x86_64 no SODOS (com --without-default-devices).
# O configure-qemu.sh (QEMU_TARGET=x86_64) copia este arquivo para
# vendor/qemu-*/configs/devices/x86_64-softmmu/sodos.mak.
#
# Maquina "pc" (i440fx): o kernel do SODOS e 64 bits (long mode, so no
# x86_64) e quer PCI. O I440FX puxa PIIX, ACPI, i8259, PIT, RTC, teclado e
# serial 16550; aqui entram o IDE (os.img e os discos) e a VGA PCI (Bochs VBE).
CONFIG_I440FX=y
CONFIG_IDE_PIIX=y
CONFIG_VGA_PCI=y
# isa-debug-exit: o guest de teste sai do QEMU com um outb.
CONFIG_ISA_DEBUG=y
CONFIG_TEST_DEVICES=y
