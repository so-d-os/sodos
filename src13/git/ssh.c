/* ssh.c - git por SSH (git@github.com:dono/projeto.git, ssh://...).
 *
 * O git.c so conhece o http_req; para uma URL de SSH o http.c chama o
 * ssh_req, que imita as duas respostas do HTTP:
 *   GET  <url>/info/refs?service=git-upload-pack|git-receive-pack
 *        roda o servico, le as refs ate o 0000 e encerra (manda 0000)
 *   POST <url>/git-upload-pack|git-receive-pack
 *        roda o servico de novo, pula as refs, manda o pedido e devolve
 *        tudo o que veio ate o servidor fechar o canal.
 * A conexao (troca de chaves e login) fica aberta entre os dois pedidos.
 *
 * SSH-2 (RFC 4253/4252/4254): troca de chaves curve25519-sha256 (com
 * kex-strict, contra o Terrapin), chave do servidor ssh-ed25519, cifra
 * chacha20-poly1305@openssh.com ou aes256-ctr/aes128-ctr + hmac-sha2-256.
 * Login so por chave: a ed25519 no formato do OpenSSH (id_ed25519), com ou
 * sem senha (bcrypt + aes256-ctr), lida como esta, sem converter nada.
 *
 * Onde fica a chave (a primeira que existir):
 *   git config --global sshkey D:\caminho\id_ed25519
 *   SET GIT_SSH_KEY=D:\caminho\id_ed25519
 *   X:\USER\DEFAULT\SSH\id_ed25519  (X = disco do GIT.EXE, depois D: e U:)
 * A senha e pedida na tela (sem eco); SET GIT_SSH_PASSPHRASE=... evita a
 * pergunta (em scripts). As chaves dos servidores ficam em known_hosts, na
 * pasta da chave, no formato do OpenSSH; a do github.com ja vem aqui. */
#include "git.h"
#include "sshcrypt.h"

#define SSH_PORT 22
#define RB_MAX (300 * 1024)    /* bytes crus recebidos ainda nao usados */
#define PKT_MAX (256 * 1024)   /* maior pacote aceito */
#define LWIN (2 * 1024 * 1024) /* janela do canal (o que o servidor pode mandar) */
#define LMAXPKT 32768
#define IDLE_MS 120000         /* silencio maximo do servidor */

/* chave do github.com (docs.github.com, "GitHub's SSH key fingerprints":
 * SHA256:+DiY3wvvV6TuJJhbpZisF/zLDA0zPMSvHdkr4UvCOqU) */
static const char gh_hostkey[] = "AAAAC3NzaC1lZDI1NTE5AAAAIOMqqnkVzrm0SdG6UOoqKLsabgH5C9okWi0dh2l9GKJl";

char ssh_key_path[260];

enum { C_NONE, C_CHACHA, C_AES };

static struct {
  int up; /* conectado e com login */
  char host[128];
  char user[64];
  int port;
  u32 seq_out, seq_in;
  int cin, cout;       /* cifra de cada lado */
  u8 kin[64], kout[64]; /* chacha: 64 bytes */
  aes_ctx ain, aout;
  u8 ctr_in[16], ctr_out[16];
  u8 mac_in[32], mac_out[32];
  u8 sid[32];
  /* canal */
  u32 ch_local, ch_remote, ch_rwin, ch_rmax, ch_used;
  int ch_open, ch_eof, ch_closed, ch_sent_close, ch_reply, ch_exit;
  char* out;
  int olen, ocap, shown;
  char errtxt[400];
} S;

static u8 rb[RB_MAX];
static int rlen, rpos;
static u8* pk;      /* payload do ultimo pacote recebido */
static int pklen;
static u8* sbuf_;   /* pacote a mandar */
static int scap;

static struct {
  int loaded;
  u8 seed[32];
  u8 pub[32];
  char file[260];
} K;

static char* serr; /* o err de quem chamou */

static int fail(const char* msg) {
  if (serr) {
    strncpy(serr, msg, 300);
    serr[300] = 0;
  }
  return -1;
}

/* ---------- utilidades ---------- */
static void put32(u8* p, u32 v) {
  p[0] = (u8)(v >> 24);
  p[1] = (u8)(v >> 16);
  p[2] = (u8)(v >> 8);
  p[3] = (u8)v;
}

static u32 get32(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }

struct buf {
  u8* p;
  int len, cap;
};

static void b_need(struct buf* b, int n) {
  if (b->len + n > b->cap) {
    int nc = b->cap ? b->cap * 2 : 512;
    while (nc < b->len + n) nc *= 2;
    b->p = (u8*)realloc(b->p, (size_t)nc);
    b->cap = nc;
  }
}

static void b_add(struct buf* b, const void* d, int n) {
  b_need(b, n);
  memcpy(b->p + b->len, d, (size_t)n);
  b->len += n;
}

static void b_byte(struct buf* b, int c) {
  u8 x = (u8)c;
  b_add(b, &x, 1);
}

static void b_u32(struct buf* b, u32 v) {
  u8 x[4];
  put32(x, v);
  b_add(b, x, 4);
}

static void b_str(struct buf* b, const void* d, int n) {
  b_u32(b, (u32)n);
  b_add(b, d, n);
}

static void b_cstr(struct buf* b, const char* s) { b_str(b, s, (int)strlen(s)); }

/* mpint de um numero big-endian sem sinal */
static void b_mpint(struct buf* b, const u8* d, int n) {
  while (n > 0 && d[0] == 0) d++, n--;
  if (n > 0 && (d[0] & 0x80)) {
    b_u32(b, (u32)n + 1);
    b_byte(b, 0);
  } else {
    b_u32(b, (u32)n);
  }
  b_add(b, d, n);
}

/* leitura de um payload */
struct rd {
  const u8* p;
  int len, pos, bad;
};

static u32 r_u32(struct rd* r) {
  u32 v;
  if (r->pos + 4 > r->len) {
    r->bad = 1;
    return 0;
  }
  v = get32(r->p + r->pos);
  r->pos += 4;
  return v;
}

static int r_byte(struct rd* r) {
  if (r->pos >= r->len) {
    r->bad = 1;
    return 0;
  }
  return r->p[r->pos++];
}

static const u8* r_str(struct rd* r, int* n) {
  u32 l = r_u32(r);
  const u8* s;
  if (r->bad || l > (u32)(r->len - r->pos)) {
    r->bad = 1;
    *n = 0;
    return (const u8*)"";
  }
  s = r->p + r->pos;
  r->pos += (int)l;
  *n = (int)l;
  return s;
}

/* "nome" esta na lista separada por virgulas? */
static int in_list(const u8* list, int n, const char* name) {
  int nl = (int)strlen(name), i = 0;
  while (i < n) {
    int e = i;
    while (e < n && list[e] != ',') e++;
    if (e - i == nl && memcmp(list + i, name, (size_t)nl) == 0) return 1;
    i = e + 1;
  }
  return 0;
}

static const char b64c[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int b64enc(const u8* in, int n, char* out, int pad) {
  int i, o = 0;
  for (i = 0; i < n; i += 3) {
    u32 v = (u32)in[i] << 16;
    if (i + 1 < n) v |= (u32)in[i + 1] << 8;
    if (i + 2 < n) v |= in[i + 2];
    out[o++] = b64c[(v >> 18) & 63];
    out[o++] = b64c[(v >> 12) & 63];
    if (i + 1 < n) out[o++] = b64c[(v >> 6) & 63];
    else if (pad) out[o++] = '=';
    if (i + 2 < n) out[o++] = b64c[v & 63];
    else if (pad) out[o++] = '=';
  }
  out[o] = 0;
  return o;
}

static int b64val(int c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

/* devolve bytes, -1 se invalido; ignora espacos e quebras */
static int b64dec(const char* s, int n, u8* out, int max) {
  u32 v = 0;
  int bits = 0, o = 0, i;
  for (i = 0; i < n; i++) {
    int d = b64val((unsigned char)s[i]);
    if (s[i] == '=') break;
    if (d < 0) {
      if (s[i] == ' ' || s[i] == '\r' || s[i] == '\n' || s[i] == '\t') continue;
      return -1;
    }
    v = (v << 6) | (u32)d;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (o >= max) return -1;
      out[o++] = (u8)(v >> bits);
    }
  }
  return o;
}

static void fingerprint(const u8* blob, int n, char* out) {
  u8 h[32];
  sha256(blob, n, h);
  strcpy(out, "SHA256:");
  b64enc(h, 32, out + 7, 0);
}

static void hmac256(const u8 key[32], u32 seq, const u8* d, int n, u8 out[32]) {
  u8 k[64], s[4], ih[32];
  sha256_ctx c;
  int i;
  for (i = 0; i < 64; i++) k[i] = (u8)((i < 32 ? key[i] : 0) ^ 0x36);
  put32(s, seq);
  sha256_init(&c);
  sha256_update(&c, k, 64);
  sha256_update(&c, s, 4);
  sha256_update(&c, d, n);
  sha256_final(&c, ih);
  for (i = 0; i < 64; i++) k[i] ^= 0x36 ^ 0x5c;
  sha256_init(&c);
  sha256_update(&c, k, 64);
  sha256_update(&c, ih, 32);
  sha256_final(&c, out);
}

/* ---------- rede ---------- */
static int net_fill(int need) {
  unsigned t0 = k_ms();
  if (rpos > 0 && rpos == rlen) rpos = rlen = 0;
  if (rlen - rpos >= need) return 0;
  if (rpos > 0) {
    memmove(rb, rb + rpos, (size_t)(rlen - rpos));
    rlen -= rpos;
    rpos = 0;
  }
  if (need > RB_MAX) return fail("pacote grande demais do servidor");
  while (rlen < need) {
    int n = k_tcp_recv(rb + rlen, RB_MAX - rlen);
    if (n > 0) {
      rlen += n;
      t0 = k_ms();
      continue;
    }
    if (n == 0) return fail("o servidor fechou a conexao");
    if (n == -3) return fail("interrompido");
    /* -1: 8 s sem nada (ou a conexao caiu) */
    if (k_net_pending() < 0) return fail("a conexao caiu");
    if (k_ms() - t0 > IDLE_MS) return fail("o servidor parou de responder");
  }
  return 0;
}

static int net_send(const u8* d, int n) {
  while (n > 0) {
    int k = n > 16384 ? 16384 : n;
    if (k_tcp_send(d, k) < 0) return fail("falha ao enviar");
    d += k;
    n -= k;
  }
  return 0;
}

/* ---------- pacotes ---------- */
static int send_pkt(const u8* pay, int n) {
  int block = S.cout == C_AES ? 16 : 8, pad, len, tot;
  u8* p;
  if (S.cout == C_CHACHA) pad = block - ((1 + n) % block);
  else pad = block - ((5 + n) % block);
  if (pad < 4) pad += block;
  len = 1 + n + pad;
  tot = 4 + len + 32;
  if (tot > scap) {
    scap = tot + 1024;
    sbuf_ = (u8*)realloc(sbuf_, (size_t)scap);
  }
  p = sbuf_;
  put32(p, (u32)len);
  p[4] = (u8)pad;
  memcpy(p + 5, pay, (size_t)n);
  tls_random(p + 5 + n, pad);
  if (S.cout == C_CHACHA) {
    u8 nonce[8], pkey[64];
    memset(nonce, 0, 4);
    put32(nonce + 4, S.seq_out);
    chacha20_xor(S.kout + 32, nonce, 0, p, p, 4);
    memset(pkey, 0, 64);
    chacha20_xor(S.kout, nonce, 0, pkey, pkey, 64);
    chacha20_xor(S.kout, nonce, 1, p + 4, p + 4, len);
    poly1305(p + 4 + len, p, 4 + len, pkey);
    tot = 4 + len + 16;
  } else if (S.cout == C_AES) {
    hmac256(S.mac_out, S.seq_out, p, 4 + len, p + 4 + len);
    aes_ctr(&S.aout, S.ctr_out, p, p, 4 + len);
    tot = 4 + len + 32;
  } else {
    tot = 4 + len;
  }
  S.seq_out++;
  return net_send(p, tot);
}

static int send_buf(struct buf* b) {
  int r = send_pkt(b->p, b->len);
  free(b->p);
  b->p = 0;
  b->len = b->cap = 0;
  return r;
}

/* le um pacote: pk/pklen = payload (vale ate o proximo) */
static int recv_pkt(void) {
  u8* p;
  u32 len;
  int pad;
  if (S.cin == C_CHACHA) {
    u8 nonce[8], pkey[64], l4[4], tag[16];
    if (net_fill(4)) return -1;
    memset(nonce, 0, 4);
    put32(nonce + 4, S.seq_in);
    chacha20_xor(S.kin + 32, nonce, 0, rb + rpos, l4, 4);
    len = get32(l4);
    if (len < 8 || len > PKT_MAX) return fail("pacote invalido do servidor (tamanho)");
    if (net_fill(4 + (int)len + 16)) return -1;
    p = rb + rpos;
    memset(pkey, 0, 64);
    chacha20_xor(S.kin, nonce, 0, pkey, pkey, 64);
    poly1305(tag, p, 4 + (int)len, pkey);
    if (ct_memcmp(tag, p + 4 + len, 16) != 0) return fail("pacote corrompido (poly1305)");
    chacha20_xor(S.kin, nonce, 1, p + 4, p + 4, (int)len);
    memcpy(p, l4, 4);
    rpos += 4 + (int)len + 16;
  } else if (S.cin == C_AES) {
    u8 mac[32];
    if (net_fill(16)) return -1;
    p = rb + rpos;
    aes_ctr(&S.ain, S.ctr_in, p, p, 16);
    len = get32(p);
    if (len < 12 || len > PKT_MAX || (len + 4) % 16) return fail("pacote invalido do servidor (tamanho)");
    if (net_fill(4 + (int)len + 32)) return -1;
    p = rb + rpos;
    aes_ctr(&S.ain, S.ctr_in, p + 16, p + 16, 4 + (int)len - 16);
    hmac256(S.mac_in, S.seq_in, p, 4 + (int)len, mac);
    if (ct_memcmp(mac, p + 4 + len, 32) != 0) return fail("pacote corrompido (hmac)");
    rpos += 4 + (int)len + 32;
  } else {
    if (net_fill(4)) return -1;
    len = get32(rb + rpos);
    if (len < 5 || len > PKT_MAX) return fail("pacote invalido do servidor (tamanho)");
    if (net_fill(4 + (int)len)) return -1;
    p = rb + rpos;
    rpos += 4 + (int)len;
  }
  S.seq_in++;
  pad = p[4];
  if ((int)len - pad - 1 < 1) return fail("pacote invalido do servidor (enchimento)");
  pk = p + 5;
  pklen = (int)len - pad - 1;
  return 0;
}

/* proxima mensagem que interessa (trata as de transporte). Devolve o tipo. */
static int recv_msg(void) {
  for (;;) {
    struct rd r;
    int t;
    if (recv_pkt()) return -1;
    t = pk[0];
    r.p = pk;
    r.len = pklen;
    r.pos = 1;
    r.bad = 0;
    if (t == 2 || t == 4) continue; /* IGNORE, DEBUG */
    if (t == 1) {                   /* DISCONNECT */
      int n;
      const u8* s;
      char m[300];
      r_u32(&r);
      s = r_str(&r, &n);
      if (n > 200) n = 200;
      sprintf(m, "o servidor desconectou: %.*s", n, (const char*)s);
      S.up = 0;
      return fail(m);
    }
    if (t == 3) return fail("o servidor nao entendeu uma mensagem (SSH_MSG_UNIMPLEMENTED)");
    if (t == 80) { /* GLOBAL_REQUEST */
      int n, want;
      r_str(&r, &n);
      want = r_byte(&r);
      if (want) {
        u8 f = 82;
        if (send_pkt(&f, 1)) return -1;
      }
      continue;
    }
    if (t == 20 && S.up) return fail("o servidor pediu nova troca de chaves (nao suportado)");
    return t;
  }
}

/* ---------- chave do usuario ---------- */
static int key_file(char* out) {
  char p[260];
  int i;
  const char drives[3] = { 0, 'D', 'U' };
  if (ssh_key_path[0]) {
    strcpy(out, ssh_key_path);
    return k_fsize(out) > 0 ? 0 : -1;
  }
  if (git_cfg("sshkey", p, sizeof(p)) && p[0]) {
    strcpy(out, p);
    return k_fsize(out) > 0 ? 0 : -1;
  }
  if (k_getenv("GIT_SSH_KEY", p, sizeof(p)) > 0) {
    strcpy(out, p);
    return k_fsize(out) > 0 ? 0 : -1;
  }
  for (i = 0; i < 3; i++) {
    int d = i ? drives[i] : k_exe_drive();
    if (!d) continue;
    sprintf(out, "%c:\\USER\\DEFAULT\\SSH\\id_ed25519", d);
    if (k_fsize(out) > 0) return 0;
  }
  sprintf(out, "D:\\USER\\DEFAULT\\SSH\\id_ed25519");
  return -1;
}

static void key_dir(char* out) {
  char* s;
  strcpy(out, K.file);
  s = strrchr(out, '\\');
  if (!s) s = strrchr(out, '/');
  if (s) s[1] = 0;
  else out[0] = 0;
}

static int ask_pass(const char* file, char* out, int max) {
  int n = 0, c;
  printf("Senha da chave %s: ", file);
  fflush(stdout);
  for (;;) {
    c = k_getc();
    if (c == '\r' || c == '\n') break;
    if (c == 27 || c < 0) {
      printf("\n");
      return -1;
    }
    if (c == 8 || c == 127) {
      if (n > 0) n--;
      continue;
    }
    if (n < max - 1) out[n++] = (char)c;
  }
  out[n] = 0;
  printf("\n");
  return n;
}

/* Le a chave ed25519 do OpenSSH (openssh-key-v1), pedindo a senha. */
static int key_load(void) {
  char* txt;
  u8* bin;
  int tlen, blen, n, cn, kn, on, pn, sn, tries;
  const u8 *cipher, *kdf, *kopt, *priv, *pub;
  const char* b;
  const char* e;
  struct rd r, o;
  char msg[400];
  if (K.loaded) return 0;
  if (key_file(K.file) != 0) {
    sprintf(msg, "nao achei a chave SSH (%s); use git config --global sshkey D:\\...\\id_ed25519", K.file);
    return fail(msg);
  }
  tlen = k_fsize(K.file);
  txt = (char*)malloc((size_t)tlen + 1);
  bin = (u8*)malloc((size_t)tlen);
  if (!txt || !bin || k_fload(K.file, txt, tlen + 1) != tlen) {
    free(txt);
    free(bin);
    sprintf(msg, "nao li a chave %s", K.file);
    return fail(msg);
  }
  txt[tlen] = 0;
  b = strstr(txt, "-----BEGIN OPENSSH PRIVATE KEY-----");
  e = b ? strstr(b, "-----END OPENSSH PRIVATE KEY-----") : 0;
  if (!b || !e) {
    free(txt);
    free(bin);
    sprintf(msg, "%s nao e uma chave do OpenSSH (BEGIN OPENSSH PRIVATE KEY)", K.file);
    return fail(msg);
  }
  b += 35;
  blen = b64dec(b, (int)(e - b), bin, tlen);
  free(txt);
  if (blen < 15 || memcmp(bin, "openssh-key-v1", 15) != 0) {
    free(bin);
    return fail("chave do OpenSSH ilegivel");
  }
  r.p = bin;
  r.len = blen;
  r.pos = 15;
  r.bad = 0;
  cipher = r_str(&r, &cn);
  kdf = r_str(&r, &kn);
  kopt = r_str(&r, &on);
  n = (int)r_u32(&r);
  pub = r_str(&r, &pn);
  priv = r_str(&r, &sn);
  if (r.bad || n != 1) {
    free(bin);
    return fail("chave do OpenSSH ilegivel (mais de uma chave?)");
  }
  {
    struct rd q;
    int tn, kl;
    const u8* t;
    const u8* kb;
    q.p = pub;
    q.len = pn;
    q.pos = 0;
    q.bad = 0;
    t = r_str(&q, &tn);
    kb = r_str(&q, &kl);
    if (q.bad || tn != 11 || memcmp(t, "ssh-ed25519", 11) != 0 || kl != 32) {
      free(bin);
      sprintf(msg, "a chave %s nao e ed25519 (so ed25519 e aceita)", K.file);
      return fail(msg);
    }
    memcpy(K.pub, kb, 32);
  }
  for (tries = 0; tries < 3; tries++) {
    u8* sec = (u8*)malloc((size_t)sn + 16);
    int ok = 0;
    memcpy(sec, priv, (size_t)sn);
    if (cn == 4 && memcmp(cipher, "none", 4) == 0) {
      ok = 1;
    } else if (cn == 10 && memcmp(cipher, "aes256-ctr", 10) == 0 && kn == 6 && memcmp(kdf, "bcrypt", 6) == 0) {
      struct rd q;
      const u8* salt;
      int sl, rounds, pl;
      char pass[256];
      u8 kiv[48];
      aes_ctx a;
      q.p = kopt;
      q.len = on;
      q.pos = 0;
      q.bad = 0;
      salt = r_str(&q, &sl);
      rounds = (int)r_u32(&q);
      if (q.bad || rounds < 1 || rounds > 1000 || sn % 16) {
        free(sec);
        free(bin);
        return fail("opcoes do bcrypt da chave ilegiveis");
      }
      if (tries == 0 && k_getenv("GIT_SSH_PASSPHRASE", pass, sizeof(pass)) > 0) pl = (int)strlen(pass);
      else pl = ask_pass(K.file, pass, sizeof(pass));
      if (pl < 0) {
        free(sec);
        free(bin);
        return fail("cancelado");
      }
      printf("abrindo a chave (bcrypt, %d rodadas)...\n", rounds);
      bcrypt_pbkdf(pass, pl, salt, sl, kiv, 48, rounds);
      memset(pass, 0, sizeof(pass));
      aes_init(&a, kiv, 256);
      aes_ctr(&a, kiv + 32, sec, sec, sn);
      memset(kiv, 0, sizeof(kiv));
      memset(&a, 0, sizeof(a));
      ok = 1;
    } else {
      free(sec);
      free(bin);
      sprintf(msg, "cifra da chave nao suportada: %.*s (so none e aes256-ctr)", cn > 40 ? 40 : cn,
              (const char*)cipher);
      return fail(msg);
    }
    if (ok) {
      o.p = sec;
      o.len = sn;
      o.pos = 0;
      o.bad = 0;
      if (r_u32(&o) == r_u32(&o) && !o.bad) {
        int tn, pl2, sl2;
        const u8* t = r_str(&o, &tn);
        const u8* p2 = r_str(&o, &pl2);
        const u8* s2 = r_str(&o, &sl2);
        if (o.bad || tn != 11 || memcmp(t, "ssh-ed25519", 11) != 0 || pl2 != 32 || sl2 != 64 ||
            memcmp(p2, K.pub, 32) != 0) {
          memset(sec, 0, (size_t)sn);
          free(sec);
          free(bin);
          return fail("parte privada da chave ilegivel");
        }
        memcpy(K.seed, s2, 32);
        memset(sec, 0, (size_t)sn);
        free(sec);
        free(bin);
        /* confere: a publica sai da semente? */
        {
          u8 chk[32];
          ed25519_pub(chk, K.seed);
          if (memcmp(chk, K.pub, 32) != 0) return fail("a chave privada nao bate com a publica");
        }
        K.loaded = 1;
        return 0;
      }
    }
    memset(sec, 0, (size_t)sn);
    free(sec);
    if (cn == 4) break;
    printf("senha errada\n");
  }
  free(bin);
  return fail("senha da chave errada");
}

/* ---------- known_hosts ---------- */
/* 0 = conhecido e igual; 1 = desconhecido; -1 = MUDOU */
static int host_check(const char* host, int port, const u8* blob, int n) {
  char path[300], name[200], b64[200];
  char* t;
  int len, i = 0, nl, found = 0;
  key_dir(path);
  strcat(path, "known_hosts");
  if (port == SSH_PORT) strcpy(name, host);
  else sprintf(name, "[%s]:%d", host, port);
  nl = (int)strlen(name);
  b64enc(blob, n, b64, 1);
  len = k_fsize(path);
  if (len > 0 && (t = (char*)malloc((size_t)len + 1)) != 0) {
    if (k_fload(path, t, len + 1) == len) {
      t[len] = 0;
      while (i < len) {
        int e = i, h, k, ty, te;
        while (e < len && t[e] != '\n') e++;
        /* hosts separados por virgula, espaco, tipo, espaco, chave */
        h = i;
        while (h < e && t[h] != ' ' && t[h] != '\t') h++;
        {
          int a = i, match = 0;
          while (a < h) {
            int z = a;
            while (z < h && t[z] != ',') z++;
            if (z - a == nl && memcmp(t + a, name, (size_t)nl) == 0) match = 1;
            a = z + 1;
          }
          ty = h;
          while (ty < e && (t[ty] == ' ' || t[ty] == '\t')) ty++;
          te = ty;
          while (te < e && t[te] != ' ' && t[te] != '\t') te++;
          k = te;
          while (k < e && (t[k] == ' ' || t[k] == '\t')) k++;
          if (match && t[i] != '#' && te - ty == 11 && memcmp(t + ty, "ssh-ed25519", 11) == 0) {
            int ke = k, bl = (int)strlen(b64);
            while (ke < e && t[ke] != ' ' && t[ke] != '\t' && t[ke] != '\r') ke++;
            found = (ke - k == bl && memcmp(t + k, b64, (size_t)bl) == 0) ? 2 : (found ? found : 1);
          }
        }
        i = e + 1;
      }
    }
    free(t);
  }
  if (found == 2) return 0;
  if (found == 1) return -1;
  /* o github.com sem known_hosts: a chave publicada */
  if (port == SSH_PORT && strcmp(host, "github.com") == 0) return strcmp(b64, gh_hostkey) == 0 ? 0 : -1;
  return 1;
}

static void host_save(const char* host, int port, const u8* blob, int n) {
  char path[300], line[400], b64[200];
  char* t;
  int len;
  key_dir(path);
  strcat(path, "known_hosts");
  b64enc(blob, n, b64, 1);
  if (port == SSH_PORT) sprintf(line, "%s ssh-ed25519 %s\n", host, b64);
  else sprintf(line, "[%s]:%d ssh-ed25519 %s\n", host, port, b64);
  len = k_fsize(path);
  if (len < 0) len = 0;
  t = (char*)malloc((size_t)len + strlen(line) + 2);
  if (!t) return;
  if (len > 0 && k_fload(path, t, len + 1) != len) len = 0;
  if (len > 0 && t[len - 1] != '\n') t[len++] = '\n';
  memcpy(t + len, line, strlen(line));
  len += (int)strlen(line);
  if (k_fsave(path, t, len) != 0) printf("aviso: nao gravei %s\n", path);
  free(t);
}

/* ---------- troca de chaves ---------- */
static const char* KEX_ALGS = "curve25519-sha256,curve25519-sha256@libssh.org,kex-strict-c-v00@openssh.com";
static const char* CIPHERS = "chacha20-poly1305@openssh.com,aes256-ctr,aes128-ctr";

/* primeiro algoritmo nosso que o servidor tambem tem */
static int choose(const char* ours, const u8* theirs, int tn, char* out) {
  const char* s = ours;
  while (*s) {
    const char* e = strchr(s, ',');
    int n = e ? (int)(e - s) : (int)strlen(s);
    char a[64];
    if (n < (int)sizeof(a)) {
      memcpy(a, s, (size_t)n);
      a[n] = 0;
      if (in_list(theirs, tn, a)) {
        strcpy(out, a);
        return 0;
      }
    }
    s += n;
    if (*s == ',') s++;
  }
  out[0] = 0;
  return -1;
}

/* K1 = HASH(K || H || letra || session_id), estendido ate n bytes */
static void derive(const struct buf* kmp, const u8 h[32], char letter, u8* out, int n) {
  u8 blk[96];
  sha256_ctx c;
  int got = 0;
  sha256_init(&c);
  sha256_update(&c, kmp->p, kmp->len);
  sha256_update(&c, h, 32);
  sha256_update(&c, &letter, 1);
  sha256_update(&c, S.sid, 32);
  sha256_final(&c, blk);
  got = 32;
  while (got < n && got < 96) {
    sha256_init(&c);
    sha256_update(&c, kmp->p, kmp->len);
    sha256_update(&c, h, 32);
    sha256_update(&c, blk, got);
    sha256_final(&c, blk + got);
    got += 32;
  }
  memcpy(out, blk, (size_t)n);
  memset(blk, 0, sizeof(blk));
}

static int cipher_id(const char* name, int* keylen) {
  if (strcmp(name, "chacha20-poly1305@openssh.com") == 0) {
    *keylen = 64;
    return C_CHACHA;
  }
  *keylen = strcmp(name, "aes256-ctr") == 0 ? 32 : 16;
  return C_AES;
}

static int kex(void) {
  char vline[256], ciph_cs[64], ciph_sc[64], kx[64], hk[64], mac_cs[64], mac_sc[64];
  const char* vc = "SSH-2.0-SODOS_git";
  struct buf ic, hb, kmp;
  const u8 *is, *ks, *qs, *sg;
  int isn, ksn, qsn, sgn, t, strict, i, n, follows;
  u8 xpriv[32], xpub[32], shared[32], h[32];
  struct rd r;
  /* versao */
  sprintf(vline, "%s\r\n", vc);
  if (net_send((const u8*)vline, (int)strlen(vline))) return -1;
  for (;;) {
    int l = 0;
    for (;;) {
      if (net_fill(1)) return -1;
      if (rb[rpos] == '\n') {
        rpos++;
        break;
      }
      if (l < (int)sizeof(vline) - 1) vline[l++] = (char)rb[rpos];
      rpos++;
    }
    if (l && vline[l - 1] == '\r') l--;
    vline[l] = 0;
    if (strncmp(vline, "SSH-", 4) == 0) break;
  }
  if (strncmp(vline, "SSH-2.0-", 8) != 0 && strncmp(vline, "SSH-1.99-", 9) != 0) return fail("o servidor nao fala SSH-2");
  /* KEXINIT */
  memset(&ic, 0, sizeof(ic));
  b_byte(&ic, 20);
  b_need(&ic, 16);
  tls_random(ic.p + ic.len, 16);
  ic.len += 16;
  b_cstr(&ic, KEX_ALGS);
  b_cstr(&ic, "ssh-ed25519");
  b_cstr(&ic, CIPHERS);
  b_cstr(&ic, CIPHERS);
  b_cstr(&ic, "hmac-sha2-256");
  b_cstr(&ic, "hmac-sha2-256");
  b_cstr(&ic, "none");
  b_cstr(&ic, "none");
  b_cstr(&ic, "");
  b_cstr(&ic, "");
  b_byte(&ic, 0);
  b_u32(&ic, 0);
  if (send_pkt(ic.p, ic.len)) goto bad;
  t = recv_msg();
  if (t != 20) {
    if (t >= 0) fail("o servidor nao mandou o KEXINIT");
    goto bad;
  }
  is = (const u8*)malloc((size_t)pklen);
  memcpy((u8*)is, pk, (size_t)pklen);
  isn = pklen;
  {
    const u8* l[10];
    int ln[10];
    r.p = is;
    r.len = isn;
    r.pos = 17;
    r.bad = 0;
    for (i = 0; i < 10; i++) l[i] = r_str(&r, &ln[i]);
    follows = r_byte(&r);
    if (r.bad) {
      fail("KEXINIT ilegivel");
      goto bad2;
    }
    strict = in_list(l[0], ln[0], "kex-strict-s-v00@openssh.com");
    if (choose("curve25519-sha256,curve25519-sha256@libssh.org", l[0], ln[0], kx) ||
        choose("ssh-ed25519", l[1], ln[1], hk)) {
      fail("o servidor nao aceita curve25519 + ssh-ed25519");
      goto bad2;
    }
    if (choose(CIPHERS, l[2], ln[2], ciph_cs) || choose(CIPHERS, l[3], ln[3], ciph_sc)) {
      fail("nenhuma cifra em comum (chacha20-poly1305, aes-ctr)");
      goto bad2;
    }
    mac_cs[0] = mac_sc[0] = 0;
    if ((strncmp(ciph_cs, "aes", 3) == 0 && choose("hmac-sha2-256", l[4], ln[4], mac_cs)) ||
        (strncmp(ciph_sc, "aes", 3) == 0 && choose("hmac-sha2-256", l[5], ln[5], mac_sc))) {
      fail("o servidor nao aceita hmac-sha2-256");
      goto bad2;
    }
    if (!in_list(l[6], ln[6], "none") || !in_list(l[7], ln[7], "none")) {
      fail("o servidor exige compressao");
      goto bad2;
    }
    /* o servidor chutou um pacote de troca que nao vai ser usado */
    if (follows) {
      int a = 0;
      while (a < ln[0] && l[0][a] != ',') a++;
      if (a != (int)strlen(kx) || memcmp(l[0], kx, (size_t)a) != 0) {
        if (recv_pkt()) goto bad2;
      }
    }
  }
  /* ECDH */
  tls_random(xpriv, 32);
  x25519_base(xpub, xpriv);
  {
    struct buf e;
    memset(&e, 0, sizeof(e));
    b_byte(&e, 30);
    b_str(&e, xpub, 32);
    if (send_buf(&e)) goto bad2;
  }
  t = recv_msg();
  if (t != 31) {
    if (t >= 0) fail("o servidor nao mandou o KEX_ECDH_REPLY");
    goto bad2;
  }
  r.p = pk;
  r.len = pklen;
  r.pos = 1;
  r.bad = 0;
  ks = r_str(&r, &ksn);
  qs = r_str(&r, &qsn);
  sg = r_str(&r, &sgn);
  if (r.bad || qsn != 32) {
    fail("KEX_ECDH_REPLY ilegivel");
    goto bad2;
  }
  x25519(shared, xpriv, qs);
  memset(xpriv, 0, 32);
  for (i = 0, n = 0; i < 32; i++) n |= shared[i];
  if (!n) {
    fail("chave efemera do servidor invalida");
    goto bad2;
  }
  memset(&kmp, 0, sizeof(kmp));
  b_mpint(&kmp, shared, 32);
  memset(shared, 0, 32);
  /* H */
  memset(&hb, 0, sizeof(hb));
  b_cstr(&hb, vc);
  b_cstr(&hb, vline);
  b_str(&hb, ic.p, ic.len);
  b_str(&hb, is, isn);
  b_str(&hb, ks, ksn);
  b_str(&hb, xpub, 32);
  b_str(&hb, qs, 32);
  b_add(&hb, kmp.p, kmp.len);
  sha256(hb.p, hb.len, h);
  free(hb.p);
  /* chave do servidor e a assinatura dele sobre H */
  {
    struct rd q;
    const u8 *kt, *kp, *st, *sv;
    int ktn, kpn, stn, svn, hc;
    char fp[64];
    u8 blob[64];
    int bn = ksn < 64 ? ksn : 64;
    q.p = ks;
    q.len = ksn;
    q.pos = 0;
    q.bad = 0;
    kt = r_str(&q, &ktn);
    kp = r_str(&q, &kpn);
    if (q.bad || ktn != 11 || memcmp(kt, "ssh-ed25519", 11) != 0 || kpn != 32) {
      fail("chave do servidor nao e ssh-ed25519");
      goto bad3;
    }
    q.p = sg;
    q.len = sgn;
    q.pos = 0;
    q.bad = 0;
    st = r_str(&q, &stn);
    sv = r_str(&q, &svn);
    if (q.bad || stn != 11 || memcmp(st, "ssh-ed25519", 11) != 0 || svn != 64 || ed25519_verify(sv, h, 32, kp) != 0) {
      fail("a assinatura do servidor nao confere (troca de chaves)");
      goto bad3;
    }
    memcpy(blob, ks, (size_t)bn);
    fingerprint(blob, bn, fp);
    hc = host_check(S.host, S.port, blob, bn);
    if (hc < 0) {
      char m[300];
      sprintf(m, "A CHAVE DO SERVIDOR %s MUDOU (agora %s). Pode ser um ataque; se a troca foi legitima, "
                 "apague a linha dele no known_hosts",
              S.host, fp);
      fail(m);
      goto bad3;
    }
    if (hc == 1) {
      printf("servidor novo: %s, chave ED25519 %s (gravada no known_hosts)\n", S.host, fp);
      host_save(S.host, S.port, blob, bn);
    }
  }
  memcpy(S.sid, h, 32);
  /* NEWKEYS */
  {
    u8 nk = 21;
    if (send_pkt(&nk, 1)) goto bad3;
    if (strict) S.seq_out = 0;
  }
  t = recv_msg();
  if (t != 21) {
    if (t >= 0) fail("o servidor nao mandou o NEWKEYS");
    goto bad3;
  }
  if (strict) S.seq_in = 0;
  {
    int kl_out, kl_in;
    u8 key[64], iv[16];
    S.cout = cipher_id(ciph_cs, &kl_out);
    S.cin = cipher_id(ciph_sc, &kl_in);
    derive(&kmp, h, 'C', key, kl_out);
    if (S.cout == C_CHACHA) memcpy(S.kout, key, 64);
    else {
      aes_init(&S.aout, key, kl_out * 8);
      derive(&kmp, h, 'A', iv, 16);
      memcpy(S.ctr_out, iv, 16);
      derive(&kmp, h, 'E', S.mac_out, 32);
    }
    derive(&kmp, h, 'D', key, kl_in);
    if (S.cin == C_CHACHA) memcpy(S.kin, key, 64);
    else {
      aes_init(&S.ain, key, kl_in * 8);
      derive(&kmp, h, 'B', iv, 16);
      memcpy(S.ctr_in, iv, 16);
      derive(&kmp, h, 'F', S.mac_in, 32);
    }
    memset(key, 0, sizeof(key));
  }
  memset(kmp.p, 0, (size_t)kmp.len);
  free(kmp.p);
  free((void*)is);
  free(ic.p);
  return 0;
bad3:
  memset(kmp.p, 0, (size_t)kmp.len);
  free(kmp.p);
bad2:
  free((void*)is);
bad:
  free(ic.p);
  return -1;
}

/* ---------- login ---------- */
static int auth(void) {
  struct buf b, sig;
  u8 s[64];
  int t;
  char fp[64];
  u8 blob[51];
  /* blob da chave publica: string "ssh-ed25519", string pub */
  put32(blob, 11);
  memcpy(blob + 4, "ssh-ed25519", 11);
  put32(blob + 15, 32);
  memcpy(blob + 19, K.pub, 32);
  memset(&b, 0, sizeof(b));
  b_byte(&b, 5);
  b_cstr(&b, "ssh-userauth");
  if (send_buf(&b)) return -1;
  for (;;) {
    t = recv_msg();
    if (t < 0) return -1;
    if (t == 7) continue; /* EXT_INFO */
    if (t == 6) break;
    return fail("o servidor recusou o ssh-userauth");
  }
  /* o que e assinado: session_id + o pedido */
  memset(&sig, 0, sizeof(sig));
  b_str(&sig, S.sid, 32);
  b_byte(&sig, 50);
  b_cstr(&sig, S.user);
  b_cstr(&sig, "ssh-connection");
  b_cstr(&sig, "publickey");
  b_byte(&sig, 1);
  b_cstr(&sig, "ssh-ed25519");
  b_str(&sig, blob, 51);
  ed25519_sign(s, sig.p, sig.len, K.seed, K.pub);
  memset(&b, 0, sizeof(b));
  b_add(&b, sig.p + 36, sig.len - 36);
  free(sig.p);
  {
    struct buf sb;
    memset(&sb, 0, sizeof(sb));
    b_cstr(&sb, "ssh-ed25519");
    b_str(&sb, s, 64);
    b_str(&b, sb.p, sb.len);
    free(sb.p);
  }
  if (send_buf(&b)) return -1;
  for (;;) {
    t = recv_msg();
    if (t < 0) return -1;
    if (t == 7) continue;
    if (t == 53) { /* USERAUTH_BANNER */
      struct rd r;
      int n;
      const u8* m;
      r.p = pk;
      r.len = pklen;
      r.pos = 1;
      r.bad = 0;
      m = r_str(&r, &n);
      if (!r.bad && n) printf("%.*s", n, (const char*)m);
      continue;
    }
    if (t == 52) return 0;
    if (t == 51) {
      char m[700];
      fingerprint(blob, 51, fp);
      sprintf(m, "o servidor recusou a chave %s (ED25519 %s) para o usuario %s.\n"
                 "  Ela esta cadastrada? No GitHub: Settings > SSH and GPG keys",
              K.file, fp, S.user);
      return fail(m);
    }
    return fail("resposta inesperada no login");
  }
}

/* ---------- canal ---------- */
static void out_add(const u8* d, int n) {
  if (S.olen + n + 1 > S.ocap) {
    int nc = S.ocap ? S.ocap : 65536;
    while (nc < S.olen + n + 1) nc *= 2;
    S.out = (char*)realloc(S.out, (size_t)nc);
    S.ocap = nc;
  }
  memcpy(S.out + S.olen, d, (size_t)n);
  S.olen += n;
  S.out[S.olen] = 0;
  if (S.olen - S.shown >= 256 * 1024) {
    S.shown = S.olen;
    printf("\r  recebidos %d KB", S.olen / 1024);
    fflush(stdout);
  }
}

static int win_used(int n) {
  S.ch_used += (u32)n;
  if (S.ch_used >= LWIN / 2) {
    struct buf b;
    memset(&b, 0, sizeof(b));
    b_byte(&b, 93);
    b_u32(&b, S.ch_remote);
    b_u32(&b, S.ch_used);
    S.ch_used = 0;
    return send_buf(&b);
  }
  return 0;
}

static void err_add(const u8* d, int n) {
  int have = (int)strlen(S.errtxt), i;
  /* mostra na tela como o git (a saida de erro do servidor) */
  printf("%.*s", n, (const char*)d);
  if (n && d[n - 1] != '\n') printf("\n");
  for (i = 0; i < n; i++) {
    if (have >= (int)sizeof(S.errtxt) - 1) {
      memmove(S.errtxt, S.errtxt + 100, (size_t)have - 100 + 1);
      have -= 100;
    }
    if (d[i] != '\r') S.errtxt[have++] = (char)d[i];
  }
  S.errtxt[have] = 0;
}

/* uma mensagem do canal; devolve o tipo ou -1 */
static int ch_pump(void) {
  struct rd r;
  int t = recv_msg(), n;
  const u8* s;
  if (t < 0) return -1;
  r.p = pk;
  r.len = pklen;
  r.pos = 1;
  r.bad = 0;
  switch (t) {
    case 91: /* OPEN_CONFIRMATION */
      r_u32(&r);
      S.ch_remote = r_u32(&r);
      S.ch_rwin = r_u32(&r);
      S.ch_rmax = r_u32(&r);
      S.ch_open = 1;
      break;
    case 92: { /* OPEN_FAILURE */
      char m[300];
      r_u32(&r);
      r_u32(&r);
      s = r_str(&r, &n);
      sprintf(m, "o servidor nao abriu o canal: %.*s", n > 200 ? 200 : n, (const char*)s);
      return fail(m);
    }
    case 93:
      r_u32(&r);
      S.ch_rwin += r_u32(&r);
      break;
    case 94:
      r_u32(&r);
      s = r_str(&r, &n);
      if (r.bad) return fail("CHANNEL_DATA ilegivel");
      out_add(s, n);
      if (win_used(n)) return -1;
      break;
    case 95:
      r_u32(&r);
      r_u32(&r);
      s = r_str(&r, &n);
      if (r.bad) return fail("CHANNEL_EXTENDED_DATA ilegivel");
      err_add(s, n);
      if (win_used(n)) return -1;
      break;
    case 96:
      S.ch_eof = 1;
      break;
    case 97:
      S.ch_closed = 1;
      if (!S.ch_sent_close) {
        struct buf b;
        memset(&b, 0, sizeof(b));
        b_byte(&b, 97);
        b_u32(&b, S.ch_remote);
        S.ch_sent_close = 1;
        if (send_buf(&b)) return -1;
      }
      break;
    case 98: { /* CHANNEL_REQUEST: exit-status, keepalive... */
      int want;
      r_u32(&r);
      s = r_str(&r, &n);
      want = r_byte(&r);
      if (n == 11 && memcmp(s, "exit-status", 11) == 0) S.ch_exit = (int)r_u32(&r);
      if (want) {
        struct buf b;
        memset(&b, 0, sizeof(b));
        b_byte(&b, 100);
        b_u32(&b, S.ch_remote);
        if (send_buf(&b)) return -1;
      }
      break;
    }
    case 99:
      S.ch_reply = 1;
      break;
    case 100:
      S.ch_reply = 2;
      break;
    default:
      break;
  }
  return t;
}

static int ch_send(const u8* d, int n, int progress) {
  int sent = 0, shown = 0;
  while (sent < n) {
    struct buf b;
    int k = n - sent;
    while (S.ch_rwin == 0) {
      if (S.ch_closed || S.ch_eof) return fail("o servidor fechou o canal antes do fim do pedido");
      if (ch_pump() < 0) return -1;
    }
    if (k > (int)S.ch_rwin) k = (int)S.ch_rwin;
    if (k > (int)S.ch_rmax - 64 && S.ch_rmax > 1024) k = (int)S.ch_rmax - 64;
    if (k > 32000) k = 32000;
    memset(&b, 0, sizeof(b));
    b_byte(&b, 94);
    b_u32(&b, S.ch_remote);
    b_str(&b, d + sent, k);
    if (send_buf(&b)) return -1;
    S.ch_rwin -= (u32)k;
    sent += k;
    if (progress && n > 512 * 1024 && sent - shown >= 256 * 1024) {
      shown = sent;
      printf("\r  enviados %d KB", sent / 1024);
      fflush(stdout);
    }
  }
  if (shown) printf("\r  enviados %d KB\n", n / 1024);
  return 0;
}

static int ch_simple(int type) {
  struct buf b;
  memset(&b, 0, sizeof(b));
  b_byte(&b, type);
  b_u32(&b, S.ch_remote);
  return send_buf(&b);
}

/* abre um canal e roda o comando */
static int ch_exec(const char* cmd) {
  struct buf b;
  S.ch_local++;
  S.ch_open = S.ch_eof = S.ch_closed = S.ch_sent_close = S.ch_reply = 0;
  S.ch_exit = -1;
  S.ch_used = 0;
  S.olen = 0;
  S.shown = 0;
  S.errtxt[0] = 0;
  memset(&b, 0, sizeof(b));
  b_byte(&b, 90);
  b_cstr(&b, "session");
  b_u32(&b, S.ch_local);
  b_u32(&b, LWIN);
  b_u32(&b, LMAXPKT);
  if (send_buf(&b)) return -1;
  while (!S.ch_open)
    if (ch_pump() < 0) return -1;
  memset(&b, 0, sizeof(b));
  b_byte(&b, 98);
  b_u32(&b, S.ch_remote);
  b_cstr(&b, "exec");
  b_byte(&b, 1);
  b_cstr(&b, cmd);
  if (send_buf(&b)) return -1;
  while (!S.ch_reply) {
    if (S.ch_closed) break;
    if (ch_pump() < 0) return -1;
  }
  if (S.ch_reply != 1) {
    char m[400];
    sprintf(m, "o servidor recusou o comando %s%s%s", cmd, S.errtxt[0] ? ": " : "", S.errtxt);
    return fail(m);
  }
  return 0;
}

/* espera o servidor fechar o canal */
static int ch_finish(void) {
  while (!S.ch_closed)
    if (ch_pump() < 0) return -1;
  if (S.shown) printf("\r  recebidos %d KB\n", S.olen / 1024);
  return 0;
}

/* fim das refs (posicao depois do 0000) ou -1 se ainda falta */
static int adv_end(const char* b, int len) {
  int p = 0;
  while (p + 4 <= len) {
    int n = 0, i;
    for (i = 0; i < 4; i++) {
      int c = (unsigned char)b[p + i], v;
      if (c >= '0' && c <= '9') v = c - '0';
      else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
      else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
      else return -2;
      n = n * 16 + v;
    }
    if (n == 0) return p + 4;
    if (n < 4) return -2;
    p += n;
  }
  return -1;
}

/* le as refs; devolve o tamanho delas em S.out */
static int read_adv(void) {
  for (;;) {
    int e = adv_end(S.out ? S.out : "", S.olen);
    if (e >= 0) return e;
    if (e == -2) return fail("resposta do servidor nao e do protocolo do git");
    if (S.ch_closed || S.ch_eof) {
      char m[440];
      int l = (int)strlen(S.errtxt);
      while (l > 0 && (S.errtxt[l - 1] == '\n' || S.errtxt[l - 1] == ' ')) S.errtxt[--l] = 0;
      sprintf(m, "%s", l ? S.errtxt : "o servidor fechou sem mandar as refs");
      return fail(m);
    }
    if (ch_pump() < 0) return -1;
  }
}

/* ---------- URL ---------- */
static int low(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

static int ci_pre(const char* s, const char* p) {
  while (*p)
    if (low((unsigned char)*s++) != low((unsigned char)*p++)) return 0;
  return 1;
}

int ssh_url(const char* url) {
  const char* c;
  const char* sl;
  if (ci_pre(url, "ssh://") || ci_pre(url, "git+ssh://") || ci_pre(url, "ssh+git://")) return 1;
  if (strstr(url, "://")) return 0;
  /* scp: [usuario@]servidor:caminho (D:\... e um disco, nao um servidor) */
  c = strchr(url, ':');
  if (!c || c - url < 2) return 0;
  sl = strchr(url, '/');
  if (sl && sl < c) return 0;
  if (strchr(url, '\\')) return 0;
  return 1;
}

static int url_split(const char* url, char* user, char* host, int* port, char* path) {
  const char* p;
  const char* at;
  const char* end;
  int n;
  strcpy(user, "git");
  *port = SSH_PORT;
  if (strstr(url, "://")) {
    p = strstr(url, "://") + 3;
    end = strchr(p, '/');
    if (!end) return -1;
    at = memchr(p, '@', (size_t)(end - p));
    if (at) {
      n = (int)(at - p);
      if (n > 63) n = 63;
      memcpy(user, p, (size_t)n);
      user[n] = 0;
      p = at + 1;
    }
    n = 0;
    while (p < end && *p != ':' && n < 127) host[n++] = *p++;
    host[n] = 0;
    if (*p == ':') *port = atoi(p + 1);
    strncpy(path, end, 299);
    path[299] = 0;
  } else {
    const char* c = strchr(url, ':');
    at = memchr(url, '@', (size_t)(c - url));
    p = url;
    if (at) {
      n = (int)(at - url);
      if (n > 63) n = 63;
      memcpy(user, url, (size_t)n);
      user[n] = 0;
      p = at + 1;
    }
    n = (int)(c - p);
    if (n > 127) n = 127;
    memcpy(host, p, (size_t)n);
    host[n] = 0;
    strncpy(path, c + 1, 299);
    path[299] = 0;
  }
  if (!host[0] || !path[0] || *port <= 0) return -1;
  return 0;
}

/* ---------- conexao ---------- */
void ssh_close(void) {
  if (S.up) {
    char* keep = serr; /* um erro aqui nao apaga o motivo de fechar */
    struct buf b;
    memset(&b, 0, sizeof(b));
    b_byte(&b, 1);
    b_u32(&b, 11);
    b_cstr(&b, "fim");
    b_cstr(&b, "");
    serr = 0;
    S.up = 0;
    send_buf(&b);
    serr = keep;
    k_tcp_close();
  }
  S.up = 0;
}

static int connect_ssh(const char* user, const char* host, int port) {
  static int at;
  ssh_close();
  /* a chave primeiro: a senha pode demorar, e o servidor nao espera */
  if (key_load()) return -1;
  free(S.out);
  memset(&S, 0, sizeof(S));
  strcpy(S.user, user);
  strcpy(S.host, host);
  S.port = port;
  rlen = rpos = 0;
  printf("conectando em %s (ssh)\n", host);
  if (k_tcp_connect(host, port) != 0) {
    char m[200];
    sprintf(m, "nao conectou em %s:%d", host, port);
    return fail(m);
  }
  if (kex() || auth()) {
    k_tcp_close();
    S.up = 0;
    return -1;
  }
  S.up = 1;
  if (!at) {
    at = 1;
    atexit(ssh_close);
  }
  return 0;
}

static const char* SUF[4] = { "/info/refs?service=git-upload-pack", "/info/refs?service=git-receive-pack",
                              "/git-upload-pack", "/git-receive-pack" };

int ssh_req(const char* url, const char* body, int blen, char** out, int* olen, char* err) {
  char base[400], user[64], host[128], path[300], cmd[700];
  int i, n, k, s = -1, adv, e;
  const char* svc;
  serr = err;
  *out = 0;
  *olen = 0;
  n = (int)strlen(url);
  for (i = 0; i < 4; i++) {
    k = (int)strlen(SUF[i]);
    if (n > k && strcmp(url + n - k, SUF[i]) == 0) {
      s = i;
      break;
    }
  }
  if (s < 0 || n - k >= (int)sizeof(base)) return fail("pedido de ssh desconhecido");
  memcpy(base, url, (size_t)(n - k));
  base[n - k] = 0;
  if (url_split(base, user, host, &i, path) != 0) {
    sprintf(err, "url de ssh invalida: %s", base);
    return -1;
  }
  adv = s < 2;
  svc = (s & 1) ? "git-receive-pack" : "git-upload-pack";
  if (!S.up || strcmp(S.host, host) != 0 || strcmp(S.user, user) != 0 || S.port != i) {
    if (connect_ssh(user, host, i)) return -1;
  }
  /* git-upload-pack 'dono/projeto.git' (aspas simples, ' vira '\'') */
  sprintf(cmd, "%s '", svc);
  k = (int)strlen(cmd);
  for (i = 0; path[i] && k < (int)sizeof(cmd) - 8; i++) {
    if (path[i] == '\'' || path[i] == '!') {
      cmd[k++] = '\'';
      cmd[k++] = '\\';
      cmd[k++] = path[i];
      cmd[k++] = '\'';
    } else {
      cmd[k++] = path[i];
    }
  }
  cmd[k++] = '\'';
  cmd[k] = 0;
  if (ch_exec(cmd)) {
    ssh_close();
    return -1;
  }
  e = read_adv();
  if (e < 0) {
    ssh_close();
    return -1;
  }
  if (adv) {
    /* so as refs: copia e encerra o servico (0000 = nada a pedir) */
    *out = (char*)malloc((size_t)e + 1);
    memcpy(*out, S.out, (size_t)e);
    (*out)[e] = 0;
    *olen = e;
    if (ch_send((const u8*)"0000", 4, 0) || ch_simple(96) || ch_finish()) {
      free(*out);
      *out = 0;
      ssh_close();
      return -1;
    }
    return 200;
  }
  /* o pedido; o que vier depois das refs e a resposta */
  S.shown = S.olen;
  if (ch_send((const u8*)body, blen, 1) || ch_simple(96) || ch_finish()) {
    ssh_close();
    return -1;
  }
  n = S.olen - e;
  if (n <= 0 && S.ch_exit != 0) {
    int l = (int)strlen(S.errtxt);
    while (l > 0 && (S.errtxt[l - 1] == '\n' || S.errtxt[l - 1] == ' ')) S.errtxt[--l] = 0;
    sprintf(err, "%s falhou (saida %d)%s%s", svc, S.ch_exit, l ? ": " : "", S.errtxt);
    return -1;
  }
  *out = (char*)malloc((size_t)(n > 0 ? n : 0) + 1);
  if (n > 0) memcpy(*out, S.out + e, (size_t)n);
  else n = 0;
  (*out)[n] = 0;
  *olen = n;
  return 200;
}

/* git ssh-test [usuario@servidor]: autoteste, chave, conexao e login */
int ssh_test(const char* who, char* err) {
  char user[64], host[128], path[300], spec[300];
  int port, t;
  serr = err;
  t = sshcrypt_selftest();
  if (t) {
    sprintf(err, "autoteste da criptografia falhou (%d)", t);
    return -1;
  }
  printf("autoteste da criptografia: ok\n");
  if (!who || !who[0]) who = "git@github.com";
  if (strstr(who, "://")) sprintf(spec, "%s/x", who);
  else if (strchr(who, ':')) strcpy(spec, who);
  else sprintf(spec, "%s:x", who);
  if (url_split(spec, user, host, &port, path) != 0) {
    sprintf(err, "servidor invalido: %s", who);
    return -1;
  }
  if (connect_ssh(user, host, port)) return -1;
  {
    char fp[64];
    u8 blob[51];
    put32(blob, 11);
    memcpy(blob + 4, "ssh-ed25519", 11);
    put32(blob + 15, 32);
    memcpy(blob + 19, K.pub, 32);
    fingerprint(blob, 51, fp);
    printf("login aceito: %s@%s com a chave %s (ED25519 %s)\n", user, host, K.file, fp);
  }
  ssh_close();
  return 0;
}
