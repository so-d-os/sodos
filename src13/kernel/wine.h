/*
 * wine.h - EXEs do Windows (PE32+) pelo WINE.DLL (wine/README.md).
 *
 * Opcional: SET WINE=1 liga. Sem a variavel (ou SET WINE=0) nada e carregado:
 * um .EXE do Windows nao roda e o shell diz para ligar o WINE. Com WINE=1 o
 * WINE.DLL so e carregado quando o primeiro EXE do Windows roda (de
 * PATHSODOS\DRV, depois D:\SODOS\DRV e Z:\SODOS\DRV) e fica carregado para os
 * proximos. SET WINE=0 descarrega na hora, ou quando o ultimo EXE do Windows
 * que esta rodando terminar.
 *
 * O WINE.DLL e uma DLL SOX2 que importa o KERNEL como qualquer programa de 64
 * bits. O mod_exec cria o processo (pid, pilha, argv) como para um .EXE SOX e
 * chama wine_ops.start(argc, argv) nele: argv[0] e o caminho do .EXE do
 * Windows. A imagem PE e tudo que o WINE.DLL aloca durante o programa sao do
 * pid dele e somem no fim, como num programa SOX.
 *
 * Enquanto uma thread do Windows roda, a base do GS e o TEB dela (kthread.c,
 * k_win_teb); TEB+0 e TEB+0x18 guardam a CPU e a tarefa para o kernel.
 */
#pragma once
#include <stdint.h>

#define WINE_ABI 1
#define WINE_SYM "wine_driver"
#define WINE_STACK (1024u * 1024u)    /* pilha da thread principal do EXE */
#define WINE_PATH_MAX 128

struct wine_ops {
  uint32_t abi;                       /* WINE_ABI */
  /* Entrada do processo (SysV, na pilha do programa). argv[0] = .EXE. */
  int (*start)(int argc, char** argv);
};

typedef const struct wine_ops* (*wine_entry_fn)(void);

/* ---- lado do kernel (kernel/wine.c) ---- */
/* 1 se o arquivo e um executavel PE (MZ + "PE\0\0"). */
int wine_is_pe(const char* path);
/* Entrada do WINE.DLL para um novo EXE do Windows (carrega se preciso).
 * 0 se WINE nao esta ligado ou o DLL nao foi achado (mod_last_error diz).
 * wine_entry_from: parent = pid de quem chamou o mod_exec; filho de um EXE do
 * Windows usa a mesma copia do WINE.DLL (TROCA WINE), assim como o filho em
 * paralelo cujo argv[1] o wine_note_spawn guardou. wine_entry = sem pai. */
void* wine_entry(void);
void* wine_entry_from(uint32_t parent, int argc, char** argv);
/* O EXE do Windows terminou (normal ou a forca). _pid: o pid dele (o
 * exec_release roda com o pid de quem chamou ja de volta). */
void wine_exec_done(void);
void wine_exec_done_pid(uint32_t pid);
/* k_win_launch_arg de um EXE do Windows: o filho "--wine-spawn=N" vai nascer
 * noutra tarefa do WIN e precisa da copia do WINE.DLL de quem pediu. */
void wine_note_spawn(const char* arg);
/* TROCA WINE (troca.c): carrega path (0 = o de sempre, PATHSODOS\DRV) numa
 * copia nova, que passa a ser a dos proximos EXEs. msg = resultado. 0 ok. */
int wine_swap(const char* path, char* msg, int max);
/* Copias carregadas, para o TROCA sem argumentos. Bytes escritos. */
int wine_estado(char* out, int max);
/* env.c chama quando WINE ou PATHSODOS mudam. */
void wine_env_changed(void);
/* Memoria sem processo dono do WINE.DLL (k_malloc_shared: secoes, pipes):
 * tem este dono para o KILLALL soltar tudo quando nao sobra EXE do Windows. */
#define WINE_SHARED_OWNER 0xFFFFFF00u
/* Cada copia k do WINE.DLL tem o proprio dono, WINE_SHARED_OWNER + 1 + k: a
 * memoria dela (o WINE32, o cache de imagens, as secoes) sai quando o ultimo
 * EXE da copia termina. Antes tudo era de WINE_SHARED_OWNER e so saia sem
 * nenhum EXE do Windows: com o Claude aberto, cada TROCA WINE deixava ~30 MB. */
#define WINE_SHARED_OWNER_LAST (WINE_SHARED_OWNER + 8u)
#define WINE_SHARED_IS(o) ((o) >= WINE_SHARED_OWNER && (o) <= WINE_SHARED_OWNER_LAST)
/* dono da memoria compartilhada pedida pelo processo pid (o da copia dele) */
uint32_t wine_shared_owner(uint32_t pid);
/* Sem EXE do Windows rodando: descarrega o WINE.DLL (o estado dele fica
 * limpo para o proximo) e solta a memoria compartilhada. 1 se fez. */
int wine_reset_if_idle(void);
/* KILL WINE (shell/cmd_kill.c): pids dos EXEs do Windows rodando (todas as
 * copias); quantos gravou em out. */
int wine_pids(uint32_t* out, int max);
/* TOP e KILL WINE: o EXE do Windows de cada pid (mod_exec grava o nome na
 * entrada; wine_pid_list devolve pids e nomes, "" se nao veio). */
void wine_pid_name(uint32_t pid, const char* path);
int wine_pid_list(uint32_t* pids, char (*names)[32], int max);
/* KILL WINE, depois de encerrar os EXEs: solta o WINE.DLL e a memoria
 * compartilhada e le o WINE.DLL do disco de novo (com SET WINE ligado).
 * -1 se ainda ha EXE do Windows rodando (nada feito). */
int wine_reload(char* msg, int max);
/* Para o comando WINE/diagnostico: 1 se o DLL esta na memoria. */
int wine_loaded(void);
/* REBOOT: o que cada thread do Windows esta esperando, na serial. */
void wine_dump_waits(void);
/* Processo pid terminou: o WINE.DLL solta o que guardava dele. */
void wine_pid_gone(uint32_t pid);

/* KUSER_SHARED_DATA: pagina fixa em 0x7FFE0000 de onde o codigo do Windows le
 * o relogio sem chamar ninguem (o runtime do Go, por exemplo). So existe
 * enquanto ha EXE do Windows rodando: alocada no primeiro, solta no ultimo.
 * O IRQ do timer atualiza (wine_tick) so se wine_kuser != 0. */
#define WINE_KUSER_ADDR 0x7FFE0000u
extern volatile uint8_t* wine_kuser;
void wine_tick(uint64_t ticks_ms);

/* EXE do Windows sem relocacoes (base fixa, tipicamente 0x400000): a imagem
 * tem de ficar nesse endereco. Cada processo que pede ganha um espaco de
 * enderecos proprio (vspace.c) em que WINE_LOW_START..WINE_LOW_END sao
 * quadros dele: varios EXEs de base fixa rodam juntos, como no Windows. A
 * tela em memoria do WIN sai da janela enquanto houver pedido (gfx_back_move,
 * visual.c). wine_low_alloc devolve addr ou 0; o bloco e do programa corrente
 * e volta sozinho quando ele termina. */
#define WINE_LOW_START 0x00110000u
#define WINE_LOW_END   0x009F0000u
/* Tambem atende a janela alta (VS_HI_START..VS_HI_END, vspace.h): EXE x64
 * de base fixa 0x100000000 (Free Pascal), um espaco proprio por processo. */
void* wine_low_alloc(uint64_t addr, uint64_t size);
void wine_low_release_pid(uint32_t pid);
int gfx_back_move(int to_heap);
