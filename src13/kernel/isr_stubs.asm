; isr_stubs.asm - excecoes 0..31 em long mode.
; Frame (endereco baixo primeiro): rdi, rsi, rbp, rbx, rdx, rcx, rax,
;   int_no, err_code, rip, cs, rflags, rsp, ss.
; Excecoes COM error code: 8, 10, 11, 12, 13, 14, 17.

bits 64
section .bss
global isr_exc_r12
isr_exc_r12: resq 4   ; r12, r13, r14, r15 da ultima excecao
section .text
extern isr_dispatch

%macro ISR_NOERR 1
global isr%1_stub
isr%1_stub:
  push qword 0
  push qword %1
  jmp isr_common
%endmacro

%macro ISR_ERR 1
global isr%1_stub
isr%1_stub:
  ; Sem codigo de erro (interrupcao externa de INTA torto, ou int n): ai
  ; [rsp] = RIP, [rsp+8] = CS, um seletor (< 0x100), e [rsp+16] = RFLAGS.
  ; Com codigo de erro [rsp+8] = RIP e [rsp+16] = CS. O RIP tambem fica
  ; abaixo de 0x100 num salto a NULL (#PF do prog_null_jump, isr.c): quem
  ; decide e o bit 1 de [rsp+16], sempre 1 no RFLAGS e 0 no CS (todos os
  ; seletores de codigo, 0x08/0x10/0x18, tem RPL 0). Sem isto o #PF de um
  ; ponteiro de funcao NULL saia como interrupcao, o iretq voltava com o
  ; quadro torto e o sistema inteiro caia (14/12/2026). Sem codigo de erro:
  ; empilha um 0 no lugar e marca o numero com 0x100 (isr.c trata como
  ; interrupcao, nunca como a excecao).
  cmp qword [rsp + 8], 0x100
  jae .tem
  test byte [rsp + 16], 2
  jz .tem
  push qword 0
  push qword (%1 + 0x100)
  jmp isr_common
.tem:
  push qword %1
  jmp isr_common
%endmacro

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_NOERR 21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_NOERR 29
ISR_NOERR 30
ISR_NOERR 31

global isr_common
isr_common:
  push rax
  push rcx
  push rdx
  push rbx
  push rbp
  push rsi
  push rdi
  ; r8-r11 sao caller-saved: o C do handler pode usa-los. Sem isto um IRQ
  ; no meio de um programa (ou a preempcao do WIN) estragava esses registros.
  push r8
  push r9
  push r10
  push r11
  ; r12-r15 nao vao no frame (o C os preserva), mas o CRASH.LOG precisa
  ; deles: o codigo que falhou costuma guardar ali o ponteiro da vez (o
  ; t do kt_futex_wait em r14, CRASH.LOG de 30/11/2026).
  mov [rel isr_exc_r12], r12
  mov [rel isr_exc_r12 + 8], r13
  mov [rel isr_exc_r12 + 16], r14
  mov [rel isr_exc_r12 + 24], r15
  mov rdi, rsp
  mov rbx, rsp
  and rsp, -16
  call isr_dispatch
  mov rsp, rbx
  test rax, rax
  jnz .fault
  pop r11
  pop r10
  pop r9
  pop r8
  pop rdi
  pop rsi
  pop rbp
  pop rbx
  pop rdx
  pop rcx
  pop rax
  add rsp, 16
  iretq

; isr_dispatch devolveu a entrada de falhas do programa (k_fault_entry): pula
; para ela como numa chamada, rdi = frame (fica intacto acima da nova pilha;
; rbx/rbp/r8-r11 originais estao nele, r12-r15 e os xmm nao foram tocados),
; rsi = CR2 (o isr_dispatch devolve isr_ret_t em rax:rdx). A pilha nova
; comeca 512 bytes abaixo do frame (o que havia ali era o proprio
; isr_dispatch). RFLAGS volta ao do programa (IF inclusive).
.fault:
  mov rdi, rsp
  mov rsi, rdx
  lea rsp, [rdi - 512]
  and rsp, -16
  push qword [rdi + 15*8]
  popfq
  push qword 0
  jmp rax
