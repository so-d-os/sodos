/* kernel.c - Sexta tela: o heap do kernel (kmalloc, 2 MB em 0xA80000) e o
 * que o kmalloc pos na arena alta (pedidos de 16 KB ou mais, e os menores
 * quando os 2 MB encheram), por quem chamou o kmalloc.
 * Le k_kheap (kernel/mm.c, km_report). Os nomes das funcoes saem da .symtab
 * de D:\BOOT\KERNEL.ELF (o TROCA KERNEL grava ali o kernel que roda); o
 * endereco de cada chamador vem relativo ao kmalloc, entao vale mesmo com o
 * kernel trocado em outro endereco. */
#include "top.h"

#define CR 1
#define CC 0
#define CH (ROWS - 3)
#define CW (COLS - 2)
#define ATUALIZA 2000
#define MAX_LIN 128
#define ELF_NOME "D:\\BOOT\\KERNEL.ELF"

static const char* const rotulos[10] = {
  "Ajuda", "", "Procs", "", "Atualiz", "", "", "", "", "Sair"
};

static struct k_kheap inf;
static struct k_kheap_row lin[MAX_LIN];
static int n_lin, ok, topo, sel;

/* ---------- simbolos do KERNEL.ELF ---------- */
struct sym {
  unsigned val, tam, nome; /* endereco do link, tamanho, indice na strtab */
};
static struct sym* syms;
static int n_syms, syms_lidos;
static char* strtab;
static unsigned strtab_tam;
static unsigned elf_kmalloc; /* kmalloc no ELF; 0 = sem nomes */
static char elf_msg[64];

static unsigned le32(const unsigned char* p) {
  return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24;
}
static unsigned long long le64(const unsigned char* p) {
  return le32(p) | (unsigned long long)le32(p + 4) << 32;
}

static int cmp_sym(const void* a, const void* b) {
  unsigned x = ((const struct sym*)a)->val, y = ((const struct sym*)b)->val;
  return x < y ? -1 : x > y;
}

static int le_bloco(FILE* f, unsigned long long off, void* buf, unsigned n) {
  if (fseek(f, (long)off, SEEK_SET) != 0) return -1;
  return fread(buf, 1, n, f) == n ? 0 : -1;
}

/* Le so a .symtab e a .strtab, uma vez. */
static void le_simbolos(void) {
  FILE* f;
  unsigned char eh[64], sh[64];
  unsigned long long shoff, symoff = 0, symtam = 0, stroff = 0;
  unsigned shnum, shent, i, link = 0, nent;
  unsigned char* raw = 0;
  if (syms_lidos) return;
  syms_lidos = 1;
  strcpy(elf_msg, "sem nomes: " ELF_NOME " nao abriu");
  f = fopen(ELF_NOME, "rb");
  if (!f) return;
  if (le_bloco(f, 0, eh, 64) || eh[0] != 0x7F || eh[1] != 'E' || eh[4] != 2) {
    strcpy(elf_msg, "sem nomes: " ELF_NOME " nao e ELF de 64 bits");
    fclose(f);
    return;
  }
  shoff = le64(eh + 0x28);
  shent = eh[0x3A] | eh[0x3B] << 8;
  shnum = eh[0x3C] | eh[0x3D] << 8;
  for (i = 0; i < shnum && shent >= 64; i++) {
    if (le_bloco(f, shoff + (unsigned long long)i * shent, sh, 64)) break;
    if (le32(sh + 4) == 2) { /* SHT_SYMTAB */
      symoff = le64(sh + 0x18);
      symtam = le64(sh + 0x20);
      link = le32(sh + 0x28);
    }
  }
  if (symtam && le_bloco(f, shoff + (unsigned long long)link * shent, sh, 64) == 0) {
    stroff = le64(sh + 0x18);
    strtab_tam = (unsigned)le64(sh + 0x20);
  }
  nent = (unsigned)(symtam / 24);
  if (!nent || !strtab_tam) {
    strcpy(elf_msg, "sem nomes: o KERNEL.ELF nao tem .symtab");
    fclose(f);
    return;
  }
  raw = (unsigned char*)malloc(nent * 24);
  strtab = (char*)malloc(strtab_tam + 1);
  syms = (struct sym*)malloc(nent * sizeof(struct sym));
  if (!raw || !strtab || !syms || le_bloco(f, symoff, raw, nent * 24) ||
      le_bloco(f, stroff, strtab, strtab_tam)) {
    strcpy(elf_msg, "sem nomes: faltou memoria ou leitura do KERNEL.ELF");
    free(raw);
    free(strtab);
    free(syms);
    strtab = 0;
    syms = 0;
    fclose(f);
    return;
  }
  fclose(f);
  strtab[strtab_tam] = 0;
  for (i = 0; i < nent; i++) {
    const unsigned char* e = raw + i * 24;
    unsigned nome = le32(e), val = (unsigned)le64(e + 8);
    if ((e[4] & 0xF) != 2 || !val || nome >= strtab_tam) continue; /* so STT_FUNC */
    syms[n_syms].val = val;
    syms[n_syms].tam = (unsigned)le64(e + 16);
    syms[n_syms].nome = nome;
    if (!strcmp(strtab + nome, "kmalloc")) elf_kmalloc = val;
    n_syms++;
  }
  free(raw);
  qsort(syms, n_syms, sizeof(struct sym), cmp_sym);
  if (elf_kmalloc) sprintf(elf_msg, "nomes de " ELF_NOME " (%d funcoes)", n_syms);
  else strcpy(elf_msg, "sem nomes: kmalloc nao esta no KERNEL.ELF");
}

/* Quem chamou, em texto: "fat_abre+0x3c" ou "kmalloc+0x1234". */
static void nome_de(char* out, unsigned tag) {
  unsigned d, a;
  int lo = 0, hi = n_syms - 1, m = -1;
  if (tag == 0) {
    strcpy(out, "(sem marca: de antes deste kernel)");
    return;
  }
  if (tag == K_KHEAP_OUTROS) {
    strcpy(out, "(os demais)");
    return;
  }
  d = tag - K_KHEAP_TAG;
  if (d == 0) {
    strcpy(out, "(fora do kernel)");
    return;
  }
  if (!elf_kmalloc) {
    if (d >= K_KHEAP_BIAS) sprintf(out, "kmalloc+0x%x", d - K_KHEAP_BIAS);
    else sprintf(out, "kmalloc-0x%x", K_KHEAP_BIAS - d);
    return;
  }
  a = elf_kmalloc + d - K_KHEAP_BIAS;
  while (lo <= hi) {
    int x = (lo + hi) / 2;
    if (syms[x].val <= a) m = x, lo = x + 1;
    else hi = x - 1;
  }
  if (m < 0 || (syms[m].tam && a >= syms[m].val + syms[m].tam + 4096)) {
    sprintf(out, "0x%x", a);
    return;
  }
  sprintf(out, "%.40s+0x%x", strtab + syms[m].nome, a - syms[m].val);
}

/* ---------- dados e tela ---------- */
static void le(void) {
  memset(&inf, 0, sizeof inf);
  n_lin = k_kheap(&inf, lin, MAX_LIN);
  ok = inf.low_total != 0;
  if (n_lin < 0) n_lin = 0;
  if (sel >= n_lin) sel = n_lin ? n_lin - 1 : 0;
}

static void kb(char* out, unsigned bytes) {
  fmt_kb(out, (bytes + 1023u) / 1024u);
}

static void desenha(void) {
  char b[160], x[24], y[24], z[24], w[24];
  int r, i, vis;
  fundo();
  menu_topo(5);
  teclas(rotulos);
  janela(CR, CC, CH, CW, " Kernel ");
  if (!ok) {
    textow(CR + 2, CC + 2, "O kernel nao tem k_kheap (kernel antigo).", CW - 4, C_FRACO);
    return;
  }
  r = CR + 1;
  kb(x, inf.low_used);
  kb(y, inf.low_total);
  kb(z, inf.low_free);
  kb(w, inf.low_largest);
  textow(r, CC + 2, "Heap do kernel", 16, C_JANELA);
  barra(r, CC + 18, 16, inf.low_used, inf.low_total);
  sprintf(b, "%s/%s  livre %s  maior %s", x, y, z, w);
  textow(r++, CC + 36, b, CW - 38, inf.low_largest < 16384 ? COR(AZUL_CLARO, AMARELO) : C_FORTE);

  kb(x, inf.high_used);
  textow(r, CC + 2, "Na arena alta", 16, C_JANELA);
  sprintf(b, "%s em %u blocos   desde o boot: %u diretos, %u por falta", x, inf.high_blocks,
          inf.diretos, inf.spills);
  if (inf.fails) sprintf(b + strlen(b), ", %u FALHAS", inf.fails);
  textow(r++, CC + 18, b, CW - 20,
         inf.fails ? COR(AZUL_CLARO, VERMELHO_CLARO) : inf.spills ? COR(AZUL_CLARO, AMARELO) : C_FORTE);
  textow(r++, CC + 2, elf_msg, CW - 4, C_FRACO);
  separador(r++, CC, CW);

  textow(r, CC + 2, "QUEM CHAMOU O KMALLOC", CW - 46, C_CABECA);
  textow(r, CC + CW - 44, " NO KHEAP BLOCOS  NA ALTA BLOCOS ONDE ", 43, C_CABECA);
  r++;
  vis = CR + CH - 1 - r;
  if (vis < 1) return;
  if (sel < topo) topo = sel;
  if (sel >= topo + vis) topo = sel - vis + 1;
  for (i = 0; i < vis; i++) {
    int k = topo + i, cor;
    const struct k_kheap_row* L;
    if (k >= n_lin) {
      textow(r + i, CC + 1, "", CW - 2, C_JANELA);
      continue;
    }
    L = &lin[k];
    cor = k == sel ? C_SELECAO : C_JANELA;
    nome_de(b, L->tag);
    textow(r + i, CC + 1, "", CW - 2, cor);
    textow(r + i, CC + 2, b, CW - 47, cor);
    kb(x, L->low_bytes);
    kb(y, L->high_bytes);
    sprintf(b, "%9s %6u %8s %6u %-5s", L->low_n ? x : "-", L->low_n, L->high_n ? y : "-", L->high_n,
            L->high_n && L->low_n ? "ambos" : L->high_n ? "alta" : "kheap");
    textow(r + i, CC + CW - 44, b, 43, cor);
  }
}

static void ajuda(void) {
  aviso(" Kernel ",
        "O heap do kernel tem 2 MB fixos em 0xA80000 (kmalloc).\n"
        "Pedidos de 16 KB ou mais vao direto para a arena alta\n"
        "(abaixo de 4 GB): 'diretos'. Um pedido menor so sobe quando\n"
        "os 2 MB nao tem um bloco do tamanho: 'por falta', em amarelo,\n"
        "e vai tambem para o SERIAL.LOG ([kheap] cheio). O TEMP.LOG\n"
        "mostra 'kalta' (tudo do kmalloc na alta).\n"
        "\n"
        "A lista soma os blocos por quem chamou o kmalloc, do maior\n"
        "para o menor. ONDE: kheap, alta ou ambos. Uma linha\n"
        "que so cresce com o tempo e um vazamento.\n"
        "\n"
        "Setas e PgUp/PgDn andam   F5 atualiza\n"
        "F3 ou Tab vai aos processos   F10 ou ESC sai");
}

int tela_kernel(void) {
  le_simbolos();
  le();
  for (;;) {
    int k, vis = CH - 8;
    desenha();
    k = tecla(ATUALIZA);
    if (vis < 1) vis = 1;
    if (k == K_NADA || k == K_RESIZE || k == K_F(5) || k == 'r' || k == 'R') {
      le();
    } else if (k == K_UP) {
      if (sel > 0) sel--;
    } else if (k == K_DOWN) {
      if (sel + 1 < n_lin) sel++;
    } else if (k == K_PGUP) {
      sel = sel > vis ? sel - vis : 0;
    } else if (k == K_PGDN) {
      sel = sel + vis < n_lin ? sel + vis : (n_lin ? n_lin - 1 : 0);
    } else if (k == K_HOME) {
      sel = 0;
    } else if (k == K_END) {
      sel = n_lin ? n_lin - 1 : 0;
    } else if (k == K_F(1) || k == '?') {
      ajuda();
      le();
    } else if (k == K_F(3) || k == K_TAB || k == 'p' || k == 'P') {
      return 1;
    } else if (k == K_F(10) || k == K_ESC || k == K_EOF || k == 'q' || k == 'Q') {
      return 0;
    }
  }
}
