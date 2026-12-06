/* cmd_kill.c - encerrar programas a forca, com a memoria que reservaram.
 *
 *   killall          encerra todos os programas abertos depois do inicio
 *                    (ficam o AUTOEXEC, os servicos e o que o WIN abriu
 *                    sozinho); sem EXE do Windows, o WINE.DLL tambem sai
 *   kill <pid>       encerra esse programa (e os que ele chamou)
 *   kill <nome>      encerra todos com esse nome (ex.: kill claude)
 *   kill wine        encerra todos os EXEs do Windows (o Claude Code tambem),
 *                    solta o WINE.DLL e a memoria compartilhada e le o
 *                    WINE.DLL do disco de novo; kill wine /t so mostra
 *   kill win         desmonta o WIN inteiro sem depender do laco dele (o WIN
 *                    preso): encerra os programas que ele abriu, solta
 *                    janelas, desktop, tela em memoria e driver da placa, e
 *                    larga a tarefa do WIN; o Ctrl+F7 abre um WIN novo.
 *                    Rode numa tela de texto (Ctrl+F1). kill win /t so mostra
 *
 * Quem fecha as janelas e solta pilha, heap, DLLs, threads e soquetes e o
 * laco do WIN (visual.c, win_kill); fora do WIN nao ha outro programa rodando.
 */
#include "shell.h"
#include "visual.h"
#include "module.h"
#include "mm.h"
#include "wine.h"
#include "vt.h"
#include "kthread.h"

void mem_resumo_serial(const char* quando);   /* cmd_free.c */
int serial_log_save(void);                    /* kernel.c */

static void put_n(int n) {
  char b[16];
  uint32_to_string((uint32_t)(n < 0 ? 0 : n), b, (int)sizeof(b));
  puts_k(b);
}

static void free_line(void) {
  uint32_t total = 0, used = 0, freeb = 0, largest = 0;
  void um_stats(uint32_t* total, uint32_t* used, uint32_t* free_bytes, uint32_t* largest);
  um_stats(&total, &used, &freeb, &largest);
  puts_k("Memoria alta livre: ");
  put_n((int)(freeb >> 20));
  puts_k(" MB de ");
  put_n((int)(total >> 20));
  puts_k(" MB\n");
}

static int report(int n) {
  if (n == -1) {
    puts_k("O WIN nao esta aberto: fora dele so roda o programa da tela.\n");
    return 1;
  }
  if (n == -2) {
    puts_k("O WIN nao respondeu (esta em outra tela?). Tente de dentro do WIN.\n");
    return 1;
  }
  puts_k("Programas encerrados: ");
  put_n(n);
  puts_k("\n");
  free_line();
  return 0;
}

int cmd_killall(int argc, char** argv) {
  (void)argc;
  (void)argv;
  if (argc >= 2 && argv[1][0] != '*') {
    puts_k("Uso: killall   (ou killall *) - encerra tudo menos os programas de inicio\n");
    return 1;
  }
  return report(win_kill(0, 1));
}

static int ieq(const char* a, const char* b) {
  for (; *a && *b; a++, b++) {
    char x = *a, y = *b;
    if (x >= 'a' && x <= 'z') x = (char)(x - 32);
    if (y >= 'a' && y <= 'z') y = (char)(y - 32);
    if (x != y) return 0;
  }
  return !*a && !*b;
}

/* KILL WINE: todos os EXEs do Windows, depois o WINE.DLL sai e volta.
 * Os buffers vem do kmalloc (sem static: a TROCA KERNEL nao gosta). */
#define KW_PIDS 64
#define KW_TASKS 48
#define KW_MSG 512
struct kw_buf {
  uint32_t pids[KW_PIDS];
  uint32_t tpids[KW_TASKS];
  char nomes[KW_TASKS][32];
  char wnomes[KW_PIDS][32];   /* EXE do Windows de cada pid (fbserver.exe) */
  char msg[KW_MSG];
};

static int kill_wine_run(struct kw_buf* k, int so_mostra) {
  int n, nt, i, j, total = 0, r;
  n = wine_pid_list(k->pids, k->wnomes, KW_PIDS);
  nt = win_task_list(k->nomes, k->tpids, KW_TASKS);
  if (n == 0) {
    puts_k("Nenhum EXE do Windows rodando.\n");
  } else {
    puts_k(so_mostra ? "Seriam encerrados:\n" : "Encerrando:\n");
    for (i = 0; i < n; i++) {
      puts_k("  pid ");
      put_n((int)k->pids[i]);
      for (j = 0; j < nt; j++)
        if (k->tpids[j] == k->pids[i]) break;
      puts_k("  ");
      puts_k(k->wnomes[i][0] ? k->wnomes[i] : j < nt ? k->nomes[j] : "?");
      /* sem tarefa propria no WIN: aberto por um BAT ou por outro EXE */
      if (j >= nt) puts_k("  (sem tarefa no WIN)");
      puts_k("\n");
    }
  }
  if (so_mostra) {
    wine_estado(k->msg, KW_MSG);
    puts_k(k->msg);
    return 0;
  }
  /* quem segurava a memoria, antes de sair (vai para o SERIAL.LOG) */
  mem_resumo_serial("kill wine: antes de encerrar");
  for (i = 0; i < n; i++) {
    r = win_kill(k->pids[i], 0);
    if (r < 0) return report(r);
    total += r;
  }
  if (wine_reload(k->msg, KW_MSG) < 0) {
    /* filho em paralelo que ainda fechava: mais uma volta */
    n = wine_pids(k->pids, KW_PIDS);
    for (i = 0; i < n; i++) {
      r = win_kill(k->pids[i], 0);
      if (r > 0) total += r;
    }
    (void)wine_reload(k->msg, KW_MSG);
  }
  puts_k(k->msg);
  /* o que nao voltou: fica no disco mesmo que o proximo passo seja o reboot */
  mem_resumo_serial("kill wine: depois (o que ficou preso)");
  (void)serial_log_save();
  puts_k("Resumo da memoria por dono no log serial ([mem] no D:\\LOG\\SERIAL.LOG).\n");
  return report(total);
}

static int kill_wine(int so_mostra) {
  struct kw_buf* k;
  int rc;
  if (!win_open()) return report(-1);
  k = (struct kw_buf*)kmalloc((uint32_t)sizeof(*k));
  if (!k) {
    puts_k("Sem memoria para o KILL WINE.\n");
    return 1;
  }
  rc = kill_wine_run(k, so_mostra);
  kfree(k);
  return rc;
}

/* KILL WIN: o WIN preso nao atende o kill/killall/LIMPA (todos pedem ao laco
 * dele). Daqui ele e desmontado de fora (visual.c, win_kill_hard). */
int limpa_pending(void);                 /* cmd_limpa.c */
void limpa_boot_entry(void);
static int kill_win(int so_mostra) {
  char nomes[48][32];
  uint32_t pids[48];
  int i, n;
  if (!win_open()) {
    puts_k("O WIN nao esta aberto.\n");
    return 1;
  }
  n = win_task_list(nomes, pids, 48);
  if (so_mostra) {
    puts_k("KILL WIN /T: nada foi fechado. Sairiam o WIN, o modo grafico /e//n");
    for (i = 0; i < n; i++) {
      puts_k("  pid ");
      put_n((int)pids[i]);
      puts_k("  ");
      puts_k(nomes[i]);
      puts_k("\n");
    }
    if (n <= 0) puts_k("  (nenhum programa)\n");
    if (win_was_rescued()) puts_k("O WIN esta parado por um Ctrl+Alt+Del.\n");
    return 0;
  }
  if (kt_in_thread()) {
    puts_k("KILL WIN: rode no prompt de uma tela de texto (Ctrl+F1).\n");
    return 1;
  }
  n = win_kill_hard();
  if (n == -3) {
    puts_k("KILL WIN: o WIN esta na tela. Va para uma tela de texto (Ctrl+F1) e repita.\n");
    return 1;
  }
  if (n < 0) return report(n);
  if (vt_cur_index() == VT_WIN) {
    puts_k("KILL WIN: programas encerrados; o WIN fecha agora.\n");
    return 0;
  }
  puts_k("WIN desmontado: modo grafico, janelas e desktop soltos. Ctrl+F7 abre um WIN novo.\n");
  (void)report(n);
  if (limpa_pending()) {
    /* um LIMPA pedido antes esperava o WIN preso: continua sem ele */
    puts_k("LIMPA pendente: recomecando as telas agora.\n");
    vt_limpa_finish(limpa_boot_entry);
  }
  return 0;
}

int cmd_kill(int argc, char** argv) {
  const char* a;
  uint32_t pid = 0, pids[16];
  int i, n, total = 0;
  if (argc < 2) {
    puts_k("Uso: kill <pid> | kill <nome> | kill wine [/t] | kill win [/t]   (killall: todos menos os de inicio)\n");
    return 1;
  }
  a = argv[1];
  if (ieq(a, "win")) return kill_win(argc >= 3 && (ieq(argv[2], "/t") || ieq(argv[2], "-t")));
  if (ieq(a, "wine")) return kill_wine(argc >= 3 && (ieq(argv[2], "/t") || ieq(argv[2], "-t")));
  if (a[0] == '*' && !a[1]) return report(win_kill(0, 1));
  for (i = 0; a[i] >= '0' && a[i] <= '9'; i++) pid = pid * 10u + (uint32_t)(a[i] - '0');
  if (i > 0 && !a[i]) return report(win_kill(pid, 0));
  n = win_task_pids(a, pids, 16);
  if (n < 0) return report(-1);
  if (n == 0) {
    puts_k("Nenhum programa com esse nome no WIN.\n");
    return 1;
  }
  for (i = 0; i < n; i++) {
    int r = win_kill(pids[i], 0);
    if (r < 0) return report(r);
    total += r;
  }
  return report(total);
}
