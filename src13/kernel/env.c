/*
 * env.c - Variaveis de ambiente do SODOS (SET NOME=valor), como no DOS:
 * uma tabela so, do sistema todo. O AUTOEXEC.BAT, o prompt (SET) e os
 * programas (k_getenv/k_setenv, BAT.EXE) usam a mesma.
 *
 * Nomes sem diferenca de caixa (guardados em maiusculas). SET NOME= apaga.
 * env_gen() muda a cada SET: quem depende de uma variavel (fsdrv.c com
 * FAT32DLL) compara a geracao em vez de reler a tabela toda hora.
 */
#include <stdint.h>
#include "env.h"
#include "mm.h"
#include "shell.h"
#include "linkext.h"
#include "wine.h"
#include "vt.h"
#include "audio.h"
#include "mic.h"

void gui_woke_env_changed(void);   /* video/visual.c */

/* A tabela cresce em blocos de ENV_N entradas: o primeiro fica no BSS (o
 * AUTOEXEC.BAT roda antes de qualquer outro), os seguintes saem do fim da
 * arena alta (umalloc_top, dono 0) quando os anteriores enchem. Um bloco
 * nunca sai do lugar nem e liberado: o ponteiro que env_get devolve continua
 * valendo, como na tabela fixa de antes. Limite: ENV_SPACE_MAX bytes de
 * blocos ao todo. */
#define ENV_N 1024
#define ENV_SPACE_MAX (512u << 20)

struct env_ent {
  char name[ENV_NAME_MAX];
  char val[ENV_VAL_MAX];
};
#define ENV_CHUNK_BYTES ((uint32_t)sizeof(struct env_ent) * ENV_N)
#define ENV_CHUNKS_MAX (ENV_SPACE_MAX / ENV_CHUNK_BYTES)

static struct env_ent env_first[ENV_N];
static struct env_ent* env_chunk[ENV_CHUNKS_MAX] = {env_first};
static volatile uint32_t env_nchunks = 1;
static uint32_t gen = 1;

/* PATHSODOS ja vem com o padrao (pasta do sistema no pendrive); o
 * AUTOEXEC.BAT pode trocar com SET PATHSODOS=... */
static void env_boot(void) {
  static int done;
  const char* n = "PATHSODOS";
  const char* v = ENV_SODOS_DEFAULT;
  int k;
  if (done) return;
  done = 1;
  for (k = 0; n[k]; k++) env_first[0].name[k] = n[k];
  for (k = 0; v[k]; k++) env_first[0].val[k] = v[k];
}

static struct env_ent* ent(uint32_t i) { return &env_chunk[i / ENV_N][i % ENV_N]; }
static uint32_t env_total(void) { return env_nchunks * ENV_N; }

static char up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

static int name_is(const char* a, const char* b) {
  while (*a && *b && up(*a) == up(*b)) {
    a++;
    b++;
  }
  return *a == 0 && *b == 0;
}

static int find(const char* name) {
  uint32_t i, n;
  env_boot();
  n = env_total();
  for (i = 0; i < n; i++)
    if (ent(i)->name[0] && name_is(ent(i)->name, name)) return (int)i;
  return -1;
}

/* Mais um bloco de ENV_N entradas. -1 se chegou a ENV_SPACE_MAX ou falta RAM. */
static int env_grow(void) {
  struct env_ent* c;
  uint32_t k;
  if (env_nchunks >= ENV_CHUNKS_MAX) return -1;
  c = (struct env_ent*)umalloc_top(ENV_CHUNK_BYTES);
  if (!c) return -1;
  for (k = 0; k < ENV_CHUNK_BYTES; k++) ((char*)c)[k] = 0;
  env_chunk[env_nchunks] = c;
  __asm__ volatile("" ::: "memory"); /* o bloco existe antes de contar */
  env_nchunks++;
  return 0;
}

const char* env_get(const char* name) {
  int i;
  if (!name || !name[0]) return 0;
  i = find(name);
  return (i >= 0 && ent((uint32_t)i)->val[0]) ? ent((uint32_t)i)->val : 0;
}

static int env_set_raw(const char* name, const char* val) {
  int i, k;
  if (!name || !name[0]) return -1;
  for (k = 0; name[k]; k++)
    if (name[k] == '=' || name[k] == ' ' || k >= ENV_NAME_MAX - 1) return -1;
  i = find(name);
  if (!val || !val[0]) {
    if (i >= 0) {
      ent((uint32_t)i)->name[0] = 0;
      ent((uint32_t)i)->val[0] = 0;
      gen++;
    }
    return 0;
  }
  if (i < 0) {
    struct env_ent* e;
    uint32_t j, n = env_total();
    for (j = 0; j < n && ent(j)->name[0]; j++) {
    }
    if (j >= n) {
      if (env_grow() != 0) return -2;
      j = n;
    }
    i = (int)j;
    e = ent(j);
    /* valor antes do nome: quem le sem trava nunca ve o nome sem valor */
    for (k = 0; val[k] && k < ENV_VAL_MAX - 1; k++) e->val[k] = val[k];
    e->val[k] = 0;
    __asm__ volatile("" ::: "memory");
    for (k = 0; name[k]; k++) e->name[k] = up(name[k]);
    e->name[k] = 0;
    gen++;
    return 0;
  }
  for (k = 0; val[k] && k < ENV_VAL_MAX - 1; k++) ent((uint32_t)i)->val[k] = val[k];
  ent((uint32_t)i)->val[k] = 0;
  gen++;
  return 0;
}

/* LINKEXT liga/desliga o LINKEXT.DLL na hora (sem SET LINKEXT nada roda);
 * DISKSYNC abre o servico DISKSYNC.EXE (vt.c). */
int env_set(const char* name, const char* val) {
  uint32_t g = gen;
  int rc = env_set_raw(name, val);
  if (gen != g && (name_is(name, "LINKEXT") || name_is(name, "PATHSODOS")))
    linkext_env_changed();
  /* WINE=0 tira o WINE.DLL da memoria (wine.c); WINE=1 so carrega no
   * primeiro EXE do Windows. */
  if (gen != g && name_is(name, "WINE")) wine_env_changed();
  /* AUDIO=0 (ou sem a variavel): driver nulo, nada carregado; AUDIO=1 carrega
   * o AUDIO.DLL e acha a placa (audio.c). */
  if (gen != g && (name_is(name, "AUDIO") || name_is(name, "PATHSODOS"))) audio_env_changed();
  /* MIC=n escolhe o microfone; MIC=0 para quem grava (mic.c) */
  if (gen != g && name_is(name, "MIC")) mic_env_changed();
  /* AUDIODESK=0 desliga o loopback ("som do PC", audio.c) e solta quem grava */
  if (gen != g && name_is(name, "AUDIODESK")) audio_env_changed();
  /* WINWOKE=0: o WIN volta ao round-robin sem a vez das acordadas (visual.c) */
  if (gen != g && name_is(name, "WINWOKE")) gui_woke_env_changed();
  if (gen != g && name_is(name, "DISKSYNC")) vt_service_check();
  if (gen != g && name_is(name, "WSL")) vt_wsl_check();
  if (gen != g && name_is(name, "SYSTEMLOG")) syslog_service_check();
  if (gen != g && name_is(name, "HIMEM")) {
    /* % da RAM total que programas de 64 bits podem pegar acima de 4 GB. */
    uint32_t pct = 0;
    int k;
    for (k = 0; val && val[k] >= '0' && val[k] <= '9' && k < 3; k++) pct = pct * 10u + (uint32_t)(val[k] - '0');
    if (val && val[0] >= '0' && val[0] <= '9') hm_set_user_pct(pct);
  }
  return rc;
}

uint32_t env_gen(void) { return gen; }

void env_sodos_path(const char* rel, char* out, int max) {
  const char* d = env_get("PATHSODOS");
  int i = 0;
  if (max <= 0) return;
  if (!d) d = ENV_SODOS_DEFAULT;
  while (*d && i < max - 1) out[i++] = *d++;
  if (i > 0 && out[i - 1] != '\\' && out[i - 1] != ':' && i < max - 1) out[i++] = '\\';
  while (rel && (*rel == '\\' || *rel == '/')) rel++;
  while (rel && *rel && i < max - 1) out[i++] = *rel++;
  out[i] = 0;
}

int env_path_at(int index, char* out, int max) {
  const char* p = env_get("PATH");
  int n = 0, i;
  if (!p || max <= 0) return 0;
  for (;;) {
    while (*p == ';' || *p == ' ') p++;
    if (!*p) return 0;
    i = 0;
    while (*p && *p != ';') {
      if (i < max - 1) out[i++] = *p;
      p++;
    }
    while (i > 0 && out[i - 1] == ' ') i--;
    out[i] = 0;
    if (i > 0 && n++ == index) return 1;
  }
}

int env_at(int index, const char** name, const char** val) {
  uint32_t i, n;
  int m = 0;
  env_boot();
  n = env_total();
  for (i = 0; i < n; i++) {
    struct env_ent* e = ent(i);
    if (!e->name[0]) continue;
    if (m++ == index) {
      if (name) *name = e->name;
      if (val) *val = e->val;
      return 1;
    }
  }
  return 0;
}

static char* trim(char* s) {
  int n = 0;
  while (*s == ' ' || *s == '\t') s++;
  while (s[n]) n++;
  while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) s[--n] = 0;
  return s;
}

/* SET, SET NOME=valor, SET NOME= (apaga), SET PREFIXO (lista as que comecam). */
int cmd_set(int argc, char** argv) {
  char line[ENV_NAME_MAX + ENV_VAL_MAX + 8];
  int i, k = 0;
  char* s;
  char* eq;
  const char* n;
  const char* v;
  for (i = 1; i < argc; i++) {
    const char* a = argv[i];
    if (i > 1 && k < (int)sizeof(line) - 1) line[k++] = ' ';
    while (*a && k < (int)sizeof(line) - 1) line[k++] = *a++;
  }
  line[k] = 0;
  s = trim(line);
  eq = s;
  while (*eq && *eq != '=') eq++;
  if (!*eq) {
    int len = 0;
    while (s[len]) len++;
    for (i = 0; env_at(i, &n, &v); i++) {
      int j;
      for (j = 0; j < len && up(n[j]) == up(s[j]); j++) {
      }
      if (j < len) continue;
      puts_k(n);
      putc('=');
      puts_k(v);
      putc('\n');
    }
    return 0;
  }
  *eq = 0;
  s = trim(s);
  k = env_set(s, trim(eq + 1));
  if (k == -2) puts_k("set: sem espaco para mais variaveis (limite 512 MB)\n");
  else if (k != 0) puts_k("set: use SET NOME=valor\n");
  return k ? 1 : 0;
}
