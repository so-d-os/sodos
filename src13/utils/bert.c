/* BERT - mostra a Boot Error Record Table do ACPI: o firmware da AMD guarda
 * ali o erro fatal do boot anterior (o que causou o sync flood), com os
 * registradores MCA que ele leu antes de limpar os bancos. E o mesmo que o
 * Linux mostra em "BERT: Error records from previous boot". So le.
 *
 * O RSDP vem da copia em 0x5F00 que o kernel guarda da tag ACPI do Multiboot2
 * (kernel/smp.c, rsdp_find). 64 bits (gcc): a regiao do BERT pode ficar em
 * qualquer lugar da RAM reservada.
 * Uso: BERT [/H]   (/H despeja tambem a regiao inteira em hexa) */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <so.h>

static uint32_t r32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t r64(const uint8_t* p) { return (uint64_t)r32(p) | (uint64_t)r32(p + 4) << 32; }
static uint16_t r16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }

static void hexdump(const uint8_t* p, uint32_t n, uint64_t base) {
  uint32_t i, j;
  for (i = 0; i < n; i += 16) {
    printf("  %08X:", (unsigned)(base + i));
    for (j = 0; j < 16 && i + j < n; j++) printf(" %02X", p[i + j]);
    printf("\n");
  }
}

static void guid(const uint8_t* g, char* s) {
  sprintf(s, "%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X", r32(g), r16(g + 4), r16(g + 6), g[8], g[9], g[10],
          g[11], g[12], g[13], g[14], g[15]);
}

static const char* sec_nome(const char* g) {
  if (!strcmp(g, "9876CCAD-47B4-4BDB-B65E-16F193C4F3DB")) return "processador generico";
  if (!strcmp(g, "DC3EA0B0-A144-4797-B95B-53FA242B6E1D")) return "processador x86/x64 (MCA)";
  if (!strcmp(g, "A5BC1114-6F64-4EDE-B863-3E83ED7C83B1")) return "memoria da plataforma";
  if (!strcmp(g, "61EC04FC-48E6-D813-25C9-8DAA44750B12")) return "memoria da plataforma 2";
  if (!strcmp(g, "D995E954-BBC1-430F-AD91-B44DCB3C6F35")) return "PCI Express";
  if (!strcmp(g, "C5753963-3B84-4095-BF78-EDDAD3F9C9DD")) return "barramento PCI/PCI-X";
  if (!strcmp(g, "EB5E4685-CA66-4769-B6A2-26068B001326")) return "componente PCI";
  if (!strcmp(g, "5B51FEF7-C79D-4434-8F1B-AA62DE3E2C64")) return "firmware (DMAr)";
  return "?";
}

static const uint8_t* rsdp_get(void) {
  const uint8_t* p = (const uint8_t*)(uintptr_t)0x5F00;
  if (!memcmp(p, "RSD PTR ", 8)) return p;
  return 0;
}

static const uint8_t* tabela(const uint8_t* rsdp, const char* sig, int lista) {
  uint64_t xsdt = rsdp[15] >= 2 ? r64(rsdp + 24) : 0;
  uint32_t rsdt = r32(rsdp + 16), i, n, len;
  if (xsdt) {
    const uint8_t* t = (const uint8_t*)(uintptr_t)xsdt;
    len = r32(t + 4);
    n = len >= 36 ? (len - 36) / 8 : 0;
    for (i = 0; i < n; i++) {
      const uint8_t* e = (const uint8_t*)(uintptr_t)r64(t + 36 + i * 8);
      if (!e) continue;
      if (lista) printf(" %.4s", (const char*)e);
      if (sig && !memcmp(e, sig, 4)) return e;
    }
    return 0;
  }
  {
    const uint8_t* t = (const uint8_t*)(uintptr_t)rsdt;
    len = r32(t + 4);
    n = len >= 36 ? (len - 36) / 4 : 0;
    for (i = 0; i < n; i++) {
      const uint8_t* e = (const uint8_t*)(uintptr_t)r32(t + 36 + i * 4);
      if (!e) continue;
      if (lista) printf(" %.4s", (const char*)e);
      if (sig && !memcmp(e, sig, 4)) return e;
    }
  }
  return 0;
}

/* Contexto do processador x86 tipo 1 (MSRs) no formato da AMD: o firmware
 * poe o MSR inicial e os registradores do banco SMCA (STATUS, ADDR, MISC0,
 * CONFIG, IPID, SYND...). */
static void x86_sec(const uint8_t* d, uint32_t len) {
  uint64_t vbits = r64(d), apic = r64(d + 8);
  unsigned nerr = (unsigned)((vbits >> 2) & 0x3F), nctx = (unsigned)((vbits >> 8) & 0x3F), i;
  const uint8_t* p = d + 64;
  printf("    APIC id %u, %u erros, %u contextos; CPUID", (unsigned)apic, nerr, nctx);
  for (i = 0; i < 4; i++) printf(" %08X", r32(d + 16 + 4 * i));
  printf("\n");
  for (i = 0; i < nerr && p + 64 <= d + len; i++, p += 64) {
    printf("    erro %u: tipo", i);
    {
      char g[48];
      guid(p, g);
      printf(" %s check=%08X%08X\n", g, (unsigned)(r64(p + 24) >> 32), (unsigned)r64(p + 24));
    }
  }
  for (i = 0; i < nctx && p + 16 <= d + len; i++) {
    uint16_t tipo = r16(p), tam = r16(p + 2);
    uint32_t msr = r32(p + 4);
    uint32_t k;
    printf("    contexto %u: tipo %u, %u bytes, MSR inicial %08X\n", i, tipo, tam, msr);
    if (tipo == 1 && msr >= 0xC0002000u && msr < 0xC0003000u) {
      static const char* nm[] = {"CTL", "STATUS", "ADDR", "MISC0", "CONFIG", "IPID", "SYND", "?7", "DESTAT", "DEADDR",
                                 "MISC1", "MISC2", "MISC3", "MISC4", "?14", "?15"};
      printf("      banco %u\n", (msr - 0xC0002000u) >> 4);
      for (k = 0; k + 8 <= tam && p + 16 + k + 8 <= d + len; k += 8) {
        uint64_t v = r64(p + 16 + k);
        unsigned reg = ((msr & 0xF) + k / 8) & 0xF;
        printf("      %-7s %08X%08X\n", nm[reg], (unsigned)(v >> 32), (unsigned)v);
      }
    } else {
      hexdump(p + 16, tam, 0);
    }
    p += 16 + tam;
  }
}

int main(int argc, char** argv) {
  const uint8_t *rsdp = rsdp_get(), *bert, *reg, *e;
  uint32_t rlen, st, dlen, i = 0;
  uint64_t raddr;
  int hexa = argc > 1 && (!strcmp(argv[1], "/H") || !strcmp(argv[1], "/h"));
  if (!rsdp) { printf("sem a copia do RSDP em 0x5F00\n"); return 1; }
  printf("tabelas ACPI:");
  tabela(rsdp, 0, 1);
  printf("\n");
  bert = tabela(rsdp, "BERT", 0);
  if (!bert) { printf("sem BERT: o firmware nao publica erro do boot anterior\n"); return 0; }
  rlen = r32(bert + 36);
  raddr = r64(bert + 40);
  printf("BERT: regiao em 0x%08X%08X, %u bytes\n", (unsigned)(raddr >> 32), (unsigned)raddr, rlen);
  if (!raddr || !rlen) return 0;
  reg = (const uint8_t*)(uintptr_t)raddr;
  st = r32(reg);
  dlen = r32(reg + 12);
  printf("bloco: status %08X (%s%s%s, %u entradas) dados %u bytes, severidade %u (0 recuperavel, 1 fatal, 2 corrigido, 3 nenhum)\n",
         st, st & 1 ? "UE " : "", st & 4 ? "CE " : "", st & 2 ? "varios UE " : "", (st >> 4) & 0x3FF, dlen, r32(reg + 16));
  if (hexa) hexdump(reg, rlen < 4096 ? rlen : 4096, raddr);
  e = reg + 20;
  while (e + 64 <= reg + 20 + dlen && i < 32) {
    char g[48];
    uint16_t rev = r16(e + 20);
    uint32_t elen = r32(e + 24);
    uint32_t hl = rev >= 0x300 ? 72 : 64;
    guid(e, g);
    printf("  secao %u: %s (%s) severidade %u rev %04X valid %02X flags %02X %u bytes FRU '%.20s'\n", i, g, sec_nome(g),
           r32(e + 16), rev, e[22], e[23], elen, (const char*)(e + 48));
    if (hl == 72 && (e[22] & 4)) printf("    hora %016llX\n", (unsigned long long)r64(e + 64));
    if (!strcmp(g, "DC3EA0B0-A144-4797-B95B-53FA242B6E1D")) x86_sec(e + hl, elen);
    else hexdump(e + hl, elen < 512 ? elen : 512, 0);
    e += hl + elen;
    i++;
    if (!elen) break;
  }
  return 0;
}
