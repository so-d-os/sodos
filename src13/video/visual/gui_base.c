/* visual/gui_base.c - janelas canvas (k_gui_*): estruturas.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------- janelas canvas (k_gui_*) ----------
 * Varios .EXE (navegador, fontes avancadas, ...) ficam abertos juntos.
 * Cada um tem o seu retangulo e a sua fila. Quem espera tecla ou rede
 * devolve o turno ao desktop; um clique traz essa janela para a frente. */
/* Janelas de programa (gui_open). Eram 16: com NOTEPADs, BROWSERs, o Firefox,
 * os paineis e as janelas do WINE acabavam, e o programa seguinte saia sem
 * janela (02/12/2026). Cada vaga tem ~1,2 KB (filas de eventos); a imagem da
 * janela so e alocada quando ela abre. */
#define GUI_MAX 64
#define GUI_MAX_TXT "64"
static void cons_puts(const char* s);
#define GUI_Q 64   /* com entrada crua cada tecla sao 2+ bytes */
#define TASK_MAX 4096 /* Claude (WINE): Electron + claude-code abrem 17+ processos em paralelo */
/* Tarefas: a tabela, a pilha, a tela de texto e o SSE/AVX salvo saem da arena
 * alta (umalloc_top). A do kernel (kmalloc) tem so 2 MB e acabava com ~20
 * programas abertos ("Sem vaga para outro programa", 2026-11-22). As voltas
 * pela tabela vao so ate task_n (a maior vaga ja usada + 1). */
static int task_n;
#define task_mem(n) umalloc_top((uint32_t)(n))
#define task_free(p) ufree(p)
#define TASK_STACK (48 * 1024)
#define TASK_ARGC 16      /* cabem em args sem alocar */
#define TASK_ARGBUF 192
#define TASK_ARGV_MAX 31  /* o loader passa ate 31 (pack_user_argv) */
#define WAKE_NONE  0
#define WAKE_BUSY  1
#define WAKE_POLL  2
#define WAKE_BLOCK 3
#define WAKE_DEAD  4
/* Esperando *wait_addr mudar (futex do mundo) ou o prazo vencer: nao pede
 * CPU, o laco do WIN pode fazer hlt (gui_coop_wait). */
#define WAKE_WAIT  5

struct gui_win {
  int open;
  int z;
  int ox, oy;
  int title_h;
  int scale;
  int cw, ch;
  uint32_t* pix;
  char title[64];
  int prev_left;
  int pkt_idx;
  uint8_t pkt[3];
  int shift, e0;
  int qn, qr;
  int qt[GUI_Q], qx[GUI_Q], qy[GUI_Q], qk[GUI_Q];
  int ask_close;
  int drag;
  int drag_ox, drag_oy;
  int raw;      /* k_gui_raw: scancodes e movimento crus (emuladores) */
  int raw_btn;  /* botoes apertados dentro da janela (captura do arrasto) */
  int clip;     /* k_gui_clip: o programa trata Ctrl+V (recebe 22) */
  int maxed;    /* maximizada pelo botao/duplo clique no titulo */
  int panel;    /* k_gui_panel: sem titulo nem moldura (WINTAB) */
  uint32_t pid; /* programa que abriu: as threads dele pintam aqui (gui_thread_enter) */
  /* Campos novos so no fim: o TROCA nao percebe struct com layout mudado
   * (docs/TROCA.md); aqui min ocupa o enchimento do fim e o sizeof fica. */
  int min;      /* minimizada (como em wm_win: 1 = botao "_", 2 = mostrar desktop) */
  /* k_gui_transp: o byte alto de cada pixel e a transparencia (0 opaco, 255
   * invisivel); a janela se mistura com o que esta atras e o clique num
   * pixel invisivel passa para tras (WINMENU sobre os icones do desktop). */
  int transp;
  /* k_gui_transp bit 2: antes de desenhar esta janela o quadro inteiro (o
   * que esta atras dela) vira preto e branco; ela e a barra ficam coloridas. */
  int cinza;
  /* k_gui_menu: painel de menu (o da bandeja do WINE); um clique fora dele
   * manda GUI_EV_FORA uma vez, e o programa fecha o menu */
  int menu;
  /* k_gui_win_open_ex / k_gui_win_estilo: o que a janela NAO tem, como os
   * WS_MAXIMIZEBOX/WS_MINIMIZEBOX/WS_THICKFRAME do Windows (dialogos do
   * WINE). GUI_EST_* no so.h; 0 = janela comum. Muda o sizeof: so com reboot. */
  int estilo;
};
#define GUI_EST_SEM_MAX 1    /* sem maximizar (botao, duplo clique, k_gui_max) */
#define GUI_EST_SEM_MIN 2    /* sem minimizar */
#define GUI_EST_SEM_RESIZE 4 /* sem mudar o tamanho pelos cantos */
/* Interno: aberta pelo k_gui_win_open_ex (dialogo do WINE). Fica sempre por
 * cima da principal do programa, como uma janela com dona no Windows. */
#define GUI_EST_MODELO 0x100
static void gui_modelo_acima(void);

/* Tela cheia (F11): onde a janela estava antes, para o F11 seguinte devolver.
 * w = 0: nada guardado. Tabelas a parte, para nao mudar o layout de gui_win e
 * wm_win. */
struct fs_rect {
  int x, y, w, h, maxed;
};
static struct fs_rect fs_g[GUI_MAX], fs_w[WM_MAX];

static void menu_fora(int x, int y);   /* clique fora do painel de menu */
static int (*task_pending_cmd)(int, char**); /* proximo task_spawn roda isto */

/* Estado do shell (shell_out, exec, flush, pipe) de um lado da troca. */
struct task_shell {
  struct con_state cs;
  int (*scr)(int (*)(int, char**), int, char**);
};

struct gui_task {
  int used;
  int wake;
  int gid;
  int argc;
  uint64_t rsp;
  struct mod_cpu cpu;
  struct wm_win* run;
  int logout;          /* SET PRODUCTION=1: sem janela, a saida vai ao log (Ctrl+F12) */
  struct cmd_con* con; /* aberto pelo Command: escreve la, nao numa janela propria */
  struct con_tty* tty; /* tela de texto e teclas do programa do Command */
  int (*cmd)(int, char**); /* comando interno (EDIT) em vez de .EXE */
  struct task_shell sh;    /* shell da tarefa entre uma fatia e outra */
  int sh_ok;
  int con_row, con_col;
  uint8_t* stack;
  uint8_t* xs_raw;     /* SSE/AVX salvos na preempcao (kmalloc, alinhado em uso) */
  uint32_t poll_t;     /* tick+1 do ultimo k_trygetc vazio (0 = nenhum): ver gui_coop_pause */
  volatile int* wait_addr; /* WAKE_WAIT: volta quando *wait_addr != wait_val */
  int wait_val;
  uint32_t wait_until;     /* ... ou quando irq_ticks passar disto */
  char path[80];
  char args[TASK_ARGBUF]; /* argc textos seguidos, cada um com o seu NUL */
  struct task_redir* redir; /* "PROG > arquivo" no Command (0 = sem) */
  /* Linha que nao cabe em args (mais de TASK_ARGBUF bytes ou TASK_ARGC
   * argumentos: o QEMU com todas as opcoes): os mesmos textos num task_mem
   * do tamanho dela, solto no task_reap. 0 = vale args. */
  char* argbig;
};

static struct gui_win* gwins;
static struct gui_task* gtasks;
/* BOX em que nascem as janelas da tarefa (0 = a regra do bv_nova); 0x80: sem
 * tirar o foco do usuario. */
static uint8_t bv_tar[TASK_MAX];
/* Janelas a mais de um programa (k_gui_win_open): gui_owner[g] = tarefa + 1
 * dona da janela g; 0 = livre ou a principal de uma tarefa (gtasks[].gid). O
 * Firefox abre uma por janela de topo (Ctrl+N). No heap, como gwins: o nucleo
 * tem de caber antes do slot 0x58000. Fica no fim do kexports.c: uma static
 * nova aqui mudava o lugar das outras e o TROCA KERNEL recusava a troca. */
extern int* gui_owner;
#define GOWN(g) (gui_owner ? gui_owner[g] : 0)
/* Quadro mostrado de cada janela canvas. O programa pinta em gui.pix e o
 * gui_present copia para ca; o WIN so copia daqui para a tela. Sem isto o WIN
 * redesenhava (mouse, relogio, outro programa) com o programa no meio do
 * quadro: o gui_fill do fundo ja feito e os botoes, listas e imagens ainda
 * nao, e a janela piscava (VIDEOCFG, TEMAS, MENUCFG...). Sem memoria para a
 * copia (pix 0), ou antes do primeiro present, vale o gui.pix como antes.
 * Fica no kexports.c, como o gui_owner (TROCA KERNEL). */
struct gui_front {
  uint32_t* pix;
  int cw, ch;
};
extern struct gui_front* gui_front;
static void gui_front_free(int g);
static int gui_ix;
static int gui_allowed;
static int gui_painting;
static int task_cur = -1;
/* tarefa do WIN rodando agora (-1 = o proprio desktop ou fora do WIN): a
 * captura de saida do kernel (k_exec_capture) fica presa a ela */
int win_task_current(void) { return task_cur; }
/* Tarefa do WIN em execucao (-1 = o laco do WIN / o mundo). kexports.c usa
 * para saber quem esta dentro do sistema de arquivos. */
int gui_task_cur(void) { return task_cur; }
static int host_on;
static uint64_t host_rsp;
static struct mod_cpu host_cpu;
static int task_rr;
#define gui (gwins[gui_ix])

static int in_task(void) {
  return host_on && task_cur >= 0;
}

