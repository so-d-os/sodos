/* nvme.h - Particao FAT do SODOS num SSD NVMe, por polling.
 *
 * O driver liga o primeiro controlador NVMe do PCI (classe 01 08 02), le a
 * GPT do namespace 1 e procura uma particao "Microsoft basic data" cujo
 * setor de boot seja FAT com o rotulo SODOSHD. So essa particao aparece:
 * o disco DISK_NVME comeca no setor 0 dela e termina no fim dela, entao o
 * D: nao alcanca as outras particoes do SSD (o Linux, o /home, a ESP...).
 * Os outros SSDs NVMe do PC so sao lidos (nvme_disk_*), e so se grava neles
 * por uma janela numa particao do Linux (nvme_part_*, o -b do WSL.EXE). */
#pragma once
#include <stdint.h>

/* 0 com a particao pronta (chamar de novo nao refaz nada). <0 sem NVMe,
 * sem GPT ou sem a particao SODOSHD; o motivo vai para a serial. */
int nvme_init(void);

/* Setores de 512 bytes da particao; 0 sem ela. */
uint32_t nvme_sectors(void);

/* Setor inicial da particao no SSD (so para mostrar). */
uint64_t nvme_part_lba(void);

/* Modelo do SSD, ex.: "NVMe SSD Controller MAP1202". */
const char* nvme_name(void);

/* count setores (1..256) a partir de lba, relativo a particao. 0 = ok.
 * Fora da particao devolve -1 sem tocar no SSD. */
int nvme_read(uint32_t lba, uint32_t count, void* buf);
int nvme_write(uint32_t lba, uint32_t count, const void* buf);

/* Leitura crua do namespace 1 inteiro (lba absoluto no SSD), so leitura.
 * Funciona mesmo sem particao SODOSHD (usa o primeiro SSD). E o que o
 * WSL.EXE usa para achar o NTFS do Windows. 0 ok; <0 erro. */
int nvme_raw_read(uint64_t lba, uint32_t count, void* buf);
/* Setores do namespace 1; 0 sem SSD. */
uint64_t nvme_raw_sectors(void);

/* Todos os SSDs NVMe do PC, so leitura. O disco 0 e o de cima (o da
 * SODOSHD, ou o primeiro); 1.. sao os outros, ligados na primeira consulta.
 * Nenhuma destas funcoes grava em disco nenhum. */
typedef struct {
  uint64_t sectors;            /* setores de 512 bytes do namespace 1; 0 sem SSD */
  uint64_t part_lba;           /* disco 0: inicio da SODOSHD; 0 nos outros */
  uint32_t part_secs;          /* disco 0: tamanho da SODOSHD; 0 nos outros */
  uint32_t pci;                /* barramento << 8 | disp << 3 | funcao */
  char name[44];               /* modelo, terminado em 0 */
} nvme_disk_info_t;
int nvme_disk_count(void);
int nvme_disk_read(int disk, uint64_t lba, uint32_t count, void* buf);
/* 0 ok; -1 disco que nao existe; -2 existe mas nao ligou. */
int nvme_disk_info(int disk, nvme_disk_info_t* out);

/* Janela numa particao de um SSD, para a VM do WSL usar como disco ou para o
 * mount nvme. A particao (1..) vem da GPT do SSD; rw so em particao do Linux
 * (dados ou swap) de um SSD que nao e o do D:. No SSD do D: (disco 0) so
 * abre para leitura e nunca a propria SODOSHD. Cada abertura tem a sua
 * janela, com o pid do dono; a mesma particao so abre mais de uma vez se
 * nenhuma grava. Devolve o numero da janela (>= 0) ou <0: -1 disco
 * invalido, rw no disco 0 ou a SODOSHD,
 * -2 sem a particao, -3 rw em particao que nao e do Linux, -4 sem janela
 * livre, -5 particao ja aberta por outro e um dos dois grava. Os acessos
 * sao relativos a particao e recusados (-1) se passam do fim dela; gravar
 * numa janela ro da -4; numero que nao e de janela aberta, -2. As gravacoes
 * so vao para a midia com certeza depois do nvme_part_flush. */
typedef struct {
  uint64_t lba;                /* inicio da particao no SSD */
  uint64_t secs;               /* tamanho em setores de 512 bytes */
} nvme_part_info_t;
int nvme_part_open(int disk, int part, int rw, uint32_t pid, nvme_part_info_t* out);
int nvme_part_io(int h, int write, uint64_t lba, uint32_t count, void* buf);
int nvme_part_flush(int h);
/* Fecha h se for de pid (0 = qualquer). Faz o flush antes. */
void nvme_part_close(int h, uint32_t pid);
/* Fecha as janelas do programa pid, que saiu (kexp_release_pid). */
void nvme_part_release_pid(uint32_t pid);

/* Temperatura do SSD em graus C (log SMART); -1000 sem leitura. Com o BKL. */
int nvme_temp_c(void);
