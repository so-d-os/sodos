/* picker.c - dialogos de escolher pasta/arquivo do Windows pelo Explorer do
 * SODOS.
 *
 * O Claude Desktop (Electron) abre "Choose folder" com IFileOpenDialog
 * (CoCreateInstance de CLSID_FileOpenDialog, FOS_PICKFOLDERS) numa thread;
 * programas antigos usam SHBrowseForFolder. Antes os dois devolviam
 * "cancelado" (ou "classe nao registrada") e o botao nao fazia nada.
 *
 * Agora: a thread deixa o pedido aqui, a tarefa principal do processo (laco
 * do main.c, wpick_world_service: so ela pode abrir programa no WIN) abre
 *   D:\EXPLORER.EXE "/PICK|Z:\PICKn.TXT|pasta inicial|titulo"
 * e a thread espera o arquivo de resposta: "OK <pasta>\n" ou "CANCEL\n".
 * Abrir com FOS_ALLOWMULTISELECT / OFN_ALLOWMULTISELECT (o "Enviar arquivos"
 * do Google Drive no Chrome) pede "|MULTI" e le os outros nas linhas
 * "MAIS <caminho>" ate o "FIM" (utils/explorer.c).
 *
 * Objetos COM (comobj generico de winrt.c, a vtable diz o metodo):
 *   FileOpenDialog  IUnknown 0-2, IModalWindow 3 Show, IFileDialog 4-26,
 *                   IFileOpenDialog 27 GetResults, 28 GetSelectedItems
 *   ShellItem       3 BindToHandler, 4 GetParent, 5 GetDisplayName,
 *                   6 GetAttributes, 7 Compare
 *   ShellItemArray  7 GetCount, 8 GetItemAt
 */
#include <so.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "wine_int.h"
#include "winrt.h"

int k_win_launch_arg(const char* exe, const char* arg);

#define ERROR_CANCELLED_HR ((long)0x800704C7)
#define FOS_PICKFOLDERS 0x20u

/* ---------- pedido para a tarefa principal ---------- */
static volatile int pk_lock;
static struct wproc* pk_owner;   /* processo que tem o pedido (0 = livre) */
static char pk_arg[1800];
static volatile int pk_state;    /* 0 livre, 1 pedido, 2 aberto, 3 falhou */
static volatile int pk_seq;

static void pk_take(void) {
  wglock(&pk_lock);
}
static void pk_give(void) { wgunlock(&pk_lock); }

/* Na tarefa principal (main.c). O WIN guarda so ~192 bytes de argumento por
 * programa: pedido maior vai num arquivo e o Explorer recebe "@arquivo" (ele
 * le e apaga). */
void wpick_world_service(void) {
  char a[1800], af[40];
  const char* arg = a;
  if (pk_owner != wp() || pk_state != 1) return;
  pk_take();
  strcpy(a, pk_arg);
  pk_give();
  af[0] = 0;
  if (strlen(a) > 180) {
    snprintf(af, sizeof(af), "@Z:\\PKA%u.TXT", (unsigned)(k_ms() % 1000000u));
    if (k_fsave(af + 1, a, (int)strlen(a)) >= 0) arg = af;
    else af[0] = 0;
  }
  if (k_win_launch_arg("D:\\EXPLORER.EXE", arg) == 0) {
    pk_state = 2;
    wlog("Dialogo do Explorer aberto ", a);
  } else {
    /* o WIN tem um pedido na frente: tenta de novo na proxima volta */
    static int tries;
    if (af[0]) k_fdelete(af + 1);
    if (++tries > 150) {
      tries = 0;
      pk_state = 3;
      wlog("Dialogo do Explorer: o WIN nao abriu o Explorer", 0);
    }
  }
  k_futex_wake(&pk_state, -1);
}

static void san(char* d, const char* s, int max) {
  int i = 0;
  for (; s && *s && i < max - 1; s++) d[i++] = *s == '|' ? ' ' : *s;
  d[i] = 0;
}

/* O Explorer responde no CP850 do FAT; o WINE trabalha em UTF-8. */
static const uint16_t cp850_hi[128] = {
    0xC7, 0xFC, 0xE9, 0xE2, 0xE4, 0xE0, 0xE5, 0xE7, 0xEA, 0xEB, 0xE8, 0xEF, 0xEE, 0xEC, 0xC4, 0xC5,
    0xC9, 0xE6, 0xC6, 0xF4, 0xF6, 0xF2, 0xFB, 0xF9, 0xFF, 0xD6, 0xDC, 0xF8, 0xA3, 0xD8, 0xD7, 0x192,
    0xE1, 0xED, 0xF3, 0xFA, 0xF1, 0xD1, 0xAA, 0xBA, 0xBF, 0xAE, 0xAC, 0xBD, 0xBC, 0xA1, 0xAB, 0xBB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0xC1, 0xC2, 0xC0, 0xA9, 0x2563, 0x2551, 0x2557, 0x255D, 0xA2, 0xA5, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0xE3, 0xC3, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0xA4,
    0xF0, 0xD0, 0xCA, 0xCB, 0xC8, 0x131, 0xCD, 0xCE, 0xCF, 0x2518, 0x250C, 0x2588, 0x2584, 0xA6, 0xCC, 0x2580,
    0xD3, 0xDF, 0xD4, 0xD2, 0xF5, 0xD5, 0xB5, 0xFE, 0xDE, 0xDA, 0xDB, 0xD9, 0xFD, 0xDD, 0xAF, 0xB4,
    0xAD, 0xB1, 0x2017, 0xBE, 0xB6, 0xA7, 0xF7, 0xB8, 0xB0, 0xA8, 0xB7, 0xB9, 0xB3, 0xB2, 0x25A0, 0xA0};
static void cp850_to_u8(const char* s, char* out, int max) {
  int o = 0;
  for (; *s && o < max - 4; s++) {
    unsigned c = (unsigned char)*s;
    unsigned u = c < 0x80 ? c : cp850_hi[c - 0x80];
    if (u < 0x80) {
      out[o++] = (char)u;
    } else if (u < 0x800) {
      out[o++] = (char)(0xC0 | (u >> 6));
      out[o++] = (char)(0x80 | (u & 0x3F));
    } else {
      out[o++] = (char)(0xE0 | (u >> 12));
      out[o++] = (char)(0x80 | ((u >> 6) & 0x3F));
      out[o++] = (char)(0x80 | (u & 0x3F));
    }
  }
  out[o] = 0;
}

/* Linhas "MAIS <caminho>" da resposta (CP850) -> caminhos em UTF-8 separados
 * por '\n' (k_free). 0 = nenhuma. */
static char* more_lines(const char* b) {
  const char* p;
  char* r;
  int o = 0, cap = (int)strlen(b) * 3 + 1;
  if (!strstr(b, "\nMAIS ")) return 0;
  r = (char*)k_malloc((unsigned)cap);
  if (!r) return 0;
  r[0] = 0;
  for (p = strstr(b, "\nMAIS "); p; p = strstr(p, "\nMAIS ")) {
    char one[300];
    int k = 0;
    p += 6;
    while (p[k] && p[k] != '\n' && k < (int)sizeof(one) - 1) {
      one[k] = p[k];
      k++;
    }
    one[k] = 0;
    p += k;
    if (!k) continue;
    if (o) r[o++] = '\n';
    cp850_to_u8(one, r + o, cap - o);
    o += (int)strlen(r + o);
  }
  if (!o) {
    k_free(r);
    return 0;
  }
  return r;
}

/* Abre o Explorer como dialogo e espera. mode: "PICK" (pasta), "OPEN" ou
 * "SAVE" (arquivo; filters "Rotulo=*.a,*.b;..." e o nome sugerido). 1 =
 * escolheu (out; *flt = o filtro escolhido, a partir de 0). multi (so OPEN):
 * o Explorer deixa marcar varios; o primeiro vem em out e os outros em *more
 * (UTF-8, um por linha, k_free; 0 = so um). */
int wpick_run(const char* mode, const char* title, const char* init, const char* filters, const char* fname,
              char* out, int max, int* flt, int multi, char** more) {
  struct wproc* p = wp();
  char res[64], t[80], in[300], nm[300];
  int seq, n, got = 0;
  uint64_t t0;
  out[0] = 0;
  if (more) *more = 0;
  /* um dialogo por vez no sistema todo (o WIN so guarda um pedido) */
  for (;;) {
    pk_take();
    if (!pk_owner) break;
    pk_give();
    k_futex_wait(&pk_state, pk_state, 100);
  }
  seq = __sync_add_and_fetch(&pk_seq, 1);
  snprintf(res, sizeof(res), "Z:\\PICK%u.TXT", (unsigned)(seq + (int)(k_ms() % 100000u) * 7));
  k_fdelete(res);
  san(t, title && title[0] ? title : mode[0] == 'S' ? "Salvar como" : mode[0] == 'O' ? "Abrir" : "Selecionar pasta",
      (int)sizeof(t));
  san(in, init ? init : "", (int)sizeof(in));
  if (mode[0] == 'P') {
    snprintf(pk_arg, sizeof(pk_arg), "/PICK|%s|%s|%s", res, in, t);
  } else {
    san(nm, fname ? fname : "", (int)sizeof(nm));
    snprintf(pk_arg, sizeof(pk_arg), "/%s|%s|%s|%s|%s|%s%s", mode, res, in, t,
             filters && filters[0] ? filters : "Todos os arquivos (*.*)=*.*", nm,
             multi && mode[0] == 'O' ? "|MULTI" : "");
  }
  pk_owner = p;
  pk_state = 1;
  pk_give();
  /* a tarefa principal abre; depois o usuario escolhe (sem limite curto:
   * e um dialogo; 30 min para nao prender a thread para sempre se o
   * Explorer morrer) */
  t0 = wnow_ms();
  while (pk_state == 1 && wnow_ms() - t0 < 10000) k_futex_wait(&pk_state, 1, 50);
  if (pk_state == 2) {
    for (;;) {
      n = k_fsize(res);
      if (n > 0) {
        /* com varios arquivos a resposta passa de 600 bytes */
        char* b = n < 4 * 1024 * 1024 ? (char*)k_malloc((unsigned)n + 1) : 0;
        int done = 0;
        if (b && k_fread(res, 0, b, n) == n) {
          b[n] = 0;
          /* "OK caminho\n" (pasta), "OK caminho\nFILTRO n\nEXTRA n\n" ou,
           * com varios, o mesmo + "MAIS caminho\n"... + "FIM\n" */
          if (b[n - 1] == '\n' && (!strstr(b, "\nMAIS ") || (n >= 5 && !strcmp(b + n - 5, "\nFIM\n")))) {
            char* f = strstr(b, "\nFILTRO ");
            char* m = more ? more_lines(b) : 0;
            char* e = strchr(b, '\n');
            if (e) *e = 0;
            if (b[0] == 'O' && b[1] == 'K' && b[2] == ' ') {
              cp850_to_u8(b + 3, out, max);
              got = out[0] != 0;
              if (flt) *flt = f ? atoi(f + 8) : 0;
            }
            if (got && m) *more = m;
            else k_free(m);
            done = 1;
          }
        }
        k_free(b);
        if (done) break;
      }
      if (wnow_ms() - t0 > 30ull * 60 * 1000 || p->exit_req) break;
      k_futex_wait(&p->exit_req, 0, 150);
    }
  }
  k_fdelete(res);
  pk_take();
  pk_owner = 0;
  pk_state = 0;
  pk_give();
  k_futex_wake(&pk_state, -1);
  wlog(got ? "Dialogo do Explorer: escolhido " : "Dialogo do Explorer: cancelado", got ? out : 0);
  if (got && more && *more) wlog("Dialogo do Explorer: e mais ", *more);
  return got;
}

/* Abre o Explorer no modo selecionar pasta e espera. 1 = escolheu (out). */
int wpick_folder(const char* title, const char* init, char* out, int max) {
  return wpick_run("PICK", title, init, 0, 0, out, max, 0, 0, 0);
}

/* Rastro das chamadas aos objetos do seletor (dialogo, lista, itens): so
 * acontecem com um dialogo aberto. "seletor: ShellItem slot 5 a0=...".
 * QueryInterface (slot 0): o Data1 do IID. Ate 400 linhas por processo. */
static volatile int pk_trace_n;
static void pk_trace(struct comobj* self, int slot, const uintptr_t* a) {
  char t[160];
  if (wine_debug < 2 || __sync_fetch_and_add(&pk_trace_n, 1) >= 400) return; /* WINEDEBUG=2 */
  if (slot == 0)
    snprintf(t, sizeof(t), "%s QI %08x", self->name, a[0] ? (unsigned)*(const uint32_t*)a[0] : 0u);
  else
    snprintf(t, sizeof(t), "%s slot %d a0=%llx a1=%llx a2=%llx", self->name, slot, (unsigned long long)a[0],
             (unsigned long long)a[1], (unsigned long long)a[2]);
  wlog("seletor: ", t);
}

/* ---------- IShellItem / IShellItemArray ---------- */
static long item_handler(struct comobj* self, int slot, uintptr_t* a);
static struct comobj* plain_new(const char* name, com_handler h, void* data) {
  struct comobj* o = com_new(name, h, data);
  if (o) o->plain = 1;
  return o;
}
static struct comobj* item_new8(const char* path) {
  wchar16* w = wdup8to16(path ? path : "");
  return plain_new("ShellItem", item_handler, w);
}

/* 1 se path e uma pasta (raiz "D:\" inclusive) */
static int path_is_dir16(const wchar16* path) {
  typedef DWORD(WINAPI * gfa_fn)(const wchar16*);
  gfa_fn gfa = (gfa_fn)builtin_lookup("GetFileAttributesW");
  DWORD at;
  if (!path || !path[0]) return 0;
  if (!gfa) return 1;
  at = gfa(path);
  return at != 0xFFFFFFFFu && (at & 0x10); /* FILE_ATTRIBUTE_DIRECTORY */
}

static long item_handler(struct comobj* self, int slot, uintptr_t* a) {
  const wchar16* path = (const wchar16*)self->data;
  pk_trace(self, slot, a);
  switch (slot) {
    case 5: { /* GetDisplayName(sigdn, LPWSTR*): o caminho em todos os modos */
      wchar16** out = (wchar16**)a[1];
      size_t n = path ? wstrlen16(path) : 0;
      wchar16* d;
      uint32_t sigdn = (uint32_t)a[0];
      const wchar16* src = path;
      if (!out) return E_POINTER;
      if (sigdn == 0 || sigdn == 0x8000100Cu) { /* NORMALDISPLAY, PARENTRELATIVE...: o nome */
        size_t i;
        for (i = n; i > 0; i--)
          if (path[i - 1] == '\\' && i < n) {
            src = path + i;
            break;
          }
        n = wstrlen16(src);
      }
      if (sigdn == 0x80068000u && path) { /* SIGDN_URL: file:///D:/pasta/arq%20x.svg */
        /* O GTK (dialogo nativo) pede assim e faz g_file_new_for_uri: com o
         * caminho puro o Glib::filename_from_uri jogava excecao e o Inkscape
         * fechava ao abrir um arquivo. Fora de [A-Za-z0-9-._~/:] vai %XX do UTF-8. */
        char* u8 = wdup16to8(path);
        size_t k = 0, i, m;
        static const char hx[] = "0123456789ABCDEF";
        if (!u8) return E_OUTOFMEMORY;
        m = strlen(u8);
        d = (wchar16*)wheap_alloc((8 + m * 3 + 1) * 2);
        if (!d) {
          k_free(u8);
          return E_OUTOFMEMORY;
        }
        for (i = 0; i < 8; i++) d[k++] = (wchar16) "file:///"[i];
        for (i = 0; i < m; i++) {
          unsigned char c = (unsigned char)u8[i];
          if (c == '\\') c = '/';
          if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
              c == '_' || c == '~' || c == '/' || c == ':') {
            d[k++] = c;
          } else {
            d[k++] = '%';
            d[k++] = (wchar16)hx[c >> 4];
            d[k++] = (wchar16)hx[c & 15];
          }
        }
        d[k] = 0;
        k_free(u8);
        *out = d;
        return S_OK;
      }
      d = (wchar16*)wheap_alloc((n + 1) * 2);
      if (!d) return E_OUTOFMEMORY;
      memcpy(d, src, n * 2);
      d[n] = 0;
      *out = d;
      return S_OK;
    }
    case 6: { /* GetAttributes(mask, *attrs) */
      /* Pasta so se for pasta: antes todo item dizia SFGAO_FOLDER, ate o
       * .png escolhido no "Anexar" do WinRAR. FILESYSTEM vale para os dois. */
      uint32_t at = 0x40000000u | (path_is_dir16(path) ? 0x20000000u | 0x00400000u : 0); /* FILESYSTEM|FOLDER|FILESYSANCESTOR */
      if (a[1]) *(uint32_t*)a[1] = at & (uint32_t)a[0];
      return S_OK;
    }
    case 4: { /* GetParent */
      char* s = wdup16to8(path);
      int l;
      if (!s) return E_OUTOFMEMORY;
      l = (int)strlen(s);
      while (l > 3 && s[l - 1] != '\\') l--;
      if (l > 3) l--;
      s[l] = 0;
      *(void**)a[0] = item_new8(s);
      k_free(s);
      return S_OK;
    }
    case 7: { /* Compare(other, hint, *order) */
      struct comobj* o = (struct comobj*)a[0];
      const wchar16* q = o ? (const wchar16*)o->data : 0;
      int same = q && path && wstrlen16(q) == wstrlen16(path) && !memcmp(q, path, wstrlen16(q) * 2);
      if (a[2]) *(int*)a[2] = same ? 0 : 1;
      return same ? S_OK : 1;
    }
    case 3: /* BindToHandler: sem pastas virtuais */
      if (a[3]) *(void**)a[3] = 0;
      return (long)0x80004002;
  }
  return E_NOTIMPL;
}

/* IShellItemArray: os itens escolhidos (varios no Abrir com
 * FOS_ALLOWMULTISELECT: o "enviar arquivos" do Google Drive no Chrome) */
struct iarr {
  int n;
  struct comobj* it[1];
};
static long array_handler(struct comobj* self, int slot, uintptr_t* a);

/* first + os caminhos de more (um por linha) */
static struct comobj* array_new8(const char* first, const char* more) {
  struct iarr* r;
  const char* p;
  int n = 1;
  for (p = more; p && *p; p++)
    if (*p == '\n') n++;
  if (more && more[0]) n++;
  r = (struct iarr*)wzalloc(sizeof(*r) + sizeof(struct comobj*) * (size_t)n);
  if (!r) return 0;
  r->it[r->n++] = item_new8(first);
  for (p = more; p && *p && r->n < n;) {
    char one[300];
    int k = 0;
    while (p[k] && p[k] != '\n' && k < (int)sizeof(one) - 1) {
      one[k] = p[k];
      k++;
    }
    one[k] = 0;
    p += k;
    if (*p == '\n') p++;
    if (k) r->it[r->n++] = item_new8(one);
  }
  return plain_new("ShellItemArray", array_handler, r);
}

static long array_handler(struct comobj* self, int slot, uintptr_t* a) {
  struct iarr* r = (struct iarr*)self->data;
  pk_trace(self, slot, a);
  switch (slot) {
    case 7: /* GetCount */
      *(DWORD*)a[0] = r ? (DWORD)r->n : 0;
      return S_OK;
    case 8: /* GetItemAt(i, IShellItem**) */
      if (!r || a[0] >= (uintptr_t)r->n || !r->it[a[0]]) return E_FAIL;
      __sync_fetch_and_add(&r->it[a[0]]->refs, 1);
      *(void**)a[1] = r->it[a[0]];
      return S_OK;
    case 6: { /* GetAttributes(SIATTRIBFLAGS_AND=1/OR=2, mask, *attrs): de todos os itens */
      uint32_t acc = a[0] == 2 ? 0 : 0xFFFFFFFFu;
      int i;
      for (i = 0; r && i < r->n; i++) {
        const wchar16* p = r->it[i] ? (const wchar16*)r->it[i]->data : 0;
        uint32_t at = 0x40000000u | (path_is_dir16(p) ? 0x20400000u : 0);
        acc = a[0] == 2 ? acc | at : acc & at;
      }
      if (!r || !r->n) acc = 0;
      if (a[2]) *(uint32_t*)a[2] = acc & (uint32_t)a[1];
      return S_OK;
    }
  }
  return E_NOTIMPL;
}

/* ---------- IFileOpenDialog / IFileSaveDialog ----------
 * Pasta (FOS_PICKFOLDERS): EXPLORER /PICK. Arquivo: EXPLORER /OPEN ou /SAVE,
 * com os tipos do SetFileTypes como filtros e o nome do SetFileName (o
 * "Salvar imagem como" e o "Salvar como" do Chrome; antes o CoCreateInstance
 * do FileSaveDialog falhava e o menu nao fazia nada). */
struct fdlg {
  uint32_t opts;
  int save;           /* FileSaveDialog */
  char folder[300];   /* SetFolder / SetDefaultFolder */
  char title[80];
  char fname[300];    /* SetFileName */
  char defext[16];    /* SetDefaultExtension, sem o ponto */
  char filters[900];  /* "Rotulo=*.a,*.b;Rotulo2=*.*" */
  int nflt, flt;      /* quantos tipos; o escolhido (a partir de 0) */
  char result[300];
  char* more;         /* Abrir de varios: os outros, UTF-8, um por linha */
  int done;
  void* sink;         /* IFileDialogEvents do Advise (do programa) */
  uintptr_t owner;    /* hwnd do Show (IOleWindow::GetWindow) */
  struct comobj* olewin;
};

/* IOleWindow do dialogo: 3 GetWindow(HWND*), 4 ContextSensitiveHelp. O WinRAR
 * pede no OnFileOk; antes o QI devolvia o proprio dialogo e o GetWindow caia
 * no slot 3 dele, o Show: o seletor abria duas vezes. */
static long olewin_handler(struct comobj* self, int slot, uintptr_t* a) {
  struct fdlg* d = (struct fdlg*)self->data;
  switch (slot) {
    case 0: { /* QueryInterface: IUnknown e IOleWindow so */
      uint32_t g = a[0] ? *(const uint32_t*)a[0] : 1;
      if (g == 0 || g == 0x00000114u) return E_NOTIMPL; /* o proprio objeto */
      *(void**)a[1] = 0;
      return E_NOINTERFACE;
    }
    case 3:
      if (!a[0]) return E_POINTER;
      *(uintptr_t*)a[0] = d ? d->owner : 0;
      return S_OK;
    case 4:
      return E_NOTIMPL;
  }
  return E_NOTIMPL;
}
#define FOS_ALLOWMULTISELECT 0x200u

static void item_path8(uintptr_t v, char* out, int max) {
  struct comobj* o = (struct comobj*)v;
  out[0] = 0;
  if (!o || strcmp(o->name, "ShellItem") != 0 || !o->data) return;
  {
    char* s = wdup16to8((const wchar16*)o->data);
    if (s) {
      strncpy(out, s, (size_t)max - 1);
      out[max - 1] = 0;
      k_free(s);
    }
  }
}

/* COMDLG_FILTERSPEC { LPCWSTR pszName; LPCWSTR pszSpec; } -> "Rotulo=*.a,*.b;..."
 * (o Explorer separa os tipos com ';' e os padroes com ','; tira '|' e '=') */
static void set_types(struct fdlg* d, unsigned n, const uintptr_t* spec) {
  unsigned i;
  int o = 0;
  d->filters[0] = 0;
  d->nflt = 0;
  for (i = 0; spec && i < n && i < 8; i++) {
    char* nm = spec[2 * i] ? wdup16to8((const wchar16*)spec[2 * i]) : 0;
    char* pt = spec[2 * i + 1] ? wdup16to8((const wchar16*)spec[2 * i + 1]) : 0;
    const char* q;
    if (pt && pt[0]) {
      if (o && o < (int)sizeof(d->filters) - 2) d->filters[o++] = ';';
      for (q = nm && nm[0] ? nm : pt; *q && o < (int)sizeof(d->filters) - 80; q++)
        d->filters[o++] = (*q == '|' || *q == '=' || *q == ';') ? ' ' : *q;
      d->filters[o++] = '=';
      for (q = pt; *q && o < (int)sizeof(d->filters) - 4; q++)
        d->filters[o++] = *q == ';' ? ',' : (*q == '|' || *q == '=') ? ' ' : *q;
      d->filters[o] = 0;
      d->nflt++;
    }
    k_free(nm);
    k_free(pt);
  }
}

static void set_str16(char* out, int max, uintptr_t w) {
  char* s = w ? wdup16to8((const wchar16*)w) : 0;
  out[0] = 0;
  if (s) {
    strncpy(out, s, (size_t)max - 1);
    out[max - 1] = 0;
    k_free(s);
  }
}

/* Metodo slot do IFileDialogEvents do programa: f(sink, dialogo). 3 OnFileOk,
 * 5 OnFolderChange, 6 OnSelectionChange. */
static long dlg_event(struct fdlg* d, struct comobj* self, int slot) {
  typedef long(WINAPI * ev_fn)(void*, void*);
  void** vt;
  if (!d->sink) return S_OK;
  vt = *(void***)d->sink;
  if (!vt || !vt[slot]) return S_OK;
  return ((ev_fn)vt[slot])(d->sink, self);
}

static long dlg_show(struct comobj* self, struct fdlg* d) {
  char out[300];
  const char* init = d->folder[0] ? d->folder : "D:\\";
  if (d->opts & FOS_PICKFOLDERS) {
    if (!wpick_folder(d->title, init, out, (int)sizeof(out))) return ERROR_CANCELLED_HR;
  } else {
    int f = d->flt;
    char nm[300];
    const char* fn = d->fname;
    /* o nome pode vir com a pasta (C:\x\foto.jpg): a pasta vira a inicial */
    const char* sl = strrchr(d->fname, '\\');
    if (sl && sl > d->fname) {
      size_t k = (size_t)(sl - d->fname);
      if (k >= sizeof(nm)) k = sizeof(nm) - 1;
      memcpy(nm, d->fname, k);
      nm[k] = 0;
      if (nm[1] == ':') init = nm;
      fn = sl + 1;
    }
    k_free(d->more);
    d->more = 0;
    if (!wpick_run(d->save ? "SAVE" : "OPEN", d->title, init, d->filters, fn, out, (int)sizeof(out), &f,
                   !d->save && (d->opts & FOS_ALLOWMULTISELECT), &d->more))
      return ERROR_CANCELLED_HR;
    if (f >= 0 && f < (d->nflt ? d->nflt : 1)) d->flt = f;
    /* Salvar sem extensao: a do SetDefaultExtension */
    if (d->save && d->defext[0]) {
      const char* base = strrchr(out, '\\');
      base = base ? base + 1 : out;
      if (!strchr(base, '.') && strlen(out) + strlen(d->defext) + 2 < sizeof(out)) {
        strcat(out, ".");
        strcat(out, d->defext);
      }
    }
  }
  strcpy(d->result, out);
  d->done = 1;
  /* Como no Windows ao clicar em Abrir: quem deu Advise le a escolha no
   * OnFileOk. O WinRAR ("Anexar") so pega os arquivos ali e nunca chama
   * GetResults depois do Show: sem o evento dava "No files selected". */
  if (d->sink) {
    long r;
    dlg_event(d, self, 5); /* OnFolderChange */
    dlg_event(d, self, 6); /* OnSelectionChange */
    r = dlg_event(d, self, 3); /* OnFileOk: S_FALSE = o programa recusou */
    if (r != S_OK && r != 1) wlogx("seletor: OnFileOk devolveu ", (uint64_t)(uint32_t)r);
  }
  return S_OK;
}

static long dlg_handler(struct comobj* self, int slot, uintptr_t* a) {
  struct fdlg* d = (struct fdlg*)self->data;
  pk_trace(self, slot, a);
  if (!d) return E_FAIL;
  switch (slot) {
    case 0: { /* QueryInterface: sem IFileDialogCustomize {E6FDD21A-...} nem eventos */
      uint32_t g = a[0] ? *(const uint32_t*)a[0] : 0;
      /* IFileDialog2 {61744FC7-...} tambem nao: os slots 27/28 dele
       * (SetCancelButtonLabel, SetNavigationRoot) cairiam no GetResults */
      if (g == 0xE6FDD21Au || g == 0x8016B7B3u || g == 0x61744FC7u) {
        *(void**)a[1] = 0;
        return E_NOINTERFACE;
      }
      if (g == 0x00000114u) { /* IOleWindow: objeto proprio (olewin_handler) */
        if (!d->olewin) {
          d->olewin = com_new("FileDialogOleWindow", olewin_handler, d);
          if (d->olewin) d->olewin->plain = 1;
        }
        if (!d->olewin) return E_OUTOFMEMORY;
        __sync_fetch_and_add(&d->olewin->refs, 1);
        *(void**)a[1] = d->olewin;
        return S_OK;
      }
      return E_NOTIMPL; /* o resto: o proprio objeto */
    }
    case 3: /* Show(hwnd) */
      d->owner = a[0];
      return dlg_show(self, d);
    case 4: /* SetFileTypes(n, COMDLG_FILTERSPEC*) */
      set_types(d, (unsigned)a[0], (const uintptr_t*)a[1]);
      return S_OK;
    case 5: /* SetFileTypeIndex (a partir de 1) */
      d->flt = a[0] > 0 ? (int)a[0] - 1 : 0;
      return S_OK;
    case 6: /* GetFileTypeIndex */
      if (a[0]) *(uint32_t*)a[0] = (uint32_t)d->flt + 1;
      return S_OK;
    case 9: /* SetOptions */
      d->opts = (uint32_t)a[0];
      return S_OK;
    case 10: /* GetOptions */
      if (a[0]) *(uint32_t*)a[0] = d->opts;
      return S_OK;
    case 11: /* SetDefaultFolder */
      if (!d->folder[0]) item_path8(a[0], d->folder, (int)sizeof(d->folder));
      return S_OK;
    case 12: /* SetFolder */
      item_path8(a[0], d->folder, (int)sizeof(d->folder));
      return S_OK;
    case 13: /* GetFolder: a pasta (depois do Show, a do arquivo escolhido) */
      if (!a[0]) return E_POINTER;
      if (d->done && !(d->opts & FOS_PICKFOLDERS)) {
        /* Antes devolvia o proprio arquivo: o WinRAR ("Anexar") tira a pasta
         * do nome de cada item e o arquivo, relativo a si mesmo, virava nome
         * vazio no "Arquivos a adicionar". */
        char dir[300];
        char* sl;
        strcpy(dir, d->result);
        sl = strrchr(dir, '\\');
        if (sl && sl - dir >= 2) sl[sl - dir == 2 ? 1 : 0] = 0; /* "D:\x" -> "D:\" */
        *(void**)a[0] = item_new8(dir);
        return S_OK;
      }
      *(void**)a[0] = item_new8(d->done ? d->result : (d->folder[0] ? d->folder : "D:\\"));
      return S_OK;
    case 14: /* GetCurrentSelection */
      if (!a[0]) return E_POINTER;
      *(void**)a[0] = item_new8(d->done ? d->result : (d->folder[0] ? d->folder : "D:\\"));
      return S_OK;
    case 15: /* SetFileName */
      set_str16(d->fname, (int)sizeof(d->fname), a[0]);
      return S_OK;
    case 16: { /* GetFileName(LPWSTR*): o nome escolhido (sem pasta) */
      const char* nm = d->done ? d->result : d->fname;
      const char* sl = strrchr(nm, '\\');
      wchar16* w = wdup8to16(sl ? sl + 1 : nm);
      size_t n = w ? wstrlen16(w) : 0;
      wchar16* z = (wchar16*)wheap_alloc((n + 1) * 2);
      if (!z) {
        k_free(w);
        return E_OUTOFMEMORY;
      }
      if (n) memcpy(z, w, n * 2);
      z[n] = 0;
      k_free(w);
      *(wchar16**)a[0] = z;
      return S_OK;
    }
    case 17: /* SetTitle */
      set_str16(d->title, (int)sizeof(d->title), a[0]);
      return S_OK;
    case 20: /* GetResult(IShellItem**) */
      if (!a[0]) return E_POINTER;
      if (!d->done) return E_FAIL;
      /* Varios escolhidos: como no Windows, E_UNEXPECTED, e o programa usa o
       * GetResults. O WinRAR ("Anexar") tenta o GetResult primeiro no
       * OnFileOk: com S_OK e o primeiro item, so um arquivo entrava. */
      if (d->more && d->more[0]) {
        *(void**)a[0] = 0;
        return (long)0x8000FFFF;
      }
      *(void**)a[0] = item_new8(d->result);
      return S_OK;
    case 22: { /* SetDefaultExtension("jpg") */
      char e[16];
      set_str16(e, (int)sizeof(e), a[0]);
      strcpy(d->defext, e[0] == '.' ? e + 1 : e);
      return S_OK;
    }
    case 27: /* Open: GetResults(IShellItemArray**); Save: SetSaveAsItem */
    case 28: /* Open: GetSelectedItems; Save: SetProperties */
      if (d->save) return S_OK;
      if (!a[0]) return E_POINTER;
      if (!d->done) return E_FAIL;
      *(void**)a[0] = array_new8(d->result, d->more);
      return *(void**)a[0] ? S_OK : E_OUTOFMEMORY;
    case 29: case 31: /* Save: SetCollectedProperties, ApplyProperties */
      return d->save ? S_OK : E_NOTIMPL;
    case 30: /* Save: GetProperties */
      if (a[0]) *(void**)a[0] = 0;
      return E_NOTIMPL;
    case 7: /* Advise(IFileDialogEvents*, *cookie): os eventos vao no Show */
      if (a[0]) {
        typedef unsigned long(WINAPI * ref_fn)(void*);
        void** vt = *(void***)a[0];
        if (d->sink) ((ref_fn)(*(void***)d->sink)[2])(d->sink); /* Release do anterior */
        d->sink = (void*)a[0];
        ((ref_fn)vt[1])(d->sink); /* AddRef */
      }
      if (a[1]) *(DWORD*)a[1] = 1;
      return S_OK;
    case 8: /* Unadvise(cookie) */
      if (d->sink) {
        typedef unsigned long(WINAPI * ref_fn)(void*);
        void* s = d->sink;
        d->sink = 0;
        ((ref_fn)(*(void***)s)[2])(s); /* Release */
      }
      return S_OK;
    case 18: case 19: case 21: case 23: case 24: case 25: case 26:
      return S_OK; /* rotulos, lugares, Close, guid, filtro: nada a guardar */
  }
  return E_NOTIMPL;
}

/* ---------- IFileOperation ----------
 * O Chrome move o download pronto (o .tmp na pasta Downloads) para o nome
 * final com IFileOperation::MoveItem + PerformOperations (o arquivo herda as
 * permissoes da pasta). Sem a classe, o CoCreateInstance falhava e todo
 * download terminava em "Failed - Download error", com o arquivo apagado.
 * As operacoes ficam numa lista e rodam no PerformOperations, com as funcoes
 * de arquivo do proprio WINE (MoveFileExW, CopyFileW, DeleteFileW...).
 * Slots: 3 Advise, 4 Unadvise, 5 SetOperationFlags, 6-11 progresso e
 * propriedades, 12 RenameItem, 13 RenameItems, 14 MoveItem, 15 MoveItems,
 * 16 CopyItem, 17 CopyItems, 18 DeleteItem, 19 DeleteItems, 20 NewItem,
 * 21 PerformOperations, 22 GetAnyOperationsAborted. */
#define FOP_MAX 16
#ifndef E_INVALIDARG
#define E_INVALIDARG ((long)0x80070057)
#endif
struct fop {
  char kind;           /* 'M' mover, 'C' copiar, 'R' renomear, 'D' apagar, 'N' novo */
  wchar16* src;        /* caminho completo */
  wchar16* dst;        /* caminho completo (M, C, R, N) */
  DWORD attrs;         /* N: FILE_ATTRIBUTE_DIRECTORY = pasta */
};
struct fileop {
  struct fop op[FOP_MAX];
  int n, aborted;
};

static const wchar16* item_path16(uintptr_t v) {
  struct comobj* o = (struct comobj*)v;
  if (!o || strcmp(o->name, "ShellItem") != 0) return 0;
  return (const wchar16*)o->data;
}
static wchar16* wcat3(const wchar16* a, const wchar16* b) {
  size_t na = a ? wstrlen16(a) : 0, nb = b ? wstrlen16(b) : 0;
  wchar16* r = (wchar16*)k_malloc((unsigned)((na + nb + 2) * 2));
  if (!r) return 0;
  if (na) memcpy(r, a, na * 2);
  if (na && nb && a[na - 1] != '\\') r[na++] = '\\';
  if (nb) memcpy(r + na, b, nb * 2);
  r[na + nb] = 0;
  return r;
}
static wchar16* wdup16(const wchar16* a) { return wcat3(a, 0); }
/* nome final de src: newname ou o nome atual */
static const wchar16* base16(const wchar16* p) {
  const wchar16* b = p;
  for (; p && *p; p++)
    if (*p == '\\') b = p + 1;
  return b;
}
static wchar16* parent16(const wchar16* p) {
  wchar16* r = wdup16(p);
  size_t n = r ? wstrlen16(r) : 0;
  while (n > 3 && r[n - 1] != '\\') n--;
  if (n > 3) n--;
  if (r) r[n] = 0;
  return r;
}

static long fop_add(struct fileop* f, char kind, const wchar16* src, const wchar16* dir, const wchar16* name,
                    DWORD attrs) {
  struct fop* o;
  if (f->n >= FOP_MAX) return E_FAIL;
  o = &f->op[f->n];
  memset(o, 0, sizeof(*o));
  o->kind = kind;
  o->attrs = attrs;
  o->src = src ? wdup16(src) : 0;
  if (dir) o->dst = wcat3(dir, name && name[0] ? name : base16(src));
  f->n++;
  return S_OK;
}

typedef BOOL(WINAPI* mfe_fn)(const wchar16*, const wchar16*, DWORD);
typedef BOOL(WINAPI* cpf_fn)(const wchar16*, const wchar16*, BOOL);
typedef BOOL(WINAPI* del_fn)(const wchar16*);
typedef BOOL(WINAPI* mkd_fn)(const wchar16*, void*);
typedef DWORD(WINAPI* gle_fn)(void);
typedef HANDLE(WINAPI* cf_fn)(const wchar16*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
typedef BOOL(WINAPI* ch_fn)(HANDLE);

static long fop_run(struct fileop* f) {
  mfe_fn mv = (mfe_fn)builtin_lookup("MoveFileExW");
  cpf_fn cp = (cpf_fn)builtin_lookup("CopyFileW");
  del_fn rmf = (del_fn)builtin_lookup("DeleteFileW");
  del_fn rmd = (del_fn)builtin_lookup("RemoveDirectoryW");
  mkd_fn mkd = (mkd_fn)builtin_lookup("CreateDirectoryW");
  cf_fn cf = (cf_fn)builtin_lookup("CreateFileW");
  ch_fn ch = (ch_fn)builtin_lookup("CloseHandle");
  long hr = S_OK;
  int i;
  for (i = 0; i < f->n; i++) {
    struct fop* o = &f->op[i];
    BOOL ok = 0;
    switch (o->kind) {
      case 'M':
      case 'R':
        /* REPLACE_EXISTING | COPY_ALLOWED: o FOF_NOCONFIRMATION do Chrome */
        ok = mv && o->src && o->dst && mv(o->src, o->dst, 1 | 2);
        break;
      case 'C':
        ok = cp && o->src && o->dst && cp(o->src, o->dst, 0);
        break;
      case 'D':
        ok = o->src && ((rmf && rmf(o->src)) || (rmd && rmd(o->src)));
        break;
      case 'N':
        if (o->attrs & 0x10u) {
          ok = mkd && o->dst && mkd(o->dst, 0);
        } else if (cf && o->dst) {
          HANDLE h = cf(o->dst, 0x40000000u, 0, 0, 1 /* CREATE_NEW */, 0x80, 0);
          ok = h != (HANDLE)(intptr_t)-1;
          if (ok && ch) ch(h);
        }
        break;
    }
    {
      char* a = o->src ? wdup16to8(o->src) : 0;
      char* b = o->dst ? wdup16to8(o->dst) : 0;
      char t[40];
      snprintf(t, sizeof(t), "FileOperation %c %s: ", o->kind, ok ? "ok" : "FALHOU");
      wlog(t, a ? a : b);
      if (a && b) wlog("  -> ", b);
      k_free(a);
      k_free(b);
    }
    if (!ok) {
      DWORD e = wget_lasterr();
      f->aborted = 1;
      if (hr == S_OK) hr = (long)(0x80070000u | (e ? (e & 0xFFFFu) : 5u));
    }
  }
  for (i = 0; i < f->n; i++) {
    k_free(f->op[i].src);
    k_free(f->op[i].dst);
  }
  f->n = 0;
  return hr;
}

/* IShellItemArray nosso (array_handler): o primeiro item */
static uintptr_t array_item(uintptr_t v) {
  struct comobj* o = (struct comobj*)v;
  struct iarr* r;
  if (!o || strcmp(o->name, "ShellItemArray") != 0) return 0;
  r = (struct iarr*)o->data;
  return r && r->n > 0 ? (uintptr_t)r->it[0] : 0;
}

static long fileop_handler(struct comobj* self, int slot, uintptr_t* a) {
  struct fileop* f = (struct fileop*)self->data;
  if (!f) return E_FAIL;
  switch (slot) {
    case 0:
      return E_NOTIMPL; /* QueryInterface: o proprio objeto */
    case 3: /* Advise(sink, *cookie) */
      if (a[1]) *(DWORD*)a[1] = 1;
      return S_OK;
    case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 11:
      return S_OK; /* Unadvise, flags, progresso, propriedades, janela */
    case 12: { /* RenameItem(item, newName, sink) */
      const wchar16* src = item_path16(a[0]);
      wchar16* dir;
      long r;
      if (!src || !a[1]) return E_INVALIDARG;
      dir = parent16(src);
      r = fop_add(f, 'R', src, dir, (const wchar16*)a[1], 0);
      k_free(dir);
      return r;
    }
    case 14: /* MoveItem(item, destFolder, newName, sink) */
    case 16: { /* CopyItem(item, destFolder, newName, sink) */
      const wchar16* src = item_path16(a[0]);
      const wchar16* dir = item_path16(a[1]);
      if (!src || !dir) return E_INVALIDARG;
      return fop_add(f, slot == 14 ? 'M' : 'C', src, dir, (const wchar16*)a[2], 0);
    }
    case 13: /* RenameItems(array, newName) */
    case 15: /* MoveItems(array, destFolder) */
    case 17: /* CopyItems(array, destFolder) */
    case 19: { /* DeleteItems(array) */
      const wchar16* src = item_path16(array_item(a[0]));
      if (!src) return E_INVALIDARG;
      if (slot == 19) return fop_add(f, 'D', src, 0, 0, 0);
      if (slot == 13) {
        wchar16* dir = parent16(src);
        long r = fop_add(f, 'R', src, dir, (const wchar16*)a[1], 0);
        k_free(dir);
        return r;
      }
      if (!item_path16(a[1])) return E_INVALIDARG;
      return fop_add(f, slot == 15 ? 'M' : 'C', src, item_path16(a[1]), 0, 0);
    }
    case 18: { /* DeleteItem(item, sink) */
      const wchar16* src = item_path16(a[0]);
      if (!src) return E_INVALIDARG;
      return fop_add(f, 'D', src, 0, 0, 0);
    }
    case 20: { /* NewItem(destFolder, attrs, name, template, sink) */
      const wchar16* dir = item_path16(a[0]);
      if (!dir || !a[2]) return E_INVALIDARG;
      return fop_add(f, 'N', 0, dir, (const wchar16*)a[2], (DWORD)a[1]);
    }
    case 21: /* PerformOperations */
      return fop_run(f);
    case 22: /* GetAnyOperationsAborted(BOOL*) */
      if (a[0]) *(BOOL*)a[0] = f->aborted;
      return S_OK;
  }
  return E_NOTIMPL;
}

/* {DC1C5A9C-E88A-4DDE-A5A1-60F82A20AEF7} CLSID_FileOpenDialog */
static const uint8_t clsid_open[16] = {0x9C, 0x5A, 0x1C, 0xDC, 0x8A, 0xE8, 0xDE, 0x4D,
                                       0xA5, 0xA1, 0x60, 0xF8, 0x2A, 0x20, 0xAE, 0xF7};
/* {C0B4E2F3-BA21-4773-8DBA-335EC946EB8B} CLSID_FileSaveDialog */
static const uint8_t clsid_save[16] = {0xF3, 0xE2, 0xB4, 0xC0, 0x21, 0xBA, 0x73, 0x47,
                                       0x8D, 0xBA, 0x33, 0x5E, 0xC9, 0x46, 0xEB, 0x8B};

/* {3AD05575-8857-4850-9277-11B85BDB8E09} CLSID_FileOperation */
static const uint8_t clsid_fileop[16] = {0x75, 0x55, 0xD0, 0x3A, 0x57, 0x88, 0x50, 0x48,
                                         0x92, 0x77, 0x11, 0xB8, 0x5B, 0xDB, 0x8E, 0x09};

/* CoCreateInstance (sys.c) pergunta aqui primeiro. 1 = criado. */
int wpicker_create(const void* clsid, void** out) {
  struct fdlg* d;
  int save;
  if (!clsid) return 0;
  if (memcmp(clsid, clsid_fileop, 16) == 0) {
    struct fileop* f = (struct fileop*)wzalloc(sizeof(*f));
    if (!f) return 0;
    *out = plain_new("FileOperation", fileop_handler, f);
    if (wine_debug) wlog("CoCreateInstance: FileOperation", 0);
    return *out != 0;
  }
  if (memcmp(clsid, clsid_open, 16) == 0) save = 0;
  else if (memcmp(clsid, clsid_save, 16) == 0) save = 1;
  else return 0;
  d = (struct fdlg*)wzalloc(sizeof(*d));
  if (!d) return 0;
  d->save = save;
  *out = plain_new(save ? "FileSaveDialog" : "FileOpenDialog", dlg_handler, d);
  wlog(save ? "CoCreateInstance: FileSaveDialog (Salvar como do Explorer)"
            : "CoCreateInstance: FileOpenDialog (Abrir do Explorer)", 0);
  return *out != 0;
}

/* SHCreateItemFromParsingName(path, bindctx, riid, ppv) */
static WINAPI long SHCreateItemFromParsingName(const wchar16* path, void* bc, const void* iid, void** out) {
  char p[300];
  (void)bc;
  (void)iid;
  if (!out) return E_POINTER;
  *out = 0;
  if (!path) return (long)0x80070057;
  wpath16(path, p, (int)sizeof(p));
  *out = item_new8(p);
  return *out ? S_OK : E_OUTOFMEMORY;
}

/* ---------- SHBrowseForFolderW ---------- */
struct browseinfo {
  HANDLE owner;
  void* root;
  wchar16* display;   /* MAX_PATH: o nome da pasta escolhida */
  const wchar16* title;
  uint32_t flags;
  void* fn;
  uintptr_t lparam;
  int image;
};
static WINAPI void* SHBrowseForFolderW(struct browseinfo* bi) {
  char out[300], t[80];
  uint32_t* pidl;
  wchar16* w;
  size_t n;
  t[0] = 0;
  if (bi && bi->title) {
    char* s = wdup16to8(bi->title);
    if (s) {
      strncpy(t, s, sizeof(t) - 1);
      t[sizeof(t) - 1] = 0;
      k_free(s);
    }
  }
  if (!wpick_folder(t, "D:\\", out, (int)sizeof(out))) return 0;
  w = wdup8to16(out);
  if (!w) return 0;
  n = wstrlen16(w);
  pidl = (uint32_t*)pidl_from_path(w);
  if (bi && bi->display) {
    const wchar16* nm = w + n;
    while (nm > w && nm[-1] != '\\') nm--;
    memcpy(bi->display, nm, (wstrlen16(nm) + 1) * 2);
  }
  k_free(w);
  return pidl;
}
static WINAPI void* SHBrowseForFolderA(struct browseinfo* bi) {
  (void)bi;
  return SHBrowseForFolderW(0);
}

/* SHCreateItemFromIDList(pidl, riid, ppv): o PIDL nosso tem o caminho */
static WINAPI long SHCreateItemFromIDList(const void* pidl, const void* iid, void** out) {
  const uint32_t* p = (const uint32_t*)pidl;
  char* s;
  (void)iid;
  if (!out) return E_POINTER;
  *out = 0;
  {
    wchar16 path[262];
    if (!p || !pidl_path(p, path, 262)) return E_FAIL;
    s = wdup16to8(path);
  }
  *out = item_new8(s ? s : "");
  k_free(s);
  return S_OK;
}

/* ---------- "Mostrar na pasta": o Explorer do SODOS ----------
 * O Chrome e o Electron (showItemInFolder) pedem ao IShellFolder da area de
 * trabalho o PIDL da pasta e o do arquivo (ParseDisplayName) e chamam
 * SHOpenFolderAndSelectItems. Outros programas usam ILCreateFromPath ou
 * SHParseDisplayName. O PIDL leva o caminho completo (pidl_from_path, shell.c), e o
 * Explorer abre a pasta com o arquivo marcado (proc.c: wshow_in_explorer). */
static uint32_t* pidl_new16(const wchar16* path) { return (uint32_t*)pidl_from_path(path); }
static WINAPI void* ILCreateFromPathW(const wchar16* path) { return path ? pidl_new16(path) : 0; }
static WINAPI void* ILCreateFromPathA(const char* path) {
  wchar16* w = path ? wdup8to16(path) : 0;
  void* p = w ? pidl_new16(w) : 0;
  k_free(w);
  return p;
}
static WINAPI long SHParseDisplayName(const wchar16* name, void* bc, void** pidl, DWORD want, DWORD* got) {
  (void)bc;
  (void)want;
  if (got) *got = 0;
  if (!pidl) return E_POINTER;
  *pidl = name ? pidl_new16(name) : 0;
  return *pidl ? S_OK : E_FAIL;
}
static WINAPI long SHOpenFolderAndSelectItems(const void* folder, unsigned n, const void** items, DWORD fl) {
  const uint32_t* p = n > 0 && items ? (const uint32_t*)items[0] : (const uint32_t*)folder;
  char* s;
  (void)fl;
  wchar16 path[262];
  if (!p || !pidl_path(p, path, 262)) p = (const uint32_t*)folder;
  if (!p || !pidl_path(p, path, 262)) return E_FAIL;
  s = wdup16to8(path);
  if (!s) return E_FAIL;
  wshow_in_explorer(s);
  k_free(s);
  return S_OK;
}


/* ---------- comdlg32: GetOpenFileName / GetSaveFileName ----------
 * O mesmo dialogo do Explorer (antes devolviam "cancelado"). Os campos tem os
 * tipos do OPENFILENAMEW, entao o layout serve no 64 e no 32 bits. */
struct ofnw {
  DWORD size;
  HANDLE owner, inst;
  const wchar16* filter;  /* "Rotulo\0*.a;*.b\0...\0\0" */
  wchar16* cfilter;
  DWORD ncfilter, fidx;   /* nFilterIndex a partir de 1 */
  wchar16* file;
  DWORD nfile;
  wchar16* ftitle;
  DWORD nftitle;
  const wchar16* idir;
  const wchar16* title;
  DWORD flags;
  uint16_t foff, fext;
  const wchar16* defext;
};

/* OFN_ALLOWMULTISELECT com mais de um: "pasta\0nome1\0nome2\0\0" (o formato
 * do OFN_EXPLORER), nFileOffset no primeiro nome. Os arquivos vem da mesma
 * pasta (as marcas do Explorer); um de outra pasta vai com o caminho todo. */
static BOOL ofn_multi(struct ofnw* o, struct fdlg* d) {
  const char* list[2];
  char dir[300];
  char* sl;
  char* all;
  wchar16* w;
  size_t dl, base, i, n, k;
  int li;
  strcpy(dir, d->result);
  sl = strrchr(dir, '\\');
  if (!sl) return 0;
  if (sl - dir <= 2) sl[1] = 0; /* raiz: "D:\" */
  else *sl = 0;
  dl = strlen(dir);
  base = dl == 3 ? 3 : dl + 1;
  /* tudo em UTF-8 numa fila so, '\n' entre os itens; depois vira UTF-16 */
  all = (char*)k_malloc((unsigned)(dl + strlen(d->result) + strlen(d->more) + 8));
  if (!all) return 0;
  strcpy(all, dir);
  list[0] = d->result;
  list[1] = d->more;
  for (li = 0; li < 2; li++) {
    const char* q = list[li];
    while (*q) {
      size_t m = 0;
      while (q[m] && q[m] != '\n') m++;
      if (m) {
        /* sem a pasta quando ela bate */
        int same = m > base && !strncmp(q, dir, dl) && (dl == 3 || q[dl] == '\\');
        strcat(all, "\n");
        strncat(all, same ? q + base : q, same ? m - base : m);
      }
      q += m;
      if (*q == '\n') q++;
    }
  }
  w = wdup8to16(all);
  k_free(all);
  if (!w) return 0;
  n = wstrlen16(w);
  if (n + 2 > o->nfile) {
    /* FNERR_BUFFERTOOSMALL: o primeiro WCHAR diz o tamanho preciso */
    if (o->nfile >= 1) o->file[0] = (wchar16)(n + 2 > 0xFFFF ? 0xFFFF : n + 2);
    k_free(w);
    return 0;
  }
  for (i = 0; i < n; i++) o->file[i] = w[i] == '\n' ? 0 : w[i];
  o->file[n] = 0;
  o->file[n + 1] = 0;
  for (k = 0; k < n && w[k] != '\n'; k++) {
  }
  o->foff = (uint16_t)(k + 1);
  o->fext = 0;
  o->fidx = (DWORD)d->flt + 1;
  if (o->ftitle && o->nftitle) o->ftitle[0] = 0;
  k_free(w);
  return 1;
}

static BOOL ofn_run(struct ofnw* o, int save) {
  struct fdlg* d;
  uintptr_t spec[16];
  unsigned n = 0;
  const wchar16* f;
  BOOL ok = 0;
  if (!o || !o->file || !o->nfile) return 0;
  d = (struct fdlg*)wzalloc(sizeof(*d));
  if (!d) return 0;
  d->save = save;
  /* filtros: pares de strings ate a string vazia */
  for (f = o->filter; f && f[0] && n < 8;) {
    const wchar16* lab = f;
    f += wstrlen16(f) + 1;
    if (!f[0]) break;
    spec[2 * n] = (uintptr_t)lab;
    spec[2 * n + 1] = (uintptr_t)f;
    n++;
    f += wstrlen16(f) + 1;
  }
  set_types(d, n, spec);
  d->flt = o->fidx > 0 ? (int)o->fidx - 1 : 0;
  if (o->idir) set_str16(d->folder, (int)sizeof(d->folder), (uintptr_t)o->idir);
  if (o->title) set_str16(d->title, (int)sizeof(d->title), (uintptr_t)o->title);
  if (o->defext) set_str16(d->defext, (int)sizeof(d->defext), (uintptr_t)o->defext);
  set_str16(d->fname, (int)sizeof(d->fname), (uintptr_t)o->file);
  if (!save && (o->flags & 0x200u)) d->opts |= FOS_ALLOWMULTISELECT; /* OFN_ALLOWMULTISELECT */
  if (dlg_show(0, d) == S_OK && d->more && d->more[0]) {
    ok = ofn_multi(o, d);
  } else if (d->done) {
    wchar16* w = wdup8to16(d->result);
    size_t len = w ? wstrlen16(w) : 0;
    if (w && len < o->nfile) {
      size_t i, base = 0, ext = 0;
      memcpy(o->file, w, (len + 1) * 2);
      if (len + 2 <= o->nfile) o->file[len + 1] = 0; /* fim duplo: quem pede varios procura */
      for (i = 0; i < len; i++)
        if (w[i] == '\\') base = i + 1;
      for (i = base; i < len; i++)
        if (w[i] == '.') ext = i + 1;
      o->foff = (uint16_t)base;
      o->fext = (uint16_t)(ext ? ext : len);
      o->fidx = (DWORD)d->flt + 1;
      if (o->ftitle && o->nftitle) {
        size_t t = len - base;
        if (t >= o->nftitle) t = o->nftitle - 1;
        memcpy(o->ftitle, w + base, t * 2);
        o->ftitle[t] = 0;
      }
      ok = 1;
    }
    k_free(w);
  }
  k_free(d->more);
  k_free(d);
  return ok;
}
static WINAPI BOOL GetOpenFileNameW(struct ofnw* o) { return ofn_run(o, 0); }
static WINAPI BOOL GetSaveFileNameW(struct ofnw* o) { return ofn_run(o, 1); }

#define S(n) {#n, (void*)n}
const struct wine_sym picker_syms[] = {S(SHCreateItemFromParsingName), S(SHBrowseForFolderW),
                                       S(SHBrowseForFolderA), S(SHCreateItemFromIDList),
                                       S(ILCreateFromPathW), S(ILCreateFromPathA), S(SHParseDisplayName),
                                       S(SHOpenFolderAndSelectItems), S(GetOpenFileNameW), S(GetSaveFileNameW),
                                       {0, 0}};
