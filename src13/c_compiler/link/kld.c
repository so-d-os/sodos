/* kld.c - linker do kernel do SODOS: objetos ELF64 relocaveis (cc -m64,
 * nasm -f elf64, gcc) -> kernel.elf (ET_EXEC) e kernel.bin (imagem plana).
 *
 * Faz o mesmo que o ld com o kernel/linker.ld:
 *
 *   . = base (0x01000000)
 *   .text   : *(.text*)       na ordem dos arquivos e, em cada um, das secoes
 *   .rodata : *(.rodata*)
 *   .data   : *(.data*)
 *   .bss    : __bss_start = .; *(.bss*) *(COMMON); __bss_end = .;
 *   /DISCARD/ : .eh_frame, .note.*, .comment
 *
 * Com -q (--emit-relocs do ld) o ELF guarda .rela.text/.rela.rodata/.rela.data
 * com r_offset no endereco final; as static ficam no .symtab depois do
 * STT_FILE do seu arquivo (o TROCA as acha como arquivo:nome).
 *
 *   kld [-base 0x01000000] [-e kernel_entry] [-q] [-D nome=valor]
 *       -o kernel.elf [-bin kernel.bin] [-map] a.o b.o ...
 *
 * Le e grava os campos byte a byte (little endian), entao roda igual no
 * Linux (gcc) e no SODOS (cc de 32 bits). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned long long u64;
typedef long long i64;

/* ---------- utilidades ---------- */
static void die(const char* fmt, const char* a, const char* b) {
  fprintf(stderr, "kld: ");
  fprintf(stderr, fmt, a ? a : "", b ? b : "");
  fprintf(stderr, "\n");
  exit(1);
}

static void* xmalloc(unsigned long n) {
  void* p = calloc(1, n ? n : 1);
  if (!p) die("sem memoria%s%s", 0, 0);
  return p;
}

static unsigned rd16(const unsigned char* p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned rd32(const unsigned char* p) {
  return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}
static u64 rd64(const unsigned char* p) { return (u64)rd32(p) | ((u64)rd32(p + 4) << 32); }
static void wr16(unsigned char* p, unsigned v) {
  p[0] = (unsigned char)v;
  p[1] = (unsigned char)(v >> 8);
}
static void wr32(unsigned char* p, unsigned v) {
  p[0] = (unsigned char)v;
  p[1] = (unsigned char)(v >> 8);
  p[2] = (unsigned char)(v >> 16);
  p[3] = (unsigned char)(v >> 24);
}
static void wr64(unsigned char* p, u64 v) {
  wr32(p, (unsigned)v);
  wr32(p + 4, (unsigned)(v >> 32));
}

static u64 align_up(u64 v, u64 a) {
  if (a <= 1) return v;
  return (v + a - 1) / a * a;
}

/* ---------- ELF ---------- */
#define SHT_NULL 0
#define SHT_PROGBITS 1
#define SHT_SYMTAB 2
#define SHT_STRTAB 3
#define SHT_RELA 4
#define SHT_NOBITS 8
#define SHT_GROUP 17
#define SHF_WRITE 1
#define SHF_ALLOC 2
#define SHF_EXEC 4
#define SHN_UNDEF 0
#define SHN_ABS 0xFFF1
#define SHN_COMMON 0xFFF2
#define STB_LOCAL 0
#define STB_GLOBAL 1
#define STB_WEAK 2
#define STT_NOTYPE 0
#define STT_OBJECT 1
#define STT_FUNC 2
#define STT_SECTION 3
#define STT_FILE 4

enum { C_TEXT, C_RODATA, C_DATA, C_BSS, C_MB, NCLASS, C_DISCARD = -2, C_NONE = -1 };
static const char* class_name[NCLASS] = {".text", ".rodata", ".data", ".bss", ".multiboot"};
/* ordem na memoria; o .multiboot (-multiboot) vem antes do .text */
static const int layout_order[NCLASS] = {C_MB, C_TEXT, C_RODATA, C_DATA, C_BSS};
static int multiboot;   /* -multiboot: kernel_multiboot.elf do GRUB */
static int nclass_out;  /* secoes de classe no ELF: 4, ou 5 com o .multiboot */

typedef struct {
  const char* name;
  unsigned type;
  u64 flags;
  u64 off;
  u64 size;
  unsigned link;
  unsigned info;
  u64 align;
  u64 entsize;
  int cls;       /* C_* */
  u64 addr;      /* endereco final */
} Sec;

typedef struct {
  const char* name;
  u64 value;
  u64 size;
  unsigned shndx;
  int bind;
  int type;
  int gidx;      /* global: indice em gsyms; -1 local */
} Sym;

typedef struct {
  const char* path;
  unsigned char* b;
  long len;
  int nsec;
  Sec* sec;
  int symtab;
  int nsym;
  Sym* sym;
  const char* file_sym;   /* nome do STT_FILE */
} Obj;

typedef struct {
  const char* name;
  u64 value;
  u64 size;
  int defined;   /* 0 nao, 1 fraco, 2 forte */
  int is_abs;
  int type;
  int cls;       /* classe onde ficou (simbolo de secao) */
  int out_idx;   /* indice no .symtab de saida */
} GSym;

static Obj* objs;
static int nobj;
static GSym* gsyms;
static int ngsym, capgsym;
static int* ghash;
static int ghash_cap;

static unsigned hstr(const char* s) {
  unsigned h = 2166136261u;
  while (*s) h = (h ^ (unsigned char)*s++) * 16777619u;
  return h;
}

static int gfind(const char* name, int create) {
  unsigned h = hstr(name) & (unsigned)(ghash_cap - 1);
  while (ghash[h] >= 0) {
    if (!strcmp(gsyms[ghash[h]].name, name)) return ghash[h];
    h = (h + 1) & (unsigned)(ghash_cap - 1);
  }
  if (!create) return -1;
  if (ngsym >= capgsym) {
    GSym* n;
    capgsym = capgsym ? capgsym * 2 : 1024;
    n = (GSym*)xmalloc(sizeof(GSym) * (unsigned long)capgsym);
    if (ngsym) memcpy(n, gsyms, sizeof(GSym) * (unsigned long)ngsym);
    free(gsyms);
    gsyms = n;
  }
  if (ngsym * 2 >= ghash_cap) die("simbolos demais%s%s", 0, 0);
  memset(&gsyms[ngsym], 0, sizeof(GSym));
  gsyms[ngsym].name = name;
  gsyms[ngsym].out_idx = -1;
  gsyms[ngsym].cls = C_NONE;
  ghash[h] = ngsym;
  return ngsym++;
}

static int classify(const char* n, u64 flags, unsigned type) {
  if (!strcmp(n, ".eh_frame") || !strcmp(n, ".eh_frame_hdr") || !strncmp(n, ".note", 5) ||
      !strcmp(n, ".comment"))
    return C_DISCARD;
  if (!(flags & SHF_ALLOC)) return C_NONE;
  if (!strcmp(n, ".multiboot")) {
    if (!multiboot) die("'.multiboot' sem a opcao -multiboot%s%s", 0, 0);
    return C_MB;
  }
  if (!strncmp(n, ".text", 5)) return C_TEXT;
  if (!strncmp(n, ".rodata", 7)) return C_RODATA;
  if (!strncmp(n, ".data", 5)) return C_DATA;
  if (!strncmp(n, ".bss", 4)) return C_BSS;
  if (type == SHT_GROUP) return C_NONE;
  die("secao '%s' sem lugar no kernel (%s)", n, "");
  return C_NONE;
}

static void load_obj(Obj* o, const char* path) {
  FILE* f = fopen(path, "rb");
  unsigned char* b;
  u64 shoff;
  unsigned shentsize, shnum, shstrndx;
  const char* shstr;
  int i;
  if (!f) die("nao consegui abrir %s%s", path, 0);
  fseek(f, 0, SEEK_END);
  o->len = ftell(f);
  fseek(f, 0, SEEK_SET);
  b = (unsigned char*)xmalloc((unsigned long)o->len);
  if (fread(b, 1, (unsigned long)o->len, f) != (unsigned long)o->len) die("erro lendo %s%s", path, 0);
  fclose(f);
  o->b = b;
  o->path = path;
  if (o->len < 64 || b[0] != 0x7F || b[1] != 'E' || b[4] != 2 || rd16(b + 16) != 1 ||
      rd16(b + 18) != 62)
    die("%s nao e ELF64 relocavel x86-64%s", path, 0);
  shoff = rd64(b + 40);
  shentsize = rd16(b + 58);
  shnum = rd16(b + 60);
  shstrndx = rd16(b + 62);
  if (shnum == 0) shnum = rd32(b + shoff + 32); /* SHN_XINDEX: sh_size da secao 0 */
  if (shstrndx == 0xFFFF) shstrndx = rd32(b + shoff + 40);
  o->nsec = (int)shnum;
  o->sec = (Sec*)xmalloc(sizeof(Sec) * shnum);
  shstr = (const char*)b + rd64(b + shoff + (u64)shstrndx * shentsize + 24);
  o->symtab = -1;
  for (i = 0; i < (int)shnum; i++) {
    const unsigned char* s = b + shoff + (u64)i * shentsize;
    Sec* x = &o->sec[i];
    x->name = shstr + rd32(s);
    x->type = rd32(s + 4);
    x->flags = rd64(s + 8);
    x->off = rd64(s + 24);
    x->size = rd64(s + 32);
    x->link = rd32(s + 40);
    x->info = rd32(s + 44);
    x->align = rd64(s + 48);
    x->entsize = rd64(s + 56);
    x->cls = i ? classify(x->name, x->flags, x->type) : C_NONE;
    if (x->type == SHT_SYMTAB) o->symtab = i;
  }
  if (o->symtab >= 0) {
    Sec* st = &o->sec[o->symtab];
    const char* str = (const char*)b + o->sec[st->link].off;
    o->nsym = (int)(st->size / 24);
    o->sym = (Sym*)xmalloc(sizeof(Sym) * (unsigned long)o->nsym);
    for (i = 0; i < o->nsym; i++) {
      const unsigned char* s = b + st->off + (u64)i * 24;
      Sym* y = &o->sym[i];
      unsigned char info = s[4];
      y->name = str + rd32(s);
      y->bind = info >> 4;
      y->type = info & 15;
      y->shndx = rd16(s + 6);
      y->value = rd64(s + 8);
      y->size = rd64(s + 16);
      y->gidx = -1;
      if (y->type == STT_FILE && !o->file_sym) o->file_sym = y->name;
      if (y->shndx == SHN_COMMON) die("simbolo COMMON '%s' em %s (use -fno-common)", y->name, path);
    }
  }
}

/* ---------- saida ---------- */
static u64 base = 0x01000000ULL;
static u64 cls_start[NCLASS], cls_end[NCLASS], cls_align[NCLASS];
static unsigned char* image;   /* base .. fim do .data */
static u64 filesz, memsz;

/* relocacoes guardadas para o -q */
typedef struct {
  u64 off;
  unsigned type;
  int sym;      /* indice no .symtab de saida */
  i64 addend;
} ORel;
static ORel* orel[NCLASS];
static int norel[NCLASS], caporel[NCLASS];

static void add_orel(int cls, u64 off, unsigned type, int sym, i64 addend) {
  if (norel[cls] >= caporel[cls]) {
    ORel* n;
    caporel[cls] = caporel[cls] ? caporel[cls] * 2 : 4096;
    n = (ORel*)xmalloc(sizeof(ORel) * (unsigned long)caporel[cls]);
    if (norel[cls]) memcpy(n, orel[cls], sizeof(ORel) * (unsigned long)norel[cls]);
    free(orel[cls]);
    orel[cls] = n;
  }
  orel[cls][norel[cls]].off = off;
  orel[cls][norel[cls]].type = type;
  orel[cls][norel[cls]].sym = sym;
  orel[cls][norel[cls]].addend = addend;
  norel[cls]++;
}

/* .symtab de saida */
typedef struct {
  unsigned name;   /* indice na strtab */
  unsigned char info;
  unsigned shndx;
  u64 value;
  u64 size;
} OSym;
static OSym* osym;
static int nosym, caposym;
static char* ostr;
static unsigned nostr, capostr;

static unsigned add_str(const char* s) {
  unsigned n = (unsigned)strlen(s) + 1, at;
  if (nostr + n > capostr) {
    char* x;
    capostr = (capostr + n) * 2;
    x = (char*)xmalloc(capostr);
    if (nostr) memcpy(x, ostr, nostr);
    free(ostr);
    ostr = x;
  }
  at = nostr;
  memcpy(ostr + nostr, s, n);
  nostr += n;
  return at;
}

static int add_osym(const char* name, int bind, int type, unsigned shndx, u64 value, u64 size) {
  if (nosym >= caposym) {
    OSym* x;
    caposym = caposym ? caposym * 2 : 4096;
    x = (OSym*)xmalloc(sizeof(OSym) * (unsigned long)caposym);
    if (nosym) memcpy(x, osym, sizeof(OSym) * (unsigned long)nosym);
    free(osym);
    osym = x;
  }
  osym[nosym].name = name && *name ? add_str(name) : 0;
  osym[nosym].info = (unsigned char)((bind << 4) | type);
  osym[nosym].shndx = shndx;
  osym[nosym].value = value;
  osym[nosym].size = size;
  return nosym++;
}

/* buraco entre secoes do .text: os NOPs longos que o ld usa (ate 10 bytes) */
static const unsigned char nops[10][10] = {
  {0x90},
  {0x66, 0x90},
  {0x0f, 0x1f, 0x00},
  {0x0f, 0x1f, 0x40, 0x00},
  {0x0f, 0x1f, 0x44, 0x00, 0x00},
  {0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00},
  {0x0f, 0x1f, 0x80, 0x00, 0x00, 0x00, 0x00},
  {0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00},
  {0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00},
  {0x66, 0x2e, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00}};

static void nop_fill(unsigned char* p, u64 n) {
  while (n >= 10) {
    memcpy(p, nops[9], 10);
    p += 10;
    n -= 10;
  }
  if (n) memcpy(p, nops[n - 1], (unsigned long)n);
}

/* indice de secao de saida: 1 .text, 2 .rodata, 3 .data, 4 .bss */
static unsigned out_shndx(int cls) { return (unsigned)(cls + 1); }

static int cls_of_addr(u64 a) {
  int c;
  for (c = NCLASS - 1; c >= 0; c--)
    if (a >= cls_start[c]) return c;
  return C_TEXT;
}

int main(int argc, char** argv) {
  const char* out = NULL;
  const char* bin = NULL;
  const char* entry_name = "kernel_entry";
  int emit_relocs = 0, map = 0, oculta = 0, oi;
  const char* defs[64];
  int ndefs = 0;
  int i, c, k;
  u64 addr, entry = 0;
  int sec_sym[NCLASS];
  int bss_start_g, bss_end_g;

  /* @arquivo: argumentos (separados por espaco/linha) lidos do arquivo;
   * a linha de comando do SODOS nao cabe 100 objetos */
  {
    int na = 0, cap = argc + 16;
    char** av = (char**)xmalloc(sizeof(char*) * (unsigned long)cap);
    for (i = 0; i < argc; i++) {
      if (i > 0 && argv[i][0] == '@') {
        FILE* f = fopen(argv[i] + 1, "rb");
        char w[1024];
        int n = 0, ch;
        if (!f) die("nao consegui abrir %s%s", argv[i] + 1, 0);
        for (;;) {
          ch = fgetc(f);
          if (ch == EOF || ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t') {
            if (n) {
              w[n] = 0;
              if (na + 1 >= cap) {
                char** x;
                cap *= 2;
                x = (char**)xmalloc(sizeof(char*) * (unsigned long)cap);
                memcpy(x, av, sizeof(char*) * (unsigned long)na);
                av = x;
              }
              av[na] = (char*)xmalloc((unsigned long)n + 1);
              strcpy(av[na++], w);
              n = 0;
            }
            if (ch == EOF) break;
          } else if (n < 1000) {
            w[n++] = (char)ch;
          }
        }
        fclose(f);
      } else {
        if (na + 1 >= cap) {
          char** x;
          cap *= 2;
          x = (char**)xmalloc(sizeof(char*) * (unsigned long)cap);
          memcpy(x, av, sizeof(char*) * (unsigned long)na);
          av = x;
        }
        av[na++] = argv[i];
      }
    }
    argc = na;
    argv = av;
  }
  objs = (Obj*)xmalloc(sizeof(Obj) * (unsigned long)argc);
  for (i = 1; i < argc; i++) {
    const char* a = argv[i];
    if (!strcmp(a, "-o") && i + 1 < argc) out = argv[++i];
    else if (!strcmp(a, "-bin") && i + 1 < argc) bin = argv[++i];
    else if (!strcmp(a, "-e") && i + 1 < argc) entry_name = argv[++i];
    else if (!strcmp(a, "-base") && i + 1 < argc) base = strtoull(argv[++i], NULL, 0);
    else if (!strcmp(a, "-q")) emit_relocs = 1;
    else if (!strcmp(a, "-multiboot")) multiboot = 1;
    else if (!strcmp(a, "-oculta")) oculta = 1; /* .rela.* com SHT_LOUSER|tipo (GRUB) */
    else if (!strcmp(a, "-map")) map = 1;
    else if (!strcmp(a, "-D") && i + 1 < argc) {
      if (ndefs >= 64) die("-D demais%s%s", 0, 0);
      defs[ndefs++] = argv[++i];
    } else if (a[0] == '-') die("opcao desconhecida %s%s", a, 0);
    else load_obj(&objs[nobj++], a);
  }
  if (!out || !nobj) {
    fprintf(stderr, "uso: kld [-base N] [-e entrada] [-q] [-D nome=valor] -o kernel.elf "
                    "[-bin kernel.bin] [-map] a.o b.o ...\n");
    return 2;
  }

  /* 1. layout: classe a classe, arquivo a arquivo, secao a secao */
  nclass_out = multiboot ? NCLASS : NCLASS - 1;
  addr = base;
  for (oi = 0; oi < NCLASS; oi++) {
    u64 al = 1;
    c = layout_order[oi];
    if (c == C_MB && !multiboot) {
      cls_start[c] = cls_end[c] = addr;
      cls_align[c] = 1;
      continue;
    }
    if (c == C_MB) al = 8; /* ALIGN(8) do linker_multiboot.ld */
    for (i = 0; i < nobj; i++)
      for (k = 1; k < objs[i].nsec; k++)
        if (objs[i].sec[k].cls == c && objs[i].sec[k].align > al) al = objs[i].sec[k].align;
    cls_align[c] = al;
    addr = align_up(addr, al);
    cls_start[c] = addr;
    for (i = 0; i < nobj; i++)
      for (k = 1; k < objs[i].nsec; k++) {
        Sec* x = &objs[i].sec[k];
        if (x->cls != c) continue;
        addr = align_up(addr, x->align);
        x->addr = addr;
        addr += x->size;
      }
    cls_end[c] = addr;
  }
  filesz = cls_end[C_DATA] - base;
  memsz = cls_end[C_BSS] - base;

  /* 2. simbolos globais */
  ghash_cap = 1 << 18;
  ghash = (int*)xmalloc(sizeof(int) * (unsigned long)ghash_cap);
  for (i = 0; i < ghash_cap; i++) ghash[i] = -1;
  bss_start_g = gfind("__bss_start", 1);
  bss_end_g = gfind("__bss_end", 1);
  gsyms[bss_start_g].value = cls_start[C_BSS];
  gsyms[bss_start_g].defined = 2;
  gsyms[bss_start_g].cls = C_BSS;
  gsyms[bss_end_g].value = cls_end[C_BSS];
  gsyms[bss_end_g].defined = 2;
  gsyms[bss_end_g].cls = C_BSS;
  for (i = 0; i < ndefs; i++) {
    char name[256];
    const char* eq = strchr(defs[i], '=');
    int g, n;
    if (!eq) die("-D %s precisa de nome=valor%s", defs[i], 0);
    n = (int)(eq - defs[i]);
    if (n > 250) n = 250;
    memcpy(name, defs[i], (unsigned long)n);
    name[n] = 0;
    g = gfind(strcpy((char*)xmalloc((unsigned long)n + 1), name), 1);
    gsyms[g].value = strtoull(eq + 1, NULL, 0);
    gsyms[g].defined = 2;
    gsyms[g].is_abs = 1;
  }
  for (i = 0; i < nobj; i++) {
    Obj* o = &objs[i];
    for (k = 1; k < o->nsym; k++) {
      Sym* y = &o->sym[k];
      GSym* g;
      int def, gi;
      if (y->bind == STB_LOCAL) continue;
      gi = gfind(y->name, 1);
      y->gidx = gi;
      g = &gsyms[gi];
      if (y->shndx == SHN_UNDEF) continue;
      def = y->bind == STB_WEAK ? 1 : 2;
      if (def == 2 && g->defined == 2) die("simbolo '%s' definido duas vezes (%s)", y->name, o->path);
      if (def <= g->defined) continue;
      g->defined = def;
      g->type = y->type;
      g->size = y->size;
      if (y->shndx == SHN_ABS) {
        g->value = y->value;
        g->is_abs = 1;
      } else {
        Sec* x = &o->sec[y->shndx];
        if (x->cls < 0) die("'%s' esta numa secao descartada (%s)", y->name, o->path);
        g->value = x->addr + y->value;
        g->cls = x->cls;
        g->is_abs = 0;
      }
    }
  }

  /* 3. .symtab de saida: nulo, secoes, (arquivo + locais)*, globais */
  add_str("");
  add_osym("", 0, 0, 0, 0, 0);
  for (c = 0; c < NCLASS; c++)
    sec_sym[c] = c < nclass_out ? add_osym("", STB_LOCAL, STT_SECTION, out_shndx(c), cls_start[c], 0) : 0;
  for (i = 0; i < nobj; i++) {
    Obj* o = &objs[i];
    if (o->file_sym) add_osym(o->file_sym, STB_LOCAL, STT_FILE, SHN_ABS, 0, 0);
    for (k = 1; k < o->nsym; k++) {
      Sym* y = &o->sym[k];
      if (y->bind != STB_LOCAL || y->type == STT_SECTION || y->type == STT_FILE || !y->name[0])
        continue;
      if (y->shndx == SHN_ABS) {
        add_osym(y->name, STB_LOCAL, y->type, SHN_ABS, y->value, y->size);
      } else if (y->shndx != SHN_UNDEF && y->shndx < (unsigned)o->nsec && o->sec[y->shndx].cls >= 0) {
        Sec* x = &o->sec[y->shndx];
        add_osym(y->name, STB_LOCAL, y->type, out_shndx(x->cls), x->addr + y->value, y->size);
      }
    }
  }
  for (i = 0; i < ngsym; i++) {
    GSym* g = &gsyms[i];
    if (!g->defined) {
      /* weak indefinido: fica no .symtab como no ld ("w" no nm) */
      int weak_ref = 0, oi, si;
      for (oi = 0; oi < nobj && !weak_ref; oi++)
        for (si = 1; si < objs[oi].nsym; si++)
          if (objs[oi].sym[si].gidx == i && objs[oi].sym[si].bind == STB_WEAK) {
            weak_ref = 1;
            break;
          }
      if (weak_ref) g->out_idx = add_osym(g->name, STB_WEAK, STT_NOTYPE, SHN_UNDEF, 0, 0);
      continue;
    }
    g->out_idx = add_osym(g->name, g->defined == 1 ? STB_WEAK : STB_GLOBAL, g->type,
                          g->is_abs ? SHN_ABS : out_shndx(g->cls >= 0 ? g->cls : C_TEXT), g->value,
                          g->size);
  }

  /* 4. imagem + relocacoes */
  image = (unsigned char*)xmalloc((unsigned long)(filesz ? filesz : 1));
  {
    u64 text_pos = cls_start[C_TEXT];
    for (i = 0; i < nobj; i++) {
      Obj* o = &objs[i];
      for (k = 1; k < o->nsec; k++) {
        Sec* x = &o->sec[k];
        if (x->cls < 0 || x->cls == C_BSS) continue;
        if (x->cls == C_TEXT) {
          if (x->addr > text_pos) nop_fill(image + (text_pos - base), x->addr - text_pos);
          text_pos = x->addr + x->size;
        }
        if (x->type != SHT_NOBITS)
          memcpy(image + (x->addr - base), o->b + x->off, (unsigned long)x->size);
      }
    }
  }
  for (i = 0; i < nobj; i++) {
    Obj* o = &objs[i];
    for (k = 1; k < o->nsec; k++) {
      Sec* r = &o->sec[k];
      Sec* t;
      u64 j, n;
      if (r->type != SHT_RELA) continue;
      t = &o->sec[r->info];
      if (t->cls < 0) continue; /* .rela.eh_frame etc. */
      if (t->cls == C_BSS) die("relocacao dentro do .bss em %s%s", o->path, 0);
      n = r->size / 24;
      for (j = 0; j < n; j++) {
        const unsigned char* e = o->b + r->off + j * 24;
        u64 off = rd64(e);
        u64 info = rd64(e + 8);
        i64 A = (i64)rd64(e + 16);
        unsigned type = (unsigned)(info & 0xFFFFFFFFu);
        int si = (int)(info >> 32);
        Sym* y = &o->sym[si];
        u64 S = 0, P = t->addr + off;
        unsigned char* at = image + (P - base);
        i64 v;
        int out_sym = 0;
        i64 out_add = A;
        if (type == 0) continue;
        if (y->bind == STB_LOCAL) {
          if (y->shndx == SHN_ABS) {
            S = y->value;
          } else {
            Sec* x;
            if (y->shndx == SHN_UNDEF || y->shndx >= (unsigned)o->nsec) die("local indefinido em %s%s", o->path, 0);
            x = &o->sec[y->shndx];
            if (x->cls < 0) die("relocacao para secao descartada (%s) em %s", x->name, o->path);
            S = x->addr + (y->type == STT_SECTION ? 0 : y->value);
            /* no -q: secao de saida + deslocamento, como o ld */
            out_sym = sec_sym[x->cls];
            out_add = A + (i64)(S - cls_start[x->cls]);
          }
        } else {
          GSym* g = &gsyms[y->gidx];
          if (!g->defined) {
            if (y->bind != STB_WEAK) die("simbolo indefinido '%s' (usado em %s)", y->name, o->path);
            S = 0;
          } else {
            S = g->value;
          }
          out_sym = g->out_idx >= 0 ? g->out_idx : 0;
        }
        switch (type) {
          case 1: /* R_X86_64_64 */
            wr64(at, S + (u64)A);
            break;
          case 2: /* PC32 */
          case 4: /* PLT32 */
            v = (i64)(S + (u64)A - P);
            if (v < -2147483647LL - 1 || v > 2147483647LL) die("PC32 fora de alcance em %s (%s)", o->path, y->name);
            wr32(at, (unsigned)v);
            break;
          case 10: /* R_X86_64_32 */
            v = (i64)(S + (u64)A);
            if ((u64)v > 0xFFFFFFFFULL) die("R_X86_64_32 fora de alcance em %s (%s)", o->path, y->name);
            wr32(at, (unsigned)v);
            break;
          case 11: /* 32S */
            v = (i64)(S + (u64)A);
            if (v < -2147483647LL - 1 || v > 2147483647LL) die("R_X86_64_32S fora de alcance em %s (%s)", o->path, y->name);
            wr32(at, (unsigned)v);
            break;
          case 12: /* 16 */
            wr16(at, (unsigned)(S + (u64)A));
            break;
          case 13: /* PC16 */
            wr16(at, (unsigned)(S + (u64)A - P));
            break;
          case 14: /* 8 */
            at[0] = (unsigned char)(S + (u64)A);
            break;
          case 15: /* PC8 */
            at[0] = (unsigned char)(S + (u64)A - P);
            break;
          case 24: /* PC64 */
            wr64(at, S + (u64)A - P);
            break;
          default: {
            char t2[16];
            sprintf(t2, "%u", type);
            die("relocacao tipo %s nao suportada em %s", t2, o->path);
          }
        }
        if (emit_relocs) add_orel(t->cls, P, type, out_sym, out_add);
      }
    }
  }

  {
    int ge = gfind(entry_name, 0);
    if (ge < 0 || !gsyms[ge].defined) die("entrada '%s' nao definida%s", entry_name, 0);
    entry = gsyms[ge].value;
  }

  /* 5. kernel.bin: a imagem do comeco do .text ao fim do .data */
  if (bin) {
    FILE* f = fopen(bin, "wb");
    if (!f || fwrite(image, 1, (unsigned long)filesz, f) != (unsigned long)filesz || fclose(f))
      die("erro gravando %s%s", bin, 0);
  }

  /* 6. kernel.elf */
  {
    /* secoes: 0 nulo, 1-4 classes, [rela.text, rela.rodata, rela.data], symtab, strtab, shstrtab */
    static const char* rname[NCLASS] = {".rela.text", ".rela.rodata", ".rela.data", "", ".rela.multiboot"};
    unsigned char* f;
    u64 off_img = 0x1000, off, off_sym, off_str, off_shs, off_sh, rel_off[NCLASS];
    int nsh, sh_symtab, sh_strtab, sh_shstr, rel_sh[NCLASS];
    char shs[256];
    unsigned shs_n = 1, shs_off[16];
    u64 total;
    int j;
    FILE* fo;
    memset(shs, 0, sizeof(shs));
    nsh = 1 + nclass_out;
    for (c = 0; c < NCLASS; c++) rel_sh[c] = -1;
    if (emit_relocs)
      for (c = 0; c < nclass_out; c++)
        if (rname[c][0] && norel[c]) rel_sh[c] = nsh++;
    sh_symtab = nsh++;
    sh_strtab = nsh++;
    sh_shstr = nsh++;
    /* nomes das secoes */
    for (j = 0; j < nsh; j++) {
      const char* nm = "";
      if (j >= 1 && j <= nclass_out) nm = class_name[j - 1];
      for (c = 0; c < NCLASS; c++)
        if (rel_sh[c] == j) nm = rname[c];
      if (j == sh_symtab) nm = ".symtab";
      if (j == sh_strtab) nm = ".strtab";
      if (j == sh_shstr) nm = ".shstrtab";
      if (!nm[0]) {
        shs_off[j] = 0;
        continue;
      }
      shs_off[j] = shs_n;
      strcpy(shs + shs_n, nm);
      shs_n += (unsigned)strlen(nm) + 1;
    }
    off = off_img + filesz;
    for (c = 0; c < NCLASS; c++) {
      rel_off[c] = 0;
      if (rel_sh[c] < 0) continue;
      off = align_up(off, 8);
      rel_off[c] = off;
      off += (u64)norel[c] * 24;
    }
    off = align_up(off, 8);
    off_sym = off;
    off += (u64)nosym * 24;
    off_str = off;
    off += nostr;
    off_shs = off;
    off += shs_n;
    off = align_up(off, 8);
    off_sh = off;
    total = off_sh + (u64)nsh * 64;
    f = (unsigned char*)xmalloc((unsigned long)total);
    /* cabecalho */
    f[0] = 0x7F; f[1] = 'E'; f[2] = 'L'; f[3] = 'F';
    f[4] = 2; f[5] = 1; f[6] = 1;
    wr16(f + 16, 2);           /* ET_EXEC */
    wr16(f + 18, 62);          /* x86-64 */
    wr32(f + 20, 1);
    wr64(f + 24, entry);
    wr64(f + 32, 64);          /* phoff */
    wr64(f + 40, off_sh);
    wr16(f + 52, 64);
    wr16(f + 54, 56);
    wr16(f + 56, 1);           /* um PT_LOAD */
    wr16(f + 58, 64);
    wr16(f + 60, (unsigned)nsh);
    wr16(f + 62, (unsigned)sh_shstr);
    /* PT_LOAD: .text .. .bss, RWX */
    {
      unsigned char* p = f + 64;
      wr32(p, 1);
      wr32(p + 4, 7);
      wr64(p + 8, off_img);
      wr64(p + 16, base);
      wr64(p + 24, base);
      wr64(p + 32, filesz);
      wr64(p + 40, memsz);
      wr64(p + 48, 0x1000);
    }
    memcpy(f + off_img, image, (unsigned long)filesz);
    for (c = 0; c < NCLASS; c++) {
      int r;
      if (rel_sh[c] < 0) continue;
      for (r = 0; r < norel[c]; r++) {
        unsigned char* e = f + rel_off[c] + (u64)r * 24;
        wr64(e, orel[c][r].off);
        wr64(e + 8, ((u64)(unsigned)orel[c][r].sym << 32) | orel[c][r].type);
        wr64(e + 16, (u64)orel[c][r].addend);
      }
    }
    {
      int first_global = nosym;
      for (j = 0; j < nosym; j++) {
        unsigned char* e = f + off_sym + (u64)j * 24;
        wr32(e, osym[j].name);
        e[4] = osym[j].info;
        e[5] = 0;
        wr16(e + 6, osym[j].shndx);
        wr64(e + 8, osym[j].value);
        wr64(e + 16, osym[j].size);
        if ((osym[j].info >> 4) != STB_LOCAL && j < first_global) first_global = j;
      }
      memcpy(f + off_str, ostr, nostr);
      memcpy(f + off_shs, shs, shs_n);
      /* cabecalhos de secao */
      for (j = 1; j < nsh; j++) {
        unsigned char* s = f + off_sh + (u64)j * 64;
        wr32(s, shs_off[j]);
        if (j >= 1 && j <= nclass_out) {
          int cc = j - 1;
          wr32(s + 4, cc == C_BSS ? SHT_NOBITS : SHT_PROGBITS);
          wr64(s + 8, SHF_ALLOC | (cc == C_TEXT ? SHF_EXEC : 0) |
                          (cc == C_DATA || cc == C_BSS ? SHF_WRITE : 0));
          wr64(s + 16, cls_start[cc]);
          wr64(s + 24, off_img + (cls_start[cc] - base));
          wr64(s + 32, cls_end[cc] - cls_start[cc]);
          wr64(s + 48, cls_align[cc]);
        } else if (j == sh_symtab) {
          wr32(s + 4, SHT_SYMTAB);
          wr64(s + 24, off_sym);
          wr64(s + 32, (u64)nosym * 24);
          wr32(s + 40, (unsigned)sh_strtab);
          wr32(s + 44, (unsigned)first_global);
          wr64(s + 48, 8);
          wr64(s + 56, 24);
        } else if (j == sh_strtab) {
          wr32(s + 4, SHT_STRTAB);
          wr64(s + 24, off_str);
          wr64(s + 32, nostr);
          wr64(s + 48, 1);
        } else if (j == sh_shstr) {
          wr32(s + 4, SHT_STRTAB);
          wr64(s + 24, off_shs);
          wr64(s + 32, shs_n);
          wr64(s + 48, 1);
        } else {
          for (c = 0; c < NCLASS; c++)
            if (rel_sh[c] == j) {
              wr32(s + 4, oculta ? 0x80000000u | SHT_RELA : SHT_RELA);
              wr64(s + 8, 0x40); /* SHF_INFO_LINK */
              wr64(s + 24, rel_off[c]);
              wr64(s + 32, (u64)norel[c] * 24);
              wr32(s + 40, (unsigned)sh_symtab);
              wr32(s + 44, out_shndx(c));
              wr64(s + 48, 8);
              wr64(s + 56, 24);
            }
        }
      }
    }
    fo = fopen(out, "wb");
    if (!fo || fwrite(f, 1, (unsigned long)total, fo) != (unsigned long)total || fclose(fo))
      die("erro gravando %s%s", out, 0);
  }

  if (map) {
    for (c = 0; c < nclass_out; c++)
      printf("%-10s %08llx..%08llx (%llu bytes)\n", class_name[c], cls_start[c], cls_end[c],
             cls_end[c] - cls_start[c]);
    printf("entrada  %s = %08llx\n", entry_name, entry);
    printf("__bss_end = %08llx\n", cls_end[C_BSS]);
    printf("imagem   %llu bytes (bin), %llu na memoria\n", filesz, memsz);
  }
  (void)cls_of_addr;
  return 0;
}
