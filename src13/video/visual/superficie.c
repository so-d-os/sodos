/* visual/superficie.c - janela com superficie na VRAM (G4d, J2).
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------- G4d, etapa J2 (docs/GPU.md): janela com superficie na VRAM ----------
 * O programa entrega um BO dele (VRAM, linear, 32 bits por pixel, pitch e
 * linhas) como o conteudo da janela (k_gui_win_gpu). A placa copia as partes
 * visiveis do BO direto para a tela pela SDMA (GPU3D_COPIA_TELA): quando o
 * programa avisa quadro novo (k_gui_win_gpu_present, sem sujar o back buffer,
 * entao a area nao e reapresentada com o conteudo velho da RAM) e depois de
 * cada present do WIN que cruze a janela (o back buffer cobriu a tela com o
 * velho). Visivel = o retangulo do conteudo menos as janelas acima (pelo z)
 * e a barra de tarefas; com menu/popup/arrasto aberto a placa nao copia. */
#define SUP_FUROS 8
struct gui_gpu_sup {
  int bo;
  uint32_t pitch, alt, pid;
  /* furos: partes do conteudo (coordenadas da janela) que mostram a RAM, os
   * menus e dialogos que o programa compoe por cima (k_gui_win_gpu_furos) */
  int nfuros;
  struct { int x, y, w, h; } furo[SUP_FUROS];
};
static struct gui_gpu_sup gui_sup[GUI_MAX];
static int gui_sup_bloq = 1;            /* o laco do WIN atualiza a cada quadro */
static int gui_sup_barra_y = 1 << 30;   /* topo da barra (ou a altura da tela) */
static uint32_t gui_sup_copias, gui_sup_falhas;

struct sup_r { int x, y, w, h; };
/* no lugar de (struct sup_r){...}: o cc do SODOS (KBUILD) nao tem literal composto */
static inline struct sup_r sup_rect(int x, int y, int w, int h) {
  struct sup_r r;
  r.x = x;
  r.y = y;
  r.w = w;
  r.h = h;
  return r;
}

/* A placa 3D esta ativa agora (o AMDGFX com o k_gpu). Sem ela (WIN ao fundo,
 * driver trocado ou parado, WINBASICO) as janelas com BO voltam aos pixels da
 * RAM: nada de furo no present nem de copia. */
static int sup_gpu_ok(void) {
  return gpu_drv && (gpu_drv->caps & GPU_CAP_3D);
}

/* Chamado pelo laco do WIN antes de compor o quadro inteiro. bloq: menu,
 * popup, item levado ou ajuste de tamanho (a placa para de copiar e o WIN
 * mostra a RAM). A RAM dessas janelas e o programa que mantem: ler o BO pela
 * janela da CPU na VRAM (nao cacheada) levava ~2 s por quadro de 1080 e
 * parava o WIN (kernel 389); o Firefox manda o que mudou para a RAM a cada
 * 0,5 s e, com o present dando -4, a cada quadro. */
static void sup_estado(int bloq, int barra_y) {
  gui_sup_bloq = bloq;
  gui_sup_barra_y = barra_y;
}

/* a menos b em ate 4 pedacos */
static int sup_menos(struct sup_r a, struct sup_r b, struct sup_r* o) {
  int n = 0, ax1 = a.x + a.w, ay1 = a.y + a.h, bx1 = b.x + b.w, by1 = b.y + b.h, y0, y1;
  if (b.x >= ax1 || bx1 <= a.x || b.y >= ay1 || by1 <= a.y) {
    o[0] = a;
    return 1;
  }
  if (b.y > a.y) o[n++] = sup_rect(a.x, a.y, a.w, b.y - a.y);
  if (by1 < ay1) o[n++] = sup_rect(a.x, by1, a.w, ay1 - by1);
  y0 = b.y > a.y ? b.y : a.y;
  y1 = by1 < ay1 ? by1 : ay1;
  if (b.x > a.x) o[n++] = sup_rect(a.x, y0, b.x - a.x, y1 - y0);
  if (bx1 < ax1) o[n++] = sup_rect(bx1, y0, ax1 - bx1, y1 - y0);
  return n;
}

#define SUP_CAP 32
/* folga em volta das janelas por cima: a moldura. A sombra (SH_R) fica de
 * fora: em cima da janela na VRAM sairia do conteudo velho da RAM. */
#define SUP_BORDA 2
/* tira r de todos os pedacos; -1 = pedacos demais */
static int sup_tira(struct sup_r* v, int n, struct sup_r r) {
  struct sup_r t[SUP_CAP], o[4];
  int i, k, m = 0, q;
  for (i = 0; i < n; i++) {
    q = sup_menos(v[i], r, o);
    for (k = 0; k < q; k++) {
      if (m == SUP_CAP) return -1;
      t[m++] = o[k];
    }
  }
  for (i = 0; i < m; i++) v[i] = t[i];
  return m;
}

/* BOX (mais abaixo): elas tem lugar na ordem das janelas (z) */
static int bx_rect(int i, int* z, int* x, int* y, int* w, int* h);
static void bx_draw_faixa(int z0, int z1, int scale);
/* Print de uma BOX (win_box_rgb): enquanto bx_so >= 0 so a caixa bx[bx_so] e as
 * janelas dela sao pintadas (BX_MAX + a: a area a, com as BOX dela). bx_some: a
 * janela i, com esse min, fica de fora. */
static int bx_so = -1;
static int bx_some(int i, int min);
static void chrome_paint_under(void);

/* partes visiveis (tela) do conteudo da janela g; -1 = nao da para dizer */
static int sup_visiveis(int g, struct sup_r* v) {
  struct gui_win* w = &gwins[g];
  struct gui_gpu_sup* s = &gui_sup[g];
  int i, n = 1, cw = w->cw < (int)s->pitch ? w->cw : (int)s->pitch;
  int chh = w->ch < (int)s->alt ? w->ch : (int)s->alt;
  int x0 = w->ox, y0 = w->oy + w->title_h, x1 = x0 + cw, y1 = y0 + chh;
  int lim_y = gui_sup_barra_y < (int)gfx_h ? gui_sup_barra_y : (int)gfx_h;
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > (int)gfx_w) x1 = (int)gfx_w;
  if (y1 > lim_y) y1 = lim_y;
  if (x1 <= x0 || y1 <= y0) return 0;
  v[0] = sup_rect(x0, y0, x1 - x0, y1 - y0);
  for (i = 0; gwins && i < GUI_MAX && n > 0; i++) {
    struct gui_win* o = &gwins[i];
    if (i == g || !o->open || bx_some(WM_MAX + i, o->min) || o->z <= w->z) continue;
    n = sup_tira(v, n, sup_rect(o->ox - SUP_BORDA, o->oy - SUP_BORDA, o->cw + 2 * SUP_BORDA,
                                      o->title_h + o->ch + 2 * SUP_BORDA));
  }
  for (i = 0; c_wins && i < WM_MAX && n > 0; i++) {
    struct wm_win* o = &c_wins[i];
    if (!o->used || bx_some(i, o->min) || o->z <= w->z) continue;
    n = sup_tira(v, n, sup_rect(o->x - SUP_BORDA, o->y - SUP_BORDA, o->w + 2 * SUP_BORDA,
                                      o->h + 2 * SUP_BORDA));
  }
  for (i = 0; n > 0; i++) {
    /* vidro de uma BOX na frente: ali a tela mostra a RAM, escurecida */
    struct sup_r b;
    int bz;
    if (!bx_rect(i, &bz, &b.x, &b.y, &b.w, &b.h)) break;
    if (bz > w->z) n = sup_tira(v, n, b);
  }
  for (i = 0; i < s->nfuros && n > 0; i++)
    n = sup_tira(v, n, sup_rect(w->ox + s->furo[i].x, w->oy + w->title_h + s->furo[i].y,
                                      s->furo[i].w, s->furo[i].h));
  for (i = 0; n > 0; i++) {
    /* a seta de uma BOX (bv_setas) esta no back buffer: a copia da placa a
     * apagava em cima do Firefox */
    struct sup_r b;
    int r = bv_seta_vista(i, &b.x, &b.y, &b.w, &b.h);
    if (r < 0) break;
    if (r) n = sup_tira(v, n, b);
  }
  return n;
}

/* o conteudo da janela g esta num BO da placa (o programa continua desenhando
 * nele com ela minimizada, ou com um menu do WIN aberto) */
static int sup_viva(int g) {
  struct gui_gpu_sup* s = &gui_sup[g];
  struct gui_win* w = gwins ? &gwins[g] : 0;
  return s->bo && w && w->open && w->pid == s->pid && sup_gpu_ok();
}

/* ... e a placa a copia para o monitor agora */
static int sup_ativa(int g) { return sup_viva(g) && !gwins[g].min && !gui_sup_bloq; }

/* ... e o print le o BO: o do monitor, so as que estao nele; o de uma BOX, as
 * dela (quem escolhe e o bx_some) */
static int sup_no_print(int g) { return bx_so >= 0 ? sup_viva(g) : sup_ativa(g); }

/* r (n 0 = a tela toda) menos as partes visiveis das janelas com BO: o que o
 * present ainda tira do back buffer. -1 = pedacos demais (present inteiro). */
static int sup_corta(const struct gpu_rect* r, int n, struct gpu_rect* o) {
  static struct sup_r a[SUP_PRES], t[SUP_PRES];   /* so o laco do WIN (BKL) */
  struct sup_r v[SUP_CAP];
  int g, i, k, m = 0, nv;
  for (g = 0; g < GUI_MAX; g++)
    if (sup_ativa(g)) break;
  if (g == GUI_MAX) return -1;   /* nenhuma: o present de sempre */
  if (!r || n <= 0) {
    a[m++] = sup_rect(0, 0, (int)gfx_w, (int)gfx_h);
  } else {
    if (n > SUP_PRES) return -1;
    for (i = 0; i < n; i++) a[m++] = sup_rect(r[i].x, r[i].y, r[i].w, r[i].h);
  }
  for (; g < GUI_MAX; g++) {
    if (!sup_ativa(g)) continue;
    nv = sup_visiveis(g, v);
    if (nv < 0) return -1;
    for (k = 0; k < nv && m > 0; k++) {
      struct sup_r q[4];
      int j, x, c, mm = 0;
      for (j = 0; j < m; j++) {
        c = sup_menos(a[j], v[k], q);
        for (x = 0; x < c; x++) {
          if (mm == SUP_PRES) return -1;
          t[mm++] = q[x];
        }
      }
      for (j = 0; j < mm; j++) a[j] = t[j];
      m = mm;
    }
  }
  for (i = 0; i < m; i++) {
    o[i].x = a[i].x;
    o[i].y = a[i].y;
    o[i].w = a[i].w;
    o[i].h = a[i].h;
  }
  return m;
}

/* copia as partes visiveis da janela g (as que cruzam lim, se houver) */
static int sup_copia(int g, const struct gpu_rect* lim, int nlim) {
  struct gui_gpu_sup* s = &gui_sup[g];
  struct gui_win* w = &gwins[g];
  struct sup_r v[SUP_CAP];
  struct gpu3d_tela t;
  int i, j, nv, rc, cx, cy, nl = lim && nlim > 0 ? nlim : 1;
  if (!sup_ativa(g)) return 0;
  nv = sup_visiveis(g, v);
  if (nv <= 0) return nv;
  for (i = 0; i < (int)sizeof(t); i++) ((uint8_t*)&t)[i] = 0;
  t.id = s->bo;
  t.pitch = s->pitch;
  t.alt = s->alt;
  cx = w->ox;
  cy = w->oy + w->title_h;
  for (i = 0; i < nv; i++) {
    for (j = 0; j < nl; j++) {
      int x0 = v[i].x, y0 = v[i].y, x1 = v[i].x + v[i].w, y1 = v[i].y + v[i].h;
      if (lim && nlim > 0) {
        if (lim[j].x > x0) x0 = lim[j].x;
        if (lim[j].y > y0) y0 = lim[j].y;
        if (lim[j].x + lim[j].w < x1) x1 = lim[j].x + lim[j].w;
        if (lim[j].y + lim[j].h < y1) y1 = lim[j].y + lim[j].h;
      }
      if (x1 <= x0 || y1 <= y0) continue;
      if (t.n == GPU3D_TELA_MAX) {   /* cheio: manda e continua */
        if (gpu_3d(GPU3D_COPIA_TELA, &t, s->pid) < 0) gui_sup_falhas++;
        t.n = 0;
      }
      t.r[t.n].sx = x0 - cx;
      t.r[t.n].sy = y0 - cy;
      t.r[t.n].dx = x0;
      t.r[t.n].dy = y0;
      t.r[t.n].w = x1 - x0;
      t.r[t.n].h = y1 - y0;
      t.n++;
    }
  }
  if (!t.n) return 0;
  rc = gpu_3d(GPU3D_COPIA_TELA, &t, s->pid);
  if (rc < 0) gui_sup_falhas++;
  else gui_sup_copias++;
  if (rc == -2 || rc == -1) {
    /* o BO sumiu (o programa soltou, o driver recomecou) ou a SDMA parou: a
     * janela volta aos pixels da RAM em vez de ficar com a area sem nada; o
     * proximo k_gui_win_gpu_present do programa da -1 e ele volta a RAM */
    s->bo = 0;
    s->nfuros = 0;
    win_api_dirty |= 2;
    if (gpu_drv) gfx_dmg_add(w->ox, w->oy, w->cw, w->title_h + w->ch);
  }
  return rc;
}

static void sup_apos_present(const struct gpu_rect* r, int n) {
  int g;
  for (g = 0; g < GUI_MAX; g++)
    if (gui_sup[g].bo) (void)sup_copia(g, r, n);
}

/* Print (prtscr_save, linha a linha): onde a tela mostra um BO, os pixels
 * vem dele, nao do back buffer (que tem o conteudo velho da RAM). O
 * win_shot_vram(1) calcula as partes visiveis e as copia pela SDMA
 * (GPU3D_LE_BO, milissegundos); sem ela, pela janela da CPU na VRAM (nao
 * cacheada: ~2 s por quadro de 1080). Sem ponteiro da CPU, fica a RAM. */
#define SUP_SHOT_MAX 64
static struct {
  int n;
  struct sup_r r[SUP_SHOT_MAX];
  const volatile uint32_t* px[SUP_SHOT_MAX];   /* pixel (r.x, r.y) no BO ou na copia */
  uint32_t pitch[SUP_SHOT_MAX];
  uint32_t* buf;     /* copias lidas pela SDMA (GPU3D_LE_BO), uma atras da outra */
  uint32_t buf_px, usado;
} sup_shot;

static void sup_shot_solta(void) {
  if (sup_shot.buf) ufree(sup_shot.buf);
  sup_shot.buf = 0;
  sup_shot.buf_px = 0;
  sup_shot.n = 0;
}

/* Copia o retangulo do BO pela SDMA para o buffer do print; 0 = nao deu (o
 * print le pela janela da CPU, lento). */
static const uint32_t* sup_shot_le(const struct gui_gpu_sup* s, int sx, int sy, int w, int h) {
  struct gpu3d_le l;
  uint32_t n = (uint32_t)w * (uint32_t)h, i;
  if (!sup_shot.buf || sup_shot.usado + n > sup_shot.buf_px) return 0;
  for (i = 0; i < (uint32_t)sizeof(l); i++) ((uint8_t*)&l)[i] = 0;
  l.id = s->bo;
  l.pitch = s->pitch;
  l.alt = s->alt;
  l.sx = sx;
  l.sy = sy;
  l.w = w;
  l.h = h;
  l.dst = sup_shot.buf + sup_shot.usado;
  l.dst_pitch = (uint32_t)w;
  if (gpu_3d(GPU3D_LE_BO, &l, s->pid) < 0) return 0;
  sup_shot.usado += n;
  return l.dst;
}

static void sup_shot_prepara(void) {
  struct sup_r v[SUP_CAP];
  int g, i, nv;
  sup_shot_solta();
  sup_shot.usado = 0;
  for (g = 0; g < GUI_MAX; g++)
    if (sup_no_print(g)) break;
  if (g < GUI_MAX) {   /* o maior caso: a tela toda pela placa */
    sup_shot.buf_px = gfx_w * gfx_h;
    sup_shot.buf = (uint32_t*)umalloc_owned(sup_shot.buf_px * 4u, 0);
    if (!sup_shot.buf) sup_shot.buf_px = 0;
  }
  for (g = 0; g < GUI_MAX; g++) {
    struct gui_gpu_sup* s = &gui_sup[g];
    struct gui_win* w;
    struct gpu3d b;
    if (!sup_no_print(g)) continue;
    w = &gwins[g];
    if (bx_some(WM_MAX + g, w->min)) continue;
    for (i = 0; i < (int)sizeof(b); i++) ((uint8_t*)&b)[i] = 0;
    b.id = s->bo;
    if (gpu_3d(GPU3D_BO_INFO, &b, s->pid) < 0 || !b.cpu || b.flags != 1u) continue;
    nv = sup_visiveis(g, v);
    for (i = 0; i < nv && sup_shot.n < SUP_SHOT_MAX; i++) {
      int sx = v[i].x - w->ox, sy = v[i].y - (w->oy + w->title_h);
      if (sx < 0 || sy < 0 || (uint64_t)((uint32_t)(sy + v[i].h - 1) * s->pitch +
                                           (uint32_t)(sx + v[i].w)) * 4u > b.tam)
        continue;
      const uint32_t* c = sup_shot_le(s, sx, sy, v[i].w, v[i].h);
      sup_shot.r[sup_shot.n] = v[i];
      if (c) {
        sup_shot.px[sup_shot.n] = c;
        sup_shot.pitch[sup_shot.n] = (uint32_t)v[i].w;
      } else {
        sup_shot.px[sup_shot.n] =
            (const volatile uint32_t*)(uintptr_t)b.cpu + (uint32_t)sy * s->pitch + (uint32_t)sx;
        sup_shot.pitch[sup_shot.n] = s->pitch;
      }
      sup_shot.n++;
    }
  }
}

static void sup_shot_linha(int y, uint8_t* dst, int n) {
  int i, x, x0, x1;
  for (i = 0; i < sup_shot.n; i++) {
    const struct sup_r* r = &sup_shot.r[i];
    const volatile uint32_t* l;
    if (y < r->y || y >= r->y + r->h) continue;
    x0 = r->x;
    x1 = r->x + r->w < n ? r->x + r->w : n;
    l = sup_shot.px[i] + (uint32_t)(y - r->y) * sup_shot.pitch[i];
    for (x = x0; x < x1; x++) {
      uint32_t c = l[x - x0];   /* BGRX */
      uint8_t* d = dst + x * 3;
      d[0] = (uint8_t)c;
      d[1] = (uint8_t)(c >> 8);
      d[2] = (uint8_t)(c >> 16);
    }
  }
}

/* Em volta de um print linha a linha (prtscr_save, httpd): 1 le as partes na
 * VRAM uma vez, 0 solta. Sem isso o win_screen_bgr da so o back buffer. */
void win_shot_vram(int on) {
  if (on && gfx_bochs) sup_shot_prepara();
  else sup_shot_solta();
}

/* O mesmo para um retangulo RGBA da tela (Alt+PrtSc, k_win_shot). */
static void sup_shot_rgba(int x, int y, int w, int h, uint8_t* rgba) {
  int i, px, py;
  sup_shot_prepara();
  for (i = 0; i < sup_shot.n; i++) {
    const struct sup_r* r = &sup_shot.r[i];
    int x0 = r->x > x ? r->x : x, y0 = r->y > y ? r->y : y;
    int x1 = r->x + r->w < x + w ? r->x + r->w : x + w;
    int y1 = r->y + r->h < y + h ? r->y + r->h : y + h;
    for (py = y0; py < y1; py++) {
      const volatile uint32_t* l =
          sup_shot.px[i] + (uint32_t)(py - r->y) * sup_shot.pitch[i] + (uint32_t)(x0 - r->x);
      uint8_t* d = rgba + ((size_t)(py - y) * (size_t)w + (size_t)(x0 - x)) * 4u;
      for (px = x0; px < x1; px++, d += 4) {
        uint32_t c = *l++;   /* BGRX */
        d[0] = (uint8_t)(c >> 16);
        d[1] = (uint8_t)(c >> 8);
        d[2] = (uint8_t)c;
        d[3] = 255;
      }
    }
  }
  sup_shot_solta();
}

/* k_gui_win_gpu: bo 0 desliga (a janela volta a mostrar os pixels da RAM) */
int gui_win_gpu(int bo, unsigned pitch, unsigned alt, uint32_t pid) {
  struct gui_gpu_sup* s;
  if (!gwins || gui_ix < 0 || gui_ix >= GUI_MAX || !gui.open) return -1;
  s = &gui_sup[gui_ix];
  if (bo <= 0) {
    s->bo = 0;
    s->nfuros = 0;
    win_api_dirty |= 2;   /* repinta da RAM */
    if (gpu_drv) gfx_dmg_add(gui.ox, gui.oy, gui.cw, gui.title_h + gui.ch);
    return 0;
  }
  if (!pitch || !alt || pitch > 16384u || alt > 16384u || gui.pid != pid) return -2;
  if (!sup_gpu_ok()) return -3;
  s->bo = bo;
  s->pitch = pitch;
  s->alt = alt;
  s->pid = pid;
  return 0;
}

/* k_gui_win_gpu_present: quadro novo no BO; a placa copia agora. Devolve os
 * retangulos copiados, 0 sem nada visivel (ou com menu aberto), < 0 erro. */
int gui_win_gpu_present(void) {
  if (!gwins || gui_ix < 0 || gui_ix >= GUI_MAX || !gui_sup[gui_ix].bo) return -1;
  if (!sup_gpu_ok()) return -3;    /* sem a placa: o programa volta a RAM */
  if (gui_sup_bloq) return -4;     /* menu do WIN aberto: mande tambem a RAM */
  return sup_copia(gui_ix, 0, 0);
}

/* k_gui_win_gpu_furos: r = n retangulos (x, y, w, h no conteudo) onde a
 * janela mostra os pixels da RAM (k_gui_pixels) e nao o BO; n 0 tira todos.
 * O que deixou de ser furo recebe o BO na hora; o furo novo aparece com o
 * proximo present do WIN (o k_gui_pixels do programa suja a area). */
int gui_win_gpu_furos(const int* r, int n) {
  struct gui_gpu_sup* s;
  int i;
  if (!gwins || gui_ix < 0 || gui_ix >= GUI_MAX || !gui.open || n < 0 || n > SUP_FUROS)
    return -2;
  if (n && !r) return -2;
  s = &gui_sup[gui_ix];
  for (i = 0; i < n; i++) {
    s->furo[i].x = r[4 * i];
    s->furo[i].y = r[4 * i + 1];
    s->furo[i].w = r[4 * i + 2] > 0 ? r[4 * i + 2] : 0;
    s->furo[i].h = r[4 * i + 3] > 0 ? r[4 * i + 3] : 0;
  }
  s->nfuros = n;
  if (s->bo) (void)sup_copia(gui_ix, 0, 0);
  return 0;
}

/* Janela translucida (k_gui_transp: o LAUNCHER, com a sombra e o vidro no
 * proprio quadro) por cima da janela g com BO. Ali a placa nao copia (e parte
 * de cima) e o quadro mistura com os pixels da RAM do programa, que ficam
 * atrasados: o Firefox so manda a RAM de vez em quando, e a sombra mostrava
 * uma pagina velha. Logo depois de pintar g, o retangulo de cada uma delas
 * recebe o BO de agora pela SDMA (GPU3D_LE_BO, milissegundos, como o print). */
static void sup_sob_transp(int g) {
  struct gui_gpu_sup* s = &gui_sup[g];
  struct gui_win* w = &gwins[g];
  int i, cx0, cy0, cx1, cy1, lim_y;
  if (!gfx_bochs || !sup_ativa(g)) return;
  cx0 = w->ox;
  cy0 = w->oy + w->title_h;
  cx1 = cx0 + (w->cw < (int)s->pitch ? w->cw : (int)s->pitch);
  cy1 = cy0 + (w->ch < (int)s->alt ? w->ch : (int)s->alt);
  lim_y = gui_sup_barra_y < (int)gfx_h ? gui_sup_barra_y : (int)gfx_h;
  if (cx0 < 0) cx0 = 0;
  if (cy0 < 0) cy0 = 0;
  if (cx1 > (int)gfx_w) cx1 = (int)gfx_w;
  if (cy1 > lim_y) cy1 = lim_y;
  if (cx1 <= cx0 || cy1 <= cy0) return;
  for (i = 0; i < GUI_MAX; i++) {
    struct gui_win* o = &gwins[i];
    struct gpu3d_le l;
    uint32_t* buf;
    int x0, y0, x1, y1, rw, rh, r;
    if (i == g || !o->open || !o->transp || bx_some(WM_MAX + i, o->min) || o->z <= w->z) continue;
    /* o retangulo que sup_visiveis tira da copia da placa */
    x0 = o->ox - SUP_BORDA;
    y0 = o->oy - SUP_BORDA;
    x1 = o->ox + o->cw + SUP_BORDA;
    y1 = o->oy + o->title_h + o->ch + SUP_BORDA;
    if (x0 < cx0) x0 = cx0;
    if (y0 < cy0) y0 = cy0;
    if (x1 > cx1) x1 = cx1;
    if (y1 > cy1) y1 = cy1;
    if (x1 <= x0 || y1 <= y0) continue;
    rw = x1 - x0;
    rh = y1 - y0;
    buf = (uint32_t*)umalloc_owned((uint32_t)rw * (uint32_t)rh * 4u, 0);
    if (!buf) continue;
    for (r = 0; r < (int)sizeof(l); r++) ((uint8_t*)&l)[r] = 0;
    l.id = s->bo;
    l.pitch = s->pitch;
    l.alt = s->alt;
    l.sx = x0 - w->ox;
    l.sy = y0 - (w->oy + w->title_h);
    l.w = rw;
    l.h = rh;
    l.dst = buf;
    l.dst_pitch = (uint32_t)rw;
    if (gpu_3d(GPU3D_LE_BO, &l, s->pid) >= 0)
      for (r = 0; r < rh; r++)
        dc_copy((volatile uint32_t*)gfx_at(x0, y0 + r), buf + (uint32_t)r * (uint32_t)rw, (uint32_t)rw);
    ufree(buf);
  }
}

static void paint_stacked(struct wm_win* wins, int title_h, int scale, uint32_t col_win,
                          uint32_t col_title, uint32_t col_white, uint32_t col_black,
                          uint32_t col_btn, uint32_t col_inactive) {
  int order[WM_MAX + GUI_MAX];
  int kind[WM_MAX + GUI_MAX];
  int n = 0, i, top, zant = -1;
  if (!wins) return;
  for (i = 0; i < WM_MAX; i++) {
    if (!wins[i].used || bx_some(i, wins[i].min) || run_hidden(&wins[i])) continue;
    if (dc.capture && dc.wm == i) continue;
    if (paint_skip(wins[i].z, wins[i].x, wins[i].y, wins[i].w, wins[i].h)) continue;
    order[n] = i;
    kind[n] = 1;
    n++;
  }
  for (i = 0; gwins && i < GUI_MAX; i++) {
    if (!gwins[i].open || bx_some(WM_MAX + i, gwins[i].min)) continue;
    if (dc.capture && dc.gw == i) continue;
    if (paint_skip(gwins[i].z, gwins[i].ox, gwins[i].oy, gwins[i].cw,
                   gwins[i].title_h + gwins[i].ch)) continue;
    order[n] = i;
    kind[n] = 2;
    n++;
  }
  for (i = 1; i < n; i++) {
    int oz = order[i], kz = kind[i], jpos;
    int z = kz == 1 ? wins[oz].z : gwins[oz].z;
    jpos = i;
    while (jpos > 0) {
      int pz = kind[jpos - 1] == 1 ? wins[order[jpos - 1]].z : gwins[order[jpos - 1]].z;
      if (pz <= z) break;
      order[jpos] = order[jpos - 1];
      kind[jpos] = kind[jpos - 1];
      jpos--;
    }
    order[jpos] = oz;
    kind[jpos] = kz;
  }
  top = stack_top_z(wins);
  for (i = 0; i < n; i++) {
    int zi = kind[i] == 1 ? wins[order[i]].z : gwins[order[i]].z;
    bx_draw_faixa(zant, zi, scale);   /* as BOX entre esta janela e a de tras */
    zant = zi;
    if (kind[i] == 1) {
      struct wm_win* sw = &wins[order[i]];
      paint_shadow(sw->z, sw->x, sw->y, sw->w, sw->h);
    } else {
      struct gui_win* sg = &gwins[order[i]];
      if (sg->cinza) paint_cinza();   /* tudo atras dela em preto e branco */
      if (!sg->panel) paint_shadow(sg->z, sg->ox, sg->oy, sg->cw, sg->title_h + sg->ch);
    }
    if (kind[i] == 1)
      wm_draw_window(&wins[order[i]], wins[order[i]].z == top && top > 0, title_h, scale,
                     col_win, col_title, col_white, col_black, col_btn, col_inactive);
    else {
      gui_draw_frame(&gwins[order[i]], gwins[order[i]].z == top && top > 0,
                     col_title, col_white, col_black, col_btn, col_inactive);
      if (gui_sup[order[i]].bo) sup_sob_transp(order[i]);
    }
  }
  bx_draw_faixa(zant, 0x7FFFFFFF, scale);
}

