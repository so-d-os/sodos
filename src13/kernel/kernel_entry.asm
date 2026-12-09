; kernel_entry.asm - entra em long mode e chama kmain(BootInfo*).
;
; Contrato de entrada v1 (BIOS stage2 e futuro UEFI):
;   EBX = endereco fisico de struct BootInfo, com magic BOOTINFO_MAGIC
;   paging desligado, interrupcoes desligadas, A20 ligado
;   CS=0x08; DS=ES=FS=GS=SS=0x10; ESP=0x9FC00 alinhado a 16
;   DF limpo; EAX/ECX/EDX indefinidos
;
; O ponto de entrada continua sendo kernel_entry.  Qualquer carregador que
; respeite o contrato entrega o mesmo BootInfo ao mesmo kmain() 64 bits.
; Paginas de 2 MB, identidade, 4 GB: diretorios 0x3000 (GB 0), pd_gb12 (GB 1
; e GB 2, no .data do kernel) e 0x6000 (GB 3); ver mm.c.  GB 1/2 ficavam em
; 0x8000/0x9000, mas o smp.c copia o trampolim dos APs para 0x8000: 1-2 GB
; passavam a apontar para lixo (#PF em 0x40000000 no umalloc_aligned).  Tabelas em 0x1000/0x2000.  No GB 3
; o buraco PCI fica UC pelos MTRRs do firmware; o framebuffer Bochs em
; 0xE0000000 e o candidato 0xFD000000 ganham UC explicito. GDT em 0x4000.
; 0x8000-0x9FFF era o stage2; ele ja terminou quando chegamos aqui.
; BootInfo fica em 0x5000 e o mapa E820 em 0x5200; nada aqui os sobrescreve.

bits 32
section .text
global kernel_entry
extern kmain

kernel_entry:
    test ebx, ebx
    jz .no_bootinfo
    cmp dword [ebx], 0x53444F53
    jne .no_bootinfo
    mov ebp, ebx          ; cpuid abaixo clobbera EBX; EBP preserva BootInfo

    mov dx, 0x3F8
    mov al, 'P'
    out dx, al

    mov ecx, 8                    ; marca 8 azul: kernel_entry (32 bits)
    mov edx, 0x0000FF
    call boot_mark32

    mov eax, 0x80000000
    cpuid
    cmp eax, 0x80000001
    jb .no64
    mov eax, 0x80000001
    cpuid
    test edx, 1 << 29
    jz .no64

    xor eax, eax
    mov edi, 0x1000
    mov ecx, (4096 * 3) / 4
    rep stosd

    mov dword [0x1000], 0x2003
    mov dword [0x1004], 0
    mov dword [0x2000], 0x3003
    mov dword [0x2004], 0

    mov ecx, 512
    mov eax, 0x83
    mov edi, 0x3000
.fill:
    mov [edi], eax
    mov dword [edi+4], 0
    add eax, 0x200000
    add edi, 8
    loop .fill

    ; 1 GB..3 GB: pd_gb12 (dois diretorios contiguos, 1024 entradas).
    mov ecx, 1024
    mov eax, 0x40000083
    mov edi, pd_gb12
.fill12:
    mov [edi], eax
    mov dword [edi+4], 0
    add eax, 0x200000
    add edi, 8
    loop .fill12
    mov eax, pd_gb12 + 3
    mov dword [0x2008], eax
    mov dword [0x200C], 0
    mov eax, pd_gb12 + 0x1000 + 3
    mov dword [0x2010], eax
    mov dword [0x2014], 0

    ; 3 GB..4 GB: identidade inteira (RAM abaixo do buraco PCI em notebooks)
    ; e o LFB (16 MB em 0xE0000000 e em 0xFD000000) marcado UC por cima.
    ; Sem isto o win le 0xE0000000 e toma page fault.
    mov ecx, 512
    mov eax, 0xC0000083
    mov edi, 0x6000
.fill3:
    mov [edi], eax
    mov dword [edi+4], 0
    add eax, 0x200000
    add edi, 8
    loop .fill3
    mov dword [0x2018], 0x6003
    mov dword [0x201C], 0

    mov ecx, 8
    mov eax, 0xE000009B
    mov edi, 0x6000 + 256*8
.fb_e:
    mov [edi], eax
    mov dword [edi+4], 0
    add eax, 0x200000
    add edi, 8
    loop .fb_e

    mov ecx, 8
    mov eax, 0xFD00009B
    mov edi, 0x6000 + 488*8
.fb_fd:
    mov [edi], eax
    mov dword [edi+4], 0
    add eax, 0x200000
    add edi, 8
    loop .fb_fd

    ; Framebuffer entregue pelo carregador (GOP via GRUB): pode estar em
    ; qualquer lugar (0xD0000000 numa AMD, BAR alto acima de 4 GB...).
    ; Mapeia 64 MB a partir de fb_addr, write-combining (PAT 1 = WC abaixo).
    ; GB 0..3 usam os diretorios 0x3000/pd_gb12/pd_gb12+0x1000/0x6000; acima, 0x7000.
    ; Acima de 512 GB (fora do PML4[0]): PML4[n] -> pdpt_fb -> pd_fb. Ex.: a
    ; RX 570 com "Above 4G Decoding" (ReBAR) da placa ASUS B650 poe a VRAM em
    ; 0xFC10000000 (~1 TB); sem este mapa o fbcon_init escrevia na tela antes
    ; do idt_init, o #PF virava triple fault e o PC reiniciava.
    mov eax, [ebp + 56]
    mov edx, [ebp + 60]
    mov ecx, eax
    or ecx, edx
    jz .fbi_done
    cmp edx, 0x80                 ; >= 512 GB: fora do PML4[0]
    jb .fbi_low
    cmp edx, 0x10000              ; >= 256 TB: fora dos 48 bits; sem tela
    jb .fbi_high
    mov dword [ebp + 56], 0       ; fb_addr = 0: o fbcon nao toca (melhor que
    mov dword [ebp + 60], 0       ; um triple fault)
    jmp .fbi_done
.fbi_high:
    mov ecx, edx
    shr ecx, 7                    ; indice no PML4 (addr >> 39), 1..511
    mov dword [0x1000 + ecx*8], pdpt_fb + 3
    mov dword [0x1004 + ecx*8], 0
    mov ecx, eax
    shr ecx, 30
    mov esi, edx
    and esi, 0x7F
    shl esi, 2
    or ecx, esi                   ; (addr >> 30) & 511: indice no pdpt_fb
    mov dword [pdpt_fb + ecx*8], pd_fb + 3
    mov dword [pdpt_fb + ecx*8 + 4], 0
    mov edi, pd_fb
    jmp .fbi_map
.fbi_low:
    mov ecx, eax
    shr ecx, 30
    mov esi, edx
    shl esi, 2
    or ecx, esi                   ; ECX = indice no PDPT (GB)
    mov edi, 0x3000
    test ecx, ecx
    jnz .fbi_not0
    cmp eax, 0x10000000           ; abaixo de 256 MB: memoria do kernel, nao vira WC
    jb .fbi_done
    jmp .fbi_map
.fbi_not0:
    mov edi, pd_gb12
    cmp ecx, 1
    je .fbi_map
    mov edi, pd_gb12 + 0x1000
    cmp ecx, 2
    je .fbi_map
    mov edi, 0x6000
    cmp ecx, 3
    je .fbi_map
    push eax
    push ecx
    xor eax, eax
    mov edi, 0x7000
    mov ecx, 1024
    rep stosd
    pop ecx
    pop eax
    mov edi, 0x7000
    mov dword [0x2000 + ecx*8], 0x7003
    mov dword [0x2004 + ecx*8], 0
.fbi_map:
    mov esi, eax
    shr esi, 21
    and esi, 511                  ; primeira entrada no diretorio
    and eax, 0xFFE00000
    or eax, 0x8B                  ; P | RW | PWT | PS -> PAT 1 (WC)
    mov ecx, 32
.fbi_loop:
    cmp esi, 512
    jae .fbi_done
    mov [edi + esi*8], eax
    mov [edi + esi*8 + 4], edx
    add eax, 0x200000
    inc esi
    loop .fbi_loop
.fbi_done:

    ; PAT: entrada 1 (PWT=1, PCD=0) vira write-combining; o resto e o padrao.
    ; So o framebuffer acima usa PWT sozinho.
    mov ecx, 0x277
    mov eax, 0x00070106
    mov edx, 0x00070406
    wrmsr

    ; GDT: nulo, codigo 64 (0x08), dados (0x10)
    mov dword [0x4000], 0
    mov dword [0x4004], 0
    mov dword [0x4008], 0x00000000
    mov dword [0x400C], 0x00209A00
    mov dword [0x4010], 0x00000000
    mov dword [0x4014], 0x00009200
    mov word  [0x4100], 23
    mov dword [0x4102], 0x4000

    ; CR4: PAE, OSFXSR e OSXMMEXCPT (SSE para programas; o kernel e -mno-sse).
    ; CR0: MP=1, EM=0, TS=0, NE=1. Todo x86-64 tem SSE2.
    mov eax, cr4
    or eax, (1 << 5) | (1 << 9) | (1 << 10)
    mov cr4, eax
    mov eax, cr0
    and eax, ~((1 << 2) | (1 << 3))
    or eax, (1 << 1) | (1 << 5)
    mov cr0, eax
    fninit

    ; AVX para programas (LLAMA): CR4.OSXSAVE e XCR0 = x87|SSE|AVX, so se o
    ; CPU tem XSAVE e AVX (CPUID.1:ECX bits 26 e 28).  O kernel nao usa AVX e o
    ; escalonador e cooperativo, entao nao ha xsave na troca de tarefa.
    mov eax, 1
    cpuid
    and ecx, (1 << 26) | (1 << 28)
    cmp ecx, (1 << 26) | (1 << 28)
    jne .no_avx
    mov eax, cr4
    or eax, (1 << 18)
    mov cr4, eax
    xor ecx, ecx
    xgetbv
    or eax, 7
    xsetbv
.no_avx:

    ; CR4.FSGSBASE (bit 16): rdfsbase/wrfsbase trocam a base do FS (TLS) sem
    ; MSR. Numa VM o wrmsr/rdmsr da base saem para o emulador, e o port troca
    ; o FS a cada troca de thread (sodos_tls.c) e o kernel a cada troca de
    ; tarefa (module.c): ~10% da CPU com o Firefox no QEMU/WSL2. So se o CPU
    ; tem a instrucao (CPUID.(EAX=7,ECX=0):EBX bit 0).
    xor eax, eax
    cpuid
    cmp eax, 7
    jb .no_fsgsbase
    mov eax, 7
    xor ecx, ecx
    cpuid
    test ebx, 1
    jz .no_fsgsbase
    mov eax, cr4
    or eax, (1 << 16)
    mov cr4, eax
.no_fsgsbase:

    mov ecx, 9                    ; marca 9 amarela: tabelas prontas, vai ligar a paginacao
    mov edx, 0xFFFF00
    call boot_mark32

    mov eax, 0x1000
    mov cr3, eax

    lgdt [0x4100]

    mov ecx, 0xC0000080
    rdmsr
    or eax, 1 << 8
    wrmsr

    mov eax, cr0
    or eax, 0x80000000
    mov cr0, eax

    jmp 0x08:lm_entry

.no_bootinfo:
    mov dx, 0x3F8
    mov al, 'B'
    out dx, al
.no_bootinfo_hang:
    cli
    hlt
    jmp .no_bootinfo_hang

.no64:
    mov dx, 0x3F8
    mov al, 'N'
    out dx, al
.no64_hang:
    cli
    hlt
    jmp .no64_hang

bits 64
lm_entry:
    mov ax, 0x10
    mov ss, ax
    mov ds, ax
    mov es, ax
    xor ax, ax
    mov fs, ax
    mov gs, ax

    mov rsp, 0x9FC00
    cld

    mov dx, 0x3F8
    mov al, 'L'
    out dx, al

    mov edi, 10                   ; marca 10 verde: long mode do kernel
    mov esi, 0x00FF00
    call boot_mark

    mov edi, ebp          ; RDI = BootInfo* (zero-extend de EBP)
    call kmain

.hang:
    cli
    hlt
    jmp .hang

; ---------------------------------------------------------------------------
; Marcas de progresso do boot: um quadrado 32x32 na linha do topo da tela, na
; posicao n (x = 8 + 40*n). Sem serial no PC real, uma foto da tela mostra a
; ultima etapa que rodou. boot_mark_fb/pitch vem do efistub (GOP) ou do
; multiboot_entry (tag de framebuffer); 0 = sem marcas (BIOS, QEMU sem GOP).
;   boot_mark32: ECX = n, EDX = cor. 32 bits sem paginacao: so se o
;                framebuffer estiver abaixo de 4 GB. Preserva tudo.
;   boot_mark:   void boot_mark(int n, uint32_t cor), 64 bits (SysV).
; ---------------------------------------------------------------------------
bits 32
global boot_mark32
boot_mark32:
    pushad
    cmp dword [boot_mark_fb + 4], 0
    jne .out
    mov edi, [boot_mark_fb]
    test edi, edi
    jz .out
    mov ebx, [boot_mark_pitch]
    test ebx, ebx
    jz .out
    imul ecx, ecx, 160
    add ecx, 32
    add edi, ecx
    lea eax, [ebx * 8]
    add edi, eax
    mov esi, 32
.row:
    push edi
    mov ecx, 32
    mov eax, edx
    rep stosd
    pop edi
    add edi, ebx
    dec esi
    jnz .row
.out:
    popad
    ret

bits 64
global boot_mark
boot_mark:
    mov rax, [rel boot_mark_fb]
    test rax, rax
    jz .out
    mov r8d, [rel boot_mark_pitch]
    test r8d, r8d
    jz .out
    imul edi, edi, 160
    add edi, 32
    add rax, rdi
    lea r9, [r8 * 8]
    add rax, r9
    mov r10d, 32
.row:
    mov r11, rax
    mov ecx, 32
.px:
    mov [r11], esi
    add r11, 4
    dec ecx
    jnz .px
    add rax, r8
    dec r10d
    jnz .row
.out:
    ret

; Diretorios de pagina de GB 1 e GB 2. No .data (nao no .bss): o kmain zera o
; BSS depois que a paginacao ja usa estas tabelas.
section .data
align 8
global boot_mark_fb
global boot_mark_pitch
boot_mark_fb:    dq 0
boot_mark_pitch: dd 0
align 4096
pd_gb12:
    times 1024 dq 0

; PDPT e diretorio do framebuffer acima de 512 GB (ver .fbi_high). Tambem no
; .data pelo mesmo motivo.
align 4096
pdpt_fb:
    times 512 dq 0
pd_fb:
    times 512 dq 0
