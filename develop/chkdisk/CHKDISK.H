/* CHKDISK.H - CHKDISK do SODOS: verifica um volume FAT12/FAT16/FAT32 e
 * relaciona o que esta faltando ou errado. So LE o disco: nada e gravado.
 * A correcao (/F) ainda nao existe: o /F so mostra o que seria feito.
 * Compila com o CC do proprio sistema:
 *   cc -o CHKDISK.EXE chkdisk.c fonte.c verifica.c */
#ifndef CHKDISK_H
#define CHKDISK_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <so.h>

typedef unsigned long long u64;

/* ---------- FONTE.C: de onde vem os setores ---------- */
#define F_NADA 0
#define F_NVME 1     /* SSD NVMe (o D: ou uma particao de outro SSD) */
#define F_ARQ 2      /* imagem de disco num arquivo */

struct fonte {
  int tipo;
  int disco;         /* F_NVME: numero do SSD (0 = o do D:) */
  int part;          /* numero da particao na tabela (1..); 0 = sem tabela */
  u64 base;          /* primeiro setor (512 bytes) do volume */
  u64 setores;       /* tamanho da particao em setores; 0 = nao se sabe */
  FILE* f;
  int em_uso;        /* 1: e o D: montado; o sistema pode gravar durante a leitura */
  char nome[120];
};
extern struct fonte fonte;

/* 0 ok; senao msg diz o motivo. */
int fonte_abre_d(char* msg, int max);
int fonte_abre_nvme(int disco, int part, char* msg, int max);
int fonte_abre_arq(const char* arq, int part, char* msg, int max);
/* Setores de 512 bytes, relativos ao comeco do volume. 0 ok. */
int fonte_le(u64 lba, unsigned n, void* buf);
void fonte_fecha(void);

unsigned r16(const unsigned char* p);
unsigned r32(const unsigned char* p);
u64 r64(const unsigned char* p);
/* 1 se o setor parece um setor de boot FAT (BPB coerente). */
int eh_boot_fat(const unsigned char* b);

/* ---------- CHKDISK.C: relatorio ---------- */
/* Tipos de problema. A tabela em CHKDISK.C da a gravidade, o nome e a
 * correcao que o /F faria. */
enum {
  P_BOOT,          /* setor de boot / BPB */
  P_BOOT_COPIA,    /* copia do boot (FAT32, setor 6) diferente */
  P_FSINFO,        /* FSInfo ausente ou com assinatura errada */
  P_FSINFO_LIVRE,  /* contagem de livres do FSInfo errada */
  P_SUJO,          /* volume marcado como sujo / com erro */
  P_MIDIA,         /* FAT[0] nao confere com o byte de midia */
  P_FAT_COPIA,     /* copias da FAT diferentes */
  P_PONTEIRO,      /* entrada da FAT aponta para fora do disco */
  P_LEITURA,       /* setor que nao foi lido */
  P_SUPERFICIE,    /* /V: cluster em uso que nao le */
  P_INICIO,        /* primeiro cluster invalido / falta cluster */
  P_CAD_LIVRE,     /* cadeia passa por cluster livre na FAT */
  P_CAD_RUIM,      /* cadeia passa por cluster marcado ruim */
  P_LACO,          /* cadeia em laco */
  P_CRUZADO,       /* cluster de dois arquivos */
  P_TAM_FALTA,     /* tamanho maior que a cadeia: faltam clusters */
  P_TAM_SOBRA,     /* cadeia maior que o tamanho */
  P_DOT,           /* "." e ".." ausentes ou errados */
  P_NOME,          /* nome 8.3 invalido */
  P_LFN,           /* pedaco de nome longo orfao/quebrado */
  P_DUPLICADO,     /* dois nomes iguais na mesma pasta */
  P_ATRIB,         /* atributos ou campos estranhos */
  P_PROFUNDO,      /* pastas fundas demais */
  P_PERDIDO,       /* cadeias em uso sem dono */
  N_TIPOS
};

extern int opt_todos;      /* /T: mostra todas as linhas de cada tipo */
extern int opt_verifica;   /* /V: le todos os clusters em uso */
extern int calado;         /* 1: prob() so conta (segunda passada) */

/* /X: arquivo que recebe as estruturas do volume (0 sem /X). Formato:
 * "CHKDSKX1", u64 bytes do volume; depois registros u64 posicao em bytes,
 * u32 tamanho, dados. XIMG.PY remonta uma imagem esparsa para o fsck.fat. */
extern FILE* xp;
void exporta(u64 pos, const void* p, unsigned n);

void prob(int tipo, const char* fmt, ...);
/* Texto para a tela e para o relatorio (/L). */
void diz(const char* fmt, ...);
/* So na tela (progresso). */
void progresso(const char* fmt, ...);

/* ---------- VERIFICA.C ---------- */
/* 0 verificou (mesmo com problemas); -1 nao deu para verificar. */
int verifica(void);

#endif
