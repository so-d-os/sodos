/* vspace.h - Espaco de enderecos proprio para cada EXE do Windows de base fixa
 * (o que o Windows faz com todo processo). Ver vspace.c. */
#pragma once
#include <stdint.h>

/* Janela alta: EXE x64 sem relocacoes com base 0x100000000 (todo EXE de 64
 * bits do Free Pascal: fpc, ppcx64, lazarus). O hm comecava justamente ali,
 * entao o k_hmalloc_at nunca entregava esse endereco. Agora o mm.c deixa a RAM
 * fisica desta faixa fora das arenas e cada processo que pede ve ali quadros
 * proprios, como na janela baixa: a IDE, o fpc e o ppcx64 rodam juntos com a
 * mesma base. 64 MB: o lazarus.exe 4.8 tem 34 MB de imagem. A faixa nao pode
 * passar do GB 4 (um PD so por espaco). */
#define VS_HI_START 0x100000000ull
#define VS_HI_END   0x104000000ull

/* Mapeia [addr, addr+size) da janela baixa (WINE_LOW_START..WINE_LOW_END,
 * wine.h) ou da alta (VS_HI_START..VS_HI_END) em quadros novos e zerados, so
 * no espaco do pid (criado na primeira vez). 1 = ok, 0 = sem memoria, faixa
 * fora das janelas ou ja mapeada. */
int vs_map(uint32_t pid, uint64_t addr, uint64_t size);
/* Fim do processo: tira o espaco do pid (quadros devolvidos). */
void vs_free(uint32_t pid);
/* Quantos espacos existem agora. */
int vs_count(void);
/* Carrega na CPU cpu o CR3 do espaco do pid (o global se o pid nao tem
 * espaco). IRQs desligadas por quem chama (kthread.c, kt_vm_set). */
void vs_switch(int cpu, uint32_t pid);
/* As tabelas globais mudaram (kt_tlb_shootdown, vmem): os espacos copiam de
 * novo as entradas que espelham o global. */
void vs_global_changed(void);
/* PML4 global (kernel_entry.asm): quem mexe nas tabelas do kernel usa este,
 * nunca o CR3 da CPU, que pode ser o de um espaco. */
#define VS_KERNEL_PML4 0x1000ull
