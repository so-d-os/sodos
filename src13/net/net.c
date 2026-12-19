/* Pilha minima: NE2000 em polling, ARP, IPv4, UDP (DNS A) e um cliente TCP.
 * Porta em 0x7C000 (magic NET1, connect/send/recv/close) para o curl.asm.
 * Endereco do SLIRP no boot: 10.0.2.15/24, gateway 10.0.2.2, DNS 10.0.2.3.
 * net_dhcp pede outro; net_attach troca a NE2000 por outra placa (WiFi). */
#include <stdint.h>
#include "net.h"
#include "httpd.h"
#include "sched.h"
#include "serial.h"
#include "shell.h"
#include "mm.h"
#include "drives.h"
#include "vt.h"
#include "irq.h"
#include "env.h"
#include "r8125.h"
#include "virtio_net.h"
#include "kthread.h"

#define SLIRP_IP   0x0A00020Fu
#define SLIRP_MASK 0xFFFFFF00u
#define SLIRP_GW   0x0A000202u
#define SLIRP_DNS  0x0A000203u
#define GATE     0x0007C000u
#define NET_MAGIC 0x3154454Eu

#define TXPAGE 0x40
#define PSTART 0x46
/* Fim do anel de recepcao: 0x80 (16 KB, NE2000 classico, ~9 quadros) ou
 * 0xC0 quando a placa tem 32 KB (RTL8029 do QEMU): ne_reset testa. Com ~9
 * quadros o anel enchia em cada rajada e o slirp perdia segmentos. */
static uint8_t ne_pstop = 0x80;
#define PSTOP ne_pstop

#define ST_CLOSED    0
#define ST_SYN_SENT  1
#define ST_EST       2
#define ST_CLOSEWAIT 3

/* errno do Linux, para os soquetes k_sock_* (o kernel nao tem errno.h) */
#define ECONNRESET_K   104
#define ENOTCONN_K     107
#define ETIMEDOUT_K    110
#define ECONNREFUSED_K 111

static inline void outb(uint16_t port, uint8_t v) {
  __asm__ volatile ("outb %0, %1" : : "a"(v), "Nd"(port));
}
static inline uint8_t inb(uint16_t port) {
  uint8_t v;
  __asm__ volatile ("inb %1, %0" : "=a"(v) : "Nd"(port));
  return v;
}
static inline void outw(uint16_t port, uint16_t v) {
  __asm__ volatile ("outw %0, %1" : : "a"(v), "Nd"(port));
}
static inline uint16_t inw(uint16_t port) {
  uint16_t v;
  __asm__ volatile ("inw %1, %0" : "=a"(v) : "Nd"(port));
  return v;
}
static inline void outl(uint16_t port, uint32_t v) {
  __asm__ volatile ("outl %0, %1" : : "a"(v), "Nd"(port));
}
static inline uint32_t inl(uint16_t port) {
  uint32_t v;
  __asm__ volatile ("inl %1, %0" : "=a"(v) : "Nd"(port));
  return v;
}

static void mem_copy(void* dst, const void* src, int n) {
  uint8_t* d = (uint8_t*)dst;
  const uint8_t* s = (const uint8_t*)src;
  int i;
  for (i = 0; i < n; i++) d[i] = s[i];
}

static void mem_set(void* dst, int v, int n) {
  uint8_t* d = (uint8_t*)dst;
  int i;
  for (i = 0; i < n; i++) d[i] = (uint8_t)v;
}

static int mac_eq(const uint8_t* a, const uint8_t* b) {
  int i;
  for (i = 0; i < 6; i++) if (a[i] != b[i]) return 0;
  return 1;
}

static int mac_bcast(const uint8_t* m) {
  int i;
  for (i = 0; i < 6; i++) if (m[i] != 0xFF) return 0;
  return 1;
}

static void wr16(uint8_t* p, uint16_t v) {
  p[0] = (uint8_t)(v >> 8);
  p[1] = (uint8_t)v;
}

static uint16_t rd16(const uint8_t* p) {
  return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static void wr32(uint8_t* p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

static uint32_t rd32(const uint8_t* p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t sum_bytes(uint32_t sum, const uint8_t* p, int n) {
  int i;
  for (i = 0; i + 1 < n; i += 2)
    sum += ((uint32_t)p[i] << 8) | p[i + 1];
  if (n & 1) sum += (uint32_t)p[n - 1] << 8;
  return sum;
}

static uint16_t fold(uint32_t sum) {
  while (sum >> 16)
    sum = (sum & 0xFFFFu) + (sum >> 16);
  return (uint16_t)sum;
}

static uint16_t ip_checksum(const uint8_t* h, int n) {
  return (uint16_t)~fold(sum_bytes(0, h, n));
}

static uint16_t nic_io;
static int nic_ok;
/* Endereco atual: o do SLIRP no boot, o do DHCP depois de net_dhcp. */
static uint32_t our_ip = SLIRP_IP;
static uint32_t our_mask = SLIRP_MASK;
static uint32_t our_gw = SLIRP_GW;
static uint32_t our_dns = SLIRP_DNS;
/* Placa que nao e a NE2000 (o WiFi). Entrega e recebe quadros Ethernet. */
static const struct net_link* nlink;
/* Placa de cabo que nao e a NE2000 (RTL8125 no PC real): net_attach(0)
 * volta para ela em vez de ficar sem rede. */
static const struct net_link* base_link;
static int ne_ok;
static uint8_t ne_mac[6];
static int polling;

/* PIT canal 0 em modo 2, divisor 1193: um estouro por milissegundo. */
static uint32_t ms_now;
static uint16_t pit_prev;
static int pit_ok;

static uint16_t pit_read(void) {
  uint16_t lo;
  uint16_t hi;
  outb(0x43, 0x00);
  lo = inb(0x40);
  hi = inb(0x40);
  return (uint16_t)(lo | (hi << 8));
}

static void time_init(void) {
  int i;
  uint16_t a;
  outb(0x43, 0x34);
  outb(0x40, 0xA9);
  outb(0x40, 0x04);
  a = pit_read();
  pit_prev = a;
  for (i = 0; i < 200000; i++) {
    uint16_t b = pit_read();
    if (b != a) {
      pit_ok = 1;
      pit_prev = b;
      break;
    }
  }
  serial_puts(pit_ok ? "[net] relogio: IRQ0 (PIT se o IRQ0 parar)\n"
                      : "[net] relogio: sem PIT\n");
  /* Com o PIT a 1 kHz: calibra o TSC e, se servir, o IRQ0 passa a recuperar
   * os ticks perdidos por ele (irq.c). */
  if (pit_ok) irq_clock_init();
}

/* Relogio dos programas (k_ms) e da rede: o contador do IRQ0 (1 kHz), uma
 * leitura de memoria. Antes cada consulta lia o PIT (outb 0x43 + 2 inb 0x40),
 * e numa VM cada acesso de porta e uma saida para o emulador: o Firefox le o
 * relogio o tempo todo (clock_gettime, esperas com prazo, o escalonador do
 * port) e isso chegava a ~38% da CPU (tools/qprof). O PIT por consulta tambem
 * perdia milissegundos: so via um estouro por leitura.
 * Medido no QEMU/KVM do WSL2 contra o host, 180 s abrindo o Firefox (escrita
 * de disco com cli): IRQ0 +0,02% (o PIT do KVM reinjeta tick atrasado). O TSC
 * da VM aninhada nao serve: variou alguns % entre boots e durante a execucao,
 * e o rdtsc tambem sai para o emulador.
 * No PC de verdade o PIC nao reinjeta: com o IRQ0 parado > 1 ms os ticks se
 * perdiam e o k_ms andava 3,5-8,4% devagar com carga (notebook, 2026-11-24).
 * Por isso, com TSC invariante e sem hypervisor, o irq.c acerta a contagem
 * do IRQ0 pelo TSC (irq_clock_init, abaixo); numa VM fica como aqui.
 * IRQ0 parado (mascarado, cli) por 4M consultas seguidas: volta a ler o PIT
 * ate o tick andar de novo (o relogio nunca congela). O limite e alto porque
 * com a consulta barata um laco de espera do port passa de 64K chamadas
 * dentro de 1 ms; com 64K o PIT voltava a ser lido o tempo todo (11% da CPU)
 * e o relogio atrasava 1,4%. */
static volatile int tp_started;       /* time_poll ja fixou tick_adj */
static volatile uint32_t tick_adj_g;  /* ms_now - irq_ticks (so cresce) */

static void time_poll(void) {
  static int started, stuck;
  static uint64_t last_tick;
  static uint32_t tick_adj, same_n;
  uint64_t tk;
  uint16_t now;
  if (!pit_ok) return;
  tk = irq_ticks();
  if (!started) {
    started = 1;
    last_tick = tk;
    tick_adj = ms_now - (uint32_t)tk;
  }
  if (tk != last_tick) {
    uint32_t m;
    if (stuck) {
      /* So adianta: se o PIT contou alem dos ticks (IRQ0 parado de verdade,
       * ticks perdidos), adota; se contou menos (o PIT por consulta perde
       * ms), os ticks valem. */
      stuck = 0;
      if ((int32_t)(ms_now - ((uint32_t)tk + tick_adj)) > 0) tick_adj = ms_now - (uint32_t)tk;
    }
    last_tick = tk;
    same_n = 0;
    m = (uint32_t)tk + tick_adj;
    if ((int32_t)(m - ms_now) > 0) ms_now = m;
    tick_adj_g = tick_adj;
    tp_started = 1;
    return;
  }
  if (!stuck) {
    if (++same_n < (1u << 22)) return;
    stuck = 1;
    pit_prev = pit_read();
    return;
  }
  now = pit_read();
  if (now > pit_prev) ms_now++;
  pit_prev = now;
}

/* 1 quando estourou o prazo. 2 se o usuario teclou ou clicou na janela.
 * Sem PIT, cai na contagem de voltas. */
static int wait_done(uint32_t* spins, uint32_t t0, uint32_t ms, uint32_t spin_max) {
  int done;
  extern int gui_input_pending(void);
  extern void con_break_poll(void);
  /* Ctrl+F/Ctrl+C tambem valem nas esperas de DNS, conexao e envio. */
  con_break_poll();
  time_poll();
  if (pit_ok) done = (ms_now - t0) >= ms;
  else done = ++(*spins) >= spin_max;
  /* Cada volta entrega teclado e rato. A espera nao prende o desktop. */
  sched_yield();
  if (vt_bg()) vt_yield(0);   /* .EXE desta tela ao fundo: a tela visivel le o teclado */
  if (gui_input_pending()) return 2;
  return done;
}
static uint8_t our_mac[6];
static uint16_t ip_id = 1;

static uint8_t rxframe[1600];
static uint8_t txframe[1600];
static uint8_t wire[1600];

/* Tabela ARP pequena: com uma entrada so, o DNS (10.0.2.3 no QEMU) e o
 * gateway se expulsavam e cada troca custava uma pergunta ARP. */
#define ARP_N 8
static uint32_t arp_ip[ARP_N];
static uint8_t arp_mac[ARP_N][6];
static uint32_t arp_age[ARP_N];
static uint32_t arp_clock;
static int arp_valid;  /* 0 = tabela vazia (zerar invalida todas as entradas) */
static uint32_t arp_want;  /* IP que arp_resolve espera agora */
static int hosts_loaded;   /* HOSTS.CFG lido (ver hosts_load) */

static uint16_t dns_wait_id;
static uint16_t dns_wait_port;
static int dns_got;
static uint32_t dns_ttl;   /* menor TTL (s) dos registros usados na ultima resposta */
static uint8_t dns_pkt[1400];
static int dns_pkt_len;

static uint16_t ping_id = 0x534F;
static uint16_t ping_seq;
static uint32_t ping_dip;
static int ping_got;
static uint8_t ping_ttl;
static uint8_t icmp_buf[1480];

static int tcp_state;
static int tcp_rst;
static int tcp_fin;
static uint16_t tcp_sport;
static uint16_t tcp_ephem = 49152;
static uint32_t tcp_isn = 0x20000000u;
static uint16_t tcp_dport;
static uint32_t tcp_dip;
static uint32_t tcp_snd_una;
static uint32_t tcp_snd_nxt;
static uint32_t tcp_rcv_nxt;
/* Anel de recepcao: 4 KB no kernel; net_init troca por 256 KB do heap alto.
 * A janela anunciada e o espaco livre do anel, com window scale (RFC 7323):
 * com 16 KB e ~180 ms de ida e volta o download parava em ~90 KB/s.
 * tcp_rx_head e onde comecam os dados ainda nao lidos (tcp_rx_len bytes);
 * o byte de sequencia tcp_rcv_nxt + k vai em head + len + k. Tamanhos sao
 * potencia de 2. */
#define TCP_RX_BIG (256 * 1024)
#define TCP_WS 3              /* nossa escala: janela em unidades de 8 bytes */
static uint8_t tcp_rx_low[4096];
static uint8_t* tcp_rx = tcp_rx_low;
static int tcp_rx_cap = (int)sizeof(tcp_rx_low);
static int tcp_rx_head;
static int tcp_rx_len;
static int tcp_ws_ok;         /* o servidor respondeu window scale */
static int tcp_sack_ok;       /* o servidor aceita SACK */
/* Segmentos fora de ordem ja guardados no anel (sequencias [s, e)): uma
 * perda no WiFi nao joga fora tudo o que veio depois dela. */
#define TCP_OOO_MAX 8
static uint32_t tcp_ooo_s[TCP_OOO_MAX];
static uint32_t tcp_ooo_e[TCP_OOO_MAX];
static int tcp_ooo_n;
static int tcp_fin_pending;   /* FIN visto num segmento fora de ordem */
static uint32_t tcp_fin_seq;
/* Lado do envio (soquetes k_sock_*, que mandam varios segmentos sem esperar):
 * janela do par ja com a escala dele, MSS dele (limitado a TCP_MSS_TX), a
 * maior sequencia ja enviada (depois de um go-back-N o snd_nxt volta, mas um
 * ACK atrasado ate snd_max ainda vale) e ACKs duplicados seguidos. */
#define TCP_MSS_TX 1400       /* 1400 + 48 de cabecalho com SACK cabe no IP */
static uint32_t tcp_snd_wnd;
static int tcp_snd_ws;
static int tcp_snd_mss = 536;
static uint32_t tcp_snd_max;
static int tcp_dupacks;
static uint8_t tcp_last[1000];
static int tcp_last_len;
static uint8_t tcp_last_flags;
static uint32_t tcp_last_seq;

static void nic_poll(void);
static int ip_send(uint32_t dst, uint8_t proto, const uint8_t* data, int len);

static uint32_t pci_r32(uint8_t dev, uint8_t fun, uint8_t off) {
  uint32_t addr = 0x80000000u | ((uint32_t)dev << 11) | ((uint32_t)fun << 8) |
                  (uint32_t)(off & 0xFCu);
  outl(0xCF8, addr);
  return inl(0xCFC);
}

static void pci_w32(uint8_t dev, uint8_t fun, uint8_t off, uint32_t val) {
  uint32_t addr = 0x80000000u | ((uint32_t)dev << 11) | ((uint32_t)fun << 8) |
                  (uint32_t)(off & 0xFCu);
  outl(0xCF8, addr);
  outl(0xCFC, val);
}

static void ne_out(uint16_t off, uint8_t v) { outb((uint16_t)(nic_io + off), v); }
static uint8_t ne_in(uint16_t off) { return inb((uint16_t)(nic_io + off)); }

static void ne_dma_write(uint16_t addr, const uint8_t* src, int len) {
  int n = (len + 1) & ~1;
  int i;
  ne_out(0x00, 0x22);
  ne_out(0x0A, (uint8_t)n);
  ne_out(0x0B, (uint8_t)(n >> 8));
  ne_out(0x08, (uint8_t)addr);
  ne_out(0x09, (uint8_t)(addr >> 8));
  ne_out(0x00, 0x12);
  /* rep outsw: o KVM atende a instrucao de string inteira em poucas saidas;
   * um outw por palavra eram ~750 saidas para o QEMU por quadro */
  i = len & ~1;
  if (i > 0) {
    const uint8_t* p = src;
    long cnt = i / 2;
    __asm__ volatile("cld; rep outsw" : "+S"(p), "+c"(cnt) : "d"((uint16_t)(nic_io + 0x10)) : "memory");
  }
  if (len & 1) outw((uint16_t)(nic_io + 0x10), src[len - 1]);
  ne_out(0x07, 0x40);
  ne_out(0x00, 0x22);
}

static void ne_dma_read(uint16_t addr, uint8_t* dst, int len) {
  int n = (len + 1) & ~1;
  int i;
  ne_out(0x00, 0x22);
  ne_out(0x0A, (uint8_t)n);
  ne_out(0x0B, (uint8_t)(n >> 8));
  ne_out(0x08, (uint8_t)addr);
  ne_out(0x09, (uint8_t)(addr >> 8));
  ne_out(0x00, 0x0A);
  /* rep insw (veja ne_dma_write): no QEMU cada quadro levava ~1,9 ms e o
   * anel de ~9 quadros enchia, perdendo segmentos (1,5 s de espera no slirp) */
  i = len & ~1;
  if (i > 0) {
    uint8_t* p = dst;
    long cnt = i / 2;
    __asm__ volatile("cld; rep insw" : "+D"(p), "+c"(cnt) : "d"((uint16_t)(nic_io + 0x10)) : "memory");
  }
  if (len & 1) dst[len - 1] = (uint8_t)inw((uint16_t)(nic_io + 0x10));
  ne_out(0x07, 0x40);
  ne_out(0x00, 0x22);
}

static int ne_tx(const uint8_t* frame, int len) {
  int i;
  int n;
  int spins;
  if (!nic_ok || len < 14) return -1;
  if (nlink) return nlink->tx(frame, len > 1514 ? 1514 : len);
  if (len > 1514) len = 1514;
  n = len < 60 ? 60 : len;
  for (i = 0; i < len; i++) wire[i] = frame[i];
  for (; i < n; i++) wire[i] = 0;
  for (spins = 0; spins < 100000; spins++) {
    if ((ne_in(0x00) & 0x04) == 0) break;
  }
  ne_dma_write((uint16_t)(TXPAGE << 8), wire, n);
  ne_out(0x04, TXPAGE);
  ne_out(0x05, (uint8_t)n);
  ne_out(0x06, (uint8_t)(n >> 8));
  ne_out(0x00, 0x26);
  return 0;
}

/* Falha de rede vai para a COM1 e, no WiFi, para U:\NET\WIFI.LOG. */
static void net_note(const char* what, uint32_t v) {
  serial_puts("[net] ");
  serial_puts(what);
  serial_hex32(v);
  serial_puts("\n");
  if (nlink) wifi_note(what, v);
}

static void arp_learn(uint32_t ip, const uint8_t* mac) {
  int i;
  int k = 0;
  if (ip == 0 || ip == 0xFFFFFFFFu) return;
  if (!arp_valid) {
    for (i = 0; i < ARP_N; i++) arp_ip[i] = 0;
    arp_valid = 1;
  }
  /* a mesma entrada, uma vazia ou a usada ha mais tempo */
  for (i = 0; i < ARP_N; i++) {
    if (arp_ip[i] == ip || arp_ip[i] == 0) {
      k = i;
      break;
    }
    if (arp_age[i] < arp_age[k]) k = i;
  }
  arp_ip[k] = ip;
  for (i = 0; i < 6; i++) arp_mac[k][i] = mac[i];
  arp_age[k] = ++arp_clock;
}

static void arp_send(uint16_t op, const uint8_t* dmac, uint32_t dip) {
  uint8_t* f = txframe;
  int i;
  mem_set(f, 0, 42);
  for (i = 0; i < 6; i++) f[i] = dmac[i];
  for (i = 0; i < 6; i++) f[6 + i] = our_mac[i];
  wr16(f + 12, 0x0806);
  wr16(f + 14, 1);
  wr16(f + 16, 0x0800);
  f[18] = 6;
  f[19] = 4;
  wr16(f + 20, op);
  for (i = 0; i < 6; i++) f[22 + i] = our_mac[i];
  wr32(f + 28, our_ip);
  for (i = 0; i < 6; i++) f[32 + i] = (op == 2) ? dmac[i] : 0;
  wr32(f + 38, dip);
  ne_tx(f, 42);
}

static int arp_lookup(uint32_t ip, uint8_t* mac) {
  int i;
  int k;
  if (!arp_valid || ip == 0) return -1;
  for (k = 0; k < ARP_N; k++)
    if (arp_ip[k] == ip) {
      for (i = 0; i < 6; i++) mac[i] = arp_mac[k][i];
      arp_age[k] = ++arp_clock;
      return 0;
    }
  return -1;
}

static int arp_resolve(uint32_t ip, uint8_t* mac) {
  static const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  int tries;
  int spins;
  if (arp_lookup(ip, mac) == 0) return 0;
  if (polling) {
    /* Chamado de dentro do nic_poll (um ACK saindo enquanto um quadro e
     * tratado): o nic_poll aninhado nao le a placa, entao esperar aqui era
     * 2 s com o mundo parado. Pergunta e desiste; a resposta entra na tabela
     * (arp_want) e o TCP reenvia o segmento. */
    arp_want = ip;
    arp_send(1, bcast, ip);
    return -1;
  }
  for (tries = 0; tries < 4; tries++) {
    uint32_t t0;
    arp_want = ip;
    arp_send(1, bcast, ip);
    /* Por tempo: no WiFi a volta do nic_poll e rapida e 200000 voltas
     * acabavam antes da resposta do gateway chegar. */
    time_poll();
    t0 = ms_now;
    for (spins = 0;; spins++) {
      nic_poll();
      if (arp_lookup(ip, mac) == 0) return 0;
      if (pit_ok ? ms_now - t0 >= 500u : spins >= 200000) break;
    }
  }
  net_note("arp sem resposta de ", ip);
  return -1;
}

static void arp_rx(const uint8_t* f, int len) {
  uint16_t op;
  uint32_t sip;
  uint32_t tip;
  if (len < 42) return;
  if (rd16(f + 14) != 1 || rd16(f + 16) != 0x0800) return;
  if (f[18] != 6 || f[19] != 4) return;
  op = rd16(f + 20);
  sip = rd32(f + 28);
  tip = rd32(f + 38);
  /* So o que pedimos ou o que fala conosco: o ARP de outras maquinas da rede
   * nao enche a tabela. */
  if (sip == arp_want || tip == our_ip || !arp_valid) arp_learn(sip, f + 22);
  if (op == 1 && tip == our_ip)
    arp_send(2, f + 22, sip);
}

static int loop_out(const uint8_t* ip, int len);

static int ip_send(uint32_t dst, uint8_t proto, const uint8_t* data, int len) {
  uint8_t* f = txframe;
  uint8_t hopmac[6];
  uint32_t hop;
  int total;
  int i;
  /* Para o nosso proprio IP (a VM do WSL falando com a API, via NAT): nao sai
   * pela placa, que nao devolve o quadro. loop_out entrega aqui dentro. */
  int lo = our_ip != 0 && dst == our_ip;
  if (len < 0 || len > 1480) return -1;
  if (lo) {
    for (i = 0; i < 6; i++) hopmac[i] = our_mac[i];
  } else {
    hop = ((dst ^ our_ip) & our_mask) ? our_gw : dst;
    if (arp_resolve(hop, hopmac) < 0) return -1;
  }
  mem_set(f, 0, 14 + 20);
  for (i = 0; i < 6; i++) f[i] = hopmac[i];
  for (i = 0; i < 6; i++) f[6 + i] = our_mac[i];
  wr16(f + 12, 0x0800);
  total = 20 + len;
  f[14] = 0x45;
  wr16(f + 16, (uint16_t)total);
  wr16(f + 18, ip_id++);
  wr16(f + 20, 0x4000);
  f[22] = 64;
  f[23] = proto;
  wr32(f + 26, our_ip);
  wr32(f + 30, dst);
  wr16(f + 24, ip_checksum(f + 14, 20));
  for (i = 0; i < len; i++) f[34 + i] = data[i];
  if (lo) return loop_out(f + 14, total);
  return ne_tx(f, 14 + total);
}

static int dns_skip(const uint8_t* p, int n, int i) {
  int guard = 0;
  while (i < n && guard++ < 40) {
    uint8_t l = p[i];
    if (l == 0) return i + 1;
    if ((l & 0xC0) == 0xC0) return (i + 2 <= n) ? i + 2 : -1;
    if (i + 1 + l > n) return -1;
    i += 1 + l;
  }
  return -1;
}

/* Nome DNS (com ponteiros de compressao) em texto minusculo, sem ponto final. */
static int dns_expand(const uint8_t* p, int n, int i, char* out, int max) {
  int pos = 0;
  int guard = 0;
  int jumps = 0;
  int k;
  if (max < 2) return -1;
  while (guard++ < 64) {
    uint8_t l;
    if (i < 0 || i >= n) return -1;
    l = p[i];
    if (l == 0) {
      if (pos > 0 && out[pos - 1] == '.') pos--;
      out[pos] = 0;
      return 0;
    }
    if ((l & 0xC0) == 0xC0) {
      if (i + 1 >= n || ++jumps > 10) return -1;
      i = ((l & 0x3F) << 8) | p[i + 1];
      continue;
    }
    if ((l & 0xC0) != 0 || i + 1 + l > n || pos + l + 1 >= max) return -1;
    for (k = 0; k < l; k++) {
      char c = (char)p[i + 1 + k];
      if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
      out[pos++] = c;
    }
    out[pos++] = '.';
    i += 1 + l;
  }
  return -1;
}

static int dns_eq(const char* a, const char* b) {
  int i;
  for (i = 0;; i++) {
    char ca = a[i];
    char cb = b[i];
    if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
    if (ca != cb) return 0;
    if (ca == 0) return 1;
  }
}

/* Copia os A do nome pedido, seguindo CNAME no mesmo pacote.
 * Devolve a quantidade, 0 se a resposta nao tem endereco, -1 se o pacote e invalido,
 * -2 se o nome nao existe. */
static int dns_collect(const uint8_t* p, int len, const char* qname,
                       uint32_t* ips, int maxips, char* cname, int cname_max) {
  char cur[256];
  char owner[256];
  char target[256];
  int an, qd, q, i, off, nips, rcode, ci;
  if (len < 12 || (rd16(p + 2) & 0x8000) == 0) return -1;
  rcode = rd16(p + 2) & 0x000F;
  an = rd16(p + 6);
  if (rcode == 3 || (rcode != 0 && an == 0)) return -2;
  off = 12;
  qd = rd16(p + 4);
  for (q = 0; q < qd; q++) {
    off = dns_skip(p, len, off);
    if (off < 0 || off + 4 > len) return -1;
    off += 4;
  }
  ci = 0;
  while (qname[ci] && ci < (int)sizeof(cur) - 1) {
    char c = qname[ci];
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    cur[ci++] = c;
  }
  cur[ci] = 0;
  if (cname && cname_max > 0) cname[0] = 0;
  nips = 0;
  for (i = 0; i < an; i++) {
    uint16_t typ;
    uint16_t rdlen;
    int name_at = off;
    off = dns_skip(p, len, off);
    if (off < 0 || off + 10 > len) break;
    typ = rd16(p + off);
    rdlen = rd16(p + off + 8);
    off += 10;
    if (off + rdlen > len) break;
    if (dns_expand(p, len, name_at, owner, (int)sizeof(owner)) == 0 && dns_eq(owner, cur)) {
      if ((typ == 1 || typ == 5) && rd32(p + off - 6) < dns_ttl) dns_ttl = rd32(p + off - 6);
      if (typ == 1 && rdlen == 4 && nips < maxips) {
        uint32_t ip = rd32(p + off);
        if (ip != 0) ips[nips++] = ip;
      } else if (typ == 5 && nips == 0 &&
                 dns_expand(p, len, off, target, (int)sizeof(target)) == 0 &&
                 target[0] && !dns_eq(target, cur)) {
        int k = 0;
        while (target[k] && k < (int)sizeof(cur) - 1) {
          cur[k] = target[k];
          k++;
        }
        cur[k] = 0;
        if (cname && cname_max > 1) {
          if (k > cname_max - 1) k = cname_max - 1;
          for (ci = 0; ci < k; ci++) cname[ci] = cur[ci];
          cname[k] = 0;
        }
      }
    }
    off += rdlen;
  }
  return nips;
}

/* ---------- DHCP (cliente) ---------- */

static uint32_t dhcp_xid;
static int dhcp_type;  /* ultima resposta: 2 OFFER, 5 ACK, 6 NAK */
static uint32_t dhcp_yiaddr;
static uint32_t dhcp_server;
static uint32_t dhcp_mask;
static uint32_t dhcp_gw;
static uint32_t dhcp_dns;
static uint32_t dhcp_lease;
/* O aluguel em vigor: IP, quando chegou o ACK (ms) e quanto vale (ms, 0 =
 * sem aluguel). Renova no meio do prazo; dhcp_try e a ultima tentativa. */
static uint32_t dhcp_last_ip;
static uint32_t dhcp_got_ms;
static uint32_t dhcp_lease_ms;
static uint32_t dhcp_try_ms;
static int dhcp_busy;

static void dhcp_rx(const uint8_t* p, int n) {
  int i;
  int type = 0;
  if (n < 240 || p[0] != 2 || rd32(p + 4) != dhcp_xid) return;
  if (!mac_eq(p + 28, our_mac) || rd32(p + 236) != 0x63825363u) return;
  dhcp_server = 0;
  dhcp_mask = 0xFFFFFF00u;
  dhcp_gw = 0;
  dhcp_dns = 0;
  dhcp_lease = 0;
  for (i = 240; i < n && p[i] != 255;) {
    uint8_t o = p[i];
    uint8_t l;
    if (o == 0) { i++; continue; }
    if (i + 2 > n) break;
    l = p[i + 1];
    if (i + 2 + l > n) break;
    if (o == 53 && l >= 1) type = p[i + 2];
    else if (o == 54 && l >= 4) dhcp_server = rd32(p + i + 2);
    else if (o == 1 && l >= 4) dhcp_mask = rd32(p + i + 2);
    else if (o == 3 && l >= 4) dhcp_gw = rd32(p + i + 2);
    else if (o == 6 && l >= 4) dhcp_dns = rd32(p + i + 2);
    else if (o == 51 && l >= 4) dhcp_lease = rd32(p + i + 2);
    i += 2 + l;
  }
  if (type != 2 && type != 5 && type != 6) return;
  if (dhcp_type == 2 && type == 2) return;  /* fica com a primeira oferta */
  dhcp_yiaddr = rd32(p + 16);
  dhcp_type = type;
}

static void udp_rx(uint32_t src, const uint8_t* p, int len) {
  uint16_t sport;
  uint16_t dport;
  uint16_t ulen;
  int n;
  (void)src;
  if (len < 8) return;
  sport = rd16(p);
  dport = rd16(p + 2);
  ulen = rd16(p + 4);
  if (ulen < 8 || ulen > len) return;
  if (dport == 68 && sport == 67) {
    dhcp_rx(p + 8, ulen - 8);
    return;
  }
  if (dport != dns_wait_port || sport != 53) return;
  p += 8;
  n = ulen - 8;
  if (n < 12 || n > (int)sizeof(dns_pkt) || rd16(p) != dns_wait_id) return;
  if ((rd16(p + 2) & 0x8000) == 0) return;
  mem_copy(dns_pkt, p, n);
  dns_pkt_len = n;
  dns_got = 1;
}

/* DISCOVER (1) ou REQUEST (3), em broadcast de 0.0.0.0. */
static int dhcp_send(int type, uint32_t want, uint32_t server) {
  uint8_t* f = txframe;
  uint8_t* b = f + 14 + 20 + 8;
  int n = 240;
  int i;
  mem_set(f, 0, 14 + 20 + 8 + 300);
  for (i = 0; i < 6; i++) f[i] = 0xFF;
  for (i = 0; i < 6; i++) f[6 + i] = our_mac[i];
  wr16(f + 12, 0x0800);
  b[0] = 1;
  b[1] = 1;
  b[2] = 6;
  wr32(b + 4, dhcp_xid);
  wr16(b + 10, 0x8000);  /* resposta em broadcast: ainda nao temos IP */
  for (i = 0; i < 6; i++) b[28 + i] = our_mac[i];
  wr32(b + 236, 0x63825363u);
  b[n++] = 53; b[n++] = 1; b[n++] = (uint8_t)type;
  b[n++] = 61; b[n++] = 7; b[n++] = 1;
  for (i = 0; i < 6; i++) b[n++] = our_mac[i];
  if (type == 3) {
    b[n++] = 50; b[n++] = 4; wr32(b + n, want); n += 4;
    if (server) {  /* sem servidor e INIT-REBOOT (RFC 2131 4.3.2) */
      b[n++] = 54; b[n++] = 4; wr32(b + n, server); n += 4;
    }
  }
  b[n++] = 12; b[n++] = 5;
  mem_copy(b + n, "sodos", 5);
  n += 5;
  b[n++] = 55; b[n++] = 3; b[n++] = 1; b[n++] = 3; b[n++] = 6;
  b[n++] = 255;
  if (n < 300) n = 300;
  wr16(f + 34, 68);
  wr16(f + 36, 67);
  wr16(f + 38, (uint16_t)(8 + n));
  f[14] = 0x45;
  wr16(f + 16, (uint16_t)(20 + 8 + n));
  wr16(f + 18, ip_id++);
  f[22] = 64;
  f[23] = 17;
  wr32(f + 26, 0);
  wr32(f + 30, 0xFFFFFFFFu);
  wr16(f + 24, ip_checksum(f + 14, 20));
  return ne_tx(f, 14 + 20 + 8 + n);
}

/* Espera dhcp_type mudar para um de 'want' (mascara de bits). */
static int dhcp_wait(uint32_t want, uint32_t ms) {
  uint32_t spins = 0;
  uint32_t t0;
  time_poll();
  t0 = ms_now;
  for (;;) {
    nic_poll();
    if (want & (1u << dhcp_type)) return dhcp_type;
    {
      int w = wait_done(&spins, t0, ms, 8000000u);
      if (w == 2) return -3;
      if (w) return -2;
    }
  }
}

/* Guarda o ACK que acabou de chegar como o aluguel em vigor. */
static void dhcp_take(uint32_t server) {
  uint32_t lease = dhcp_lease;
  if (our_ip != dhcp_yiaddr) arp_valid = 0;
  our_ip = dhcp_yiaddr;
  our_mask = dhcp_mask;
  our_gw = dhcp_gw ? dhcp_gw : server;
  our_dns = dhcp_dns ? dhcp_dns : our_gw;
  dhcp_last_ip = our_ip;
  time_poll();
  dhcp_got_ms = ms_now;
  dhcp_try_ms = 0;
  /* Sem prazo ou "para sempre": nao renova. Mais de 7 dias vira 7 dias
   * (o relogio em ms da a volta em 49). */
  if (!lease || lease == 0xFFFFFFFFu) dhcp_lease_ms = 0;
  else dhcp_lease_ms = (lease > 604800u ? 604800u : lease) * 1000u;
}

int net_dhcp_reboot(void) {
  int tries, rc = -2;
  if (!nic_ok || !dhcp_last_ip) return -1;
  if (dhcp_busy) return -2;
  dhcp_busy = 1;
  for (tries = 0; tries < 2; tries++) {
    int w;
    dhcp_type = 0;
    dhcp_xid++;
    serial_puts("[dhcp] request (init-reboot) ");
    serial_hex32(dhcp_last_ip);
    serial_puts("\n");
    if (dhcp_send(3, dhcp_last_ip, 0) < 0) break;
    w = dhcp_wait((1u << 5) | (1u << 6), 2000);
    if (w == 5 && dhcp_yiaddr == dhcp_last_ip) {
      dhcp_take(dhcp_server);
      serial_puts("[dhcp] ack, mesmo ip\n");
      rc = 0;
      break;
    }
    if (w == 6 || w == 5) {  /* NAK, ou ofereceu outro IP */
      rc = -3;
      break;
    }
    if (w == -3) break;  /* tecla: tenta de novo depois */
  }
  dhcp_busy = 0;
  return rc;
}

uint32_t net_dhcp_renew_in(void) {
  uint32_t el;
  if (!dhcp_lease_ms || our_ip != dhcp_last_ip) return 0;
  time_poll();
  el = ms_now - dhcp_got_ms;
  return el >= dhcp_lease_ms / 2u ? 1u : (dhcp_lease_ms / 2u - el) / 1000u + 1u;
}

/* No meio do prazo pede o mesmo IP de novo (no maximo uma vez por minuto);
 * vencido, pede um do zero. */
static void dhcp_tick(void) {
  uint32_t el;
  if (!dhcp_lease_ms || dhcp_busy || !nic_ok || our_ip != dhcp_last_ip) return;
  time_poll();
  el = ms_now - dhcp_got_ms;
  if (el < dhcp_lease_ms / 2u) return;
  if (dhcp_try_ms && ms_now - dhcp_try_ms < 60000u) return;
  dhcp_try_ms = ms_now;
  if (dhcp_try_ms == 0) dhcp_try_ms = 1;
  serial_puts("[dhcp] renovando o aluguel\n");
  if (net_dhcp_reboot() == 0) return;
  if (el >= dhcp_lease_ms) {
    serial_puts("[dhcp] aluguel vencido, pedindo de novo\n");
    dhcp_lease_ms = 0;
    net_dhcp();
  }
}

int net_dhcp(void) {
  uint32_t old_ip = our_ip;
  int tries;
  if (!nic_ok) return -1;
  if (dhcp_busy) return -2;
  dhcp_busy = 1;
  dhcp_xid = 0x534F0000u ^ (ms_now * 2654435761u) ^ ((uint32_t)our_mac[5] << 8);
  our_ip = 0;
  for (tries = 0; tries < 4; tries++) {
    int rc;
    uint32_t offer, server;
    dhcp_type = 0;
    dhcp_xid++;
    serial_puts("[dhcp] discover\n");
    if (dhcp_send(1, 0, 0) < 0) break;
    rc = dhcp_wait(1u << 2, 3000);
    if (rc == -3) break;
    if (rc < 0) continue;
    offer = dhcp_yiaddr;
    server = dhcp_server;
    serial_puts("[dhcp] offer ");
    serial_hex32(offer);
    serial_puts("\n");
    dhcp_type = 0;
    if (dhcp_send(3, offer, server) < 0) break;
    rc = dhcp_wait((1u << 5) | (1u << 6), 3000);
    if (rc == -3) break;
    if (rc != 5) continue;
    dhcp_take(server);
    arp_valid = 0;
    hosts_loaded = 0;
    serial_puts("[dhcp] ack ");
    serial_hex32(our_ip);
    serial_puts("\n");
    dhcp_busy = 0;
    return 0;
  }
  our_ip = old_ip;
  dhcp_busy = 0;
  return -2;
}

void net_get_addr(uint32_t* ip, uint32_t* mask, uint32_t* gw, uint32_t* dns) {
  if (ip) *ip = our_ip;
  if (mask) *mask = our_mask;
  if (gw) *gw = our_gw;
  if (dns) *dns = our_dns;
}

void net_attach(const struct net_link* l) {
  int i;
  if (!l) l = base_link;
  if (l && !nlink)
    for (i = 0; i < 6; i++) ne_mac[i] = our_mac[i];
  if (!l && nlink)
    for (i = 0; i < 6; i++) our_mac[i] = ne_mac[i];
  nlink = l;
  if (l)
    for (i = 0; i < 6; i++) our_mac[i] = l->mac[i];
  nic_ok = l ? 1 : ne_ok;
  dhcp_last_ip = 0;
  dhcp_lease_ms = 0;
  arp_valid = 0;
  hosts_loaded = 0;
  tcp_state = ST_CLOSED;
}

static void gate_set(uint32_t magic, uint32_t c, uint32_t s, uint32_t r, uint32_t cl);
static int api_connect(const char* host, int port);
static int api_send(const void* data, int len);
static int api_recv(void* data, int cap);
static void api_close(void);
static uint32_t fn_bits(void* fp);

void net_attach_base(const struct net_link* l) {
  base_link = l;
  net_attach(l);
  if (l)
    gate_set(NET_MAGIC, fn_bits((void*)api_connect), fn_bits((void*)api_send),
             fn_bits((void*)api_recv), fn_bits((void*)api_close));
}

const char* net_link_name(void) {
  if (nlink) return nlink->name;
  return nic_ok ? "NE2000" : 0;
}

static int parse_ip(const char* s, uint32_t* out) {
  uint32_t ip = 0;
  int part = 0;
  int acc = 0;
  int digs = 0;
  for (;;) {
    char c = *s++;
    if (c >= '0' && c <= '9') {
      acc = acc * 10 + (c - '0');
      if (acc > 255) return -1;
      digs = 1;
    } else if ((c == '.' || c == '\0') && digs) {
      ip = (ip << 8) | (uint32_t)acc;
      part++;
      acc = 0;
      digs = 0;
      if (c == '\0') break;
    } else {
      return -1;
    }
  }
  if (part != 4) return -1;
  *out = ip;
  return 0;
}

/* PATHSODOS\NET\HOSTS.CFG (ou o U:\NET\HOSTS.CFG antigo), lido no primeiro nome depois de ligar a placa:
 *   dns=1.1.1.1          servidor DNS (ate 3), perguntado antes do que veio do DHCP
 *   93.184.215.14 nome   endereco fixo, sem perguntar ao DNS
 * Linha com # e comentario. */
#define HOSTS_PATH "U:\\NET\\HOSTS.CFG"
#define HOSTS_MAX  16
#define HOSTS_DNS  3
struct host_ent {
  uint32_t ip;
  char name[64];
};
static struct host_ent hosts[HOSTS_MAX];
static int hosts_n;
static uint32_t hosts_dns[HOSTS_DNS];
static int hosts_dns_n;

static int is_blank(char c) {
  return c == ' ' || c == '\t';
}

/* Proxima palavra de *s em out; 0 se a linha acabou. */
static int hosts_word(const char** s, char* out, int max) {
  const char* p = *s;
  int k = 0;
  while (is_blank(*p)) p++;
  while (*p && !is_blank(*p) && *p != '=') {
    if (k < max - 1) out[k++] = *p;
    p++;
  }
  out[k] = 0;
  *s = p;
  return k;
}

static void hosts_line(const char* s) {
  char a[64];
  char b[64];
  uint32_t ip;
  while (is_blank(*s)) s++;
  if (*s == '#' || !hosts_word(&s, a, (int)sizeof(a))) return;
  if (dns_eq(a, "dns")) {
    while (is_blank(*s)) s++;
    if (*s == '=') s++;
    if (hosts_word(&s, b, (int)sizeof(b)) && parse_ip(b, &ip) == 0 &&
        hosts_dns_n < HOSTS_DNS)
      hosts_dns[hosts_dns_n++] = ip;
    return;
  }
  if (parse_ip(a, &ip) != 0) return;
  while (hosts_n < HOSTS_MAX && hosts_word(&s, b, (int)sizeof(b))) {
    int i;
    for (i = 0; b[i]; i++) hosts[hosts_n].name[i] = b[i];
    hosts[hosts_n].name[i] = 0;
    hosts[hosts_n].ip = ip;
    hosts_n++;
  }
}

static void hosts_load(void) {
  static char buf[2048];
  char line[128];
  int n, i, k;
  hosts_loaded = 1;
  hosts_n = 0;
  hosts_dns_n = 0;
  {
    static char hp[DRV_PATH];
    env_sodos_path("NET\\HOSTS.CFG", hp, (int)sizeof hp);
    if (file_size(hp) <= 0) {
      if (!drives_is_mounted('U') || file_size(HOSTS_PATH) <= 0) return;
      n = file_load(HOSTS_PATH, buf, (int)sizeof(buf));
    } else {
      n = file_load(hp, buf, (int)sizeof(buf));
    }
  }
  if (n <= 0) return;
  for (i = 0; i < n;) {
    k = 0;
    while (i < n && buf[i] != '\n') {
      if (k < (int)sizeof(line) - 1 && buf[i] != '\r') line[k++] = buf[i];
      i++;
    }
    i++;
    line[k] = 0;
    hosts_line(line);
  }
  serial_puts("[net] HOSTS.CFG: dns ");
  serial_hex32((uint32_t)hosts_dns_n);
  serial_puts(" nomes ");
  serial_hex32((uint32_t)hosts_n);
  serial_puts("\n");
}

/* Servidor da tentativa 'n': os do HOSTS.CFG e por ultimo o do DHCP. */
static uint32_t dns_server(int n) {
  int total = hosts_dns_n + 1;
  n %= total;
  return n < hosts_dns_n ? hosts_dns[n] : our_dns;
}

/* Ate maxips enderecos. Segue CNAME. EDNS pede resposta maior que 512 bytes. */
static int dns_lookup(const char* name, uint32_t* ips, int maxips, int depth) {
  uint8_t pkt[320];
  char cname[256];
  int off = 12;
  int tries;
  const char* s = name;
  uint32_t one = 0;
  if (!name || !name[0] || !ips || maxips < 1) return -1;
  if (depth > 4) return -1;
  if (parse_ip(name, &one) == 0) {
    ips[0] = one;
    return 1;
  }
  if (!hosts_loaded) hosts_load();
  for (tries = 0; tries < hosts_n; tries++)
    if (dns_eq(hosts[tries].name, name)) {
      ips[0] = hosts[tries].ip;
      return 1;
    }
  dns_wait_id = (uint16_t)(dns_wait_id + 1);
  if (dns_wait_id == 0) dns_wait_id = 1;
  dns_wait_port = 53000;
  mem_set(pkt, 0, 12);
  wr16(pkt, dns_wait_id);
  wr16(pkt + 2, 0x0100);
  wr16(pkt + 4, 1);
  wr16(pkt + 10, 1);
  while (*s) {
    const char* dot = s;
    int lab = 0;
    int i;
    while (*dot && *dot != '.') {
      dot++;
      lab++;
    }
    if (lab == 0 || lab > 63 || off + 1 + lab >= (int)sizeof(pkt) - 16) return -1;
    pkt[off++] = (uint8_t)lab;
    for (i = 0; i < lab; i++) pkt[off++] = s[i];
    s = *dot ? dot + 1 : dot;
  }
  pkt[off++] = 0;
  wr16(pkt + off, 1);
  wr16(pkt + off + 2, 1);
  off += 4;
  pkt[off++] = 0;
  wr16(pkt + off, 41);
  wr16(pkt + off + 2, 1232);
  wr32(pkt + off + 4, 0);
  wr16(pkt + off + 8, 0);
  off += 10;
  cname[0] = 0;
  for (tries = 0; tries < 4 + 2 * hosts_dns_n; tries++) {
    uint32_t spins = 0;
    uint32_t t0;
    uint8_t udp[8 + 320];
    int rc;
    dns_got = 0;
    dns_pkt_len = 0;
    wr16(udp, dns_wait_port);
    wr16(udp + 2, 53);
    wr16(udp + 4, (uint16_t)(8 + off));
    wr16(udp + 6, 0);
    mem_copy(udp + 8, pkt, off);
    if (ip_send(dns_server(tries), 17, udp, 8 + off) < 0) {
      /* sem ARP para este servidor: tenta o proximo; o do DHCP e o ultimo */
      if (dns_server(tries) == our_dns) return -1;
      continue;
    }
    time_poll();
    t0 = ms_now;
    for (;;) {
      nic_poll();
      if (dns_got) break;
      {
        int w = wait_done(&spins, t0, 1500, 8000000u);
        /* Tecla ou clique soltam o laco do WIN; uma thread de programa (o
         * resolvedor do Firefox) segue esperando: ela nao segura o desktop,
         * e desistir virava "nome nao encontrado". */
        if (w == 2) {
          if (!kt_in_thread()) return -3;
          w = pit_ok ? (ms_now - t0) >= 1500u : spins >= 8000000u;
        }
        if (w) break;
      }
    }
    if (!dns_got) {
      net_note("dns sem resposta de ", dns_server(tries));
      continue;
    }
    rc = dns_collect(dns_pkt, dns_pkt_len, name, ips, maxips, cname, (int)sizeof(cname));
    if (rc > 0) return rc;
    if (rc < 0) return -1;
    if (cname[0]) return dns_lookup(cname, ips, maxips, depth + 1);
    return -1;
  }
  return -1;
}

/* Cache de nomes: a consulta espera a resposta dentro do kernel e para o
 * sistema inteiro uma ida e volta (ou 1,5 s por servidor mudo); uma pagina
 * pede 5-10 nomes e o NSPR pergunta de novo a cada conexao nova. Guarda pelo
 * TTL da resposta, entre DNS_TTL_MIN e DNS_TTL_MAX segundos. */
#define DNS_CACHE_N 64
#define DNS_TTL_MIN 30u
#define DNS_TTL_MAX 3600u
struct dns_ent {
  char name[100];
  uint32_t ip;
  uint32_t exp;    /* ms_now em que vence; 0 = vago */
};
static struct dns_ent dns_cache[DNS_CACHE_N];

static int dns_name_len(const char* n) {
  int i = 0;
  while (n[i]) i++;
  return i;
}

static int dns_cache_get(const char* name, int len, uint32_t* out) {
  int i;
  time_poll();
  if (len <= 0 || len >= (int)sizeof(dns_cache[0].name)) return 0;
  for (i = 0; i < DNS_CACHE_N; i++) {
    struct dns_ent* e = &dns_cache[i];
    if (!e->exp) continue;
    if ((int32_t)(e->exp - ms_now) <= 0) {
      e->exp = 0;
      continue;
    }
    if (dns_eq(e->name, name)) {
      *out = e->ip;
      return 1;
    }
  }
  return 0;
}

/* Uma consulta por vez: o pedido (dns_wait_id, porta 53000) e a resposta
 * (dns_got, dns_pkt) sao do sistema todo, e a espera solta o BKL
 * (sched_yield numa thread). Duas threads do Firefox consultando juntas
 * trocavam o id uma da outra: a resposta da primeira era jogada fora e ela
 * esperava 1,5 s por tentativa ("dns sem resposta"). A segunda espera aqui.
 * Variavel nova com guardas nas pontas (TROCA KERNEL). */
static struct {
  uint64_t guarda0[2];
  volatile int busy;
  uint32_t waits;      /* consultas que esperaram a vez (diagnostico) */
  uint64_t guarda1[2];
} DNSQ;

#define DNS_QUEUE_MS 15000u
extern int gui_input_pending(void);

static int dns_resolve(const char* name, uint32_t* out) {
  uint32_t ips[4];
  int n, i, len, slot = 0;
  len = dns_name_len(name);
  if (dns_cache_get(name, len, out)) return 0;
  if (DNSQ.busy) {
    uint32_t t0;
    time_poll();
    t0 = ms_now;
    DNSQ.waits++;
    while (DNSQ.busy) {
      sched_yield();
      time_poll();
      if (ms_now - t0 >= DNS_QUEUE_MS) return -1;
      /* o laco do WIN nao fica preso esperando a vez */
      if (!kt_in_thread() && gui_input_pending()) return -1;
    }
    /* quem estava na frente pode ter resolvido o mesmo nome */
    if (dns_cache_get(name, len, out)) return 0;
  }
  DNSQ.busy = 1;
  dns_ttl = 0xFFFFFFFFu;
  n = dns_lookup(name, ips, 4, 0);
  DNSQ.busy = 0;
  if (n <= 0) return -1;
  *out = ips[0];
  if (len > 0 && len < (int)sizeof(dns_cache[0].name) && dns_ttl != 0xFFFFFFFFu) {
    uint32_t ttl = dns_ttl < DNS_TTL_MIN ? DNS_TTL_MIN : dns_ttl > DNS_TTL_MAX ? DNS_TTL_MAX : dns_ttl;
    /* vaga, ou a que vence primeiro */
    for (i = 0; i < DNS_CACHE_N; i++) {
      if (!dns_cache[i].exp) {
        slot = i;
        break;
      }
      if ((int32_t)(dns_cache[i].exp - dns_cache[slot].exp) < 0) slot = i;
    }
    time_poll();
    mem_copy(dns_cache[slot].name, name, len + 1);
    dns_cache[slot].ip = ips[0];
    dns_cache[slot].exp = ms_now + ttl * 1000u;
    if (!dns_cache[slot].exp) dns_cache[slot].exp = 1;
  }
  return 0;
}

/* Grava n bytes 'off' bytes depois de tcp_rcv_nxt; quem chama ja cortou
 * pela janela (tcp_rx_len + off + n <= tcp_rx_cap). */
static void tcp_rx_put(int off, const uint8_t* p, int n) {
  int mask = tcp_rx_cap - 1;
  int at = (tcp_rx_head + tcp_rx_len + off) & mask;
  int i;
  for (i = 0; i < n; i++) tcp_rx[(at + i) & mask] = p[i];
}

/* Guarda o trecho [s, e) fora de ordem, juntando com os vizinhos. */
static void tcp_ooo_add(uint32_t s, uint32_t e) {
  int i, j;
  for (i = 0; i < tcp_ooo_n; i++) {
    if ((int32_t)(s - tcp_ooo_e[i]) <= 0 && (int32_t)(tcp_ooo_s[i] - e) <= 0) {
      if ((int32_t)(s - tcp_ooo_s[i]) < 0) tcp_ooo_s[i] = s;
      if ((int32_t)(e - tcp_ooo_e[i]) > 0) tcp_ooo_e[i] = e;
      /* o trecho cresceu: pode ter encostado em outro */
      for (j = 0; j < tcp_ooo_n; j++) {
        if (j == i) continue;
        if ((int32_t)(tcp_ooo_s[j] - tcp_ooo_e[i]) <= 0 &&
            (int32_t)(tcp_ooo_s[i] - tcp_ooo_e[j]) <= 0) {
          if ((int32_t)(tcp_ooo_s[j] - tcp_ooo_s[i]) < 0) tcp_ooo_s[i] = tcp_ooo_s[j];
          if ((int32_t)(tcp_ooo_e[j] - tcp_ooo_e[i]) > 0) tcp_ooo_e[i] = tcp_ooo_e[j];
          tcp_ooo_s[j] = tcp_ooo_s[tcp_ooo_n - 1];
          tcp_ooo_e[j] = tcp_ooo_e[tcp_ooo_n - 1];
          tcp_ooo_n--;
          if (i == tcp_ooo_n) i = j;
          j = -1;
        }
      }
      return;
    }
  }
  if (tcp_ooo_n < TCP_OOO_MAX) {
    tcp_ooo_s[tcp_ooo_n] = s;
    tcp_ooo_e[tcp_ooo_n] = e;
    tcp_ooo_n++;
  }
  /* cheio: o trecho fica no anel mas nao conta; o servidor manda de novo */
}

/* Dados novos em ordem: avanca e engole os trechos que agora encostam. */
static void tcp_rx_advance(int n) {
  int i, again = 1;
  tcp_rx_len += n;
  tcp_rcv_nxt += (uint32_t)n;
  while (again) {
    again = 0;
    for (i = 0; i < tcp_ooo_n; i++) {
      if ((int32_t)(tcp_ooo_s[i] - tcp_rcv_nxt) <= 0) {
        int32_t more = (int32_t)(tcp_ooo_e[i] - tcp_rcv_nxt);
        if (more > 0) {
          tcp_rx_len += more;
          tcp_rcv_nxt = tcp_ooo_e[i];
        }
        tcp_ooo_s[i] = tcp_ooo_s[tcp_ooo_n - 1];
        tcp_ooo_e[i] = tcp_ooo_e[tcp_ooo_n - 1];
        tcp_ooo_n--;
        again = 1;
        break;
      }
    }
  }
}

/* Segmento com dados e/ou FIN, em ordem ou nao. */
static void tcp_rx_segment(uint32_t seq, const uint8_t* data, int plen, int fin) {
  int32_t off = (int32_t)(seq - tcp_rcv_nxt);
  int room;
  if (fin) {
    tcp_fin_pending = 1;
    tcp_fin_seq = seq + (uint32_t)plen;
  }
  if (off < 0) {               /* comeco repetido: corta o que ja temos */
    if (-off >= plen) plen = 0;
    else {
      data += -off;
      plen += off;
      seq = tcp_rcv_nxt;
    }
    off = 0;
  }
  room = tcp_rx_cap - tcp_rx_len - off;
  if (plen > room) plen = room > 0 ? room : 0;
  if (plen > 0) {
    tcp_rx_put(off, data, plen);
    if (off == 0) tcp_rx_advance(plen);
    else tcp_ooo_add(seq, seq + (uint32_t)plen);
  }
  if (tcp_fin_pending && tcp_fin_seq == tcp_rcv_nxt && !tcp_fin) {
    tcp_rcv_nxt += 1;
    tcp_fin = 1;
    if (tcp_state == ST_EST) tcp_state = ST_CLOSEWAIT;
  }
}

static int tcp_csum_ok(uint32_t src, uint32_t dst, const uint8_t* seg, int len) {
  uint32_t sum = 0;
  sum += (src >> 16) & 0xFFFFu;
  sum += src & 0xFFFFu;
  sum += (dst >> 16) & 0xFFFFu;
  sum += dst & 0xFFFFu;
  sum += 6;
  sum += (uint32_t)len;
  sum = sum_bytes(sum, seg, len);
  return fold(sum) == 0xFFFFu || fold(sum) == 0;
}

/* Nossa escala de janela: a menor (a partir de TCP_WS) em que o anel inteiro
 * cabe nos 16 bits do cabecalho. Depende so do tcp_rx_cap, que nao muda
 * durante a conexao, entao o SYN e os segmentos seguintes usam a mesma. Com
 * os aneis de 128 e 256 KB continua 3; o "net janela" maior pede 4 ou mais. */
static int tcp_our_ws(void) {
  int ws = TCP_WS;
  while (ws < 14 && (tcp_rx_cap >> ws) > 65535) ws++;
  return ws;
}

static void tcp_raw(uint8_t flags, const uint8_t* data, int len, uint32_t seq, int advance) {
  uint8_t seg[60 + TCP_MSS_TX];
  uint32_t sum;
  uint16_t csum;
  int i;
  int win;
  int hdr = 20;
  int nsack = 0;
  if (len < 0) len = 0;
  if (len > TCP_MSS_TX) len = TCP_MSS_TX;
  /* so a API bloqueante guarda o segmento para reenviar, e ela manda <= 1000 */
  if (advance && len > (int)sizeof(tcp_last)) len = (int)sizeof(tcp_last);
  if ((flags & 0x02) && len == 0) hdr = tcp_rx_cap > 65535 ? 32 : 24;
  else if ((flags & 0x10) && tcp_sack_ok && tcp_ooo_n > 0) {
    nsack = tcp_ooo_n > 3 ? 3 : tcp_ooo_n;
    hdr = 20 + 4 + 8 * nsack;
  }
  mem_set(seg, 0, hdr);
  wr16(seg, tcp_sport);
  wr16(seg + 2, tcp_dport);
  wr32(seg + 4, seq);
  wr32(seg + 8, tcp_rcv_nxt);
  seg[12] = (uint8_t)((hdr / 4) << 4);
  seg[13] = flags;
  win = tcp_rx_cap - tcp_rx_len;
  /* NE2000 (QEMU): a placa nao tem DMA e guarda so o anel (~20 quadros com
   * 32 KB); uma janela maior deixa o par mandar rajadas que transbordam o
   * anel, e cada perda no fim da rajada custava 1,5 s de espera no slirp */
  if (!nlink && win > (PSTOP - PSTART) * 256 - 3 * 1536) win = (PSTOP - PSTART) * 256 - 3 * 1536;
  if (win < 0) win = 0;
  /* no SYN a janela nunca tem escala; depois, so se o servidor aceitou */
  if (tcp_ws_ok && !(flags & 0x02)) win >>= tcp_our_ws();
  if (win > 65535) win = 65535;
  wr16(seg + 14, (uint16_t)win);
  if (flags & 0x02) {
    seg[20] = 2;                /* MSS 1460 */
    seg[21] = 4;
    wr16(seg + 22, 1460);
    if (hdr == 32) {
      seg[24] = 1;              /* NOP, window scale */
      seg[25] = 3;
      seg[26] = 3;
      seg[27] = (uint8_t)tcp_our_ws();
      seg[28] = 1;              /* NOP, NOP, SACK permitido */
      seg[29] = 1;
      seg[30] = 4;
      seg[31] = 2;
    }
  } else if (nsack > 0) {
    seg[20] = 1;                /* NOP, NOP, SACK com os trechos guardados */
    seg[21] = 1;
    seg[22] = 5;
    seg[23] = (uint8_t)(2 + 8 * nsack);
    for (i = 0; i < nsack; i++) {
      wr32(seg + 24 + 8 * i, tcp_ooo_s[i]);
      wr32(seg + 28 + 8 * i, tcp_ooo_e[i]);
    }
  }
  for (i = 0; i < len; i++) seg[hdr + i] = data[i];
  sum = 0;
  sum += (our_ip >> 16) & 0xFFFFu;
  sum += our_ip & 0xFFFFu;
  sum += (tcp_dip >> 16) & 0xFFFFu;
  sum += tcp_dip & 0xFFFFu;
  sum += 6;
  sum += (uint32_t)(hdr + len);
  sum = sum_bytes(sum, seg, hdr + len);
  csum = (uint16_t)~fold(sum);
  if (csum == 0) csum = 0xFFFF;
  wr16(seg + 16, csum);
  if (advance) {
    tcp_last_flags = flags;
    tcp_last_len = len;
    tcp_last_seq = seq;
    for (i = 0; i < len; i++) tcp_last[i] = data[i];
  }
  ip_send(tcp_dip, 6, seg, hdr + len);
  if (advance) {
    if (flags & 0x02) tcp_snd_nxt += 1;
    if (flags & 0x01) tcp_snd_nxt += 1;
    tcp_snd_nxt += (uint32_t)len;
    if ((flags & 0x02) || (int32_t)(tcp_snd_nxt - tcp_snd_max) > 0) tcp_snd_max = tcp_snd_nxt;
  }
}

static void tcp_ack(void) {
  tcp_raw(0x10, 0, 0, tcp_snd_nxt, 0);
}

static void tcp_retransmit(void) {
  tcp_raw(tcp_last_flags, tcp_last, tcp_last_len, tcp_last_seq, 0);
}

static void tcp_input(uint32_t src, const uint8_t* seg, int len) {
  uint16_t sport;
  uint16_t dport;
  uint32_t seq;
  uint32_t ack;
  int doff;
  int flags;
  int plen;
  const uint8_t* data;
  if (tcp_state == ST_CLOSED || len < 20) return;
  if (!tcp_csum_ok(src, our_ip, seg, len)) return;
  sport = rd16(seg);
  dport = rd16(seg + 2);
  if (dport != tcp_sport || sport != tcp_dport || src != tcp_dip) return;
  seq = rd32(seg + 4);
  ack = rd32(seg + 8);
  doff = (seg[12] >> 4) * 4;
  if (doff < 20 || doff > len) return;
  flags = seg[13];
  data = seg + doff;
  plen = len - doff;
  if (flags & 0x04) {
    tcp_rst = 1;
    tcp_state = ST_CLOSED;
    return;
  }
  if (tcp_state == ST_SYN_SENT) {
    if ((flags & 0x12) == 0x12 && ack == tcp_snd_nxt) {
      int o = 20;
      /* opcoes do SYN-ACK: window scale e SACK so valem se vierem aqui */
      while (o < doff) {
        int kind = seg[o];
        int olen;
        if (kind == 0) break;
        if (kind == 1) {
          o++;
          continue;
        }
        if (o + 1 >= doff) break;
        olen = seg[o + 1];
        if (olen < 2 || o + olen > doff) break;
        if (kind == 2 && olen == 4) tcp_snd_mss = rd16(seg + o + 2);
        if (kind == 3 && olen == 3 && tcp_rx_cap > 65535) {
          tcp_ws_ok = 1;
          tcp_snd_ws = seg[o + 2] > 14 ? 14 : seg[o + 2];
        }
        if (kind == 4 && olen == 2 && tcp_rx_cap > 65535) tcp_sack_ok = 1;
        o += olen;
      }
      if (tcp_snd_mss < 64) tcp_snd_mss = 536;
      if (tcp_snd_mss > TCP_MSS_TX) tcp_snd_mss = TCP_MSS_TX;
      tcp_snd_wnd = rd16(seg + 14);    /* a janela do SYN-ACK nao tem escala */
      tcp_dupacks = 0;
      tcp_snd_una = ack;
      tcp_rcv_nxt = seq + 1;
      tcp_state = ST_EST;
      if (plen > 0 || (flags & 0x01))
        tcp_rx_segment(seq + 1, data, plen, flags & 0x01);
      tcp_ack();
    }
    return;
  }
  if (flags & 0x10) {
    uint32_t top = (int32_t)(tcp_snd_max - tcp_snd_nxt) > 0 ? tcp_snd_max : tcp_snd_nxt;
    if ((int32_t)(ack - tcp_snd_una) >= 0 && (int32_t)(top - ack) >= 0) {
      uint32_t w = (uint32_t)rd16(seg + 14) << (tcp_ws_ok ? tcp_snd_ws : 0);
      /* mesmo ACK, sem dado, janela igual, com algo em transito: duplicado
       * (o par recebeu um segmento depois de um buraco) */
      if (ack == tcp_snd_una && plen == 0 && !(flags & 0x01) && w == tcp_snd_wnd &&
          tcp_snd_una != tcp_snd_nxt)
        tcp_dupacks++;
      else if (ack != tcp_snd_una)
        tcp_dupacks = 0;
      tcp_snd_una = ack;
      tcp_snd_wnd = w;
      /* ACK alem do snd_nxt (veio depois de um go-back-N): o par ja tem */
      if ((int32_t)(ack - tcp_snd_nxt) > 0) tcp_snd_nxt = ack;
    }
  }
  if (plen > 0 || (flags & 0x01)) {
    /* em ordem ou nao, guarda; o ACK diz ate onde esta inteiro (e o SACK,
     * o que ja veio depois do buraco) */
    uint32_t before = tcp_rcv_nxt;
    tcp_rx_segment(seq, data, plen, flags & 0x01);
    tcp_ack();
    /* O ACK andou mas ainda ha buraco (duas perdas na mesma janela): um TCP
     * Reno sem SACK (o slirp do QEMU) reenvia so a primeira e espera o
     * relogio (~1,5 s) para a segunda. Mais tres ACKs iguais = 3 duplicados
     * (o primeiro conta como novo), e ele reenvia na hora. Quem usa SACK ve
     * os mesmos trechos e nada muda. */
    if (tcp_rcv_nxt != before && tcp_ooo_n > 0) {
      tcp_ack();
      tcp_ack();
      tcp_ack();
    }
  }
}

static void icmp_rx(uint32_t src, uint8_t ttl, const uint8_t* p, int len) {
  if (len < 8 || len > (int)sizeof(icmp_buf)) return;
  if (fold(sum_bytes(0, p, len)) != 0xFFFFu) return;
  if (p[0] == 8 && p[1] == 0) {
    mem_copy(icmp_buf, p, len);
    icmp_buf[0] = 0;
    wr16(icmp_buf + 2, 0);
    wr16(icmp_buf + 2, ip_checksum(icmp_buf, len));
    ip_send(src, 1, icmp_buf, len);
  } else if (p[0] == 0 && p[1] == 0) {
    if (src == ping_dip && rd16(p + 4) == ping_id && rd16(p + 6) == ping_seq) {
      ping_ttl = ttl;
      ping_got = 1;
    }
  }
}

/* Segunda conexao TCP: escuta. O cliente do navegador continua em tcp_*. */
#define SV_OFF    0
#define SV_LISTEN 1
#define SV_SYN    2
#define SV_EST    3
#define SV_FIN    4

static int sv_state;
static unsigned sv_gen;
static uint16_t sv_port;
static uint16_t sv_rport;
static uint32_t sv_rip;
static uint32_t sv_snd_una, sv_snd_nxt, sv_rcv_nxt;
static uint8_t sv_rx[8192];
static int sv_rx_len;
static int sv_need_syn;
static int sv_need_ack;
static int sv_overflow;
static uint8_t sv_last[1100];
static int sv_last_len;
static uint8_t sv_last_flags;
static uint32_t sv_last_seq;
static uint32_t sv_tx_ms;
static int sv_busy;

static void sv_raw(uint8_t flags, const uint8_t* data, int len, uint32_t seq, int advance) {
  uint8_t seg[24 + 1000];
  uint32_t sum;
  uint16_t csum;
  int i;
  int hdr = 20;
  if (len < 0) len = 0;
  if (len > 1000) len = 1000;
  if ((flags & 0x02) && len == 0) hdr = 24;
  mem_set(seg, 0, hdr);
  wr16(seg, sv_port);
  wr16(seg + 2, sv_rport);
  wr32(seg + 4, seq);
  wr32(seg + 8, sv_rcv_nxt);
  seg[12] = (uint8_t)((hdr / 4) << 4);
  seg[13] = flags;
  wr16(seg + 14, 8192);
  if (hdr == 24) {
    seg[20] = 2;
    seg[21] = 4;
    wr16(seg + 22, 1460);
  }
  for (i = 0; i < len; i++) seg[hdr + i] = data[i];
  sum = 0;
  sum += (our_ip >> 16) & 0xFFFFu;
  sum += our_ip & 0xFFFFu;
  sum += (sv_rip >> 16) & 0xFFFFu;
  sum += sv_rip & 0xFFFFu;
  sum += 6;
  sum += (uint32_t)(hdr + len);
  sum = sum_bytes(sum, seg, hdr + len);
  csum = (uint16_t)~fold(sum);
  if (csum == 0) csum = 0xFFFF;
  wr16(seg + 16, csum);
  if (advance) {
    sv_last_flags = flags;
    sv_last_len = len;
    sv_last_seq = seq;
    for (i = 0; i < len; i++) sv_last[i] = data[i];
  }
  ip_send(sv_rip, 6, seg, hdr + len);
  time_poll();
  sv_tx_ms = ms_now;
  if (advance) {
    if (flags & 0x02) sv_snd_nxt += 1;
    if (flags & 0x01) sv_snd_nxt += 1;
    sv_snd_nxt += (uint32_t)len;
  }
}

static void sv_reset_listen(void) {
  sv_state = SV_LISTEN;
  sv_rx_len = 0;
  sv_need_syn = 0;
  sv_need_ack = 0;
  sv_overflow = 0;
}

static void srv_input(uint32_t src, const uint8_t* seg, int len) {
  uint16_t sport, dport;
  uint32_t seq, ack;
  int doff, flags, plen;
  const uint8_t* data;
  if (sv_state == SV_OFF || len < 20) return;
  if (!tcp_csum_ok(src, our_ip, seg, len)) return;
  sport = rd16(seg);
  dport = rd16(seg + 2);
  if (dport != sv_port) return;
  seq = rd32(seg + 4);
  ack = rd32(seg + 8);
  doff = (seg[12] >> 4) * 4;
  if (doff < 20 || doff > len) return;
  flags = seg[13];
  data = seg + doff;
  plen = len - doff;
  if ((flags & 0x02) && !(flags & 0x10)) {
    /* SYN repetido do mesmo par: so reenvia o SYN-ACK. Um SYN atrasado
     * depois de ESTABLISHED nao pode derrubar a conexao em andamento. */
    if (sv_state == SV_SYN && src == sv_rip && sport == sv_rport) {
      sv_need_syn = 1;
      return;
    }
    /* ESTABLISHED: SYN atrasado nao derruba a conexao. Fechando (FIN) ou
     * escutando (LISTEN): o proximo SYN pode abrir a conexao nova. */
    if (sv_state == SV_EST || sv_state == SV_SYN) return;
    sv_rip = src;
    sv_rport = sport;
    sv_rcv_nxt = seq + 1;
    tcp_isn += 0x10000u + (ms_now & 0xFFFFu);
    if (tcp_isn < 0x1000u) tcp_isn = 0x20000000u;
    sv_snd_una = tcp_isn;
    sv_snd_nxt = tcp_isn;
    sv_rx_len = 0;
    sv_overflow = 0;
    sv_need_ack = 0;
    sv_need_syn = 1;
    sv_gen++;
    if (sv_gen == 0) sv_gen = 1;
    sv_state = SV_SYN;
    return;
  }
  if (sv_state == SV_LISTEN) return;
  if (src != sv_rip || sport != sv_rport) return;
  if (flags & 0x04) {
    sv_reset_listen();
    return;
  }
  if (flags & 0x10) {
    if ((int32_t)(ack - sv_snd_una) >= 0 && (int32_t)(sv_snd_nxt - ack) >= 0)
      sv_snd_una = ack;
    if (sv_state == SV_SYN && ack == sv_snd_nxt)
      sv_state = SV_EST;
    if (sv_state == SV_FIN && (int32_t)(sv_snd_una - sv_snd_nxt) >= 0)
      sv_reset_listen();
  }
  if (sv_state != SV_EST && sv_state != SV_FIN) return;
  if (plen > 0 && seq == sv_rcv_nxt) {
    int i;
    if (sv_rx_len + plen > (int)sizeof(sv_rx)) {
      sv_overflow = 1;
    } else {
      for (i = 0; i < plen; i++) sv_rx[sv_rx_len + i] = data[i];
      sv_rx_len += plen;
      sv_rcv_nxt += (uint32_t)plen;
      sv_need_ack = 1;
    }
  } else if (plen > 0) {
    sv_need_ack = 1;
  }
  if ((flags & 0x01) && seq + (uint32_t)(plen > 0 && seq == sv_rcv_nxt - (uint32_t)plen ? plen : 0) == sv_rcv_nxt) {
    sv_rcv_nxt += 1;
    sv_need_ack = 1;
  }
}

static void srv_pump(void) {
  if (sv_state == SV_OFF || sv_busy) return;
  sv_busy = 1;
  if (sv_overflow) {
    sv_raw(0x04, 0, 0, sv_snd_nxt, 0);
    sv_reset_listen();
    sv_busy = 0;
    return;
  }
  if (sv_need_syn && sv_state == SV_SYN) {
    sv_need_syn = 0;
    sv_raw(0x12, 0, 0, sv_snd_nxt, 1);
  }
  if (sv_need_ack && (sv_state == SV_EST || sv_state == SV_FIN || sv_state == SV_SYN)) {
    sv_need_ack = 0;
    if (sv_state == SV_EST)
      sv_raw(0x10, 0, 0, sv_snd_nxt, 0);
  }
  if ((sv_state == SV_SYN || sv_state == SV_FIN) &&
      (int32_t)(sv_snd_nxt - sv_snd_una) > 0 &&
      ms_now - sv_tx_ms > 400) {
    sv_raw(sv_last_flags, sv_last, sv_last_len, sv_last_seq, 0);
  }
  sv_busy = 0;
}

void net_srv_listen(int port) {
  if (port <= 0 || port > 65535) return;
  sv_port = (uint16_t)port;
  sv_reset_listen();
}

void net_srv_stop(void) {
  if (sv_state == SV_SYN || sv_state == SV_EST || sv_state == SV_FIN)
    sv_raw(0x04, 0, 0, sv_snd_nxt, 0);
  sv_state = SV_OFF;
  sv_port = 0;
  sv_rx_len = 0;
  sv_need_syn = 0;
  sv_need_ack = 0;
  sv_overflow = 0;
  sv_busy = 0;
  sv_gen++;
  if (sv_gen == 0) sv_gen = 1;
}

int net_srv_take(char* buf, int cap) {
  int i, hend, body, have, need;
  int clen = -1;
  if (!buf || cap < 2 || sv_state != SV_EST) return 0;
  hend = -1;
  for (i = 0; i + 3 < sv_rx_len; i++) {
    if (sv_rx[i] == '\r' && sv_rx[i + 1] == '\n' &&
        sv_rx[i + 2] == '\r' && sv_rx[i + 3] == '\n') {
      hend = i + 4;
      break;
    }
  }
  if (hend < 0) return 0;
  for (i = 0; i + 15 < hend; i++) {
    const char* k = "content-length:";
    int j = 0;
    while (k[j] && i + j < hend) {
      char c = (char)sv_rx[i + j];
      if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
      if (c != k[j]) break;
      j++;
    }
    if (k[j]) continue;
    while (i + j < hend && sv_rx[i + j] == ' ') j++;
    clen = 0;
    while (i + j < hend && sv_rx[i + j] >= '0' && sv_rx[i + j] <= '9') {
      clen = clen * 10 + sv_rx[i + j] - '0';
      j++;
    }
    break;
  }
  body = sv_rx_len - hend;
  need = clen < 0 ? 0 : clen;
  if (body < need) return 0;
  have = hend + (need > 0 ? need : body);
  if (clen < 0) have = hend;
  if (have >= cap) {
    sv_overflow = 1;
    return -1;
  }
  for (i = 0; i < have; i++) buf[i] = (char)sv_rx[i];
  buf[have] = 0;
  sv_rx_len = 0;
  return have;
}

static int sv_wait_una(uint32_t goal) {
  uint32_t t0;
  time_poll();
  t0 = ms_now;
  while ((int32_t)(sv_snd_una - goal) < 0) {
    if (sv_state == SV_LISTEN || sv_state == SV_OFF) return -1;
    nic_poll();
    time_poll();
    if (ms_now - t0 > 3000u) return -1;
    /* O ACK pode vir da VM do WSL (NAT no WSL.EXE, outra CPU), que precisa
     * do BKL para entregar o pacote: preso aqui com ele, so via o fim dos 3 s. */
    kt_bkl_breathe();
  }
  return 0;
}

unsigned net_srv_gen(void) { return sv_gen; }

int net_srv_write(const void* data, int len, int fin) {
  const uint8_t* p = (const uint8_t*)data;
  int left;
  if (sv_state != SV_EST || len < 0) return -1;
  left = len;
  if (left == 0 && fin) {
    sv_raw(0x11, 0, 0, sv_snd_nxt, 1);
    if (sv_wait_una(sv_snd_nxt) < 0) {
      sv_reset_listen();
      return -1;
    }
  }
  while (left > 0) {
    int n = left > 1000 ? 1000 : left;
    int last = fin && n == left;
    uint32_t goal;
    sv_raw(last ? 0x19 : 0x18, p, n, sv_snd_nxt, 1);
    goal = sv_snd_nxt;
    p += n;
    left -= n;
    if (sv_wait_una(goal) < 0) {
      sv_reset_listen();
      return -1;
    }
  }
  if (fin) {
    sv_state = SV_FIN;
    sv_rx_len = 0;
  }
  return 0;
}

int net_srv_send(const void* data, int len) {
  return net_srv_write(data, len, 1);
}

static int ks_rx(uint32_t src, const uint8_t* seg, int len);
static int ks_busy(void);

static void ip_rx(const uint8_t* p, int len) {
  int ihl;
  int total;
  uint16_t got;
  uint8_t hdr[60];
  uint32_t src;
  uint32_t dst;
  int plen;
  if (len < 20) return;
  if ((p[0] >> 4) != 4) return;
  ihl = (p[0] & 0x0F) * 4;
  if (ihl < 20 || ihl > 60 || ihl > len) return;
  total = rd16(p + 2);
  if (total < ihl || total > len) return;
  if ((rd16(p + 6) & 0x3FFF) != 0) return;
  dst = rd32(p + 16);
  /* Sem endereco (DHCP no meio), o UDP para a porta 68 tambem entra. */
  if (dst != our_ip && !(p[9] == 17 && (dst == 0xFFFFFFFFu || our_ip == 0))) return;
  mem_copy(hdr, p, ihl);
  got = rd16(p + 10);
  hdr[10] = 0;
  hdr[11] = 0;
  if (ip_checksum(hdr, ihl) != got) return;
  src = rd32(p + 12);
  plen = total - ihl;
  if (p[9] == 17) udp_rx(src, p + ihl, plen);
  else if (p[9] == 6) {
    /* Os soquetes k_sock_* tem TCB proprio; o resto vai para o TCB da API
     * bloqueante (as globais tcp_*), que so vale fora de um soquete. */
    if (!ks_rx(src, p + ihl, plen) && !ks_busy()) tcp_input(src, p + ihl, plen);
    srv_input(src, p + ihl, plen);
  }
  else if (p[9] == 1) icmp_rx(src, p[8], p + ihl, plen);
}

/* ---- desvio para o NAT do WSL.EXE (net_tap_*) ----
 * Pacotes IP para o nosso IP cujas portas TCP/UDP (ou id de eco ICMP, ou o
 * pacote original dentro de um erro ICMP) caem em [tap_lo, tap_hi] nao
 * passam pela pilha: vao para uma fila que o NAT da VM le. */
#define TAP_Q 256
static int tap_on;
static uint16_t tap_lo, tap_hi;
static uint8_t tap_buf[TAP_Q][1514];
static uint16_t tap_len[TAP_Q];
static uint32_t tap_h, tap_t;

static int tap_port(uint16_t p) { return p >= tap_lo && p <= tap_hi; }

static void tap_copy(uint8_t* d, const uint8_t* s, int n) {
  while (n-- > 0) *d++ = *s++;
}

static int tap_match(const uint8_t* ip, int len) {
  int ihl;
  const uint8_t* l4;
  if (len < 20 || (ip[0] >> 4) != 4) return 0;
  ihl = (ip[0] & 15) * 4;
  if (ihl < 20 || len < ihl + 8 || rd32(ip + 16) != our_ip) return 0;
  if (rd16(ip + 6) & 0x3FFF) return 0; /* fragmento */
  l4 = ip + ihl;
  if (ip[9] == 6 || ip[9] == 17) return tap_port(rd16(l4 + 2));
  if (ip[9] == 1) {
    if (l4[0] == 0) return tap_port(rd16(l4 + 4));
    if ((l4[0] == 3 || l4[0] == 11) && len >= ihl + 8 + 28) {
      const uint8_t* in = l4 + 8;
      int ih = (in[0] & 15) * 4;
      if (ih < 20 || len < ihl + 8 + ih + 8) return 0;
      if (in[9] == 6 || in[9] == 17) return tap_port(rd16(in + ih));
      if (in[9] == 1) return tap_port(rd16(in + ih + 4));
    }
  }
  return 0;
}

int net_tap_open(uint16_t lo, uint16_t hi) {
  if (!nic_ok || lo > hi) return -1;
  tap_lo = lo;
  tap_hi = hi;
  tap_h = tap_t = 0;
  tap_on = 1;
  return 0;
}

void net_tap_close(void) { tap_on = 0; }

int net_tap_recv(uint8_t* buf, int cap) {
  int n;
  if (!tap_on) return -1;
  if (tap_h == tap_t && !polling) nic_poll();
  if (tap_h == tap_t) return 0;
  n = tap_len[tap_t % TAP_Q];
  if (n > cap) n = cap;
  tap_copy(buf, tap_buf[tap_t % TAP_Q], n);
  tap_t++;
  return n;
}

/* ---- loopback: pacotes IP para o nosso proprio IP ----
 * A placa nao devolve o que manda para si mesma. O que vai para o nosso IP
 * (a resposta da API para a VM do WSL, o pedido dela entrando pelo NAT) fica
 * nesta fila e o nic_poll entrega ao ip_rx; o que cai nas portas do NAT vai
 * direto para a fila dele (tap). */
#define LOOP_Q 64
static uint8_t loop_buf[LOOP_Q][1500];
static uint16_t loop_len[LOOP_Q];
static uint32_t loop_h, loop_t;

static int loop_put(const uint8_t* ip, int len) {
  if (len < 20 || len > 1500) return -1;
  if (loop_h - loop_t >= LOOP_Q) return -2;
  tap_copy(loop_buf[loop_h % LOOP_Q], ip, len);
  loop_len[loop_h % LOOP_Q] = (uint16_t)len;
  loop_h++;
  return 0;
}

static int loop_out(const uint8_t* ip, int len) {
  if (tap_on && tap_match(ip, len)) {
    if (tap_h - tap_t >= TAP_Q) return -2;
    tap_copy(tap_buf[tap_h % TAP_Q], ip, len);
    tap_len[tap_h % TAP_Q] = (uint16_t)len;
    tap_h++;
    return 0;
  }
  return loop_put(ip, len);
}

/* no nic_poll (com polling = 1): o que esta na fila do loopback entra na pilha */
static void loop_drain(void) {
  static uint8_t pkt[1500];
  int n, k;
  for (k = 0; k < 64 && loop_t != loop_h; k++) {
    n = loop_len[loop_t % LOOP_Q];
    tap_copy(pkt, loop_buf[loop_t % LOOP_Q], n);
    loop_t++;
    ip_rx(pkt, n);
  }
}

int net_tap_send(const uint8_t* ip, int len) {
  static uint8_t f[1514];
  uint32_t dst, hop;
  int i;
  if (!tap_on || len < 20 || len > 1500) return -1;
  dst = rd32(ip + 16);
  /* a VM falando com o proprio SODOS (API em 10.0.3.2 ou no nosso IP) */
  if (our_ip && dst == our_ip) return loop_put(ip, len);
  hop = ((dst ^ our_ip) & our_mask) ? our_gw : dst;
  if (arp_resolve(hop, f) != 0) return -2;
  for (i = 0; i < 6; i++) f[6 + i] = our_mac[i];
  wr16(f + 12, 0x0800);
  tap_copy(f + 14, ip, len);
  return ne_tx(f, len + 14);
}

static void eth_rx(const uint8_t* f, int len) {
  uint16_t typ;
  if (len < 14) return;
  if (!mac_eq(f, our_mac) && !mac_bcast(f)) return;
  typ = rd16(f + 12);
  if (typ == 0x0806) arp_rx(f, len);
  else if (typ == 0x0800) {
    if (tap_on && tap_match(f + 14, len - 14)) {
      if (tap_h - tap_t < TAP_Q) {
        int n = len - 14 > 1514 ? 1514 : len - 14;
        tap_copy(tap_buf[tap_h % TAP_Q], f + 14, n);
        tap_len[tap_h % TAP_Q] = (uint16_t)n;
        tap_h++;
      }
      return;
    }
    ip_rx(f + 14, len - 14);
  }
}

static int ne_rx_one(void) {
  uint8_t curr;
  uint8_t bnry;
  uint8_t page;
  uint8_t hdr[4];
  int count;
  int len;
  uint8_t next;
  uint8_t nb;
  ne_out(0x00, 0x62);
  curr = ne_in(0x07);
  ne_out(0x00, 0x22);
  bnry = ne_in(0x03);
  page = (uint8_t)(bnry + 1);
  if (page >= PSTOP) page = PSTART;
  if (page == curr) return 0;
  ne_dma_read((uint16_t)(page << 8), hdr, 4);
  count = hdr[2] | (hdr[3] << 8);
  next = hdr[1];
  if ((hdr[0] & 0x01) == 0 || count < 18 || count > 1518 ||
      next < PSTART || next >= PSTOP) {
    nb = (uint8_t)(curr - 1);
    if (nb < PSTART) nb = PSTOP - 1;
    ne_out(0x03, nb);
    return 0;
  }
  len = count - 4;
  if (len > (int)sizeof(rxframe)) len = (int)sizeof(rxframe);
  ne_dma_read((uint16_t)((page << 8) + 4), rxframe, len);
  nb = (uint8_t)(next - 1);
  if (next == PSTART) nb = PSTOP - 1;
  ne_out(0x03, nb);
  eth_rx(rxframe, len);
  return 1;
}

static void nic_poll(void) {
  int n = 0;
  time_poll();
  if (!nic_ok || polling) return;
  polling = 1;
  if (nlink) {
    int len;
    /* 64 por volta: com a janela grande chegam rajadas e a fila da placa
     * enchia entre uma leitura e outra */
    while (n++ < 64 && (len = nlink->rx(rxframe, (int)sizeof(rxframe))) > 0) eth_rx(rxframe, len);
  } else {
    while (n++ < 64 && ne_rx_one()) {}
  }
  if (loop_t != loop_h) loop_drain();
  polling = 0;
  srv_pump();
  httpd_poll();
}

/* Daqui (o laco do teclado e o do desktop) e nunca de dentro de uma espera
 * da pilha: o tick da placa e o DHCP podem mandar quadros (txframe). */
void net_poll(void) {
  static int ticking;
  nic_poll();
  if (ticking) return;
  ticking = 1;
  if (nlink && nlink->tick) nlink->tick();
  dhcp_tick();
  ticking = 0;
}

static int ne_reset(uint16_t io) {
  int i;
  uint8_t prom[32];
  nic_io = io;
  outb((uint16_t)(io + 0x1F), inb((uint16_t)(io + 0x1F)));
  for (i = 0; i < 100000; i++) {
    if (inb((uint16_t)(io + 0x07)) & 0x80) break;
  }
  outb(io, 0x21);
  outb((uint16_t)(io + 0x0E), 0x49);
  outb((uint16_t)(io + 0x0A), 0);
  outb((uint16_t)(io + 0x0B), 0);
  outb((uint16_t)(io + 0x0C), 0x20);
  outb((uint16_t)(io + 0x0D), 0x02);
  outb((uint16_t)(io + 0x0A), 32);
  outb((uint16_t)(io + 0x0B), 0);
  outb((uint16_t)(io + 0x08), 0);
  outb((uint16_t)(io + 0x09), 0);
  outb(io, 0x0A);
  for (i = 0; i < 16; i++) {
    uint16_t w = inw((uint16_t)(io + 0x10));
    prom[i * 2] = (uint8_t)w;
    prom[i * 2 + 1] = (uint8_t)(w >> 8);
  }
  for (i = 0; i < 6; i++) our_mac[i] = prom[i * 2];
  {
    /* 32 KB? escreve em 0x9000 e em 0x5000 (onde cairia um espelho de 16 KB)
     * e confere 0x9000 */
    uint8_t a[32], b[32], r[32];
    int ok = 1;
    for (i = 0; i < 32; i++) {
      a[i] = (uint8_t)(0xA5 ^ (i * 29));
      b[i] = (uint8_t)(0x3C ^ (i * 53));
    }
    ne_dma_write(0x9000, a, 32);
    ne_dma_write(0x5000, b, 32);
    ne_dma_read(0x9000, r, 32);
    for (i = 0; i < 32; i++)
      if (r[i] != a[i]) ok = 0;
    ne_pstop = ok ? 0xC0 : 0x80;
    serial_puts(ok ? "[net] ne2000 32 KB, anel 0x46-0xC0\n" : "[net] ne2000 16 KB, anel 0x46-0x80\n");
  }
  outb(io, 0x21);
  outb((uint16_t)(io + 0x07), 0xFF);
  outb((uint16_t)(io + 0x01), PSTART);
  outb((uint16_t)(io + 0x02), PSTOP);
  outb((uint16_t)(io + 0x03), PSTART);
  outb((uint16_t)(io + 0x04), TXPAGE);
  outb((uint16_t)(io + 0x0F), 0x00);
  outb(io, 0x61);
  for (i = 0; i < 6; i++) outb((uint16_t)(io + 1 + i), our_mac[i]);
  for (i = 0; i < 8; i++) outb((uint16_t)(io + 8 + i), 0);
  outb((uint16_t)(io + 0x07), PSTART + 1);
  outb(io, 0x21);
  outb((uint16_t)(io + 0x0C), 0x04);
  outb((uint16_t)(io + 0x0D), 0x00);
  outb(io, 0x22);
  if (our_mac[0] == 0xFF && our_mac[1] == 0xFF) return -1;
  return 0;
}

static int nic_find(uint16_t* io_out) {
  uint8_t dev;
  uint8_t fun;
  for (dev = 0; dev < 32; dev++) {
    for (fun = 0; fun < 8; fun++) {
      uint32_t id = pci_r32(dev, fun, 0);
      uint32_t bar;
      uint32_t cmd;
      if (id == 0xFFFFFFFFu) {
        if (fun == 0) break;
        continue;
      }
      if (id != 0x802910ECu) {
        if (fun == 0) {
          uint8_t ht = (uint8_t)(pci_r32(dev, 0, 0x0C) >> 16);
          if ((ht & 0x80u) == 0) break;
        }
        continue;
      }
      bar = pci_r32(dev, fun, 0x10);
      if ((bar & 1u) == 0 || (bar & ~3u) == 0) {
        pci_w32(dev, fun, 0x10, 0x0000C101u);
        bar = pci_r32(dev, fun, 0x10);
      }
      cmd = pci_r32(dev, fun, 0x04);
      pci_w32(dev, fun, 0x04, (cmd & 0x0000FFFFu) | 1u);
      *io_out = (uint16_t)(bar & ~3u);
      return *io_out ? 0 : -1;
    }
  }
  return -1;
}

static void gate_set(uint32_t magic, uint32_t c, uint32_t s, uint32_t r, uint32_t cl) {
  volatile uint32_t* g = (volatile uint32_t*)GATE;
  g[0] = magic;
  g[1] = c;
  g[2] = s;
  g[3] = r;
  g[4] = cl;
}

static int api_connect(const char* host, int port);
static int api_send(const void* data, int len);
static int api_recv(void* data, int cap);
static void api_close(void);

static uint32_t fn_bits(void* fp) {
  uint32_t u = 0;
  mem_copy(&u, &fp, 4);
  return u;
}

static int tcp_wait_una(void) {
  uint32_t spins = 0;
  int tries = 0;
  uint32_t goal = tcp_snd_nxt;
  uint32_t t0;
  time_poll();
  t0 = ms_now;
  while (!tcp_rst && tcp_state != ST_CLOSED) {
    nic_poll();
    if ((int32_t)(tcp_snd_una - goal) >= 0) return 0;
    {
      int w = wait_done(&spins, t0, 500, 2500000u);
      if (w == 2) return -3;
      if (!w) continue;
    }
    spins = 0;
    time_poll();
    t0 = ms_now;
    if (++tries >= 8) return -1;
    tcp_retransmit();
  }
  return -1;
}

static uint16_t tcp_new_port(void) {
  uint16_t p = tcp_ephem++;
  if (tcp_ephem < 49152 || tcp_ephem > 64000) tcp_ephem = 49152;
  return p;
}

static uint32_t tcp_new_isn(void) {
  time_poll();
  tcp_isn += 0x10000u + (ms_now & 0xFFFFu);
  if (tcp_isn < 0x1000u) tcp_isn = 0x20000000u;
  return tcp_isn;
}

/* Porta e numero de sequencia novos a cada tentativa: o mesmo 4-tuple
 * em TIME_WAIT no servidor recusava o segundo acesso ao mesmo site. */
static int tcp_connect_ip(uint32_t ip, int port) {
  int attempt;
  for (attempt = 0; attempt < 3; attempt++) {
    int saw_rst;
    api_close();
    tcp_rst = 0;
    tcp_fin = 0;
    tcp_rx_len = 0;
    tcp_rx_head = 0;
    tcp_ooo_n = 0;
    tcp_ws_ok = 0;
    tcp_sack_ok = 0;
    tcp_fin_pending = 0;
    tcp_dip = ip;
    tcp_dport = (uint16_t)port;
    tcp_sport = tcp_new_port();
    tcp_snd_una = tcp_new_isn();
    tcp_snd_nxt = tcp_snd_una;
    tcp_rcv_nxt = 0;
    tcp_state = ST_SYN_SENT;
    tcp_raw(0x02, 0, 0, tcp_snd_nxt, 1);
    {
      int u = tcp_wait_una();
      if (u == -3) return -3;
      if (u == 0 && tcp_state != ST_CLOSED && tcp_state != ST_SYN_SENT)
        return 0;
    }
    saw_rst = tcp_rst;
    tcp_state = ST_CLOSED;
    if (!saw_rst) return -1;
  }
  return -1;
}

static int api_connect(const char* host, int port) {
  uint32_t ips[4];
  int n;
  int i;
  if (!nic_ok || !host || port <= 0 || port > 65535) return -1;
  n = dns_lookup(host, ips, 4, 0);
  if (n == -3) return -3;
  if (n <= 0) {
    serial_puts("[net] dns falhou\n");
    return -1;
  }
  for (i = 0; i < n; i++) {
    int c = tcp_connect_ip(ips[i], port);
    if (c == -3) return -3;
    if (c == 0) return 0;
  }
  tcp_state = ST_CLOSED;
  net_note("tcp sem resposta de ", ips[0]);
  return -1;
}

static int api_send(const void* data, int len) {
  const uint8_t* p = (const uint8_t*)data;
  int left;
  if (!nic_ok || tcp_state != ST_EST || !data || len < 0) return -1;
  left = len;
  while (left > 0) {
    int n = left > 1000 ? 1000 : left;
    tcp_raw(0x18, p, n, tcp_snd_nxt, 1);
    {
      int u = tcp_wait_una();
      if (u == -3) return -3;
      if (u < 0) return -1;
    }
    p += n;
    left -= n;
  }
  return len;
}

static int api_recv(void* data, int cap) {
  uint8_t* dst = (uint8_t*)data;
  uint32_t spins = 0;
  uint32_t t0;
  extern int gui_input_pending(void);
  if (!nic_ok || !data || cap < 2) return -1;
  /* O clique ganha dos bytes ja recebidos: um download rapido nao esconde a tecla. */
  sched_yield();
  if (vt_bg()) vt_yield(0);
  if (gui_input_pending()) return -3;
  time_poll();
  t0 = ms_now;
  for (;;) {
    int n;
    int i;
    nic_poll();
    if (gui_input_pending()) return -3;
    if (tcp_rst) return -1;
    n = tcp_rx_len;
    if (n > cap - 1) n = cap - 1;
    if (n > 0) {
      int mask = tcp_rx_cap - 1;
      int was_small = tcp_rx_cap - tcp_rx_len < 2 * 1460;
      for (i = 0; i < n; i++) dst[i] = tcp_rx[(tcp_rx_head + i) & mask];
      dst[n] = 0;
      tcp_rx_head = (tcp_rx_head + n) & mask;
      tcp_rx_len -= n;
      /* janela grande: so avisa quando ela estava quase fechada (os ACKs
       * dos segmentos ja levam a janela atualizada) */
      if (was_small || tcp_rx_cap <= 65535) tcp_ack();
      return n;
    }
    if (tcp_fin || tcp_state == ST_CLOSED || tcp_state == ST_CLOSEWAIT) return 0;
    {
      int w = wait_done(&spins, t0, 8000, 40000000u);
      if (w == 2) return -3;
      if (w) return -1;
    }
  }
}

static void api_close(void) {
  if (tcp_state == ST_EST || tcp_state == ST_CLOSEWAIT) {
    tcp_raw(0x11, 0, 0, tcp_snd_nxt, 1);
  }
  tcp_state = ST_CLOSED;
  tcp_rx_len = 0;
  tcp_rx_head = 0;
  tcp_ooo_n = 0;
}

/* Para poll()/select do espaco de usuario: ha quanto ler agora? -1 quando
 * nao ha conexao ou o fluxo acabou (o dono deve entao ler o resto com
 * net_tcp_recv, que devolve 0 no fim). */
int net_tcp_pending(void) {
  if (tcp_state == ST_EST || tcp_state == ST_CLOSEWAIT) {
    if (tcp_rx_len > 0) return tcp_rx_len;
    if (tcp_fin || tcp_state == ST_CLOSEWAIT) return -1;
    return 0;
  }
  return -1;
}

/* ---- Soquetes TCP nao bloqueantes (k_sock_*) ------------------------------
 * Varias conexoes ao mesmo tempo para programas com laco de eventos (o
 * Firefox). Cada soquete guarda o proprio TCB (as mesmas variaveis tcp_* da
 * API bloqueante) e o carrega nas globais so enquanto trabalha nele: a logica
 * TCP (tcp_raw, tcp_input, tcp_rx_segment) e a mesma. Nada aqui espera: o
 * envio vai para uma fila, um segmento por vez (como a API bloqueante), e a
 * retransmissao anda em net_sock_pump, que quem faz poll chama. */
/* Vagas hibridas: as KS_FIXED primeiras sao estaticas e ficam com os buffers
 * entre usos (alocados no primeiro connect, nunca devolvidos: no maximo
 * KS_FIXED * 192 KB). Da KS_FIXED ate a KS_MAX, a vaga (struct e buffers)
 * nasce no connect e volta para a arena quando o soquete termina. O Firefox
 * guarda varias conexoes ociosas no pool HTTP, e o WINE divide as vagas com
 * ele. KS_MAX <= SOCK_MAX do Firefox (fds 4000..4999). */
#define KS_FIXED 100
#define KS_MAX 1000
#define KS_RX (128 * 1024)   /* potencia de 2: o anel usa mascara */
#define KS_TXQ (64 * 1024)

struct tcb_ctx {
  int state, rst, fin;
  uint16_t sport, dport;
  uint32_t dip, snd_una, snd_nxt, rcv_nxt;
  uint8_t* rx;
  int rx_cap, rx_head, rx_len, ws_ok, sack_ok;
  uint32_t ooo_s[TCP_OOO_MAX], ooo_e[TCP_OOO_MAX];
  int ooo_n, fin_pending;
  uint32_t fin_seq;
  uint32_t snd_wnd, snd_max;
  int snd_ws, snd_mss, dupacks;
  uint8_t last[1000];
  int last_len;
  uint8_t last_flags;
  uint32_t last_seq;
};

struct ksock {
  int used;
  int slot;            /* indice em ks_tab (handle = slot + 1) */
  int dyn;             /* vaga dinamica: volta para a arena no ks_free */
  uint32_t owner;      /* programa que abriu (mod_current_pid) */
  struct tcb_ctx t;
  uint8_t* rxbuf;      /* KS_RX; nas vagas fixas fica com o slot entre usos */
  uint8_t* txq;        /* KS_TXQ: dados sem ACK + dados ainda nao enviados */
  int txq_off, txq_len;
  uint32_t txq_seq;    /* sequencia de txq[txq_off] (= snd_una enquanto ha dado) */
  uint32_t una_seen;   /* snd_una da ultima volta: diz se o ACK andou */
  uint32_t cwnd, ssthresh;
  uint32_t tx_ms;      /* relogio da retransmissao (reinicia quando o ACK anda) */
  int tries;
  int err;             /* errno do Linux, 0 = nenhum */
  int est;             /* ja chegou a ESTABLISHED */
  int closing, fin_sent;
  uint32_t close_ms;
};

static struct ksock ks_fixed[KS_FIXED];
static struct ksock* ks_tab[KS_MAX];  /* 0 = vaga dinamica ainda nao alocada */
static int ks_hi = KS_FIXED;          /* vagas KS_FIXED..ks_hi-1 podem existir */
static int ks_dyn_n;                  /* vagas dinamicas vivas (para o log) */
#define KS(i) (ks_tab[i])

static void ks_tab_init(void) {
  static int done;
  int i;
  if (done) return;
  for (i = 0; i < KS_FIXED; i++) {
    ks_fixed[i].slot = i;
    ks_tab[i] = &ks_fixed[i];
  }
  done = 1;
}

/* Anel de recepcao dos soquetes (net janela, 19/12/2026): com 128 KB e ~50 ms
 * de ida e volta efetiva (o laco do WIN le a placa) cada conexao parava em
 * ~2,5 MB/s. ks_rx_want = tamanho para os soquetes NOVOS (0 = KS_RX);
 * ks_rx_until = net_ms() em que ele volta sozinho a 0 (0 = sem prazo), para
 * um teste que derrube a rede se desfazer sem ninguem mexer. Soquete aberto
 * fica com o anel com que nasceu. ks_rx_sz = tamanho do rxbuf de cada vaga
 * (0 = KS_RX): as fixas guardam o anel entre usos. Variaveis novas, sem
 * mudar struct: a troca a quente (TROCA /N) vale. */
static uint32_t ks_rx_want;
static uint32_t ks_rx_until;
static uint32_t ks_rx_sz[KS_MAX];

static uint32_t ks_rx_now(void) {
  if (ks_rx_want && ks_rx_until && (int32_t)(net_ms() - ks_rx_until) >= 0) {
    ks_rx_want = 0;
    ks_rx_until = 0;
    serial_puts("[net] janela: o prazo acabou; soquetes novos voltam a 128 KB\n");
  }
  return ks_rx_want ? ks_rx_want : (uint32_t)KS_RX;
}

/* kb: 0 volta a KS_RX; senao potencia de 2 entre 64 e 4096. secs: 0 = fixa. */
int net_sock_janela(uint32_t kb, uint32_t secs) {
  uint32_t b = kb * 1024u;
  if (kb && (kb < 64 || kb > 4096 || (b & (b - 1)))) return -1;
  ks_rx_want = (b == (uint32_t)KS_RX) ? 0 : b;
  ks_rx_until = (ks_rx_want && secs) ? net_ms() + secs * 1000u : 0;
  if (ks_rx_want && ks_rx_until == 0 && secs) ks_rx_until = 1;
  return 0;
}

/* Confirma o tamanho atual (tira o prazo). 0 se havia o que confirmar. */
int net_sock_janela_ok(void) {
  ks_rx_now();
  if (!ks_rx_want || !ks_rx_until) return -1;
  ks_rx_until = 0;
  return 0;
}

/* KB dos soquetes novos, segundos ate voltar (0 = fixa), vagas com anel
 * maior e com o padrao. */
void net_sock_janela_info(uint32_t* kb, uint32_t* resta, uint32_t* grandes, uint32_t* padrao) {
  uint32_t w = ks_rx_now(), g = 0, p = 0;
  int i;
  *kb = w / 1024u;
  *resta = (ks_rx_want && ks_rx_until) ? (ks_rx_until - net_ms() + 999u) / 1000u : 0;
  ks_tab_init();
  for (i = 0; i < ks_hi; i++) {
    struct ksock* k = KS(i);
    if (!k || !k->rxbuf) continue;
    if (ks_rx_sz[i]) g++;
    else p++;
  }
  *grandes = g;
  *padrao = p;
}

/* Anel maior que o padrao vem de acima de 4 GB (hmalloc): o heap alto dos
 * programas fica abaixo de 4 GB e e o que o WINE32 e o Firefox disputam. O
 * de 128 KB continua no umalloc_top. Solta pelo endereco. */
static uint8_t* ks_rx_alloc(uint32_t n) {
  if (n == (uint32_t)KS_RX) return (uint8_t*)umalloc_top(KS_RX);
  return hm_ready() ? (uint8_t*)hmalloc(n) : 0;
}

static void ks_rx_free(uint8_t* p) {
  if (!p) return;
  if ((uint64_t)(uintptr_t)p >= 0x100000000ull) hfree(p);
  else ufree(p);
}

static struct tcb_ctx ks_legacy;   /* o TCB da API bloqueante enquanto um soquete ocupa as globais */
static struct ksock* ks_cur;

static void ctx_save(struct tcb_ctx* c) {
  int i;
  c->state = tcp_state; c->rst = tcp_rst; c->fin = tcp_fin;
  c->sport = tcp_sport; c->dport = tcp_dport; c->dip = tcp_dip;
  c->snd_una = tcp_snd_una; c->snd_nxt = tcp_snd_nxt; c->rcv_nxt = tcp_rcv_nxt;
  c->rx = tcp_rx; c->rx_cap = tcp_rx_cap; c->rx_head = tcp_rx_head; c->rx_len = tcp_rx_len;
  c->ws_ok = tcp_ws_ok; c->sack_ok = tcp_sack_ok;
  for (i = 0; i < TCP_OOO_MAX; i++) { c->ooo_s[i] = tcp_ooo_s[i]; c->ooo_e[i] = tcp_ooo_e[i]; }
  c->ooo_n = tcp_ooo_n; c->fin_pending = tcp_fin_pending; c->fin_seq = tcp_fin_seq;
  c->snd_wnd = tcp_snd_wnd; c->snd_max = tcp_snd_max; c->snd_ws = tcp_snd_ws;
  c->snd_mss = tcp_snd_mss; c->dupacks = tcp_dupacks;
  c->last_len = tcp_last_len; c->last_flags = tcp_last_flags; c->last_seq = tcp_last_seq;
  mem_copy(c->last, tcp_last, tcp_last_len > 0 ? tcp_last_len : 0);
}

static void ctx_load(const struct tcb_ctx* c) {
  int i;
  tcp_state = c->state; tcp_rst = c->rst; tcp_fin = c->fin;
  tcp_sport = c->sport; tcp_dport = c->dport; tcp_dip = c->dip;
  tcp_snd_una = c->snd_una; tcp_snd_nxt = c->snd_nxt; tcp_rcv_nxt = c->rcv_nxt;
  tcp_rx = c->rx; tcp_rx_cap = c->rx_cap; tcp_rx_head = c->rx_head; tcp_rx_len = c->rx_len;
  tcp_ws_ok = c->ws_ok; tcp_sack_ok = c->sack_ok;
  for (i = 0; i < TCP_OOO_MAX; i++) { tcp_ooo_s[i] = c->ooo_s[i]; tcp_ooo_e[i] = c->ooo_e[i]; }
  tcp_ooo_n = c->ooo_n; tcp_fin_pending = c->fin_pending; tcp_fin_seq = c->fin_seq;
  tcp_snd_wnd = c->snd_wnd; tcp_snd_max = c->snd_max; tcp_snd_ws = c->snd_ws;
  tcp_snd_mss = c->snd_mss; tcp_dupacks = c->dupacks;
  tcp_last_len = c->last_len; tcp_last_flags = c->last_flags; tcp_last_seq = c->last_seq;
  mem_copy(tcp_last, c->last, c->last_len > 0 ? c->last_len : 0);
}

static void ks_enter(struct ksock* s) {
  ctx_save(&ks_legacy);
  ctx_load(&s->t);
  ks_cur = s;
}

static void ks_leave(struct ksock* s) {
  ctx_save(&s->t);
  ctx_load(&ks_legacy);
  ks_cur = 0;
}

static int ks_busy(void) { return ks_cur != 0; }

/* Segmento TCP de um soquete: 1 se tratou (ou descartou). Com um soquete nas
 * globais (o ARP de um envio pode ler a placa no meio), so ele recebe: os
 * outros perdem o segmento e o par manda de novo. */
static int ks_rx(uint32_t src, const uint8_t* seg, int len) {
  uint16_t sport, dport;
  int i;
  if (len < 20) return 0;
  sport = rd16(seg);
  dport = rd16(seg + 2);
  if (ks_cur) {
    if (dport == tcp_sport && sport == tcp_dport && src == tcp_dip) {
      tcp_input(src, seg, len);
      return 1;
    }
    ks_tab_init();
    for (i = 0; i < ks_hi; i++) {
      struct ksock* s = KS(i);
      if (s && s->used && s->t.sport == dport && s->t.dport == sport && s->t.dip == src)
        return 1;
    }
    return 0;
  }
  ks_tab_init();
  for (i = 0; i < ks_hi; i++) {
    struct ksock* s = KS(i);
    if (!s || !s->used || s->t.state == ST_CLOSED) continue;
    if (s->t.sport != dport || s->t.dport != sport || s->t.dip != src) continue;
    ks_enter(s);
    tcp_input(src, seg, len);
    ks_leave(s);
    return 1;
  }
  return 0;
}

static struct ksock* ks_get(int h) {
  struct ksock* s;
  ks_tab_init();
  if (h < 1 || h > KS_MAX) return 0;
  s = KS(h - 1);
  return s && s->used ? s : 0;
}

/* Nunca com o soquete nas globais (ks_cur): tcp_rx apontaria para o anel
 * liberado. Quem chama nao usa mais 's' depois de uma vaga dinamica. */
static void ks_free(struct ksock* s) {
  s->used = 0;
  s->t.state = ST_CLOSED;
  if (s->dyn && s != ks_cur) {
    int slot = s->slot;
    ks_rx_free(s->rxbuf);
    if (s->txq) ufree(s->txq);
    ks_rx_sz[slot] = 0;
    ks_tab[slot] = 0;
    ufree(s);
    ks_dyn_n--;
    while (ks_hi > KS_FIXED && !ks_tab[ks_hi - 1]) ks_hi--;
  }
}

/* Vaga dinamica nova (struct e buffers) em ks_tab[slot], ou 0 sem memoria. */
static struct ksock* ks_new_dyn(int slot) {
  struct ksock* s = (struct ksock*)umalloc_top((uint32_t)sizeof(struct ksock));
  if (!s) return 0;
  mem_set(s, 0, (int)sizeof(*s));
  s->rxbuf = (uint8_t*)umalloc_top(KS_RX);
  s->txq = (uint8_t*)umalloc_top(KS_TXQ);
  if (!s->rxbuf || !s->txq) {
    if (s->rxbuf) ufree(s->rxbuf);
    if (s->txq) ufree(s->txq);
    ufree(s);
    return 0;
  }
  s->slot = slot;
  s->dyn = 1;
  ks_rx_sz[slot] = 0;
  ks_tab[slot] = s;
  ks_dyn_n++;
  if (slot + 1 > ks_hi) ks_hi = slot + 1;
  return s;
}

/* Envio com janela deslizante: varios segmentos em transito, ate o menor
 * entre a janela do par e a de congestionamento (slow start a partir de 10
 * segmentos, como o Linux). Perda: 3 ACKs duplicados reenviam o primeiro
 * segmento (fast retransmit); o relogio estourado volta tudo para snd_una
 * (go-back-N) com cwnd de 1 segmento. Antes era 1 segmento de 1000 bytes por
 * ida e volta: ~5 KB/s de subida com 180 ms, e o ClientHello do TLS e os
 * cabecalhos HTTP/2 com cookies custavam varias voltas. Com o TCB carregado. */
#define KS_BURST 32
static void ks_tx(struct ksock* s) {
  uint32_t mss = (uint32_t)tcp_snd_mss;
  uint32_t inflight, limit, sent_off, rto;
  int burst = 0, probe = 0;
  if (mss < 64) mss = 536;
  rto = 300u << (s->tries > 4 ? 4 : s->tries);
  /* o ACK andou: tira da fila o que o par ja tem */
  if ((int32_t)(tcp_snd_una - s->una_seen) > 0) {
    uint32_t got = tcp_snd_una - s->una_seen;
    uint32_t d = tcp_snd_una - s->txq_seq;
    if ((int32_t)d > 0) {
      if (d > (uint32_t)s->txq_len) d = (uint32_t)s->txq_len;
      s->txq_off += (int)d;
      s->txq_len -= (int)d;
      s->txq_seq += d;
      if (s->txq_len == 0) s->txq_off = 0;
    }
    if (s->cwnd < s->ssthresh) s->cwnd += got;
    else s->cwnd += (mss * mss) / (s->cwnd ? s->cwnd : 1) + 1;
    if (s->cwnd > 4u * KS_TXQ) s->cwnd = 4u * KS_TXQ;
    s->una_seen = tcp_snd_una;
    s->tries = 0;
    s->tx_ms = ms_now;
    rto = 300u;
  }
  inflight = tcp_snd_nxt - tcp_snd_una;
  if (inflight > 0 && tcp_dupacks >= 3) {
    /* fast retransmit: o primeiro segmento sem ACK, de novo */
    int n = s->txq_len < (int)mss ? s->txq_len : (int)mss;
    s->ssthresh = inflight / 2 > 2 * mss ? inflight / 2 : 2 * mss;
    s->cwnd = s->ssthresh;
    tcp_dupacks = 0;
    if (n > 0) tcp_raw(0x18, s->txq + s->txq_off, n, tcp_snd_una, 0);
    else if (s->fin_sent) tcp_raw(0x11, 0, 0, tcp_snd_una, 0);
    s->tx_ms = ms_now;
  } else if (inflight > 0 && ms_now - s->tx_ms >= rto) {
    if (++s->tries > 8) {
      s->err = ETIMEDOUT_K;
      tcp_state = ST_CLOSED;
      return;
    }
    s->ssthresh = inflight / 2 > 2 * mss ? inflight / 2 : 2 * mss;
    s->cwnd = mss;
    tcp_snd_nxt = tcp_snd_una;   /* go-back-N: o laco abaixo reenvia */
    s->fin_sent = 0;             /* se o FIN tivesse ACK, nada estaria em transito */
    tcp_dupacks = 0;
    s->tx_ms = ms_now;
    inflight = 0;
  } else if (inflight == 0 && s->txq_len > 0 && tcp_snd_wnd == 0 && ms_now - s->tx_ms >= rto) {
    /* janela zero: sonda de 1 byte para saber quando ela abre */
    probe = 1;
    if (s->tries < 8) s->tries++;
  }
  limit = s->cwnd < tcp_snd_wnd ? s->cwnd : tcp_snd_wnd;
  if (probe) limit = 1;
  sent_off = tcp_snd_nxt - s->txq_seq;
  while ((int32_t)sent_off >= 0 && sent_off < (uint32_t)s->txq_len && inflight < limit &&
         burst < KS_BURST) {
    uint32_t n = (uint32_t)s->txq_len - sent_off;
    if (n > mss) n = mss;
    if (n > limit - inflight) n = limit - inflight;
    /* sem segmento pequeno no meio de uma janela quase cheia (silly window) */
    if (n < mss && n < (uint32_t)s->txq_len - sent_off && inflight > 0) break;
    if (inflight == 0) s->tx_ms = ms_now;
    tcp_raw(0x18, s->txq + s->txq_off + sent_off, (int)n, tcp_snd_nxt, 0);
    tcp_snd_nxt += n;
    if ((int32_t)(tcp_snd_nxt - tcp_snd_max) > 0) tcp_snd_max = tcp_snd_nxt;
    sent_off += n;
    inflight += n;
    burst++;
  }
  if (s->closing && !s->fin_sent && sent_off == (uint32_t)s->txq_len) {
    if (inflight == 0) s->tx_ms = ms_now;
    tcp_raw(0x11, 0, 0, tcp_snd_nxt, 0);
    tcp_snd_nxt += 1;
    if ((int32_t)(tcp_snd_nxt - tcp_snd_max) > 0) tcp_snd_max = tcp_snd_nxt;
    s->fin_sent = 1;
  }
}

/* Retransmissao, fila de envio e fechamento de todos os soquetes. */
void net_sock_pump(void) {
  int i;
  if (!nic_ok || ks_cur) return;
  nic_poll();
  time_poll();
  ks_tab_init();
  for (i = 0; i < ks_hi; i++) {
    struct ksock* s = KS(i);
    int done = 0;
    if (!s || !s->used) continue;
    ks_enter(s);
    if (!s->est && (tcp_state == ST_EST || tcp_state == ST_CLOSEWAIT)) {
      uint32_t mss = tcp_snd_mss < 64 ? 536u : (uint32_t)tcp_snd_mss;
      s->est = 1;
      s->tries = 0;
      s->txq_seq = tcp_snd_una;
      s->una_seen = tcp_snd_una;
      s->cwnd = 10 * mss;
      s->ssthresh = 4u * KS_TXQ;
      s->tx_ms = ms_now;
    }
    if (!s->err && tcp_rst) s->err = s->est ? ECONNRESET_K : ECONNREFUSED_K;
    if (!s->err && tcp_state == ST_CLOSED && !s->est) s->err = ECONNREFUSED_K;
    if (!s->err && tcp_state == ST_SYN_SENT) {
      uint32_t rto = 300u << (s->tries > 4 ? 4 : s->tries);
      if (ms_now - s->tx_ms >= rto) {
        if (++s->tries > 8) {
          s->err = ETIMEDOUT_K;
          tcp_state = ST_CLOSED;
        } else {
          tcp_retransmit();
          s->tx_ms = ms_now;
        }
      }
    } else if (!s->err && (tcp_state == ST_EST || tcp_state == ST_CLOSEWAIT)) {
      ks_tx(s);
    }
    if (s->closing)
      done = s->err || tcp_state == ST_CLOSED ||
             (s->fin_sent && tcp_snd_una == tcp_snd_nxt) || ms_now - s->close_ms > 5000u;
    ks_leave(s);
    if (done) ks_free(s);
  }
}

/* Comeca a conexao e volta na hora: 1..KS_MAX, ou < 0. */
int net_sock_connect(uint32_t ip, int port, uint32_t owner) {
  struct ksock* s = 0;
  uint8_t mac[6];
  uint32_t hop;
  int i;
  if (!nic_ok || ks_cur || port <= 0 || port > 65535) return -1;
  ks_tab_init();
  /* 1) vaga ja alocada e livre (as fixas primeiro) */
  for (i = 0; i < ks_hi && !s; i++)
    if (KS(i) && !KS(i)->used) s = KS(i);
  /* 2) vaga dinamica nova, ate KS_MAX */
  for (i = KS_FIXED; i < KS_MAX && !s; i++)
    if (!ks_tab[i]) {
      s = ks_new_dyn(i);
      if (!s) {
        serial_puts("[net] sem memoria para vaga de soquete\n");
        break;
      }
    }
  /* 3) Sem vaga: um soquete ja fechado pelo programa (so esperando o FIN/ACK)
   * nao tem mais dono que o use; o par recebe RST e segue a vida. A vaga
   * fica com os buffers (sem ks_free: a dinamica seria liberada). */
  for (i = 0; i < ks_hi && !s; i++)
    if (KS(i) && KS(i)->used && KS(i)->closing) {
      struct ksock* c = KS(i);
      ks_enter(c);
      if (tcp_state != ST_CLOSED) tcp_raw(0x14, 0, 0, tcp_snd_nxt, 0);
      ks_leave(c);
      c->used = 0;
      c->t.state = ST_CLOSED;
      s = c;
    }
  /* Sem vaga: falha. Nao toma o soquete de outro dono: o programa que saiu ja
   * teve os dele fechados (kexp_release_pid), e o owner vem do cur_pid global,
   * que nao e por CPU. Tomar um soquete vivo (do Firefox, do WINE) fazia o
   * handle antigo ler o fluxo da conexao nova: no Firefox, TLS com
   * SSL_ERROR_RX_RECORD_TOO_LONG. */
  if (!s) {
    serial_puts("[net] soquetes esgotados\n");
    return -2;
  }
  /* Vaga fixa: os buffers ficam com o slot para sempre, do fim da arena,
   * longe dos programas. A dinamica ja nasceu com eles. */
  {
    /* anel do tamanho do "net janela"; sem memoria para o maior, o padrao */
    uint32_t want = ks_rx_now();
    uint32_t have = ks_rx_sz[s->slot] ? ks_rx_sz[s->slot] : (uint32_t)KS_RX;
    if (s->rxbuf && have != want && s != ks_cur) {
      ks_rx_free(s->rxbuf);
      s->rxbuf = 0;
    }
    if (!s->rxbuf) {
      have = want;
      s->rxbuf = ks_rx_alloc(want);
      if (!s->rxbuf && want != (uint32_t)KS_RX) {
        serial_puts("[net] janela: sem memoria acima de 4 GB para o anel; usa 128 KB\n");
        have = KS_RX;
        s->rxbuf = (uint8_t*)umalloc_top(KS_RX);
      }
      ks_rx_sz[s->slot] = (have == (uint32_t)KS_RX) ? 0 : have;
    }
  }
  if (!s->txq) s->txq = (uint8_t*)umalloc_top(KS_TXQ);
  if (!s->rxbuf || !s->txq) return -2;
  /* O ARP antes de carregar o TCB: ele le a placa e entrega segmentos. */
  hop = ((ip ^ our_ip) & our_mask) ? our_gw : ip;
  if (arp_resolve(hop, mac) < 0) {
    if (s->dyn) ks_free(s);
    return -3;
  }
  s->used = 1;
  s->owner = owner;
  s->txq_off = s->txq_len = 0;
  s->tries = 0;
  s->err = 0;
  s->est = 0;
  s->closing = s->fin_sent = 0;
  mem_set(&s->t, 0, (int)sizeof(s->t));
  ks_enter(s);
  tcp_rst = 0;
  tcp_fin = 0;
  tcp_rx = s->rxbuf;
  tcp_rx_cap = ks_rx_sz[s->slot] ? (int)ks_rx_sz[s->slot] : KS_RX;
  tcp_rx_len = 0;
  tcp_rx_head = 0;
  tcp_ooo_n = 0;
  tcp_ws_ok = 0;
  tcp_sack_ok = 0;
  tcp_fin_pending = 0;
  tcp_last_len = 0;
  tcp_snd_wnd = 0;
  tcp_snd_ws = 0;
  tcp_snd_mss = 536;
  tcp_dupacks = 0;
  tcp_dip = ip;
  tcp_dport = (uint16_t)port;
  tcp_sport = tcp_new_port();
  tcp_snd_una = tcp_new_isn();
  tcp_snd_nxt = tcp_snd_una;
  tcp_rcv_nxt = 0;
  tcp_state = ST_SYN_SENT;
  tcp_raw(0x02, 0, 0, tcp_snd_nxt, 1);
  s->tx_ms = ms_now;
  ks_leave(s);
  return s->slot + 1;
}

/* Bits: 1 ha o que ler (dado, fim ou erro), 2 cabe envio, 4 erro, 8 conectado. */
int net_sock_poll(int h) {
  struct ksock* s;
  int st, m = 0;
  net_sock_pump();
  s = ks_get(h);
  if (!s) return 1 | 4;
  if (s->err) return 1 | 2 | 4;
  st = s->t.state;
  if (st == ST_EST || st == ST_CLOSEWAIT || s->est) m |= 8;
  if (s->t.rx_len > 0 || s->t.fin || st == ST_CLOSEWAIT || (s->est && st == ST_CLOSED)) m |= 1;
  if ((st == ST_EST || st == ST_CLOSEWAIT) && !s->closing && s->txq_len < KS_TXQ) m |= 2;
  return m;
}

int net_sock_err(int h) {
  struct ksock* s = ks_get(h);
  return s ? s->err : ENOTCONN_K;
}

/* Bytes aceitos na fila; -1 = cheia/conectando (EAGAIN), -2 = erro. */
int net_sock_send(int h, const void* data, int len) {
  struct ksock* s;
  int room;
  net_sock_pump();
  s = ks_get(h);
  if (!s || s->err || s->closing) return -2;
  if (s->t.state == ST_SYN_SENT) return -1;
  if (s->t.state != ST_EST && s->t.state != ST_CLOSEWAIT) return -2;
  if (len <= 0) return 0;
  if (s->txq_off > 0) {
    mem_copy(s->txq, s->txq + s->txq_off, s->txq_len);
    s->txq_off = 0;
  }
  room = KS_TXQ - s->txq_len;
  if (room <= 0) return -1;
  if (len > room) len = room;
  mem_copy(s->txq + s->txq_len, data, len);
  s->txq_len += len;
  net_sock_pump();
  return len;
}

/* Bytes lidos; 0 = fim do fluxo; -1 = nada ainda (EAGAIN); -2 = erro.
 * peek: le sem consumir (MSG_PEEK). */
int net_sock_recv(int h, void* data, int cap, int peek) {
  struct ksock* s;
  uint8_t* dst = (uint8_t*)data;
  int n, i;
  net_sock_pump();
  s = ks_get(h);
  if (!s || cap <= 0) return -2;
  if (s->t.rx_len > 0) {
    int mask, was_small;
    ks_enter(s);
    mask = tcp_rx_cap - 1;
    was_small = tcp_rx_cap - tcp_rx_len < 2 * 1460;
    n = tcp_rx_len < cap ? tcp_rx_len : cap;
    for (i = 0; i < n; i++) dst[i] = tcp_rx[(tcp_rx_head + i) & mask];
    if (!peek) {
      tcp_rx_head = (tcp_rx_head + n) & mask;
      tcp_rx_len -= n;
      if (was_small && (tcp_state == ST_EST || tcp_state == ST_CLOSEWAIT)) tcp_ack();
    }
    ks_leave(s);
    return n;
  }
  if (s->err) return s->err == ECONNRESET_K && s->t.fin ? 0 : -2;
  if (s->t.fin || s->t.state == ST_CLOSEWAIT || (s->est && s->t.state == ST_CLOSED)) return 0;
  return -1;
}

/* Fecha: o que esta na fila ainda vai, depois o FIN; o slot volta sozinho. */
void net_sock_close(int h) {
  struct ksock* s = ks_get(h);
  if (!s) return;
  if (s->err || !s->est || s->t.state == ST_CLOSED) {
    ks_free(s);
    return;
  }
  time_poll();
  s->closing = 1;
  s->close_ms = ms_now;
  net_sock_pump();
}

/* Programa terminou (ou foi encerrado a forca): fecha os soquetes dele. */
void net_sock_release_owner(uint32_t owner) {
  int i;
  if (!owner) return;
  for (i = 0; i < KS_MAX; i++)
    if (KS(i) && KS(i)->used && KS(i)->owner == owner) net_sock_close(i + 1);
}

/* Enderecos do soquete (ordem de host): local e remoto. */
int net_sock_info(int h, uint32_t* lip, int* lport, uint32_t* rip, int* rport) {
  struct ksock* s = ks_get(h);
  if (!s) return -1;
  if (lip) *lip = our_ip;
  if (lport) *lport = s->t.sport;
  if (rip) *rip = s->t.dip;
  if (rport) *rport = s->t.dport;
  return 0;
}

void net_init(void) {
  uint16_t io = 0;
  volatile uint32_t* g = (volatile uint32_t*)GATE;
  int i;
  time_init();
  {
    uint8_t* big = (uint8_t*)umalloc_owned(TCP_RX_BIG, 0);
    if (big) {
      tcp_rx = big;
      tcp_rx_cap = TCP_RX_BIG;
    }
  }
  nic_ok = 0;
  arp_valid = 0;
  tcp_state = ST_CLOSED;
  for (i = 0; i < 5; i++) g[i] = 0;
  /* virtio-net primeiro: no QEMU/KVM e DMA em lote, a NE2000 e E/S por
   * porta (uma saida da VM a cada acesso). As duas presentes: fica a virtio. */
  if (virtio_net_start() == 0) {
    puts_k("Rede IPv4 10.0.2.15 (virtio-net). Comandos: ping, asm curl.asm\n");
  } else if (nic_find(&io) == 0 && ne_reset(io) == 0) {
    nic_ok = 1;
    ne_ok = 1;
    gate_set(NET_MAGIC, fn_bits((void*)api_connect), fn_bits((void*)api_send),
             fn_bits((void*)api_recv), fn_bits((void*)api_close));
    puts_k("Rede IPv4 10.0.2.15. Comandos: ping, asm curl.asm\n");
    serial_puts("[net] 10.0.2.15 mac ");
    for (i = 0; i < 6; i++) {
      const char* hex = "0123456789ABCDEF";
      serial_putc(hex[our_mac[i] >> 4]);
      serial_putc(hex[our_mac[i] & 15]);
      if (i != 5) serial_putc(':');
    }
    serial_puts("\n");
  } else if (r8125_start() != 0) {
    puts_k("Rede: sem placa (nem NE2000 nem RTL8125)\n");
    serial_puts("[net] sem placa\n");
  }
}

int net_ready(void) {
  return nic_ok;
}

int net_tcp_connect(const char* host, int port) { return api_connect(host, port); }
int net_tcp_send(const void* data, int len) { return api_send(data, len); }
int net_tcp_recv(void* data, int cap) { return api_recv(data, cap); }
void net_tcp_close(void) { api_close(); }

uint32_t net_ms(void) {
  time_poll();
  return ms_now;
}

/* Relogio para threads de programa (outras CPUs, sem o BKL): os ticks do
 * IRQ0 mais o ajuste que o time_poll do mundo calculou. Nao mexe em estado. */
uint32_t net_ms_fast(void) {
  uint32_t now = ms_now, m;
  if (!pit_ok || !tp_started) return now;
  m = (uint32_t)irq_ticks() + tick_adj_g;
  return (int32_t)(m - now) > 0 ? m : now;
}

int net_has_clock(void) {
  return pit_ok;
}

int net_resolve(const char* host, uint32_t* ip) {
  if (!nic_ok || !host || !ip) return -1;
  return dns_resolve(host, ip);
}

int net_ping(uint32_t ip, uint16_t seq, int size, uint32_t timeout_ms,
             uint32_t* rtt_ms, uint8_t* ttl) {
  uint8_t* pkt = icmp_buf;
  uint32_t spins = 0;
  uint32_t t0;
  int len;
  int i;
  if (!nic_ok) return -1;
  if (size < 0) size = 0;
  if (size > (int)sizeof(icmp_buf) - 8) size = (int)sizeof(icmp_buf) - 8;
  len = 8 + size;
  pkt[0] = 8;
  pkt[1] = 0;
  wr16(pkt + 2, 0);
  wr16(pkt + 4, ping_id);
  wr16(pkt + 6, seq);
  for (i = 0; i < size; i++) pkt[8 + i] = (uint8_t)('a' + i % 23);
  wr16(pkt + 2, ip_checksum(pkt, len));
  ping_dip = ip;
  ping_seq = seq;
  ping_got = 0;
  time_poll();
  t0 = ms_now;
  if (ip_send(ip, 1, pkt, len) < 0) return -1;
  for (;;) {
    nic_poll();
    if (ping_got) {
      time_poll();
      if (rtt_ms) *rtt_ms = ms_now - t0;
      if (ttl) *ttl = ping_ttl;
      return 0;
    }
    if (wait_done(&spins, t0, timeout_ms, timeout_ms * 4000u)) return -2;
  }
}

void net_delay(uint32_t ms) {
  uint32_t spins = 0;
  uint32_t t0;
  time_poll();
  t0 = ms_now;
  for (;;) {
    nic_poll();
    if (wait_done(&spins, t0, ms, ms * 4000u)) return;
  }
}

void net_demo(void) {
  typedef int (*entry_fn)(void (*)(const char*));
  extern int asm_build(const char* path);
  int rc;
  if (!nic_ok) return;
  serial_puts("[net] curl.asm example.com\n");
  rc = asm_build("curl.asm");
  if (rc != 0) {
    serial_puts("[net] asm falhou\n");
    return;
  }
  rc = ((entry_fn)0x58000)(serial_puts);
  serial_puts("\n[net] curl retornou ");
  serial_hex32((uint32_t)rc);
  serial_puts("\n");
}
