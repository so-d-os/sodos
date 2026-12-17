/* svm-enter.S - copia do src13/wsl/vmm/svm.S para o acelerador sodosvm do
 * QEMU (target/i386/sodosvm). O struct svm_regs do sodosvm-all.c tem os
 * mesmos deslocamentos do vcpu_regs do wsl/vmm/vmm.h. Mudou um, mude o outro. */
/* svm.S - Entra na VM (VMRUN) e volta. Ver struct vcpu_regs em vmm.h.
 *
 * Com GIF=0 (CLGI) do comeco ao fim: nenhuma interrupcao do host entra no
 * meio da troca de FPU/XCR0 nem entre o VMLOAD e o VMRUN. A interrupcao que
 * fez a VM sair (INTR) e atendida pelo SODOS logo depois do STGI.
 *
 * VMRUN guarda/restaura so parte do estado do host (RSP, RAX, RFLAGS, CRs,
 * EFER, segmentos basicos). FS/GS/TR/LDTR, KernelGSBase, STAR/LSTAR e
 * SYSENTER vao pelo VMSAVE/VMLOAD numa pagina do host; os registradores
 * gerais da VM ficam em regs->gpr; a FPU/SSE/AVX de cada lado em areas
 * XSAVE proprias (a VM pode ter outro XCR0).
 *
 * Devolve 0 (a VM rodou e saiu) ou 1: regs->kick ja estava ligado depois do
 * CLGI (outra vCPU pos uma interrupcao para esta) e a VM nem entrou. Com
 * GIF=0 o IPI que acompanha o kick fica pendente e faz o VMRUN sair na hora,
 * entao o kick nunca se perde entre o C e o VMRUN.
 *
 * O MSR VM_HSAVE_PA e regravado a cada entrada: outro WSL.EXE na mesma CPU
 * (uma VM de teste e o servico) gravava o dele, e esta VM salvava o host na
 * pagina do outro, liberada quando ele saia. Se era de outro, o TLB da VM
 * tambem e limpo (o mesmo ASID com outra NPT). */
	.text
	.globl sodosvm_svm_enter
	.type sodosvm_svm_enter, @function
sodosvm_svm_enter:
	push %rbx
	push %rbp
	push %r12
	push %r13
	push %r14
	push %r15
	push %rdi
	clgi
	cmpq $0, 224(%rdi)
	jne 9f
	mov $0xC0010117, %ecx
	rdmsr
	shl $32, %rdx
	or %rdx, %rax
	cmp 232(%rdi), %rax
	je 5f
	mov 232(%rdi), %rax
	mov %rax, %rdx
	shr $32, %rdx
	wrmsr
	mov 128(%rdi), %rax
	movb $1, 0x5C(%rax)
5:

	cmpq $0, 176(%rdi)
	je 1f
	mov 152(%rdi), %r8
	mov $-1, %eax
	mov $-1, %edx
	xsave64 (%r8)
	mov 160(%rdi), %rax
	mov %rax, %rdx
	shr $32, %rdx
	xor %ecx, %ecx
	xsetbv
	mov 144(%rdi), %r8
	mov $-1, %eax
	mov $-1, %edx
	xrstor64 (%r8)
	jmp 2f
1:	mov 152(%rdi), %r8
	fxsave64 (%r8)
	mov 144(%rdi), %r8
	fxrstor64 (%r8)
2:
	mov 136(%rdi), %rax
	vmsave %rax
	mov 128(%rdi), %rax
	vmload %rax
	mov 8(%rdi), %rcx
	mov 16(%rdi), %rdx
	mov 24(%rdi), %rbx
	mov 40(%rdi), %rbp
	mov 48(%rdi), %rsi
	mov 64(%rdi), %r8
	mov 72(%rdi), %r9
	mov 80(%rdi), %r10
	mov 88(%rdi), %r11
	mov 96(%rdi), %r12
	mov 104(%rdi), %r13
	mov 112(%rdi), %r14
	mov 120(%rdi), %r15
	mov 56(%rdi), %rdi
	vmrun %rax

	/* #VMEXIT: rsp/rax/rflags do host de volta; o resto e da VM */
	push %rdi
	mov 8(%rsp), %rdi
	mov %rcx, 8(%rdi)
	mov %rdx, 16(%rdi)
	mov %rbx, 24(%rdi)
	mov %rbp, 40(%rdi)
	mov %rsi, 48(%rdi)
	mov %r8, 64(%rdi)
	mov %r9, 72(%rdi)
	mov %r10, 80(%rdi)
	mov %r11, 88(%rdi)
	mov %r12, 96(%rdi)
	mov %r13, 104(%rdi)
	mov %r14, 112(%rdi)
	mov %r15, 120(%rdi)
	pop %rcx
	mov %rcx, 56(%rdi)
	mov 128(%rdi), %rax
	vmsave %rax
	mov 136(%rdi), %rax
	vmload %rax

	cmpq $0, 176(%rdi)
	je 3f
	/* o XCR0 que a VM deixou: o XSETBV dela e interceptado (vmm.c guarda o
	 * valor em guest_xcr0), mas o SVM do QEMU TCG nao intercepta e o XSAVE
	 * abaixo com o XCR0 velho deixava o XRSTOR da entrada seguinte em #GP */
	xor %ecx, %ecx
	xgetbv
	shl $32, %rdx
	or %rdx, %rax
	mov %rax, 160(%rdi)
	mov 144(%rdi), %r8
	mov $-1, %eax
	mov $-1, %edx
	xsave64 (%r8)
	mov 168(%rdi), %rax
	mov %rax, %rdx
	shr $32, %rdx
	xor %ecx, %ecx
	xsetbv
	mov 152(%rdi), %r8
	mov $-1, %eax
	mov $-1, %edx
	xrstor64 (%r8)
	jmp 4f
3:	mov 144(%rdi), %r8
	fxsave64 (%r8)
	mov 152(%rdi), %r8
	fxrstor64 (%r8)
4:
	stgi
	xor %eax, %eax
8:	pop %rdi
	pop %r15
	pop %r14
	pop %r13
	pop %r12
	pop %rbp
	pop %rbx
	ret
9:	stgi
	mov $1, %eax
	jmp 8b
	.size sodosvm_svm_enter, .-sodosvm_svm_enter
	.section .note.GNU-stack,"",@progbits
