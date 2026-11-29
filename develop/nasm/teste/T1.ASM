; teste do NASM no SODOS: instrucoes de sistema que o kernel usa
bits 64
global entrada
extern kmain
section .text
entrada:
    cli
    mov rax, cr3
    mov cr3, rax
    lgdt [rel gdtr]
    mov ecx, 0xC0000080
    rdmsr
    wrmsr
    mov r15, 0x123456789ABCDEF0
    swapgs
    call kmain
    iretq
section .data
gdtr: dw 0
      dq 0
