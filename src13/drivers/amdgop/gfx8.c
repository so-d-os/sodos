/* gfx8.c - Etapa F da RX 570: o motor grafico (GFX 8, gfx_v8_0 do Linux 6.12).
 * Incluido pelo amdgop.c com AMD_GFX (que liga AMD_SDMA: usa o SMU, o HDP e
 * a VRAM ja preparados pela etapa E). docs/GPU.md, "Etapa F".
 *
 * 1. microcodigos: como a SDMA, pelo SMU (smu7_request_smu_load_fw). Uma
 *    tabela SMU_DRAMData_TOC propria com RLC_G, CP_CE, CP_PFP e CP_ME; o MEC
 *    (computacao) fica de fora e parado. Antes da carga o CP e o RLC param.
 * 2. RLC: na Polaris 10 o gfx_v8_0_rlc_resume e so parar, reset pelo GRBM e
 *    ligar (o init_pg com CSB e listas de save/restore e da Polaris 11/12).
 *    A interrupcao de GUI idle fica desligada: nao ha anel de IH, e sem
 *    clock gating o RLC nao precisa dela.
 * 3. CP: anel GFX 0 de 16 KB na VRAM, VMID 0 com a VM desligada (enderecos do
 *    MC, 0xF4_xxxx_xxxx), sem doorbell, rptr escrito pelo CP na VRAM; depois o
 *    preambulo de clear state (vi_cs_data) como gfx_v8_0_cp_gfx_start.
 * 4. testes: SCRATCH_REG0 por SET_UCONFIG_REG (ring_test_ring), fence por
 *    EVENT_WRITE_EOP na VRAM, WRITE_DATA por um IB (ring_test_ib) e o tempo de
 *    ida e volta de um fence.
 *
 * Memoria: VRAM de 44 a 45 MB (acima da SDMA, que vai ate SD_FIM = 44 MB).
 * Toda espera tem limite em ms e em voltas. Se algo falha, o CP e o RLC
 * voltam a parar e o resto do driver (tela, cursor, SDMA) segue igual. */

#include "clearstate_defs.h"
#include "clearstate_vi.h"

#define GX_BASE 0x02C00000u
#define GX_TOC (GX_BASE + 0x00000u)
#define GX_UCODE (GX_BASE + 0x10000u)    /* 4 imagens de ate 64 KB */
#define GX_UCODE_MAX 0x10000u
#define GX_RING (GX_BASE + 0x80000u)
#define GX_RING_DW 4096u                 /* 16 KB: RB_BUFSZ = log2(16384 / 8) = 11 */
#define GX_RING_BUFSZ 11u
#define GX_WB (GX_BASE + 0x90000u)       /* rptr escrito pelo CP */
#define GX_FENCE (GX_BASE + 0x90040u)
#define GX_TESTE (GX_BASE + 0x90080u)
#define GX_IB (GX_BASE + 0x91000u)
#define GX_FIM (GX_BASE + 0x100000u)

/* registradores (gfx_8_0_d.h) */
#define GX_GRBM_CNTL 0x2000u
#define GX_GRBM_SOFT_RESET 0x2008u
#define GX_GRBM_GFX_INDEX 0xC200u
#define GX_SCRATCH_REG0 0xC040u
#define GX_CP_STAT 0x21A0u
#define GX_CP_BUSY_STAT 0x219Fu
#define GX_CP_STALLED_STAT1 0x219Du
#define GX_CP_ME_HEADER_DUMP 0x21A1u
#define GX_CP_PFP_HEADER_DUMP 0x21A2u
#define GX_CP_CPF_STATUS 0x2087u
#define GX_CP_RB0_RPTR 0x21C0u
#define GX_CP_RB_WPTR_DELAY 0x21C1u
#define GX_CP_RB0_BASE 0x3040u
#define GX_CP_RB0_CNTL 0x3041u
#define GX_CP_RB0_RPTR_ADDR 0x3043u
#define GX_CP_RB0_RPTR_ADDR_HI 0x3044u
#define GX_CP_RB0_WPTR 0x3045u
#define GX_CP_RB_WPTR_POLL_ADDR_LO 0x3046u
#define GX_CP_RB_WPTR_POLL_ADDR_HI 0x3047u
#define GX_CP_DEVICE_ID 0x304Bu
#define GX_CP_ENDIAN_SWAP 0x3050u
#define GX_CP_RB_VMID 0x3051u
#define GX_CP_RB_DOORBELL_CONTROL 0x3059u
#define GX_CP_INT_CNTL_RING0 0x306Au
#define GX_CP_MAX_CONTEXT 0x30AEu
#define GX_CP_RB0_BASE_HI 0x30B1u
#define GX_RLC_CNTL 0xEC00u
#define GX_RLC_STAT 0xEC04u
#define GX_RLC_GPM_STAT 0xEC40u
#define GX_RLC_SERDES_CU 0xEC61u
#define GX_RLC_SERDES_NONCU 0xEC62u
/* campos (gfx_8_0_sh_mask.h) */
#define GX_ME_HALT 0x10000000u
#define GX_PFP_HALT 0x04000000u
#define GX_CE_HALT 0x01000000u
#define GX_MEC_HALT 0x50000000u          /* CP_MEC_CNTL: MEC_ME1_HALT | MEC_ME2_HALT */
#define GX_RLC_F32 1u
#define GX_RESET_RLC 0x4u
#define GX_INT_IDLE 0x003C0000u          /* CNTX_BUSY, CNTX_EMPTY, CMP_BUSY, GFX_IDLE */
#define GX_DOORBELL_EN 0x40000000u
#define GX_RPTR_WR_ENA 0x80000000u
#define GX_NONCU_MASK 0x000DFFFFu        /* SE, GC, TC0, TC1 */
#define GX_BROADCAST 0xE0000000u         /* GRBM_GFX_INDEX: SE, SH e instancia */
#define GX_POLARIS10_SE 4u
/* pacotes PM4 (vid.h) */
#define GX_PKT3(op, n) (3u << 30 | ((uint32_t)(op) & 0xFFu) << 8 | ((uint32_t)(n) & 0x3FFFu) << 16)
#define GX_OP_NOP 0x10u
#define GX_OP_SET_BASE 0x11u
#define GX_OP_CLEAR_STATE 0x12u
#define GX_OP_CONTEXT_CONTROL 0x28u
#define GX_OP_WRITE_DATA 0x37u
#define GX_OP_INDIRECT_BUFFER 0x3Fu
#define GX_OP_EVENT_WRITE_EOP 0x47u
#define GX_OP_PREAMBLE_CNTL 0x4Au
#define GX_OP_SET_CONTEXT_REG 0x69u
#define GX_OP_SET_UCONFIG_REG 0x79u
#define GX_CONTEXT_REG_START 0xA000u
#define GX_UCONFIG_REG_START 0xC000u
#define GX_PA_SC_RASTER_CONFIG 0xA0D4u
#define GX_PREAMBLE_BEGIN (2u << 28)
#define GX_PREAMBLE_END (3u << 28)
#define GX_CE_PARTITION_BASE 3u
#define GX_WD_DST_MEM (5u << 8)          /* WRITE_DATA_DST_SEL(5): memoria */
#define GX_WR_CONFIRM (1u << 20)
#define GX_EOP_FLAGS (1u << 16 | 1u << 17 | 1u << 15 | 0x14u | 5u << 8)
                                         /* TCL1, TC, TC_WB, CACHE_FLUSH_AND_INV_TS_EVENT, index 5 */
#define GX_DATA_SEL32 (1u << 29)
/* Polaris 10: golden_settings_polaris10_a11 / polaris10_golden_common_all */
#define GX_RASTER_CONFIG 0x16000012u
#define GX_RASTER_CONFIG_1 0x0000002Au
#define GX_MAX_HW_CONTEXTS 8u
/* SMU (smu_ucode_xfer_vi.h) */
#define GX_ID_CP_CE 3u
#define GX_ID_CP_PFP 4u
#define GX_ID_CP_ME 5u
#define GX_ID_RLC_G 10u
#define GX_MASK_CARGA (0x400u | 0x8u | 0x10u | 0x20u)   /* RLC_G, CE, PFP, ME */

#define GX_RLC_PG_CNTL 0xEC43u
#define GX_RLC_CGCG_CGLS_CTRL 0xEC49u
#define GX_RLC_CGCG_CGLS_CTRL_3D 0xEC9Du
#define GX_CGCG_CGLS_EN 0x3u
#define GX_PG_EN 0x1Du                   /* GFX_POWER_GATING, DYN/STATIC_PER_CU, GFX_PIPELINE */

static int gx_ligado;            /* anel ligado (o fini para) */
static uint32_t gx_max = 99;     /* ultimo passo a rodar (1o byte da chave GFXTESTE) */
static int gx_res = 1;           /* 1 = nao tentou; 0 = funcionando; <0 = falhou */
static uint32_t gx_wptr;         /* em palavras, sem dar a volta */
static uint32_t gx_seq;
static uint32_t gx_ciclos_fence; /* ida e volta de um fence vazio */

static void gx_pausa_ms(uint32_t ms) {
  uint32_t t0 = k->ms(), voltas = 0;
  while (k->ms() - t0 <= ms && ++voltas < 50000000u) {}
}

static void gx_salva(void) {
  if (k->ext2 == GPU_KAPI_EXT2 && k->log_save) k->log_save();
}

/* Marco antes de cada passo arriscado: vai para o GPU.LOG no disco ja (o PC
 * reinicia sozinho se a placa derruba o barramento, e o log so em RAM se
 * perdia; 2026-12-07). Devolve 0 se o passo n pode rodar. */
static int gx_passo(uint32_t n, const char* texto) {
  log_kv("[amdgfx] passo ", n);
  k->log(": ");
  k->log(texto);
  if (n > gx_max) {
    log_kv(" (parado aqui: a chave GFXTESTE pede ate o passo ", gx_max);
    k->log(")\n");
  } else {
    k->log("\n");
  }
  gx_salva();
  return n > gx_max ? 1 : 0;
}

static void gx_put(uint32_t v) {
  *sd_p(GX_RING + (gx_wptr % GX_RING_DW) * 4u) = v;
  gx_wptr++;
}

static void gx_commit(void) {
  sd_hdp_flush();
  pl_w(GX_CP_RB0_WPTR, gx_wptr % GX_RING_DW);
  (void)pl_r(GX_CP_RB0_WPTR);
}

static void gx_estado(const char* onde) {
  k->log("[amdgfx] ");
  k->log(onde);
  log_kv(": grbm ", pl_r(PL_GRBM_STATUS));
  log_kv(" grbm2 ", pl_r(PL_GRBM_STATUS2));
  log_kv(" cp_stat ", pl_r(GX_CP_STAT));
  log_kv(" busy ", pl_r(GX_CP_BUSY_STAT));
  log_kv(" stalled1 ", pl_r(GX_CP_STALLED_STAT1));
  log_kv(" cpf ", pl_r(GX_CP_CPF_STATUS));
  log_kv("\n[amdgfx]   me_cntl ", pl_r(PL_CP_ME_CNTL));
  log_kv(" rptr ", pl_r(GX_CP_RB0_RPTR));
  log_kv(" wptr ", pl_r(GX_CP_RB0_WPTR));
  log_kv(" rptr_wb ", sd_le(GX_WB));
  log_kv(" me_hdr ", pl_r(GX_CP_ME_HEADER_DUMP));
  log_kv(" pfp_hdr ", pl_r(GX_CP_PFP_HEADER_DUMP));
  log_kv(" rlc ", pl_r(GX_RLC_CNTL));
  log_kv(" rlc_stat ", pl_r(GX_RLC_STAT));
  log_kv(" rlc_gpm ", pl_r(GX_RLC_GPM_STAT));
  log_kv(" cgcg ", pl_r(GX_RLC_CGCG_CGLS_CTRL));
  log_kv(" cgcg3d ", pl_r(GX_RLC_CGCG_CGLS_CTRL_3D));
  log_kv(" pg ", pl_r(GX_RLC_PG_CNTL));
  k->log("\n");
}

/* CP grafico e MEC parados (gfx_v8_0_cp_enable(false)) */
static void gx_cp_para(void) {
  pl_w(PL_CP_ME_CNTL, pl_r(PL_CP_ME_CNTL) | GX_ME_HALT | GX_PFP_HALT | GX_CE_HALT);
  pl_w(PL_CP_MEC_CNTL, GX_MEC_HALT);
  gx_pausa_ms(1);
}

static int gx_rlc_serdes(void) {
  uint32_t se, t0, voltas;
  int r = 0;
  for (se = 0; se < GX_POLARIS10_SE; se++) {
    pl_w(GX_GRBM_GFX_INDEX, 0x40000000u | se << 16);   /* SE se, SH 0, todas as instancias */
    t0 = k->ms();
    voltas = 0;
    while (pl_r(GX_RLC_SERDES_CU) != 0)
      if (k->ms() - t0 > 2u || ++voltas > 2000000u) {
        log_kv("[amdgfx] RLC serdes ocupado no SE ", se);
        log_kv(": cu ", pl_r(GX_RLC_SERDES_CU));
        k->log("\n");
        r = -1;
        break;
      }
  }
  pl_w(GX_GRBM_GFX_INDEX, GX_BROADCAST);
  if (pl_espera(0, GX_RLC_SERDES_NONCU, GX_NONCU_MASK, 0, 0, 2) != 0) {
    log_kv("[amdgfx] RLC serdes (nao CU) ocupado: ", pl_r(GX_RLC_SERDES_NONCU));
    k->log("\n");
    r = -1;
  }
  return r;
}

/* gfx_v8_0_rlc_stop */
static int gx_rlc_para(void) {
  pl_w(GX_RLC_CNTL, pl_r(GX_RLC_CNTL) & ~GX_RLC_F32);
  pl_w(GX_CP_INT_CNTL_RING0, pl_r(GX_CP_INT_CNTL_RING0) & ~GX_INT_IDLE);
  return gx_rlc_serdes();
}

/* A placa ainda responde? Depois do reset do RLC na 1a versao (2026-12-07)
 * todo registrador e a VRAM liam FFFFFFFF: a placa saiu do barramento, e
 * escrever nela depois travou a maquina. */
static int gx_morta;
static int gx_vivo(const char* onde) {
  if (pl_r(PL_GRBM_STATUS) != 0xFFFFFFFFu && pl_r(PL_CONFIG_MEMSIZE) != 0xFFFFFFFFu) return 1;
  gx_morta = 1;
  k->log("[amdgfx] A PLACA NAO RESPONDE (FFFFFFFF) depois de: ");
  k->log(onde);
  k->log("; nada mais e escrito nela\n");
  return 0;
}

/* golden_settings_polaris10_a11 + polaris10_golden_common_all (gfx_v8_0.c),
 * como amdgpu_device_program_register_sequence da familia VI: mascara
 * FFFFFFFF = grava o valor; senao (lido & ~mascara) | valor. O
 * RLC_CGCG_CGLS_CTRL com mascara 3 desliga o clock gating: o Linux faz isto
 * antes de tocar no RLC. Fica de fora o CG_ACLK_CNTL (registrador do SMC). */
static const uint32_t gx_golden[] = {
  0x0CD4u, 0x000C0FC0u, 0x000C0200u,   /* ATC_MISC_CG */
  0x2684u, 0x0001F3CFu, 0x00007208u,   /* CB_HW_CONTROL */
  0x2686u, 0x0F000000u, 0x0F000000u,   /* CB_HW_CONTROL_2 */
  0x2683u, 0x000001FFu, 0x00000040u,   /* CB_HW_CONTROL_3 */
  0x260Du, 0xF00FFFFFu, 0x00000400u,   /* DB_DEBUG2 */
  0x22FCu, 0xFFFFFFFFu, 0x20000001u,   /* PA_SC_ENHANCE */
  0xC281u, 0x0000FF0Fu, 0x00000000u,   /* PA_SC_LINE_STIPPLE_STATE */
  0xA0D4u, 0x3F3FFFFFu, 0x16000012u,   /* PA_SC_RASTER_CONFIG */
  0xA0D5u, 0x0000003Fu, 0x0000002Au,   /* PA_SC_RASTER_CONFIG_1 */
  0xEC49u, 0x00000003u, 0x0001003Cu,   /* RLC_CGCG_CGLS_CTRL */
  0xEC9Du, 0xFFFFFFFFu, 0x0001003Cu,   /* RLC_CGCG_CGLS_CTRL_3D */
  0x2300u, 0x07F80000u, 0x07180000u,   /* SQ_CONFIG */
  0x2542u, 0x000F000Fu, 0x000B0000u,   /* TA_CNTL_AUX */
  0x2B80u, 0x00100000u, 0xF31FFF7Fu,   /* TCC_CTRL */
  0x2B05u, 0x000003FFu, 0x000000F7u,   /* TCP_ADDR_CONFIG */
  0x2B04u, 0xFFFFFFFFu, 0x00000000u,   /* TCP_CHAN_STEER_HI */
  0x2232u, 0x00000004u, 0x00000004u,   /* VGT_RESET_DEBUG */
  0xC200u, 0xFFFFFFFFu, 0xE0000000u,   /* GRBM_GFX_INDEX (todos) */
  0xA0D4u, 0xFFFFFFFFu, 0x16000012u,   /* PA_SC_RASTER_CONFIG */
  0xA0D5u, 0xFFFFFFFFu, 0x0000002Au,   /* PA_SC_RASTER_CONFIG_1 */
  0x263Eu, 0xFFFFFFFFu, 0x22011003u,   /* GB_ADDR_CONFIG */
  0x31DCu, 0xFFFFFFFFu, 0x00000800u,   /* SPI_RESOURCE_RESERVE_CU_0 */
  0x31DDu, 0xFFFFFFFFu, 0x00000800u,   /* SPI_RESOURCE_RESERVE_CU_1 */
  0x31E6u, 0xFFFFFFFFu, 0x00FF7FBFu,   /* SPI_RESOURCE_RESERVE_EN_CU_0 */
  0x31E7u, 0xFFFFFFFFu, 0x00FF7FAFu,   /* SPI_RESOURCE_RESERVE_EN_CU_1 */
};

static void gx_golden_aplica(void) {
  uint32_t i, v;
  for (i = 0; i + 2 < sizeof(gx_golden) / sizeof(gx_golden[0]); i += 3) {
    v = gx_golden[i + 1] == 0xFFFFFFFFu ? gx_golden[i + 2]
                                        : (pl_r(gx_golden[i]) & ~gx_golden[i + 1]) | gx_golden[i + 2];
    pl_w(gx_golden[i], v);
  }
  /* constants_init: tempo limite de leitura do GRBM no maximo */
  pl_w(GX_GRBM_CNTL, (pl_r(GX_GRBM_CNTL) & ~0xFFu) | 0xFFu);
  /* power gating do GFX desligado (o Linux so o liga depois, no late_init) */
  pl_w(GX_RLC_PG_CNTL, pl_r(GX_RLC_PG_CNTL) & ~GX_PG_EN);
}

/* Le \SODOS\FW\<nome> (gfx_firmware_header_v1_0 ou rlc v2) e poe o ucode na
 * VRAM em dest. Preenche a entrada da TOC. 0 = ok. */
/* ---------------------------------------------------------------------------
 * G2c: o que o gfx_v8_0_constants_init do Linux 6.12 programa na Polaris 10 e
 * o Mesa le de volta (amdgpu_query_gpu_info_init): GB_ADDR_CONFIG com a
 * linha da memoria, tabela de tiling (GB_TILE_MODE / GB_MACROTILE_MODE, que o
 * CB, o DB e o TA usam), RBs e raster config, CUs ativos, SH_MEM_* de cada
 * VMID, GDS fechado para os VMIDs 1..15, PA_SC_FIFO_SIZE e SPI_ARB_PRIORITY.
 * Os numeros sairam do proprio gfx_v8_0.c compilado com os cabecalhos
 * gfx_8_0_enum.h / gfx_8_0_sh_mask.h / vid.h (docs/GPU.md, "Etapa G2c").
 * Roda no passo 2, com o CP parado, como no Linux (antes do RLC e do CP).
 * ------------------------------------------------------------------------- */
#define GC_GB_ADDR_CONFIG 0x263Eu
#define GC_HDP_ADDR_CONFIG 0x0BD2u
#define GC_DMIF_ADDR_CALC 0x0303u
#define GC_SRBM_GFX_CNTL 0x0391u
#define GC_SH_MEM_BASES 0x230Au
#define GC_SH_MEM_APE1_BASE 0x230Bu
#define GC_SH_MEM_APE1_LIMIT 0x230Cu
#define GC_SH_MEM_CONFIG 0x230Du
#define GC_SH_STATIC_MEM_CONFIG 0x2581u
#define GC_PA_SC_FIFO_SIZE 0x22F3u
#define GC_SPI_ARB_PRIORITY 0x31C0u
#define GC_CC_RB_BACKEND_DISABLE 0x263Du
#define GC_USER_RB_BACKEND_DISABLE 0x26DFu
#define GC_PA_SC_RASTER_CONFIG 0xA0D4u
#define GC_PA_SC_RASTER_CONFIG_1 0xA0D5u
#define GC_CC_SHADER_ARRAY_CONFIG 0x226Fu
#define GC_USER_SHADER_ARRAY_CONFIG 0x2270u
#define GC_GDS_VMID0_BASE 0x3300u          /* BASE/SIZE em pares; GWS e OA em 0x3320/0x3330 */
#define GC_GB_TILE_MODE0 0x2644u
#define GC_GB_MACROTILE_MODE0 0x2664u
#define GC_MC_ARB_RAMCFG 0x09D8u
#define GC_PCIE_EFUSE4 0x0FC3u
/* Polaris 10 (amdgpu_atombios_get_gfx_info na RX 570; Tonga golden) */
#define GC_SE 4u
#define GC_SH_POR_SE 1u
#define GC_CU_POR_SH 9u
#define GC_RB_POR_SE 2u
#define GC_TILE_PIPES 8u
#define GC_GB_GOLDEN 0x22011003u           /* TONGA_GB_ADDR_CONFIG_GOLDEN */
#define GC_RASTER 0x16000012u              /* gfx_v8_0_raster_config, POLARIS10 */
#define GC_RASTER_1 0x0000002Au
#define GC_SH_STATIC 0x0000001Bu           /* SWIZZLE_ENABLE, ELEMENT_SIZE 1, INDEX_STRIDE 3 */
#define GC_SH_MEM_VMID0 0x00000378u        /* MTYPE_UC, APE1 UC, sem alinhamento */
#define GC_SH_MEM_OUTROS 0x00000338u       /* MTYPE_NC, APE1 UC, sem alinhamento */
#define GC_SH_MEM_BASES_OUTROS 0x00002000u /* shared_aperture_start >> 48 */
#define GC_FIFO 0x98184020u                /* frontend 0x20, backend 0x100, hiz 0x30, earlyz 0x130 */
#define GC_SPI_MASK 0x00000FFFu
#define GC_SPI_VAL 0x00000492u             /* PIPE_ORDER_TS0..3 = 2 */

static const uint32_t gc_tile[32] = {
  0x00800310u, 0x00800B10u, 0x00801310u, 0x00801B10u, 0x00802B10u, 0x00802B08u, 0x00802B14u, 0x00802954u,
  0x00000304u, 0x02000308u, 0x02000310u, 0x06000314u, 0x06000154u, 0x02400308u, 0x02400310u, 0x02400330u,
  0x06400314u, 0x06400154u, 0x0040030Cu, 0x0100030Cu, 0x0100031Cu, 0x01000334u, 0x01000324u, 0x01000164u,
  0x0040031Cu, 0x01000320u, 0x01000338u, 0x02C00308u, 0x02C00310u, 0x06C00314u, 0x06C00154u, 0x00000000u,
};
static const uint32_t gc_macro[16] = {
  0x000000E8u, 0x000000E8u, 0x000000E8u, 0x000000E8u, 0x000000D4u, 0x000000C0u, 0x000000C0u, 0x00000000u,
  0x000000ECu, 0x000000E8u, 0x000000D4u, 0x000000D0u, 0x00000080u, 0x00000040u, 0x00000040u, 0x00000000u,
};

static int gc_feito;                       /* 1 = constantes gravadas */
static uint32_t gc_gb_addr, gc_rev, gc_rb_mask, gc_n_rb, gc_cu_ativos, gc_cu_ao, gc_cu_bitmap[GC_SE];
/* versao e "feature" de cada microcodigo (gfx_firmware_header_v1_0): RLC, CE, PFP, ME */
static uint32_t gx_fw_ver[4], gx_fw_feat[4];

static void gc_se_sh(uint32_t se, uint32_t sh) {
  uint32_t v = 0x40000000u;                /* INSTANCE_BROADCAST_WRITES */
  v |= se == 0xFFFFFFFFu ? 0x80000000u : se << 16;
  v |= sh == 0xFFFFFFFFu ? 0x20000000u : sh << 8;
  pl_w(GX_GRBM_GFX_INDEX, v);
}

static uint32_t gc_bits(uint32_t v) {
  uint32_t n = 0;
  for (; v; v &= v - 1u) n++;
  return n;
}

static void gx_constantes(void) {
  uint32_t ram = pl_r(GC_MC_ARB_RAMCFG), cols = (ram & 0xC0u) >> 6, row_kb, rs, i, bm;
  uint32_t gb_antes = pl_r(GC_GB_ADDR_CONFIG), tile0_antes = pl_r(GC_GB_TILE_MODE0);
  row_kb = (4u * (1u << (8u + cols))) / 1024u;
  if (row_kb > 4u) row_kb = 4u;
  rs = row_kb == 4u ? 2u : row_kb == 2u ? 1u : 0u;
  gc_gb_addr = (GC_GB_GOLDEN & ~0x30000000u) | rs << 28;
  pl_w(GX_GRBM_CNTL, (pl_r(GX_GRBM_CNTL) & ~0xFFu) | 0xFFu);
  pl_w(GC_GB_ADDR_CONFIG, gc_gb_addr);
  pl_w(GC_HDP_ADDR_CONFIG, gc_gb_addr);
  pl_w(GC_DMIF_ADDR_CALC, gc_gb_addr);
  for (i = 0; i < 32u; i++) pl_w(GC_GB_TILE_MODE0 + i, gc_tile[i]);
  for (i = 0; i < 16u; i++)
    if (i != 7u) pl_w(GC_GB_MACROTILE_MODE0 + i, gc_macro[i]);
  /* RBs ativos (gfx_v8_0_setup_rb) */
  gc_rb_mask = 0;
  for (i = 0; i < GC_SE; i++) {
    gc_se_sh(i, 0);
    bm = ~((pl_r(GC_CC_RB_BACKEND_DISABLE) | pl_r(GC_USER_RB_BACKEND_DISABLE)) >> 16) & 3u;
    gc_rb_mask |= bm << (i * GC_RB_POR_SE);
  }
  gc_se_sh(0xFFFFFFFFu, 0xFFFFFFFFu);
  gc_n_rb = gc_bits(gc_rb_mask);
  if (gc_n_rb >= GC_SE * GC_RB_POR_SE) {
    pl_w(GC_PA_SC_RASTER_CONFIG, GC_RASTER);
    pl_w(GC_PA_SC_RASTER_CONFIG_1, GC_RASTER_1);
  } else {
    k->log("[amdg2c] placa com RBs desligados: raster config por SE (placa colhida) ainda nao feito\n");
  }
  /* CUs ativos (gfx_v8_0_get_cu_info; placa dedicada: "always on" = todos) */
  gc_cu_ativos = 0;
  gc_cu_ao = 0;
  for (i = 0; i < GC_SE; i++) {
    gc_se_sh(i, 0);
    pl_w(GC_USER_SHADER_ARRAY_CONFIG, 0);   /* nenhum CU desligado pelo usuario */
    bm = ~((pl_r(GC_CC_SHADER_ARRAY_CONFIG) | pl_r(GC_USER_SHADER_ARRAY_CONFIG)) >> 16) & 0x1FFu;
    gc_cu_bitmap[i] = bm;
    gc_cu_ativos += gc_bits(bm);
    if (i < 2u) gc_cu_ao |= bm << (i * 16u);
  }
  gc_se_sh(0xFFFFFFFFu, 0xFFFFFFFFu);
  /* SH_MEM de cada VMID */
  pl_w(GC_SH_STATIC_MEM_CONFIG, GC_SH_STATIC);
  for (i = 0; i < 16u; i++) {
    pl_w(GC_SRBM_GFX_CNTL, i << 4);         /* VMID i */
    pl_w(GC_SH_MEM_CONFIG, i ? GC_SH_MEM_OUTROS : GC_SH_MEM_VMID0);
    pl_w(GC_SH_MEM_BASES, i ? GC_SH_MEM_BASES_OUTROS : 0u);
    pl_w(GC_SH_MEM_APE1_BASE, 1);
    pl_w(GC_SH_MEM_APE1_LIMIT, 0);
  }
  pl_w(GC_SRBM_GFX_CNTL, 0);
  /* GDS, GWS e OA fechados para os VMIDs 1..15 (gfx_v8_0_init_gds_vmid) */
  for (i = 1; i < 16u; i++) {
    pl_w(GC_GDS_VMID0_BASE + 2u * i, 0);
    pl_w(GC_GDS_VMID0_BASE + 2u * i + 1u, 0);
    pl_w(GC_GDS_VMID0_BASE + 0x20u + i, 0);
    pl_w(GC_GDS_VMID0_BASE + 0x30u + i, 0);
  }
  pl_w(GC_PA_SC_FIFO_SIZE, GC_FIFO);
  pl_w(GC_SPI_ARB_PRIORITY, (pl_r(GC_SPI_ARB_PRIORITY) & ~GC_SPI_MASK) | GC_SPI_VAL);
  gc_rev = (pl_r(GC_PCIE_EFUSE4) & 0xF0000000u) >> 28;
  gc_feito = 1;
  log_kv("[amdg2c] ramcfg ", ram);
  log_kv(" linha KB ", row_kb);
  log_kv(" gb_addr ", gb_antes);
  log_kv(" -> ", pl_r(GC_GB_ADDR_CONFIG));
  log_kv(" tile0 ", tile0_antes);
  log_kv(" -> ", pl_r(GC_GB_TILE_MODE0));
  log_kv("\n[amdg2c] RBs ", gc_rb_mask);
  log_kv(" (", gc_n_rb);
  log_kv(") CUs ", gc_cu_ativos);
  log_kv(" por SE ", gc_cu_bitmap[0]);
  log_kv(" ", gc_cu_bitmap[1]);
  log_kv(" ", gc_cu_bitmap[2]);
  log_kv(" ", gc_cu_bitmap[3]);
  log_kv(" rev ", gc_rev);
  log_kv(" raster ", pl_r(GC_PA_SC_RASTER_CONFIG));
  k->log("\n");
}

static int gx_ucode(const char* nome, uint32_t id, uint32_t dest, volatile uint32_t* e) {
  uint8_t* fw;
  int tam, n;
  uint32_t hsize, vmaj, versao, ucode, off, i;
  uint64_t a = sd_mc + dest;
  tam = k->fw_size(nome);
  if (tam < 0x20 + 4 || tam > 0x40000) {
    k->log("[amdgfx] sem \\SODOS\\FW\\");
    k->log(nome);
    log_kv(" valido, tamanho ", (uint32_t)tam);
    k->log("\n");
    return -1;
  }
  fw = (uint8_t*)k->alloc((uint32_t)tam, 64);
  if (!fw) return -1;
  n = k->fw_read(nome, fw, (uint32_t)tam);
  /* common_firmware_header: size_bytes, header_size_bytes, versao do
   * cabecalho, versao do IP, ucode_version, ucode_size_bytes, ucode_array_offset */
  hsize = le32(fw);
  vmaj = le32(fw + 8) & 0xFFFFu;
  versao = le32(fw + 16);
  ucode = le32(fw + 20);
  off = le32(fw + 24);
  k->log("[amdgfx] ");
  k->log(nome);
  log_kv(" bytes ", (uint32_t)n);
  log_kv(" v", vmaj);
  log_kv(" ucode_versao ", versao);
  log_kv(" ucode ", ucode);
  log_kv(" em ", off);
  k->log("\n");
  if (n != tam || hsize != (uint32_t)tam || (vmaj != 1u && vmaj != 2u) || ucode == 0 ||
      (ucode & 3u) || off < 0x20u || off + ucode > (uint32_t)tam || ucode > GX_UCODE_MAX) {
    k->log("[amdgfx] cabecalho invalido\n");
    k->free(fw);
    return -1;
  }
  for (i = 0; i < ucode; i += 4) *sd_p(dest + i) = le32(fw + off + i);
  i = id == GX_ID_RLC_G ? 0u : id == GX_ID_CP_CE ? 1u : id == GX_ID_CP_PFP ? 2u : 3u;
  gx_fw_ver[i] = versao;
  gx_fw_feat[i] = id != GX_ID_RLC_G && off >= 36u ? le32(fw + 32) : 0u;
  k->free(fw);
  /* SMU_Entry: id, version (16+16), image hi/lo, meta hi/lo, bytes, flags */
  e[0] = id | (versao & 0xFFFFu) << 16;
  e[1] = (uint32_t)(a >> 32);
  e[2] = (uint32_t)a;
  e[3] = 0;
  e[4] = 0;
  e[5] = ucode;
  e[6] = id == GX_ID_RLC_G ? 1u : 0u;   /* smu7_populate_single_firmware_entry */
  return 0;
}

/* 1. RLC, CE, PFP e ME pelo SMU */
static int gx_carrega_ucode(void) {
  static const char* const nomes[4] = { "P10RLC.BIN", "P10CE.BIN", "P10PFP.BIN", "P10ME.BIN" };
  static const uint32_t ids[4] = { GX_ID_RLC_G, GX_ID_CP_CE, GX_ID_CP_PFP, GX_ID_CP_ME };
  volatile uint32_t* toc = sd_p(GX_TOC);
  uint32_t soft, st, idx, t0, voltas = 0, i;
  if (k->ext != GPU_KAPI_EXT || !k->fw_size || !k->fw_read) return -1;
  idx = pl_r(PL_SMC_IND_INDEX_11);
  soft = pl_smc_r(SD_SOFTREGS_PTR);
  pl_w(PL_SMC_IND_INDEX_11, idx);
  if (soft < 0x20000u || soft + 0x80u > 0x40000u || (soft & 3u)) {
    log_kv("[amdgfx] SoftRegisters fora da RAM do SMC: ", soft);
    k->log("\n");
    return -1;
  }
  for (i = 0; i < 1024; i++) toc[i] = 0;
  toc[0] = 1;   /* structure_version */
  toc[1] = 4;   /* num_entries */
  for (i = 0; i < 4; i++)
    if (gx_ucode(nomes[i], ids[i], GX_UCODE + i * GX_UCODE_MAX, toc + 2 + i * 7u)) return -2;
  sd_hdp_flush();
  idx = pl_r(PL_SMC_IND_INDEX_11);
  pl_smc_w(soft + SD_UCODE_LOAD_STATUS, 0);
  pl_w(PL_SMC_IND_INDEX_11, idx);
  (void)sd_msg(SD_MSG_SMU_DRAM_HI, (uint32_t)((sd_mc + SD_SMUBUF) >> 32), "SMU_DRAM_ADDR_HI");
  (void)sd_msg(SD_MSG_SMU_DRAM_LO, (uint32_t)(sd_mc + SD_SMUBUF), "SMU_DRAM_ADDR_LO");
  (void)sd_msg(SD_MSG_DRV_DRAM_HI, (uint32_t)((sd_mc + GX_TOC) >> 32), "DRV_DRAM_ADDR_HI");
  (void)sd_msg(SD_MSG_DRV_DRAM_LO, (uint32_t)(sd_mc + GX_TOC), "DRV_DRAM_ADDR_LO");
  (void)sd_msg(SD_MSG_LOAD_UCODES, GX_MASK_CARGA, "LoadUcodes");
  t0 = k->ms();
  for (;;) {
    idx = pl_r(PL_SMC_IND_INDEX_11);
    st = pl_smc_r(soft + SD_UCODE_LOAD_STATUS);
    pl_w(PL_SMC_IND_INDEX_11, idx);
    if ((st & GX_MASK_CARGA) == GX_MASK_CARGA) break;
    if (k->ms() - t0 > 2000u || ++voltas > 20000000u) {
      log_kv("[amdgfx] SMU nao carregou o GFX: UcodeLoadStatus ", st);
      log_kv(" esperado ", GX_MASK_CARGA);
      k->log("\n");
      return -3;
    }
  }
  log_kv("[amdgfx] RLC, CE, PFP e ME carregados pelo SMU: UcodeLoadStatus ", st);
  k->log("\n");
  return 0;
}

/* 2. RLC (gfx_v8_0_rlc_resume da Polaris 10). O reset so com os serdes
 * livres: na 1a versao o reset com eles ocupados derrubou a placa do
 * barramento (2026-12-07). */
static int gx_rlc_reset(void) {
  if (gx_rlc_para() != 0) {
    k->log("[amdgfx] serdes do RLC ocupados: sem reset (seria derrubar a placa)\n");
    return -1;
  }
  pl_w(GX_GRBM_SOFT_RESET, pl_r(GX_GRBM_SOFT_RESET) | GX_RESET_RLC);
  (void)pl_r(GX_GRBM_SOFT_RESET);
  gx_pausa_ms(1);
  pl_w(GX_GRBM_SOFT_RESET, pl_r(GX_GRBM_SOFT_RESET) & ~GX_RESET_RLC);
  (void)pl_r(GX_GRBM_SOFT_RESET);
  gx_pausa_ms(1);
  return 0;
}

static void gx_rlc_liga(void) {
  pl_w(GX_RLC_CNTL, pl_r(GX_RLC_CNTL) | GX_RLC_F32);
  gx_pausa_ms(1);
}

/* 3. anel GFX 0 (gfx_v8_0_cp_gfx_resume + cp_gfx_start) */
static void gx_anel_liga(void) {
  const struct cs_section_def* s;
  const struct cs_extent_def* x;
  uint64_t ring = sd_mc + GX_RING, wb = sd_mc + GX_WB;
  uint32_t v, i;
  pl_w(GX_GRBM_CNTL, (pl_r(GX_GRBM_CNTL) & ~0xFFu) | 0xFFu);   /* READ_TIMEOUT */
  pl_w(GX_CP_INT_CNTL_RING0, pl_r(GX_CP_INT_CNTL_RING0) & ~GX_INT_IDLE);
  *sd_p(GX_WB) = 0;
  *sd_p(GX_FENCE) = 0;
  sd_hdp_flush();
  pl_w(GX_CP_RB_WPTR_DELAY, 0);
  pl_w(GX_CP_RB_VMID, 0);
  /* RB_BUFSZ, RB_BLKSZ = BUFSZ - 2, MTYPE 3 (UC), MIN_IB_AVAILSZ 1 */
  v = GX_RING_BUFSZ | (GX_RING_BUFSZ - 2u) << 8 | 3u << 15 | 1u << 22;
  pl_w(GX_CP_RB0_CNTL, v);
  pl_w(GX_CP_RB0_CNTL, v | GX_RPTR_WR_ENA);
  gx_wptr = 0;
  pl_w(GX_CP_RB0_WPTR, 0);
  pl_w(GX_CP_RB0_RPTR_ADDR, (uint32_t)wb & 0xFFFFFFFCu);
  pl_w(GX_CP_RB0_RPTR_ADDR_HI, (uint32_t)(wb >> 32) & 0xFFu);
  pl_w(GX_CP_RB_WPTR_POLL_ADDR_LO, (uint32_t)(wb + 0x20u));
  pl_w(GX_CP_RB_WPTR_POLL_ADDR_HI, (uint32_t)((wb + 0x20u) >> 32));
  gx_pausa_ms(1);
  pl_w(GX_CP_RB0_CNTL, v);
  pl_w(GX_CP_RB0_BASE, (uint32_t)(ring >> 8));
  pl_w(GX_CP_RB0_BASE_HI, (uint32_t)(ring >> 40));
  pl_w(GX_CP_RB_DOORBELL_CONTROL, pl_r(GX_CP_RB_DOORBELL_CONTROL) & ~GX_DOORBELL_EN);
  for (i = 0; i < GX_RING_DW; i++) *sd_p(GX_RING + i * 4u) = 0;
  sd_hdp_flush();
  /* cp_gfx_start */
  pl_w(GX_CP_MAX_CONTEXT, GX_MAX_HW_CONTEXTS - 1u);
  pl_w(GX_CP_ENDIAN_SWAP, 0);
  pl_w(GX_CP_DEVICE_ID, 1);
  pl_w(PL_CP_ME_CNTL, pl_r(PL_CP_ME_CNTL) & ~(GX_ME_HALT | GX_PFP_HALT | GX_CE_HALT));
  gx_pausa_ms(1);
  gx_ligado = 1;
  gx_put(GX_PKT3(GX_OP_PREAMBLE_CNTL, 0));
  gx_put(GX_PREAMBLE_BEGIN);
  gx_put(GX_PKT3(GX_OP_CONTEXT_CONTROL, 1));
  gx_put(0x80000000u);
  gx_put(0x80000000u);
  for (s = vi_cs_data; s->section; s++)
    for (x = s->section; x->extent; x++) {
      if (s->id != SECT_CONTEXT) continue;
      gx_put(GX_PKT3(GX_OP_SET_CONTEXT_REG, x->reg_count));
      gx_put(x->reg_index - GX_CONTEXT_REG_START);
      for (i = 0; i < x->reg_count; i++) gx_put(x->extent[i]);
    }
  gx_put(GX_PKT3(GX_OP_SET_CONTEXT_REG, 2));
  gx_put(GX_PA_SC_RASTER_CONFIG - GX_CONTEXT_REG_START);
  gx_put(GX_RASTER_CONFIG);
  gx_put(GX_RASTER_CONFIG_1);
  gx_put(GX_PKT3(GX_OP_PREAMBLE_CNTL, 0));
  gx_put(GX_PREAMBLE_END);
  gx_put(GX_PKT3(GX_OP_CLEAR_STATE, 0));
  gx_put(0);
  gx_put(GX_PKT3(GX_OP_SET_BASE, 2));
  gx_put(GX_CE_PARTITION_BASE);
  gx_put(0x8000u);
  gx_put(0x8000u);
  log_kv("[amdgfx] anel ", (uint32_t)(ring >> 32));
  log_kv(":", (uint32_t)ring);
  log_kv(" rb_cntl ", pl_r(GX_CP_RB0_CNTL));
  log_kv(" clear state em palavras ", gx_wptr);
  k->log("\n");
  gx_commit();
}

/* fence: EVENT_WRITE_EOP duplo, como gfx_v8_0_ring_emit_fence_gfx */
static uint32_t gx_fence(void) {
  uint64_t a = sd_mc + GX_FENCE;
  uint32_t seq = ++gx_seq, j;
  for (j = 0; j < 2; j++) {
    gx_put(GX_PKT3(GX_OP_EVENT_WRITE_EOP, 4));
    gx_put(GX_EOP_FLAGS);
    gx_put((uint32_t)a & 0xFFFFFFFCu);
    gx_put(((uint32_t)(a >> 32) & 0xFFFFu) | GX_DATA_SEL32);
    gx_put(j ? seq : seq - 1u);
    gx_put(0);
  }
  gx_commit();
  return seq;
}

static int gx_espera(uint32_t seq, uint32_t ms, const char* onde) {
  uint32_t t0 = k->ms(), voltas = 0;
  for (;;) {
    if (sd_le(GX_FENCE) == seq) return 0;
    if (k->ms() - t0 > ms || ++voltas > 50000000u) {
      k->log("[amdgfx] sem fence (");
      k->log(onde);
      log_kv("): esperado ", seq);
      log_kv(" fence ", sd_le(GX_FENCE));
      k->log("\n");
      gx_estado("estado");
      return -1;
    }
  }
}

/* 4. testes */
static int gx_testes(void) {
  uint32_t t0, voltas = 0, seq, i;
  uint64_t c0, soma = 0;
  uint64_t ib = sd_mc + GX_IB, dst = sd_mc + GX_TESTE;
  /* ring_test_ring: o ME escreve num registrador */
  pl_w(GX_SCRATCH_REG0, 0xCAFEDEADu);
  gx_put(GX_PKT3(GX_OP_SET_UCONFIG_REG, 1));
  gx_put(GX_SCRATCH_REG0 - GX_UCONFIG_REG_START);
  gx_put(0xDEADBEEFu);
  gx_commit();
  t0 = k->ms();
  while (pl_r(GX_SCRATCH_REG0) != 0xDEADBEEFu)
    if (k->ms() - t0 > 1000u || ++voltas > 20000000u) {
      log_kv("[amdgfx] teste do anel: SCRATCH_REG0 ", pl_r(GX_SCRATCH_REG0));
      k->log(" (o CP nao executou o anel)\n");
      gx_estado("estado");
      return -1;
    }
  log_kv("[amdgfx] teste do anel ok (SCRATCH_REG0 em ms ", k->ms() - t0);
  log_kv(", rptr ", pl_r(GX_CP_RB0_RPTR));
  log_kv(" wptr ", gx_wptr);
  k->log(")\n");
  gx_salva();
  /* fence na VRAM pelo fim do pipeline (EOP, com flush dos caches) */
  seq = gx_fence();
  if (gx_espera(seq, 1000, "primeiro fence")) return -2;
  k->log("[amdgfx] fence EOP ok\n");
  gx_salva();
  /* ring_test_ib: um IB na VRAM com WRITE_DATA para a memoria */
  *sd_p(GX_TESTE) = 0xCAFEDEADu;
  *sd_p(GX_IB + 0) = GX_PKT3(GX_OP_WRITE_DATA, 3);
  *sd_p(GX_IB + 4) = GX_WD_DST_MEM | GX_WR_CONFIRM;
  *sd_p(GX_IB + 8) = (uint32_t)dst;
  *sd_p(GX_IB + 12) = (uint32_t)(dst >> 32);
  *sd_p(GX_IB + 16) = 0xDEADBEEFu;
  gx_put(GX_PKT3(GX_OP_INDIRECT_BUFFER, 2));
  gx_put((uint32_t)ib & 0xFFFFFFFCu);
  gx_put((uint32_t)(ib >> 32) & 0xFFFFu);
  gx_put(5u);   /* tamanho em palavras, VMID 0 */
  seq = gx_fence();
  if (gx_espera(seq, 1000, "IB")) return -3;
  if (sd_le(GX_TESTE) != 0xDEADBEEFu) {
    log_kv("[amdgfx] teste do IB: lido ", sd_le(GX_TESTE));
    k->log("\n");
    return -4;
  }
  k->log("[amdgfx] teste do IB ok (WRITE_DATA pela VRAM)\n");
  gx_salva();
  /* ida e volta de um fence vazio, 16 vezes */
  for (i = 0; i < 16; i++) {
    c0 = tsc();
    seq = gx_fence();
    if (gx_espera(seq, 1000, "medida")) return -5;
    soma += tsc() - c0;
  }
  gx_ciclos_fence = (uint32_t)(soma / 16u);
  log_kv("[amdgfx] fence vazio: ciclos da CPU ", gx_ciclos_fence);
  log_kv(" rptr ", pl_r(GX_CP_RB0_RPTR));
  log_kv(" wptr ", gx_wptr % GX_RING_DW);
  k->log("\n");
  return 0;
}

/* ---------------------------------------------------------------------------
 * Etapa G1, primeira parte: a VM do GMC 8 (gmc_v8_0_gart_enable do Linux 6.12)
 * nos contextos 1..15, para os programas um dia terem enderecos da placa
 * proprios (docs/GPU.md, "Etapa G1").
 *
 * - O VMID 0 continua como esta: contexto 0 desligado e SYSTEM_ACCESS_MODE do
 *   GOP (0, "PA only"). O present pela SDMA e o anel GFX usam enderecos
 *   fisicos da RAM e do MC, e isso nao muda. Por isso o modo de acesso do
 *   sistema NAO vai para 3 como no Linux (la o VMID 0 passa pelo GART).
 * - Contexto 1: tabela plana (PAGE_TABLE_DEPTH 0, como o GART do contexto 0)
 *   de 4 GB, 1M entradas de 8 bytes = 8 MB na VRAM, de 48 a 56 MB. Os
 *   contextos 2..15 apontam para a mesma tabela, desligados (so o CNTL do 1
 *   liga todos, como no Linux).
 * - Falhas de protecao vao para a pagina "dummy" (RAM, cheia de NOP tipo 2).
 *
 * Teste, montado para nao fazer estrago se o VMID 1 NAO traduzir (se a placa
 * tratasse o endereco como fisico): o IB fica numa pagina da RAM mapeada nela
 * mesma (VA = fisico), entao o CP le o mesmo IB com ou sem traducao. O
 * WRITE_DATA do IB escreve no VA da pagina A, mapeado na pagina B:
 * traduziu = B muda; nao traduziu = A muda (A e uma pagina so nossa).
 * ------------------------------------------------------------------------- */
#define VM_TAB 0x03000000u                /* 48 MB da VRAM */
#define VM_TAB_TAM 0x00800000u
#define VM_PAGINAS 0x00100000u            /* 4 GB / 4 KB */
#define VM_MC_VM_MX_L1_TLB_CNTL 0x0819u
#define VM_L2_CNTL 0x0500u
#define VM_L2_CNTL2 0x0501u
#define VM_L2_CNTL3 0x0502u
#define VM_L2_STATUS 0x0503u
#define VM_CONTEXT1_CNTL 0x0505u
#define VM_CONTEXT1_CNTL2 0x050Du
#define VM_CONTEXT8_PT_BASE 0x050Eu      /* VM_CONTEXT8..15_PAGE_TABLE_BASE_ADDR */
#define VM_INVALIDATE_REQUEST 0x051Eu
#define VM_INVALIDATE_RESPONSE 0x051Fu
#define VM_CONTEXT1_FAULT_STATUS 0x0537u
#define VM_CONTEXT1_FAULT_ADDR 0x053Fu
#define VM_CONTEXT1_FAULT_DEFAULT 0x0547u
#define VM_CONTEXT0_PT_BASE 0x054Fu      /* VM_CONTEXT0..7_PAGE_TABLE_BASE_ADDR */
#define VM_CONTEXT1_PT_START 0x0558u
#define VM_CONTEXT1_PT_END 0x0560u
#define VM_L2_CTX1_IDENT_LOW 0x0575u
#define VM_L2_CTX1_IDENT_HIGH 0x0576u
#define VM_L2_IDENT_PHYS_OFFSET 0x0577u
#define VM_L2_CNTL4 0x0578u
/* campos (gmc_8_1_sh_mask.h) */
#define VM_L1_ENABLE 0x1u
#define VM_L1_FRAG 0x2u
#define VM_L1_ACCESS_MODE 0x18u           /* SYSTEM_ACCESS_MODE: fica como o GOP deixou */
#define VM_L1_UNMAPPED 0x20u
#define VM_L1_ADV_DRIVER 0x40u
#define VM_L2_SETA (0x1u | 0x2u | 0x200u | 0x400u | 0x800u | 7u << 15 | 1u << 19)
                                         /* L2 cache, fragmentos, LRU de PTE e PDE0, pagina padrao na RAM,
                                            fila 7, CONTEXT1_IDENTITY_ACCESS_MODE 1 */
#define VM_L2_LIMPA (0x38000u | 0x180000u)
#define VM_L2_INVALIDA 0x3u               /* CNTL2: INVALIDATE_ALL_L1_TLBS | INVALIDATE_L2_CACHE */
#define VM_FRAG 4u
#define VM_L2_CNTL3_MASK (0x3Fu | 0xF8000u | 0x100000u)
#define VM_L2_CNTL3_VAL (VM_FRAG | VM_FRAG << 15 | 1u << 20)
#define VM_L2_CNTL4_MASK 0x0003FFC0u      /* PDE/PTE dos contextos 0 e 1: nada fisico, shared nem snoop */
#define VM_CTX_LIGA 0x1u                  /* ENABLE_CONTEXT, PAGE_TABLE_DEPTH 0, BLOCK_SIZE 0 */
#define VM_CTX_FALHAS 0x00492490u         /* *_PROTECTION_FAULT_ENABLE_DEFAULT: range, dummy, pde0,
                                             valid, read, write, execute */
/* PTE (amdgpu_vm.h) */
#define VM_PTE_VALID 0x01ull
#define VM_PTE_SYSTEM 0x02ull
#define VM_PTE_SNOOPED 0x04ull
#define VM_PTE_EXEC 0x10ull
#define VM_PTE_READ 0x20ull
#define VM_PTE_WRITE 0x40ull
#define VM_PTE_RAM (VM_PTE_VALID | VM_PTE_SYSTEM | VM_PTE_SNOOPED | VM_PTE_EXEC | VM_PTE_READ | VM_PTE_WRITE)

#define VM_PTE_VRAM (VM_PTE_VALID | VM_PTE_EXEC | VM_PTE_READ | VM_PTE_WRITE)

static int vm_ligada;
static int vm_res = 1;                    /* 1 = nao tentou; 0 = traduz; <0 = falhou */
static void g3_zera(void);                /* segunda parte do G1 (abaixo) */
static uint32_t vm_l1, vm_l2, vm_l2c3, vm_l2c4, vm_ctx1, vm_ctx1c2;
static uint32_t* vm_dummy;

static void vm_estado(const char* onde) {
  k->log("[amdvm] ");
  k->log(onde);
  log_kv(": l1 ", pl_r(VM_MC_VM_MX_L1_TLB_CNTL));
  log_kv(" l2 ", pl_r(VM_L2_CNTL));
  log_kv(" l2c3 ", pl_r(VM_L2_CNTL3));
  log_kv(" l2c4 ", pl_r(VM_L2_CNTL4));
  log_kv(" l2st ", pl_r(VM_L2_STATUS));
  log_kv(" ctx1 ", pl_r(VM_CONTEXT1_CNTL));
  log_kv(" ctx1c2 ", pl_r(VM_CONTEXT1_CNTL2));
  log_kv("\n[amdvm]   pt ", pl_r(VM_CONTEXT0_PT_BASE + 1u));
  log_kv(" ini ", pl_r(VM_CONTEXT1_PT_START));
  log_kv(" fim ", pl_r(VM_CONTEXT1_PT_END));
  log_kv(" falha ", pl_r(VM_CONTEXT1_FAULT_STATUS));
  log_kv(" em ", pl_r(VM_CONTEXT1_FAULT_ADDR));
  log_kv(" padrao ", pl_r(VM_CONTEXT1_FAULT_DEFAULT));
  log_kv(" sys_low ", pl_r(PL_MC_VM_SYS_LOW));
  log_kv(" sys_high ", pl_r(PL_MC_VM_SYS_HIGH));
  k->log("\n");
}

/* PTE na tabela plana de 4 GB que comeca no deslocamento tab da VRAM */
static void vm_pte_em(uint64_t tab, uint64_t va, uint64_t fis, uint64_t flags) {
  uint64_t i = va >> 12;
  uint64_t e = (fis & 0x000000FFFFFFF000ull) | flags;
  volatile uint32_t* q;
  if (i >= VM_PAGINAS) return;
  q = (volatile uint32_t*)(sd_cpu + tab + i * 8u);
  q[0] = (uint32_t)e;
  q[1] = (uint32_t)(e >> 32);
}

static void vm_pte(uint64_t va, uint64_t fis, uint64_t flags) { vm_pte_em(VM_TAB, va, fis, flags); }

/* VM_INVALIDATE_REQUEST (gmc_v8_0_flush_gpu_tlb): o Linux so escreve; aqui
 * le a resposta para o log. 0 = respondeu. */
static int vm_invalida(uint32_t mask) {
  uint32_t t0 = k->ms(), voltas = 0;
  sd_hdp_flush();
  pl_w(VM_INVALIDATE_REQUEST, mask);
  while ((pl_r(VM_INVALIDATE_RESPONSE) & mask) != mask)
    if (k->ms() - t0 > 10u || ++voltas > 1000000u) {
      log_kv("[amdvm] invalidacao sem resposta: ", pl_r(VM_INVALIDATE_RESPONSE));
      k->log("\n");
      return -1;
    }
  return 0;
}

static int vm_liga(void) {
  uint64_t tab = sd_mc + VM_TAB;
  uint32_t i;
  if (sd_mc + VM_TAB + VM_TAB_TAM - 1u > fb_hi) {
    k->log("[amdvm] VRAM do MC pequena demais para a tabela\n");
    return -1;
  }
  vm_dummy = (uint32_t*)k->alloc(4096, 4096);
  if (!vm_dummy) return -2;
  /* NOP de tipo 2: se o CP buscar um IB numa pagina que falhou, le a dummy e
   * so pula (zeros seriam pacotes de tipo 0, escrita no registrador 0) */
  for (i = 0; i < 1024; i++) vm_dummy[i] = 0x80000000u;
  vm_estado("antes");
  vm_l1 = pl_r(VM_MC_VM_MX_L1_TLB_CNTL);
  vm_l2 = pl_r(VM_L2_CNTL);
  vm_l2c3 = pl_r(VM_L2_CNTL3);
  vm_l2c4 = pl_r(VM_L2_CNTL4);
  vm_ctx1 = pl_r(VM_CONTEXT1_CNTL);
  vm_ctx1c2 = pl_r(VM_CONTEXT1_CNTL2);
  /* tabela zerada: entrada invalida = falha -> pagina dummy */
  for (i = 0; i < VM_TAB_TAM; i += 4) *sd_p(VM_TAB + i) = 0;
  sd_hdp_flush();
  gx_salva();
  vm_ligada = 1;   /* daqui em diante o fim devolve os registradores */
  pl_w(VM_MC_VM_MX_L1_TLB_CNTL,
       ((vm_l1 & ~VM_L1_UNMAPPED) | VM_L1_ENABLE | VM_L1_FRAG | VM_L1_ADV_DRIVER));
  pl_w(VM_L2_CNTL, (vm_l2 & ~VM_L2_LIMPA) | VM_L2_SETA);
  pl_w(VM_L2_CNTL2, VM_L2_INVALIDA);
  pl_w(VM_L2_CNTL3, (vm_l2c3 & ~VM_L2_CNTL3_MASK) | VM_L2_CNTL3_VAL);
  pl_w(VM_L2_CNTL4, vm_l2c4 & ~VM_L2_CNTL4_MASK);
  pl_w(VM_L2_CTX1_IDENT_LOW, 0);
  pl_w(VM_L2_CTX1_IDENT_HIGH, 0);
  pl_w(VM_L2_IDENT_PHYS_OFFSET, 0);
  if (!gx_vivo("L1/L2 da VM")) return -3;
  pl_w(VM_CONTEXT1_PT_START, 0);
  pl_w(VM_CONTEXT1_PT_END, VM_PAGINAS - 1u);
  for (i = 1; i < 16; i++)
    pl_w(i < 8 ? VM_CONTEXT0_PT_BASE + i : VM_CONTEXT8_PT_BASE + i - 8u, (uint32_t)(tab >> 12));
  pl_w(VM_CONTEXT1_FAULT_DEFAULT, (uint32_t)((uint64_t)(uintptr_t)vm_dummy >> 12));
  pl_w(VM_CONTEXT1_CNTL2, 4);
  pl_w(VM_CONTEXT1_CNTL, (vm_ctx1 & ~0x0FFFFFFFu) | VM_CTX_LIGA | VM_CTX_FALHAS);
  (void)vm_invalida(0xFFFEu);
  vm_estado("ligada");
  if (!gx_vivo("contexto 1 ligado")) return -4;
  return 0;
}

static void vm_desliga(void) {
  if (!vm_ligada) return;
  vm_ligada = 0;
  g3_zera();
  if (gx_morta) return;
  pl_w(VM_CONTEXT1_CNTL, vm_ctx1);
  pl_w(VM_CONTEXT1_CNTL2, vm_ctx1c2);
  pl_w(VM_L2_CNTL4, vm_l2c4);
  pl_w(VM_L2_CNTL3, vm_l2c3);
  pl_w(VM_L2_CNTL, vm_l2);
  pl_w(VM_L2_CNTL2, VM_L2_INVALIDA);
  pl_w(VM_MC_VM_MX_L1_TLB_CNTL, vm_l1);
  k->log("[amdvm] VM devolvida como estava\n");
}

/* A placa escreveu na RAM: tira a linha da cache da CPU antes de ler (se a
 * escrita nao foi "snooped", a CPU leria o valor velho da cache). */
static uint32_t vm_le_ram(volatile uint32_t* p) {
  __asm__ volatile ("clflush (%0)\n\tmfence" : : "r"(p) : "memory");
  return *p;
}

/* WRITE_DATA de v para o endereco a, no anel (VMID 0) ou num IB */
static void vm_wd(volatile uint32_t* p, uint64_t a, uint32_t v) {
  p[0] = GX_PKT3(GX_OP_WRITE_DATA, 3);
  p[1] = GX_WD_DST_MEM | GX_WR_CONFIRM;
  p[2] = (uint32_t)a & 0xFFFFFFFCu;
  p[3] = (uint32_t)(a >> 32);
  p[4] = v;
}

static int vm_testes(void) {
  uint32_t* ib = (uint32_t*)k->alloc(4096, 4096);
  uint32_t* a = (uint32_t*)k->alloc(4096, 4096);
  uint32_t* b = (uint32_t*)k->alloc(4096, 4096);
  uint64_t ib_f, a_f, b_f;
  uint32_t seq, anel[5], i, va, vb, vd;
  int r = 0;
  if (!ib || !a || !b) return -1;
  ib_f = (uint64_t)(uintptr_t)ib;
  a_f = (uint64_t)(uintptr_t)a;
  b_f = (uint64_t)(uintptr_t)b;
  if (ib_f >= 0x100000000ull || a_f >= 0x100000000ull || b_f >= 0x100000000ull) {
    k->log("[amdvm] paginas de teste acima de 4 GB: sem teste\n");
    return -2;
  }
  for (i = 0; i < 1024; i++) {
    ib[i] = 0;   /* o CP so le as 5 palavras do tamanho do IB */
    a[i] = 0x11111111u;
    b[i] = 0x22222222u;
  }
  /* 1. o VMID 0 ainda acessa a RAM pelo endereco fisico (o present depende disso) */
  vm_wd((volatile uint32_t*)anel, b_f + 64u, 0x0B0B0B0Bu);
  for (i = 0; i < 5; i++) gx_put(anel[i]);
  seq = gx_fence();
  if (gx_espera(seq, 1000, "VMID 0 na RAM")) return -3;
  if (vm_le_ram(b + 16) != 0x0B0B0B0Bu) {
    log_kv("[amdvm] VMID 0 nao escreveu na RAM: lido ", b[16]);
    k->log("\n");
    return -4;
  }
  k->log("[amdvm] VMID 0 continua escrevendo na RAM pelo fisico\n");
  gx_salva();
  /* 2. IB no VMID 1 */
  vm_pte(ib_f, ib_f, VM_PTE_RAM);
  vm_pte(a_f, b_f, VM_PTE_RAM);
  if (vm_invalida(1u << 1)) r = -5;
  vm_wd(ib, a_f, 0x51515151u);
  __asm__ volatile ("mfence" ::: "memory");
  gx_put(GX_PKT3(GX_OP_INDIRECT_BUFFER, 2));
  gx_put((uint32_t)ib_f & 0xFFFFFFFCu);
  gx_put((uint32_t)(ib_f >> 32) & 0xFFFFu);
  gx_put(5u | 1u << 24);   /* 5 palavras, VMID 1 */
  seq = gx_fence();
  if (gx_espera(seq, 1000, "IB no VMID 1")) {
    vm_estado("sem fence");
    return -6;
  }
  va = vm_le_ram(a);
  vb = vm_le_ram(b);
  vd = vm_le_ram(vm_dummy);
  log_kv("[amdvm] depois do IB no VMID 1: pagina A ", va);
  log_kv(" pagina B ", vb);
  log_kv(" dummy ", vd);
  log_kv(" falha ", pl_r(VM_CONTEXT1_FAULT_STATUS));
  log_kv(" em ", pl_r(VM_CONTEXT1_FAULT_ADDR));
  k->log("\n");
  if (vb == 0x51515151u && va == 0x11111111u) {
    k->log("[amdvm] VMID 1 TRADUZ: o VA da pagina A foi para a pagina B\n");
  } else if (va == 0x51515151u) {
    k->log("[amdvm] VMID 1 NAO traduz: escreveu no fisico do VA (pagina A)\n");
    r = -7;
  } else {
    k->log("[amdvm] o WRITE_DATA do VMID 1 nao apareceu em A nem em B\n");
    r = -8;
  }
  /* as paginas ficam (o driver nao devolve memoria no meio); so desmapeia */
  vm_pte(ib_f, 0, 0);
  vm_pte(a_f, 0, 0);
  (void)vm_invalida(1u << 1);
  return r;
}

/* ---------------------------------------------------------------------------
 * Etapa G1, segunda parte: BOs e IBs dos programas (k_gpu; GPU3D_* no gpu.h).
 *
 * - Uma tabela so (a do contexto 1) para todos os programas, com os VAs
 *   distribuidos sem sobrepor. No SODOS os programas ja dividem a memoria da
 *   CPU (endereco = fisico); uma tabela por processo so serviria para VAs
 *   iguais em programas diferentes. Todo IB vai no VMID 1.
 * - BO na VRAM: so a placa enxerga (de 64 MB ao fim da VRAM) ou, com
 *   GPU3D_CPU, nos 8 MB de 56 a 64 MB, que a CPU ve pelo BAR0 (o kernel mapeia
 *   64 MB). PTE da VRAM = deslocamento na VRAM, sem SYSTEM (vram_base_offset
 *   e 0 numa placa dedicada, gmc_v8_0_sw_init).
 * - BO na RAM: paginas do proprio programa (endereco da CPU = fisico), como o
 *   userptr do Linux. A memoria continua do programa; no fim dele o kernel
 *   chama GPU3D_FIM_PID antes do ufree_owner: espera a placa e desmapeia.
 * - Envio: INDIRECT_BUFFER com VMID 1 no anel GFX 0 e fence EOP; o programa
 *   consulta o fence (GPU3D_FEITO) em vez de o kernel ficar esperando.
 * ------------------------------------------------------------------------- */
#define G3_VA_INI 0x00100000ull
#define G3_VA_FIM 0x100000000ull           /* a tabela plana cobre 4 GB */
#define G3_VIS_INI 0x03800000ull
#define G3_VIS_FIM 0x04000000ull
#define G3_VRAM_INI 0x04000000ull
#define G3_MAX 512
#define G3_RAM 1u
#define G3_VIS 2u
#define G3_VRAM 3u
#define G3_TAB 4u                          /* tabela de um contexto (G2b), na VRAM */
#define G3_IB_MAX 0xFFFFFu                 /* palavras: campo de 20 bits */
#define G3_RAM_MIN 0x01000000ull           /* abaixo: kernel e a janela das bases fixas */
#define G3_RAM_MAX 0x10000000000ull        /* PTE: endereco de 40 bits */
#define G3_OP_COPY_DATA 0x40u
#define G3_CD_SRC_MEM 1u                   /* COPY_DATA: SRC_SEL memoria, DST_SEL 5 memoria */

struct g3_bo {
  uint32_t pid, tipo;                      /* tipo 0 = entrada livre */
  uint64_t va, tam;
  uint64_t fis;                            /* RAM: endereco fisico; VRAM: deslocamento */
};
static struct g3_bo g3_bo[G3_MAX];
static int g3_ok;                          /* 1 = k_gpu atende */
static uint64_t g3_vram_fim;
/* VRAM com ponteiro da CPU, do deslocamento 0 ate aqui: 64 MB (o que o boot
 * mapeia) ou o BAR0 inteiro depois do map_bar (G2a; RX 570 com Resizable BAR) */
static uint64_t g3_cpu_fim = G3_VIS_FIM;
static int g3_ctx_ok;                      /* 1 = o teste dos contextos (G2b) passou */
static uint32_t g3_envios;
static uint32_t g3_ultimo_vmid;            /* VMID do ultimo envio (G2d: troca de contexto) */

static void g3_ctx_zera(void);

static void g3_zera(void) {
  int i;
  g3_ok = 0;
  g3_ctx_zera();
  for (i = 0; i < G3_MAX; i++) g3_bo[i].tipo = 0;
}

static void g3_mapeia(const struct g3_bo* b, int liga) {
  uint64_t i;
  if (!b->va) return;   /* GPU3D_SEM_VA e tabelas: nada no VMID 1 */
  for (i = 0; i < b->tam; i += 4096u)
    if (liga) vm_pte(b->va + i, b->fis + i, b->tipo == G3_RAM ? VM_PTE_RAM : VM_PTE_VRAM);
    else vm_pte(b->va + i, 0, 0);
}

/* Primeiro lugar livre de tam bytes em [ini, fim), alinhado em al. va = 1:
 * no espaco de VA (todos os BOs); 0: na faixa da VRAM do tipo. 0 = nao ha. */
static uint64_t g3_faixa(int va, uint32_t tipo, uint64_t ini, uint64_t fim, uint64_t tam, uint64_t al) {
  uint64_t c = (ini + al - 1u) & ~(al - 1u), bi, bf;
  int i, mexeu;
  do {
    mexeu = 0;
    for (i = 0; i < G3_MAX; i++) {
      const struct g3_bo* b = &g3_bo[i];
      if (!b->tipo || (va && !b->va) || (!va && (b->tipo == G3_RAM) != (tipo == G3_RAM))) continue;
      bi = va ? b->va : b->fis;
      bf = bi + b->tam;
      if (c < bf && bi < c + tam) {
        c = (bf + al - 1u) & ~(al - 1u);
        mexeu = 1;
      }
    }
    if (c + tam > fim || c + tam < c) return 0;
  } while (mexeu);
  return c;
}

static uint64_t g3_usado(uint32_t tipo) {
  uint64_t s = 0;
  int i;
  for (i = 0; i < G3_MAX; i++)
    if (g3_bo[i].tipo == tipo) s += g3_bo[i].tam;
  return s;
}

/* tam ja em paginas inteiras; fis so para G3_RAM. quer_cpu (G3_VRAM): so na
 * parte da VRAM que a CPU enxerga. */
static int g3_novo(uint32_t pid, uint32_t tipo, uint64_t fis, uint64_t tam, int quer_cpu, int sem_va,
                   struct gpu3d* p) {
  uint64_t al = tam >= 0x10000u ? 0x10000u : 0x1000u, va, i;
  uint64_t fim = quer_cpu && g3_cpu_fim < g3_vram_fim ? g3_cpu_fim : g3_vram_fim;
  int n;
  for (n = 0; n < G3_MAX && g3_bo[n].tipo; n++) {}
  if (n == G3_MAX) return -3;
  if (tipo == G3_VIS) fis = g3_faixa(0, tipo, G3_VIS_INI, G3_VIS_FIM, tam, 0x1000u);
  else if (tipo == G3_VRAM || tipo == G3_TAB) fis = g3_faixa(0, tipo, G3_VRAM_INI, fim, tam, al);
  if (!fis) return -3;
  va = sem_va ? 0 : g3_faixa(1, 0, G3_VA_INI, G3_VA_FIM, tam, al);
  if (!va && !sem_va) return -3;
  if (tipo == G3_VIS)
    for (i = 0; i < tam; i += 4) *sd_p((uint32_t)(fis + i)) = 0;
  g3_bo[n].pid = pid;
  g3_bo[n].va = va;
  g3_bo[n].tam = tam;
  g3_bo[n].fis = fis;
  g3_bo[n].tipo = tipo;
  g3_mapeia(&g3_bo[n], 1);
  if (va && vm_invalida(1u << 1)) {
    g3_mapeia(&g3_bo[n], 0);
    g3_bo[n].tipo = 0;
    return -4;
  }
  p->va = va;
  if (tipo == G3_RAM) p->cpu = fis;
  else if (fis + tam <= g3_cpu_fim) p->cpu = (uint64_t)(uintptr_t)sd_cpu + fis;
  else p->cpu = 0;
  p->tam = tam;
  p->id = n + 1;
  return 0;
}

/* ---------------------------------------------------------------------------
 * G2b: contextos. Cada um e um VMID (2..15) com tabela plana propria de 4 GB
 * (8 MB, um BO G3_TAB na VRAM, que a CPU enxerga depois da G2a), e o
 * programa escolhe o VA (GPU3D_MAPEIA), como o amdgpu_bo_va_op do Linux.
 * O VMID 1 continua sendo a tabela compartilhada da G1 (VA escolhido pelo
 * driver). Os registradores VM_CONTEXT1_* (fim da tabela, falhas, nivel)
 * valem para os contextos 1..15: todos tem 4 GB.
 * ------------------------------------------------------------------------- */
#define G3_CTX_MIN 2u
#define G3_CTX_N 16u
#define G3_MAPS 2048

struct g3_ctx {
  uint32_t pid, vivo;
  int32_t bo;                              /* id do BO da tabela */
  uint64_t tab;                            /* deslocamento da tabela na VRAM */
};
static struct g3_ctx g3_ctx[G3_CTX_N];

struct g3_map {
  uint32_t ctx;                            /* 0 = livre */
  int32_t bo;
  uint64_t va, tam;
};
static struct g3_map g3_map[G3_MAPS];

static void g3_ctx_base(uint32_t vmid, uint64_t tab) {
  uint64_t a = sd_mc + tab;
  pl_w(vmid < 8 ? VM_CONTEXT0_PT_BASE + vmid : VM_CONTEXT8_PT_BASE + vmid - 8u, (uint32_t)(a >> 12));
}

static uint32_t g3_ctx_livres(void) {
  uint32_t v, n = 0;
  if (g3_cpu_fim <= G3_VRAM_INI) return 0;
  for (v = G3_CTX_MIN; v < G3_CTX_N; v++)
    if (!g3_ctx[v].vivo) n++;
  return n;
}

/* contexto do pid ou 0 */
static struct g3_ctx* g3_ctx_de(uint32_t pid, uint32_t vmid) {
  if (vmid < G3_CTX_MIN || vmid >= G3_CTX_N || !g3_ctx[vmid].vivo || g3_ctx[vmid].pid != pid) return 0;
  return &g3_ctx[vmid];
}

/* apaga as PTEs de um mapeamento e libera a entrada */
static void g3_map_tira(struct g3_map* mp) {
  uint64_t i;
  if (!gx_morta && g3_ctx[mp->ctx].vivo)
    for (i = 0; i < mp->tam; i += 4096u) vm_pte_em(g3_ctx[mp->ctx].tab, mp->va + i, 0, 0);
  mp->ctx = 0;
}

static int g3_ctx_novo(uint32_t pid, struct gpu3d* p) {
  struct gpu3d t;
  struct g3_bo* b;
  uint32_t v;
  uint64_t i;
  volatile uint64_t* q;
  if (g3_cpu_fim <= G3_VRAM_INI) return -1;   /* tabela pela CPU: precisa do BAR inteiro */
  for (v = G3_CTX_MIN; v < G3_CTX_N && g3_ctx[v].vivo; v++) {}
  if (v == G3_CTX_N) return -3;
  if (g3_novo(pid, G3_TAB, 0, VM_TAB_TAM, 1, 1, &t)) return -3;
  b = &g3_bo[t.id - 1];
  q = (volatile uint64_t*)(sd_cpu + b->fis);
  for (i = 0; i < VM_TAB_TAM / 8u; i++) q[i] = 0;   /* tudo invalido: falha -> pagina dummy */
  sd_hdp_flush();
  g3_ctx[v].pid = pid;
  g3_ctx[v].bo = t.id;
  g3_ctx[v].tab = b->fis;
  g3_ctx[v].vivo = 1;
  g3_ctx_base(v, b->fis);
  if (vm_invalida(1u << v)) {
    g3_ctx[v].vivo = 0;
    g3_ctx_base(v, VM_TAB);
    b->tipo = 0;
    return -4;
  }
  p->id = (int32_t)v;
  return 0;
}

static int g3_ctx_solta(uint32_t pid, uint32_t vmid) {
  struct g3_ctx* c = g3_ctx_de(pid, vmid);
  int i;
  if (!c) return -2;
  for (i = 0; i < G3_MAPS; i++)
    if (g3_map[i].ctx == vmid) g3_map[i].ctx = 0;   /* a tabela some inteira */
  g3_ctx_base(vmid, VM_TAB);                        /* VMID sem dono: a tabela da G1 */
  c->vivo = 0;
  (void)vm_invalida(1u << vmid);
  g3_bo[c->bo - 1].tipo = 0;
  return 0;
}

static int g3_mapeia_ctx(uint32_t pid, struct gpu3d* p) {
  struct g3_ctx* c = g3_ctx_de(pid, p->ctx);
  struct g3_bo* b;
  uint64_t tam = (p->tam + 4095u) & ~4095ull, i, fl;
  uint32_t f = p->flags & (GPU3D_LE | GPU3D_ESCREVE | GPU3D_EXEC);
  int n;
  if (!c || p->id < 1 || p->id > G3_MAX) return -2;
  b = &g3_bo[p->id - 1];
  if (!b->tipo || b->tipo == G3_TAB || b->pid != pid) return -2;
  if (!tam || (p->va & 4095u) || (p->desloc & 4095u) || p->va < G3_VA_INI || p->va + tam > G3_VA_FIM ||
      p->desloc + tam > b->tam || p->desloc + tam < p->desloc)
    return -2;
  for (n = 0; n < G3_MAPS && g3_map[n].ctx; n++) {}
  if (n == G3_MAPS) return -3;
  if (!f) f = GPU3D_LE | GPU3D_ESCREVE | GPU3D_EXEC;
  fl = VM_PTE_VALID | (b->tipo == G3_RAM ? VM_PTE_SYSTEM | VM_PTE_SNOOPED : 0) |
       (f & GPU3D_LE ? VM_PTE_READ : 0) | (f & GPU3D_ESCREVE ? VM_PTE_WRITE : 0) |
       (f & GPU3D_EXEC ? VM_PTE_EXEC : 0);
  for (i = 0; i < tam; i += 4096u) vm_pte_em(c->tab, p->va + i, b->fis + p->desloc + i, fl);
  g3_map[n].ctx = p->ctx;
  g3_map[n].bo = p->id;
  g3_map[n].va = p->va;
  g3_map[n].tam = tam;
  return vm_invalida(1u << p->ctx) ? -4 : 0;
}

static int g3_desmapeia_ctx(uint32_t pid, struct gpu3d* p) {
  struct g3_ctx* c = g3_ctx_de(pid, p->ctx);
  int i, n = 0;
  if (!c || !p->tam) return -2;
  for (i = 0; i < G3_MAPS; i++)
    if (g3_map[i].ctx == p->ctx && g3_map[i].va < p->va + p->tam && p->va < g3_map[i].va + g3_map[i].tam) {
      g3_map_tira(&g3_map[i]);
      n++;
    }
  if (n && vm_invalida(1u << p->ctx)) return -4;
  return n;
}

/* BO saindo: tira os mapeamentos dele de todos os contextos */
static void g3_bo_desmapeia(int32_t id) {
  uint32_t mask = 0;
  int i;
  for (i = 0; i < G3_MAPS; i++)
    if (g3_map[i].ctx && g3_map[i].bo == id) {
      mask |= 1u << g3_map[i].ctx;
      g3_map_tira(&g3_map[i]);
    }
  if (mask && !gx_morta) (void)vm_invalida(mask);
}

static int g3_solta(uint32_t pid, int32_t id) {
  struct g3_bo* b;
  if (id < 1 || id > G3_MAX) return -2;
  b = &g3_bo[id - 1];
  if (!b->tipo || b->tipo == G3_TAB || b->pid != pid) return -2;
  g3_bo_desmapeia(id);
  g3_mapeia(b, 0);
  b->tipo = 0;
  return b->va && vm_invalida(1u << 1) ? -4 : 0;
}

static void g3_ctx_zera(void) {
  int i;
  for (i = 0; i < (int)G3_CTX_N; i++) g3_ctx[i].vivo = 0;
  for (i = 0; i < G3_MAPS; i++) g3_map[i].ctx = 0;
}

/* lugar para n palavras no anel (o CP escreve o rptr, em palavras, em GX_WB) */
static int g3_espaco(uint32_t n) {
  uint32_t t0 = k->ms(), voltas = 0, rptr, usado;
  for (;;) {
    rptr = sd_le(GX_WB) % GX_RING_DW;
    usado = (gx_wptr % GX_RING_DW + GX_RING_DW - rptr) % GX_RING_DW;
    if (GX_RING_DW - 1u - usado >= n) return 0;
    if (k->ms() - t0 > 200u || ++voltas > 5000000u) return -4;
  }
}

static int g3_envia(uint32_t pid, struct gpu3d* p) {
  uint32_t vmid = 1;
  if (p->ctx) {
    if (!g3_ctx_de(pid, p->ctx)) return -2;
    vmid = p->ctx;
  }
  if (!p->tam || p->tam > G3_IB_MAX || (p->va & 3u) || p->va < G3_VA_INI ||
      p->va + p->tam * 4u > G3_VA_FIM)
    return -2;
  if (g3_espaco(4u + 12u)) return -4;
  __asm__ volatile ("mfence" ::: "memory");   /* o IB que a CPU escreveu, antes do wptr */
  gx_put(GX_PKT3(GX_OP_INDIRECT_BUFFER, 2));
  gx_put((uint32_t)p->va & 0xFFFFFFFCu);
  gx_put((uint32_t)(p->va >> 32) & 0xFFFFu);
  gx_put((uint32_t)p->tam | vmid << 24);
  g3_ultimo_vmid = 0;   /* o proximo KG_ENVIA_CS refaz o CONTEXT_CONTROL completo */
  p->seq = gx_fence();
  g3_envios++;
  return 0;
}

/* G2d: envio no formato do amdgpu_cs (o amdgpu_ib_schedule do Linux no gfx8):
 * CONTEXT_CONTROL (com VGT flush e os bits de troca de contexto quando o
 * contexto muda), os IBs no VMID do contexto, o "user fence" (EOP de 64 bits
 * com o seq no BO do programa, que o Mesa le sem chamar o kernel) e o fence
 * do anel. O CE nao e usado (o radeonsi atual nao manda IB de CE). */
#define G3_OP_EVENT_WRITE 0x46u
#define G3_VS_PARTIAL_FLUSH (0x0Fu | 4u << 8)
#define G3_VGT_FLUSH 0x24u
#define G3_DATA_SEL64 (2u << 29)
#define G3_CC_TROCA (0x80000000u | 0x8001u | 0x01000000u | 0x10002u)   /* gfx_v8_ring_emit_cntxcntl */

static int g3_envia_cs(uint32_t pid, struct gpu3d_cs* c) {
  uint32_t vmid = 1, i, seq;
  uint64_t uf = 0;
  if (c->ctx) {
    if (!g3_ctx_de(pid, c->ctx)) return -2;
    vmid = c->ctx;
  }
  if (!c->n_ib || c->n_ib > 4u) return -2;
  for (i = 0; i < c->n_ib; i++)
    if (!c->ib[i].palavras || c->ib[i].palavras > G3_IB_MAX || (c->ib[i].va & 3u) || c->ib[i].va < G3_VA_INI ||
        c->ib[i].va + (uint64_t)c->ib[i].palavras * 4u > G3_VA_FIM)
      return -2;
  if (c->fence_bo) {
    struct g3_bo* b;
    if (c->fence_bo < 1 || c->fence_bo > G3_MAX) return -2;
    b = &g3_bo[c->fence_bo - 1];
    if (!b->tipo || b->tipo == G3_TAB || b->pid != pid || (c->fence_desloc & 7u) || c->fence_desloc + 8u > b->tam)
      return -2;
    /* o anel roda no VMID 0: endereco fisico (RAM) ou do MC (VRAM) */
    uf = (b->tipo == G3_RAM ? b->fis : sd_mc + b->fis) + c->fence_desloc;
  }
  if (g3_espaco(4u + 3u + 4u * c->n_ib + 6u + 12u)) return -4;
  __asm__ volatile ("mfence" ::: "memory");   /* os IBs que a CPU escreveu, antes do wptr */
  if (vmid != g3_ultimo_vmid) {
    gx_put(GX_PKT3(G3_OP_EVENT_WRITE, 0));
    gx_put(G3_VS_PARTIAL_FLUSH);
    gx_put(GX_PKT3(G3_OP_EVENT_WRITE, 0));
    gx_put(G3_VGT_FLUSH);
    gx_put(GX_PKT3(GX_OP_CONTEXT_CONTROL, 1));
    gx_put(G3_CC_TROCA);
    gx_put(0);
    g3_ultimo_vmid = vmid;
  } else {
    gx_put(GX_PKT3(GX_OP_CONTEXT_CONTROL, 1));
    gx_put(0x80000000u);
    gx_put(0);
  }
  for (i = 0; i < c->n_ib; i++) {
    gx_put(GX_PKT3(GX_OP_INDIRECT_BUFFER, 2));
    gx_put((uint32_t)c->ib[i].va & 0xFFFFFFFCu);
    gx_put((uint32_t)(c->ib[i].va >> 32) & 0xFFFFu);
    gx_put(c->ib[i].palavras | vmid << 24);
  }
  seq = gx_seq + 1u;   /* o gx_fence abaixo usa este */
  if (uf) {
    gx_put(GX_PKT3(GX_OP_EVENT_WRITE_EOP, 4));
    gx_put(GX_EOP_FLAGS);
    gx_put((uint32_t)uf & 0xFFFFFFFCu);
    gx_put(((uint32_t)(uf >> 32) & 0xFFFFu) | G3_DATA_SEL64);
    gx_put(seq);
    gx_put(0);
  }
  c->seq = gx_fence();
  g3_envios++;
  return 0;
}

/* Fim de um programa: espera o que ja foi enviado (ate 500 ms) e desmapeia. */
static int g3_fim_pid(uint32_t pid) {
  uint32_t t0, voltas = 0;
  int i, n = 0;
  for (i = 0; i < G3_MAX; i++)
    if (g3_bo[i].tipo && g3_bo[i].pid == pid) n++;
  for (i = (int)G3_CTX_MIN; i < (int)G3_CTX_N; i++)
    if (g3_ctx[i].vivo && g3_ctx[i].pid == pid) n++;
  if (!n) return 0;
  if (vm_ligada && gx_ligado && !gx_morta) {
    t0 = k->ms();
    while (sd_le(GX_FENCE) != gx_seq && k->ms() - t0 < 500u && ++voltas < 20000000u) {}
  }
  for (i = (int)G3_CTX_MIN; i < (int)G3_CTX_N; i++)
    if (g3_ctx[i].vivo && g3_ctx[i].pid == pid) {
      if (vm_ligada && !gx_morta) (void)g3_ctx_solta(pid, (uint32_t)i);
      else g3_ctx[i].vivo = 0;
    }
  for (i = 0; i < G3_MAX; i++)
    if (g3_bo[i].tipo && g3_bo[i].pid == pid) {
      if (vm_ligada && !gx_morta) {
        g3_bo_desmapeia(i + 1);
        g3_mapeia(&g3_bo[i], 0);
      }
      g3_bo[i].tipo = 0;
    }
  if (vm_ligada && !gx_morta) (void)vm_invalida(1u << 1);
  log_kv("[amdg3] fim do pid ", pid);
  log_kv(": BOs e contextos soltos ", (uint32_t)n);
  k->log("\n");
  return n;
}

/* G2c: registradores que o programa pode ler (os do vi_allowed_read_registers
 * e do gfx_v8_0 no Linux: configuracao da placa e status) */
static int g3_reg_ok(uint32_t r) {
  if (r >= GC_GB_TILE_MODE0 && r < GC_GB_TILE_MODE0 + 32u) return 1;
  if (r >= GC_GB_MACROTILE_MODE0 && r < GC_GB_MACROTILE_MODE0 + 16u) return 1;
  if (r >= 0x219Cu && r <= 0x21A0u) return 1;   /* CP_STALLED_STAT3/1/2, CP_BUSY_STAT, CP_STAT */
  if (r >= 0x2084u && r <= 0x2089u) return 1;   /* CP_CPC_*, CP_CPF_* */
  if (r >= 0x0393u && r <= 0x0395u) return 1;   /* SRBM_STATUS2, SRBM_STATUS, SRBM_STATUS3 */
  switch (r) {
  case GC_GB_ADDR_CONFIG: case GC_CC_RB_BACKEND_DISABLE: case GC_USER_RB_BACKEND_DISABLE:
  case GC_MC_ARB_RAMCFG: case GC_PA_SC_RASTER_CONFIG: case GC_PA_SC_RASTER_CONFIG_1:
  case GC_CC_SHADER_ARRAY_CONFIG: case GC_USER_SHADER_ARRAY_CONFIG: case GC_DMIF_ADDR_CALC:
  case GC_HDP_ADDR_CONFIG:
  case 0x2004u: case 0x2002u: case 0x2005u: case 0x2006u: case 0x200Eu: case 0x200Fu:   /* GRBM_STATUS* */
  case 0x340Du:                                                                         /* SDMA0_STATUS_REG */
    return 1;
  }
  return 0;
}

static int g3_le_reg(struct gpu3d_reg* q) {
  uint32_t i;
  if (!q->n || q->n > 64u) return -2;
  for (i = 0; i < q->n; i++)
    if (!g3_reg_ok(q->reg + i)) return -2;
  if (q->se != 0xFFFFFFFFu && q->se >= GC_SE) return -2;
  if (q->sh != 0xFFFFFFFFu && q->sh >= GC_SH_POR_SE) return -2;
  if (q->se != 0xFFFFFFFFu || q->sh != 0xFFFFFFFFu) gc_se_sh(q->se, q->sh);
  for (i = 0; i < q->n; i++) q->v[i] = pl_r(q->reg + i);
  if (q->se != 0xFFFFFFFFu || q->sh != 0xFFFFFFFFu) gc_se_sh(0xFFFFFFFFu, 0xFFFFFFFFu);
  return 0;
}

static int g3_placa(struct gpu3d_placa* q) {
  uint32_t i;
  q->pci_id = m.pci_id;
  q->pci_rev = k->pci_read32(m.pci_bus, m.pci_dev, m.pci_fun, 0x08) & 0xFFu;
  q->rev_id = gc_rev;
  q->ext_rev = gc_rev + 0x50u;   /* vi_common_early_init, CHIP_POLARIS10 */
  q->familia = 130u;             /* AMDGPU_FAMILY_VI */
  q->n_se = GC_SE;
  q->sh_por_se = GC_SH_POR_SE;
  q->cu_max_por_sh = GC_CU_POR_SH;
  q->rb_por_se = GC_RB_POR_SE;
  q->tile_pipes = GC_TILE_PIPES;
  q->cu_ativos = gc_cu_ativos;
  q->cu_ao_mask = gc_cu_ao;
  for (i = 0; i < GC_SE; i++) q->cu_bitmap[i] = gc_cu_bitmap[i];
  q->rb_mascara = gc_rb_mask;
  q->n_rb = gc_n_rb;
  q->gb_addr_config = pl_r(GC_GB_ADDR_CONFIG);
  q->mc_arb_ramcfg = pl_r(GC_MC_ARB_RAMCFG);
  q->vram_mb = (uint32_t)(g3_vram_fim >> 20);
  q->vram_cpu_mb = (uint32_t)(g3_cpu_fim >> 20);
  q->ce_ram = 0x8000u;           /* gfx8: 32 KB */
  q->hw_ctx = GX_MAX_HW_CONTEXTS;
  for (i = 0; i < 4u; i++) {
    q->fw_ver[i] = gx_fw_ver[i];
    q->fw_feat[i] = gx_fw_feat[i];
  }
  q->constantes = (uint32_t)gc_feito;
  return 0;
}

/* J1 (G4d): retangulos de um BO do programa (VRAM, linear) para a tela, pela
 * SDMA com o enderecamento fisico do VMID 0 (o BO esta em sd_mc + fis, como
 * a tela em surf_gpu). Corta cada retangulo nos limites do BO e da tela. */
static int g3_copia_tela(uint32_t pid, const struct gpu3d_tela* t) {
#ifdef AMD_SDMA
  struct g3_bo* b;
  uint32_t i, dp, nv = 0, seq;
  if (t->id <= 0 || t->id > G3_MAX || t->n > GPU3D_TELA_MAX || !t->pitch || !t->alt ||
      t->pitch > 16384u || t->alt > 16384u)
    return -2;
  b = &g3_bo[t->id - 1];
  if ((b->tipo != G3_VRAM && b->tipo != G3_VIS) || b->pid != pid) return -2;
  if ((uint64_t)t->pitch * t->alt * 4u > b->tam) return -2;
  if (!sd_ligada || (m.fb_pitch & 3u) || !surf_gpu) return -1;
  dp = m.fb_pitch / 4u;
  for (i = 0; i < t->n; i++) {
    int32_t sx = t->r[i].sx, sy = t->r[i].sy, dx = t->r[i].dx, dy = t->r[i].dy;
    int32_t w = t->r[i].w, h = t->r[i].h;
    if (sx < 0) { w += sx; dx -= sx; sx = 0; }
    if (sy < 0) { h += sy; dy -= sy; sy = 0; }
    if (dx < 0) { w += dx; sx -= dx; dx = 0; }
    if (dy < 0) { h += dy; sy -= dy; dy = 0; }
    if (sx + w > (int32_t)t->pitch) w = (int32_t)t->pitch - sx;
    if (sy + h > (int32_t)t->alt) h = (int32_t)t->alt - sy;
    if (dx + w > (int32_t)m.w) w = (int32_t)m.w - dx;
    if (dy + h > (int32_t)m.h) h = (int32_t)m.h - dy;
    if (w <= 0 || h <= 0) continue;
    sd_subjanela(sd_mc + b->fis, (uint32_t)sx, (uint32_t)sy, t->pitch, t->alt, surf_gpu, (uint32_t)dx,
                 (uint32_t)dy, dp, m.h, (uint32_t)w, (uint32_t)h);
    nv++;
  }
  if (!nv) return 0;
  seq = sd_envia();
  return sd_espera(seq, 100) == 0 ? (int)nv : -4;
#else
  (void)pid;
  (void)t;
  return -1;
#endif
}

#ifdef AMD_SDMA
/* GPU3D_LE_BO: a SDMA copia o BO para uma area de passagem na RAM (modo PA,
 * fisico = virtual, como o back buffer do present), e a CPU copia de la, em
 * memoria cacheada. A placa escreve na RAM: as linhas saem da cache antes
 * (nenhuma linha suja volta por cima do que a placa escreveu) e depois (a CPU
 * le o que a placa escreveu). Na primeira vez um autoteste confere. */
#define G3_LE_TAM (4u << 20)
static uint32_t* g3_le_buf;
static int g3_le_ok;   /* 0 nao testado, 1 ok, -1 a SDMA nao escreve na RAM */

static void g3_le_limpa(const void* p, uint32_t tam) {
  const uint8_t* c = (const uint8_t*)((uintptr_t)p & ~(uintptr_t)63u);
  const uint8_t* f = (const uint8_t*)p + tam;
  for (; c < f; c += 64) __asm__ volatile ("clflush (%0)" : : "r"(c) : "memory");
  __asm__ volatile ("mfence" ::: "memory");
}

static int g3_le_teste(void) {
  uint32_t i, ruins = 0;
  uint64_t fis = (uint64_t)(uintptr_t)g3_le_buf;
  for (i = 0; i < 1024u; i++) *sd_p(SD_B + i * 4u) = 0x5A000000u ^ i * 2654435761u;
  for (i = 0; i < 1024u; i++) g3_le_buf[i] = 0;
  g3_le_limpa(g3_le_buf, 4096u);
  sd_put(SD_OP_COPY);
  sd_put(4096u);
  sd_put(0);
  sd_put((uint32_t)(sd_mc + SD_B));
  sd_put((uint32_t)((sd_mc + SD_B) >> 32));
  sd_put((uint32_t)fis);
  sd_put((uint32_t)(fis >> 32));
  if (sd_executa(100) != 0) {
    k->log("[amdsdma] leitura da VRAM para a RAM: sem fence; o prtsc le pela CPU\n");
    return -1;
  }
  g3_le_limpa(g3_le_buf, 4096u);
  for (i = 0; i < 1024u; i++)
    if (g3_le_buf[i] != (0x5A000000u ^ i * 2654435761u)) ruins++;
  log_kv("[amdsdma] VRAM -> RAM pela SDMA (fisico ", (uint32_t)fis);
  log_kv("): palavras erradas ", ruins);
  k->log(ruins ? " de 1024; o prtsc le pela CPU\n" : " de 1024\n");
  return ruins ? -1 : 1;
}

static int g3_le_bo(uint32_t pid, const struct gpu3d_le* l) {
  struct g3_bo* b;
  int32_t sx = l->sx, sy = l->sy, w = l->w, h = l->h, y, lin;
  uint64_t fis;
  if (l->id <= 0 || l->id > G3_MAX || !l->pitch || !l->alt || l->pitch > 16384u ||
      l->alt > 16384u || !l->dst || l->dst_pitch < (uint32_t)(w > 0 ? w : 0))
    return -2;
  b = &g3_bo[l->id - 1];
  if ((b->tipo != G3_VRAM && b->tipo != G3_VIS) || b->pid != pid) return -2;
  if ((uint64_t)l->pitch * l->alt * 4u > b->tam) return -2;
  if (sx < 0 || sy < 0 || w <= 0 || h <= 0 || sx + w > (int32_t)l->pitch ||
      sy + h > (int32_t)l->alt)
    return -2;
  if (!sd_ligada || g3_le_ok < 0) return -1;
  if (!g3_le_buf) {
    g3_le_buf = (uint32_t*)k->alloc(G3_LE_TAM, 4096);
    if (!g3_le_buf) return -1;
  }
  if (!g3_le_ok) g3_le_ok = g3_le_teste();
  if (g3_le_ok < 0) return -1;
  fis = (uint64_t)(uintptr_t)g3_le_buf;
  lin = (int32_t)(G3_LE_TAM / ((uint32_t)w * 4u));
  if (lin < 1) return -2;
  for (y = 0; y < h; y += lin) {
    int32_t n = h - y < lin ? h - y : lin, r, x;
    uint32_t tam = (uint32_t)n * (uint32_t)w * 4u;
    g3_le_limpa(g3_le_buf, tam);
    sd_subjanela(sd_mc + b->fis, (uint32_t)sx, (uint32_t)(sy + y), l->pitch, l->alt, fis, 0, 0,
                 (uint32_t)w, (uint32_t)n, (uint32_t)w, (uint32_t)n);
    if (sd_espera(sd_envia(), 200) != 0) return -4;
    g3_le_limpa(g3_le_buf, tam);
    for (r = 0; r < n; r++) {
      const uint32_t* s = g3_le_buf + (uint32_t)r * (uint32_t)w;
      uint32_t* d = l->dst + (uint32_t)(y + r) * l->dst_pitch;
      for (x = 0; x < w; x++) d[x] = s[x];
    }
  }
  return 0;
}
#endif

static int a_g3d(int op, void* arg, uint32_t pid) {
  struct gpu3d* p = (struct gpu3d*)arg;
  struct gpu3d_info* in = (struct gpu3d_info*)arg;
  uint32_t i;
  if (op == GPU3D_FIM_PID) return g3_fim_pid(pid);
  if (!g3_ok || !gx_ligado || !vm_ligada || gx_morta || !arg) return -1;
  if (!gx_vivo("k_gpu")) return -1;
  switch (op) {
  case GPU3D_INFO:
    in->versao = 4;
    in->ctx_livres = g3_ctx_ok ? g3_ctx_livres() : 0;
    in->vram_mb = (uint32_t)(g3_vram_fim >> 20);
    in->va_ini = G3_VA_INI;
    in->va_fim = G3_VA_FIM;
    in->vram_livre = g3_vram_fim - G3_VRAM_INI - g3_usado(G3_VRAM) - g3_usado(G3_TAB);
    in->vis_livre = G3_VIS_FIM - G3_VIS_INI - g3_usado(G3_VIS);
    in->seq_enviado = gx_seq;
    in->seq_feito = sd_le(GX_FENCE);
    in->vram_cpu_mb = (uint32_t)(g3_cpu_fim >> 20);
    if (g3_cpu_fim > G3_VRAM_INI)   /* com o BAR inteiro a VRAM "vista" e a comum */
      in->vis_livre = (g3_cpu_fim < g3_vram_fim ? g3_cpu_fim : g3_vram_fim) - G3_VRAM_INI - g3_usado(G3_VRAM);
    in->bos = 0;
    for (i = 0; i < G3_MAX; i++)
      if (g3_bo[i].tipo) in->bos++;
    return 0;
  case GPU3D_VRAM:
    if (!p->tam || p->tam > 0x40000000ull) return -2;
    if ((p->flags & GPU3D_CPU) && g3_cpu_fim <= G3_VRAM_INI)
      return g3_novo(pid, G3_VIS, 0, (p->tam + 4095u) & ~4095ull, 0, (p->flags & GPU3D_SEM_VA) != 0,
                     p);   /* sem o BAR inteiro */
    return g3_novo(pid, G3_VRAM, 0, (p->tam + 4095u) & ~4095ull, (p->flags & GPU3D_CPU) != 0,
                   (p->flags & GPU3D_SEM_VA) != 0, p);
  case GPU3D_RAM:
    if (!p->tam || p->tam > 0x40000000ull || (p->cpu & 4095u) || p->cpu < G3_RAM_MIN ||
        p->cpu + p->tam > G3_RAM_MAX)
      return -2;
    return g3_novo(pid, G3_RAM, p->cpu, (p->tam + 4095u) & ~4095ull, 0, (p->flags & GPU3D_SEM_VA) != 0, p);
  case GPU3D_SOLTA:
    return g3_solta(pid, p->id);
  case GPU3D_ENVIA:
    return g3_envia(pid, p);
  case GPU3D_CTX:
    if (!g3_ctx_ok) return -1;
    return g3_ctx_novo(pid, p);
  case GPU3D_CTX_SOLTA:
    return g3_ctx_solta(pid, (uint32_t)p->id);
  case GPU3D_MAPEIA:
    return g3_mapeia_ctx(pid, p);
  case GPU3D_DESMAPEIA:
    return g3_desmapeia_ctx(pid, p);
  case GPU3D_REG:
    return g3_le_reg((struct gpu3d_reg*)arg);
  case GPU3D_PLACA:
    return g3_placa((struct gpu3d_placa*)arg);
  case GPU3D_ENVIA_CS:
    return g3_envia_cs(pid, (struct gpu3d_cs*)arg);
  case GPU3D_FEITO:
    p->seq = sd_le(GX_FENCE);
    return 0;
  case GPU3D_COPIA_TELA:
    return g3_copia_tela(pid, (const struct gpu3d_tela*)arg);
  case GPU3D_LE_BO:
#ifdef AMD_SDMA
    return g3_le_bo(pid, (const struct gpu3d_le*)arg);
#else
    return -1;
#endif
  case GPU3D_BO_INFO: {
    struct g3_bo* b;
    if (p->id <= 0 || p->id > G3_MAX) return -2;
    b = &g3_bo[p->id - 1];
    if (!b->tipo || b->tipo == G3_TAB || b->pid != pid) return -2;
    p->tam = b->tam;
    p->va = b->va;
    p->flags = b->tipo == G3_RAM ? 2u : 1u;
    if (b->tipo == G3_RAM) p->cpu = b->fis;
    else p->cpu = b->fis < g3_cpu_fim ? (uint64_t)(uintptr_t)(sd_cpu + b->fis) : 0;
    return 0;
  }
  }
  return -2;
}

static void g3_wd(uint32_t* p, uint64_t a, uint32_t v) { vm_wd((volatile uint32_t*)p, a, v); }

static void g3_cd(uint32_t* p, uint64_t de, uint64_t para) {
  p[0] = GX_PKT3(G3_OP_COPY_DATA, 4);
  p[1] = G3_CD_SRC_MEM | GX_WD_DST_MEM | GX_WR_CONFIRM;
  p[2] = (uint32_t)de & 0xFFFFFFFCu;
  p[3] = (uint32_t)(de >> 32);
  p[4] = (uint32_t)para & 0xFFFFFFFCu;
  p[5] = (uint32_t)(para >> 32);
}

/* G2a: o BAR0 inteiro na CPU. Na RX 570 com Resizable BAR o BAR0 tem a VRAM
 * toda (4 GB em 0xF9_0000_0000; o BAR2 comeca logo depois), mas o boot so
 * mapeia 64 MB. Tamanho: a VRAM, limitado pelo BAR seguinte (BAR2/3, 64
 * bits). So se o quadro do GOP comecar no BAR0 (sd_cpu = BAR0). */
static void g3_bar(void) {
  uint32_t b0 = k->pci_read32(m.pci_bus, m.pci_dev, m.pci_fun, 0x10);
  uint32_t b1 = k->pci_read32(m.pci_bus, m.pci_dev, m.pci_fun, 0x14);
  uint32_t b2 = k->pci_read32(m.pci_bus, m.pci_dev, m.pci_fun, 0x18);
  uint32_t b3 = k->pci_read32(m.pci_bus, m.pci_dev, m.pci_fun, 0x1C);
  uint64_t bar0, bar2, tam = g3_vram_fim, feito;
  if (((b0 >> 1) & 3u) != 2u || ((b2 >> 1) & 3u) != 2u) {
    k->log("[amdg3] BAR0/BAR2 nao sao de 64 bits: fica com os 64 MB do boot\n");
    return;
  }
  bar0 = (uint64_t)b1 << 32 | (b0 & ~0xFu);
  bar2 = (uint64_t)b3 << 32 | (b2 & ~0xFu);
  if (bar0 != (uint64_t)(uintptr_t)sd_cpu) {
    k->log("[amdg3] o quadro nao comeca no BAR0: fica com os 64 MB do boot\n");
    return;
  }
  if (bar2 > bar0 && bar2 - bar0 < tam) tam = bar2 - bar0;
  if (tam <= G3_VIS_FIM) return;
  if (k->ext2 != GPU_KAPI_EXT2 || k->ext3 != GPU_KAPI_EXT3 || !k->map_bar) {
    k->log("[amdg3] kernel sem map_bar: fica com os 64 MB do boot\n");
    return;
  }
  feito = k->map_bar(bar0, tam);
  log_kv("[amdg3] BAR0 ", (uint32_t)(bar0 >> 32));
  log_kv(":", (uint32_t)bar0);
  log_kv(" MB pedidos ", (uint32_t)(tam >> 20));
  log_kv(" mapeados ", (uint32_t)(feito >> 20));
  k->log("\n");
  if (feito > G3_VIS_FIM) g3_cpu_fim = feito;
  gx_salva();
}

static uint32_t g3_le64(uint64_t off) {
  pl_w(SD_HDP_DEBUG0, 1);   /* invalida o cache de leitura do HDP */
  return *(volatile uint32_t*)(sd_cpu + off);
}

/* O fim da VRAM pelos dois lados: a CPU escreve pelo BAR e a placa le (copia
 * para a RAM); a placa escreve e a CPU le. 0 = bateu. */
static int g3_bar_teste(uint32_t* ib, uint32_t* dst, uint64_t ib_va, uint64_t dst_va) {
  uint64_t topo = (g3_cpu_fim < g3_vram_fim ? g3_cpu_fim : g3_vram_fim) - 0x10000u, va, i;
  struct gpu3d e;
  uint32_t lido_gpu, lido_cpu;
  int r = 0;
  va = g3_faixa(1, 0, G3_VA_INI, G3_VA_FIM, 0x10000u, 0x10000u);
  if (!va) return -1;
  for (i = 0; i < 0x10000u; i += 4096u) vm_pte(va + i, topo + i, VM_PTE_VRAM);
  if (vm_invalida(1u << 1)) r = -2;
  *(volatile uint32_t*)(sd_cpu + topo) = 0x77777777u;
  *(volatile uint32_t*)(sd_cpu + topo + 4u) = 0x11111111u;
  dst[3] = 0x11111111u;
  sd_hdp_flush();
  g3_cd(ib, va, dst_va + 12u);
  g3_wd(ib + 6, va + 4u, 0x57575757u);
  e.va = ib_va;
  e.tam = 11;
  e.ctx = 0;
  if (r == 0 && (g3_envia(0, &e) || gx_espera(e.seq, 1000, "IB do fim da VRAM"))) r = -3;
  lido_gpu = vm_le_ram(dst + 3);
  lido_cpu = g3_le64(topo + 4u);
  log_kv("[amdg3] fim da VRAM (desloc. em MB ", (uint32_t)(topo >> 20));
  log_kv("): a placa leu ", lido_gpu);
  log_kv(" a CPU leu ", lido_cpu);
  k->log("\n");
  if (lido_gpu != 0x77777777u || lido_cpu != 0x57575757u) r = -4;
  else k->log("[amdg3] BAR0 inteiro: CPU e placa enxergam a VRAM toda\n");
  for (i = 0; i < 0x10000u; i += 4096u) vm_pte(va + i, 0, 0);
  (void)vm_invalida(1u << 1);
  return r;
}

/* G2b: um contexto (VMID 2..15) com tabela propria. O IB e a RAM ganham VAs
 * so do contexto, e o VA que no VMID 1 e a pagina da RAM (bdst->va) aqui e a
 * VRAM: a escrita nele tem de cair na VRAM e deixar a RAM como estava. */
static int g3_ctx_teste(uint32_t* ib, uint32_t* dst, const struct gpu3d* bib, const struct gpu3d* bdst,
                        const struct gpu3d* bvr) {
  struct gpu3d c, mp, e;
  uint64_t vr = g3_bo[bvr->id - 1].fis;
  uint32_t a, b, v;
  int r = 0;
  if (g3_ctx_novo(0, &c)) {
    k->log("[amdg3] contexto: nao criou\n");
    return -1;
  }
  mp.ctx = (uint32_t)c.id;
  mp.flags = 0;
  mp.desloc = 0;
  mp.id = bib->id;
  mp.va = 0x40000000u;
  mp.tam = 4096;
  if (g3_mapeia_ctx(0, &mp)) r = -2;
  mp.id = bdst->id;
  mp.va = 0x40001000u;
  if (g3_mapeia_ctx(0, &mp)) r = -2;
  mp.id = bvr->id;
  mp.va = bdst->va;
  mp.tam = 0x10000;
  if (g3_mapeia_ctx(0, &mp)) r = -2;
  if (r) {
    k->log("[amdg3] contexto: mapear falhou\n");
    goto fim;
  }
  dst[5] = 0x11111111u;
  dst[6] = 0x11111111u;
  *(volatile uint32_t*)(sd_cpu + vr + 24u) = 0x11111111u;
  sd_hdp_flush();
  g3_wd(ib, 0x40001000u + 20u, 0x62626262u);   /* a RAM pelo VA do contexto */
  g3_wd(ib + 5, bdst->va + 24u, 0x61616161u);  /* o VA da RAM no VMID 1: aqui e a VRAM */
  e.va = 0x40000000u;
  e.tam = 10;
  e.ctx = (uint32_t)c.id;
  if (g3_envia(0, &e) || gx_espera(e.seq, 1000, "IB no contexto")) {
    vm_estado("sem fence");
    r = -3;
    goto fim;
  }
  a = vm_le_ram(dst + 5);
  b = vm_le_ram(dst + 6);
  v = g3_le64(vr + 24u);
  log_kv("[amdg3] contexto VMID ", (uint32_t)c.id);
  log_kv(": ram pelo VA dele ", a);
  log_kv(" vram pelo VA que no VMID 1 e a ram ", v);
  log_kv(" ram intacta ", b);
  log_kv(" falha ", pl_r(VM_CONTEXT1_FAULT_STATUS));
  k->log("\n");
  if (a != 0x62626262u || v != 0x61616161u || b != 0x11111111u) r = -4;
  else k->log("[amdg3] contexto proprio: VMID e tabela separados, VA escolhido ok\n");
fim:
  (void)g3_ctx_solta(0, (uint32_t)c.id);
  return r;
}

/* Os BOs pelo mesmo caminho do k_gpu (pid 0): VRAM que a CPU ve, VRAM so da
 * placa e RAM, com um IB na RAM no VMID 1. Exigidos: a escrita na VRAM e na
 * RAM. As copias (COPY_DATA lendo a VRAM) vao so para o log. */
static int g3_teste(void) {
  uint32_t* ib = (uint32_t*)k->alloc(4096, 4096);
  uint32_t* dst = (uint32_t*)k->alloc(4096, 4096);
  struct gpu3d bib, bdst, bvis, bvr, e;
  uint32_t i, n = 0, v_vis, d0, d1, d2;
  int r = 0;
  g3_vram_fim = (uint64_t)pl_r(PL_CONFIG_MEMSIZE) << 20;
  if (g3_vram_fim > fb_hi - fb_lo + 1u) g3_vram_fim = fb_hi - fb_lo + 1u;
  if (!ib || !dst) return -1;
  if (sd_mc + G3_VIS_FIM - 1u > fb_hi || g3_vram_fim <= G3_VRAM_INI) return -2;
  g3_bar();
  for (i = 0; i < 1024; i++) {
    ib[i] = 0x80000000u;   /* NOP tipo 2 */
    dst[i] = 0x11111111u;
  }
  if (g3_novo(0, G3_RAM, (uint64_t)(uintptr_t)ib, 4096, 0, 0, &bib) ||
      g3_novo(0, G3_RAM, (uint64_t)(uintptr_t)dst, 4096, 0, 0, &bdst) ||
      g3_novo(0, G3_VIS, 0, 8192, 0, 0, &bvis) || g3_novo(0, G3_VRAM, 0, 0x10000, 0, 0, &bvr)) {
    k->log("[amdg3] BOs do teste nao couberam\n");
    r = -3;
    goto fim;
  }
  log_kv("[amdg3] VAs: ib ", (uint32_t)bib.va);
  log_kv(" ram ", (uint32_t)bdst.va);
  log_kv(" vram vista ", (uint32_t)bvis.va);
  log_kv(" vram ", (uint32_t)bvr.va);
  log_kv(" (fim da VRAM em MB ", (uint32_t)(g3_vram_fim >> 20));
  k->log(")\n");
  ((volatile uint32_t*)(uintptr_t)bvis.cpu)[1024] = 0x44444444u;
  g3_wd(ib + n, bvis.va, 0x52525252u);            /* VRAM vista: escrita */
  n += 5;
  g3_cd(ib + n, bvis.va + 4096u, bdst.va);        /* VRAM vista -> RAM */
  n += 6;
  g3_wd(ib + n, bvr.va, 0x53535353u);             /* VRAM so da placa: escrita */
  n += 5;
  g3_cd(ib + n, bvr.va, bdst.va + 4u);            /* ... e leitura */
  n += 6;
  g3_wd(ib + n, bdst.va + 8u, 0x55555555u);       /* RAM pelo VMID 1 */
  n += 5;
  e.va = bib.va;
  e.tam = n;
  e.ctx = 0;
  if (g3_envia(0, &e) || gx_espera(e.seq, 1000, "IB do k_gpu")) {
    vm_estado("sem fence");
    r = -4;
    goto fim;
  }
  v_vis = sd_le((uint32_t)(((uintptr_t)bvis.cpu) - (uintptr_t)sd_cpu));
  d0 = vm_le_ram(dst);
  d1 = vm_le_ram(dst + 1);
  d2 = vm_le_ram(dst + 2);
  log_kv("[amdg3] depois do IB: vram vista ", v_vis);
  log_kv(" copia dela ", d0);
  log_kv(" copia da vram ", d1);
  log_kv(" ram ", d2);
  log_kv(" falha ", pl_r(VM_CONTEXT1_FAULT_STATUS));
  log_kv(" em ", pl_r(VM_CONTEXT1_FAULT_ADDR));
  k->log("\n");
  if (v_vis != 0x52525252u) {
    k->log("[amdg3] a escrita no VA da VRAM nao chegou (PTE da VRAM errada?)\n");
    r = -5;
  }
  if (d2 != 0x55555555u) {
    k->log("[amdg3] a escrita no VA da RAM nao chegou\n");
    r = -6;
  }
  k->log(d0 == 0x44444444u ? "[amdg3] COPY_DATA leu a VRAM vista\n"
                           : "[amdg3] COPY_DATA NAO leu a VRAM vista (so no log)\n");
  k->log(d1 == 0x53535353u ? "[amdg3] VRAM so da placa: escrita e leitura ok\n"
                           : "[amdg3] VRAM so da placa: a copia nao voltou (so no log)\n");
  if (r == 0 && g3_cpu_fim > G3_VRAM_INI && g3_bar_teste(ib, dst, bib.va, bdst.va)) {
    g3_cpu_fim = G3_VIS_FIM;   /* o BAR fica mapeado, mas os BOs nao o usam */
    k->log("[amdg3] o fim da VRAM pela CPU nao bateu: BOs so com os 64 MB do boot\n");
  }
  if (r == 0 && g3_cpu_fim > G3_VRAM_INI) {
    g3_ctx_ok = g3_ctx_teste(ib, dst, &bib, &bdst, &bvr) == 0;
    if (!g3_ctx_ok) k->log("[amdg3] contextos (G2b) desligados; o resto do k_gpu segue\n");
  }
fim:
  /* os BOs do teste saem; as paginas da RAM ficam (o driver nao devolve memoria no meio) */
  for (i = 0; i < G3_MAX; i++)
    if (g3_bo[i].tipo && g3_bo[i].pid == 0) {
      g3_mapeia(&g3_bo[i], 0);
      g3_bo[i].tipo = 0;
    }
  (void)vm_invalida(1u << 1);
  return r;
}

static int polaris_vm(void) {
  int r;
  if (gx_passo(9, "G1: VM do GMC 8 no contexto 1 (tabela plana de 4 GB) e teste no VMID 1"))
    return 1;
  r = vm_liga();
  if (r == 0) r = vm_testes();
  vm_estado("depois");
  if (!gx_vivo("teste da VM")) return -30;
  vm_res = r;
  if (r) {
    log_kv("[amdvm] VM falhou: ", (uint32_t)(-r));
    k->log(" (VM devolvida; o resto segue)\n");
    vm_desliga();
  } else {
    k->log("[amdvm] VM FUNCIONANDO (contexto 1, tabela plana, IB no VMID 1)\n");
    gx_salva();
    /* segunda parte: BOs para os programas; falhar so deixa o k_gpu de fora */
    r = g3_teste();
    if (!gx_vivo("teste do k_gpu")) return -30;
    if (r) {
      log_kv("[amdg3] teste dos BOs falhou: ", (uint32_t)(-r));
      k->log(" (k_gpu desligado; VM e GFX seguem)\n");
      r = 0;
    } else {
      g3_ok = 1;
      k->log("[amdg3] k_gpu PRONTO (BOs na VRAM e na RAM, IB no VMID 1)\n");
    }
  }
  gx_salva();
  return r;
}

static void gx_para(void) {
  gx_ligado = 0;
  if (gx_morta) return;
  vm_desliga();
  gx_cp_para();
  (void)gx_rlc_para();
}

static int polaris_gfx(void) {
  int r;
  /* Enquanto a etapa F e nova: so com a chave \SODOS\FW\GFXTESTE. O
   * AUTOEXEC.BAT a apaga antes do WIN, entao um boot depois de um travamento
   * volta sem o GFX; o teste e sair do WIN e digitar WIN. */
  {
    /* 1o byte da chave: '1'..'9' = ultimo passo; outro = todos */
    char c[4] = { 0, 0, 0, 0 };
    if (k->fw_size("GFXTESTE") < 0) {
      k->log("[amdgfx] sem \\SODOS\\FW\\GFXTESTE: GFX nao liga (resto igual ao AMDDUAL)\n");
      return 1;
    }
    (void)k->fw_read("GFXTESTE", c, 1);
    gx_max = c[0] >= '1' && c[0] <= '9' ? (uint32_t)(c[0] - '0') : 99u;
  }
  if (k->ext2 != GPU_KAPI_EXT2)
    k->log("[amdgfx] kernel sem log_save: o GPU.LOG so vai ao disco no fim\n");
  if (sd_mc + GX_FIM - 1u > fb_hi) {
    k->log("[amdgfx] VRAM do MC pequena demais: GFX nao liga\n");
    return -1;
  }
  if (gx_passo(1, "estado antes (so leitura)")) return 1;
  gx_estado("antes");
  if (gx_passo(2, "golden registers da Polaris 10 (clock gating desligado)")) return 1;
  gx_golden_aplica();
  gx_estado("golden");
  if (!gx_vivo("golden registers")) return -20;
  gx_constantes();   /* G2c: tiling, RBs, CUs, SH_MEM por VMID (gfx_v8_0_constants_init) */
  gx_salva();
  if (!gx_vivo("constantes (G2c)")) return -20;
  /* parados enquanto o SMU troca os microcodigos */
  if (gx_passo(3, "para CP, MEC e RLC")) return 1;
  gx_cp_para();
  if (gx_rlc_para() != 0) {
    k->log("[amdgfx] RLC nao parou limpo: para aqui\n");
    return -21;
  }
  if (gx_passo(4, "microcodigos pelo SMU")) return 1;
  r = gx_carrega_ucode();
  if (r) return r;
  gx_estado("carregado");
  if (!gx_vivo("carga pelo SMU")) return -22;
  if (gx_passo(5, "RLC: para e reset (so com os serdes livres)")) return 1;
  if (gx_rlc_reset() != 0) return -23;
  gx_estado("RLC resetado");
  if (!gx_vivo("reset do RLC")) return -24;
  if (gx_passo(6, "RLC liga")) return 1;
  gx_rlc_liga();
  gx_estado("RLC ligado");
  if (!gx_vivo("RLC ligado")) return -25;
  if (gx_passo(7, "anel GFX 0, CP sai do halt, clear state")) {
    (void)gx_rlc_para();
    return 1;
  }
  gx_anel_liga();
  if (!gx_vivo("anel e clear state")) return -26;
  if (gx_passo(8, "testes (registrador, fence, IB)")) {
    gx_para();
    return 1;
  }
  r = gx_testes();
  if (r) {
    log_kv("[amdgfx] testes falharam: ", (uint32_t)(-r));
    k->log(" (CP e RLC parados)\n");
    gx_para();
    return -10 + r;
  }
  gx_estado("depois");
  k->log("[amdgfx] GFX FUNCIONANDO (anel 0, fence EOP, IB)\n");
  /* G1: a VM falhar nao derruba o GFX (ela se desliga sozinha) */
  if (polaris_vm() <= -30) return -30;
  return 0;
}

static void polaris_gfx_fim(void) {
  if (!gx_ligado) return;
  gx_para();
  log_kv("[amdgfx] CP e RLC parados (fim); fences ", gx_seq);
  k->log("\n");
  gx_seq = 0;
}
