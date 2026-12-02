/*
 * wow32.S - Troca de modo do WINE32 (docs/07-32bits.md).
 *
 * O WINE32.BIN e o WINE.DLL compilado em i386. Ele roda em modo
 * compatibilidade do x86-64 (CS = 0x18, codigo 32 bits; DS/ES/SS/FS = 0x20,
 * dados 32 bits; os dois descritores sao postos na GDT pelo wow64.c), junto
 * com o EXE de 32 bits. So as chamadas ao kernel (k_*) voltam ao modo 64:
 *
 *   k_malloc (wowk32.S):  movl $indice, %eax; jmp wow_kcall32
 *   wow_kcall32 (32)  ->  lcall 0x08:wow_kcall64
 *   wow_kcall64 (64)  ->  wow64_kcall(indice, args) em C no WINE.DLL de 64
 *                         bits (wowk64.c, gerado do so.h), volta em edx:eax
 *
 * No sentido contrario (o kernel chama o WINE32: entrada do processo, thread
 * nova, falta da CPU) o codigo de 64 bits daqui entra no modo 32 com lretq.
 *
 * Este arquivo e montado como i386 (.code32); os trechos .code64 rodam em
 * modo 64 e so usam enderecos abaixo de 4 GB (a imagem toda esta ali).
 */
#define CS64 0x08
#define CS32 0x18
#define DS32 0x20

/* struct wow_fault (wow.c): o que o wow_fault64 entrega ao wow_fault32 */
#define WF_EAX 0
#define WF_ECX 4
#define WF_EDX 8
#define WF_EBX 12
#define WF_ESP 16
#define WF_EBP 20
#define WF_ESI 24
#define WF_EDI 28
#define WF_EIP 32
#define WF_EFL 36
#define WF_VEC 40
#define WF_ERR 44
#define WF_CR2 48
#define WF_CS 52
#define WF_FX 64
#define WF_SIZE 576

/* isr_frame do kernel (kernel/isr.h), em qwords */
#define FR_RDI 4
#define FR_RSI 5
#define FR_RBP 6
#define FR_RBX 7
#define FR_RDX 8
#define FR_RCX 9
#define FR_RAX 10
#define FR_VEC 11
#define FR_ERR 12
#define FR_RIP 13
#define FR_CS 14
#define FR_RFL 15
#define FR_RSP 16

/* rascunho do wow_resume32 no TEB32 (wow.c, WOW_RS) */
#define RS 0x1C00

/* ---------- cabecalho lido pelo wow64.c ---------- */
        .data
        .balign 16
        .globl wow_hdr
wow_hdr:
        .long 0x48323357          /*  0 'W32H' */
        .long wow_start32         /*  4 int wow_start32(int argc, char** argv) */
        .long wow_enter32_64      /*  8 64: uint32_t (*)(uint32_t fn, uint32_t arg) */
        .long wow_thread64        /* 12 64: entrada de k_thread_create */
        .long wow_fault64         /* 16 64: entrada de k_fault_entry */
        .long wow_kcall32         /* 20 */
        .long wine_pid_gone       /* 24: o processo acabou (util.c, lado de 32 bits) */
        .long wine_dump           /* 28: [wine-dump] do smp wine/REBOOT (util.c) */
        .quad 0                   /* 32: wow64_kcall (preenchido pelo wow64.c) */
        .quad 0                   /* 40: wow64_fault_fatal (falta em codigo 64) */
        .long wow_fault32         /* 48 */
        .long wow_tstart32        /* 52 */
        .long 0, 0

        .text
/* ---------- 32 -> 64: chamada ao kernel ----------
 * eax = indice; os argumentos sao os da pilha de quem chamou o k_xxx. */
        .code32
        .globl wow_kcall32
        .type wow_kcall32,@function
wow_kcall32:
        pushl %ebp
        movl %esp, %ebp
        pushl %ebx
        pushl %esi
        pushl %edi
        leal 8(%ebp), %edx
        lcall $CS64, $wow_kcall64
        popl %edi
        popl %esi
        popl %ebx
        popl %ebp
        ret
        .size wow_kcall32, .-wow_kcall32

        .code64
wow_kcall64:
        movl %esp, %esp           /* a metade de cima do rsp e indefinida aqui */
        movq %rsp, %rbx
        andq $-16, %rsp
        movl %eax, %edi
        movl %edx, %esi
        movl $wow_hdr+32, %eax
        callq *(%rax)
        movq %rbx, %rsp
        movq %rax, %rdx
        shrq $32, %rdx
        call wow_segs64
        lret                      /* far de 32 bits: EIP e CS */

/* Seletores para o modo 32: DS/ES/SS = dados de 32 bits. O FS so muda se
 * outra coisa o trocou nesta CPU (carregar o seletor zera a base: ela e lida
 * antes e posta de volta). Preserva todos os registros. */
wow_segs64:
        pushq %rax
        pushq %rcx
        pushq %rdx
        movl $DS32, %eax
        movl %eax, %ds
        movl %eax, %es
        movl %eax, %ss
        movl %fs, %eax
        cmpl $DS32, %eax
        je 1f
        movl $0xC0000100, %ecx
        rdmsr
        pushq %rax
        movl $DS32, %eax
        movl %eax, %fs
        popq %rax
        wrmsr
1:      popq %rdx
        popq %rcx
        popq %rax
        ret

/* ---------- 64 -> 32: chamar fn(arg) do WINE32 ----------
 * uint32_t wow_enter32_64(uint32_t fn, uint32_t arg) na ABI SysV. A pilha
 * tem que estar abaixo de 4 GB (devolve -1 se nao). */
        .globl wow_enter32_64
wow_enter32_64:
        pushq %rbp
        pushq %rbx
        pushq %r12
        pushq %r13
        pushq %r14
        pushq %r15
        movq %rsp, %rax
        shrq $32, %rax
        jnz 9f
        call wow_segs64
        movl %esp, %ebp
        pushq $CS32
        movl $1f, %eax
        pushq %rax
        lretq
        .code32
1:      pushl %esi
        call *%edi
        ljmp $CS64, $2f
        .code64
2:      movl %ebp, %esp
        popq %r15
        popq %r14
        popq %r13
        popq %r12
        popq %rbx
        popq %rbp
        ret
9:      movl $-1, %eax
        popq %r15
        popq %r14
        popq %r13
        popq %r12
        popq %rbx
        popq %rbp
        ret

/* Entrada de uma k_thread do WINE32: o kernel chama fn(arg) em 64 bits;
 * arg e o bloco do wow.c (k_thread_create), que o wow_tstart32 solta. */
wow_thread64:
        movl %edi, %esi
        movl $wow_tstart32, %edi
        jmp wow_enter32_64

/* ---------- falta da CPU ----------
 * O kernel pula para ca em 64 bits, na pilha de quem falhou, com rdi = frame
 * (isr_frame) e rsi = CR2. Falta no codigo de 32 bits: monta struct
 * wow_fault na pilha e chama wow_fault32, que nao volta (retoma com
 * wow_resume32). Falta em codigo de 64 bits (wowk64.c, estes trechos):
 * wow64_fault_fatal no WINE.DLL de 64 bits. */
wow_fault64:
        cmpq $CS32, FR_CS*8(%rdi)
        jne 8f
        subq $WF_SIZE, %rsp
        andq $-16, %rsp
        fxsave WF_FX(%rsp)        /* formato de 32 bits (sem REX.W) */
        movq FR_RAX*8(%rdi), %rax
        movl %eax, WF_EAX(%rsp)
        movq FR_RCX*8(%rdi), %rax
        movl %eax, WF_ECX(%rsp)
        movq FR_RDX*8(%rdi), %rax
        movl %eax, WF_EDX(%rsp)
        movq FR_RBX*8(%rdi), %rax
        movl %eax, WF_EBX(%rsp)
        movq FR_RSP*8(%rdi), %rax
        movl %eax, WF_ESP(%rsp)
        movq FR_RBP*8(%rdi), %rax
        movl %eax, WF_EBP(%rsp)
        movq FR_RSI*8(%rdi), %rax
        movl %eax, WF_ESI(%rsp)
        movq FR_RDI*8(%rdi), %rax
        movl %eax, WF_EDI(%rsp)
        movq FR_RIP*8(%rdi), %rax
        movl %eax, WF_EIP(%rsp)
        movq FR_RFL*8(%rdi), %rax
        movl %eax, WF_EFL(%rsp)
        movq FR_VEC*8(%rdi), %rax
        movl %eax, WF_VEC(%rsp)
        movq FR_ERR*8(%rdi), %rax
        movl %eax, WF_ERR(%rsp)
        movl %esi, WF_CR2(%rsp)
        movl $CS32, WF_CS(%rsp)
        movl %esp, %ebx
        call wow_segs64
        pushq $CS32
        movl $3f, %eax
        pushq %rax
        lretq
        .code32
3:      pushl %ebx
        call *wow_hdr+48
        ud2
        .code64
8:      movl $wow_hdr+40, %eax
        callq *(%rax)
        ud2

/* ---------- retomar um CONTEXT de 32 bits ----------
 * void wow_resume32(void): o wow.c deixou em fs:RS edi esi ebx edx ecx eax
 * ebp eip eflags esp e, em fs:RS+0x28, a imagem do fxsave (alinhada) ou 0.
 * Le tudo pelo FS: o CONTEXT pode estar justo abaixo do esp de destino. */
        .code32
        .globl wow_resume32
        .type wow_resume32,@function
wow_resume32:
        movl %fs:RS+0x28, %eax
        testl %eax, %eax
        jz 1f
        fxrstor (%eax)
1:      movl %fs:RS+0x24, %esp
        pushl %fs:RS+0x20
        pushl $CS32
        pushl %fs:RS+0x1C
        movl %fs:RS+0x00, %edi
        movl %fs:RS+0x04, %esi
        movl %fs:RS+0x08, %ebx
        movl %fs:RS+0x0C, %edx
        movl %fs:RS+0x10, %ecx
        movl %fs:RS+0x14, %eax
        movl %fs:RS+0x18, %ebp
        iretl
        .size wow_resume32, .-wow_resume32

/* int wow_call_handler(fn, a, b, c, d): chama um handler de SEH sem confiar
 * na convencao dele (cdecl ou stdcall): o esp volta pelo ebp. */
        .globl wow_call_handler
        .type wow_call_handler,@function
wow_call_handler:
        pushl %ebp
        movl %esp, %ebp
        pushl %ebx
        pushl %esi
        pushl %edi
        pushl 24(%ebp)
        pushl 20(%ebp)
        pushl 16(%ebp)
        pushl 12(%ebp)
        call *8(%ebp)
        leal -12(%ebp), %esp
        popl %edi
        popl %esi
        popl %ebx
        popl %ebp
        ret
        .size wow_call_handler, .-wow_call_handler

/* RaiseException(code, flags, n, args), stdcall: o CONTEXT e o de quem
 * chamou, ja com os 16 bytes de argumentos tirados (se o despacho mandar
 * continuar, volta logo depois da chamada). wow_raise(ctx, code, flags, n,
 * args) monta o resto (exc32.c). */
        .globl wow_RaiseException
        .type wow_RaiseException,@function
wow_RaiseException:
        pushl %ebp
        movl %esp, %ebp
        subl $0x2E0, %esp
        andl $-16, %esp
        movl %edi, 0x9C(%esp)
        movl %esi, 0xA0(%esp)
        movl %ebx, 0xA4(%esp)
        movl %edx, 0xA8(%esp)
        movl %ecx, 0xAC(%esp)
        movl %eax, 0xB0(%esp)
        movl 0(%ebp), %eax
        movl %eax, 0xB4(%esp)     /* ebp de quem chamou */
        movl 4(%ebp), %eax
        movl %eax, 0xB8(%esp)     /* eip: o retorno */
        leal 24(%ebp), %eax
        movl %eax, 0xC4(%esp)     /* esp depois do ret 16 */
        pushfl
        popl %eax
        movl %eax, 0xC0(%esp)
        movl %esp, %eax
        pushl 20(%ebp)
        pushl 16(%ebp)
        pushl 12(%ebp)
        pushl 8(%ebp)
        pushl %eax
        call wow_raise            /* volta: excecao nao tratada ja encerrou */
        movl %ebp, %esp
        popl %ebp
        ret $16
        .size wow_RaiseException, .-wow_RaiseException

/* RtlCaptureContext(CONTEXT*), stdcall: registros de quem chamou. */
        .globl wow_RtlCaptureContext
        .type wow_RtlCaptureContext,@function
wow_RtlCaptureContext:
        pushl %eax
        movl 8(%esp), %eax
        movl %edi, 0x9C(%eax)
        movl %esi, 0xA0(%eax)
        movl %ebx, 0xA4(%eax)
        movl %edx, 0xA8(%eax)
        movl %ecx, 0xAC(%eax)
        popl 0xB0(%eax)
        movl %ebp, 0xB4(%eax)
        pushl (%esp)
        popl 0xB8(%eax)
        leal 8(%esp), %ecx
        movl %ecx, 0xC4(%eax)
        movl 0xAC(%eax), %ecx
        pushfl
        popl 0xC0(%eax)
        movl $CS32, 0xBC(%eax)
        movl $DS32, 0xC8(%eax)
        movl $0x10007, 0(%eax)
        movl 0xB0(%eax), %eax
        ret $4
        .size wow_RtlCaptureContext, .-wow_RtlCaptureContext

        .section .note.GNU-stack,"",@progbits
