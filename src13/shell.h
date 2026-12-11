/* shell.h - API do shell para módulos de comando (cmd_*.c) */
#pragma once
#include <stdint.h>
#include <stddef.h>

typedef int (*cmd_fn)(int argc, char** argv);

struct cmd_entry {
  const char* name;
  cmd_fn fn;
};

#define CMD_MAX 80  /* comandos internos; o register_builtin avisa na serial se faltar lugar */
extern struct cmd_entry commands[CMD_MAX];
extern int cmd_count;
int register_builtin(const char* name, cmd_fn fn);
/* Todos os comandos internos (boot e depois de um TROCA); nome repetido so
 * troca a funcao. */
void shell_register_all(void);

void puts_k(const char* s);
int serial_log_save(void);   /* COM1 deste boot -> D:\LOG\SERIAL.LOG */
void putc(char c);
/* Enquanto fn nao e nulo, putc e clear_screen mandam o texto para fn.
 * clear_screen manda '\\f'. */
void shell_set_out(void (*fn)(char c));
/* Tab de quem desenha a propria linha: completa buf[0..*len) no lugar (sem eco);
 * com varios candidatos a lista sai por putc. 1 = buf mudou. */
int shell_complete(char* buf, int* len, int max);
void (*shell_get_out(void))(char c);
/* Enquanto fn nao e nulo, o .EXE achado por shell_exec_line vai para fn.
 * fn devolve 0 quando nao quer o programa, e ai roda o mod_exec de sempre. */
void shell_set_exec(int (*fn)(const char* path, int argc, char** argv));
/* "PROG > arquivo" com o exec acima ligado (Command do WIN): name fica aqui
 * enquanto a linha roda. Quem abre o .EXE como tarefa (cmd_spawn) guarda a
 * saida dela e grava o arquivo quando ela acaba, e marca taken: o shell entao
 * nao grava nada. Antes o .EXE rodava dentro do laco do WIN, que parava ate
 * ele sair (02/12/26: RECVID /B e GUARDIAN travaram o desktop). */
struct shell_redir_req {
  const char* name;
  int append, discard, taken;
};
extern struct shell_redir_req shell_redir_task;
/* Comando interno de tela cheia (EDIT): enquanto fn nao e nulo, vai para fn,
 * que o roda como tarefa na janela do Command. 0 = roda aqui como sempre. */
void shell_set_screen_exec(int (*fn)(int (*cmd)(int, char**), int argc, char** argv));
int (*shell_get_screen_exec(void))(int (*cmd)(int, char**), int argc, char** argv);
/* Enquanto fn nao e nulo, e chamada antes de ler o teclado: quem guarda a saida
 * para mostrar em rajada mostra agora (o Command do WIN). */
void shell_set_flush(void (*fn)(void));
/* Executa uma linha como o prompt do boot. line e modificada.
 * Devolve o codigo do comando (0 = ok). Erro de carga de .EXE e negativo. */
int shell_exec_line(char* line);
/* Igual, sem gravar a linha no historico. Usado por BAT.EXE. */
int shell_exec_quiet(char* line);
void vga_put_at(int r, int c, unsigned char ch);
void clear_screen(void);

/* Cores ANSI (ESC [ ... m) no console: kernel.c (tela de texto) e visual.c
 * (janela do Command). Zerado = sem cor. sgr_feed devolve 1 se o caractere
 * era da sequencia (nao vai para a tela). */
#define SGR_PARS 8
struct sgr {
  int st;
  int par[SGR_PARS];
  int np;
  int fg, bg;   /* cor VGA + 1; 0 = padrao */
  int bright;
};
int sgr_feed(struct sgr* s, unsigned char ch);
unsigned char sgr_attr(const struct sgr* s, unsigned char def);
int sgr_colored(const struct sgr* s);

static inline int name_eq(const char* a, const char* b) {
  int i = 0;
  if (!a || !b) return 0;
  while (a[i] && b[i]) {
    unsigned char ca = (unsigned char)a[i];
    unsigned char cb = (unsigned char)b[i];
    if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
    if (ca != cb) return 0;
    i++;
  }
  return a[i] == '\0' && b[i] == '\0';
}
void update_cursor(void);
/* Cursor do hardware em (r, c), mesmo de uma tela ao fundo (vt.c). */
void con_cursor_at(int r, int c);
/* O prompt do DOS; nao volta. */
void shell_loop(void);
void goto_xy(int r, int c);
void clear_line_from_cursor(void);
void pause(void);
int shell_get_char(void);
int shell_try_char(void);   /* 0 se nao ha tecla */
/* Le o teclado sem bloquear e, se veio Ctrl+C, encerra o programa DOS
 * em execucao (nao retorna). Fora de programa ou no WIN nao faz nada. */
void con_break_poll(void);
/* 1 se o comando do prompt que esta rodando levou Ctrl+C (le o teclado).
 * Depois disso o putc descarta a saida ate o comando voltar. */
int shell_break(void);

#define KEY_UP    0x100
#define KEY_DOWN  0x101
#define KEY_LEFT  0x102
#define KEY_RIGHT 0x103
#define KEY_PGUP  0x104
#define KEY_PGDN  0x105
#define KEY_HOME  0x106
#define KEY_END   0x107
#define KEY_DEL   0x108
#define KEY_INS   0x109
/* F1..F12 = KEY_F(1)..KEY_F(12), como no curses */
#define KEY_F(n)  (0x140 + (n))
/* a janela do Command mudou de tamanho (so para quem chamou k_textsize) */
#define KEY_RESIZE 0x1F0

int strcmp(const char* a, const char* b);
uint32_t str_to_uint32(const char* str, uint32_t base);
void uint32_to_string(uint32_t n, char* str, int max_len);
void int32_to_string(int32_t n, char* str, int max_len);

struct mem_file {
  char name[32];
  char* content;
  int size;
  int capacity;
};
extern struct mem_file mem_files[16];
extern int mem_file_count;
struct mem_file* find_mem_file(const char* name);
int write_to_mem_file(const char* filename, const char* content);
int write_mem_bytes(const char* filename, const char* content, int size);

struct file_entry {
  const char* name;
  const char* content;
  uint32_t size;
};
extern const struct file_entry* find_file(const char* name);
extern const struct file_entry files[];
extern const int file_count;

struct executable_entry {
  const char* name;
  const uint8_t* data;
  uint32_t size;
  uint32_t entry_point;
};
extern const struct executable_entry* find_executable(const char* name);
extern const struct executable_entry executables[];
extern const int executable_count;

#define HIST_LEN 1024 /* comando do historico (com o NUL) */
extern char history[32][HIST_LEN];
extern int history_count;

unsigned char shell_inb(unsigned short port);
void shell_outb(unsigned short port, unsigned char data);

#define FDISK_LIST_OUT_BUF  0x00080200u
#define FDISK_DRIVE_STR_BUF 0x00080600u

void fdisk_log(const char* s);

/* Comandos (definidos em cmd_*.c) */
int cmd_help(int argc, char** argv);
int cmd_echo(int argc, char** argv);
int cmd_ls(int argc, char** argv);
int cmd_clear(int argc, char** argv);
int cmd_cls(int argc, char** argv);
int cmd_history(int argc, char** argv);
int cmd_type(int argc, char** argv);
int cmd_pause(int argc, char** argv);
int cmd_load(int argc, char** argv);
int cmd_edit(int argc, char** argv);
int cmd_asm(int argc, char** argv);
int asm_build(const char* path);
int cmd_run(int argc, char** argv);
int cmd_mount(int argc, char** argv);
int cmd_dir(int argc, char** argv);
int cmd_cd(int argc, char** argv);
int cmd_md(int argc, char** argv);
int cmd_rd(int argc, char** argv);
int cmd_del(int argc, char** argv);
int cmd_cat(int argc, char** argv);
int cmd_more(int argc, char** argv);
int cmd_find(int argc, char** argv);
int cmd_grep(int argc, char** argv);
int cmd_tail(int argc, char** argv);
int cmd_keyb(int argc, char** argv);
/* Le KEYB.CFG (br/us) de D:\ ou U:\. Chamado no boot. */
void keyb_load_cfg(void);

/* Pipe "a | b": a saida de a fica guardada e b le com shell_pipe_getc
 * (-1 no fim). Fora de um pipe, shell_pipe_active() e 0. */
int shell_pipe_active(void);
int shell_pipe_getc(void);

/* Texto de arquivo na tela (cmd_more.c): UTF-8 vira CP850; more pagina.
 * text_put devolve 1 se o usuario saiu do more. */
void text_begin(int more);
int text_put(const char* s, int n);
void text_end(void);
int text_file(const char* path, int more);
int cmd_fdisk(int argc, char** argv);
int cmd_format(int argc, char** argv);
int cmd_copy(int argc, char** argv);
int cmd_mv(int argc, char** argv);
int cmd_disks(int argc, char** argv);
int cmd_free(int argc, char** argv);
int cmd_smp(int argc, char** argv);
int cmd_kill(int argc, char** argv);
int cmd_killall(int argc, char** argv);
/* LIMPA (shell/cmd_limpa.c): reinicio leve. limpa_pending: 0 nada, 1 pedido,
 * 2 o WIN ja encerrou as tarefas. kernel_boot_programs (kernel.c): o fim do
 * boot (AUTOEXEC.BAT e HTTPD.EXE), no boot e de novo no LIMPA. */
int cmd_limpa(int argc, char** argv);
int cmd_date(int argc, char** argv);    /* shell/cmd_date.c: DATE e TIME */
int cmd_time(int argc, char** argv);
int limpa_pending(void);
void limpa_win_closing(void);
void limpa_boot_entry(void);
void limpa_env_snapshot(void);
void kernel_boot_programs(int again);
int kernel_boot_again(void);   /* 1 enquanto o LIMPA roda o AUTOEXEC.BAT de novo */
int cmd_df(int argc, char** argv);
int cmd_dstat(int argc, char** argv);
int cmd_rit(int argc, char** argv);      /* video/visual.c */
int cmd_visual(int argc, char** argv);
int cmd_mouse(int argc, char** argv);
int cmd_usb(int argc, char** argv);
int cmd_webcam(int argc, char** argv);
int cmd_mic(int argc, char** argv);      /* shell/cmd_mic.c: microfone (SET MIC=1) */
int cmd_audio(int argc, char** argv);    /* shell/cmd_audio.c: som (SET AUDIO=1) */
int cmd_win(int argc, char** argv);
int cmd_ping(int argc, char** argv);
int cmd_net(int argc, char** argv);
int cmd_api(int argc, char** argv);
int cmd_dlls(int argc, char** argv);
/* shell/cmd_ctrl.c: comandar o SODOS por linha de comando (Claude, API, BAT) */
int cmd_command(int argc, char** argv);
int cmd_prtsc(int argc, char** argv);
int cmd_tecla(int argc, char** argv);
int cmd_janelas(int argc, char** argv);
int cmd_box(int argc, char** argv);      /* a BOX do WIN como espaco de trabalho */
int cmd_area(int argc, char** argv);     /* areas de trabalho virtuais do WIN */
int mouse_ctrl(int argc, char** argv);   /* MOUSE com argumentos */
/* COMMAND e TECLA levam a linha crua, antes do shell separar | > <.
 * 1 = a linha era de um deles (codigo em *rc). */
int shell_ctrl_raw(const char* line, int* rc);
/* Nome de documento (TXT, PNG...) que existe: abre no programa do "Abrir
 * com", no visor do WIN ou no Explorer. -1 nao e (segue como antes), 0 abriu,
 * 1 erro ja mostrado (cmd_ctrl.c). */
int shell_open_doc(const char* name);
int cmd_shutdown(int argc, char** argv);
