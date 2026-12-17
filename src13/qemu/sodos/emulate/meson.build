# Emulador x86 do QEMU 11.1 (target/i386/emulate), usado pelo sodosvm para
# MMIO e I/O de string. So no qemu-system-x86_64.
i386_system_ss.add(when: 'TARGET_X86_64', if_true: files(
  'x86_decode.c',
  'x86_emu.c',
  'x86_flags.c',
  'x86_mmu.c',
  'x86_helpers.c',
))
