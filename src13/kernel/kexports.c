/* kexports.c - Funcoes do kernel que .EXE/.DLL importam como "KERNEL".
 * Cada linha EXP(nome) vira uma linha de c_compiler/lib/KERNEL.IMP (Makefile),
 * que o link usa para saber o que o kernel oferece. Convencao: cdecl. */
#include "thermal.h"
#include <stdint.h>
#include "shell.h"
#include "drives.h"
#include "mm.h"
#include "net.h"
#include "module.h"
#include "kexports.h"
#include "env.h"
#include "isr.h"
#include "clip.h"
#include "prtscr.h"
#include "visual.h"
#include "fbcon.h"
#include "sched.h"
#include "serial.h"
#include "bootinfo.h"
#include "httpd.h"
#include "vt.h"
#include "smp.h"
#include "kthread.h"
#include "vspace.h"
#include "linkext.h"
#include "rec.h"
#include "nvme.h"
#include "reboot.h"
#include "keymap.h"
#include "wine.h"
#include "vmem.h"
#include "irq.h"
#include "troca.h"
#include "audio.h"
#include "mic.h"
#include "xhci.h"

void mod_exit(int code);
void shell_read_line(char* buf, int max);

static void (*con_hook)(char c);

void kexp_set_console_hook(void (*hook)(char c)) { con_hook = hook; }
void (*kexp_get_console_hook(void))(char c) { return con_hook; }

/* Tela de texto de uma janela do Command (visual.c). Sem pipe: com a saida ou
 * a entrada desviada o programa ve o pipe, como no DOS. */
static const struct kexp_textscr* tscr;
void kexp_set_textscr(const struct kexp_textscr* ops) { tscr = ops; }
static const struct kexp_textscr* tscr_on(void) {
  return (tscr && con_hook && !shell_get_out()) ? tscr : 0;
}
static const struct kexp_textscr* tkey_on(void) {
  return (tscr && con_hook && !shell_pipe_active()) ? tscr : 0;
}

/* ---------- console ---------- */
/* O con_hook e global: e a tela do programa que o WIN esta rodando no mundo
 * (console_attach em visual.c). Uma thread de outro programa (k_thread numa
 * AP, ex.: o console.log do Firefox) escreveria na janela desse programa,
 * por cima do TOP num Command. A saida dela vai so para a serial (e o
 * \LOG\SERIAL.LOG). */
static int con_alheio(void) {
  return kt_in_thread() && kt_cur_pid() != mod_current_pid();
}

/* Captura (k_exec_capture/k_shell_capture) presa a uma tarefa do WIN: o WIN
 * troca o con_hook a cada volta da tarefa (console_attach), entao um
 * programa preemptado no meio da captura voltava escrevendo na janela e a
 * saida sumia (git --version do Claude Desktop: 25 bytes numa vez, 0 na
 * outra).
 * Uma captura por tarefa: antes era uma so para o sistema (cap_buf global) e
 * duas tarefas capturando ao mesmo tempo (dois git do WINE.DLL, cada um no
 * seu processo carregador) trocavam o buffer uma da outra. Agora cada tarefa
 * do WIN (e o mundo, -1) tem a sua vaga; captura dentro de captura na mesma
 * tarefa guarda a de fora e devolve no fim, como antes. */
int win_task_current(void);
static void cap_out(char c);
#define CAP_SLOTS 64
struct capst {
  volatile int used;
  int task;
  char* buf;
  int len, max, cut;
};
static struct capst caps[CAP_SLOTS];
/* captura da tarefa corrente (0 = nenhuma) */
static struct capst* cap_cur(void) {
  int t = win_task_current(), i;
  for (i = 0; i < CAP_SLOTS; i++)
    if (caps[i].used && caps[i].buf && caps[i].task == t) return &caps[i];
  return 0;
}
/* Comeca a captura da tarefa corrente em out. *saved recebe a de fora (se a
 * tarefa ja capturava). 0 = sem vaga. */
static struct capst* cap_begin(char* out, int max, struct capst* saved) {
  struct capst* c = cap_cur();
  int i;
  saved->used = 0;
  if (c) {
    *saved = *c;
  } else {
    for (i = 0; i < CAP_SLOTS; i++)
      if (__sync_bool_compare_and_swap(&caps[i].used, 0, 1)) {
        c = &caps[i];
        break;
      }
    if (!c) return 0;
    c->buf = 0;
    c->task = win_task_current();
  }
  c->len = 0;
  c->max = max;
  c->cut = 0;
  c->buf = out;
  return c;
}
/* Fecha a captura c: escreve o 0 e *len; volta a de fora ou solta a vaga. */
static void cap_end(struct capst* c, const struct capst* saved, int* len) {
  c->buf[c->len] = 0;
  if (len) *len = c->cut ? -c->len : c->len;
  if (saved->used) {
    c->buf = saved->buf;
    c->len = saved->len;
    c->max = saved->max;
    c->cut = saved->cut;
  } else {
    c->buf = 0;
    __sync_lock_release(&c->used);
  }
}
/* Cada chamada de console e um ponto de Ctrl+C (con_break_poll). */
static void con_out(int c) {
  if (cap_cur()) {
    /* Um | ou > dentro da linha capturada (git status | grep pela API ou
     * pela PONTE): o shell trocou a saida; o .EXE escreve nela, e o que sair
     * do lado direito volta para a captura. */
    void (*o)(char) = shell_get_out();
    if (o && o != cap_out) {
      putc((char)c);
      return;
    }
    cap_out((char)c);
    return;
  }
  if (con_hook) con_hook((char)c);
  else putc((char)c);
}

static void k_putc(int c) {
  if (con_alheio()) {
    serial_putc((char)c);
    return;
  }
  con_break_poll();
  con_out(c);
}

static void k_write(const char* s, int n) {
  int i;
  if (s && con_alheio()) {
    for (i = 0; i < n; i++) serial_putc(s[i]);
    return;
  }
  con_break_poll();
  if (!s) return;
  for (i = 0; i < n; i++) con_out(s[i]);
}

/* 1 se o que o programa escreve vai para uma tela que mostra cor ANSI
 * (ESC [ ... m): a tela de texto do DOS ou a janela do Command. 0 com pipe,
 * >, captura (API, PONTE, WINE) ou no log do WIN (sem janela): ai a cor
 * viraria lixo no arquivo. Programas novos procuram com
 * k_dl_sym(0, "k_con_color", 0); kernel antigo = sem cor. */
int cons_hook_is_cmd(void (*h)(char c));   /* video/visual.c */
static int k_con_color(void) {
  if (cap_cur()) return 0;
  if (shell_get_out()) return 0;
  if (!con_hook) return 1;
  return cons_hook_is_cmd(con_hook);
}

/* Depuracao de programas: vai direto para a serial (COM1), sem passar pelo
 * console/VGA. Util para portar bibliotecas antes de existir stdout. */
static void k_dbg(const char* s, int n) {
  int i;
  if (!s) return;
  for (i = 0; i < n; i++) serial_putc(s[i]);
}

/* Linha no log do sistema (Ctrl+F12), com a hora, sem passar pelo console
 * do programa: avisos que com SET PRODUCTION=1 nao devem aparecer no Command.
 * Programas procuram com k_dl_sym(0, "k_syslog", 0) (build 518 ou mais novo). */
static void k_syslog(const char* s) {
  if (!s) return;
  syslog_stamp();
  syslog_puts(s);
}

static void k_puts(const char* s) {
  if (s && con_alheio()) {
    while (*s) serial_putc(*s++);
    return;
  }
  con_break_poll();
  if (!s) return;
  while (*s) con_out(*s++);
}

/* Do lado direito de um pipe ("type x | prog") a entrada vem do pipe;
 * no fim dele k_getc devolve -1 e k_readline -1. */
static int k_getc(void) {
  int c;
  if (shell_pipe_active()) return shell_pipe_getc();
  if (tkey_on()) {
    do {
      c = tscr->key(1);
    } while (c == 0);
    return c;
  }
  do {
    c = shell_get_char();
  } while (c == 0);
  return c;
}

/* Como k_getc, mas nao espera: -1 se nao ha tecla (ou fim do pipe). */
static int k_trygetc(void) {
  int c;
  if (shell_pipe_active()) return shell_pipe_getc();
  if (tkey_on()) {
    c = tscr->key(0);
    return c > 0 ? c : -1;
  }
  c = shell_try_char();
  return c ? c : -1;
}

static int k_readline(char* buf, int max) {
  int n = 0;
  if (!buf || max < 2) return -1;
  if (shell_pipe_active()) {
    int c = -1;
    while (n < max - 1 && (c = shell_pipe_getc()) >= 0 && c != '\n')
      if (c != '\r') buf[n++] = (char)c;
    buf[n] = '\0';
    return (c < 0 && n == 0) ? -1 : n;
  }
  if (tkey_on()) {
    /* Janela do Command: linha com eco, Backspace apaga. */
    for (;;) {
      int c = tscr->key(1);
      if (c < 0) {
        buf[n] = '\0';
        return n ? n : -1;
      }
      if (c == '\n' || c == '\r') {
        con_out('\n');
        break;
      }
      if (c == '\b') {
        if (n > 0) {
          n--;
          con_out('\b');
        }
        continue;
      }
      if (c == 22) {
        /* Ctrl+V: a area de transferencia entra na linha (quebras viram
         * espaco, como no prompt). Antes o 22 se perdia: colar num programa
         * que le a linha (git, ssh, EXE do Windows) nao dava nada. Copia
         * tudo antes do eco, que pode ceder a vez. */
        int cn, k, a = n;
        const char* t = clip_text(&cn);
        while (cn > 0 && (t[cn - 1] == '\n' || t[cn - 1] == '\r')) cn--;
        for (k = 0; k < cn && n < max - 1; k++) {
          unsigned char ch = (unsigned char)t[k];
          if (ch == '\n' || ch == '\t') ch = ' ';
          if (ch < 32 || ch == 127) continue;
          buf[n++] = (char)ch;
        }
        for (k = a; k < n; k++) con_out((unsigned char)buf[k]);
        continue;
      }
      if (c >= 32 && c < 256 && n < max - 1) {
        buf[n++] = (char)c;
        con_out(c);
      }
    }
    buf[n] = '\0';
    return n;
  }
  shell_read_line(buf, max);
  while (buf[n]) n++;
  return n;
}

static void k_clear(void) {
  if (tscr_on()) {
    tscr->clear();
    return;
  }
  clear_screen();
}

/* ---------- arquivos ----------
 * Dono do sistema de arquivos. O fat.c tem um estado so (unidade, FAT,
 * pasta carregada) e cede a CPU no meio de leituras e gravacoes longas (para
 * o desktop respirar): o yield de uma tarefa do WIN passa a vez a outro
 * programa e o de uma thread solta o BKL. Com varios processos gravando ao
 * mesmo tempo (Claude Desktop: navegador, rede, renderer) um entrava no meio
 * do outro e o FAT do disco corrompia. Quem chega com o dono ocupado cede a
 * vez ate ele sair; o dono pode reentrar. Tudo isto corre sob o BKL. */
int gui_task_cur(void); /* visual.c */
static int fs_owner, fs_depth;
static volatile int fs_gen; /* futex: muda a cada saida do dono */
static int fs_me(void) {
  if (kt_in_thread()) return 0x100000 + kt_thread_self();
  return 0x1000 + gui_task_cur() + 1;
}
/* A trava nunca prende o sistema: dona que morreu (thread encerrada a forca
 * no fim do programa, no meio de uma leitura) ou que nao solta em 20 s perde
 * a trava. Antes disso, um Firefox reaberto travava o mundo (e o teclado). */
#define FS_STEAL_MS 20000u
static void fs_steal(const char* why) {
  serial_puts("[fs] trava do sistema de arquivos retomada: ");
  serial_puts(why);
  serial_puts(" dono=");
  serial_hex32((uint32_t)fs_owner);
  serial_puts("\n");
  fs_owner = 0;
  fs_depth = 0;
  fs_gen++;
  kt_futex_wake(&fs_gen, -1);
}
/* 1 se quem chama segura a trava do FS (sched.c: a tarefa nao cede a vez). */
int fs_held_by_me(void) { return fs_depth > 0 && fs_owner == fs_me(); }
/* Dono (0x1000+tarefa do WIN+1 no mundo, 0x100000+tid numa thread) e
 * profundidade da trava, para o HANG.LOG (hang.c). */
void fs_lock_info(int* owner, int* depth) {
  if (owner) *owner = fs_owner;
  if (depth) *depth = fs_depth;
}
/* Ctrl+F1 com o mundo parado (ps2in.c, guardiao): solta a trava a forca. */
void fs_force_release(void) {
  if (fs_depth) fs_steal("tecla de emergencia");
}
/* Tela de EXCEPTION (isr.c, CRASH.LOG): o mundo vai parar; grava sem trava. */
volatile int fs_panic;
/* Publica (drives.h): o drives.c pega a trava em toda entrada; recursiva. */
void dstat_path(const char* p);   /* disks/cmd_dstat.c */
void fs_lock(void) {
  int me;
  uint64_t t0;
  if (fs_panic) return;
  me = fs_me();
  t0 = irq_ticks();
  while (fs_depth && fs_owner != me) {
    if (fs_owner >= 0x100000 && !kt_thread_alive(fs_owner - 0x100000)) {
      fs_steal("dona morta");
      break;
    }
    if (irq_ticks() - t0 > FS_STEAL_MS) {
      fs_steal("20 s sem soltar");
      break;
    }
    /* thread: dorme no futex (solta o BKL de verdade); girando com yield as
     * threads esperando tomavam o BKL o tempo todo e o dono (uma tarefa do
     * WIN, que precisa do mundo) nao voltava: tudo parava */
    if (kt_in_thread()) kt_futex_wait(&fs_gen, fs_gen, 5);
    else sched_yield();
  }
  fs_owner = me;
  fs_depth++;
}
#define fs_enter fs_lock
void fs_unlock(void) {
  if (fs_panic || fs_owner != fs_me()) return; /* a trava foi retomada de quem chama */
  if (fs_depth > 0 && --fs_depth == 0) {
    dstat_path(0);
    fs_owner = 0;
    fs_gen++;
    kt_futex_wake(&fs_gen, -1);
  }
}
#define fs_leave fs_unlock
static int k_fsize(const char* path) {
  int rc;
  fs_enter();
  rc = file_size(path);
  fs_leave();
  return rc;
}
static int k_fload(const char* path, char* buf, int max) {
  int rc;
  fs_enter();
  rc = file_load(path, buf, max);
  fs_leave();
  return rc;
}
static int k_fread(const char* path, uint32_t offset, char* buf, int len) {
  int rc;
  fs_enter();
  rc = file_read_at(path, offset, buf, len);
  fs_leave();
  return rc;
}
static int k_fsave(const char* path, const char* data, int size) {
  int rc;
  fs_enter();
  rc = file_save(path, data, size);
  fs_leave();
  win_desk_touch(path);
  return rc;
}
/* Trecho no lugar (k_dl_sym(0, "k_fwrite_at", 0) nos programas): 0 ok; -9 a
 * unidade nao sabe, grave o arquivo inteiro com k_fsave. */
static int k_fwrite_at(const char* path, uint32_t off, const char* data, int len, uint32_t nsize) {
  int rc;
  fs_enter();
  rc = file_write_at(path, off, data, len, nsize);
  fs_leave();
  if (rc == 0) win_desk_touch(path);
  return rc;
}
int ecam_guard(int on);
static int k_ecam_guard(int on) { return ecam_guard(on); }
static int k_drive(void) { return drives_current(); }
static int k_set_drive(int letter) { return drives_set_current((char)letter); }
/* Unidade do .EXE em execucao (para achar D:\LOG, D:\omni.ja, ...). */
static int k_exe_drive(void) { return mod_exe_drive(); }

/* Nomes da unidade separados por '\n'. Devolve quantos. */
static int k_flist(int letter, char* out, int max) {
  char names[64][32];
  int n = drives_names((char)letter, names, 64);
  int pos = 0;
  int i;
  if (!out || max < 1) return n;
  for (i = 0; i < n; i++) {
    int k = 0;
    while (names[i][k] && pos < max - 2) out[pos++] = names[i][k++];
    if (pos < max - 1) out[pos++] = '\n';
  }
  out[pos] = '\0';
  return n;
}

static int k_dirlist(const char* path, char* out, int max) {
  int rc;
  fs_enter();
  rc = file_list(path, out, max);
  fs_leave();
  return rc;
}

static void k_pwd(char* out, int max) { drives_pwd(out, max); }

static int k_chdir(const char* path) {
  if (!path || !path[0]) return 0;
  return drives_chdir(path);
}

/* Itens de uma pasta com tamanho e data (struct dir_item = k_dirent). */
static int k_dir(const char* path, struct dir_item* out, int max) {
  int rc;
  if (!path || !out || max <= 0) return -1;
  fs_enter();
  rc = drives_items(path, out, max);
  fs_leave();
  return rc;
}

/* Como k_dir, mas com o nome longo inteiro (ate 255): a k_dirent tem
 * name[32] (ABI dos EXEs ja compilados) e nomes maiores voltam como o apelido
 * 8.3 (NOME~1). A FAT do kernel e os drivers com ext LONG (FAT32.DLL) dao o
 * nome longo numa varredura so (drives_items_long); so o caminho antigo, para
 * as unidades sem o atalho, troca cada apelido por drives_long_name. Para o
 * WINE (FindFirstFile): o Chromium cria pastas com GUID de 36 caracteres e
 * depois lista e compara os nomes. */
static int k_dir_long(const char* path, struct dir_item_long* out, int max) {
  struct dir_item* tmp;
  int rc, i;
  if (!path || !out || max <= 0) return -1;
  rc = drives_items_long(path, out, max);
  if (rc >= 0) {
    for (i = 0; i < rc; i++) out[i].pad[0] = out[i].pad[1] = out[i].pad[2] = 0;
    return rc;
  }
  if (rc != -2) return rc;
  tmp = (struct dir_item*)umalloc_owned((uint32_t)sizeof(*tmp) * (uint32_t)max, 0);
  if (!tmp) return -1;
  fs_enter();
  rc = drives_items(path, tmp, max);
  for (i = 0; i < rc; i++) {
    struct dir_item_long* o = &out[i];
    int k, pl = 0;
    for (k = 0; k < 31 && tmp[i].name[k]; k++) o->name[k] = tmp[i].name[k];
    o->name[k] = 0;
    o->size = tmp[i].size;
    o->date = tmp[i].date;
    o->time = tmp[i].time;
    o->dir = tmp[i].dir;
    o->pad[0] = o->pad[1] = o->pad[2] = 0;
    for (k = 0; tmp[i].name[k]; k++)
      if (tmp[i].name[k] == '~') break;
    if (!tmp[i].name[k]) continue; /* sem ~: ja e o nome inteiro */
    {
      char full[DRV_PATH + 40];
      char longn[256];
      while (path[pl] && pl < DRV_PATH - 1) {
        full[pl] = path[pl];
        pl++;
      }
      if (pl && full[pl - 1] != '\\') full[pl++] = '\\';
      for (k = 0; tmp[i].name[k] && pl < (int)sizeof(full) - 1; k++) full[pl++] = tmp[i].name[k];
      full[pl] = 0;
      if (drives_long_name(full, longn, (int)sizeof(longn)) == 0 && longn[0]) {
        for (k = 0; k < 255 && longn[k]; k++) o->name[k] = longn[k];
        o->name[k] = 0;
      }
    }
  }
  fs_leave();
  ufree(tmp);
  return rc;
}

/* A entrada de um arquivo ou pasta so (para o stat): como um item do
 * k_dir_long, mas com uma busca, sem listar a pasta. 0 achou; -1 nao. */
static int k_dir_entry(const char* path, struct dir_item_long* out) {
  int rc;
  if (!path || !out) return -1;
  fs_enter();
  rc = drives_entry(path, out);
  fs_leave();
  return rc;
}

/* Apaga arquivo (aceita * e ?). 0 ou quantos; <0 erro (drives_del). */
static int k_fdelete(const char* path) {
  int rc;
  fs_enter();
  rc = path ? drives_del(path) : -1;
  fs_leave();
  win_desk_touch(path);
  return rc;
}
/* Renomeia sem copiar (drives_rename). <0: ver drives.h; -5/-6 = copiar. */
static int k_frename(const char* from, const char* to) {
  int rc;
  fs_enter();
  rc = drives_rename(from, to);
  fs_leave();
  win_desk_touch(from);
  win_desk_touch(to);
  return rc;
}
/* Mudou algo em ...\DESKTOP: win_desk_touch faz o desktop reler os icones. */
static int k_mkdir(const char* path) {
  int rc;
  fs_enter();
  rc = path ? drives_mkdir(path) : -1;
  fs_leave();
  win_desk_touch(path);
  return rc;
}
static int k_rmdir(const char* path) {
  int rc;
  fs_enter();
  rc = path ? drives_rmdir(path) : -1;
  fs_leave();
  win_desk_touch(path);
  return rc;
}
/* Ambiente do sistema (SET): copia o valor para out. Tamanho; -1 se nao existe. */
static int k_getenv(const char* name, char* out, int max) {
  const char* v = env_get(name);
  int n = 0;
  if (!v) return -1;
  while (v[n] && out && n < max - 1) {
    out[n] = v[n];
    n++;
  }
  if (out && max > 0) out[n] = 0;
  while (v[n]) n++;
  return n;
}
/* val vazio apaga. 0 ok. */
static int k_setenv(const char* name, const char* val) { return env_set(name, val); }
static int k_dfree(int letter, uint32_t* total_kb, uint32_t* free_kb) {
  return drives_space((char)letter, total_kb, free_kb);
}

/* Mascara das unidades montadas: bit 0 = A:, bit 1 = B:, ... bit 25 = Z:.
 * Usada pelo Explorer para listar as unidades sem chutar letras. */
static uint32_t k_drive_mask(void) {
  uint32_t mask = 0;
  int i;
  for (i = 0; i < 26; i++)
    if (drives_is_mounted((char)('A' + i))) mask |= (uint32_t)1u << i;
  return mask;
}

/* ---------- tela de texto 80x25 ---------- */
/* Celulas caractere | cor << 8, como na VGA. No WIN, ou com a saida
 * desviada (pipe), nao ha tela de celulas: devolve -1. */
static int text_screen_ok(void) {
  return !con_hook && !shell_get_out();
}

static int k_vput(int row, int col, const uint16_t* cells, int n) {
  int pos, i;
  if (tscr_on()) return tscr->vput(row, col, cells, n);
  if (!text_screen_ok()) return -1;
  if (!cells || row < 0 || row >= 25 || col < 0 || col >= 80) return 0;
  pos = row * 80 + col;
  if (n > 80 * 25 - pos) n = 80 * 25 - pos;
  for (i = 0; i < n; i++) vga_text[pos + i] = cells[i];
  fbcon_sync();
  return 0;
}

/* Fonte da tela de texto. Quem mudou primeiro responde por ela: quando esse
 * programa termina, kexp_release_pid volta ao desenho padrao. */
static uint32_t font_pid;

static int k_font_get(int ch, uint8_t* glyph) {
  if (tscr_on()) return tscr->font_get(ch, glyph);
  return vga_font_get(ch, glyph);
}

static int k_font_set(int ch, const uint8_t* glyph) {
  int rc;
  if (tscr_on()) return tscr->font_set(ch, glyph);
  if (!text_screen_ok() || vt_bg()) return -1;
  rc = vga_font_set(ch, glyph);
  if (rc == 0 && !font_pid) font_pid = mod_current_pid();
  return rc;
}

static void k_font_reset(void) {
  if (tscr_on()) {
    tscr->font_reset();
    return;
  }
  if (!text_screen_ok() || vt_bg()) return;
  vga_font_reset();
  font_pid = 0;
}

/* Fundo claro na tela de texto: dura ate o programa que pediu terminar. */
static uint32_t blink_pid;

/* Teclado cru (terminal do WSL): ate o programa que pediu terminar. */
static uint32_t kbdraw_pid;
static void k_kbd_raw(int on) {
  vt_kbd_raw(on);   /* da tela do programa; vale quando ela esta visivel */
  kbdraw_pid = on ? mod_current_pid() : 0;
}

/* Registro de nomes -> ponteiro (memoria k_malloc_shared), para um programa
 * achar o servico de outro: o WSL.EXE publica "WSL" (caixa de comandos da
 * VM) e o WSL exec / BASH.EXE do Claude Code acham por aqui. p = 0 tira. */
#define SVC_MAX 8
static struct { char name[16]; void* p; } svc_tab[SVC_MAX];
static int svc_eq(const char* a, const char* b) {
  int i;
  for (i = 0; i < 15 && a[i] && a[i] == b[i]; i++) { }
  return i == 15 || a[i] == b[i];
}
static int k_svc_set(const char* name, void* p) {
  int i, free_i = -1;
  if (!name || !name[0]) return -1;
  for (i = 0; i < SVC_MAX; i++) {
    if (svc_tab[i].name[0] && svc_eq(svc_tab[i].name, name)) {
      svc_tab[i].p = p;
      if (!p) svc_tab[i].name[0] = 0;
      return 0;
    }
    if (!svc_tab[i].name[0] && free_i < 0) free_i = i;
  }
  if (!p) return 0;
  if (free_i < 0) return -1;
  for (i = 0; i < 15 && name[i]; i++) svc_tab[free_i].name[i] = name[i];
  svc_tab[free_i].name[i] = 0;
  svc_tab[free_i].p = p;
  return 0;
}
static void* k_svc_get(const char* name) {
  int i;
  if (!name) return 0;
  for (i = 0; i < SVC_MAX; i++)
    if (svc_tab[i].name[0] && svc_eq(svc_tab[i].name, name)) return svc_tab[i].p;
  return 0;
}
/* 1 se o programa roda numa tela de texto ao fundo (nao a visivel). */
static int k_vt_bg(void) { return vt_bg(); }

static int k_blink(int on) {
  /* A janela sempre mostra o fundo claro: nada a trocar. */
  if (tscr_on()) return 0;
  if (!text_screen_ok() || vt_bg()) return -1;
  vga_text_blink(on);
  blink_pid = on ? 0 : mod_current_pid();
  return 0;
}

/* Cursor em (row, col); row < 0 esconde. */
static int cur_hidden;
static uint8_t cur_start;

int kexp_cursor_hidden(void) { return cur_hidden; }

/* Tela entrando: o modo texto pode ter voltado com o cursor aceso. */
void kexp_cursor_apply(int hidden) {
  if (!fbcon_active() && vga_legacy()) {
    uint8_t v;
    shell_outb(0x3D4, 0x0A);
    v = shell_inb(0x3D5);
    if (!hidden) {
      shell_outb(0x3D5, (uint8_t)(v & (uint8_t)~0x20));
    } else {
      cur_start = (uint8_t)(v & (uint8_t)~0x20);
      shell_outb(0x3D5, (uint8_t)(v | 0x20));
    }
  }
  cur_hidden = hidden;
}

static void k_cursor(int row, int col) {
  if (tscr_on()) {
    tscr->cursor(row, col);
    return;
  }
  if (!text_screen_ok()) return;
  /* Ao fundo, o cursor de verdade e de outra tela: so a posicao muda. */
  if (vt_bg()) {
    if (row >= 0 && row < 25 && col >= 0 && col < 80) goto_xy(row, col);
    return;
  }
  if (row < 0 || row >= 25 || col < 0 || col >= 80) {
    if (fbcon_active()) {
      fbcon_cursor(-1);
    } else if (vga_legacy() && !cur_hidden) {
      shell_outb(0x3D4, 0x0A);
      cur_start = shell_inb(0x3D5);
      shell_outb(0x3D5, (uint8_t)(cur_start | 0x20));
    }
    cur_hidden = 1;
    return;
  }
  if (cur_hidden && !fbcon_active() && vga_legacy()) {
    shell_outb(0x3D4, 0x0A);
    shell_outb(0x3D5, (uint8_t)(cur_start & (uint8_t)~0x20));
  }
  cur_hidden = 0;
  goto_xy(row, col);
}

/* Tamanho da tela de celulas: 80x25 no DOS; numa janela do Command do WIN, o
 * tamanho da janela (e cada mudanca dele chega a k_getc como KEY_RESIZE). */
static int k_textsize(int* cols, int* rows) {
  int c = 80, r = 25;
  if (tscr_on() && tscr->size) {
    tscr->size(&c, &r);
  } else if (!text_screen_ok()) {
    if (cols) *cols = c;
    if (rows) *rows = r;
    return -1;
  }
  if (cols) *cols = c;
  if (rows) *rows = r;
  return 0;
}

int kx_textsize(int* cols, int* rows) { return k_textsize(cols, rows); }
int kx_vput(int row, int col, const uint16_t* cells, int n) { return k_vput(row, col, cells, n); }
void kx_cursor(int row, int col) { k_cursor(row, col); }
int kx_getc(void) { return k_getc(); }
void kx_clear(void) { k_clear(); }
void kx_puts(const char* s) { k_puts(s); }

/* ---------- memoria ---------- */
/* Dono da memoria que um programa pede: numa k_thread, o pid dela. O
 * um_owner() e o do programa que o mundo roda, outro processo quando a thread
 * e do Claude: o TEB de uma thread do Claude saia com o dono de um rg que
 * rodava em paralelo, o fim do rg (ufree_owner) o soltava com a thread viva e
 * o gs_load seguia gravando nele (listas de livres em ciclo, WIN parado no
 * umalloc_top; e o #GP no must_die de 30/11/2026). */
static uint32_t exp_owner(void) { return kt_in_thread() ? kt_cur_pid() : um_owner(); }
static void* k_malloc(uint32_t n) { return umalloc_owned(n, exp_owner()); }
static void* k_malloc_aligned(uint32_t n, uint32_t align) { return umalloc_aligned_owned(n, align, exp_owner()); }
/* O processo passa a receber k_malloc abaixo de 1 GB (ou 2 GB) quando houver:
 * o WINE32 liga para EXE sem LARGEADDRESSAWARE (mm.c um_low_pref). */
static int k_mem_low(int on) { return um_low_pref(exp_owner(), on); }
static void k_free(void* p) { ufree(p); }
/* Memoria sem dono (do kernel): sobrevive ao processo que pediu. Para o que
 * dois processos dividem (pipes do WINE.DLL); quem pediu tem de soltar. */
static void* k_malloc_shared(uint32_t n) { return umalloc_owned(n, wine_shared_owner(exp_owner())); }
static void k_free_shared(void* p) { ufree(p); }
/* RAM acima de 4 GB (so programas de 64 bits enxergam). Teto: SET HIMEM. */
static void* k_hmalloc(uint64_t n, uint64_t align) { return hm_user_alloc(n, align, exp_owner()); }
static void k_hfree(void* p) { hm_user_free(p); }
/* Bloco acima de 4 GB comecando em addr (EXE x64 sem relocacoes, base fixa
 * 0x140000000): 0 se ali ja ha dono. Sai no k_hfree ou no fim do processo. */
static void* k_hmalloc_at(uint64_t addr, uint64_t n) { return hm_user_alloc_at(addr, n, exp_owner()); }
/* RAM acima de 4 GB sem dono (WINE_SHARED_OWNER), como o k_malloc_shared: o
 * cache de imagens e as secoes do WINE.DLL, que sobrevivem ao processo que
 * pediu. A arena baixa (3 GB) e de todos e acabava com o Claude e o Chrome
 * juntos. Sai no k_hfree_shared ou no wine_reset_if_idle. Conta no SET HIMEM.
 * O WINE.DLL acha estas pelo k_dl_sym (kernel antigo: fica na arena baixa). */
static void* k_hmalloc_shared(uint64_t n, uint64_t align) {
  return hm_user_alloc(n, align, wine_shared_owner(exp_owner()));
}
static void k_hfree_shared(void* p) { hm_user_free(p); }
/* Encerra a forca um programa (pid) ou, com all=1, todos menos os de inicio
 * e quem chamou; a memoria dele sai junto (TOP: tecla DEL). Quantos
 * encerrou; -1 sem WIN, -2 o WIN nao respondeu. */
static int k_kill(uint32_t pid, int all) { return win_kill(pid, all); }
static void k_hminfo(uint64_t* quota, uint64_t* used, uint64_t* total_ram) {
  hm_user_info(quota, used, total_ram);
}
/* SSD NVMe cru (so leitura): o WSL.EXE le o NTFS do Windows por aqui. */
static int k_nvme_raw_read(uint64_t lba, uint32_t count, void* buf) {
  return nvme_raw_read(lba, count, buf);
}
static uint64_t k_nvme_raw_sectors(void) { return nvme_raw_sectors(); }
/* Todos os SSDs NVMe, so leitura (nvme_disk_*). O LBA vem em duas metades
 * de 32 bits para os programas do cc (x32), que so passam 32 bits por
 * argumento aos k_*; o nvme_disk_info_t tem o mesmo layout nos dois ABIs. */
static int k_nvme_disk_count(void) { return nvme_disk_count(); }
static int k_nvme_disk_read(int disk, uint32_t lba_lo, uint32_t lba_hi, uint32_t count, void* buf) {
  return nvme_disk_read(disk, ((uint64_t)lba_hi << 32) | lba_lo, count, buf);
}
static int k_nvme_disk_info(int disk, nvme_disk_info_t* out) { return nvme_disk_info(disk, out); }
/* Janela numa particao do Linux de outro SSD (nvme_part_*): o disco da VM
 * do WSL (-b). LBA relativo a particao, em duas metades como acima. */
static int k_nvme_part_open(int disk, int part, int rw, nvme_part_info_t* out) {
  return nvme_part_open(disk, part, rw, mod_current_pid(), out);
}
static int k_nvme_part_read(int h, uint32_t lba_lo, uint32_t lba_hi, uint32_t count, void* buf) {
  return nvme_part_io(h, 0, ((uint64_t)lba_hi << 32) | lba_lo, count, buf);
}
static int k_nvme_part_write(int h, uint32_t lba_lo, uint32_t lba_hi, uint32_t count, const void* buf) {
  return nvme_part_io(h, 1, ((uint64_t)lba_hi << 32) | lba_lo, count, (void*)(uintptr_t)buf);
}
static int k_nvme_part_flush(int h) { return nvme_part_flush(h); }
static void k_nvme_part_close(int h) { nvme_part_close(h, mod_current_pid()); }

/* NAT da VM do WSL.EXE (net_tap_*): fecha sozinho quando o programa sai. */
static uint32_t tap_pid;
static int k_net_tap_open(int lo, int hi) {
  int r = net_tap_open((uint16_t)lo, (uint16_t)hi);
  if (r == 0) tap_pid = mod_current_pid();
  return r;
}
static void k_net_tap_close(void) {
  net_tap_close();
  tap_pid = 0;
}
static int k_net_tap_recv(void* buf, int cap) { return net_tap_recv((uint8_t*)buf, cap); }
static int k_net_tap_send(const void* ip, int len) { return net_tap_send((const uint8_t*)ip, len); }
static void k_net_addr(uint32_t* ip, uint32_t* mask, uint32_t* gw, uint32_t* dns) {
  net_get_addr(ip, mask, gw, dns);
}
/* TEB do Windows da thread corrente (WINE.DLL): vira a base do GS dela
 * (TEB+0 e TEB+0x18 ficam com o kernel, ver kthread.c). 0 desliga. */
static void k_win_teb(void* teb) { kt_win_teb_set((uint64_t)(uintptr_t)teb); }
/* pid do SODOS do processo corrente (WINE.DLL: casar com o wine_pid_gone).
 * EXP_NOLOCK: numa k_thread sem o BKL o um_owner() e o dono de quem esta com
 * o BKL (o WIN, pid 0, ou outro programa), nao o da thread. As threads que o
 * Claude cria de outras threads ficavam no registro de esperas com o pid
 * errado; o Ctrl+Backspace (fim do WIN) nao as limpava e o wine_dump do
 * REBOOT lia o wproc ja solto (#GP). A k_thread guarda o pid dela. */
static uint32_t k_getpid(void) {
  uint32_t r;
  if (kt_in_thread()) return kt_cur_pid();
  /* mundo: sem o BKL o um_owner() e o de quem esta com ele (ver k_cam_frame) */
  kt_bkl_enter();
  r = um_owner();
  kt_bkl_leave();
  return r;
}
/* Memoria num endereco baixo fixo para a imagem de um EXE sem relocacoes. */
static void* k_win_lowmem(uint32_t addr, uint32_t size) { return wine_low_alloc(addr, size); }
/* EXE x64 de base fixa 0x100000000 (Free Pascal): quadros so do processo
 * corrente nessa faixa (vspace.c). 0 = fora da janela, ocupado ou sem RAM. */
static void* k_win_himem(uint64_t addr, uint64_t size) {
  return addr >= VS_HI_START ? wine_low_alloc(addr, size) : 0;
}
/* Memoria virtual dos programas do Windows (kernel/vmem.c). */
static uint64_t k_vm_reserve(uint64_t size, uint64_t align, uint64_t at) {
  return at ? vmem_reserve_at(at, size, exp_owner()) : vmem_reserve(size, align, exp_owner());
}
static int k_vm_commit(uint64_t va, uint64_t size, int prot) { return vmem_commit(va, size, prot); }
static int k_vm_decommit(uint64_t va, uint64_t size) { return vmem_decommit(va, size); }
static int k_vm_release(uint64_t va) {
  uint32_t o = vmem_owner(va), me = exp_owner();
  if (o && o != me) { /* reserva de outro processo: quem e? (vista repetida do Claude sumindo) */
    serial_puts("[vmem] release de reserva alheia va=");
    serial_hex32((uint32_t)(va >> 32));
    serial_hex32((uint32_t)va);
    serial_puts(" dono=");
    serial_hex32(o);
    serial_puts(" quem=");
    serial_hex32(me);
    serial_puts("\n");
  }
  return vmem_release(va);
}
static int k_vm_protect(uint64_t va, uint64_t size, int prot, int* old) { return vmem_protect(va, size, prot, old); }
static int k_vm_query(uint64_t va, struct vmem_info* out) { return vmem_query(va, out); }
static int k_vm_owns(uint64_t va) { return vmem_owns(va); }
static int k_vm_alias(uint64_t va, uint64_t phys, uint64_t size, int prot) { return vmem_alias(va, phys, size, prot); }
static void* k_realloc(void* p, uint32_t n) { return urealloc(p, n); }
static uint32_t k_msize(void* p) { return usize(p); }
static int k_date(void);
static int k_time(void);
/* Relogio do CMOS para o resto do kernel (wine.c). */
int kexp_date(void) { return k_date(); }
int kexp_time(void) { return k_time(); }

static void k_meminfo(uint32_t* total, uint32_t* freeb) {
  um_stats(total, 0, freeb, 0);
}

/* ---------- processos e DLL ---------- */
/* Numa thread (kthread.c), exit encerra so a thread: o quadro do mod_exec
 * e da tarefa principal, em outra pilha. */
static void k_exit(int code) {
  if (kt_in_thread()) kt_thread_exit(code);
  mod_exit(code);
}
void puts_k(const char* s);
/* A linha vai para uma copia (exec_line a corta). Ate 255 caracteres, na
 * pilha; maior (QEMU com muitas opcoes, vindo do BAT.EXE), um kmalloc do
 * tamanho dela. Antes passava de 255 cortada, sem aviso. */
static int k_shell(char* line) {
  char fix[256];
  char* buf = fix;
  int i, n = 0;
  int rc;
  void (*prev)(char);
  if (!line || kt_in_thread()) return 1;
  while (line[n]) n++;
  if (n >= (int)sizeof(fix)) {
    buf = (char*)kmalloc((uint32_t)n + 1u);
    if (!buf) {
      puts_k("Sem memoria para a linha de comando\n");
      return 1;
    }
  }
  for (i = 0; i <= n; i++) buf[i] = line[i];
  /* No WIN a saida do programa vai pela hook; o comando interno usa putc. */
  prev = shell_get_out();
  if (!prev && con_hook) shell_set_out(con_hook);
  rc = shell_exec_quiet(buf);
  shell_set_out(prev);
  if (buf != fix) kfree(buf);
  /* Ctrl+C do boot: o lote (BAT.EXE) que chamou tambem para aqui, mesmo
   * sem escrever nada na tela. */
  if (kbd_boot_break()) con_break_poll();
  if (rc < 0) return 1;
  return rc;
}

/* Como k_shell, mas a saida (comando interno ou .EXE) vai para out, com 0
 * no fim. *len recebe quantos bytes vieram; o que passar de max-1 e cortado
 * e *len fica negativo. Devolve o codigo do comando. */
static void cap_out(char c) {
  struct capst* k;
  if (c == '\f') return;
  k = cap_cur();
  if (!k) {
    putc(c);
    return;
  }
  if (k->len < k->max - 1) k->buf[k->len++] = c;
  else k->cut = 1;
}

/* Quantas capturas podem correr juntas (uma por tarefa do WIN). O WINE.DLL
 * procura com k_dl_sym(0, "k_capture_slots", 0): kernel antigo (sem esta
 * funcao) tem uma captura so, e ele roda os programas do SODOS aninhados. */
static int k_capture_slots(void) { return CAP_SLOTS; }

static int k_shell_capture(char* line, char* out, int max, int* len) {
  struct capst saved, *c;
  void (*prev)(char) = shell_get_out();
  void (*hook)(char) = con_hook;
  int rc;
  if (len) *len = 0;
  if (kt_in_thread()) return -1;
  if (!out || max < 1) return k_shell(line);
  c = cap_begin(out, max, &saved);
  if (!c) return -1;
  con_hook = 0;
  shell_set_out(cap_out);
  rc = k_shell(line);
  shell_set_out(prev);
  con_hook = hook;
  cap_end(c, &saved, len);
  return rc;
}

static int k_exec(const char* path, int argc, char** argv) {
  char full[DRV_PATH];
  char* wide[32];
  uint32_t* narrow = (uint32_t*)argv;
  int n, i;
  if (kt_in_thread()) return MOD_ERR_DEPTH;   /* programa novo so do mundo */
  if (mod_find_exe(path, full, sizeof(full)) != 0) return MOD_ERR_NOTFOUND;
  /* O programa chamador guarda cada ponteiro em 4 bytes. */
  n = argc;
  if (n < 0) n = 0;
  if (n > 31) n = 31;
  for (i = 0; i < n; i++) {
    uint32_t p = narrow ? narrow[i] : 0;
    wide[i] = p ? (char*)(uintptr_t)p : "";
  }
  wide[n] = 0;
  return mod_exec(full, n, wide);
}
/* Como k_exec (argv com ponteiros de 8 bytes), mas a saida do programa vai
 * para out, como no k_shell_capture: o WINE roda o GIT.EXE do SODOS para o
 * Claude Desktop e entrega a saida no pipe do processo do Windows. Sem as
 * regras de aspas do shell (cada argumento vai como veio). */
static int k_exec_capture(const char* path, int argc, char** argv, char* out, int max, int* len) {
  struct capst saved, *c;
  void (*prev)(char) = shell_get_out();
  void (*hook)(char) = con_hook;
  char full[DRV_PATH];
  char* wide[32];
  int rc, n, i;
  if (len) *len = 0;
  if (kt_in_thread() || !out || max < 1) return MOD_ERR_DEPTH;
  if (mod_find_exe(path, full, sizeof(full)) != 0) return MOD_ERR_NOTFOUND;
  n = argc < 0 ? 0 : (argc > 31 ? 31 : argc);
  for (i = 0; i < n; i++) wide[i] = argv && argv[i] ? argv[i] : "";
  wide[n] = 0;
  c = cap_begin(out, max, &saved);
  if (!c) return MOD_ERR_DEPTH;
  con_hook = 0;
  shell_set_out(cap_out);
  rc = mod_exec(full, n, wide);
  shell_set_out(prev);
  con_hook = hook;
  cap_end(c, &saved, len);
  return rc;
}
static const char* k_last_error(void) { return mod_last_error(); }
static int k_dll_load(const char* name) { return mod_dll_load(name); }
static void* k_dll_sym(int h, const char* name) { return mod_dll_sym(h, name); }
static void k_dll_free(int h) { mod_dll_free(h); }
/* Bibliotecas ELF (.so): dlopen/dlsym/dladdr da libc ficam em cima destas. */
static int k_dl_open(const char* name, int flags) { return mod_dl_open(name, flags); }
static void* k_dl_sym(int h, const char* name, const void* caller) { return mod_dl_sym(h, name, caller); }
static int k_dl_info(int h, struct k_dl_info* out) { return mod_dl_info(h, out); }
static int k_dl_iter(int index, struct k_dl_info* out) { return mod_dl_iter(index, out); }
static int k_dl_init_next(struct k_dl_info* out) { return mod_dl_init_next(out); }
static int k_dl_fini_next(struct k_dl_info* out) { return mod_dl_fini_next(out); }
static int k_dl_addr(const void* addr, struct k_dl_addr* out) { return mod_dl_addr(addr, out); }

/* ---------- tempo e aleatoriedade ---------- */
static uint32_t rdtsc_lo(uint32_t* hi) {
  uint32_t lo, h;
  __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(h));
  if (hi) *hi = h;
  return lo;
}

static uint32_t k_rdtsc(uint32_t* hi) { return rdtsc_lo(hi); }
/* Lacos de espera costumam ler o relogio: tambem e ponto de Ctrl+C.
 * Sem BKL no thunk (EXP_NOLOCK): o relogio e o k_* mais chamado pelas threads
 * do Firefox (clock_gettime) e esperar o BKL do mundo por ele custava caro.
 * Thread: so le os ticks. Mundo: pega o BKL como o thunk faria. */
static uint32_t k_ms(void) {
  uint32_t r;
  if (kt_in_thread()) return net_ms_fast();
  kt_bkl_enter();
  con_break_poll();
  r = net_ms();
  kt_bkl_leave();
  return r;
}

static int cmos_in(int reg) {
  shell_outb(0x70, (uint8_t)reg);
  return shell_inb(0x71);
}

static int bcd_byte(int v) { return (v & 15) + ((v >> 4) & 15) * 10; }

/* Trava do CMOS (portas 0x70/0x71: indice e dado, um par que nao pode se
 * misturar entre CPUs). Pega com as interrupcoes desligadas. Antes era o
 * BKL que protegia; k_date e k_time sairam dele em 18/12/2026. */
static volatile int cmos_lock;
static int cmos_try(uint64_t* fl) {
  __asm__ volatile ("pushfq; popq %0; cli" : "=r"(*fl) :: "memory");
  if (!__atomic_exchange_n(&cmos_lock, 1, __ATOMIC_ACQUIRE)) return 1;
  if (*fl & 0x200) __asm__ volatile ("sti" ::: "memory");
  return 0;
}
static void cmos_take(uint64_t* fl) {
  while (!cmos_try(fl)) __asm__ volatile ("pause");
}
static void cmos_give(uint64_t fl) {
  __atomic_store_n(&cmos_lock, 0, __ATOMIC_RELEASE);
  if (fl & 0x200) __asm__ volatile ("sti" ::: "memory");
}

/* Leituras do RTC; so com a cmos_lock. */
/* AAAAMMDD. O seculo vem do registrador 0x32; sem ele, assume 2000. */
static int rtc_date_raw(void) {
  int century, year, month, day, binary, guard = 0;
  while ((cmos_in(0x0A) & 0x80) && guard++ < 1000) {}
  binary = cmos_in(0x0B) & 0x04;
  day = cmos_in(0x07);
  month = cmos_in(0x08);
  year = cmos_in(0x09);
  century = cmos_in(0x32);
  if (!binary) {
    day = bcd_byte(day);
    month = bcd_byte(month);
    year = bcd_byte(year);
    century = bcd_byte(century);
  }
  if (century < 19 || century > 22) century = 20;
  if (month < 1 || month > 12 || day < 1 || day > 31) return 0;
  return (century * 100 + year) * 10000 + month * 100 + day;
}

/* HHMMSS do relogio (UTC, como o k_date); -1 se o RTC der lixo. */
static int rtc_time_raw(void) {
  int h, m, s, binary, h24, pm, guard = 0;
  while ((cmos_in(0x0A) & 0x80) && guard++ < 1000) {}
  binary = cmos_in(0x0B) & 0x04;
  h24 = cmos_in(0x0B) & 0x02;
  s = cmos_in(0x00);
  m = cmos_in(0x02);
  h = cmos_in(0x04);
  pm = h & 0x80;
  h &= 0x7F;
  if (!binary) {
    s = bcd_byte(s);
    m = bcd_byte(m);
    h = bcd_byte(h);
  }
  if (!h24) {
    if (h == 12) h = 0;
    if (pm) h += 12;
  }
  if (h > 23 || m > 59 || s > 59) return -1;
  return h * 10000 + m * 100 + s;
}

/* ---------- relogio de parede (k_date, k_time) ----------
 * Ler o RTC sao uns 8 acessos de porta mais a espera do "update in
 * progress" (ate 1000 voltas), e o WINE.DLL chama k_date e k_time a cada
 * consulta de hora (wunix_now). Ate 18/12/2026 isso era feito com o BKL
 * (BKLMED: 1,1% das amostras do BKL preso). Agora o RTC e lido no maximo uma
 * vez por minuto, com a cmos_lock; no meio, a hora e a base mais o
 * net_ms_fast (sem estado, sem BKL). k_date e k_time sao EXP_NOLOCK.
 * - A base e um par (segundo Unix, ms do net_ms_fast) num uint64: lido e
 *   gravado de uma vez, sem trava.
 * - Na releitura, se o RTC concorda com a conta, a base so anda (guarda a
 *   fase do segundo); se discorda, adota o RTC.
 * - wall_last: a fase do segundo do RTC e desconhecida, entao uma releitura
 *   podia voltar 1 s. A hora nao volta, salvo mais de 2 s (DATE/TIME).
 * - Sem o PIT (net_has_clock 0) le o RTC a cada chamada, como antes. */
#define WALL_RESYNC_MS 60000u
static volatile uint64_t wall_base;   /* segundo << 32 | ms; 0 = sem base */
static volatile uint32_t wall_last;

static int64_t days_from_civil(int y, int m, int d) {
  int64_t era;
  int yoe, doy, doe;
  y -= m <= 2;
  era = (y >= 0 ? y : y - 399) / 400;
  yoe = (int)(y - era * 400);
  doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

static int civil_from_days(int64_t z) {   /* AAAAMMDD */
  int64_t era;
  int doe, yoe, doy, mp, d, m, y;
  z += 719468;
  era = (z >= 0 ? z : z - 146096) / 146097;
  doe = (int)(z - era * 146097);
  yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  y = (int)(yoe + era * 400);
  doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  mp = (5 * doy + 2) / 153;
  d = doy - (153 * mp + 2) / 5 + 1;
  m = mp < 10 ? mp + 3 : mp - 9;
  y += m <= 2;
  return y * 10000 + m * 100 + d;
}

/* Segundo Unix do RTC; 0 se ele der lixo. Com a cmos_lock. A data e lida
 * antes e depois da hora: se virou a meia-noite no meio, le de novo. */
static uint32_t rtc_unix_raw(void) {
  int d = 0, t = -1, d2 = -1, i;
  int64_t days;
  for (i = 0; i < 3; i++) {
    d = rtc_date_raw();
    t = rtc_time_raw();
    d2 = rtc_date_raw();
    if (d == d2) break;
  }
  if (!d || t < 0 || d != d2) return 0;
  days = days_from_civil(d / 10000, d / 100 % 100, d % 100);
  if (days <= 0 || days >= 49710) return 0;   /* 1970..2106 */
  return (uint32_t)(days * 86400 + (t / 10000) * 3600 + (t / 100 % 100) * 60 + t % 100);
}

/* Segundo Unix de agora; 0 se o RTC da lixo. */
static uint32_t wall_now(void) {
  uint64_t b, fl;
  uint32_t now, sec = 0, ms0 = 0, el = 0, s, last;
  if (!net_has_clock()) {
    cmos_take(&fl);
    s = rtc_unix_raw();
    cmos_give(fl);
    return s;
  }
  b = wall_base;
  now = net_ms_fast();
  if (b) {
    sec = (uint32_t)(b >> 32);
    ms0 = (uint32_t)b;
    el = now - ms0;
  }
  if (!b || el >= WALL_RESYNC_MS) {
    /* sem base, espera quem esta lendo; com base, quem nao pega a trava
     * usa a base velha (vale ate a releitura) */
    int got = 1;
    if (b) got = cmos_try(&fl);
    else cmos_take(&fl);
    if (got) {
      uint32_t r = rtc_unix_raw();
      now = net_ms_fast();
      b = wall_base;
      if (r) {
        if (b) {
          sec = (uint32_t)(b >> 32);
          ms0 = (uint32_t)b;
          el = now - ms0;
        }
        if (b && r == sec + el / 1000)
          b = (uint64_t)(sec + el / 1000) << 32 | (uint32_t)(ms0 + el / 1000 * 1000);
        else
          b = (uint64_t)r << 32 | now;
        wall_base = b;
      }
      cmos_give(fl);
      if (!b) return 0;
      sec = (uint32_t)(b >> 32);
      ms0 = (uint32_t)b;
      el = now - ms0;
    }
  }
  s = sec + el / 1000;
  last = wall_last;
  for (;;) {
    if ((int32_t)(s - last) <= 0 && (int32_t)(last - s) <= 2) return last;
    if (__atomic_compare_exchange_n(&wall_last, &last, s, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
      return s;
  }
}

/* DATE e TIME mudaram o RTC: a proxima leitura refaz a base. */
static void wall_reset(void) {
  wall_base = 0;
}

static int k_date(void) {
  uint32_t s = wall_now();
  uint64_t fl;
  int d;
  if (s) return civil_from_days((int64_t)(s / 86400u));
  cmos_take(&fl);
  d = rtc_date_raw();
  cmos_give(fl);
  return d;
}

static int k_time(void) {
  uint32_t s = wall_now();
  uint64_t fl;
  int t;
  if (s) {
    s %= 86400u;
    return (int)((s / 3600) * 10000 + (s / 60 % 60) * 100 + s % 60);
  }
  cmos_take(&fl);
  t = rtc_time_raw();
  cmos_give(fl);
  return t;
}

/* Junta o TSC com a fase do PIT; o tempo entre teclas e pacotes varia de verdade. */
static uint32_t mix_state = 0x9E3779B9u;
static void k_random(uint8_t* out, int n) {
  int i;
  for (i = 0; i < n; i++) {
    uint32_t hi;
    uint32_t lo = rdtsc_lo(&hi);
    uint32_t pit;
    int k;
    shell_outb(0x43, 0x00);
    pit = shell_inb(0x40);
    pit |= (uint32_t)shell_inb(0x40) << 8;
    mix_state ^= lo + (hi << 7) + (pit << 16);
    for (k = 0; k < 4; k++) {
      mix_state ^= mix_state << 13;
      mix_state ^= mix_state >> 17;
      mix_state ^= mix_state << 5;
      mix_state += 0x6D2B79F5u;
    }
    out[i] = (uint8_t)(mix_state >> 24);
  }
}

/* ---------- escalonamento cooperativo ---------- */
/* Programas e DLLs (libsodos) usam para ceder o turno sem esperar tecla. */
static void k_yield(void) { sched_yield(); }

/* ---------- rede ---------- */
static int k_net_ready(void) { return net_ready(); }
static int k_dns(const char* host, uint32_t* ip) { return net_resolve(host, ip); }
static uint32_t tcp_pid;   /* programa dono da conexao da API */

static int k_tcp_connect(const char* host, int port) {
  int rc = net_tcp_connect(host, port);
  if (rc == 0) tcp_pid = mod_current_pid();
  return rc;
}
static int k_tcp_send(const void* d, int n) { return net_tcp_send(d, n); }
static int k_tcp_recv(void* d, int cap) {
  con_break_poll();
  return net_tcp_recv(d, cap);
}
static int k_net_pending(void) { return net_tcp_pending(); }
static void k_tcp_close(void) {
  net_tcp_close();
  tcp_pid = 0;
}

/* Soquetes nao bloqueantes (varias conexoes): ver net.h. */
static int k_sock_connect(uint32_t ip, int port) {
  return net_sock_connect(ip, port, mod_current_pid());
}
static int k_sock_poll(int h) { return net_sock_poll(h); }
static int k_sock_err(int h) { return net_sock_err(h); }
static int k_sock_send(int h, const void* d, int n) { return net_sock_send(h, d, n); }
static int k_sock_recv(int h, void* d, int cap, int peek) { return net_sock_recv(h, d, cap, peek); }
static void k_sock_close(int h) { net_sock_close(h); }
static int k_sock_info(int h, uint32_t* lip, int* lport, uint32_t* rip, int* rport) {
  return net_sock_info(h, lip, lport, rip, rport);
}
static void k_net_pump(void) { net_sock_pump(); }

void kexp_release_pid(uint32_t pid) {
  if (!pid) return;
  net_sock_release_owner(pid);
  /* Ao fundo, a fonte e o piscar na tela sao de outra tela: nao mexe. */
  if (font_pid == pid) {
    if (!vt_bg()) vga_font_reset();
    font_pid = 0;
  }
  nvme_part_release_pid(pid); /* janelas do -b do WSL.EXE que saiu sem fechar */
  if (tap_pid == pid) {
    net_tap_close();
    tap_pid = 0;
  }
  if (kbdraw_pid == pid) {
    vt_kbd_raw(0);
    kbdraw_pid = 0;
  }
  if (blink_pid == pid) {
    if (!vt_bg()) vga_text_blink(1);
    blink_pid = 0;
  }
  if (tcp_pid != pid) return;
  net_tcp_close();
  tcp_pid = 0;
}

/* ---------- janela canvas do WIN (visual.c) ---------- */
/* gui_thread_enter/leave: chamado por uma thread do programa (o compositor
 * do Firefox pinta de outra CPU), o desenho vai para a janela do programa
 * dela, e nao para a do programa que o mundo esta rodando. */
static int k_gui_open(const char* title) { return gui_open(title); }
static void k_gui_close(void) { gui_close(); }
static void k_gui_title(const char* title) {
  int g = gui_thread_enter();
  gui_title(title);
  gui_thread_leave(g);
}
static void k_gui_size(int* w, int* h) {
  int g = gui_thread_enter();
  gui_size(w, h);
  gui_thread_leave(g);
}
static void k_gui_font(int* cw, int* ch) { gui_font(cw, ch); }
static void k_gui_fill(int x, int y, int w, int h, uint32_t rgb) {
  int g = gui_thread_enter();
  gui_fill(x, y, w, h, rgb);
  gui_thread_leave(g);
}
static void k_gui_text(int x, int y, const char* s, int n, uint32_t fg, uint32_t bg, int flags) {
  int g = gui_thread_enter();
  gui_text(x, y, s, n, fg, bg, flags);
  gui_thread_leave(g);
}
static void k_gui_present(void) {
  int g = gui_thread_enter();
  gui_present();
  gui_thread_leave(g);
}
/* Numa thread a espera fica aqui, cedendo a CPU dela entre uma olhada e
 * outra: o gui_event so tira da fila, e a janela trocada pelo
 * gui_thread_enter nao pode ficar assim enquanto a thread solta o BKL. */
static int k_gui_event(int* ev, int timeout_ms) {
  uint32_t t0;
  if (!kt_in_thread()) return gui_event(ev, timeout_ms);
  if (!ev) return -1;
  t0 = net_ms_fast();
  for (;;) {
    int g = gui_thread_enter();
    int r = gui_event(ev, 0);
    gui_thread_leave(g);
    if (r != 0 || timeout_ms == 0) return r;
    if (timeout_ms > 0 && (int)(net_ms_fast() - t0) >= timeout_ms) return 0;
    kt_yield_in_thread();
  }
}
static int k_gui_raw(int on) {
  int g = gui_thread_enter();
  int r = gui_raw_set(on);
  gui_thread_leave(g);
  return r;
}
/* Realce sob o rato: a janela em foco recebe GUI_EV_MOVE (teclado e cliques
 * normais). Kernels de 2026-11-27 em diante; os programas procuram com
 * k_dl_sym(0, "k_gui_hover", 0) (num kernel antigo o k_gui_raw(2) seria o cru). */
static int k_gui_hover(int on) {
  int g = gui_thread_enter();
  int r = gui_raw_set(on ? 2 : 0);
  gui_thread_leave(g);
  return r;
}
/* Arrastar e soltar entre janelas (EXPLORER): ver gui_dnd em visual.h.
 * Kernels de 2026-11-29 em diante; os programas procuram com
 * k_dl_sym(0, "k_gui_dnd", 0). */
static int k_gui_dnd(int op, char* buf, int max) {
  int g = gui_thread_enter();
  int r = gui_dnd(op, buf, max);
  gui_thread_leave(g);
  return r;
}
/* Forma da seta sobre a janela do programa: 0 seta, 1 <->, 2 vertical,
 * 3 diagonal NO-SE, 4 diagonal NE-SO, 5 mover, 6 texto (SETA_* do so.h). Kernels
 * de 2026-12-14 (build 497) em diante: k_dl_sym(0, "k_gui_cursor", 0). */
static int k_gui_cursor(int forma) {
  int g = gui_thread_enter();
  int r = gui_cursor_set(forma);
  gui_thread_leave(g);
  return r;
}
/* Seta em (x, y) do cliente da janela do programa com foco (SetCursorPos do
 * WINE). 0 ok, -1 sem foco ou fora. Build 523 em diante: k_dl_sym(0,
 * "k_gui_warp", 0). */
static int k_gui_warp(int x, int y) {
  int g = gui_thread_enter();
  int r = gui_warp_set(x, y);
  gui_thread_leave(g);
  return r;
}
static int k_gui_clip(int on) {
  int g = gui_thread_enter();
  int r = gui_clip_set(on);
  gui_thread_leave(g);
  return r;
}
static void k_gui_pixels(int x, int y, int w, int h, const void* rgba, int stride) {
  int g = gui_thread_enter();
  gui_pixels(x, y, w, h, rgba, stride);
  gui_thread_leave(g);
}

/* Varias janelas por programa (Firefox: Ctrl+N), ver gui_win_open em
 * visual.c. id = numero da janela: k_gui_win_id e a principal (a do
 * k_gui_open), k_gui_win_open abre outra (so a thread principal). Os k_gui_*
 * de sempre seguem na principal. Kernels de 2026-12-03 em diante; os
 * programas procuram com k_dl_sym(0, "k_gui_win_open", 0). */
static int k_gui_win_id(void) { return gui_win_id(); }
/* 1 se a janela da frente do WIN e do programa (build 499): k_dl_sym(0, "k_gui_foco", 0) */
static int k_gui_foco(void) { return gui_foco_meu(); }
static int k_gui_win_open(const char* title) {
  return kt_in_thread() ? -1 : gui_win_open(title);
}
static int k_gui_win_close(int id) { return gui_win_close(id); }
/* Janela-modelo (dialogo): area cw x ch, no meio da principal, estilo GUI_EST_* */
static int k_gui_win_open_ex(const char* title, int cw, int ch, int estilo) {
  return kt_in_thread() ? -1 : gui_win_open_ex(title, cw, ch, estilo);
}
static int k_gui_win_estilo(int id, int estilo) { return gui_win_estilo(id, estilo); }
static int k_gui_win_size(int id, int* w, int* h) {
  int s = gui_win_enter(id);
  if (s == -2) {
    if (w) *w = 0;
    if (h) *h = 0;
    return -1;
  }
  gui_size(w, h);
  gui_win_leave(s);
  return 0;
}
static int k_gui_win_pixels(int id, int x, int y, int w, int h, const void* rgba, int stride) {
  int s = gui_win_enter(id);
  if (s == -2) return -1;
  gui_pixels(x, y, w, h, rgba, stride);
  gui_win_leave(s);
  return 0;
}
static int k_gui_win_present(int id) {
  int s = gui_win_enter(id);
  if (s == -2) return -1;
  gui_present();
  gui_win_leave(s);
  return 0;
}
static int k_gui_win_title(int id, const char* title) {
  int s = gui_win_enter(id);
  if (s == -2) return -1;
  gui_title(title);
  gui_win_leave(s);
  return 0;
}
static int k_gui_win_clip(int id, int on) {
  int s = gui_win_enter(id), r;
  if (s == -2) return -1;
  r = gui_clip_set(on);
  gui_win_leave(s);
  return r;
}
/* Sem esperar: 0 = nada na fila, -1 = a janela nao e do programa. */
static int k_gui_win_event(int id, int* ev) {
  if (!ev) return -1;
  return gui_win_event(id, ev);
}

/* 0 = retro, 1 = avancado; devolve o modo anterior (mode < 0 so consulta). */
static int k_gui_quality(int mode) {
  if (mode < 0) return gui_quality_get();
  return gui_quality_set(mode);
}

static int k_win_bg(uint32_t rgb) { return win_bg_set(rgb); }

static int k_win_key(int ch) { return win_api_key(ch); }

static int k_win_launch(const char* path) { return kt_in_thread() ? -1 : win_launch(path); }
/* Programa com um argumento, como tarefa do WIN (roda em paralelo com quem pediu).
 * -1: o WIN nao esta no ar ou ja ha um pedido na fila (tente de novo). */
static int k_win_launch_arg(const char* exe, const char* arg) {
  int r;
  if (kt_in_thread()) return -1;
  r = win_launch_arg(exe, arg);
  /* filho em paralelo do WINE.DLL: nasce na copia do pai (TROCA WINE) */
  if (r == 0 && arg) wine_note_spawn(arg);
  return r;
}

/* Abrir um arquivo pelo programa associado (LINKEXT.DLL). 0 = abriu; 1 = sem
 * associacao ou LINKEXT desligado (o programa segue com o padrao dele). */
static int k_open_file(const char* path) {
  if (kt_in_thread() || !path) return 1;
  return linkext_fn ? linkext_fn(path) : 1;
}

/* Pendrive (PENDRIVE.EXE, DISKSYNC). op 0: letra atual (0 = SET PENDRIVE=0),
 * negativa se ainda nao montado; 1: SCAN, texto em out, devolve a letra
 * montada; 2: montar na letra arg; 3: soltar (EJECT). */
static int k_pendrive(int op, int arg, char* out, int max) {
  int L;
  if (kt_in_thread()) return -1;
  switch (op) {
    case 0:
      L = drives_usb_letter();
      if (!L) return 0;
      (void)drives_is_mounted((char)L);   /* monta sozinho se puder */
      return drives_usb_mounted() ? L : -L;
    case 1: return drives_usb_scan(out, max);
    case 2: return drives_usb_mount_at((char)arg);
    case 3: return drives_usb_eject();
    default: return -2;
  }
}

/* area de transferencia do kernel (a mesma do Ctrl+C/Ctrl+V do WIN e do DOS) */
static void k_clip_set(const char* s, int n) { clip_set(s, n); }

static int k_clip_get(char* out, int max) { return clip_get(out, max); }

/* imagem da area de transferencia: fmt 0 PNG, 1 DIB (WINE.DLL) */
static int k_clip_img(int fmt, void* out, int max) { return clip_img_get(fmt, out, max); }
static unsigned k_clip_seq(void) { return clip_seq(); }
/* Ctrl+Shift+S (RECORTE.EXE): grava o PNG em D:\TEMP e poe na area de
 * transferencia */
static int k_clip_area(const void* rgba, int w, int h, char* out, int max) {
  return prtscr_area(rgba, w, h, out, max);
}

static int k_win_wallpaper(const void* rgba, int w, int h) {
  return win_wall_set((const uint8_t*)rgba, w, h);
}

/* interface: posicao do menu (0 esq, 1 centro, 2 dir), menu translucido, painel IA */
static int k_ui_menu_pos(int pos) {
  if (pos < 0) return ui_menu_pos_get();
  return ui_menu_pos_set(pos);
}
static int k_ui_glass(int on) {
  if (on < 0) return ui_glass_get();
  return ui_glass_set(on);
}
/* tema: set = pasta em \SODOS\ICONS (NULL so consulta), out = estado */
static int k_ui_theme(const char* set, struct ui_theme_info* out) {
  return ui_theme_api(set, out);
}
static int k_ui_ia(int on) {
  if (on < 0) return ui_ia_get();
  return ui_ia_set(on);
}
static int k_gui_dock(const char* title, int w) { return gui_dock_open(title, w); }
/* Alt+Tab: o WINTAB.EXE le a pilha de janelas e as miniaturas. */
static int k_win_list(struct k_win_info* out, int max) { return kt_in_thread() ? -1 : win_list_api(out, max); }
static int k_win_thumb(int i, void* rgba, int w, int h) {
  return kt_in_thread() ? -1 : win_thumb_api(i, rgba, w, h);
}
static int k_win_shot(int x, int y, int w, int h, void* rgba) {
  return kt_in_thread() ? -1 : win_shot_api(x, y, w, h, rgba);
}
/* A seta do mouse (posicao e forma), para desenhar no que o k_win_shot tirou. */
static int k_win_seta(int* v, char* forma, int max) { return win_seta_api(v, forma, max); }
static int k_win_activate(int id) { return kt_in_thread() ? -1 : win_activate_api(id); }
static int k_alttab(int* tabs) { return alttab_api(tabs); }
static int k_alttab_wait(int seq, int ms) { return kt_in_thread() ? -1 : alttab_wait_api(seq, ms); }
/* Tecla Win (WINMENU.EXE) e janela transparente (k_gui_transp). */
static int k_winmenu(int op, int arg) { return kt_in_thread() ? -1 : winmenu_api(op, arg); }
/* Botao SODOS com [Launcher] no WIN.CFG (LAUNCHER.EXE) e abrir um documento
 * como o duplo clique do desktop (Recentes do launcher). */
static int k_winlauncher(int op, int arg) { return kt_in_thread() ? -1 : winlauncher_api(op, arg); }
static int k_win_open_doc(const char* path) { return kt_in_thread() ? -1 : win_open_doc(path); }
static int k_gui_transp(int on) { return gui_transp_set(on); }
/* Ampliar/restaurar a janela do programa (Ctrl+Enter fora de campo no WINE). */
static int k_gui_max(int op) {
  int g = gui_thread_enter();
  int r = gui_max_set(op);
  gui_thread_leave(g);
  return r;
}
/* Minimizar/restaurar a janela do programa (WINE.DLL: SC_MINIMIZE e
 * ShowWindow(SW_MINIMIZE/SW_RESTORE), os botoes desenhados pelo Electron). */
static int k_gui_min(int op) {
  int g = gui_thread_enter();
  int r = gui_min_set(op);
  gui_thread_leave(g);
  return r;
}
/* Modificadores apertados agora: bit 0 Shift, 1 Ctrl, 2 Alt (os GUI_MOD_*).
 * O clique do WIN (GUI_EV_DOWN) nao os leva: o Explorer pergunta aqui para o
 * Ctrl+clique e o Shift+clique marcarem varios arquivos. So le as flags do
 * teclado: sem BKL. */
static int k_kbd_mods(void) {
  return (keymap_shift() ? 1 : 0) | (kbd_ctrl_down() ? 2 : 0) | (kbd_alt_down() ? 4 : 0);
}
/* Tela cheia (F11) da janela do programa: id < 0 a principal (k_gui_open),
 * senao uma do k_gui_win_open. op < 0 consulta, 0 sai, 1 entra. Devolve 1 em
 * tela cheia, 0 nao, -1 sem janela. O Firefox acompanha por aqui o F11 do WIN
 * (esconde as barras dele) e pede a tela cheia do video. */
static int k_gui_full(int id, int op) {
  int s, r;
  if (id < 0) {
    s = gui_thread_enter();
    r = gui_full_set(op);
    gui_thread_leave(s);
    return r;
  }
  s = gui_win_enter(id);
  if (s == -2) return -1;
  r = gui_full_set(op);
  gui_win_leave(s);
  return r;
}
/* G4d/J2 (docs/GPU.md): o conteudo da janela (id < 0 a principal) vem de um
 * BO do programa na VRAM (k_gpu: linear, 32 bits, pitch em pixels e linhas);
 * a placa copia as partes visiveis direto para a tela. bo 0 volta aos pixels
 * da RAM. k_gui_win_gpu_present avisa quadro novo no BO e devolve < 0 se a
 * janela nao tem BO, 0 sem nada visivel (ou com menu do WIN aberto). */
static int k_gui_win_gpu(int id, int bo, unsigned pitch, unsigned alt) {
  int s, r;
  uint32_t pid = exp_owner();
  if (id < 0) {
    s = gui_thread_enter();
    r = gui_win_gpu(bo, pitch, alt, pid);
    gui_thread_leave(s);
    return r;
  }
  s = gui_win_enter(id);
  if (s == -2) return -1;
  r = gui_win_gpu(bo, pitch, alt, pid);
  gui_win_leave(s);
  return r;
}
/* Furos na superficie da placa: n (ate 8) retangulos x,y,w,h do conteudo
 * que mostram os pixels da RAM (menus e dialogos compostos pelo programa). */
static int k_gui_win_gpu_furos(int id, const int* r, int n) {
  int s, ret;
  if (id < 0) {
    s = gui_thread_enter();
    ret = gui_win_gpu_furos(r, n);
    gui_thread_leave(s);
    return ret;
  }
  s = gui_win_enter(id);
  if (s == -2) return -1;
  ret = gui_win_gpu_furos(r, n);
  gui_win_leave(s);
  return ret;
}
static int k_gui_win_gpu_present(int id) {
  int s, r;
  if (id < 0) {
    s = gui_thread_enter();
    r = gui_win_gpu_present();
    gui_thread_leave(s);
    return r;
  }
  s = gui_win_enter(id);
  if (s == -2) return -1;
  r = gui_win_gpu_present();
  gui_win_leave(s);
  return r;
}
/* Bandeja do WIN (SET BANDEJA=1): o Shell_NotifyIconW do WINE.DLL poe o
 * icone do programa e busca os cliques nele (op BJ_* em visual.c). */
/* O painel do programa vira menu: clique fora manda GUI_EV_FORA (11). */
static int k_gui_menu(int on) { return kt_in_thread() ? -1 : gui_menu_set(on); }
/* Gravacao de tela (kernel/rec.h): so do mundo, como o resto do WIN. */
/* Numa thread so o que le (TEXTO, TELAS, VIVO, ESTADO; com o BKL do thunk):
 * o RECVID grava uma tela de texto numa thread, que segue com o WIN fora da
 * tela (as tarefas do WIN param). LIGA e DESLIGA carregam e soltam o DLL: so
 * no mundo. */
static int k_rec(int op, int a, void* buf, int max) {
  if (kt_in_thread() && op != 5 && op != 4 && op != 3 && op != 6) return -1;   /* REC_TEXTO, TELAS, VIVO, ESTADO */
  return rec_api(op, a, buf, max);
}
static int k_tray(int op, uint32_t id, const char* nome, const char* dica, int* ev) {
  return bandeja_api(kt_in_thread() ? kt_cur_pid() : mod_current_pid(), op, id, nome, dica, ev);
}
static int k_win_size(int* w, int* h) { return win_screen_size(w, h) ? 0 : -1; }
static int k_win_primary(int* w, int* h) { return win_primary_size(w, h) ? 0 : -1; }
static int k_gui_panel(const char* title, int x, int y, int w, int h) {
  return kt_in_thread() ? -1 : gui_panel_open(title, x, y, w, h);
}
static int k_gui_open_pct(const char* title, int wpct, int hpct) {
  return gui_open_pct(title, wpct, hpct);
}

/* ---------- TOP: programas, servicos e mapa da memoria ----------
 * Os blocos de imagem, exports e strings de um modulo tem dono 0; os dados
 * (malloc e pilha) de um .EXE tem o pid dele. Tamanhos para o programa em KB. */
#define KP_EXE 1
#define KP_DLL 2
#define KP_SYS 3
#define KP_SVC 4

struct k_proc {
  char name[32];
  uint32_t pid;
  uint32_t kind;
  uint32_t state;
  uint32_t base;
  uint32_t image_kb;
  uint32_t data_kb;
  uint32_t refs;
  uint32_t pad;
};

#define KM_LIVRE 0
#define KM_KERNEL 1
#define KM_EXE 2
#define KM_DLL 3
#define KM_DADOS 4
#define KM_BUFFERS 5
#define KM_RESERV 6
#define KM_DONO 7
#define KM_CATS 8
#define KM_CELLS_MAX 2048
#define KM_HDR 16u

static struct mod_info top_mod[MOD_MAX];
static int top_nmod;

static void top_load_mods(void) {
  int i;
  top_nmod = 0;
  for (i = 0; i < MOD_MAX; i++)
    if (mod_get(i, &top_mod[top_nmod])) top_nmod++;
}

/* Modulo dono do bloco (pelo endereco util), ou -1. */
static int top_block_mod(uint64_t addr) {
  uint32_t p = (uint32_t)(addr + KM_HDR);
  int i, k;
  if (addr + KM_HDR > 0xFFFFFFFFull) return -1;
  for (i = 0; i < top_nmod; i++)
    for (k = 0; k < 3; k++)
      if (top_mod[i].blk[k] == p) return i;
  return -1;
}

static int top_exe_of(uint32_t pid) {
  int i;
  for (i = 0; i < top_nmod; i++)
    if (!top_mod[i].is_dll && top_mod[i].pid == pid) return i;
  return -1;
}

static uint32_t to_kb(uint64_t b) {
  b = (b + 1023u) >> 10;
  return b > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)b;
}

struct ps_acc {
  uint64_t image[MOD_MAX];
  uint64_t data[MOD_MAX];
  uint64_t klow, buffers, high;
};

static void ps_walk(void* arg, int area, uint64_t addr, uint64_t size, int used, uint32_t owner) {
  struct ps_acc* a = (struct ps_acc*)arg;
  int m;
  if (!used) return;
  if (area == 0) { a->klow += size; return; }
  if (area == 2) { a->high += size; return; }
  if (KM_IS(owner)) { a->klow += size; return; } /* kmalloc que subiu: e do kernel */
  m = top_block_mod(addr);
  if (m >= 0) { a->image[m] += size; return; }
  m = owner ? top_exe_of(owner) : -1;
  if (m >= 0) a->data[m] += size;
  else a->buffers += size;
}

static void ps_name(struct k_proc* p, const char* s) {
  int i;
  for (i = 0; i < 31 && s[i]; i++) p->name[i] = s[i];
  for (; i < 32; i++) p->name[i] = 0;
}

/* Programas do Windows (tarefas do WIN sem modulo, pelo WINE.DLL) e a
 * memoria compartilhada do WINE: somados pelo dono do bloco. */
#define PS_EXTRA 512 /* tarefas do WIN + EXEs do Windows (o Claude abre ~30) */
static struct {
  int n;
  uint32_t pid[PS_EXTRA];
  uint64_t bytes[PS_EXTRA];
} ps_x;
static void ps_walk_owner(void* arg, int area, uint64_t addr, uint64_t size, int used, uint32_t owner) {
  int i;
  (void)arg;
  (void)area;
  (void)addr;
  if (!used || !owner) return;
  if (WINE_SHARED_IS(owner)) owner = WINE_SHARED_OWNER; /* todas as copias numa linha */
  for (i = 0; i < ps_x.n; i++)
    if (ps_x.pid[i] == owner) {
      ps_x.bytes[i] += size;
      return;
    }
}

static struct ps_acc ps_tmp;

/* Aba Kernel do TOP: heap do kernel e o kmalloc que subiu para a arena alta,
 * somados por chamador (struct k_kheap / k_kheap_row do so.h). */
static int k_kheap(struct km_info* info, struct km_row* rows, int max) {
  return km_report(info, rows, max);
}

/* Quem ocupa a arena baixa (MEMAVISO.EXE; struct k_arena* no so.h): um
 * programa por linha, o que ocupa mais primeiro. */
struct arena_info {
  uint32_t total_kb, livre_kb, aviso_kb, reserva_kb, kernel_kb, wine_kb, pad[2];
};
struct arena_row {
  char name[32];
  uint32_t pid, baixa_kb, alta_mb, blocos;
};
#define AR_MAX 256
static struct {
  int n, ult;
  uint32_t pid[AR_MAX], nb[AR_MAX];
  uint64_t lo[AR_MAX], hi[AR_MAX], klo, wlo;
} ar;
static char ar_nm[AR_MAX][32];

static void ar_add(uint32_t pid, const char* nome) {
  int i, k;
  if (!pid) return;
  for (i = 0; i < ar.n; i++)
    if (ar.pid[i] == pid) break;
  if (i == AR_MAX) return;
  if (i == ar.n) {
    ar.n++;
    ar.pid[i] = pid;
    ar.lo[i] = ar.hi[i] = 0;
    ar.nb[i] = 0;
    ar_nm[i][0] = 0;
  }
  if (!nome || !nome[0]) return;
  for (k = 0; k < 31 && nome[k]; k++) ar_nm[i][k] = nome[k];
  for (; k < 32; k++) ar_nm[i][k] = 0;
}

static void ar_walk(void* arg, int area, uint64_t addr, uint64_t size, int used, uint32_t owner) {
  int i;
  (void)arg;
  (void)addr;
  if (!used || area == 0) return;
  if (area == 1 && (!owner || KM_IS(owner))) { ar.klo += size; return; }
  if (area == 1 && WINE_SHARED_IS(owner)) { ar.wlo += size; return; }
  i = ar.ult;
  if (i >= ar.n || ar.pid[i] != owner) {
    for (i = 0; i < ar.n; i++)
      if (ar.pid[i] == owner) break;
    if (i == ar.n) return;
    ar.ult = i;
  }
  if (area == 1) {
    ar.lo[i] += size;
    ar.nb[i]++;
  } else {
    ar.hi[i] += size;
  }
}

static int k_arena(struct arena_info* info, struct arena_row* rows, int max) {
  static char nm[64][32];
  static uint32_t pids[64];
  int i, j, n, k = 0;
  ar.n = ar.ult = 0;
  ar.klo = ar.wlo = 0;
  top_load_mods();
  for (i = 0; i < top_nmod; i++)
    if (!top_mod[i].is_dll) ar_add(top_mod[i].pid, top_mod[i].name);
  n = win_task_list(nm, pids, 64);
  for (i = 0; i < n; i++) {
    for (j = 0; j < ar.n; j++)
      if (ar.pid[j] == pids[i]) break;
    if (j == ar.n) ar_add(pids[i], nm[i]);
  }
  n = wine_pid_list(pids, nm, 64); /* o nome do EXE do Windows vale mais */
  for (i = 0; i < n; i++) ar_add(pids[i], nm[i]);
  mm_walk(ar_walk, 0);
  if (info) {
    info->total_kb = um_total() >> 10;
    info->livre_kb = um_livre() >> 10;
    info->aviso_kb = win_mem_aviso_mb() << 10;
    info->reserva_kb = um_reservado() >> 10;
    info->kernel_kb = to_kb(ar.klo);
    info->wine_kb = to_kb(ar.wlo);
    info->pad[0] = info->pad[1] = 0;
  }
  if (!rows) return 0;
  while (k < max) {
    int best = -1;
    for (i = 0; i < ar.n; i++)
      if (ar.pid[i] && (best < 0 || ar.lo[i] > ar.lo[best])) best = i;
    if (best < 0) break;
    for (j = 0; j < 32; j++) rows[k].name[j] = ar_nm[best][j];
    rows[k].pid = ar.pid[best];
    rows[k].baixa_kb = to_kb(ar.lo[best]);
    rows[k].alta_mb = (uint32_t)(ar.hi[best] >> 20);
    rows[k].blocos = ar.nb[best];
    ar.pid[best] = 0;
    k++;
  }
  return k;
}

/* Programas, DLLs, partes do kernel e servicos. Devolve quantos gravou. */
static int k_ps(struct k_proc* out, int max) {
  int i, n = 0;
  uint32_t cur = mod_current_pid();
  struct k_proc* p;
  if (!out || max <= 0) return 0;
  top_load_mods();
  for (i = 0; i < (int)sizeof(ps_tmp); i++) ((uint8_t*)&ps_tmp)[i] = 0;
  mm_walk(ps_walk, &ps_tmp);
  for (i = 0; i < top_nmod && n < max; i++) {
    const struct mod_info* m = &top_mod[i];
    p = &out[n++];
    ps_name(p, m->name);
    p->kind = m->is_dll ? KP_DLL : KP_EXE;
    p->pid = m->is_dll ? 0 : m->pid;
    p->state = m->is_dll ? 'S' : (m->pid == cur ? 'R' : 'E');
    p->base = (uint32_t)m->base; /* k_proc: 32 bits (acima de 4 GB sai truncado no TOP) */
    p->image_kb = to_kb(ps_tmp.image[i]);
    p->data_kb = to_kb(ps_tmp.data[i]);
    p->refs = (uint32_t)m->refs;
    p->pad = 0;
  }
  { /* tarefas do WIN sem modulo proprio e todos os EXEs do Windows, cada um
     * com o proprio nome (fbserver.exe aberto por um BAT nao e tarefa do WIN
     * e antes so aparecia somado no WINE) */
    static char nm[PS_EXTRA][32];
    static uint32_t pids[PS_EXTRA];
    static char wnm[PS_EXTRA][32];
    static uint32_t wpids[PS_EXTRA];
    int t = win_task_list(nm, pids, PS_EXTRA - 1), j, k;
    int wt = wine_pid_list(wpids, wnm, PS_EXTRA - 1);
    ps_x.n = 0;
    for (j = 0; j < t; j++) {
      int dup = 0;
      for (k = 0; k < top_nmod; k++)
        if (!top_mod[k].is_dll && top_mod[k].pid == pids[j]) dup = 1;
      if (!dup) ps_x.pid[ps_x.n++] = pids[j];
    }
    for (j = 0; j < wt && ps_x.n < PS_EXTRA - 1; j++) {
      int dup = 0;
      for (k = 0; k < ps_x.n; k++)
        if (ps_x.pid[k] == wpids[j]) dup = 1;
      if (!dup) ps_x.pid[ps_x.n++] = wpids[j];
    }
    ps_x.pid[ps_x.n++] = WINE_SHARED_OWNER;
    for (j = 0; j < ps_x.n; j++) ps_x.bytes[j] = 0;
    mm_walk(ps_walk_owner, 0);
    for (j = 0; j < ps_x.n && n < max; j++) {
      uint32_t pid = ps_x.pid[j];
      if (pid == WINE_SHARED_OWNER && !ps_x.bytes[j]) continue;
      p = &out[n++];
      if (pid == WINE_SHARED_OWNER) {
        ps_name(p, "WINE (secoes)");
      } else {
        const char* nmj = "?";
        for (k = 0; k < t; k++)
          if (pids[k] == pid) nmj = nm[k];
        for (k = 0; k < wt; k++) /* EXE do Windows: o nome que o WINE rodou */
          if (wpids[k] == pid && wnm[k][0]) nmj = wnm[k];
        ps_name(p, nmj);
      }
      p->kind = pid == WINE_SHARED_OWNER ? KP_SYS : KP_EXE;
      p->pid = pid == WINE_SHARED_OWNER ? 0 : pid;
      p->state = pid == WINE_SHARED_OWNER ? 'S' : 'E';
      p->base = 0;
      p->image_kb = 0;
      p->data_kb = to_kb(ps_x.bytes[j]);
      p->refs = 0;
      p->pad = 0;
    }
  }
  if (n < max) {
    p = &out[n++];
    ps_name(p, "KERNEL");
    p->kind = KP_SYS;
    p->pid = 0;
    p->state = 'S';
    p->base = 0x01000000u;
    p->image_kb = to_kb(mm_kernel_end() - 0x01000000u);
    p->data_kb = to_kb(ps_tmp.klow);
    p->refs = 0;
    p->pad = 0;
  }
  if (n < max) {
    p = &out[n++];
    ps_name(p, "BUFFERS");
    p->kind = KP_SYS;
    p->pid = 0;
    p->state = 'S';
    p->base = um_start();
    p->image_kb = 0;
    p->data_kb = to_kb(ps_tmp.buffers);
    p->refs = 0;
    p->pad = 0;
  }
  if (hm_ready() && n < max) {
    p = &out[n++];
    ps_name(p, "MEM>4GB");
    p->kind = KP_SYS;
    p->pid = 0;
    p->state = 'S';
    p->base = 0;
    p->image_kb = 0;
    p->data_kb = to_kb(ps_tmp.high);
    p->refs = 0;
    p->pad = 0;
  }
  if (n < max) {
    p = &out[n++];
    ps_name(p, "REDE");
    p->kind = KP_SVC;
    p->pid = 0;
    p->state = net_ready() ? 'A' : 'P';
    p->base = 0;
    p->image_kb = p->data_kb = 0;
    p->refs = 0;
    p->pad = 0;
  }
  if (n < max) {
    p = &out[n++];
    ps_name(p, "HTTPD");
    p->kind = KP_SVC;
    p->pid = 0;
    p->state = httpd_port() ? 'A' : 'P';
    p->base = 0;
    p->image_kb = p->data_kb = 0;
    p->refs = (uint32_t)httpd_port();
    p->pad = 0;
  }
  return n;
}

/* Mapa: cada celula soma os bytes de cada categoria; a coluna KM_CATS guarda
 * quanto dela o E820 diz que e RAM. */
static uint64_t map_acc[KM_CELLS_MAX][KM_CATS + 1];
static uint64_t map_cell;
static int map_n;
static uint32_t map_pid;

static void map_add(uint64_t a, uint64_t len, int cat) {
  uint64_t e = a + len;
  uint64_t c;
  if (len == 0 || e < a) return;
  for (c = a / map_cell; c < (uint64_t)map_n && a < e; c++) {
    uint64_t ce = (c + 1) * map_cell;
    uint64_t k = (e < ce ? e : ce) - a;
    map_acc[c][cat] += k;
    a += k;
  }
}

static void map_walk(void* arg, int area, uint64_t addr, uint64_t size, int used, uint32_t owner) {
  int cat, m = -1;
  (void)arg;
  if (area == 0) cat = KM_KERNEL;
  else if (!used) cat = KM_LIVRE;
  else if (area == 2) cat = KM_BUFFERS;
  else if ((m = top_block_mod(addr)) >= 0) cat = top_mod[m].is_dll ? KM_DLL : KM_EXE;
  else cat = owner && top_exe_of(owner) >= 0 ? KM_DADOS : KM_BUFFERS;
  map_add(addr, size, cat);
  if (map_pid && used && area == 1 &&
      ((m >= 0 && !top_mod[m].is_dll && top_mod[m].pid == map_pid) || (m < 0 && owner == map_pid)))
    map_add(addr, size, KM_DONO);
}

/* kb[celula * KM_CATS + categoria]. *cell_kb = 0 escolhe a menor potencia de
 * 2 MB que cobre toda a RAM em 'cells'. pid != 0 tambem conta, em KM_DONO, o
 * que esse programa ocupa. Devolve quantas celulas usou. */
static int k_vram(struct k_vram* v) { return win_vram_info(v); }

/* Placa 3D para os programas (etapa G1, docs/GPU.md; GPU3D_* no video/gpu.h). */
int gpu_3d(int op, void* arg, uint32_t pid);   /* video/gpu.c */
static int k_gpu(int op, void* arg) { return gpu_3d(op, arg, exp_owner()); }

/* CPUs (SMP): quantas o kernel acordou e o estado de cada uma (TOP, aba CPU). */
static int k_cpu_count(void) { return smp_cpu_count(); }
static int k_cpu_stat(int i, struct k_cpu_stat* out) { return smp_cpu_stat(i, out); }
/* Temperatura (CPU, SSD), carga e memoria com historico: TOP, aba Temp. */
static int k_hwstat(struct k_hwstat* out) { return thermal_stat(out); }

static int k_memmap(uint32_t* kb, int cells, uint32_t* cell_kb, uint32_t pid) {
  const struct BootInfo* bi = bootinfo_get();
  const struct BootMemEntry* map = bootinfo_mem_map(bi);
  uint64_t span = 0;
  uint32_t i;
  int c, k;
  if (!kb || !cell_kb || cells <= 0) return 0;
  if (cells > KM_CELLS_MAX) cells = KM_CELLS_MAX;
  if (map && bi->mem_count) {
    for (i = 0; i < bi->mem_count; i++)
      if (map[i].type == BOOTINFO_MEM_USABLE && map[i].base + map[i].length > span)
        span = map[i].base + map[i].length;
  }
  if (span == 0) span = um_end();
  if (span == 0) return 0;
  if (*cell_kb) {
    map_cell = (uint64_t)*cell_kb << 10;
  } else {
    map_cell = 0x100000u;
    while ((span + map_cell - 1) / map_cell > (uint64_t)cells) map_cell <<= 1;
  }
  map_n = (int)((span + map_cell - 1) / map_cell);
  if (map_n > cells) map_n = cells;
  for (c = 0; c < map_n; c++)
    for (k = 0; k <= KM_CATS; k++) map_acc[c][k] = 0;
  if (map && bi->mem_count) {
    for (i = 0; i < bi->mem_count; i++)
      if (map[i].type == BOOTINFO_MEM_USABLE) map_add(map[i].base, map[i].length, KM_CATS);
  } else {
    map_add(0, span, KM_CATS);
  }
  top_load_mods();
  map_pid = pid;
  mm_walk(map_walk, 0);
  for (c = 0; c < map_n; c++) {
    uint64_t* a = map_acc[c];
    uint64_t size = map_cell, known = 0, ram = a[KM_CATS];
    if ((uint64_t)(c + 1) * map_cell > span) size = span - (uint64_t)c * map_cell;
    if (ram > size) ram = size;
    for (k = 0; k < KM_RESERV; k++) known += a[k];
    /* RAM fora das arenas: kernel, area baixa e o que o boot usa. */
    if (ram > known) a[KM_KERNEL] += ram - known;
    a[KM_RESERV] = size - ram;
    for (k = 0; k < KM_CATS; k++) kb[c * KM_CATS + k] = to_kb(a[k]);
  }
  *cell_kb = (uint32_t)(map_cell >> 10);
  return map_n;
}

/* ---------- threads (kthread.c) ----------
 * k_thread_create: fn(arg) numa thread nova, em qualquer CPU de cpu_mask
 * (0 = todas). stack_size 0 = 256 KB. A thread herda a base do FS (TLS) de
 * quem cria; k_thread_tls troca. Devolve tid > 0 ou erro < 0. */
static int k_thread_create(int (*fn)(void*), void* arg, unsigned stack_size, unsigned cpu_mask) {
  return kt_thread_create(fn, arg, stack_size, kt_mask_u32(cpu_mask));
}
static int k_thread_join(int tid, int* code) { return kt_thread_join(tid, code); }
static int k_thread_detach(int tid) { return kt_thread_detach(tid); }
static void k_thread_exit(int code) { kt_thread_exit(code); }
static int k_thread_self(void) { return kt_thread_self(); }
static int k_thread_cpu(void) { return kt_cpu_index(); }
static int k_thread_affinity(int tid, unsigned mask) { return kt_thread_affinity(tid, kt_mask_u32(mask)); }
/* yield e futex_wait: a thread solta o BKL logo em seguida, entao o thunk
 * nao o pega (EXP_NOLOCK); so o mundo precisa dele. */
static void k_thread_yield(void) {
  if (kt_in_thread()) {
    kt_yield_in_thread();
    return;
  }
  kt_bkl_enter();
  kt_thread_yield();
  kt_bkl_leave();
}
static int k_thread_tls(unsigned long long fs) { return kt_thread_tls(fs); }
/* Gerente de processos (TASKMGR.EXE): afinidade e prioridade por pid,
 * preferencia e reserva por CPU, listas. Ver kt_sched_ctl no kthread.c. */
static int k_sched_ctl(int op, unsigned a, unsigned b, void* out, int max) {
  return kt_sched_ctl(op, a, b, out, max);
}
/* GUARDIAN: o mesmo texto de threads/BKL/mundo do HANG.LOG, na hora em que
 * ele ve "WIN PARADO" (sem BKL: o mundo parado pode estar com ele). */
int kt_hang_text(char* out, int max);
static int k_hang_text(char* out, int max) {
  if (!out || max <= 0) return -1;
  return kt_hang_text(out, max);
}
void kt_if_check(const char* onde, uint64_t marca);
static int k_futex_wait(volatile int* addr, int val, int timeout_ms) {
  int r;
  if (kt_in_thread()) {
    kt_if_check("entrada de k_futex_wait, anterior", (uint64_t)(uintptr_t)__builtin_return_address(0));
    r = kt_futex_wait(addr, val, timeout_ms);
    kt_if_check("saida de k_futex_wait", (uint64_t)(uintptr_t)__builtin_return_address(0));
    return r;
  }
  kt_bkl_enter();
  r = kt_futex_wait(addr, val, timeout_ms);
  kt_bkl_leave();
  return r;
}
static int k_futex_wake(volatile int* addr, int n) {
  int r;
  kt_if_check("entrada de k_futex_wake, anterior", (uint64_t)(uintptr_t)__builtin_return_address(0));
  r = kt_futex_wake(addr, n);
  kt_if_check("saida de k_futex_wake", (uint64_t)(uintptr_t)__builtin_return_address(0));
  return r;
}

/* Excecoes do programa vao para entry (sinais da libc; ver isr.c). 0 desliga. */
static int k_fault_entry(void* entry) { return isr_fault_set((uint64_t)(uintptr_t)entry); }

/* ---------- TROCA.EXE: kernel e DLLs do sistema sem reiniciar (troca.c) ----------
 * So do mundo (o TROCA roda no shell ou num Command): a troca segura o BKL
 * e para as outras CPUs. Programas procuram com k_dl_sym(0, "k_troca_info", 0)
 * para dizer "reinicie uma vez" num kernel sem a troca. */
static int k_troca_info(struct k_troca_info* out) { return troca_info(out); }
static void* k_troca_alloc(unsigned n) { return kt_in_thread() ? 0 : troca_alloc(n); }
static void k_troca_free(void* p) { troca_free(p); }
static int k_troca_apply(struct k_troca_req* r) { return kt_in_thread() ? TROCA_EINVAL : troca_apply(r); }
static int k_troca_estado(char* out, int max) { return troca_estado(out, max); }
static int k_troca_dll(const char* nome, char* msg, int max) {
  return kt_in_thread() ? TROCA_EINVAL : troca_dll(nome, msg, max);
}

/* Webcam USB (kernel/xhci.c, secao "webcam"). Ver so.h. */
static int k_cam_modes(uint32_t* out, int max) { return xhci_cam_modes(out, max); }
static int k_cam_open(int kind, int w, int h, int* maxlen) { return xhci_cam_open(kind, w, h, maxlen); }
/* EXP_NOLOCK so para threads (o driver copia sem a trava dele). No mundo (um
 * programa do WIN, como o GESTURE) pega o BKL, como o k_ms: a espera do
 * quadro vai para world_wait -> gui_coop_wait, que troca de tarefa do WIN
 * (mod_cpu_save/mod_cpu_load) e roda o laco do WIN. Sem o BKL, o cur_pid e o
 * um_owner eram os de uma thread do Claude que estava com ele: a tarefa do
 * GESTURE guardou o pid do bash do Claude, o "kill gesture" encerrou o
 * Claude e soltou a pilha do GESTURE vivo (26/11, lista de livres corrompida
 * e trava). */
static int k_cam_frame(void* buf, int max, int* seq, int timeout_ms) {
  int r;
  if (kt_in_thread()) return xhci_cam_frame(buf, max, seq, timeout_ms);
  kt_bkl_enter();
  r = xhci_cam_frame(buf, max, seq, timeout_ms);
  kt_bkl_leave();
  return r;
}
static int k_cam_close(void) { return xhci_cam_close(); }
/* Mais de uma webcam: n de 1 a k_cam_count() (0 = a primeira) vale a partir
 * do proximo k_cam_open; -1 nao ha essa, -2 alguma esta transmitindo. */
static int k_cam_select(int n) { return xhci_cam_select(n); }
/* Quantas webcams ha; *sel (opcional) = a escolhida (0 = a primeira). */
static int k_cam_count(int* sel) {
  int s = 0, n = xhci_cam_count(&s);
  if (sel) *sel = s;
  return n;
}

/* Som do PC (loopback do kernel/audio.c): o k_audio_capture_read espera
 * amostras, entao sai como o k_mic_read - sem o BKL nas threads e com ele
 * no mundo. */
static int k_audio_capture_read(void* buf, int bytes, int timeout_ms) {
  int r;
  if (kt_in_thread()) return audio_capture_read(buf, bytes, timeout_ms);
  kt_bkl_enter();
  r = audio_capture_read(buf, bytes, timeout_ms);
  kt_bkl_leave();
  return r;
}

/* Microfone (kernel/mic.c). k_mic_read espera amostras: como o k_cam_frame,
 * sem o BKL nas threads e com ele no mundo. */
static int k_mic_read(void* buf, int bytes, int timeout_ms) {
  int r;
  if (kt_in_thread()) return mic_read(buf, bytes, timeout_ms);
  kt_bkl_enter();
  r = mic_read(buf, bytes, timeout_ms);
  kt_bkl_leave();
  return r;
}

struct kexp {
  const char* name;
  void* fn;
  int nolock;   /* 1 = nao passa pelo BKL (so mexe no escalonador) */
};

#define EXP(n) { #n, (void*)n, 0 }
#define EXP_NOLOCK(n) { #n, (void*)n, 1 }

static const struct kexp table[] = {
  EXP(k_putc),
  EXP(k_write),
  EXP(k_dbg),
  EXP(k_puts),
  EXP(k_getc),
  EXP(k_trygetc),
  EXP(k_readline),
  EXP(k_clear),
  EXP(k_yield),
  EXP(k_fsize),
  EXP(k_fload),
  EXP(k_fread),
  EXP(k_fsave),
  EXP(k_fwrite_at),
  EXP(k_flist),
  EXP(k_dirlist),
  EXP(k_pwd),
  EXP(k_chdir),
  EXP(k_dir),
  EXP(k_dir_long),
  EXP(k_dir_entry),
  EXP(k_getenv),
  EXP(k_setenv),
  EXP(k_fdelete),
  EXP(k_frename),
  EXP(k_mkdir),
  EXP(k_rmdir),
  EXP(k_dfree),
  EXP(k_drive_mask),
  EXP(k_vput),
  EXP(k_cursor),
  EXP(k_font_get),
  EXP(k_font_set),
  EXP(k_font_reset),
  EXP(k_blink),
  EXP(k_drive),
  EXP(k_set_drive),
  EXP(k_exe_drive),
  EXP(k_malloc),
  EXP(k_malloc_aligned),
  EXP(k_mem_low),
  EXP(k_hmalloc),
  EXP(k_hfree),
  EXP(k_hmalloc_shared),
  EXP(k_hmalloc_at),
  EXP(k_hfree_shared),
  EXP(k_hminfo),
  EXP(k_nvme_raw_read),
  EXP(k_nvme_raw_sectors),
  EXP(k_nvme_disk_count),
  EXP(k_nvme_disk_read),
  EXP(k_nvme_disk_info),
  EXP(k_nvme_part_open),
  EXP(k_nvme_part_read),
  EXP(k_nvme_part_write),
  EXP(k_nvme_part_flush),
  EXP(k_nvme_part_close),
  EXP(k_kbd_raw),
  EXP(k_svc_set),
  EXP(k_svc_get),
  EXP(k_vt_bg),
  EXP(k_net_tap_open),
  EXP(k_net_tap_close),
  EXP(k_net_tap_recv),
  EXP(k_net_tap_send),
  EXP(k_net_addr),
  EXP_NOLOCK(k_win_teb),
  EXP_NOLOCK(k_getpid),
  EXP(k_win_lowmem),
  EXP(k_win_himem),
  EXP(k_vm_reserve),
  EXP(k_vm_commit),
  EXP(k_vm_decommit),
  EXP(k_vm_release),
  EXP(k_vm_protect),
  EXP(k_vm_query),
  EXP(k_vm_owns),
  EXP(k_vm_alias),
  EXP(k_fault_entry),
  EXP(k_free),
  EXP(k_realloc),
  EXP(k_msize),
  EXP(k_meminfo),
  EXP(k_ps),
  EXP(k_kheap),
  EXP(k_arena),
  EXP(k_kill),
  EXP(k_memmap),
  EXP(k_vram),
  EXP(k_gpu),
  EXP(k_cpu_count),
  EXP(k_cpu_stat),
  EXP(k_hwstat),
  EXP(k_exit),
  EXP(k_exec),
  EXP(k_shell),
  EXP(k_shell_capture),
  EXP(k_last_error),
  EXP(k_dll_load),
  EXP(k_dll_sym),
  EXP(k_dll_free),
  EXP(k_dl_open),
  EXP(k_dl_sym),
  EXP(k_dl_info),
  EXP(k_dl_iter),
  EXP(k_dl_init_next),
  EXP(k_dl_fini_next),
  EXP(k_dl_addr),
  EXP(k_rdtsc),
  EXP_NOLOCK(k_ms),
  EXP_NOLOCK(k_date),   /* relogio de parede, sem BKL (18/12/2026) */
  EXP_NOLOCK(k_time),
  EXP(k_random),
  EXP(k_net_ready),
  EXP(k_dns),
  EXP(k_tcp_connect),
  EXP(k_tcp_send),
  EXP(k_tcp_recv),
  EXP(k_net_pending),
  EXP(k_tcp_close),
  EXP(k_sock_connect),
  EXP(k_sock_poll),
  EXP(k_sock_err),
  EXP(k_sock_send),
  EXP(k_sock_recv),
  EXP(k_sock_close),
  EXP(k_sock_info),
  EXP(k_net_pump),
  EXP(k_gui_open),
  EXP(k_gui_close),
  EXP(k_gui_title),
  EXP(k_gui_size),
  EXP(k_gui_font),
  EXP(k_gui_fill),
  EXP(k_gui_text),
  EXP(k_gui_present),
  EXP(k_gui_event),
  EXP(k_gui_raw),
  EXP(k_gui_hover),
  EXP(k_gui_dnd),
  EXP(k_gui_cursor),
  EXP(k_gui_warp),
  EXP(k_gui_clip),
  EXP(k_gui_pixels),
  EXP(k_gui_quality),
  EXP(k_win_bg),
  EXP(k_win_wallpaper),
  EXP(k_win_key),
  EXP(k_win_launch),
  EXP(k_win_launch_arg),
  EXP(k_malloc_shared),
  EXP(k_free_shared),
  EXP(k_clip_set),
  EXP(k_clip_get),
  EXP(k_clip_img),
  EXP(k_clip_seq),
  EXP(k_clip_area),
  EXP(k_ui_menu_pos),
  EXP(k_ui_glass),
  EXP(k_ui_ia),
  EXP(k_ui_theme),
  EXP(k_gui_dock),
  EXP(k_gui_open_pct),
  EXP(k_gui_win_id),
  EXP(k_gui_foco),
  EXP(k_gui_win_open),
  EXP(k_gui_win_close),
  EXP(k_gui_win_open_ex),
  EXP(k_gui_win_estilo),
  EXP(k_gui_win_size),
  EXP(k_gui_win_pixels),
  EXP(k_gui_win_present),
  EXP(k_gui_win_title),
  EXP(k_gui_win_clip),
  EXP(k_gui_win_event),
  EXP(k_win_primary),
  EXP(k_thread_create),
  EXP(k_thread_join),
  EXP(k_thread_detach),
  EXP_NOLOCK(k_thread_exit),
  EXP_NOLOCK(k_thread_self),
  EXP_NOLOCK(k_thread_cpu),
  EXP(k_thread_affinity),
  EXP_NOLOCK(k_thread_yield),
  EXP_NOLOCK(k_thread_tls),
  EXP_NOLOCK(k_futex_wait),
  EXP_NOLOCK(k_hang_text),
  EXP_NOLOCK(k_futex_wake),
  EXP(k_open_file),
  EXP(k_pendrive),
  EXP(k_textsize),
  EXP(k_win_list),
  EXP(k_win_thumb),
  EXP(k_win_shot),
  EXP(k_win_seta),
  EXP(k_win_activate),
  EXP(k_alttab),
  EXP(k_win_size),
  EXP(k_gui_panel),
  EXP(k_exec_capture),
  EXP_NOLOCK(k_capture_slots),
  EXP(k_alttab_wait),
  EXP(k_troca_info),
  EXP(k_troca_alloc),
  EXP(k_troca_free),
  EXP(k_troca_apply),
  EXP(k_troca_estado),
  EXP(k_troca_dll),
  /* som (kernel/audio.c, docs/AUDIO.md) */
  EXP(k_audio_open),
  EXP(k_audio_write),
  EXP(k_audio_close),
  EXP(k_audio_pending),
  EXP(k_audio_volume),
  EXP(k_audio_beep),
  EXP(k_audio_info),
  /* som do PC (loopback do audio.c): o que a placa toca, para o RECVID */
  EXP(k_audio_capture_open),
  EXP_NOLOCK(k_audio_capture_read),
  EXP(k_audio_capture_rate),
  EXP(k_audio_capture_avail),
  EXP(k_audio_capture_close),
  EXP(k_audio_capture_perdidos),
  /* microfone (kernel/mic.c, docs/MIC.md) */
  EXP(k_mic_open),
  EXP_NOLOCK(k_mic_read),
  EXP(k_mic_avail),
  EXP(k_mic_close),
  EXP(k_mic_info),
  EXP(k_mic_volume),
  EXP(k_mic_state),
  /* console com cor ANSI? (git status colorido) */
  EXP(k_con_color),
  /* linha no log do Ctrl+F12 (build 518) */
  EXP(k_syslog),
  /* tecla Win (WINMENU.EXE) e janela transparente */
  EXP(k_winmenu),
  EXP(k_winlauncher),
  EXP(k_win_open_doc),
  EXP(k_gui_transp),
  /* ampliar/restaurar a janela do programa (build 76) */
  EXP(k_gui_max),
  EXP(k_gui_full),
  EXP(k_gui_win_gpu),
  EXP(k_gui_win_gpu_present),
  EXP(k_gui_win_gpu_furos),
  EXP(k_tray),
  EXP(k_gui_menu),
  /* gravacao de tela: indicador REC e capturas do REC.DLL (kernel/rec.h) */
  EXP(k_rec),
  /* webcam USB (build 79) */
  EXP(k_cam_modes),
  EXP(k_cam_open),
  EXP_NOLOCK(k_cam_frame),
  EXP(k_cam_close),
  EXP(k_cam_select),
  EXP(k_cam_count),
  EXP(k_sched_ctl),
  /* minimizar/restaurar a janela do programa (build 465) */
  EXP(k_gui_min),
  /* Shift/Ctrl/Alt apertados (Ctrl+clique no Explorer) */
  EXP_NOLOCK(k_kbd_mods),
  /* guarda do ECAM (smp.c): 1 liga, 0 desliga, -1 consulta (PCIAER.EXE) */
  EXP(k_ecam_guard),
};

#define NEXP (sizeof(table) / sizeof(table[0]))

/* Um thunk por export: mov r11, alvo (49 BB imm64) + jmp bkl_thunk_common
 * (E9 rel32). Programas e .so recebem o thunk no lugar da funcao.
 *
 * Tamanho fixo e achado pelo alvo, nao pela posicao na tabela: depois de uma
 * troca a quente (troca.c) a tabela pode ter exports novos ou em outra ordem,
 * e os thunks ja entregues a programas abertos continuam como estao (o alvo
 * antigo tem um jmp para a funcao nova). Um thunk vale para fn se o alvo dele
 * e fn ou chega a fn por esses jmps. Nunca se reescreve um thunk em uso: outra
 * CPU pode estar executando o mov. */
extern void bkl_thunk_common(void);
#define THUNKS_MAX 1024
typedef char thunks_cabem[NEXP <= THUNKS_MAX ? 1 : -1];
static uint8_t thunks[THUNKS_MAX][16] __attribute__((aligned(16)));

static int thunk_vale(const uint8_t* p, uint64_t fn) {
  uint64_t a = 0;
  int k;
  if (p[0] != 0x49 || p[1] != 0xBB) return 0;
  for (k = 0; k < 8; k++) a |= (uint64_t)p[2 + k] << (k * 8);
  for (k = 0; k < 8; k++) {
    if (a == fn) return 1;
    if (!troca_texto(a) || *(const uint8_t*)(uintptr_t)a != 0xE9) return 0;
    a = a + 5 + (uint64_t)(int64_t)*(const int32_t*)(uintptr_t)(a + 1);
  }
  return 0;
}

static void thunk_make(uint8_t* p, uint64_t fn) {
  int64_t rel = (int64_t)(uintptr_t)bkl_thunk_common - (int64_t)(uintptr_t)(p + 15);
  int k;
  for (k = 0; k < 8; k++) p[2 + k] = (uint8_t)(fn >> (k * 8));
  p[10] = 0xE9;
  for (k = 0; k < 4; k++) p[11 + k] = (uint8_t)((uint64_t)rel >> (k * 8));
  p[15] = 0xCC;
  p[1] = 0xBB;
  p[0] = 0x49;                          /* por ultimo: so agora o slot conta como pronto */
}

static void* thunk_for(unsigned i) {
  uint64_t fn = (uint64_t)(uintptr_t)table[i].fn;
  unsigned k;
  if (i < THUNKS_MAX && thunk_vale(thunks[i], fn)) return thunks[i];
  for (k = 0; k < THUNKS_MAX; k++)
    if (thunk_vale(thunks[k], fn)) return thunks[k];
  if (i < THUNKS_MAX && thunks[i][0] == 0) {
    thunk_make(thunks[i], fn);
    return thunks[i];
  }
  for (k = 0; k < THUNKS_MAX; k++)
    if (thunks[k][0] == 0) {
      thunk_make(thunks[k], fn);
      return thunks[k];
    }
  serial_puts("[kexp] sem lugar para thunks (THUNKS_MAX)\n");
  return 0;
}

int rtc_date(void) { return k_date(); }
int rtc_time(void) { return k_time(); }

/* Acertar o RTC (comandos DATE e TIME, shell/cmd_date.c). Respeita o formato
 * que o RTC ja usa (BCD ou binario, 12 ou 24 h, registrador 0x0B) e liga o
 * bit SET enquanto grava, para o relogio nao virar no meio. */
static void cmos_out(int reg, int v) {
  shell_outb(0x70, (uint8_t)reg);
  shell_outb(0x71, (uint8_t)v);
}
static int bcd_out(int v, int binary) { return binary ? v : (v / 10) * 16 + v % 10; }

static int rtc_write(const int* regs, const int* vals, int n) {
  uint64_t fl;
  int b, binary, i, guard = 0;
  cmos_take(&fl);   /* interrupcoes desligadas, como antes */
  while ((cmos_in(0x0A) & 0x80) && guard++ < 100000) {}
  b = cmos_in(0x0B);
  binary = b & 0x04;
  cmos_out(0x0B, b | 0x80);
  for (i = 0; i < n; i++) {
    int v = vals[i];
    if (regs[i] == 0x04 && !(b & 0x02)) {   /* hora em 12 h */
      int pm = v >= 12;
      v %= 12;
      if (v == 0) v = 12;
      cmos_out(0x04, bcd_out(v, binary) | (pm ? 0x80 : 0));
      continue;
    }
    cmos_out(regs[i], bcd_out(v, binary));
  }
  cmos_out(0x0B, b & ~0x80);
  wall_reset();
  cmos_give(fl);
  return 0;
}

/* 0 ok; -1 fora da faixa. Dia da semana: 1 = domingo. */
int rtc_set_date(int y, int m, int d) {
  static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  int regs[5] = {0x09, 0x08, 0x07, 0x06, 0x32};
  int vals[5], n = 4, yy, cent;
  if (y < 1900 || y > 2199 || m < 1 || m > 12 || d < 1 || d > 31) return -1;
  yy = m < 3 ? y - 1 : y;
  vals[0] = y % 100;
  vals[1] = m;
  vals[2] = d;
  vals[3] = (yy + yy / 4 - yy / 100 + yy / 400 + t[m - 1] + d) % 7 + 1;
  /* O seculo (0x32) so e gravado se o RTC ja guarda um seculo valido nele:
   * em algumas placas esse registrador e de outra coisa. */
  {
    uint64_t fl;
    cmos_take(&fl);
    cent = cmos_in(0x32);
    if (!(cmos_in(0x0B) & 0x04)) cent = bcd_byte(cent);
    cmos_give(fl);
  }
  if (cent >= 19 && cent <= 22) {
    vals[4] = y / 100;
    n = 5;
  } else if (y / 100 != 20) {
    return -1;
  }
  return rtc_write(regs, vals, n);
}

int rtc_set_time(int h, int m, int s) {
  int regs[3] = {0x04, 0x02, 0x00};
  int vals[3];
  if (h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 59) return -1;
  vals[0] = h;
  vals[1] = m;
  vals[2] = s;
  return rtc_write(regs, vals, 3);
}

void* kexport_find(const char* name) {
  unsigned i;
  for (i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
    const char* a = table[i].name;
    const char* b = name;
    while (*a && *a == *b) {
      a++;
      b++;
    }
    if (*a == *b) {
      if (table[i].nolock) return table[i].fn;
      return thunk_for(i);
    }
  }
  return 0;
}

/* Dona de cada janela a mais (k_gui_win_open), ver visual.c. No fim do
 * arquivo para nao mudar o lugar das outras variaveis (TROCA KERNEL). */
int* gui_owner;

/* Quadro mostrado de cada janela canvas (gui_front em visual.c): o WIN
 * copia este, e nao o buffer em que o programa ainda esta pintando. No fim
 * do arquivo pelo mesmo motivo do gui_owner. */
struct gui_front;
struct gui_front* gui_front;
