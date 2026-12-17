#pragma once
#include <stdint.h>

/* Drives 0..3 sao os ATA; DISK_USB e o pendrive do xHCI (kernel/xhci.c),
 * que aceita buffer em qualquer endereco. */
#define DISK_USB 0x80u
/* Ramdisk (Z:): setores numa area de RAM, sem disco. Some no reboot. */
#define DISK_RAM 0x81u
/* Particao SODOSHD de um SSD NVMe (kernel/nvme.c): setor 0 = inicio dela. */
#define DISK_NVME 0x82u
/* Particao de outro SSD NVMe, so leitura, por uma janela nvme_part_open
 * (mount nvme, fs/drives.c): DISK_NVMEP + n, n de 0 a DISK_NVMEP_N-1, setor
 * 0 = inicio da particao. Gravar recusa sempre. */
#define DISK_NVMEP 0x90u
#define DISK_NVMEP_N 8u
#define DISK_IS_NVMEP(d) ((d) >= DISK_NVMEP && (d) < DISK_NVMEP + DISK_NVMEP_N)
/* Liga a janela h (nvme_part_open) a um disco DISK_NVMEP+n; 0 sem lugar.
 * disk_nvmep_unbind fecha a janela. */
uint32_t disk_nvmep_bind(int h);
void disk_nvmep_unbind(uint32_t drive);

/* Reserva o ramdisk (ate max_bytes; tenta menos se faltar RAM).
 * Devolve quantos setores ficou (0 = sem ramdisk). */
uint32_t ramdisk_init(uint64_t max_bytes);
uint32_t ramdisk_sectors(void);

/* Assinatura única em todo o projeto: (drive, lba, buffer). Nunca passar buffer NULL. */
int disk_read_sector(uint32_t drive, uint32_t lba, void* buffer);
int disk_write_sector(uint32_t drive, uint32_t lba, void* buffer);
/* count setores seguidos (1..256) num so comando; o buffer pode ficar no heap. */
int disk_read_sectors(uint32_t drive, uint32_t lba, uint32_t count, void* buffer);
int disk_write_sectors(uint32_t drive, uint32_t lba, uint32_t count, const void* buffer);
/* Iguais, mas numa thread e no NVMe soltam o BKL durante a transferencia
 * (kt_bkl_out_io). So para quem guarda o proprio estado noutra trava: os
 * drivers de sistema de arquivos (fsdrv.c, sob a fs_lock). */
int disk_read_sectors_io(uint32_t drive, uint32_t lba, uint32_t count, void* buffer);
int disk_write_sectors_io(uint32_t drive, uint32_t lba, uint32_t count, const void* buffer);

/* Debug ATA: preenchidos em falha (timeout/ERR/DF). Comando dstat imprime. */
extern uint32_t last_ata_drive;
extern uint32_t last_ata_lba;
extern uint8_t last_ata_status;
extern uint8_t last_ata_error;
