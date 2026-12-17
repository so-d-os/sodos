# Acelerador AMD-V do SODOS (src13/qemu/sodos/accel, copiado para
# target/i386/sodosvm pelo configure-qemu.sh). So no qemu-system-x86_64.
i386_system_ss.add(when: 'TARGET_X86_64', if_true: files(
  'sodosvm-all.c',
  'svm-enter.S',
))
