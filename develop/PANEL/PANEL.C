/* panel.c - PANEL.EXE: painel de IA do SODOS, docado na lateral direita.
 *
 * Chat com a API no formato OpenAI (DeepSeek por padrao), na mesma linha do
 * AIPANEL, com mais recursos:
 *   - janela docada (gui_dock_open) com bolhas "voce" / "SODOS";
 *   - resposta letra por letra (streaming SSE da API);
 *   - rolagem por roda do rato, setas, PgUp/PgDn e Ctrl+Home/End;
 *   - ferramentas: ```cmd, ```write CAMINHO e ```open (e tool_calls);
 *   - sessoes gravadas sozinhas em SESSOES\dd-mm-aa-hhmmss.SES; F2 lista,
 *     carrega e apaga;
 *   - anexos de arquivo ou pasta no system prompt: F4 anexa, F5 tira;
 *   - Ctrl+V anexa a imagem do clipboard (Ctrl+PrintScreen) e a manda como
 *     imagem (multimodal) junto com a pergunta; F6 tira;
 *   - pergunta da IA com opcoes (bloco ```ask): vira um cartao com botoes.
 *
 * Le o mesmo AGENT.CFG do AGENT.EXE (key, url, model, deepseek= e sessoes=).
 * O cliente da API e o agent/ai_client.c do src13 (fonte unica, como no
 * AIPANEL): este arquivo o INCLUI (nunca o linka junto) a partir de um
 * AI_CLIENT.C copiado do src13 para esta pasta (veja o LEIA.TXT).
 *
 *   cc -I D:\ -L D:\ -o PANEL.EXE PANEL.C D:\GUI.DLL D:\IMG.DLL
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <gui.h>
#include <widgets.h>
#include <img.h>
#include <so.h>
#include "ai_client.c"

/* O AI_CLIENT.H instalado no D: pode ainda nao ter esta funcao (o AI_CLIENT.C
 * desta pasta e novo): declara com a mesma assinatura para compilar. */
int ai_chat_tools_img(const ai_cfg_t* c, const ai_msg_t* msgs, int n,
                      const unsigned char* png, int png_len,
                      void (*on_token)(void* ud, const char* s, int n), void* ud,
                      ai_tool_t* tools, int max_tools);

/* gui.h so define GUI_KEY_F1 e GUI_KEY_F12: as F sao F1 + (n - 1). */
#define K_F(n) (GUI_KEY_F1 + ((n) - 1))

#define MSG_MAX 80
#define MSG_LEN 2400
#define ROLE_ME 1
#define ROLE_AI 0
#define ROLE_SYS 2
#define ROLE_OBS 3  /* saida de comando: vai para a API, nao aparece na tela */
#define ROLE_INFO 4 /* aviso so da tela: nao vai para a API nem para a sessao */
#define STEPS_MAX 8
#define WRAP_MAX 400

#define ANX_MAX 8
#define ANX_TOTAL 32000
#define ANX_ARQ 12000
#define ANX_NAPASTA 4000

#define SES_MAX 400
#define FE_MAX 400

struct msg {
  int role;
  char text[MSG_LEN];
};

static struct msg g_msgs[MSG_MAX];
static int g_n;
static ai_cfg_t g_cfg;
static int g_waiting, g_busy, g_ready;
static char g_stream[MSG_LEN];
static int g_stream_len;
static gui_edit_t g_edit;
static char g_status[120];
static ai_tool_t g_tools[4];
static int g_mx, g_my, g_down;
static int g_scroll;   /* pixels acima do fim da conversa */
static int g_page;     /* altura visivel da conversa (do ultimo desenho) */

/* sessao */
static char g_pasta0[160];
static char g_sesdir[160];
static char g_sesname[40];
static char g_sespath[220];
static int g_dirty;

/* anexos */
struct anexo {
  char path[160];
  int dir;
};
static struct anexo g_anx[ANX_MAX];
static int g_nanx;
static char g_brdir[160];

/* imagem do clipboard (Ctrl+V): PNG vindo do k_clip_img, RGBA so para a previa.
 * O ponteiro comeca com k_ (como o k_wla do RECVID): o compilador passa os
 * argumentos em registrador, que e a convencao dos exports do kernel. */
static int (*k_clipimg)(int fmt, void* out, int max);
static int g_clip_ok;
static unsigned char* g_img;
static int g_img_len;
static unsigned char* g_img_rgba;
static int g_img_w, g_img_h;

/* pergunta da IA (bloco ```ask): vira um cartao com opcoes clicaveis */
#define ASK_MAX 6
#define ASK_LEN 400
#define ASK_OPT 160
static char g_ask_q[ASK_LEN];          /* CP850, para a tela */
static char g_ask_q_utf8[ASK_LEN];     /* UTF-8, para a sessao */
static char g_ask_opt[ASK_MAX][ASK_OPT];
static char g_ask_utf8[ASK_MAX][ASK_OPT];
static int g_ask_n;
static int g_ask_on;
static int g_ask_pick;
static char ask_ids[ASK_MAX];

/* botoes/acoes pedidas no desenho (tratadas no laco principal) */
static int g_want_new, g_want_ses, g_want_anexar, g_want_ajuda, g_want_send;

static char id_new, id_ses, id_edit, id_send;

static int g_ls[WRAP_MAX];
static int g_ll[WRAP_MAX];

static void desenha(void);
static void send_now(void);
static void tela_sessoes(void);
static void tela_anexar(void);
static void tela_ajuda(void);
static void nova_conversa(void);
static void tira_anexos(void);
static void grava_e_avisa(void);
static void solta_imagem(void);

/* ==================== utilidades ==================== */
static void set_status(const char* s) {
  int i = 0;
  while (s[i] && i < (int)sizeof(g_status) - 1) {
    g_status[i] = s[i];
    i++;
  }
  g_status[i] = 0;
}

static void add_msg_n(int role, const char* text, int n) {
  int i;
  if (g_n >= MSG_MAX) {
    for (i = 1; i < MSG_MAX; i++) g_msgs[i - 1] = g_msgs[i];
    g_n = MSG_MAX - 1;
  }
  if (n < 0) n = 0;
  if (n > MSG_LEN - 1) n = MSG_LEN - 1;
  g_msgs[g_n].role = role;
  memcpy(g_msgs[g_n].text, text, (size_t)n);
  g_msgs[g_n].text[n] = 0;
  g_n++;
  if (role != ROLE_INFO) g_dirty = 1;
}

static void add_msg(int role, const char* text) {
  add_msg_n(role, text, (int)strlen(text));
}

/* CP850 -> UTF-8 so com o que e valido; o que nao for vira '?'. O texto da
 * API e a UTF-8; o da tela, das pastas e dos anexos e CP850. */
static int utf8_seguro(char* dst, int cap, const char* src, int n) {
  int i, o = 0;
  for (i = 0; i < n; i++) {
    unsigned c = (unsigned char)src[i];
    unsigned u = 0;
    unsigned k;
    if (c < 0x80) {
      if (o + 1 >= cap) break;
      dst[o++] = (char)c;
      continue;
    }
    for (k = 0; k < 96; k++)
      if ((unsigned)latin1_cp850[k] == c) {
        u = 0xA0 + k;
        break;
      }
    if (!u) {
      if (o + 1 >= cap) break;
      dst[o++] = '?';
      continue;
    }
    if (o + 2 >= cap) break;
    dst[o++] = (char)(0xC0 | (u >> 6));
    dst[o++] = (char)(0x80 | (u & 0x3F));
  }
  dst[o] = 0;
  return o;
}

static void add_msg_cp850(int role, const char* text) {
  static char u[MSG_LEN];
  utf8_seguro(u, (int)sizeof(u), text, (int)strlen(text));
  add_msg(role, u);
}

static int maiuscula(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }

static int igual_sem_caixa(const char* a, const char* b) {
  while (*a && *b) {
    if (maiuscula((unsigned char)*a) != maiuscula((unsigned char)*b)) return 0;
    a++;
    b++;
  }
  return *a == *b;
}

static int cmp_sem_caixa(const char* a, const char* b) {
  while (*a && *b) {
    int x = maiuscula((unsigned char)*a), y = maiuscula((unsigned char)*b);
    if (x != y) return x - y;
    a++;
    b++;
  }
  return maiuscula((unsigned char)*a) - maiuscula((unsigned char)*b);
}

static void junta(char* out, int cap, const char* dir, const char* nome) {
  int n = (int)strlen(dir);
  if (n > 0 && dir[n - 1] == '\\')
    snprintf(out, (size_t)cap, "%s%s", dir, nome);
  else
    snprintf(out, (size_t)cap, "%s\\%s", dir, nome);
}

static void cria_pastas(const char* p) {
  char t[160];
  int i;
  for (i = 0; p[i] && i < (int)sizeof(t) - 1; i++) {
    if (p[i] == '\\' && i > 2) {
      t[i] = 0;
      k_mkdir(t);
    }
    t[i] = p[i];
  }
  t[i] = 0;
  k_mkdir(t);
}

static void pasta_atual(char* out, int cap) {
  char p[160];
  int n;
  p[0] = 0;
  k_pwd(p, (int)sizeof(p));
  if (p[0] && p[1] == ':') {
    snprintf(out, (size_t)cap, "%s", p);
  } else {
    int d = k_drive();
    snprintf(out, (size_t)cap, "%c:%s%s", d ? d : 'C',
             p[0] == '\\' ? "" : "\\", p);
  }
  n = (int)strlen(out);
  while (n > 3 && out[n - 1] == '\\') out[--n] = 0;
}

/* sessoes=CAMINHO no AGENT.CFG troca a pasta das sessoes. */
static void le_cfg_sessoes(void) {
  static char buf[2048];
  int n, i = 0;
  if (!g_cfg.path[0]) return;
  n = k_fload(g_cfg.path, buf, (int)sizeof(buf) - 1);
  if (n <= 0) return;
  if (n > (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 1;
  buf[n] = 0;
  while (buf[i]) {
    char* l = buf + i;
    int e = i;
    while (buf[e] && buf[e] != '\n') e++;
    if (buf[e]) buf[e++] = 0;
    i = e;
    while (*l == ' ') l++;
    if (!strncmp(l, "sessoes", 7)) {
      char* v = l + 7;
      int m;
      while (*v == ' ') v++;
      if (*v != '=') continue;
      v++;
      while (*v == ' ') v++;
      m = (int)strlen(v);
      while (m > 0 && (v[m - 1] == ' ' || v[m - 1] == '\r')) v[--m] = 0;
      while (m > 3 && v[m - 1] == '\\') v[--m] = 0;
      if (m > 0) snprintf(g_sesdir, sizeof(g_sesdir), "%s", v);
    }
  }
}

/* "23-11-26-191530" -> "23/11/26 19:15:30" (sufixo "-2" vira " #2"). */
static void nome_bonito(const char* nm, char* out, int cap) {
  char t[48];
  int i, o = 0;
  if ((int)strlen(nm) < 15 || nm[2] != '-' || nm[5] != '-' || nm[8] != '-') {
    snprintf(out, (size_t)cap, "%s", nm);
    return;
  }
  t[o++] = nm[0];
  t[o++] = nm[1];
  t[o++] = '/';
  t[o++] = nm[3];
  t[o++] = nm[4];
  t[o++] = '/';
  t[o++] = nm[6];
  t[o++] = nm[7];
  t[o++] = ' ';
  t[o++] = nm[9];
  t[o++] = nm[10];
  t[o++] = ':';
  t[o++] = nm[11];
  t[o++] = nm[12];
  t[o++] = ':';
  t[o++] = nm[13];
  t[o++] = nm[14];
  if (nm[15] == '-') {
    t[o++] = ' ';
    t[o++] = '#';
    for (i = 16; nm[i] && o < 44; i++) t[o++] = nm[i];
  }
  t[o] = 0;
  snprintf(out, (size_t)cap, "%s", t);
}

/* Chave de ordenacao: aammddhhmmss + sufixo de 2 digitos. */
static void chave_de(const char* nm, char* k) {
  int i, s = 1;
  k[0] = 0;
  if ((int)strlen(nm) < 15 || nm[2] != '-' || nm[5] != '-' || nm[8] != '-') return;
  k[0] = nm[6];
  k[1] = nm[7];
  k[2] = nm[3];
  k[3] = nm[4];
  k[4] = nm[0];
  k[5] = nm[1];
  for (i = 0; i < 6; i++) k[6 + i] = nm[9 + i];
  if (nm[15] == '-') {
    s = 0;
    for (i = 16; nm[i] >= '0' && nm[i] <= '9'; i++) s = s * 10 + (nm[i] - '0');
  }
  k[12] = (char)('0' + (s / 10) % 10);
  k[13] = (char)('0' + s % 10);
  k[14] = 0;
}

/* ==================== sessoes ==================== */
static void sessao_nova(void) {
  char base[24], nome[48];
  int d = k_date(), t = k_time(), n;
  if (d < 0) d = 0;
  if (t < 0) t = 0;
  snprintf(base, sizeof(base), "%02d-%02d-%02d-%06d", d % 100, d / 100 % 100,
           d / 10000 % 100, t);
  for (n = 1; n < 100; n++) {
    if (n == 1)
      snprintf(g_sesname, sizeof(g_sesname), "%s", base);
    else
      snprintf(g_sesname, sizeof(g_sesname), "%s-%d", base, n);
    snprintf(nome, sizeof(nome), "%s.SES", g_sesname);
    junta(g_sespath, (int)sizeof(g_sespath), g_sesdir, nome);
    if (k_fsize(g_sespath) < 0) break;
  }
  g_dirty = 0;
}

/* Arquivo da sessao (texto UTF-8):
 *   PANEL SESSAO 1
 *   data=23/11/26 19:15:30
 *   modelo=deepseek-chat
 *   arquivo=D:\X\Y.C          (um por anexo)
 *   pasta=D:\X\SRC
 *   #M <papel> <bytes>
 *   <texto>
 */
static int sessao_grava(void) {
  char* buf;
  char bon[48];
  int cap, n = 0, i, rc, tem = 0;
  if (!g_dirty) return 0;
  for (i = 0; i < g_n; i++)
    if (g_msgs[i].role == ROLE_ME) tem = 1;
  if (!tem) return 0;
  cap = 512 + g_nanx * 200;
  for (i = 0; i < g_n; i++)
    if (g_msgs[i].role != ROLE_INFO) cap += (int)strlen(g_msgs[i].text) + 32;
  buf = (char*)malloc((size_t)cap);
  if (!buf) return -1;
  nome_bonito(g_sesname, bon, (int)sizeof(bon));
  n += snprintf(buf + n, (size_t)(cap - n), "PANEL SESSAO 1\ndata=%s\nmodelo=%s\n",
                bon, g_cfg.model);
  for (i = 0; i < g_nanx; i++)
    n += snprintf(buf + n, (size_t)(cap - n), "%s=%s\n",
                  g_anx[i].dir ? "pasta" : "arquivo", g_anx[i].path);
  for (i = 0; i < g_n; i++) {
    int len;
    if (g_msgs[i].role == ROLE_INFO) continue;
    len = (int)strlen(g_msgs[i].text);
    n += snprintf(buf + n, (size_t)(cap - n), "#M %d %d\n", g_msgs[i].role, len);
    memcpy(buf + n, g_msgs[i].text, (size_t)len);
    n += len;
    buf[n++] = '\n';
  }
  cria_pastas(g_sesdir);
  rc = k_fsave(g_sespath, buf, n);
  free(buf);
  if (rc != 0) return -1;
  g_dirty = 0;
  return 0;
}

/* Proximo item da sessao: 'M' mensagem, 'A' arquivo, 'P' pasta; 0 no fim. */
static int sess_item(const char** pp, const char* end, int* role, const char** v, int* n) {
  const char* p = *pp;
  while (p < end) {
    const char* nl = p;
    int ll;
    while (nl < end && *nl != '\n') nl++;
    ll = (int)(nl - p);
    if (ll > 3 && p[0] == '#' && p[1] == 'M' && p[2] == ' ') {
      const char* q = p + 3;
      int r = 0, len = 0;
      while (q < nl && *q >= '0' && *q <= '9') r = r * 10 + (*q++ - '0');
      while (q < nl && *q == ' ') q++;
      while (q < nl && *q >= '0' && *q <= '9') len = len * 10 + (*q++ - '0');
      q = nl < end ? nl + 1 : end;
      if (len > (int)(end - q)) len = (int)(end - q);
      *role = r;
      *v = q;
      *n = len;
      q += len;
      if (q < end && *q == '\n') q++;
      *pp = q;
      return 'M';
    }
    if ((ll > 8 && !memcmp(p, "arquivo=", 8)) || (ll > 6 && !memcmp(p, "pasta=", 6))) {
      int tipo = p[0] == 'a' ? 'A' : 'P';
      int k = tipo == 'A' ? 8 : 6;
      *v = p + k;
      *n = ll - k;
      if (*n > 0 && p[ll - 1] == '\r') (*n)--;
      *pp = nl < end ? nl + 1 : end;
      return tipo;
    }
    p = nl < end ? nl + 1 : end;
  }
  *pp = end;
  return 0;
}

static int anexo_poe(const char* v, int len, int dir) {
  int i;
  if (len <= 0) return -1;
  if (len > (int)sizeof(g_anx[0].path) - 1) len = (int)sizeof(g_anx[0].path) - 1;
  for (i = 0; i < g_nanx; i++)
    if ((int)strlen(g_anx[i].path) == len && !memcmp(g_anx[i].path, v, (size_t)len))
      return 1;
  if (g_nanx >= ANX_MAX) return -1;
  memcpy(g_anx[g_nanx].path, v, (size_t)len);
  g_anx[g_nanx].path[len] = 0;
  g_anx[g_nanx].dir = dir;
  g_nanx++;
  return 0;
}

static int sessao_carrega(const char* path) {
  char* buf;
  const char* p;
  const char* end;
  const char* v;
  int sz, n, tipo, role, len;
  sz = k_fsize(path);
  if (sz <= 0) return -1;
  buf = (char*)malloc((size_t)sz + 1);
  if (!buf) return -1;
  n = k_fload(path, buf, sz + 1);
  if (n <= 0) {
    free(buf);
    return -1;
  }
  if (n > sz) n = sz;
  buf[n] = 0;
  if (strncmp(buf, "PANEL SESSAO", 12) && strncmp(buf, "AGENT2 SESSAO", 13)) {
    free(buf);
    return -2;
  }
  g_n = 0;
  g_nanx = 0;
  p = buf;
  end = buf + n;
  while ((tipo = sess_item(&p, end, &role, &v, &len)) != 0) {
    if (tipo == 'M') {
      if (role >= ROLE_AI && role <= ROLE_OBS) add_msg_n(role, v, len);
    } else {
      anexo_poe(v, len, tipo == 'P');
    }
  }
  free(buf);
  g_dirty = 0;
  return 0;
}

/* ==================== anexos no system prompt ==================== */
struct bufx {
  char* p;
  int n;
  int cap;
};

static void bx_add(struct bufx* b, const char* s, int n) {
  if (n < 0) n = (int)strlen(s);
  if (n > b->cap - 1 - b->n) n = b->cap - 1 - b->n;
  if (n <= 0) return;
  memcpy(b->p + b->n, s, (size_t)n);
  b->n += n;
  b->p[b->n] = 0;
}

static int ext_binaria(const char* nome) {
  static const char* const ex[] = {
    "EXE", "OBJ", "DLL", "BIN", "IMG", "ISO", "ZIP", "PNG", "JPG", "BMP",
    "GIF", "ICN", "FNT", "SYS", "COM", "LIB", "DAT", "MP3", "WAV", "PDF",
    "SES", 0
  };
  const char* p = strrchr(nome, '.');
  int i;
  if (!p) return 0;
  p++;
  for (i = 0; ex[i]; i++)
    if (igual_sem_caixa(p, ex[i])) return 1;
  return 0;
}

/* 0 pos, 1 binario, 2 sem espaco, -1 nao leu. */
static int bx_arquivo(struct bufx* b, const char* path, int max) {
  int sz = k_fsize(path), n, i, ruins = 0;
  char* t;
  if (sz < 0) return -1;
  if (max > b->cap - 1 - b->n) max = b->cap - 1 - b->n;
  if (max <= 0) return 2;
  n = sz < max ? sz : max;
  if (n == 0) return 0;
  t = (char*)malloc((size_t)n + 1);
  if (!t) return -1;
  n = k_fread(path, 0, t, n);
  if (n < 0) {
    free(t);
    return -1;
  }
  for (i = 0; i < n; i++) {
    unsigned c = (unsigned char)t[i];
    if (c == 0) {
      ruins = n;
      break;
    }
    if (c < 32 && c != '\n' && c != '\r' && c != '\t' && c != 12 && c != 26) ruins++;
  }
  if (ruins * 20 > n) {
    free(t);
    return 1;
  }
  for (i = 0; i < n; i++)
    if (t[i] != '\r') bx_add(b, t + i, 1);
  free(t);
  if (sz > n) bx_add(b, "\n[... resto do arquivo cortado ...]", -1);
  bx_add(b, "\n", 1);
  return 0;
}

static void bx_pasta(struct bufx* b, const char* dir) {
  struct k_dirent* de;
  char ln[240];
  char path[240];
  int m, i, rc;
  snprintf(ln, sizeof(ln), "\n--- pasta anexada %s ---\n", dir);
  bx_add(b, ln, -1);
  de = (struct k_dirent*)malloc(sizeof(struct k_dirent) * 200);
  if (!de) {
    bx_add(b, "(sem memoria para listar)\n", -1);
    return;
  }
  m = k_dir(dir, de, 200);
  if (m < 0) {
    bx_add(b, "(nao consegui listar a pasta)\n", -1);
    free(de);
    return;
  }
  for (i = 0; i < m; i++) {
    if (de[i].dir)
      snprintf(ln, sizeof(ln), "  %s\\\n", de[i].name);
    else
      snprintf(ln, sizeof(ln), "  %s  %u bytes\n", de[i].name, de[i].size);
    bx_add(b, ln, -1);
  }
  for (i = 0; i < m; i++) {
    if (de[i].dir || ext_binaria(de[i].name)) continue;
    if (b->cap - 1 - b->n < 600) {
      bx_add(b, "[... sem espaco para o conteudo dos outros arquivos ...]\n", -1);
      break;
    }
    junta(path, (int)sizeof(path), dir, de[i].name);
    snprintf(ln, sizeof(ln), "\n--- %s (%u bytes) ---\n", path, de[i].size);
    bx_add(b, ln, -1);
    rc = bx_arquivo(b, path, ANX_NAPASTA);
    if (rc == 1) bx_add(b, "(binario, omitido)\n", -1);
    else if (rc < 0) bx_add(b, "(nao consegui ler)\n", -1);
  }
  free(de);
}

/* ==================== contexto do SODOS ==================== */
static const char* SYS_BASE =
    "You are PANEL, the assistant that runs natively inside SODOS (a small "
    "DOS-like OS: 64-bit kernel, FAT16 on C:/D:/U:, the WIN desktop, its own "
    "C compiler CC.EXE). You are the docked AI panel on the right side of the "
    "desktop. You act on the system and never say you cannot. Answer in "
    "Brazilian Portuguese, short.\n"
    "To act, end the reply with exactly ONE fenced block and stop:\n"
    "```cmd\n<one DOS command line>\n```\n"
    "```write D:\\PATH\\FILE.EXT\n<file content>\n```\n"
    "```open D:\\PATH\\PROGRAM.EXE\n```\n"
    "When you need the user to choose, end with exactly ONE block and stop:\n"
    "```ask\n<the question, short>\n- <option 1>\n- <option 2>\n```\n"
    "ask is not an action: the panel shows the question and the options as "
    "buttons, and the chosen one comes back as the next user message. Use it "
    "only when you really need the user to decide.\n"
    "After an action block you get its result and may act again; when done, or "
    "if you need the user, reply with NO block. Use DOS commands (dir, type, "
    "copy, del, mkdir), 8.3 names; compile with: cc -I D:\\ -L D:\\ -o "
    "PROG.EXE PROG.C. Never run edit, mc, win or other interactive programs.\n";

static char g_sys[4096];

static void sys_add(char* d, int cap, int* n, const char* s) {
  while (*s && *n < cap - 1) d[(*n)++] = *s++;
  d[*n] = 0;
}

static void build_sys(void) {
  char pwd[128];
  char lst[1024];
  char tmp[256];
  unsigned tot = 0, fre = 0;
  int n = 0, dr, i, cnt;
  struct k_hwstat hw;

  g_sys[0] = 0;
  sys_add(g_sys, (int)sizeof(g_sys), &n, SYS_BASE);
  sys_add(g_sys, (int)sizeof(g_sys), &n,
          "\n=== CONTEXTO DO SODOS (agora) ===\n");

  pwd[0] = 0;
  k_pwd(pwd, (int)sizeof(pwd));
  dr = k_drive();
  sys_add(g_sys, (int)sizeof(g_sys), &n, "Pasta atual: ");
  sys_add(g_sys, (int)sizeof(g_sys), &n, pwd[0] ? pwd : "?");
  sys_add(g_sys, (int)sizeof(g_sys), &n, "\n");
  snprintf(tmp, sizeof(tmp), "Unidade atual: %c:  (EXE em %c:)\n",
           dr ? dr : '?', k_exe_drive() ? k_exe_drive() : '?');
  sys_add(g_sys, (int)sizeof(g_sys), &n, tmp);
  sys_add(g_sys, (int)sizeof(g_sys), &n,
          "Comandos sem caminho usam a pasta atual; use caminho completo "
          "quando precisar de outra pasta.\n");

  lst[0] = 0;
  cnt = k_dirlist(pwd[0] ? pwd : ".", lst, (int)sizeof(lst));
  if (cnt > 0) {
    sys_add(g_sys, (int)sizeof(g_sys), &n, "Conteudo da pasta atual:\n");
    sys_add(g_sys, (int)sizeof(g_sys), &n, lst);
    sys_add(g_sys, (int)sizeof(g_sys), &n, "\n");
  }

  memset(&hw, 0, sizeof(hw));
  if (k_hwstat(&hw) == 0) {
    snprintf(tmp, sizeof(tmp),
             "CPUs: %d  carga: %d%%  temp CPU: %d C  uptime: %u s\n",
             hw.ncpu, hw.load_pct, hw.cpu_c, hw.uptime_s);
    sys_add(g_sys, (int)sizeof(g_sys), &n, tmp);
    snprintf(tmp, sizeof(tmp), "Memoria: %u MB total, %u MB livre\n",
             hw.mem_total_mb, hw.mem_free_mb);
    sys_add(g_sys, (int)sizeof(g_sys), &n, tmp);
  }

  for (i = 0; i < 26; i++) {
    if (!(k_drive_mask() & (1u << i))) continue;
    if (k_dfree('A' + i, &tot, &fre) == 0) {
      snprintf(tmp, sizeof(tmp), "Disco %c: %u KB livres de %u KB\n",
               'A' + i, fre, tot);
      sys_add(g_sys, (int)sizeof(g_sys), &n, tmp);
    }
  }

  sys_add(g_sys, (int)sizeof(g_sys), &n,
          k_net_ready() ? "Rede: pronta\n" : "Rede: NAO pronta (rode net)\n");
  sys_add(g_sys, (int)sizeof(g_sys), &n, "=== fim do contexto ===\n");
}

/* System prompt da chamada (UTF-8, malloc). */
static char* monta_sistema(void) {
  struct bufx b;
  char ln[240];
  char* u;
  int i, rc, ucap;
  build_sys();
  b.cap = (int)strlen(g_sys) + 1024 + (g_nanx ? ANX_TOTAL : 0);
  b.p = (char*)malloc((size_t)b.cap);
  if (!b.p) return 0;
  b.n = 0;
  b.p[0] = 0;
  bx_add(&b, g_sys, -1);
  if (g_nanx > 0) {
    bx_add(&b, "\n=== ANEXOS: arquivos e pastas que o usuario anexou a esta "
               "conversa (conteudo lido agora) ===\n", -1);
    for (i = 0; i < g_nanx; i++) {
      if (g_anx[i].dir) {
        bx_pasta(&b, g_anx[i].path);
        continue;
      }
      snprintf(ln, sizeof(ln), "\n--- arquivo anexado %s ---\n", g_anx[i].path);
      bx_add(&b, ln, -1);
      rc = bx_arquivo(&b, g_anx[i].path, ANX_ARQ);
      if (rc == 1) bx_add(&b, "(binario, omitido)\n", -1);
      else if (rc == 2) bx_add(&b, "(sem espaco)\n", -1);
      else if (rc < 0) bx_add(&b, "(nao consegui ler)\n", -1);
    }
    bx_add(&b, "\n=== fim dos anexos ===\n", -1);
  }
  ucap = b.n * 2 + 1;
  u = (char*)malloc((size_t)ucap);
  if (u) utf8_seguro(u, ucap, b.p, b.n);
  free(b.p);
  return u;
}

static void anexos_resumo(char* out, int cap) {
  int i, n;
  n = snprintf(out, (size_t)cap, "anexos: ");
  for (i = 0; i < g_nanx && n < cap - 1; i++) {
    const char* p = g_anx[i].path;
    const char* b = strrchr(p, '\\');
    int l = (int)strlen(p);
    int barra = g_anx[i].dir && l > 0 && p[l - 1] != '\\';
    if (b && b[1]) b++;
    else b = p;
    n += snprintf(out + n, (size_t)(cap - n), "%s%s%s", i ? ", " : "", b,
                  barra ? "\\" : "");
  }
  if (n > cap - 2) n = cap - 2;
  out[n++] = ' ';
  out[n] = 0;
}

static int anexa(const char* path, int dir) {
  char m[300];
  int rc = anexo_poe(path, (int)strlen(path), dir);
  if (rc < 0) {
    set_status("limite de anexos (8): F5 tira os anexos");
    return 0;
  }
  if (rc > 0) {
    set_status("ja estava anexado");
    return 0;
  }
  snprintf(m, sizeof(m), "anexou %s %s", dir ? "a pasta" : "o arquivo", path);
  add_msg_cp850(ROLE_SYS, m);
  set_status("anexado: vai junto com as proximas perguntas");
  return 1;
}

/* ==================== ferramentas ==================== */
struct tool {
  int kind; /* 0 nenhuma, 'c' comando, 'w' gravar, 'o' abrir programa */
  char arg[128];
  char body[2400];
};

static int dsml_param(const char* a, const char* b, const char* name, char* out, int cap) {
  int nl = (int)strlen(name);
  const char* p = a;
  while (p < b) {
    const char* q = strstr(p, "name=\"");
    const char* v, * e;
    int n;
    if (!q || q >= b) return 0;
    q += 6;
    if (q + nl <= b && !memcmp(q, name, (size_t)nl) && q[nl] == '"') {
      v = q + nl + 1;
      while (v < b && *v != '>') v++;
      if (v >= b) return 0;
      v++;
      e = v;
      while (e < b && !(*e == '<' && e + 1 < b && e[1] == '/')) e++;
      n = (int)(e - v);
      if (n > cap - 1) n = cap - 1;
      ai_utf8_to_cp850(out, cap, v, n);
      return 1;
    }
    p = q + 1;
  }
  return 0;
}

/* Procura uma acao na resposta (DSML ou ```bloco). */
static int parse_tool(const char* s, const char** next, struct tool* t) {
  t->kind = 0;
  t->arg[0] = 0;
  t->body[0] = 0;
  {
    const char* inv = strstr(s, "DSML");
    if (inv) {
      const char* nm = strstr(inv, "invoke name=\"");
      const char* ce = strstr(inv, "calls>");
      const char* end = ce ? ce + 6 : s + strlen(s);
      if (nm) {
        nm += 13;
        if (!strncmp(nm, "write", 5) || !strncmp(nm, "create", 6) || !strncmp(nm, "save", 4)) {
          if (dsml_param(inv, end, "path", t->arg, sizeof(t->arg)) ||
              dsml_param(inv, end, "file", t->arg, sizeof(t->arg)) ||
              dsml_param(inv, end, "filename", t->arg, sizeof(t->arg))) {
            if (!dsml_param(inv, end, "content", t->body, sizeof(t->body)))
              if (!dsml_param(inv, end, "text", t->body, sizeof(t->body)))
                dsml_param(inv, end, "body", t->body, sizeof(t->body));
            t->kind = 'w';
            if (next) *next = end;
            return 1;
          }
        } else if (!strncmp(nm, "open", 4) || !strncmp(nm, "launch", 6) ||
                   !strncmp(nm, "run", 3)) {
          if (dsml_param(inv, end, "path", t->arg, sizeof(t->arg)) ||
              dsml_param(inv, end, "file", t->arg, sizeof(t->arg)) ||
              dsml_param(inv, end, "program", t->arg, sizeof(t->arg))) {
            t->kind = 'o';
            if (next) *next = end;
            return 1;
          }
        } else if (!strncmp(nm, "cmd", 3) || !strncmp(nm, "shell", 5) ||
                   !strncmp(nm, "exec", 4)) {
          if (dsml_param(inv, end, "command", t->arg, sizeof(t->arg)) ||
              dsml_param(inv, end, "cmd", t->arg, sizeof(t->arg)) ||
              dsml_param(inv, end, "line", t->arg, sizeof(t->arg))) {
            t->kind = 'c';
            if (next) *next = end;
            return 1;
          }
        }
      }
    }
  }
  {
    const char* p = strstr(s, "```");
    while (p) {
      const char* tag = p + 3;
      const char* nl = strchr(tag, '\n');
      if (!nl) break;
      if (!strncmp(tag, "cmd", 3)) {
        const char* a = nl + 1;
        const char* e = strchr(a, '\n');
        int n = e ? (int)(e - a) : (int)strlen(a);
        if (n > (int)sizeof(t->arg) - 1) n = (int)sizeof(t->arg) - 1;
        ai_utf8_to_cp850(t->arg, (int)sizeof(t->arg), a, n);
        t->kind = 'c';
        if (next) {
          const char* q = strstr(p + 3, "```");
          *next = q ? q + 3 : p + strlen(p);
        }
        return 1;
      }
      if (!strncmp(tag, "open ", 5)) {
        const char* a = tag + 5;
        const char* e = (nl > a) ? nl : a;
        int n = (int)(e - a);
        if (n > (int)sizeof(t->arg) - 1) n = (int)sizeof(t->arg) - 1;
        ai_utf8_to_cp850(t->arg, (int)sizeof(t->arg), a, n);
        t->kind = 'o';
        if (next) {
          const char* q = strstr(p + 3, "```");
          *next = q ? q + 3 : p + strlen(p);
        }
        return 1;
      }
      if (!strncmp(tag, "write ", 6)) {
        const char* a = tag + 6;
        const char* e = (nl > a) ? nl : a;
        int n = (int)(e - a);
        const char* b = nl + 1;
        const char* c = strstr(b, "```");
        int bn = c ? (int)(c - b) : (int)strlen(b);
        if (n > (int)sizeof(t->arg) - 1) n = (int)sizeof(t->arg) - 1;
        if (bn > (int)sizeof(t->body) - 1) bn = (int)sizeof(t->body) - 1;
        ai_utf8_to_cp850(t->arg, (int)sizeof(t->arg), a, n);
        ai_utf8_to_cp850(t->body, (int)sizeof(t->body), b, bn);
        t->kind = 'w';
        if (next) {
          const char* q = strstr(p + 3, "```");
          *next = q ? q + 3 : p + strlen(p);
        }
        return 1;
      }
      p = nl + 1;
      {
        const char* q = strstr(p, "```");
        if (!q) break;
        p = q + 3;
      }
    }
  }
  return 0;
}

static void run_tool(struct tool* t, char* obs, int cap, char* label, int lcap) {
  if (t->kind == 'w') {
    int rc = k_fsave(t->arg, t->body, (int)strlen(t->body));
    snprintf(obs, (size_t)cap, "write %s: %d bytes, result %d (%s)", t->arg,
             (int)strlen(t->body), rc, rc == 0 ? "ok" : "falhou");
    snprintf(label, (size_t)lcap, "gravou %s (%d bytes)", t->arg,
             (int)strlen(t->body));
    return;
  }
  if (t->kind == 'o') {
    int rc = k_win_launch(t->arg);
    snprintf(obs, (size_t)cap, "open %s: %d (%s)", t->arg, rc,
             rc == 0 ? "pedido aceito" : "falhou");
    snprintf(label, (size_t)lcap, "abriu %s", t->arg);
    return;
  }
  if (t->kind == 'c') {
    char* out = (char*)malloc(16384);
    int len = 0, rc;
    if (!out) {
      snprintf(obs, (size_t)cap, "sem memoria");
      return;
    }
    rc = k_shell_capture(t->arg, out, 16384, &len);
    if (len < 0) len = -len;
    snprintf(obs, (size_t)cap, "exit %d, saida:\n%s", rc, out);
    snprintf(label, (size_t)lcap, "rodou %s (exit %d)", t->arg, rc);
    free(out);
    return;
  }
  snprintf(obs, (size_t)cap, "nenhuma acao");
}

static void strip_tool_markup(const char* s, char* out, int cap) {
  int i = 0, o = 0, hide = 0;
  while (s[i] && o < cap - 1) {
    if (hide) {
      if (s[i] == '>' && i >= 5 && !memcmp(s + i - 5, "calls", 5)) hide = 0;
      i++;
      continue;
    }
    if (s[i] == '<' && (s[i + 1] == '|' || s[i + 1] == '?')) {
      hide = 1;
      i += 2;
      continue;
    }
    if (s[i] == '`' && s[i + 1] == '`' && s[i + 2] == '`') {
      const char* close = strstr(s + i + 3, "```");
      if (!close) break;
      i = (int)(close - s) + 3;
      if (s[i] == '\n') i++;
      continue;
    }
    out[o++] = s[i++];
  }
  out[o] = 0;
}

/* ==================== pergunta da IA (```ask) ==================== */
static void copia_n(char* d, int cap, const char* s, int n) {
  if (n < 0) n = 0;
  if (n > cap - 1) n = cap - 1;
  memcpy(d, s, (size_t)n);
  d[n] = 0;
}

/* Procura ```ask (ou ```pergunta) na resposta do modelo e guarda a pergunta e
 * as opcoes (linhas "- ..."). Devolve 1 se achou e tem ao menos uma opcao. */
static int parse_ask(const char* s) {
  const char* p;
  const char* body;
  const char* end;
  const char* nl;
  int qi = 0;

  p = strstr(s, "```ask");
  if (!p) p = strstr(s, "```pergunta");
  if (!p) return 0;
  body = strchr(p, '\n');
  if (!body) return 0;
  body++;
  end = strstr(body, "```");
  if (!end) end = body + strlen(body);

  g_ask_n = 0;
  g_ask_on = 0;
  g_ask_pick = -1;
  g_ask_q[0] = 0;
  g_ask_q_utf8[0] = 0;

  while (body < end) {
    const char* t;
    int len;
    nl = strchr(body, '\n');
    if (!nl || nl > end) nl = end;
    len = (int)(nl - body);
    if (len > 0 && body[len - 1] == '\r') len--;
    t = body;
    while (len > 0 && (*t == ' ' || *t == '\t')) {
      t++;
      len--;
    }
    while (len > 0 && (t[len - 1] == ' ' || t[len - 1] == '\t')) len--;
    if (len > 0) {
      if (*t == '-' || *t == '*') {
        int ol;
        t++;
        ol = len - 1;
        while (ol > 0 && (*t == ' ' || *t == '\t')) {
          t++;
          ol--;
        }
        if (ol > 0 && g_ask_n < ASK_MAX) {
          copia_n(g_ask_utf8[g_ask_n], ASK_OPT, t, ol);
          ai_utf8_to_cp850(g_ask_opt[g_ask_n], ASK_OPT, t, ol);
          g_ask_n++;
        }
      } else if (qi == 0) {
        copia_n(g_ask_q_utf8, ASK_LEN, t, len);
        ai_utf8_to_cp850(g_ask_q, ASK_LEN, t, len);
        qi = 1;
      }
    }
    body = nl < end ? nl + 1 : end;
  }
  if (g_ask_n <= 0) return 0;
  if (qi == 0) snprintf(g_ask_q_utf8, sizeof(g_ask_q_utf8), "Escolha uma opcao:");
  if (g_ask_q[0] == 0) snprintf(g_ask_q, sizeof(g_ask_q), "Escolha uma opcao:");
  g_ask_on = 1;
  g_ask_pick = -1;
  return 1;
}

/* ==================== conversa ==================== */
static void on_token(void* ud, const char* s, int n) {
  (void)ud;
  if (n <= 0) return;
  if (g_stream_len + n < MSG_LEN - 1) {
    memcpy(g_stream + g_stream_len, s, (size_t)n);
    g_stream_len += n;
    g_stream[g_stream_len] = 0;
  }
  if (g_waiting) desenha();
}

static int call_api(void) {
  ai_msg_t* list;
  char* sys;
  int i, k = 0, rc;

  g_stream_len = 0;
  g_stream[0] = 0;
  sys = monta_sistema();
  if (!sys) {
    set_status("sem memoria");
    return -1;
  }
  list = (ai_msg_t*)malloc((size_t)(g_n + 1) * sizeof(ai_msg_t));
  if (!list) {
    free(sys);
    set_status("sem memoria");
    return -1;
  }
  list[k].role = "system";
  list[k].text = sys;
  k++;
  for (i = 0; i < g_n; i++) {
    if (g_msgs[i].role == ROLE_SYS || g_msgs[i].role == ROLE_INFO) continue;
    list[k].role = (g_msgs[i].role == ROLE_ME || g_msgs[i].role == ROLE_OBS)
                       ? "user"
                       : "assistant";
    list[k].text = g_msgs[i].text;
    k++;
  }
  if (g_img_len > 0)
    rc = ai_chat_tools_img(&g_cfg, list, k, g_img, g_img_len, on_token, 0, g_tools, 4);
  else
    rc = ai_chat_tools(&g_cfg, list, k, on_token, 0, g_tools, 4);
  free(list);
  free(sys);
  return rc;
}

static void grava_e_avisa(void) {
  char st[220];
  if (sessao_grava() != 0) {
    snprintf(st, sizeof(st), "nao consegui gravar a sessao em %s", g_sespath);
    set_status(st);
  }
}

static void send_now(void) {
  char q[MSG_LEN];
  char obs[2400];
  char label[160];
  char shown[MSG_LEN * 2];
  struct tool tl;
  const char* cur;
  int step;

  ai_cp850_to_utf8(q, (int)sizeof(q), g_edit.text, (int)strlen(g_edit.text));
  if (!q[0] && g_img_len > 0) snprintf(q, sizeof(q), "[imagem]");
  if (!q[0]) {
    set_status("escreva uma mensagem");
    return;
  }
  if (!g_cfg.key[0]) {
    set_status("falta key no AGENT.CFG");
    return;
  }
  add_msg(ROLE_ME, q);
  g_ask_on = 0;
  g_ask_n = 0;
  g_ask_pick = -1;
  if (g_img_len > 0) {
    char im[140];
    if (g_img_w > 0)
      snprintf(im, sizeof(im), "[imagem anexada: %dx%d, %d KB]", g_img_w, g_img_h,
               (g_img_len + 1023) / 1024);
    else
      snprintf(im, sizeof(im), "[imagem anexada: %d KB]", (g_img_len + 1023) / 1024);
    add_msg(ROLE_SYS, im);
  }
  gui_edit_set(&g_edit, "");
  g_busy = 1;
  g_scroll = 0;

  for (step = 0; step < STEPS_MAX; step++) {
    int rc;
    g_waiting = 1;
    set_status(step ? "executando e perguntando de novo..." : "esperando a API...");
    desenha();
    rc = call_api();
    if (rc < 0) {
      char st[220];
      if (g_stream_len > 0) {
        strip_tool_markup(g_stream, shown, (int)sizeof(shown));
        if (shown[0]) add_msg(ROLE_AI, shown);
      }
      snprintf(st, sizeof(st), "[%s]",
               ai_last_error()[0] ? ai_last_error() : "sem resposta");
      add_msg(ROLE_SYS, st);
      set_status(ai_last_error());
      g_waiting = 0;
      g_busy = 0;
      g_stream_len = 0;
      g_stream[0] = 0;
      solta_imagem();
      grava_e_avisa();
      return;
    }
    strip_tool_markup(g_stream, shown, (int)sizeof(shown));
    if (shown[0]) add_msg(ROLE_AI, shown);
    if (parse_ask(g_stream)) {
      if (!shown[0]) add_msg(ROLE_AI, g_ask_q_utf8);
      set_status("pergunta da IA: escolha uma opcao");
      break;
    }
    if (rc == 0) {
      cur = g_stream;
      if (!parse_tool(cur, &cur, &tl)) break;
      obs[0] = 0;
      label[0] = 0;
      run_tool(&tl, obs, (int)sizeof(obs), label, (int)sizeof(label));
      if (label[0]) add_msg_cp850(ROLE_SYS, label);
      add_msg_cp850(ROLE_OBS, obs);
    } else {
      int ti;
      for (ti = 0; ti < rc; ti++) {
        memset(&tl, 0, sizeof(tl));
        tl.kind = g_tools[ti].kind;
        snprintf(tl.arg, sizeof(tl.arg), "%s", g_tools[ti].arg);
        snprintf(tl.body, sizeof(tl.body), "%s", g_tools[ti].body);
        obs[0] = 0;
        label[0] = 0;
        run_tool(&tl, obs, (int)sizeof(obs), label, (int)sizeof(label));
        if (label[0]) add_msg_cp850(ROLE_SYS, label);
        add_msg_cp850(ROLE_OBS, obs);
      }
    }
  }
  if (step == STEPS_MAX) add_msg(ROLE_SYS, "[limite de acoes neste pedido]");
  g_busy = 0;
  g_waiting = 0;
  g_stream_len = 0;
  g_stream[0] = 0;
  g_scroll = 0;
  solta_imagem();
  if (g_ask_on) set_status("pergunta da IA: escolha uma opcao");
  else set_status("ok");
  grava_e_avisa();
}

/* O usuario escolheu uma opcao da pergunta da IA: ela vira a proxima
 * mensagem, como se tivesse sido digitada. */
static void responde_ask(int i) {
  if (i < 0 || i >= g_ask_n) return;
  g_ask_on = 0;
  g_ask_n = 0;
  g_ask_pick = -1;
  solta_imagem();
  gui_edit_set(&g_edit, g_ask_opt[i]);
  send_now();
}

static void nova_conversa(void) {
  grava_e_avisa();
  g_n = 0;
  g_nanx = 0;
  solta_imagem();
  gui_edit_set(&g_edit, "");
  g_scroll = 0;
  sessao_nova();
  add_msg(ROLE_INFO, "Conversa nova. Enter envia, F2 sessoes, F4 anexos, F1 ajuda.");
  set_status("conversa nova (a anterior ficou salva)");
}

static void tira_anexos(void) {
  if (g_nanx == 0) {
    set_status("nao ha anexos; F4 anexa");
    return;
  }
  g_nanx = 0;
  add_msg(ROLE_SYS, "anexos retirados");
  set_status("anexos retirados");
}

/* ---------- imagem do clipboard (Ctrl+V) ---------- */
static void solta_imagem(void) {
  if (g_img) free(g_img);
  if (g_img_rgba) free(g_img_rgba);
  g_img = 0;
  g_img_rgba = 0;
  g_img_len = 0;
  g_img_w = 0;
  g_img_h = 0;
}

/* Le a imagem PNG do clipboard (Ctrl+PrintScreen) e guarda para a proxima
 * pergunta. Devolve 1 se anexou. */
static int anexa_imagem_clip(void) {
  img_t im;
  unsigned char* png;
  int n;
  n = k_clipimg ? k_clipimg(0, 0, 0) : 0;
  if (n <= 0) return 0;
  if (n > 8 * 1024 * 1024) {
    set_status("imagem grande demais (limite 8 MB)");
    return 0;
  }
  png = (unsigned char*)malloc((size_t)n);
  if (!png) {
    set_status("sem memoria para a imagem");
    return 0;
  }
  if (k_clipimg(0, png, n) != n) {
    free(png);
    set_status("nao consegui ler a imagem do clipboard");
    return 0;
  }
  solta_imagem();
  g_img = png;
  g_img_len = n;
  memset(&im, 0, sizeof(im));
  if (img_decode(png, n, &im) == 0 && im.rgba) {
    g_img_rgba = im.rgba;
    g_img_w = im.w;
    g_img_h = im.h;
  }
  set_status("imagem anexada (Ctrl+V troca, F6 tira)");
  return 1;
}

/* Ctrl+V sem imagem: cola o texto do clipboard no campo. */
static void cola_texto_clip(void) {
  char* b;
  int n, i;
  b = (char*)malloc(4096);
  if (!b) return;
  n = k_clip_get(b, 4096);
  for (i = 0; i < n; i++) {
    int c = (unsigned char)b[i];
    if (c == '\r' || c == '\n') continue;
    gui_edit_key(&g_edit, c);
  }
  free(b);
  if (n > 0) set_status("texto colado");
}

/* ==================== desenho ==================== */
static int chars_per_line(int w) {
  int cw = gui_char_w();
  if (cw < 1) cw = 8;
  return (w - 20) / cw;
}

static int wrap_lines(const char* text, int cpl, int* start, int* len, int maxl) {
  int n = 0, i = 0, col = 0, s = 0;
  if (cpl < 1) cpl = 1;
  while (text[i] && n < maxl) {
    if (text[i] == '\n') {
      start[n] = s;
      len[n] = i - s;
      n++;
      i++;
      s = i;
      col = 0;
      continue;
    }
    if (col >= cpl) {
      start[n] = s;
      len[n] = i - s;
      n++;
      s = i;
      col = 0;
      continue;
    }
    i++;
    col++;
  }
  if (n < maxl && i > s) {
    start[n] = s;
    len[n] = i - s;
    n++;
  }
  if (n == 0) {
    start[0] = 0;
    len[0] = 0;
    n = 1;
  }
  return n;
}

/* Altura de uma mensagem na tela (rotulo + bolha + espaco). */
static int msg_height(const char* text, int w) {
  static char disp[MSG_LEN * 2];
  int cpl = chars_per_line(w);
  int n, ch = gui_char_h(), pad = 8;
  if (cpl < 8) cpl = 8;
  ai_utf8_to_cp850(disp, (int)sizeof(disp), text, (int)strlen(text));
  n = wrap_lines(disp, cpl, g_ls, g_ll, WRAP_MAX);
  return (ch + 2) + n * (ch + 2) + pad * 2 + 6;
}

static void fill_clip(int x, int y, int w, int h, unsigned rgb, int ct, int cb) {
  int y0 = y, y1 = y + h;
  if (y0 < ct) y0 = ct;
  if (y1 > cb) y1 = cb;
  if (y1 > y0) gui_fill(x, y0, w, y1 - y0, rgb);
}

static void draw_bubble(int x, int w, int y, struct msg* m, int ct, int cb) {
  static char disp[MSG_LEN * 2];
  static int lstart[WRAP_MAX], llen[WRAP_MAX];
  const wg_theme_t* th = wg_theme();
  int pad = 8, cpl, cw, ch, nlines, maxlen = 0, bw, bh, li, bx, by;
  unsigned fg, bg, lab;

  cw = gui_char_w();
  ch = gui_char_h();
  if (cw < 1) cw = 8;
  if (ch < 1) ch = 12;
  cpl = chars_per_line(w);
  if (cpl < 8) cpl = 8;
  ai_utf8_to_cp850(disp, (int)sizeof(disp), m->text, (int)strlen(m->text));
  nlines = wrap_lines(disp, cpl, lstart, llen, WRAP_MAX);
  for (li = 0; li < nlines; li++)
    if (llen[li] > maxlen) maxlen = llen[li];
  bw = maxlen * cw + pad * 2;
  if (bw > w) bw = w;
  if (bw < 60 && w > 60) bw = 60;
  bh = nlines * (ch + 2) + pad * 2;

  if (m->role == ROLE_ME) {
    fg = th->sel_text;
    bg = th->accent;
    lab = th->text_dim;
    bx = x + w - bw;
  } else {
    fg = (m->role == ROLE_SYS || m->role == ROLE_INFO) ? th->text_dim : th->text;
    bg = (m->role == ROLE_SYS || m->role == ROLE_INFO) ? th->bg : th->panel;
    lab = th->text_dim;
    bx = x;
  }
  by = y + ch + 2;
  if (m->role != ROLE_SYS && m->role != ROLE_INFO && y >= ct && y + ch <= cb)
    gui_text(bx + 2, y, m->role == ROLE_ME ? "voce" : "SODOS", -1, lab, th->bg,
             GUI_TEXT_NOBG);
  fill_clip(bx, by, bw, bh, bg, ct, cb);
  for (li = 0; li < nlines; li++) {
    int ty = by + pad + li * (ch + 2);
    if (llen[li] <= 0) continue;
    if (ty >= ct && ty + ch <= cb)
      gui_text(bx + pad, ty, disp + lstart[li], llen[li], fg, bg, GUI_TEXT_NOBG);
  }
}

/* Previa da imagem pendente, na faixa acima do campo de texto. */
static void desenha_imagem(int y) {
  const wg_theme_t* th = wg_theme();
  int sw = gui_width();
  int pad = 8, iw = 120, ih = 88;
  char ln[160];
  gui_fill(pad, y, sw - 2 * pad, 90, th->panel);
  if (g_img_rgba && g_img_w > 0 && g_img_h > 0) {
    int dw = iw, dh = ih;
    int dx, dy;
    if (g_img_w * ih > g_img_h * iw)
      dh = g_img_h * iw / g_img_w;
    else
      dw = g_img_w * ih / g_img_h;
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    dx = pad + (iw - dw) / 2;
    dy = y + (ih - dh) / 2;
    /* o ultimo retangulo do gui_image e o recorte no DESTINO, nao na origem */
    gui_image(dx, dy, dw, dh, g_img_rgba, g_img_w, g_img_h, dx, dy, dw, dh);
  } else {
    gui_frame(pad, y, iw, ih, th->text_dim);
    gui_text(pad + 8, y + ih / 2 - 8, "imagem", -1, th->text_dim, th->panel,
             GUI_TEXT_NOBG);
  }
  if (g_img_w > 0)
    snprintf(ln, sizeof(ln), "imagem %dx%d, %d KB", g_img_w, g_img_h,
             (g_img_len + 1023) / 1024);
  else
    snprintf(ln, sizeof(ln), "imagem PNG, %d KB", (g_img_len + 1023) / 1024);
  gui_text(pad + iw + 10, y + 6, ln, -1, th->text, th->panel, GUI_TEXT_NOBG);
  gui_text(pad + iw + 10, y + 28, "Ctrl+V troca", -1, th->text_dim, th->panel,
           GUI_TEXT_NOBG);
  gui_text(pad + iw + 10, y + 46, "F6 tira", -1, th->text_dim, th->panel,
           GUI_TEXT_NOBG);
}

/* Altura do cartao da pergunta da IA. */
static int ask_height(int w) {
  int ch = gui_char_h();
  int cpl, ql;
  if (ch < 1) ch = 12;
  cpl = chars_per_line(w - 16);
  if (cpl < 8) cpl = 8;
  ql = wrap_lines(g_ask_q, cpl, g_ls, g_ll, WRAP_MAX);
  return 6 + ch + 4 + ql * (ch + 2) + 8 + g_ask_n * (26 + 6) + 6;
}

/* Cartao "Pergunta da IA" com as opcoes como botoes numerados. O clique vira
 * g_ask_pick e o laco principal chama responde_ask(). */
static void draw_ask(int x, int w, int y, int ct, int cb) {
  const wg_theme_t* th = wg_theme();
  int ch = gui_char_h();
  int cw = gui_char_w();
  int pad = 8, cpl, ql, i, by, maxc;
  int h = ask_height(w);
  if (ch < 1) ch = 12;
  if (cw < 1) cw = 8;
  fill_clip(x, y, w, h, th->panel, ct, cb);
  gui_frame(x, y, w, h, th->accent);
  gui_text(x + pad, y + 6, "Pergunta da IA", -1, th->accent, th->panel,
           GUI_TEXT_NOBG);
  cpl = chars_per_line(w - 16);
  if (cpl < 8) cpl = 8;
  ql = wrap_lines(g_ask_q, cpl, g_ls, g_ll, WRAP_MAX);
  by = y + 6 + ch + 4;
  for (i = 0; i < ql; i++) {
    int ty = by + i * (ch + 2);
    if (g_ll[i] > 0)
      gui_text(x + pad, ty, g_ask_q + g_ls[i], g_ll[i], th->text, th->panel,
               GUI_TEXT_NOBG);
  }
  by += ql * (ch + 2) + 8;
  maxc = (w - 2 * pad) / cw - 4;
  if (maxc < 4) maxc = 4;
  for (i = 0; i < g_ask_n; i++) {
    int top = by + i * (26 + 6);
    char label[ASK_OPT + 12];
    int len, j;
    snprintf(label, sizeof(label), "%d. ", i + 1);
    len = (int)strlen(label);
    for (j = 0; g_ask_opt[i][j] && len < maxc && len < (int)sizeof(label) - 1; j++)
      label[len++] = g_ask_opt[i][j];
    label[len] = 0;
    if (wg_button(&ask_ids[i], x + pad, top, w - 2 * pad, 26, label, 1))
      g_ask_pick = i;
  }
}

static void desenha(void) {
  const wg_theme_t* th = wg_theme();
  int sw = gui_width();
  int sh = gui_height();
  int pad = 8, head = 54, input_h = 36, status_h = 22;
  int ytop, ybot, i, y, total = 0, maxs;
  int anexos_h = (g_nanx > 0 ? 14 : 0) + (g_img_len > 0 ? 96 : 0);

  if (!g_ready && k_ms() > 500) g_ready = 1;
  wg_input(g_mx, g_my, g_down);
  gui_fill(0, 0, sw, sh, th->bg);

  /* barra de cima */
  gui_fill(0, 0, sw, head, th->panel);
  wg_dot(18, 26, 13, th->accent);
  gui_text(12, 18, "S", 1, th->sel_text, th->accent, GUI_TEXT_NOBG);
  gui_text(38, 10, "Painel IA", -1, th->text, th->panel, GUI_TEXT_NOBG);
  gui_text_fit(38, 30, g_cfg.model, 180, th->text_dim, th->panel, GUI_TEXT_NOBG);
  if (wg_button(&id_new, sw - 150, 11, 62, 32, "nova", g_ready && !g_waiting))
    g_want_new = 1;
  if (wg_button(&id_ses, sw - 82, 11, 74, 32, "sessoes", g_ready && !g_waiting))
    g_want_ses = 1;

  /* conversa */
  ytop = head + 6;
  ybot = sh - status_h - input_h - 12 - anexos_h;
  if (ybot < ytop + 40) ybot = ytop + 40;
  g_page = ybot - ytop;
  for (i = 0; i < g_n; i++) {
    if (g_msgs[i].role == ROLE_OBS) continue;
    total += msg_height(g_msgs[i].text, sw - 2 * pad - 4);
  }
  if (g_waiting)
    total += msg_height(g_stream_len ? g_stream : "...", sw - 2 * pad - 4);
  if (g_ask_on) total += ask_height(sw - 2 * pad - 4);
  maxs = total - (ybot - ytop);
  if (maxs < 0) maxs = 0;
  if (g_scroll > maxs) g_scroll = maxs;
  if (g_scroll < 0) g_scroll = 0;
  y = ybot - total + g_scroll;
  for (i = 0; i < g_n; i++) {
    int h;
    if (g_msgs[i].role == ROLE_OBS) continue;
    h = msg_height(g_msgs[i].text, sw - 2 * pad - 4);
    if (y + h > ytop && y < ybot)
      draw_bubble(pad, sw - 2 * pad - 4, y, &g_msgs[i], ytop, ybot);
    y += h;
  }
  if (g_waiting) {
    struct msg tmp;
    int h;
    tmp.role = ROLE_AI;
    snprintf(tmp.text, sizeof(tmp.text), "%s", g_stream_len ? g_stream : "...");
    h = msg_height(tmp.text, sw - 2 * pad - 4);
    if (y + h > ytop && y < ybot)
      draw_bubble(pad, sw - 2 * pad - 4, y, &tmp, ytop, ybot);
    y += h;
  }
  if (g_ask_on) {
    int ah = ask_height(sw - 2 * pad - 4);
    if (y >= ytop && y + ah <= ybot)
      draw_ask(pad, sw - 2 * pad - 4, y, ytop, ybot);
    y += ah;
  }

  /* barra de rolagem */
  if (maxs > 0) {
    int vh = ybot - ytop;
    int tm = vh * vh / (total > 0 ? total : 1);
    int ty;
    if (tm < 24) tm = 24;
    ty = ytop + (vh - tm) * (maxs - g_scroll) / maxs;
    gui_fill(sw - 4, ytop, 3, vh, th->panel);
    gui_fill(sw - 4, ty, 3, tm, th->text_dim);
  }

  /* anexos e imagem pendente, acima do campo de texto */
  {
    int py = sh - status_h - input_h - anexos_h;
    if (g_nanx > 0) {
      char ax[160];
      anexos_resumo(ax, (int)sizeof(ax));
      gui_text(pad, py, ax, -1, th->text_dim, th->bg, GUI_TEXT_NOBG);
      py += 14;
    }
    if (g_img_len > 0) desenha_imagem(py);
  }
  {
    int by = sh - status_h - input_h;
    int bw = sw - 2 * pad - 94;
    if (bw < 40) bw = 40;
    wg_edit_box(&id_edit, &g_edit, pad, by, bw, input_h);
    if (wg_button(&id_send, pad + bw + 6, by, 88, input_h, "Enviar",
                  g_ready && !g_waiting))
      g_want_send = 1;
  }
  wg_status(0, sh - status_h, sw, g_status,
            g_cfg.key[0] ? (g_nanx ? "com anexos" : "online") : "sem key");
  gui_present();
}

/* ==================== sessoes salvas (F2) ==================== */
struct sesitem {
  char nome[40];
  char chave[16];
};

static int lista_sessoes(struct sesitem* L, int max) {
  struct k_dirent* de;
  struct sesitem t;
  int n, i, j, m = 0;
  de = (struct k_dirent*)malloc(sizeof(struct k_dirent) * (size_t)max);
  if (!de) return 0;
  n = k_dir(g_sesdir, de, max);
  for (i = 0; i < n && m < max; i++) {
    int l = (int)strlen(de[i].name);
    if (de[i].dir || l < 5 || l - 4 > 39) continue;
    if (!igual_sem_caixa(de[i].name + l - 4, ".SES")) continue;
    memcpy(L[m].nome, de[i].name, (size_t)(l - 4));
    L[m].nome[l - 4] = 0;
    chave_de(L[m].nome, L[m].chave);
    m++;
  }
  free(de);
  for (i = 1; i < m; i++) {
    t = L[i];
    j = i - 1;
    while (j >= 0 && strcmp(L[j].chave, t.chave) < 0) {
      L[j + 1] = L[j];
      j--;
    }
    L[j + 1] = t;
  }
  return m;
}

/* Primeira pergunta da sessao, em CP850, para a previa da lista. */
static void previa_sessao(const char* nome, char* out, int cap) {
  char fn[48], path[220];
  char* raw;
  const char* p, * end, * v;
  int sz, n, tipo, role, len, o = 0;
  out[0] = 0;
  snprintf(fn, sizeof(fn), "%s.SES", nome);
  junta(path, (int)sizeof(path), g_sesdir, fn);
  sz = k_fsize(path);
  if (sz <= 0) return;
  raw = (char*)malloc(4096);
  if (!raw) return;
  n = k_fread(path, 0, raw, 4000);
  if (n < 0) n = 0;
  raw[n] = 0;
  p = raw;
  end = raw + n;
  while ((tipo = sess_item(&p, end, &role, &v, &len)) != 0) {
    if (tipo != 'M' || role != ROLE_ME) continue;
    o += ai_utf8_to_cp850(out + o, cap - o, v, len);
    break;
  }
  free(raw);
}

static void carrega_sessao(const char* nome) {
  char fn[48], path[220], bon[48], m[160];
  snprintf(fn, sizeof(fn), "%s.SES", nome);
  junta(path, (int)sizeof(path), g_sesdir, fn);
  grava_e_avisa();
  if (sessao_carrega(path) != 0) {
    set_status("nao consegui ler essa sessao");
    return;
  }
  snprintf(g_sesname, sizeof(g_sesname), "%s", nome);
  snprintf(g_sespath, sizeof(g_sespath), "%s", path);
  g_scroll = 0;
  solta_imagem();
  gui_edit_set(&g_edit, "");
  nome_bonito(nome, bon, (int)sizeof(bon));
  snprintf(m, sizeof(m), "Sessao de %s carregada. Continue a conversa.", bon);
  add_msg(ROLE_INFO, m);
  set_status("sessao carregada");
}

static void tela_sessoes(void) {
  struct sesitem* L;
  gui_event_t ev;
  int n, i, sel = 0, top = 0, sai = 0, delarm = -1, pvsel = -1;
  char pv[600];
  L = (struct sesitem*)malloc(sizeof(struct sesitem) * SES_MAX);
  if (!L) {
    set_status("sem memoria");
    return;
  }
  pv[0] = 0;
  n = lista_sessoes(L, SES_MAX);
  for (i = 0; i < n; i++)
    if (!strcmp(L[i].nome, g_sesname)) sel = i;

  while (!sai) {
    const wg_theme_t* th = wg_theme();
    int sw = gui_width(), sh = gui_height();
    int pad = 8, head = 54, status = 22, rowsh = 20;
    int listy = head + 28, listh, rows, prevy, prevh, cpl, plines, li;
    int bon_cap = 48;
    char bon[48];

    rows = (sh - listy - status - 8 - 96) / rowsh;
    if (rows < 3) rows = 3;
    if (rows > n && n > 0) rows = n;
    listh = rows * rowsh;
    prevy = listy + listh + 6;
    prevh = sh - status - 6 - prevy;
    if (prevh < 30) prevh = 30;
    if (sel < 0) sel = 0;
    if (n > 0 && sel > n - 1) sel = n - 1;
    if (sel < top) top = sel;
    if (sel >= top + rows) top = sel - rows + 1;
    if (top < 0) top = 0;

    gui_fill(0, 0, sw, sh, th->bg);
    gui_fill(0, 0, sw, head, th->panel);
    gui_text(14, 12, "Sessoes salvas", -1, th->text, th->panel, GUI_TEXT_NOBG);
    gui_text_fit(14, 32, g_sesdir, sw - 28, th->text_dim, th->panel,
                 GUI_TEXT_NOBG);
    gui_fill(pad, listy, sw - 2 * pad, listh, th->panel);

    if (n == 0) {
      gui_text(pad + 8, listy + 8, "(nenhuma sessao ainda)", -1, th->text_dim,
               th->panel, GUI_TEXT_NOBG);
      gui_text(pad + 8, listy + 30, "Elas sao gravadas sozinhas a cada resposta,",
               -1, th->text_dim, th->panel, GUI_TEXT_NOBG);
      gui_text(pad + 8, listy + 46, "na pasta mostrada acima.", -1, th->text_dim,
               th->panel, GUI_TEXT_NOBG);
    } else {
      for (i = 0; i < rows && top + i < n; i++) {
        int cor = top + i == sel ? th->sel_text : th->text;
        unsigned bg = top + i == sel ? th->sel_bg : th->panel;
        int ry = listy + i * rowsh;
        nome_bonito(L[top + i].nome, bon, bon_cap);
        gui_fill(pad, ry, sw - 2 * pad, rowsh, bg);
        gui_text(pad + 6, ry + 2, bon, -1, cor, bg, GUI_TEXT_NOBG);
        if (!strcmp(L[top + i].nome, g_sesname))
          gui_text(sw - pad - 16, ry + 2, "*", 1, cor, bg, GUI_TEXT_NOBG);
      }
      if (pvsel != sel) {
        previa_sessao(L[sel].nome, pv, (int)sizeof(pv));
        pvsel = sel;
      }
      gui_fill(pad, prevy, sw - 2 * pad, prevh, th->panel);
      gui_text(pad + 6, prevy + 4, "previa:", -1, th->text_dim, th->panel,
               GUI_TEXT_NOBG);
      cpl = chars_per_line(sw - 2 * pad - 12);
      plines = wrap_lines(pv, cpl, g_ls, g_ll, WRAP_MAX);
      for (li = 0; li < plines; li++) {
        int ty = prevy + 22 + li * (gui_char_h() + 2);
        if (ty + gui_char_h() > prevy + prevh) break;
        if (g_ll[li] > 0)
          gui_text(pad + 6, ty, pv + g_ls[li], g_ll[li], th->text, th->panel,
                   GUI_TEXT_NOBG);
      }
    }

    gui_fill(0, sh - status - 24, sw, 1, th->panel);
    gui_text(pad, sh - status - 20, "Enter abre   Del apaga (2x)   Esc volta",
             -1, th->text_dim, th->bg, GUI_TEXT_NOBG);
    gui_text(pad, sh - status - 4, g_status, -1, th->text_dim, th->bg,
             GUI_TEXT_NOBG);
    gui_present();

    if (gui_wait(&ev, 120) == GUI_EV_NONE) continue;
    if (ev.type == GUI_EV_CLOSE) break;
    if (ev.type == GUI_EV_UP) {
      int ry = ev.y;
      if (n > 0 && ry >= listy && ry < listy + listh) {
        int idx = top + (ry - listy) / rowsh;
        if (idx >= 0 && idx < n) {
          if (idx == sel) {
            carrega_sessao(L[sel].nome);
            sai = 1;
          } else {
            sel = idx;
            delarm = -1;
          }
        }
      }
      continue;
    }
    if (ev.type != GUI_EV_KEY) continue;
    {
      int k = ev.key;
      if (k == K_F(2) || k == 27 || k == K_F(10)) {
        sai = 1;
        continue;
      }
      if (n == 0) continue;
      if (k == GUI_KEY_UP) { sel--; delarm = -1; }
      else if (k == GUI_KEY_DOWN) { sel++; delarm = -1; }
      else if (k == GUI_KEY_PGUP) { sel -= rows; delarm = -1; }
      else if (k == GUI_KEY_PGDN) { sel += rows; delarm = -1; }
      else if (k == GUI_KEY_HOME) { sel = 0; delarm = -1; }
      else if (k == GUI_KEY_END) { sel = n - 1; delarm = -1; }
      else if (k == '\r' || k == '\n') {
        carrega_sessao(L[sel].nome);
        sai = 1;
      } else if (k == GUI_KEY_DEL) {
        if (delarm == sel) {
          char fn[48], path[220];
          snprintf(fn, sizeof(fn), "%s.SES", L[sel].nome);
          junta(path, (int)sizeof(path), g_sesdir, fn);
          if (k_fdelete(path) == 0) {
            n = lista_sessoes(L, SES_MAX);
            pvsel = -1;
            delarm = -1;
            if (sel > n - 1) sel = n - 1;
            if (sel < 0) sel = 0;
            set_status("sessao apagada");
          } else {
            set_status("nao consegui apagar a sessao");
          }
        } else {
          delarm = sel;
          set_status("Del de novo apaga esta sessao");
        }
      }
    }
  }
  free(L);
}

/* ==================== anexar (F4) ==================== */
#define FE_ARQ 0
#define FE_PASTA 1
#define FE_ESTA 2
#define FE_SOBE 3
#define FE_DISCO 4

struct fent {
  char nome[64];
  unsigned tam;
  int tipo;
};

static int fe_ordem(int tipo) {
  if (tipo == FE_ESTA) return 0;
  if (tipo == FE_SOBE) return 1;
  if (tipo == FE_DISCO) return 2;
  if (tipo == FE_PASTA) return 3;
  return 4;
}

static int fe_antes(const struct fent* a, const struct fent* b) {
  int x = fe_ordem(a->tipo), y = fe_ordem(b->tipo);
  if (x != y) return x < y;
  return cmp_sem_caixa(a->nome, b->nome) < 0;
}

static void sobe_pasta(char* d) {
  int n = (int)strlen(d);
  if (n <= 3) {
    d[0] = 0;
    return;
  }
  while (n > 0 && d[n - 1] != '\\') n--;
  if (n <= 3)
    d[3] = 0;
  else
    d[n - 1] = 0;
}

static int lista_pasta(const char* dir, struct fent* L, int max) {
  struct k_dirent* de;
  struct fent t;
  int n = 0, i, j, m;
  if (!dir[0]) {
    unsigned mask = k_drive_mask();
    for (i = 0; i < 26 && n < max; i++) {
      if (!(mask & (1u << i))) continue;
      snprintf(L[n].nome, sizeof(L[n].nome), "%c:\\", 'A' + i);
      L[n].tam = 0;
      L[n].tipo = FE_DISCO;
      n++;
    }
    return n;
  }
  snprintf(L[0].nome, sizeof(L[0].nome), ".");
  L[0].tam = 0;
  L[0].tipo = FE_ESTA;
  snprintf(L[1].nome, sizeof(L[1].nome), "..");
  L[1].tam = 0;
  L[1].tipo = FE_SOBE;
  n = 2;
  de = (struct k_dirent*)malloc(sizeof(struct k_dirent) * (size_t)(max - 2));
  if (!de) return n;
  m = k_dir(dir, de, max - 2);
  for (i = 0; i < m && n < max; i++) {
    snprintf(L[n].nome, sizeof(L[n].nome), "%s", de[i].name);
    L[n].tam = de[i].size;
    L[n].tipo = de[i].dir ? FE_PASTA : FE_ARQ;
    n++;
  }
  free(de);
  for (i = 3; i < n; i++) {
    t = L[i];
    j = i - 1;
    while (j >= 2 && fe_antes(&t, &L[j])) {
      L[j + 1] = L[j];
      j--;
    }
    L[j + 1] = t;
  }
  return n;
}

static void tela_anexar(void) {
  struct fent* L;
  gui_event_t ev;
  int n = 0, sel = 0, top = 0, rec = 1, fim = 0;
  char path[220];
  L = (struct fent*)malloc(sizeof(struct fent) * FE_MAX);
  if (!L) {
    set_status("sem memoria");
    return;
  }
  while (!fim) {
    const wg_theme_t* th = wg_theme();
    int sw = gui_width(), sh = gui_height();
    int pad = 8, head = 54, status = 22, rowsh = 20;
    int listy, listh, rows, i;
    char ln[120];

    if (rec) {
      n = lista_pasta(g_brdir, L, FE_MAX);
      if (n < 0) n = 0;
      sel = 0;
      top = 0;
      rec = 0;
    }
    listy = head + 30;
    rows = (sh - listy - status - 34) / rowsh;
    if (rows < 3) rows = 3;
    listh = rows * rowsh;
    if (sel < 0) sel = 0;
    if (n > 0 && sel > n - 1) sel = n - 1;
    if (sel < top) top = sel;
    if (sel >= top + rows) top = sel - rows + 1;
    if (top < 0) top = 0;

    gui_fill(0, 0, sw, sh, th->bg);
    gui_fill(0, 0, sw, head, th->panel);
    gui_text(14, 12, "Anexar arquivo ou pasta", -1, th->text, th->panel,
             GUI_TEXT_NOBG);
    gui_text_fit(14, 32, g_brdir[0] ? g_brdir : "Unidades", sw - 28,
                 th->text_dim, th->panel, GUI_TEXT_NOBG);
    gui_fill(pad, listy, sw - 2 * pad, listh, th->panel);

    for (i = 0; i < rows && top + i < n; i++) {
      int cor = top + i == sel ? th->sel_text : th->text;
      unsigned bg = top + i == sel ? th->sel_bg : th->panel;
      int ry = listy + i * rowsh;
      struct fent* e = &L[top + i];
      gui_fill(pad, ry, sw - 2 * pad, rowsh, bg);
      if (e->tipo == FE_ESTA)
        snprintf(ln, sizeof(ln), " .   (anexar esta pasta)");
      else if (e->tipo == FE_SOBE)
        snprintf(ln, sizeof(ln), " ..  (pasta de cima)");
      else if (e->tipo == FE_PASTA)
        snprintf(ln, sizeof(ln), " %s\\", e->nome);
      else
        snprintf(ln, sizeof(ln), " %s", e->nome);
      gui_text(pad + 6, ry + 2, ln, -1, cor, bg, GUI_TEXT_NOBG);
      if (e->tipo == FE_ARQ) {
        snprintf(ln, sizeof(ln), "%u", e->tam);
        gui_text(sw - pad - 8 - (int)strlen(ln) * gui_char_w(), ry + 2, ln, -1,
                 th->text_dim, bg, GUI_TEXT_NOBG);
      }
    }
    if (n == 0) {
      gui_text(pad + 6, listy + 8, "(vazio)", -1, th->text_dim, th->panel,
               GUI_TEXT_NOBG);
    }
    gui_fill(0, sh - status - 24, sw, 1, th->panel);
    gui_text(pad, sh - status - 20,
             "Enter abre/anexa  Espaco anexa  Esc volta", -1,
             th->text_dim, th->bg, GUI_TEXT_NOBG);
    gui_text(pad, sh - status - 4, g_status, -1, th->text_dim, th->bg,
             GUI_TEXT_NOBG);
    gui_present();

    if (gui_wait(&ev, 120) == GUI_EV_NONE) continue;
    if (ev.type == GUI_EV_CLOSE) break;
    if (ev.type == GUI_EV_UP) {
      int ry = ev.y;
      if (ry >= listy && ry < listy + listh) {
        int idx = top + (ry - listy) / rowsh;
        if (idx >= 0 && idx < n) {
          struct fent* e = &L[idx];
          sel = idx;
          if (e->tipo == FE_ESTA) {
            if (anexa(g_brdir, 1)) fim = 1;
          } else if (e->tipo == FE_SOBE) {
            sobe_pasta(g_brdir);
            rec = 1;
          } else if (e->tipo == FE_DISCO) {
            snprintf(g_brdir, sizeof(g_brdir), "%s", e->nome);
            rec = 1;
          } else if (e->tipo == FE_PASTA) {
            junta(path, (int)sizeof(path), g_brdir, e->nome);
            snprintf(g_brdir, sizeof(g_brdir), "%s", path);
            rec = 1;
          } else {
            junta(path, (int)sizeof(path), g_brdir, e->nome);
            if (anexa(path, 0)) fim = 1;
          }
        }
      }
      continue;
    }
    if (ev.type != GUI_EV_KEY) continue;
    {
      int k = ev.key;
      if (k == 27 || k == K_F(10)) {
        fim = 1;
        continue;
      }
      if (k == GUI_KEY_UP) sel--;
      else if (k == GUI_KEY_DOWN) sel++;
      else if (k == GUI_KEY_PGUP) sel -= rows;
      else if (k == GUI_KEY_PGDN) sel += rows;
      else if (k == GUI_KEY_HOME) sel = 0;
      else if (k == GUI_KEY_END) sel = n - 1;
      else if (k == 8 || k == 127) {
        if (g_brdir[0]) {
          sobe_pasta(g_brdir);
          rec = 1;
        }
      } else if ((k == '\r' || k == '\n' || k == ' ') && n > 0) {
        struct fent* e = &L[sel];
        if (e->tipo == FE_ESTA) {
          if (anexa(g_brdir, 1)) fim = 1;
        } else if (e->tipo == FE_SOBE) {
          if (k == '\r' || k == '\n') {
            sobe_pasta(g_brdir);
            rec = 1;
          }
        } else if (e->tipo == FE_DISCO) {
          if (k == '\r' || k == '\n') {
            snprintf(g_brdir, sizeof(g_brdir), "%s", e->nome);
            rec = 1;
          }
        } else if (e->tipo == FE_PASTA) {
          junta(path, (int)sizeof(path), g_brdir, e->nome);
          if (k == '\r' || k == '\n') {
            snprintf(g_brdir, sizeof(g_brdir), "%s", path);
            rec = 1;
          } else {
            if (anexa(path, 1)) fim = 1;
          }
        } else {
          junta(path, (int)sizeof(path), g_brdir, e->nome);
          if (anexa(path, 0)) fim = 1;
        }
      }
    }
  }
  free(L);
}

/* ==================== ajuda (F1) ==================== */
static void tela_ajuda(void) {
  static const char* const lin[] = {
    "PANEL - painel de IA do SODOS",
    "",
    "Enter      envia a mensagem",
    "Esc        apaga o texto / fecha",
    "F1         esta ajuda",
    "F2         sessoes salvas",
    "F3         conversa nova",
    "F4         anexar arquivo ou pasta",
    "F5         tirar os anexos",
    "F6         tirar a imagem anexada",
    "Ctrl+V     anexa a imagem do clipboard (ou cola texto)",
    "1..6       escolhe a resposta da pergunta da IA",
    "Esc        dispensa a pergunta da IA",
    "F10        sair",
    "",
    "roda/PgUp/PgDn/Setas rolam a conversa",
    "Ctrl+Home/End: comeco/fim dela",
    "",
    "Config: AGENT.CFG na pasta atual,",
    "D:\\ ou U:\\ (key, url, model,",
    "deepseek=, sessoes=).",
    "Sessoes: <pasta atual>\\SESSOES",
    "Anexos vao no system prompt a cada",
    "pergunta (ate 32 KB).",
    "",
    "Esc ou qualquer tecla fecha."
  };
  gui_event_t ev;
  const wg_theme_t* th = wg_theme();
  int sw = gui_width(), sh = gui_height();
  int pad = 12, y = 60, i;
  int ch = gui_char_h();

  gui_fill(0, 0, sw, sh, th->bg);
  gui_fill(0, 0, sw, 54, th->panel);
  gui_text(14, 16, "Ajuda do PANEL", -1, th->text, th->panel, GUI_TEXT_NOBG);
  for (i = 0; i < (int)(sizeof(lin) / sizeof(lin[0])); i++) {
    gui_text(pad, y, lin[i], -1, i == 0 ? th->text : th->text_dim, th->bg,
             GUI_TEXT_NOBG);
    y += ch + 2;
    if (y > sh - 20) break;
  }
  gui_present();
  while (gui_wait(&ev, 5000) != GUI_EV_NONE) {
    if (ev.type == GUI_EV_KEY || ev.type == GUI_EV_CLOSE ||
        ev.type == GUI_EV_DOWN)
      break;
  }
}

/* ==================== principal ==================== */
int main(void) {
  gui_event_t ev;
  int run = 1;
  int net_ok;

  if (gui_dock_open("Painel IA", 400) != 0) {
    printf("PANEL: abra pelo WIN (Explorer ou menu Iniciar)\n");
    return 1;
  }
  wg_theme_use(1);
  ai_cfg_load(&g_cfg);
  /* Ctrl+V nosso (texto ou imagem): pega a imagem PNG do clipboard. Os dois
   * k_* sao procurados em tempo de execucao (kernel antigo pode nao ter). */
  k_clipimg = (int (*)(int, void*, int))k_dl_sym(0, "k_clip_img", 0);
  {
    int (*k_guiclip)(int) = (int (*)(int))k_dl_sym(0, "k_gui_clip", 0);
    if (k_guiclip) {
      k_guiclip(1);
      g_clip_ok = 1;
    }
  }
  pasta_atual(g_pasta0, (int)sizeof(g_pasta0));
  snprintf(g_brdir, sizeof(g_brdir), "%s", g_pasta0);
  junta(g_sesdir, (int)sizeof(g_sesdir), g_pasta0, "SESSOES");
  le_cfg_sessoes();
  sessao_nova();

  net_ok = k_net_ready();
  if (g_cfg.key[0])
    set_status(g_cfg.model);
  else
    set_status("falta key no AGENT.CFG");
  add_msg(ROLE_INFO, "Converse com o SODOS. Ctrl+V anexa imagem ou cola texto. F1 ajuda.");
  if (!net_ok) set_status("rede nao esta pronta; use net antes");

  gui_edit_set(&g_edit, "");
  wg_focus_set(&id_edit);

  while (run) {
    desenha();

    if (g_want_send) {
      g_want_send = 0;
      if (!g_busy && !g_waiting) send_now();
    }
    if (g_want_new) {
      g_want_new = 0;
      nova_conversa();
    }
    if (g_want_ses) {
      g_want_ses = 0;
      tela_sessoes();
    }
    if (g_want_anexar) {
      g_want_anexar = 0;
      tela_anexar();
    }
    if (g_want_ajuda) {
      g_want_ajuda = 0;
      tela_ajuda();
    }
    if (g_ask_pick >= 0) {
      int ai = g_ask_pick;
      g_ask_pick = -1;
      responde_ask(ai);
    }

    if (gui_wait(&ev, 120) != GUI_EV_NONE) {
      if (ev.type == GUI_EV_CLOSE) run = 0;
      else if (ev.type == GUI_EV_DOWN) {
        g_mx = ev.x;
        g_my = ev.y;
        g_down = 1;
      } else if (ev.type == GUI_EV_UP) {
        g_mx = ev.x;
        g_my = ev.y;
        g_down = 0;
      } else if (ev.type == GUI_EV_DRAG) {
        g_mx = ev.x;
        g_my = ev.y;
        g_down = 1;
      } else if (ev.type == GUI_EV_WHEEL) {
        g_scroll -= ev.key * gui_char_h() * 3;
        if (g_scroll < 0) g_scroll = 0;
      } else if (ev.type == GUI_EV_KEY) {
        int k = ev.key;
        if (k == GUI_KEY_F1) g_want_ajuda = 1;
        else if (k == K_F(2)) g_want_ses = 1;
        else if (k == K_F(3)) g_want_new = 1;
        else if (k == K_F(4)) g_want_anexar = 1;
        else if (k == K_F(5)) tira_anexos();
        else if (k == K_F(6)) {
          solta_imagem();
          set_status("imagem retirada");
        } else if (k == 22) {
          if (g_clip_ok) {
            if (!anexa_imagem_clip()) cola_texto_clip();
          } else {
            gui_edit_key(&g_edit, k);
          }
        } else if (k == K_F(10)) run = 0;
        else if (k == 27) {
          if (g_edit.len == 0 && g_ask_on) {
            g_ask_on = 0;
            g_ask_n = 0;
            set_status("pergunta dispensada");
          } else if (g_edit.len == 0) run = 0;
          else gui_edit_key(&g_edit, 8);
        } else if (k == GUI_KEY_PGUP) {
          g_scroll += g_page * 3 / 4;
        } else if (k == GUI_KEY_PGDN) {
          g_scroll -= g_page * 3 / 4;
        } else if (k == GUI_KEY_HOME) {
          if (ev.x & GUI_MOD_CTRL) g_scroll = 1000000;
          else gui_edit_key(&g_edit, k);
        } else if (k == GUI_KEY_END) {
          if (ev.x & GUI_MOD_CTRL) g_scroll = 0;
          else gui_edit_key(&g_edit, k);
        } else if (k == GUI_KEY_UP) {
          g_scroll += gui_char_h() * 2;
        } else if (k == GUI_KEY_DOWN) {
          g_scroll -= gui_char_h() * 2;
          if (g_scroll < 0) g_scroll = 0;
        } else if (k == '\r' || k == '\n') {
          if (!g_busy && !g_waiting) {
            if (g_ask_on && g_edit.len == 0 && g_ask_n > 0) responde_ask(0);
            else g_want_send = 1;
          }
        } else if (g_ask_on && g_edit.len == 0 && k >= '1' &&
                   k <= '0' + ASK_MAX) {
          responde_ask(k - '1');
        } else {
          gui_edit_key(&g_edit, k);
        }
      }
    }
  }
  grava_e_avisa();
  gui_close();
  return 0;
}
