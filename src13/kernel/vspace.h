/* vspace.h - Espaco de enderecos proprio para cada EXE do Windows de base fixa
 * (o que o Windows faz com todo processo). Ver vspace.c. */
#pragma once
#include <stdint.h>

/* Mapeia [addr, addr+size) da janela baixa (WINE_LOW_START..WINE_LOW_END,
 * wine.h) em quadros novos e zerados, so no espaco do pid (criado na primeira
 * vez). 1 = ok, 0 = sem memoria, faixa fora da janela ou ja mapeada. */
int vs_map(uint32_t pid, uint32_t addr, uint32_t size);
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
