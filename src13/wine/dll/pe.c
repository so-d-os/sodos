/*
 * pe.c - Carregador PE32+ (x86-64) do WINE.DLL.
 *
 * A imagem vai para um bloco do programa (k_malloc_aligned, 64 KB), a base
 * preferida e ignorada e as relocacoes base sao aplicadas: o SODOS ainda nao
 * tem tabelas de paginas por processo, entao so roda EXE/DLL com .reloc
 * (os de hoje, com DYNAMIC_BASE). Imports resolvem primeiro nas DLLs
 * embutidas (k32.c, crt.c) e depois em arquivos .dll ao lado do EXE ou em
 * PATHSODOS\WINE\SYSTEM32. Funcao que falta vira um stub que avisa o nome.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

void* wine_nt_stub(const char* dll, const char* name); /* k32.c */

#define RD16(p) (*(const uint16_t*)(p))
#define RD32(p) (*(const uint32_t*)(p))
#define RD64(p) (*(const uint64_t*)(p))

/* PE32 (WINE32, i386) ou PE32+ (x64): o que muda no OptionalHeader e nas
 * tabelas de thunks */
#ifdef __i386__
#define PE_MACHINE 0x14C
#define PE_MAGIC 0x10B
#define OPT_BASE(o) RD32((o) + 28)
#define OPT_NDIRS 92
#define OPT_DIRS 96
#define OPT_STACK(o) RD32((o) + 72)
#define RDP(p) RD32(p)
#define PSZ 4
typedef uint32_t thunk_t;
#define THUNK_ORD(t) ((t) >> 31)
#else
#define PE_MACHINE 0x8664
#define PE_MAGIC 0x20B
#define OPT_BASE(o) RD64((o) + 24)
#define OPT_NDIRS 108
#define OPT_DIRS 112
#define OPT_STACK(o) RD64((o) + 72)
#define RDP(p) RD64(p)
#define PSZ 8
typedef uint64_t thunk_t;
#define THUNK_ORD(t) ((t) >> 63)
#endif

/* Diretorios do OptionalHeader */
enum { DIR_EXPORT = 0, DIR_IMPORT = 1, DIR_EXCEPTION = 3, DIR_BASERELOC = 5, DIR_TLS = 9, DIR_DELAY = 13 };

struct pe_info {
  const uint8_t* nt;        /* "PE\0\0" */
  uint16_t nsect;
  uint16_t chars;
  const uint8_t* opt;
  const uint8_t* sect;
  uint64_t image_base;
  uint32_t size_image;
  uint32_t size_headers;
  uint32_t entry;
  uint32_t ndirs;
  uint32_t dirs_off;        /* OPT_DIRS, ou 96 num PE32 de IL puro (il32) */
  int il32;                 /* x64: assembly .NET em PE32 (AnyCPU), so dados */
};

static int pe_parse(const uint8_t* f, uint32_t fsz, struct pe_info* pi, const char* name) {
  uint32_t lfanew;
  uint16_t optsz;
  if (fsz < 0x40 || f[0] != 'M' || f[1] != 'Z') goto bad;
  lfanew = RD32(f + 0x3C);
  if (lfanew + 24u > fsz || memcmp(f + lfanew, "PE\0\0", 4) != 0) goto bad;
  pi->nt = f + lfanew;
  pi->il32 = 0;
  pi->dirs_off = OPT_DIRS;
#if PE_MACHINE == 0x8664
  /* assembly do .NET compilado AnyCPU (System.Runtime.dll e outras fachadas):
   * PE32 com o diretorio do CLR. O Windows x64 carrega esses como IL puro;
   * aqui viram so dados (sem imports, relocacoes nem entrada) */
  if (RD16(pi->nt + 4) == 0x14C && lfanew + 24u + 96u + 15u * 8u <= fsz && RD16(pi->nt + 24) == 0x10B &&
      RD32(pi->nt + 24 + 92) > 14 && RD32(pi->nt + 24 + 96 + 14 * 8) && RD32(pi->nt + 24 + 96 + 14 * 8 + 4)) {
    pi->nsect = RD16(pi->nt + 6);
    optsz = RD16(pi->nt + 20);
    pi->chars = RD16(pi->nt + 22);
    pi->opt = pi->nt + 24;
    if (lfanew + 24u + optsz + pi->nsect * 40u > fsz) goto bad;
    pi->sect = pi->opt + optsz;
    pi->entry = RD32(pi->opt + 16);
    pi->image_base = RD32(pi->opt + 28);
    pi->size_image = RD32(pi->opt + 56);
    pi->size_headers = RD32(pi->opt + 60);
    pi->ndirs = RD32(pi->opt + 92);
    if (pi->ndirs > 16) pi->ndirs = 16;
    pi->dirs_off = 96;
    pi->il32 = 1;
    if (!pi->size_image || pi->size_headers > fsz) goto bad;
    return 0;
  }
#endif
  if (RD16(pi->nt + 4) != PE_MACHINE) {
    wsay(name, RD16(pi->nt + 4) == 0x14C ? ": DLL de 32 bits num programa de 64 bits"
                                         : PE_MACHINE == 0x14C ? ": DLL de 64 bits num programa de 32 bits"
                                                              : ": maquina nao e x86-64");
    return -1;
  }
  pi->nsect = RD16(pi->nt + 6);
  optsz = RD16(pi->nt + 20);
  pi->chars = RD16(pi->nt + 22);
  pi->opt = pi->nt + 24;
  if (lfanew + 24u + optsz + pi->nsect * 40u > fsz || RD16(pi->opt) != PE_MAGIC) goto bad;
  pi->sect = pi->opt + optsz;
  pi->entry = RD32(pi->opt + 16);
  pi->image_base = OPT_BASE(pi->opt);
  pi->size_image = RD32(pi->opt + 56);
  pi->size_headers = RD32(pi->opt + 60);
  pi->ndirs = RD32(pi->opt + OPT_NDIRS);
  if (pi->ndirs > 16) pi->ndirs = 16;
  if (!pi->size_image || pi->size_headers > fsz) goto bad;
  return 0;
bad:
  wsay(name, PE_MAGIC == 0x10B ? ": nao e um executavel PE32 valido" : ": nao e um executavel PE32+ valido");
  return -1;
}

static void dir_of(const struct pe_info* pi, int i, uint32_t* rva, uint32_t* size) {
  *rva = 0;
  *size = 0;
  if ((uint32_t)i >= pi->ndirs) return;
  *rva = RD32(pi->opt + pi->dirs_off + 8 * i);
  *size = RD32(pi->opt + pi->dirs_off + 8 * i + 4);
}

/* Imagem sem relocacoes que ainda assim roda em outro endereco, como no
 * Windows: sem IMAGE_FILE_RELOCS_STRIPPED e com DYNAMIC_BASE (nada a corrigir),
 * um assembly do .NET (diretorio do CLR: IL sem codigo nativo absoluto) ou so
 * recursos (sem entrada nem imports). Ex.: o mscorrc.dll do coreclr pede
 * 0x180000000, e o WhatsApp.Root.dll (IL) pede 0x140000000, o mesmo do EXE. */
static int pe_movable(const struct pe_info* pi) {
  uint32_t irva, isz, crva, csz;
  if (pi->chars & 1) return 0;
  if (RD16(pi->opt + 70) & 0x40) return 1;
  dir_of(pi, 14, &crva, &csz);
  if (crva && csz) return 1;
  dir_of(pi, DIR_IMPORT, &irva, &isz);
  return !pi->entry && (!irva || !isz);
}

static int relocate(uint8_t* base, const struct pe_info* pi, const char* name) {
  uint32_t rva, size, off = 0;
  int64_t delta = (int64_t)((uint64_t)(uintptr_t)base - pi->image_base);
  dir_of(pi, DIR_BASERELOC, &rva, &size);
  if (!delta || pi->il32) return 0;
  if ((!rva || !size) && pe_movable(pi)) return 0;
  if (!rva || !size || (pi->chars & 1)) {
    wsay(name, ": sem relocacoes (base fixa); precisa de memoria virtual (marco W4)");
    return -1;
  }
  while (off + 8 <= size) {
    const uint8_t* blk = base + rva + off;
    uint32_t page = RD32(blk), bsz = RD32(blk + 4), i;
    if (bsz < 8) break;
    for (i = 8; i + 2 <= bsz; i += 2) {
      uint16_t e = RD16(blk + i);
      uint8_t* at = base + page + (e & 0xFFF);
      switch (e >> 12) {
        case 0: break;
        case 10: *(uint64_t*)at += (uint64_t)delta; break;
        case 3: *(uint32_t*)at += (uint32_t)delta; break;
        case 2: *(uint16_t*)at += (uint16_t)delta; break;
        case 1: *(uint16_t*)at += (uint16_t)((uint64_t)delta >> 16); break;
        default:
          wsay(name, ": tipo de relocacao desconhecido");
          return -1;
      }
    }
    off += bsz;
  }
  return 0;
}

/* ---------- lista de modulos ---------- */
static void norm_name(char* out, const char* in) {
  char b[WMOD_NAME];
  int n;
  wbase(b, in, (int)sizeof(b));
  n = (int)strlen(b);
  /* sem extensao: .dll (regra do LoadLibrary) */
  if (!strchr(b, '.') && n + 4 < WMOD_NAME) strcat(b, ".dll");
  strcpy(out, b);
}

struct wmod* pe_find(const char* name) {
  char n[WMOD_NAME];
  struct wmod* m;
  norm_name(n, name);
  for (m = wp()->mods; m; m = m->next)
    if (wstreq(m->name, n)) return m;
  return 0;
}

struct wmod* pe_from_handle(void* h) {
  struct wmod* m;
  if (!h) return wp()->exe;
  for (m = wp()->mods; m; m = m->next)
    if ((void*)m->base == h || (void*)m == h) return m;
  return 0;
}

void* pe_handle(struct wmod* m) { return m->base ? (void*)m->base : (void*)m; }

static struct wmod* mod_new(const char* name) {
  struct wmod* m = (struct wmod*)wzalloc(sizeof(*m));
  struct wproc* p = wp();
  struct wmod** tail;
  if (!m) return 0;
  norm_name(m->name, name);
  m->tls_index = -1;
  for (tail = &p->mods; *tail; tail = &(*tail)->next) {
  }
  *tail = m;
  return m;
}

/* "api-ms-win-crt-stdio-l1-1-0.dll", "C:\Windows\System32
tdll.dll" -> embutida. */
static struct wmod* builtin_load(const char* name) {
  char n[WMOD_NAME];
  struct wmod* m;
  char* dot;
  norm_name(n, name);
  dot = strrchr(n, '.');
  if (dot && wstreq(dot, ".dll")) *dot = 0;
  if (!builtin_known(n)) return 0;
  m = mod_new(name);
  if (!m) return 0;
  m->builtin = 1;
  m->is_dll = 1;
  return m;
}

/* vcruntime140 que o programa traz na pasta do EXE: usa o do disco. O
 * embutido nao tem _CxxThrowException nem __CxxFrameHandler3/4 de verdade
 * (compat.c), e o do disco usa o desempilhamento por .pdata do exc.c. O
 * FlameRobin caia no segundo throw, que saia do fbclient.dll. No WINE32 o
 * vcruntime x86 desempilha pela cadeia SEH (RtlUnwind do exc32.c), como o
 * vcruntime140_clr0400 do .NET Framework, que ja roda; o embutido nao tem
 * as __Cxx* do C++/CLI (CefSharp.Core.Runtime do ZLauncher). */
static int app_crt_on_disk(const char* name) {
  char n[WMOD_NAME];
  char cand[300];
  struct wproc* p = wp();
  int i;
  norm_name(n, name);
  /* msvcp140: a embutida nao tem funcao nenhuma (o OfficeClickToRun.exe caia
   * em std::_Init_locks, pedida pelo msvcp140_atomic_wait.dll) */
  if (!wstreq(n, "vcruntime140.dll") && !wstreq(n, "vcruntime140_1.dll") && !wstreq(n, "msvcp140.dll")) return 0;
  if (!p->exe || !p->exe->path[0] || strlen(p->exe->path) + strlen(n) >= sizeof(cand)) return 0;
  strcpy(cand, p->exe->path);
  for (i = (int)strlen(cand) - 1; i >= 0 && cand[i] != '\\'; i--) {
  }
  cand[i + 1] = 0;
  strcat(cand, n);
  if (k_fsize(cand) <= 0) return 0;
  wlog("runtime C++ da pasta do programa: ", cand);
  return 1;
}

/* opengl32 do Mesa (softpipe, GL 3.3) no lugar do TinyGL embutido (ogl.c):
 * o opengl32.dll em disco, com o libgallium_wgl.dll ao lado, em
 * D:\WINE\SYSTEM32 ou na pasta do programa. Vale para os EXEs listados em
 * D:\WINE\MESA.TXT (um nome por linha, "*" = todos) ou para todos com
 * SODOS_OPENGL=MESA; SODOS_OPENGL=TINYGL volta todos ao TinyGL. O
 * opengl32.dll que o programa traz na pasta dele vale sempre. O wgpu (o
 * WordCraft) pede GL 3.3 core: o TinyGL e 1.1. */
const char* wine_dir(const char* rel); /* file.c */
static int mesa_listed(const char* exe) {
  char buf[2048];
  const char* path = wine_dir("MESA.TXT");
  int n = k_fsize(path), i = 0;
  if (n <= 0) return 0;
  if (n > (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 1;
  if (k_fread(path, 0, buf, n) != n) return 0;
  buf[n] = 0;
  while (buf[i]) {
    char line[WMOD_NAME];
    int k = 0;
    while (buf[i] == ' ' || buf[i] == '\t' || buf[i] == '\r' || buf[i] == '\n') i++;
    while (buf[i] && buf[i] != '\r' && buf[i] != '\n') {
      if (k < WMOD_NAME - 1) line[k++] = buf[i];
      i++;
    }
    while (k > 0 && (line[k - 1] == ' ' || line[k - 1] == '\t')) k--;
    line[k] = 0;
    if (k && (strcmp(line, "*") == 0 || wstreq(line, exe))) return 1;
  }
  return 0;
}
static int mesa_gl_on_disk(const char* name) {
  char n[WMOD_NAME];
  char cand[300];
  char v[16];
  struct wproc* p = wp();
  int i, mode = 0; /* 1 = Mesa, -1 = TinyGL, 0 = MESA.TXT */
  norm_name(n, name);
  if (!wstreq(n, "opengl32.dll") || !p->exe || !p->exe->path[0]) return 0;
  if (strlen(p->exe->path) + strlen(n) < sizeof(cand)) {
    strcpy(cand, p->exe->path);
    for (i = (int)strlen(cand) - 1; i >= 0 && cand[i] != '\\'; i--) {
    }
    cand[i + 1] = 0;
    strcat(cand, n);
    if (k_fsize(cand) > 0) {
      wlog("opengl32 da pasta do programa: ", cand);
      return 1;
    }
  }
#ifdef __i386__
  (void)v;
  (void)mode;
  return 0; /* o Mesa do SYSTEM32 e de 64 bits */
#else
  if (k_getenv("SODOS_OPENGL", v, (int)sizeof(v)) > 0) mode = wstreq(v, "MESA") ? 1 : wstreq(v, "TINYGL") ? -1 : 0;
  if (mode < 0 || (mode == 0 && !mesa_listed(p->exe->name))) return 0;
  strcpy(cand, wine_dir("SYSTEM32"));
  strcat(cand, "\\opengl32.dll");
  if (k_fsize(cand) <= 0) {
    wlog("opengl: Mesa pedido, mas falta ", cand);
    return 0;
  }
  wlog("opengl: Mesa ", cand);
  return 1;
#endif
}

struct wmod* pe_from_addr(uint64_t addr) {
  struct wmod* m;
  for (m = wp()->mods; m; m = m->next)
    if (m->base && addr >= (uint64_t)(uintptr_t)m->base && addr < (uint64_t)(uintptr_t)m->base + m->size)
      return m;
  return 0;
}

/* Procedimento de janela do WINE (DefWindowProc, controles embutidos) ou do
 * programa? No WINE32: do WINE so o que esta no codigo do WINE32. O "fora de
 * todo PE" de antes pegava tambem os thunks do Delphi (MakeObjectInstance,
 * no VirtualAlloc): o WM_SETTEXT da TApplication ia em UTF-16 ao
 * DefWindowProcA do programa e o titulo "IBOConsole" virava "I" (e o
 * detalhe do erro de login, num TMemo, "C"). No WINE de 64 bits fica o
 * criterio antigo. */
int wine_proc_own(const void* proc) {
  if (!proc) return 0;
#ifdef __i386__
  {
    extern char __executable_start[], etext[];
    return (const char*)proc >= __executable_start && (const char*)proc < etext;
  }
#else
  return !pe_from_addr((uint64_t)(uintptr_t)proc);
#endif
}

/* ---------- carga atrasada ---------- */
/* nome de DLL para comparar: sem pasta, minusculas, sem ".dll" */
static void dll_key(char* d, const char* s, int max) {
  const char* b = s;
  const char* q;
  int n;
  for (q = s; *q; q++)
    if (*q == '\\' || *q == '/') b = q + 1;
  wlower(d, b, max);
  n = (int)strlen(d);
  if (n > 4 && strcmp(d + n - 4, ".dll") == 0) d[n - 4] = 0;
}

/* Tabela de carga atrasada de m (a que o __delayLoadHelper2 dele usa): 1 se
 * importa dll!name (name <= 0xFFFF = ordinal) ou, com any, qualquer funcao
 * de dll. */
static int delay_find(struct wmod* m, const char* dll, const char* name, int any) {
  struct pe_info pi;
  uint32_t rva, size;
  const uint8_t* d;
  char want[WMOD_NAME];
  if (!m || !m->base || !dll || pe_parse(m->base, m->size, &pi, m->name) != 0) return 0;
  dir_of(&pi, DIR_DELAY, &rva, &size);
  if (!rva || size < 32 || rva + size > m->size) return 0;
  dll_key(want, dll, (int)sizeof(want));
  for (d = m->base + rva; d + 32 <= m->base + rva + size && RD32(d + 4); d += 32) {
    char have[WMOD_NAME];
    const thunk_t* names;
    int i;
    if (!(RD32(d) & 1)) continue; /* descritor antigo (enderecos, nao RVAs): nao existe em x64 */
    dll_key(have, (const char*)(m->base + RD32(d + 4)), (int)sizeof(have));
    if (strcmp(have, want) != 0) continue;
    if (any) return 1;
    if (!RD32(d + 16)) continue;
    names = (const thunk_t*)(m->base + RD32(d + 16));
    for (i = 0; names[i]; i++) {
      thunk_t t = names[i];
      if (THUNK_ORD(t)) {
        if ((uintptr_t)name <= 0xFFFF && (t & 0xFFFF) == (uintptr_t)name) return 1;
      } else if ((uintptr_t)name > 0xFFFF && strcmp((const char*)(m->base + (uint32_t)t + 2), name) == 0) {
        return 1;
      }
    }
  }
  return 0;
}
int pe_delay_has(struct wmod* m, const char* dll, const char* name) { return delay_find(m, dll, name, 0); }
int pe_delay_dll(struct wmod* m, const char* dll) { return delay_find(m, dll, 0, 1); }
/* 1 se p e o proprio nome de DLL guardado num descritor da tabela atrasada
 * de m: o __delayLoadHelper2 passa esse ponteiro ao LoadLibraryExA. Quem
 * testa a DLL por conta propria (o GPU do Chrome com "...\SYSTEM32\mf.dll")
 * passa outra string e continua recebendo NULL. */
int pe_delay_name_is(struct wmod* m, const char* p) {
  struct pe_info pi;
  uint32_t rva, size;
  const uint8_t* d;
  if (!m || !m->base || !p || pe_parse(m->base, m->size, &pi, m->name) != 0) return 0;
  dir_of(&pi, DIR_DELAY, &rva, &size);
  if (!rva || size < 32 || rva + size > m->size) return 0;
  for (d = m->base + rva; d + 32 <= m->base + rva + size && RD32(d + 4); d += 32)
    if ((RD32(d) & 1) && (const char*)(m->base + RD32(d + 4)) == p) return 1;
  return 0;
}

/* m importa estaticamente a DLL p (sem diferenca de maiusculas). O UPX
 * deixa um import por DLL no EXE e resolve o resto por LoadLibraryA: a DLL
 * que o WINE nao tem (winspool.drv no IBOConsole) voltava NULL e o UPX
 * chamava ExitProcess. */
int pe_import_name_has(struct wmod* m, const char* p) {
  struct pe_info pi;
  uint32_t rva, size;
  const uint8_t* d;
  char a[WMOD_NAME], q[WMOD_NAME];
  if (!m || !m->base || !p || pe_parse(m->base, m->size, &pi, m->name) != 0) return 0;
  dir_of(&pi, DIR_IMPORT, &rva, &size);
  if (!rva || size < 20 || rva + size > m->size) return 0;
  wbase(q, p, (int)sizeof(q));
  for (d = m->base + rva; d + 20 <= m->base + rva + size && RD32(d + 12); d += 20) {
    uint32_t nr = RD32(d + 12);
    if (nr >= m->size) continue;
    wbase(a, (const char*)(m->base + nr), (int)sizeof(a));
    if (wstreq(a, q)) return 1;
  }
  return 0;
}

/* DLL do Windows que o WINE nao tem (pdh, tbs, winspool...), pedida pela
 * carga atrasada de um programa: modulo embutido vazio. O GetProcAddress nele
 * acha a funcao nas tabelas, se houver, ou da o stub da carga atrasada
 * (k32.c). Com NULL o Chrome derrubava o processo ("Failed to delay load"). */
struct wmod* pe_load_phantom(const char* name) {
  struct wmod* m = pe_find(name);
  if (m) return m;
  m = mod_new(name);
  if (!m) return 0;
  m->builtin = 1;
  m->is_dll = 1;
  return m;
}

/* ---------- exports ---------- */
static void* export_lookup(struct wmod* m, const char* name, int depth);

void* pe_getproc(struct wmod* m, const char* name) { return m ? export_lookup(m, name, 0) : 0; }

/* ---------- mscoree.dll (embutido) ----------
 * No Windows ele e do sistema: acha o mscoreei.dll do .NET Framework
 * instalado e repassa as chamadas (_CorExeMain, CLRCreateInstance... tem os
 * mesmos nomes la). O mscoreei, por sua vez, precisa de um mscoree separado:
 * faz GetModuleHandleW(L"mscoree.dll") no DllMain e chama o ordinal 142
 * (versao do Windows num OSVERSIONINFOW), e sem isso desistia de iniciar. */
const char* wine_dir(const char* rel);
static WINAPI BOOL mscoree_ord142(void* vi) {
  typedef BOOL(WINAPI * gv_fn)(void*);
  gv_fn f = (gv_fn)builtin_lookup("GetVersionExW");
  return f ? f(vi) : 0;
}
static struct wmod* mscoreei_mod(void) {
  char full[200];
  struct wmod* m = pe_find("mscoreei.dll");
  const char* p;
  if (m) return m;
#ifdef __i386__
  p = wine_dir("Microsoft.NET\\Framework\\v4.0.30319\\mscoreei.dll");
#else
  p = wine_dir("Microsoft.NET\\Framework64\\v4.0.30319\\mscoreei.dll");
#endif
  strncpy(full, p, sizeof(full) - 1); /* o wine_dir reusa o buffer */
  full[sizeof(full) - 1] = 0;
  if (k_fsize(full) <= 0) return 0; /* sem .NET Framework */
  wlog("mscoree.dll -> ", full);
  return pe_load(full, 0);
}

static void* export_lookup(struct wmod* m, const char* name, int depth) {
  uint32_t rva, size, nfun, nnames, ordbase, idx = 0xFFFFFFFFu;
  const uint8_t* ed;
  const struct pe_info* unused = 0;
  (void)unused;
  if (m->builtin && wstreq(m->name, "mscoree.dll") && depth < 4) {
    struct wmod* ei;
    /* 142 no mscoreei e o _CorExeMain: o do mscoree e outro (a versao) */
    if ((uintptr_t)name == 142) return (void*)mscoree_ord142;
    /* os outros ordinais batem com os do mscoreei (o clr.dll pede o 24, que
     * nos dois e so ordinal: (REFIID, void**) da interface do shim) */
    ei = mscoreei_mod();
    return ei ? export_lookup(ei, name, depth + 1) : 0;
  }
  if (m->builtin) {
    if ((uintptr_t)name < 0x10000) return builtin_ordinal(m->name, (unsigned)(uintptr_t)name);
    return builtin_lookup(name);
  }
  {
    struct pe_info pi;
    if (pe_parse(m->base, m->size, &pi, m->name) != 0) return 0;
    dir_of(&pi, DIR_EXPORT, &rva, &size);
  }
  if (!rva) return 0;
  ed = m->base + rva;
  ordbase = RD32(ed + 0x10);
  nfun = RD32(ed + 0x14);
  nnames = RD32(ed + 0x18);
  if ((uintptr_t)name < 0x10000) {
    idx = (uint32_t)(uintptr_t)name - ordbase;
  } else {
    const uint32_t* names = (const uint32_t*)(m->base + RD32(ed + 0x20));
    const uint16_t* ords = (const uint16_t*)(m->base + RD32(ed + 0x24));
    /* nomes em ordem: busca binaria */
    uint32_t lo = 0, hi = nnames;
    while (lo < hi) {
      uint32_t mid = (lo + hi) / 2;
      int c = strcmp((const char*)(m->base + names[mid]), name);
      if (c == 0) {
        idx = ords[mid];
        break;
      }
      if (c < 0) lo = mid + 1;
      else hi = mid;
    }
  }
  if (idx >= nfun) return 0;
  {
    uint32_t frva = ((const uint32_t*)(m->base + RD32(ed + 0x1C)))[idx];
    if (!frva) return 0;
    if (frva >= rva && frva < rva + size) {
      /* forwarder "NTDLL.RtlAllocateHeap" ou "DLL.#12" */
      const char* fw = (const char*)(m->base + frva);
      const char* dot = strrchr(fw, '.');
      char dll[WMOD_NAME];
      struct wmod* t;
      int n;
      if (!dot || depth > 8) return 0;
      n = (int)(dot - fw);
      if (n >= WMOD_NAME - 5) return 0;
      memcpy(dll, fw, (size_t)n);
      dll[n] = 0;
      t = pe_load(dll, 0);
      if (!t) return 0;
      if (dot[1] == '#') {
        uint32_t o = 0;
        const char* q;
        for (q = dot + 2; *q >= '0' && *q <= '9'; q++) o = o * 10 + (uint32_t)(*q - '0');
        return export_lookup(t, (const char*)(uintptr_t)o, depth + 1);
      }
      return export_lookup(t, dot + 1, depth + 1);
    }
    return m->base + frva;
  }
}

/* ---------- imports ---------- */
#ifdef __i386__
/* SET WINE32TRACE=1 (com WINE32LOG): cada import vira um trampolim que
 * registra "api NOME esp ret" antes de seguir para a funcao. So para achar
 * onde um programa de 32 bits se perde (ex.: reinicio do PC sem log). */
static int trace_on;
/* WINE32TRACE=2: so um anel na memoria (as ultimas 32 chamadas), que o
 * [wine-dump] (smp wine) mostra; rapido o bastante para nao mudar o tempo */
#define TRING 512
static struct {
  const char* name;
  uint32_t ret, tid;
} tring[TRING];
static volatile uint32_t tring_i;
void pe_trace_dump(void) {
  uint32_t i, n = tring_i;
  for (i = n > TRING ? n - TRING : 0; i < n; i++) {
    char b[24];
    static const char hx[] = "0123456789abcdef";
    int k, m = 0;
    uint32_t v = tring[i % TRING].ret;
    b[m++] = ' ';
    for (k = 28; k >= 0; k -= 4) b[m++] = hx[(v >> k) & 15];
    b[m++] = ' ';
    b[m++] = 't';
    v = tring[i % TRING].tid;
    for (k = 12; k >= 0; k -= 4) b[m++] = hx[(v >> k) & 15];
    b[m] = 0;
    wlog(tring[i % TRING].name ? tring[i % TRING].name : "?", b);
  }
}
/* != 0: o anel tambem grava cada chamada no log (user.c liga durante o
 * WM_PAINT de um controle que nao aparece) */
volatile int pe_trace_spy;
static WINAPI void api_trace(const char* name, const uint32_t* esp);
static WINAPI void api_ring(const char* name, const uint32_t* esp) {
  uint32_t i = __sync_fetch_and_add(&tring_i, 1) % TRING;
  tring[i].name = name;
  tring[i].ret = esp[0];
  tring[i].tid = *(uint32_t*)(wteb() + TEB_TID);
  if (pe_trace_spy) api_trace(name, esp);
}
static WINAPI void api_trace(const char* name, const uint32_t* esp) {
  static const char hx[] = "0123456789abcdef";
  char b[40];
  int i, n = 0;
  uint32_t v[2] = {(uint32_t)(uintptr_t)esp, esp[0]};
  for (i = 0; i < 2; i++) {
    int j;
    b[n++] = ' ';
    for (j = 28; j >= 0; j -= 4) b[n++] = hx[(v[i] >> j) & 15];
  }
  b[n] = 0;
  wlog(name, b);
}
static void* trace_wrap(const char* name, void* fn) {
  uint8_t* p;
  uint32_t v;
  { /* relida a cada processo: a copia do WINE32 e de todos */
    char t[8];
    trace_on = k_getenv("WINE32TRACE", t, (int)sizeof(t)) > 0 && t[0] != '0' ? (t[0] == '2' ? 2 : 1) : 0;
  }
  if (!trace_on || !fn) return fn;
  { /* dado do WINE32 (_iob, __initenv...): fica como esta */
    extern char __executable_start[], etext[], end[];
    uintptr_t a = (uintptr_t)fn;
    if (a >= (uintptr_t)etext && a < (uintptr_t)end) return fn;
    (void)__executable_start;
  }
  p = (uint8_t*)k_malloc(32);
  if (!p) return fn;
  /* 60 pushad; 8D 44 24 20 lea eax,[esp+32] (o esp de quem chamou); 50 push
   * eax; 68 nome; B8 api; FF D0 call eax; 61 popad; 68 fn; C3 ret. Os
   * registradores chegam intactos na funcao: antes o "mov eax, fn; jmp eax"
   * estragava o EAX, e o __CxxFrameHandler3 (que recebe o FuncInfo em EAX)
   * se perdia, travando as excecoes C++ com o rastreio ligado. */
  p[0] = 0x60;
  p[1] = 0x8D;
  p[2] = 0x44;
  p[3] = 0x24;
  p[4] = 0x20;
  p[5] = 0x50;
  p[6] = 0x68;
  v = (uint32_t)(uintptr_t)name;
  memcpy(p + 7, &v, 4);
  p[11] = 0xB8;
  v = (uint32_t)(uintptr_t)(trace_on == 2 ? (void*)api_ring : (void*)api_trace);
  memcpy(p + 12, &v, 4);
  p[16] = 0xFF;
  p[17] = 0xD0;
  p[18] = 0x61;
  p[19] = 0x68;
  v = (uint32_t)(uintptr_t)fn;
  memcpy(p + 20, &v, 4);
  p[24] = 0xC3;
  return p;
}
/* GetProcAddress com WINE32TRACE (k32.c): o P/Invoke do .NET resolve tudo por
 * ele, e os imports estaticos nao mostravam essas chamadas. O nome vem do
 * programa (pode sumir): vai uma copia. */
void* pe_trace_wrap_gpa(const char* name, void* fn) {
  char* c;
  size_t n;
  if (!fn || (uintptr_t)name <= 0xFFFF) return fn;
  {
    char t[8];
    if (k_getenv("WINE32TRACE", t, (int)sizeof(t)) <= 0 || t[0] == '0') return fn;
  }
  n = strlen(name);
  c = (char*)k_malloc(n + 6);
  if (!c) return fn;
  c[0] = 'G';
  c[1] = 'P';
  c[2] = 'A';
  c[3] = ':';
  memcpy(c + 4, name, n + 1);
  return trace_wrap(c, fn);
}
#endif
#ifndef __i386__
/* ---------- rastro de imports x64: SET WINETRACE=<dll> ----------
 * Cada import da DLL indicada (parte do nome, ex. coremessagingxp) passa por
 * um trampolim que registra a chamada e, na volta, o RAX: as 3 primeiras
 * chamadas de cada funcao, ate 800 linhas por processo. O endereco de
 * retorno vira um gancho do WINE.DLL (o original fica numa pilha-sombra da
 * thread): uma excecao C++ que atravesse uma chamada rastreada nao desenrola.
 * So para depurar. */
struct trec {
  const char* name;
  volatile int n;
};
#define TSHADOW 64
struct tshadow {
  int n;
  uint64_t ret[TSHADOW];
  struct trec* rec[TSHADOW];
  uint64_t arg[TSHADOW];
};
static volatile int trace64_lines;
static struct tshadow* tshadow_get(void) {
  struct wobj* t = wthread() ? wthread() : wp()->main_thread;
  if (!t) return 0;
  if (!t->tshadow) t->tshadow = wzalloc(sizeof(struct tshadow));
  return (struct tshadow*)t->tshadow;
}
void trace64_post(void); /* asm abaixo */
/* antes: registra e troca o retorno pelo gancho */
static WINAPI void trace64_pre(struct trec* r, uint64_t* retslot, uint64_t a1) {
  struct tshadow* s;
  int n = __sync_fetch_and_add(&r->n, 1);
  if (n >= 12 || trace64_lines >= 4000) return;
  s = tshadow_get();
  if (!s || s->n >= TSHADOW) return;
  __sync_fetch_and_add(&trace64_lines, 1);
  s->ret[s->n] = *retslot;
  s->arg[s->n] = a1;
  s->rec[s->n++] = r;
  *retslot = (uint64_t)(uintptr_t)trace64_post;
}
/* depois: registra o RAX e devolve o retorno original */
__attribute__((used)) static WINAPI uint64_t trace64_ret(uint64_t rax) {
  struct tshadow* s = tshadow_get();
  struct trec* r;
  uint64_t ret;
  struct wmod* m;
  char t[120];
  int k = 0;
  const char* n;
  if (!s || !s->n) {
    wlog("WINETRACE: pilha-sombra vazia", "");
    wexit(0xC0000409);
  }
  s->n--;
  r = s->rec[s->n];
  ret = s->ret[s->n];
  m = pe_from_addr(ret);
  for (n = r->name; *n && k < 80; n++) t[k++] = *n;
  t[k] = 0;
  wlog("trace: ", t);
  wlogx("  rax ", rax);
  wlogx("  arg1 ", s->arg[s->n]);
  wlogx("  tid ", *(uint32_t*)(wteb() + TEB_TID));
  if (m) wlogx("  volta em +", ret - (uint64_t)(uintptr_t)m->base);
  return ret;
}
__asm__(".text\n"
        ".globl trace64_post\n"
        "trace64_post:\n"
        "  pushq %rax\n"
        "  subq $0x38, %rsp\n"
        "  movdqu %xmm0, 0x20(%rsp)\n"
        "  movq %rax, %rcx\n"
        "  movabsq $trace64_ret, %rax\n"
        "  callq *%rax\n"
        "  movq %rax, %r11\n"
        "  movdqu 0x20(%rsp), %xmm0\n"
        "  addq $0x38, %rsp\n"
        "  popq %rax\n"
        "  jmpq *%r11\n");
/* 1 se os imports deste modulo devem ser rastreados (uma leitura por modulo) */
static int trace64_wanted(const char* importer) {
  char want[40], low[WMOD_NAME];
  if (k_getenv("WINETRACE", want, (int)sizeof(want)) <= 0 || !want[0]) {
    /* ou o arquivo D:\WINE\WINETRACE.TXT com o nome (o SET nem sempre chega
     * ao programa aberto por outro Command) */
    const char* wine_dir(const char* rel); /* file.c */
    char path[200];
    int n;
    /* wine_dir(rel) cria a pasta rel: aqui so a raiz, e o nome por fora */
    strcpy(path, wine_dir(""));
    strcat(path, "\\WINETRACE.TXT");
    n = k_fload(path, want, (int)sizeof(want) - 1);
    if (!wp()->trace_said) { /* uma vez por processo: o que leu */
      wp()->trace_said = 1;
      wlog("WINETRACE: arquivo ", path);
      wlogx("  lido ", (uint64_t)(int64_t)n);
    }
    if (n <= 0) return 0;
    want[n] = 0;
    while (n > 0 && (want[n - 1] == '\n' || want[n - 1] == '\r' || want[n - 1] == ' ')) want[--n] = 0;
    if (!want[0]) return 0;
  }
  wlower(low, importer, (int)sizeof(low));
  wlower(want, want, (int)sizeof(want));
  if (!wp()->trace_said) {
    wp()->trace_said = 1;
    wlog("WINETRACE: alvo ", want);
  }
  return strstr(low, want) != 0;
}
/* imports do runtime C/C++ (msvcp, vcruntime, api-ms-win-crt...) ficam fora:
 * as chamadas de iostream e memcpy gastavam o limite antes de chegar ao que
 * interessa (o repoman do Office: 200 chamadas so na carga, 14/12/2026) */
static int trace64_runtime(const char* dll) {
  static const char* const rt[] = {"msvcp", "vcruntime", "api-ms-win-crt", "ucrtbase", "msvcrt", "concrt"};
  char low[64];
  unsigned i;
  wlower(low, dll, (int)sizeof(low));
  for (i = 0; i < sizeof(rt) / sizeof(rt[0]); i++)
    if (strncmp(low, rt[i], strlen(rt[i])) == 0) return 1;
  return 0;
}
static void* trace_wrap64(const char* name, void* fn) {
  static const uint8_t pre[] = {
      0x51, 0x52, 0x41, 0x50, 0x41, 0x51,         /* push rcx, rdx, r8, r9 */
      0x48, 0x83, 0xEC, 0x68,                     /* sub rsp, 0x68 */
      0xF3, 0x0F, 0x7F, 0x44, 0x24, 0x20,         /* movdqu [rsp+20], xmm0 */
      0xF3, 0x0F, 0x7F, 0x4C, 0x24, 0x30,         /* xmm1 */
      0xF3, 0x0F, 0x7F, 0x54, 0x24, 0x40,         /* xmm2 */
      0xF3, 0x0F, 0x7F, 0x5C, 0x24, 0x50,         /* xmm3 */
      0x48, 0x8D, 0x94, 0x24, 0x88, 0, 0, 0,      /* lea rdx, [rsp+88] (o retorno) */
      0x4C, 0x8B, 0x84, 0x24, 0x80, 0, 0, 0,      /* mov r8, [rsp+80] (o rcx de entrada) */
  };
  static const uint8_t mid[] = {
      0xF3, 0x0F, 0x6F, 0x44, 0x24, 0x20, 0xF3, 0x0F, 0x6F, 0x4C, 0x24, 0x30,
      0xF3, 0x0F, 0x6F, 0x54, 0x24, 0x40, 0xF3, 0x0F, 0x6F, 0x5C, 0x24, 0x50,
      0x48, 0x83, 0xC4, 0x68,                     /* add rsp, 0x68 */
      0x41, 0x59, 0x41, 0x58, 0x5A, 0x59,         /* pop r9, r8, rdx, rcx */
  };
  uint8_t* p;
  struct trec* r;
  size_t o = 0;
  uint64_t v;
  if (!fn || !name) return fn;
  r = (struct trec*)wzalloc(sizeof(*r));
  p = (uint8_t*)k_malloc(128);
  if (!r || !p) return fn;
  r->name = name;
  memcpy(p, pre, sizeof(pre));
  o = sizeof(pre);
  p[o++] = 0x48; p[o++] = 0xB9; v = (uint64_t)(uintptr_t)r; memcpy(p + o, &v, 8); o += 8;          /* mov rcx, r */
  p[o++] = 0x48; p[o++] = 0xB8; v = (uint64_t)(uintptr_t)trace64_pre; memcpy(p + o, &v, 8); o += 8; /* mov rax, pre */
  p[o++] = 0xFF; p[o++] = 0xD0;                                                                     /* call rax */
  memcpy(p + o, mid, sizeof(mid));
  o += sizeof(mid);
  p[o++] = 0x48; p[o++] = 0xB8; v = (uint64_t)(uintptr_t)fn; memcpy(p + o, &v, 8); o += 8;         /* mov rax, fn */
  p[o++] = 0xFF; p[o++] = 0xE0;                                                                     /* jmp rax */
  return p;
}
#endif

static int resolve_imports(struct wmod* m, const struct pe_info* pi) {
  uint32_t rva, size;
  const uint8_t* d;
#ifndef __i386__
  int tr;
#endif
  dir_of(pi, DIR_IMPORT, &rva, &size);
  if (!rva) return 0;
#ifndef __i386__
  tr = trace64_wanted(m->name);
  if (tr) wlog("WINETRACE: rastreando os imports de ", m->name);
#endif
  for (d = m->base + rva; RD32(d + 12); d += 20) {
    const char* dll = (const char*)(m->base + RD32(d + 12));
    uint32_t oft = RD32(d), ft = RD32(d + 16);
    thunk_t* iat = (thunk_t*)(m->base + ft);
    const thunk_t* names = (const thunk_t*)(m->base + (oft ? oft : ft));
    struct wmod* dep = pe_load(dll, 0);
    int i;
    if (!dep) wlog("DLL ausente (imports viram stubs): ", dll);
    for (i = 0; names[i]; i++) {
      thunk_t t = names[i];
      const char* fname;
      char ordtxt[16];
      void* fn = 0;
      if (THUNK_ORD(t)) {
        uint32_t o = (uint32_t)(t & 0xFFFF);
        int k = 15;
        ordtxt[k] = 0;
        do {
          ordtxt[--k] = (char)('0' + o % 10);
          o /= 10;
        } while (o && k > 1);
        ordtxt[--k] = '#';
        fname = ordtxt + k;
        if (dep) fn = export_lookup(dep, (const char*)(uintptr_t)(t & 0xFFFF), 0);
        if (!fn && dep && dep->builtin) { /* ordinal sem implementacao: o stub pelo nome (ret N certo) */
          char low[WMOD_NAME];
          const char* on;
          wlower(low, dll, (int)sizeof(low));
          on = ordinal_name(low, (unsigned)(t & 0xFFFF));
          if (on) {
            fn = wine_api_stub(dll, on);
            if (fn && wine_debug) wlog("ordinal sem implementacao (stub devolve 0): ", on);
          }
        }
      } else {
        fname = (const char*)(m->base + (uint32_t)t + 2);
        if (dep) fn = export_lookup(dep, fname, 0);
      }
      if (!fn) {
        if (wine_debug) wlog("nao implementado (stub): ", fname);
        fn = THUNK_ORD(t) ? 0 : wine_api_stub(dll, fname);
        if (!fn && !THUNK_ORD(t)) fn = wine_nt_stub(dll, fname);
        if (!fn) fn = wine_make_stub(dll, fname);
        if (!fn) return -1;
      }
#ifdef __i386__
      if (!THUNK_ORD(t)) fn = trace_wrap(fname, fn);
#else
      /* o que le o quadro de quem chamou (unwind, contexto, setjmp) nao
       * pode ganhar um quadro do rastreador no meio */
      if (tr && !THUNK_ORD(t) && strncmp(fname, "Rtl", 3) != 0 && strcmp(fname, "RaiseException") != 0 &&
          strcmp(fname, "_setjmp") != 0 && strcmp(fname, "longjmp") != 0 && !trace64_runtime(dll))
        fn = trace_wrap64(fname, fn);
#endif
      iat[i] = (thunk_t)(uintptr_t)fn;
    }
  }
  return 0;
}

/* ---------- TLS ---------- */
static const uint8_t* tls_dir(struct wmod* m) {
  struct pe_info pi;
  uint32_t rva, size;
  if (!m->base || pe_parse(m->base, m->size, &pi, m->name) != 0) return 0;
  dir_of(&pi, DIR_TLS, &rva, &size);
  return rva ? m->base + rva : 0;
}

void pe_tls_attach(struct wmod* m, uint8_t* teb) {
  const uint8_t* td = tls_dir(m);
  uint64_t start, end, zfill;
  void** arr;
  uint8_t* blk;
  if (!td || m->tls_index < 0) return;
  start = RDP(td);
  end = RDP(td + PSZ);
  zfill = RD32(td + 4 * PSZ);
  arr = *(void***)(teb + TEB_TLSPTR);
  if (!arr || arr[m->tls_index]) return; /* ja tem (tls_setup e a thread nova se cruzaram) */
  blk = (uint8_t*)wzalloc((size_t)(end - start + zfill + 16));
  if (!blk) return;
  memcpy(blk, (const void*)(uintptr_t)start, (size_t)(end - start));
  arr[m->tls_index] = blk;
}

void pe_call_tls_callbacks(struct wmod* m, uint32_t reason) {
  const uint8_t* td = tls_dir(m);
  const thunk_t* cb;
  typedef void (WINAPI * tls_cb)(void*, uint32_t, void*);
  if (!td || !RDP(td + 3 * PSZ)) return;
  for (cb = (const thunk_t*)(uintptr_t)RDP(td + 3 * PSZ); *cb; cb++)
    ((tls_cb)(uintptr_t)*cb)(m->base, reason, 0);
}

void wtrack_each_teb(struct wproc* p, void (*fn)(uint8_t* teb, void* arg), void* arg); /* util.c */
static void tls_attach_cb(uint8_t* teb, void* arg) { pe_tls_attach((struct wmod*)arg, teb); }

static void tls_setup(struct wmod* m) {
  const uint8_t* td = tls_dir(m);
  struct wproc* p = wp();
  if (!td || m->tls_index >= 0) return; /* o EXE ja recebeu o seu (pe_load) */
  if (p->tls_next >= TLS_MODS) {
    wsay(m->name, ": TLS demais");
    return;
  }
  m->tls_index = p->tls_next++;
  if (RDP(td + 2 * PSZ)) *(uint32_t*)(uintptr_t)RDP(td + 2 * PSZ) = (uint32_t)m->tls_index;
  /* A thread que esta carregando ja recebe o bloco; as novas, ao nascer. As
   * que ja existiam tambem precisam (o Windows faz isso no LoadLibrary desde
   * o Vista): sem ele o chromecompaneros.dll, carregado com o navegador ja
   * rodando, lia a variavel thread_local de outra thread em
   * [TEB+0x58][_tls_index] = NULL e o Chrome fechava (30/11/2026). */
  pe_tls_attach(m, wteb());
  if (p->teb) pe_tls_attach(m, p->teb);
  wtrack_each_teb(p, tls_attach_cb, m);
}

void pe_tls_attach_all(uint8_t* teb) {
  struct wmod* m;
  for (m = wp()->mods; m; m = m->next)
    if (m->tls_index >= 0) pe_tls_attach(m, teb);
}

/* DLL_THREAD_ATTACH (2) / DLL_THREAD_DETACH (3) na thread corrente. */
void pe_thread_notify(uint32_t reason) {
  struct wmod* m;
  typedef int (WINAPI * dllmain_fn)(void*, uint32_t, void*);
  for (m = wp()->mods; m; m = m->next) {
    if (!m->base) continue;
    if (m->is_dll && !__atomic_load_n(&m->attached, __ATOMIC_ACQUIRE)) continue; /* ainda carregando */
    pe_call_tls_callbacks(m, reason);
    if (m->is_dll && m->entry) ((dllmain_fn)(uintptr_t)m->entry)(m->base, reason, 0);
  }
}

/* ---------- carga ---------- */
const char* wine_dir(const char* rel); /* file.c */
/* Pasta da DLL que esta resolvendo os imports agora (por thread). Uma DLL
 * carregada pelo caminho completo acha as suas dependencias na propria pasta,
 * como no LoadLibraryEx com LOAD_WITH_ALTERED_SEARCH_PATH (o process.dlopen do
 * Node usa assim): o discord_voice.node importa a mediapipe.dll que fica ao
 * lado dele, e sem isto o renderer do Discord saia com 0xC0000139. */
#define DEPDIR_N 16
static struct {
  void* thr;
  const char* dir;
} depdir_tab[DEPDIR_N];
static const char* depdir_get(void) {
  void* t = wthread();
  int i;
  for (i = 0; i < DEPDIR_N; i++)
    if (depdir_tab[i].thr == t && t) return depdir_tab[i].dir;
  return 0;
}
/* devolve o anterior desta thread (para restaurar), ou (char*)-1 se nao coube */
static const char* depdir_set(const char* dir) {
  void* t = wthread();
  const char* old;
  int i, fr = -1;
  if (!t) return (const char*)-1;
  wlock();
  for (i = 0; i < DEPDIR_N; i++) {
    if (depdir_tab[i].thr == t) {
      old = depdir_tab[i].dir;
      if (dir) depdir_tab[i].dir = dir;
      else depdir_tab[i].thr = 0;
      wunlock();
      return old;
    }
    if (!depdir_tab[i].thr && fr < 0) fr = i;
  }
  if (dir && fr >= 0) {
    depdir_tab[fr].dir = dir;
    depdir_tab[fr].thr = t;
    wunlock();
    return 0;
  }
  wunlock();
  return dir ? (const char*)-1 : 0;
}

static int find_file(const char* name, char* out, int max) {
  char dir[160];
  char cand[200];
  struct wproc* p = wp();
  int i;
  if (strchr(name, '\\') || strchr(name, ':') || strchr(name, '/')) {
    char np[300];
    wpath(name, np, (int)sizeof(np)); /* tira o \\?\ e o \??\, troca / por \ */
    if (k_fsize(np) > 0) {
      strncpy(out, np, (size_t)max - 1);
      out[max - 1] = 0;
      return 0;
    }
    if (wine_debug) wlog("DLL nao encontrada: ", np);
    return -1;
  }
  /* pasta do EXE */
  if (p->exe && p->exe->path[0]) {
    strcpy(dir, p->exe->path);
    for (i = (int)strlen(dir) - 1; i >= 0 && dir[i] != '\\'; i--) {
    }
    dir[i + 1] = 0;
    strcpy(cand, dir);
    strcat(cand, name);
    if (k_fsize(cand) > 0) goto ok;
  }
  {
    const char* dd = depdir_get(); /* pasta da DLL que importa (ver depdir_tab) */
    if (dd && strlen(dd) + strlen(name) < sizeof(cand)) {
      strcpy(cand, dd);
      strcat(cand, name);
      if (k_fsize(cand) > 0) goto ok;
    }
  }
  /* a pasta de sistema que o GetSystemDirectory devolve (D:\WINE\SYSTEM32):
   * os instaladores gravam ali. Sem ela o Lucrativo (instalado pelo setup)
   * nao achava o dbxfb.dll nem o libeay32.dll e dava "servidor nao
   * localizado" / erro 0x8000FFFF. Mesma ordem do Windows: pasta do EXE,
   * depois a de sistema. */
#ifdef __i386__
  /* EXE de 32 bits: as DLLs de 32 bits ficam no SysWOW64 (o System32 tem
   * as de 64 que o mesmo instalador pos ali) */
  {
    const char* w = wine_dir("SYSWOW64");
    if (strlen(w) + 1 + strlen(name) < sizeof(cand)) {
      strcpy(cand, w);
      strcat(cand, "\\");
      strcat(cand, name);
      if (k_fsize(cand) > 0) goto ok;
    }
  }
#endif
  {
    const char* sys = wine_dir("SYSTEM32");
    if (strlen(sys) + 1 + strlen(name) < sizeof(cand)) {
      strcpy(cand, sys);
      strcat(cand, "\\");
      strcat(cand, name);
      if (k_fsize(cand) > 0) goto ok;
    }
  }
  /* PATHSODOS\WINE\SYSTEM32, depois D:\SODOS\WINE\SYSTEM32 */
  if (k_getenv("PATHSODOS", dir, (int)sizeof(dir)) <= 0) strcpy(dir, "U:\\SODOS");
  strcpy(cand, dir);
  strcat(cand, "\\WINE\\SYSTEM32\\");
  strcat(cand, name);
  if (k_fsize(cand) > 0) goto ok;
  strcpy(cand, "D:\\SODOS\\WINE\\SYSTEM32\\");
  strcat(cand, name);
  if (k_fsize(cand) > 0) goto ok;
  return -1;
ok:
  strncpy(out, cand, (size_t)max - 1);
  out[max - 1] = 0;
  return 0;
}

void* k_win_lowmem(unsigned addr, unsigned size);

/* ---------- cache de arquivos de imagem grandes ----------
 * O Chromium abre o mesmo Claude.exe (250 MB) em varios processos (crashpad,
 * renderer, GPU). Ler do disco de novo, numa tarefa do WIN e disputando a CPU,
 * levava minutos. O arquivo fica em memoria sem dono (compartilhada) enquanto
 * houver processo do WINE; cada processo ainda monta e reloca a sua imagem. */
void* k_malloc_shared(uint32_t n);
void k_free_shared(void* p);
#define IMG_CACHE_MIN (8u << 20)
#define IMG_CACHE_MAX 8
static struct {
  char path[160];
  int size;
  uint8_t* data;
} img_cache[IMG_CACHE_MAX];
static volatile int img_lock, live_procs;
static void ic_lock(void) {
  wglock(&img_lock);
}
static void ic_unlock(void) { wgunlock(&img_lock); }
static void* img_cache_get(const char* path, int size) {
  int i;
  void* d = 0;
  if (size < (int)IMG_CACHE_MIN) return 0;
  ic_lock();
  for (i = 0; i < IMG_CACHE_MAX; i++)
    if (img_cache[i].data && img_cache[i].size == size && wstreq(img_cache[i].path, path)) d = img_cache[i].data;
  ic_unlock();
  return d;
}
/* file ja e memoria compartilhada: passa a ser do cache (1) ou nao coube (0) */
static int img_cache_put(const char* path, int size, uint8_t* file) {
  int i, done = 0;
  ic_lock();
  for (i = 0; i < IMG_CACHE_MAX && !done; i++)
    if (!img_cache[i].data) {
      strncpy(img_cache[i].path, path, sizeof(img_cache[i].path) - 1);
      img_cache[i].size = size;
      img_cache[i].data = file;
      done = 1;
    }
  ic_unlock();
  return done;
}
/* main.c: um processo do WINE a mais / a menos; sem nenhum, o cache sai */
void wimg_cache_proc(int delta) {
  int i;
  if (__sync_add_and_fetch(&live_procs, delta) > 0) return;
  ic_lock();
  for (i = 0; i < IMG_CACHE_MAX; i++)
    if (img_cache[i].data) {
      wshared_free(img_cache[i].data);
      img_cache[i].data = 0;
    }
  ic_unlock();
}
/* o arquivo lido no pe_load: grande = memoria compartilhada (alta ou baixa) */
static void img_file_free(uint8_t* file, int fsz) {
  if (fsz >= (int)IMG_CACHE_MIN) wshared_free(file);
  else k_free(file);
}

#ifndef __i386__
/* 64 bits: o pedido acima de 4 GB falhou (cota do SET HIMEM ou nenhum bloco
 * contiguo) e a imagem, ou a copia do arquivo dela, cairia na arena baixa,
 * que e de todos e pouca (887 MB num PC com 943 MB de RAM abaixo de 4 GB). Em
 * 19/12/2026 o claude.exe do Code (392 MB de imagem, 307 MB de arquivo) caiu
 * ali sem aviso: sobraram 100 MB, o ZLauncher (32 bits) nao abria e cada
 * claude.exe novo (o rg do Grep) saia com "sem memoria para a imagem". Agora
 * a queda vai para a serial com os numeros, e o que e grande nao cai (1): o
 * programa nao abre e os outros seguem.
 * Teto: 64 MB ou 1/8 da arena baixa, o maior (887 MB: 110 MB; num PC com
 * 3 GB de arena: 384 MB). Sem RAM acima de 4 GB ou com SET HIMEM=0 (cota 0)
 * a arena baixa e o unico lugar: vale tudo. */
static int low_too_big(const char* path, uint64_t size, const char* what) {
  void k_hminfo(uint64_t* quota, uint64_t* used, uint64_t* total_ram);
  uint64_t q = 0, u = 0, t = 0;
  unsigned lt = 0, lf = 0, lim;
  k_hminfo(&q, &u, &t);
  k_meminfo(&lt, &lf);
  wlog("nao coube acima de 4 GB: ", path);
  wlog("  o que: ", what);
  wlogx("  tamanho (MB) ", size >> 20);
  wlogx("  HIMEM cota (MB) ", q >> 20);
  wlogx("  HIMEM usado (MB) ", u >> 20);
  wlogx("  RAM total (MB) ", t >> 20);
  wlogx("  arena baixa livre (MB) ", (uint64_t)(lf >> 20));
  lim = lt / 8u;
  if (lim < (64u << 20)) lim = 64u << 20;
  if (!q || size < lim) return 0;
  wsay(path, ": sem memoria acima de 4 GB (SET HIMEM, ou feche programas); grande demais para a arena baixa");
  return 1;
}
#else
#define low_too_big(path, size, what) 0
#endif

#ifdef __i386__
/* Bytes do arquivo que a imagem usa: cabecalhos e o fim da ultima secao. O
 * resto e "overlay" (instaladores Inno Setup e NSIS guardam ali os dados:
 * 212 MB no do Lazarus 4.8), que o proprio programa le do disco. 0 = nao deu
 * para saber, le tudo. */
static int pe_file_need(const char* path, int fsz) {
  enum { HN = 65536 };
  uint8_t* h = (uint8_t*)k_malloc(HN);
  int n, need = 0;
  uint32_t pe, opt, nsect, optsz, i, sh;
  if (!h) return 0;
  n = k_fread(path, 0, (char*)h, fsz < HN ? fsz : HN);
  if (n < 0x40 || h[0] != 'M' || h[1] != 'Z') goto out;
  pe = RD32(h + 0x3C);
  if (pe + 24 > (uint32_t)n || RD32(h + pe) != 0x00004550u) goto out;
  nsect = RD16(h + pe + 6);
  optsz = RD16(h + pe + 20);
  opt = pe + 24;
  if (opt + 64 > (uint32_t)n || opt + optsz + 40u * nsect > (uint32_t)n) goto out;
  sh = RD32(h + opt + 60); /* SizeOfHeaders (igual em PE32 e PE32+) */
  need = (int)sh;
  for (i = 0; i < nsect; i++) {
    const uint8_t* s = h + opt + optsz + 40 * i;
    uint32_t end = RD32(s + 20) + RD32(s + 16);
    if (RD32(s + 16) && end > (uint32_t)need) need = (int)end;
  }
  if (need <= 0 || need > fsz) need = 0;
out:
  k_free(h);
  return need;
}
#endif

#ifdef __i386__
/* WINE32: reserva para a DLL gigante da pasta do programa. A libcef.dll (CEF,
 * 119 MB de imagem) so carrega depois do .NET e do resto do programa, e ate
 * la os blocos pequenos do processo (que preferem enderecos baixos) roem o
 * unico buraco grande de uma arena picada: 1195 MB livres, um buraco de
 * 120 MB, e o ZLauncher saia com 0xC0000139 (18/12/2026). O bloco e pego
 * quando o EXE carrega e entregue ao carregador quando a DLL chega; se ela
 * nao vier, o kernel o solta no fim do processo. */
static struct big_slot {
  struct wproc* p;
  DWORD pid;
  uint8_t* blk;
  uint32_t size;
} big_slots[8];
static void big_slot_reserve(const char* exe_path) {
  struct wproc* p = wp();
  char cand[300];
  uint8_t hdr[1024];
  uint32_t pe_off, size_image;
  uint8_t* b;
  int n = (int)strlen(exe_path), i, k = -1;
  if (n + 12 >= (int)sizeof(cand)) return;
  strcpy(cand, exe_path);
  while (n > 0 && cand[n - 1] != '\\' && cand[n - 1] != '/') n--;
  strcpy(cand + n, "libcef.dll");
  if (k_fsize(cand) < (int)(64u << 20)) return;
  if (k_fread(cand, 0, (char*)hdr, (int)sizeof(hdr)) != (int)sizeof(hdr)) return;
  memcpy(&pe_off, hdr + 0x3c, 4);
  if (pe_off > sizeof(hdr) - 0x60 || hdr[pe_off] != 'P' || hdr[pe_off + 1] != 'E') return;
  memcpy(&size_image, hdr + pe_off + 24 + 56, 4);
  if (size_image < (64u << 20) || size_image > (512u << 20)) return;
  b = (uint8_t*)k_malloc_aligned(size_image, 0x10000);
  if (!b) {
    wlogx("reserva para a libcef.dll: sem bloco contiguo, bytes ", size_image);
    return;
  }
  wlock();
  for (i = 0; i < 8; i++)
    if (!big_slots[i].blk || big_slots[i].pid != (big_slots[i].p ? big_slots[i].p->pid : 0)) k = i;
  if (k < 0) k = 0; /* cheia: a mais antiga fica sem registro (o kernel solta no fim do dono) */
  big_slots[k].p = p;
  big_slots[k].pid = p->pid;
  big_slots[k].blk = b;
  big_slots[k].size = size_image;
  wunlock();
  wlogx("reserva para a libcef.dll guardada, bytes ", size_image);
}
static uint8_t* big_slot_take(uint32_t size) {
  struct wproc* p = wp();
  uint8_t* b = 0;
  int i;
  wlock();
  for (i = 0; i < 8 && !b; i++)
    if (big_slots[i].blk && big_slots[i].p == p && big_slots[i].pid == p->pid && big_slots[i].size >= size) {
      b = big_slots[i].blk;
      big_slots[i].blk = 0;
    }
  wunlock();
  return b;
}
#endif

struct wmod* pe_load(const char* name, int is_exe) {
  int fixed = 0;
  char path[300];
  struct wmod* m;
  struct pe_info pi;
  uint8_t* file;
  uint8_t* base;
  int fsz, i, cached = 0, high = 0, trimmed = 0;
  int stream_fsz = 0; /* WINE32: > 0 = secoes lidas direto do disco (tamanho do arquivo) */
  if (!is_exe) {
    m = pe_find(name);
    if (m) return m;
    /* DLLs do sistema sao embutidas; .dll em disco so se nao houver a embutida
     * (fora o vcruntime140 que o programa traz) */
    m = app_crt_on_disk(name) || mesa_gl_on_disk(name) ? 0 : builtin_load(name);
    if (m) return m;
  }
  if (find_file(name, path, (int)sizeof(path)) != 0) {
    if (is_exe) wsay("nao achei ", name);
    else { /* runtime do Visual C (msvcr71, msvcr90...) que o programa nao trouxe:
            * o msvcrt embutido atende (o que estiver na pasta tem preferencia) */
      char n[WMOD_NAME];
      int k = 5;
      norm_name(n, name);
      wlower(n, n, (int)sizeof(n));
      if (strncmp(n, "msvcr", 5) == 0 && n[5] >= '0' && n[5] <= '9') {
        while (n[k] >= '0' && n[k] <= '9') k++;
        if (strcmp(n + k, ".dll") == 0 && (m = mod_new(name)) != 0) {
          m->builtin = 1;
          m->is_dll = 1;
          wlog("runtime do Visual C ausente, usa o msvcrt embutido: ", n);
          return m;
        }
      }
    }
    return 0;
  }
  fsz = k_fsize(path);
  file = (uint8_t*)img_cache_get(path, fsz);
  cached = file != 0;
#ifdef __i386__
  /* WINE32: sem memoria compartilhada acima de 4 GB, o arquivo inteiro ia
   * para a arena baixa e ficava no cache ate o ultimo processo do WINE32
   * sair (um kill nao chega ao wimg_cache_proc). O instalador do Lazarus
   * prendia assim 212 MB. Le so o que a imagem usa, fora do cache. */
  if (!cached && fsz >= (int)IMG_CACHE_MIN) {
    int need = pe_file_need(path, fsz);
    if (need > 0 && need < fsz - (int)(1u << 20)) {
      fsz = need;
      trimmed = 1;
    }
  }
  /* Imagem grande: so os cabecalhos vao para a memoria e cada secao e lida
   * do disco direto no lugar. A copia inteira do arquivo pedia um segundo
   * bloco contiguo do tamanho da DLL (libcef.dll: 117 MB de arquivo mais
   * 119 MB de imagem), que uma arena picada nao tem. */
  if (!cached && fsz >= (int)(32u << 20)) {
    stream_fsz = fsz;
    fsz = 256 * 1024;
    trimmed = 1;
  }
#endif
  /* grande: lido direto em memoria compartilhada, que vira o cache (acima de
   * 4 GB quando o kernel deixa: Claude.exe, claude.exe e chrome.dll somam
   * 935 MB que antes ocupavam a arena baixa) */
  if (!file && fsz >= (int)IMG_CACHE_MIN) {
    file = (uint8_t*)wshared_high_alloc((uint64_t)fsz + 1u, 16);
    if (!file && low_too_big(path, (uint64_t)fsz, "arquivo")) return 0;
    if (!file) file = (uint8_t*)k_malloc_shared((unsigned)fsz + 1u);
  } else if (!file) {
    file = (uint8_t*)k_malloc((unsigned)fsz + 1u);
  }
  if (!file) {
    wsay("sem memoria para ", path);
    return 0;
  }
  if (!cached && (trimmed ? k_fread(path, 0, (char*)file, fsz) : k_fload(path, (char*)file, fsz + 1)) != fsz) {
    wsay("erro lendo ", path);
    img_file_free(file, fsz);
    return 0;
  }
  if (!cached && !trimmed && fsz >= (int)IMG_CACHE_MIN && img_cache_put(path, fsz, file)) cached = 1;
  if (pe_parse(file, (uint32_t)fsz, &pi, path) != 0) {
    if (!cached) img_file_free(file, fsz);
    return 0;
  }
  /* LoadLibrary de um EXE vale no Windows (mapeia sem chamar a entrada): o
   * coreclr carrega assim o assembly principal (WhatsApp.Root.dll, IL sem a
   * marca de DLL) e, se falhar, desiste com 0x8007007E */
  if (is_exe && pi.il32) {
    wsay(path, ": EXE do .NET de 32 bits num programa de 64 bits");
    if (!cached) img_file_free(file, fsz);
    return 0;
  }
  if (is_exe && (pi.chars & 0x2000)) {
    wsay(path, ": e uma DLL, nao um EXE");
    if (!cached) img_file_free(file, fsz);
    return 0;
  }
#ifdef __i386__
  /* EXE de 32 bits sem LARGEADDRESSAWARE: no Windows tudo dele fica abaixo de
   * 2 GB (heaps bem embaixo). Daqui em diante o kernel da a este processo
   * blocos abaixo de 1 GB / 2 GB quando houver (kernel 363+). O IBObjects do
   * IBOConsole somava ponteiros 0xB... como Integer e dava "Integer
   * overflow" ao abrir os dados de uma tabela. */
  if (is_exe && !(pi.chars & 0x20)) {
    int (*mem_low)(int) = (int (*)(int))k_dl_sym(0, "k_mem_low", 0);
    if (mem_low && mem_low(1)) wlog("memoria abaixo de 2 GB (EXE sem LARGEADDRESSAWARE): ", path);
  }
#endif
  {
    uint32_t rrva, rsz;
    dir_of(&pi, DIR_BASERELOC, &rrva, &rsz);
    if ((!rrva || !rsz || (pi.chars & 1)) && pi.image_base < 0x100000000ull) {
      /* sem relocacoes: so serve no endereco pedido (kernel/wine.h) */
      base = (uint8_t*)k_win_lowmem((unsigned)pi.image_base, pi.size_image);
      if (!base && pe_movable(&pi)) goto anywhere;
      if (!base) {
        wsay(path, ": base fixa fora da faixa 0x110000-0x9F0000 do SODOS, imagem grande demais ou sem memoria");
        if (!cached) img_file_free(file, fsz);
        return 0;
      }
      fixed = 1;
    } else if (!rrva || !rsz || (pi.chars & 1)) {
      /* x64 sem relocacoes, base acima de 4 GB (o padrao do link x64 e
       * 0x140000000, ex.: instaladores NSIS): bloco do hm exatamente ali. O
       * kernel deixa 0x140000000..0x150000000 livre para isso (mm.c). */
      void* (*hm_at)(uint64_t, uint64_t) = (void* (*)(uint64_t, uint64_t))k_dl_sym(0, "k_hmalloc_at", 0);
      /* 0x100000000 (todo EXE de 64 bits do Free Pascal/Lazarus): o kernel
       * da a cada processo quadros proprios ali (vspace.c, k_win_himem), e o
       * fpc, o ppcx64 e a IDE rodam juntos com a mesma base. Os quadros sao
       * do kernel e voltam no fim do processo, como os da janela baixa. */
      void* (*hi_at)(uint64_t, uint64_t) = (void* (*)(uint64_t, uint64_t))k_dl_sym(0, "k_win_himem", 0);
      base = 0;
      if (hi_at && pi.image_base >= 0x100000000ull && pi.image_base < 0x104000000ull) {
        base = (uint8_t*)hi_at(pi.image_base, pi.size_image);
        if (base) fixed = 1;
      }
      if (!base)
        base = hm_at && (pi.image_base & 0xFFFFull) == 0 ? (uint8_t*)hm_at(pi.image_base, pi.size_image) : 0;
      if (!base && pe_movable(&pi)) goto anywhere;
      if (!base) {
        wsay(path, hm_at ? ": base fixa e o endereco nao esta livre no SODOS (outro EXE de base fixa rodando, ou sem RAM ali)"
                         : ": sem relocacoes (base fixa acima de 4 GB); o kernel precisa do k_hmalloc_at");
        if (!cached) img_file_free(file, fsz);
        return 0;
      }
      high = 1;
    } else {
    anywhere:
      /* acima de 4 GB quando der (codigo x64 com relocacoes roda em qualquer
       * endereco): a arena baixa e pouca para 4 processos do Chromium com
       * 260 MB de imagem cada */
      base = (uint8_t*)k_hmalloc(pi.size_image, 0x10000);
      high = base != 0;
#ifdef __i386__
      if (!base && !is_exe && pi.size_image >= (64u << 20)) base = big_slot_take(pi.size_image);
#endif
      if (!base && low_too_big(path, pi.size_image, "imagem")) {
        if (!cached) img_file_free(file, fsz);
        return 0;
      }
      if (!base) base = (uint8_t*)wlow_alloc_keep(pi.size_image, 0x10000);
    }
  }
  if (!base) {
    wsay("sem memoria para a imagem de ", path);
    if (!cached) img_file_free(file, fsz);
    return 0;
  }
  memset(base, 0, pi.size_image);
  memcpy(base, file, pi.size_headers);
  for (i = 0; i < pi.nsect; i++) {
    const uint8_t* s = pi.sect + 40 * i;
    uint32_t vsz = RD32(s + 8), va = RD32(s + 12), rsz = RD32(s + 16), roff = RD32(s + 20);
    uint32_t n = rsz < vsz || !vsz ? rsz : vsz;
    if (va + (vsz > rsz ? vsz : rsz) > pi.size_image || roff + n > (uint32_t)(stream_fsz ? stream_fsz : fsz)) {
      wsay(path, ": secao fora da imagem");
      if (!fixed) {
        if (high) k_hfree(base);
        else k_free(base);
      }
      if (!cached) img_file_free(file, fsz);
      return 0;
    }
    if (!stream_fsz) memcpy(base + va, file + roff, n);
    else if (n && k_fread(path, roff, (char*)(base + va), (int)n) != (int)n) {
      wsay("erro lendo uma secao de ", path);
      if (!fixed) {
        if (high) k_hfree(base);
        else k_free(base);
      }
      img_file_free(file, fsz);
      return 0;
    }
  }
  if (!cached) img_file_free(file, fsz);
  /* daqui em diante a imagem mapeada tem os cabecalhos */
  if (pe_parse(base, pi.size_image, &pi, path) != 0 || relocate(base, &pi, path) != 0) {
    if (!fixed) {
      if (high) k_hfree(base);
      else k_free(base);
    }
    return 0;
  }
  m = mod_new(is_exe ? path : name);
  if (!m) return 0;
  strncpy(m->path, path, sizeof(m->path) - 1);
  m->base = base;
  m->size = pi.size_image;
  /* EXE carregado como DLL: sem entrada (nao vira DllMain) */
  m->entry = pi.entry && !pi.il32 && (is_exe || (pi.chars & 0x2000)) ? (uint64_t)(uintptr_t)(base + pi.entry) : 0;
  m->is_dll = !is_exe;
  m->stack_reserve = pi.il32 ? 0 : (uint32_t)OPT_STACK(pi.opt);
  dir_of(&pi, DIR_EXCEPTION, &m->pdata_rva, &m->pdata_size);
  vm_register_image(base, pi.size_image);
  { /* VirtualQuery responde a protecao de cada secao (o Chromium confere a
     * secao "somente leitura" do base::ProtectedMemory) */
    void vm_image_prot(uint8_t* a, size_t n, DWORD characteristics); /* vm.c */
    vm_image_prot(base, pi.size_headers, 0x40000000u); /* cabecalhos: leitura */
    for (i = 0; i < pi.nsect; i++) {
      const uint8_t* s = pi.sect + 40 * i;
      uint32_t vsz = RD32(s + 8), va = RD32(s + 12), rsz = RD32(s + 16);
      vm_image_prot(base + va, vsz ? vsz : rsz, RD32(s + 36));
    }
  }
  if (is_exe) {
    wp()->exe = m;
    *(uintptr_t*)(wp()->peb + PEB_IMAGEBASE) = (uint64_t)(uintptr_t)base;
#ifdef __i386__
    big_slot_reserve(path);
#endif
  }
  wlog("carregado ", path);
  if (wine_debug) wlogx("  base ", (uint64_t)(uintptr_t)base);
  if (pi.il32) return m; /* IL puro de 32 bits: o coreclr so le os dados */
  /* o EXE fica com o indice 0 do TLS, antes das DLLs dele: compilado com /GA,
   * ele le [TEB+0x58][0] sem olhar o _tls_index (OfficeClickToRun.exe) */
  if (is_exe) tls_setup(m);
  if (!is_exe && (strchr(name, '\\') || strchr(name, '/'))) {
    /* DLL pelo caminho: as dependencias tambem na pasta dela */
    char* dd = (char*)k_malloc((unsigned)strlen(path) + 1);
    const char* old;
    int r;
    if (dd) {
      strcpy(dd, path);
      for (i = (int)strlen(dd) - 1; i >= 0 && dd[i] != '\\'; i--) {
      }
      dd[i + 1] = 0;
    }
    old = dd ? depdir_set(dd) : (const char*)-1;
    r = resolve_imports(m, &pi);
    if (old != (const char*)-1) {
      if (old) depdir_set(old);
      else depdir_set(0);
    }
    if (dd) k_free(dd);
    if (r != 0) return 0;
  } else if (resolve_imports(m, &pi) != 0) {
    return 0;
  }
  tls_setup(m);
  if (m->is_dll) {
    typedef int (WINAPI * dllmain_fn)(void*, uint32_t, void*);
    pe_call_tls_callbacks(m, 1);
    if (m->entry && !((dllmain_fn)(uintptr_t)m->entry)(base, 1, 0)) {
      wsay(m->name, ": DllMain recusou");
      return 0;
    }
    __atomic_store_n(&m->attached, 1, __ATOMIC_RELEASE);
  }
  return m;
}

void pe_detach_all(void) {
  struct wmod* m;
  typedef int (WINAPI * dllmain_fn)(void*, uint32_t, void*);
  for (m = wp()->mods; m; m = m->next) {
    if (!m->base || !m->is_dll || !m->attached) continue;
    pe_call_tls_callbacks(m, 0);
    if (m->entry) ((dllmain_fn)(uintptr_t)m->entry)(m->base, 0, (void*)1);
  }
}

/* ---------- recursos ---------- */
static const uint8_t* res_entry(const uint8_t* rsrc, const uint8_t* dir, uintptr_t id, int any) {
  uint32_t nnamed = RD16(dir + 12), nid = RD16(dir + 14), i;
  const uint8_t* e = dir + 16;
  for (i = 0; i < nnamed + nid; i++, e += 8) {
    uint32_t name = RD32(e);
    if (any) return e;
    if (id < 0x10000) {
      if (!(name & 0x80000000u) && name == (uint32_t)id) return e;
    } else if (name & 0x80000000u) {
      const uint8_t* ns = rsrc + (name & 0x7FFFFFFFu);
      const wchar16* want = (const wchar16*)id;
      uint32_t len = RD16(ns), k;
      for (k = 0; k < len; k++) {
        wchar16 a = ((const wchar16*)(ns + 2))[k], b = want[k];
        if (a >= 'a' && a <= 'z') a = (wchar16)(a - 32);
        if (b >= 'a' && b <= 'z') b = (wchar16)(b - 32);
        if (a != b || !b) break;
      }
      if (k == len && !want[len]) return e;
    }
  }
  return 0;
}

const uint8_t* pe_find_resource(struct wmod* m, uintptr_t type, uintptr_t name, uint32_t* size) {
  struct pe_info pi;
  uint32_t rva, rsz;
  const uint8_t* rsrc;
  const uint8_t* e;
  if (!m || !m->base || pe_parse(m->base, m->size, &pi, m->name) != 0) return 0;
  dir_of(&pi, 2, &rva, &rsz);
  if (!rva) return 0;
  rsrc = m->base + rva;
  e = res_entry(rsrc, rsrc, type, 0);
  if (!e || !(RD32(e + 4) & 0x80000000u)) return 0;
  e = res_entry(rsrc, rsrc + (RD32(e + 4) & 0x7FFFFFFFu), name, 0);
  if (!e || !(RD32(e + 4) & 0x80000000u)) return 0;
  e = res_entry(rsrc, rsrc + (RD32(e + 4) & 0x7FFFFFFFu), 0, 1);
  if (!e || (RD32(e + 4) & 0x80000000u)) return 0;
  e = rsrc + RD32(e + 4); /* IMAGE_RESOURCE_DATA_ENTRY: rva, size, codepage, 0 */
  if (size) *size = RD32(e + 4);
  return e;
}
