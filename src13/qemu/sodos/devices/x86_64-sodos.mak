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
# Windows 11 com o acelerador sodosvm (16/12/2026): AHCI (o storahci do
# Windows), UHCI + usb-tablet (mouse absoluto) e HPET.
CONFIG_AHCI_ICH9=y
CONFIG_USB_UHCI=y
CONFIG_USB_HID=y
CONFIG_HPET=y
# Disco virtio (17/12/2026): uma notificacao por pedido, em vez das dezenas de
# acessos MMIO do AHCI; no Windows, driver viostor do virtio-win.iso.
CONFIG_VIRTIO_PCI=y
CONFIG_VIRTIO_BLK=y
# Mouse absoluto no Windows 11: usb-tablet no xHCI (qemu-xhci), que o Windows
# reconhece sem driver extra; a janela manda a posicao exata (ui/sodos.c).
CONFIG_USB_XHCI_PCI=y
# Rede (17/12/2026): placa Intel e1000 (82540EM), que o Windows reconhece sem
# driver extra, com "-netdev user" (libslirp: scripts/build-slirp.sh e
# configure-qemu.sh --enable-slirp).
CONFIG_E1000_PCI=y
