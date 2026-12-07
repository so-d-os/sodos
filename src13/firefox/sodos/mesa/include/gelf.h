/* gelf.h (SODOS) - so os tipos GElf (= ELF64); as funcoes que o radeonsi
 * chama estao no libelf.h. Ver o cabecalho do libelf.h. */
#ifndef _GELF_H
#define _GELF_H
#include <libelf.h>

typedef Elf64_Ehdr GElf_Ehdr;
typedef Elf64_Shdr GElf_Shdr;
typedef Elf64_Sym GElf_Sym;
typedef Elf64_Rel GElf_Rel;
typedef Elf64_Rela GElf_Rela;
typedef Elf64_Nhdr GElf_Nhdr;
typedef Elf64_Addr GElf_Addr;
typedef Elf64_Off GElf_Off;
typedef Elf64_Xword GElf_Xword;
typedef Elf64_Word GElf_Word;
typedef Elf64_Half GElf_Half;

#endif
