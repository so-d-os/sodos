/* model01.c - MODEL01.EXE: primeiro teste de gestos + IA (LLAMA) no SODOS.
 *
 *   MODEL01 [/M:modelo.ggu] [/S:segundos]
 *
 * A webcam passa pelo analisador classico do GESTURE (..\*.C: pele, rosto,
 * olhos, cabeca, maos, gestos). A cada quadro o MODEL01 guarda as medidas;
 * de tanto em tanto (ou com Espaco) resume os ultimos segundos em texto e
 * pergunta a um LLM local (LLAMA.EXE + Qwen2.5 0.5B) o que a pessoa esta
 * fazendo. O LLAMA roda no LLMRUN.EXE, num Command a parte, para a janela
 * nao parar: o pedido vai em D:\TEMP\MODEL01\PED.TXT e a resposta volta em
 * RESP.TXT.
 *
 * Janela: imagem com as marcas a esquerda; a direita os dados de agora, o
 * resumo enviado, os gestos e a resposta da IA.
 * Teclas: Espaco pergunta agora, A liga/desliga a pergunta automatica,
 * P mostra o texto enviado, M mascara de pele, R recomeca, Esc fecha.
 *
 * Arquivos (D:\TEMP\MODEL01): DADOS.CSV (uma linha por quadro), IA.LOG
 * (cada pergunta e resposta), RUN.LOG (rastro das etapas). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>
#include <gui.h>
#include <img.h>
#include "gesture.h"

#define CAM_W 640
#define CAM_H 480
#define DIR_T "D:\\TEMP\\MODEL01\\"
#define PED_PATH DIR_T "PED.TXT"
#define RESP_PATH DIR_T "RESP.TXT"
#define MODEL_DEF "D:\\MODELS\\QWEN05Q8.GGU"
#define SYS_PROMPT                                                                                   \
  "Voce recebe medidas de visao computacional de uma webcam (podem ter erros). Responda em "       \
  "portugues do Brasil, em no maximo duas frases curtas: o que a pessoa provavelmente esta fazendo " \
  "e qual gesto fez. Use so os dados; nao invente objetos nem lugares. Se nao houver rosto nem mao, " \
  "diga apenas que nao ha ninguem na frente da camera."

static gstate st;
static gimage gim;
static char model_path[260] = MODEL_DEF;
static char my_dir[260];
static int win_ms = 6000;      /* janela do resumo */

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

/* ---------- amostras por quadro ---------- */
#define NS 512
typedef struct {
  unsigned t;
  int face, yaw, pitch, roll, eyes, open; /* open: abertura media dos olhos em %, -1 = sem medida */
  int hands, fingers, raised, hx, hy;
  int motion;
} sample;
/* Escritos so pela thread da camera; a janela le (uma leitura no meio de uma
 * escrita so pega um numero velho). s_total/e_total contam desde o inicio. */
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

/* ---------- resumo em texto (o que vai para a IA) ---------- */
static const char* motion_word(int m) {
  if (m < 5) return "quase parado";
  if (m < 30) return "pouco";
  if (m < 100) return "medio";
  return "muito";
}

static int sum_people; /* o ultimo resumo viu rosto ou mao */

/* Resume as amostras dos ultimos win_ms. Devolve quantos quadros entraram. */
static int summarize(char* out, int max) {
  unsigned now = k_ms();
  int i, k, n = 0, nf = 0, nh = 0, nr = 0, ne = 0, no = 0;
  long syaw = 0, spitch = 0, sroll = 0, sopen = 0, smot = 0;
  int fing[6], fx0 = -1, fy0 = -1, fx1 = -1, fy1 = -1, best, bi, len = 0;
  char evtxt[600];
  int evcount[G_COUNT], evval[G_COUNT];
  memset(fing, 0, sizeof fing);
  memset(evcount, 0, sizeof evcount);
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
        sopen += s->open;
      }
    }
    if (s->hands > 0) {
      nh++;
      if (s->raised) nr++;
      if (s->fingers >= 0 && s->fingers <= 5) fing[s->fingers]++;
      /* i cresce para o passado: o primeiro achado e o mais recente */
      if (fx1 < 0) {
        fx1 = s->hx;
        fy1 = s->hy;
      }
      fx0 = s->hx;
      fy0 = s->hy;
    }
  }
  sum_people = 0;
  if (n == 0) {
    snprintf(out, (size_t)max, "Sem quadros da camera nos ultimos %d s.", win_ms / 1000);
    return 0;
  }
  sum_people = nf > 0 || nh > 0;
#define ADD(...) \
  do { if (len < max - 1) len += snprintf(out + len, (size_t)(max - len), __VA_ARGS__); } while (0)
  ADD("Ultimos %d s (%d quadros).\n", win_ms / 1000, n);
  if (nf == 0) {
    ADD("Rosto: nenhum.\n");
  } else {
    int y = (int)(syaw / nf), p = (int)(spitch / nf), r = (int)(sroll / nf);
    ADD("Rosto: visivel em %d%% do tempo; cabeca %s", nf * 100 / n,
        y < -25 ? "virada para a esquerda" : y > 25 ? "virada para a direita" : "de frente");
    ADD(p < -20 ? ", para cima" : p > 20 ? ", para baixo" : "");
    ADD(r < -12 ? ", inclinada para a esquerda" : r > 12 ? ", inclinada para a direita" : "");
    ADD(" (yaw %d, pitch %d, roll %d).\n", y, p, r);
    if (no > 0) {
      int o = (int)(sopen / no);
      ADD("Olhos: %s (abertura media %d%%).\n", o < 40 ? "fechados" : o < 70 ? "meio fechados" : "abertos", o);
    }
  }
  if (nh == 0) {
    ADD("Mao: nenhuma.\n");
  } else {
    best = -1;
    bi = -1;
    for (k = 0; k <= 5; k++)
      if (fing[k] > best) {
        best = fing[k];
        bi = k;
      }
    ADD("Mao: vista em %d%% do tempo", nh * 100 / n);
    if (best > 0)
      ADD("; dedos esticados: %d (%s)", bi, bi == 0 ? "punho fechado" : bi >= 4 ? "mao espalmada" : "alguns dedos");
    if (nr * 2 > nh) ADD("; levantada acima do queixo");
    if (fx0 >= 0 && fx1 >= 0) {
      int dx = fx1 - fx0, dy = fy1 - fy0;
      if (dx > 40 || dx < -40 || dy > 40 || dy < -40)
        ADD("; andou %s%s", dx > 40 ? "para a direita " : dx < -40 ? "para a esquerda " : "",
            dy > 40 ? "para baixo" : dy < -40 ? "para cima" : "");
    }
    ADD(".\n");
  }
  ADD("Movimento geral: %s (%d por mil).\n", motion_word((int)(smot / n)), (int)(smot / n));
  /* gestos reconhecidos na janela, com contagem */
  for (i = 0; i < e_n; i++) {
    const gevent* e = &evs[(e_head - 1 - i + NE) % NE];
    if (now - e->t_ms > (unsigned)win_ms) break;
    if (e->type <= 0 || e->type >= G_COUNT) continue;
    if (e->type == G_MOTION || e->type == G_STILL) continue;
    evcount[e->type]++;
    evval[e->type] = e->value;
    ne++;
  }
  evtxt[0] = 0;
  if (ne) {
    int el = 0;
    for (k = 1; k < G_COUNT; k++) {
      gevent e;
      char t[80];
      if (!evcount[k]) continue;
      e.type = k;
      e.value = evval[k];
      e.t_ms = 0;
      ev_text(&e, t, (int)sizeof t);
      if (el < (int)sizeof evtxt - 1)
        el += snprintf(evtxt + el, sizeof evtxt - (size_t)el, "%s%s%s", el ? ", " : "", t,
                       evcount[k] > 1 ? (evcount[k] > 2 ? " (varias vezes)" : " (2x)") : "");
    }
    ADD("Gestos reconhecidos: %s.\n", evtxt);
  } else {
    ADD("Gestos reconhecidos: nenhum.\n");
  }
  ADD("O que a pessoa esta fazendo?");
#undef ADD
  return n;
}

/* ---------- IA: pedido e resposta ---------- */
static int ia_busy, ia_auto = 1, ia_count;
static unsigned ia_t_ask, ia_next;
static char ia_sent[1200];
static char ia_answer[1200] = "(ainda nao perguntei; Espaco pergunta agora)";
static char ia_info[160];
static int (*k_wla)(const char* exe, const char* arg);

static void ia_log(const char* what, const char* s) {
  FILE* f = fopen(DIR_T "IA.LOG", "a");
  if (!f) return;
  fprintf(f, "== %u %s\n%s\n", k_ms(), what, s);
  fclose(f);
}

/* manual = 1 (Espaco): pergunta sempre. No automatico, sem ninguem na frente
 * nao pergunta: o Qwen 0.5B inventava ("olhando o celular") com dados vazios. */
static void ia_ask(int manual) {
  FILE* f;
  char line[400];
  int nq;
  if (ia_busy) return;
  nq = summarize(ia_sent, (int)sizeof ia_sent);
  if (!manual && (nq == 0 || !sum_people)) {
    snprintf(ia_answer, sizeof ia_answer, nq == 0 ? "(a camera nao mandou quadros nos ultimos %d s)"
                                                  : "Ninguem na frente da camera nos ultimos %d s (nao perguntei a IA).",
             win_ms / 1000);
    ia_info[0] = 0;
    ia_next = k_ms() + 2000u;
    return;
  }
  f = fopen(PED_PATH, "wb");
  if (!f) {
    snprintf(ia_answer, sizeof ia_answer, "(nao consegui gravar %s)", PED_PATH);
    return;
  }
  fprintf(f, "%s\n%s\n%s\n", model_path, SYS_PROMPT, ia_sent);
  fclose(f);
  remove(RESP_PATH);
  trace("ia: pedindo", ia_count);
  ia_log("pedido", ia_sent);
  /* k_win_launch_arg: o LLMRUN vira uma tarefa do WIN numa janela RUN, que
   * fecha sozinha quando ele sai com 0 (o "command" deixava um Command aberto
   * por pergunta). O ponteiro tem de comecar com k_ (convencao do cc). */
  if (!k_wla) k_wla = (int (*)(const char*, const char*))k_dl_sym(0, "k_win_launch_arg", 0);
  snprintf(line, sizeof line, "%sLLMRUN.EXE", my_dir);
  if (!k_wla || k_wla(line, PED_PATH " " RESP_PATH) != 0) {
    snprintf(line, sizeof line, "command %sLLMRUN.EXE %s %s", my_dir, PED_PATH, RESP_PATH);
    __so_shell(line);
  }
  ia_busy = 1;
  ia_t_ask = k_ms();
}

/* Confere se a resposta chegou (o LLMRUN grava .TMP e renomeia). */
static void ia_poll(void) {
  FILE* f;
  char buf[2048];
  int n, i, a = 0;
  char* info;
  if (!ia_busy) return;
  f = fopen(RESP_PATH, "rb");
  if (!f) {
    if (k_ms() - ia_t_ask > 90000u) {
      ia_busy = 0;
      snprintf(ia_answer, sizeof ia_answer, "(sem resposta em 90 s: o LLMRUN abriu? veja %s)", PED_PATH);
    }
    return;
  }
  n = (int)fread(buf, 1, sizeof buf - 1, f);
  fclose(f);
  buf[n < 0 ? 0 : n] = 0;
  info = strstr(buf, "\n--\n");
  if (info) {
    *info = 0;
    info += 4;
  }
  /* resposta: junta as linhas com espaco */
  for (i = 0; buf[i] && a < (int)sizeof ia_answer - 1; i++) ia_answer[a++] = buf[i] == '\n' || buf[i] == '\r' ? ' ' : buf[i];
  ia_answer[a] = 0;
  ia_info[0] = 0;
  if (info) {
    char* tok = strstr(info, "tok/s");
    char* ms = strstr(info, "[LLMRUN ");
    unsigned t = ms ? (unsigned)atoi(ms + 8) : k_ms() - ia_t_ask;
    char* b = tok;
    while (b && b > info && b[-1] != '[') b--;
    if (tok) {
      char speed[64];
      int l = (int)(tok - b) + 5;
      if (l > 63) l = 63;
      memcpy(speed, b, (size_t)l);
      speed[l] = 0;
      snprintf(ia_info, sizeof ia_info, "%d.%d s, %s", t / 1000, t % 1000 / 100, speed);
    } else {
      snprintf(ia_info, sizeof ia_info, "%d.%d s", t / 1000, t % 1000 / 100);
    }
  }
  remove(RESP_PATH);
  ia_busy = 0;
  ia_count++;
  ia_next = k_ms() + (unsigned)win_ms;
  ia_log("resposta", ia_answer);
  trace("ia: resposta", ia_count);
}

/* ---------- dados em CSV ---------- */
static FILE* csv;
static void csv_open(void) {
  csv = fopen(DIR_T "DADOS.CSV", "w");
  if (csv) fprintf(csv, "t_ms,rosto,yaw,pitch,roll,olhos,abertura,maos,dedos,levantada,mao_x,mao_y,movimento\n");
}
/* Grava as amostras novas (a janela chama; a thread nao usa a stdio). */
static void csv_rows(void) {
  static int done;
  int tot = s_total, k;
  if (!csv) return;
  if (tot - done > NS - 8) done = tot - (NS - 8); /* atrasou demais: pula */
  for (k = done; k < tot; k++) {
    const sample* s = &smp[k % NS];
    fprintf(csv, "%u,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n", s->t, s->face, s->yaw, s->pitch, s->roll, s->eyes,
            s->open, s->hands, s->fingers, s->raised, s->hx, s->hy, s->motion);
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

/* Texto quebrado em linhas de ate cols caracteres (quebra em espaco ou \n).
 * Devolve o y depois da ultima linha; para em y_max. */
static int panel_wrap(int x, int y, int x_end, int y_max, const char* s, unsigned fg) {
  int cols = (x_end - x) / (gui_char_w() > 0 ? gui_char_w() : 8), chh = gui_char_h();
  char line[256];
  if (cols > 255) cols = 255;
  if (cols < 10) cols = 10;
  while (*s && y + chh <= y_max) {
    int n = 0, cut = -1;
    while (s[n] && s[n] != '\n' && n < cols) {
      if (s[n] == ' ') cut = n;
      n++;
    }
    if (s[n] && s[n] != '\n' && cut > 0) n = cut;
    memcpy(line, s, (size_t)n);
    line[n] = 0;
    panel_text(x, y, x_end, line, fg, 0);
    y += chh + 2;
    s += n;
    while (*s == ' ' || *s == '\n') s++;
  }
  return y;
}

#define EVSHOW 8

/* ---------- thread da camera ----------
 * Le a webcam e analisa numa k_thread (outra CPU). A tarefa da janela e
 * cooperativa no WIN: enquanto o LLAMA calcula ela quase nao roda, e lendo a
 * camera por ela o kernel desligava a webcam ("ninguem lendo ha 5 s"). Aqui
 * a thread segue lendo e juntando dados; a janela so mostra.
 * Tres quadros RGBA: a thread escreve num que nao e nem o pronto nem o que a
 * janela esta mostrando. Sem malloc nem stdio na thread. */
static unsigned char* fb[3];
static volatile int fb_ready = -1, fb_inuse = -1;
static volatile int th_run, th_dead, th_frames, th_ms_cam, th_ms_an, th_mask, th_reset;

static int cam_thread(void* arg) {
  gevent ev[16];
  int tw = 0, r, n, i;
  unsigned t_a, t_b;
  (void)arg;
  while (th_run) {
    for (tw = 0; tw < 3; tw++)
      if (tw != fb_ready && tw != fb_inuse) break;
    t_a = k_ms();
    r = cam_grab(&gim, fb[tw], 200);
    if (r < 0) {
      th_dead = 1;
      break;
    }
    if (r == 0) continue;
    if (th_reset) {
      skin_init(&st.skin);
      face_reset(&st.face);
      st.face.base_l = st.face.base_r = 0;
      track_init(&st.track);
      th_reset = 0;
    }
    t_b = k_ms();
    n = an_frame(&st, &gim, ev, 16);
    th_ms_cam = (th_ms_cam * 7 + (int)(t_b - t_a)) / 8;
    th_ms_an = (th_ms_an * 7 + (int)(k_ms() - t_b)) / 8;
    add_sample();
    for (i = 0; i < n; i++) add_event(&ev[i]);
    draw_analysis(fb[tw], CAM_W, CAM_H, &st.face, st.hand, st.nh, &st.mask, th_mask, st.detect);
    fb_ready = tw;
    th_frames++;
  }
  return 0;
}

static int run_window(void) {
  gevent ev0[16];
  char lines[EVSHOW][80];
  unsigned lt[EVSHOW];
  int nl = 0, show_sent = 0, alive = 1, fps10 = 0, i, last_sw = 0, last_sh = 0, tid = -1, ev_seen = 0;
  int frames0 = 0, shown_frames = -1;
  unsigned t_fps, t_poll = 0, t_draw = 0;
  for (i = 0; i < 3; i++) fb[i] = (unsigned char*)calloc(1, (size_t)CAM_W * CAM_H * 4);
  if (gui_open_pct("MODEL01: gestos + IA (LLAMA)", 85, 85) != 0) {
    printf("MODEL01: abra pelo WIN (command MODEL01.EXE)\n");
    return 1;
  }
  if (!fb[2] || cam_start(CAM_W, CAM_H) != 0) {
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
  trace("camera: ligada", 0);
  /* Um quadro na tarefa da janela antes da thread: o BLOBS.C aloca a pilha
   * dele na primeira chamada (malloc fora da thread). */
  (void)an_frame(&st, &gim, ev0, 16);
  track_init(&st.track);
  th_run = 1;
  th_dead = 0;
  tid = k_thread_create(cam_thread, 0, 0, 0);
  trace("thread da camera", tid);
  if (tid <= 0) {
    th_run = 0;
    snprintf(ia_answer, sizeof ia_answer, "(nao criei a thread da camera: %d)", tid);
  }
  csv_open();
  t_fps = k_ms();
  ia_next = k_ms() + 3000u; /* primeira pergunta automatica: depois de 3 s */
  while (alive) {
    gui_event_t e;
    int sw, sh, chh, iw = CAM_W, ih = CAM_H, w, h, px, py, ymax, first = 1, cur;
    char t[200];
    const gface* f = &st.face;
    unsigned char* rgba;
    for (;;) {
      int ty;
      e.type = GUI_EV_NONE;
      /* sem quadro novo, espera um pouco por entrada (nao gira a CPU a toa) */
      ty = gui_wait(&e, first && th_frames == shown_frames ? 15 : 0);
      first = 0;
      if (ty == GUI_EV_NONE && e.type == GUI_EV_NONE) break;
      if (ty == GUI_EV_CLOSE || e.type == GUI_EV_CLOSE) alive = 0;
      if (e.type == GUI_EV_KEY) {
        int k = e.key;
        if (k == 27 || k == 'q') alive = 0;
        if (k == ' ') ia_ask(1);
        if (k == 'a' || k == 'A') {
          ia_auto = !ia_auto;
          ia_next = k_ms() + 1000u;
        }
        if (k == 'p' || k == 'P') show_sent = !show_sent;
        if (k == 'm' || k == 'M') th_mask = !th_mask;
        if (k == 'r' || k == 'R') th_reset = 1;
      }
    }
    if (!alive) break;
    if (th_dead) {
      trace("camera: parou", 0);
      snprintf(ia_answer, sizeof ia_answer, "(a webcam parou: feche e abra o MODEL01)");
      th_dead = 0;
    }
    /* gestos novos da thread -> lista da janela */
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
      }
    }
    csv_rows();
    /* IA: resposta chegou? hora de perguntar de novo? */
    if (k_ms() - t_poll >= 300u) {
      t_poll = k_ms();
      ia_poll();
    }
    if (ia_auto && !ia_busy && (int)(k_ms() - ia_next) >= 0) ia_ask(0);
    if (k_ms() - t_fps >= 1000) {
      fps10 = (th_frames - frames0) * 10000 / (int)(k_ms() - t_fps);
      frames0 = th_frames;
      t_fps = k_ms();
    }
    /* so redesenha com quadro novo (ou a cada 250 ms, pelo painel da IA) */
    if (th_frames == shown_frames && k_ms() - t_draw < 250u) continue;
    t_draw = k_ms();
    shown_frames = th_frames;
    cur = fb_ready;
    if (cur < 0) cur = 0;
    fb_inuse = cur;
    rgba = fb[cur];
    sw = gui_width();
    sh = gui_height();
    chh = gui_char_h();
    h = sh;
    w = iw * h / ih;
    if (w > sw * 55 / 100) {
      w = sw * 55 / 100;
      h = ih * w / iw;
    }
    if (sw != last_sw || sh != last_sh) {
      gui_fill(0, 0, sw, sh, BG);
      last_sw = sw;
      last_sh = sh;
    }
    if (w == iw && h == ih) gui_pixels(0, 0, w, h, rgba, iw * 4);
    else gui_image(0, 0, w, h, rgba, iw, ih, 0, 0, sw, sh);
    px = w + 12;
    py = 8;
    snprintf(t, sizeof t, "%d.%d q/s (camera %d ms, analise %d ms)  Espaco pergunta  A auto:%s  P texto  Esc",
             fps10 / 10, fps10 % 10, th_ms_cam, th_ms_an, ia_auto ? "sim" : "nao");
    panel_text(px, py, sw, t, 0xC0C0C0, 0);
    py += chh + 8;

    /* dados de agora */
    panel_text(px, py, sw, "Dados agora:", 0xFFFFFF, GUI_TEXT_BOLD);
    py += chh + 4;
    if (f->found) snprintf(t, sizeof t, "rosto: sim  yaw %d  pitch %d  roll %d", f->yaw, f->pitch, f->roll);
    else snprintf(t, sizeof t, "rosto: nenhum");
    panel_text(px, py, sw, t, f->found ? 0x80FF80 : 0xA0A0A0, 0);
    py += chh + 2;
    if (f->found) {
      const sample* s = &smp[(s_head - 1 + NS) % NS];
      snprintf(t, sizeof t, "olhos: %d achados  abertura %d%%", f->eyes, s->open);
    } else {
      t[0] = 0;
    }
    panel_text(px, py, sw, t, 0x80FFFF, 0);
    py += chh + 2;
    if (st.nh > 0)
      snprintf(t, sizeof t, "mao: %d  dedos %d%s  em (%d,%d)", st.nh, st.hand[0].fingers,
               st.hand[0].raised ? "  levantada" : "", st.hand[0].cx, st.hand[0].cy);
    else
      snprintf(t, sizeof t, "mao: nenhuma");
    panel_text(px, py, sw, t, st.nh > 0 ? 0xFFB080 : 0xA0A0A0, 0);
    py += chh + 2;
    snprintf(t, sizeof t, "movimento: %d por mil (%s)", st.motion, motion_word(st.motion));
    panel_text(px, py, sw, t, 0xA0A0A0, 0);
    py += chh + 10;

    /* gestos recentes */
    panel_text(px, py, sw, "Gestos:", 0xFFFFFF, GUI_TEXT_BOLD);
    py += chh + 4;
    for (i = 0; i < EVSHOW; i++) {
      unsigned age = i < nl ? k_ms() - lt[i] : 0;
      panel_text(px, py, sw, i < nl ? lines[i] : "", age < 1500 ? 0xFFFF60 : 0xD0D0D0, 0);
      py += chh + 2;
    }
    py += 8;

    /* IA */
    if (ia_busy)
      snprintf(t, sizeof t, "IA (Qwen 0.5B): pensando... %u s", (k_ms() - ia_t_ask) / 1000);
    else
      snprintf(t, sizeof t, "IA (Qwen 0.5B): resposta %d  %s", ia_count, ia_info);
    panel_text(px, py, sw, t, 0xFFFFFF, GUI_TEXT_BOLD);
    py += chh + 4;
    ymax = sh - 4;
    if (show_sent) {
      panel_text(px, py, sw, "Texto enviado:", 0xA0A0A0, 0);
      py += chh + 2;
      py = panel_wrap(px, py, sw - 4, ymax, ia_sent[0] ? ia_sent : "(nada ainda)", 0xB0B0FF);
    } else {
      py = panel_wrap(px, py, sw - 4, ymax, ia_answer, 0x60FF60);
    }
    if (py < sh) gui_fill(px, py, sw - px, sh - py, BG);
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
  int i;
  char* p;
  /* pasta do EXE (o kernel entrega argv[0] com o caminho completo) */
  snprintf(my_dir, sizeof my_dir, "%s", argc > 0 ? argv[0] : "");
  p = strrchr(my_dir, '\\');
  if (p) p[1] = 0;
  else strcpy(my_dir, "D:\\SOURCE\\SODOS\\develop\\gesture\\model01\\");
  for (i = 1; i < argc; i++) {
    const char* a = argv[i];
    if ((a[0] == '/' || a[0] == '-') && (a[1] == 'M' || a[1] == 'm') && a[2] == ':')
      snprintf(model_path, sizeof model_path, "%s", a + 3);
    else if ((a[0] == '/' || a[0] == '-') && (a[1] == 'S' || a[1] == 's') && a[2] == ':')
      win_ms = atoi(a + 3) * 1000;
    else if (a[1] == '?') {
      printf("MODEL01 [/M:modelo.ggu] [/S:segundos]\n"
             "  gestos pela webcam + resumo para um LLM local (LLAMA.EXE)\n"
             "  padrao: modelo %s, resumo dos ultimos 6 s\n",
             MODEL_DEF);
      return 0;
    }
  }
  if (win_ms < 2000) win_ms = 2000;
  if (an_init(&st) != 0 || img_alloc_g(&gim) != 0) {
    printf("MODEL01: sem memoria\n");
    return 1;
  }
  st.detect = D_ALL;
  trace("inicio", 0);
  return run_window();
}
