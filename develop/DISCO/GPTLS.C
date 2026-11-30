/* GPTLS.C - GPTLS.EXE: particoes do SSD NVMe e o sistema de arquivos de cada
 * uma (so leitura).
 *
 *   GPTLS        lista os SSDs NVMe e a tabela de cada um
 *   GPTLS n      so o SSD n (0 = o do D:, 1.. = os outros)
 *
 * Le o disco cru pelo kernel, que so le e nunca grava. Com o kernel de
 * 2026-11-30 em diante (k_nvme_disk_*) ve todos os SSDs NVMe; nos mais
 * velhos, so o da SODOSHD (k_nvme_raw_read). Discos SATA ainda nao.
 *
 * Reconhece ext2/3/4 (com rotulo e espaco livre), NTFS, FAT, exFAT, swap do
 * Linux, LUKS, btrfs e xfs. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>

/* Os exports sao procurados com k_dl_sym, para o programa carregar em
 * kernel que nao os tem. Os ponteiros tem nome k_*: so assim o cc passa os
 * argumentos em registrador, como o kernel espera. O cc (x32) passa 32 bits
 * por argumento: o k_nvme_disk_read recebe o LBA em duas metades; o
 * k_nvme_raw_read antigo so chega a 2 TiB. */
typedef struct {
  unsigned long long sectors;
  unsigned long long part_lba;
  unsigned part_secs;
  unsigned pci;
  char name[44];
} disk_info;
static int (*k_p_count)(void);
static int (*k_p_read)(int disk, unsigned lo, unsigned hi, unsigned count, void* buf);
static int (*k_p_info)(int disk, disk_info* out);
static int (*k_p_raw_read)(unsigned lba, unsigned count, void* buf);
static unsigned (*k_p_raw_sectors)(void);
static int disco;

static int le(unsigned long long lba, unsigned count, void* buf) {
  if (k_p_read) return k_p_read(disco, (unsigned)lba, (unsigned)(lba >> 32), count, buf);
  if (disco != 0 || !k_p_raw_read || lba + count > 0xFFFFFFFFull) return -1;
  return k_p_raw_read((unsigned)lba, count, buf);
}

static unsigned char sb[4096];

static unsigned r16(const unsigned char* p) { return p[0] | (p[1] << 8); }
static unsigned r32(const unsigned char* p) {
  return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24);
}
static unsigned long long r64(const unsigned char* p) {
  return r32(p) | ((unsigned long long)r32(p + 4) << 32);
}

/* Tipos GPT conhecidos (os 4 primeiros bytes do GUID, little endian). */
static const char* tipo_gpt(const unsigned char* g) {
  unsigned t = r32(g);
  switch (t) {
    case 0xC12A7328u: return "EFI";
    case 0xE3C9E316u: return "MS reservada";
    case 0xEBD0A0A2u: return "basic data";
    case 0xDE94BBA4u: return "WinRE";
    case 0x0FC63DAFu: return "Linux dados";
    case 0x4F68BCE3u: return "Linux / x86-64";
    case 0x0657FD6Du: return "Linux swap";
    case 0xE6D6D379u: return "Linux LVM";
    case 0xA19D880Fu: return "Linux RAID";
    case 0x933AC7E1u: return "Linux /home";
    case 0xBC13C2FFu: return "Linux /boot";
    case 0x21686148u: return "BIOS boot";
  }
  return "?";
}

/* Le o inicio da particao e diz o que tem. */
static void sistema(unsigned long long lba) {
  unsigned char* e = sb + 1024;
  if (le(lba, 8, sb)) {
    printf("    (erro de leitura)\n");
    return;
  }
  if (r16(e + 56) == 0xEF53) {
    unsigned inc = r32(e + 96), bs = 1024u << r32(e + 24);
    unsigned long long blocos = r32(e + 4), livres = r32(e + 12);
    char rot[17];
    if (inc & 0x80) {
      blocos |= (unsigned long long)r32(e + 0x150) << 32;
      livres |= (unsigned long long)r32(e + 0x158) << 32;
    }
    memcpy(rot, e + 120, 16);
    rot[16] = 0;
    printf("    %s rotulo \"%s\": %llu MB, livres %llu MB, bloco %u, ultima montagem \"%.64s\"\n",
           (inc & 0x40) ? "ext4" : (r32(e + 92) & 4) ? "ext3" : "ext2", rot,
           blocos * bs / 1048576u, livres * bs / 1048576u, bs, (const char*)(e + 136));
    return;
  }
  if (!memcmp(sb + 3, "NTFS    ", 8)) { printf("    NTFS\n"); return; }
  if (!memcmp(sb + 3, "EXFAT   ", 8)) { printf("    exFAT\n"); return; }
  if (!memcmp(sb + 82, "FAT32", 5)) { printf("    FAT32 rotulo \"%.11s\"\n", (const char*)(sb + 71)); return; }
  if (!memcmp(sb + 54, "FAT", 3)) { printf("    FAT rotulo \"%.11s\"\n", (const char*)(sb + 43)); return; }
  if (!memcmp(sb, "LUKS\xBA\xBE", 6)) { printf("    LUKS (criptografado)\n"); return; }
  if (!memcmp(sb, "XFSB", 4)) { printf("    xfs\n"); return; }
  if (!memcmp(sb + 4086, "SWAPSPACE2", 10)) { printf("    swap do Linux\n"); return; }
  /* swsusp troca a assinatura ao hibernar: o Linux dono deste swap esta
   * hibernado, e montar rw o ext4 dele estraga os dois */
  if (!memcmp(sb + 4086, "S1SUSPEND", 9) || !memcmp(sb + 4086, "S2SUSPEND", 9) ||
      !memcmp(sb + 4086, "ULSUSPEND", 9) || !memcmp(sb + 4086, "LINHIB0001", 10)) {
    printf("    swap do Linux HIBERNADO: nao monte rw o ext4 deste Linux\n");
    return;
  }
  /* btrfs: superbloco em 64 KB */
  if (le(lba + 128, 1, sb) == 0 && !memcmp(sb + 64, "_BHRfS_M", 8)) {
    printf("    btrfs\n");
    return;
  }
  printf("    (sistema de arquivos nao reconhecido)\n");
}

static int gpt(void) {
  unsigned char hdr[512], set[512];
  unsigned long long el;
  unsigned n, esz, i, achou = 0;
  if (le(1, 1, hdr) || memcmp(hdr, "EFI PART", 8)) return -1;
  el = r64(hdr + 72);
  n = r32(hdr + 80);
  esz = r32(hdr + 84);
  if (esz < 128 || esz > 512 || (512 % esz) || n > 1024) {
    printf("GPT com entradas estranhas (%u de %u bytes)\n", n, esz);
    return 0;
  }
  printf("GPT, %u entradas\n", n);
  for (i = 0; i < n; i++) {
    const unsigned char* e;
    unsigned long long ini, fim;
    char nm[37];
    int k;
    if ((i * esz) % 512 == 0 && le(el + (i * esz) / 512, 1, set)) break;
    e = set + (i * esz) % 512;
    ini = r64(e + 32);
    fim = r64(e + 40);
    if (!ini || fim < ini) continue;
    for (k = 0; k < 36; k++) {
      unsigned c = r16(e + 56 + 2 * k);
      if (!c) break;
      nm[k] = c < 128 ? (char)c : '?';
    }
    nm[k] = 0;
    printf("[%u] %-14s setores %llu..%llu  %llu MB  \"%s\"\n", i + 1, tipo_gpt(e), ini, fim,
           (fim - ini + 1) / 2048u, nm);
    sistema(ini);
    achou++;
  }
  if (!achou) printf("nenhuma particao\n");
  return 0;
}

static int mbr(void) {
  unsigned char m[512];
  int i;
  if (le(0, 1, m) || m[510] != 0x55 || m[511] != 0xAA) return -1;
  printf("MBR\n");
  for (i = 0; i < 4; i++) {
    const unsigned char* e = m + 446 + i * 16;
    unsigned long long ini = r32(e + 8), cnt = r32(e + 12);
    if (!cnt) continue;
    printf("[%d] tipo %02X  setores %llu..%llu  %llu MB\n", i + 1, e[4], ini, ini + cnt - 1, cnt / 2048u);
    sistema(ini);
  }
  return 0;
}

/* Mostra um SSD: modelo, tamanho e a tabela. 0 ok. */
static int um_disco(int d) {
  unsigned long long secs = 0;
  disco = d;
  if (k_p_info) {
    disk_info in;
    memset(&in, 0, sizeof in);
    if (k_p_info(d, &in) != 0) {
      printf("== NVMe %d: nao ligou\n", d);
      return 1;
    }
    secs = in.sectors;
    printf("== NVMe %d: %s  (PCI %02X:%02X.%X)  %llu setores, %llu MB%s\n", d, in.name,
           in.pci >> 8, (in.pci >> 3) & 31u, in.pci & 7u, secs, secs / 2048u,
           d == 0 && in.part_secs ? "  [SODOSHD = D:]" : "");
  } else {
    secs = k_p_raw_sectors ? k_p_raw_sectors() : 0;
    if (!secs) {
      printf("GPTLS: nenhum SSD NVMe ligado pelo kernel\n");
      return 1;
    }
    printf("== NVMe 0: %llu setores, %llu MB (kernel antigo: so este SSD, ate 2 TiB)\n", secs,
           secs / 2048u);
  }
  if (gpt() == 0 || mbr() == 0) return 0;
  printf("sem GPT e sem MBR\n");
  return 1;
}

int main(int argc, char** argv) {
  int n = 1, d, r = 0;
  k_p_count = (int (*)(void))k_dl_sym(0, "k_nvme_disk_count", 0);
  k_p_read = (int (*)(int, unsigned, unsigned, unsigned, void*))k_dl_sym(0, "k_nvme_disk_read", 0);
  k_p_info = (int (*)(int, disk_info*))k_dl_sym(0, "k_nvme_disk_info", 0);
  k_p_raw_read = (int (*)(unsigned, unsigned, void*))k_dl_sym(0, "k_nvme_raw_read", 0);
  k_p_raw_sectors = (unsigned (*)(void))k_dl_sym(0, "k_nvme_raw_sectors", 0);
  if (!k_p_count || !k_p_read || !k_p_info) k_p_count = 0, k_p_read = 0, k_p_info = 0;
  if (!k_p_info && !k_p_raw_read) {
    printf("GPTLS: este kernel nao le o SSD cru (falta k_nvme_raw_read)\n");
    return 1;
  }
  if (k_p_count) n = k_p_count();
  if (argc > 1) {
    d = atoi(argv[1]);
    if (d < 0 || d >= n) {
      printf("GPTLS: SSD %d nao existe (ha %d)\n", d, n);
      return 1;
    }
    return um_disco(d);
  }
  for (d = 0; d < n; d++) {
    if (d) printf("\n");
    r |= um_disco(d);
  }
  return r;
}
