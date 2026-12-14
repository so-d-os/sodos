/* HTTP/1.0 na porta pedida. Uma resposta e a conexao fecha.
 * GET /exec?cmd=...   POST /exec com o comando no corpo
 * GET /mouse          POST /mouse  x=&y=&click=1
 * POST /click         mesmo que o mouse com clique */
#include "linkext.h"
#include "httpd.h"
#include "irq.h"
#include "net.h"
#include "shell.h"
#include "visual.h"
#include "png.h"
#include "serial.h"
#include "mm.h"
#include "kthread.h"
#include "drives.h"

int win_task_current(void); /* video/visual.c: tarefa do WIN rodando, -1 = o laco */

/* Saida do /exec: ate 32 KB (antes 4,5 KB cortava um DIR ou um make). */
#define CAP_MAX 32768

static int listening;
static int port_num;
static int poll_lock;
static int in_cmd;

static int eq(const char* a, const char* b) {
  while (*a && *a == *b) { a++; b++; }
  return *a == *b;
}

static int starts(const char* s, const char* p) {
  while (*p) {
    if (*s != *p) return 0;
    s++;
    p++;
  }
  return 1;
}

static int hexd(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static void urldec(char* s) {
  char* w = s;
  while (*s) {
    if (*s == '+') {
      *w++ = ' ';
      s++;
    } else if (*s == '%' && hexd(s[1]) >= 0 && hexd(s[2]) >= 0) {
      *w++ = (char)((hexd(s[1]) << 4) | hexd(s[2]));
      s += 3;
    } else {
      *w++ = *s++;
    }
  }
  *w = 0;
}

static int form_get(const char* s, const char* key, char* dst, int max) {
  int klen = 0;
  if (!s || !key || !dst || max < 2) return 0;
  while (key[klen]) klen++;
  while (*s) {
    int i = 0;
    while (i < klen && s[i] == key[i]) i++;
    if (i == klen && s[i] == '=') {
      int n = 0;
      s += i + 1;
      while (*s && *s != '&' && n < max - 1) dst[n++] = *s++;
      dst[n] = 0;
      urldec(dst);
      return 1;
    }
    while (*s && *s != '&') s++;
    if (*s == '&') s++;
  }
  return 0;
}

/* Como o form_get, mas o valor vem num kmalloc do tamanho dele (kfree depois),
 * ou 0 se a chave nao esta em s ou falta memoria. Sem teto: o pedido inteiro
 * ja cabe no buffer do net_srv_take (8 KB). */
static char* form_dup(const char* s, const char* key) {
  int klen = 0;
  if (!s || !key) return 0;
  while (key[klen]) klen++;
  while (*s) {
    int i = 0;
    while (i < klen && s[i] == key[i]) i++;
    if (i == klen && s[i] == '=') {
      const char* v = s + i + 1;
      int n = 0, k;
      char* d;
      while (v[n] && v[n] != '&') n++;
      d = (char*)kmalloc((uint32_t)n + 1u);
      if (!d) return 0;
      for (k = 0; k < n; k++) d[k] = v[k];
      d[n] = 0;
      urldec(d);
      return d;
    }
    while (*s && *s != '&') s++;
    if (*s == '&') s++;
  }
  return 0;
}

/* A linha de /exec e /win/execute: cmd= na query, cmd= no corpo, ou a
 * primeira linha do corpo. Do tamanho que vier (antes cortava em 239
 * caracteres); kfree depois. 0 = vazia ou sem memoria. */
static char* cmd_get(const char* q, const char* body) {
  char* c = form_dup(q, "cmd");
  if (c && !c[0]) {
    kfree(c);
    c = 0;
  }
  if (!c) c = form_dup(body, "cmd");
  if (!c && body && body[0]) {
    int n = 0, k;
    while (body[n] && body[n] != '\r' && body[n] != '\n') n++;
    c = (char*)kmalloc((uint32_t)n + 1u);
    if (c) {
      for (k = 0; k < n; k++) c[k] = body[k];
      c[n] = 0;
      urldec(c);
    }
  }
  if (c && !c[0]) {
    kfree(c);
    c = 0;
  }
  return c;
}

static int num_of(const char* s, int* out) {
  int sign = 1;
  int v = 0;
  int any = 0;
  if (!s || !s[0]) return 0;
  if (*s == '-') { sign = -1; s++; }
  while (*s >= '0' && *s <= '9') {
    v = v * 10 + (*s - '0');
    s++;
    any = 1;
  }
  if (!any) return 0;
  *out = sign < 0 ? -v : v;
  return 1;
}

static int eq_ci(const char* a, const char* b) {
  while (*a && *b) {
    char ca = *a;
    char cb = *b;
    if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
    if (ca != cb) return 0;
    a++;
    b++;
  }
  return *a == *b;
}

static int q_int(const char* q, const char* key, int def) {
  char buf[16];
  int v;
  if (form_get(q, key, buf, (int)sizeof(buf)) && num_of(buf, &v)) return v;
  return def;
}

static char cap_buf[CAP_MAX];
static int cap_n;

static void cap_putc(char c) {
  if (cap_n < (int)sizeof(cap_buf) - 1) cap_buf[cap_n++] = c;
}

static int is_win_word(const char* s) {
  char b[8];
  int i;
  for (i = 0; i < 7 && s[i] && s[i] != ' '; i++) {
    char c = s[i];
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    b[i] = c;
  }
  b[i] = 0;
  return eq(b, "win") || eq(b, "visual");
}

/* 1 = a conexao ainda e a mesma e a resposta pode sair. */
static int run_cmd(const char* cmd, const char* pids, char* out, int* outn, int max) {
  /* a linha vai picada pelo shell (tokenize): copia do tamanho dela, sem
   * teto (antes line[240] cortava em 239 caracteres) */
  char* line;
  const char* quem;
  static char saved[CAP_MAX];
  int saved_n = 0;
  int i = 0;
  int gen;
  int nested;
  void (*prev)(char c);
  struct drives_state* dprev;
  while (cmd[i] && cmd[i] != '\r' && cmd[i] != '\n') i++;
  line = (char*)kmalloc((uint32_t)i + 1u);
  if (line) {
    int k;
    for (k = 0; k < i; k++) line[k] = cmd[k];
    line[i] = 0;
  }
  if (!line || (in_cmd && is_win_word(line))) {
    const char* m = line ? "win ja aberto\n" : "sem memoria para a linha\n";
    int n = 0;
    while (m[n] && n < max - 1) { out[n] = m[n]; n++; }
    out[n] = 0;
    *outn = n;
    if (line) kfree(line);
    return 1;
  }
  nested = in_cmd;
  if (nested) {
    saved_n = cap_n;
    if (saved_n > (int)sizeof(saved)) saved_n = (int)sizeof(saved);
    for (i = 0; i < saved_n; i++) saved[i] = cap_buf[i];
  }
  cap_n = 0;
  prev = shell_get_out();
  shell_set_out(cap_putc);
  gen = (int)net_srv_gen();
  in_cmd = 1;
  poll_lock = 0;
  /* Unidade e pastas da tela (no WIN, as do desktop), nunca as do Command
   * ou programa que estiver rodando quando o pedido chega: o cd da API
   * mudava a pasta dele. O Command aberto pelo COMMAND da API comeca nelas. */
  dprev = drives_state_use(0);
  quem = win_box_quem(pids);   /* a BOX de quem pede (docs/BOX.md) */
  {
    /* prazo do programa que ela abrir no laco do WIN (gui_world_leave) */
    extern volatile uint32_t api_exec_t0;
    uint32_t antes = api_exec_t0, agora = (uint32_t)irq_ticks();
    if (!antes) api_exec_t0 = agora ? agora : 1u;
    shell_exec_line(line);
    api_exec_t0 = antes;
  }
  kfree(line);
  (void)win_box_quem(quem);
  drives_state_use(dprev);
  poll_lock = 1;
  in_cmd = nested;
  shell_set_out(prev);
  if ((int)net_srv_gen() != gen) {
    if (nested) {
      cap_n = saved_n;
      for (i = 0; i < saved_n; i++) cap_buf[i] = saved[i];
    }
    return 0;
  }
  if (cap_n > max - 1) cap_n = max - 1;
  for (i = 0; i < cap_n; i++) out[i] = cap_buf[i];
  out[cap_n] = 0;
  *outn = cap_n;
  if (nested) {
    cap_n = saved_n;
    for (i = 0; i < saved_n; i++) cap_buf[i] = saved[i];
  }
  return 1;
}

static void add_str(char* d, int* n, int max, const char* s) {
  while (*s && *n < max - 1) d[(*n)++] = *s++;
  d[*n] = 0;
}

static void add_num(char* d, int* n, int max, int v) {
  char tmp[16];
  int32_to_string(v, tmp, (int)sizeof(tmp));
  add_str(d, n, max, tmp);
}

static void reply(int code, const char* reason, const char* body, int blen, int head) {
  char pkt[512];
  int n = 0;
  char nb[16];
  int sendn;
  if (blen < 0) blen = 0;
  sendn = head ? 0 : blen;
  if (!body) sendn = 0;
  add_str(pkt, &n, (int)sizeof(pkt), "HTTP/1.0 ");
  add_num(pkt, &n, (int)sizeof(pkt), code);
  add_str(pkt, &n, (int)sizeof(pkt), " ");
  add_str(pkt, &n, (int)sizeof(pkt), reason);
  add_str(pkt, &n, (int)sizeof(pkt), "\r\nContent-Type: text/plain\r\nContent-Length: ");
  int32_to_string(blen, nb, (int)sizeof(nb));
  add_str(pkt, &n, (int)sizeof(pkt), nb);
  add_str(pkt, &n, (int)sizeof(pkt), "\r\nConnection: close\r\n\r\n");
  if (sendn <= 0) {
    net_srv_send(pkt, n);
    return;
  }
  /* cabecalho e corpo em escritas separadas: o corpo pode ter ate CAP_MAX */
  if (net_srv_write(pkt, n, 0) == 0) net_srv_write(body, sendn, 1);
}

static const char PAGE[] =
  "SO DOS HTTP\n"
  "GET /win\n"
  "GET /win/printscreen[?format=png&scale=2&level=6]\n"
  "GET /win/printscreen.png[?scale=2&level=6]\n"
  "GET /win/mouse/coord\n"
  "GET /win/mouse?x=10&y=20&click=1\n"
  "GET /win/windows\n"
  "GET /win/launch?path=D:\\X.EXE\n"
  "GET /win/close?program=Gerenciador\n"
  "GET /win/execute?cmd=help\n"
  "POST /win/execute   corpo = comando\n"
  "GET /exec?cmd=help\n"
  "POST /exec   corpo = comando\n"
  "POST /mouse  x=10&y=20&click=1\n";

static void put_u16(uint8_t* p, unsigned v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}

static void put_u32(uint8_t* p, unsigned v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16);
  p[3] = (uint8_t)(v >> 24);
}

static int send_hdr(int code, const char* reason, const char* ctype, int blen, int head) {
  char pkt[256];
  int n = 0;
  char nb[16];
  add_str(pkt, &n, (int)sizeof(pkt), "HTTP/1.0 ");
  add_num(pkt, &n, (int)sizeof(pkt), code);
  add_str(pkt, &n, (int)sizeof(pkt), " ");
  add_str(pkt, &n, (int)sizeof(pkt), reason);
  add_str(pkt, &n, (int)sizeof(pkt), "\r\nContent-Type: ");
  add_str(pkt, &n, (int)sizeof(pkt), ctype);
  add_str(pkt, &n, (int)sizeof(pkt), "\r\nContent-Length: ");
  int32_to_string(blen, nb, (int)sizeof(nb));
  add_str(pkt, &n, (int)sizeof(pkt), nb);
  add_str(pkt, &n, (int)sizeof(pkt), "\r\nConnection: close\r\n\r\n");
  return net_srv_write(pkt, n, head || blen == 0);
}

static void send_bmp(int scale) {
  int w = 0, h = 0, sw, sh, y, row, x, sy, sx, n;
  unsigned imagesz, filesz;
  uint8_t hdr[54];
  uint8_t* line;
  uint8_t* src;
  if (!win_screen_size(&w, &h) || w < 1 || h < 1 || w > 2048) {
    reply(404, "Not Found", "win fechado\n", 12, 0);
    return;
  }
  if (scale < 1) scale = 1;
  sw = (w + scale - 1) / scale;
  sh = (h + scale - 1) / scale;
  if (sw < 1) sw = 1;
  if (sh < 1) sh = 1;
  row = (sw * 3 + 3) & ~3;
  /* Fora do BSS: o nucleo tem de acabar antes do slot 0x58000. */
  line = (uint8_t*)kmalloc((uint32_t)row);
  src = (uint8_t*)kmalloc((uint32_t)(w * 3));
  if (!line || !src) {
    if (line) kfree(line);
    if (src) kfree(src);
    reply(500, "Error", "sem memoria\n", 12, 0);
    return;
  }
  imagesz = (unsigned)row * (unsigned)sh;
  filesz = 54u + imagesz;
  for (x = 0; x < 54; x++) hdr[x] = 0;
  hdr[0] = 'B';
  hdr[1] = 'M';
  put_u32(hdr + 2, filesz);
  put_u32(hdr + 10, 54);
  put_u32(hdr + 14, 40);
  put_u32(hdr + 18, (unsigned)sw);
  put_u32(hdr + 22, (unsigned)sh);
  put_u16(hdr + 26, 1);
  put_u16(hdr + 28, 24);
  put_u32(hdr + 34, imagesz);
  if (send_hdr(200, "OK", "image/bmp", (int)filesz, 0) < 0 ||
      net_srv_write(hdr, 54, 0) < 0) {
    kfree(src);
    kfree(line);
    return;
  }
  win_shot_vram(1);   /* as janelas na VRAM (Firefox) saem delas */
  for (y = sh - 1; y >= 0; y--) {
    sy = y * scale;
    if (sy >= h) sy = h - 1;
    n = win_screen_bgr(sy, src, w);
    if (n <= 0) {
      n = w;
      for (x = 0; x < n * 3; x++) src[x] = 0;
    }
    for (x = 0; x < sw; x++) {
      sx = x * scale;
      if (sx >= n) sx = n - 1;
      line[x * 3 + 0] = src[sx * 3 + 0];
      line[x * 3 + 1] = src[sx * 3 + 1];
      line[x * 3 + 2] = src[sx * 3 + 2];
    }
    for (x = sw * 3; x < row; x++) line[x] = 0;
    if (net_srv_write(line, row, y == 0) < 0) break;
  }
  win_shot_vram(0);
  kfree(src);
  kfree(line);
}

static void send_png(int scale, int level) {
  int w = 0, h = 0, sw, sh, y, x, sy, sx, n, len = 0;
  uint8_t* row;
  uint8_t* rgb;
  uint8_t* png;
  if (!win_screen_size(&w, &h) || w < 1 || h < 1 || w > 2048) {
    reply(404, "Not Found", "win fechado\n", 12, 0);
    return;
  }
  if (scale < 1) scale = 1;
  sw = (w + scale - 1) / scale;
  sh = (h + scale - 1) / scale;
  if (sw < 1) sw = 1;
  if (sh < 1) sh = 1;
  row = (uint8_t*)kmalloc((uint32_t)(w * 3));
  rgb = (uint8_t*)umalloc_owned((uint32_t)(sw * sh * 3), 0);
  if (!row || !rgb) {
    if (row) kfree(row);
    if (rgb) ufree(rgb);
    reply(500, "Error", "sem memoria\n", 12, 0);
    return;
  }
  win_shot_vram(1);
  for (y = 0; y < sh; y++) {
    sy = y * scale;
    if (sy >= h) sy = h - 1;
    n = win_screen_bgr(sy, row, w);
    if (n <= 0) {
      n = w;
      for (x = 0; x < n * 3; x++) row[x] = 0;
    }
    for (x = 0; x < sw; x++) {
      sx = x * scale;
      if (sx >= n) sx = n - 1;
      rgb[(y * sw + x) * 3 + 0] = row[sx * 3 + 2];
      rgb[(y * sw + x) * 3 + 1] = row[sx * 3 + 1];
      rgb[(y * sw + x) * 3 + 2] = row[sx * 3 + 0];
    }
  }
  win_shot_vram(0);
  kfree(row);
  png = png_encode_rgb(rgb, sw, sh, sw * 3, level, &len);
  ufree(rgb);
  if (!png) {
    reply(500, "Error", "sem memoria\n", 12, 0);
    return;
  }
  if (send_hdr(200, "OK", "image/png", len, 0) < 0 ||
      net_srv_write(png, len, 1) < 0) {
    ufree(png);
    return;
  }
  ufree(png);
}

static void handle(char* req) {
  char method[8];
  char path[80];
  char* sp;
  char* q;
  char* body;
  int i, mi, head;
  static char out[CAP_MAX + 16];
  int outn = 0;
  for (i = 0; i < 7 && req[i] && req[i] != ' '; i++) {
    char c = req[i];
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    method[i] = c;
  }
  method[i] = 0;
  mi = i;
  if (req[mi] != ' ') {
    reply(400, "Bad Request", "pedido\n", 7, 0);
    return;
  }
  sp = req + mi + 1;
  i = 0;
  while (sp[i] && sp[i] != ' ' && i < (int)sizeof(path) - 1) {
    path[i] = sp[i];
    i++;
  }
  path[i] = 0;
  q = 0;
  for (i = 0; path[i]; i++) {
    if (path[i] == '?') {
      path[i] = 0;
      q = path + i + 1;
      break;
    }
  }
  body = 0;
  for (i = 0; req[i]; i++) {
    if (req[i] == '\r' && req[i + 1] == '\n' && req[i + 2] == '\r' && req[i + 3] == '\n') {
      body = req + i + 4;
      break;
    }
  }
  head = eq(method, "HEAD");
  if (!eq(method, "GET") && !eq(method, "POST") && !eq(method, "PUT") &&
      !eq(method, "DELETE") && !head) {
    reply(405, "Method Not Allowed", "metodo\n", 7, 0);
    return;
  }
  serial_puts("[httpd] ");
  serial_puts(method);
  serial_puts(" ");
  serial_puts(path);
  serial_puts("\n");
  if (eq(path, "/") || eq(path, "")) {
    reply(200, "OK", PAGE, (int)(sizeof(PAGE) - 1), head);
    return;
  }
  if (eq(path, "/exec")) {
    char* cmd = cmd_get(q, body);
    char pids[80];
    int ok;
    if (!cmd) {
      reply(400, "Bad Request", "comando vazio\n", 14, head);
      return;
    }
    /* pids do SODOS do programa que pede, e dos pais dele (SODOS_PIDS) */
    pids[0] = 0;
    if (!form_get(q, "pids", pids, (int)sizeof(pids)) && body)
      form_get(body, "pids", pids, (int)sizeof(pids));
    ok = run_cmd(cmd, pids, out, &outn, (int)sizeof(out));
    kfree(cmd);
    if (ok) reply(200, "OK", out, outn, head);
    return;
  }
  if (eq(path, "/win")) {
    const char* t =
      "GET /win/printscreen\n"
      "GET /win/printscreen?format=png&scale=2&level=6\n"
      "GET /win/printscreen.png?scale=2&level=6\n"
      "GET /win/mouse/coord\n"
      "GET /win/mouse?x=10&y=20&click=1\n"
      "GET /win/windows\n"
      "GET /win/close?program=Gerenciador\n"
      "GET /win/execute?cmd=dir\n"
      "POST /win/execute\n"
      "POST /win/close\n";
    int n = 0;
    while (t[n]) n++;
    reply(200, "OK", t, n, head);
    return;
  }
  if (eq(path, "/win/printscreen") || eq(path, "/win/printscreen.png")) {
    int scale = q_int(q, "scale", 1);
    int level = q_int(q, "level", q_int(q, "quality", 6));
    char fmt[8];
    int png = eq(path, "/win/printscreen.png");
    fmt[0] = 0;
    form_get(q, "format", fmt, (int)sizeof(fmt));
    if (eq_ci(fmt, "png")) png = 1;
    else if (eq_ci(fmt, "bmp")) png = 0;
    if (scale < 1) scale = 1;
    if (scale > 8) scale = 8;
    if (level < 1) level = 1;
    if (level > 9) level = 9;
    if (head) {
      send_hdr(200, "OK", png ? "image/png" : "image/bmp", 0, 1);
      return;
    }
    if (png) send_png(scale, level);
    else send_bmp(scale);
    return;
  }
  if (eq(path, "/win/launch")) {
    /* Abre um programa como janela do WIN (o mesmo pedido de k_win_launch). */
    char lp[LINKEXT_PATH_MAX];
    lp[0] = 0;
    if (!form_get(q, "path", lp, (int)sizeof(lp))) form_get(body, "path", lp, (int)sizeof(lp));
    if (lp[0] && win_launch(lp) == 0) reply(200, "OK", "ok\n", 3, head);
    else reply(400, "Bad Request", "path vazio\n", 11, head);
    return;
  }
  if (eq(path, "/win/key")) {
    char ks[12];
    int ch = -1;
    ks[0] = 0;
    if (!form_get(q, "k", ks, (int)sizeof(ks))) form_get(body, "k", ks, (int)sizeof(ks));
    if (ks[0]) {
      int i = 0;
      while (ks[i]) {
        ch = (ch < 0 ? 0 : ch) * 10 + (ks[i] - '0');
        i++;
      }
    }
    if (ch >= 0 && win_api_key(ch) == 0) {
      reply(200, "OK", "ok\n", 3, head);
    } else {
      reply(404, "Not Found", "sem janela com foco\n", 21, head);
    }
    return;
  }
  if (eq(path, "/win/mouse/coord") || eq(path, "/win/windows") ||
      eq(path, "/win/close") || eq(path, "/win/execute") ||
      eq(path, "/win/mouse")) {
    if (eq(path, "/win/mouse/coord")) {
      int x = 0, y = 0;
      mouse_api_pos(&x, &y);
      outn = 0;
      add_str(out, &outn, (int)sizeof(out), "x ");
      add_num(out, &outn, (int)sizeof(out), x);
      add_str(out, &outn, (int)sizeof(out), " y ");
      add_num(out, &outn, (int)sizeof(out), y);
      add_str(out, &outn, (int)sizeof(out), "\n");
      reply(200, "OK", out, outn, head);
      return;
    }
    if (eq(path, "/win/windows")) {
      outn = win_windows(out, (int)sizeof(out));
      if (outn < 0) reply(404, "Not Found", "win fechado\n", 12, head);
      else {
        int n = 0;
        while (out[n]) n++;
        reply(200, "OK", out, n, head);
      }
      return;
    }
    if (eq(path, "/win/close")) {
      char name[32];
      name[0] = 0;
      if (!form_get(q, "program", name, (int)sizeof(name)))
        if (!form_get(body, "program", name, (int)sizeof(name)))
          if (!form_get(q, "title", name, (int)sizeof(name)))
            form_get(body, "title", name, (int)sizeof(name));
      if (!name[0]) {
        reply(400, "Bad Request", "program vazio\n", 14, head);
        return;
      }
      if (win_close(name) == 0) reply(200, "OK", "fechou\n", 7, head);
      else reply(404, "Not Found", "nao achei\n", 10, head);
      return;
    }
    if (eq(path, "/win/execute")) {
      char* cmd = cmd_get(q, body);
      int ok;
      if (!cmd) {
        reply(400, "Bad Request", "comando vazio\n", 14, head);
        return;
      }
      ok = run_cmd(cmd, "", out, &outn, (int)sizeof(out));
      kfree(cmd);
      if (ok) reply(200, "OK", out, outn, head);
      return;
    }
  }
  if (eq(path, "/mouse") || eq(path, "/click") || eq(path, "/win/mouse")) {
    char xs[16], ys[16], cs[16];
    int x = 0, y = 0, click = 0, have = 0;
    mouse_api_pos(&x, &y);
    xs[0] = ys[0] = cs[0] = 0;
    if (form_get(q, "x", xs, (int)sizeof(xs)) || form_get(body, "x", xs, (int)sizeof(xs))) {
      if (num_of(xs, &x)) have = 1;
    }
    if (form_get(q, "y", ys, (int)sizeof(ys)) || form_get(body, "y", ys, (int)sizeof(ys))) {
      if (num_of(ys, &y)) have = 1;
    }
    if (eq(path, "/click")) click = 1;
    if (form_get(q, "click", cs, (int)sizeof(cs)) || form_get(body, "click", cs, (int)sizeof(cs)))
      num_of(cs, &click);
    if (have || click || eq(method, "POST") || eq(method, "PUT"))
      mouse_api(x, y, click ? 1 : 0);
    mouse_api_pos(&x, &y);
    outn = 0;
    add_str(out, &outn, (int)sizeof(out), "x ");
    add_num(out, &outn, (int)sizeof(out), x);
    add_str(out, &outn, (int)sizeof(out), " y ");
    add_num(out, &outn, (int)sizeof(out), y);
    add_str(out, &outn, (int)sizeof(out), click ? " click 1\n" : " click 0\n");
    reply(200, "OK", out, outn, head);
    return;
  }
  reply(404, "Not Found", "nao achei\n", 10, head);
}

void httpd_start(int port) {
  char num[16];
  if (port <= 0 || port > 65535) return;
  if (listening) {
    if (port_num == port) return;
    httpd_stop();
  }
  if (!net_ready()) {
    puts_k("HTTP: sem rede\n");
    return;
  }
  port_num = port;
  net_srv_listen(port);
  listening = 1;
  int32_to_string(port, num, (int)sizeof(num));
  puts_k("HTTP na porta ");
  puts_k(num);
  puts_k(". GET /   POST /exec   POST /mouse\n");
  serial_puts("[httpd] escuta ");
  serial_puts(num);
  serial_puts("\n");
}

void httpd_stop(void) {
  if (!listening) return;
  listening = 0;
  port_num = 0;
  net_srv_stop();
  serial_puts("[httpd] parado\n");
}

int httpd_port(void) { return listening ? port_num : 0; }

void httpd_poll(void) {
  static char req[8192];
  int n;
  if (!listening || poll_lock) return;
  /* So no laco do WIN ou numa tela do DOS. Quem chama o nic_poll pode ser
   * uma thread em outra CPU (a da VM do WSL, ao ler a fila do NAT) ou uma
   * tarefa do WIN (o WINE mexendo em soquete): o pedido roda um comando e
   * mexe na tela, entao espera o proximo poll de um desses dois. */
  if (kt_in_thread() || win_task_current() >= 0) return;
  poll_lock = 1;
  n = net_srv_take(req, (int)sizeof(req));
  if (n > 0) handle(req);
  poll_lock = 0;
}
