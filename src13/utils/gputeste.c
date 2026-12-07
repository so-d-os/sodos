/* gputeste.c - GPUTESTE.EXE: confere o k_gpu (placa 3D para os programas,
 * etapa G1 de docs/GPU.md). Precisa do WIN com o AMDGFX.DLL e o passo 9
 * (WINGFX.BAT); com outro driver o k_gpu responde -1.
 *
 * 1. KG_INFO;
 * 2. BOs: 2 paginas da RAM do programa (IB e destino), 64 KB de VRAM que a
 *    CPU enxerga e 16 MB de VRAM so da placa;
 * 3. um IB na RAM, no VMID 1: escreve na VRAM vista, copia dela para a RAM,
 *    escreve e le a VRAM so da placa, escreve na RAM; confere tudo pela CPU;
 * 4. 1000 envios seguidos de um IB pequeno: envios por segundo;
 * 5. solta os BOs, menos os 16 MB: o fim do programa (gpu_pid_gone) solta.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>

#define PKT3(op, n) (3u << 30 | ((unsigned)(op) & 0xFFu) << 8 | ((unsigned)(n) & 0x3FFFu) << 16)
#define OP_WRITE_DATA 0x37u
#define OP_COPY_DATA 0x40u
#define DST_MEM (5u << 8)
#define SRC_MEM 1u
#define WR_CONFIRM (1u << 20)

static unsigned* wd(unsigned* p, unsigned long long a, unsigned v) {
  p[0] = PKT3(OP_WRITE_DATA, 3);
  p[1] = DST_MEM | WR_CONFIRM;
  p[2] = (unsigned)a & 0xFFFFFFFCu;
  p[3] = (unsigned)(a >> 32);
  p[4] = v;
  return p + 5;
}

static unsigned* cd(unsigned* p, unsigned long long de, unsigned long long para) {
  p[0] = PKT3(OP_COPY_DATA, 4);
  p[1] = SRC_MEM | DST_MEM | WR_CONFIRM;
  p[2] = (unsigned)de & 0xFFFFFFFCu;
  p[3] = (unsigned)(de >> 32);
  p[4] = (unsigned)para & 0xFFFFFFFCu;
  p[5] = (unsigned)(para >> 32);
  return p + 6;
}

static int espera(unsigned seq, unsigned ms) {
  struct k_gpu g;
  unsigned t0 = k_ms();
  for (;;) {
    g.seq = 0;
    if (k_gpu(KG_FEITO, &g) < 0) return -1;
    if ((int)(g.seq - seq) >= 0) return 0;
    if (k_ms() - t0 > ms) return -2;
    k_yield();
  }
}

static int confere(const char* o_que, unsigned lido, unsigned certo) {
  printf("  %-34s %08X %s\n", o_que, lido, lido == certo ? "ok" : "ERRADO");
  return lido == certo ? 0 : 1;
}

/* G2b: BO no VA escolhido pelo programa, dentro do contexto */
static int mapeia(int ctx, int bo, unsigned long long va, unsigned long long tam) {
  struct k_gpu m;
  memset(&m, 0, sizeof(m));
  m.ctx = (unsigned)ctx;
  m.id = bo;
  m.va = va;
  m.tam = tam;
  return k_gpu(KG_MAPEIA, &m);
}

/* IB no VA 0x20000000 do contexto; espera o fence. 0 = ok */
static int envia_ctx(int ctx, unsigned palavras) {
  struct k_gpu e;
  int r;
  memset(&e, 0, sizeof(e));
  e.ctx = (unsigned)ctx;
  e.va = 0x20000000ull;
  e.tam = palavras;
  if ((r = k_gpu(KG_ENVIA, &e)) < 0 || espera(e.seq, 1000)) {
    printf("  envio no contexto %d: %d (sem fence?)\n", ctx, r);
    return 1;
  }
  return 0;
}

int main(void) {
  struct k_gpu_info in;
  struct k_gpu bib, bdst, bvis, bvr, e;
  char* mem;
  unsigned *ib, *p, t0, i, ms;
  volatile unsigned *dst, *vis;
  unsigned long long a;
  int r, erros = 0;

  r = k_gpu(KG_INFO, &in);
  if (r < 0) {
    printf("k_gpu: %d (placa sem 3D: precisa do WIN aberto pelo WINGFX, com o AMDGFX.DLL)\n", r);
    return 1;
  }
  printf("k_gpu versao %u: VRAM %u MB, VA %llX..%llX\n", in.versao, in.vram_mb, in.va_ini, in.va_fim);
  printf("  livre: VRAM %llu MB, VRAM vista %llu KB; fences %u/%u; BOs %u\n", in.vram_livre >> 20,
         in.vis_livre >> 10, in.seq_feito, in.seq_enviado, in.bos);

  /* duas paginas da RAM do programa, alinhadas em 4 KB */
  mem = (char*)malloc(3 * 4096);
  if (!mem) {
    printf("sem memoria\n");
    return 1;
  }
  a = ((unsigned long long)mem + 4095u) & ~4095ull;
  ib = (unsigned*)a;
  dst = (volatile unsigned*)(a + 4096u);
  for (i = 0; i < 1024; i++) {
    ib[i] = 0x80000000u;
    dst[i] = 0x11111111u;
  }
  memset(&bib, 0, sizeof(bib));
  bib.cpu = a;
  bib.tam = 4096;
  bdst = bib;
  bdst.cpu = a + 4096u;
  memset(&bvis, 0, sizeof(bvis));
  bvis.tam = 65536;
  bvis.flags = KG_CPU;
  memset(&bvr, 0, sizeof(bvr));
  bvr.tam = 16u << 20;
  if ((r = k_gpu(KG_RAM, &bib)) < 0 || (r = k_gpu(KG_RAM, &bdst)) < 0 ||
      (r = k_gpu(KG_VRAM, &bvis)) < 0 || (r = k_gpu(KG_VRAM, &bvr)) < 0) {
    printf("BO: %d\n", r);
    return 1;
  }
  printf("BOs: IB va %llX (cpu %llX), RAM va %llX, VRAM vista va %llX (cpu %llX), VRAM va %llX\n", bib.va,
         bib.cpu, bdst.va, bvis.va, bvis.cpu, bvr.va);
  vis = (volatile unsigned*)bvis.cpu;
  vis[1024] = 0x44444444u;

  /* um IB com tudo */
  p = ib;
  p = wd(p, bvis.va, 0xA1A1A1A1u);
  p = cd(p, bvis.va + 4096u, bdst.va);
  p = wd(p, bvr.va + (8u << 20), 0xA3A3A3A3u);
  p = cd(p, bvr.va + (8u << 20), bdst.va + 4u);
  p = wd(p, bdst.va + 8u, 0xA5A5A5A5u);
  memset(&e, 0, sizeof(e));
  e.va = bib.va;
  e.tam = (unsigned long long)(p - ib);
  if ((r = k_gpu(KG_ENVIA, &e)) < 0) {
    printf("KG_ENVIA: %d\n", r);
    return 1;
  }
  if (espera(e.seq, 2000)) {
    printf("o fence %u nao chegou em 2 s\n", e.seq);
    return 1;
  }
  printf("IB de %llu palavras, fence %u:\n", e.tam, e.seq);
  erros += confere("escrita na VRAM vista (CPU le)", vis[0], 0xA1A1A1A1u);
  erros += confere("VRAM vista -> RAM (COPY_DATA)", dst[0], 0x44444444u);
  erros += confere("VRAM so da placa -> RAM", dst[1], 0xA3A3A3A3u);
  erros += confere("escrita na RAM", dst[2], 0xA5A5A5A5u);

  /* envios seguidos: o IB so escreve o numero do envio */
  t0 = k_ms();
  for (i = 0; i < 1000; i++) {
    wd(ib, bdst.va + 12u, i);
    e.tam = 5;
    if ((r = k_gpu(KG_ENVIA, &e)) < 0) {
      printf("KG_ENVIA %u: %d\n", i, r);
      return 1;
    }
    /* o mesmo IB e reescrito: espera o anterior antes */
    if (espera(e.seq, 1000)) {
      printf("envio %u: sem fence\n", i);
      return 1;
    }
  }
  ms = k_ms() - t0;
  erros += confere("ultimo dos 1000 envios", dst[3], 999u);
  printf("1000 envios com espera: %u ms (%u por segundo)\n", ms, ms ? 1000000u / ms : 0);

  /* G2a: com o BAR0 inteiro, um BO grande de VRAM tem ponteiro da CPU ate o fim */
  if (in.vram_cpu_mb > 64u) {
    struct k_gpu big;
    volatile unsigned* bc;
    unsigned long long fim = (1ull << 30) - 4096u;
    memset(&big, 0, sizeof(big));
    big.tam = 1ull << 30;
    big.flags = KG_CPU;
    if ((r = k_gpu(KG_VRAM, &big)) < 0 || !big.cpu) {
      printf("BO de 1 GB com ponteiro da CPU: %d (cpu %llX)\n", r, big.cpu);
      erros++;
    } else {
      bc = (volatile unsigned*)big.cpu;
      printf("BO de 1 GB: va %llX, cpu %llX (VRAM com CPU: %u MB)\n", big.va, big.cpu, in.vram_cpu_mb);
      bc[fim / 4] = 0xB1B1B1B1u;                 /* a CPU escreve no fim, a placa copia */
      p = cd(ib, big.va + fim, bdst.va + 16u);
      p = wd(p, big.va + fim + 4u, 0xB2B2B2B2u); /* a placa escreve, a CPU le */
      e.tam = (unsigned long long)(p - ib);
      if (k_gpu(KG_ENVIA, &e) < 0 || espera(e.seq, 1000)) {
        printf("IB do BO de 1 GB: sem fence\n");
        erros++;
      } else {
        erros += confere("fim do BO de 1 GB: CPU -> placa", dst[4], 0xB1B1B1B1u);
        erros += confere("fim do BO de 1 GB: placa -> CPU", bc[fim / 4 + 1], 0xB2B2B2B2u);
      }
      k_gpu(KG_SOLTA, &big);
    }
  } else {
    printf("VRAM com CPU: %u MB (sem o BAR0 inteiro; precisa do kernel 379)\n", in.vram_cpu_mb);
  }

  /* G2b: contextos com VMID e tabela proprios; o programa escolhe o VA. O
   * mesmo VA (0x30000000) e um BO de VRAM diferente em cada contexto. */
  if (in.versao >= 2 && in.ctx_livres >= 2) {
    struct k_gpu c1, c2, v1, v2, d;
    volatile unsigned *p1, *p2;
    memset(&c1, 0, sizeof(c1));
    c2 = c1;
    v1 = c1;
    v1.tam = 65536;
    v1.flags = KG_CPU | KG_SEM_VA;
    v2 = v1;
    if ((r = k_gpu(KG_CTX, &c1)) < 0 || (r = k_gpu(KG_CTX, &c2)) < 0 || (r = k_gpu(KG_VRAM, &v1)) < 0 ||
        (r = k_gpu(KG_VRAM, &v2)) < 0 || (r = mapeia(c1.id, bib.id, 0x20000000ull, 4096)) < 0 ||
        (r = mapeia(c1.id, bdst.id, 0x20001000ull, 4096)) < 0 ||
        (r = mapeia(c1.id, v1.id, 0x30000000ull, 65536)) < 0 ||
        (r = mapeia(c2.id, bib.id, 0x20000000ull, 4096)) < 0 ||
        (r = mapeia(c2.id, v2.id, 0x30000000ull, 65536)) < 0) {
      printf("contextos: %d\n", r);
      erros++;
    } else {
      printf("contextos %d e %d (VA escolhido 0x30000000 nos dois; BOs %llX e %llX)\n", c1.id, c2.id, v1.cpu,
             v2.cpu);
      p1 = (volatile unsigned*)v1.cpu;
      p2 = (volatile unsigned*)v2.cpu;
      p1[0] = 0x11111111u;
      p2[0] = 0x11111111u;
      p = wd(ib, 0x30000000ull, 0xC1C1C1C1u);
      p = cd(p, 0x30000000ull, 0x20001000ull + 20u);
      p = wd(p, 0x20001000ull + 24u, 0xC2C2C2C2u);
      erros += envia_ctx(c1.id, (unsigned)(p - ib));
      erros += confere("contexto 1: VRAM pelo VA dele", p1[0], 0xC1C1C1C1u);
      erros += confere("contexto 1: copia para a RAM", dst[5], 0xC1C1C1C1u);
      erros += confere("contexto 1: RAM pelo VA dele", dst[6], 0xC2C2C2C2u);
      wd(ib, 0x30000000ull, 0xC3C3C3C3u);
      erros += envia_ctx(c2.id, 5);
      erros += confere("contexto 2: mesmo VA, outro BO", p2[0], 0xC3C3C3C3u);
      erros += confere("contexto 1 nao mudou", p1[0], 0xC1C1C1C1u);
      memset(&d, 0, sizeof(d));
      d.ctx = (unsigned)c1.id;
      d.va = 0x30000000ull;
      d.tam = 65536;
      r = k_gpu(KG_DESMAPEIA, &d);
      wd(ib, 0x30000000ull, 0xC4C4C4C4u);   /* sem mapeamento: vai para a pagina dummy */
      erros += envia_ctx(c1.id, 5);
      erros += confere("desmapeado: o BO nao muda", p1[0], 0xC1C1C1C1u);
      if (r != 1) {
        printf("  KG_DESMAPEIA devolveu %d (esperado 1)\n", r);
        erros++;
      }
      k_gpu(KG_CTX_SOLTA, &c1);
      k_gpu(KG_SOLTA, &v1);
      printf("o contexto %d fica: o fim do programa solta\n", c2.id);
    }
  } else {
    printf("contextos: versao %u, livres %u (precisa do AMDGFX da G2b)\n", in.versao, in.ctx_livres);
  }

  /* G2c: o que o Mesa le da placa */
  if (in.versao >= 3) {
    static const unsigned tile[32] = {
      0x00800310u, 0x00800B10u, 0x00801310u, 0x00801B10u, 0x00802B10u, 0x00802B08u, 0x00802B14u, 0x00802954u,
      0x00000304u, 0x02000308u, 0x02000310u, 0x06000314u, 0x06000154u, 0x02400308u, 0x02400310u, 0x02400330u,
      0x06400314u, 0x06400154u, 0x0040030Cu, 0x0100030Cu, 0x0100031Cu, 0x01000334u, 0x01000324u, 0x01000164u,
      0x0040031Cu, 0x01000320u, 0x01000338u, 0x02C00308u, 0x02C00310u, 0x06C00314u, 0x06C00154u, 0x00000000u,
    };
    static const unsigned macro[16] = {
      0xE8u, 0xE8u, 0xE8u, 0xE8u, 0xD4u, 0xC0u, 0xC0u, 0u, 0xECu, 0xE8u, 0xD4u, 0xD0u, 0x80u, 0x40u, 0x40u, 0u,
    };
    struct k_gpu_placa pl;
    struct k_gpu_reg rg;
    unsigned dif = 0, se;
    memset(&pl, 0, sizeof(pl));
    if ((r = k_gpu(KG_PLACA, &pl)) < 0) {
      printf("KG_PLACA: %d\n", r);
      erros++;
    } else {
      printf("placa %08X rev pci %02X efuse %u externa %02X familia %u: %u SE x %u SH, CUs %u (%X %X %X %X), "
             "RBs %u (%X)\n",
             pl.pci_id, pl.pci_rev, pl.rev_id, pl.ext_rev, pl.familia, pl.n_se, pl.sh_por_se, pl.cu_ativos,
             pl.cu_bitmap[0], pl.cu_bitmap[1], pl.cu_bitmap[2], pl.cu_bitmap[3], pl.n_rb, pl.rb_mascara);
      printf("  gb_addr %08X ramcfg %08X; firmware CE %u/%u PFP %u/%u ME %u/%u (versao/feature)\n",
             pl.gb_addr_config, pl.mc_arb_ramcfg, pl.fw_ver[1], pl.fw_feat[1], pl.fw_ver[2], pl.fw_feat[2],
             pl.fw_ver[3], pl.fw_feat[3]);
      erros += confere("init da G2c rodou", pl.constantes, 1u);
    }
    memset(&rg, 0, sizeof(rg));
    rg.reg = 0x2644;   /* GB_TILE_MODE0..31 */
    rg.n = 32;
    rg.se = rg.sh = 0xFFFFFFFFu;
    if ((r = k_gpu(KG_REG, &rg)) < 0) {
      printf("KG_REG tiling: %d\n", r);
      erros++;
    } else {
      for (i = 0; i < 32; i++) dif += rg.v[i] != tile[i];
      erros += confere("GB_TILE_MODE iguais ao Linux (difs)", dif, 0u);
    }
    rg.reg = 0x2664;   /* GB_MACROTILE_MODE0..15 (o 7 o Linux nao grava) */
    rg.n = 16;
    dif = 0;
    if (k_gpu(KG_REG, &rg) == 0) {
      for (i = 0; i < 16; i++) dif += i != 7 && rg.v[i] != macro[i];
      erros += confere("GB_MACROTILE_MODE iguais (difs)", dif, 0u);
    }
    for (se = 0; se < 4; se++) {
      rg.reg = 0xA0D4;   /* PA_SC_RASTER_CONFIG e _1 do SE */
      rg.n = 2;
      rg.se = se;
      rg.sh = 0xFFFFFFFFu;
      r = k_gpu(KG_REG, &rg);
      printf("  SE %u: raster %08X %08X (%d)\n", se, rg.v[0], rg.v[1], r);
    }
    rg.reg = 0;        /* fora da lista: tem de recusar */
    rg.n = 1;
    rg.se = rg.sh = 0xFFFFFFFFu;
    erros += confere("registrador fora da lista recusado", (unsigned)k_gpu(KG_REG, &rg), (unsigned)-2);
  } else {
    printf("KG_PLACA/KG_REG: versao %u (precisa do AMDGFX da G2c)\n", in.versao);
  }

  /* G2d: envio no formato do amdgpu_cs: preambulo + IB principal no contexto e
   * o user fence (seq em 64 bits) num BO da RAM, que o programa le sozinho */
  if (in.versao >= 4 && in.ctx_livres >= 1) {
    struct k_gpu c3;
    struct k_gpu_cs cs;
    unsigned* ib2 = ib + 64;   /* VA 0x20000100 */
    unsigned uf_falhas = 0;
    memset(&c3, 0, sizeof(c3));
    if ((r = k_gpu(KG_CTX, &c3)) < 0 || (r = mapeia(c3.id, bib.id, 0x20000000ull, 4096)) < 0 ||
        (r = mapeia(c3.id, bdst.id, 0x20001000ull, 4096)) < 0) {
      printf("contexto da G2d: %d\n", r);
      erros++;
    } else {
      dst[7] = dst[8] = dst[9] = 0x11111111u;
      dst[64] = dst[65] = 0x11111111u;
      wd(ib, 0x20001000ull + 28u, 0xD1D1D1D1u);                  /* preambulo */
      p = wd(ib2, 0x20001000ull + 32u, 0xD2D2D2D2u);             /* principal */
      p = cd(p, 0x20001000ull + 28u, 0x20001000ull + 36u);       /* le o que o preambulo escreveu */
      memset(&cs, 0, sizeof(cs));
      cs.ctx = (unsigned)c3.id;
      cs.n_ib = 2;
      cs.ib[0].va = 0x20000000ull;
      cs.ib[0].palavras = 5;
      cs.ib[0].flags = KG_IB_PREAMBULO;
      cs.ib[1].va = 0x20000100ull;
      cs.ib[1].palavras = (unsigned)(p - ib2);
      cs.fence_bo = bdst.id;
      cs.fence_desloc = 256;   /* dst[64..65] */
      if ((r = k_gpu(KG_ENVIA_CS, &cs)) < 0 || espera(cs.seq, 1000)) {
        printf("KG_ENVIA_CS: %d (sem fence?)\n", r);
        erros++;
      } else {
        printf("KG_ENVIA_CS com 2 IBs no contexto %d, seq %u:\n", c3.id, cs.seq);
        erros += confere("preambulo escreveu", dst[7], 0xD1D1D1D1u);
        erros += confere("principal escreveu", dst[8], 0xD2D2D2D2u);
        erros += confere("principal viu o preambulo", dst[9], 0xD1D1D1D1u);
        erros += confere("user fence (baixo) = seq", dst[64], cs.seq);
        erros += confere("user fence (alto)", dst[65], 0u);
      }
      /* 1000 envios esperando pelo user fence, como o Mesa espera */
      cs.n_ib = 1;
      cs.ib[0].va = 0x20000100ull;
      cs.ib[0].palavras = 5;
      cs.ib[0].flags = 0;
      t0 = k_ms();
      for (i = 0; i < 1000; i++) {
        unsigned t1;
        wd(ib2, 0x20001000ull + 40u, i);
        if ((r = k_gpu(KG_ENVIA_CS, &cs)) < 0) {
          printf("KG_ENVIA_CS %u: %d\n", i, r);
          erros++;
          break;
        }
        t1 = k_ms();
        while ((int)(dst[64] - cs.seq) < 0) {
          if (k_ms() - t1 > 1000u) {
            uf_falhas++;
            break;
          }
          k_yield();
        }
        if (uf_falhas) break;
      }
      ms = k_ms() - t0;
      erros += confere("user fence chegou em todos", uf_falhas, 0u);
      erros += confere("ultimo dos 1000 pelo user fence", dst[10], 999u);
      printf("1000 envios esperando pelo user fence: %u ms\n", ms);
      k_gpu(KG_CTX_SOLTA, &c3);
    }
  } else {
    printf("KG_ENVIA_CS: versao %u (precisa do AMDGFX da G2d)\n", in.versao);
  }

  k_gpu(KG_SOLTA, &bib);
  k_gpu(KG_SOLTA, &bdst);
  k_gpu(KG_SOLTA, &bvis);
  printf("os 16 MB da VRAM ficam: o fim do programa solta (veja [amdg3] no GPU.LOG)\n");
  printf(erros ? "GPUTESTE: %d ERRO(S)\n" : "GPUTESTE: TUDO CERTO\n", erros);
  return erros ? 1 : 0;
}
