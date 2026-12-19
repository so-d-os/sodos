/* wget.c - baixa um arquivo por HTTP ou HTTPS.
 *   CC WGET.C TLS.DLL
 *   WGET http://exemplo.com/leia.txt
 *   WGET https://exemplo.com/a.bin D:A.BIN
 *   WGET -O SAIDA.TXT http://exemplo.com/a
 *   WGET -m 1024 https://exemplo.com/grande.bin D:\TEMP\GRANDE.BIN
 *   WGET -p 4096 http://web.archive.org/web/...id_/... D:\TEMP\A.EXE
 * Segue ate 5 redirecionamentos (URLs de ate 2 KB: as do GitHub Releases).
 * -p KB baixa por partes de KB (Range com inicio e fim, resposta 206). Uma
 * parte cortada vale pelo que chegou e o proximo pedido continua dali; um
 * pedido sem nenhum byte e tentado ate 20 vezes, com espera crescente entre
 * as tentativas (5 s a 60 s, uns 13 minutos ao todo). Para servidores que cortam a
 * conexao no meio (o archive.org corta perto de 10 MB e nao responde a um
 * Range aberto "bytes=N-").
 * O arquivo passa pela memoria (o FS grava arquivos inteiros): ate 512 MB,
 * ou -m MB. Com Content-Length a memoria e reservada de uma vez e o corpo e
 * gravado do proprio buffer, sem copia. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>
#include <tls.h>

#define URL_MAX 2048
#define BODY_DEF (512 * 1024 * 1024)
#define BODY_TOP (1536 * 1024 * 1024)

static int BODY_MAX = BODY_DEF; /* -m MB */
static char g_range[64];       /* "inicio-fim" do pedido atual (-p); vazio = tudo */
static char g_crange[96];      /* Content-Range da ultima resposta */
static int g_parcial;          /* -p: um 206 cortado vale pelo que chegou */

static int ci_start(const char* s, const char* p) {
  while (*p) {
    if (tolower((unsigned char)*s) != tolower((unsigned char)*p)) return 0;
    s++;
    p++;
  }
  return 1;
}

static int ci_eq_n(const char* a, const char* b, int n) {
  int i;
  for (i = 0; i < n; i++) {
    if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
  }
  return 1;
}

static void copy_n(char* dst, int max, const char* src, int n) {
  if (n > max - 1) n = max - 1;
  if (n < 0) n = 0;
  memcpy(dst, src, (size_t)n);
  dst[n] = 0;
}

static int header(const char* hdr, int hlen, const char* name, char* out, int max) {
  int nl = (int)strlen(name);
  int i = 0;
  while (i < hlen) {
    int e = i;
    while (e < hlen && hdr[e] != '\n') e++;
    if (e - i > nl && hdr[i + nl] == ':' && ci_eq_n(hdr + i, name, nl)) {
      int s = i + nl + 1;
      int t = e;
      while (s < t && (hdr[s] == ' ' || hdr[s] == '\t')) s++;
      while (t > s && (hdr[t - 1] == '\r' || hdr[t - 1] == ' ')) t--;
      copy_n(out, max, hdr + s, t - s);
      return 1;
    }
    i = e + 1;
  }
  out[0] = 0;
  return 0;
}

static int hexval(int c) {
  if (c >= '0' && c <= '9') return c - '0';
  c = tolower(c);
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

/* 1 = corpo chunked completo, 0 = ainda falta, -1 = grande demais. */
static int dechunk(const char* b, int n, char* dst, int* out_len) {
  int p = 0, total = 0;
  for (;;) {
    int size = 0, digits = 0, v;
    while (p < n && (v = hexval((unsigned char)b[p])) >= 0) {
      size = size * 16 + v;
      p++;
      digits++;
      if (size > BODY_MAX) return -1;
    }
    while (p < n && b[p] != '\n') p++;
    if (p >= n || !digits) return 0;
    p++;
    if (size == 0) {
      *out_len = total;
      return 1;
    }
    if (p + size + 2 > n) return 0;
    if (total + size > BODY_MAX) return -1;
    if (dst) memmove(dst + total, b + p, (size_t)size); /* dst <= b: no lugar */
    total += size;
    p += size;
    if (b[p] == '\r') p++;
    if (p < n && b[p] == '\n') p++;
  }
}

struct url {
  char scheme[8];
  char host[128];
  char path[URL_MAX];
  int port;
  int tls;
};

static int url_parse(const char* s, struct url* u) {
  const char* p;
  const char* h;
  int n;
  memset(u, 0, sizeof(*u));
  while (*s == ' ') s++;
  n = (int)strlen(s);
  while (n > 0 && s[n - 1] == ' ') n--;
  if (ci_start(s, "https://")) {
    strcpy(u->scheme, "https");
    u->port = 443;
    u->tls = 1;
    p = s + 8;
  } else if (ci_start(s, "http://")) {
    strcpy(u->scheme, "http");
    u->port = 80;
    p = s + 7;
  } else {
    return -1;
  }
  h = p;
  while (p < s + n && *p != '/' && *p != ':' && *p != '?' && *p != '#') p++;
  copy_n(u->host, (int)sizeof(u->host), h, (int)(p - h));
  for (h = u->host; *h; h++) {
    if (!isalnum((unsigned char)*h) && *h != '.' && *h != '-' && *h != '_') return -1;
  }
  {
    char* q;
    for (q = u->host; *q; q++) *q = (char)tolower((unsigned char)*q);
  }
  if (!u->host[0]) return -1;
  if (p < s + n && *p == ':') {
    p++;
    u->port = 0;
    while (p < s + n && isdigit((unsigned char)*p)) u->port = u->port * 10 + (*p++ - '0');
    if (u->port <= 0 || u->port > 65535) return -1;
  }
  if (p < s + n && *p != '#') {
    const char* e = p;
    while (e < s + n && *e != '#') e++;
    if (*p == '?') {
      u->path[0] = '/';
      copy_n(u->path + 1, URL_MAX - 1, p, (int)(e - p));
    } else {
      copy_n(u->path, URL_MAX, p, (int)(e - p));
    }
  } else {
    strcpy(u->path, "/");
  }
  if (!u->path[0]) strcpy(u->path, "/");
  return 0;
}

static void url_text(const struct url* u, char* out, int max) {
  if ((u->tls && u->port == 443) || (!u->tls && u->port == 80))
    snprintf(out, (size_t)max, "%s://%s%s", u->scheme, u->host, u->path);
  else
    snprintf(out, (size_t)max, "%s://%s:%d%s", u->scheme, u->host, u->port, u->path);
}

/* location absoluto ou relativo ao pedido atual. */
static int url_join(const struct url* base, const char* loc, struct url* out) {
  char abs[URL_MAX];
  if (ci_start(loc, "http://") || ci_start(loc, "https://"))
    return url_parse(loc, out);
  if (loc[0] == '/') {
    *out = *base;
    copy_n(out->path, URL_MAX, loc, (int)strlen(loc));
    return 0;
  }
  {
    const char* slash = strrchr(base->path, '/');
    int dir = slash ? (int)(slash - base->path + 1) : 1;
    if (dir + (int)strlen(loc) >= URL_MAX) return -1;
    memcpy(abs, base->path, (size_t)dir);
    strcpy(abs + dir, loc);
    *out = *base;
    copy_n(out->path, URL_MAX, abs, (int)strlen(abs));
  }
  return 0;
}

static int c_send(int tls, const char* d, int n) { return tls ? tls_send(d, n) : k_tcp_send(d, n); }
static int c_recv(int tls, char* d, int cap) { return tls ? tls_recv(d, cap) : k_tcp_recv(d, cap); }
static void c_close(int tls) {
  if (tls) tls_close();
  else k_tcp_close();
}

/* 0 = ok. *body e malloc (pode ser vazio). location preenchido em 3xx. */
static int fetch(const struct url* u, int* status, char** body, int* blen, char* location, char* err) {
  char req[URL_MAX + 256];
  char* buf = 0;
  int len = 0, cap = 0, hdr_end = -1, clen = -1, chunked = 0, done = 0;
  int shown = 0;
  unsigned t_dado;
  const char* hostport = u->host;
  char hp[160];

  location[0] = 0;
  *body = 0;
  *blen = 0;
  *status = 0;
  if ((u->tls && u->port != 443) || (!u->tls && u->port != 80)) {
    snprintf(hp, sizeof(hp), "%s:%d", u->host, u->port);
    hostport = hp;
  }
  {
    char rh[96];
    rh[0] = 0;
    if (g_range[0]) snprintf(rh, sizeof(rh), "Range: bytes=%s\r\n", g_range);
    snprintf(req, sizeof(req),
             "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: SO-Wget/1.0\r\n"
             "Accept: */*\r\nAccept-Encoding: identity\r\n%sConnection: close\r\n\r\n",
             u->path, hostport, rh);
  }
  g_crange[0] = 0;
  printf("conectando em %s:%d ...\n", u->host, u->port);
  if (u->tls) {
    if (tls_connect(u->host, u->port) != 0) {
      snprintf(err, 160, "TLS falhou: %s", tls_error());
      return -1;
    }
    if (!tls_cert_ok()) printf("aviso: %s\n", tls_security());
  } else {
    int c = k_tcp_connect(u->host, u->port);
    if (c != 0) {
      snprintf(err, 160, "nao conectou em %s:%d", u->host, u->port);
      return -1;
    }
  }
  if (c_send(u->tls, req, (int)strlen(req)) < 0) {
    snprintf(err, 160, "falha ao enviar o pedido");
    c_close(u->tls);
    return -1;
  }
  t_dado = k_ms();
  while (!done) {
    int n;
    if (cap - len < 4096) {
      long long want = cap ? (long long)cap * 2 : 65536;
      int nc;
      char* nb;
      /* Content-Length: tudo de uma vez (sem o pico de 2x do realloc). A
       * folga de 8 KB deixa o laco chegar ao fim sem pedir mais. */
      if (hdr_end >= 0 && clen >= 0 && !chunked && (long long)hdr_end + clen + 8192 > cap)
        want = (long long)hdr_end + clen + 8192;
      if (want > (long long)BODY_MAX + 65536) want = (long long)BODY_MAX + 65536;
      nc = (int)want;
      if (nc - len < 2) {
        snprintf(err, 160, "resposta grande demais (max %d bytes; use -m MB)", BODY_MAX);
        c_close(u->tls);
        free(buf);
        return -1;
      }
      nb = (char*)realloc(buf, (size_t)nc);
      if (!nb) {
        snprintf(err, 160, "sem memoria");
        c_close(u->tls);
        free(buf);
        return -1;
      }
      buf = nb;
      cap = nc;
    }
    n = c_recv(u->tls, buf + len, cap - len - 1);
    /* O k_tcp_recv desiste com 8 s sem dados (-1) ou numa tecla/clique do
     * WIN (-3). O archive.org leva mais que isso para comecar a responder a
     * um Range: com a conexao ainda aberta, espera ate 90 s sem dados. */
    if (n < 0 && !u->tls && k_net_pending() >= 0 && k_ms() - t_dado < 90000u) continue;
    if (n > 0) t_dado = k_ms();
    /* -p: o que ja chegou de uma resposta 206 fica; o resto vem no proximo pedido */
    if (n < 0 && g_parcial && hdr_end >= 0 && *status == 206 && !chunked && len > hdr_end) break;
    if (n < 0) {
      snprintf(err, 160, "falha ao receber");
      c_close(u->tls);
      free(buf);
      return -1;
    }
    if (n == 0) break;
    len += n;
    buf[len] = 0;
    if (hdr_end < 0) {
      char* e = strstr(buf, "\r\n\r\n");
      if (e) {
        char v[64];
        const char* sp;
        hdr_end = (int)(e - buf) + 4;
        sp = strchr(buf, ' ');
        *status = sp ? atoi(sp + 1) : 0;
        if (header(buf, hdr_end, "Content-Length", v, (int)sizeof(v))) clen = atoi(v);
        if (header(buf, hdr_end, "Transfer-Encoding", v, (int)sizeof(v)) && strstr(v, "chunked"))
          chunked = 1;
        header(buf, hdr_end, "Location", location, URL_MAX);
        header(buf, hdr_end, "Content-Range", g_crange, (int)sizeof(g_crange));
        if (clen > BODY_MAX) {
          snprintf(err, 160, "arquivo de %d bytes passa de %d (use -m MB)", clen, BODY_MAX);
          c_close(u->tls);
          free(buf);
          return -1;
        }
        if (*status == 204 || *status == 304) done = 1;
        if (*status >= 300 && *status < 400 && location[0]) done = 1;
      }
    }
    if (hdr_end >= 0 && !done) {
      int body_n = len - hdr_end;
      int dl = 0;
      if (clen >= 0 && body_n >= clen) done = 1;
      if (chunked && dechunk(buf + hdr_end, body_n, 0, &dl) != 0) done = 1;
      if (body_n - shown >= (body_n < (1 << 20) ? 16384 : (4 << 20))) {
        shown = body_n;
        if (clen > 0)
          printf("  %d KB de %d KB (%d%%)\n", body_n >> 10, clen >> 10, (int)((long long)body_n * 100 / clen));
        else
          printf("  %d KB\n", body_n >> 10);
      }
    }
  }
  c_close(u->tls);
  if (!buf || hdr_end < 0 || strncmp(buf, "HTTP/", 5) != 0) {
    free(buf);
    snprintf(err, 160, "resposta HTTP incompleta");
    return -1;
  }
  if (*status >= 300 && *status < 400 && location[0]) {
    free(buf);
    return 0;
  }
  {
    int body_n = len - hdr_end;
    int out_len = body_n;
    if (body_n < 0) body_n = 0;
    if (chunked) {
      int dc = dechunk(buf + hdr_end, body_n, 0, &out_len);
      if (dc < 0) {
        free(buf);
        snprintf(err, 160, "corpo grande demais");
        return -1;
      }
      if (dc != 1) {
        free(buf);
        snprintf(err, 160, "download cortado (chunked incompleto)");
        return -1;
      }
    } else if (clen >= 0) {
      if (body_n < clen && g_parcial && *status == 206 && body_n > 0) {
        printf("  cortado em %d de %d bytes: o resto vem no proximo pedido\n", body_n, clen);
        clen = body_n;
      }
      if (body_n < clen) {
        free(buf);
        snprintf(err, 160, "download cortado (%d de %d)", body_n, clen);
        return -1;
      }
      out_len = clen;
    }
    /* o corpo vai para o comeco do proprio buffer: sem um segundo bloco do
     * tamanho do arquivo (um pacote de 128 MB nao cabe duas vezes) */
    if (chunked) dechunk(buf + hdr_end, body_n, buf, &out_len);
    else if (out_len > 0) memmove(buf, buf + hdr_end, (size_t)out_len);
    buf[out_len] = 0;
    *body = buf;
    *blen = out_len;
  }
  return 0;
}

static int fat_char(int c) {
  if (c >= 'a' && c <= 'z') return c - 32;
  if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return c;
  if (c == '-' || c == '_') return c;
  return '_';
}

/* Ultimo pedaco do caminho, em 8.3. Sem nome: INDEX.HTM. */
static void name_from_path(const char* path, char* out, int max) {
  const char* base = path;
  const char* p;
  const char* dot = 0;
  char name[9];
  char ext[4];
  int ni = 0, ei = 0;
  for (p = path; *p && *p != '?' && *p != '#'; p++)
    if (*p == '/') base = p + 1;
  if (!*base || *base == '?' || strcmp(base, ".") == 0 || strcmp(base, "..") == 0) {
    snprintf(out, (size_t)max, "INDEX.HTM");
    return;
  }
  for (p = base; *p && *p != '?' && *p != '#'; p++)
    if (*p == '.') dot = p;
  p = base;
  if (dot) {
    while (p < dot && ni < 8) name[ni++] = (char)fat_char((unsigned char)*p++);
    p = dot + 1;
    while (*p && *p != '?' && *p != '#' && ei < 3) ext[ei++] = (char)fat_char((unsigned char)*p++);
  } else {
    while (*p && *p != '?' && *p != '#' && ni < 8) name[ni++] = (char)fat_char((unsigned char)*p++);
  }
  name[ni] = 0;
  ext[ei] = 0;
  if (!name[0]) strcpy(name, "INDEX");
  if (ext[0]) snprintf(out, (size_t)max, "%s.%s", name, ext);
  else snprintf(out, (size_t)max, "%s", name);
}

static void usage(void) {
  printf("WGET [-m MB] url [arquivo]\n");
  printf("  WGET http://exemplo.com/leia.txt\n");
  printf("  WGET https://exemplo.com/a.bin D:A.BIN\n");
  printf("  WGET -O SAIDA.TXT http://exemplo.com/a\n");
  printf("  WGET -m 1024 https://exemplo.com/grande.bin D:\\TEMP\\G.BIN\n");
  printf("  WGET -p 4096 http://exemplo.com/grande.bin D:\\TEMP\\G.BIN\n");
  printf("HTTP e HTTPS. Ate 512 MB (ou -m MB, ate 1536). Ate 5 redirecionamentos.\n");
  printf("-p KB: por partes de KB, cada uma tentada ate 20 vezes.\n");
}

/* Pedido com os redirecionamentos. *u passa a ser a URL final (as partes
 * seguintes vao direto). 0 = ok; status e corpo da resposta final. */
static int get_url(struct url* u, int* status, char** body, int* blen, char* err) {
  char location[URL_MAX];
  int hop;
  for (hop = 0; hop < 5; hop++) {
    char shown[URL_MAX];
    struct url next;
    url_text(u, shown, URL_MAX);
    printf("GET %s%s%s\n", shown, g_range[0] ? "  bytes=" : "", g_range);
    err[0] = 0;
    if (fetch(u, status, body, blen, location, err) != 0) {
      if (!err[0]) snprintf(err, 160, "falhou");
      return -1;
    }
    if (*status >= 300 && *status < 400 && location[0]) {
      printf("HTTP %d -> %s\n", *status, location);
      if (url_join(u, location, &next) != 0) {
        snprintf(err, 160, "redirecionamento invalido");
        return -1;
      }
      *u = next;
      continue;
    }
    return 0;
  }
  snprintf(err, 160, "redirecionamentos demais");
  return -1;
}

static void espera_ms(unsigned ms) {
  unsigned t = k_ms();
  while (k_ms() - t < ms) k_yield();
}

/* "bytes A-B/T" -> A e T (T = -1 se "*"). 0 = ok. */
static int crange_parse(const char* s, long long* a, long long* t) {
  const char* p = s;
  while (*p && !isdigit((unsigned char)*p)) p++;
  if (!*p) return -1;
  *a = 0;
  while (isdigit((unsigned char)*p)) *a = *a * 10 + (*p++ - '0');
  p = strchr(p, '/');
  if (!p) return -1;
  p++;
  if (*p == '*') {
    *t = -1;
    return 0;
  }
  *t = 0;
  while (isdigit((unsigned char)*p)) *t = *t * 10 + (*p++ - '0');
  return 0;
}

/* -p: baixa por partes para *out (malloc). 0 = ok. */
static int por_partes(struct url* u, int part, char** out, int* out_len) {
  char err[160];
  char* all = 0;
  long long total = -1, off = 0;
  g_parcial = 1;
  while (total < 0 || off < total) {
    long long end = off + part - 1;
    int tries, ok = 0;
    if (total > 0 && end >= total) end = total - 1;
    snprintf(g_range, sizeof(g_range), "%d-%d", (int)off, (int)end);
    for (tries = 0; tries < 20 && !ok; tries++) {
      char* body = 0;
      int blen = 0, status = 0;
      long long a = 0, t = -1;
      if (tries) {
        /* espera crescente (5 s, 10 s... ate 60 s): o archive.org recusa a
         * conexao por alguns minutos a quem pede rapido demais */
        int s = tries * 5 > 60 ? 60 : tries * 5;
        printf("  tentando a parte de novo em %d s (%d/19)\n", s, tries);
        espera_ms((unsigned)s * 1000u);
      }
      if (get_url(u, &status, &body, &blen, err) != 0) {
        printf("  %s\n", err);
        continue;
      }
      if (status == 200 && off == 0) { /* servidor sem Range: veio tudo */
        all = body;
        total = off = blen;
        ok = 1;
        break;
      }
      if (status != 206 || crange_parse(g_crange, &a, &t) != 0 || a != off || blen <= 0) {
        printf("  resposta inesperada: HTTP %d, Content-Range \"%s\", %d bytes\n", status, g_crange, blen);
        free(body);
        continue;
      }
      if (total < 0) {
        if (t <= 0) {
          printf("  o servidor nao diz o tamanho total\n");
          free(body);
          return -1;
        }
        if (t > BODY_MAX) {
          printf("  arquivo de %d MB passa de %d MB (use -m MB)\n", (int)(t >> 20), BODY_MAX >> 20);
          free(body);
          return -1;
        }
        total = t;
        all = (char*)malloc((size_t)total + 1);
        if (!all) {
          printf("  sem memoria para %d bytes\n", (int)total);
          free(body);
          return -1;
        }
      }
      if (off + blen > total) blen = (int)(total - off);
      memcpy(all + off, body, (size_t)blen);
      off += blen;
      free(body);
      printf("  %d KB de %d KB (%d%%)\n", (int)(off >> 10), (int)(total >> 10), (int)(off * 100 / total));
      ok = 1;
    }
    if (!ok) {
      printf("a parte %s falhou 20 vezes\n", g_range);
      free(all);
      return -1;
    }
  }
  g_range[0] = 0;
  *out = all;
  *out_len = (int)total;
  return 0;
}

int main(int argc, char** argv) {
  const char* url_s = 0;
  const char* outfile = 0;
  struct url u;
  char final_name[16];
  char err[160];
  char* body = 0;
  int blen = 0, status = 0, part_kb = 0;
  unsigned t0;

  while (argc >= 3 && argv[1][0] == '-' && (argv[1][1] == 'm' || argv[1][1] == 'p') && argv[1][2] == 0) {
    if (argv[1][1] == 'm') {
      long long mb = atoi(argv[2]);
      if (mb < 1) mb = 1;
      if (mb * 1024 * 1024 > BODY_TOP) mb = BODY_TOP / (1024 * 1024);
      BODY_MAX = (int)(mb * 1024 * 1024);
    } else {
      part_kb = atoi(argv[2]);
      if (part_kb < 64) part_kb = 64;
      if (part_kb > 65536) part_kb = 65536;
    }
    argv += 2;
    argc -= 2;
  }
  if (argc < 2) {
    usage();
    return 1;
  }
  if ((argv[1][0] == '-' && (argv[1][1] == 'O' || argv[1][1] == 'o') && argv[1][2] == 0)) {
    if (argc < 4) {
      usage();
      return 1;
    }
    outfile = argv[2];
    url_s = argv[3];
  } else {
    url_s = argv[1];
    if (argc >= 3) outfile = argv[2];
  }
  if (url_parse(url_s, &u) != 0) {
    printf("url invalida (use http:// ou https://)\n");
    return 1;
  }
  if (!k_net_ready()) {
    printf("rede nao pronta\n");
    return 1;
  }
  t0 = k_ms();
  if (part_kb > 0) {
    if (por_partes(&u, part_kb * 1024, &body, &blen) != 0) return 1;
    status = 200;
  } else if (get_url(&u, &status, &body, &blen, err) != 0) {
    printf("%s\n", err);
    return 1;
  }
  if (status != 200) {
    printf("HTTP %d, nao gravado\n", status);
    free(body);
    return 1;
  }
  if (!outfile) name_from_path(u.path, final_name, (int)sizeof(final_name));
  {
    const char* dest = outfile ? outfile : final_name;
    if (k_fsave(dest, body ? body : "", blen) < 0) {
      printf("nao gravou %s\n", dest);
      free(body);
      return 1;
    }
    printf("HTTP 200, %d bytes em %u ms\n", blen, k_ms() - t0);
    printf("gravado: %s\n", dest);
  }
  free(body);
  return 0;
}
