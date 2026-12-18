/* visual/prato_cache.c - cache do prato de vidro dos icones.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------------------------------------------------------------------------
 * Cache do prato de vidro dos icones (th_glass_plate), 2026-12-09.
 * O prato e um desfoque de 4 passes do fundo com uma raiz por pixel: no perfil
 * do Speedometer no Firefox, redesenhar os pratos a cada quadro levava ~25% da
 * CPU0. O resultado so muda se o fundo sob o icone, a posicao ou o veu do tema
 * mudarem, entao cada entrada guarda o retangulo pronto com o hash do fundo e,
 * no proximo redesenho igual, so copia de volta. O arraste de um icone limpa
 * tudo (pgc_limpa); o icone arrastado ocupa uma vaga so (a menos usada).
 * Fica no fim do arquivo: variaveis novas no fim nao baguncam a TROCA.
 * ------------------------------------------------------------------------- */
#define PGC_N 96
struct pgc_ent {
  int x, y, s, bw, bh;
  uint32_t uso; /* relogio do ultimo uso (vaga menos usada sai primeiro) */
  uint32_t cap; /* pixels que cabem em px */
  uint64_t hsh;
  uint32_t* px; /* bw * bh pixels prontos (kmalloc; >= 16 KB vai para a alta) */
};
static struct pgc_ent* pgc_tab;
static uint32_t pgc_relogio;

static void pgc_limpa(void) {
  int i;
  if (!pgc_tab) return;
  for (i = 0; i < PGC_N; i++) pgc_tab[i].bw = 0; /* buffers ficam para reuso */
}

static int pgc_hit(int x, int y, int s, int bx0, int by0, int bw, int bh, uint64_t hsh) {
  int i, px, py;
  if (!pgc_tab) return 0;
  for (i = 0; i < PGC_N; i++) {
    struct pgc_ent* e = &pgc_tab[i];
    if (e->bw != bw || e->hsh != hsh || e->x != x || e->y != y || e->s != s || e->bh != bh)
      continue;
    for (py = 0; py < bh; py++) {
      volatile uint32_t* row = pg_row(by0 + py) + bx0;
      const uint32_t* src = e->px + py * bw;
      for (px = 0; px < bw; px++) row[px] = src[px];
    }
    e->uso = ++pgc_relogio;
    return 1;
  }
  return 0;
}

static void pgc_put(int x, int y, int s, int bx0, int by0, int bw, int bh, uint64_t hsh) {
  struct pgc_ent* e;
  uint32_t need = (uint32_t)(bw * bh);
  int i, px, py;
  if (!pgc_tab) {
    pgc_tab = (struct pgc_ent*)kmalloc((uint32_t)sizeof(struct pgc_ent) * PGC_N);
    if (!pgc_tab) return;
    for (i = 0; i < PGC_N; i++) {
      pgc_tab[i].bw = 0;
      pgc_tab[i].uso = 0;
      pgc_tab[i].cap = 0;
      pgc_tab[i].px = 0;
    }
  }
  e = &pgc_tab[0];
  for (i = 0; i < PGC_N; i++) {
    if (!pgc_tab[i].bw) {
      e = &pgc_tab[i];
      break;
    }
    if (pgc_tab[i].uso < e->uso) e = &pgc_tab[i];
  }
  if (e->cap < need) {
    if (e->px) kfree(e->px);
    e->px = (uint32_t*)kmalloc(need * 4u);
    e->cap = e->px ? need : 0;
    if (!e->px) {
      e->bw = 0;
      return;
    }
  }
  for (py = 0; py < bh; py++) {
    volatile uint32_t* row = pg_row(by0 + py) + bx0;
    uint32_t* dst = e->px + py * bw;
    for (px = 0; px < bw; px++) dst[px] = row[px];
  }
  e->x = x;
  e->y = y;
  e->s = s;
  e->bw = bw;
  e->bh = bh;
  e->hsh = hsh;
  e->uso = ++pgc_relogio;
}

/* HANG.LOG (hang.c): a tarefa com a vez no WIN. vez_ms = ha quanto tempo ela
 * roda sem ceder (o desktop fica parado esse tempo todo); ix = a janela
 * corrente, gid = a da tarefa, ok = o gui_ok dela (0 = as chamadas de janela
 * dela voltam com erro). Devolve 0 se o laco do WIN e que esta com a vez. */
int gui_hang_task(uint32_t* vez_ms, int* ix, int* gid, int* ok) {
  if (!host_on || !gtasks || task_cur < 0 || task_cur >= TASK_MAX) return 0;
  *vez_ms = (uint32_t)irq_ticks() - task_slice_t0;
  *ix = gui_ix;
  *gid = gtasks[task_cur].gid;
  *ok = gwins && gui_ix >= 0 && gui_ix < GUI_MAX && gui.open &&
        (gtasks[task_cur].gid == gui_ix || GOWN(gui_ix) == task_cur + 1);
  return 1;
}

/* k_gui_min (WINE.DLL: SC_MINIMIZE e ShowWindow(SW_MINIMIZE/SW_RESTORE) do
 * programa; e o "_" que o Claude Desktop e o DeepSeek Harness, Electron sem
 * moldura, desenham no proprio titulo). op 1 minimiza (como o botao "_" do
 * WIN, com a animacao), 0 restaura e traz para a frente, < 0 so consulta.
 * Devolve 1 minimizada, 0 nao, -1 sem janela. A escondida por estar noutra
 * area (AV_MIN0) nao conta como minimizada. Funcao nova no fim do arquivo:
 * o TROCA KERNEL nao mexe nas do laco do WIN. */
int gui_min_set(int op) {
  int m;
  if (!gui_ok()) return -1;
  m = gui.min && gui.min != AV_MIN0;
  if (op == 1 && !gui.min && !gui.panel && !(gui.estilo & GUI_EST_SEM_MIN)) {
    mn_minimiza(-1, gui_ix, 1);
    m = gui.min != 0;
  } else if (op == 0 && m) {
    mn_restaura(-1, gui_ix, 1);
    m = 0; /* volta no fim da animacao */
  }
  return m;
}

/* [Launcher] do WIN.CFG: Hotkey= e o pedido do launcher (ver lcfg_extra).
 * No fim do arquivo de proposito (troca a quente). */
static struct lcfg_extra lcfg_x;
static struct lcfg_extra* lcx(void) { return &lcfg_x; }
