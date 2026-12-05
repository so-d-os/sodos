/* FONTE.C - De onde o CHKDISK le os setores: o D: (a particao SODOSHD do
 * SSD 0), uma particao de qualquer SSD NVMe ou uma imagem de disco.
 * Os exports do kernel sao procurados com k_dl_sym, como no GPTLS e no
 * SPART: num kernel sem k_nvme_disk_* so o SSD do D: e lido
 * (k_nvme_raw_read). Nenhuma funcao daqui grava. */
#include "CHKDISK.H"

struct fonte fonte;

typedef struct {
  unsigned long long sectors;
  unsigned long long part_lba;
  unsigned part_secs;
  unsigned pci;
  char name[44];
} disk_info;

/* Ponteiros com nome k_*: so assim o cc passa os argumentos em registrador.
 * O cc (x32) passa 32 bits por argumento: o LBA vai em duas metades. */
static int (*k_p_count)(void);
static int (*k_p_read)(int disk, unsigned lo, unsigned hi, unsigned count, void* buf);
static int (*k_p_info)(int disk, disk_info* out);
static int (*k_p_raw_read)(unsigned lba, unsigned count, void* buf);
static unsigned (*k_p_raw_sectors)(void);
static int achou_exports;

unsigned r16(const unsigned char* p) { return p[0] | (p[1] << 8); }
unsigned r32(const unsigned char* p) {
  return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24);
}
u64 r64(const unsigned char* p) { return r32(p) | ((u64)r32(p + 4) << 32); }

static void exports(void) {
  if (achou_exports) return;
  achou_exports = 1;
  k_p_count = (int (*)(void))k_dl_sym(0, "k_nvme_disk_count", 0);
  k_p_read = (int (*)(int, unsigned, unsigned, unsigned, void*))k_dl_sym(0, "k_nvme_disk_read", 0);
  k_p_info = (int (*)(int, disk_info*))k_dl_sym(0, "k_nvme_disk_info", 0);
  k_p_raw_read = (int (*)(unsigned, unsigned, void*))k_dl_sym(0, "k_nvme_raw_read", 0);
  k_p_raw_sectors = (unsigned (*)(void))k_dl_sym(0, "k_nvme_raw_sectors", 0);
  if (!k_p_count || !k_p_read || !k_p_info) k_p_count = 0, k_p_read = 0, k_p_info = 0;
}

/* Setores do disco inteiro (LBA absoluto). */
static int disco_le(int d, u64 lba, unsigned n, void* buf) {
  if (k_p_read) return k_p_read(d, (unsigned)lba, (unsigned)(lba >> 32), n, buf);
  if (d != 0 || !k_p_raw_read || lba + n > 0xFFFFFFFFull) return -1;
  return k_p_raw_read((unsigned)lba, n, buf);
}

/* Setores do arquivo de imagem (LBA absoluto). fseek e de 32 bits: ate 2 GB. */
static int arq_le(u64 lba, unsigned n, void* buf) {
  u64 off = lba * 512ull;
  if (!fonte.f || off + (u64)n * 512ull > 0x7FFFFFFFull) return -1;
  if (fseek(fonte.f, (long)off, SEEK_SET)) return -1;
  if (fread(buf, 512, n, fonte.f) != n) return -1;
  return 0;
}

static int cru_le(u64 lba, unsigned n, void* buf) {
  if (fonte.tipo == F_NVME) return disco_le(fonte.disco, lba, n, buf);
  if (fonte.tipo == F_ARQ) return arq_le(lba, n, buf);
  return -1;
}

int fonte_le(u64 lba, unsigned n, void* buf) {
  unsigned char* p = (unsigned char*)buf;
  if (fonte.setores && (lba >= fonte.setores || n > fonte.setores - lba)) return -2;
  while (n) {
    unsigned k = n > 128 ? 128 : n;
    if (cru_le(fonte.base + lba, k, p)) return -1;
    p += k * 512u;
    lba += k;
    n -= k;
  }
  return 0;
}

void fonte_fecha(void) {
  if (fonte.f) fclose(fonte.f);
  fonte.f = 0;
  fonte.tipo = F_NADA;
}

int eh_boot_fat(const unsigned char* b) {
  unsigned bps = r16(b + 11), spc = b[13];
  if (b[510] != 0x55 || b[511] != 0xAA) return 0;
  if (b[0] != 0xEB && b[0] != 0xE9) return 0;
  if (bps != 512 && bps != 1024 && bps != 2048 && bps != 4096) return 0;
  if (spc == 0 || (spc & (spc - 1))) return 0;
  if (b[16] == 0 || r16(b + 14) == 0) return 0;
  return 1;
}

/* Rotulo do BPB (FAT16 em 43, FAT32 em 71). */
static int rotulo_eh(const unsigned char* b, const char* r) {
  int off = (r16(b + 22) == 0) ? 71 : 43;
  return !memcmp(b + off, r, strlen(r));
}

static unsigned char setor[512];
static unsigned char ents[128 * 128];

/* Procura o volume no disco/imagem ja aberto em fonte (base 0, sem limite).
 * part > 0: a particao part da tabela. part = 0: o setor 0 se for FAT, ou a
 * primeira particao FAT (ou a de rotulo "rotulo", se dado). */
static int acha_volume(int part, const char* rotulo, char* msg, int max) {
  u64 ini = 0, cnt = 0;
  int i, achou = 0;
  if (cru_le(0, 1, setor)) {
    snprintf(msg, max, "nao deu para ler o setor 0");
    return -1;
  }
  if (part == 0 && !rotulo && eh_boot_fat(setor)) {
    fonte.base = 0;
    fonte.part = 0;
    return 0;
  }
  if (setor[510] != 0x55 || setor[511] != 0xAA) {
    snprintf(msg, max, "o setor 0 nao tem FAT nem tabela de particoes");
    return -1;
  }
  if (setor[450] == 0xEE) {
    unsigned n_ent, tam;
    u64 ent_lba;
    if (cru_le(1, 1, setor) || memcmp(setor, "EFI PART", 8)) {
      snprintf(msg, max, "MBR protetor sem cabecalho GPT valido no setor 1");
      return -1;
    }
    n_ent = r32(setor + 80);
    tam = r32(setor + 84);
    ent_lba = r64(setor + 72);
    if (tam < 128 || tam > 512 || n_ent == 0) {
      snprintf(msg, max, "cabecalho GPT com entradas estranhas");
      return -1;
    }
    if ((u64)n_ent * tam > sizeof ents) n_ent = sizeof ents / tam;
    if (cru_le(ent_lba, (n_ent * tam + 511) / 512, ents)) {
      snprintf(msg, max, "nao deu para ler as entradas da GPT");
      return -1;
    }
    for (i = 0; i < (int)n_ent && !achou; i++) {
      const unsigned char* e = ents + i * tam;
      int j, vazia = 1;
      for (j = 0; j < 16; j++)
        if (e[j]) vazia = 0;
      if (vazia) continue;
      ini = r64(e + 32);
      cnt = r64(e + 40) - ini + 1;
      if (part > 0) {
        if (i + 1 == part) achou = i + 1;
        continue;
      }
      if (cru_le(ini, 1, setor) == 0 && eh_boot_fat(setor) && (!rotulo || rotulo_eh(setor, rotulo)))
        achou = i + 1;
    }
  } else {
    unsigned char mbr[64];
    memcpy(mbr, setor + 446, 64);
    for (i = 0; i < 4 && !achou; i++) {
      const unsigned char* e = mbr + i * 16;
      if (e[4] == 0) continue;
      ini = r32(e + 8);
      cnt = r32(e + 12);
      if (part > 0) {
        if (i + 1 == part) achou = i + 1;
        continue;
      }
      if (cru_le(ini, 1, setor) == 0 && eh_boot_fat(setor) && (!rotulo || rotulo_eh(setor, rotulo)))
        achou = i + 1;
    }
  }
  if (!achou) {
    if (part > 0) snprintf(msg, max, "a tabela nao tem a particao %d", part);
    else snprintf(msg, max, "nenhuma particao FAT%s%s", rotulo ? " com rotulo " : "", rotulo ? rotulo : "");
    return -1;
  }
  fonte.base = ini;
  fonte.setores = cnt;
  fonte.part = achou;
  return 0;
}

int fonte_abre_d(char* msg, int max) {
  disk_info in;
  exports();
  memset(&fonte, 0, sizeof fonte);
  fonte.tipo = F_NVME;
  fonte.disco = 0;
  fonte.em_uso = 1;
  if (!k_p_read && !(k_p_raw_read && k_p_raw_sectors && k_p_raw_sectors())) {
    snprintf(msg, max, "este kernel nao le o SSD do D: (falta k_nvme_disk_read e k_nvme_raw_read)");
    fonte.tipo = F_NADA;
    return -1;
  }
  memset(&in, 0, sizeof in);
  if (k_p_info && k_p_info(0, &in) == 0 && in.part_secs) {
    fonte.base = in.part_lba;
    fonte.setores = in.part_secs;
  } else if (acha_volume(0, "SODOSHD", msg, max)) {
    fonte.tipo = F_NADA;
    return -1;
  }
  snprintf(fonte.nome, sizeof fonte.nome, "D: (SODOSHD, SSD 0, setor %llu)", fonte.base);
  return 0;
}

int fonte_abre_nvme(int disco, int part, char* msg, int max) {
  disk_info in;
  exports();
  memset(&fonte, 0, sizeof fonte);
  fonte.tipo = F_NVME;
  fonte.disco = disco;
  if (!k_p_read) {
    if (disco != 0 || !k_p_raw_read) {
      snprintf(msg, max, "este kernel so le o SSD 0 (falta k_nvme_disk_read)");
      fonte.tipo = F_NADA;
      return -1;
    }
  } else if (disco < 0 || disco >= k_p_count()) {
    snprintf(msg, max, "nao ha SSD NVMe %d (ha %d)", disco, k_p_count());
    fonte.tipo = F_NADA;
    return -1;
  }
  if (acha_volume(part, 0, msg, max)) {
    fonte.tipo = F_NADA;
    return -1;
  }
  memset(&in, 0, sizeof in);
  /* A SODOSHD montada como D: */
  if (disco == 0 && k_p_info && k_p_info(0, &in) == 0 && in.part_secs && in.part_lba == fonte.base)
    fonte.em_uso = 1;
  snprintf(fonte.nome, sizeof fonte.nome, "SSD %d, particao %d (setor %llu)%s", disco, fonte.part,
           fonte.base, fonte.em_uso ? " = D:" : "");
  return 0;
}

int fonte_abre_arq(const char* arq, int part, char* msg, int max) {
  long tam;
  memset(&fonte, 0, sizeof fonte);
  fonte.f = fopen(arq, "rb");
  if (!fonte.f) {
    snprintf(msg, max, "nao abriu o arquivo %s", arq);
    return -1;
  }
  fonte.tipo = F_ARQ;
  if (acha_volume(part, 0, msg, max)) {
    fonte_fecha();
    return -1;
  }
  /* Sem tabela, o volume vai ate o fim do arquivo. */
  if (fseek(fonte.f, 0, SEEK_END) == 0 && (tam = ftell(fonte.f)) > 0) {
    u64 fim = (u64)tam / 512u;
    if (fonte.base < fim && (!fonte.setores || fonte.base + fonte.setores > fim))
      fonte.setores = fim - fonte.base;
  }
  if (fonte.part)
    snprintf(fonte.nome, sizeof fonte.nome, "%.80s, particao %d (setor %llu)", arq, fonte.part, fonte.base);
  else
    snprintf(fonte.nome, sizeof fonte.nome, "%.100s", arq);
  return 0;
}
