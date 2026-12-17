// kernel.c - minimal 32-bit kernel with a tiny shell and a few commands
#include "kthread.h"
#include <stdint.h>
#include <stddef.h>
#include "disk.h"
#include "bootinfo.h"
#include "idt.h"
#include "pic.h"
#include "irq.h"
#include "reboot.h"
#include "trace.h"
#include "serial.h"
#include "shell.h"
#include "drives.h"
#include "xhci.h"
#include "nvme.h"
#include "ps2in.h"
 
int strcmp(const char* a, const char* b); /* freestanding; definido mais abaixo */
static int stricmp(const char* a, const char* b);

// Declaração de funções de fat.c
void fat_set_partition_offset(uint32_t offset);
void fat_set_drive(uint32_t drive);
int fat_mount(void);
int fat_read_file(const char* filename, void* buffer, uint32_t max_size);
int fat_list_files(char* output, int max_output);
int fat_write_file(const char* filename, const void* data, uint32_t size);
struct fat_dir_entry* fat_find_file(const char* filename);
int fat_get_space_info(uint32_t* total_bytes, uint32_t* free_bytes);

// Declaração de funções de partition.c
int create_partition(uint32_t drive, uint8_t partition_num, uint32_t lba_start, uint32_t sector_count, uint8_t type);
int list_partitions(uint32_t drive, char* output, int max_output);
int get_partition_info(uint32_t drive, uint8_t partition_num, uint32_t* lba_start, uint32_t* sector_count, uint8_t* type);

// Declaração de funções de fat_format.c
int format_fat16(uint32_t drive, uint32_t lba_start, uint32_t total_sectors, const char* volume_label);

#include "visual.h"
#include "prtscr.h"
#include "fbcon.h"
#include "drives.h"
#include "mm.h"
#include "net.h"
#include "httpd.h"
#include "module.h"
#include "keymap.h"
#include "clip.h"
#include "vt.h"
#include "kexports.h"
#include "smp.h"
#include "thermal.h"
#include "env.h"
#include "bootpak.h"
/* version.c */
const char* sodos_version(void);
void version_boot_log(void);
void boot_mark(int n, uint32_t color); /* kernel_entry.asm: quadrado de progresso no topo da tela */
void version_print(int full);
int cmd_ver(int argc, char** argv);
int cmd_relogio(int argc, char** argv);
int cmd_reboot(int argc, char** argv);

const struct executable_entry* find_executable(const char* name) {
  for (int i = 0; i < executable_count; i++) {
    if (strcmp(executables[i].name, name) == 0)
      return &executables[i];
  }
  return 0;
}

// Sistema de arquivos em memória (compartilhado com editor)
struct mem_file mem_files[16];
int mem_file_count = 0;

struct mem_file* find_mem_file(const char* name) {
  for (int i = 0; i < mem_file_count; i++) {
    if (name_eq(mem_files[i].name, name)) {
      return &mem_files[i];
    }
  }
  return 0;
}

// Cria novo arquivo em memória
static struct mem_file* create_mem_file(const char* name) {
  struct mem_file* f;
  char* buf;
  int i = 0;
  if (mem_file_count >= 16) return 0;
  buf = (char*)kmalloc(1024);
  if (!buf) return 0;

  f = &mem_files[mem_file_count++];
  while (name[i] != '\0' && i < 31) {
    f->name[i] = name[i];
    i++;
  }
  f->name[i] = '\0';
  f->capacity = 1024;
  f->content = buf;
  f->size = 0;
  f->content[0] = '\0';
  return f;
}

// Escreve string em arquivo em memória (substitui conteúdo)
int write_to_mem_file(const char* filename, const char* content) {
  struct mem_file* file = find_mem_file(filename);
  if (!file) {
    file = create_mem_file(filename);
    if (!file) return -1;
  }
  
  // Limpa conteúdo anterior
  file->size = 0;
  
  // Escreve novo conteúdo
  int i = 0;
  while (content[i] != '\0' && file->size < file->capacity - 1) {
    file->content[file->size++] = content[i++];
  }
  file->content[file->size] = '\0';
  
  return 0;
}

int write_mem_bytes(const char* filename, const char* content, int size) {
  struct mem_file* file;
  char* buf;
  int i;
  if (!filename || !content || size < 0 || size > 32768) return -1;
  file = find_mem_file(filename);
  if (!file) {
    file = create_mem_file(filename);
    if (!file) return -1;
  }
  if (file->capacity < size + 1) {
    buf = (char*)kmalloc((uint32_t)size + 1u);
    if (!buf) return -1;
    kfree(file->content);
    file->content = buf;
    file->capacity = size + 1;
  }
  for (i = 0; i < size; i++)
    file->content[i] = content[i];
  file->content[size] = '\0';
  file->size = size;
  return 0;
}

typedef void (*puts_fn)(const char*);

/* 0xB8000 no BIOS; no UEFI, a copia em RAM que o fbcon desenha. */
#define VGA vga_text
static int row = 0, col = 0;

static inline unsigned char inb(unsigned short port) {
  unsigned char data;
  __asm__ volatile ("inb %1, %0" : "=a" (data) : "Nd" (port));
  return data;
}

static inline void outb(unsigned short port, unsigned char data) {
  __asm__ volatile ("outb %0, %1" : : "a" (data), "Nd" (port));
}

unsigned char shell_inb(unsigned short port) { return inb(port); }
void shell_outb(unsigned short port, unsigned char data) { outb(port, data); }

static inline uint16_t inw(unsigned short port) {
  uint16_t data;
  __asm__ volatile ("inw %1, %0" : "=a" (data) : "Nd" (port));
  return data;
}

static inline void outw(unsigned short port, uint16_t data) {
  __asm__ volatile ("outw %0, %1" : : "a" (data), "Nd" (port));
}

static void io_wait_400ns(uint16_t status_port) {
  inb(status_port);
  inb(status_port);
  inb(status_port);
  inb(status_port);
}

static int ata_wait(uint16_t status_port, uint8_t mask, uint8_t value, uint32_t limit, const char* tag, uint32_t drive, uint32_t lba) {
  for (uint32_t t = 0; t < limit; t++) {
    uint8_t st = inb(status_port);
    if (st & 0x01) { trace_event(tag, drive, lba, st); return -1; }     // ERR
    if (st & 0x20) { trace_event(tag, drive, lba, st); return -1; }     // DF
    if ((st & mask) == value) return 0;
  }
  trace_event(tag, drive, lba, inb(status_port));
  return -1;
}

/* Discos DISK_NVMEP: a janela nvme_part de cada um (-1 = livre). */
static int nvmep_h[DISK_NVMEP_N] = { -1, -1, -1, -1, -1, -1, -1, -1 };

uint32_t disk_nvmep_bind(int h) {
  uint32_t i;
  for (i = 0; i < DISK_NVMEP_N; i++)
    if (nvmep_h[i] < 0) {
      nvmep_h[i] = h;
      return DISK_NVMEP + i;
    }
  return 0;
}

void disk_nvmep_unbind(uint32_t drive) {
  if (!DISK_IS_NVMEP(drive) || nvmep_h[drive - DISK_NVMEP] < 0) return;
  nvme_part_close(nvmep_h[drive - DISK_NVMEP], 0);
  nvmep_h[drive - DISK_NVMEP] = -1;
}

static int nvmep_read(uint32_t drive, uint32_t lba, uint32_t count, void* buffer) {
  int h = nvmep_h[drive - DISK_NVMEP];
  if (h < 0) return -2;
  return nvme_part_io(h, 0, lba, count, buffer) == 0 ? 0 : -3;
}

/* Debug ATA: preenchidos em falha (timeout/ERR/DF). Comando dstat imprime. */
uint32_t last_ata_drive;
uint32_t last_ata_lba;
uint8_t last_ata_status;
uint8_t last_ata_error;

static void ata_set_last(uint32_t drive, uint32_t lba, uint16_t status_port, uint16_t base_port) {
  last_ata_drive = drive;
  last_ata_lba = lba;
  last_ata_status = inb(status_port);
  last_ata_error = (last_ata_status & 0x01) ? (uint8_t)inb(base_port + 1) : 0;
}

// Le um setor com interrupcoes desligadas (a funcao publica salva/restaura IF).
// Retorna 0 sucesso; -1/-2/-3 falha.
static int disk_read_sector_locked(uint32_t drive, uint32_t lba, void* buffer) {
  TRACE_FUNC("disk_read");
  trace_event("disk_read_args", drive, lba, (uint32_t)buffer);
  if (buffer == 0) return -2;
  if (drive == DISK_USB) return xhci_disk_read(lba, buffer);
  if (drive == DISK_NVME) return nvme_read(lba, 1, buffer);
  if (DISK_IS_NVMEP(drive)) return nvmep_read(drive, lba, 1, buffer);
  if ((uint32_t)buffer < 0x1000u) return -1; /* evita IVT/IDT/BDA */
  uint32_t buf_addr = (uint32_t)buffer;
  if (buf_addr < 0x60000u || buf_addr + 512 > 0x100000u) return -1;
  if (buf_addr >= 0x90000u && buf_addr < 0xA0000u) return -1; /* nunca pilha */
  uint16_t base_port = (drive <= 1) ? 0x1F0 : 0x170;
  uint8_t drive_bit = (drive == 0 || drive == 2) ? 0xE0 : 0xF0;
  uint16_t status_port = base_port + 7;
  uint16_t data_port = base_port;
  outb(base_port + 6, drive_bit | ((lba >> 24) & 0x0F));
  io_wait_400ns(status_port);
  if (ata_wait(status_port, 0x80, 0x00, 1000000, "disk_rd_bsy", drive, lba) < 0) {
    ata_set_last(drive, lba, status_port, base_port);
    return -3;
  }
  outb(base_port + 2, 1);
  outb(base_port + 3, (unsigned char)lba);
  outb(base_port + 4, (unsigned char)(lba >> 8));
  outb(base_port + 5, (unsigned char)(lba >> 16));
  outb(status_port, 0x20);
  if (ata_wait(status_port, 0x88, 0x08, 1000000, "disk_rd_drq", drive, lba) < 0) {
    ata_set_last(drive, lba, status_port, base_port);
    return -3;
  }
  uint16_t* buf = (uint16_t*)buffer;
  for (int i = 0; i < 256; i++) buf[i] = inw(data_port);
  return 0;
}

// Setores por bloco do READ MULTIPLE em cada drive ATA: 0 ainda nao perguntei,
// -1 o drive recusou (le com READ SECTORS, um setor por DRQ).
#define ATA_MULT 16
static int8_t ata_mult[4];

static int ata_mult_setup(uint32_t drive, uint16_t base_port, uint8_t drive_bit) {
  uint16_t status_port = base_port + 7;
  if (ata_mult[drive]) return ata_mult[drive];
  ata_mult[drive] = -1;
  outb(base_port + 6, drive_bit);
  io_wait_400ns(status_port);
  if (ata_wait(status_port, 0x80, 0x00, 1000000, "disk_mult_bsy", drive, 0) < 0) return -1;
  outb(base_port + 2, ATA_MULT);
  outb(status_port, 0xC6); /* SET MULTIPLE MODE */
  io_wait_400ns(status_port);
  if (ata_wait(status_port, 0x80, 0x00, 1000000, "disk_mult", drive, 0) < 0) return -1;
  ata_mult[drive] = ATA_MULT;
  return ATA_MULT;
}

// Le count setores seguidos (1..256) num so comando ATA, em blocos (READ
// MULTIPLE) e com "rep insw": setor a setor e palavra a palavra, um arquivo
// grande levava minutos num emulador.
// O buffer fica no heap (acima de 1 MB) ou na janela baixa de disk_read_sector.
static int disk_read_sectors_locked(uint32_t drive, uint32_t lba, uint32_t count, void* buffer) {
  uint64_t buf_addr = (uint64_t)(uintptr_t)buffer;
  uint64_t bytes = (uint64_t)count * 512u;
  uint32_t s;
  if (buffer == 0 || count == 0 || count > 256) return -2;
  if (drive == DISK_NVME) return nvme_read(lba, count, buffer);
  if (DISK_IS_NVMEP(drive)) return nvmep_read(drive, lba, count, buffer);
  if (drive == DISK_USB) {
    for (s = 0; s < count; s++)
      if (xhci_disk_read(lba + s, (uint8_t*)buffer + s * 512u) != 0) return -3;
    return 0;
  }
  if (buf_addr < 0x100000u) {
    if (buf_addr < 0x60000u || buf_addr + bytes > 0x100000u) return -1;
    if (buf_addr < 0xA0000u && buf_addr + bytes > 0x90000u) return -1; /* nunca pilha */
  }
  if (lba + count > 0x10000000u) return -1; /* LBA28 */
  uint16_t base_port = (drive <= 1) ? 0x1F0 : 0x170;
  uint8_t drive_bit = (drive == 0 || drive == 2) ? 0xE0 : 0xF0;
  uint16_t status_port = base_port + 7;
  int mult;
  uint32_t blk;
  if (drive > 3) return -2;
  mult = count > 1 ? ata_mult_setup(drive, base_port, drive_bit) : -1;
  blk = mult > 0 ? (uint32_t)mult : 1u;
  outb(base_port + 6, drive_bit | ((lba >> 24) & 0x0F));
  io_wait_400ns(status_port);
  if (ata_wait(status_port, 0x80, 0x00, 1000000, "disk_rd_bsy", drive, lba) < 0) {
    ata_set_last(drive, lba, status_port, base_port);
    return -3;
  }
  outb(base_port + 2, (unsigned char)count); /* 0 = 256 */
  outb(base_port + 3, (unsigned char)lba);
  outb(base_port + 4, (unsigned char)(lba >> 8));
  outb(base_port + 5, (unsigned char)(lba >> 16));
  outb(status_port, mult > 0 ? 0xC4 : 0x20);
  for (s = 0; s < count; s += blk) {
    void* dst = (uint8_t*)buffer + s * 512u;
    uint64_t n = (count - s < blk ? count - s : blk) * 256u;
    if (s) io_wait_400ns(status_port);
    if (ata_wait(status_port, 0x88, 0x08, 1000000, "disk_rd_drq", drive, lba + s) < 0) {
      ata_set_last(drive, lba + s, status_port, base_port);
      return -3;
    }
    __asm__ volatile ("cld; rep insw" : "+D"(dst), "+c"(n) : "d"(base_port) : "memory");
  }
  return 0;
}

/* ---- Ramdisk (DISK_RAM, unidade Z:) --------------------------------------
 * Setores numa area de RAM: ler e gravar e so copiar memoria, sem desligar
 * interrupcoes. Fica de preferencia acima de 4 GB (hmalloc), que nenhum
 * programa x32 usa; sem ela, um pedaco menor da arena dos programas. */
static uint8_t* ram_base;
static uint32_t ram_secs;

uint32_t ramdisk_sectors(void) { return ram_secs; }

uint32_t ramdisk_init(uint64_t max_bytes) {
  static const uint32_t mb[] = {1023, 768, 512, 384, 256, 128, 64};
  uint32_t i;
  if (ram_base) return ram_secs;
  for (i = 0; i < sizeof(mb) / sizeof(mb[0]); i++) {
    uint64_t n = (uint64_t)mb[i] << 20;
    if (n > max_bytes) continue;
    if (hm_ready()) ram_base = (uint8_t*)hmalloc(n);
    if (!ram_base && n <= (64ull << 20) && um_ready()) ram_base = (uint8_t*)umalloc_owned((uint32_t)n, 0);
    if (ram_base) {
      ram_secs = (uint32_t)(n / 512u);
      break;
    }
  }
  return ram_secs;
}

static int ram_copy(uint32_t lba, uint32_t count, void* buffer, int write) {
  uint8_t* disk;
  uint64_t n;
  void* d;
  const void* s;
  if (!ram_base || !buffer || count == 0) return -2;
  if (lba >= ram_secs || count > ram_secs - lba) return -1;
  disk = ram_base + (uint64_t)lba * 512u;
  d = write ? (void*)disk : buffer;
  s = write ? (const void*)buffer : (const void*)disk;
  n = (uint64_t)count * 64u; /* 512 bytes = 64 quadwords */
  __asm__ volatile ("cld; rep movsq" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
  return 0;
}

void dstat_io(uint32_t drive, int write, uint32_t count);   /* disks/cmd_dstat.c */
int disk_read_sectors(uint32_t drive, uint32_t lba, uint32_t count, void* buffer) {
  uint64_t fl;
  int rc;
  if (drive == DISK_RAM) return ram_copy(lba, count, buffer, 0);
  dstat_io(drive, 0, count);
  __asm__ volatile ("pushfq; pop %0" : "=r"(fl));
  __asm__ volatile ("cli" ::: "memory");
  rc = disk_read_sectors_locked(drive, lba, count, buffer);
  if (fl & 0x200u) __asm__ volatile ("sti" ::: "memory");
  return rc;
}

/* NVMe tem trava propria (nvme.c lk_on): a transferencia pode sair do BKL */
static int disk_io_nobkl(uint32_t drive) {
  return (drive == DISK_NVME || DISK_IS_NVMEP(drive)) && kt_in_thread();
}
int disk_read_sectors_io(uint32_t drive, uint32_t lba, uint32_t count, void* buffer) {
  uint64_t fl;
  int rc, d;
  if (!disk_io_nobkl(drive)) return disk_read_sectors(drive, lba, count, buffer);
  dstat_io(drive, 0, count);          /* antes: com o BKL, o pid e o desta thread */
  d = kt_bkl_out_io();
  __asm__ volatile ("pushfq; pop %0" : "=r"(fl));
  __asm__ volatile ("cli" ::: "memory");
  rc = disk_read_sectors_locked(drive, lba, count, buffer);
  if (fl & 0x200u) __asm__ volatile ("sti" ::: "memory");
  kt_bkl_in_io(d);
  return rc;
}

int disk_read_sector(uint32_t drive, uint32_t lba, void* buffer) {
  uint64_t fl;
  int rc;
  if (drive == DISK_RAM) return ram_copy(lba, 1, buffer, 0);
  dstat_io(drive, 0, 1);
  __asm__ volatile ("pushfq; pop %0" : "=r"(fl));
  __asm__ volatile ("cli" ::: "memory");
  rc = disk_read_sector_locked(drive, lba, buffer);
  if (fl & 0x200u) __asm__ volatile ("sti" ::: "memory");
  return rc;
}

// Escreve um setor com interrupcoes desligadas (a publica salva/restaura IF).
// Retorna 0 sucesso; -1/-2/-3 falha.
static int disk_write_sector_locked(uint32_t drive, uint32_t lba, void* buffer) {
  TRACE_FUNC("disk_write");
  trace_event("disk_write_args", drive, lba, (uint32_t)buffer);
  if (buffer == 0) return -2;
  if (drive == DISK_USB) return xhci_disk_write(lba, buffer);
  if (drive == DISK_NVME) return nvme_write(lba, 1, buffer);
  if (DISK_IS_NVMEP(drive)) return -4;           /* particao de outro SSD: so leitura */
  if ((uint32_t)buffer < 0x1000u) return -1;
  uint32_t buf_addr = (uint32_t)buffer;
  if (buf_addr < 0x60000u || buf_addr + 512 > 0x100000u) return -1;
  if (buf_addr >= 0x90000u && buf_addr < 0xA0000u) return -1;
  uint16_t base_port = (drive <= 1) ? 0x1F0 : 0x170;
  uint8_t drive_bit = (drive == 0 || drive == 2) ? 0xE0 : 0xF0;
  uint16_t status_port = base_port + 7;
  uint16_t data_port = base_port;
  outb(base_port + 6, drive_bit | ((lba >> 24) & 0x0F));
  io_wait_400ns(status_port);
  if (ata_wait(status_port, 0x80, 0x00, 1000000, "disk_wr_bsy", drive, lba) < 0) {
    ata_set_last(drive, lba, status_port, base_port);
    return -3;
  }
  outb(base_port + 2, 1);
  outb(base_port + 3, (unsigned char)lba);
  outb(base_port + 4, (unsigned char)(lba >> 8));
  outb(base_port + 5, (unsigned char)(lba >> 16));
  outb(status_port, 0x30);
  if (ata_wait(status_port, 0x88, 0x08, 1000000, "disk_wr_drq", drive, lba) < 0) {
    ata_set_last(drive, lba, status_port, base_port);
    return -3;
  }
  uint16_t* buf = (uint16_t*)buffer;
  for (int i = 0; i < 256; i++) outw(data_port, buf[i]);
  if (ata_wait(status_port, 0x80, 0x00, 1000000, "disk_wr_done", drive, lba) < 0) {
    ata_set_last(drive, lba, status_port, base_port);
    return -3;
  }
  uint8_t final_status = inb(status_port);
  if (final_status & 0x01) {
    ata_set_last(drive, lba, status_port, base_port);
    return -3;
  }
  return 0;
}

// Grava count setores seguidos (1..256) num so comando, em blocos (WRITE
// MULTIPLE) e com "rep outsw". As mesmas regras de buffer de disk_read_sectors.
static int disk_write_sectors_locked(uint32_t drive, uint32_t lba, uint32_t count, const void* buffer) {
  uint64_t buf_addr = (uint64_t)(uintptr_t)buffer;
  uint64_t bytes = (uint64_t)count * 512u;
  uint32_t s;
  if (buffer == 0 || count == 0 || count > 256) return -2;
  if (drive == DISK_NVME) return nvme_write(lba, count, buffer);
  if (DISK_IS_NVMEP(drive)) return -4;           /* particao de outro SSD: so leitura */
  if (drive == DISK_USB) {
    for (s = 0; s < count; s++)
      if (xhci_disk_write(lba + s, (uint8_t*)buffer + s * 512u) != 0) return -3;
    return 0;
  }
  if (drive > 3) return -2;
  if (buf_addr < 0x100000u) {
    if (buf_addr < 0x60000u || buf_addr + bytes > 0x100000u) return -1;
    if (buf_addr < 0xA0000u && buf_addr + bytes > 0x90000u) return -1;
  }
  if (lba + count > 0x10000000u) return -1; /* LBA28 */
  uint16_t base_port = (drive <= 1) ? 0x1F0 : 0x170;
  uint8_t drive_bit = (drive == 0 || drive == 2) ? 0xE0 : 0xF0;
  uint16_t status_port = base_port + 7;
  int mult = count > 1 ? ata_mult_setup(drive, base_port, drive_bit) : -1;
  uint32_t blk = mult > 0 ? (uint32_t)mult : 1u;
  outb(base_port + 6, drive_bit | ((lba >> 24) & 0x0F));
  io_wait_400ns(status_port);
  if (ata_wait(status_port, 0x80, 0x00, 1000000, "disk_wr_bsy", drive, lba) < 0) {
    ata_set_last(drive, lba, status_port, base_port);
    return -3;
  }
  outb(base_port + 2, (unsigned char)count); /* 0 = 256 */
  outb(base_port + 3, (unsigned char)lba);
  outb(base_port + 4, (unsigned char)(lba >> 8));
  outb(base_port + 5, (unsigned char)(lba >> 16));
  outb(status_port, mult > 0 ? 0xC5 : 0x30);
  for (s = 0; s < count; s += blk) {
    const void* src = (const uint8_t*)buffer + s * 512u;
    uint64_t n = (count - s < blk ? count - s : blk) * 256u;
    if (s) io_wait_400ns(status_port);
    if (ata_wait(status_port, 0x88, 0x08, 1000000, "disk_wr_drq", drive, lba + s) < 0) {
      ata_set_last(drive, lba + s, status_port, base_port);
      return -3;
    }
    __asm__ volatile ("cld; rep outsw" : "+S"(src), "+c"(n) : "d"(base_port) : "memory");
  }
  io_wait_400ns(status_port);
  if (ata_wait(status_port, 0x80, 0x00, 1000000, "disk_wr_done", drive, lba) < 0) {
    ata_set_last(drive, lba, status_port, base_port);
    return -3;
  }
  if (inb(status_port) & 0x01) {
    ata_set_last(drive, lba, status_port, base_port);
    return -3;
  }
  return 0;
}

int disk_write_sectors(uint32_t drive, uint32_t lba, uint32_t count, const void* buffer) {
  uint64_t fl;
  int rc;
  if (drive == DISK_RAM) return ram_copy(lba, count, (void*)buffer, 1);
  dstat_io(drive, 1, count);
  __asm__ volatile ("pushfq; pop %0" : "=r"(fl));
  __asm__ volatile ("cli" ::: "memory");
  rc = disk_write_sectors_locked(drive, lba, count, buffer);
  if (fl & 0x200u) __asm__ volatile ("sti" ::: "memory");
  return rc;
}

int disk_write_sectors_io(uint32_t drive, uint32_t lba, uint32_t count, const void* buffer) {
  uint64_t fl;
  int rc, d;
  if (!disk_io_nobkl(drive)) return disk_write_sectors(drive, lba, count, buffer);
  dstat_io(drive, 1, count);
  d = kt_bkl_out_io();
  __asm__ volatile ("pushfq; pop %0" : "=r"(fl));
  __asm__ volatile ("cli" ::: "memory");
  rc = disk_write_sectors_locked(drive, lba, count, buffer);
  if (fl & 0x200u) __asm__ volatile ("sti" ::: "memory");
  kt_bkl_in_io(d);
  return rc;
}

int disk_write_sector(uint32_t drive, uint32_t lba, void* buffer) {
  uint64_t fl;
  int rc;
  if (drive == DISK_RAM) return ram_copy(lba, 1, buffer, 1);
  dstat_io(drive, 1, 1);
  __asm__ volatile ("pushfq; pop %0" : "=r"(fl));
  __asm__ volatile ("cli" ::: "memory");
  rc = disk_write_sector_locked(drive, lba, buffer);
  if (fl & 0x200u) __asm__ volatile ("sti" ::: "memory");
  return rc;
}

void vga_put_at(int r, int c, unsigned char ch) {
  if (r < 0 || r >= 25 || c < 0 || c >= 80) return;
  if (ch < 32) ch = '.';
  VGA[r * 80 + c] = (uint16_t)(uint8_t)ch | (uint16_t)(0x07u << 8);
}

/* Cursor do hardware em (r, c), seja qual for a tarefa (vt.c). */
void con_cursor_at(int r, int c) {
  int pos = r * 80 + c;
  if (fbcon_active()) {
    fbcon_cursor(pos);
    return;
  }
  outb(0x3D4, 0x0F);
  outb(0x3D5, (unsigned char)(pos & 0xFF));
  outb(0x3D4, 0x0E);
  outb(0x3D5, (unsigned char)((pos >> 8) & 0xFF));
}

/* Ao fundo, a tela e uma copia: o cursor de verdade e de outra tela. */
void update_cursor(void) {
  if (vt_bg()) return;
  con_cursor_at(row, col);
}

/* Posiciona cursor em (r, c) para atualizar área fixa na tela */
void goto_xy(int r, int c) {
  if (r < 0 || r >= 25 || c < 0 || c >= 80) return;
  row = r;
  col = c;
  update_cursor();
}

// Faz scroll da tela para cima (move todas as linhas uma posição para cima)
static void scroll_screen(void) {
  // Move todas as linhas 1-24 para 0-23
  for (int i = 0; i < 24; i++) {
    for (int j = 0; j < 80; j++) {
      VGA[i * 80 + j] = VGA[(i + 1) * 80 + j];
    }
  }
  // Limpa a última linha (linha 24)
  for (int j = 0; j < 80; j++) {
    VGA[24 * 80 + j] = (uint16_t)0x0720; // space
  }
  // Mantém cursor na última linha
  row = 24;
}

static void (*shell_out_fn)(char c);

void shell_set_out(void (*fn)(char c)) { shell_out_fn = fn; }
void (*shell_get_out(void))(char c) { return shell_out_fn; }

static int (*shell_exec_fn)(const char* path, int argc, char** argv);

void shell_set_exec(int (*fn)(const char* path, int argc, char** argv)) { shell_exec_fn = fn; }

static int (*shell_screen_fn)(int (*cmd)(int, char**), int argc, char** argv);

void shell_set_screen_exec(int (*fn)(int (*cmd)(int, char**), int argc, char** argv)) {
  shell_screen_fn = fn;
}

int (*shell_get_screen_exec(void))(int (*cmd)(int, char**), int argc, char** argv) {
  return shell_screen_fn;
}

static void (*shell_flush_fn)(void);

void shell_set_flush(void (*fn)(void)) { shell_flush_fn = fn; }

static int pipe_on;

void con_state_save(struct con_state* s) {
  s->row = row;
  s->col = col;
  s->out = shell_out_fn;
  s->exec = shell_exec_fn;
  s->flush = shell_flush_fn;
  s->pipe_on = pipe_on;
}

void con_state_load(const struct con_state* s) {
  row = s->row;
  col = s->col;
  shell_out_fn = s->out;
  shell_exec_fn = s->exec;
  shell_flush_fn = s->flush;
  pipe_on = s->pipe_on;
}

/* Ctrl+C nos comandos do prompt (dir, type, ...): eles nao chamam o teclado,
 * entao o putc olha a porta de vez em quando. Depois do ^C a saida e
 * descartada e shell_break() diz 1 ate o comando voltar. */
extern uint32_t mod_depth;
static int brk_depth;   /* comandos internos rodando (pipe e > aninham) */
static int brk_hit;
static int brk_in;
static unsigned brk_tick;

/* ---------- cores ANSI no console ----------
 * ESC [ n ; n ... m (SGR), o que o git status colorido e os programas do
 * Linux mandam: 0 volta ao padrao, 1 claro, 22 normal, 30-37 e 90-97 frente,
 * 40-47 e 100-107 fundo, 39/49 padrao. Outras sequencias ESC [ ... letra sao
 * engolidas (antes viravam lixo na tela). A janela do Command (visual.c)
 * usa o mesmo leitor. fg/bg guardam cor + 1 (0 = padrao da tela). */
static const unsigned char sgr_vga[8] = {0, 4, 2, 6, 1, 5, 3, 7};   /* ANSI -> VGA */

int sgr_feed(struct sgr* s, unsigned char ch) {
  int i, n;
  if (s->st == 0) {
    if (ch != 27) return 0;
    s->st = 1;
    return 1;
  }
  if (s->st == 1) {
    s->st = ch == '[' ? 2 : 0;
    s->np = 0;
    s->par[0] = 0;
    return 1;
  }
  if (ch >= '0' && ch <= '9') {
    if (s->par[s->np] < 10000) s->par[s->np] = s->par[s->np] * 10 + (ch - '0');
    return 1;
  }
  if (ch == ';') {
    if (s->np < SGR_PARS - 1) s->par[++s->np] = 0;
    return 1;
  }
  if (ch == '?' || ch == ' ') return 1;
  s->st = 0;
  if (ch != 'm') return 1;
  n = s->np + 1;
  for (i = 0; i < n; i++) {
    int p = s->par[i];
    if (p == 0) {
      s->fg = s->bg = 0;
      s->bright = 0;
    } else if (p == 1) {
      s->bright = 1;
      if (s->fg >= 1 && s->fg <= 8) s->fg += 8;
    } else if (p == 22) {
      s->bright = 0;
      if (s->fg > 8) s->fg -= 8;
    } else if (p >= 30 && p <= 37) {
      s->fg = sgr_vga[p - 30] + (s->bright ? 8 : 0) + 1;
    } else if (p == 39) {
      s->fg = 0;
    } else if (p >= 40 && p <= 47) {
      s->bg = sgr_vga[p - 40] + 1;
    } else if (p == 49) {
      s->bg = 0;
    } else if (p >= 90 && p <= 97) {
      s->fg = sgr_vga[p - 90] + 8 + 1;
    } else if (p >= 100 && p <= 107) {
      s->bg = sgr_vga[p - 100] + 8 + 1;
    }
  }
  return 1;
}

/* atributo VGA (fundo << 4 | frente) com o padrao def onde nao ha cor */
unsigned char sgr_attr(const struct sgr* s, unsigned char def) {
  unsigned char fg = s->fg ? (unsigned char)(s->fg - 1) : (unsigned char)(def & 15);
  unsigned char bg = s->bg ? (unsigned char)(s->bg - 1) : (unsigned char)(def >> 4);
  return (unsigned char)((bg << 4) | fg);
}

/* 1 se ha cor diferente do padrao */
int sgr_colored(const struct sgr* s) { return s->fg || s->bg; }

static struct sgr con_sgr;   /* tela de texto do DOS */

void putc(char c) {
  if (brk_depth && !mod_depth) {
    if (!brk_in && (++brk_tick & 63) == 0) shell_break();
    if (brk_hit) return;
  }
  vt_out_tick();
  if (shell_out_fn) {
    shell_out_fn(c);
    return;
  }
  if (sgr_feed(&con_sgr, (unsigned char)c)) return;
  if (c == '\n') {
    row++; 
    col = 0; 
    if (row >= 25) { 
      scroll_screen();
    }
    update_cursor();
    return; 
  }
  if (c == '\r') { 
    col = 0; 
    update_cursor();
    return; 
  }
  if (c == '\b') {
    // Backspace: move cursor para trás
    if (col > 0) {
      col--;
    } else if (row > 0) {
      row--;
      col = 79;
    }
    // Apaga o caractere na posição atual
    VGA[row * 80 + col] = (uint16_t)0x0720; // space
    update_cursor();
    return;
  }
  VGA[row * 80 + col] = (uint16_t)(uint8_t)c | (uint16_t)((uint16_t)sgr_attr(&con_sgr, 0x07) << 8);
  col++;
  if (col >= 80) { 
    col = 0; 
    row++; 
    if (row >= 25) {
      scroll_screen();
    }
  }
  update_cursor();
}

void puts_k(const char* s) { while (*s) putc(*s++); }

/* Copia from para to em blocos de ate bufsz bytes (file_read_at e
 * file_write_at): o SERIAL.LOG da gravacao incremental chega a 6 MB, mais que
 * qualquer buffer do kernel. Devolve quantos bytes foram copiados (< total =
 * parou no meio) ou -1 se nem o primeiro bloco foi gravado. */
static int slog_copy(const char* from, const char* to, char* buf, int bufsz, int total) {
  uint32_t off = 0;
  while ((int)off < total) {
    int want = total - (int)off, k;
    if (want > bufsz) want = bufsz;
    k = file_read_at(from, off, buf, want);
    if (k <= 0) break;
    if (off == 0) {
      if (file_save(to, buf, k) < 0) return -1;
    } else if (file_write_at(to, off, buf, k, ~0u) != 0) {
      break;
    }
    off += (uint32_t)k;
  }
  return (int)off;
}

/* Historico do log serial: o SERIAL.LOG do boot anterior vai tambem para
 * D:\LOG\SERIAL\AAAAMMDD-HHMMSS.LOG, com a data e a hora daquele boot, tiradas
 * da linha "[ver] AAAA-MM-DD hh:mm:ss" do comeco do log (log, n bytes). O
 * arquivo inteiro (from, total bytes; ate 6 MB) e copiado em blocos pelo buf:
 * antes ia so o que cabia no buffer (1,2 MB) e o fim, onde esta a falha,
 * sumia (Ctrl+Alt+Del de 16/12/2026 14:44: o log parava as 12:10). Um
 * arquivo por boot; ficam os SLH_KEEP mais novos. Sem a linha [ver] (log
 * cortado, relogio sem data) o nome e SEMDATA.LOG, que o proximo assim
 * sobrescreve. */
#define SLH_KEEP 60
int file_list_long(const char* path, char* out, int max);
static void serial_log_history(const char* log, int n, const char* from, int total, char* buf, int bufsz) {
  static const char dir[] = "D:\\LOG\\SERIAL";
  static char lista[8192];
  char path[64], nome[24];
  int i, k, p = 0, len;
  nome[0] = 0;
  for (i = 0; i + 26 <= n; i++) {
    const char* s = log + i;
    if (s[0] != '[' || s[1] != 'v' || s[2] != 'e' || s[3] != 'r' || s[4] != ']' || s[5] != ' ') continue;
    s += 6;                              /* AAAA-MM-DD hh:mm:ss */
    if (s[4] != '-' || s[7] != '-' || s[10] != ' ' || s[13] != ':' || s[16] != ':') continue;
    for (k = 0; k < 19; k++) {
      if (k == 4 || k == 7 || k == 13 || k == 16) continue;
      if (k == 10) { nome[p++] = '-'; continue; }
      if (s[k] < '0' || s[k] > '9') break;
      nome[p++] = s[k];
    }
    if (k == 19) break;
    p = 0;
  }
  nome[p] = 0;
  if (p != 15) {
    static const char sem[] = "SEMDATA";
    for (p = 0; sem[p]; p++) nome[p] = sem[p];
    nome[p] = 0;
  }
  (void)drives_mkdir(dir);
  for (len = 0; dir[len]; len++) path[len] = dir[len];
  path[len++] = '\\';
  for (k = 0; nome[k]; k++) path[len++] = nome[k];
  path[len++] = '.'; path[len++] = 'L'; path[len++] = 'O'; path[len++] = 'G';
  path[len] = 0;
  /* daqui em diante log pode ser o proprio buf: o nome ja foi tirado dele */
  if ((from && total > 0) ? slog_copy(from, path, buf, bufsz, total) < 0 : file_save(path, log, n) < 0) {
    serial_puts("[serial] historico: nao gravou ");
    serial_puts(path);
    serial_puts("\n");
    return;
  }
  serial_puts("[serial] log do boot anterior guardado em ");
  serial_puts(path);
  serial_puts("\n");
  /* os mais velhos saem: os nomes sao datas, o menor e o mais antigo
   * (no maximo 8 por boot, para nao segurar o disco aqui) */
  for (k = 0; k < 8; k++) {
    int total = 0, best = -1, bl = 0, a, b;
    int sz = file_list_long(dir, lista, (int)sizeof(lista));
    if (sz <= 0) break;
    for (a = 0; a < sz; a = b + 1) {
      int j;
      for (b = a; b < sz && lista[b] != '\n'; b++) { }
      /* so os nossos: 8 digitos, '-', 6 digitos, ".LOG" */
      if (b - a != 19 || lista[a + 8] != '-' || lista[a + 15] != '.') continue;
      for (j = 0; j < 15; j++)
        if (j != 8 && (lista[a + j] < '0' || lista[a + j] > '9')) break;
      if (j < 15) continue;
      total++;
      if (best < 0) { best = a; bl = b - a; continue; }
      for (j = 0; j < 15 && lista[a + j] == lista[best + j]; j++) { }
      if (j < 15 && lista[a + j] < lista[best + j]) { best = a; bl = b - a; }
    }
    if (total <= SLH_KEEP || best < 0) break;
    for (len = 0; dir[len]; len++) path[len] = dir[len];
    path[len++] = '\\';
    for (a = 0; a < bl; a++) path[len++] = lista[best + a];
    path[len] = 0;
    if (drives_del(path) < 0) break;
  }
}

/* Grava o log da COM1 deste boot em D:\LOG\SERIAL.LOG (sobrescreve). O PC
 * real nao tem serial: o diagnostico (USB, NVMe, rede) vem por aqui, e o
 * Windows le o arquivo no E:. Chamado no fim do boot e pelo MOUSE e pelo USB. */
#define SLOG_FILE_MAX (6u * 1024u * 1024u)
int serial_log_save(void) {
  extern uint32_t serial_log_tail(char* out, uint32_t max, uint32_t* skipped);
  /* cabeca + marca + final, num buffer fixo: na hora da falha (o motivo de
   * gravar) a arena baixa pode estar sem memoria */
  static const char mark[] = "\n\n===== [serial] fim do comeco do boot; a seguir o ultimo 1 MB do log =====\n\n";
  static char out[192u * 1024u + sizeof(mark) + 1024u * 1024u];
  uint32_t n, t, skipped = 0;
  const char* s = serial_log(&n);
  static int old_done;
  static uint32_t saved_total = 0xFFFFFFFFu;
  extern uint32_t serial_log_total(void);
  extern uint32_t serial_log_from(uint32_t from, char* out, uint32_t max);
  /* Gravacao incremental: depois de uma gravacao inteira com a cabeca cheia
   * (192 KB) e a marca, so o que entrou no anel desde entao vai para o fim do
   * arquivo (file_write_at). Antes cada gravacao reescrevia ate 1,2 MB com o
   * BKL, e por isso o termico so gravava a cada 300 s: o sync flood de
   * 16/12/2026 01:58 levou os ultimos 5 minutos do log. Passando de
   * SLOG_FILE_MAX, volta a gravacao inteira (cabeca + ultimo 1 MB). */
  static uint32_t inc_pos, inc_size;
  static int inc_ok;
  uint32_t total = serial_log_total(), k;
  int rc;
  if (!drives_is_mounted('D')) return -1;
  /* Nada novo desde a ultima gravacao: nao regrava (eram ate 1,2 MB por vez,
   * com o BKL, so para repetir o mesmo arquivo). */
  if (total == saved_total) return 0;
  if (inc_ok) {
    k = serial_log_from(inc_pos, out, 1024u * 1024u);
    if (k != ~0u && inc_size + k <= SLOG_FILE_MAX) {
      if (!k || file_write_at("D:\\LOG\\SERIAL.LOG", inc_size, out, (int)k, ~0u) == 0) {
        inc_pos += k;
        inc_size += k;
        saved_total = total;
        return 0;
      }
    }
    inc_ok = 0;   /* o anel passou do ponto, o arquivo cresceu demais ou erro */
  }
  saved_total = total;
  (void)drives_mkdir("D:\\LOG");
  /* Primeira gravacao deste boot: o log do boot anterior vira SERIAL.OLD.
   * Sem isto um reboot apagava o que aconteceu antes dele (o Explorer que
   * nao abriu na build 36 sumiu assim). */
  if (!old_done) {
    /* Inteiro: com a gravacao incremental o SERIAL.LOG passa de 1,2 MB (ate
     * SLOG_FILE_MAX), e o file_load no out guardava so o comeco; o fim, com a
     * hora da falha, nunca chegava ao SERIAL.OLD. Agora o arquivo e renomeado
     * (ou, se a unidade nao renomeia, copiado em blocos); o out carrega so o
     * comeco, para o nome do historico. */
    static const char lg[] = "D:\\LOG\\SERIAL.LOG", od[] = "D:\\LOG\\SERIAL.OLD";
    int sz = file_size(lg);
    /* a linha [ver] fica nos primeiros ~12 KB: 192 KB sobram, e o resto do
     * out serve de buffer da copia */
    int k = sz > 0 ? file_read_at(lg, 0, out, sz < (int)(192u * 1024u) ? sz : (int)(192u * 1024u)) : 0;
    old_done = 1;
    if (k > 0) {
      const char* src = od;
      (void)drives_del(od);
      if (drives_rename(lg, od) != 0) {
        if (slog_copy(lg, od, out + k, (int)sizeof(out) - k, sz) < sz)
          serial_puts("[serial] SERIAL.OLD: copia incompleta\n");
        src = lg;   /* o SERIAL.LOG ainda existe; o file_save abaixo o refaz */
      }
      serial_log_history(out, k, src, sz, out, (int)sizeof(out));
    }
  }
  for (t = 0; t < n; t++) out[t] = s[t];
  t = serial_log_tail(out + n + sizeof(mark) - 1, 1024u * 1024u, &skipped);
  if (t) {
    { uint32_t k; for (k = 0; k + 1 < sizeof(mark); k++) out[n + k] = mark[k]; }
    t += (uint32_t)sizeof(mark) - 1;
  }
  rc = file_save("D:\\LOG\\SERIAL.LOG", out, (int)(n + t));
  /* A proxima pode ser incremental se a cabeca ja estava cheia e a marca foi
   * gravada: o anel no arquivo vai de skipped ate skipped + (t - marca). */
  inc_ok = rc == 0 && n >= 192u * 1024u && t > 0;
  if (inc_ok) {
    inc_pos = skipped + t - ((uint32_t)sizeof(mark) - 1u);
    inc_size = n + t;
  }
  return rc;
}

/* Log para debug de fdisk (partition.c chama) */
void fdisk_log(const char* s) { puts_k(s); }

void clear_line_from_cursor(void) {
  // Limpa da posição atual até o fim da linha
  int start_col = col;
  for (int i = start_col; i < 80; i++) {
    VGA[row * 80 + i] = (uint16_t)0x0720; // space
  }
  fbcon_sync();
}

static void erase_chars(int count) {
  // Apaga 'count' caracteres da posição atual, movendo cursor para trás
  for (int i = 0; i < count; i++) {
    if (col > 0) {
      col--;
    } else if (row > 0) {
      row--;
      col = 79;
    }
    VGA[row * 80 + col] = (uint16_t)0x0720; // space
  }
  update_cursor();
}

void clear_screen(void) {
  if (shell_out_fn) {
    shell_out_fn('\f');
    return;
  }
  for (int i = 0; i < 80 * 25; i++) {
    VGA[i] = (uint16_t)0x0720; // space character with gray-on-black attribute
  }
  row = 0;
  col = 0;
  update_cursor();
}

// Shift, AltGr, Caps Lock e o layout (keyb br|us) ficam em keymap.c
// Scancodes para setas (extended keys)
#define SCANCODE_UP    0x48
#define SCANCODE_DOWN  0x50
#define SCANCODE_LEFT  0x4B
#define SCANCODE_RIGHT 0x4D
#define SCANCODE_PGUP  0x49
#define SCANCODE_PGDN  0x51
#define SCANCODE_ESC   0x01

/* Ctrl+C e regra do kernel: um programa DOS (.EXE fora do WIN) e encerrado
 * quando chama o console (k_putc, k_getc, ...) ou o relogio. Sem IRQ de
 * teclado, um laco que nunca chama o kernel nao tem como ser parado.
 * Scancodes lidos por con_break_poll ficam aqui ate get_char pedi-los;
 * eles ja passaram por kbd_watch. */
#define KB_PEND 32
static unsigned char kb_pend[KB_PEND];
static int kb_head, kb_tail;
void mod_exit(int code);

static int break_applies(void) {
  if (kt_in_thread()) return 0;   /* Ctrl+C e do programa principal */
  return mod_depth > 0 && !win_screen_size(0, 0);
}

static void break_fire(void) {
  if (!break_applies()) return;
  /* Ctrl+C do boot: vale para cada programa da cadeia (BAT.EXE e o que ele
   * abriu), nao so para o primeiro que olhar. */
  if (!kbd_break_take() && !kbd_boot_break()) return;
  kb_head = kb_tail = 0;
  serial_puts("[break] Ctrl+C\n");
  puts_k("^C\n");
  mod_exit(MOD_EXIT_BREAK);
}

/* Ctrl+F1..F12 durante uma espera de rede: a tela troca na hora e a
 * operacao fica suspensa com esta tela. Fora do get_key (que ja trata as
 * teclas), este e o ponto que le o teclado enquanto um .EXE espera a API. */
static int break_hotkey(unsigned char sc) {
  int to;
  if (sc & 0x80) return 0;
  if (!kbd_ctrl_down()) return 0;
  to = vt_hotkey(sc);
  if (to < 0) return 0;
  vt_select(to);
  return 1;
}

void con_break_poll(void) {
  uint8_t sc;
  if (!break_applies() || vt_bg()) return;
  /* So a fila do teclado: os bytes do mouse ficam na fila deles.
   * kbd_watch ja viu cada byte (na IRQ1 ou em ps2in_pump). */
  while (ps2in_kbd_hw(&sc, 0)) {
    if (break_hotkey(sc)) continue;
    if (((kb_head + 1) % KB_PEND) != kb_tail) {
      kb_pend[kb_head] = sc;
      kb_head = (kb_head + 1) % KB_PEND;
    }
  }
  break_fire();
}

int shell_break(void) {
  uint8_t sc;
  if (brk_hit) return 1;
  /* Ctrl+C do boot: tambem para o comando interno chamado pelo BAT.EXE
   * (mod_depth > 0), que o Ctrl+C comum nao alcanca. */
  if (brk_depth && !brk_in && kbd_boot_break()) {
    brk_hit = 1;
    return 1;
  }
  if (!brk_depth || mod_depth || brk_in) return 0;
  brk_in = 1;
  if (!vt_bg()) {
    /* Como con_break_poll: o resto fica para get_char (digitar adiante). */
    while (ps2in_kbd_hw(&sc, 0)) {
      if (break_hotkey(sc)) continue;
      if (((kb_head + 1) % KB_PEND) != kb_tail) {
        kb_pend[kb_head] = sc;
        kb_head = (kb_head + 1) % KB_PEND;
      }
    }
  }
  if (kbd_break_take()) {
    kb_head = kb_tail = 0;
    serial_puts("[break] Ctrl+C (comando)\n");
    puts_k("^C\n");
    brk_hit = 1;
  }
  brk_in = 0;
  return brk_hit;
}

/* LIMPA: a tela 1 nova nao volta pelo run_builtin das tarefas largadas (o
 * WIN que estava aberto, comandos no meio). Sem isto o brk_depth ficava > 0 e
 * um brk_hit = 1 de antes calava o putc de todas as telas para sempre. */
void shell_break_reset(void) {
  brk_depth = 0;
  brk_hit = 0;
  brk_in = 0;
  kbd_break_arm(0);
  kbd_break_take();
}

/* Roda um comando interno com Ctrl+C valendo. */
static int run_builtin(int (*fn)(int, char**), int argc, char** argv) {
  int rc;
  /* O WIN fica aberto horas: dentro do brk_depth, um Ctrl+C no desktop (copiar
   * no Notepad, 01/12/2026 15:40) virava brk_hit = 1 e o putc descartava toda
   * a saida (janelas Command, API, telas de texto) ate o WIN fechar. Os
   * comandos rodados nas janelas Command contam sozinhos. */
  if (fn == cmd_win) {
    kbd_boot_phase(0);   /* WIN aberto: o boot acabou, Ctrl+C e tecla comum */
    return fn(argc, argv);
  }
  if (brk_depth++ == 0) {
    brk_hit = 0;
    kbd_break_take();   /* Ctrl+C antigo nao para o novo */
    kbd_break_arm(1);
  }
  rc = fn(argc, argv);
  if (--brk_depth == 0) {
    kbd_break_arm(0);
    kbd_break_take();
    if (brk_hit) {
      rc = 1;
      brk_hit = 0;
    }
    /* No WIN a janela le a porta direto: tecla guardada aqui ficaria velha. */
    if (win_screen_size(0, 0)) kb_head = kb_tail = 0;
  }
  return rc;
}

/* Proximo scancode: primeiro os guardados, depois a porta. 0 se nao ha. */
static int kb_read(unsigned char* sc) {
  uint8_t b;
  if (kb_head != kb_tail) {
    *sc = kb_pend[kb_tail];
    kb_tail = (kb_tail + 1) % KB_PEND;
    return 1;
  }
  if (!ps2in_kbd(&b, 0))
    return 0;
  *sc = b;
  return 1;
}

/* wait = 0: nao espera; devolve 0 se nao ha tecla pronta. */
/* tick+1 do ultimo get_key(0) sem tecla: um sched_yield logo depois e um
 * programa esperando tecla em laco (k_trygetc + k_yield, como o TOP). */
static uint32_t key_poll_t;
int shell_key_polling(void) {
  uint32_t t = key_poll_t;
  key_poll_t = 0;
  return t && (uint32_t)irq_ticks() + 1u - t <= 1u;
}

/* E0 lido e o byte seguinte ainda nao chegou: ele vem em outra IRQ1 e a
 * fila do ps2in e memoria, entao a espera curta abaixo acaba antes. A
 * proxima chamada trata o byte como tecla estendida (como o kbd_e0 do WIN).
 * Sem isso o PrintScreen (E0 2A E0 37) das telas de texto virava o '*' do
 * teclado numerico e nao salvava o PNG. */
static int kb_e0_pend;

static int get_key(int wait) {
  unsigned char sc;

  if (shell_flush_fn) shell_flush_fn();

  /* Tecla que sobrou de acento sem combinacao (~ e x -> ~ depois x). */
  {
    int p = keymap_pending();
    if (p) return p;
  }

  /* Polling puro. Sem hlt e sem IRQ0: o timer no vetor 8 (antes do remap)
   * caia no handler de #DF e o iret executava lixo em 0x9FC00 (#UD). */
  for (;;) {
    /* O teclado e da tela visivel. Ao fundo, cede a vez. */
    if (vt_bg()) {
      cpu_idle(wait ? 1 : 0);
      if (wait) vt_yield(1);
      else vt_yield_poll();
      if (!wait) { cpu_idle(0); return 0; }
      continue;
    }
    net_poll();
    if (!kb_read(&sc)) {
      if (!wait) {
        cpu_idle(0);
        key_poll_t = (uint32_t)irq_ticks() + 1u;
        return 0;
      }
      kt_bkl_breathe();
      cpu_idle(1);
      vt_idle();
      /* Em vez de girar: empresta a CPU0 as threads ou para em hlt ate o
       * proximo tick (1 ms) ou IRQ. Sem o escalonador (kt_up) volta logo. */
      cpu_idle(0);
      kt_world_idle(1);
      continue;
    }
    cpu_idle(0);
    break_fire();
    if (sc == 0xFA || sc == 0xFE) {
      if (!wait) return 0;
      continue;
    }
    /* Ctrl+F1..F12 trocam de tela; Ctrl+F7 vai ao WIN. */
    if (!kb_e0_pend && sc != 0xE0 && kbd_ctrl_down() && vt_hotkey(sc) >= 0) {
      vt_select(vt_hotkey(sc));
      if (!wait) return 0;
      continue;
    }
    break;
  }

  /* Tabela propria. Um if/switch denso o gcc vira jmp [reg*4]
   * e um buraco dessa tabela executa INT3 (#BP). */
  static const uint16_t ext_keys[256] = {
    [0x48] = KEY_UP,
    [0x50] = KEY_DOWN,
    [0x4B] = KEY_LEFT,
    [0x4D] = KEY_RIGHT,
    [0x49] = KEY_PGUP,
    [0x51] = KEY_PGDN,
    [0x47] = KEY_HOME,
    [0x4F] = KEY_END,
    [0x53] = KEY_DEL,
    [0x52] = KEY_INS,
  };

  if (sc == 0xE0 || kb_e0_pend) {
    if (sc == 0xE0) {
      int n = 100000;
      int got;
      while (!(got = kb_read(&sc)) && --n > 0) { }
      if (!got) {
        kb_e0_pend = 1;
        return 0;
      }
      break_fire();
    }
    kb_e0_pend = 0;
    if (sc & 0x80) return 0;
    /* PrintScreen (E0 2A E0 37): a tela de texto vira PNG, como no WIN.
     * Nenhum programa recebe a tecla. */
    if (sc == 0x37) {
      prtscr_text_save(0, 0);
      return 0;
    }
    {
      int c = keymap_ext_char(sc);
      if (c) return c;
    }
    return ext_keys[sc];
  }

  if (sc & 0x80)
    return 0;
  if (sc == 0x54) {   /* Alt+PrintScreen (SysRq) */
    prtscr_text_save(0, 0);
    return 0;
  }
  if (keymap_kp_nav(sc)) return ext_keys[sc];
  if (sc >= 0x3B && sc <= 0x44) return KEY_F(sc - 0x3A);
  if (sc == 0x57 || sc == 0x58) return KEY_F(sc - 0x57 + 11);
  {
    int c = keymap_char(sc);
    /* Teclado cru (terminal do WSL): Ctrl+letra = 1..26, Ctrl+[ \ ] = 27..29 */
    if (c && c < 0x80 && kbd_raw() && kbd_ctrl_down()) {
      int l = c | 0x20;
      if (l >= 'a' && l <= 'z') return l & 0x1F;
      if (c == '[') return 0x1B;
      if (c == '\\') return 0x1C;
      if (c == ']') return 0x1D;
    }
    return c;
  }
}

static int get_char(void) {
  return get_key(1);
}

int shell_get_char(void) {
  return get_char();
}

int shell_try_char(void) {
  return get_key(0);
}

void pause(void) {
  puts_k("Press any key to continue...\n");
  while (get_char() == 0) { }
}

// Histórico de comandos
#define MAX_HISTORY 32
/* HIST_LEN (shell.h): era 128 e a seta para cima trazia o comando colado cortado */
char history[MAX_HISTORY][HIST_LEN];
int history_count = 0;
static int history_index = -1; // -1 significa que não está navegando no histórico

static void add_to_history(const char* cmd) {
  if (!cmd || cmd[0] == '\0') return;
  if (history_count < 0 || history_count > MAX_HISTORY)
    history_count = 0;

  // Não adiciona se for o mesmo comando do último
  if (history_count > 0 && strcmp(history[history_count - 1], cmd) == 0) {
    return;
  }
  
  // Move histórico para frente se estiver cheio
  if (history_count >= MAX_HISTORY) {
    for (int i = 0; i < MAX_HISTORY - 1; i++) {
      int j = 0;
      while (history[i][j] = history[i+1][j]) j++;
    }
    history_count = MAX_HISTORY - 1;
  }
  
  // Adiciona novo comando
  /* linha maior que a entrada (SET longo pelo /exec): corta, nao transborda
   * para last_ata_* / mem_file_count logo depois do vetor */
  int i = 0;
  while (cmd[i] != '\0' && i < (int)sizeof(history[0]) - 1) {
    history[history_count][i] = cmd[i];
    i++;
  }
  history[history_count][i] = '\0';
  history_count++;
}

// Carrega histórico do arquivo history.log
static void load_history_from_file(void) {
  const struct file_entry* file = find_file("history.log");
  if (!file) {
    return; // Arquivo não encontrado, não faz nada
  }
  
  // Processa linha por linha
  const char* content = file->content;
  uint32_t size = file->size;
  char line[HIST_LEN];
  int line_pos = 0;
  
  for (uint32_t i = 0; i < size && line_pos < HIST_LEN - 1; i++) {
    char c = content[i];
    
    if (c == '\n' || c == '\r') {
      // Fim da linha, adiciona ao histórico
      if (line_pos > 0) {
        line[line_pos] = '\0';
        add_to_history(line);
        line_pos = 0;
      }
      // Pula \r\n
      if (c == '\r' && i + 1 < size && content[i + 1] == '\n') {
        i++;
      }
    } else if (c != '\0') {
      // Adiciona caractere à linha
      line[line_pos++] = c;
    }
  }
  
  // Adiciona última linha se não terminou com \n
  if (line_pos > 0) {
    line[line_pos] = '\0';
    add_to_history(line);
  }
}

static unsigned char fold_ch(unsigned char c) {
  if (c >= 'A' && c <= 'Z') return (unsigned char)(c - 'A' + 'a');
  return c;
}

static int starts_with(const char* name, const char* prefix) {
  int i = 0;
  if (!name || !prefix) return 0;
  while (prefix[i]) {
    if (!name[i]) return 0;
    if (fold_ch((unsigned char)name[i]) != fold_ch((unsigned char)prefix[i]))
      return 0;
    i++;
  }
  return 1;
}

/* Tab: candidatos do ultimo token. dir=1 e pasta (mostra e completa com \). */
#define TAB_ITEMS 8192   /* 360 KB por um instante: pasta cheia completa tambem */
#define TAB_HITS  128
struct tab_hit {
  char name[32];
  uint8_t dir;
};

static int add_hit(struct tab_hit* hits, int nh, const char* name, int dir) {
  int i;
  int k = 0;
  if (!name || !name[0] || nh >= TAB_HITS) return nh;
  for (i = 0; i < nh; i++) {
    if (name_eq(hits[i].name, name)) return nh;
  }
  while (name[k] && k < 31) {
    hits[nh].name[k] = name[k];
    k++;
  }
  hits[nh].name[k] = '\0';
  hits[nh].dir = (uint8_t)dir;
  return nh + 1;
}

static int hit_less(const struct tab_hit* a, const struct tab_hit* b) {
  int k = 0;
  if (a->dir != b->dir) return a->dir > b->dir;   /* pastas primeiro */
  while (a->name[k] && fold_ch((unsigned char)a->name[k]) ==
                       fold_ch((unsigned char)b->name[k]))
    k++;
  return fold_ch((unsigned char)a->name[k]) < fold_ch((unsigned char)b->name[k]);
}

/* A lista em colunas, como o dir /w, e o prompt com a linha de novo. */
/* Command do WIN: a linha digitada e desenhada pela janela; o Tab so muda
 * buf e a lista vai para a saida (shell_set_out), sem eco nem prompt. */
static int tab_quiet;

static void tab_show(const struct tab_hit* hits, int nh, const char* buf, int len) {
  int w = 0, cols, k, c;
  for (k = 0; k < nh; k++) {
    int n = 0;
    while (hits[k].name[n]) n++;
    if (hits[k].dir) n++;
    if (n > w) w = n;
  }
  w += 2;
  cols = 80 / w;
  if (cols < 1) cols = 1;
  if (!tab_quiet) putc('\n');
  for (k = 0; k < nh; k++) {
    int n = 0;
    puts_k(hits[k].name);
    while (hits[k].name[n]) n++;
    if (hits[k].dir) {
      putc('\\');
      n++;
    }
    if ((k + 1) % cols == 0 || k + 1 == nh) putc('\n');
    else for (c = n; c < w; c++) putc(' ');
  }
  if (nh >= TAB_HITS) puts_k("  ...\n");
  if (tab_quiet) return;
  {
    char prompt[64];
    drives_prompt(prompt, (int)sizeof(prompt));
    puts_k(prompt);
  }
  for (k = 0; k < len; k++) putc(buf[k]);
}

/* Completa o ultimo token: comando, arquivo ou pasta, com caminho e unidade
 * (cd src\Pa<Tab>, D:<Tab>, U:\SRC\<Tab>). Depois de cd, md e rd so as
 * pastas. Um nome so entra inteiro (pasta com \ no fim, para o proximo
 * Tab descer nela); varios completam a parte comum ou mostram a lista.
 * Nome com espaco ganha aspas. */
static void complete_line(char* buf, int* io_i, int max) {
  struct dir_item* items;
  struct tab_hit* hits;
  char dirpart[DRV_PATH];
  char rep[DRV_PATH + 40];
  const char* prefix;
  const char* word;
  int i = *io_i;
  int tok = 0;
  int quoted = 0;
  int qopen;
  int wlen, cut, plen;
  int dirs_only = 0;
  int nh = 0;
  int n, k, j, clen, r;
  for (k = 0; k < i; k++) {
    if (buf[k] == '"') quoted = !quoted;
    else if (buf[k] == ' ' && !quoted) tok = k + 1;
  }
  qopen = buf[tok] == '"';
  word = buf + tok + qopen;
  wlen = i - (tok + qopen);
  if (wlen < 0) return;
  cut = -1;
  for (k = 0; k < wlen; k++)
    if (word[k] == '\\' || word[k] == '/' || word[k] == ':') cut = k;
  if (cut + 1 >= (int)sizeof(dirpart)) return;
  for (k = 0; k <= cut; k++) dirpart[k] = word[k];
  dirpart[cut + 1] = '\0';
  prefix = word + cut + 1;
  plen = wlen - cut - 1;
  if (plen > 31) return;
  if (tok > 0) {
    static const char* const dcmds[] = { "cd", "chdir", "md", "mkdir", "rd", "rmdir" };
    char cmd[8];
    int m = 0;
    while (buf[m] && buf[m] != ' ' && m < (int)sizeof(cmd) - 1) {
      cmd[m] = buf[m];
      m++;
    }
    cmd[m] = '\0';
    for (k = 0; k < (int)(sizeof(dcmds) / sizeof(dcmds[0])); k++)
      if (buf[m] == ' ' && name_eq(cmd, dcmds[k])) dirs_only = 1;
  }

  items = (struct dir_item*)kmalloc(TAB_ITEMS * (uint32_t)sizeof(struct dir_item));
  hits = (struct tab_hit*)kmalloc(TAB_HITS * (uint32_t)sizeof(struct tab_hit));
  if (!items || !hits) goto out;
  {
    /* prefix aponta para buf: compara com uma copia */
    char pre[32];
    for (k = 0; k < plen; k++) pre[k] = prefix[k];
    pre[plen] = '\0';
    if (tok == 0 && cut < 0 && !qopen) {
      for (k = 0; k < cmd_count; k++)
        if (starts_with(commands[k].name, pre))
          nh = add_hit(hits, nh, commands[k].name, 0);
      for (k = 0; k < executable_count; k++)
        if (starts_with(executables[k].name, pre))
          nh = add_hit(hits, nh, executables[k].name, 0);
    }
    n = drives_items(dirpart, items, TAB_ITEMS);
    for (k = 0; k < n; k++) {
      const char* nm = items[k].name;
      if (nm[0] == '.' && (!nm[1] || (nm[1] == '.' && !nm[2]))) continue;
      if (dirs_only && !items[k].dir) continue;
      if (starts_with(nm, pre)) nh = add_hit(hits, nh, nm, items[k].dir);
    }
  }
  if (nh == 0) goto out;

  /* parte comum a todos */
  clen = 0;
  for (;;) {
    unsigned char a = fold_ch((unsigned char)hits[0].name[clen]);
    if (!a) break;
    for (k = 1; k < nh; k++)
      if (fold_ch((unsigned char)hits[k].name[clen]) != a) break;
    if (k < nh) break;
    clen++;
  }
  if (nh > 1 && clen <= plen) {
    for (k = 1; k < nh; k++) {       /* ordena: poucos, insercao basta */
      struct tab_hit t = hits[k];
      for (j = k; j > 0 && hit_less(&t, &hits[j - 1]); j--) hits[j] = hits[j - 1];
      hits[j] = t;
    }
    tab_show(hits, nh, buf, i);
    goto out;
  }

  /* Monta o token novo: [aspas] pasta digitada + nome + (\ | aspas) */
  {
    int q = qopen;
    for (k = 0; k < clen; k++)
      if (hits[0].name[k] == ' ') q = 1;
    r = 0;
    if (q) rep[r++] = '"';
    for (k = 0; k <= cut; k++) rep[r++] = dirpart[k];
    for (k = 0; k < clen; k++) rep[r++] = hits[0].name[k];
    if (nh == 1) {
      if (hits[0].dir) rep[r++] = '\\';
      else if (q) rep[r++] = '"';
    }
    rep[r] = '\0';
  }
  if (tok + r >= max) goto out;
  while (i > tok) {
    i--;
    if (!tab_quiet) putc('\b');
  }
  for (k = 0; k < r; k++) {
    buf[tok + k] = rep[k];
    if (!tab_quiet) putc(rep[k]);
  }
  i = tok + r;
  buf[i] = '\0';
  *io_i = i;
out:
  if (items) kfree(items);
  if (hits) kfree(hits);
}

/* Tab para quem desenha a propria linha (Command do WIN): completa buf[0..*len)
 * no lugar; com varios candidatos a lista sai por putc (shell_set_out).
 * Devolve 1 se buf mudou. */
int shell_complete(char* buf, int* len, int max) {
  int before = *len;
  char old[256];
  int k, changed;
  if (!buf || !len || *len < 0 || *len >= max) return 0;
  for (k = 0; k < *len && k < (int)sizeof(old) - 1; k++) old[k] = buf[k];
  old[k] = '\0';
  buf[*len] = '\0';
  tab_quiet = 1;
  complete_line(buf, len, max);
  tab_quiet = 0;
  changed = *len != before;
  for (k = 0; !changed && k < *len; k++)
    if (buf[k] != old[k]) changed = 1;
  return changed;
}

// Move o cursor sem apagar (a linha digitada pode quebrar para a linha de baixo)
static void cursor_back(int n) {
  while (n-- > 0) {
    if (col > 0) {
      col--;
    } else if (row > 0) {
      row--;
      col = 79;
    }
  }
  update_cursor();
}

static void cursor_fwd(int n) {
  while (n-- > 0) {
    if (++col >= 80) {
      col = 0;
      if (row < 24) row++;
    }
  }
  update_cursor();
}

// Reescreve buf[from..len) + 'pad' espaços e volta o cursor para 'from'
static void redraw_tail(const char* buf, int from, int len, int pad) {
  int k;
  for (k = from; k < len; k++) putc(buf[k]);
  for (k = 0; k < pad; k++) putc(' ');
  cursor_back(len - from + pad);
}

// Troca a linha inteira (histórico/ESC); cursor fica no fim
static void replace_line(char* buf, int* len, int* pos, const char* s, int max) {
  int old = *len;
  int n = 0;
  cursor_back(*pos);
  while (s[n] && n < max - 1) {
    buf[n] = s[n];
    n++;
  }
  buf[n] = '\0';
  redraw_tail(buf, 0, n, old > n ? old - n : 0);
  cursor_fwd(n);
  *len = n;
  *pos = n;
}

/* Pinta a linha digitada com o trecho [a, b) marcado em video invertido. O
 * cursor esta em pos, entao a linha comeca pos celulas antes dele. */
static void paint_sel(int len, int pos, int a, int b) {
  int base = row * 80 + col - pos;
  int k;
  if (shell_out_fn) return;
  for (k = 0; k < len; k++) {
    int at = base + k;
    uint16_t attr = (k >= a && k < b) ? 0x70 : 0x07;
    if (at < 0 || at >= 80 * 25) continue;
    VGA[at] = (uint16_t)((VGA[at] & 0xFF) | (attr << 8));
  }
  fbcon_sync();
}

// Apaga buf[a..b) (o trecho marcado); o cursor vai para a
static void line_cut(char* buf, int* len, int* pos, int a, int b) {
  int n = b - a;
  int k;
  if (n <= 0) return;
  cursor_back(*pos - a);
  for (k = a; k + n < *len; k++) buf[k] = buf[k + n];
  *len -= n;
  buf[*len] = '\0';
  *pos = a;
  redraw_tail(buf, a, *len, n);
}

// Ctrl+V: cola a area de transferencia no cursor. Quebras de linha viram espaco.
static void line_paste(char* buf, int* len, int* pos, int max) {
  static char clip[CLIP_MAX];
  int n = clip_get(clip, (int)sizeof(clip));
  int k, m = 0;
  while (n > 0 && (clip[n - 1] == '\n' || clip[n - 1] == '\r')) n--;
  for (k = 0; k < n; k++) {
    char ch = clip[k];
    if (ch == '\n' || ch == '\t') ch = ' ';
    if ((unsigned char)ch < 32) continue;
    clip[m++] = ch;
  }
  if (m > max - 1 - *len) m = max - 1 - *len;
  if (m <= 0) return;
  for (k = *len - 1; k >= *pos; k--) buf[k + m] = buf[k];
  for (k = 0; k < m; k++) buf[*pos + k] = clip[k];
  *len += m;
  buf[*len] = '\0';
  redraw_tail(buf, *pos, *len, 0);
  cursor_fwd(m);
  *pos += m;
}

static void read_line(char* buf, int max) {
  int len = 0;
  int pos = 0;
  int anc = -1; /* inicio da marcacao (Shift+setas); -1 = nada marcado */
  int k;
  buf[0] = '\0';
  history_index = -1;
  for (;;) {
    int c;
    int sa, sb;
    if (anc > len) anc = -1;
    sa = anc < 0 ? pos : (anc < pos ? anc : pos);
    sb = anc < 0 ? pos : (anc < pos ? pos : anc);
    paint_sel(len, pos, sa, sb);
    c = get_char();
    if (!c) continue;
    
    if (c == '\r' || c == '\n') {
      paint_sel(len, pos, 0, 0);
      cursor_fwd(len - pos);
      putc('\n');
      buf[len] = '\0';
      return;
    }

    /* Ctrl+C copia, Ctrl+X recorta, Ctrl+V cola e Ctrl+A marca tudo. A area
     * de transferencia e do kernel: a mesma do Command e do Bloco de notas. */
    if (kbd_ctrl_down() && c < 0x100) {
      int l = c | 0x20;
      if (l == 'c' || l == 'x') {
        if (sb > sa) {
          clip_set(buf + sa, sb - sa);
          if (l == 'x') {
            line_cut(buf, &len, &pos, sa, sb);
            anc = -1;
          }
        }
        continue;
      }
      if (l == 'v') {
        line_cut(buf, &len, &pos, sa, sb);
        anc = -1;
        line_paste(buf, &len, &pos, max);
        continue;
      }
      if (l == 'a') {
        cursor_fwd(len - pos);
        pos = len;
        anc = 0;
        continue;
      }
    }

    /* Shift com seta, Home ou End estende a marcacao; sem Shift ela some. */
    if (c == KEY_LEFT || c == KEY_RIGHT || c == KEY_HOME || c == KEY_END) {
      if (!keymap_shift()) anc = -1;
      else if (anc < 0) anc = pos;
    } else if (c < 0x100 || c == KEY_DEL || c == KEY_UP || c == KEY_DOWN ||
               c == KEY_PGUP || c == KEY_PGDN) {
      /* Del e Backspace apagam o trecho marcado; uma letra o substitui. */
      if (sb > sa && (c == '\b' || c == 0x7f || c == KEY_DEL)) {
        line_cut(buf, &len, &pos, sa, sb);
        anc = -1;
        history_index = -1;
        continue;
      }
      if (sb > sa && c >= 32 && c < 0x100 && c != 0x7f)
        line_cut(buf, &len, &pos, sa, sb);
      anc = -1;
    }
    
    if (c == KEY_UP || c == KEY_PGUP) {
      // Navega para cima no histórico (comandos mais antigos)
      if (history_count == 0) continue;
      if (history_index == -1) {
        history_index = 0; // Começa no comando mais recente
      } else if (history_index < history_count - 1) {
        history_index++;
      } else {
        continue;
      }
      // Mais antigo = índice maior
      replace_line(buf, &len, &pos, history[history_count - 1 - history_index], max);
      continue;
    }
    
    if (c == KEY_DOWN || c == KEY_PGDN) {
      // Navega para baixo no histórico
      if (history_index == -1) continue;
      history_index--;
      if (history_index >= 0)
        replace_line(buf, &len, &pos, history[history_count - 1 - history_index], max);
      else
        replace_line(buf, &len, &pos, "", max);
      continue;
    }

    if (c == KEY_HOME) {
      cursor_back(pos);
      pos = 0;
      continue;
    }
    if (c == KEY_END) {
      cursor_fwd(len - pos);
      pos = len;
      continue;
    }
    if (c == KEY_LEFT) {
      if (pos > 0) {
        cursor_back(1);
        pos--;
      }
      continue;
    }
    if (c == KEY_RIGHT) {
      if (pos < len) {
        cursor_fwd(1);
        pos++;
      }
      continue;
    }
    
    // Quando digita algo novo, reseta a navegação no histórico
    if (history_index != -1) {
      history_index = -1;
    }
    
    if (c == '\b' || c == 0x7f) {
      // Backspace: remove o caractere antes do cursor
      if (pos > 0) {
        for (k = pos - 1; k < len - 1; k++) buf[k] = buf[k + 1];
        len--;
        pos--;
        buf[len] = '\0';
        cursor_back(1);
        redraw_tail(buf, pos, len, 1);
      }
      continue;
    }

    if (c == KEY_DEL) {
      // Delete: remove o caractere sob o cursor
      if (pos < len) {
        for (k = pos; k < len - 1; k++) buf[k] = buf[k + 1];
        len--;
        buf[len] = '\0';
        redraw_tail(buf, pos, len, 1);
      }
      continue;
    }
    
    if (c == 27) {
      // ESC: limpa toda a linha
      replace_line(buf, &len, &pos, "", max);
      continue;
    }

    if (c == '\t') {
      cursor_fwd(len - pos);
      buf[len] = '\0';
      complete_line(buf, &len, max);
      pos = len;
      continue;
    }

    if (c >= 0x100) continue;
    
    if (len < max - 1) {
      for (k = len; k > pos; k--) buf[k] = buf[k - 1];
      buf[pos] = (char)c;
      len++;
      buf[len] = '\0';
      redraw_tail(buf, pos, len, 0);
      cursor_fwd(1);
      pos++;
    }
  }
}

void shell_read_line(char* buf, int max) {
  read_line(buf, max);
}

// Command table (cmd_entry, cmd_fn, commands, cmd_count, register_builtin em shell.h)
struct cmd_entry commands[CMD_MAX];
int cmd_count = 0;

int register_builtin(const char* name, cmd_fn fn) {
  int i;
  /* Nome que ja existe: so troca a funcao (shell_register_all de novo,
   * depois de um TROCA). */
  for (i = 0; i < cmd_count; i++) {
    if (commands[i].name && strcmp(commands[i].name, name) == 0) {
      commands[i].fn = fn;
      return 0;
    }
  }
  if (cmd_count < CMD_MAX) {
    commands[cmd_count].name = name;
    commands[cmd_count].fn = fn;
    cmd_count++;
    return 0;
  }
  /* Antes sumia calado: com 48 lugares o "reboot" (build 35) tirou o "ver". */
  serial_puts("[shell] tabela de comandos cheia (CMD_MAX): ficou de fora ");
  serial_puts(name);
  serial_puts("\n");
  return -1;
}

uint32_t str_to_uint32(const char* str, uint32_t base_param) {
  uint32_t result = 0;
  uint32_t base = base_param;
  if (base == 0) {
    base = 10;
    if (str[0] == '0' && (str[1] == 'x' || str[1] == 'X')) {
      base = 16;
      str += 2;
    }
  }

  while (*str) {
    char c = *str;
    uint32_t v;
    if (c >= '0' && c <= '9') {
      v = (uint32_t)(c - '0');
    } else if (base == 16 && c >= 'a' && c <= 'f') {
      v = 10u + (uint32_t)(c - 'a');
    } else if (base == 16 && c >= 'A' && c <= 'F') {
      v = 10u + (uint32_t)(c - 'A');
    } else {
      break;
    }
    result = result * (uint32_t)base + v;
    str++;
  }
  return result;
}

/* int32_to_string e uint32_to_string para cmd_*.c (declarados em shell.h) */
void int32_to_string(int32_t n, char* str, int max_len) {
  uint32_t u;
  int j = 0;
  if (n < 0) {
    if (j < max_len - 1) str[j++] = '-';
    u = (uint32_t)(-(int32_t)n);
  } else {
    u = (uint32_t)n;
  }
  char temp[16];
  int k = 0;
  if (u == 0) temp[k++] = '0';
  else while (u > 0 && k < 15) { temp[k++] = '0' + (u % 10); u /= 10; }
  while (k > 0 && j < max_len - 1) str[j++] = temp[--k];
  str[j] = '\0';
}

void uint32_to_string(uint32_t n, char* str, int max_len) {
  if (n == 0) {
    str[0] = '0';
    str[1] = '\0';
    return;
  }
  char temp[32];
  int k = 0;
  while (n > 0 && k < 31) {
    temp[k++] = '0' + (n % 10);
    n /= 10;
  }
  int j = 0;
  for (int l = k - 1; l >= 0 && j < max_len - 1; l--) {
    str[j++] = temp[l];
  }
  str[j] = '\0';
}

// very simple tokenizer (modest limits)
/* O ultimo argv leva o resto da linha, com os espacos: nada se perde.
 * "nome com espacos" vira um argv sem as aspas (menos no echo, que as mostra). */
static int tokenize(char* line, char** argv, int maxargv) {
  int argc = 0;
  int quotes = 1;
  char* p = line;
  while (*p && argc < maxargv) {
    while (*p == ' ') ++p;
    if (!*p) break;
    if (*p == '"' && quotes && argc + 1 < maxargv) {
      argv[argc++] = ++p;
      while (*p && *p != '"') ++p;
      if (*p == '"') *p++ = '\0';
      continue;
    }
    argv[argc++] = p;
    if (argc == maxargv) break;
    while (*p && *p != ' ') ++p;
    if (*p == ' ') *p++ = '\0';
    if (argc == 1 && !stricmp(argv[0], "echo")) quotes = 0;
  }
  return argc;
}

/* "d:" ou "d:\" sozinho troca a unidade corrente. */
static int drive_switch(const char* s, char* letter) {
  char c;
  if (!s || !s[0] || s[1] != ':') return 0;
  c = s[0];
  if (c >= 'a' && c <= 'z') c = (char)(c - 32);
  if (c < 'A' || c > 'Z') return 0;
  if (s[2] != '\0' && !((s[2] == '\\' || s[2] == '/') && s[3] == '\0'))
    return 0;
  *letter = c;
  return 1;
}

static int ends_ci(const char* s, const char* suf) {
  int ns = 0, nf = 0, i;
  if (!s || !suf) return 0;
  while (s[ns]) ns++;
  while (suf[nf]) nf++;
  if (ns < nf) return 0;
  for (i = 0; i < nf; i++) {
    char a = s[ns - nf + i];
    char b = suf[i];
    if (a >= 'a' && a <= 'z') a = (char)(a - 32);
    if (b >= 'a' && b <= 'z') b = (char)(b - 32);
    if (a != b) return 0;
  }
  return 1;
}

/* Roda BAT.EXE com o script em argv. O desktop, se estiver capturando
 * programas, recebe o EXE e devolve 1; senao o script roda e espera. */
static int launch_bat(const char* script, int argc, char** argv) {
  char exe[DRV_PATH];
  char* nav[18];
  int i, n, rc;
  if (mod_find_exe("BAT", exe, (int)sizeof(exe)) != 0) {
    puts_k("BAT.EXE nao encontrado\n");
    return 1;
  }
  n = argc;
  if (n < 1) n = 1;
  if (n > 16) n = 16;
  nav[0] = "BAT";
  nav[1] = (char*)script;
  for (i = 1; i < n; i++) nav[i + 1] = argv[i];
  if (shell_exec_fn && shell_exec_fn(exe, n + 1, nav)) return 0;
  rc = mod_exec(exe, n + 1, nav);
  if (rc <= MOD_ERR_NOTFOUND && rc >= MOD_ERR_DEPTH) {
    puts_k("Erro ao executar: ");
    puts_k(mod_last_error());
    puts_k("\n");
  }
  if (!shell_out_fn && col != 0) putc('\n');
  if (rc < 0) return 1;
  return rc;
}

static int finish_exe(const char* path, int argc, char** argv) {
  int rc;
  if (shell_exec_fn && shell_exec_fn(path, argc, argv)) return 0;
  rc = mod_exec(path, argc, argv);
  if (rc <= MOD_ERR_NOTFOUND && rc >= MOD_ERR_DEPTH) {
    puts_k("Erro ao executar: ");
    puts_k(mod_last_error());
    puts_k("\n");
  }
  if (!shell_out_fn && col != 0) putc('\n');
  return rc;
}

/* Uma linha do prompt. line e alterada. history=1 grava no historico. */
static int exec_line(char* line, int history);

/* Pipe: "type x | more". A saida da esquerda vai para pipe_buf (umalloc,
 * na primeira vez); a direita le com shell_pipe_getc. Um | por linha. */
#define PIPE_MAX (256u * 1024u)
static char* pipe_buf;
static uint32_t pipe_len;
static uint32_t pipe_pos;
static int pipe_full;
static int pipe_busy;   /* pipe_buf e um so para as telas */

static void pipe_out(char c) {
  if (c == '\f') return;   /* cls nao vai para o pipe */
  if (pipe_len < PIPE_MAX) pipe_buf[pipe_len++] = c;
  else pipe_full = 1;
}

int shell_pipe_active(void) { return pipe_on; }

int shell_pipe_getc(void) {
  if (!pipe_on || pipe_pos >= pipe_len) return -1;
  return (unsigned char)pipe_buf[pipe_pos++];
}

/* '|' fora de aspas, ou 0 */
static char* find_pipe(char* line) {
  int quoted = 0;
  for (; *line; line++) {
    if (*line == '"') quoted = !quoted;
    else if (*line == '|' && !quoted) return line;
  }
  return 0;
}

static int exec_pipe(char* left, char* right) {
  void (*prev)(char) = shell_out_fn;
  int (*prev_exec)(const char*, int, char**) = shell_exec_fn;
  void (*hook)(char) = kexp_get_console_hook();
  int rc;
  if (pipe_on || find_pipe(right)) {
    puts_k("pipe: so um | por linha\n");
    return 1;
  }
  if (pipe_busy) {
    puts_k("pipe: em uso em outra tela\n");
    return 1;
  }
  if (!pipe_buf) pipe_buf = (char*)umalloc_owned(PIPE_MAX, 0);
  if (!pipe_buf) {
    puts_k("pipe: sem memoria\n");
    return 1;
  }
  pipe_busy = 1;
  pipe_len = 0;
  pipe_pos = 0;
  pipe_full = 0;
  /* Como no >: o .EXE da esquerda roda aqui e escreve pelo putc (sem a hook
   * da janela do Command, sem abrir tarefa no WIN). Antes so comando interno
   * entrava no pipe: "git status | grep x" mostrava tudo e o grep nada. */
  kexp_set_console_hook(0);
  shell_exec_fn = 0;
  shell_out_fn = pipe_out;
  exec_line(left, 0);
  shell_out_fn = prev;
  shell_exec_fn = prev_exec;
  kexp_set_console_hook(hook);
  if (pipe_full) puts_k("pipe: saida cortada em 256 KB\n");
  pipe_on = 1;
  rc = exec_line(right, 0);
  pipe_on = 0;
  pipe_busy = 0;
  return rc;
}

/* Redirecao: "dir > lista.txt" grava a saida no arquivo; ">>" acrescenta
 * no fim; "> nul" joga fora. A saida vai para redir_buf (umalloc, na
 * primeira vez) e o arquivo e gravado de uma vez no fim. */
#define REDIR_MAX (256u * 1024u)
static char* redir_buf;
static uint32_t redir_len;
static int redir_full;
static int redir_busy;  /* redir_buf e um so para as telas */

static void redir_out(char c) {
  if (c == '\f') return;
  if (redir_len < REDIR_MAX) redir_buf[redir_len++] = c;
  else redir_full = 1;
}

/* '>' fora de aspas, ou 0 */
static char* find_redir(char* line) {
  int quoted = 0;
  for (; *line; line++) {
    if (*line == '"') quoted = !quoted;
    else if (*line == '>' && !quoted) return line;
  }
  return 0;
}

struct shell_redir_req shell_redir_task;

static int exec_redir(char* line, char* gt) {
  void (*prev)(char) = shell_out_fn;
  int (*prev_exec)(const char*, int, char**) = shell_exec_fn;
  void (*hook)(char) = kexp_get_console_hook();
  char name[DRV_PATH];
  int append = 0;
  int discard;
  int n = 0;
  int rc;
  *gt++ = '\0';
  if (*gt == '>') {
    append = 1;
    gt++;
  }
  while (*gt == ' ') gt++;
  if (*gt == '"') {
    gt++;
    while (*gt && *gt != '"' && n < (int)sizeof(name) - 1) name[n++] = *gt++;
    if (*gt == '"') gt++;
  } else {
    while (*gt && *gt != ' ' && n < (int)sizeof(name) - 1) name[n++] = *gt++;
  }
  name[n] = '\0';
  while (*gt == ' ') gt++;
  if (!name[0] || *gt) {
    puts_k(name[0] ? "redirecao: so um arquivo depois de >\n"
                   : "redirecao: falta o nome do arquivo depois de >\n");
    return 1;
  }
  discard = name_eq(name, "nul");
  if (redir_busy) {
    puts_k("redirecao: em uso em outra tela\n");
    return 1;
  }
  if (!redir_buf) redir_buf = (char*)umalloc_owned(REDIR_MAX + 1u, 0);
  if (!redir_buf) {
    puts_k("redirecao: sem memoria\n");
    return 1;
  }
  redir_busy = 1;
  redir_len = 0;
  redir_full = 0;
  if (append && !discard) {
    int had = file_load(name, redir_buf, (int)REDIR_MAX + 1);
    if (had > 0) redir_len = (uint32_t)had;
  }
  /* Comandos internos: tudo pelo putc. Um .EXE no Command do WIN (prev_exec)
   * continua virando tarefa, com a saida no arquivo (shell_redir_task); fora
   * do WIN roda aqui, pelo putc, sem janela. */
  kexp_set_console_hook(0);
  shell_redir_task.name = prev_exec ? name : 0;
  shell_redir_task.append = append;
  shell_redir_task.discard = discard;
  shell_redir_task.taken = 0;
  shell_out_fn = redir_out;
  rc = exec_line(line, 0);
  shell_out_fn = prev;
  shell_exec_fn = prev_exec;
  kexp_set_console_hook(hook);
  shell_redir_task.name = 0;
  if (shell_redir_task.taken) {   /* a tarefa grava o arquivo quando acabar */
    shell_redir_task.taken = 0;
    redir_busy = 0;
    return rc;
  }
  if (redir_full) puts_k("redirecao: saida cortada em 256 KB\n");
  if (!discard && file_save(name, redir_buf, (int)redir_len) < 0) {
    puts_k("redirecao: nao gravou ");
    puts_k(name);
    puts_k("\n");
    rc = 1;
  }
  redir_busy = 0;
  return rc;
}

static int exec_line(char* line, int history) {
  char* argv[31]; /* o loader passa ate 31 */
  int argc;
  int i;
  char letter = 0;
  if (!line) return 0;
  /* Ctrl+C no boot: nenhuma linha do AUTOEXEC.BAT roda mais. */
  if (kbd_boot_break()) return MOD_EXIT_BREAK;
  /* add_to_history copia (ate HIST_LEN) antes de a linha ser picada; antes
   * passava por um raw[256] na pilha */
  if (history && line[0]) add_to_history(line);
  {
    /* COMMAND e TECLA: a linha inteira, com | > < (cmd_ctrl.c) */
    int rc;
    if (shell_ctrl_raw(line, &rc)) return rc;
  }
  {
    char* bar = find_pipe(line);
    if (bar) {
      *bar = '\0';
      return exec_pipe(line, bar + 1);
    }
  }
  {
    char* gt = find_redir(line);
    if (gt) return exec_redir(line, gt);
  }
  argc = tokenize(line, argv, 31);
  if (argc == 0) return 0;
  if (argc == 1 && drive_switch(argv[0], &letter)) {
    if (drives_set_current(letter) != 0) {
      putc(letter);
      puts_k(": nao montado. Use: mount ");
      putc(letter);
      puts_k(":\n");
      return 1;
    }
    return 0;
  }
  /* PENDRIVE e o PENDRIVE.EXE (so carregado quando chamado). Com SET
   * PENDRIVE=0 nem o EXE e procurado. */
  if (!stricmp(argv[0], "pendrive") || !stricmp(argv[0], "pendrive.exe")) {
    const char* v = env_get("PENDRIVE");
    char path[DRV_PATH];
    if (v && v[0] == '0' && v[1] == 0) {
      puts_k("Pendrive desligado (SET PENDRIVE=0). Ligue com: SET PENDRIVE=1\n");
      return 1;
    }
    if (mod_find_exe("PENDRIVE.EXE", path, sizeof(path)) != 0) {
      puts_k("PENDRIVE.EXE nao encontrado (PATH, PATHSODOS). Sem ele: mount pendrive G:, usb\n");
      return 1;
    }
    return finish_exe(path, argc, argv);
  }
  for (i = 0; i < cmd_count; ++i) {
    if (!stricmp(argv[0], commands[i].name)) {
      /* EDIT usa a tela inteira: no Command do WIN vira tarefa com tela propria. */
      if (shell_screen_fn && commands[i].fn == cmd_edit &&
          shell_screen_fn(commands[i].fn, argc, argv))
        return 0;
      return run_builtin(commands[i].fn, argc, argv);
    }
  }
  if (ends_ci(argv[0], ".BAT") || ends_ci(argv[0], ".CMD")) {
    char bpath[DRV_PATH];
    if (mod_find_batch(argv[0], bpath, (int)sizeof(bpath)) != 0) {
      puts_k("Bad command or file name\n");
      return 1;
    }
    return launch_bat(bpath, argc, argv);
  }
  {
    char path[DRV_PATH];
    if (mod_find_exe(argv[0], path, sizeof(path)) == 0)
      return finish_exe(path, argc, argv);
  }
  {
    char bpath[DRV_PATH];
    if (mod_find_batch(argv[0], bpath, (int)sizeof(bpath)) == 0)
      return launch_bat(bpath, argc, argv);
  }
  if (argc == 1) {
    /* FOTO.PNG, LEIAME.TXT: o programa do "Abrir com" (cmd_ctrl.c) */
    int rc = shell_open_doc(argv[0]);
    if (rc >= 0) return rc;
  }
  puts_k("Bad command or file name\n");
  return 1;
}

int shell_exec_line(char* line) { return exec_line(line, 1); }

static int is_rem(const char* l) {
  return (l[0] == 'r' || l[0] == 'R') && (l[1] == 'e' || l[1] == 'E') &&
         (l[2] == 'm' || l[2] == 'M') && (l[3] == 0 || l[3] == ' ' || l[3] == '\t');
}

/* AUTOEXEC.BAT de D: (ou de U:, no notebook sem D:) no fim do boot. Com o
 * BAT.EXE roda como qualquer .BAT; sem ele, linha a linha aqui (SET, mount,
 * comandos), pulando @, ECHO OFF, REM e ::. */
static void run_autoexec(void) {
  char path[] = "D:\\AUTOEXEC.BAT";
  char exe[DRV_PATH];
  char* av[1];
  char* buf;
  int n, i;
  if (!drives_is_mounted('D')) path[0] = 'U';
  if (!drives_is_mounted(path[0]) || file_size(path) < 0) return;
  if (kbd_boot_break()) return;   /* Ctrl+C antes de comecar */
  serial_puts("[kernel] ");
  serial_puts(path);
  serial_puts("\n");
  av[0] = path;
  if (mod_find_exe("BAT", exe, (int)sizeof(exe)) == 0) {
    launch_bat(path, 1, av);
    return;
  }
  buf = (char*)kmalloc(8192);
  if (!buf) return;
  n = file_load(path, buf, 8192);
  for (i = 0; n > 0 && i < n && !kbd_boot_break();) {
    char line[256];
    char* l = line;
    int k = 0;
    while (i < n && buf[i] != '\n') {
      if (buf[i] != '\r' && k < (int)sizeof(line) - 1) line[k++] = buf[i];
      i++;
    }
    i++;
    line[k] = 0;
    while (*l == ' ' || *l == '\t' || *l == '@') l++;
    if (!*l || (l[0] == ':' && l[1] == ':') || is_rem(l) ||
        !stricmp(l, "echo off") || !stricmp(l, "echo on"))
      continue;
    exec_line(l, 0);
  }
  kfree(buf);
}

/* O fim do boot: AUTOEXEC.BAT (antes do HTTPD: o ambiente, SET FAT32DLL=...,
 * ja vale para tudo depois) e o HTTPD.EXE. again = 1: o LIMPA
 * (shell/cmd_limpa.c) rodando de novo, com as variaveis voltadas ao que eram
 * aqui no boot. */
static int boot_again;
int kernel_boot_again(void) { return boot_again; }
void kernel_boot_programs(int again) {
  char path[DRV_PATH];
  int brk;
  if (!again) limpa_env_snapshot();   /* so o que o kernel pos */
  boot_again = again;
  run_autoexec();
  /* Ctrl+C no boot (reboot.c, guardado desde o inicio do kmain): o AUTOEXEC
   * nao rodou ou parou no meio, e o HTTPD.EXE tambem nao sobe. */
  brk = kbd_boot_break();
  kbd_boot_phase(0);
  if (brk) {
    shell_break_reset();
    kb_head = kb_tail = 0;
    if (col != 0) putc('\n');
    puts_k("^C  AUTOEXEC.BAT interrompido (Ctrl+C). HTTPD.EXE nao foi iniciado.\n");
    serial_puts("[kernel] AUTOEXEC.BAT interrompido por Ctrl+C\n");
  } else if (mod_find_exe("HTTPD.EXE", path, (int)sizeof(path)) == 0) {
    mod_exec(path, 0, 0);
  }
  boot_again = 0;
}
int shell_exec_quiet(char* line) { return exec_line(line, 0); }

/* Os comandos internos. No boot (kmain) e de novo depois de um TROCA
 * (troca_depois): um comando novo no kernel trocado a quente aparece sem
 * reiniciar, e os que ja existiam passam a apontar para o codigo novo. */
void shell_register_all(void) {
  register_builtin("help", cmd_help);
  register_builtin("echo", cmd_echo);
  register_builtin("ls", cmd_ls);
  register_builtin("clear", cmd_clear);
  register_builtin("cls", cmd_cls);
  register_builtin("history", cmd_history);
  register_builtin("type", cmd_type);
  register_builtin("more", cmd_more);
  register_builtin("keyb", cmd_keyb);
  register_builtin("pause", cmd_pause);
  register_builtin("load", cmd_load);
  register_builtin("edit", cmd_edit);
  register_builtin("asm", cmd_asm);
  register_builtin("run", cmd_run);
  register_builtin("mount", cmd_mount);
  register_builtin("dir", cmd_dir);
  register_builtin("cd", cmd_cd);
  register_builtin("md", cmd_md);
  register_builtin("rd", cmd_rd);
  register_builtin("del", cmd_del);
  register_builtin("erase", cmd_del);
  register_builtin("cat", cmd_cat);
  register_builtin("find", cmd_find);
  register_builtin("grep", cmd_grep);
  register_builtin("tail", cmd_tail);
  register_builtin("fdisk", cmd_fdisk);
  register_builtin("format", cmd_format);
  register_builtin("copy", cmd_copy);
  register_builtin("move", cmd_mv);
  register_builtin("mv", cmd_mv);
  register_builtin("disks", cmd_disks);
  register_builtin("free", cmd_free);
  register_builtin("df", cmd_df);
  register_builtin("dstat", cmd_dstat);
  register_builtin("rit", cmd_rit);
  register_builtin("ata", cmd_dstat);
  register_builtin("visual", cmd_visual);
  register_builtin("mouse", cmd_mouse);
  register_builtin("usb", cmd_usb);
  register_builtin("webcam", cmd_webcam);
  register_builtin("audio", cmd_audio);
  register_builtin("mic", cmd_mic);
  register_builtin("win", cmd_win);
  register_builtin("win.exe", cmd_win);
  register_builtin("ping", cmd_ping);
  register_builtin("net", cmd_net);
  register_builtin("api", cmd_api);
  register_builtin("dlls", cmd_dlls);
  register_builtin("smp", cmd_smp);
  register_builtin("kill", cmd_kill);
  register_builtin("killall", cmd_killall);
  register_builtin("limpa", cmd_limpa);
  register_builtin("shutdown", cmd_shutdown);
  register_builtin("reboot", cmd_reboot);
  register_builtin("set", cmd_set);
  register_builtin("ver", cmd_ver);
  register_builtin("relogio", cmd_relogio);
  register_builtin("date", cmd_date);
  register_builtin("time", cmd_time);
  register_builtin("command", cmd_command);
  register_builtin("prtsc", cmd_prtsc);
  register_builtin("tecla", cmd_tecla);
  register_builtin("janelas", cmd_janelas);
  register_builtin("box", cmd_box);
  register_builtin("area", cmd_area);
}

extern char __bss_start[];
extern char __bss_end[];

static void bootinfo_panic(const char* msg) {
  volatile uint16_t* vga = (volatile uint16_t*)0xB8000;
  int i;
  /* Nao usa puts_k: row/col vivem na BSS, que ainda nao foi zerada. */
  for (i = 0; msg[i] && msg[i] != '\n' && i < 80; ++i)
    vga[i] = (uint16_t)(unsigned char)msg[i] | (uint16_t)0x0F00;
  serial_init();
  serial_puts(msg);
  for (;;) {
    __asm__ volatile ("cli; hlt");
  }
}

/* Mede os ticks do IRQ0 por 200 ms. Serve de sanidade antes e depois do SMP:
 * o LAPIC nao pode ter derrubado a entrega do PIT pelo PIC. */
static void irq0_probe(const char* tag) {  uint64_t t0, dt;
  net_delay(100);
  t0 = irq_ticks();
  net_delay(200);
  dt = irq_ticks() - t0;
  serial_puts("[irq0]");
  serial_puts(tag);
  serial_puts(": 0x");
  serial_hex32((uint32_t)dt);
  serial_puts(" ticks em 200 ms");
  serial_puts(dt >= 100 ? " (ok)\n" : " (FALHOU: IRQ0 nao chega)\n");
}

void kmain(const struct BootInfo* bi) {
  __asm__ volatile ("cli");

  if (!bootinfo_valid(bi))
    bootinfo_panic("Erro: BootInfo invalida. Boot abortado.\n");

  /* BSS alem do kernel.bin nao e carregado/zerado pelo boot. */
  {
    char* p = __bss_start;
    while (p < __bss_end)
      *p++ = 0;
  }

  /* So depois de zerar a BSS: g_bootinfo vive nela. */
  bootinfo_set(bi);
  boot_mark(11, 0x0000FF);       /* 11 azul: kmain, BSS zerada */
  /* Antes de qualquer alocacao: o SODOS.PAK do GRUB vai para depois do kernel. */
  bootpak_early(bi);
  boot_mark(12, 0xFFFF00);
  serial_init();
  boot_mark(13, 0xFF00FF);
  fbcon_init(bi);
  boot_mark(14, 0x00FF00);       /* 14 verde: console grafico pronto */
  serial_puts("\n[kernel] BootInfo v1, firmware=");
  serial_puts(bi->firmware == BOOTINFO_FIRMWARE_BIOS ? "BIOS" :
              (bi->firmware == BOOTINFO_FIRMWARE_UEFI ? "UEFI" : "unknown"));
  serial_puts(" kernel=0x");
  serial_hex32((uint32_t)bi->kernel_phys);
  serial_puts(" size=0x");
  serial_hex32((uint32_t)bi->kernel_size);
  serial_puts(" entry=0x");
  serial_hex32((uint32_t)bi->kernel_entry);
  serial_puts(" e820=0x");
  serial_hex32(bi->mem_count);
  serial_puts("\n[kernel] framebuffer=0x");
  serial_hex32((uint32_t)(bi->fb_addr >> 32));
  serial_hex32((uint32_t)bi->fb_addr);
  serial_puts(" ");
  serial_hex32(bi->fb_width);
  serial_puts("x");
  serial_hex32(bi->fb_height);
  serial_puts(" pitch=");
  serial_hex32(bi->fb_pitch);
  serial_puts(" bpp=");
  serial_hex32(bi->fb_bpp);
  serial_puts("\n");

  mm_init();
  boot_mark(15, 0x00FFFF);
  serial_puts("\n[kernel] boot 64-bit, serial log at COM1 (use qemu -serial file:...)\n");

  pic_mask_all();
  pic_remap(0x20, 0x28);         /* IRQ0..7 -> 0x20; deixa o PIC mascarado */
  idt_init();
  isr_watch_pic();               /* quem mais escreve no 8259? (isr.c) */
  boot_mark(16, 0xFF8000);
  /* Escalonador (CPU0 = o "mundo"), GS por CPU e BKL; os APs entram no smp_init. */
  kt_early_init();
  /* GDT com TSS: #DF e #MC numa pilha propria (idt.c). Antes do smp_init:
   * os APs copiam a GDT da BSP. */
  tss_init();
  boot_mark(17, 0xFFFFFF);
  /* B1: liga so o IRQ0 (timer). O IRQ1 continua mascarado: o teclado e lido
   * por polling. Neste ponto o PIT ainda esta no modo do BIOS (~18 Hz);
   * net_init reprograma para ~1000 Hz. O handler do IRQ0 so conta ticks,
   * nao toca em nenhum estado do kernel, entao interromper qualquer rotina
   * aqui e seguro. */
  pic_unmask(0);
  __asm__ volatile ("sti");
  /* Teclado e mouse por IRQ1/IRQ12 numa fila (ps2in.c); a leitura por
   * polling continua valendo se a IRQ nao vier. Daqui ate o fim do
   * AUTOEXEC.BAT um Ctrl+C fica guardado (kbd_boot_break). */
  kbd_boot_phase(1);
  ps2in_init();
  boot_mark(18, 0x0000FF);

  vga_capture_bios_font();
  vga_force_text_mode();         /* a leitura da fonte mexe nos registros VGA */
  clear_screen();
  puts_k(sodos_version());
  puts_k("\n");
  puts_k("64-bit kernel. Type HELP or WIN.\n");
  puts_k("Ctrl+C durante o boot: nao roda (ou para) o AUTOEXEC.BAT.\n");
  {
    char vid[80];
    fbcon_mode_str(vid, (int)sizeof(vid));
    puts_k(vid);
    serial_puts("[kernel] ");
    serial_puts(vid);
  }
  puts_k("\n");
  net_init();
  irq0_probe("");
  /* Boot UEFI (GRUB): o teclado de PC de mesa e USB, e o firmware para de
   * emular PS/2 quando o SODOS assume os controladores. Liga o xHCI ja aqui
   * (depois do net_init: precisa do relogio) e mostra o que achou. */
  if (bi->firmware == BOOTINFO_FIRMWARE_UEFI) {
    static char usb_txt[1024];
    int kb_ok = xhci_kbd_init() == 0;
    (void)xhci_describe(usb_txt, (int)sizeof(usb_txt));
    puts_k(usb_txt);
    puts_k(kb_ok ? "Teclado USB pronto.\n"
                 : "Teclado USB nao encontrado (so o PS/2, se houver).\n");
  }
  smp_init();
  guard_start();   /* reboot.h: teclado e emergencia mesmo com o mundo travado */
  irq0_probe(" pos-smp");
  httpd_start(8797);
  update_cursor();

  shell_register_all();

  drives_init();
  drives_automount();
  drives_mount_ramdisk();
  bootpak_install();   /* pacote de boot (SODOS.PAK) -> Z:\SODOS\DRV */
  drives_automount();  /* disco 1 em FAT32 (make run2): so agora ha o FAT32.DLL */
  drives_mount_nvme(); /* PC real: particao SODOSHD do SSD vira D: (precisa do FAT32.DLL) */
  /* Primeiro ponto com D: gravavel: ja salva o SERIAL.LOG ate aqui, para o
   * caso de o resto do boot (rede, AUTOEXEC) travar num PC novo. */
  serial_puts("[kernel] D: montado; checkpoint do SERIAL.LOG\n");
  serial_log_save();
  keyb_load_cfg();
  net_demo();
  kernel_boot_programs(0);

  puts_k("OS Ready. Ctrl+F1..F12: telas do DOS, Ctrl+F7: WIN.\n");
  /* Unico trafego serial depois do boot ate ao visual: shell nao usa COM1 (só VGA). */
  serial_puts("[kernel] shell ready — mais linhas na serial apos o comando 'visual'\n");

  version_boot_log(); /* \LOG\BOOT.LOG: diz se o kernel mudou desde o boot anterior */
  serial_log_save();  /* \LOG\SERIAL.LOG: o log da COM1, para o PC sem serial */
  thermal_start();  /* [temp] + D:\LOG\TEMP.LOG */
  vt_init();
  shell_loop();
}

/* O prompt. Cada tela (vt.c) roda o seu. */
void shell_loop(void) {
  char line[256];

  version_print(0); /* versao (e se mudou) antes do primeiro prompt */

  for (;;) {
    {
      char prompt[64];
      drives_prompt(prompt, (int)sizeof(prompt));
      puts_k(prompt);
    }
    read_line(line, sizeof(line));
    shell_exec_line(line);
  }
}

// Minimal strcmp for freestanding
int strcmp(const char* a, const char* b) {
  while (*a && *a == *b) { ++a; ++b; }
  return *(unsigned char*)a - *(unsigned char*)b;
}

static int stricmp(const char* a, const char* b) {
  while (*a && *b) {
    unsigned char ca = (unsigned char)*a++;
    unsigned char cb = (unsigned char)*b++;
    if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + 32);
    if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + 32);
    if (ca != cb) return (int)ca - (int)cb;
  }
  return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
