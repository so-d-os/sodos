/* vmx.S - Entra na VM Intel VT-x (VMLAUNCH/VMRESUME) e volta. Ver struct
 * vcpu_regs em vmm.h; o VMCS ja e o corrente nesta CPU (vmx.c).
 *
 * Interrupcoes do host desligadas (cli) do comeco ao fim, como o CLGI do
 * svm.S: a saida por interrupcao externa deixa a interrupcao pendente no
 * APIC, e o SODOS a atende no popfq do fim. A saida da VM restaura do VMCS
 * CR0/CR3/CR4, segmentos, FS/GS base, TR, GDTR/IDTR (com limite 0xFFFF:
 * aqui volta o limite certo), SYSENTER, EFER e PAT, e poe RSP no ponto do
 * vmwrite abaixo e RFLAGS em 2. Os registradores gerais da VM ficam em
 * regs->gpr (o RSP da VM fica no VMCS: vmx.c copia gpr[4]), a FPU de cada
 * lado em areas XSAVE proprias, como no svm.S.
 *
 * Devolve 0 se a VM rodou e saiu, 1 se VMLAUNCH/VMRESUME falhou. */
	.text
	.globl vmx_enter
	.type vmx_enter, @function
vmx_enter:
	push %rbx
	push %rbp
	push %r12
	push %r13
	push %r14
	push %r15
	pushfq
	cli
	push %rdi
	sgdt 192(%rdi)
	sidt 208(%rdi)

	/* FPU: a do host sai, a da VM entra */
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
	/* onde a saida volta: esta pilha (topo = regs) e vmx_exit */
	mov $0x6C14, %rax
	vmwrite %rsp, %rax
	lea vmx_exit(%rip), %rdx
	mov $0x6C16, %rax
	vmwrite %rdx, %rax

	cmpq $0, 184(%rdi)	/* launched? (os mov abaixo nao mexem nas flags) */
	mov 0(%rdi), %rax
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
	je 3f
	vmresume
	jmp 4f
3:	vmlaunch
4:	/* falhou: a pilha esta como antes (topo = regs) */
	mov (%rsp), %rdi
	mov $1, %r12d
	jmp 5f

	.globl vmx_exit
vmx_exit:
	push %rdi		/* rdi da VM; regs logo abaixo */
	mov 8(%rsp), %rdi
	mov %rax, 0(%rdi)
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
	xor %r12d, %r12d
5:
	lgdt 192(%rdi)
	lidt 208(%rdi)

	/* FPU: a da VM sai, a do host volta */
	cmpq $0, 176(%rdi)
	je 6f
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
	jmp 7f
6:	mov 144(%rdi), %r8
	fxsave64 (%r8)
	mov 152(%rdi), %r8
	fxrstor64 (%r8)
7:
	mov %r12d, %eax
	pop %rdi
	popfq
	pop %r15
	pop %r14
	pop %r13
	pop %r12
	pop %rbp
	pop %rbx
	ret
	.size vmx_enter, .-vmx_enter
	.section .note.GNU-stack,"",@progbits
