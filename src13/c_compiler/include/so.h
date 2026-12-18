/* so.h - Funcoes do kernel (import "KERNEL", ver kexports.c) e de DLL.
 * k_* seguem o kernel: edi, esi, edx, ecx, r8d, r9d. As outras funcoes
 * deste compilador recebem os argumentos na pilha, de 4 em 4 bytes. */
#ifndef _SO_H
#define _SO_H

/* console */
void k_putc(int c);
void k_write(const char* s, int n);
/* Depuracao: escreve direto na serial (sem console/VGA). */
void k_dbg(const char* s, int n);
/* Linha no log do sistema (Ctrl+F12), com a hora, fora do console do
 * programa: void k_syslog(const char* s). Build 518 ou mais novo: procure com
 * k_dl_sym(0, "k_syslog", 0). */
void k_puts(const char* s);
int k_getc(void);
/* Nao espera: -1 se nao ha tecla. Para jogos e lacos com k_ms(). */
int k_trygetc(void);
int k_readline(char* buf, int max);
void k_clear(void);
/* Cede o turno as outras tarefas do SO (WIN, HTTPD). Ponto de cooperacao
 * para threads de usuario e lacos de espera. */
void k_yield(void);

/* arquivos: "D:NOME.EXT", "NOME.EXT" ou pasta "D:\\temp\\net\\NOME.EXT" */
int k_fsize(const char* path);
int k_fload(const char* path, char* buf, int max);
/* Le len bytes a partir de offset. Devolve quantos leu, ou <0. */
int k_fread(const char* path, unsigned offset, char* buf, int len);
int k_fsave(const char* path, const char* data, int size);
int k_flist(int letter, char* out, int max);
/* Lista pasta: linhas "NOME" ou "NOME\\" (dir), separadas por \\n. <0 erro. */
int k_dirlist(const char* path, char* out, int max);
void k_pwd(char* out, int max);
int k_chdir(const char* path);
int k_drive(void);
int k_set_drive(int letter);
/* Unidade de onde o .EXE atual foi carregado ('C', 'D', ...; 0 = nenhuma). */
int k_exe_drive(void);

/* Uma entrada de pasta. date/time no formato FAT (0 = sem data):
 * dia = date & 31, mes = (date >> 5) & 15, ano = 1980 + (date >> 9);
 * hora = time >> 11, minuto = (time >> 5) & 63. */
struct k_dirent {
  char name[32];
  unsigned size;
  unsigned short date;
  unsigned short time;
  unsigned char dir;
  unsigned char pad[3];
};
/* Pasta "U:\\SRC": quantas entradas (sem . e ..); -1 se nao e pasta. */
int k_dir(const char* path, struct k_dirent* out, int max);
/* Como k_dir, com o nome longo inteiro (ate 255; k_dirent corta em 31 e
 * devolve o apelido 8.3). Kernels de 2026-11-20 em diante. */
struct k_direntl {
  char name[256];
  unsigned size;
  unsigned short date;
  unsigned short time;
  unsigned char dir;
  unsigned char pad[3];
};
int k_dir_long(const char* path, struct k_direntl* out, int max);
/* Um arquivo ou pasta so (nome longo, tamanho, data) com uma busca, sem
 * listar a pasta inteira. 0 achou; -1 nao. Kernels de 2026-11-22 em diante. */
int k_dir_entry(const char* path, struct k_direntl* out);
/* Ambiente do sistema (SET NOME=valor, o mesmo do prompt e do AUTOEXEC.BAT).
 * k_getenv copia o valor para out e devolve o tamanho; -1 se nao existe.
 * k_setenv com val vazio apaga. 0 ok. */
int k_getenv(const char* name, char* out, int max);
int k_setenv(const char* name, const char* val);
/* Apaga arquivo (aceita * e ?): 0, ou quantos com * e ?. -1 nao achou,
 * -3 e pasta, -4 somente leitura, -5 unidade sem apagar, -2 invalido. */
int k_fdelete(const char* path);
/* Renomeia/move no mesmo disco FAT sem copiar os dados. 0 ok, -1 nao existe,
 * -2 invalido/sem lugar, -3 destino e pasta, -5 unidade sem rename,
 * -6 outra unidade, -7 pasta para outra pasta (-5/-6/-7: copiar). */
int k_frename(const char* from, const char* to);
/* 0 ok; mkdir 1 = ja existe; rmdir -2 = nao vazia, -3 = nao e pasta. */
int k_mkdir(const char* path);
int k_rmdir(const char* path);
/* Espaco em KB de um disco FAT; -1 se nao for. */
int k_dfree(int letter, unsigned* total_kb, unsigned* free_kb);
/* Mascara das unidades montadas: bit 0 = A:, bit 1 = B:, ... */
unsigned k_drive_mask(void);

/* tela de texto 80x25: celulas caractere | cor << 8 (cor = fundo << 4 | frente).
 * -1 no WIN ou com a saida desviada: ai so ha k_putc. */
int k_vput(int row, int col, const unsigned short* cells, int n);
/* cursor na linha/coluna; row < 0 esconde */
void k_cursor(int row, int col);
/* Forma da seta do mouse sobre a janela do programa no WIN (com foco e o
 * mouse na area dela). int k_gui_cursor(int forma), build 497 em diante:
 * procure com k_dl_sym(0, "k_gui_cursor", 0). */
#define SETA_NORMAL 0
#define SETA_HORIZ 1   /* <-> (mudar a largura) */
#define SETA_VERT 2    /* mudar a altura */
#define SETA_NOSE 3    /* diagonal: canto de cima a esquerda */
#define SETA_NESO 4    /* diagonal: canto de cima a direita */
#define SETA_MOVER 5
#define SETA_TEXTO 6
/* Tamanho da tela de celulas (k_vput usa o passo cols). 80x25 no DOS; numa
 * janela do Command do WIN, depois desta chamada a grade segue o tamanho da
 * janela e cada mudanca chega a k_getc/k_trygetc como KEY_RESIZE.
 * 0 ok; -1 sem tela de celulas (preenche 80x25 mesmo assim). */
int k_textsize(int* cols, int* rows);
#ifndef KEY_RESIZE
#define KEY_RESIZE 0x1F0
#endif
/* Desenho do caractere ch na tela de texto: 16 bytes, um por linha, bit 7 a
 * esquerda. Vale para ch em toda a tela, inclusive o que ja esta escrito.
 * 0 ok; -1 ch invalido. k_font_set tambem da -1 no WIN ou com a saida desviada.
 * k_font_reset volta todos ao padrao; o kernel tambem faz isso quando o
 * programa que mudou a fonte termina. */
int k_font_get(int ch, unsigned char* glyph);
int k_font_set(int ch, const unsigned char* glyph);
void k_font_reset(void);
/* 0: o bit 7 da cor deixa de piscar e da fundo claro (cores 8-15). 1: volta a
 * piscar; o kernel tambem faz isso quando o programa termina. -1 no WIN. */
int k_blink(int on);

/* memoria do programa (liberada sozinha quando ele termina) */
void* k_malloc(unsigned n);
/* Kernel novo: endereco multiplo de align (potencia de 2). Programas que devem
 * rodar em kernel antigo procuram com k_dl_sym(0, "k_malloc_aligned", 0). */
void* k_malloc_aligned(unsigned n, unsigned align);
/* Kernel 363+: o processo prefere k_malloc abaixo de 1 GB / 2 GB (WINE32 para
 * EXE sem LARGEADDRESSAWARE). on = 0 desliga. Procure com k_dl_sym. */
int k_mem_low(int on);
/* Kernel novo: excecoes da CPU do programa (#DE #UD #GP #PF #MF #AC #XM) vao
 * para entry em vez da tela de EXCEPTION. So para a libc (sigaction, x64):
 * procure com k_dl_sym(0, "k_fault_entry", 0). entry 0 desliga. */
int k_fault_entry(void* entry);
void k_free(void* p);
void* k_realloc(void* p, unsigned n);
unsigned k_msize(void* p);
void k_meminfo(unsigned* total, unsigned* freeb);

/* TOP: o que ocupa a memoria. Tamanhos em KB. */
#define KP_EXE 1   /* programa: pid > 0 */
#define KP_DLL 2   /* refs = quantos a usam */
#define KP_SYS 3   /* parte do kernel: KERNEL, BUFFERS, MEM>4GB */
#define KP_SVC 4   /* servico do kernel (REDE, HTTPD: refs = porta) */
struct k_proc {
  char name[32];
  unsigned pid;
  unsigned kind;
  unsigned state;     /* 'R' rodando, 'E' esperando outro, 'S' residente, 'A' ativo, 'P' parado */
  unsigned base;      /* endereco da imagem, 0 se nao ha */
  unsigned image_kb;  /* imagem (codigo, dados, bss, tabelas) */
  unsigned data_kb;   /* malloc e pilha; no KERNEL, o heap do kernel */
  unsigned refs;
  unsigned pad;
};
/* Devolve quantas entradas gravou em out. */
int k_ps(struct k_proc* out, int max);

/* TOP, aba Kernel: o heap do kernel (kmalloc, 2 MB) e o que o kmalloc pos na
 * arena alta (16 KB ou mais direto; menores quando os 2 MB encheram),
 * somados por quem chamou o kmalloc.
 * tag: 0 = bloco sem marca, 1 = os demais (a tabela encheu), ou
 * K_KHEAP_TAG + (endereco de quem chamou - anchor + K_KHEAP_BIAS). */
#define K_KHEAP_TAG 0xA0000000u
#define K_KHEAP_BIAS 0x08000000u
#define K_KHEAP_OUTROS 1u
struct k_kheap {
  unsigned low_total, low_used, low_free, low_largest; /* bytes, heap do kernel */
  unsigned high_used, high_blocks; /* kmalloc na arena alta agora */
  unsigned spills, fails;          /* subidas por falta e falhas desde o boot */
  unsigned long long anchor;       /* endereco do kmalloc no kernel que roda */
  unsigned callers, diretos;       /* diretos: pedidos >= 16 KB, direto na alta */
};
struct k_kheap_row {
  unsigned tag;
  unsigned low_bytes, low_n;   /* no heap do kernel */
  unsigned high_bytes, high_n; /* na arena alta */
};
/* Devolve quantas linhas gravou (maior total primeiro). Kernel antigo: nao existe. */
int k_kheap(struct k_kheap* info, struct k_kheap_row* rows, int max);
/* Arena baixa (abaixo de 4 GB, ~1,5 GB para o sistema todo): quanto ha e
 * quem ocupa, um programa por linha, do que ocupa mais para o que ocupa
 * menos (MEMAVISO.EXE). Kernels de 2026-12-09 em diante: procure com
 * k_dl_sym(0, "k_arena", 0). */
struct k_arena_info {
  unsigned total_kb, livre_kb;
  unsigned aviso_kb;             /* SET MEMAVISO (MB): abaixo disto o WIN avisa; 0 = nunca */
  unsigned reserva_kb;           /* o fim da arena, que so o kernel usa */
  unsigned kernel_kb, wine_kb;   /* kernel e drivers; memoria comum do WINE */
  unsigned pad[2];
};
struct k_arena_row {
  char name[32];
  unsigned pid, baixa_kb;
  unsigned alta_mb;              /* o que ele tem acima de 4 GB */
  unsigned blocos;
};
int k_arena(struct k_arena_info* info, struct k_arena_row* rows, int max);
/* Encerra a forca o programa pid (janelas e toda a memoria que reservou) ou,
 * com all=1, todos menos os de inicio e quem chamou (KILLALL). Devolve
 * quantos encerrou; -1 sem o WIN aberto, -2 o WIN nao respondeu.
 * Kernels de 2026-11-20 em diante. */
int k_kill(unsigned pid, int all);
/* pid do programa que chama, da thread principal ou de uma k_thread dele
 * (kernel/kexports.c; o WINE.DLL e o FLUTTER.EXE usam). k_kill(k_getpid(), 0)
 * encerra o programa inteiro, com as threads que o exit() deixaria. */
unsigned k_getpid(void);

/* Mapa da RAM fisica: 'cells' celulas de *cell_kb KB, do endereco 0 ao fim
 * da ultima regiao de RAM. kb[celula * KM_CATS + categoria] = KB daquela
 * categoria na celula. *cell_kb = 0 escolhe a menor potencia de 2 MB que
 * cabe. pid > 0 tambem soma em KM_DONO o que esse programa ocupa.
 * Devolve quantas celulas preencheu (no maximo 2048). */
#define KM_LIVRE 0
#define KM_KERNEL 1    /* imagem e heap do kernel, area baixa, boot */
#define KM_EXE 2
#define KM_DLL 3
#define KM_DADOS 4     /* malloc e pilha dos programas */
#define KM_BUFFERS 5   /* alocado pelo kernel na memoria alta */
#define KM_RESERV 6    /* nao e RAM: firmware, buracos, MMIO */
#define KM_DONO 7
#define KM_CATS 8
int k_memmap(unsigned* kb, int cells, unsigned* cell_kb, unsigned pid);

/* Placa de video e VRAM. Tamanhos em KB. Devolve 0. */
struct k_vram {
  char dev[24];        /* "Bochs VBE", "GOP (UEFI)", "VGA" */
  char drv[24];        /* driver da placa ativo; "" = desenho por CPU */
  unsigned pci_id;     /* vendor << 16 | device; 0 = nao achou */
  unsigned lfb;        /* endereco fisico do framebuffer */
  unsigned vram_kb;    /* memoria da placa; 0 = desconhecida */
  unsigned state;      /* 0 modo texto, 1 WIN na tela, 2 WIN atras de uma tela do DOS */
  unsigned w, h, bpp, pitch;   /* no modo texto: 80, 25, 4, 160 */
  unsigned front_kb;   /* VRAM: quadro visivel */
  unsigned page2_kb;   /* VRAM: segunda pagina (pagina dupla) */
  unsigned text_kb;    /* VRAM: tela de texto e fonte */
  unsigned back_kb;    /* RAM: back buffer */
  unsigned back_addr;
  unsigned wall_kb;    /* RAM: papel de parede escalado */
  unsigned win_kb;     /* RAM: superficies das janelas */
  unsigned win_n;
  unsigned gpu_kb;     /* memoria do driver da placa; 0 sem driver */
  unsigned pad[3];
};
int k_vram(struct k_vram* v);

/* Placa 3D (RX 570 com o AMDGFX.DLL; docs/GPU.md, etapa G1). Uma operacao
 * por chamada; as estruturas sao as do video/gpu.h (mude nos dois).
 * Devolve >= 0 ok; -1 placa sem 3D agora (outro driver, WIN ao fundo),
 * -2 argumento, -3 sem lugar, -4 a placa nao andou.
 *   KG_INFO   struct k_gpu_info
 *   KG_VRAM   tam (bytes), flags -> va, cpu, id. Com o BAR0 inteiro mapeado
 *             (vram_cpu_mb) todo BO tem cpu; sem ele, so com KG_CPU (8 MB).
 *   KG_RAM    cpu (alinhado em 4 KB, memoria do programa), tam -> va, id
 *   KG_SOLTA  id
 *   KG_ENVIA  va do IB (pacotes PM4), tam em palavras -> seq. Volta na hora.
 *   KG_REG    k_gpu_reg: le registradores (GB_*, tiling, RBs, raster por SE,
 *             status), so os que o Linux deixa ler
 *   KG_PLACA  k_gpu_placa: SEs, CUs, RBs, revisoes, firmwares (o que o Mesa pede)
 *   KG_ENVIA_CS k_gpu_cs: varios IBs (preambulo e principal) no contexto e o
 *             "user fence" (o seq em 64 bits num BO, como o Mesa le); -> seq
 *   KG_FEITO  -> seq do ultimo fence que a placa escreveu; o IB de seq s
 *             terminou quando (int)(feito - s) >= 0.
 * Sem contexto (ctx 0) os VAs saem do driver e valem para todos os programas
 * (uma tabela so, VMID 1). Com KG_CTX o programa tem VMID e tabela proprios
 * (VA de 1 MB a 4 GB) e escolhe o VA em KG_MAPEIA, como o Mesa faz; o
 * KG_ENVIA com ctx roda o IB nesse VMID. A RAM de KG_RAM continua do
 * programa: solte o BO antes de liberar a memoria. */
#define KG_INFO 0
#define KG_VRAM 1
#define KG_RAM 2
#define KG_SOLTA 3
#define KG_ENVIA 4
#define KG_FEITO 5
#define KG_CTX 6          /* -> id: contexto (VMID proprio, tabela de 4 GB) */
#define KG_CTX_SOLTA 7    /* id: contexto */
#define KG_MAPEIA 8       /* ctx, id (BO), desloc, va (o programa escolhe), tam, flags */
#define KG_DESMAPEIA 9    /* ctx, va, tam */
#define KG_REG 10         /* struct k_gpu_reg: registradores da lista do Linux */
#define KG_PLACA 11       /* struct k_gpu_placa */
#define KG_ENVIA_CS 12    /* struct k_gpu_cs: varios IBs + user fence -> seq */
#define KG_COPIA_TELA 13  /* struct k_gpu_tela: retangulos de um BO (VRAM) para a tela, pela SDMA */
#define KG_TELA_MAX 16
#define KG_BO_INFO 14     /* struct k_gpu: id -> tam, cpu (0 = sem ponteiro), flags 1 VRAM / 2 RAM */
struct k_gpu_tela {        /* = struct gpu3d_tela do video/gpu.h; mude nos dois */
  int id;                  /* BO (VRAM) do programa, linear, 32 bits por pixel */
  unsigned pitch, alt;     /* pixels por linha e linhas do BO */
  unsigned n;
  struct {
    int sx, sy, dx, dy, w, h;
  } r[KG_TELA_MAX];
};
#define KG_IB_PREAMBULO 1u
#define KG_CPU 1u
#define KG_SEM_VA 2u      /* KG_VRAM/KG_RAM: sem VA no VMID 1 (so KG_MAPEIA) */
#define KG_LE 0x10u       /* KG_MAPEIA; nenhum = os tres */
#define KG_ESCREVE 0x20u
#define KG_EXEC 0x40u
struct k_gpu {
  unsigned long long va;    /* endereco na placa */
  unsigned long long cpu;   /* endereco para a CPU; 0 = so a placa enxerga */
  unsigned long long tam;
  unsigned flags;
  int id;
  unsigned seq;
  unsigned ctx;             /* KG_MAPEIA/DESMAPEIA/ENVIA: contexto; 0 = o VMID 1 */
  unsigned long long desloc;
  unsigned pad[2];
};
struct k_gpu_reg {
  unsigned reg, n;                 /* em palavras; n de 1 a 64 */
  unsigned se, sh;                 /* 0xFFFFFFFF = todos */
  unsigned v[64];
};
struct k_gpu_placa {
  unsigned pci_id, pci_rev, rev_id, ext_rev, familia;
  unsigned n_se, sh_por_se, cu_max_por_sh, rb_por_se, tile_pipes;
  unsigned cu_ativos, cu_ao_mask, cu_bitmap[4];
  unsigned rb_mascara, n_rb, gb_addr_config, mc_arb_ramcfg;
  unsigned vram_mb, vram_cpu_mb, ce_ram, hw_ctx;
  unsigned fw_ver[4], fw_feat[4];  /* RLC, CE, PFP, ME */
  unsigned constantes;             /* 1 = tiling e o resto programados (G2c) */
  unsigned pad[7];
};
struct k_gpu_cs {
  unsigned ctx, n_ib;              /* contexto (0 = VMID 1); 1..4 IBs, na ordem */
  struct {
    unsigned long long va;
    unsigned palavras, flags;      /* KG_IB_PREAMBULO */
  } ib[4];
  int fence_bo;                    /* user fence: a placa escreve o seq (64 bits) no BO; 0 = sem */
  unsigned pad0;
  unsigned long long fence_desloc; /* bytes, alinhado em 8 */
  unsigned seq;                    /* devolvido */
  unsigned pad[3];
};
struct k_gpu_info {
  unsigned versao;
  unsigned vram_mb;
  unsigned long long va_ini, va_fim;
  unsigned long long vram_livre;   /* bytes, VRAM so da placa */
  unsigned long long vis_livre;    /* bytes, VRAM que a CPU enxerga */
  unsigned seq_enviado, seq_feito;
  unsigned bos;
  unsigned vram_cpu_mb;            /* VRAM com ponteiro da CPU (BAR0 mapeado) */
  unsigned ctx_livres;             /* contextos livres (KG_CTX) */
  unsigned pad[5];
};
int k_gpu(int op, void* arg);

/* CPUs (SMP): quantas o kernel acordou e o que cada uma esta fazendo.
 * Uso em milesimos: busy_ms / (busy_ms + idle_ms). index 0 = BSP. */
struct k_cpu_stat {
  unsigned id;        /* APIC id */
  unsigned index;     /* 0 = BSP */
  unsigned online;    /* 1 = a CPU subiu */
  unsigned state;     /* 0 = hlt/parada, 1 = ativa */
  unsigned busy_ms;   /* tempo trabalhando, desde o boot */
  unsigned idle_ms;   /* tempo parada (hlt), desde o boot */
  unsigned pad[2];
};
int k_cpu_count(void);
int k_cpu_stat(int i, struct k_cpu_stat* out);

/* Gerente de processos (TASKMGR.EXE; kernel/kthread.c, kt_sched_ctl). Kernels
 * de 2026-11-29 em diante: procure com k_dl_sym(0, "k_sched_ctl", 0) e guarde
 * num ponteiro de nome k_* (o cc so passa argumentos em registrador assim).
 *   k_sched_ctl(op, a, b, out, max)
 *   0  versao (1)
 *   1  afinidade do programa: a = pid, b = mascara de CPUs (0 = todas). As
 *      threads dele, e as que criar depois, so rodam nessas CPUs
 *   2  prioridade do programa: a = pid, b = -2 minima .. 0 normal .. 2 maxima
 *      (ordem na fila da CPU e fatia de 2, 4, 8, 16 ou 32 ms)
 *   3  preferencia da CPU: a = cpu, b = 1 preferida, 0 normal, -1 evitada
 *   4  CPU reservada: a = cpu (1..), b = pid dono (0 = solta); as threads dos
 *      outros programas saem dela. -11 se nao sobraria CPU para os outros
 *   5  threads: out = struct k_sched_thr[max]; devolve quantas
 *   6  programas: out = struct k_sched_pid[max]; devolve quantos
 *   7  CPUs: out = struct k_sched_cpu[max]; devolve quantas
 *   8  (versao 2) para onde foi o tempo de cada CPU: out = struct
 *      k_sched_use[max], ms acumulados por categoria (K_USE_*)
 *   9  (versao 2) programas e o BKL: out = struct k_sched_bkl[max]; o
 *      primeiro e o laco do WIN (pid K_PID_WIN), sem entrada de programa
 * Erros: -22 argumento invalido, -12 tabela cheia. A thread principal de um
 * programa roda no mundo (CPU0): os ajustes valem para as threads criadas
 * por k_thread_create. Os ajustes de um programa somem quando ele termina. */
#define K_SCHED_VER 2
struct k_sched_thr {
  unsigned tid, pid, cpu;
  unsigned state;     /* 1 rodando, 2 na fila, 3 esperando */
  unsigned mask;      /* afinidade em vigor */
  unsigned run_ms;    /* CPU gasta desde que nasceu */
  int prio;
  unsigned flags;     /* 1 tempo real, 2 thread do Windows (WINE), 4 numa CPU agora */
};
struct k_sched_pid {
  unsigned pid;
  unsigned mask;      /* afinidade pedida (0 = todas) */
  int prio;
  unsigned threads;
  unsigned thr_ms;    /* CPU gasta pelas threads */
  unsigned world_ms;  /* CPU gasta pela thread principal (no mundo) */
  unsigned cpus;      /* CPUs em que ha thread dele rodando ou na fila */
  unsigned pad;
};
struct k_sched_cpu {
  int pref;
  unsigned owner;     /* pid dono (reservada); 0 = de todos */
  unsigned flags;     /* 1 online, 2 tempo real (RIT), 4 estacionada (temperatura) */
  unsigned queue;     /* threads na fila */
  unsigned cur_pid, cur_tid;   /* thread rodando agora; 0 = mundo ou parada */
  unsigned busy_ms, idle_ms;
};
/* Versao 2. Cada tique de cada CPU cai numa categoria. Girando a espera do
 * BKL nao conta como trabalho de quem gira (nem em thr_ms/world_ms da op 6):
 * vai para K_USE_BKL e para o blame_ms de quem segura o BKL naquela hora. */
#define K_USE_PROG 0   /* programas: threads e a thread principal no mundo */
#define K_USE_WIN  1   /* laco do WIN sem programa na vez (desenho, vidro, kernel na CPU0) */
#define K_USE_BKL  2   /* girando a espera do BKL */
#define K_USE_KTHR 3   /* threads do kernel */
#define K_USE_IDLE 4   /* parada */
#define K_USE_N    5
struct k_sched_use {
  unsigned ms[K_USE_N];
  unsigned pad[3];
};
#define K_PID_WIN 0xFFFFFFFFu
struct k_sched_bkl {
  unsigned pid;       /* K_PID_WIN = laco do WIN; 0 = threads do kernel */
  unsigned run_ms;    /* trabalho (thr_ms + world_ms) */
  unsigned wait_ms;   /* girando a espera do BKL */
  unsigned blame_ms;  /* CPU dos outros girando enquanto ele tinha o BKL */
};

/* Temperatura e indicadores (kernel/thermal.c; mesmo layout de kernel/thermal.h).
 * Valores em graus C; K_HW_NONE = sem leitura. *_hist: uma amostra a cada
 * step_s segundos, a mais nova no fim (hist_n validas); -128 = sem leitura.
 * cpu_c e lido na hora; o resto vem da ultima amostra. 0 ok, -1 sem amostra. */
#define K_HW_HIST 64
#define K_HW_NONE -1000
#define K_HW_GPUS 4
struct k_hwstat {
  int sensor;               /* 0 nenhum, 1 AMD Tctl, 2 Intel DTS */
  int cpu_c;
  int cpu_max_c, cpu_min_c;
  int ssd_c, ssd_max_c;     /* NVMe (log SMART) */
  int load_pct;             /* todas as CPUs, ultimos step_s segundos */
  int ncpu;
  unsigned mem_total_mb, mem_free_mb;
  unsigned uptime_s;
  unsigned hot_count;       /* amostras com a CPU >= 90 C */
  int hist_n;
  int step_s;
  signed char cpu_hist[K_HW_HIST];
  signed char ssd_hist[K_HW_HIST];
  signed char load_hist[K_HW_HIST];
  int gpu_n;                /* placas de video com sensor: AMD Polaris (RX 4xx/5xx), NVIDIA Pascal+ */
  int gpu_c[K_HW_GPUS];     /* graus C; K_HW_NONE sem leitura */
  int gpu_max_c[K_HW_GPUS];
  unsigned gpu_id[K_HW_GPUS];   /* vendor << 16 | device */
  char gpu_name[K_HW_GPUS][16];
  signed char gpu_hist[K_HW_GPUS][K_HW_HIST];
  unsigned pad[4];
};
int k_hwstat(struct k_hwstat* out);

/* Threads (SMP). Cada thread roda em qualquer CPU de cpu_mask (0 = todas),
 * preemptada pelo timer local. fn(arg) devolve o codigo do join.
 * stack_size 0 = 256 KB. A thread herda a base do FS (TLS) de quem cria.
 * O kernel tem um lock grande: k_* de varias threads sao serializados, o
 * codigo do programa roda em paralelo. exit()/k_exit numa thread encerra so
 * ela. tid > 0 ou erro < 0; o programa principal e o tid 0. */
int k_thread_create(int (*fn)(void*), void* arg, unsigned stack_size, unsigned cpu_mask);
int k_thread_join(int tid, int* code);
int k_thread_detach(int tid);
void k_thread_exit(int code);
int k_thread_self(void);
int k_thread_cpu(void);             /* CPU corrente (0 = BSP) */
int k_thread_affinity(int tid, unsigned mask);
void k_thread_yield(void);
int k_thread_tls(unsigned long long fs);
/* Futex: dorme enquanto *addr == val (timeout_ms < 0 = sem limite).
 * 0 = acordou, -11 = valor ja era outro, -110 = timeout. wake: n < 0 = todos. */
int k_futex_wait(volatile int* addr, int val, int timeout_ms);
int k_futex_wake(volatile int* addr, int n);

/* processos e DLLs */
void k_exit(int code);
int k_exec(const char* path, int argc, char** argv);
/* Uma linha do prompt: comando interno, .EXE ou .BAT. Nao grava historico.
 * A linha do chamador nao e alterada. Erro de carga vira 1. */
int k_shell(char* line);
/* k_shell para quem usa a libc (malloc, stdio): guarda o estado da LIBC.DLL
 * do chamador enquanto o comando roda, como system(). Esta na LIBC.DLL. */
int __so_shell(const char* line);
/* Como k_shell, mas a saida vai para out (com 0 no fim). *len = bytes
 * gravados, negativo se cortou em max-1. Devolve o codigo do comando. */
int k_shell_capture(char* line, char* out, int max, int* len);
/* Como k_exec (argv de ponteiros normais), com a saida do programa em out
 * (0 no fim; *len negativo se cortou). Devolve o codigo do programa.
 * Kernels de 2026-11-21 em diante. */
int k_exec_capture(const char* path, int argc, char** argv, char* out, int max, int* len);
const char* k_last_error(void);
int k_dll_load(const char* name);
void* k_dll_sym(int handle, const char* name);
void k_dll_free(int handle);

/* Bibliotecas ELF (.so). Programas usam dlopen/dlsym/dladdr (dlfcn.h); estas
 * chamadas sao a base deles na libc. Mesmos tipos de kernel/module.h. */
#define K_DL_NOLOAD 4       /* so devolve se ja estiver carregada */
#define K_DL_GLOBAL 0x100   /* simbolos visiveis as proximas cargas */
#define K_DL_EXE 1u          /* k_dl_info.flags: e o executavel */
#define K_DL_GLOBAL_SCOPE 2u /* k_dl_info.flags: esta no escopo global */

struct k_dl_info {
  unsigned long long base;          /* endereco de carga */
  unsigned long long size;
  const char* name;                 /* DT_SONAME, ou o nome do arquivo */
  const char* path;                 /* caminho completo no SODOS */
  unsigned long long phdr;          /* tabela de segmentos; 0 se nao foi mapeada */
  unsigned phnum;
  unsigned flags;
  unsigned long long dynamic;
  unsigned long long init, init_array, init_arraysz;
  unsigned long long fini, fini_array, fini_arraysz;
  unsigned long long tls_image, tls_filesz, tls_memsz, tls_align;
  unsigned long long tls_offset;    /* o bloco comeca em (ponteiro de thread - tls_offset) */
  unsigned tls_modid;               /* 0 = sem TLS */
  unsigned handle;
  unsigned long long tls_static;    /* so no executavel: bytes de TLS estatico por thread */
  unsigned long long stack_size;    /* so no executavel */
};

struct k_dl_addr {
  const char* fname;
  unsigned long long fbase;
  const char* sname;                /* 0 se nenhum simbolo cobre o endereco */
  unsigned long long saddr;
};

/* name 0 devolve o executavel. Handle > 0; 0 = falhou (k_last_error). */
int k_dl_open(const char* name, int flags);
/* handle 0 = escopo global; -1 = depois do modulo de caller (RTLD_NEXT). */
void* k_dl_sym(int handle, const char* name, const void* caller);
int k_dl_info(int handle, struct k_dl_info* out);
/* index-esimo modulo ELF do processo, em ordem de carga; 0 quando acaba. */
int k_dl_iter(int index, struct k_dl_info* out);
/* Proximo modulo a inicializar (dependencias primeiro) ou a finalizar (ordem
 * inversa); cada chamada marca o modulo. 0 quando nao ha mais. */
int k_dl_init_next(struct k_dl_info* out);
int k_dl_fini_next(struct k_dl_info* out);
int k_dl_addr(const void* addr, struct k_dl_addr* out);

/* tempo e aleatoriedade */
unsigned k_rdtsc(unsigned* hi);
unsigned k_ms(void);
/* data UTC AAAAMMDD, ou 0 se o relogio nao for confiavel */
int k_date(void);
/* hora UTC HHMMSS, ou -1 */
int k_time(void);
void k_random(unsigned char* out, int n);

/* rede: uma conexao TCP por vez */
int k_net_ready(void);
int k_dns(const char* host, unsigned* ip);
int k_tcp_connect(const char* host, int port);
int k_tcp_send(const void* data, int len);
int k_tcp_recv(void* data, int cap);
/* Bytes no buffer de recepcao, -1 se nao ha conexao (ou o par fechou). */
int k_net_pending(void);
void k_tcp_close(void);

/* rede: varios soquetes TCP nao bloqueantes (IP em ordem de host).
 * k_sock_connect: 1..64 ou < 0 (a conexao segue sozinha; veja k_sock_poll).
 * k_sock_poll: bits 1 ler, 2 escrever, 4 erro, 8 conectado.
 * k_sock_send: aceitos, -1 EAGAIN, -2 erro. k_sock_recv: lidos, 0 fim,
 * -1 EAGAIN, -2 erro (peek != 0 nao consome). k_sock_err: errno do Linux.
 * k_net_pump: le a placa e anda retransmissoes e filas. */
int k_sock_connect(unsigned ip, int port);
int k_sock_poll(int h);
int k_sock_err(int h);
int k_sock_send(int h, const void* data, int len);
int k_sock_recv(int h, void* data, int cap, int peek);
void k_sock_close(int h);
int k_sock_info(int h, unsigned* lip, int* lport, unsigned* rip, int* rport);
void k_net_pump(void);

/* janela canvas: so funciona num .EXE aberto pelo WIN. Cores 0xRRGGBB.
 * Use gui.h (GUI.DLL), que tem as constantes de eventos e teclas. */
int k_gui_open(const char* title);
/* abre com wpct% da largura e hpct% da altura da tela (0 = padrao) */
int k_gui_open_pct(const char* title, int wpct, int hpct);
void k_gui_close(void);
void k_gui_title(const char* title);
void k_gui_size(int* w, int* h);
void k_gui_font(int* cw, int* ch);
void k_gui_fill(int x, int y, int w, int h, unsigned rgb);
void k_gui_text(int x, int y, const char* s, int n, unsigned fg, unsigned bg, int flags);
void k_gui_present(void);
int k_gui_event(int* ev, int timeout_ms);
/* 1: a janela recebe o teclado em scancodes (GUI_EV_SCAN, apertar e soltar,
 * Ctrl/Alt/Shift inclusive) e todo movimento do rato (GUI_EV_MOVE) quando
 * tem o foco. Para emuladores (QEMU). Ctrl+F1..F12 trocam de tela e
 * Ctrl+Backspace fecha o WIN: continuam do kernel.
 * 2 (kernels de 2026-11-27 em diante): so o movimento do rato (GUI_EV_MOVE,
 * para realce sob o rato); teclado e cliques seguem como sem o modo cru. */
int k_gui_raw(int on);
/* Teclado da janela: Ctrl+letra chega como 1..26 (Ctrl+C = 3). Ctrl+V o WIN
 * digita sozinho o texto da area de transferencia (k_clip_get); com
 * k_gui_clip(1) o programa recebe 22 e cola ele mesmo. */
int k_gui_clip(int on);
/* rgba = R,G,B,A por pixel. No modo retro A < 128 nao desenha; no modo
 * avancado o pixel e misturado com o que ja esta na janela. */
void k_gui_pixels(int x, int y, int w, int h, const void* rgba, int stride);

/* video: 0 = retro (alfa binario, baixo consumo), 1 = avancado (mistura).
 * k_gui_quality devolve o valor anterior; com mode < 0 so consulta. */
int k_gui_quality(int mode);
/* cor de fundo do desktop (0xRRGGBB); 0 volta ao padrao */
int k_win_bg(unsigned rgb);
/* papel de parede: rgba w*h*4 (R,G,B,A); rgba NULL limpa a imagem */
int k_win_wallpaper(const void* rgba, int w, int h);

/* interface (VIDEO.CFG): posicao do menu Iniciar (0 esq, 1 centro, 2 dir),
 * menu translucido (0/1) e painel de IA (0/1). Com valor < 0 so consulta. */
int k_ui_menu_pos(int pos);
int k_ui_glass(int on);
int k_ui_ia(int on);
/* Tema (Configuracoes > Temas): pastas em \SODOS\ICONS, escolha gravada em
 * D:\SODOS\TEMA.CFG pelo TEMAS.EXE. Os widgets (GUI.DLL) seguem sozinhos. */
typedef struct {
  unsigned gen;        /* muda a cada troca de tema */
  int modern;          /* 0 classico (relevo), 1 moderno (chapado, redondo) */
  int icons;           /* 1 = a pasta tem icones (.ICN) */
  char name[16];       /* pasta em \SODOS\ICONS */
  char dir[40];        /* "X:\SODOS\ICONS\NOME\" ou "" */
  unsigned face, bg, panel, text, text_dim, text_dis, sel_bg, sel_text, field_bg,
      border, accent;
  int radius, btn_h, row_h;   /* 0 = o padrao do GUI.DLL */
} k_ui_theme_t;
/* set: pasta do tema a carregar (NULL so consulta); out: estado atual.
 * Devolve gen (set NULL) ou 0 / -1 (sem a pasta). */
int k_ui_theme(const char* set, k_ui_theme_t* out);
/* Pede ao WIN que abra um programa (janela); 0 = pedido aceito. */
int k_win_launch(const char* path);
/* Alt+Tab (WINTAB.EXE). k_win_list: janelas da frente para tras, como estavam
 * ao apertar Alt+Tab (o proprio painel fica de fora). k_win_thumb: miniatura i
 * em w x h RGBA. k_win_shot: pixels da tela agora, RGBA. k_win_activate(id):
 * poe a janela na frente. k_alttab: 1 enquanto o Alt segue apertado; *tabs =
 * Tabs desde o Alt (Shift+Tab desconta). k_win_size: tamanho da tela.
 * k_gui_panel: janela sem titulo nem moldura no retangulo (x, y, w, h). */
typedef struct {
  int id;
  int x, y, w, h;
  int tw, th;
  char title[64];
} k_win_t;
int k_win_list(k_win_t* out, int max);
int k_win_thumb(int i, void* rgba, int w, int h);
int k_win_shot(int x, int y, int w, int h, void* rgba);
/* A seta do mouse, que o k_win_shot nao traz (build 500 em diante: procure
 * com k_dl_sym(0, "k_win_seta", 0)). v[0..6] = x, y do mouse na tela, hx, hy
 * (o ponto do mouse dentro da forma), largura e altura da forma (17 x 17),
 * escala (1 ou 2 pixels da tela por pixel da forma). forma: largura * altura
 * caracteres, linha a linha: 'B' preto, 'W' branco, ' ' transparente. 0 ok. */
int k_win_seta(int* v, char* forma, int max);
int k_win_activate(int id);
int k_alttab(int* tabs);
/* WINTAB residente: espera o proximo Alt+Tab (o contador sair de seq) ate ms.
 * Devolve o contador; -1 = nao esta no WIN (sair). seq = -1, ms = 0: so le. */
int k_alttab_wait(int seq, int ms);
int k_win_size(int* w, int* h);
/* Tela principal (a primeira da tela estendida). */
int k_win_primary(int* w, int* h);
int k_gui_panel(const char* title, int x, int y, int w, int h);
/* Varias janelas por programa (Firefox: Ctrl+N). id = numero da janela:
 * k_gui_win_id e a principal (a do k_gui_open); k_gui_win_open abre outra
 * (so a thread principal; -1 = sem vaga) com fila, botao na barra e fechar
 * proprios. k_gui_win_event nao espera: 0 = fila vazia, -1 = id nao e do
 * programa. As janelas a mais fecham com o programa. Os k_gui_* de sempre
 * seguem na principal. Kernels de 2026-12-03 em diante: procure com
 * k_dl_sym(0, "k_gui_win_open", 0). */
int k_gui_win_id(void);
int k_gui_win_open(const char* title);
int k_gui_win_close(int id);
int k_gui_win_size(int id, int* w, int* h);
int k_gui_win_pixels(int id, int x, int y, int w, int h, const void* rgba, int stride);
int k_gui_win_present(int id);
int k_gui_win_title(int id, const char* title);
int k_gui_win_clip(int id, int on);
int k_gui_win_event(int id, int* ev);
/* Janela-modelo, como um dialogo do Windows: k_gui_win_open_ex abre uma
 * janela a mais com a area do programa em cw x ch (<= 0: tamanho padrao), no
 * meio da janela principal, e com o estilo pedido; k_gui_win_estilo troca o
 * estilo de qualquer janela do programa (a principal tambem). O estilo diz o
 * que a janela NAO tem (0 = janela comum):
 *   GUI_EST_SEM_MAX    sem maximizar (botao, duplo clique no titulo, k_gui_max)
 *   GUI_EST_SEM_MIN    sem minimizar
 *   GUI_EST_SEM_RESIZE sem mudar o tamanho pelos cantos
 * Kernels de 2026-12-04 em diante: procure com
 * k_dl_sym(0, "k_gui_win_open_ex", 0). */
#define GUI_EST_SEM_MAX 1
#define GUI_EST_SEM_MIN 2
#define GUI_EST_SEM_RESIZE 4
int k_gui_win_open_ex(const char* title, int cw, int ch, int estilo);
int k_gui_win_estilo(int id, int estilo);
/* Tecla Win (WINMENU.EXE residente, como o WINTAB). op:
 *   K_WM_ESPERA (0): arg = seq; espera a proxima tecla Win (o contador sair
 *     de seq, ate 60 s) e devolve o contador; arg -1 so le. -1 = fora do WIN.
 *   K_WM_FECHOU (1): o painel fechou; arg 1 = devolver as janelas que a
 *     tecla escondeu (Esc), 0 = deixar (abriu um programa).
 *   K_WM_BARRA (2): altura da barra de tarefas em pixels.
 * Kernels de 2026-11-26 (build 73) em diante. */
#define K_WM_ESPERA 0
#define K_WM_FECHOU 1
#define K_WM_BARRA 2
int k_winmenu(int op, int arg);
/* Botao SODOS/Iniciar com [Launcher] Enabled=1 em D:\SODOS\WIN.CFG: o WIN
 * abre o LAUNCHER.EXE no lugar do menu interno e depois so o acorda.
 *   K_WL_ESPERA (0): arg -1 registra e devolve o contador; com arg = contador
 *     espera o proximo clique (ou o Hotkey=); devolve igual = o CacheTimeout
 *     do Mode=ondemand expirou (sair), diferente = abrir o menu.
 *   K_WL_SAIR (1): o programa vai sair.  K_WL_BARRA (2): altura da barra.
 *   K_WL_MAQUINA (3): arg 1 reiniciar, 2 desligar, 3 fechar o WIN.
 *   K_WL_BOTAO (4): x do botao SODOS na barra.
 * k_win_open_doc: abre o arquivo como o duplo clique do desktop.
 * Kernels de 2026-12-15 (build 508) em diante: procure com k_dl_sym. */
#define K_WL_ESPERA 0
#define K_WL_SAIR 1
#define K_WL_BARRA 2
#define K_WL_MAQUINA 3
#define K_WL_BOTAO 4
int k_winlauncher(int op, int arg);
int k_win_open_doc(const char* path);
int k_gui_menu(int on);
int k_win_launch_arg(const char* exe, const char* arg);
/* Janela transparente: on = 1 deixa a janela toda invisivel; k_gui_pixels
 * passa a gravar o alfa (0 invisivel, 255 opaco) e o WIN mistura com o que
 * esta atras a cada quadro. Clique num pixel invisivel vai para o que esta
 * atras (icones do desktop). k_gui_fill e k_gui_text continuam opacos.
 * on = 3 (bit 2): alem disso, tudo o que esta atras da janela (a tela
 * inteira, menos a barra de tarefas) aparece em preto e branco, a cada
 * quadro; a janela fica colorida. Kernels antes do build 74 ignoram o bit. */
#define K_TRANSP_CINZA 2
/* on = 5 (bit 4, vidro fosco): o que esta atras dos pixels meio
 * transparentes aparece borrado (lateral do Explorer nos temas Glasses).
 * Kernels antes de 2026-12-05 tratam como 1 (so mistura, sem borrar). */
#define K_TRANSP_VIDRO 4
int k_gui_transp(int on);
/* Janela do programa: op 1 amplia, 0 restaura, 2 troca (como o botao ao lado
 * do X); op < 0 so consulta. Devolve 1 ampliada, 0 nao, -1 sem janela. O WIN
 * aplica no proximo quadro e o programa recebe GUI_EV_RESIZE. Build 76; quem
 * roda em kernel antigo procura com k_dl_sym(0, "k_gui_max", 0). */
int k_gui_max(int op);
/* Shift (bit 0), Ctrl (1) e Alt (2) apertados agora, como os GUI_MOD_*: o
 * GUI_EV_DOWN nao os leva (Ctrl+clique, Shift+clique). Build 496; em kernel
 * antigo procure com k_dl_sym(0, "k_kbd_mods", 0). */
int k_kbd_mods(void);
/* Tela cheia (a mesma do F11: sem titulo e sem barra de tarefas). id < 0 a
 * janela do k_gui_open, senao uma do k_gui_win_open. op 1 entra, 0 sai, < 0
 * so consulta. Devolve 1 em tela cheia, 0 nao, -1 sem janela. Procure com
 * k_dl_sym(0, "k_gui_full", 0): kernel antigo nao tem. */
int k_gui_full(int id, int op);
/* G4d/J2 (docs/GPU.md): o conteudo da janela (id < 0 a principal) e um BO do
 * k_gpu na VRAM (linear, 32 bits BGRX, pitch em pixels, alt linhas); a placa
 * copia o visivel direto para a tela. bo 0 volta aos pixels do k_gui_pixels.
 * k_gui_win_gpu_present: quadro novo no BO (copia agora). Kernel antigo nao
 * tem: k_dl_sym(0, "k_gui_win_gpu", 0). */
int k_gui_win_gpu(int id, int bo, unsigned pitch, unsigned alt);
int k_gui_win_gpu_present(int id);
/* Furos: n (ate 8) retangulos x,y,w,h do conteudo onde a janela mostra os
 * pixels do k_gui_pixels e nao o BO (menus compostos pelo programa). */
int k_gui_win_gpu_furos(int id, const int* r, int n);
/* Abre o arquivo com o programa associado a extensao (LINKEXT.DLL, SET
 * LINKEXT=1). 0 = abriu; 1 = sem associacao ou LINKEXT desligado. */
int k_open_file(const char* path);
/* Pendrive. op 0: letra ('U'...; 0 = SET PENDRIVE=0; -letra = nao montado);
 * 1: SCAN (texto em out, devolve a letra montada ou 0); 2: montar na letra
 * arg (0 ok, -1 sem pendrive, -2 sem FAT, -4 desligado, -5 letra ocupada,
 * -6 letra invalida); 3: EJECT (0 ok, -1 nao estava montado). */
int k_pendrive(int op, int arg, char* out, int max);
/* Area de transferencia do sistema (Ctrl+C/Ctrl+V do WIN e do DOS).
 * k_clip_set: n < 0 = ate o '\0'. k_clip_get devolve o tamanho copiado. */
void k_clip_set(const char* s, int n);
int k_clip_get(char* out, int max);
/* Imagem na area de transferencia (build com Ctrl+Shift+S; procure com
 * k_dl_sym). k_clip_img: fmt 0 PNG, 1 DIB do Windows; out NULL = tamanho (0 =
 * sem imagem). k_clip_seq muda a cada texto ou imagem. k_clip_area: RGBA w x h
 * vira D:\TEMP\printscreenpartial-AAAAMMDD-HHMMSS.png (caminho em out) e vai
 * para a area de transferencia; devolve o tamanho do PNG ou < 0. */
int k_clip_img(int fmt, void* out, int max);
unsigned k_clip_seq(void);
int k_clip_area(const void* rgba, int w, int h, char* out, int max);
/* Som (docs/AUDIO.md). Com SET AUDIO=0 (ou sem a variavel) o driver e o nulo:
 * tudo funciona e o som vai para lugar nenhum.
 * k_audio_open: rate 8000..192000 Hz, channels 1 ou 2, bits 8 (sem sinal) ou
 *   16 (com sinal). 0 ok; -1 parametros; -2 outro programa tocando; -3 a placa
 *   recusou.
 * k_audio_write: espera ter lugar na fila (~200 ms); devolve bytes aceitos ou
 *   <0. k_audio_close(1) espera tocar o que falta; (0) corta na hora.
 * k_audio_pending: bytes na fila (para sincronizar video). k_audio_volume:
 *   0..100, pct < 0 so le (-1 = sem placa). k_audio_beep: tom sem esperar. */
int k_audio_open(int rate, int channels, int bits);
int k_audio_write(const void* buf, int bytes);
int k_audio_close(int wait);
int k_audio_pending(void);
int k_audio_volume(int pct);
int k_audio_beep(int hz, int ms);
int k_audio_info(char* out, int max);
/* Som do PC (loopback, "Stereo Mix"): o que a placa esta tocando, de qualquer
 * programa, para gravar. Sempre 16 bits estereo a 48000 Hz (a taxa da placa e
 * convertida no kernel). Um programa por vez.
 * k_audio_capture_open: 0 ok; -2 outro programa gravando; -3 sem memoria;
 *   -4 desligado (SET AUDIODESK=0, ou SET AUDIO=0): sem anel, sem custo.
 * k_audio_capture_read: como o k_mic_read - espera ate timeout_ms, devolve os
 *   bytes (0 = nada no tempo, <0 = fechou). O anel guarda ~1,3 s: leia antes
 *   disso, senao o mais velho e descartado (k_audio_capture_perdidos).
 * Kernels anteriores a 10/12/2026 nao tem: procure com k_dl_sym. */
int k_audio_capture_open(void);
int k_audio_capture_read(void* buf, int bytes, int timeout_ms);
int k_audio_capture_rate(void);
int k_audio_capture_avail(void);
int k_audio_capture_close(void);
int k_audio_capture_perdidos(int zerar);
/* Microfone (docs/MIC.md). SET MIC=n liga o n-esimo de MIC /L; SET MIC=0
 * desliga. Um programa por vez.
 * k_mic_open: rate 8000..192000, channels 1 ou 2, bits 8 (sem sinal) ou 16
 *   (com sinal). 0 ok; -1 parametros; -2 outro programa com o microfone;
 *   -3 o aparelho recusou; -4 SET MIC=0; -5 nenhum microfone.
 * k_mic_read: ate bytes do que ja foi captado; espera ate timeout_ms se nao
 *   ha nada. Bytes lidos, 0 = nada no tempo, <0 sem open ou parou. Leia ao
 *   menos a cada 5 s (senao o aparelho e desligado) e antes de 1 s (o anel
 *   tem 1 s; o atraso e descartado).
 * k_mic_state: 0 = SET MIC=0; n = o escolhido; -n = nenhum aparelho. */
int k_mic_open(int rate, int channels, int bits);
int k_mic_read(void* buf, int bytes, int timeout_ms);
int k_mic_avail(void);
int k_mic_close(void);
int k_mic_info(char* out, int max, int list);
int k_mic_volume(int pct);
int k_mic_state(void);
/* Webcam USB (UVC). Um programa por vez; o stream roda numa thread do kernel.
 * k_cam_modes: 4 inteiros por modo (formato 1 = MJPEG ou 2 = YUY2, largura,
 *   altura, intervalo em 100 ns: 333333 = 30 q/s); devolve quantos (ate max),
 *   -1 sem webcam.
 * k_cam_open: liga no formato e tamanho exatos (formato 0 = qualquer); 0 ok e
 *   *maxlen = maior quadro; -1 sem webcam ou recusado, -2 outro programa usa,
 *   -3 sem esse modo. Chamar de novo com ela ligada pelo mesmo programa: 0.
 * k_cam_frame: espera ate timeout_ms por um quadro mais novo que *seq e copia
 *   (MJPEG: JPEG sem as tabelas de Huffman, as vezes; YUY2: w*h*2 bytes).
 *   Devolve os bytes, 0 se nao chegou, -1 se a webcam esta desligada. Comece
 *   com *seq = 0. Sem ninguem chamando por 5 s, o kernel desliga a webcam.
 * k_cam_close: desliga (0); -2 se quem ligou foi outro programa. */
/* Gravacao de tela (kernel/rec.h, REC.DLL). Desligada nao pesa nada: o DLL
 * so entra na memoria com K_REC_LIGA e sai com K_REC_DESLIGA.
 * K_REC_LIGA: carrega o REC.DLL e acende o ponto vermelho piscando no
 *   "mostrar desktop" da barra. 0 ok, -1 sem REC.DLL. Enquanto grava, chame
 *   k_rec ao menos a cada 3 s (K_REC_VIVO): se o programa sumir, o ponto apaga.
 * K_REC_TELAS: buf = int[4 * n] com x, y, largura, altura de cada tela do
 *   monitor (1 = principal); devolve n.
 * K_REC_TEXTO: a = 1..6 (Ctrl+F1..F6); buf recebe a tela de texto em RGBA
 *   640x400 (max >= K_REC_TEXTO_BYTES). 0 ok, -1 tela sem uso.
 * K_REC_ESTADO: 1 ligado, 0 desligado. Kernels antes do build 315 nao tem:
 *   procure com k_dl_sym(0, "k_rec", 0). */
#define K_REC_LIGA     1
#define K_REC_DESLIGA  2
#define K_REC_VIVO     3
#define K_REC_TELAS    4
#define K_REC_TEXTO    5
#define K_REC_ESTADO   6
#define K_REC_TEXTO_W  640
#define K_REC_TEXTO_H  400
#define K_REC_TEXTO_BYTES (640 * 400 * 4)
int k_rec(int op, int a, void* buf, int max);
int k_cam_modes(unsigned int* out, int max);
int k_cam_open(int kind, int w, int h, int* maxlen);
int k_cam_frame(void* buf, int max, int* seq, int timeout_ms);
int k_cam_close(void);

/* No cc, __export em uma funcao ou variavel global a coloca na tabela de
 * exports da DLL. No gcc (bootstrap) use link /export:nome ou /exportall. */
#ifdef __GNUC__
#define __export
#endif

#endif
