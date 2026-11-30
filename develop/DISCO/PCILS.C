/* PCILS.C - PCILS.EXE: controladores de disco e USB no PCI (so leitura).
 *
 *   PCILS        NVMe, SATA (AHCI), IDE, outros de armazenamento e USB
 *   PCILS TUDO   todas as funcoes PCI
 *
 * Le a configuracao PCI pelas portas CF8/CFC. O cc do SODOS nao tem asm
 * embutido: as portas sao lidas por um trecho de codigo de maquina, como no
 * src13/utils/somdiag.c. Nao grava nada no PCI nem nos discos. */
#include <stdio.h>
#include <string.h>

/* mov dx, imm16 ; mov eax, imm32 ; out dx, eax ; ret */
static unsigned char cod_outl[] = { 0x66, 0xBA, 0xF8, 0x0C, 0xB8, 0, 0, 0, 0, 0xEF, 0xC3 };
/* mov dx, imm16 ; in eax, dx ; ret */
static unsigned char cod_inl[] = { 0x66, 0xBA, 0xFC, 0x0C, 0xED, 0xC3 };

static unsigned pci_once(unsigned b, unsigned d, unsigned f, unsigned off) {
  void (*o)(void) = (void (*)(void))cod_outl;
  unsigned (*i)(void) = (unsigned (*)(void))cod_inl;
  unsigned a = 0x80000000u | b << 16 | d << 11 | f << 8 | (off & 0xFCu);
  cod_outl[5] = (unsigned char)a;
  cod_outl[6] = (unsigned char)(a >> 8);
  cod_outl[7] = (unsigned char)(a >> 16);
  cod_outl[8] = (unsigned char)(a >> 24);
  o();
  return i();
}

/* O kernel tambem usa CF8/CFC: le ate duas leituras seguidas baterem. */
static unsigned pci_rd(unsigned b, unsigned d, unsigned f, unsigned off) {
  unsigned v = pci_once(b, d, f, off), w, n;
  for (n = 0; n < 8; n++) {
    w = pci_once(b, d, f, off);
    if (w == v) break;
    v = w;
  }
  return v;
}

static const char* nome(unsigned cl) {
  if (cl == 0x010802) return "NVMe";
  if (cl == 0x010601) return "SATA AHCI";
  if ((cl >> 8) == 0x0101) return "IDE";
  if ((cl >> 8) == 0x0104) return "RAID";
  if ((cl >> 8) == 0x0107) return "SAS";
  if ((cl >> 16) == 0x01) return "armazenamento";
  if (cl == 0x0C0330) return "USB xHCI";
  if (cl == 0x0C0320) return "USB EHCI";
  if ((cl >> 8) == 0x0C03) return "USB";
  return "";
}

int main(int argc, char** argv) {
  unsigned b, d, f, achou = 0;
  int tudo = argc > 1 && (!strcmp(argv[1], "TUDO") || !strcmp(argv[1], "tudo"));
  printf("PCI       vendor:dev  classe  tipo\n");
  for (b = 0; b < 256; b++)
    for (d = 0; d < 32; d++) {
      unsigned nf = 1;
      for (f = 0; f < nf; f++) {
        unsigned id = pci_rd(b, d, f, 0), cl;
        if (id == 0xFFFFFFFFu || id == 0) continue;
        if (f == 0 && (pci_rd(b, d, 0, 0x0C) & 0x00800000u)) nf = 8;
        cl = pci_rd(b, d, f, 8) >> 8;
        if (!tudo && (cl >> 16) != 0x01 && (cl >> 8) != 0x0C03) continue;
        printf("%02X:%02X.%X   %04X:%04X   %06X  %s\n", b, d, f, id & 0xFFFFu, id >> 16, cl, nome(cl));
        achou++;
      }
    }
  if (!achou) printf("nada encontrado\n");
  return 0;
}
