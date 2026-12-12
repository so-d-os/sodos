/* Simulacao local do net/iwl.c: firmware e AP de mentira no lugar da placa.
 * Rodar (WSL): tools/iwlsim/run.sh [asan]
 * Exercita iwl_connect (auth, assoc, WPA2) e o caminho de dados com os
 * aneis de verdade do driver. Nao testa o formato que o firmware real
 * exige (isso veio do fonte do Linux), so a logica do driver. */
#include "iwl_sim.c"

int printf(const char*, ...);
typedef struct _IO_FILE FILE;
int fprintf(FILE*, const char*, ...);
FILE* fopen(const char*, const char*);
int fputs(const char*, FILE*);
int fclose(FILE*);
unsigned long fwrite(const void*, unsigned long, unsigned long, FILE*);
int snprintf(char*, unsigned long, const char*, ...);
void* calloc(unsigned long, unsigned long);
void* memcpy(void*, const void*, unsigned long);
void* memset(void*, int, unsigned long);
int memcmp(const void*, const void*, unsigned long);
unsigned long strlen(const char*);
char* strstr(const char*, const char*);

static FILE* slog;
static const char* tname = "?";
static int fails, checks;
#define CHECK(c, msg) do { checks++; if (!(c)) { fails++; printf("  FALHA [%s] %s (linha %d)\n", tname, msg, __LINE__); \
  if (slog) fprintf(slog, "### FALHA: %s (linha %d)\n", msg, __LINE__); } } while (0)

/* ---------- o que o kernel daria ---------- */
static int tela_bol = 1;
void serial_puts(const char* s) { if (slog) fputs(s, slog); }
void puts_k(const char* s) {
  if (!slog) return;
  while (*s) {
    if (tela_bol) fputs("[tela] ", slog);
    tela_bol = 0;
    fwrite(s, 1, 1, slog);
    if (*s == '\n') tela_bol = 1;
    s++;
  }
}
void* umalloc_owned(uint32_t n, uint32_t owner) { (void)owner; return calloc(1, n); }
int file_load(const char* p, char* b, int m) { (void)p; (void)b; (void)m; return -1; }
int file_read_at(const char* p, uint32_t o, char* b, int l) { (void)p; (void)o; (void)b; (void)l; return -1; }
static struct wifi_cfg sim_nets[2];
static int sim_nets_n;
char* strstr(const char*, const char*);
int file_size(const char* p) { return (sim_nets_n > 0 && strstr(p, "D:\\NET\\WIFI.CFG")) ? 100 : -1; }
static int saves;
int file_save(const char* p, const char* d, int n) {
  char nm[128];
  FILE* f;
  (void)p;
  saves++;
  snprintf(nm, sizeof nm, "IWL_%s.LOG", tname);
  f = fopen(nm, "wb");
  if (f) { fwrite(d, 1, (unsigned long)n, f); fclose(f); }
  return 0;
}
static const struct net_link* attached;
static int attach_calls;
void net_attach(const struct net_link* l) { attached = l; attach_calls++; }
static int k_dhcp_rc;
int net_dhcp(void) { return k_dhcp_rc; }
void net_get_addr(uint32_t* ip, uint32_t* mask, uint32_t* gw, uint32_t* dns) {
  *ip = 0xC0A80064u; *mask = 0xFFFFFF00u; *gw = 0xC0A80001u; *dns = 0x08080808u;
}
int net_has_clock(void) { return 1; }
int net_ping(uint32_t ip, uint16_t seq, int size, uint32_t to, uint32_t* rtt, uint8_t* ttl) {
  (void)ip; (void)seq; (void)size; (void)to;
  if (rtt) *rtt = 2;
  if (ttl) *ttl = 64;
  return 0;
}
int pci_mmio_map(uint64_t phys, uint64_t len) { (void)phys; (void)len; return 0; }
int wifi_cfg_load(const char* path, struct wifi_cfg* list, int max) {
  int i;
  (void)path;
  for (i = 0; i < sim_nets_n && i < max; i++) list[i] = sim_nets[i];
  return sim_nets_n ? i : -2;
}
static void sim_step(void);
static uint32_t sim_time;
uint32_t net_ms(void) { sim_time++; sim_step(); return sim_time; }

/* ---------- SHA-1 / HMAC / PRF / AES wrap do lado do AP (independentes do wpa.c) ---------- */
typedef struct { uint32_t h[5]; uint8_t buf[64]; uint64_t len; int n; } h_sha1;
static uint32_t h_rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
static void h_blk(h_sha1* s, const uint8_t* p) {
  uint32_t w[80], a, b, c, d, e, t;
  int i;
  for (i = 0; i < 16; i++)
    w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) | ((uint32_t)p[4 * i + 2] << 8) | p[4 * i + 3];
  for (; i < 80; i++) w[i] = h_rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4];
  for (i = 0; i < 80; i++) {
    uint32_t f, k;
    if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999u; }
    else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
    else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
    else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
    t = h_rol(a, 5) + f + e + k + w[i];
    e = d; d = c; c = h_rol(b, 30); b = a; a = t;
  }
  s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}
static void h_init(h_sha1* s) {
  s->h[0] = 0x67452301u; s->h[1] = 0xEFCDAB89u; s->h[2] = 0x98BADCFEu; s->h[3] = 0x10325476u; s->h[4] = 0xC3D2E1F0u;
  s->len = 0; s->n = 0;
}
static void h_upd(h_sha1* s, const void* v, int n) {
  const uint8_t* p = (const uint8_t*)v;
  s->len += (uint64_t)n;
  while (n--) {
    s->buf[s->n++] = *p++;
    if (s->n == 64) { h_blk(s, s->buf); s->n = 0; }
  }
}
static void h_fin(h_sha1* s, uint8_t out[20]) {
  uint64_t bits = s->len * 8u;
  uint8_t pad = 0x80, z = 0, lb[8];
  int i;
  h_upd(s, &pad, 1);
  while (s->n != 56) h_upd(s, &z, 1);
  for (i = 0; i < 8; i++) lb[i] = (uint8_t)(bits >> (56 - 8 * i));
  h_upd(s, lb, 8);
  for (i = 0; i < 5; i++) {
    out[4 * i] = (uint8_t)(s->h[i] >> 24); out[4 * i + 1] = (uint8_t)(s->h[i] >> 16);
    out[4 * i + 2] = (uint8_t)(s->h[i] >> 8); out[4 * i + 3] = (uint8_t)s->h[i];
  }
}
static void h_hmac(const uint8_t* key, int klen, const uint8_t* m1, int n1, const uint8_t* m2, int n2, uint8_t out[20]) {
  uint8_t k[64], ip[64], op[64], in[20];
  h_sha1 s;
  int i;
  memset(k, 0, 64);
  if (klen > 64) { h_init(&s); h_upd(&s, key, klen); h_fin(&s, k); } else memcpy(k, key, (unsigned long)klen);
  for (i = 0; i < 64; i++) { ip[i] = k[i] ^ 0x36; op[i] = k[i] ^ 0x5C; }
  h_init(&s); h_upd(&s, ip, 64); h_upd(&s, m1, n1); if (n2) h_upd(&s, m2, n2); h_fin(&s, in);
  h_init(&s); h_upd(&s, op, 64); h_upd(&s, in, 20); h_fin(&s, out);
}
static void h_prf(const uint8_t* key, int klen, const char* label, const uint8_t* data, int dlen, uint8_t* out, int olen) {
  uint8_t in[200], d[20];
  int ll = (int)strlen(label), i, got = 0;
  memcpy(in, label, (unsigned long)ll);
  in[ll] = 0;
  memcpy(in + ll + 1, data, (unsigned long)dlen);
  for (i = 0; got < olen; i++) {
    int k;
    in[ll + 1 + dlen] = (uint8_t)i;
    h_hmac(key, klen, in, ll + 1 + dlen + 1, 0, 0, d);
    for (k = 0; k < 20 && got < olen; k++) out[got++] = d[k];
  }
}
/* RFC 3394 */
static int h_wrap(const uint8_t kek[16], const uint8_t* in, int n, uint8_t* out) {
  wpa_aes c;
  uint8_t a[8], b[16], r[40][8];
  int blocks = n / 8, i, j, k;
  wpa_aes_init(&c, kek);
  memset(a, 0xA6, 8);
  for (i = 0; i < blocks; i++) memcpy(r[i], in + 8 * i, 8);
  for (j = 0; j < 6; j++)
    for (i = 0; i < blocks; i++) {
      uint32_t t = (uint32_t)(blocks * j + i + 1);
      memcpy(b, a, 8);
      memcpy(b + 8, r[i], 8);
      { uint8_t o[16]; wpa_aes_enc(&c, b, o); memcpy(b, o, 16); }
      memcpy(a, b, 8);
      for (k = 0; k < 4; k++) a[7 - k] ^= (uint8_t)(t >> (8 * k));
      memcpy(r[i], b + 8, 8);
    }
  memcpy(out, a, 8);
  for (i = 0; i < blocks; i++) memcpy(out + 8 + 8 * i, r[i], 8);
  return n + 8;
}
