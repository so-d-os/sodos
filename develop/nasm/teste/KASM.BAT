D:
cd \SOURCE\SODOS\src13
D:\SOURCE\SODOS\develop\nasm\NASM.EXE -f elf64 kernel\kernel_entry.asm -o D:\SOURCE\SODOS\develop\nasm\teste\K\kernel_entry.o
D:\SOURCE\SODOS\develop\nasm\NASM.EXE -f elf64 kernel\isr_stubs.asm -o D:\SOURCE\SODOS\develop\nasm\teste\K\isr_stubs.o
D:\SOURCE\SODOS\develop\nasm\NASM.EXE -f elf64 kernel\irq_stubs.asm -o D:\SOURCE\SODOS\develop\nasm\teste\K\irq_stubs.o
D:\SOURCE\SODOS\develop\nasm\NASM.EXE -f elf64 kernel\modrun.asm -o D:\SOURCE\SODOS\develop\nasm\teste\K\modrun.o
D:\SOURCE\SODOS\develop\nasm\NASM.EXE -f elf64 shell\cmd_shutdown.asm -o D:\SOURCE\SODOS\develop\nasm\teste\K\cmd_shutdown.o
D:\SOURCE\SODOS\develop\nasm\NASM.EXE -f elf64 kernel\multiboot_header.asm -o D:\SOURCE\SODOS\develop\nasm\teste\K\multiboot_header.o
D:\SOURCE\SODOS\develop\nasm\NASM.EXE -f bin -o D:\SOURCE\SODOS\develop\nasm\teste\K\ap_tramp.bin kernel\ap_tramp.asm
D:\SOURCE\SODOS\develop\nasm\NASM.EXE -f elf64 kernel\ap_blob.asm -o D:\SOURCE\SODOS\develop\nasm\teste\K\ap_blob.o
D:\SOURCE\SODOS\develop\nasm\NASM.EXE -f bin -DSTAGE2_SECTORS=8 -DPART_SECTORS=100 kernel\boot.asm -o D:\SOURCE\SODOS\develop\nasm\teste\K\boot.bin
