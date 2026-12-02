/* DISCO.C - Le os SSDs NVMe pelo kernel (k_nvme_disk_*), a tabela de cada um
 * (GPT ou MBR) e o comeco de cada particao, para dizer o sistema de arquivos.
 * Como o GPTLS (develop/DISCO), os exports sao procurados com k_dl_sym: num
 * kernel mais velho o programa ve so o SSD do D: (k_nvme_raw_read). */
#include "SPART.H"

struct disco discos[MAX_DISCOS];
int n_discos;
int kernel_novo;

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
static int (*k_p_write)(int disk, unsigned lo, unsigned hi, unsigned count, const void* buf);
static int (*k_p_info)(int disk, disk_info* out);
static int (*k_p_raw_read)(unsigned lba, unsigned count, void* buf);
static unsigned (*k_p_raw_sectors)(void);

const char* const tipos_nome[N_TIPOS] = {
  "Linux dados (ext4)",
  "Dados basicos (NTFS, FAT32, exFAT)",
  "Linux swap",
  "Sistema EFI",
  "Linux /home",
};

/* GUIDs na ordem em que ficam no disco (os 3 primeiros campos invertidos). */
const unsigned char tipos_guid[N_TIPOS][16] = {
  {0xAF, 0x3D, 0xC6, 0x0F, 0x83, 0x84, 0x72, 0x47, 0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE4},
  {0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44, 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7},
  {0x6D, 0xFD, 0x57, 0x06, 0xAB, 0xA4, 0xC4, 0x43, 0x84, 0xE5, 0x09, 0x33, 0xC8, 0x4B, 0x4F, 0x4F},
  {0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B},
  {0xE1, 0xC7, 0x3A, 0x93, 0xB4, 0x2E, 0x13, 0x4F, 0xB8, 0x44, 0x0E, 0x14, 0xE2, 0xAE, 0xF9, 0x15},
};

unsigned r16(const unsigned char* p) { return p[0] | (p[1] << 8); }
unsigned r32(const unsigned char* p) {
  return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24);
}
unsigned long long r64(const unsigned char* p) {
  return r32(p) | ((unsigned long long)r32(p + 4) << 32);
}
void w32(unsigned char* p, unsigned v) {
  p[0] = (unsigned char)v;
  p[1] = (unsigned char)(v >> 8);
  p[2] = (unsigned char)(v >> 16);
  p[3] = (unsigned char)(v >> 24);
}
void w64(unsigned char* p, unsigned long long v) {
  w32(p, (unsigned)v);
  w32(p + 4, (unsigned)(v >> 32));
}

void disco_inicia(void) {
  int d;
  k_p_count = (int (*)(void))k_dl_sym(0, "k_nvme_disk_count", 0);
  k_p_read = (int (*)(int, unsigned, unsigned, unsigned, void*))k_dl_sym(0, "k_nvme_disk_read", 0);
  k_p_write = (int (*)(int, unsigned, unsigned, unsigned, const void*))k_dl_sym(0, "k_nvme_disk_write", 0);
  k_p_info = (int (*)(int, disk_info*))k_dl_sym(0, "k_nvme_disk_info", 0);
  k_p_raw_read = (int (*)(unsigned, unsigned, void*))k_dl_sym(0, "k_nvme_raw_read", 0);
  k_p_raw_sectors = (unsigned (*)(void))k_dl_sym(0, "k_nvme_raw_sectors", 0);
  if (!k_p_count || !k_p_read || !k_p_info) k_p_count = 0, k_p_read = 0, k_p_info = 0, k_p_write = 0;
  kernel_novo = k_p_count != 0;
  n_discos = 0;
  if (k_p_count) n_discos = k_p_count();
  else if (k_p_raw_read && k_p_raw_sectors && k_p_raw_sectors()) n_discos = 1;
  if (n_discos > MAX_DISCOS) n_discos = MAX_DISCOS;
  if (n_discos < 0) n_discos = 0;
  for (d = 0; d < n_discos; d++) disco_le(d);
}

int disco_le_setores(int d, unsigned long long lba, unsigned count, void* buf) {
  if (k_p_read) return k_p_read(d, (unsigned)lba, (unsigned)(lba >> 32), count, buf);
  if (d != 0 || !k_p_raw_read || lba + count > 0xFFFFFFFFull) return -1;
  return k_p_raw_read((unsigned)lba, count, buf);
}

int disco_pode_gravar(void) { return k_p_write != 0; }

int disco_grava_setores(int d, unsigned long long lba, unsigned count, const void* buf) {
  if (!k_p_write) return -100;
  return k_p_write(d, (unsigned)lba, (unsigned)(lba >> 32), count, buf);
}

const char* nome_tipo_gpt(const unsigned char* g) {
  int i;
  for (i = 0; i < N_TIPOS; i++)
    if (!memcmp(g, tipos_guid[i], 16)) {
      switch (i) {
        case 0: return "Linux dados";
        case 1: return "basic data";
        case 2: return "Linux swap";
        case 3: return "EFI";
        case 4: return "Linux /home";
      }
    }
  switch (r32(g)) {
    case 0xC12A7328u: return "EFI";
    case 0xE3C9E316u: return "MS reservada";
    case 0xEBD0A0A2u: return "basic data";
    case 0xDE94BBA4u: return "WinRE";
    case 0x5808C8AAu: return "LDM meta";
    case 0xAF9B60A0u: return "LDM dados";
    case 0x0FC63DAFu: return "Linux dados";
    case 0x4F68BCE3u: return "Linux /";
    case 0x0657FD6Du: return "Linux swap";
    case 0xE6D6D379u: return "Linux LVM";
    case 0xA19D880Fu: return "Linux RAID";
    case 0x933AC7E1u: return "Linux /home";
    case 0xBC13C2FFu: return "Linux /boot";
    case 0x21686148u: return "BIOS boot";
    case 0x48465300u: return "Apple HFS+";
    case 0x7C3457EFu: return "Apple APFS";
  }
  return "?";
}

const char* nome_tipo_mbr(unsigned t) {
  switch (t) {
    case 0x01: return "FAT12";
    case 0x04: case 0x06: case 0x0E: return "FAT16";
    case 0x0B: case 0x0C: return "FAT32";
    case 0x07: return "NTFS/exFAT";
    case 0x05: case 0x0F: case 0x85: return "estendida";
    case 0x27: return "WinRE";
    case 0x82: return "Linux swap";
    case 0x83: return "Linux";
    case 0x8E: return "Linux LVM";
    case 0xEE: return "GPT protetor";
    case 0xEF: return "EFI";
  }
  return "?";
}

void fmt_setores(char* out, unsigned long long s) {
  unsigned long long mb = s / MIB;
  if (s < MIB) sprintf(out, "%u KB", (unsigned)(s / 2));
  else if (mb < 1024) sprintf(out, "%u MB", (unsigned)mb);
  else if (mb < 1024ull * 1024) {
    unsigned d = (unsigned)(mb * 10 / 1024);
    if (d < 1000) sprintf(out, "%u,%u GB", d / 10, d % 10);
    else sprintf(out, "%u GB", d / 10);
  } else {
    unsigned d = (unsigned)(mb * 10 / (1024 * 1024));
    sprintf(out, "%u,%u TB", d / 10, d % 10);
  }
}

static unsigned char sb[4096];

/* Rotulo FAT/NTFS sem os espacos do fim. */
static void copia_rotulo(char* out, const unsigned char* p, int n) {
  int i;
  for (i = 0; i < n && p[i] >= 32 && p[i] < 127; i++) out[i] = (char)p[i];
  out[i] = 0;
  while (i > 0 && out[i - 1] == ' ') out[--i] = 0;
}

/* Le o comeco da particao e diz o que tem. */
static void sistema(int d, struct part* p) {
  unsigned char* e = sb + 1024;
  p->fs[0] = p->rotulo[0] = p->extra[0] = 0;
  if (disco_le_setores(d, p->ini, 8, sb)) {
    strcpy(p->fs, "(erro)");
    return;
  }
  if (r16(e + 56) == 0xEF53) {
    unsigned inc = r32(e + 96), bs = 1024u << r32(e + 24);
    unsigned long long blocos = r32(e + 4), livres = r32(e + 12);
    char a[16];
    if (inc & 0x80) {
      blocos |= (unsigned long long)r32(e + 0x150) << 32;
      livres |= (unsigned long long)r32(e + 0x158) << 32;
    }
    strcpy(p->fs, (inc & 0x40) ? "ext4" : (r32(e + 92) & 4) ? "ext3" : "ext2");
    copia_rotulo(p->rotulo, e + 120, 16);
    fmt_setores(a, livres * (bs / 512));
    sprintf(p->extra, "livres %s, montada em \"%.20s\"", a, (const char*)(e + 136));
    (void)blocos;
    return;
  }
  if (!memcmp(sb + 3, "NTFS    ", 8)) { strcpy(p->fs, "NTFS"); return; }
  if (!memcmp(sb + 3, "EXFAT   ", 8)) { strcpy(p->fs, "exFAT"); return; }
  if (!memcmp(sb + 82, "FAT32", 5)) {
    strcpy(p->fs, "FAT32");
    copia_rotulo(p->rotulo, sb + 71, 11);
    return;
  }
  if (!memcmp(sb + 54, "FAT", 3)) {
    strcpy(p->fs, sb[57] == '1' && sb[58] == '2' ? "FAT12" : "FAT16");
    copia_rotulo(p->rotulo, sb + 43, 11);
    return;
  }
  if (!memcmp(sb, "LUKS\xBA\xBE", 6)) { strcpy(p->fs, "LUKS"); strcpy(p->extra, "criptografada"); return; }
  if (!memcmp(sb, "XFSB", 4)) { strcpy(p->fs, "xfs"); return; }
  if (!memcmp(sb + 4086, "SWAPSPACE2", 10)) { strcpy(p->fs, "swap"); return; }
  if (!memcmp(sb + 4086, "S1SUSPEND", 9) || !memcmp(sb + 4086, "S2SUSPEND", 9) ||
      !memcmp(sb + 4086, "ULSUSPEND", 9) || !memcmp(sb + 4086, "LINHIB0001", 10)) {
    strcpy(p->fs, "swap");
    strcpy(p->extra, "HIBERNADO: nao monte rw o Linux dele");
    return;
  }
  if (p->fim - p->ini > 256 && disco_le_setores(d, p->ini + 128, 1, sb) == 0 &&
      !memcmp(sb + 64, "_BHRfS_M", 8)) {
    strcpy(p->fs, "btrfs");
    return;
  }
  strcpy(p->fs, "-");
}

/* Nome UTF-16 da GPT em ASCII (o resto vira ?). */
static void nome_gpt(char* out, const unsigned char* e) {
  int k;
  for (k = 0; k < 36 && k < 39; k++) {
    unsigned c = r16(e + 56 + 2 * k);
    if (!c) break;
    out[k] = c >= 32 && c < 127 ? (char)c : '?';
  }
  out[k] = 0;
}

static unsigned char ents[65536];

static int le_gpt(int d, struct disco* dk) {
  unsigned char* h = dk->hdr;
  unsigned hs, crc, i, nsec;
  if (disco_le_setores(d, 1, 1, h) || memcmp(h, "EFI PART", 8)) return -1;
  hs = r32(h + 12);
  dk->gpt_ruim = 0;
  if (hs >= 92 && hs <= 512) {
    unsigned char t[512];
    memcpy(t, h, 512);
    w32(t + 16, 0);
    crc = crc32(t, hs, 0);
    if (crc != r32(h + 16)) dk->gpt_ruim = 1;
  } else {
    dk->gpt_ruim = 1;
  }
  dk->prim_uso = r64(h + 40);
  dk->ult_uso = r64(h + 48);
  dk->ent_lba = r64(h + 72);
  dk->n_ent = r32(h + 80);
  dk->tam_ent = r32(h + 84);
  dk->tabela = TAB_GPT;
  if (dk->tam_ent < 128 || dk->tam_ent > 512 || (dk->tam_ent & (dk->tam_ent - 1)) ||
      (unsigned long long)dk->n_ent * dk->tam_ent > sizeof ents || !dk->n_ent) {
    dk->gpt_ruim = 1;
    return 0;
  }
  nsec = (dk->n_ent * dk->tam_ent + 511) / 512;
  for (i = 0; i < nsec; i += 32) {
    unsigned c = nsec - i > 32 ? 32 : nsec - i;
    if (disco_le_setores(d, dk->ent_lba + i, c, ents + i * 512)) {
      dk->gpt_ruim = 1;
      return 0;
    }
  }
  if (crc32(ents, dk->n_ent * dk->tam_ent, 0) != r32(h + 88)) dk->gpt_ruim = 1;
  for (i = 0; i < dk->n_ent && dk->n < MAX_PART; i++) {
    const unsigned char* e = ents + i * dk->tam_ent;
    struct part* p;
    static const unsigned char zero[16];
    if (!memcmp(e, zero, 16)) continue;
    p = &dk->p[dk->n++];
    memset(p, 0, sizeof *p);
    p->tipo_linha = P_PART;
    p->num = (int)i + 1;
    p->slot = (int)i;
    p->ini = r64(e + 32);
    p->fim = r64(e + 40);
    memcpy(p->tipo, e, 16);
    memcpy(p->guid, e + 16, 16);
    memcpy(p->cru, e, 128);
    nome_gpt(p->nome, e);
  }
  return 0;
}

static int le_mbr(int d, struct disco* dk) {
  unsigned char m[512];
  int i;
  if (disco_le_setores(d, 0, 1, m) || m[510] != 0x55 || m[511] != 0xAA) return -1;
  dk->tabela = TAB_MBR;
  for (i = 0; i < 4; i++) {
    const unsigned char* e = m + 446 + i * 16;
    unsigned ini = r32(e + 8), cnt = r32(e + 12);
    struct part* p;
    if (!cnt || !e[4]) continue;
    p = &dk->p[dk->n++];
    memset(p, 0, sizeof *p);
    p->tipo_linha = P_PART;
    p->num = i + 1;
    p->slot = i;
    p->ini = ini;
    p->fim = (unsigned long long)ini + cnt - 1;
    p->mbr_tipo = e[4];
  }
  return 0;
}

static void ordena(struct disco* dk) {
  int i, j;
  for (i = 1; i < dk->n; i++) {
    struct part t = dk->p[i];
    for (j = i; j > 0 && dk->p[j - 1].ini > t.ini; j--) dk->p[j] = dk->p[j - 1];
    dk->p[j] = t;
  }
}

void disco_refaz_livres(struct disco* dk) {
  int i, k = 0;
  unsigned long long pos, fim;
  static struct part tmp[MAX_PART];
  int nt = 0;
  for (i = 0; i < dk->n; i++)
    if (dk->p[i].tipo_linha == P_PART) dk->p[k++] = dk->p[i];
  dk->n = k;
  ordena(dk);
  if (dk->tabela == TAB_GPT) {
    pos = dk->prim_uso;
    fim = dk->ult_uso;
  } else if (dk->tabela == TAB_MBR) {
    pos = 2048;
    fim = dk->setores ? dk->setores - 1 : 0;
  } else {
    return;
  }
  for (i = 0; i <= dk->n && nt < MAX_PART; i++) {
    unsigned long long prox = i < dk->n ? dk->p[i].ini : fim + 1;
    /* livre a partir do proximo MB inteiro: so conta se sobrar 1 MB */
    unsigned long long a = (pos + MIB - 1) / MIB * MIB;
    if (prox > a && prox - a >= MIB) {
      struct part* p = &tmp[nt++];
      memset(p, 0, sizeof *p);
      p->tipo_linha = P_LIVRE;
      p->slot = -1;
      p->ini = a;
      p->fim = prox - 1;
      strcpy(p->fs, "livre");
    }
    if (i < dk->n && nt < MAX_PART) {
      tmp[nt++] = dk->p[i];
      if (dk->p[i].fim + 1 > pos) pos = dk->p[i].fim + 1;
    }
  }
  memcpy(dk->p, tmp, sizeof(struct part) * nt);
  dk->n = nt;
}

int disco_le(int d) {
  struct disco* dk = &discos[d];
  int i;
  memset(dk, 0, sizeof *dk);
  if (k_p_info) {
    disk_info in;
    memset(&in, 0, sizeof in);
    if (k_p_info(d, &in) != 0) return -1;
    dk->setores = in.sectors;
    dk->sodos_lba = in.part_lba;
    dk->sodos_secs = in.part_secs;
    dk->pci = in.pci;
    memcpy(dk->modelo, in.name, 43);
    dk->modelo[43] = 0;
  } else {
    dk->setores = k_p_raw_sectors ? k_p_raw_sectors() : 0;
    strcpy(dk->modelo, "SSD NVMe");
  }
  if (!dk->setores) return -1;
  dk->existe = 1;
  if (le_gpt(d, dk) != 0 && le_mbr(d, dk) != 0) dk->tabela = TAB_NADA;
  for (i = 0; i < dk->n; i++) {
    struct part* p = &dk->p[i];
    sistema(d, p);
    p->letra = monta_letra(d, p->num);
    if (d == 0 && dk->sodos_secs && p->ini == dk->sodos_lba) {
      p->letra = 'D';
      strcpy(p->extra, "SODOSHD: o disco do sistema");
    }
  }
  disco_refaz_livres(dk);
  return 0;
}
