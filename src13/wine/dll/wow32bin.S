/* wow32bin.S - WINE32.BIN (o WINE.DLL em i386) dentro do WINE.DLL de 64 bits:
 * o wow64.c copia para a RAM baixa no primeiro EXE de 32 bits. */
        .section .rodata
        .balign 16
        .globl wow32_bin_start, wow32_bin_end
wow32_bin_start:
        .incbin WINE32_BIN
wow32_bin_end:
        .section .note.GNU-stack,"",@progbits
