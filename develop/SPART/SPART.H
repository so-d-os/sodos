/* SPART.H - SPART do SODOS: particionador e montador de discos no modo texto.
 * Telas no padrao do TOP (src13/top): janelas com sombra, bordas e blocos
 * desenhados com k_font_set; barra de cima com abas e barra de teclas do MC.
 * Compila com o CC do proprio sistema:
 *   cc -o SPART.EXE spart.c tela.c disco.c grava.c partes.c monta.c */
#ifndef SPART_H
#define SPART_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>

/* ---------- desenhos trocados na fonte (0xC0-0xDF, como no TOP) ---------- */
#define G_BL 0xC0
#define G_BR 0xC1
#define G_HB 0xC2
#define G_VL 0xC3
#define G_VR 0xC4
#define G_CLOSE 0xC5
#define G_SEPL 0xC6
#define G_SEPH 0xC7
#define G_SEPR 0xC8
#define G_BTNL 0xC9
#define G_BTNR 0xCA
#define G_CHK 0xCB
#define G_CHKON 0xCC
#define G_RAD 0xCD
#define G_RADON 0xCE
#define G_TICK 0xCF
#define G_PB0 0xD0     /* barra: G_PB0 + 0..4 quartos */
#define G_MAPF 0xD5    /* espaco livre */
#define G_MAPU 0xD6    /* bloco de particao */
#define G_MAPB 0xD7    /* bloco da particao escolhida */
#define G_ARROW 0xD8
#define G_DESK 0xD9
#define G_MAPH 0xDA    /* bloco de particao nova (ainda nao gravada) */
#define G_MAPR 0xDB    /* area da tabela (GPT) */
#define G_DOWN 0xDC

#define G_BASE 0xC0
#define N_GLIFOS 29

/* ---------- cores (fundo << 4 | frente); k_blink(0) libera fundos 8-15 ---------- */
#define COR(fundo, frente) (((fundo) << 4) | (frente))
#define PRETO 0
#define AZUL 1
#define VERDE 2
#define CIANO 3
#define VERMELHO 4
#define MAGENTA 5
#define MARROM 6
#define CINZA 7
#define ESCURO 8
#define AZUL_CLARO 9
#define VERDE_CLARO 10
#define CIANO_CLARO 11
#define VERMELHO_CLARO 12
#define MAGENTA_CLARO 13
#define AMARELO 14
#define BRANCO 15

#define C_JANELA COR(AZUL_CLARO, BRANCO)
#define C_BORDA COR(AZUL_CLARO, BRANCO)
#define C_TITULO COR(BRANCO, AZUL)
#define C_FORTE COR(AZUL_CLARO, BRANCO)
#define C_FRACO COR(AZUL_CLARO, AZUL)
#define C_SELECAO COR(BRANCO, AZUL)
#define C_FUNDO COR(PRETO, AZUL)
#define C_MENU COR(CIANO, PRETO)
#define C_MENUSEL COR(PRETO, BRANCO)
#define C_MENUHOT COR(CIANO, AMARELO)
#define C_TECLA COR(PRETO, CINZA)
#define C_ROTULO COR(CIANO, PRETO)
#define C_PAINEL COR(AZUL, CINZA)
#define C_CABECA COR(AZUL, AMARELO)
#define C_CAMPO COR(CIANO, PRETO)
#define C_PERIGO COR(VERMELHO, BRANCO)

/* ---------- teclas de k_getc ---------- */
#define K_UP 0x100
#define K_DOWN 0x101
#define K_LEFT 0x102
#define K_RIGHT 0x103
#define K_PGUP 0x104
#define K_PGDN 0x105
#define K_HOME 0x106
#define K_END 0x107
#define K_DEL 0x108
#define K_F(n) (0x140 + (n))
#define K_ESC 27
#define K_ENTER '\n'
#define K_TAB '\t'
#define K_BS 8
#define K_EOF 26
#define K_NADA (-1)
#define K_RESIZE 0x1F0

/* ---------- TELA.C ---------- */
#define TMAXC 256
#define TMAXR 96
extern int COLS, ROWS;
int tela_inicia(void);   /* -1 fora da tela de texto (WIN, saida desviada) */
void tela_fim(void);
void tela_mostra(void);
void poe(int r, int c, int ch, int cor);
void texto(int r, int c, const char* s, int cor);
void textow(int r, int c, const char* s, int w, int cor);
void linha(int r, int c, int n, int ch, int cor);
void pinta(int r, int c, int n, int cor);
int tam(const char* s);
void fundo(void);
/* aba = 0 discos, 1 unidades */
void menu_topo(int aba);
void teclas(const char* const* rotulos);
void janela(int r, int c, int h, int w, const char* titulo);
void separador(int r, int c, int w);
void botao(int r, int c, const char* s, int sel);
void barra(int r, int c, int w, unsigned feito, unsigned total);
int tecla(int ms);
void aviso(const char* titulo, const char* msg);
int pergunta(const char* titulo, const char* msg);
/* Campo de texto: buf ja vem com o valor inicial. 1 Enter, 0 Esc. */
int entrada(const char* titulo, const char* msg, char* buf, int max);
/* Lista de opcoes; devolve o indice escolhido ou -1 (Esc). */
int escolhe(const char* titulo, const char* const* itens, int n, int sel);

/* ---------- DISCO.C ---------- */
#define MAX_DISCOS 8
#define MAX_PART 128
#define MIB 2048ull          /* setores de 512 bytes num MB */

/* Tabela do disco */
#define TAB_NADA 0
#define TAB_GPT 1
#define TAB_MBR 2

/* Origem de uma linha da lista */
#define P_LIVRE 0    /* espaco sem particao */
#define P_PART 1     /* particao */

struct part {
  int tipo_linha;            /* P_LIVRE ou P_PART */
  int num;                   /* numero na tabela (1..); 0 = nova, ainda sem numero */
  int slot;                  /* entrada da GPT (0..); -1 = nova */
  unsigned long long ini, fim;   /* setores, inclusive */
  unsigned char tipo[16];    /* GUID do tipo (GPT) */
  unsigned char guid[16];    /* GUID unico (GPT) */
  unsigned char cru[128];    /* entrada da GPT como foi lida (nome UTF-16 inteiro) */
  unsigned mbr_tipo;         /* MBR */
  char nome[40];             /* nome da GPT */
  char fs[16];               /* ext4, NTFS, FAT32... */
  char rotulo[24];
  char extra[48];            /* livres, ultima montagem, hibernado... */
  int letra;                 /* unidade montada ('W'); 0 nenhuma */
  int nova;                  /* 1 criada aqui, nao gravada */
  int mudou;                 /* 1 nome ou tipo trocado, nao gravado */
};

struct disco {
  int existe;                /* 1 ligou */
  char modelo[44];
  unsigned pci;
  unsigned long long setores;
  unsigned long long sodos_lba;  /* disco 0: SODOSHD (o D:) */
  unsigned sodos_secs;
  int tabela;                /* TAB_* */
  /* GPT */
  unsigned char hdr[512];    /* cabecalho primario como foi lido */
  unsigned long long prim_uso, ult_uso;  /* primeiro e ultimo setor utilizavel */
  unsigned n_ent, tam_ent;
  unsigned long long ent_lba;
  int gpt_ruim;              /* 1 cabecalho ou entradas com CRC errado */
  /* linhas: particoes e espacos livres, por ordem de setor */
  struct part p[MAX_PART];
  int n;
  int apagadas;              /* particoes apagadas e nao gravadas */
  int pendente;              /* ha mudanca nao gravada */
};

extern struct disco discos[MAX_DISCOS];
extern int n_discos;
extern int kernel_novo;       /* 1 com k_nvme_disk_* (ve todos os SSDs) */

void disco_inicia(void);
/* Le de novo a tabela do disco d (perde o que nao foi gravado). */
int disco_le(int d);
/* Reconta os espacos livres entre as particoes (depois de criar/apagar). */
void disco_refaz_livres(struct disco* dk);
int disco_le_setores(int d, unsigned long long lba, unsigned count, void* buf);
/* k_nvme_disk_write do kernel (so nas areas da tabela); 0 se nao ha. */
int disco_pode_gravar(void);
int disco_grava_setores(int d, unsigned long long lba, unsigned count, const void* buf);
const char* nome_tipo_gpt(const unsigned char* g);
const char* nome_tipo_mbr(unsigned t);
/* "512 MB", "1,5 GB", "931 GB", "1,8 TB" */
void fmt_setores(char* out, unsigned long long setores);
unsigned r16(const unsigned char* p);
unsigned r32(const unsigned char* p);
unsigned long long r64(const unsigned char* p);
void w32(unsigned char* p, unsigned v);
void w64(unsigned char* p, unsigned long long v);

/* Tipos que da para escolher ao criar ou trocar */
#define N_TIPOS 5
extern const char* const tipos_nome[N_TIPOS];
extern const unsigned char tipos_guid[N_TIPOS][16];

/* ---------- GRAVA.C ---------- */
unsigned crc32(const unsigned char* p, unsigned n, unsigned crc);
/* Grava a GPT do disco d com as linhas de discos[d]. 0 ok; msg recebe o motivo. */
int grava_gpt(int d, char* msg, int max);

/* ---------- MONTA.C ---------- */
/* Le as montagens que o SPART fez (D:\SODOS\SPART.MNT) e marca as letras. */
void monta_le(void);
/* Letra em que a particao (disco, num) esta montada; 0 nenhuma. */
int monta_letra(int d, int num);
/* Monta a particao numa letra pelo mount nvme. 0 ok; msg recebe a saida. */
int monta(int d, int num, int letra, char* msg, int max);
/* Desmonta a letra. 0 ok. */
int desmonta(int letra, char* msg, int max);
/* Primeira letra livre boa para montar (de W para tras); 0 nenhuma. */
int letra_livre(void);
/* Tela das unidades. 1 = proxima aba, 0 = sair. */
int tela_unidades(void);

/* ---------- PARTES.C ---------- */
/* Tela dos discos. 1 = proxima aba, 0 = sair. */
int tela_partes(void);

#endif
