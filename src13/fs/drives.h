/* drives.h - Letras de unidade estilo DOS (C: RAM, D: disco/RAM) */
#pragma once
#include <stdint.h>

/* Nome longo (LFN) do FAT: ate 255 caracteres; caminho inteiro sem a letra. */
#define FAT_NAME_MAX 256
#define DRV_PATH     260

void drives_init(void);
/* Trava do sistema de arquivos (kexports.c), recursiva por dono. Toda entrada
 * publica daqui ja pega; quem chama fat_* direto (drives_use) pega antes.
 * fs_panic = 1: tela de EXCEPTION, grava sem trava. */
void fs_lock(void);
void fs_unlock(void);
extern volatile int fs_panic;
/* Unidade e pastas atuais. Cada tela do DOS (vt.c), cada Command e cada
 * programa do WIN (visual.c) tem as suas: o mundo (CPU0) usa as de quem
 * esta rodando, e a thread de um programa (outra CPU) as do programa dela. */
struct drives_state {
  char letter;
  char dir[26][DRV_PATH];
};
/* Copia o estado em uso para s / de s. */
void drives_state_save(struct drives_state* s);
void drives_state_load(const struct drives_state* s);
/* O mundo passa a usar s (0 = as da tela). Devolve o que estava em uso, para
 * repor depois (pode ser 0). Numa thread nao muda nada. */
struct drives_state* drives_state_use(struct drives_state* s);
struct drives_state* drives_state_cur(void);
/* Thread de programa: fn devolve o estado do programa dela (0 = o do mundo). */
void drives_set_thread_state(struct drives_state* (*fn)(void));
char drives_current(void);
int drives_set_current(char letter);
int drives_is_mounted(char letter);
const char* drives_kind_name(char letter);
/* 1 se a letra e o ramdisk (Z:, FAT na RAM, some no reset). */
int drives_is_ramdisk(char letter);
int drives_mount_ram(char letter);
int drives_mount_fat(uint32_t ata_drive, char letter, uint32_t partition_num);
/* Pendrive USB (FAT12/16; FAT32 pelo FAT32.DLL) em U:. U: tambem monta sozinho no primeiro uso. */
int drives_mount_usb(void);
/* Pendrive (SET PENDRIVE=0 desliga tudo). Letra atual ('U' no boot; 0 se
 * desligado), montado?, montar em outra letra, soltar e descrever. */
int drives_usb_letter(void);
int drives_usb_mounted(void);
int drives_usb_mount_at(char letter);
int drives_usb_eject(void);
int drives_usb_scan(char* out, int max);
/* Z: na RAM (FAT16, ate 1 GB), criado vazio no boot. */
int drives_mount_ramdisk(void);
/* 0 com a unidade montada e o FAT dela carregado (para quem chama fat_* direto). */
int drives_use(char letter);
void drives_print_status(void);
void drives_automount(void);
/* PC real sem disco ATA 1: a particao SODOSHD do NVMe vira D: (ou N:). */
int drives_mount_nvme(void);
/* mount nvme DISCO PART L:: particao part (GPT, 1..) do SSD NVMe disco (1..,
 * nao o do D:) em letter, so leitura, pelo DLL do formato (NTFS.DLL,
 * FAT32.DLL). 0 ok; -1 letra invalida ou ocupada; -2 janela recusada; -3
 * formato desconhecido; -4 o driver nao montou. */
int drives_mount_nvme_part(int disk, int part, char letter);

/* Relativo a pasta atual da unidade. Comeca com \ para ir da raiz. */
void path_parse(const char* path, char* letter_out, char* name_out, int name_max);
int file_load(const char* path, char* buf, int max_size);
/* Trecho binario a partir de offset. Nao acrescenta NUL. */
int file_read_at(const char* path, uint32_t offset, char* buf, int len);
int file_save(const char* path, const char* data, int size);
/* len bytes em off no lugar; o tamanho fica nsize (~0u = cresce se preciso).
 * 0 ok; -9 a unidade nao sabe (use file_save); outros < 0 erro. */
int file_write_at(const char* path, uint32_t off, const char* data, int len, uint32_t nsize);
/* Tamanho em bytes; <0 se nao existe. */
int file_size(const char* path);
/* Lista a pasta. Linha terminada em \ e diretorio. -1 se nao e pasta. */
int file_list(const char* path, char* out, int max);
void drives_pwd(char* out, int max);
void drives_prompt(char* out, int max);
/* 0 entrou. Sem argumento so imprime a pasta atual. */
int drives_chdir(const char* spec);
void drives_print_dir(const char* spec);

/* Opcoes do dir: /s subpastas, /w largo, /ad (/d) so pastas, /a-d so
 * arquivos, /b so os nomes (com /s, o caminho inteiro). */
#define DIR_SUB   1
#define DIR_WIDE  2
#define DIR_DIRS  4
#define DIR_FILES 8
#define DIR_BARE  16
/* spec aceita * e ? no ultimo nome (*.exe, ???.txt). order e o /o, ja
 * conferido: chaves N nome, E extensao, S tamanho, D data, G pastas antes,
 * cada uma com - na frente para inverter ("GN", "-S"); 0 ou "" = a ordem
 * da pasta no disco. */
void drives_dir(const char* spec, int flags, const char* order);
/* del: 0 apagou, >0 quantos (com * e ?), <0 erro (ver drives.c). */
int drives_del(const char* spec);
/* Renomeia/move no mesmo disco FAT (pasta tambem para outra pasta): 0 ok,
 * -1 nao existe, -2 invalido (ou pasta para dentro dela mesma), -3 destino e
 * pasta, -4 somente leitura/erro de disco, -5 a unidade nao renomeia (quem
 * chama copia), -6 outra unidade, -7 pasta entre pastas (FAT32.DLL antigo). */
int drives_rename(const char* from, const char* to);
/* md/rd por caminho completo: 0 ok, 1 ja existe (md), -2 nao vazia (rd),
 * -3 nao e pasta (rd), -5 nao e disco FAT, -1 outro erro. */
int drives_mkdir(const char* path);
int drives_rmdir(const char* path);
/* Espaco em KB de uma unidade FAT. -1 se nao for. */
int drives_space(char letter, uint32_t* total_kb, uint32_t* free_kb);

/* Uma entrada de pasta. date/time no formato FAT (0 = sem data).
 * name e o nome longo quando cabe; senao o apelido 8.3 (NOME~1.EXT), que
 * tambem abre o arquivo. E o k_dirent dos programas: nao muda de tamanho. */
struct dir_item {
  char name[32];
  uint32_t size;
  uint16_t date;
  uint16_t time;
  uint8_t dir;
};
/* Arquivos que casam com spec (* e ? no ultimo nome), um por vez em fn:
 * path completo e shown (pasta como foi escrita + nome achado). Sem * e ?
 * fn recebe spec como esta. Quantos; -1 nenhum, -2 pasta/unidade invalida.
 * fn devolvendo nao zero para. Usado por type, cat, find, grep e tail. */
typedef int (*drives_glob_fn)(const char* path, const char* shown, void* ctx);
int drives_glob(const char* spec, drives_glob_fn fn, void* ctx);
/* Itens de uma pasta ("U:\\SRC"). Quantos; -1 se nao e pasta. */
int drives_items(const char* path, struct dir_item* out, int max);
/* Nome longo inteiro de path (o ultimo nome). 0 achou; -1 nao. */
int drives_long_name(const char* path, char* out, int max);
/* file_list com os nomes longos inteiros (o desktop do WIN). */
int file_list_long(const char* path, char* out, int max);
/* k_direntl dos programas: uma entrada com o nome longo inteiro. */
struct dir_item_long {
  char name[256];
  uint32_t size;
  uint16_t date;
  uint16_t time;
  uint8_t dir;
  uint8_t pad[3];
};
/* Como drives_items, mas com o nome longo inteiro de cada item. Nos drivers
 * novos (ext == LONG) e na FAT do kernel e uma varredura so; -2 = a unidade
 * nao tem o atalho e quem chamou deve usar long_name por item. */
int drives_items_long(const char* path, struct dir_item_long* out, int max);
/* A entrada de um arquivo ou pasta so (o stat de um arquivo), sem listar a
 * pasta inteira: no FAT32.DLL (abi 6) e no fat.c e uma busca. 0 achou. */
int drives_entry(const char* path, struct dir_item_long* out);
void drives_list(char letter);
int drives_names(char letter, char out[][32], int max);
char path_letter(const char* path);
int drives_enum_paths(char out[][48], int max);
