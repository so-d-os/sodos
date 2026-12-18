#include "drives.h"
void dstat_path(const char* p);   /* disks/cmd_dstat.c */
#include "shell.h"
#include "mm.h"
#include "disk.h"
#include "net.h"
#include "xhci.h"
#include "nvme.h"
#include "fsdrv.h"
#include "env.h"
#include "serial.h"
#include "kthread.h"

extern void fat_set_drive(uint32_t drive);
extern void fat_set_partition_offset(uint32_t offset);
extern int fat_mount(void);
extern int fat_is_mounted(void);
extern int fat_read_file(const char* filename, void* buffer, uint32_t max_size);
extern int fat_read_span(const char* filename, uint32_t offset, void* buffer, uint32_t len);
extern int fat_write_file(const char* filename, const void* data, uint32_t size);
extern int fat_list_files(char* output, int max_output);
extern int fat_list_dir(const char* path, char* output, int max_output);
extern int fat_is_dir(const char* path);
extern int fat_mkdir(const char* path);
extern int fat_rmdir(const char* path);
extern int fat_file_size(const char* filename);
extern int fat_dir_items(const char* path, struct dir_item* out, int max);
extern int fat_long_name(const char* path, char* out, int max);
extern int fat_entry(const char* path, char* name, int max, uint32_t* size, uint16_t* date,
                     uint16_t* time, uint8_t* dir);
extern int fat_delete(const char* path);
extern int fat_rename(const char* from, const char* to);
extern int fat_mkdir(const char* path);
extern void fat_now(uint16_t* date, uint16_t* time);
extern int fat_rmdir(const char* path);
extern int fat_get_space_info(uint32_t* total_bytes, uint32_t* free_bytes);
extern int fat_dir_items_long(const char* path, struct dir_item_long* out, int max);
/* fat_dir_items_long e fsdrv_entry tem de caber no dir_item_long (mesmo
 * layout: o kernel passa o buffer de um como o outro). */
typedef char dir_long_entry_layout[sizeof(struct dir_item_long) == sizeof(struct fsdrv_entry) ? 1 : -1];
extern int get_partition_info(uint32_t drive, uint8_t partition_num, uint32_t* lba_start,
                             uint32_t* sector_count, uint8_t* type);

#define DRV_NONE 0
#define DRV_RAM  1
#define DRV_FAT  2
/* Outro formato (FAT32) por um driver em DLL carregado so quando aparece
 * uma unidade dele (fs/fsdrv.h). So leitura. */
#define DRV_EXT  3
#define D_RAM_MAX 8
#define D_RAM_CAP 1024

static int drv_kind[26];
static uint32_t drv_ata[26];
static char cur_letter = 'C';
/* Pasta atual de cada unidade, sem a letra e sem barra no inicio. */
static char cur_dir[26][DRV_PATH];
/* cur_letter e cur_dir sao as da tela (vt.c troca a cada tela). Cada Command
 * e cada programa do WIN (visual.c) tem as suas, em uso pelo mundo enquanto
 * ele roda (drives_state_use); a thread de um programa (outra CPU) usa as do
 * programa dela (drives_set_thread_state). Numa variavel so, com guardas nas
 * pontas, para o TROCA (docs/TROCA.md). */
static struct {
  uint64_t guarda0[4];
  struct drives_state* cur;            /* em uso pelo mundo; 0 = cur_letter/cur_dir */
  struct drives_state* (*thr)(void);   /* thread de programa: as do programa dela */
  uint64_t guarda1[4];
} DS;

/* As de quem chama (0 = cur_letter/cur_dir). A thread nao usa as do mundo:
 * ele pode estar rodando outro programa nessa hora. */
static struct drives_state* ds(void) {
  if (DS.thr && kt_in_thread()) {
    struct drives_state* s = DS.thr();
    if (s) return s;
  }
  return DS.cur;
}

static char* ds_letter(struct drives_state* s) {
  return s ? &s->letter : &cur_letter;
}

static char (*ds_dir(struct drives_state* s))[DRV_PATH] {
  return s ? s->dir : cur_dir;
}
static uint32_t drv_lba[26];   /* inicio da particao FAT */
/* fat.c guarda um FAT por vez: a unidade dele agora (-1 = nenhuma valida). */
static int fat_cur = -1;
/* Letra do pendrive: U: no boot; PENDRIVE MOUNT G: (ou mount pendrive G:)
 * troca. SET PENDRIVE=0 desliga tudo: nem procura o pendrive. */
static char usb_letter = 'U';
#define USB_LETTER usb_letter
static int usb_hold;           /* 1 depois de PENDRIVE EJECT: nao monta sozinho */
static uint32_t usb_gen;       /* xhci_disk_gen() do pendrive montado */
static uint32_t usb_try_ms;    /* ultima procura sem achar (0 = nenhuma) */
static const struct fsdrv_ops* drv_ops[26];   /* DRV_EXT */
static void* drv_vol[26];
static uint32_t drv_gen[26];   /* env_gen() quando o driver foi escolhido */
/* "FAT32.DLL", "NTFS.DLL". Com valor inicial: fica no .data e nao muda o
 * layout do .bss (o TROCA a quente nao se confunde com as vizinhas). */
static const char* drv_dll[26] = { "FAT32.DLL" };

static struct mem_file d_ram[D_RAM_MAX];
static int d_ram_count;

static int letter_idx(char L) {
  if (L >= 'a' && L <= 'z') L = (char)(L - 32);
  if (L < 'A' || L > 'Z') return -1;
  return L - 'A';
}

static char norm_letter(char L) {
  if (L >= 'a' && L <= 'z') L = (char)(L - 32);
  return L;
}

/* Carrega em fat.c o FAT da unidade idx, se for outro que o carregado. */
static int fat_use(int idx) {
  if (fat_cur == idx) return 0;
  fat_cur = -1;
  fat_set_drive(drv_ata[idx]);
  fat_set_partition_offset(drv_lba[idx]);
  if (fat_mount() != 0) return -1;
  fat_cur = idx;
  return 0;
}

/* Unidade com pastas: FAT do kernel ou de um driver. */
static int is_tree(int idx) {
  return drv_kind[idx] == DRV_FAT || drv_kind[idx] == DRV_EXT;
}

/* Solta o volume do driver (pendrive trocado, remount). */
static void ext_drop(int idx) {
  if (drv_kind[idx] == DRV_EXT && drv_ops[idx] && drv_vol[idx]) drv_ops[idx]->umount(drv_vol[idx]);
  drv_ops[idx] = 0;
  drv_vol[idx] = 0;
  if (drv_kind[idx] == DRV_EXT) {
    drv_kind[idx] = DRV_NONE;
    /* particao de outro SSD (mount nvme): fecha a janela */
    if (DISK_IS_NVMEP(drv_ata[idx])) {
      disk_nvmep_unbind(drv_ata[idx]);
      drv_ata[idx] = 0;
    }
  }
}

/* Setor de boot em lba (o ATA nao le para a pilha). 0 ok. */
static int read_boot(uint32_t disk, uint32_t lba, uint8_t* out) {
  const struct fsdrv_host* h = fsdrv_host();
  uint8_t* b = (uint8_t*)h->alloc(512);
  int i, rc;
  if (!b) return -1;
  rc = h->read(disk, lba, 1, b);
  for (i = 0; i < 512; i++) out[i] = b[i];
  h->free(b);
  return rc;
}

/* FAT32 ou NTFS em lba: monta com o DLL do formato (fsdrv_dll_for).
 * 0 ok; -1 sem o DLL; -2 invalido. */
static int ext_mount(int idx, uint32_t disk, uint32_t lba, const uint8_t* boot) {
  const char* dll = fsdrv_dll_for(boot);
  const struct fsdrv_ops* ops;
  void* vol = 0;
  char L[3] = { (char)('A' + idx), ':', 0 };
  if (!dll) dll = "FAT32.DLL";
  ops = fsdrv_get(dll, (char)('A' + idx));
  if (!ops) {
    puts_k(L);
    puts_k(" formato nao suportado: falta \\SODOS\\DRV\\");
    puts_k(dll);
    puts_k(" em D: (ou outra unidade).\n");
    return -1;
  }
  if (ops->probe(boot)) vol = ops->mount(fsdrv_host(), disk, lba);
  if (!vol) {
    puts_k(L);
    puts_k(" ");
    puts_k(ops->name);
    puts_k(" invalido.\n");
    return -2;
  }
  if (fat_cur == idx) fat_cur = -1;
  drv_kind[idx] = DRV_EXT;
  drv_ata[idx] = disk;
  drv_lba[idx] = lba;
  drv_ops[idx] = ops;
  drv_vol[idx] = vol;
  drv_gen[idx] = env_gen();
  drv_dll[idx] = dll;
  return 0;
}

/* Depois de um SET (FAT32DLL pode ter mudado): se o driver escolhido agora e
 * outro, monta o volume com ele. O volume e o DLL antigos ficam na memoria
 * (alguns KB): outra tarefa pode estar parada no meio de uma leitura deles. */
static void ext_recheck(int idx) {
  const struct fsdrv_ops* ops;
  void* vol;
  char L[3] = { (char)('A' + idx), ':', 0 };
  drv_gen[idx] = env_gen();
  ops = fsdrv_get(drv_dll[idx] ? drv_dll[idx] : "FAT32.DLL", L[0]);
  if (!ops || ops == drv_ops[idx]) return;
  vol = ops->mount(fsdrv_host(), drv_ata[idx], drv_lba[idx]);
  if (!vol) {
    puts_k(L);
    puts_k(" o novo driver nao montou; fica o anterior.\n");
    return;
  }
  drv_ops[idx] = ops;
  drv_vol[idx] = vol;
  puts_k(L);
  puts_k(" ");
  puts_k(ops->name);
  puts_k(" agora pelo ");
  puts_k(fsdrv_path());
  puts_k("\n");
}

/* 1 se name e pasta (raiz "" tambem). */
static int tree_is_dir(int idx, const char* name) {
  if (drv_kind[idx] == DRV_EXT) return !name[0] || drv_ops[idx]->stat(drv_vol[idx], name, 0) == 1;
  return fat_is_dir(name);
}

static int tree_long_name(int idx, const char* name, char* out, int max) {
  if (drv_kind[idx] == DRV_EXT)
    return drv_ops[idx]->long_name ? drv_ops[idx]->long_name(drv_vol[idx], name, out, max) : -1;
  return fat_long_name(name, out, max);
}

static struct dir_item* dir_all(int idx, char L, const char* name, int* n);

/* Pasta como "NOME\n" e "PASTA\\\n" (o formato de fat_list_dir). */
static int ext_list(int idx, const char* name, char* out, int max) {
  int n, i, pos = 0;
  struct dir_item* it = dir_all(idx, (char)('A' + idx), name, &n);
  if (!it) return -1;
  for (i = 0; i < n; i++) {
    int k = 0;
    while (it[i].name[k] && pos < max - 3) out[pos++] = it[i].name[k++];
    if (it[i].dir && pos < max - 2) out[pos++] = '\\';
    if (pos < max - 1) out[pos++] = '\n';
  }
  if (max > 0) out[pos < max ? pos : max - 1] = 0;
  kfree(it);
  /* bytes escritos, como fat_list_dir: quem chama le out ate esse tamanho */
  return pos;
}

/* Pendrive em U:: a primeira particao FAT do MBR ou, sem particao nenhuma,
 * o disco inteiro (alguns pendrives vem assim). FAT12/16 fica com o fat.c;
 * FAT32 vai para o FAT32.DLL (so carregado se aparecer um). */
static int pendrive_on(void) {
  const char* v = env_get("PENDRIVE");
  return !(v && v[0] == '0' && v[1] == 0);
}

static int usb_mount(void) {
  int idx = letter_idx(USB_LETTER);
  char L[3] = { USB_LETTER, ':', 0 };
  uint32_t lba = 0;
  uint8_t type = 0;
  uint8_t s0[512];
  uint8_t bs[512];
  int p, rc, found = 0;
  if (xhci_disk_init() != 0) return -1;
  if (is_tree(idx) && usb_gen == xhci_disk_gen()) return 0;
  if (fat_cur == idx) fat_cur = -1;
  ext_drop(idx);
  drv_kind[idx] = DRV_NONE;
  ds_dir(ds())[idx][0] = '\0';
  if (disk_read_sector(DISK_USB, 0, s0) != 0) return -1;
  if ((s0[54] == 'F' && s0[55] == 'A' && s0[56] == 'T') ||
      (s0[82] == 'F' && s0[83] == 'A' && s0[84] == 'T') || fsdrv_is_fat32(s0) || fsdrv_is_ntfs(s0)) {
    found = 1;  /* boot sector FAT/NTFS no setor 0, sem MBR */
  }
  /* Tabela do MBR lida aqui mesmo (o read_mbr do fdisk escreve log na tela). */
  for (p = 0; p < 4 && !found && s0[510] == 0x55 && s0[511] == 0xAA; p++) {
    const uint8_t* e = s0 + 446 + p * 16;
    type = e[4];
    lba = e[8] | ((uint32_t)e[9] << 8) | ((uint32_t)e[10] << 16) | ((uint32_t)e[11] << 24);
    if (type == 0x01 || type == 0x04 || type == 0x06 || type == 0x0E ||
        type == 0x0B || type == 0x0C || type == 0x07)
      found = 1;
  }
  if (!found) {
    puts_k(L);
    puts_k(" o pendrive nao tem particao FAT.\n");
    return -2;
  }
  if (lba == 0) {
    for (p = 0; p < 512; p++) bs[p] = s0[p];
  } else if (disk_read_sector(DISK_USB, lba, bs) != 0) {
    return -1;
  }
  if (fsdrv_dll_for(bs)) {
    rc = ext_mount(idx, DISK_USB, lba, bs);
    if (rc != 0) return -2;
  } else {
    fat_cur = -1;
    fat_set_drive(DISK_USB);
    fat_set_partition_offset(lba);
    rc = fat_mount();
    if (rc == -2) rc = ext_mount(idx, DISK_USB, lba, bs) == 0 ? 0 : -3;
    else if (rc != 0) {
      puts_k(L);
      puts_k(" o pendrive nao tem FAT12/FAT16/FAT32.\n");
    }
    if (rc != 0) return -2;
    if (drv_kind[idx] != DRV_EXT) {
      drv_kind[idx] = DRV_FAT;
      fat_cur = idx;
    }
  }
  drv_ata[idx] = DISK_USB;
  drv_lba[idx] = lba;
  usb_gen = xhci_disk_gen();
  puts_k(L);
  puts_k(" pendrive montado (");
  puts_k(xhci_disk_name());
  if (drv_kind[idx] == DRV_EXT) {
    puts_k(", ");
    puts_k(drv_ops[idx]->name);
  }
  puts_k(").\n");
  return 0;
}

/* 1 se a unidade existe. U: liga o pendrive no primeiro uso e de novo
 * quando ele e trocado; sem pendrive, procura no maximo uma vez por segundo. */
static int drv_present(int idx) {
  if (idx < 0) return 0;
  if (idx == letter_idx(USB_LETTER) && drv_kind[idx] != DRV_NONE && drv_ata[idx] == DISK_USB &&
      !pendrive_on()) {
    ext_drop(idx);   /* SET PENDRIVE=0 com ele montado: solta */
    drv_kind[idx] = DRV_NONE;
    if (fat_cur == idx) fat_cur = -1;
  }
  if (idx == letter_idx(USB_LETTER) && pendrive_on() && !usb_hold &&
      (drv_kind[idx] == DRV_NONE || !xhci_disk_sectors() || usb_gen != xhci_disk_gen())) {
    if (drv_kind[idx] != DRV_NONE && !xhci_disk_sectors()) {
      ext_drop(idx);
      drv_kind[idx] = DRV_NONE;
      if (fat_cur == idx) fat_cur = -1;
    }
    if (!usb_try_ms || !net_has_clock() || net_ms() - usb_try_ms >= 1000u) {
      usb_try_ms = 0;
      if (usb_mount() != 0) usb_try_ms = net_ms() | 1u;
    }
  }
  return drv_kind[idx] != DRV_NONE;
}

/* 1 se a unidade pode ser lida agora (com o FAT dela carregado). */
static int drv_ready(int idx) {
  if (!drv_present(idx)) return 0;
  if (drv_kind[idx] == DRV_FAT && fat_use(idx) != 0) return 0;
  if (drv_kind[idx] == DRV_EXT && drv_gen[idx] != env_gen()) ext_recheck(idx);
  return 1;
}

int drives_use(char letter) {
  return drv_ready(letter_idx(letter)) ? 0 : -1;
}

static int drives_mount_usb_u(void) {
  if (!pendrive_on()) return -4;
  usb_try_ms = 0;
  usb_hold = 0;
  return usb_mount();
}

/* Solta o pendrive da letra atual (se for dele). */
static void usb_unmount(void) {
  int idx = letter_idx(USB_LETTER);
  struct drives_state* s = ds();
  if (drv_kind[idx] == DRV_NONE || drv_ata[idx] != DISK_USB) return;
  if (fat_cur == idx) fat_cur = -1;
  ext_drop(idx);
  drv_kind[idx] = DRV_NONE;
  ds_dir(s)[idx][0] = '\0';
  if (*ds_letter(s) == USB_LETTER) *ds_letter(s) = 'C';
}

int drives_usb_letter(void) { return pendrive_on() ? USB_LETTER : 0; }

int drives_usb_mounted(void) {
  int idx = letter_idx(USB_LETTER);
  return pendrive_on() && drv_kind[idx] != DRV_NONE && drv_ata[idx] == DISK_USB;
}

/* Monta o pendrive em L. 0 ok; -1 sem pendrive; -2 sem FAT; -4 PENDRIVE=0;
 * -5 letra ocupada por outra unidade; -6 letra invalida. */
static int drives_usb_mount_at_u(char L) {
  int idx = letter_idx(L);
  if (!pendrive_on()) return -4;
  if (idx < 0 || L == 'C' || L == 'c' || L == 'Z' || L == 'z') return -6;
  L = norm_letter(L);
  if (L != USB_LETTER && drv_kind[idx] != DRV_NONE) return -5;
  if (L != USB_LETTER) {
    usb_unmount();
    usb_letter = L;
  }
  usb_try_ms = 0;
  usb_hold = 0;
  usb_gen = 0;
  return usb_mount();
}

struct sbuf { char* p; int n, max; };

static void sb_s(struct sbuf* b, const char* s) {
  while (*s && b->n < b->max - 1) b->p[b->n++] = *s++;
  if (b->max > 0) b->p[b->n] = 0;
}

static void sb_u(struct sbuf* b, uint32_t v) {
  char t[12];
  uint32_to_string(v, t, sizeof(t));
  sb_s(b, t);
}

/* Tamanho em MB (ou KB abaixo de 1 MB) de n setores. */
static void sb_size(struct sbuf* b, uint32_t secs) {
  if (secs >= 2048u) { sb_u(b, secs / 2048u); sb_s(b, " MB"); }
  else { sb_u(b, secs / 2u); sb_s(b, " KB"); }
}

static const char* part_name(uint8_t t) {
  switch (t) {
    case 0x01: return "FAT12";
    case 0x04: case 0x06: case 0x0E: return "FAT16";
    case 0x0B: case 0x0C: return "FAT32";
    case 0x07: return "NTFS/exFAT";
    case 0x83: return "Linux";
    case 0xEE: return "GPT";
    case 0xEF: return "EFI";
    default: return "outro";
  }
}

/* Rotulo do setor de boot FAT (11 bytes) sem os espacos do fim. */
static void sb_label(struct sbuf* b, const uint8_t* bs) {
  char l[12];
  int i, off = fsdrv_is_fat32(bs) ? 71 : 43, n = 11;
  for (i = 0; i < 11; i++) l[i] = (char)bs[off + i];
  while (n > 0 && (l[n - 1] == ' ' || l[n - 1] == 0)) n--;
  l[n] = 0;
  for (i = 0; i < n; i++) if ((uint8_t)l[i] < 32 || (uint8_t)l[i] > 126) return;
  if (n && !(n == 7 && l[0] == 'N' && l[1] == 'O' && l[2] == ' ')) {
    sb_s(b, "  rotulo ");
    sb_s(b, l);
  }
}

/* PENDRIVE SCAN: liga o USB, procura o pendrive e descreve disco, particoes
 * e onde esta montado. Devolve a letra montada, 0 se nao montou, -4 desligado. */
static int drives_usb_scan_u(char* out, int max) {
  struct sbuf b = { out, 0, max };
  uint8_t s0[512], bs[512];
  uint32_t secs;
  int p, any = 0;
  if (!out || max < 2) return -1;
  out[0] = 0;
  if (!pendrive_on()) {
    sb_s(&b, "Pendrive desligado (SET PENDRIVE=0). Ligue com SET PENDRIVE=1.\n");
    return -4;
  }
  (void)xhci_disk_init();
  secs = xhci_disk_sectors();
  if (!secs) {
    sb_s(&b, "Nenhum pendrive (porta do PC ou hub USB 2).\n");
    return 0;
  }
  sb_s(&b, "Pendrive: ");
  sb_s(&b, xhci_disk_name());
  sb_s(&b, ", ");
  sb_size(&b, secs);
  sb_s(&b, "\n");
  if (disk_read_sector(DISK_USB, 0, s0) != 0) {
    sb_s(&b, "  erro ao ler o setor 0\n");
    return 0;
  }
  if ((s0[54] == 'F' && s0[55] == 'A' && s0[56] == 'T') ||
      (s0[82] == 'F' && s0[83] == 'A' && s0[84] == 'T') || fsdrv_is_fat32(s0)) {
    sb_s(&b, "  sem tabela de particoes: FAT no disco inteiro");
    sb_label(&b, s0);
    sb_s(&b, "\n");
    any = 1;
  } else if (s0[510] == 0x55 && s0[511] == 0xAA) {
    for (p = 0; p < 4; p++) {
      const uint8_t* e = s0 + 446 + p * 16;
      uint32_t lba = e[8] | ((uint32_t)e[9] << 8) | ((uint32_t)e[10] << 16) | ((uint32_t)e[11] << 24);
      uint32_t n = e[12] | ((uint32_t)e[13] << 8) | ((uint32_t)e[14] << 16) | ((uint32_t)e[15] << 24);
      if (!e[4] || !n) continue;
      any = 1;
      sb_s(&b, "  particao ");
      sb_u(&b, (uint32_t)p + 1u);
      sb_s(&b, ": ");
      sb_s(&b, part_name(e[4]));
      sb_s(&b, ", ");
      sb_size(&b, n);
      if (disk_read_sector(DISK_USB, lba, bs) == 0 && bs[510] == 0x55 && bs[511] == 0xAA)
        sb_label(&b, bs);
      sb_s(&b, "\n");
    }
  }
  if (!any) sb_s(&b, "  nenhuma particao reconhecida\n");
  usb_hold = 0;
  usb_try_ms = 0;
  if (usb_mount() == 0) {
    char L[4] = { USB_LETTER, ':', '\n', 0 };
    sb_s(&b, "Montado em ");
    sb_s(&b, L);
    return USB_LETTER;
  }
  sb_s(&b, "Nao montou (precisa de FAT12/16/32 na 1a particao FAT).\n");
  return 0;
}

/* PENDRIVE EJECT: solta e nao monta sozinho ate PENDRIVE MOUNT/SCAN. */
static int drives_usb_eject_u(void) {
  if (!drives_usb_mounted()) return -1;
  usb_unmount();
  usb_hold = 1;
  return 0;
}

void drives_init(void) {
  int i;
  for (i = 0; i < 26; i++) {
    drv_kind[i] = DRV_NONE;
    drv_ata[i] = 0;
    drv_lba[i] = 0;
  }
  fat_cur = -1;
  drv_kind['C' - 'A'] = DRV_RAM;
  cur_letter = 'C';
  d_ram_count = 0;
  for (i = 0; i < D_RAM_MAX; i++) {
    d_ram[i].name[0] = '\0';
    d_ram[i].size = 0;
    d_ram[i].capacity = D_RAM_CAP;
    d_ram[i].content = (char*)kmalloc(D_RAM_CAP);
    if (!d_ram[i].content) {
      d_ram[i].capacity = 0;
      continue;
    }
    d_ram[i].content[0] = '\0';
  }
}

char drives_current(void) {
  return *ds_letter(ds());
}

/* De (sl, sd) para (dl, dd), cada pasta so ate o NUL: a troca de tela
 * (vt.c) e cada Command ou programa novo chamam isto. */
static void ds_copy(char* dl, char (*dd)[DRV_PATH], const char* sl, char (*sd)[DRV_PATH]) {
  int i, k;
  if (dd == sd) return;
  *dl = *sl;
  for (i = 0; i < 26; i++)
    for (k = 0; k < DRV_PATH; k++)
      if ((dd[i][k] = sd[i][k]) == '\0') break;
}

void drives_state_save(struct drives_state* s) {
  struct drives_state* c = ds();
  if (s) ds_copy(&s->letter, s->dir, ds_letter(c), ds_dir(c));
}

void drives_state_load(const struct drives_state* s) {
  struct drives_state* c = ds();
  struct drives_state* from = (struct drives_state*)s;
  if (s) ds_copy(ds_letter(c), ds_dir(c), &from->letter, from->dir);
}

struct drives_state* drives_state_use(struct drives_state* s) {
  struct drives_state* old = DS.cur;
  if (!kt_in_thread()) DS.cur = s;   /* o estado em uso e o do mundo */
  return old;
}

struct drives_state* drives_state_cur(void) {
  return DS.cur;
}

void drives_set_thread_state(struct drives_state* (*fn)(void)) {
  DS.thr = fn;
}

int drives_set_current(char letter) {
  char L = norm_letter(letter);
  int i = letter_idx(L);
  if (!drv_present(i)) return -1;
  *ds_letter(ds()) = L;
  return 0;
}

int drives_is_mounted(char letter) {
  return drv_present(letter_idx(letter));
}

const char* drives_kind_name(char letter) {
  int i = letter_idx(letter);
  if (i < 0 || drv_kind[i] == DRV_NONE) return "nao montado";
  if (drv_kind[i] == DRV_FAT) return "FAT";
  if (drv_kind[i] == DRV_EXT) return drv_ops[i]->name;
  return "RAM";
}

/* 1 se a letra e o ramdisk (Z:): FAT como os outros, mas some no reset. */
int drives_is_ramdisk(char letter) {
  int i = letter_idx(letter);
  return i >= 0 && drv_kind[i] != DRV_NONE && drv_ata[i] == DISK_RAM;
}

int drives_mount_ram(char letter) {
  int i = letter_idx(letter);
  if (i < 0) return -1;
  if (letter == 'C' || letter == 'c') return 0;
  ext_drop(i);
  drv_kind[i] = DRV_RAM;
  drv_ata[i] = 0;
  return 0;
}

int drives_mount_fat(uint32_t ata_drive, char letter, uint32_t partition_num) {
  uint32_t lba_start = 0, sector_count = 0;
  uint8_t type = 0;
  int i = letter_idx(letter);
  int result;
  if (i < 0) return -1;
  fat_cur = -1;
  fat_set_drive(ata_drive);
  result = get_partition_info(ata_drive, (uint8_t)partition_num, &lba_start, &sector_count, &type);
  if (result != 0) {
    puts_k("Particao nao encontrada. Usando disco inteiro.\n");
    lba_start = 0;
  }
  fat_set_partition_offset(lba_start);
  ext_drop(i);
  {
    uint8_t bs[512];
    if (read_boot(ata_drive, lba_start, bs) == 0 && fsdrv_dll_for(bs))
      return ext_mount(i, ata_drive, lba_start, bs) == 0 ? 0 : -2;
  }
  result = fat_mount();
  if (result != 0) return result;
  drv_kind[i] = DRV_FAT;
  drv_ata[i] = ata_drive;
  drv_lba[i] = lba_start;
  fat_cur = i;
  return 0;
}

/* Disco 1 (disk.img) com particao FAT16 vira D: no boot. Sem particao, nada muda. */
void drives_automount(void) {
  uint32_t lba = 0, count = 0;
  uint8_t type = 0;
  int idx = letter_idx('D');
  if (drv_kind[idx] != DRV_NONE) return;
  if (get_partition_info(1, 0, &lba, &count, &type) != 0) return;
  if (type == 0x0B || type == 0x0C) {
    uint8_t bs[512];
    if (read_boot(1, lba, bs) == 0 && fsdrv_is_fat32(bs) && ext_mount(idx, 1, lba, bs) == 0)
      puts_k("D: FAT32 montado (disco 1).\n");
    return;
  }
  if (type != 0x04 && type != 0x06 && type != 0x0E) return;
  fat_cur = -1;
  fat_set_drive(1);
  fat_set_partition_offset(lba);
  if (fat_mount() != 0) return;
  drv_kind[idx] = DRV_FAT;
  drv_ata[idx] = 1;
  drv_lba[idx] = lba;
  fat_cur = idx;
  puts_k("D: FAT16 montado (disco 1).\n");
}

/* Particao SODOSHD do SSD NVMe (PC real). Vai para D: quando nao ha disco
 * ATA 1 (no QEMU o D: e o disk.img); senao para N:. Fica depois do SODOS.PAK,
 * que traz o FAT32.DLL em Z:\\SODOS\\DRV. */
int drives_mount_nvme(void) {
  uint8_t bs[512];
  int idx = letter_idx('D');
  char L[3] = { 'D', ':', 0 };
  if (drv_kind[idx] != DRV_NONE) idx = letter_idx('N');
  L[0] = (char)('A' + idx);
  if (drv_kind[idx] != DRV_NONE) return -1;
  if (nvme_init() != 0) return -1;
  if (read_boot(DISK_NVME, 0, bs) != 0) return -1;
  if (fsdrv_is_fat32(bs)) {
    if (ext_mount(idx, DISK_NVME, 0, bs) != 0) return -2;
  } else {
    fat_cur = -1;
    fat_set_drive(DISK_NVME);
    fat_set_partition_offset(0);
    if (fat_mount() != 0) return -2;
    drv_kind[idx] = DRV_FAT;
    fat_cur = idx;
  }
  drv_ata[idx] = DISK_NVME;
  drv_lba[idx] = 0;
  ds_dir(ds())[idx][0] = '\0';
  puts_k(L);
  puts_k(" NVMe montado (");
  puts_k(nvme_name());
  puts_k(drv_kind[idx] == DRV_EXT ? ", FAT32).\n" : ", FAT16).\n");
  return 0;
}

/* Particao de outro SSD NVMe (o NTFS do Windows, uma FAT32...), so leitura:
 * uma janela nvme_part_open (ro, dono o kernel) vira o disco DISK_NVMEP+n,
 * setor 0 = inicio da particao, e o DLL do formato monta. A janela fecha
 * quando a letra e remontada (ext_drop). */
int drives_mount_nvme_part(int disk, int part, char letter) {
  uint8_t bs[512];
  nvme_part_info_t pi;
  int idx = letter_idx(letter), h, rc;
  uint32_t drive;
  char L[3] = { 0, ':', 0 };
  if (idx < 0) return -1;
  L[0] = (char)('A' + idx);
  if (L[0] == 'C' || L[0] == 'Z' || (pendrive_on() && L[0] == USB_LETTER)) return -1;
  /* a mesma letra de outro mount nvme: troca; qualquer outra unidade: recusa */
  if (drv_kind[idx] == DRV_EXT && DISK_IS_NVMEP(drv_ata[idx])) ext_drop(idx);
  if (drv_kind[idx] != DRV_NONE) return -1;
  h = nvme_part_open(disk, part, 0, 0, &pi);
  if (h < 0) {
    puts_k("nvme: janela recusada (");
    puts_k(h == -1 ? "disco invalido ou a propria SODOSHD" : h == -2 ? "particao nao existe" :
           h == -4 ? "sem janela livre" : "particao em uso com gravacao");
    puts_k(").\n");
    return -2;
  }
  drive = disk_nvmep_bind(h);
  if (!drive) {
    nvme_part_close(h, 0);
    puts_k("nvme: muitas particoes montadas.\n");
    return -2;
  }
  if (read_boot(drive, 0, bs) != 0 || !fsdrv_dll_for(bs)) {
    disk_nvmep_unbind(drive);
    puts_k(L);
    puts_k(" a particao nao e NTFS nem FAT32.\n");
    return -3;
  }
  if (fat_cur == idx) fat_cur = -1;
  rc = ext_mount(idx, drive, 0, bs);
  if (rc != 0) {
    disk_nvmep_unbind(drive);
    return -4;
  }
  ds_dir(ds())[idx][0] = '\0';
  puts_k(L);
  puts_k(" ");
  puts_k(drv_ops[idx]->name);
  puts_k(" montado, somente leitura (NVMe ");
  {
    char n[12];
    int k = 0, x = disk;
    char t[12];
    int m = 0;
    do {
      t[m++] = (char)('0' + x % 10);
      x /= 10;
    } while (x && m < 11);
    while (m) n[k++] = t[--m];
    n[k++] = ' ';
    n[k++] = 'p';
    x = part;
    do {
      t[m++] = (char)('0' + x % 10);
      x /= 10;
    } while (x && m < 11);
    while (m && k < 11) n[k++] = t[--m];
    n[k] = 0;
    puts_k(n);
  }
  puts_k(", ");
  puts_k(fsdrv_path());
  puts_k(").\n");
  return 0;
}

/* Z:: FAT16 num ramdisk de ate 1 GB, formatado a cada boot. Cache e perfil
 * do Firefox vao para la (HOME=/Z/USER/DEFAULT, TMPDIR=/Z/TEMP). Nada vai
 * para o disco nem para o pendrive; tudo some ao desligar. */
#define RAM_LETTER 'Z'
extern int format_fat16(uint32_t drive, uint32_t lba_start, uint32_t total_sectors,
                        const char* volume_label);
int drives_mount_ramdisk(void) {
  int idx = letter_idx(RAM_LETTER);
  uint32_t secs;
  char n[12];
  if (drv_kind[idx] != DRV_NONE) return 0;
  secs = ramdisk_init(1023ull << 20);
  if (!secs) {
    puts_k("Z: sem RAM livre para o ramdisk.\n");
    return -1;
  }
  if (format_fat16(DISK_RAM, 0, secs, "RAMDISK    ") != 0) return -1;
  fat_cur = -1;
  fat_set_drive(DISK_RAM);
  fat_set_partition_offset(0);
  if (fat_mount() != 0) return -1;
  drv_kind[idx] = DRV_FAT;
  drv_ata[idx] = DISK_RAM;
  drv_lba[idx] = 0;
  fat_cur = idx;
  fat_mkdir("TEMP");
  fat_mkdir("USER");
  fat_mkdir("USER\\DEFAULT");
  puts_k("Z: ramdisk FAT16 de ");
  uint32_to_string(secs / 2048u, n, sizeof(n));
  puts_k(n);
  puts_k(" MB.\n");
  return 0;
}

void drives_print_status(void) {
  int i;
  puts_k("Unidades:\n");
  for (i = 0; i < 26; i++) {
    if (drv_kind[i] == DRV_NONE) continue;
    putc((char)('A' + i));
    puts_k(":  ");
    puts_k(drives_kind_name((char)('A' + i)));
    if (drv_kind[i] == DRV_FAT && drv_ata[i] == DISK_RAM) {
      char n[12];
      puts_k("  RAM ");
      uint32_to_string(ramdisk_sectors() / 2048u, n, sizeof(n));
      puts_k(n);
      puts_k(" MB");
    } else if (is_tree(i) && drv_ata[i] == DISK_NVME) {
      puts_k("  NVMe ");
      puts_k(nvme_name());
    } else if (is_tree(i) && drv_ata[i] == DISK_USB) {
      puts_k("  USB ");
      puts_k(xhci_disk_name());
    } else if (is_tree(i)) {
      puts_k("  ATA ");
      {
        char n[12];
        uint32_to_string(drv_ata[i], n, sizeof(n));
        puts_k(n);
      }
    }
    puts_k("\n");
  }
}

/* Junta . e .. no proprio s. Nomes de qualquer tamanho, ate 32 niveis. */
static void path_norm(char* s, int max) {
  int start[32];
  int n = 0;
  int pos = 0;
  int i = 0;
  if (!s || max < 2) return;
  for (;;) {
    int b, m, k;
    while (s[pos] == '\\' || s[pos] == '/') pos++;
    if (!s[pos]) break;
    b = pos;
    while (s[pos] && s[pos] != '\\' && s[pos] != '/') pos++;
    m = pos - b;
    if (m == 1 && s[b] == '.') continue;
    if (m == 2 && s[b] == '.' && s[b + 1] == '.') {
      if (n > 0) i = start[--n];
      if (i > 0) i--;   /* a barra antes do nome tirado */
      continue;
    }
    if (n >= 32) break;
    if (i > 0) s[i++] = '\\';
    start[n++] = i;
    /* i <= b: escreve no mesmo lugar ou antes do que ainda vai ler */
    for (k = 0; k < m; k++) s[i++] = s[b + k];
  }
  s[i] = 0;
}

void path_parse(const char* path, char* letter_out, char* name_out, int name_max) {
  const char* p = path ? path : "";
  struct drives_state* cs = ds();
  char (*cd)[DRV_PATH] = ds_dir(cs);
  char L = *ds_letter(cs);
  int absolute = 0;
  int i = 0;
  int li;
  if (name_max < 1) {
    *letter_out = L;
    return;
  }
  name_out[0] = 0;
  if (p[0] && p[1] == ':') {
    L = norm_letter(p[0]);
    p += 2;
  }
  if (*p == '\\' || *p == '/') {
    absolute = 1;
    while (*p == '\\' || *p == '/') p++;
  }
  *letter_out = L;
  li = letter_idx(L);
  if (!absolute && li >= 0 && cd[li][0]) {
    const char* b = cd[li];
    while (*b && i < name_max - 1) name_out[i++] = *b++;
  }
  if (*p && i > 0 && name_out[i - 1] != '\\' && i < name_max - 1) name_out[i++] = '\\';
  while (*p && i < name_max - 1) {
    if (*p == '\\' || *p == '/') {
      if (i > 0 && name_out[i - 1] != '\\') name_out[i++] = '\\';
      p++;
      continue;
    }
    name_out[i++] = *p++;
  }
  while (i > 0 && name_out[i - 1] == '\\') i--;
  name_out[i] = 0;
  path_norm(name_out, name_max);
}

char path_letter(const char* path) {
  char L;
  char name[DRV_PATH];
  path_parse(path, &L, name, sizeof(name));
  return L;
}

static struct mem_file* d_find(const char* name) {
  int i;
  for (i = 0; i < d_ram_count; i++) {
    if (name_eq(d_ram[i].name, name)) return &d_ram[i];
  }
  return 0;
}

static struct mem_file* d_create(const char* name) {
  struct mem_file* f;
  int i = 0;
  if (d_ram_count >= D_RAM_MAX) return 0;
  f = &d_ram[d_ram_count];
  if (!f->content) return 0;
  d_ram_count++;
  while (name[i] && i < 31) {
    f->name[i] = name[i];
    i++;
  }
  f->name[i] = '\0';
  f->size = 0;
  f->content[0] = '\0';
  return f;
}

static int d_write(const char* name, const char* data, int size) {
  struct mem_file* f = d_find(name);
  int n = size;
  if (!f) {
    f = d_create(name);
    if (!f) return -1;
  }
  if (n < 0) n = 0;
  if (n > 32768) return -1;
  if (n > f->capacity - 1) {
    char* buf = (char*)kmalloc((uint32_t)n + 1u);
    if (!buf) return -1;
    kfree(f->content);
    f->content = buf;
    f->capacity = n + 1;
  }
  for (int i = 0; i < n; i++) f->content[i] = data[i];
  f->content[n] = '\0';
  f->size = n;
  return 0;
}

static int file_read_at_u(const char* path, uint32_t offset, char* buf, int len) {
  char L;
  char name[DRV_PATH];
  int idx;
  if (!path || !buf || len < 1) return -1;
  path_parse(path, &L, name, sizeof(name));
  if (name[0] == '\0') return -1;
  idx = letter_idx(L);
  if (!drv_ready(idx)) return -2;
  if (drv_kind[idx] == DRV_FAT) return fat_read_span(name, offset, buf, (uint32_t)len);
  if (drv_kind[idx] == DRV_EXT) return drv_ops[idx]->read(drv_vol[idx], name, offset, buf, (uint32_t)len);
  if (L == 'D') {
    struct mem_file* f = d_find(name);
    int n;
    int i;
    if (!f) return -1;
    if (offset >= (uint32_t)f->size) return 0;
    n = f->size - (int)offset;
    if (n > len) n = len;
    for (i = 0; i < n; i++) buf[i] = f->content[offset + (uint32_t)i];
    return n;
  }
  {
    /* C: arquivos na RAM e embutidos no kernel */
    struct mem_file* f = find_mem_file(name);
    const struct file_entry* fe = f ? 0 : find_file(name);
    const char* data;
    int size;
    int n;
    int i;
    if (f) {
      data = f->content;
      size = f->size;
    } else if (fe) {
      data = fe->content;
      size = (int)fe->size;
    } else {
      return -1;
    }
    if (offset >= (uint32_t)size) return 0;
    n = size - (int)offset;
    if (n > len) n = len;
    for (i = 0; i < n; i++) buf[i] = data[offset + (uint32_t)i];
    return n;
  }
}

static int file_load_u(const char* path, char* buf, int max_size) {
  char L;
  char name[DRV_PATH];
  int idx;
  int n;
  if (!path || !buf || max_size < 2) return -1;
  path_parse(path, &L, name, sizeof(name));
  if (name[0] == '\0') return -1;
  idx = letter_idx(L);
  if (!drv_ready(idx)) return -2;
  buf[0] = '\0';
  if (drv_kind[idx] == DRV_EXT) {
    n = drv_ops[idx]->read(drv_vol[idx], name, 0, buf, (uint32_t)(max_size - 1));
    if (n < 0) return -1;
    buf[n] = '\0';
    return n;
  }
  if (drv_kind[idx] == DRV_FAT) {
    n = fat_read_file(name, buf, (uint32_t)(max_size - 1));
    if (n < 0) return -1;
    if (n >= max_size) n = max_size - 1;
    buf[n] = '\0';
    return n;
  }
  if (L == 'D') {
    struct mem_file* f = d_find(name);
    if (!f) return -1;
    n = f->size;
    if (n > max_size - 1) n = max_size - 1;
    for (int i = 0; i < n; i++) buf[i] = f->content[i];
    buf[n] = '\0';
    return n;
  }
  {
    struct mem_file* f = find_mem_file(name);
    if (f) {
      n = f->size;
      if (n > max_size - 1) n = max_size - 1;
      for (int i = 0; i < n; i++) buf[i] = f->content[i];
      buf[n] = '\0';
      return n;
    }
  }
  {
    const struct file_entry* fe = find_file(name);
    uint32_t i;
    if (!fe) return -1;
    n = (int)fe->size;
    if (n > max_size - 1) n = max_size - 1;
    for (i = 0; i < (uint32_t)n; i++) buf[i] = fe->content[i];
    buf[n] = '\0';
    return n;
  }
}

static int file_size_u(const char* path) {
  char L;
  char name[DRV_PATH];
  int idx;
  if (!path) return -1;
  path_parse(path, &L, name, sizeof(name));
  if (name[0] == '\0') return -1;
  idx = letter_idx(L);
  if (!drv_ready(idx)) return -2;
  if (drv_kind[idx] == DRV_FAT) return fat_file_size(name);
  if (drv_kind[idx] == DRV_EXT) {
    uint32_t sz = 0;
    if (drv_ops[idx]->stat(drv_vol[idx], name, &sz) != 0) return -1;
    return sz > 0x7FFFFFFFu ? 0x7FFFFFFF : (int)sz;
  }
  if (L == 'D') {
    struct mem_file* f = d_find(name);
    return f ? f->size : -1;
  }
  {
    struct mem_file* f = find_mem_file(name);
    const struct file_entry* fe;
    if (f) return f->size;
    fe = find_file(name);
    return fe ? (int)fe->size : -1;
  }
}

static int file_save_u(const char* path, const char* data, int size) {
  char L;
  char name[DRV_PATH];
  int idx;
  if (!path || !data) return -1;
  if (size < 0) size = 0;
  path_parse(path, &L, name, sizeof(name));
  if (name[0] == '\0') return -1;
  idx = letter_idx(L);
  if (!drv_ready(idx)) return -2;
  if (drv_kind[idx] == DRV_FAT)
    return fat_write_file(name, data, (uint32_t)size);
  if (drv_kind[idx] == DRV_EXT) {
    /* FAT32.DLL com escrita (abi 3); o antigo e so leitura */
    const struct fsdrv_ops* o = drv_ops[idx];
    uint16_t fd = 0, ft = 0;
    if (o->abi < FSDRV_ABI_WRITE || !o->write) return -1;
    fat_now(&fd, &ft);
    return o->write(drv_vol[idx], name, data, (uint32_t)size, fd, ft) == 0 ? 0 : -1;
  }
  if (L == 'D')
    return d_write(name, data, size);
  return write_mem_bytes(name, data, size);
}

/* Trecho no lugar (FAT32.DLL ext WRAT ou LONG): -9 = esta unidade nao sabe,
 * quem chama grava o arquivo inteiro com file_save. */
static int file_write_at_u(const char* path, uint32_t off, const char* data, int len, uint32_t nsize) {
  char L;
  char name[DRV_PATH];
  int idx;
  const struct fsdrv_ops* o;
  uint16_t fd = 0, ft = 0;
  if (!path || len < 0 || (len && !data)) return -1;
  path_parse(path, &L, name, sizeof(name));
  if (name[0] == '\0') return -1;
  idx = letter_idx(L);
  if (!drv_ready(idx)) return -2;
  if (drv_kind[idx] != DRV_EXT) return -9;
  o = drv_ops[idx];
  if (o->abi < FSDRV_ABI_ENTRY || (o->ext != FSDRV_EXT_WRITEAT && o->ext != FSDRV_EXT_ITEMSLONG) || !o->write_at) return -9;
  fat_now(&fd, &ft);
  return o->write_at(drv_vol[idx], name, off, data, (uint32_t)len, nsize, fd, ft);
}

static int push_name(char out[][32], int n, int max, const char* name) {
  int i;
  int k = 0;
  if (!name || !name[0] || n >= max) return n;
  for (i = 0; i < n; i++) {
    if (name_eq(out[i], name)) return n;
  }
  while (name[k] && k < 31) {
    out[n][k] = name[k];
    k++;
  }
  out[n][k] = '\0';
  return n + 1;
}

static void copy_str(char* dst, int max, const char* src) {
  int i = 0;
  if (!dst || max < 1) return;
  if (!src) src = "";
  while (src[i] && i < max - 1) {
    dst[i] = src[i];
    i++;
  }
  dst[i] = 0;
}

void drives_pwd(char* out, int max) {
  struct drives_state* cs = ds();
  char L = *ds_letter(cs);
  int i = 0;
  int li = letter_idx(L);
  const char* d = (li >= 0) ? ds_dir(cs)[li] : "";
  if (!out || max < 4) return;
  out[i++] = L;
  out[i++] = ':';
  out[i++] = '\\';
  while (*d && i < max - 1) out[i++] = *d++;
  out[i] = 0;
}

void drives_prompt(char* out, int max) {
  int n = 0;
  drives_pwd(out, max > 3 ? max - 2 : max);
  while (out[n]) n++;
  if (n < max - 1) out[n++] = '>';
  if (n < max - 1) out[n++] = ' ';
  out[n] = 0;
}

static int drives_chdir_u(const char* spec) {
  char L;
  char name[DRV_PATH];
  int idx;
  if (!spec || !spec[0]) {
    char pwd[DRV_PATH + 4];
    drives_pwd(pwd, (int)sizeof(pwd));
    puts_k(pwd);
    puts_k("\n");
    return 0;
  }
  path_parse(spec, &L, name, (int)sizeof(name));
  idx = letter_idx(L);
  if (!drv_ready(idx)) {
    puts_k("unidade nao montada\n");
    return -1;
  }
  if (name[0]) {
    if (!is_tree(idx)) {
      puts_k("esta unidade nao tem pastas\n");
      return -1;
    }
    if (!tree_is_dir(idx, name)) {
      puts_k("pasta nao encontrada\n");
      return -1;
    }
  }
  {
    struct drives_state* cs = ds();
    *ds_letter(cs) = L;
    copy_str(ds_dir(cs)[idx], DRV_PATH, name);
  }
  return 0;
}

static int file_list_u(const char* path, char* out, int max) {
  char L;
  char name[DRV_PATH];
  int idx;
  int pos = 0;
  if (!out || max < 2) return -1;
  out[0] = 0;
  path_parse(path ? path : "", &L, name, (int)sizeof(name));
  idx = letter_idx(L);
  if (!drv_ready(idx)) return -1;
  if (drv_kind[idx] == DRV_FAT) return fat_list_dir(name, out, max);
  if (drv_kind[idx] == DRV_EXT) return ext_list(idx, name, out, max);
  /* RAM / embutidos: so a raiz da unidade. */
  if (name[0]) return -1;
  {
    char names[64][32];
    int n = drives_names(L, names, 64);
    int i;
    for (i = 0; i < n && pos < max - 2; i++) {
      int k = 0;
      while (names[i][k] && pos < max - 2) out[pos++] = names[i][k++];
      if (pos < max - 1) out[pos++] = '\n';
    }
  }
  out[pos] = 0;
  return pos;
}

static void print_where(char L, const char* name) {
  putc(L);
  puts_k(":\\");
  if (name && name[0]) puts_k(name);
  puts_k("\n");
}

#define DIR_ITEMS_INI 1024    /* dir_all: a primeira tentativa... */
#define DIR_ITEMS_TOP 65536   /* ...e o teto (a pasta FAT nao passa disso) */
#define DIR_DEPTH_MAX 8
#define DIR_WIDE_COL  15
#define DIR_WIDE_N    5

static char up_char(char c) {
  return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static int has_tilde(const char* s) {
  for (; s && *s; s++)
    if (*s == '~') return 1;
  return 0;
}

static int has_wild(const char* s) {
  for (; s && *s; s++)
    if (*s == '*' || *s == '?') return 1;
  return 0;
}

/* Glob de um pedaco (nome ou extensao). ? no fim tambem casa com nada,
 * como no DOS: ???.txt pega AB.TXT. */
static int glob_part(const char* p, int pn, const char* s, int sn) {
  if (pn == 0) return sn == 0;
  if (*p == '*') {
    int k;
    for (k = 0; k <= sn; k++)
      if (glob_part(p + 1, pn - 1, s + k, sn - k)) return 1;
    return 0;
  }
  if (sn == 0) return *p == '?' && glob_part(p + 1, pn - 1, s, 0);
  if (*p != '?' && up_char(*p) != up_char(*s)) return 0;
  return glob_part(p + 1, pn - 1, s + 1, sn - 1);
}

static int last_dot(const char* s) {
  int i, d = -1;
  for (i = 0; s[i]; i++)
    if (s[i] == '.') d = i;
  return d;
}

static int str_len(const char* s) {
  int n = 0;
  while (s[n]) n++;
  return n;
}

/* Com ponto no padrao casa nome e extensao em separado (*.* pega LEIAME). */
static int dir_match(const char* pat, const char* name) {
  int pd, nd, pl, nl;
  if (!pat || !pat[0]) return 1;
  pl = str_len(pat);
  nl = str_len(name);
  pd = last_dot(pat);
  if (pd < 0) return glob_part(pat, pl, name, nl);
  nd = last_dot(name);
  if (nd < 0) nd = nl;
  if (!glob_part(pat, pd, name, nd)) return 0;
  if (nd == nl) return glob_part(pat + pd + 1, pl - pd - 1, "", 0);
  return glob_part(pat + pd + 1, pl - pd - 1, name + nd + 1, nl - nd - 1);
}

/* Numero com ponto de milhar, alinhado a direita em width. */
static void put_num(uint32_t v, int width) {
  char t[16];
  int n = 0, d = 0;
  do {
    if (d && d % 3 == 0) t[n++] = '.';
    t[n++] = (char)('0' + v % 10u);
    v /= 10u;
    d++;
  } while (v);
  while (width-- > n) putc(' ');
  while (n) putc(t[--n]);
}

static void put_2(unsigned v) {
  putc((char)('0' + (v / 10u) % 10u));
  putc((char)('0' + v % 10u));
}

static void put_pad(const char* s, int width) {
  int n = 0;
  while (s[n] && n < width) putc(s[n++]);
  while (n++ < width) putc(' ');
}

/* Le a pasta name da unidade idx (com o FAT carregado). -1 se nao e pasta. */
static int dir_collect(int idx, char L, const char* name, struct dir_item* it, int max) {
  char names[16][32];
  char path[40];
  int n, i;
  if (drv_kind[idx] == DRV_FAT) return fat_dir_items(name, it, max);
  if (drv_kind[idx] == DRV_EXT)
    return drv_ops[idx]->items(drv_vol[idx], name, (struct fsdrv_item*)it, max);
  if (name[0]) return -1;
  n = drives_names(L, names, max < 16 ? max : 16);
  for (i = 0; i < n; i++) {
    int sz;
    path[0] = L;
    path[1] = ':';
    copy_str(path + 2, (int)sizeof(path) - 2, names[i]);
    sz = file_size(path);
    copy_str(it[i].name, (int)sizeof(it[i].name), names[i]);
    it[i].size = sz > 0 ? (uint32_t)sz : 0u;
    it[i].date = 0;
    it[i].time = 0;
    it[i].dir = 0;
  }
  return n;
}

/* A pasta inteira, num kmalloc que quem chama solta com kfree. A lista cresce
 * ate caber: antes o DIR parava em 1024 itens (o resto em 256), calado, e os
 * arquivos novos de uma pasta cheia sumiam (/d//TEMP com 1520, 09/12/2026).
 * 0 = erro, com *n = -1 (nao e pasta) ou -2 (sem memoria). */
static struct dir_item* dir_all(int idx, char L, const char* name, int* n) {
  int max = DIR_ITEMS_INI;
  for (;;) {
    struct dir_item* it = (struct dir_item*)kmalloc((uint32_t)max * (uint32_t)sizeof(struct dir_item));
    if (!it) {
      *n = -2;
      return 0;
    }
    *n = dir_collect(idx, L, name, it, max);
    if (*n >= 0 && (*n < max || max >= DIR_ITEMS_TOP)) return it;
    kfree(it);
    if (*n < 0) {
      *n = -1;
      return 0;
    }
    max *= 4;
  }
}

/* Nome para mostrar: na FAT o apelido 8.3 (NOME~1.EXT) vira o nome longo
 * inteiro (lname guarda). */
static const char* dir_show_name(const struct dir_item* e, int idx, const char* folder,
                                 char* lname, int max) {
  char full[DRV_PATH];
  if (is_tree(idx) && has_tilde(e->name)) {
    int k = 0;
    if (folder[0]) {
      copy_str(full, (int)sizeof(full) - 33, folder);
      k = str_len(full);
      full[k++] = '\\';
    }
    copy_str(full + k, (int)sizeof(full) - k, e->name);
    if (tree_long_name(idx, full, lname, max) == 0) return lname;
  }
  return e->name;
}

/* /b: so o nome; com /s o caminho inteiro (D:\PASTA\NOME). */
static void dir_bare(const struct dir_item* e, int idx, char L, const char* folder, int full) {
  char lname[FAT_NAME_MAX];
  if (full) {
    putc(L);
    puts_k(":\\");
    if (folder[0]) {
      puts_k(folder);
      putc('\\');
    }
  }
  puts_k(dir_show_name(e, idx, folder, lname, (int)sizeof(lname)));
  putc('\n');
}

static int cmp_ci(const char* a, const char* b) {
  while (*a && up_char(*a) == up_char(*b)) {
    a++;
    b++;
  }
  return (int)(unsigned char)up_char(*a) - (int)(unsigned char)up_char(*b);
}

static const char* ext_of(const char* s) {
  int d = last_dot(s);
  return d < 0 ? "" : s + d + 1;
}

/* /o: as chaves na ordem dada; empate final pelo nome. Nome com mais de 31
 * letras ordena pelo apelido 8.3 (o que vem do disco). */
static int dir_cmp(const struct dir_item* a, const struct dir_item* b, const char* order) {
  for (; *order; order++) {
    int rev = 0, r = 0;
    char k;
    if (*order == '-') {
      rev = 1;
      if (!*++order) break;
    }
    k = up_char(*order);
    if (k == 'N') r = cmp_ci(a->name, b->name);
    else if (k == 'E') r = cmp_ci(ext_of(a->name), ext_of(b->name));
    else if (k == 'S') r = a->size < b->size ? -1 : a->size > b->size;
    else if (k == 'D') {
      uint32_t x = ((uint32_t)a->date << 16) | a->time;
      uint32_t y = ((uint32_t)b->date << 16) | b->time;
      r = x < y ? -1 : x > y;
    } else if (k == 'G') r = (int)b->dir - (int)a->dir;
    if (r) return rev ? -r : r;
  }
  return cmp_ci(a->name, b->name);
}

/* Ordena os indices a[0..n) (merge de baixo para cima, estavel; tmp com n). */
static void dir_sort(const struct dir_item* it, int* a, int* tmp, int n, const char* order) {
  int* src = a;
  int* dst = tmp;
  int w, lo;
  for (w = 1; w < n; w *= 2) {
    for (lo = 0; lo < n; lo += 2 * w) {
      int mid = lo + w < n ? lo + w : n;
      int hi = lo + 2 * w < n ? lo + 2 * w : n;
      int i = lo, j = mid, k = lo;
      while (i < mid && j < hi)
        dst[k++] = dir_cmp(&it[src[j]], &it[src[i]], order) < 0 ? src[j++] : src[i++];
      while (i < mid) dst[k++] = src[i++];
      while (j < hi) dst[k++] = src[j++];
    }
    {
      int* t = src;
      src = dst;
      dst = t;
    }
  }
  if (src != a)
    for (lo = 0; lo < n; lo++) a[lo] = src[lo];
}

/* Data, hora, tamanho e o nome no fim (nome longo de qualquer tamanho). */
static void dir_line(const struct dir_item* e, int idx, const char* folder) {
  char lname[FAT_NAME_MAX];
  /* Sem dia ou mes e data que o sistema nao gravou: fica em branco. */
  if ((e->date & 31u) && ((e->date >> 5) & 15u) && ((e->date >> 5) & 15u) <= 12u) {
    unsigned d = e->date, t = e->time;
    unsigned y = 1980u + (d >> 9);
    put_2(d & 31u);
    putc('/');
    put_2((d >> 5) & 15u);
    putc('/');
    put_2(y / 100u);
    put_2(y % 100u);
    putc(' ');
    put_2(t >> 11);
    putc(':');
    put_2((t >> 5) & 63u);
  } else {
    put_pad("", 16);
  }
  if (e->dir) puts_k("    <DIR>         ");
  else {
    put_num(e->size, 17);
    putc(' ');
  }
  puts_k(dir_show_name(e, idx, folder, lname, (int)sizeof(lname)));
  putc('\n');
}

static void dir_wide_cell(const struct dir_item* e, int last) {
  char cell[34];
  int k = 0, j = 0;
  if (e->dir) cell[k++] = '[';
  while (e->name[j] && k < DIR_WIDE_COL - 2) cell[k++] = e->name[j++];
  if (e->dir) cell[k++] = ']';
  cell[k] = 0;
  if (last) puts_k(cell);
  else put_pad(cell, DIR_WIDE_COL);
}

static void dir_wide(struct dir_item* it, const int* sel, int n) {
  int rows = (n + DIR_WIDE_N - 1) / DIR_WIDE_N;
  int r, c;
  for (r = 0; r < rows; r++) {
    for (c = 0; c < DIR_WIDE_N; c++) {
      int k = r * DIR_WIDE_N + c;
      if (k >= n) break;
      dir_wide_cell(&it[sel[k]], c == DIR_WIDE_N - 1 || k + 1 >= n);
    }
    putc('\n');
  }
}

struct dir_sum {
  uint32_t files;
  uint32_t dirs;
  uint32_t bytes;
  int shown;
};

/* Imprime uma pasta e, com DIR_SUB, as de dentro (na ordem do /o). */
static int dir_walk(int idx, char L, const char* name, const char* pat, int flags,
                    const char* order, int depth, struct dir_sum* tot) {
  struct dir_item* it;
  int* ord;   /* todos os itens, na ordem do /o */
  int* sel;   /* os que passam no padrao e no /a (antes, o tmp do sort) */
  int n, i, k, cnt = 0;
  uint32_t files = 0, dirs = 0, bytes = 0;
  if (shell_break()) return 0;
  it = dir_all(idx, L, name, &n);
  if (!it && n == -1) return -1;
  ord = it ? (int*)kmalloc(2u * ((uint32_t)n + 1u) * (uint32_t)sizeof(int)) : 0;
  if (!ord) {
    if (it) kfree(it);
    puts_k("sem memoria\n");
    return -1;
  }
  sel = ord + n;
  for (i = 0; i < n; i++) ord[i] = i;
  if (order && order[0]) dir_sort(it, ord, sel, n, order);
  for (k = 0; k < n; k++) {
    i = ord[k];
    if (!dir_match(pat, it[i].name)) continue;
    if ((flags & DIR_DIRS) && !it[i].dir) continue;
    if ((flags & DIR_FILES) && it[i].dir) continue;
    sel[cnt++] = i;
    if (it[i].dir) dirs++;
    else {
      files++;
      bytes += it[i].size;
    }
  }
  if (flags & DIR_BARE) {
    if (cnt > 0) tot->shown = 1;
    for (i = 0; i < cnt; i++) dir_bare(&it[sel[i]], idx, L, name, flags & DIR_SUB);
  } else if (cnt > 0 || !(flags & DIR_SUB)) {
    /* Com /s so mostra as pastas que tem algo que casa. */
    if (tot->shown) putc('\n');
    tot->shown = 1;
    puts_k(" Diretorio de ");
    print_where(L, name);
    putc('\n');
    if (cnt == 0) puts_k((flags & DIR_DIRS) ? "(nenhuma pasta)\n" : "(nenhum arquivo)\n");
    else if (flags & DIR_WIDE) dir_wide(it, sel, cnt);
    else
      for (i = 0; i < cnt; i++) dir_line(&it[sel[i]], idx, name);
    put_num(files, 10);
    puts_k(" arquivo(s) ");
    put_num(bytes, 15);
    puts_k(" bytes\n");
    put_num(dirs, 10);
    puts_k(" pasta(s)\n");
  }
  tot->files += files;
  tot->dirs += dirs;
  tot->bytes += bytes;
  if ((flags & DIR_SUB) && depth < DIR_DEPTH_MAX) {
    for (k = 0; k < n; k++) {
      char sub[DRV_PATH];
      int s = 0, j = 0;
      i = ord[k];
      if (!it[i].dir) continue;
      if (shell_break()) break;
      while (name[j] && s < (int)sizeof(sub) - 2) sub[s++] = name[j++];
      if (s) sub[s++] = '\\';
      for (j = 0; it[i].name[j] && s < (int)sizeof(sub) - 1; j++) sub[s++] = it[i].name[j];
      sub[s] = 0;
      dir_walk(idx, L, sub, pat, flags, order, depth + 1, tot);
    }
  }
  kfree(it);
  kfree(ord);
  return 0;
}

static void drives_dir_u(const char* spec, int flags, const char* order) {
  char dspec[DRV_PATH];
  char pat[32];
  char L;
  char name[DRV_PATH];
  int idx;
  int cut = -1;
  int i;
  struct dir_sum tot;
  if (!spec) spec = "";
  pat[0] = 0;
  /* Ultimo nome com * ou ? vira o padrao; o resto e a pasta. */
  for (i = 0; spec[i]; i++)
    if (spec[i] == '\\' || spec[i] == '/' || spec[i] == ':') cut = i;
  if (has_wild(spec + cut + 1)) {
    copy_str(pat, (int)sizeof(pat), spec + cut + 1);
    for (i = 0; i <= cut && i < (int)sizeof(dspec) - 1; i++) dspec[i] = spec[i];
    dspec[i] = 0;
  } else {
    copy_str(dspec, (int)sizeof(dspec), spec);
  }
  path_parse(dspec, &L, name, (int)sizeof(name));
  idx = letter_idx(L);
  if (!drv_ready(idx)) {
    putc(L ? L : '?');
    puts_k(": nao montado\n");
    return;
  }
  /* dir arquivo.txt: mostra so ele, a partir da pasta de cima. */
  if (!pat[0] && name[0] && is_tree(idx) && !tree_is_dir(idx, name)) {
    int s = -1;
    for (i = 0; name[i]; i++)
      if (name[i] == '\\') s = i;
    copy_str(pat, (int)sizeof(pat), name + s + 1);
    name[s < 0 ? 0 : s] = 0;
  }
  if (!pat[0] && name[0] && !is_tree(idx)) {
    copy_str(pat, (int)sizeof(pat), name);
    name[0] = 0;
  }
  tot.files = tot.dirs = tot.bytes = 0;
  tot.shown = 0;
  if (dir_walk(idx, L, name, pat, flags, order, 0, &tot) != 0) {
    puts_k("pasta nao encontrada\n");
    return;
  }
  if ((flags & (DIR_SUB | DIR_BARE)) && !tot.shown)
    puts_k((flags & DIR_DIRS) ? "pasta nao encontrada\n" : "arquivo nao encontrado\n");
  /* /b: so os nomes, sem totais nem espaco livre. */
  if (flags & DIR_BARE) return;
  if (flags & DIR_SUB) {
    puts_k("\n Total:\n");
    put_num(tot.files, 10);
    puts_k(" arquivo(s) ");
    put_num(tot.bytes, 15);
    puts_k(" bytes\n");
    put_num(tot.dirs, 10);
    puts_k(" pasta(s)\n");
  }
  if (drv_kind[idx] == DRV_FAT) {
    uint32_t total, livre;
    if (fat_get_space_info(&total, &livre) == 0) {
      put_num(livre, 37);
      puts_k(" bytes livres\n");
    }
  } else if (drv_kind[idx] == DRV_EXT && drv_ops[idx]->space) {
    uint32_t total, livre;
    if (drv_ops[idx]->space(drv_vol[idx], &total, &livre) == 0) {
      put_num(livre, 34);
      /* FAT32.DLL com abi 3 grava; so o antigo e somente leitura */
      puts_k(drv_ops[idx]->abi >= FSDRV_ABI_WRITE && drv_ops[idx]->write
                 ? " KB livres\n"
                 : " KB livres (somente leitura)\n");
    }
  }
}

/* Apaga um arquivo de D: na RAM: o ultimo vem para o lugar dele. */
static int d_delete(const char* name) {
  struct mem_file* f = d_find(name);
  struct mem_file t;
  if (!f) return -1;
  d_ram_count--;
  t = *f;
  *f = d_ram[d_ram_count];
  d_ram[d_ram_count] = t;
  d_ram[d_ram_count].name[0] = '\0';
  d_ram[d_ram_count].size = 0;
  return 0;
}

/* Apaga um arquivo (0) ou, com * e ? no nome, todos que casam (quantos).
 * -1 nao achou, -2 pasta/unidade invalida, -3 e pasta, -4 somente leitura,
 * -5 a unidade nao deixa apagar. */
/* Apaga no FAT32.DLL; codigos como o fat_delete (-1 nao achou, -3 pasta,
 * -4 somente leitura, -2 erro). */
static int ext_remove(int idx, const char* name) {
  int r = drv_ops[idx]->remove(drv_vol[idx], name);
  return r == -5 ? -2 : r;
}

static int drives_del_u(const char* spec) {
  char dspec[DRV_PATH];
  char pat[32];
  char L;
  char name[DRV_PATH];
  char full[DRV_PATH];
  struct dir_item* it;
  int idx, n, i, k, cut = -1, done = 0, rc;
  if (!spec || !spec[0]) return -2;
  for (i = 0; spec[i]; i++)
    if (spec[i] == '\\' || spec[i] == '/' || spec[i] == ':') cut = i;
  pat[0] = 0;
  if (has_wild(spec + cut + 1)) {
    copy_str(pat, (int)sizeof(pat), spec + cut + 1);
    for (i = 0; i <= cut && i < (int)sizeof(dspec) - 1; i++) dspec[i] = spec[i];
    dspec[i] = 0;
  } else {
    copy_str(dspec, (int)sizeof(dspec), spec);
  }
  path_parse(dspec, &L, name, (int)sizeof(name));
  idx = letter_idx(L);
  if (idx < 0 || !drv_ready(idx)) return -2;
  if (drv_kind[idx] == DRV_EXT && (drv_ops[idx]->abi < FSDRV_ABI_WRITE || !drv_ops[idx]->remove))
    return -4;
  if (drv_kind[idx] != DRV_FAT && drv_kind[idx] != DRV_EXT && !(L == 'D' && drv_kind[idx] == DRV_RAM))
    return -5;
  if (!pat[0]) {
    if (drv_kind[idx] == DRV_EXT) return ext_remove(idx, name);
    if (drv_kind[idx] == DRV_FAT) return fat_delete(name);
    return d_delete(name);
  }
  fs_lock(); /* so a listagem: fn pega a trava em cada file_* */
  it = dir_all(idx, L, name, &n);
  fs_unlock();
  if (!it) return -2;
  for (i = 0; i < n; i++) {
    if (it[i].dir || !dir_match(pat, it[i].name)) continue;
    k = 0;
    if (name[0]) {
      copy_str(full, (int)sizeof(full) - 33, name);
      k = str_len(full);
      full[k++] = '\\';
    }
    copy_str(full + k, (int)sizeof(full) - k, it[i].name);
    if (drv_kind[idx] == DRV_EXT) {
      rc = ext_remove(idx, full);
    } else if (drv_kind[idx] == DRV_FAT) {
      if (drv_ready(idx)) rc = fat_delete(full);
      else rc = -2;
    } else {
      rc = d_delete(full);
    }
    if (rc == 0) done++;
  }
  kfree(it);
  return done > 0 ? done : -1;
}

/* Cada arquivo que casa com spec (* e ? no ultimo nome) vai para fn com o
 * caminho completo e o nome como foi escrito (pasta de spec + nome achado).
 * Sem * e ? fn recebe spec como esta, exista ou nao. Devolve quantos;
 * -1 nenhum, -2 pasta/unidade invalida. fn devolvendo nao zero para. */
int drives_glob(const char* spec, drives_glob_fn fn, void* ctx) {
  char pat[32];
  char L;
  char name[DRV_PATH];
  char full[DRV_PATH];
  char shown[DRV_PATH];
  struct dir_item* it;
  int idx, n, i, k, cut = -1, done = 0;
  if (!spec || !spec[0]) return -2;
  for (i = 0; spec[i]; i++)
    if (spec[i] == '\\' || spec[i] == '/' || spec[i] == ':') cut = i;
  if (!has_wild(spec + cut + 1)) {
    fn(spec, spec, ctx);
    return 1;
  }
  copy_str(pat, (int)sizeof(pat), spec + cut + 1);
  for (i = 0; i <= cut && i < (int)sizeof(shown) - 1; i++) shown[i] = spec[i];
  shown[i] = 0;
  path_parse(shown, &L, name, (int)sizeof(name));
  idx = letter_idx(L);
  if (idx < 0 || !drv_ready(idx)) return -2;
  fs_lock(); /* so a listagem: fn pega a trava em cada file_* */
  it = dir_all(idx, L, name, &n);
  fs_unlock();
  if (!it) return -2;
  for (i = 0; i < n; i++) {
    if (it[i].dir || !dir_match(pat, it[i].name)) continue;
    full[0] = L;
    full[1] = ':';
    full[2] = '\\';
    k = 3;
    if (name[0]) {
      copy_str(full + 3, (int)sizeof(full) - 36, name);
      k = str_len(full);
      full[k++] = '\\';
    }
    copy_str(full + k, (int)sizeof(full) - k, it[i].name);
    k = cut + 1;
    copy_str(shown + k, (int)sizeof(shown) - k, it[i].name);
    done++;
    if (fn(full, shown, ctx)) break;
  }
  kfree(it);
  return done > 0 ? done : -1;
}

/* Itens da pasta path (com tamanho e data). -1 se nao e pasta. */
static int drives_items_u(const char* path, struct dir_item* out, int max) {
  char L;
  char name[DRV_PATH];
  int idx;
  path_parse(path, &L, name, (int)sizeof(name));
  idx = letter_idx(L);
  if (idx < 0 || !drv_ready(idx)) return -1;
  return dir_collect(idx, L, name, out, max);
}

/* Como drives_items_u, com a pasta inteira (dir_all): quem chama da kfree. */
static struct dir_item* items_all_u(const char* path, int* n) {
  char L;
  char name[DRV_PATH];
  int idx;
  *n = -1;
  path_parse(path, &L, name, (int)sizeof(name));
  idx = letter_idx(L);
  if (idx < 0 || !drv_ready(idx)) return 0;
  return dir_all(idx, L, name, n);
}

static int drives_long_name_u(const char* path, char* out, int max) {
  char L;
  char name[DRV_PATH];
  int idx;
  if (!out || max < 2) return -1;
  path_parse(path, &L, name, (int)sizeof(name));
  idx = letter_idx(L);
  if (!name[0] || idx < 0 || !drv_ready(idx)) return -1;
  if (is_tree(idx)) return tree_long_name(idx, name, out, max);
  {
    int s = -1;
    int i;
    for (i = 0; name[i]; i++)
      if (name[i] == '\\') s = i;
    copy_str(out, max, name + s + 1);
  }
  return file_size(path) >= 0 ? 0 : -1;
}

/* md/rd: os codigos de fat_mkdir/fat_rmdir; -5 se nao e disco FAT. */
static int dir_op(const char* path, int make) {
  char L;
  char name[DRV_PATH];
  int idx;
  path_parse(path, &L, name, (int)sizeof(name));
  idx = letter_idx(L);
  if (!name[0] || idx < 0 || !drv_ready(idx)) return -1;
  if (drv_kind[idx] == DRV_EXT) {
    /* FAT32: md desde o abi 2, rd desde o abi 5 */
    const struct fsdrv_ops* o = drv_ops[idx];
    uint16_t fd, ft;
    if (!make) {
      if (o->abi < FSDRV_ABI_RMDIR || !o->rmdir) return -1;
      return o->rmdir(drv_vol[idx], name);
    }
    if (o->abi < FSDRV_ABI_MKDIR || !o->mkdir) return -1;
    fat_now(&fd, &ft);
    return o->mkdir(drv_vol[idx], name, fd, ft);
  }
  if (drv_kind[idx] != DRV_FAT) return -5;
  return make ? fat_mkdir(name) : fat_rmdir(name);
}

/* Renomeia/move no mesmo disco FAT sem copiar os dados (fat_rename).
 * -6 unidades diferentes e -5 unidade que nao e FAT: quem chama copia. */
static int drives_rename_u(const char* from, const char* to) {
  char L1, L2;
  char n1[DRV_PATH];
  char n2[DRV_PATH];
  int idx;
  if (!from || !to) return -2;
  path_parse(from, &L1, n1, (int)sizeof(n1));
  path_parse(to, &L2, n2, (int)sizeof(n2));
  if (!n1[0] || !n2[0]) return -2;
  idx = letter_idx(L1);
  if (idx < 0 || idx != letter_idx(L2)) return -6;
  if (!drv_ready(idx)) return -2;
  if (drv_kind[idx] == DRV_EXT) {
    /* FAT32.DLL: abi 4 renomeia no lugar; o abi 3 so grava e apaga, entao quem
     * chama copia e apaga (-5). Devolvia -2 para todos: o rename() da libc
     * falhava e o Firefox parava o download ao tirar o ".part" do nome. */
    const struct fsdrv_ops* o = drv_ops[idx];
    if (o->abi >= FSDRV_ABI_RENAME && o->rename) return o->rename(drv_vol[idx], n1, n2);
    if (o->abi >= FSDRV_ABI_WRITE && o->write && o->remove) return -5;
    return -4;
  }
  if (drv_kind[idx] != DRV_FAT) return -5;
  return fat_rename(n1, n2);
}

int drives_mkdir(const char* path) {
  int r;
  fs_lock();
  dstat_path(path);
  r = dir_op(path, 1);
  fs_unlock();
  return r;
}
int drives_rmdir(const char* path) {
  int r;
  fs_lock();
  dstat_path(path);
  r = dir_op(path, 0);
  fs_unlock();
  return r;
}

/* Espaco da unidade em KB. -1 se nao e disco FAT montado. */
static int drives_space_u(char letter, uint32_t* total_kb, uint32_t* free_kb) {
  int idx = letter_idx(letter);
  uint32_t t, f;
  if (idx < 0 || !drv_ready(idx) || !is_tree(idx)) return -1;
  if (drv_kind[idx] == DRV_EXT) {
    uint32_t tk = 0, fk = 0;
    if (!drv_ops[idx]->space || drv_ops[idx]->space(drv_vol[idx], &tk, &fk) != 0) return -1;
    if (total_kb) *total_kb = tk;
    if (free_kb) *free_kb = fk;
    return 0;
  }
  if (fat_get_space_info(&t, &f) != 0) return -1;
  if (total_kb) *total_kb = t / 1024u;
  if (free_kb) *free_kb = f / 1024u;
  return 0;
}

void drives_print_dir(const char* spec) {
  drives_dir(spec, 0, 0);
}

static int drives_names_u(char letter, char out[][32], int max) {
  char L = norm_letter(letter);
  int idx = letter_idx(L);
  int n = 0;
  int i;
  if (!out || max <= 0) return 0;
  if (!drv_ready(idx)) return 0;
  if (is_tree(idx)) {
    char tmp[1024];
    int pos = 0;
    const char* d = ds_dir(ds())[idx];
    int rc = drv_kind[idx] == DRV_EXT ? ext_list(idx, d, tmp, (int)sizeof(tmp))
                                      : fat_list_dir(d, tmp, (int)sizeof(tmp));
    if (rc < 0) return 0;
    while (tmp[pos] && n < max) {
      char name[32];
      int k = 0;
      while (tmp[pos] && tmp[pos] != '\n' && k < 31)
        name[k++] = tmp[pos++];
      if (k > 0 && name[k - 1] == '\\') k--;
      name[k] = '\0';
      if (tmp[pos] == '\n') pos++;
      if (k) n = push_name(out, n, max, name);
    }
    return n;
  }
  if (L == 'D') {
    for (i = 0; i < d_ram_count && n < max; i++)
      n = push_name(out, n, max, d_ram[i].name);
    return n;
  }
  for (i = 0; i < file_count && n < max; i++)
    n = push_name(out, n, max, files[i].name);
  for (i = 0; i < mem_file_count && n < max; i++)
    n = push_name(out, n, max, mem_files[i].name);
  return n;
}

static void drives_list_u(char letter) {
  int idx = letter_idx(letter);
  char L = norm_letter(letter);
  if (!drv_ready(idx)) {
    putc(L ? L : '?');
    puts_k(": nao montado. Use: mount D:   ou   mount 1 D:\n");
    return;
  }
  putc(L);
  puts_k(":  ");
  puts_k(drives_kind_name(L));
  puts_k("\n");
  if (is_tree(idx)) {
    char output[2048];
    int n = drv_kind[idx] == DRV_EXT ? ext_list(idx, "", output, (int)sizeof(output))
                                     : fat_list_files(output, sizeof(output));
    if (n > 0) puts_k(output);
    else puts_k("(vazio)\n");
    return;
  }
  if (L == 'D') {
    int i;
    if (d_ram_count == 0) {
      puts_k("(vazio)\n");
      return;
    }
    for (i = 0; i < d_ram_count; i++) {
      puts_k("  ");
      puts_k(d_ram[i].name);
      puts_k("\n");
    }
    return;
  }
  {
    int i;
    if (mem_file_count > 0) {
      puts_k("Memoria:\n");
      for (i = 0; i < mem_file_count; i++) {
        puts_k("  ");
        puts_k(mem_files[i].name);
        puts_k("\n");
      }
    }
    if (file_count > 0) {
      puts_k("Embutidos:\n");
      for (i = 0; i < file_count; i++) {
        puts_k("  ");
        puts_k(files[i].name);
        puts_k("\n");
      }
    }
  }
}

static void put_path(char* dst, int max, char letter, const char* name) {
  int i = 0;
  if (!dst || max < 5) return;
  dst[i++] = letter;
  dst[i++] = ':';
  dst[i++] = '\\';
  while (name && *name && i < max - 1)
    dst[i++] = *name++;
  dst[i] = '\0';
}

/* dir vazio lista a raiz. Pastas (nome terminado em \) ficam de fora. */
static int enum_one_dir(char out[][48], int n, int max, const char* dir) {
  char tmp[1024];
  int pos = 0;
  char rel[40];
  int pre = 0;
  if (n >= max) return n;
  if (fat_list_dir(dir ? dir : "", tmp, (int)sizeof(tmp)) < 0) return n;
  if (dir && dir[0]) {
    while (dir[pre] && pre < 36) {
      rel[pre] = dir[pre];
      pre++;
    }
    rel[pre++] = '\\';
    rel[pre] = '\0';
  }
  while (tmp[pos] && n < max) {
    char name[32];
    char full[46];
    int k = 0;
    int i;
    int j;
    while (tmp[pos] && tmp[pos] != '\n' && k < 31)
      name[k++] = tmp[pos++];
    name[k] = '\0';
    if (tmp[pos] == '\n') pos++;
    if (!k || name[k - 1] == '\\') continue;
    /* Nome cortado nao abre: quem nao cabe fica de fora. */
    if (pre + k > 44) continue;
    i = 0;
    for (j = 0; j < pre && i < 44; j++) full[i++] = rel[j];
    for (j = 0; name[j] && i < 44; j++) full[i++] = name[j];
    full[i] = '\0';
    put_path(out[n], 48, 'D', full);
    n++;
  }
  return n;
}

static int drives_enum_paths_u(char out[][48], int max) {
  int n = 0;
  int i;
  if (!out || max <= 0) return 0;
  if (drv_kind['D' - 'A'] == DRV_FAT && fat_use('D' - 'A') == 0) {
    n = enum_one_dir(out, n, max, "user\\default\\desktop");
    n = enum_one_dir(out, n, max, "");
  } else if (drv_kind['D' - 'A'] == DRV_RAM) {
    for (i = 0; i < d_ram_count && n < max; i++)
      put_path(out[n++], 48, 'D', d_ram[i].name);
    if (n < max) put_path(out[n++], 48, 'D', "nota.txt");
  }
  for (i = 0; i < file_count && n < max; i++)
    put_path(out[n++], 48, 'C', files[i].name);
  for (i = 0; i < mem_file_count && n < max; i++)
    put_path(out[n++], 48, 'C', mem_files[i].name);
  return n;
}

/* ---------- trava do sistema de arquivos ----------
 * O fat.c tem um estado so (unidade atual, FAT, a pasta em sub_dir) e cede a
 * CPU no meio de leituras e gravacoes. Antes so os k_* dos programas pegavam
 * a trava; o carregador de modulos, o kernel/wine.c (cabecalho do EXE), o
 * HOSTS do DNS, o shell etc. liam sem ela e trocavam o sub_dir de quem estava
 * gravando: o dir_flush gravava a pasta errada no cluster (Claude Desktop:
 * D:\WINE copiado no GPUCache, e o rd recursivo do Chromium apagou
 * D:\WINE\APPS). Agora toda entrada publica do drives.c passa por aqui. */
int file_read_at(const char* path, uint32_t offset, char* buf, int len) {
  int r;
  fs_lock();
  dstat_path(path);
  r = file_read_at_u(path, offset, buf, len);
  fs_unlock();
  return r;
}
int file_load(const char* path, char* buf, int max_size) {
  int r;
  fs_lock();
  dstat_path(path);
  r = file_load_u(path, buf, max_size);
  fs_unlock();
  return r;
}
int file_size(const char* path) {
  int r;
  fs_lock();
  dstat_path(path);
  r = file_size_u(path);
  fs_unlock();
  return r;
}
int file_save(const char* path, const char* data, int size) {
  int r;
  fs_lock();
  dstat_path(path);
  r = file_save_u(path, data, size);
  fs_unlock();
  return r;
}
int file_write_at(const char* path, uint32_t off, const char* data, int len, uint32_t nsize) {
  int r;
  fs_lock();
  dstat_path(path);
  r = file_write_at_u(path, off, data, len, nsize);
  fs_unlock();
  return r;
}
int file_list(const char* path, char* out, int max) {
  int r;
  fs_lock();
  dstat_path(path);
  r = file_list_u(path, out, max);
  fs_unlock();
  return r;
}
int drives_chdir(const char* spec) {
  int r;
  fs_lock();
  dstat_path(spec);
  r = drives_chdir_u(spec);
  fs_unlock();
  return r;
}
void drives_dir(const char* spec, int flags, const char* order) {
  fs_lock();
  dstat_path(spec);
  drives_dir_u(spec, flags, order);
  fs_unlock();
}
int drives_del(const char* spec) {
  int r;
  fs_lock();
  dstat_path(spec);
  r = drives_del_u(spec);
  fs_unlock();
  return r;
}
int drives_items(const char* path, struct dir_item* out, int max) {
  int r;
  fs_lock();
  dstat_path(path);
  r = drives_items_u(path, out, max);
  fs_unlock();
  return r;
}
/* Como drives_items, mas com o nome longo inteiro de cada item e, nos drivers
 * novos e na FAT do kernel, numa varredura so. -2 = a unidade nao tem o
 * atalho; quem chamou faz o caminho antigo (long_name por item). */
static int drives_items_long_u(const char* path, struct dir_item_long* out, int max) {
  char L;
  char name[DRV_PATH];
  int idx;
  if (!path || !out || max <= 0) return -1;
  path_parse(path, &L, name, (int)sizeof(name));
  idx = letter_idx(L);
  if (idx < 0 || !drv_ready(idx)) return -1;
  if (drv_kind[idx] == DRV_FAT) return fat_dir_items_long(name, out, max);
  if (drv_kind[idx] == DRV_EXT) {
    const struct fsdrv_ops* o = drv_ops[idx];
    if (o && o->abi >= FSDRV_ABI_ENTRY && o->ext == FSDRV_EXT_ITEMSLONG && o->items_long)
      return o->items_long(drv_vol[idx], name, (struct fsdrv_entry*)out, max);
  }
  return -2;
}
int drives_items_long(const char* path, struct dir_item_long* out, int max) {
  int r;
  fs_lock();
  dstat_path(path);
  r = drives_items_long_u(path, out, max);
  fs_unlock();
  return r;
}
/* Como file_list, com o nome longo inteiro de cada item ("nome\n", pasta
 * com "\\" no fim): o file_list da o apelido 8.3 (NOME~1) para nome maior
 * que 31. Usado pelo desktop do WIN. Bytes escritos; -1 se nao e pasta. */
int file_list_long(const char* path, char* out, int max) {
  struct dir_item* it;
  char full[DRV_PATH + 40];
  char longn[FAT_NAME_MAX];
  int n, i, pos = 0, pl = 0, k;
  if (!path || !out || max < 2) return -1;
  out[0] = 0;
  fs_lock();
  dstat_path(path);
  it = items_all_u(path, &n);
  if (!it) {
    fs_unlock();
    return -1;
  }
  while (path[pl] && pl < DRV_PATH - 1) {
    full[pl] = path[pl];
    pl++;
  }
  if (pl && full[pl - 1] != '\\') full[pl++] = '\\';
  for (i = 0; i < n; i++) {
    const char* nm = it[i].name;
    for (k = 0; it[i].name[k] && it[i].name[k] != '~'; k++) { }
    if (it[i].name[k] == '~') {
      int q = pl;
      for (k = 0; it[i].name[k] && q < (int)sizeof(full) - 1; k++) full[q++] = it[i].name[k];
      full[q] = 0;
      if (drives_long_name_u(full, longn, (int)sizeof(longn)) == 0 && longn[0]) nm = longn;
    }
    for (k = 0; nm[k] && pos < max - 3; k++) out[pos++] = nm[k];
    if (it[i].dir && pos < max - 2) out[pos++] = '\\';
    if (pos < max - 1) out[pos++] = '\n';
  }
  out[pos < max ? pos : max - 1] = 0;
  fs_unlock();
  kfree(it);
  return pos;
}
static int ent_ieq(const char* a, const char* b) {
  for (;; a++, b++) {
    char x = *a, y = *b;
    if (x >= 'a' && x <= 'z') x = (char)(x - 32);
    if (y >= 'a' && y <= 'z') y = (char)(y - 32);
    if (x != y) return 0;
    if (!x) return 1;
  }
}

static void ent_copy(char* d, const char* s, int max) {
  int i;
  for (i = 0; s[i] && i < max - 1; i++) d[i] = s[i];
  d[i] = 0;
}

/* Unidade sem busca de um nome so (memoria, FAT32.DLL antigo): lista a pasta
 * mae uma vez e procura o nome (o apelido NOME~1 vira o nome longo so do
 * item que pode ser ele). */
static int entry_by_list(const char* path, struct dir_item_long* out) {
  char par[DRV_PATH + 4];
  char full[DRV_PATH + 40];
  char longn[FAT_NAME_MAX];
  const char* leaf;
  struct dir_item* it;
  int k, s = -1, n, i, rc = -1;
  for (k = 0; path[k] && k < DRV_PATH - 1; k++) {
    par[k] = path[k];
    if (path[k] == '\\' || path[k] == ':') s = k;
  }
  par[k] = 0;
  if (s < 0 || !path[s + 1]) return -1;
  leaf = path + s + 1;
  par[s + 1] = 0;
  it = items_all_u(par, &n);
  if (!it) return -1;
  for (i = 0; i < n && rc != 0; i++) {
    const char* nm = it[i].name;
    if (!ent_ieq(nm, leaf)) {
      for (k = 0; nm[k] && nm[k] != '~'; k++) { }
      if (nm[k] != '~') continue;
      ent_copy(full, par, DRV_PATH);
      for (k = 0; full[k]; k++) { }
      ent_copy(full + k, nm, (int)sizeof(full) - k);
      if (drives_long_name_u(full, longn, (int)sizeof(longn)) != 0 || !ent_ieq(longn, leaf))
        continue;
      nm = longn;
    }
    ent_copy(out->name, nm, (int)sizeof(out->name));
    out->size = it[i].size;
    out->date = it[i].date;
    out->time = it[i].time;
    out->dir = it[i].dir;
    rc = 0;
  }
  kfree(it);
  return rc;
}

static int drives_entry_u(const char* path, struct dir_item_long* out) {
  char L;
  char name[DRV_PATH];
  int idx;
  if (!path || !out) return -1;
  out->pad[0] = out->pad[1] = out->pad[2] = 0;
  path_parse(path, &L, name, (int)sizeof(name));
  idx = letter_idx(L);
  if (!name[0] || idx < 0 || !drv_ready(idx)) return -1;
  if (drv_kind[idx] == DRV_EXT && drv_ops[idx]->abi >= FSDRV_ABI_ENTRY && drv_ops[idx]->entry) {
    struct fsdrv_entry e;
    if (drv_ops[idx]->entry(drv_vol[idx], name, &e) != 0) return -1;
    ent_copy(out->name, e.name, (int)sizeof(out->name));
    out->size = e.size;
    out->date = e.date;
    out->time = e.time;
    out->dir = e.dir;
    return 0;
  }
  if (drv_kind[idx] == DRV_FAT)
    return fat_entry(name, out->name, (int)sizeof(out->name), &out->size, &out->date,
                     &out->time, &out->dir);
  return entry_by_list(path, out);
}

int drives_entry(const char* path, struct dir_item_long* out) {
  int r;
  fs_lock();
  dstat_path(path);
  r = drives_entry_u(path, out);
  fs_unlock();
  return r;
}

int drives_long_name(const char* path, char* out, int max) {
  int r;
  fs_lock();
  dstat_path(path);
  r = drives_long_name_u(path, out, max);
  fs_unlock();
  return r;
}
int drives_rename(const char* from, const char* to) {
  int r;
  fs_lock();
  dstat_path(from);
  r = drives_rename_u(from, to);
  fs_unlock();
  if (r < 0 && r != -5 && r != -6 && r != -7) {
    /* -5/-6/-7: quem chama copia e apaga (outra unidade, sem rename) */
    char num[4] = {'-', (char)('0' + (-r % 10)), 0, 0};
    serial_puts("[fs] rename falhou ");
    serial_puts(num);
    serial_puts(": ");
    serial_puts(from);
    serial_puts(" -> ");
    serial_puts(to);
    serial_puts("\n");
  }
  return r;
}
int drives_space(char letter, uint32_t* total_kb, uint32_t* free_kb) {
  int r;
  fs_lock();
  r = drives_space_u(letter, total_kb, free_kb);
  fs_unlock();
  return r;
}
int drives_names(char letter, char out[][32], int max) {
  int r;
  fs_lock();
  r = drives_names_u(letter, out, max);
  fs_unlock();
  return r;
}
void drives_list(char letter) {
  fs_lock();
  drives_list_u(letter);
  fs_unlock();
}
int drives_enum_paths(char out[][48], int max) {
  int r;
  fs_lock();
  r = drives_enum_paths_u(out, max);
  fs_unlock();
  return r;
}
int drives_usb_scan(char* out, int max) {
  int r;
  fs_lock();
  r = drives_usb_scan_u(out, max);
  fs_unlock();
  return r;
}
int drives_usb_mount_at(char L) {
  int r;
  fs_lock();
  r = drives_usb_mount_at_u(L);
  fs_unlock();
  return r;
}
int drives_usb_eject(void) {
  int r;
  fs_lock();
  r = drives_usb_eject_u();
  fs_unlock();
  return r;
}
int drives_mount_usb(void) {
  int r;
  fs_lock();
  r = drives_mount_usb_u();
  fs_unlock();
  return r;
}
