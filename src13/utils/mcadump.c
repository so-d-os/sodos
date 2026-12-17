/* MCADUMP - le os bancos de machine check (MCA/SMCA da AMD) de cada CPU.
 *
 * Os MCA_STATUS sobrevivem ao reset a quente: depois de um reset por
 * "sync flood" (S5_RESET_STATUS bit 27, version.c) eles guardam o erro que o
 * causou, como o "[Hardware Error] ... during boot" do Linux. So le; nao
 * limpa nada (o kernel nao liga CR4.MCE nem mexe nos bancos).
 *
 * 64 bits (gcc, como o GPUTESTE): o cc nao tem asm inline em 32 bits.
 * Uso: MCADUMP [/T]   (/T lista tambem os bancos vazios da CPU 0) */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <so.h>

#define MAXCPU 64
#define MAXBANK 32

struct banco { uint64_t st, addr, misc, cfg, ipid, synd, destat, deaddr; };
struct cpu_mca {
  int feito;
  unsigned apic;
  uint64_t cap, mcgst;
  int nb;
  struct banco b[MAXBANK];
};
static struct cpu_mca tab[MAXCPU];
static volatile int cur_cpu;

static uint64_t rd(uint32_t msr) {
  uint32_t lo, hi;
  __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
  return ((uint64_t)hi << 32) | lo;
}

static int le_cpu(void* p) {
  struct cpu_mca* c = &tab[cur_cpu];
  uint32_t a, b, cc, d;
  int i;
  (void)p;
  __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(cc), "=d"(d) : "a"(1), "c"(0));
  c->apic = b >> 24;
  c->cap = rd(0x179);
  c->mcgst = rd(0x17A);
  c->nb = (int)(c->cap & 0xFF);
  if (c->nb > MAXBANK) c->nb = MAXBANK;
  for (i = 0; i < c->nb; i++) {
    uint32_t base = 0xC0002000u + 0x10u * (uint32_t)i;
    c->b[i].cfg = rd(base + 4);
    c->b[i].st = rd(base + 1);
    c->b[i].addr = rd(base + 2);
    c->b[i].misc = rd(base + 3);
    c->b[i].ipid = rd(base + 5);
    c->b[i].synd = rd(base + 6);
    c->b[i].destat = rd(base + 8);
    c->b[i].deaddr = rd(base + 9);
  }
  c->feito = 1;
  return 0;
}

/* tipos do Linux, arch/x86/kernel/cpu/mce/amd.c (smca_hwid_mcatypes) */
static const char* tipo(uint64_t ipid) {
  unsigned hw = (unsigned)((ipid >> 32) & 0xFFF), mt = (unsigned)(ipid >> 48);
  switch (hw) {
    case 0xB0:
      switch (mt) {
        case 0: return "LS load-store"; case 0x10: return "LS v2";
        case 1: return "IF busca instr"; case 2: return "L2";
        case 3: return "DE decodificador"; case 5: return "EX execucao";
        case 6: return "FP"; case 7: return "L3";
      }
      break;
    case 0x2E:
      switch (mt) {
        case 0: return "DF CS"; case 1: return "DF PIE";
        case 2: return "DF CS v2"; case 4: return "DF MA_LLC";
      }
      break;
    case 0x96: return mt ? "UMC v2 memoria" : "UMC memoria";
    case 0x05: return "PB parameter block";
    case 0xFF: return "PSP";
    case 0x01: return mt == 2 ? "MP5" : mt == 3 ? "MPDMA" : "SMU";
    case 0x18: return "NBIO";
    case 0x46: return "PCIe";
    case 0x50: return "XGMI PCS";
    case 0: return "(vazio)";
  }
  return "?";
}

static void h64(const char* nome, uint64_t v) {
  printf(" %s=%08X%08X", nome, (unsigned)(v >> 32), (unsigned)v);
}

static void bits(uint64_t st) {
  if (st >> 63 & 1) printf(" VAL");
  if (st >> 62 & 1) printf(" OVER");
  if (st >> 61 & 1) printf(" UC");
  if (st >> 60 & 1) printf(" EN");
  if (st >> 59 & 1) printf(" MISCV");
  if (st >> 58 & 1) printf(" ADDRV");
  if (st >> 57 & 1) printf(" PCC");
  if (st >> 55 & 1) printf(" TCC");
  if (st >> 54 & 1) printf(" SYNDV");
  if (st >> 53 & 1) printf(" DEFERRED");
  if (st >> 44 & 1) printf(" POISON");
  if (st >> 56 & 1) printf(" core=%u", (unsigned)((st >> 32) & 0x3F));
  printf(" xec=0x%02X erro=0x%04X", (unsigned)((st >> 16) & 0x3F), (unsigned)(st & 0xFFFF));
}

int main(int argc, char** argv) {
  int n = k_cpu_count(), i, j, achou = 0, todos = 0;
  for (i = 1; i < argc; i++)
    if (!strcmp(argv[i], "/T") || !strcmp(argv[i], "/t")) todos = 1;
  if (n > MAXCPU) n = MAXCPU;
  printf("MCADUMP: %d CPUs\n", n);
  for (i = 0; i < n; i++) {
    int tid, rc = 0;
    cur_cpu = i;
    tid = k_thread_create(le_cpu, 0, 65536, 1u << i);
    if (tid <= 0) { printf("cpu %d: k_thread_create falhou (%d)\n", i, tid); continue; }
    k_thread_join(tid, &rc);
  }
  for (i = 0; i < n; i++) {
    struct cpu_mca* c = &tab[i];
    if (!c->feito) { printf("cpu %d: nao leu\n", i); continue; }
    printf("cpu %2d apic %2u bancos %d", i, c->apic, c->nb);
    h64("MCG_CAP", c->cap);
    h64("MCG_STATUS", c->mcgst);
    printf("\n");
    for (j = 0; j < c->nb; j++) {
      struct banco* b = &c->b[j];
      if (!b->st && !b->destat) continue;
      achou++;
      printf("  banco %2d %-18s", j, tipo(b->ipid));
      h64("STATUS", b->st);
      bits(b->st);
      printf("\n          ");
      h64("ADDR", b->addr);
      h64("MISC", b->misc);
      h64("SYND", b->synd);
      printf("\n          ");
      h64("IPID", b->ipid);
      h64("CFG", b->cfg);
      if (b->destat) { h64("DESTAT", b->destat); h64("DEADDR", b->deaddr); }
      printf("\n");
    }
  }
  if (tab[0].feito && todos) {
    printf("bancos da cpu 0:\n");
    for (j = 0; j < tab[0].nb; j++) {
      printf("  %2d %-18s", j, tipo(tab[0].b[j].ipid));
      h64("IPID", tab[0].b[j].ipid);
      h64("CFG", tab[0].b[j].cfg);
      printf("\n");
    }
  }
  printf("%d bancos com registro\n", achou);
  return 0;
}
