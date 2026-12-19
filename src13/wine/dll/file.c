/*
 * file.c - Arquivos e pastas do Windows sobre a API do SODOS.
 *
 * O SODOS le por trecho (k_fread) mas grava o arquivo inteiro (k_fsave).
 * Entao: handle so de leitura le direto do disco; handle com escrita mantem
 * o conteudo em memoria e grava no FlushFileBuffers/CloseHandle.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

#define H_STDIN ((HANDLE)(uintptr_t)0x10)
#define H_STDOUT ((HANDLE)(uintptr_t)0x14)
#define H_STDERR ((HANDLE)(uintptr_t)0x18)

#define ATTR_DIR 0x10u
#define ATTR_ARCHIVE 0x20u
#define ATTR_NORMAL 0x80u
#define INVALID_ATTRS 0xFFFFFFFFu

uint64_t wfiletime_now(void);

/* ---------- caminhos ---------- */
/* SET WINEAPPDISK=Zoom;Outro (padrao "Zoom"): pastas de ROAMING/LOCAL do
 * WINEAPPDATA (Z:, ramdisk) que ficam no disco, em /d/WINE/USERS/SODOS/APPDATA.
 * 05/12/26: o Zoom instala em %APPDATA%\Zoom (~500 MB); no Z: ele sumia a
 * cada boot e enchia o perfil do Claude (WINEAPPSAVE parava de salvar). */
static int ci_prefix(const char* s, const char* p, int n) {
  int i;
  for (i = 0; i < n; i++) {
    char a = s[i], b = p[i];
    if (a >= 'a' && a <= 'z') a = (char)(a - 32);
    if (b >= 'a' && b <= 'z') b = (char)(b - 32);
    if (a == '/') a = '\\';
    if (b == '/') b = '\\';
    if (a != b) return 0;
  }
  return 1;
}
static void appdata_disk(char* out, int max) {
  char ad[96], list[128], t[600];
  const char* rest;
  const char* f;
  int n, fl, k;
  if ((out[0] | 32) != 'z') return; /* rapido: so o ramdisk */
  n = k_getenv("WINEAPPDATA", ad, (int)sizeof(ad));
  if (n <= 0 || n >= (int)sizeof(ad)) return;
  ad[n] = 0;
  while (n > 0 && ad[n - 1] == '\\') ad[--n] = 0;
  if (!ci_prefix(out, ad, n) || out[n] != '\\') return;
  rest = out + n + 1;
  if (ci_prefix(rest, "ROAMING\\\\", 8)) f = rest + 8;
  else if (ci_prefix(rest, "LOCAL\\\\", 6)) f = rest + 6;
  else return;
  for (fl = 0; f[fl] && f[fl] != '\\'; fl++) {
  }
  k = k_getenv("WINEAPPDISK", list, (int)sizeof(list));
  if (k <= 0 || k >= (int)sizeof(list)) strcpy(list, "Zoom");
  else list[k] = 0;
  {
    const char* l = list;
    int hit = 0;
    while (*l && !hit) {
      int ln = 0;
      while (l[ln] && l[ln] != ';') ln++;
      if (ln == fl && ci_prefix(f, l, fl)) hit = 1;
      l += ln + (l[ln] == ';');
    }
    if (!hit) return;
  }
  if ((int)(strlen(rest) + 32) >= max || strlen(rest) + 32 >= sizeof(t)) return;
  strcpy(t, "D:\\WINE\\USERS\\SODOS\\APPDATA\\");
  strcat(t, rest);
  strcpy(out, t);
}

static int wstat(const char* path, uint32_t* size);
char* wpath(const char* in, char* out, int max) {
  int i = 0, o = 0, raw;
  if (!in) in = "";
  /* \\?\C:\x  e  \??\C:\x */
  if ((in[0] == '\\' && in[1] == '\\' && in[2] == '?' && in[3] == '\\') ||
      (in[0] == '\\' && in[1] == '?' && in[2] == '?' && in[3] == '\\'))
    i = 4;
  raw = i == 4;
  for (; in[i] && o < max - 1; i++) {
    char c = in[i] == '/' ? '\\' : in[i];
    /* barras repetidas (menos no comeco) */
    if (c == '\\' && o > 0 && out[o - 1] == '\\') continue;
    out[o++] = c;
  }
  out[o] = 0;
  if (!raw) {
    /* Como o Win32 (fora de \\?\): sem pontos e espacos no fim de cada nome
     * ("_." e "_"). O COMERCIAL testa a escrita numa pasta criando "_." e o
     * FAT recusava o nome com o ponto. "." e ".." ficam. */
    int r, w = 0, start = 0;
    for (r = 0; r <= o; r++) {
      if (out[r] == '\\' || out[r] == 0) {
        int e = w, k, dots = 1;
        for (k = start; k < w; k++)
          if (out[k] != '.') dots = 0;
        if (!dots)
          while (e > start && (out[e - 1] == '.' || out[e - 1] == ' ')) e--;
        w = e;
        out[w++] = out[r];
        start = w;
      } else {
        out[w++] = out[r];
      }
    }
    o = w - 1;
  }
  /* "/d/PASTA" (aqui ja "\d\PASTA") e a unidade D:, como no Git Bash: o Claude
   * Code escreve os caminhos assim para o bash dele, que no SODOS e um
   * programa do Windows (busybox-w32). So com a letra de uma unidade montada,
   * ou c (a do sistema, abaixo). */
  if (!raw && out[0] == '\\' && (out[1] | 32) >= 'a' && (out[1] | 32) <= 'z' && (out[2] == '\\' || !out[2]) &&
      ((out[1] | 32) == 'c' || (k_drive_mask() & (1u << ((out[1] | 32) - 'a')))) && o + 2 < max) {
    out[0] = (char)(out[1] & ~32);
    out[1] = ':';
    if (!out[2]) {
      out[2] = '\\';
      out[3] = 0;
      o = 3;
    }
  }
  /* O mesmo com a unidade atual na frente: o cd do busybox-w32 monta
   * "C:/d/WINE" a partir de "/d/WINE" antes de chamar o Windows. So quando a
   * unidade nao tem mesmo uma pasta com esse nome de uma letra. */
  if (!raw && o >= 4 && out[1] == ':' && out[2] == '\\' && (out[3] | 32) >= 'a' && (out[3] | 32) <= 'z' &&
      (out[4] == '\\' || !out[4]) && ((out[3] | 32) == 'c' || (k_drive_mask() & (1u << ((out[3] | 32) - 'a'))))) {
    char one[8];
    one[0] = (out[0] | 32) == 'c' && !(k_drive_mask() & 4u) ? 'D' : out[0];
    one[1] = ':';
    one[2] = '\\';
    one[3] = out[3];
    one[4] = 0;
    if (wstat(one, 0) != 2) {
      out[0] = (char)(out[3] & ~32);
      if (out[4]) {
        memmove(out + 2, out + 4, (size_t)(o - 4) + 1);
        o -= 2;
      } else {
        out[3] = 0;
        o = 3;
      }
    }
  }
  /* "D:\PASTA\" -> "D:\PASTA" (a raiz fica) */
  while (o > 3 && out[o - 1] == '\\') o--;
  out[o] = 0;
  /* C: sem unidade C: no SODOS: e a unidade do sistema, vira D:. O Lucrativo
   * guarda o banco como "localhost:c:\Lucrativo\dados\..." e o servidor do
   * Firebird abre esse caminho. */
  if (o >= 2 && (out[0] | 32) == 'c' && out[1] == ':') {
    int real = (k_drive_mask() & 4u) != 0;
    /* Com uma unidade C: montada (neste PC, um disco de exemplos de poucos
     * KB onde nao se cria pasta): so o que ja existe nela fica nela (a raiz e
     * o primeiro nome do caminho). O resto e "a unidade do sistema" e vai para
     * D:, como sem unidade C:. O instalador do Point Blank (NSIS, a pasta Zepetto em C:
     * pelo /D=) falhava no CreateDirectory e o ZLauncher parava em
     * "Could not find a part of the path" (18/12/2026). */
    if (real && o > 3 && out[2] == '\\') {
      char top[64];
      int k = 0;
      while (k < 60 && 3 + k < o && out[3 + k] != '\\') k++;
      if (k < 60) {
        memcpy(top, out, (size_t)(3 + k));
        top[0] = 'C';
        top[3 + k] = 0;
        if (!wstat(top, 0)) real = 0;
      }
    }
    if (!real) out[0] = 'D';
  }
  appdata_disk(out, max);
  return out;
}

char* wpath16(const wchar16* in, char* out, int max) {
  char tmp[400];
  int n = in ? wutf16_to_8(in, -1, tmp, (int)sizeof(tmp) - 1) : 0;
  tmp[n] = 0;
  return wpath(tmp, out, max);
}

/* Caminho de arquivo completo: o relativo vale pela pasta atual DO PROCESSO
 * (wp()->cwd), nao pela do SODOS, que e uma so para o sistema inteiro e muda
 * quando outro programa (ou um "cd" no prompt) troca de pasta. O menu do
 * Lucrativo abre "..\Comum\Imagens\menu.bmp" a cada clique e dava "Cannot
 * open file ... Erro do Windows 2" depois de um cd em outro Command
 * (06/12/2026). "." e ".." sao resolvidos aqui. */
static int wf_device(const char* p) {
  return wstreq(p, "NUL") || wstreq(p, "CON") || wstreq(p, "CONIN$") || wstreq(p, "CONOUT$") || wstreq(p, "PRN") ||
         wstreq(p, "AUX");
}
static void wf_collapse(char* p) {
  /* p = "X:\a\..\b": anda pelos nomes depois de "X:\" */
  int r = 3, w = 3;
  if (!p[0] || p[1] != ':' || p[2] != '\\') return;
  while (p[r]) {
    int s = r, n;
    while (p[r] && p[r] != '\\') r++;
    n = r - s;
    if (n == 1 && p[s] == '.') {
      /* fica onde esta */
    } else if (n == 2 && p[s] == '.' && p[s + 1] == '.') {
      if (w > 3) {
        w--;                                   /* a barra do fim */
        while (w > 3 && p[w - 1] != '\\') w--; /* o nome anterior */
      }
    } else if (n > 0) {
      memmove(p + w, p + s, (size_t)n);
      w += n;
      p[w++] = '\\';
    }
    if (p[r] == '\\') r++;
  }
  if (w > 3) w--; /* sem a barra do fim (a raiz fica "X:\") */
  p[w] = 0;
}
static char* wfpath(const char* in, char* out, int max) {
  char t[400], a[640];
  struct wproc* pr;
  const char* cwd;
  wpath(in, t, (int)sizeof(t));
  pr = wp();
  cwd = pr ? pr->cwd : "";
  if (!t[0] || t[1] == ':' || (t[0] == '\\' && t[1] == '\\') || wf_device(t) || !cwd[0] || cwd[1] != ':') {
    strncpy(out, t, (size_t)max - 1);
    out[max - 1] = 0;
    return out;
  }
  if (t[0] == '\\') { /* "\pasta": a unidade da pasta atual */
    a[0] = cwd[0];
    a[1] = ':';
    a[2] = 0;
  } else {
    size_t n;
    strncpy(a, cwd, 200);
    a[200] = 0;
    n = strlen(a);
    if (n && a[n - 1] != '\\') strcat(a, "\\");
  }
  strncat(a, t, sizeof(a) - strlen(a) - 1);
  wf_collapse(a);
  return wpath(a, out, max);
}
static char* wfpath16(const wchar16* in, char* out, int max) {
  char tmp[400];
  int n = in ? wutf16_to_8(in, -1, tmp, (int)sizeof(tmp) - 1) : 0;
  tmp[n] = 0;
  return wfpath(tmp, out, max);
}

/* ---------- temporarios grandes em RAM ----------
 * O SODOS grava o arquivo inteiro de uma vez (k_fsave) e o disco e lento:
 * um download de 300 MB levaria minutos para ir a pasta TEMP so para ser
 * lido de volta pelo mesmo programa. Arquivos de RAM_MIN bytes ou mais em
 * D:\WINE\TEMP ficam em memoria ao fechar; abrir, mover, apagar e consultar
 * funcionam igual, e eles somem quando o processo termina (sao temporarios).
 * Movidos para fora de TEMP, vao para o disco. */
#define RAM_MIN (4u << 20)
const char* wine_dir(const char* rel);

static int path_eq(const char* a, const char* b) { return wstreq(a, b); }
static int is_temp_path(const char* path) {
  static const char pre[] = "D:\\WINE\\TEMP\\";
  int i;
  for (i = 0; pre[i]; i++) {
    char a = path[i], b = pre[i];
    if (a >= 'a' && a <= 'z') a = (char)(a - 32);
    if (a != b) return 0;
  }
  return 1;
}
/* A lista e do DLL, nao do processo: o instalador baixa o pacote e passa o
 * caminho para um processo filho (ele mesmo, "elevado"), que precisa abrir o
 * mesmo arquivo. A memoria e do processo que gravou e vale enquanto ele vive
 * (o pai espera o filho); wfile_proc_exit tira as entradas dele da lista. */
static struct ramfile* ram_list;
static volatile int ram_lock_word;
static void ram_lock(void) {
  wglock(&ram_lock_word);
}
static void ram_unlock(void) { wgunlock(&ram_lock_word); }

static struct ramfile* ram_find(const char* path) {
  struct ramfile* r;
  for (r = ram_list; r; r = r->next)
    if (!r->dead && path_eq(r->path, path)) return r;
  return 0;
}
static void ram_drop(struct ramfile* r) {
  struct ramfile** pp;
  if (r->users > 0) {
    r->dead = 1;   /* some quando o ultimo handle fechar */
    return;
  }
  for (pp = &ram_list; *pp; pp = &(*pp)->next)
    if (*pp == r) {
      *pp = r->next;
      break;
    }
  /* so o dono pode devolver a memoria (e de outro pid) */
  if (r->owner == wp()) {
    if (r->data) wheap_free(r->data);
    k_free(r->path);
    k_free(r);
  } else {
    r->dead = 1;
    r->next = ram_list;   /* fica na lista, morta, ate o dono sair */
    ram_list = r;
  }
}

void wfile_proc_exit(void) {
  struct wproc* p = wp();
  struct ramfile** pp;
  ram_lock();
  for (pp = &ram_list; *pp;) {
    if ((*pp)->owner == p) *pp = (*pp)->next;   /* a memoria vai com o pid */
    else pp = &(*pp)->next;
  }
  ram_unlock();
}

/* Conteudo inteiro de um arquivo para leitura. Em RAM: o proprio bloco
 * (*tofree = 0); em disco: uma copia (k_free(*tofree) depois). */
const uint8_t* wfile_map(const char* path, uint64_t* size, void** tofree) {
  struct ramfile* r;
  int n;
  uint8_t* buf;
  *tofree = 0;
  ram_lock();
  r = ram_find(path);
  if (r) {
    *size = r->size;
    ram_unlock();
    return r->data;
  }
  ram_unlock();
  n = k_fsize(path);
  if (n < 0) return 0;
  buf = (uint8_t*)k_malloc((unsigned)n + 1u);
  if (!buf) return 0;
  if (n && k_fread(path, 0, (char*)buf, n) != n) {
    k_free(buf);
    return 0;
  }
  *size = (uint64_t)n;
  *tofree = buf;
  return buf;
}

/* 0 = nao existe, 1 = arquivo, 2 = pasta. */
static int wstat(const char* path, uint32_t* size) {
  struct k_dirent d;
  struct ramfile* r;
  int n;
  ram_lock();
  r = ram_find(path);
  if (r) {
    if (size) *size = r->size;
    ram_unlock();
    return 1;
  }
  ram_unlock();
  n = k_fsize(path);
  if (size) *size = 0;
  if (n >= 0) {
    if (size) *size = (uint32_t)n;
    return 1;
  }
  if (!path[0]) return 0;
  if (k_dir(path, &d, 1) >= 0) return 2;
  return 0;
}

/* ---------- data de modificacao das travas (".lock") ----------
 * Todos os tempos de arquivo aqui sao "agora" (o kernel nao tem stat com
 * data). Para as travas isso nao serve: o Claude Code (proper-lockfile) pega
 * a trava com mkdir("x.lock") e, se ela ja existe, olha a data: com mais de
 * 10 s e de um processo que morreu e pode ser removida. Com "agora" uma trava
 * esquecida (queda de energia, killall) nunca vencia e todo claude.exe ficava
 * esperando para sempre. Entao, so para nomes terminados em ".lock": a data
 * gravada pelo FAT (listando a pasta-mae) ou a que o dono renovou com
 * SetFileTime (tabela na memoria, de todos os processos). */
#define LOCKT_N 32
static struct lockt {
  char path[300];
  uint64_t ft;
} lockt[LOCKT_N];
static volatile int lockt_busy;
static unsigned lockt_next;

static int is_lock_path(const char* p) {
  size_t n = p ? strlen(p) : 0;
  return n > 5 && p[n - 5] == '.' && (p[n - 4] | 32) == 'l' && (p[n - 3] | 32) == 'o' && (p[n - 2] | 32) == 'c' &&
         (p[n - 1] | 32) == 'k';
}
static int path_ieq(const char* a, const char* b) {
  for (; *a && *b; a++, b++) {
    int x = *a, y = *b;
    if (x >= 'a' && x <= 'z') x -= 32;
    if (y >= 'a' && y <= 'z') y -= 32;
    if (x != y) return 0;
  }
  return *a == *b;
}
static void lockt_lock(void) {
  wglock(&lockt_busy);
}
static void lockt_set(const char* path, uint64_t ft) {
  int i, at = -1;
  if (!is_lock_path(path) || strlen(path) >= sizeof(lockt[0].path)) return;
  if (ft && wine_debug >= 2) wlog("trava renovada: ", path);
  lockt_lock();
  for (i = 0; i < LOCKT_N; i++)
    if (lockt[i].path[0] && path_ieq(lockt[i].path, path)) at = i;
  if (!ft) {
    if (at >= 0) lockt[at].path[0] = 0;
  } else {
    if (at < 0) at = (int)(lockt_next++ % LOCKT_N);
    strcpy(lockt[at].path, path);
    lockt[at].ft = ft;
  }
  wgunlock(&lockt_busy);
}
static uint64_t fat_to_filetime(unsigned date, unsigned time) {
  int y = 1980 + (int)(date >> 9), m = (int)(date >> 5 & 15), d = (int)(date & 31);
  int64_t era, yoe, doy, doe, days;
  if (m < 1 || m > 12 || d < 1) return 0;
  y -= m <= 2;
  era = (y >= 0 ? y : y - 399) / 400;
  yoe = y - era * 400;
  doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  days = era * 146097 + doe - 719468;
  /* a data do FAT e a do relogio do PC: hora local do SET FUSO (k32.c) */
  return ((uint64_t)days * 86400u + (time >> 11) * 3600u + (time >> 5 & 63) * 60u + (time & 31) * 2u + 11644473600ull -
          (uint64_t)((int64_t)wtz_offset_min() * 60)) *
         10000000ull;
}
/* Os outros arquivos: a data tem de ficar PARADA enquanto ninguem grava. Com
 * "agora" a cada consulta o Claude Code achava que o .claude.json tinha mudado
 * e relia o arquivo inteiro do disco sem parar (cada getConfig = stat + leitura;
 * no notebook um claude.exe ficou minutos so nisso, com o BKL). Sem stat com
 * data no kernel: a data e a da ultima gravacao feita por um programa do
 * Windows neste boot (tabela por hash do caminho, de todos os processos), ou
 * a hora em que o WINE foi usado pela primeira vez. */
#define MTAB_N 2048
static struct mtab {
  uint32_t hash;
  uint64_t ft;
} mtab[MTAB_N];
static uint64_t mtab_epoch;

static uint32_t path_hash(const char* p) {
  uint32_t h = 2166136261u;
  for (; *p; p++) {
    unsigned c = (unsigned char)*p;
    if (c >= 'a' && c <= 'z') c -= 32;
    if (c == '/') c = 92;
    h = (h ^ c) * 16777619u;
  }
  return h ? h : 1;
}
static void mtab_touch(const char* path) {
  uint32_t h = path_hash(path);
  struct mtab* m = &mtab[h % MTAB_N];
  m->ft = wfiletime_now();
  m->hash = h;
}
static int wsave(const char* path, const char* data, int n) {
  int r = k_fsave(path, data, n);
  if (r >= 0) mtab_touch(path);
  return r;
}

/* O EXE que um programa do Windows vai abrir (CreateProcess) e um temporario
 * em RAM: vai para o disco antes. O WIN e o carregador do filho leem do disco;
 * o Inno Setup extrai o firebird.exe (6,5 MB) para {tmp} e ele ficava so na
 * memoria do WINE ("nao e programa", depois Erro do Windows 2). 1 = gravou. */
int wfile_materialize(const char* path) {
  struct ramfile* r;
  int rc = 0;
  ram_lock();
  r = ram_find(path);
  if (r && r->data && r->size < 0x7FF00000u) {
    rc = wsave(path, (const char*)r->data, (int)r->size) >= 0;
    if (rc) {
      wlogx("temporario em RAM gravado no disco para rodar, bytes ", r->size);
      ram_drop(r);
    }
  }
  ram_unlock();
  return rc;
}
static int wrename(const char* from, const char* to) {
  int r = k_frename(from, to);
  if (r == 0) mtab_touch(to);
  return r;
}

/* Tempo de modificacao de path para as APIs de stat. */
static uint64_t wpath_time(const char* path) {
  uint64_t now = wfiletime_now(), ft = 0;
  char dir[300];
  const char* leaf;
  char* slash;
  struct k_direntl* ents;
  int i, n;
  if (!is_lock_path(path) || strlen(path) >= sizeof(dir)) {
    uint32_t h = path_hash(path);
    struct mtab m = mtab[h % MTAB_N];
    if (!mtab_epoch) mtab_epoch = now;
    return m.hash == h && m.ft && m.ft <= now ? m.ft : mtab_epoch;
  }
  lockt_lock();
  for (i = 0; i < LOCKT_N; i++)
    if (lockt[i].path[0] && path_ieq(lockt[i].path, path)) ft = lockt[i].ft;
  wgunlock(&lockt_busy);
  if (ft) return ft < now ? ft : now;
  strcpy(dir, path);
  slash = strrchr(dir, '\\');
  if (!slash) return now;
  leaf = path + (slash - dir) + 1;
  slash[slash == dir + 2 ? 1 : 0] = 0;   /* "D:\x" -> "D:\" */
  ents = (struct k_direntl*)k_malloc((unsigned)(sizeof(*ents) * 256u));
  if (!ents) return now;
  n = k_dir_long(dir, ents, 256);
  for (i = 0; i < n; i++)
    if (path_ieq(ents[i].name, leaf)) {
      ft = fat_to_filetime(ents[i].date, ents[i].time);
      break;
    }
  k_free(ents);
  return ft && ft < now ? ft : now;
}

/* 1 se a pasta de path existe (a raiz e um caminho sem pasta contam). O
 * FAT16 do kernel cria as pastas do meio ao gravar e o FAT32.DLL nao: sem
 * esta conferencia o CreateFile de "jobs\pins.json.tmp.N" com a pasta jobs
 * faltando dava um handle valido no D: do PC, as escritas iam para a memoria
 * e a gravacao falhava so no fechamento ("erro gravando"), sem o programa
 * saber (no Windows o CreateFile ja falha com ERROR_PATH_NOT_FOUND). */
static int parent_is_dir(const char* path) {
  char par[300];
  char* s;
  size_t n = strlen(path);
  if (n >= sizeof(par)) return 1;
  memcpy(par, path, n + 1);
  s = strrchr(par, '\\');
  if (!s) return 1;
  if (s == par + 2 && par[1] == ':') return 1;
  *s = 0;
  return wstat(par, 0) == 2;
}

/* 1 se path e uma pasta que existe (a raiz de uma unidade conta). O mkdir -p
 * de um shell (busybox-w32) tenta criar "D:\" e "D:\WINE" antes da pasta nova
 * e so segue com ERROR_ALREADY_EXISTS; o k_mkdir da raiz devolve erro. */
static int dir_exists(const char* path) {
  if (path[0] && path[1] == ':' && (!path[2] || (path[2] == '\\' && !path[3]))) return 1;
  return wstat(path, 0) == 2;
}

/* 1 se a pasta nao tem nada alem de . e .. (ou ja nao existe). */
static int dir_is_empty(const char* path) {
  struct k_dirent d;
  return k_dir(path, &d, 1) <= 0;
}

/* ---------- objetos de arquivo ---------- */
/* 0 gravou (ou nada a gravar); -1 o disco recusou. */
/* Geracao do conteudo no disco, por caminho (hash; as variaveis do WINE.DLL
 * sao comuns aos processos da mesma copia). Sobe a cada gravacao que chega ao
 * disco; o handle com a copia na memoria guarda a do carregamento e, no
 * LockFileEx, recarrega se mudou (ver wfile_lock_sync). */
static volatile uint32_t fgen_tab[512];
static volatile uint32_t* fgen_of(const char* path) {
  uint32_t h = 2166136261u;
  for (; *path; path++) {
    unsigned char c = (unsigned char)*path;
    if (c >= 'a' && c <= 'z') c -= 32;
    if (c == '/') c = '\\';
    h = (h ^ c) * 16777619u;
  }
  return &fgen_tab[h & 511u];
}
static void fgen_bump(struct wobj* f) {
  f->fgen = __sync_add_and_fetch(fgen_of(f->path), 1); /* a propria escrita nao obriga a recarregar */
}

int wfile_flush(struct wobj* f) {
  int rc = 0;
  if (f->type != OBJ_FILE || !f->writable || !f->dirty || !f->path || (f->u2 & 2u)) return 0; /* modo direto: ja esta no disco */
  if (wsave(f->path, (const char*)(f->data ? f->data : (const uint8_t*)""), (int)f->size) < 0) {
    wlog("erro gravando ", f->path);
    rc = -1;
  }
  fgen_bump(f);
  f->dirty = 0;
  return rc;
}

static char* sdup(const char* s);
static int ram_delete(const char* path);

void wdirscan_close(struct wobj* d); /* nt.c */
void wfile_close(struct wobj* f) {
  if (f->type == OBJ_FILE && f->watch_ov) wdir_watch_cancel(f); /* vigia de pasta: cancelado */
  if (f->type == OBJ_FILE && f->ram) {
    /* leitura de arquivo em RAM: os dados sao da ramfile */
    ram_lock();
    f->ram->users--;
    if (f->ram->dead && f->ram->users <= 0 && f->ram->owner == wp()) ram_drop(f->ram);
    ram_unlock();
    f->ram = 0;
    f->data = 0;
  } else if (f->type == OBJ_FILE && f->writable && f->path && !(f->u2 & 2u) && f->size >= RAM_MIN &&
             is_temp_path(f->path)) {
    /* temporario grande: fica em RAM em vez de ir para o disco */
    struct ramfile* r = (struct ramfile*)wzalloc(sizeof(*r));
    if (r) {
      struct ramfile* old;
      r->path = sdup(f->path);
      r->data = f->data;
      r->size = f->size;
      r->cap = f->cap;
      r->owner = wp();
      ram_lock();
      old = ram_find(f->path);
      if (old) ram_drop(old);
      r->next = ram_list;
      ram_list = r;
      ram_unlock();
      k_fdelete(f->path);   /* o marcador de 0 byte no disco */
      wlogx("arquivo temporario em RAM, bytes ", f->size);
      f->data = 0;
      f->dirty = 0;
    }
  }
  wfile_flush(f);
  if (f->type == OBJ_FILE && (f->u2 & 1) && f->path) { /* FILE_DISPOSITION: apaga ao fechar */
    lockt_set(f->path, 0);
    if (f->is_dir) {
      if (k_rmdir(f->path)) wlog("pasta nao removida ao fechar: ", f->path);
      else if (is_lock_path(f->path)) wlog("trava solta: ", f->path);
    } else if (!ram_delete(f->path)) {
      k_fdelete(f->path);
    }
    if (wine_debug >= 2) wlog("apagado ao fechar: ", f->path);
  }
  if (f->data) wheap_free(f->data);
  if (f->path) k_free(f->path);
  if (f->type == OBJ_FILE && f->is_dir) wdirscan_close(f); /* p2 = a varredura da pasta */
  if (f->p2) k_free(f->p2);
  f->data = 0;
  f->path = 0;
  f->p2 = 0;
}

static char* sdup(const char* s) {
  size_t n = strlen(s) + 1;
  char* d = (char*)k_malloc((unsigned)n);
  if (d) memcpy(d, s, n);
  return d;
}

/* Modo direto (u2 & 2): arquivo de banco de dados (aberto com
 * FILE_FLAG_RANDOM_ACCESS, WRITE_THROUGH ou NO_BUFFERING). Sem copia na
 * memoria: le com k_fread e grava no lugar com k_fwrite_at, entao dois
 * handles (ou dois processos) veem as mesmas paginas. Com a copia por handle,
 * o Firebird criava o banco num handle e conectava com outro: o cabecalho nao
 * chegava ao disco e o fechamento de um apagava o que o outro gravou (e cada
 * handle do EVOLUTIVA.GDB carregava os 56 MB inteiros). */
int k_fwrite_at(const char* path, unsigned off, const char* data, int len, unsigned nsize);
#define F_DIRECT 2u
static int fdirect(const struct wobj* f) { return f && f->type == OBJ_FILE && (f->u2 & F_DIRECT); }
static void fdirect_size(struct wobj* f) {
  int n = k_fsize(f->path);
  if (n >= 0) f->size = (uint32_t)n;
}
/* O k_fwrite_at (FAT32 f_write_at) so grava ate o fim atual do arquivo:
 * off > tamanho da -1. O Firebird grava paginas alem do fim e aumenta o
 * arquivo com SetEndOfFile; antes as duas coisas falhavam (WriteFile -1). Aqui
 * o arquivo cresce com zeros ate want (off = tamanho atual, len 0). */
static int fdirect_extend(struct wobj* f, uint64_t want) {
  if (want <= f->size) return 0;
  if (want > 0x7FF00000u) return -1;
  if (k_fwrite_at(f->path, f->size, 0, 0, (unsigned)want) != 0) return -1;
  fgen_bump(f);
  f->size = (uint32_t)want;
  return 0;
}

/* Arquivo grande demais para a copia em memoria: acima de DIRECT_AT o handle
 * passa ao modo direto (grava no lugar com k_fwrite_at). Antes o buffer
 * crescia com k_realloc e parava em 128 MB: de 128 para 192 MB faltava um
 * bloco contiguo na arena abaixo de 4 GB, e o WriteFile dava ERROR_DISK_FULL.
 * Os temporarios de /d//WINE//TEMP continuam em RAM (ver RAM_MIN). */
/* WINE32: a copia em memoria sai da arena baixa (nao ha RAM acima de 4 GB
 * para o processo de 32 bits) e cresce dobrando, entao um arquivo de 17 MB
 * pede 32 MB contiguos. Com a arena picada o pedido falha: o ZLauncher
 * (Point Blank) parava a extracao do .7z com ERROR_DISK_FULL no primeiro
 * pacote de mais de 16 MB, com 377 GB livres no disco (18/12/2026). */
#ifdef __i386__
#define DIRECT_AT (4u << 20)
#else
#define DIRECT_AT (32u << 20)
#endif
#define LONG_MS 3000u /* handle aberto ha mais que isto: modo direto na escrita */
#define F_NODIRECT 4u /* a unidade nao grava no lugar (FAT16, RAM): fica na memoria */
static int fgo_direct(struct wobj* f) {
  if (!f->path || (f->u2 & (F_DIRECT | F_NODIRECT)) || f->ram || is_temp_path(f->path)) return 0;
  /* o que ja esta na memoria vai para o disco; depois, so trechos */
  if (wsave(f->path, (const char*)(f->data ? f->data : (const uint8_t*)""), (int)f->size) < 0 ||
      k_fwrite_at(f->path, f->size, 0, 0, ~0u) != 0) {
    f->u2 |= F_NODIRECT;
    f->dirty = 1;
    return 0;
  }
  if (f->data) wheap_free(f->data);
  f->data = 0;
  f->cap = 0;
  f->dirty = 0;
  f->u2 |= F_DIRECT;
  fgen_bump(f);
  if (wine_debug) wlogx("  arquivo grande passou ao modo direto, bytes ", f->size);
  return 1;
}

static int grow(struct wobj* f, uint64_t need) {
  uint8_t* nd;
  uint32_t ncap;
  if (need <= f->cap) return 1;
  if (need > 0x7FF00000u) return 0;
  ncap = f->cap ? f->cap : 4096;
  while (ncap < need) ncap = ncap < (64u << 20) ? ncap * 2 : ncap + (64u << 20);
  /* acima de 4 GB pelo heap do WINE (wheap): o arquivo inteiro na arena
   * baixa tomava dezenas de MB dela por handle */
  nd = (uint8_t*)wheap_realloc(f->data, ncap);
  if (!nd) return 0;
  f->data = nd;
  f->cap = ncap;
  return 1;
}

/* Outro handle deste processo gravou no arquivo e a copia ainda esta so na
 * memoria (o disco tem 0 byte ate o CloseHandle, o modo direto ou a gravacao
 * dos pequenos): quem abre o mesmo caminho le do disco e via o arquivo curto.
 * O atualizador do Discord baixa o modulo num handle e abre outro para
 * descompactar: "failed to fill whole buffer" (16/12/2026). Agora o que esta
 * pendente vai ao disco antes da abertura. */
static int same_path(const char* a, const char* b) {
  for (;; a++, b++) {
    char x = *a, y = *b;
    if (x >= 'a' && x <= 'z') x -= 32;
    if (y >= 'a' && y <= 'z') y -= 32;
    if (x == '/') x = '\\';
    if (y == '/') y = '\\';
    if (x != y) return 0;
    if (!x) return 1;
  }
}
static void flush_writers(const char* path) {
  struct wproc* p = wp();
  struct wobj* c[8];
  int i, n = 0;
  wlock();
  for (i = 1; i < WHANDLE_MAX && n < 8; i++) {
    struct wobj* o = p->handles[i];
    if (o && o->real) o = o->real;
    if (!o || o->type != OBJ_FILE || o->is_dir || !o->writable || !o->dirty || !o->path || o->ram ||
        (o->u2 & F_DIRECT) || !same_path(o->path, path))
      continue;
    o->refs++;
    c[n++] = o;
  }
  wunlock();
  for (i = 0; i < n; i++) {
    if (wine_debug) wlog("  CreateFile: outro handle tinha escrita pendente, gravada: ", path);
    wfile_flush(c[i]);
    wobj_unref(c[i]);
  }
}

/* MoveFileEx de um arquivo com handle aberto (o persist do crate tempfile do
 * Rust renomeia e so fecha depois): o handle passa a ter o nome novo, como no
 * Windows. Antes o fechamento gravava a copia da memoria no nome antigo e o
 * arquivo renomeado ficava curto (o modulo discord_desktop_core parava nos
 * 256 KB que ja tinham ido ao disco, 16/12/2026). */
static void retarget_handles(const char* from, const char* to) {
  struct wproc* p = wp();
  int i;
  wlock();
  for (i = 1; i < WHANDLE_MAX; i++) {
    struct wobj* o = p->handles[i];
    char* np;
    if (o && o->real) o = o->real;
    if (!o || o->type != OBJ_FILE || o->is_dir || !o->path || o->ram || !same_path(o->path, from)) continue;
    np = sdup(to);
    if (!np) continue;
    k_free(o->path);
    o->path = np;
  }
  wunlock();
}

static HANDLE open_file(const char* name, DWORD access, DWORD disp, DWORD flags) {
  char path[300];
  struct wobj* f;
  uint32_t size = 0;
  int st, want_write = (access & 0x40000000u) || (access & 0x10000000u) || (access & 6u);
  if (name[0] == 92 && name[1] == 92 && (name[2] == 46 || name[2] == 63) && name[3] == 92 && (name[4] | 32) == 112 &&
      (name[5] | 32) == 105 && (name[6] | 32) == 112 && (name[7] | 32) == 101 && name[8] == 92) {
    wchar16* w = wdup8to16(name); /* cliente de named pipe */
    HANDLE h = w ? wpipe_open(w, flags) : INVALID_HANDLE_VALUE;
    k_free(w);
    return h;
  }
  if (wstreq(name, "CONOUT$") || wstreq(name, "CON")) return H_STDOUT;
  if (wstreq(name, "CONIN$")) return H_STDIN;
  if (wstreq(name, "NUL") || wstreq(name, "\\\\.\\NUL")) {
    f = wobj_new(OBJ_MISC);
    if (f) f->u1 = 0x4C554E; /* "NUL": dispositivo de caractere */
    return f ? wh_new(f) : INVALID_HANDLE_VALUE;
  }
  wfpath(name, path, (int)sizeof(path));
  {
    /* Fluxo alternativo do NTFS ("arq.zip:Zone.Identifier"): o FAT nao tem.
     * O Chrome grava a zona da internet no fim de cada download e, quando o
     * CreateFile falhava, dava "Failed - Download error" e apagava o
     * arquivo. Gravar vai para um NUL (aceito e descartado); ler responde
     * que o fluxo nao existe. */
    const char* b = strrchr(path, '\\');
    const char* c = strchr(b ? b : path + 2, ':');
    if (c && c > path + 2) {
      if (!want_write || disp == 3 /* OPEN_EXISTING */) {
        wset_lasterr(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
      }
      if (wine_debug) wlog("CreateFile de fluxo alternativo (descartado): ", path);
      f = wobj_new(OBJ_MISC);
      if (f) f->u1 = 0x4C554E;
      return f ? wh_new(f) : INVALID_HANDLE_VALUE;
    }
  }
  flush_writers(path);
  st = wstat(path, &size);
  if (wine_debug) wlog(st ? "CreateFile " : "CreateFile (nao existe) ", path);
  if (wine_debug && (flags & 0xF0000000u)) wlogx("  flags ", flags);
  if (wine_debug && is_lock_path(path))
    wlogx("  trava: acesso<<32 | disp<<28 | flags>>8 ", (uint64_t)access << 32 | (uint64_t)disp << 28 | flags >> 8);
  {
    struct ramfile* r;
    ram_lock();
    r = ram_find(path);
    if (r) {
      if (disp == 1) {
        ram_unlock();
        wset_lasterr(ERROR_FILE_EXISTS);
        return INVALID_HANDLE_VALUE;
      }
      f = wobj_new(OBJ_FILE);
      if (!f) {
        ram_unlock();
        return INVALID_HANDLE_VALUE;
      }
      f->path = sdup(path);
      f->acc = wfile_access(access); /* GrantedAccess do NtQueryObject */
      if (want_write || disp == 2 || disp == 5) {
        /* reabrir para escrever: o handle volta a ser dono dos dados
         * (so no processo que gravou) */
        if (r->users > 0 || r->owner != wp()) {
          ram_unlock();
          k_free(f->path);
          k_free(f);
          wset_lasterr(32); /* ERROR_SHARING_VIOLATION */
          return INVALID_HANDLE_VALUE;
        }
        f->writable = 1;
        f->data = r->data;
        f->cap = r->cap;
        f->size = (disp == 2 || disp == 5) ? 0 : r->size;
        f->dirty = 1;
        r->data = 0;
        ram_drop(r);
      } else {
        f->ram = r;
        f->data = r->data;
        f->size = r->size;
        r->users++;
      }
      ram_unlock();
      return wh_new(f);
    }
    ram_unlock();
  }
  if (st == 2) {
    if (!(flags & 0x02000000u) || disp == 1 || disp == 2) { /* BACKUP_SEMANTICS */
      wset_lasterr(disp == 1 ? ERROR_FILE_EXISTS : ERROR_ACCESS_DENIED);
      return INVALID_HANDLE_VALUE;
    }
    f = wobj_new(OBJ_FILE);
    if (!f) return INVALID_HANDLE_VALUE;
    f->is_dir = 1;
    f->path = sdup(path);
    f->acc = wfile_access(access); /* GrantedAccess do NtQueryObject */
    return wh_new(f);
  }
  if (!st && (disp == 3 || disp == 5)) {
    wset_lasterr(ERROR_FILE_NOT_FOUND);
    return INVALID_HANDLE_VALUE;
  }
  if (st && disp == 1) {
    wset_lasterr(ERROR_FILE_EXISTS);
    return INVALID_HANDLE_VALUE;
  }
  if (!st && !parent_is_dir(path)) {
    wset_lasterr(ERROR_PATH_NOT_FOUND);
    return INVALID_HANDLE_VALUE;
  }
  f = wobj_new(OBJ_FILE);
  if (!f) return INVALID_HANDLE_VALUE;
  f->path = sdup(path);
  f->acc = wfile_access(access); /* GrantedAccess do NtQueryObject */
  f->writable = want_write || disp == 2 || disp == 5 || (!st && (disp == 4 || disp == 1));
  if (f->writable) wprof_touch(path); /* perfil: so salva quem gravou no WINEAPPDATA */
  f->append = (access & 4u) && !(access & 0x40000000u) && !(access & 2u);
  if (f->writable && !is_temp_path(path) &&
      ((flags & 0xB0000000u) ||
       /* arquivo grande aberto para escrita: nao carrega tudo (ver DIRECT_AT) */
       (st == 1 && disp != 2 && disp != 5 && size > DIRECT_AT && k_fwrite_at(path, size, 0, 0, ~0u) == 0))) {
    /* banco de dados: modo direto (ver fdirect) */
    f->u2 |= F_DIRECT;
    if (!st || disp == 2 || disp == 5) {
      if (wsave(path, "", 0) < 0) {
        wlog("CreateFile: o disco nao criou ", path);
        wfile_close(f);
        k_free(f);
        wset_lasterr(112);
        return INVALID_HANDLE_VALUE;
      }
      f->size = 0;
    } else {
      f->size = size;
    }
    if (wine_debug) wlog("  arquivo em modo direto: ", path);
  } else if (f->writable) {
    f->fgen = *fgen_of(path);
    if (st && disp != 2 && disp != 5 && size) {
      /* +1: o k_fload grava um 0 depois do ultimo byte. Com grow(f, size) um
       * arquivo de 8192 bytes (cache/LevelDB do Chromium) ganhava um buffer
       * de 8192 e o 0 caia no cabecalho do bloco seguinte do heap do kernel */
      if (!grow(f, (uint64_t)size + 1) || k_fload(path, (char*)f->data, (int)size + 1) < 0) {
        /* k_fload poe um 0 no fim: pede size+1 */
        if (f->data) wheap_free(f->data);
        f->data = (uint8_t*)wheap_alloc((size_t)size + 1);
        f->cap = size + 1;
        if (!f->data || k_fread(path, 0, (char*)f->data, (int)size) != (int)size) {
          wfile_close(f);
          k_free(f);
          wset_lasterr(ERROR_NOT_ENOUGH_MEMORY);
          return INVALID_HANDLE_VALUE;
        }
      }
      f->size = size;
    }
    if (!st || disp == 2 || disp == 5) {
      f->dirty = 1;
      /* o arquivo passa a existir ja (outro handle pode abrir); se o disco
       * nao cria (pasta cheia, nome recusado), o CreateFile falha aqui, como
       * no Windows, em vez de perder as escritas no fechamento */
      if (!st && wsave(path, "", 0) < 0) {
        wlog("CreateFile: o disco nao criou ", path);
        f->dirty = 0;
        wfile_close(f);
        k_free(f);
        wset_lasterr(112); /* ERROR_DISK_FULL */
        return INVALID_HANDLE_VALUE;
      }
    }
  } else {
    f->size = size;
  }
  wset_lasterr(st && (disp == 2 || disp == 4) ? ERROR_ALREADY_EXISTS : 0);
  return wh_new(f);
}

static WINAPI HANDLE CreateFileA(const char* name, DWORD acc, DWORD share, void* sa, DWORD disp, DWORD fl,
                                 HANDLE tmpl) {
  (void)share;
  (void)sa;
  (void)tmpl;
  return open_file(name, acc, disp, fl);
}
static WINAPI HANDLE CreateFileW(const wchar16* name, DWORD acc, DWORD share, void* sa, DWORD disp, DWORD fl,
                                 HANDLE tmpl) {
  char n[400];
  int len = wutf16_to_8(name, -1, n, (int)sizeof(n) - 1);
  (void)share;
  (void)sa;
  (void)tmpl;
  n[len] = 0;
  return open_file(n, acc, disp, fl);
}
/* CreateFile2 (o STL do MSVC e os logs do Click-to-Run usam): o mesmo que
 * o CreateFileW com os campos de CREATEFILE2_EXTENDED_PARAMETERS. Era so do
 * x64 (winapp.c); no WINE32 caia no stub e o OfficeSetup.exe nao gravava
 * nada. */
struct cf2_params {
  DWORD size, attrs, flags, qos;
  void* sa;
  HANDLE tmpl;
};
static WINAPI HANDLE CreateFile2(const wchar16* name, DWORD acc, DWORD share, DWORD disp,
                                 const struct cf2_params* ext) {
  DWORD fl = 0x80u; /* FILE_ATTRIBUTE_NORMAL */
  void* sa = 0;
  HANDLE tmpl = 0;
  if (ext) {
    fl = ext->attrs | ext->flags | ext->qos;
    sa = ext->sa;
    tmpl = ext->tmpl;
  }
  return CreateFileW(name, acc, share, sa, disp, fl, tmpl);
}

struct overlapped {
  uintptr_t internal, internal_high;
  DWORD off, off_high;
  HANDLE event;
};

int wsock_read(struct wobj* s, void* buf, DWORD n, DWORD* done, void* ov);  /* net.c */
int wsaida_wanted(struct wproc* p);                                          /* util.c: SET WINE_SAIDA */
int wiocp_post(struct wobj* port, DWORD bytes, uintptr_t key, void* ov); /* obj.c */

/* Fim de um ReadFile/WriteFile com OVERLAPPED num arquivo: como no Windows,
 * liga o evento do OVERLAPPED e, com o handle numa porta de conclusao, poe o
 * pacote nela mesmo tendo terminado na hora (so nao poe com
 * FILE_SKIP_COMPLETION_PORT_ON_SUCCESS ou o bit 0 do hEvent). O Chromium
 * (net::FileStream, upload de arquivo pelo <input type=file>) chama ReadFile e
 * sempre espera a conclusao pela porta: sem o pacote o envio parava em 0%. */
static void file_ov_done(struct wobj* f, struct overlapped* ov, DWORD got) {
  uintptr_t ev = (uintptr_t)ov->event;
  if (ev & ~(uintptr_t)1) {
    struct wobj* e = wh_get((HANDLE)(ev & ~(uintptr_t)1), OBJ_EVENT);
    if (e) {
      wlock();
      e->signaled = 1;
      wunlock();
      wsignal_obj(e);
    }
  }
  if (f->p1 && !f->skip_ok && !(ev & 1)) wiocp_post((struct wobj*)f->p1, got, (uintptr_t)f->u1, ov);
}
int wsock_write(struct wobj* s, const void* buf, DWORD n, DWORD* done, void* ov);

static WINAPI BOOL ReadFile(HANDLE h, void* buf, DWORD n, DWORD* done, struct overlapped* ov) {
  struct wobj* f;
  if (done) *done = 0;
  if (h == H_STDIN) {
    /* a linha (com \r\n) sai aos pedacos: um ReadFile menor que ela deixa
     * o resto para o proximo (antes o resto se perdia e a linha cortava
     * em 253) */
    int len;
    if (!n) return 1;
    len = wcon_read((char*)buf, n > 0x7fffffffu ? 0x7fffffff : (int)n, 0);
    if (done) *done = (DWORD)len;
    return 1;
  }
  f = wh_get(h, 0);
  if (f && f->type == OBJ_SOCKET) return wsock_read(f, buf, n, done, ov);
  if (f && f->type == OBJ_PIPE) return wpipe_read(f, buf, n, done, ov);
  if (f && f->type == OBJ_MISC && f->u1 == 0x4C554E) return 1; /* NUL: fim de arquivo */
  if (!f || f->type != OBJ_FILE || f->is_dir) {
    wset_lasterr(ERROR_INVALID_HANDLE);
    return 0;
  }
  {
    uint64_t pos = ov ? ((uint64_t)ov->off_high << 32 | ov->off) : f->pos;
    DWORD got = 0;
    if (fdirect(f)) fdirect_size(f);
    /* n = 0: o GLib (giowin32) testa assim se o handle e legivel; o k_fread
     * de 0 bytes falhava e o GIOChannel ficava "nao legivel" */
    if (pos < f->size && n) {
      got = (uint64_t)n > f->size - pos ? (DWORD)(f->size - pos) : n;
      if ((f->data || f->writable || f->ram) && !fdirect(f)) {
        memcpy(buf, f->data + pos, got);
      } else {
        int r = k_fread(f->path, (unsigned)pos, (char*)buf, (int)got);
        if (r < 0) {
          wset_lasterr(ERROR_ACCESS_DENIED);
          return 0;
        }
        got = (DWORD)r;
      }
    }
    if (!ov) f->pos = pos + got;
    if (done) *done = got;
    if (ov) {
      ov->internal = 0;
      ov->internal_high = got;
      if (!got && n) {
        wset_lasterr(ERROR_HANDLE_EOF);
        return 0;
      }
      file_ov_done(f, ov, got);
    }
    return 1;
  }
}

/* escrita num objeto de arquivo (WriteFile e a saida dos programas do
 * SODOS em proc.c, quando o stdout herdado e um arquivo) */
BOOL wfile_write(struct wobj* f, const void* buf, DWORD n, DWORD* done, struct overlapped* ov) {
  if (done) *done = 0;
  if (!f || f->type != OBJ_FILE || !f->writable) {
    wset_lasterr(f ? ERROR_ACCESS_DENIED : ERROR_INVALID_HANDLE);
    return 0;
  }
  {
    uint64_t pos = ov ? ((uint64_t)ov->off_high << 32 | ov->off) : f->pos;
    if (!fdirect(f) && (pos > f->size ? pos : f->size) + n > DIRECT_AT) fgo_direct(f);
    /* Handle de vida longa (banco SQLite do Chrome: Cookies, History) tambem
     * grava no lugar: na memoria, o conteudo so ia ao disco no
     * FlushFileBuffers/CloseHandle, que nao vem quando o WIN encerra o
     * processo a forca. O Chrome voltava com os cookies de horas antes, ja
     * trocados pelo Google, e a sessao caia ("Verify it's you", 14/12/2026).
     * No Windows o que o WriteFile entregou sobrevive ao fim do processo. */
    if (!fdirect(f) && !(f->u2 & F_NODIRECT) && k_ms() - f->born_ms > LONG_MS) fgo_direct(f);
    /* sem memoria para a copia crescer: grava no lugar em vez de responder
     * "disco cheio" (so falha se a unidade nao grava no lugar) */
    if (!fdirect(f) && !grow(f, (pos > f->size ? pos : f->size) + n)) {
      wlogx("WriteFile: sem memoria para a copia do arquivo, vai ao modo direto, bytes ", f->size);
      fgo_direct(f);
    }
    if (fdirect(f)) {
      int rc;
      fdirect_size(f);
      if (f->append || (ov && ov->off == 0xFFFFFFFFu && ov->off_high == 0xFFFFFFFFu)) pos = f->size;
      if (pos + n > 0x7FF00000u) {
        wset_lasterr(112);
        return 0;
      }
      rc = pos > f->size ? fdirect_extend(f, pos) : 0;
      if (rc == 0 && n) rc = k_fwrite_at(f->path, (unsigned)pos, (const char*)buf, (int)n, ~0u);
      if (rc != 0) {
        wlogx("WriteFile: o disco recusou a escrita no lugar, codigo ", (uint64_t)(int64_t)rc);
        wset_lasterr(112);
        return 0;
      }
      fgen_bump(f);
      if (pos + n > f->size) f->size = (uint32_t)(pos + n);
      if (!ov) f->pos = pos + n;
      if (done) *done = n;
      if (ov) {
        ov->internal = 0;
        ov->internal_high = n;
      }
      return 1;
    }
    if (f->append && f->size <= 256u * 1024u) {
      /* log em modo append: outro processo (o filho "elevado") pode ter
       * escrito no mesmo arquivo; relê do disco antes de acrescentar */
      int dsz = k_fsize(f->path);
      if (dsz > (int)f->size && dsz <= 512 * 1024 && grow(f, (uint64_t)dsz + n)) {
        if (k_fread(f->path, 0, (char*)f->data, dsz) == dsz) f->size = (uint32_t)dsz;
      }
    }
    if (f->append || (ov && ov->off == 0xFFFFFFFFu && ov->off_high == 0xFFFFFFFFu)) pos = f->size;
    if (!grow(f, pos + n)) {
      wset_lasterr(112); /* ERROR_DISK_FULL */
      return 0;
    }
    if (pos > f->size) memset(f->data + f->size, 0, (size_t)(pos - f->size));
    memcpy(f->data + pos, buf, n);
    if (pos + n > f->size) f->size = (uint32_t)(pos + n);
    if (!ov) f->pos = pos + n;
    f->dirty = 1;
    /* arquivo pequeno (log): vai para o disco a cada escrita, para existir
     * mesmo se o programa nao fechar; os grandes so no fechamento */
    if (f->size <= 256u * 1024u) wfile_flush(f);
    /* log maior (o main.log do Claude passa de 256 KB em poucos usos e a
     * copia no disco parava ali, sem o trecho que interessa): grava de novo a
     * cada 16 KB acrescentados, ate 8 MB */
    else if (f->append && f->size <= 8u * 1024u * 1024u && (f->size >> 14) != ((f->size - n) >> 14)) wfile_flush(f);
    if (done) *done = n;
    if (ov) {
      ov->internal = 0;
      ov->internal_high = n;
    }
    return 1;
  }
}

static WINAPI BOOL WriteFile(HANDLE h, const void* buf, DWORD n, DWORD* done, struct overlapped* ov) {
  struct wobj* f;
  if (done) *done = 0;
  if (h == H_STDOUT || h == H_STDERR) {
    wcon_write((const char*)buf, n);
    if (done) *done = n;
    return 1;
  }
  f = wh_get(h, 0);
  if (f && f->type == OBJ_SOCKET) return wsock_write(f, buf, n, done, ov);
  if (f && f->type == OBJ_PIPE && (wine_debug >= 2 || wsaida_wanted(wp())) && (h == wp()->std[1] || h == wp()->std[2])) {
    /* stdout/stderr herdados de um pai (o Claude Code escreve o erro dele ai):
     * copia no serial para dar para ler */
    char t[240];
    DWORD k = n < sizeof(t) - 1 ? n : (DWORD)sizeof(t) - 1, i;
    for (i = 0; i < k; i++) t[i] = ((const char*)buf)[i] == '\n' ? ' ' : ((const char*)buf)[i];
    t[k] = 0;
    wlog(h == wp()->std[2] ? "stderr: " : "stdout: ", t);
  }
  if (f && f->type == OBJ_PIPE) return wpipe_write(f, buf, n, done, ov);
  if (f && f->type == OBJ_MISC) {
    if (done) *done = n;
    return 1;
  }
  if (!wfile_write(f, buf, n, done, ov)) return 0;
  if (ov) file_ov_done(f, ov, n);
  return 1;
}

static WINAPI BOOL WriteConsoleA(HANDLE h, const void* buf, DWORD n, DWORD* done, void* r) {
  (void)r;
  (void)h;
  wcon_write((const char*)buf, n);
  if (done) *done = n;
  return 1;
}
static WINAPI BOOL WriteConsoleW(HANDLE h, const wchar16* buf, DWORD n, DWORD* done, void* r) {
  char tmp[512];
  DWORD i = 0;
  (void)r;
  (void)h;
  while (i < n) {
    DWORD k = n - i > 120 ? 120 : n - i;
    int b = wutf16_to_8(buf + i, (int)k, tmp, (int)sizeof(tmp));
    wcon_write(tmp, (size_t)b);
    i += k;
  }
  if (done) *done = n;
  return 1;
}

static WINAPI BOOL SetFilePointerEx(HANDLE h, int64_t dist, int64_t* out, DWORD how) {
  struct wobj* f = wh_get(h, OBJ_FILE);
  int64_t base;
  if (!f) {
    wset_lasterr(ERROR_INVALID_HANDLE);
    return 0;
  }
  if (how == 2 && fdirect(f)) fdirect_size(f);
  base = how == 0 ? 0 : how == 1 ? (int64_t)f->pos : (int64_t)f->size;
  if (base + dist < 0) {
    wset_lasterr(131); /* ERROR_NEGATIVE_SEEK */
    return 0;
  }
  f->pos = (uint64_t)(base + dist);
  if (out) *out = (int64_t)f->pos;
  return 1;
}
static WINAPI DWORD SetFilePointer(HANDLE h, int32_t dist, int32_t* high, DWORD how) {
  int64_t d = high ? ((int64_t)*high << 32) | (uint32_t)dist : (int64_t)dist, out = 0;
  if (!SetFilePointerEx(h, d, &out, how)) return 0xFFFFFFFFu;
  if (high) *high = (int32_t)(out >> 32);
  wset_lasterr(0);
  return (DWORD)out;
}
static WINAPI BOOL GetFileSizeEx(HANDLE h, int64_t* size) {
  struct wobj* f = wh_get(h, OBJ_FILE);
  if (!f) {
    wset_lasterr(ERROR_INVALID_HANDLE);
    return 0;
  }
  if (fdirect(f)) fdirect_size(f);
  *size = f->size;
  return 1;
}
static WINAPI DWORD GetFileSize(HANDLE h, DWORD* high) {
  struct wobj* f = wh_get(h, OBJ_FILE);
  if (!f) {
    wset_lasterr(ERROR_INVALID_HANDLE);
    return 0xFFFFFFFFu;
  }
  if (high) *high = 0;
  if (fdirect(f)) fdirect_size(f);
  return f->size;
}
static WINAPI BOOL SetEndOfFile(HANDLE h) {
  struct wobj* f = wh_get(h, OBJ_FILE);
  if (!f || !f->writable) return 0;
  if (!fdirect(f) && f->pos > DIRECT_AT) fgo_direct(f);
  if (!fdirect(f) && !grow(f, f->pos)) fgo_direct(f); /* sem memoria para a copia */
  if (fdirect(f)) {
    int rc;
    fdirect_size(f);
    if (f->pos > 0x7FF00000u) rc = -1;
    else if (f->pos > f->size) rc = fdirect_extend(f, f->pos);  /* cresce com zeros */
    else rc = k_fwrite_at(f->path, (unsigned)f->pos, 0, 0, (unsigned)f->pos); /* encolhe */
    if (rc != 0) {
      wset_lasterr(112);
      return 0;
    }
    f->size = (uint32_t)f->pos;
    return 1;
  }
  if (!grow(f, f->pos)) return 0;
  if (f->pos > f->size) memset(f->data + f->size, 0, (size_t)(f->pos - f->size));
  f->size = (uint32_t)f->pos;
  f->dirty = 1;
  return 1;
}
static WINAPI BOOL FlushFileBuffers(HANDLE h) {
  struct wobj* f = wh_get(h, OBJ_FILE);
  if (!f && wpipe_flush(h) >= 0) return 1;
  if (f && wfile_flush(f) < 0) {
    wset_lasterr(112); /* ERROR_DISK_FULL: o disco recusou a gravacao */
    return 0;
  }
  return 1;
}
static WINAPI DWORD GetFileType(HANDLE h) {
  struct wobj* f;
  if (h == H_STDIN || h == H_STDOUT || h == H_STDERR) return 2; /* FILE_TYPE_CHAR */
  f = wh_get(h, 0);
  if (!f) {
    wset_lasterr(ERROR_INVALID_HANDLE);
    return 0;
  }
  if (f->type == OBJ_FILE) return 1; /* DISK */
  if (f->type == OBJ_SOCKET) return 3; /* PIPE */
  if (f->type == OBJ_PIPE) {
    if (wine_debug >= 2 && (h == wp()->std[0] || h == wp()->std[1] || h == wp()->std[2]))
      wlogx("GetFileType no stdio herdado (pipe) ", (uint64_t)(uintptr_t)h);
    return 3;
  }
  if (f->type == OBJ_MISC && f->u1 == 0x4C554E) return 2; /* NUL: CHAR */
  return 0;
}
/* Quem trava trechos (LockFileEx/LockFile) divide o arquivo com outro handle
 * ou processo: o SQLite trava antes de cada leitura. Um handle de escrita com
 * a copia na memoria (ver CreateFile) so lia o que carregou ao abrir: o
 * repoman do Office tem duas conexoes no operations.db; a que grava passa ao
 * modo direto (LONG_MS) e a outra, que so le, esperava para sempre por uma
 * mudanca que nunca via (a instalacao parava depois do download, 14/12/2026).
 * Agora, se outro handle gravou no disco desde a carga (fgen), a copia e
 * recarregada. Ler tudo pelo modo direto era lento demais: o servico do
 * Office levava mais de um minuto so para abrir o banco de 16 MB. */
void wfile_lock_sync(HANDLE h) {
  struct wobj* f = wh_get(h, 0);
  uint32_t g;
  int n;
  if (!f || f->type != OBJ_FILE || f->is_dir || !f->writable || fdirect(f) || f->ram) return;
  if (!f->path || is_temp_path(f->path)) return;
  g = *fgen_of(f->path);
  if (g == f->fgen) return;
  if (f->dirty) { /* gravou e nao mandou ao disco: nao joga fora o que e dele */
    if (wine_debug) wlog("  LockFile: o disco mudou, mas o handle tem escrita pendente: ", f->path);
    return;
  }
  n = k_fsize(f->path);
  if (n < 0 || !grow(f, (uint64_t)n + 1)) return;
  if (n && k_fread(f->path, 0, (char*)f->data, n) != n) return;
  f->size = (uint32_t)n;
  f->fgen = g;
  if (wine_debug >= 2) wlog("  LockFile: copia recarregada do disco: ", f->path);
}
static WINAPI BOOL LockFileEx(HANDLE h, DWORD f, DWORD r, DWORD lo, DWORD hi, void* ov) {
  (void)f; (void)r; (void)lo; (void)hi; (void)ov;
  wfile_lock_sync(h);
  return 1;
}
static WINAPI BOOL UnlockFileEx(HANDLE h, DWORD r, DWORD lo, DWORD hi, void* ov) {
  (void)h; (void)r; (void)lo; (void)hi; (void)ov;
  return 1;
}

/* ---------- atributos ---------- */
/* Amostra das consultas ao disco que nao aparecem no log do CreateFile
 * (WINEDEBUG>=1): 1 a cada 200, com o caminho. Serve para achar quem fica
 * consultando o disco em laco. */
static volatile unsigned fs_trace_n;
static void fs_trace(const char* what, const char* path) {
  if (wine_debug && (__sync_add_and_fetch(&fs_trace_n, 1) % 200u) == 0) wlog(what, path);
}
/* 0 = nao existe, 1 = arquivo, 2 = pasta (proc.c: ShellExecute de pasta) */
int wpath_kind(const char* path) { return wstat(path, 0); }
static DWORD attrs_of(const char* path, uint32_t* size) {
  int st;
  fs_trace("amostra GetFileAttributes ", path);
  st = wstat(path, size);
  if (!st) return INVALID_ATTRS;
  return st == 2 ? ATTR_DIR : ATTR_ARCHIVE;
}
static WINAPI DWORD GetFileAttributesA(const char* name) {
  char p[300];
  DWORD a = attrs_of(wfpath(name, p, (int)sizeof(p)), 0);
  if (a == INVALID_ATTRS) wset_lasterr(ERROR_FILE_NOT_FOUND);
  return a;
}
static WINAPI DWORD GetFileAttributesW(const wchar16* name) {
  char p[300];
  DWORD a = attrs_of(wfpath16(name, p, (int)sizeof(p)), 0);
  if (a == INVALID_ATTRS) wset_lasterr(ERROR_FILE_NOT_FOUND);
  return a;
}
struct attr_data {
  DWORD attrs;
  uint64_t ctime, atime, mtime;
  DWORD size_high, size_low;
} __attribute__((packed));
static WINAPI BOOL GetFileAttributesExW(const wchar16* name, int level, struct attr_data* d) {
  char p[300];
  uint32_t size = 0;
  DWORD a = attrs_of(wfpath16(name, p, (int)sizeof(p)), &size);
  (void)level;
  if (wine_debug) wlog(a == INVALID_ATTRS ? "GetFileAttributesEx (nao existe) " : "GetFileAttributesEx ", p);
  if (a == INVALID_ATTRS) {
    wset_lasterr(ERROR_FILE_NOT_FOUND);
    return 0;
  }
  d->attrs = a;
  d->ctime = d->atime = d->mtime = wpath_time(p);
  d->size_high = 0;
  d->size_low = size;
  return 1;
}
static WINAPI BOOL SetFileAttributesW(const wchar16* name, DWORD a) {
  (void)name;
  (void)a;
  return 1;
}
struct by_handle_info {
  DWORD attrs;
  uint64_t ctime, atime, mtime;
  DWORD serial, size_high, size_low, nlinks, idx_high, idx_low;
} __attribute__((packed));
static WINAPI BOOL GetFileInformationByHandle(HANDLE h, struct by_handle_info* d) {
  struct wobj* f = wh_get(h, OBJ_FILE);
  if (!f) {
    wset_lasterr(ERROR_INVALID_HANDLE);
    return 0;
  }
  memset(d, 0, sizeof(*d));
  d->attrs = f->is_dir ? ATTR_DIR : ATTR_ARCHIVE;
  d->ctime = d->atime = d->mtime = f->path ? wpath_time(f->path) : wfiletime_now();
  d->serial = 0x50D05;
  d->size_low = f->size;
  d->nlinks = 1;
  /* identidade do arquivo: tem de ser a mesma a cada abertura. Era o endereco
   * do objeto do handle, que muda a cada CreateFile: o vigia de arquivos do
   * Claude Code (fs.watchFile compara o stat inteiro, ino incluido) via
   * "mudou" em toda verificacao e relistava D:\WINE\USERS\SODOS e
   * .claude\backups dezenas de vezes por segundo, parado; e o Desktop
   * avisava "create-path identity mismatch" em todo arquivo que criava. */
  if (f->path) {
    uint32_t h = path_hash(f->path);
    d->idx_low = h;
    d->idx_high = (h * 2654435761u) ^ (DWORD)strlen(f->path);
  } else {
    d->idx_low = (DWORD)(uintptr_t)f;
  }
  return 1;
}
long WINAPI wNtQueryDirectoryFile(HANDLE h, HANDLE ev, void* apc, void* ctx, void* io, void* buf, DWORD len, int cls,
                                  BOOL single, void* mask, BOOL restart); /* nt.c */
static WINAPI BOOL GetFileInformationByHandleEx(HANDLE h, int cls, void* buf, DWORD len) {
  struct wobj* f = wh_get(h, OBJ_FILE);
  int pr;
  /* listagem de pasta pelo handle: FileIdBothDirectory(Restart)Info 10/11 e
   * FileFullDirectory(Restart)Info 14/15, pelo NtQueryDirectoryFile (nt.c).
   * O remove_dir_all do Rust lista assim; sem isto dava erro 87 e o
   * atualizador do Discord nao limpava a pasta da instalacao (16/12/2026). */
  if (cls == 10 || cls == 11 || cls == 14 || cls == 15) {
    uintptr_t io[2] = {0, 0};
    long st = wNtQueryDirectoryFile(h, 0, 0, 0, io, buf, len, cls <= 11 ? 37 : 2, 0, 0, cls == 11 || cls == 15);
    if (st == 0) return 1;
    wset_lasterr(st == (long)0x80000006 ? 18u      /* NO_MORE_FILES */
                 : st == (long)0x80000005 ? 234u   /* MORE_DATA */
                 : st == (long)0xC0000008 ? 6u     /* INVALID_HANDLE */
                                          : 87u);
    return 0;
  }
  pr = wpipe_fileinfo(h, cls, buf, len);
  if (pr >= 0) return pr;
  if (!f) {
    struct wobj* any = wh_get(h, 0);
    wlogx("GetFileInformationByHandleEx: handle invalido ", (uint64_t)(uintptr_t)h);
    wlogx("  tipo no slot (0 = vazio) ", any ? (uint64_t)any->type + 1 : 0);
    wset_lasterr(ERROR_INVALID_HANDLE);
    return 0;
  }
  memset(buf, 0, len);
  switch (cls) {
    case 0: /* FileBasicInfo: 4 tempos + atributos */
      if (len < 40) break;
      ((uint64_t*)buf)[0] = ((uint64_t*)buf)[1] = ((uint64_t*)buf)[2] = ((uint64_t*)buf)[3] =
          f->path ? wpath_time(f->path) : wfiletime_now();
      ((DWORD*)buf)[8] = f->is_dir ? ATTR_DIR : ATTR_ARCHIVE;
      return 1;
    case 1: /* FileStandardInfo */
      if (len < 24) break;
      ((uint64_t*)buf)[0] = f->size;
      ((uint64_t*)buf)[1] = f->size;
      ((DWORD*)buf)[4] = 1;
      ((uint8_t*)buf)[21] = (uint8_t)f->is_dir;
      return 1;
    case 9: /* FileAttributeTagInfo */
      if (len < 8) break;
      ((DWORD*)buf)[0] = f->is_dir ? ATTR_DIR : ATTR_ARCHIVE;
      return 1;
  }
  wset_lasterr(ERROR_INVALID_PARAMETER);
  return 0;
}
static WINAPI BOOL GetFileTime(HANDLE h, uint64_t* c, uint64_t* a, uint64_t* m) {
  struct wobj* f = wh_get(h, OBJ_FILE);
  uint64_t t = f && f->path ? wpath_time(f->path) : wfiletime_now();
  if (c) *c = t;
  if (a) *a = t;
  if (m) *m = t;
  return 1;
}
static WINAPI BOOL SetFileTime(HANDLE h, const void* c, const void* a, const void* m) {
  struct wobj* f = wh_get(h, OBJ_FILE);
  (void)c; (void)a;
  /* so as travas guardam a data (ver wpath_time) */
  if (f && f->path && m && *(const uint64_t*)m) lockt_set(f->path, *(const uint64_t*)m);
  return 1;
}

/* ---------- apagar, mover, pastas ---------- */
static int ram_delete(const char* path) {
  struct ramfile* r;
  ram_lock();
  r = ram_find(path);
  if (r) ram_drop(r);
  ram_unlock();
  return r != 0;
}
static WINAPI BOOL DeleteFileW(const wchar16* name) {
  char p[300];
  wfpath16(name, p, (int)sizeof(p));
  wprof_touch(p);
  if (ram_delete(p)) return 1;
  if (k_fdelete(p) < 0) {
    wset_lasterr(ERROR_FILE_NOT_FOUND);
    return 0;
  }
  return 1;
}
static WINAPI BOOL DeleteFileA(const char* name) {
  char p[300];
  if (k_fdelete(wfpath(name, p, (int)sizeof(p))) < 0) {
    wset_lasterr(ERROR_FILE_NOT_FOUND);
    return 0;
  }
  return 1;
}
static int copy_file(const char* from, const char* to) {
  int n = k_fsize(from), ok;
  char* buf;
  if (n < 0) return 0;
  buf = (char*)k_malloc((unsigned)n + 1);
  if (!buf) return 0;
  ok = k_fread(from, 0, buf, n) == n && wsave(to, buf, n) >= 0;
  k_free(buf);
  return ok;
}
static WINAPI BOOL MoveFileExW(const wchar16* from, const wchar16* to, DWORD fl) {
  char a[300], b[300];
  int r, sa, sb;
  wfpath16(from, a, (int)sizeof(a));
  wfpath16(to, b, (int)sizeof(b));
  wprof_touch(a);
  wprof_touch(b);
  {
    struct ramfile* rf;
    ram_lock();
    rf = ram_find(a);
    if (rf) {
      struct ramfile* dst = ram_find(b);
      if (dst && !(fl & 1)) {
        ram_unlock();
        wset_lasterr(ERROR_ALREADY_EXISTS);
        return 0;
      }
      if (dst) ram_drop(dst);
      if (is_temp_path(b)) {
        /* continua em RAM, com o nome novo */
        char* np = sdup(b);
        if (np) {
          k_free(rf->path);
          rf->path = np;
        }
        ram_unlock();
        if (k_fsize(b) >= 0) k_fdelete(b);
        return 1;
      }
      ram_unlock();
      /* saiu de TEMP: agora vai para o disco */
      if (wsave(b, (const char*)rf->data, (int)rf->size) < 0) {
        wset_lasterr(112);
        return 0;
      }
      ram_delete(a);
      return 1;
    }
    ram_unlock();
  }
  /* Origem que nao existe: ERROR_FILE_NOT_FOUND sem ir ao disco. O Chromium
   * (SimpleCacheDeleteFile, LOG.old do LevelDB) e o Claude (*.superseded-N)
   * renomeiam o que talvez exista e seguem com o erro; cada um deixava um
   * "[fs] rename falhou -1" na serial. */
  flush_writers(a); /* o que um handle aberto gravou vai junto com o nome */
  sa = wstat(a, 0);
  if (!sa) {
    wset_lasterr(parent_is_dir(a) ? ERROR_FILE_NOT_FOUND : ERROR_PATH_NOT_FOUND);
    return 0;
  }
  /* Destino que existe: sem REPLACE_EXISTING, ERROR_ALREADY_EXISTS; pasta de
   * um lado ou do outro, ERROR_ACCESS_DENIED (como no Windows). Com REPLACE o
   * rename do FAT troca a entrada no lugar: antes o destino era apagado
   * primeiro e, se a origem faltava, o arquivo bom sumia junto. So a caixa
   * mudando e o mesmo arquivo. */
  sb = path_ieq(a, b) ? 0 : wstat(b, 0);
  if (sb && !(fl & 1)) {
    wset_lasterr(ERROR_ALREADY_EXISTS);
    return 0;
  }
  if (sb && (sa == 2 || sb == 2)) {
    wset_lasterr(ERROR_ACCESS_DENIED);
    return 0;
  }
  if (!parent_is_dir(b)) {
    wset_lasterr(ERROR_PATH_NOT_FOUND);
    return 0;
  }
  if (sb == 1) ram_delete(b); /* um temporario em RAM com o nome do destino sai */
  r = wrename(a, b);
  if (r == 0) {
    if (sa == 1) retarget_handles(a, b);
    return 1;
  }
  if ((r == -5 || r == -6 || r == -7) && sa == 1 && copy_file(a, b)) {
    k_fdelete(a);
    retarget_handles(a, b);
    return 1;
  }
  wset_lasterr(r == -1 ? ERROR_PATH_NOT_FOUND : r == -6 ? 17u /* NOT_SAME_DEVICE */ : ERROR_ACCESS_DENIED);
  return 0;
}
static WINAPI BOOL MoveFileW(const wchar16* from, const wchar16* to) { return MoveFileExW(from, to, 0); }
static WINAPI BOOL CopyFileW(const wchar16* from, const wchar16* to, BOOL fail_exists) {
  char a[300], b[300];
  wfpath16(from, a, (int)sizeof(a));
  wfpath16(to, b, (int)sizeof(b));
  if (fail_exists && k_fsize(b) >= 0) {
    wset_lasterr(ERROR_FILE_EXISTS);
    return 0;
  }
  if (!copy_file(a, b)) {
    wset_lasterr(ERROR_FILE_NOT_FOUND);
    return 0;
  }
  return 1;
}
/* Links (CreateHardLinkW, CreateSymbolicLinkW em compat.c e fill.c): o FAT
 * nao tem; vira uma copia do arquivo. O Office Click-to-Run monta a pasta
 * Microsoft Office\root com links para os arquivos baixados em
 * Updates\Download (coluna HardLinkFlags do operations.db); com a recusa
 * (ERROR_NOT_SUPPORTED, 1314) o servico tentava de novo a cada minuto e a
 * instalacao parava depois do download (14/12/2026). Custa o espaco da copia.
 * O alvo relativo do link simbolico conta da pasta do link. Pasta: nao. */
BOOL wfile_link_copy(const wchar16* link, const wchar16* target, int sym, DWORD fl) {
  char a[300], b[300];
  wfpath16(link, a, (int)sizeof(a));
  if (sym && target && target[0] && target[1] != ':' && target[0] != '\\' && target[0] != '/') {
    char* t = wdup16to8(target);
    char rel[600];
    int n = (int)strlen(a);
    while (n > 0 && a[n - 1] != '\\') n--;
    if (!t || n + (int)strlen(t) >= (int)sizeof(rel)) {
      if (t) k_free(t);
      wset_lasterr(ERROR_PATH_NOT_FOUND);
      return 0;
    }
    memcpy(rel, a, (size_t)n);
    strcpy(rel + n, t);
    k_free(t);
    wfpath(rel, b, (int)sizeof(b));
  } else {
    wfpath16(target, b, (int)sizeof(b));
  }
  wlog(sym ? "link simbolico vira copia: " : "link fisico vira copia: ", a);
  wlog("  de ", b);
  if ((sym && (fl & 1)) || dir_exists(b)) {
    wlog("  link de pasta: sem suporte ", b);
    wset_lasterr(ERROR_NOT_SUPPORTED);
    return 0;
  }
  /* O link ja existe como copia do mesmo arquivo (mesmo tamanho): da certo.
   * No Windows o ClickToRun ve que o link existe (ponto de reparse) e nao
   * pede de novo; aqui ele pedia o mesmo link a cada minuto, recebia
   * ERROR_ALREADY_EXISTS e a instalacao parava depois do download (15/12). */
  if (k_fsize(a) >= 0 && k_fsize(b) >= 0 && k_fsize(a) == k_fsize(b)) {
    wlog("  ja e copia do mesmo arquivo: ", a);
    return 1;
  }
  if (k_fsize(a) >= 0 || dir_exists(a)) {
    wset_lasterr(ERROR_ALREADY_EXISTS);
    return 0;
  }
  if (k_fsize(b) < 0) {
    wset_lasterr(ERROR_FILE_NOT_FOUND);
    return 0;
  }
  if (!copy_file(b, a)) {
    wlog("  a copia falhou: ", a);
    wset_lasterr(ERROR_ACCESS_DENIED);
    return 0;
  }
  wprof_touch(a);
  return 1;
}
static WINAPI BOOL CreateDirectoryW(const wchar16* name, void* sa) {
  char p[300];
  int r = k_mkdir(wfpath16(name, p, (int)sizeof(p)));
  (void)sa;
  wprof_touch(p);
  if (is_lock_path(p)) wlog(r == 0 ? "trava pega: " : r == 1 ? "trava ocupada: " : "trava: mkdir falhou ", p);
  if (r != 0 && r != 1 && dir_exists(p)) r = 1;
  if (r == 1) {
    wset_lasterr(ERROR_ALREADY_EXISTS);
    return 0;
  }
  if (r != 0) {
    wset_lasterr(ERROR_PATH_NOT_FOUND);
    return 0;
  }
  return 1;
}
static WINAPI BOOL CreateDirectoryA(const char* name, void* sa) {
  char p[300];
  int r = k_mkdir(wfpath(name, p, (int)sizeof(p)));
  (void)sa;
  if (r != 0 && r != 1 && dir_exists(p)) r = 1;
  if (wine_debug) wlog(r == 0 ? "CreateDirectoryA " : r == 1 ? "CreateDirectoryA (ja existe) " : "CreateDirectoryA (falhou) ", p);
  if (r == 1) wset_lasterr(ERROR_ALREADY_EXISTS);
  else if (r) wset_lasterr(ERROR_PATH_NOT_FOUND);
  if (is_lock_path(p)) wlog(r == 0 ? "trava pega: " : r == 1 ? "trava ocupada: " : "trava: mkdir falhou ", p);
  return r == 0;
}
static WINAPI BOOL RemoveDirectoryW(const wchar16* name) {
  char p[300];
  int r = k_rmdir(wfpath16(name, p, (int)sizeof(p)));
  lockt_set(p, 0);
  /* nao existe (-1) e nao vazia (-2) sao respostas normais (rimraf, limpeza
   * de pastas do Claude Code): so o resto vai para a serial */
  if (r && r != -1 && r != -2) wlog("RemoveDirectory falhou: ", p);
  else if (!r && is_lock_path(p)) wlog("trava solta: ", p);
  if (r) wset_lasterr(r == -2 ? 145u /* DIR_NOT_EMPTY */ : r == -3 ? 267u /* DIRECTORY */ : r == -1 ? (parent_is_dir(p) ? ERROR_FILE_NOT_FOUND : ERROR_PATH_NOT_FOUND) : ERROR_ACCESS_DENIED);
  return r == 0;
}

/* ---------- FindFirstFile ---------- */
struct find_dataw {
  DWORD attrs;
  uint64_t ctime, atime, mtime;
  DWORD size_high, size_low, res0, res1;
  wchar16 name[260];
  wchar16 alt[14];
} __attribute__((packed));

static int wild(const char* pat, const char* s) {
  for (; *pat; pat++, s++) {
    if (*pat == '*') {
      for (pat++;; s++) {
        if (wild(pat, s)) return 1;
        if (!*s) return 0;
      }
    }
    if (!*s) return 0;
    if (*pat != '?') {
      char a = *pat, b = *s;
      if (a >= 'a' && a <= 'z') a = (char)(a - 32);
      if (b >= 'a' && b <= 'z') b = (char)(b - 32);
      if (a != b) return 0;
    }
  }
  return *s == 0;
}

/* Os itens vem do k_dir_long: nome longo inteiro (o k_dir cortava em 31 e
 * devolvia o apelido NOME~1; o Chromium lista as pastas do cache, com GUID de
 * 36 caracteres, e procura pelo nome que criou). */
static int find_fill(struct wobj* f, struct find_dataw* d) {
  struct k_direntl* ents = (struct k_direntl*)f->data;
  const char* pat = (const char*)f->p2;
  while (f->pos < f->size) {
    struct k_direntl* e = &ents[f->pos++];
    int n;
    if (!wild(pat, e->name)) continue;
    memset(d, 0, sizeof(*d));
    d->attrs = e->dir ? ATTR_DIR : ATTR_ARCHIVE;
    d->ctime = d->atime = d->mtime = fat_to_filetime(e->date, e->time);
    if (!d->mtime || d->mtime > wfiletime_now()) d->ctime = d->atime = d->mtime = wfiletime_now();
    d->size_low = e->size;
    n = wutf8_to_16(e->name, -1, d->name, 259);
    d->name[n] = 0;
    if (wine_debug >= 2 && strlen(e->name) > 31) {
      static volatile int said;
      if (__sync_add_and_fetch(&said, 1) <= 5) wlog("FindFirstFile: nome longo ", e->name);
    }
    return 1;
  }
  return 0;
}

int wfind_next(struct wobj* f, void* d) { return find_fill(f, (struct find_dataw*)d); }

static WINAPI HANDLE FindFirstFileW(const wchar16* spec, struct find_dataw* d) {
  char p[300];
  char* slash;
  const char* pat;
  struct wobj* f;
  struct k_direntl* ents;
  int n, max = 512;
  wfpath16(spec, p, (int)sizeof(p));
  fs_trace("amostra FindFirstFile ", p);
  slash = strrchr(p, '\\');
  if (slash) {
    pat = slash + 1;
    *slash = 0;
  } else {
    pat = p;
  }
  f = wobj_new(OBJ_FIND);
  if (!f) return INVALID_HANDLE_VALUE;
  f->p2 = sdup(*pat ? pat : "*");
  {
    char dir[300];
    if (slash) {
      strcpy(dir, p);
      if (strlen(dir) == 2 && dir[1] == ':') strcat(dir, "\\");
    } else {
      strcpy(dir, wp()->cwd);
    }
    /* Pasta maior que o buffer (o Code Cache do Chromium tem centenas de
     * arquivos): de novo com 4x, ate as 65536 entradas de uma pasta FAT. */
    for (;;) {
      ents = (struct k_direntl*)k_malloc((unsigned)(sizeof(*ents) * (size_t)max));
      if (!ents) {
        k_free(f->p2);
        k_free(f);
        wset_lasterr(ERROR_NOT_ENOUGH_MEMORY);
        return INVALID_HANDLE_VALUE;
      }
      n = k_dir_long(dir, ents, max);
      if (n < max || max >= 65536) break;
      k_free(ents);
      max *= 4;
    }
    /* Pasta vazia que nao e a raiz: "." e "..", como no Windows. Sem nenhum item
     * o FindFirstFile falha, e o opendir do busybox-w32 (find, rm -rf) tomava a
     * pasta vazia por erro. */
    if (n <= 0 && strlen(dir) > 3 && dir_exists(dir)) {
      memset(ents, 0, sizeof(*ents) * 2);
      strcpy(ents[0].name, ".");
      strcpy(ents[1].name, "..");
      ents[0].dir = ents[1].dir = 1;
      n = 2;
    }
  }
  if (n < 0) {
    k_free(ents);
    k_free(f->p2);
    k_free(f);
    wset_lasterr(ERROR_PATH_NOT_FOUND);
    return INVALID_HANDLE_VALUE;
  }
  if (n < max) { /* guarda so o que a pasta tem (eram 137 KB para 10 arquivos) */
    struct k_direntl* e2 = (struct k_direntl*)wheap_alloc(sizeof(*ents) * (size_t)(n ? n : 1));
    if (e2) {
      memcpy(e2, ents, sizeof(*ents) * (size_t)n);
      k_free(ents);
      ents = e2;
    }
  }
  f->data = (uint8_t*)ents;
  f->size = (uint32_t)n;
  f->pos = 0;
  if (!find_fill(f, d)) {
    wfile_close(f);
    k_free(f);
    wset_lasterr(ERROR_FILE_NOT_FOUND);
    return INVALID_HANDLE_VALUE;
  }
  return wh_new(f);
}
static WINAPI HANDLE FindFirstFileExW(const wchar16* spec, int lvl, struct find_dataw* d, int op, void* flt,
                                      DWORD fl) {
  (void)lvl; (void)op; (void)flt; (void)fl;
  return FindFirstFileW(spec, d);
}
static WINAPI BOOL FindNextFileW(HANDLE h, struct find_dataw* d) {
  struct wobj* f = wh_get(h, OBJ_FIND);
  if (!f) {
    wset_lasterr(ERROR_INVALID_HANDLE);
    return 0;
  }
  if (!find_fill(f, d)) {
    wset_lasterr(ERROR_NO_MORE_FILES);
    return 0;
  }
  return 1;
}
static WINAPI BOOL FindClose(HANDLE h) { return wh_close(h); }

/* ---------- pastas conhecidas ---------- */
static DWORD put16(const char* s, wchar16* buf, DWORD n) {
  int len = wutf8_to_16(s, -1, 0, 0);
  if ((DWORD)len + 1 > n) return (DWORD)len + 1;
  wutf8_to_16(s, -1, buf, len);
  buf[len] = 0;
  return (DWORD)len;
}
static DWORD put8(const char* s, char* buf, DWORD n) {
  DWORD len = (DWORD)strlen(s);
  if (len + 1 > n) return len + 1;
  memcpy(buf, s, len + 1);
  return len;
}
static WINAPI DWORD GetCurrentDirectoryW(DWORD n, wchar16* buf) { return put16(wp()->cwd, buf, n); }
static WINAPI DWORD GetCurrentDirectoryA(DWORD n, char* buf) { return put8(wp()->cwd, buf, n); }
static WINAPI BOOL SetCurrentDirectoryW(const wchar16* name) {
  char p[300];
  struct wproc* pr = wp();
  wfpath16(name, p, (int)sizeof(p));
  if (wstat(p, 0) != 2) {
    wset_lasterr(ERROR_PATH_NOT_FOUND);
    return 0;
  }
  strncpy(pr->cwd, p, sizeof(pr->cwd) - 1);
  k_chdir(p);
  return 1;
}
static void full_path(const char* in, char* out, int max) {
  char p[300];
  wpath(in, p, (int)sizeof(p));
  if (p[0] && p[1] == ':') {
    strncpy(out, p, (size_t)max - 1);
    out[max - 1] = 0;
    if (!out[2] && max > 4) strcat(out, "\\");
    return;
  }
  {
    const char* cwd = wp()->cwd;
    int n;
    if (p[0] == '\\') {
      out[0] = cwd[0];
      out[1] = ':';
      out[2] = 0;
    } else {
      strncpy(out, cwd, (size_t)max - 1);
      out[max - 1] = 0;
      n = (int)strlen(out);
      if (n && out[n - 1] != '\\' && n < max - 1) strcat(out, "\\");
    }
    strncat(out, p, (size_t)max - strlen(out) - 1);
  }
}
static WINAPI DWORD GetFullPathNameW(const wchar16* name, DWORD n, wchar16* buf, wchar16** file) {
  char in[300], out[400];
  int len = wutf16_to_8(name, -1, in, (int)sizeof(in) - 1);
  DWORD r;
  in[len] = 0;
  full_path(in, out, (int)sizeof(out));
  r = put16(out, buf, n);
  if (file && r < n) {
    wchar16* q;
    *file = 0;
    for (q = buf; *q; q++)
      if (*q == '\\' && q[1]) *file = q + 1;
  }
  return r;
}
static WINAPI DWORD GetFullPathNameA(const char* name, DWORD n, char* buf, char** file) {
  char out[400];
  DWORD r;
  full_path(name, out, (int)sizeof(out));
  r = put8(out, buf, n);
  if (file && r < n) {
    char* q = strrchr(buf, '\\');
    *file = q && q[1] ? q + 1 : 0;
  }
  return r;
}
static WINAPI DWORD GetLongPathNameW(const wchar16* s, wchar16* buf, DWORD n) {
  DWORD len = (DWORD)wstrlen16(s);
  if (len + 1 > n) return len + 1;
  memcpy(buf, s, (len + 1) * 2);
  return len;
}

/* Pastas do "Windows" dentro do SODOS: D:\WINE\... (criadas quando pedidas). */
#define WINE_ROOT "D:\\WINE"
void wensure_dir(const char* path);
static void ensure_dir(const char* path) { wensure_dir(path); }
void wensure_dir(const char* path) {
  /* a ultima pasta garantida: extrair um pacote pede a mesma milhares de vezes */
  static char last[260];
  static volatile int last_lock;
  char tmp[260];
  int i, same;
  wglock(&last_lock);
  same = wstreq(last, path);
  if (!same) {
    strncpy(last, path, sizeof(last) - 1);
    last[sizeof(last) - 1] = 0;
  }
  wgunlock(&last_lock);
  if (same) return;
  for (i = 3; path[i]; i++) {
    if (path[i] == '\\') {
      memcpy(tmp, path, (size_t)i);
      tmp[i] = 0;
      k_mkdir(tmp);
    }
  }
  k_mkdir(path);
}
const char* wine_dir(const char* rel) {
  /* um buffer por thread nao vale a pena: quem chama copia na hora */
  static char buf[4][160];
  static int k;
  char* b = buf[k++ & 3];
  static const char app[] = "USERS\\SODOS\\APPDATA";
  char alt[96];
  int n;
  /* SET WINEAPPDATA=Z:\WINEAPP: o AppData (Roaming e Local) do perfil vai
   * para outra pasta. Para testes no ramdisk Z:: o Chromium grava o cache
   * HTTP la, e no D: (ATA por PIO, com o BKL) cada gravacao parava o WIN. */
  if (rel && !strncmp(rel, app, sizeof(app) - 1) && (rel[sizeof(app) - 1] == 0 || rel[sizeof(app) - 1] == '\\') &&
      (n = k_getenv("WINEAPPDATA", alt, (int)sizeof(alt))) > 0 && n < (int)sizeof(alt)) {
    alt[n] = 0;
    while (n > 0 && alt[n - 1] == '\\') alt[--n] = 0;
    strcpy(b, alt);
    strcat(b, rel + sizeof(app) - 1);
    ensure_dir(b);
    return b;
  }
  strcpy(b, WINE_ROOT);
  if (rel && *rel) {
    strcat(b, "\\");
    strcat(b, rel);
  }
  ensure_dir(b);
  return b;
}
static WINAPI DWORD GetTempPathW(DWORD n, wchar16* buf) {
  char p[200];
  strcpy(p, wine_dir("TEMP"));
  strcat(p, "\\");
  return put16(p, buf, n);
}
static WINAPI DWORD GetTempPathA(DWORD n, char* buf) {
  char p[200];
  strcpy(p, wine_dir("TEMP"));
  strcat(p, "\\");
  return put8(p, buf, n);
}
static WINAPI DWORD GetTempFileNameW(const wchar16* dir, const wchar16* pre, DWORD uniq, wchar16* out) {
  char d[300], name[340];
  static unsigned seq;
  unsigned u = uniq ? uniq : (k_ms() ^ (++seq * 7919u)) & 0xFFFF;
  static const char hex[] = "0123456789ABCDEF";
  int n;
  (void)pre;
  wpath16(dir, d, (int)sizeof(d));
  strcpy(name, d);
  n = (int)strlen(name);
  if (n && name[n - 1] != '\\') name[n++] = '\\';
  name[n++] = 'T';
  name[n++] = 'M';
  name[n++] = 'P';
  name[n++] = hex[(u >> 12) & 15];
  name[n++] = hex[(u >> 8) & 15];
  name[n++] = hex[(u >> 4) & 15];
  name[n++] = hex[u & 15];
  strcpy(name + n, ".TMP");
  if (!uniq) wsave(name, "", 0);
  put16(name, out, 260);
  return u ? u : 1;
}
/* O msvcr80/msvcr90 compara a propria pasta com a de sistema no DllMain e, se
 * forem iguais, da R6034 sem olhar mais nada: no Windows ele so vale no
 * WinSxS. Aqui nao ha WinSxS e os instaladores (Firebird 2.5) o poem no
 * SYSTEM32, de onde o fbclient.dll o usa (IBOConsole e os Delphi com
 * Firebird). So para ele, a pasta de sistema e outra. */
static WINAPI DWORD GetSystemDirectoryW(wchar16* buf, DWORD n) {
  struct wmod* who = pe_from_addr((uint64_t)(uintptr_t)__builtin_return_address(0));
  if (who && !who->builtin && (strncmp(who->name, "msvcr8", 6) == 0 || strncmp(who->name, "msvcr9", 6) == 0))
    return put16(WINE_ROOT "\\SYSTEM", buf, n);
  return put16(wine_dir("SYSTEM32"), buf, n);
}
static WINAPI DWORD GetSystemDirectoryA(char* buf, DWORD n) { return put8(wine_dir("SYSTEM32"), buf, n); }
/* SysWOW64: com o IsWow64Process verdadeiro nos EXEs de 32 bits, o Inno
 * Setup quer a pasta ({syswow64}: "Cannot expand syswow64 constant" no
 * Firebird x64). As DLLs de 32 bits vao para ela; o pe.c procura ali
 * primeiro no WINE32. */
static WINAPI DWORD GetSystemWow64DirectoryW(wchar16* buf, DWORD n) {
  wensure_dir(wine_dir("SYSWOW64"));
  return put16(wine_dir("SYSWOW64"), buf, n);
}
static WINAPI DWORD GetSystemWow64DirectoryA(char* buf, DWORD n) {
  wensure_dir(wine_dir("SYSWOW64"));
  return put8(wine_dir("SYSWOW64"), buf, n);
}
static WINAPI DWORD GetWindowsDirectoryW(wchar16* buf, DWORD n) { return put16(WINE_ROOT, buf, n); }
static WINAPI DWORD GetSystemWindowsDirectoryW(wchar16* buf, DWORD n) { return put16(WINE_ROOT, buf, n); }
static WINAPI DWORD GetDriveTypeW(const wchar16* root) {
  (void)root;
  return 3; /* DRIVE_FIXED */
}
static WINAPI DWORD GetLogicalDrives(void) { return k_drive_mask(); }
static WINAPI BOOL GetDiskFreeSpaceExW(const wchar16* dir, uint64_t* avail, uint64_t* total, uint64_t* freeb) {
  unsigned t = 0, f = 0;
  char p[300];
  wpath16(dir, p, (int)sizeof(p));
  if (k_dfree(p[0] && p[1] == ':' ? p[0] : wp()->cwd[0], &t, &f) < 0) {
    t = 64u << 20;
    f = 32u << 20;
  }
  if (avail) *avail = (uint64_t)f * 1024;
  if (total) *total = (uint64_t)t * 1024;
  if (freeb) *freeb = (uint64_t)f * 1024;
  return 1;
}
static WINAPI BOOL GetVolumeInformationW(const wchar16* root, wchar16* name, DWORD nn, DWORD* serial, DWORD* maxc,
                                         DWORD* flags, wchar16* fs, DWORD nfs) {
  (void)root;
  if (name && nn) put16("SODOS", name, nn);
  if (serial) *serial = 0x50D05;
  if (maxc) *maxc = 255;
  if (flags) *flags = 3;
  if (fs && nfs) put16("FAT32", fs, nfs);
  return 1;
}
static WINAPI DWORD GetFinalPathNameByHandleW(HANDLE h, wchar16* buf, DWORD n, DWORD fl) {
  struct wobj* f = wh_get(h, OBJ_FILE);
  char p[320];
  (void)fl;
  if (!f || !f->path) {
    wset_lasterr(ERROR_INVALID_HANDLE);
    return 0;
  }
  strcpy(p, "\\\\?\\");
  strcat(p, f->path);
  return put16(p, buf, n);
}

#define S(n) {#n, (void*)n}

/* ---------- NtSetInformationFile: o que o libuv (Node) usa ----------
 * unlink = abrir com DELETE + FileDisposition(Ex) + fechar; ftruncate =
 * FileEndOfFile; rename por handle = FileRename(Ex). Devolve NTSTATUS. */
#define STATUS_NOT_SUPPORTED_ ((long)0xC00000BB)
long wfile_setinfo(HANDLE h, int cls, const void* buf, DWORD len) {
  struct wobj* f = wh_get(h, OBJ_FILE);
  const uint8_t* b = (const uint8_t*)buf;
  if (!f) return (long)0xC0000008; /* STATUS_INVALID_HANDLE */
  if (wine_debug && f->path && is_lock_path(f->path)) wlogx("  trava: SetInformation classe ", (uint64_t)cls);
  switch (cls) {
    case 4: /* FileBasicInformation: tempos/atributos (o FAT daqui nao guarda) */
    case 19: /* FileAllocationInformation */
    case 14: /* FilePositionInformation */
      if (cls == 14 && len >= 8) f->pos = *(const uint64_t*)b;
      /* LastWriteTime (0 e -1 = nao muda): so as travas guardam, wpath_time */
      if (cls == 4 && len >= 24 && f->path && *(const int64_t*)(b + 16) > 0) lockt_set(f->path, *(const uint64_t*)(b + 16));
      return 0;
    case 13: /* FileDispositionInformation: BOOLEAN DeleteFile */
    case 64: { /* FileDispositionInformationEx: flags (1 = DELETE) */
      int del;
      if (len < (cls == 13 ? 1u : 4u)) return (long)0xC0000004;
      del = cls == 13 ? b[0] != 0 : (*(const DWORD*)b & 1) != 0;
      /* Pasta com algo dentro: o Windows recusa ja aqui (o Zig/Bun do Claude
       * Code faz rmdir assim e espera DirNotEmpty). Aceitar e falhar so no
       * fechamento deixava o programa achando que apagou, e a serial com
       * "pasta nao removida ao fechar" para cada pasta de projeto. */
      if (del && f->is_dir && f->path && !dir_is_empty(f->path)) return (long)0xC0000101; /* DIRECTORY_NOT_EMPTY */
      if (del) f->u2 |= 1; else f->u2 &= ~1ull;
      return 0;
    }
    case 20: { /* FileEndOfFileInformation */
      uint64_t n, keep = f->pos;
      if (len < 8) return (long)0xC0000004;
      n = *(const uint64_t*)b;
      if (!f->writable) return (long)0xC0000022; /* ACCESS_DENIED */
      f->pos = n;
      if (!SetEndOfFile(h)) {
        f->pos = keep;
        return (long)0xC000007F; /* DISK_FULL */
      }
      f->pos = keep;
      return 0;
    }
    case 10: /* FileRenameInformation: {BOOLEAN Replace; HANDLE Root; ULONG Len; WCHAR Name[]} */
    case 65: { /* FileRenameInformationEx: Flags (1 = REPLACE_IF_EXISTS) */
      DWORD nl, fl;
      wchar16 name[300];
      char to[300];
      if (len < 20) return (long)0xC0000004;
      nl = *(const DWORD*)(b + 16) / 2;
      if (nl >= 299 || !f->path) return (long)0xC000000D; /* INVALID_PARAMETER */
      memcpy(name, b + 20, nl * 2);
      name[nl] = 0;
      fl = cls == 10 ? (b[0] ? 1u : 0u) : (*(const DWORD*)b & 1u);
      wfile_flush(f);
      wpath16(name, to, (int)sizeof(to));
      {
        wchar16* from = wdup8to16(f->path);
        BOOL ok = from && MoveFileExW(from, name, fl & 1u);
        DWORD e = wget_lasterr();
        k_free(from);
        if (!ok)
          return e == ERROR_ALREADY_EXISTS ? (long)0xC0000035   /* OBJECT_NAME_COLLISION */
                 : e == ERROR_FILE_NOT_FOUND ? (long)0xC0000034 /* OBJECT_NAME_NOT_FOUND */
                 : e == ERROR_PATH_NOT_FOUND ? (long)0xC000003A /* OBJECT_PATH_NOT_FOUND */
                 : e == 17u ? (long)0xC00000D4                  /* NOT_SAME_DEVICE */
                            : (long)0xC0000022;                 /* ACCESS_DENIED */
      }
      {
        char* np = sdup(to);
        if (np) {
          k_free(f->path);
          f->path = np;
        }
      }
      if (wine_debug >= 2) wlog("renomeado por handle: ", to);
      return 0;
    }
  }
  if (wine_debug) wlogx("NtSetInformationFile: classe nao suportada ", (uint64_t)cls);
  return (long)0xC0000003; /* STATUS_INVALID_INFO_CLASS */
}

const struct wine_sym file_syms[] = {
    S(CreateFileA), S(CreateFileW), S(ReadFile), S(WriteFile), S(WriteConsoleA), S(WriteConsoleW),
    S(SetFilePointerEx), S(SetFilePointer), S(GetFileSizeEx), S(GetFileSize), S(SetEndOfFile),
    S(FlushFileBuffers), S(GetFileType), S(LockFileEx), S(UnlockFileEx), S(GetFileAttributesA),
    S(GetFileAttributesW), S(GetFileAttributesExW), S(CreateFile2), S(SetFileAttributesW),
    S(GetFileInformationByHandle), S(GetFileInformationByHandleEx), S(GetFileTime), S(SetFileTime),
    S(DeleteFileW), S(DeleteFileA), S(MoveFileExW), S(MoveFileW), S(CopyFileW), S(CreateDirectoryW),
    S(CreateDirectoryA), S(RemoveDirectoryW), S(FindFirstFileW), S(FindFirstFileExW),
    S(FindNextFileW), S(FindClose), S(GetCurrentDirectoryW), S(GetCurrentDirectoryA),
    S(SetCurrentDirectoryW), S(GetFullPathNameW), S(GetFullPathNameA), S(GetLongPathNameW),
    S(GetTempPathW), S(GetTempPathA), S(GetTempFileNameW), S(GetSystemDirectoryW),
    S(GetSystemDirectoryA), S(GetSystemWow64DirectoryW), S(GetSystemWow64DirectoryA), S(GetWindowsDirectoryW), S(GetSystemWindowsDirectoryW), S(GetDriveTypeW),
    S(GetLogicalDrives), S(GetDiskFreeSpaceExW), S(GetVolumeInformationW),
    S(GetFinalPathNameByHandleW),
    {0, 0}};
