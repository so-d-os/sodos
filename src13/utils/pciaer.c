/* PCIAER - le os registradores AER (Advanced Error Reporting) de todas as
 * placas PCIe pelo ECAM. Os bits de status do AER sao "sticky" (RW1CS): o
 * reset a quente (PERST#) nao apaga, entao depois de um reset por sync flood
 * eles mostram qual placa/porta viu o erro fatal. So le; nao limpa nada.
 *
 * Base do ECAM: MSR MMIO_CONF_BASE da AMD (C001_0058), que o BIOS programa
 * igual ao MCFG. 64 bits (gcc) pelo rdmsr. O kernel tira o ECAM do mapa
 * (guarda contra ponteiro perdido, smp.c): a leitura desliga a guarda por
 * k_ecam_guard e religa no fim.
 * Uso: PCIAER [/T]   (/T lista tambem as placas sem erro) */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <so.h>

static uint64_t rd(uint32_t msr) {
  uint32_t lo, hi;
  __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
  return ((uint64_t)hi << 32) | lo;
}

static uint64_t ecam;
static int (*k_ecam_guard)(int);
static int guarda;
static uint32_t cfg(unsigned b, unsigned d, unsigned f, unsigned off) {
  volatile uint32_t* p = (volatile uint32_t*)(uintptr_t)(ecam + ((uint64_t)b << 20) + ((uint64_t)d << 15) +
                                                       ((uint64_t)f << 12) + (off & 0xFFCu));
  return *p;
}

static const char* ue_nome[32] = {
  0, 0, 0, 0, "DLP (protocolo do enlace)", "SDES (surpresa: enlace caiu)", 0, 0, 0, 0, 0, 0,
  "TLP envenenado", "FCP (controle de fluxo)", "Completion Timeout", "Completer Abort",
  "Unexpected Completion", "Receiver Overflow", "TLP malformado", "ECRC", "Unsupported Request",
  "ACS", "erro interno nao corrigido", "MC bloqueado", "AtomicOp bloqueado", "TLP prefix bloqueado",
  "Poisoned TLP Egress bloqueado", 0, 0, 0, 0, 0};
static const char* ce_nome[16] = {
  "Receiver Error", 0, 0, 0, 0, 0, "Bad TLP", "Bad DLLP", "REPLAY_NUM rollover", 0, 0, 0,
  "Replay Timer Timeout", "Advisory Non-Fatal", "erro interno corrigido", "Header Log Overflow"};

int main(int argc, char** argv) {
  uint64_t m = rd(0xC0010058);
  unsigned nbus, b, d, f, todos = 0, achou = 0, placas = 0;
  int i;
  for (i = 1; i < argc; i++)
    if (!strcmp(argv[i], "/T") || !strcmp(argv[i], "/t")) todos = 1;
  if (!(m & 1)) { printf("MMIO_CONF_BASE desligado (MSR C001_0058 = %08X%08X)\n", (unsigned)(m >> 32), (unsigned)m); return 1; }
  ecam = m & 0x0000FFFFFFF00000ull;
  nbus = 1u << ((m >> 2) & 0xF);
  if (nbus > 256) nbus = 256;
  printf("ECAM em 0x%08X%08X, %u barramentos\n", (unsigned)(ecam >> 32), (unsigned)ecam, nbus);
  if (ecam >= 0x100000000ull) { printf("ECAM acima de 4 GB: fora da identidade, nao leio\n"); return 1; }
  k_ecam_guard = (int (*)(int))k_dl_sym(0, "k_ecam_guard", 0);
  guarda = k_ecam_guard ? k_ecam_guard(0) : -1;
  if (guarda == 1) printf("guarda do ECAM desligada durante a leitura\n");
  for (b = 0; b < nbus; b++)
    for (d = 0; d < 32; d++)
      for (f = 0; f < 8; f++) {
        uint32_t id = cfg(b, d, f, 0), cls, hdr, sts, pcie = 0, aer = 0, off, devsta = 0;
        if ((id & 0xFFFF) == 0xFFFF || id == 0) { if (f == 0) break; else continue; }
        placas++;
        cls = cfg(b, d, f, 8) >> 8;
        hdr = (cfg(b, d, f, 0x0C) >> 16) & 0xFF;
        sts = cfg(b, d, f, 4) >> 16;
        /* capacidade PCIe (0x10) na lista comum */
        if (sts & 0x10) {
          off = cfg(b, d, f, 0x34) & 0xFC;
          while (off && off < 0x100) {
            uint32_t c = cfg(b, d, f, off);
            if ((c & 0xFF) == 0x10) { pcie = off; break; }
            off = (c >> 8) & 0xFC;
          }
        }
        if (pcie) devsta = cfg(b, d, f, pcie + 8) >> 16;
        /* AER na lista estendida, a partir de 0x100 */
        off = 0x100;
        for (i = 0; pcie && off && i < 64; i++) {
          uint32_t c = cfg(b, d, f, off);
          if (c == 0 || c == 0xFFFFFFFF) break;
          if ((c & 0xFFFF) == 0x0001) { aer = off; break; }
          off = (c >> 20) & 0xFFC;
        }
        {
          uint32_t ue = 0, uem = 0, sev = 0, ce = 0, rootst = 0, errsrc = 0, hl[4] = {0, 0, 0, 0};
          int tem;
          if (aer) {
            ue = cfg(b, d, f, aer + 4); uem = cfg(b, d, f, aer + 8); sev = cfg(b, d, f, aer + 0x0C);
            ce = cfg(b, d, f, aer + 0x10);
            for (i = 0; i < 4; i++) hl[i] = cfg(b, d, f, aer + 0x1C + 4 * i);
            if (((cls >> 8) & 0xFFFF) == 0x0604) { rootst = cfg(b, d, f, aer + 0x30); errsrc = cfg(b, d, f, aer + 0x34); }
          }
          tem = ue || ce || rootst || (devsta & 0x0F);
          if (!tem && !todos) continue;
          if (tem) achou++;
          printf("%02X:%02X.%u %04X:%04X classe %06X tipo %u%s devsta=%04X", b, d, f, id & 0xFFFF, id >> 16, cls, hdr & 0x7F,
                 aer ? "" : " (sem AER)", devsta);
          if (devsta & 1) printf(" CORR");
          if (devsta & 2) printf(" NAOFATAL");
          if (devsta & 4) printf(" FATAL");
          if (devsta & 8) printf(" UR");
          printf("\n");
          if (ue) {
            printf("   nao corrigidos %08X (mascara %08X, fatais %08X):", ue, uem, sev);
            for (i = 0; i < 32; i++)
              if (ue >> i & 1) printf(" [%s%s]", ue_nome[i] ? ue_nome[i] : "?", (sev >> i & 1) ? " FATAL" : "");
            printf("\n   header log %08X %08X %08X %08X\n", hl[0], hl[1], hl[2], hl[3]);
          }
          if (ce) {
            printf("   corrigidos %08X:", ce);
            for (i = 0; i < 16; i++) if (ce >> i & 1) printf(" [%s]", ce_nome[i] ? ce_nome[i] : "?");
            printf("\n");
          }
          if (rootst) printf("   porta raiz: status %08X fonte %08X (corr %02X:%02X.%u, nao corr %02X:%02X.%u)\n", rootst, errsrc,
                             (errsrc >> 8) & 0xFF, (errsrc >> 3) & 0x1F, errsrc & 7, errsrc >> 24, (errsrc >> 19) & 0x1F, (errsrc >> 16) & 7);
        }
      }
  if (guarda == 1) k_ecam_guard(1);
  printf("%u placas, %u com erro registrado\n", placas, achou);
  return 0;
}
