/* model03.c - MODEL03.EXE: gestos pela webcam, interpretados por regras (sem IA).
 *
 *   MODEL03 [/C:n] [/F:quadros] [/S:segundos]
 *
 * O analisador do GESTURE (..\*.C) roda numa k_thread, como no MODEL02, mas
 * no lugar do LLM ha regras em C (interpret()) que olham os ultimos segundos
 * de medidas e gestos e dizem o que a pessoa esta fazendo: acenando,
 * concordando, mao fechada, olhos fechados, ninguem na frente... A resposta
 * sai na hora, sem LLAMA, e a janela nao trava.
 *
 * Para gastar pouco:
 *  - a imagem da tela sai dos planos de analise (320x240) e e mostrada
 *    pequena: 160x120 (Z alterna 160x120, 320x240 e sem imagem), no maximo
 *    ~10 vezes por segundo;
 *  - a analise tem teto de quadros por segundo (/F, padrao 10): a thread
 *    dorme o resto do tempo;
 *  - o painel so e redesenhado quando muda (ou 2 vezes por segundo).
 * /C:n escolhe a webcam (kernel com k_cam_select); /S a janela das regras
 * (padrao 3 s).
 *
 * Teclas: Z imagem, M mascara de pele, R recomeca, Esc fecha.
 * Arquivos (D:\TEMP\MODEL03): INTERP.LOG (cada mudanca da interpretacao),
 * DADOS.CSV (uma linha por quadro analisado), RUN.LOG. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>
#include <gui.h>
#include <img.h>
#include "gesture.h"

#define DIR_T "D:\\TEMP\\MODEL03\\"
#define IMG_MIN_MS 100u      /* imagem: no maximo 10 por segundo */
#define PANEL_MS 500u        /* painel: no maximo 2 por segundo sem mudanca */
#define INTERP_MS 250u       /* regras: 4 vezes por segundo */

static gstate st;
static gimage gim;
static int win_ms = 3000;      /* janela das regras */
static int max_fps = 10;       /* teto da analise */
static int cap_w = 320, cap_h = 240;

/* ---------- rastro ---------- */
static FILE* runf;
void trace(const char* what, int v) {
  if (!runf) runf = fopen(DIR_T "RUN.LOG", "w");
  if (!runf) return;
  fprintf(runf, "%u %s %d\n", k_ms(), what, v);
  fflush(runf);
}
void trace_p(const char* what, const void* p) {
  if (!runf) runf = fopen(DIR_T "RUN.LOG", "w");
  if (!runf) return;
  fprintf(runf, "%u %s %08x\n", k_ms(), what, (unsigned)(unsigned long)p);
  fflush(runf);
}

/* ---------- amostras por quadro (escritas so pela thread) ---------- */
#define NS 256
typedef struct {
  unsigned t;
  int face, yaw, pitch, roll, eyes, open; /* open: abertura dos olhos em %, -1 = sem medida */
  int hands, fingers, raised, hx, hy;
  int on_face;                            /* mao encostada no rosto */
  int motion;
} sample;
static sample smp[NS];
static volatile int s_head, s_n, s_total;

#define NE 64
static gevent evs[NE];
static volatile int e_head, e_n, e_total;

static void add_sample(void) {
  sample* s = &smp[s_head];
  const gface* f = &st.face;
  int ol = f->open_l >= 0 && f->base_l > 0 ? f->open_l * 100 / f->base_l : -1;
  int orr = f->open_r >= 0 && f->base_r > 0 ? f->open_r * 100 / f->base_r : -1;
  s->t = gim.t_ms;
  s->face = f->found;
  s->yaw = f->yaw;
  s->pitch = f->pitch;
  s->roll = f->roll;
  s->eyes = f->found ? f->eyes : 0;
  if (ol >= 0 && orr >= 0) s->open = (ol + orr) / 2;
  else s->open = ol >= 0 ? ol : orr;
  if (!f->found) s->open = -1;
  s->hands = st.nh;
  s->fingers = st.nh > 0 ? st.hand[0].fingers : -1;
  s->raised = st.nh > 0 ? st.hand[0].raised : 0;
  s->hx = st.nh > 0 ? st.hand[0].cx : -1;
  s->hy = st.nh > 0 ? st.hand[0].cy : -1;
  s->on_face = 0;
  if (f->found && st.nh > 0) {
    const ghand* h = &st.hand[0];
    /* caixas se tocam (com folga de 10 px) */
    s->on_face = h->x0 <= f->x1 + 10 && h->x1 >= f->x0 - 10 && h->y0 <= f->y1 + 10 && h->y1 >= f->y0 - 10;
  }
  s->motion = st.motion;
  s_head = (s_head + 1) % NS;
  if (s_n < NS) s_n++;
  s_total++;
}

static void add_event(const gevent* e) {
  evs[e_head] = *e;
  e_head = (e_head + 1) % NE;
  if (e_n < NE) e_n++;
  e_total++;
}

/* ---------- regras ---------- */
#define NL 6
typedef struct {
  char line[NL][80];   /* line[0] = a principal */
  int n;
  int frames;          /* quadros na janela */
  int conf;            /* % dos quadros que sustentam a principal */
} interp_t;

static void say(interp_t* r, const char* s) {
  int i;
  if (r->n >= NL) return;
  for (i = 0; i < r->n; i++)
    if (strcmp(r->line[i], s) == 0) return;
  strncpy(r->line[r->n], s, 79);
  r->line[r->n][79] = 0;
  r->n++;
}

/* Olha os ultimos win_ms e preenche r com frases, da mais importante (gesto
 * claro) para a menos (postura, movimento). */
static void interpret(interp_t* r) {
  unsigned now = k_ms();
  int i, k, n = 0, nf = 0, nh = 0, nr = 0, no = 0, nclosed = 0, nonface = 0;
  long syaw = 0, spitch = 0, sroll = 0, smot = 0;
  int fing[6], ev[G_COUNT], best, bi, conf = 0;
  char t[80];
  memset(r, 0, sizeof(*r));
  memset(fing, 0, sizeof fing);
  memset(ev, 0, sizeof ev);
  for (i = 0; i < s_n; i++) {
    const sample* s = &smp[(s_head - 1 - i + NS) % NS];
    if (now - s->t > (unsigned)win_ms) break;
    n++;
    smot += s->motion;
    if (s->face) {
      nf++;
      syaw += s->yaw;
      spitch += s->pitch;
      sroll += s->roll;
      if (s->open >= 0) {
        no++;
        if (s->open < 40) nclosed++;
      }
    }
    if (s->hands > 0) {
      nh++;
      if (s->raised) nr++;
      if (s->on_face) nonface++;
      if (s->fingers >= 0 && s->fingers <= 5) fing[s->fingers]++;
    }
  }
  for (i = 0; i < e_n; i++) {
    const gevent* e = &evs[(e_head - 1 - i + NE) % NE];
    if (now - e->t_ms > (unsigned)win_ms) break;
    if (e->type > 0 && e->type < G_COUNT) ev[e->type]++;
  }
  r->frames = n;
  if (n == 0) {
    say(r, "Sem imagem da camera");
    return;
  }
  if (nf * 3 < n && nh * 3 < n) {
    say(r, "Ninguem na frente da camera");
    r->conf = (n - (nf > nh ? nf : nh)) * 100 / n;
    return;
  }
  /* 1. gestos claros (eventos do track.c) */
  if (ev[G_WAVE]) say(r, "Acenando (tchau)");
  if (ev[G_NOD]) say(r, "Concordando: sim com a cabeca");
  if (ev[G_SHAKE]) say(r, "Discordando: nao com a cabeca");
  if (ev[G_SWIPE_L] && !ev[G_WAVE]) say(r, "Deslizou a mao para a esquerda");
  if (ev[G_SWIPE_R] && !ev[G_WAVE]) say(r, "Deslizou a mao para a direita");
  if (ev[G_SWIPE_UP]) say(r, "Deslizou a mao para cima");
  if (ev[G_SWIPE_DOWN]) say(r, "Deslizou a mao para baixo");
  if (ev[G_WINK_L] || ev[G_WINK_R]) say(r, "Piscadela");
  if (ev[G_BLINK] >= 3) say(r, "Piscando muito");
  if (r->n) conf = 100;
  /* 2. mao: forma, altura, no rosto */
  if (nh * 2 >= n) {
    best = 0;
    bi = -1;
    for (k = 0; k <= 5; k++)
      if (fing[k] > best) {
        best = fing[k];
        bi = k;
      }
    if (nonface * 2 > nh) say(r, "Mao no rosto (pensativo?)");
    if (bi == 0) snprintf(t, sizeof t, "Mao fechada (punho)%s", nr * 2 > nh ? " levantada" : "");
    else if (bi >= 4) snprintf(t, sizeof t, "Mao aberta (espalmada)%s", nr * 2 > nh ? " levantada" : "");
    else if (bi == 1) snprintf(t, sizeof t, "Um dedo esticado (apontando?)");
    else if (bi == 2) snprintf(t, sizeof t, "Dois dedos esticados (paz/vitoria?)");
    else if (bi == 3) snprintf(t, sizeof t, "Tres dedos esticados");
    else snprintf(t, sizeof t, "Mao na frente da camera%s", nr * 2 > nh ? " (levantada)" : "");
    say(r, t);
    if (!conf) conf = bi >= 0 && best > 0 ? best * 100 / nh : nh * 100 / n;
  }
  /* 3. rosto: olhos, para onde olha */
  if (nf * 2 >= n) {
    int y = (int)(syaw / nf), p = (int)(spitch / nf), ro = (int)(sroll / nf);
    if (no > 0 && nclosed * 3 > no * 2) say(r, "Olhos fechados");
    if (y < -25) say(r, "Olhando para a esquerda");
    else if (y > 25) say(r, "Olhando para a direita");
    if (p < -20) say(r, "Olhando para cima");
    else if (p > 20) say(r, "Olhando para baixo");
    if (ro < -12 || ro > 12) say(r, "Cabeca inclinada");
    if (!conf) conf = nf * 100 / n;
  }
  /* 4. movimento geral */
  if (smot / n < 5 && nf * 2 >= n) say(r, "Parado, olhando para a camera");
  else if (smot / n >= 100) say(r, "Movimentando-se bastante");
  if (!r->n) say(r, nf ? "Rosto na frente da camera" : "Mao na frente da camera");
  r->conf = conf;
}

/* ---------- dados em CSV ---------- */
static FILE* csv;
static void csv_open(void) {
  csv = fopen(DIR_T "DADOS.CSV", "w");
  if (csv)
    fprintf(csv, "t_ms,rosto,yaw,pitch,roll,olhos,abertura,maos,dedos,levantada,mao_x,mao_y,mao_no_rosto,movimento\n");
}
static void csv_rows(void) {
  static int done;
  int tot = s_total, k;
  if (!csv) return;
  if (tot - done > NS - 8) done = tot - (NS - 8);
  for (k = done; k < tot; k++) {
    const sample* s = &smp[k % NS];
    fprintf(csv, "%u,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n", s->t, s->face, s->yaw, s->pitch, s->roll, s->eyes,
            s->open, s->hands, s->fingers, s->raised, s->hx, s->hy, s->on_face, s->motion);
  }
  if (tot != done) fflush(csv);
  done = tot;
}

/* ---------- janela ---------- */
#define BG 0x101010

static void panel_text(int x, int y, int x_end, const char* s, unsigned fg, int flags) {
  int tw = s[0] ? gui_text(x, y, s, -1, fg, BG, flags & ~GUI_TEXT_NOBG) : 0;
  if (x + tw < x_end) gui_fill(x + tw, y, x_end - x - tw, gui_char_h(), BG);
}

#define EVSHOW 6

/* ---------- thread da camera ----------
 * Le, analisa (no maximo max_fps por segundo) e monta a imagem da tela:
 * planos 320x240 -> RGBA com as marcas -> reduzida a 160x120. A janela le o
 * buffer pronto; a thread escreve num que nao e nem o pronto nem o mostrado.
 * Sem malloc nem stdio na thread. */
static unsigned char* full;          /* 320x240 RGBA (rascunho da thread) */
static unsigned char* fb[3];         /* GW x GH, a metade usada no 160x120 */
static volatile int fb_ready = -1, fb_inuse = -1, small_img = 1;
static volatile int th_run, th_dead, th_frames, th_ms_an, th_mask, th_reset;
static volatile int th_sleep;        /* futex so para dormir */

static int clamp255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

static void planes_to_rgba(const gimage* im, unsigned char* o) {
  int i;
  for (i = 0; i < GN; i++) {
    int c = 298 * (im->y.p[i] - 16), u = im->cb.p[i] - 128, v = im->cr.p[i] - 128;
    o[0] = (unsigned char)clamp255((c + 409 * v + 128) >> 8);
    o[1] = (unsigned char)clamp255((c - 100 * u - 208 * v + 128) >> 8);
    o[2] = (unsigned char)clamp255((c + 516 * u + 128) >> 8);
    o[3] = 255;
    o += 4;
  }
}

/* 320x240 -> 160x120: um pixel de cada 2x2 (as marcas tem 2 px, sobrevivem) */
static void half_rgba(const unsigned char* s, unsigned char* d) {
  int x, y;
  for (y = 0; y < GH / 2; y++) {
    const unsigned int* a = (const unsigned int*)(s + (long)(y * 2) * GW * 4);
    unsigned int* o = (unsigned int*)(d + (long)y * (GW / 2) * 4);
    for (x = 0; x < GW / 2; x++) o[x] = a[x * 2];
  }
}

static int cam_thread(void* arg) {
  gevent ev[16];
  int tw, r, n, i;
  unsigned t_b, t_last = 0, per = 1000u / (unsigned)max_fps;
  (void)arg;
  while (th_run) {
    /* teto de quadros por segundo: dorme o que falta */
    unsigned el = k_ms() - t_last;
    if (el < per) k_futex_wait(&th_sleep, 0, (int)(per - el));
    for (tw = 0; tw < 3; tw++)
      if (tw != fb_ready && tw != fb_inuse) break;
    r = cam_grab(&gim, 0, 200);
    if (r < 0) {
      th_dead = 1;
      break;
    }
    if (r == 0) continue;
    t_last = k_ms();
    if (th_reset) {
      skin_init(&st.skin);
      face_reset(&st.face);
      st.face.base_l = st.face.base_r = 0;
      track_init(&st.track);
      th_reset = 0;
    }
    t_b = k_ms();
    n = an_frame(&st, &gim, ev, 16);
    th_ms_an = (th_ms_an * 7 + (int)(k_ms() - t_b)) / 8;
    add_sample();
    for (i = 0; i < n; i++) add_event(&ev[i]);
    if (small_img >= 0) { /* -1 = sem imagem: nem monta */
      unsigned char* dst = small_img ? full : fb[tw];
      planes_to_rgba(&gim, dst);
      draw_analysis(dst, GW, GH, &st.face, st.hand, st.nh, &st.mask, th_mask, st.detect);
      if (small_img) half_rgba(full, fb[tw]);
      fb_ready = tw;
    }
    th_frames++;
  }
  return 0;
}

/* Tamanho da captura: 320x240 em YUY2 se a webcam tiver; senao o menor YUY2
 * em 4:3 e, sem 4:3, o menor que houver. A analise reduz a GW x GH. */
static void pick_size(void) {
  static unsigned m[32 * 4];
  int (*k_modes)(unsigned*, int) = (int (*)(unsigned*, int))k_dl_sym(0, "k_cam_modes", 0);
  int n = k_modes ? k_modes(m, 32) : 0, i, bw = 0, bh = 0, b43 = 0;
  for (i = 0; i < n; i++) {
    int w = (int)m[i * 4 + 1], h = (int)m[i * 4 + 2], is43 = w * 3 == h * 4;
    if (m[i * 4] != 2) continue;
    if (w == cap_w && h == cap_h) return;
    if (!bw || (is43 && !b43) || (is43 == b43 && w * h < bw * bh)) {
      bw = w;
      bh = h;
      b43 = is43;
    }
  }
  if (bw) {
    trace("sem 320x240 em YUY2; usando largura", bw);
    cap_w = bw;
    cap_h = bh;
  }
}

static void interp_log(const interp_t* r) {
  FILE* f = fopen(DIR_T "INTERP.LOG", "a");
  int i;
  if (!f) return;
  fprintf(f, "%u.%u s  ", k_ms() / 1000, k_ms() % 1000 / 100);
  for (i = 0; i < r->n; i++) fprintf(f, "%s%s", i ? " | " : "", r->line[i]);
  fprintf(f, "\n");
  fclose(f);
}

static int run_window(void) {
  gevent ev0[16];
  char lines[EVSHOW][80];
  unsigned lt[EVSHOW];
  interp_t cur_r, last_r;
  int nl = 0, alive = 1, fps10 = 0, i, last_sw = 0, last_sh = 0, tid = -1, ev_seen = 0;
  int frames0 = 0, shown_frames = -1, zoom = 1, last_zoom = -1, dirty = 1;
  unsigned t_fps, t_img = 0, t_panel = 0, t_interp = 0;
  memset(&last_r, 0, sizeof last_r);
  memset(&cur_r, 0, sizeof cur_r);
  pick_size();
  full = (unsigned char*)malloc((size_t)GN * 4);
  for (i = 0; i < 3; i++) fb[i] = (unsigned char*)calloc(1, (size_t)GN * 4);
  if (gui_open_pct("MODEL03: gestos por regras (sem IA)", 45, 60) != 0) {
    printf("MODEL03: abra pelo WIN (command MODEL03.EXE)\n");
    return 1;
  }
  if (!fb[2] || !full || cam_start(cap_w, cap_h) != 0) {
    gui_event_t e;
    gui_fill(0, 0, gui_width(), gui_height(), BG);
    gui_text(16, 24, fb[2] ? cam_error() : "sem memoria", -1, 0xFFFFFF, BG, GUI_TEXT_NOBG);
    gui_text(16, 24 + gui_char_h() + 6, "Esc fecha", -1, 0xC0C0C0, BG, GUI_TEXT_NOBG);
    gui_present();
    for (;;) {
      e.type = GUI_EV_NONE;
      if (gui_wait(&e, -1) == GUI_EV_CLOSE || e.type == GUI_EV_CLOSE) break;
      if (e.type == GUI_EV_KEY && (e.key == 27 || e.key == 'q')) break;
    }
    gui_close();
    return 1;
  }
  trace("camera: ligada", cap_w);
  (void)an_frame(&st, &gim, ev0, 16); /* BLOBS.C aloca na primeira chamada */
  track_init(&st.track);
  th_run = 1;
  th_dead = 0;
  tid = k_thread_create(cam_thread, 0, 0, 0);
  trace("thread da camera", tid);
  csv_open();
  t_fps = k_ms();
  while (alive) {
    gui_event_t e;
    int sw, sh, chh, w, h, px, py, first = 1, cur, draw_img, draw_panel;
    char t[200];
    unsigned now;
    for (;;) {
      int ty;
      e.type = GUI_EV_NONE;
      ty = gui_wait(&e, first ? 20 : 0);
      first = 0;
      if (ty == GUI_EV_NONE && e.type == GUI_EV_NONE) break;
      if (ty == GUI_EV_CLOSE || e.type == GUI_EV_CLOSE) alive = 0;
      if (e.type == GUI_EV_KEY) {
        int k = e.key;
        if (k == 27 || k == 'q') alive = 0;
        if (k == 'z' || k == 'Z') {
          zoom = zoom == 1 ? 2 : zoom == 2 ? 0 : 1;
          small_img = zoom == 1 ? 1 : zoom == 2 ? 0 : -1;
          fb_ready = -1; /* o tamanho mudou: espera um quadro novo */
        }
        if (k == 'm' || k == 'M') th_mask = !th_mask;
        if (k == 'r' || k == 'R') th_reset = 1;
      }
    }
    if (!alive) break;
    if (th_dead) {
      trace("camera: parou", 0);
      th_dead = 0;
    }
    {
      int tot = e_total;
      if (tot - ev_seen > NE) ev_seen = tot - NE;
      for (; ev_seen < tot; ev_seen++) {
        const gevent* g = &evs[ev_seen % NE];
        int k;
        if (g->type == G_MOTION || g->type == G_STILL) continue;
        for (k = EVSHOW - 1; k > 0; k--) {
          strcpy(lines[k], lines[k - 1]);
          lt[k] = lt[k - 1];
        }
        ev_text(g, lines[0], 80);
        lt[0] = g->t_ms;
        if (nl < EVSHOW) nl++;
        dirty = 1;
      }
    }
    csv_rows();
    now = k_ms();
    if (now - t_interp >= INTERP_MS) {
      t_interp = now;
      interpret(&cur_r);
      if (cur_r.n != last_r.n || strcmp(cur_r.line[0], last_r.line[0]) != 0) {
        interp_log(&cur_r);
        dirty = 1;
      } else {
        for (i = 1; i < cur_r.n; i++)
          if (strcmp(cur_r.line[i], last_r.line[i])) dirty = 1;
      }
      last_r = cur_r;
    }
    if (now - t_fps >= 1000) {
      fps10 = (th_frames - frames0) * 10000 / (int)(now - t_fps);
      frames0 = th_frames;
      t_fps = now;
    }
    draw_img = zoom && fb_ready >= 0 && th_frames != shown_frames && now - t_img >= IMG_MIN_MS;
    draw_panel = dirty || now - t_panel >= PANEL_MS;
    if (!draw_img && !draw_panel && zoom == last_zoom) continue;
    sw = gui_width();
    sh = gui_height();
    chh = gui_char_h();
    w = zoom == 1 ? GW / 2 : zoom == 2 ? GW : 0;
    h = zoom == 1 ? GH / 2 : zoom == 2 ? GH : 0;
    if (sw != last_sw || sh != last_sh || zoom != last_zoom) {
      gui_fill(0, 0, sw, sh, BG);
      last_sw = sw;
      last_sh = sh;
      last_zoom = zoom;
      draw_panel = 1;
    }
    if (draw_img) {
      t_img = now;
      shown_frames = th_frames;
      cur = fb_ready;
      fb_inuse = cur;
      gui_pixels(8, 8, w, h, fb[cur], w * 4); /* 1:1, sem escalar */
    }
    if (draw_panel) {
      dirty = 0;
      t_panel = now;
      px = w ? w + 20 : 8;
      py = 8;
      /* interpretacao: a principal em destaque */
      panel_text(px, py, sw, cur_r.n ? cur_r.line[0] : "...", 0x60FF60, GUI_TEXT_BOLD);
      py += chh + 4;
      for (i = 1; i < NL; i++) {
        panel_text(px, py, sw, i < cur_r.n ? cur_r.line[i] : "", 0xC0FFC0, 0);
        py += chh + 2;
      }
      snprintf(t, sizeof t, "confianca %d%%  (%d quadros em %d s)", cur_r.conf, cur_r.frames, win_ms / 1000);
      panel_text(px, py, sw, t, 0x808080, 0);
      py += chh + 2;
      /* abaixo da imagem (ou do texto): numeros e gestos */
      if (py < h + 16) py = h + 16;
      px = 8;
      snprintf(t, sizeof t, "analise %d.%d q/s (%d ms, teto %d)  imagem %s", fps10 / 10, fps10 % 10, th_ms_an, max_fps,
               zoom == 1 ? "160x120" : zoom == 2 ? "320x240" : "desligada");
      panel_text(px, py, sw, t, 0xA0A0A0, 0);
      py += chh + 2;
      panel_text(px, py, sw, "Z imagem  M mascara  R recomeca  Esc fecha", 0x707070, 0);
      py += chh + 8;
      {
        const gface* f = &st.face;
        if (f->found) snprintf(t, sizeof t, "rosto: yaw %d  pitch %d  roll %d  olhos %d", f->yaw, f->pitch, f->roll, f->eyes);
        else snprintf(t, sizeof t, "rosto: nenhum");
        panel_text(px, py, sw, t, f->found ? 0x80FF80 : 0x808080, 0);
        py += chh + 2;
        if (st.nh > 0)
          snprintf(t, sizeof t, "mao: dedos %d%s", st.hand[0].fingers, st.hand[0].raised ? "  levantada" : "");
        else
          snprintf(t, sizeof t, "mao: nenhuma");
        panel_text(px, py, sw, t, st.nh > 0 ? 0xFFB080 : 0x808080, 0);
        py += chh + 2;
        snprintf(t, sizeof t, "movimento: %d por mil", st.motion);
        panel_text(px, py, sw, t, 0x808080, 0);
        py += chh + 8;
      }
      panel_text(px, py, sw, "Gestos:", 0xFFFFFF, GUI_TEXT_BOLD);
      py += chh + 2;
      for (i = 0; i < EVSHOW; i++) {
        unsigned age = i < nl ? now - lt[i] : 0;
        panel_text(px, py, sw, i < nl ? lines[i] : "", age < 1500 ? 0xFFFF60 : 0xB0B0B0, 0);
        py += chh + 2;
      }
      if (py < sh) gui_fill(0, py, sw, sh - py, BG);
    }
    gui_present();
  }
  th_run = 0;
  if (tid > 0) k_thread_join(tid, 0);
  cam_stop();
  if (csv) fclose(csv);
  gui_close();
  trace("saiu", 0);
  return 0;
}

int main(int argc, char** argv) {
  int i, cam_n = 0;
  for (i = 1; i < argc; i++) {
    const char* a = argv[i];
    int opt = (a[0] == '/' || a[0] == '-') && a[1] && a[2] == ':';
    char o = opt ? (char)(a[1] | 0x20) : 0;
    if (o == 'c') cam_n = atoi(a + 3);
    else if (o == 'f') max_fps = atoi(a + 3);
    else if (o == 's') win_ms = atoi(a + 3) * 1000;
    else if (a[1] == '?') {
      printf("MODEL03 [/C:n] [/F:quadros] [/S:segundos]\n"
             "  gestos pela webcam, interpretados por regras (sem IA)\n"
             "  /C:n webcam n (webcam /L lista)  /F teto da analise (padrao 10 q/s)\n"
             "  /S janela das regras (padrao 3 s)\n");
      return 0;
    }
  }
  if (max_fps < 1) max_fps = 1;
  if (max_fps > 30) max_fps = 30;
  if (win_ms < 1000) win_ms = 1000;
  if (cam_n > 0) {
    int (*k_csel)(int) = (int (*)(int))k_dl_sym(0, "k_cam_select", 0);
    int r = k_csel ? k_csel(cam_n) : -9;
    trace("webcam escolhida", r == 0 ? cam_n : r);
  }
  if (an_init(&st) != 0 || img_alloc_g(&gim) != 0) {
    printf("MODEL03: sem memoria\n");
    return 1;
  }
  st.detect = D_ALL;
  trace("inicio", max_fps);
  return run_window();
}
