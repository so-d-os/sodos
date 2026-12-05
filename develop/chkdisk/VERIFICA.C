/* VERIFICA.C - A verificacao do volume FAT12/FAT16/FAT32, so lendo:
 *   1. setor de boot (BPB), copia do boot e FSInfo (FAT32);
 *   2. a FAT: byte de midia, bits de volume sujo, copias iguais, ponteiros;
 *   3. todas as pastas a partir da raiz: nomes, nomes longos, "." e "..",
 *      cadeia de cada arquivo (laco, cruzado, cluster livre ou ruim no meio,
 *      tamanho que nao bate com a cadeia);
 *   4. clusters em uso na FAT que nenhum arquivo usa (cadeias perdidas);
 *   5. com /V, le todos os clusters em uso para achar os que nao leem.
 * Quando um cluster aparece em dois arquivos (ou nao le, no /V), uma segunda
 * passada pelas pastas (calada) diz os nomes dos arquivos que o usam.
 *
 * Cada arquivo/pasta ganha um numero (id) na ordem da visita; dono[c] e o
 * id de quem usa o cluster c. A segunda passada visita na mesma ordem e da
 * os mesmos ids. */
#include "CHKDISK.H"

#define MAX_PROF 64
#define PASTA_MAX (65536u * 32u)  /* uma pasta FAT tem no maximo 65536 entradas */
#define BIT_VISTO 0x80000000u
#define ID_PERDIDO 0x7FFFFFFFu

/* ---------- geometria ---------- */
static unsigned char boot[4096];
static unsigned bps, spc, rsv, nfats, root_ents, fat_secs, root_secs;
static u64 tot_secs, first_data;    /* em setores de bps bytes */
static unsigned clusters, maxc;     /* clusters de dados: 2..maxc */
static unsigned cbytes;             /* bytes por cluster */
static int ftype;                   /* 12, 16 ou 32 */
static unsigned root_clus;          /* FAT32 */
static unsigned fat_ruim, fat_fim;  /* valor de cluster ruim e inicio do fim de cadeia */
static unsigned s512;               /* setores de 512 por setor do volume */

/* ---------- estado ---------- */
static unsigned char* fat1;         /* a primeira FAT como esta no disco */
static unsigned fat_bytes;
static unsigned* dono;              /* id de quem usa cada cluster (0 ninguem) */
static unsigned char* inter;        /* bits: clusters cujos donos queremos saber */
static int n_inter;
static unsigned nid;                /* proximo id */
static char caminho[1024];

/* contas */
static unsigned n_arqs, n_pastas, n_livres, n_ruins, n_perd_cl, n_perd_cad;
static u64 bytes_arqs;
static unsigned cl_arqs, cl_pastas;

static u64 lba512(u64 s) { return s * s512; }

static unsigned fat_get(unsigned c) {
  unsigned v;
  if (ftype == 12) {
    unsigned off = c + c / 2;
    v = fat1[off] | (fat1[off + 1] << 8);
    return (c & 1) ? v >> 4 : v & 0xFFF;
  }
  if (ftype == 16) return r16(fat1 + c * 2);
  return r32(fat1 + c * 4) & 0x0FFFFFFFu;
}

static unsigned fat_get_de(const unsigned char* f, unsigned c) {
  unsigned v;
  if (ftype == 12) {
    unsigned off = c + c / 2;
    v = f[off] | (f[off + 1] << 8);
    return (c & 1) ? v >> 4 : v & 0xFFF;
  }
  if (ftype == 16) return r16(f + c * 2);
  return r32(f + c * 4) & 0x0FFFFFFFu;
}

static int eh_fim(unsigned v) { return v >= fat_fim; }
static int eh_ruim(unsigned v) { return v == fat_ruim; }
/* em uso na FAT: nem livre nem ruim */
static int em_uso(unsigned v) { return v != 0 && v != fat_ruim; }

static void marca_inter(unsigned c) {
  if (!(inter[c >> 3] & (1 << (c & 7)))) n_inter++;
  inter[c >> 3] |= (unsigned char)(1 << (c & 7));
}
static int eh_inter(unsigned c) { return (inter[c >> 3] >> (c & 7)) & 1; }

static u64 kb_de(unsigned ncl) { return (u64)ncl * cbytes / 1024u; }

/* ======================= 1. boot ======================= */

static int le_boot(void) {
  unsigned fat16, ts16;
  u64 datas, cabem;
  if (fonte_le(0, 1, boot)) {
    prob(P_LEITURA, "nao deu para ler o setor de boot do volume");
    return -1;
  }
  if (!eh_boot_fat(boot)) {
    if (boot[510] != 0x55 || boot[511] != 0xAA)
      prob(P_BOOT, "setor de boot sem a assinatura 55 AA");
    prob(P_BOOT, "setor de boot nao tem um BPB FAT valido (salto %02X, %u bytes/setor, %u setores/cluster, %u FATs)",
         boot[0], r16(boot + 11), boot[13], boot[16]);
    return -1;
  }
  bps = r16(boot + 11);
  spc = boot[13];
  rsv = r16(boot + 14);
  nfats = boot[16];
  root_ents = r16(boot + 17);
  ts16 = r16(boot + 19);
  fat16 = r16(boot + 22);
  tot_secs = ts16 ? ts16 : r32(boot + 32);
  fat_secs = fat16 ? fat16 : r32(boot + 36);
  s512 = bps / 512;
  cbytes = bps * spc;
  if (bps > 512 && fonte_le(0, s512, boot)) {
    prob(P_LEITURA, "nao deu para ler o setor de boot inteiro (%u bytes)", bps);
    return -1;
  }
  if (cbytes > 65536u) prob(P_BOOT, "cluster de %u bytes (o maximo comum e 32 KB, 64 KB em alguns sistemas)", cbytes);
  if (fat_secs == 0) {
    prob(P_BOOT, "o BPB diz que a FAT tem 0 setores");
    return -1;
  }
  if (nfats > 2) prob(P_BOOT, "%u copias da FAT (o normal e 2)", nfats);
  root_secs = (root_ents * 32 + bps - 1) / bps;
  if (fat16 == 0 && root_ents != 0)
    prob(P_BOOT, "BPB de FAT32 com %u entradas na raiz fixa (deveria ser 0)", root_ents);
  if (fat16 != 0 && root_ents == 0) prob(P_BOOT, "BPB de FAT12/16 sem raiz (0 entradas)");
  first_data = (u64)rsv + (u64)nfats * fat_secs + root_secs;
  if (tot_secs <= first_data) {
    prob(P_BOOT, "o volume (%llu setores) nao passa da area das FATs e da raiz (%llu setores)", tot_secs, first_data);
    return -1;
  }
  datas = tot_secs - first_data;
  clusters = (unsigned)(datas / spc);
  maxc = clusters + 1;
  if (fat16 == 0 && root_ents == 0) ftype = 32;
  else ftype = clusters < 4085 ? 12 : clusters < 65525 ? 16 : 32;
  if (ftype == 32 && fat16 != 0) {
    prob(P_BOOT, "%u clusters pedem FAT32, mas o BPB e de FAT12/16", clusters);
    return -1;
  }
  if (ftype == 32 && clusters < 65525)
    prob(P_BOOT, "FAT32 com so %u clusters (o padrao pede 65525 ou mais; o Windows pode nao montar)", clusters);
  /* O rotulo do tipo e so informativo, mas um errado confunde quem monta. */
  {
    const unsigned char* t = boot + (ftype == 32 ? 82 : 54);
    char esp[9];
    snprintf(esp, sizeof esp, "FAT%d   ", ftype);
    if (memcmp(t, esp, 5) && memcmp(t, "FAT  ", 5) && memcmp(t, "     ", 5))
      prob(P_BOOT, "o BPB diz \"%.8s\", mas pela contagem de clusters o volume e FAT%d", (const char*)t, ftype);
  }
  fat_ruim = ftype == 12 ? 0xFF7u : ftype == 16 ? 0xFFF7u : 0x0FFFFFF7u;
  fat_fim = ftype == 12 ? 0xFF8u : ftype == 16 ? 0xFFF8u : 0x0FFFFFF8u;
  cabem = (u64)fat_secs * bps * 8u / (ftype == 12 ? 12 : ftype == 16 ? 16 : 32);
  if (cabem < (u64)clusters + 2) {
    prob(P_BOOT, "a FAT (%u setores) so tem lugar para %llu clusters, mas o volume tem %u", fat_secs, cabem - 2,
         clusters);
    clusters = (unsigned)(cabem - 2);
    maxc = clusters + 1;
  }
  if (fonte.setores && tot_secs * s512 > fonte.setores)
    prob(P_BOOT, "o volume diz ter %llu setores, mas a particao so tem %llu (o fim do volume fica fora dela)",
         tot_secs * s512, fonte.setores);
  if (ftype == 32) {
    root_clus = r32(boot + 44);
    if (r16(boot + 42) != 0) prob(P_BOOT, "versao da FAT32 %u.%u (so existe a 0.0)", boot[43], boot[42]);
    if (root_clus < 2 || root_clus > maxc) {
      prob(P_BOOT, "a raiz comeca no cluster %u, fora do disco (2..%u)", root_clus, maxc);
      return -1;
    }
  }
  if (boot[21] != 0xF0 && boot[21] < 0xF8) prob(P_BOOT, "byte de midia %02X invalido", boot[21]);
  return 0;
}

static void le_fat32_extras(void) {
  unsigned fsi = r16(boot + 48), bk = r16(boot + 50);
  unsigned char* s = (unsigned char*)malloc(bps);
  if (!s) return;
  if (bk != 0 && bk != 0xFFFF) {
    if (bk >= rsv) prob(P_BOOT, "a copia do boot (setor %u) esta fora da area reservada (%u setores)", bk, rsv);
    else if (fonte_le(lba512(bk), s512, s)) prob(P_LEITURA, "nao deu para ler a copia do boot (setor %u)", bk);
    else if (memcmp(s, boot, 90) || s[510] != boot[510] || s[511] != boot[511])
      prob(P_BOOT_COPIA, "a copia do boot no setor %u e diferente do boot principal", bk);
  } else {
    prob(P_BOOT_COPIA, "o volume nao tem copia do setor de boot");
  }
  if (fsi == 0 || fsi == 0xFFFF) {
    prob(P_FSINFO, "o volume nao tem setor FSInfo");
  } else if (fsi >= rsv) {
    prob(P_FSINFO, "o FSInfo (setor %u) esta fora da area reservada", fsi);
  } else if (fonte_le(lba512(fsi), s512, s)) {
    prob(P_LEITURA, "nao deu para ler o FSInfo (setor %u)", fsi);
  } else if (r32(s) != 0x41615252u || r32(s + 484) != 0x61417272u || r32(s + 508) != 0xAA550000u) {
    prob(P_FSINFO, "o FSInfo (setor %u) tem assinatura errada", fsi);
  } else {
    unsigned livres = r32(s + 488), prox = r32(s + 492);
    if (livres != 0xFFFFFFFFu && livres != n_livres)
      prob(P_FSINFO_LIVRE, "o FSInfo diz %u clusters livres; contados na FAT: %u", livres, n_livres);
    if (prox != 0xFFFFFFFFu && (prox < 2 || prox > maxc))
      prob(P_FSINFO_LIVRE, "o FSInfo da o proximo livre no cluster %u, fora do disco", prox);
  }
  free(s);
}

/* ======================= 2. FAT ======================= */

static int le_fat(void) {
  unsigned i, j, difs, prim;
  unsigned char* outra;
  int espelho = 1, ativa = 0;
  fat_bytes = fat_secs * bps;
  fat1 = (unsigned char*)malloc(fat_bytes + 4);
  if (!fat1) {
    diz("Sem memoria para a FAT (%u KB).\n", fat_bytes / 1024);
    return -1;
  }
  memset(fat1 + fat_bytes, 0, 4);
  if (ftype == 32 && (r16(boot + 40) & 0x80)) {
    espelho = 0;
    ativa = r16(boot + 40) & 0x0F;
    if (ativa >= (int)nfats) {
      prob(P_BOOT, "a FAT ativa e a %d, mas so ha %u", ativa + 1, nfats);
      ativa = 0;
    }
  }
  progresso("Lendo a FAT %d (%u KB)...", ativa + 1, fat_bytes / 1024);
  if (fonte_le(lba512((u64)rsv + (u64)ativa * fat_secs), fat_secs * s512, fat1)) {
    /* Tenta a outra copia antes de desistir. */
    prob(P_LEITURA, "a FAT %d nao foi lida inteira", ativa + 1);
    if (nfats < 2 || fonte_le(lba512((u64)rsv + (u64)(ativa ? 0 : 1) * fat_secs), fat_secs * s512, fat1)) {
      progresso("\n");
      diz("Nenhuma copia da FAT foi lida: nao da para continuar.\n");
      return -1;
    }
    diz("Usando a FAT %d.\n", ativa ? 1 : 2);
    ativa = ativa ? 0 : 1;
  }
  progresso("\n");
  exporta(((u64)rsv + (u64)ativa * fat_secs) * bps, fat1, fat_bytes);

  /* FAT[0] e FAT[1] */
  if ((fat_get(0) & 0xFF) != boot[21])
    prob(P_MIDIA, "FAT[0] = %X nao confere com o byte de midia %02X do boot", fat_get(0), boot[21]);
  if (ftype == 16) {
    unsigned f1 = fat_get(1);
    if (!(f1 & 0x8000)) prob(P_SUJO, "volume marcado como sujo (desligado sem desmontar): FAT[1] = %04X", f1);
    if (!(f1 & 0x4000)) prob(P_SUJO, "volume marcado com erro de disco: FAT[1] = %04X", f1);
  } else if (ftype == 32) {
    unsigned f1 = fat_get(1);
    if (!(f1 & 0x08000000u)) prob(P_SUJO, "volume marcado como sujo (desligado sem desmontar): FAT[1] = %08X", f1);
    if (!(f1 & 0x04000000u)) prob(P_SUJO, "volume marcado com erro de disco: FAT[1] = %08X", f1);
  }
  if (boot[ftype == 32 ? 65 : 37] & 1) prob(P_SUJO, "o boot marca o volume como sujo (bit do Windows)");

  /* Ponteiros e contas */
  for (i = 2; i <= maxc; i++) {
    unsigned v = fat_get(i);
    if (v == 0) n_livres++;
    else if (eh_ruim(v)) n_ruins++;
    else if (!eh_fim(v) && (v < 2 || v > maxc))
      prob(P_PONTEIRO, "FAT[%u] = %X: aponta para fora do disco (2..%u)", i, v, maxc);
  }

  /* Copias */
  if (nfats < 2) return 0;
  outra = (unsigned char*)malloc(fat_bytes + 4);
  if (!outra) {
    diz("Sem memoria para comparar as copias da FAT; pulando.\n");
    return 0;
  }
  memset(outra + fat_bytes, 0, 4);
  for (j = 0; j < nfats; j++) {
    if ((int)j == ativa) continue;
    progresso("Comparando a FAT %u com a FAT %d...", j + 1, ativa + 1);
    if (fonte_le(lba512((u64)rsv + (u64)j * fat_secs), fat_secs * s512, outra)) {
      progresso("\n");
      prob(P_LEITURA, "a FAT %u nao foi lida inteira", j + 1);
      continue;
    }
    progresso("\n");
    exporta(((u64)rsv + (u64)j * fat_secs) * bps, outra, fat_bytes);
    if (!memcmp(outra, fat1, fat_bytes)) continue;
    difs = 0;
    prim = 0;
    for (i = 0; i <= maxc; i++) {
      unsigned a = fat_get(i), b = fat_get_de(outra, i);
      if (i == 1) continue;  /* bits de sujo podem diferir */
      if (a != b) {
        if (!difs) prim = i;
        difs++;
      }
    }
    if (!espelho) {
      if (difs) diz("A FAT %u difere da ativa em %u entradas (normal: o espelhamento esta desligado).\n", j + 1, difs);
    } else if (difs) {
      prob(P_FAT_COPIA, "a FAT %u difere da FAT %d em %u entradas (primeira: cluster %u, %X x %X)", j + 1, ativa + 1,
           difs, prim, fat_get(prim), fat_get_de(outra, prim));
    }
  }
  free(outra);
  return 0;
}

/* ======================= 3. pastas ======================= */

/* Primeira passada: segue a cadeia de start, dando os clusters a id.
 * Devolve quantos ficaram com id; *ok = 0 se parou por erro. */
static unsigned cadeia(unsigned start, unsigned id, const char* quem, int* ok) {
  unsigned c = start, n = 0, v;
  *ok = 1;
  if (start < 2 || start > maxc) {
    prob(P_INICIO, "%s: o primeiro cluster (%u) esta fora do disco (2..%u)", quem, start, maxc);
    *ok = 0;
    return 0;
  }
  for (;;) {
    if (dono[c] == id) {
      prob(P_LACO, "%s: a cadeia volta ao cluster %u (laco)", quem, c);
      *ok = 0;
      break;
    }
    if (dono[c]) {
      prob(P_CRUZADO, "%s: o cluster %u ja e de outro arquivo (cruzado)", quem, c);
      marca_inter(c);
      *ok = 0;
      break;
    }
    dono[c] = id;
    n++;
    v = fat_get(c);
    if (eh_fim(v)) break;
    if (v == 0) {
      prob(P_CAD_LIVRE, "%s: o cluster %u esta em uso, mas livre na FAT (a cadeia acaba nele)", quem, c);
      *ok = 0;
      break;
    }
    if (eh_ruim(v)) {
      prob(P_CAD_RUIM, "%s: o cluster %u esta marcado como ruim na FAT", quem, c);
      *ok = 0;
      break;
    }
    if (v < 2 || v > maxc) {
      /* ja contado em P_PONTEIRO (leitura da FAT); aqui so diz de quem e */
      diz("      FAT[%u] e de %s (a cadeia acaba ai)\n", c, quem);
      *ok = 0;
      break;
    }
    c = v;
  }
  return n;
}

/* Segunda passada: so diz quem usa os clusters marcados em inter. */
static void cadeia_quem(unsigned start, unsigned id, const char* quem) {
  unsigned c = start, v;
  while (c >= 2 && c <= maxc) {
    if (eh_inter(c)) diz("    cluster %u: %s%s\n", c, quem, dono[c] == id ? "" : " (cruzado aqui)");
    if ((dono[c] & ~BIT_VISTO) != id || (dono[c] & BIT_VISTO)) break;
    dono[c] |= BIT_VISTO;
    v = fat_get(c);
    if (v < 2 || v > maxc) break;
    c = v;
  }
  /* limpa as marcas */
  c = start;
  while (c >= 2 && c <= maxc && (dono[c] & BIT_VISTO)) {
    dono[c] &= ~BIT_VISTO;
    v = fat_get(c);
    if (v < 2 || v > maxc) break;
    c = v;
  }
}

/* Clusters da pasta id a partir de start (so os que sao dela, sem repetir). */
static unsigned lista_pasta(unsigned start, unsigned id, unsigned* l, unsigned max) {
  unsigned c = start, n = 0, v, i;
  while (c >= 2 && c <= maxc && dono[c] == id && n < max) {
    dono[c] |= BIT_VISTO;
    l[n++] = c;
    v = fat_get(c);
    if (v < 2 || v > maxc) break;
    c = v;
  }
  for (i = 0; i < n; i++) dono[l[i]] &= ~BIT_VISTO;
  return n;
}

static unsigned char sum11(const unsigned char* p) {
  unsigned char s = 0;
  int i;
  for (i = 0; i < 11; i++) s = (unsigned char)(((s & 1) ? 0x80 : 0) + (s >> 1) + p[i]);
  return s;
}

static const unsigned short cp850_hi[128] = {
  0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE,
  0x00EC, 0x00C4, 0x00C5, 0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6,
  0x00DC, 0x00F8, 0x00A3, 0x00D8, 0x00D7, 0x0192, 0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA,
  0x00BA, 0x00BF, 0x00AE, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB, 0x2591, 0x2592, 0x2593, 0x2502,
  0x2524, 0x00C1, 0x00C2, 0x00C0, 0x00A9, 0x2563, 0x2551, 0x2557, 0x255D, 0x00A2, 0x00A5, 0x2510, 0x2514,
  0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x00E3, 0x00C3, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550,
  0x256C, 0x00A4, 0x00F0, 0x00D0, 0x00CA, 0x00CB, 0x00C8, 0x0131, 0x00CD, 0x00CE, 0x00CF, 0x2518, 0x250C,
  0x2588, 0x2584, 0x00A6, 0x00CC, 0x2580, 0x00D3, 0x00DF, 0x00D4, 0x00D2, 0x00F5, 0x00D5, 0x00B5, 0x00FE,
  0x00DE, 0x00DA, 0x00DB, 0x00D9, 0x00FD, 0x00DD, 0x00AF, 0x00B4, 0x00AD, 0x00B1, 0x2017, 0x00BE, 0x00B6,
  0x00A7, 0x00F7, 0x00B8, 0x00B0, 0x00A8, 0x00B7, 0x00B9, 0x00B3, 0x00B2, 0x25A0, 0x00A0,
};

static char uni_oem(unsigned u) {
  int i;
  if (u < 0x80) return (char)(u < 0x20 ? '_' : u);
  for (i = 0; i < 128; i++)
    if (cp850_hi[i] == u) return (char)(0x80 + i);
  return '_';
}

/* Nome 8.3 legivel ("ARQUIVO.TXT"). */
static void nome83(const unsigned char* e, char* out) {
  int i, k = 0;
  for (i = 0; i < 8 && e[i] != ' '; i++) out[k++] = (char)(i == 0 && e[0] == 0x05 ? 0xE5 : e[i]);
  if (e[8] != ' ') {
    out[k++] = '.';
    for (i = 8; i < 11 && e[i] != ' '; i++) out[k++] = (char)e[i];
  }
  out[k] = 0;
  for (i = 0; i < k; i++)
    if ((unsigned char)out[i] < 0x20) out[i] = '?';
}

/* 1 se o nome 8.3 tem caractere proibido. *minusc = 1 se tem minuscula. */
static int nome_ruim(const unsigned char* e, int* minusc) {
  static const char proib[] = "\"*+,./:;<=>?[\\]|";
  int i;
  *minusc = 0;
  if (e[0] == ' ') return 1;
  for (i = 0; i < 11; i++) {
    unsigned char c = e[i];
    if (i == 0 && c == 0x05) continue;
    if (c < 0x20 || c == 0x7F) return 1;
    if (strchr(proib, c)) return 1;
    if (c >= 'a' && c <= 'z') *minusc = 1;
  }
  return 0;
}

static void ajunta(char* base, int* len_antes, const char* nome) {
  int n = (int)strlen(base);
  *len_antes = n;
  if (n + (int)strlen(nome) + 2 >= (int)sizeof caminho) {
    strcpy(base + n, "\\...");
    return;
  }
  if (n == 0 || base[n - 1] != '\\') base[n++] = '\\';
  strcpy(base + n, nome);
}

/* Tabela de espalhamento dos nomes 8.3 de uma pasta (duplicados). */
static unsigned* hnomes;
static unsigned hcap;

static unsigned hash11(const unsigned char* p) {
  unsigned h = 2166136261u;
  int i;
  for (i = 0; i < 11; i++) h = (h ^ p[i]) * 16777619u;
  return h;
}

/* Nomes 8.3 repetidos na pasta. Roda antes de descer nas subpastas, porque
 * a tabela e uma so. */
static void duplicados(const unsigned char* ents, unsigned n_ent, const char* aqui) {
  unsigned i, need = 64, hn = 0;
  while (need < n_ent * 2 && need < (1u << 20)) need <<= 1;
  if (need > hcap) {
    free(hnomes);
    hnomes = (unsigned*)malloc(need * sizeof(unsigned));
    hcap = hnomes ? need : 0;
  }
  if (!hnomes) return;
  memset(hnomes, 0, hcap * sizeof(unsigned));
  for (i = 0; i < n_ent; i++) {
    const unsigned char* e = ents + (size_t)i * 32;
    unsigned h;
    char n83[16];
    if (e[0] == 0) break;
    if (e[0] == 0xE5 || (e[11] & 0x3F) == 0x0F || (e[11] & 0x18) == 0x08) continue;
    if (e[0] == '.' && (e[1] == ' ' || e[1] == '.')) continue;
    h = hash11(e) & (hcap - 1);
    while (hnomes[h]) {
      if (!memcmp(ents + (size_t)(hnomes[h] - 1) * 32, e, 11)) {
        nome83(e, n83);
        prob(P_DUPLICADO, "%s: o nome %s aparece duas vezes (entradas %u e %u)", aqui, n83, hnomes[h] - 1, i);
        break;
      }
      h = (h + 1) & (hcap - 1);
    }
    if (!hnomes[h] && hn < hcap / 2) {
      hnomes[h] = i + 1;
      hn++;
    }
  }
}

static void pasta(const unsigned char* ents, unsigned n_ent, unsigned id, unsigned self, unsigned pai, int raiz,
                  int prof);

/* Le a pasta (raiz fixa ou cadeia) e visita. */
static void visita_pasta(unsigned start, unsigned id, unsigned pai, int raiz_fixa, int prof) {
  unsigned char* buf;
  unsigned n_ent, i;
  if (raiz_fixa) {
    u64 s = (u64)rsv + (u64)nfats * fat_secs;
    buf = (unsigned char*)calloc(1, root_secs * bps + 32);
    if (!buf) {
      diz("Sem memoria para a raiz.\n");
      return;
    }
    if (fonte_le(lba512(s), root_secs * s512, buf)) {
      /* setor a setor, para salvar o que der */
      for (i = 0; i < root_secs; i++)
        if (fonte_le(lba512(s + i), s512, buf + i * bps)) {
          prob(P_LEITURA, "\\: o setor %llu da raiz nao foi lido", s + i);
          memset(buf + i * bps, 0, bps);
        }
    }
    n_ent = root_ents;
    if (!calado) exporta(s * bps, buf, root_secs * bps);
  } else {
    unsigned max = PASTA_MAX / cbytes + 1, n, k;
    unsigned* l = (unsigned*)malloc(max * sizeof(unsigned));
    if (!l) {
      diz("Sem memoria para a pasta %s.\n", caminho[0] ? caminho : "\\");
      return;
    }
    n = lista_pasta(start, id, l, max);
    if (n == max && fat_get(l[n - 1]) >= 2 && !eh_fim(fat_get(l[n - 1])))
      prob(P_ATRIB, "%s: pasta com mais de 65536 entradas; o resto nao foi lido", caminho[0] ? caminho : "\\");
    buf = (unsigned char*)calloc(1, (size_t)n * cbytes + 32);
    if (!buf) {
      free(l);
      diz("Sem memoria para a pasta %s.\n", caminho[0] ? caminho : "\\");
      return;
    }
    for (k = 0; k < n; k++) {
      if (fonte_le(lba512(first_data + (u64)(l[k] - 2) * spc), spc * s512, buf + (size_t)k * cbytes)) {
        prob(P_LEITURA, "%s: o cluster %u da pasta nao foi lido (as entradas dele ficam de fora)",
             caminho[0] ? caminho : "\\", l[k]);
        /* E5 em tudo: entradas apagadas, a pasta continua depois */
        memset(buf + (size_t)k * cbytes, 0xE5, cbytes);
        for (i = 0; i < cbytes; i += 32) buf[(size_t)k * cbytes + i + 11] = 0;
      } else if (!calado) {
        exporta((first_data + (u64)(l[k] - 2) * spc) * bps, buf + (size_t)k * cbytes, cbytes);
      }
    }
    n_ent = n * (cbytes / 32);
    free(l);
  }
  pasta(buf, n_ent, id, start, pai, start == 0 || (ftype == 32 && start == root_clus && prof == 0), prof);
  free(buf);
}

static void pasta(const unsigned char* ents, unsigned n_ent, unsigned id, unsigned self, unsigned pai, int raiz,
                  int prof) {
  unsigned i, rotulos = 0;
  int lfn_falta = 0;            /* proxima ordem LFN esperada (0 = nenhuma em curso) */
  unsigned char lfn_sum = 0;
  unsigned lfn_ini = 0;
  char lnome[264];
  int lnome_ok = 0;
  const char* aqui = caminho[0] ? caminho : "\\";
  (void)id;

  if (!calado) duplicados(ents, n_ent, aqui);

  /* "." e ".." */
  if (!raiz && !calado) {
    const unsigned char* d0 = ents;
    const unsigned char* d1 = ents + 32;
    unsigned c0, c1;
    if (n_ent < 2 || memcmp(d0, ".          ", 11) || !(d0[11] & 0x10)) {
      prob(P_DOT, "%s: falta a entrada \".\"", aqui);
    } else {
      c0 = r16(d0 + 26) | (ftype == 32 ? r16(d0 + 20) << 16 : 0);
      if (c0 != self) prob(P_DOT, "%s: \".\" aponta para o cluster %u, a pasta comeca no %u", aqui, c0, self);
    }
    if (n_ent < 2 || memcmp(d1, "..         ", 11) || !(d1[11] & 0x10)) {
      prob(P_DOT, "%s: falta a entrada \"..\"", aqui);
    } else {
      c1 = r16(d1 + 26) | (ftype == 32 ? r16(d1 + 20) << 16 : 0);
      if (c1 != pai && !(pai == 0 && ftype == 32 && c1 == root_clus) && !(c1 == 0 && ftype == 32 && pai == root_clus))
        prob(P_DOT, "%s: \"..\" aponta para o cluster %u, a pasta de cima comeca no %u", aqui, c1, pai);
    }
  }

  for (i = 0; i < n_ent; i++) {
    const unsigned char* e = ents + (size_t)i * 32;
    unsigned attr = e[11], start, tam;
    char nome[264], n83[16];
    int minusc, dot;
    if (e[0] == 0) {
      if (lfn_falta && !calado) prob(P_LFN, "%s: nome longo sem a entrada 8.3 no fim da pasta", aqui);
      break;
    }
    if (e[0] == 0xE5) {
      if (lfn_falta && !calado) prob(P_LFN, "%s: nome longo interrompido por uma entrada apagada (entrada %u)", aqui, lfn_ini);
      lfn_falta = 0;
      continue;
    }
    if ((attr & 0x3F) == 0x0F) {
      unsigned ord = e[0];
      int k;
      if (ord & 0x40) {
        if (lfn_falta && !calado) prob(P_LFN, "%s: nome longo interrompido por outro (entrada %u)", aqui, lfn_ini);
        ord &= 0x3F;
        if (ord < 1 || ord > 20) {
          if (!calado) prob(P_LFN, "%s: pedaco de nome longo com ordem %u invalida (entrada %u)", aqui, ord, i);
          lfn_falta = 0;
          continue;
        }
        lfn_falta = (int)ord;
        lfn_sum = e[13];
        lfn_ini = i;
        memset(lnome, 0, sizeof lnome);
        lnome_ok = 1;
      } else if (!lfn_falta || (int)ord != lfn_falta || e[13] != lfn_sum) {
        if (!calado)
          prob(P_LFN, "%s: pedaco de nome longo orfao ou fora de ordem (entrada %u, ordem %u)", aqui, i, ord & 0x3F);
        lfn_falta = 0;
        continue;
      }
      /* 13 caracteres: 1..10 (5), 14..25 (6), 28..31 (2) */
      {
        static const unsigned char pos[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
        int base = ((int)(ord & 0x3F) - 1) * 13;
        for (k = 0; k < 13; k++) {
          unsigned u = r16(e + pos[k]);
          if (u == 0 || u == 0xFFFF) break;
          if (base + k < 255) lnome[base + k] = uni_oem(u);
        }
      }
      if (e[26] || e[27]) {
        if (!calado) prob(P_LFN, "%s: pedaco de nome longo com cluster diferente de 0 (entrada %u)", aqui, i);
      }
      lfn_falta = (int)(ord & 0x3F) - 1;
      if (lfn_falta == 0) lfn_falta = -1;  /* completo: espera a 8.3 */
      continue;
    }

    /* entrada 8.3 */
    nome83(e, n83);
    if (lfn_falta == -1 && lnome_ok && lfn_sum == sum11(e) && lnome[0]) {
      strcpy(nome, lnome);
    } else {
      if (lfn_falta && !calado) {
        if (lfn_falta == -1)
          prob(P_LFN, "%s: o nome longo antes de %s nao confere (soma %02X, esperada %02X)", aqui, n83, lfn_sum,
               sum11(e));
        else
          prob(P_LFN, "%s: o nome longo antes de %s esta incompleto", aqui, n83);
      }
      strcpy(nome, n83);
    }
    lfn_falta = 0;
    lnome_ok = 0;

    if ((attr & 0x08) && !(attr & 0x10)) {
      if (!calado) {
        if (!raiz) prob(P_ATRIB, "%s: rotulo de volume (%s) fora da raiz", aqui, n83);
        else if (++rotulos > 1) prob(P_ATRIB, "\\: mais de um rotulo de volume (%s)", n83);
      }
      continue;
    }

    dot = !memcmp(e, ".          ", 11) || !memcmp(e, "..         ", 11);
    start = r16(e + 26) | (ftype == 32 ? r16(e + 20) << 16 : 0);
    tam = r32(e + 28);
    if (dot) {
      if (!calado && (raiz || i > 1)) prob(P_DOT, "%s: entrada \"%s\" fora do lugar (entrada %u)", aqui, n83, i);
      continue;
    }

    if (!calado) {
      if (nome_ruim(e, &minusc))
        prob(P_NOME, "%s: nome 8.3 com caractere invalido: \"%.11s\" (entrada %u)", aqui, (const char*)e, i);
      else if (minusc)
        prob(P_NOME, "%s: nome 8.3 com minusculas: \"%.11s\" (o DOS nao acha)", aqui, (const char*)e);
      if ((attr & 0xC0) || ((attr & 0x08) && (attr & 0x10)))
        prob(P_ATRIB, "%s\\%s: atributos invalidos %02X", aqui, nome, attr);
      if (ftype != 32 && r16(e + 20))
        prob(P_ATRIB, "%s\\%s: campo de cluster alto %04X numa FAT%d", aqui, nome, r16(e + 20), ftype);
    }

    {
      int len;
      unsigned nid_este = ++nid;
      ajunta(caminho, &len, nome);
      if (attr & 0x10) {
        int ok = 1;
        n_pastas += calado ? 0 : 1;
        if (!calado) {
          if (tam != 0) prob(P_ATRIB, "%s: pasta com tamanho %u (deveria ser 0)", caminho, tam);
          if (start == 0) prob(P_INICIO, "%s: pasta sem cluster", caminho);
          else cl_pastas += cadeia(start, nid_este, caminho, &ok);
        } else if (start) {
          cadeia_quem(start, nid_este, caminho);
        }
        if (start >= 2 && start <= maxc && dono[start] == nid_este) {
          if (prof + 1 >= MAX_PROF) {
            if (!calado) prob(P_PROFUNDO, "%s: mais de %d pastas uma dentro da outra; nao desce", caminho, MAX_PROF);
          } else {
            visita_pasta(start, nid_este, raiz ? 0 : self, 0, prof + 1);
          }
        }
      } else {
        if (!calado) {
          unsigned n = 0, need;
          int ok = 1;
          n_arqs++;
          bytes_arqs += tam;
          if (start == 0) {
            if (tam) prob(P_INICIO, "%s: tamanho %u mas nenhum cluster (os dados sumiram)", caminho, tam);
          } else {
            n = cadeia(start, nid_este, caminho, &ok);
            cl_arqs += n;
            need = (unsigned)(((u64)tam + cbytes - 1) / cbytes);
            if (ok && n < need)
              prob(P_TAM_FALTA, "%s: tamanho %u pede %u clusters, a cadeia tem %u (faltam %llu KB)", caminho, tam,
                   need, n, kb_de(need - n));
            else if (ok && n > need)
              prob(P_TAM_SOBRA, "%s: tamanho %u pede %u clusters, a cadeia tem %u (%llu KB a mais)", caminho, tam,
                   need, n, kb_de(n - need));
          }
        } else if (start) {
          cadeia_quem(start, nid_este, caminho);
        }
      }
      caminho[len] = 0;
    }
  }
}

static void percorre(void) {
  nid = 1;
  caminho[0] = 0;
  if (ftype == 32) {
    int ok;
    if (!calado) cl_pastas += cadeia(root_clus, 1, "\\ (raiz)", &ok);
    else cadeia_quem(root_clus, 1, "\\ (raiz)");
    visita_pasta(root_clus, 1, 0, 0, 0);
  } else {
    visita_pasta(0, 1, 0, 1, 0);
  }
}

/* ======================= 4. perdidos ======================= */

static void perdidos(void) {
  unsigned char* apont;
  unsigned c, v, mostradas = 0;
  apont = (unsigned char*)calloc(1, maxc / 8 + 1);
  if (!apont) {
    diz("Sem memoria para procurar cadeias perdidas.\n");
    return;
  }
  for (c = 2; c <= maxc; c++) {
    v = fat_get(c);
    if (em_uso(v) && dono[c] == 0 && v >= 2 && v <= maxc && dono[v] == 0 && em_uso(fat_get(v)))
      apont[v >> 3] |= (unsigned char)(1 << (v & 7));
  }
  for (c = 2; c <= maxc; c++) {
    unsigned n = 0, x;
    v = fat_get(c);
    if (!em_uso(v) || dono[c] != 0 || ((apont[c >> 3] >> (c & 7)) & 1)) continue;
    /* cabeca de cadeia perdida */
    x = c;
    while (x >= 2 && x <= maxc && dono[x] == 0 && em_uso(fat_get(x))) {
      dono[x] = ID_PERDIDO;
      n++;
      v = fat_get(x);
      if (v < 2 || v > maxc) break;
      x = v;
    }
    n_perd_cad++;
    n_perd_cl += n;
    mostradas++;
    prob(P_PERDIDO, "cadeia perdida no cluster %u: %u clusters (%llu KB) sem arquivo", c, n, kb_de(n));
  }
  /* o que sobrou esta em ciclos sem cabeca */
  {
    unsigned resto = 0;
    for (c = 2; c <= maxc; c++)
      if (em_uso(fat_get(c)) && dono[c] == 0) {
        resto++;
        dono[c] = ID_PERDIDO;
      }
    if (resto) {
      n_perd_cl += resto;
      n_perd_cad++;
      prob(P_PERDIDO, "%u clusters (%llu KB) perdidos em ciclos (a cadeia nao tem comeco)", resto, kb_de(resto));
    }
  }
  free(apont);
}

/* ======================= 5. superficie (/V) ======================= */

static void superficie(void) {
  unsigned char* buf;
  unsigned c = 2, ultimo = 0, maus = 0;
  unsigned run_max = 65536u / cbytes;
  if (run_max == 0) run_max = 1;
  buf = (unsigned char*)malloc((size_t)run_max * cbytes);
  if (!buf) {
    diz("Sem memoria para o /V.\n");
    return;
  }
  while (c <= maxc) {
    unsigned n = 0, k;
    unsigned pct = (unsigned)((u64)(c - 2) * 100u / clusters);
    if (pct != ultimo) {
      progresso("\rLendo os clusters em uso: %u%%", pct);
      ultimo = pct;
    }
    if (!em_uso(fat_get(c))) {
      c++;
      continue;
    }
    while (c + n <= maxc && n < run_max && em_uso(fat_get(c + n))) n++;
    if (fonte_le(lba512(first_data + (u64)(c - 2) * spc), n * spc * s512, buf)) {
      for (k = 0; k < n; k++)
        if (fonte_le(lba512(first_data + (u64)(c + k - 2) * spc), spc * s512, buf)) {
          prob(P_SUPERFICIE, "o cluster %u (setor %llu do volume) nao le", c + k,
               first_data + (u64)(c + k - 2) * spc);
          marca_inter(c + k);
          maus++;
        }
    }
    c += n;
  }
  progresso("\rLendo os clusters em uso: 100%%\n");
  if (!maus) diz("Todos os clusters em uso foram lidos sem erro.\n");
  free(buf);
}

/* ======================= tudo ======================= */

static void fmt_kb(char* out, u64 kb) {
  if (kb < 10240) sprintf(out, "%llu KB", kb);
  else if (kb < 10240ull * 1024) sprintf(out, "%llu MB", kb / 1024);
  else sprintf(out, "%llu,%llu GB", kb / (1024 * 1024), kb * 10 / (1024 * 1024) % 10);
}

int verifica(void) {
  char a[32], b[32];
  if (le_boot()) return -1;
  if (xp) {
    /* cabecalho e a area reservada inteira (boot, FSInfo, copia do boot) */
    unsigned char h[16];
    u64 v = tot_secs * bps;
    unsigned char* r = (unsigned char*)malloc(rsv * bps);
    int k;
    memcpy(h, "CHKDSKX1", 8);
    for (k = 0; k < 8; k++) h[8 + k] = (unsigned char)(v >> (8 * k));
    fwrite(h, 1, 16, xp);
    if (r && fonte_le(0, rsv * s512, r) == 0) exporta(0, r, rsv * bps);
    else exporta(0, boot, bps);
    free(r);
  }
  diz("Volume FAT%d: %u bytes/setor, %u setores/cluster (%u bytes), %u clusters, %u FATs de %u setores\n", ftype,
      bps, spc, cbytes, clusters, nfats, fat_secs);
  {
    const unsigned char* r = boot + (ftype == 32 ? 71 : 43);
    unsigned serie = r32(boot + (ftype == 32 ? 67 : 39));
    if (boot[ftype == 32 ? 66 : 38] == 0x29)
      diz("Rotulo \"%.11s\", serie %04X-%04X\n", (const char*)r, serie >> 16, serie & 0xFFFF);
  }
  if (le_fat()) return -1;
  if (ftype == 32) le_fat32_extras();

  dono = (unsigned*)calloc((size_t)maxc + 1, sizeof(unsigned));
  inter = (unsigned char*)calloc(1, maxc / 8 + 1);
  if (!dono || !inter) {
    diz("Sem memoria para o mapa dos clusters (%u KB).\n", (maxc + 1) / 256);
    return -1;
  }

  progresso("Verificando as pastas e os arquivos...\n");
  calado = 0;
  percorre();
  progresso("Procurando cadeias perdidas...\n");
  perdidos();
  if (opt_verifica) superficie();

  if (n_inter) {
    diz("\nDe quem sao os clusters cruzados ou ilegiveis:\n");
    calado = 1;
    percorre();
    {
      unsigned c;
      for (c = 2; c <= maxc; c++)
        if (eh_inter(c) && (dono[c] == 0 || dono[c] == ID_PERDIDO))
          diz("    cluster %u: %s\n", c, dono[c] ? "cadeia perdida" : "nenhum arquivo");
    }
    calado = 0;
  }

  diz("\n");
  fmt_kb(a, (u64)clusters * cbytes / 1024);
  diz("%12s no volume (%u clusters)\n", a, clusters);
  fmt_kb(a, bytes_arqs / 1024);
  fmt_kb(b, kb_de(cl_arqs));
  diz("%12s em %u arquivos (ocupando %s)\n", a, n_arqs, b);
  fmt_kb(a, kb_de(cl_pastas));
  diz("%12s em %u pastas\n", a, n_pastas + 1);
  if (n_perd_cl) {
    fmt_kb(a, kb_de(n_perd_cl));
    diz("%12s em %u cadeias perdidas\n", a, n_perd_cad);
  }
  if (n_ruins) {
    fmt_kb(a, kb_de(n_ruins));
    diz("%12s em clusters marcados como ruins (%u)\n", a, n_ruins);
  }
  fmt_kb(a, kb_de(n_livres));
  diz("%12s livres (%u clusters)\n", a, n_livres);
  return 0;
}
