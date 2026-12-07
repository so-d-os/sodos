/* libelf.h (SODOS) - o pedaco da libelf que o radeonsi usa (src/amd/common:
 * ac_rtld.c e ac_rgp_elf_object_pack.c; docs/GPU.md, etapa G3): ler um ELF64
 * que ja esta na memoria, o codigo dos shaders que o compilador devolve.
 * So leitura, so ELF64 little-endian, sem arquivo. A implementacao e o
 * sodos/mesa/libelf_sodos.c, que o build-mesa.sh liga no objeto do Mesa. */
#ifndef _LIBELF_H
#define _LIBELF_H
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <elf.h>

/* o que falta no elf.h do SODOS */
#ifndef EM_AMDGPU
#define EM_AMDGPU 224
#endif
#ifndef EV_NONE
#define EV_NONE 0
#endif
#ifndef SHF_WRITE
#define SHF_WRITE 0x1
#endif
#ifndef SHF_EXECINSTR
#define SHF_EXECINSTR 0x4
#endif
#ifndef SHN_XINDEX
#define SHN_XINDEX 0xffff
#endif
#ifndef EI_OSABI
#define EI_OSABI 7
#endif
#ifndef EI_ABIVERSION
#define EI_ABIVERSION 8
#endif
#ifndef ET_REL
#define ET_REL 1
#endif
#ifndef ELFOSABI_NONE
#define ELFOSABI_NONE 0
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
   ELF_C_NULL = 0,
   ELF_C_READ,
   ELF_C_RDWR,
   ELF_C_WRITE,
   ELF_C_CLR,
   ELF_C_SET,
   ELF_C_FDDONE,
   ELF_C_FDREAD,
   ELF_C_READ_MMAP,
   ELF_C_RDWR_MMAP,
   ELF_C_WRITE_MMAP,
   ELF_C_READ_MMAP_PRIVATE,
   ELF_C_EMPTY,
   ELF_C_NUM
} Elf_Cmd;

typedef enum {
   ELF_T_BYTE = 0
} Elf_Type;

typedef enum {
   ELF_K_NONE = 0,
   ELF_K_AR,
   ELF_K_COFF,
   ELF_K_ELF,
   ELF_K_NUM
} Elf_Kind;

typedef struct {
   void *d_buf;
   Elf_Type d_type;
   unsigned int d_version;
   size_t d_size;
   int64_t d_off;
   size_t d_align;
} Elf_Data;

typedef struct Elf Elf;
typedef struct Elf_Scn Elf_Scn;

unsigned int elf_version(unsigned int version);
Elf *elf_memory(char *image, size_t size);
int elf_end(Elf *elf);
Elf_Kind elf_kind(Elf *elf);
Elf64_Ehdr *elf64_getehdr(Elf *elf);
Elf64_Shdr *elf64_getshdr(Elf_Scn *scn);
Elf_Scn *elf_getscn(Elf *elf, size_t index);
Elf_Scn *elf_nextscn(Elf *elf, Elf_Scn *scn);
size_t elf_ndxscn(Elf_Scn *scn);
Elf_Data *elf_getdata(Elf_Scn *scn, Elf_Data *data);
Elf_Data *elf_rawdata(Elf_Scn *scn, Elf_Data *data);
int elf_getshdrnum(Elf *elf, size_t *dst);
int elf_getshdrstrndx(Elf *elf, size_t *dst);
char *elf_strptr(Elf *elf, size_t index, size_t offset);
int elf_errno(void);
const char *elf_errmsg(int error);

#ifdef __cplusplus
}
#endif
#endif
