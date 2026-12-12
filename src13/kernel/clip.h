/* clip.h - Area de transferencia do kernel: uma so para o WIN e o DOS. */
#pragma once

/* Era 4096: um texto maior colado no Command chegava cortado. */
#define CLIP_MAX (64 * 1024)

/* Guarda n bytes de s (corta em CLIP_MAX - 1). n < 0: ate o '\0'. */
void clip_set(const char* s, int n);
/* Copia o texto para out (com '\0') e devolve quantos bytes copiou. */
int clip_get(char* out, int max);
/* Tamanho do texto guardado. */
int clip_len(void);
/* O texto guardado, sem copiar (*n = tamanho). Vale ate o proximo clip_set. */
const char* clip_text(int* n);

/* Imagem na area de transferencia (Ctrl+Shift+S, RECORTE.EXE). Guarda o PNG
 * e o mesmo quadro como DIB do Windows (BITMAPINFOHEADER de 40 bytes e linhas
 * BGR de baixo para cima, alinhadas a 4): o WINE.DLL entrega um ou outro no
 * GetClipboardData ("PNG" e CF_DIB). Guardar uma imagem apaga o texto e
 * guardar texto apaga a imagem, como no Windows. As copias passam a ser da
 * area de transferencia (umalloc_owned dono 0); 0 se faltou memoria. */
int clip_img_set(const unsigned char* png, int png_len, const unsigned char* rgb, int w, int h);
/* fmt 0 = PNG, 1 = DIB. out NULL: so o tamanho (0 = sem imagem). */
int clip_img_get(int fmt, void* out, int max);
/* Muda a cada texto ou imagem guardados. */
unsigned clip_seq(void);
