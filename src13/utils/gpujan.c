/* gpujan.c - GPUJAN.EXE: confere a janela com superficie na VRAM (G4d, etapa
 * J2 de docs/GPU.md). Precisa do WIN com o AMDGFX.DLL (k_gpu) e de um kernel
 * com k_gui_win_gpu.
 *
 * Abre uma janela, pinta o conteudo da RAM de cinza com um aviso ("se voce
 * le isto, a placa nao copiou") e cria um BO na VRAM do tamanho da janela,
 * que a CPU anima (faixas que correm e um quadrado que quica). O BO vira a
 * superficie da janela (k_gui_win_gpu) e cada quadro e avisado por
 * k_gui_win_gpu_present: a placa copia o visivel direto para a tela.
 *
 * O titulo mostra quadros por segundo, o retorno do ultimo present e o modo.
 * Teclas: r alterna VRAM / RAM (k_gui_win_gpu 0), p pausa a animacao, Esc sai.
 * Para conferir: mover, minimizar e sobrepor janelas, abrir o menu Iniciar
 * por cima (a copia para; o menu nao pode piscar nem ficar apagado). */
#include <stdio.h>
#include <string.h>
#include <so.h>

#define EV_KEY 2
#define EV_CLOSE 3
#define EV_RESIZE 9

typedef int (*f_gpu)(int id, int bo, unsigned pitch, unsigned alt);
typedef int (*f_pres)(int id);

static struct k_gpu bo;
static unsigned bw, bh;
static f_gpu win_gpu;
static f_pres win_pres;

static void pinta_ram(int w, int h) {
  static const char a1[] = "GPUJAN: conteudo da RAM (k_gui_fill).";
  static const char a2[] = "No modo VRAM, se voce le isto, a placa nao copiou esta parte.";
  k_gui_fill(0, 0, w, h, 0x404040);
  k_gui_text(16, 16, a1, (int)strlen(a1), 0xFFFFFF, 0x404040, 0);
  k_gui_text(16, 40, a2, (int)strlen(a2), 0xFFFF80, 0x404040, 0);
  k_gui_present();
}

static void solta_bo(void) {
  if (bo.id > 0) {
    struct k_gpu s;
    memset(&s, 0, sizeof(s));
    s.id = bo.id;
    k_gpu(KG_SOLTA, &s);
  }
  memset(&bo, 0, sizeof(bo));
}

static int cria_bo(int w, int h) {
  int r;
  solta_bo();
  bw = (unsigned)w;
  bh = (unsigned)h;
  bo.tam = (unsigned long long)bw * bh * 4u;
  bo.flags = KG_CPU;
  r = k_gpu(KG_VRAM, &bo);
  if (r < 0 || !bo.cpu) {
    printf("GPUJAN: KG_VRAM de %ux%u falhou (%d, cpu %llx)\n", bw, bh, r, bo.cpu);
    solta_bo();
    return -1;
  }
  return 0;
}

static void desenha(unsigned t) {
  volatile unsigned* p = (volatile unsigned*)(unsigned long)bo.cpu;
  unsigned x, y, q = bh / 4 < 40 ? 40 : bh / 4;
  unsigned px = bw > q ? (t * 7) % (2 * (bw - q)) : 0, py = bh > q ? (t * 5) % (2 * (bh - q)) : 0;
  if (bw > q && px >= bw - q) px = 2 * (bw - q) - px;
  if (bh > q && py >= bh - q) py = 2 * (bh - q) - py;
  for (y = 0; y < bh; y++) {
    volatile unsigned* l = p + (unsigned long)y * bw;
    unsigned g = (y * 255u) / (bh ? bh : 1);
    for (x = 0; x < bw; x++) {
      unsigned c = ((x + t * 4) / 32 + y / 32) & 1 ? 0x0030A0u : 0x00A03000u;
      if (x >= px && x < px + q && y >= py && y < py + q) c = 0x00FFFFFFu;
      l[x] = c | g << 8;
    }
  }
}

int main(void) {
  int w = 0, h = 0, ev[4], ram = 0, pausa = 0, rc = 0, n = 0;
  unsigned t = 0, ini;
  char tit[96];
  win_gpu = (f_gpu)k_dl_sym(0, "k_gui_win_gpu", 0);
  win_pres = (f_pres)k_dl_sym(0, "k_gui_win_gpu_present", 0);
  if (!win_gpu || !win_pres) {
    printf("GPUJAN: kernel sem k_gui_win_gpu (G4d/J2)\n");
    return 1;
  }
  if (k_gui_open_pct("GPUJAN", 50, 50) < 0) {
    printf("GPUJAN: abra pelo WIN\n");
    return 1;
  }
  k_gui_size(&w, &h);
  pinta_ram(w, h);
  if (cria_bo(w, h) < 0) return 1;
  rc = win_gpu(-1, bo.id, bw, bh);
  if (rc < 0) printf("GPUJAN: k_gui_win_gpu %d\n", rc);
  ini = k_ms();
  for (;;) {
    int tipo, espera = 16;   /* ~60 q/s: espera eventos ate 16 ms */
    while ((tipo = k_gui_event(ev, espera)) > 0) {
      espera = 0;
      if (tipo == EV_CLOSE) goto fim;
      if (tipo == EV_KEY && ev[3] == 27) goto fim;
      if (tipo == EV_KEY && (ev[3] == 'r' || ev[3] == 'R')) {
        ram = !ram;
        rc = win_gpu(-1, ram ? 0 : bo.id, bw, bh);
      }
      if (tipo == EV_KEY && (ev[3] == 'p' || ev[3] == 'P')) pausa = !pausa;
      if (tipo == EV_RESIZE) {
        k_gui_size(&w, &h);
        pinta_ram(w, h);
        win_gpu(-1, 0, 0, 0);
        if (cria_bo(w, h) < 0) goto fim;
        rc = ram ? 0 : win_gpu(-1, bo.id, bw, bh);
      }
    }
    if (tipo < 0) break;
    if (!pausa) desenha(t++);
    if (!ram) rc = win_pres(-1);
    n++;
    if (k_ms() - ini >= 1000) {
      snprintf(tit, sizeof(tit), "GPUJAN  %d q/s  present %d  %s%s", n * 1000 / (int)(k_ms() - ini), rc,
               ram ? "RAM" : "VRAM", pausa ? "  (pausa)" : "");
      k_gui_title(tit);
      n = 0;
      ini = k_ms();
    }
  }
fim:
  win_gpu(-1, 0, 0, 0);
  solta_bo();
  k_gui_close();
  return 0;
}
