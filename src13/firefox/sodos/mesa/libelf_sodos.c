/*
 * libelf_sodos.c - libelf minima do SODOS para o radeonsi (docs/GPU.md, etapa
 * G3). O ac_rtld.c do Mesa abre com elf_memory o ELF64 que o compilador dos
 * shaders devolve e le cabecalho, secoes, dados e nomes; nada mais. Aqui so
 * isso: ELF64 little-endian na memoria, so leitura. Os cabecalhos sao
 * copiados (a imagem pode nao estar alinhada); os dados das secoes apontam
 * para dentro da imagem, como na libelf com ELF_C_READ_MMAP.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <libelf.h>

struct Elf_Scn {
   Elf *elf;
   size_t indice;
   Elf64_Shdr shdr;
   Elf_Data dados;
   int dados_prontos;
};

struct Elf {
   const char *imagem;
   size_t tam;
   Elf64_Ehdr ehdr;
   size_t n_secoes;
   size_t strndx;
   Elf_Scn *secoes;
};

enum {
   ERRO_NENHUM = 0,
   ERRO_VERSAO,
   ERRO_ARGUMENTO,
   ERRO_FORMATO,
   ERRO_MEMORIA,
   ERRO_INDICE,
   ERRO_NUM
};

static const char *const mensagens[ERRO_NUM] = {
   "sem erro",
   "versao do ELF desconhecida",
   "argumento invalido",
   "nao e um ELF64 little-endian valido",
   "sem memoria",
   "indice ou deslocamento fora do ELF",
};

static unsigned int versao = EV_NONE;
static int ultimo_erro;                    /* so diagnostico: sem TLS */

static void *falha(int e)
{
   ultimo_erro = e;
   return NULL;
}

unsigned int elf_version(unsigned int v)
{
   unsigned int antes = versao == EV_NONE ? EV_CURRENT : versao;
   if (v == EV_NONE)
      return antes;
   if (v != EV_CURRENT) {
      ultimo_erro = ERRO_VERSAO;
      return EV_NONE;
   }
   versao = v;
   return antes;
}

/* a faixa [desl, desl + n) cabe na imagem */
static int cabe(const Elf *e, uint64_t desl, uint64_t n)
{
   return desl <= e->tam && n <= e->tam - desl;
}

Elf *elf_memory(char *imagem, size_t tam)
{
   Elf *e;
   Elf64_Shdr zero;
   size_t i;
   if (versao == EV_NONE)
      return falha(ERRO_VERSAO);
   if (!imagem || tam < sizeof(Elf64_Ehdr))
      return falha(ERRO_ARGUMENTO);
   e = calloc(1, sizeof(*e));
   if (!e)
      return falha(ERRO_MEMORIA);
   e->imagem = imagem;
   e->tam = tam;
   memcpy(&e->ehdr, imagem, sizeof(e->ehdr));
   if (memcmp(e->ehdr.e_ident, "\177ELF", 4) != 0 || e->ehdr.e_ident[EI_CLASS] != ELFCLASS64 ||
       e->ehdr.e_ident[EI_DATA] != ELFDATA2LSB)
      goto formato;
   e->n_secoes = e->ehdr.e_shnum;
   e->strndx = e->ehdr.e_shstrndx;
   if (e->ehdr.e_shoff) {
      if (e->ehdr.e_shentsize != sizeof(Elf64_Shdr) || !cabe(e, e->ehdr.e_shoff, sizeof(Elf64_Shdr)))
         goto formato;
      /* mais de 0xff00 secoes: o numero e o indice dos nomes ficam na secao 0 */
      memcpy(&zero, imagem + e->ehdr.e_shoff, sizeof(zero));
      if (e->n_secoes == 0)
         e->n_secoes = (size_t)zero.sh_size;
      if (e->strndx == SHN_XINDEX)
         e->strndx = zero.sh_link;
      if (!e->n_secoes || e->n_secoes > (tam - e->ehdr.e_shoff) / sizeof(Elf64_Shdr))
         goto formato;
   } else {
      e->n_secoes = 0;
   }
   if (e->n_secoes) {
      e->secoes = calloc(e->n_secoes, sizeof(Elf_Scn));
      if (!e->secoes) {
         free(e);
         return falha(ERRO_MEMORIA);
      }
      for (i = 0; i < e->n_secoes; i++) {
         e->secoes[i].elf = e;
         e->secoes[i].indice = i;
         memcpy(&e->secoes[i].shdr, imagem + e->ehdr.e_shoff + i * sizeof(Elf64_Shdr), sizeof(Elf64_Shdr));
      }
   }
   return e;

formato:
   free(e);
   return falha(ERRO_FORMATO);
}

int elf_end(Elf *e)
{
   if (e) {
      free(e->secoes);
      free(e);
   }
   return 0;
}

Elf_Kind elf_kind(Elf *e)
{
   return e ? ELF_K_ELF : ELF_K_NONE;
}

Elf64_Ehdr *elf64_getehdr(Elf *e)
{
   if (!e)
      return falha(ERRO_ARGUMENTO);
   return &e->ehdr;
}

Elf64_Shdr *elf64_getshdr(Elf_Scn *s)
{
   if (!s)
      return falha(ERRO_ARGUMENTO);
   return &s->shdr;
}

Elf_Scn *elf_getscn(Elf *e, size_t i)
{
   if (!e)
      return falha(ERRO_ARGUMENTO);
   if (i >= e->n_secoes)
      return falha(ERRO_INDICE);
   return &e->secoes[i];
}

/* NULL = a primeira depois da 0 */
Elf_Scn *elf_nextscn(Elf *e, Elf_Scn *s)
{
   size_t i;
   if (!e)
      return falha(ERRO_ARGUMENTO);
   i = s ? s->indice + 1 : 1;
   return i < e->n_secoes ? &e->secoes[i] : NULL;
}

size_t elf_ndxscn(Elf_Scn *s)
{
   if (!s) {
      ultimo_erro = ERRO_ARGUMENTO;
      return SHN_UNDEF;
   }
   return s->indice;
}

/* um Elf_Data por secao: a primeira chamada (data NULL) o devolve, a seguinte NULL */
Elf_Data *elf_getdata(Elf_Scn *s, Elf_Data *data)
{
   Elf *e;
   if (!s)
      return falha(ERRO_ARGUMENTO);
   if (data)
      return NULL;
   e = s->elf;
   if (!s->dados_prontos) {
      memset(&s->dados, 0, sizeof(s->dados));
      s->dados.d_type = ELF_T_BYTE;
      s->dados.d_version = EV_CURRENT;
      s->dados.d_size = (size_t)s->shdr.sh_size;
      s->dados.d_align = s->shdr.sh_addralign ? (size_t)s->shdr.sh_addralign : 1;
      if (s->shdr.sh_type != SHT_NOBITS && s->shdr.sh_size) {
         if (!cabe(e, s->shdr.sh_offset, s->shdr.sh_size))
            return falha(ERRO_INDICE);
         s->dados.d_buf = (void *)(e->imagem + s->shdr.sh_offset);
      }
      s->dados_prontos = 1;
   }
   return &s->dados;
}

Elf_Data *elf_rawdata(Elf_Scn *s, Elf_Data *data)
{
   return elf_getdata(s, data);
}

int elf_getshdrnum(Elf *e, size_t *dst)
{
   if (!e || !dst) {
      ultimo_erro = ERRO_ARGUMENTO;
      return -1;
   }
   *dst = e->n_secoes;
   return 0;
}

int elf_getshdrstrndx(Elf *e, size_t *dst)
{
   if (!e || !dst) {
      ultimo_erro = ERRO_ARGUMENTO;
      return -1;
   }
   *dst = e->strndx;
   return 0;
}

char *elf_strptr(Elf *e, size_t i, size_t desl)
{
   const Elf64_Shdr *sh;
   const char *p;
   if (!e)
      return falha(ERRO_ARGUMENTO);
   if (i >= e->n_secoes)
      return falha(ERRO_INDICE);
   sh = &e->secoes[i].shdr;
   if (sh->sh_type != SHT_STRTAB || desl >= sh->sh_size || !cabe(e, sh->sh_offset, sh->sh_size))
      return falha(ERRO_INDICE);
   p = e->imagem + sh->sh_offset;
   /* o nome termina dentro da secao */
   if (!memchr(p + desl, 0, (size_t)sh->sh_size - desl))
      return falha(ERRO_FORMATO);
   return (char *)(p + desl);
}

int elf_errno(void)
{
   int e = ultimo_erro;
   ultimo_erro = ERRO_NENHUM;
   return e;
}

/* nunca NULL: o Mesa passa a mensagem direto para um "%s" */
const char *elf_errmsg(int erro)
{
   if (erro == -1 || erro == 0)
      erro = ultimo_erro;
   if (erro < 0 || erro >= ERRO_NUM)
      return "erro desconhecido";
   return mensagens[erro];
}
