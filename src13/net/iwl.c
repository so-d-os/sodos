/* iwl.c - Intel Wi-Fi 6 AX203, etapa 1 (ver iwl.h). Porte parcial do iwlwifi
 * do Linux (pcie/trans-gen2.c, pcie/ctxt-info-gen3.c, pcie/rx.c, pcie/tx.c,
 * iwl-trans.c, mvm/fw.c, fw/api/*.h), Copyright(C) 2012-2024 Intel
 * Corporation, usado sob a licenca BSD-3-Clause do iwlwifi
 * ("GPL-2.0 OR BSD-3-Clause").
 *
 * Sem interrupcao: o firmware escreve as respostas por DMA e o host olha o
 * indice de RX (rb_stts) na memoria. */
#include <stdint.h>
#include "iwl.h"
#include "net.h"
#include "wifi.h"
#include "wpa.h"
#include "serial.h"
#include "xhci.h"
#include "mm.h"
#include "drives.h"
#include "shell.h"

/* ---------- registradores (iwl-csr.h, iwl-prph.h, iwl-fh.h) ---------- */

#define CSR_HW_IF_CONFIG_REG     0x000
#define CSR_INT_COALESCING       0x004
#define CSR_INT                  0x008
#define CSR_INT_MASK             0x00C
#define CSR_FH_INT_STATUS        0x010
#define CSR_RESET                0x020
#define CSR_GP_CNTRL             0x024
#define CSR_HW_REV               0x028
#define CSR_UCODE_DRV_GP1        0x054
#define CSR_UCODE_DRV_GP1_CLR    0x05C
#define CSR_MBOX_SET_REG         0x088
#define CSR_HW_RF_ID             0x09C
#define CSR_MAC_SHADOW_REG_CTRL  0x0A8
#define CSR_GIO_CHICKEN_BITS     0x100
#define CSR_CTXT_INFO_BOOT_CTRL  0x000
#define CSR_CTXT_INFO_ADDR       0x118
#define CSR_IML_DATA_ADDR        0x120
#define CSR_IML_SIZE_ADDR        0x128
#define CSR_DBG_HPET_MEM_REG     0x240
#define CSR_DBG_LINK_PWR_MGMT_REG 0x250

#define HW_IF_NIC_READY          0x00400000u
#define HW_IF_HAP_WAKE_L1A       0x00080000u
#define HW_IF_PREPARE            0x08000000u
#define CSR_AUTO_FUNC_BOOT_ENA   (1u << 1)
#define RESET_FORCE_NMI          0x00000002u
#define RESET_SW_RESET           0x00000080u
#define RESET_MASTER_DISABLED    0x00000100u
#define RESET_STOP_MASTER        0x00000200u
#define GP_MAC_CLOCK_READY       (1u << 0)
#define GP_INIT_DONE             (1u << 2)
#define GP_MAC_ACCESS_REQ        (1u << 3)
#define GP_GOING_TO_SLEEP        (1u << 4)
#define GP_HW_RF_KILL_SW         (1u << 27)
#define GIO_L1A_NO_L0S_RX        0x00800000u
#define GIO_DIS_L0S_EXIT_TIMER   0x20000000u
#define HPET_MEM_REG_VAL         0xFFFF0000u
#define MBOX_OS_ALIVE            (1u << 5)
#define GP1_SW_BIT_RFKILL        (1u << 1)
#define GP1_CMD_BLOCKED          (1u << 2)
#define CSR_INT_BIT_ALIVE        (1u << 0)
#define CSR_INT_BIT_SW_ERR       (1u << 25)
#define CSR_INT_BIT_HW_ERR       (1u << 29)

#define HBUS_TARG_PRPH_WADDR     0x444
#define HBUS_TARG_PRPH_RADDR     0x448
#define HBUS_TARG_PRPH_WDAT      0x44C
#define HBUS_TARG_PRPH_RDAT      0x450
#define HBUS_TARG_WRPTR          0x460
#define RFH_Q0_FRBDCB_WIDX_TRG   0x1C80

#define UMAC_PRPH_OFFSET         0x300000u
#define UREG_CPU_INIT_RUN        0xA05C44u
#define UREG_UMAC_CURRENT_PC     0xA05C18u
#define UREG_LMAC1_CURRENT_PC    0xA05C1Cu
#define UMAG_SB_CPU_1_STATUS     0xA038C0u
#define UMAG_SB_CPU_2_STATUS     0xA038C4u
#define CSR_IML_RESP_ADDR        0x12C
/* Familia 22000 / AX203 integrado (iwl-prph.h): limpa estado sticky pos-UMAC fatal. */
#define HPM_DEBUG                0xA03440u
#define PERSISTENCE_BIT          (1u << 12)
#define PREG_PRPH_WPROT_22000    0xA04D00u
#define PREG_WFPM_ACCESS         (1u << 12)
#define HPM_HIPM_GEN_CFG         0xA03458u
#define HPM_CR_PG_EN             (1u << 0)
#define HPM_CR_SLP_EN            (1u << 1)
#define HPM_CR_FORCE_ACTIVE      (1u << 10)

/* contexto gen3 (iwl-context-info-gen3.h) */
#define PRPH_SCRATCH_RB_SIZE_4K  (1u << 16)
#define PRPH_SCRATCH_MTR_MODE    (1u << 17)
#define PRPH_MTR_FORMAT_256B     0x000C0000u

/* grupos e comandos (fw/api/commands.h) */
#define LEGACY_GROUP             0x0
#define SYSTEM_GROUP             0x2
#define MAC_CONF_GROUP           0x3
#define DATA_PATH_GROUP          0x5
#define REGULATORY_NVM_GROUP     0xC
#define UCODE_ALIVE_NTFY         0x01
#define INIT_COMPLETE_NOTIF      0x04
#define INIT_EXTENDED_CFG_CMD    0x03
#define NVM_ACCESS_COMPLETE      0x00
#define NVM_GET_INFO             0x02
#define MCC_UPDATE_CMD           0xC8
#define MCC_SOURCE_DEFAULT       7u
#define MAC_CONFIG_CMD           0x08
#define LINK_CONFIG_CMD          0x09
#define SESSION_PROTECTION_CMD   0x05
#define STA_CONFIG_CMD           0x0A
#define AUX_STA_CMD              0x0B
#define TX_CMD                   0x1C
#define SCD_QUEUE_CONFIG_CMD     0x17
#define IWL_SCD_QUEUE_ADD        0u
#define IWL_SCD_QUEUE_CFG_VER    3u
#define IWL_MGMT_TID             15u
#define IWL_INIT_NVM             (1u << 1)
#define IWL_ALIVE_STATUS_OK      0xCAFEu
#define STATION_TYPE_PEER        0
#define STATION_TYPE_AUX         3
/* enum iwl_mvm_session_prot_conf_id (fw/api/time-event.h): ASSOC = 0.
 * Build 469 mandava 1 (GO_CLIENT_ASSOC, "not used") num MAC BSS_STA e o
 * firmware assertava 0x2000340D com data1 = 1 (conf_id), data2 = 5 (tipo). */
#define SESSION_PROTECT_CONF_ASSOC 0
#define RLC_CONFIG_CMD           0x08    /* DATA_PATH, ver 2 neste firmware */
#define MCAST_FILTER_CMD         0xD0    /* legado, ver 1 */
#define IWL_TID_NON_QOS          0u      /* dados sem QoS: fila propria, tid 0 */
/* AX210+ TX_CMD flags (iwl_tx_cmd_flags) — NAO os TX_CMD_FLG_* legados. */
#define IWL_TX_FLAGS_CMD_RATE    (1u << 0)
#define IWL_TX_FLAGS_ENCRYPT_DIS (1u << 1)
#define IWL_TX_FLAGS_HIGH_PRI    (1u << 2)
/* offload_assist do TX_CMD gen3: tamanho do cabecalho MAC em palavras de
 * 16 bits nos bits 8..12 (iwl_mvm_tx_csum poe isso em TODO quadro). */
#define IWL_TX_OFFLD_MH_SIZE_POS 8u
/* rate_n_flags V2 (rs.h): tipo de modulacao nos bits 8..10 (CCK = 0,
 * OFDM legado = 1), indice 0..7 = 6..54 Mbps (ou 0..3 = 1..11 no CCK),
 * antena A = bit 14, B = bit 15. */
#define RATE_MCS_ANT_POS         14u
#define RATE_MCS_MOD_TYPE_POS    8u
#define RATE_MCS_MOD_TYPE_OFDM   (1u << RATE_MCS_MOD_TYPE_POS)
#define IWL_TX_CMD_LIFE_INFINITE 0xFFFFFFFFu
/* Filas de TX: mgmt 128 TFDs (min_txq_size do AX210), dados 256
 * (IWL_DEFAULT_QUEUE_SIZE). Tabela de byte-count: 1024 x le16 no AX210. */
#define TXQ_MGMT_N               128u
#define TXQ_DATA_N               256u
#define TXQ_TFD_SZ               256u
#define TXQ_BUF_SZ               2048u
#define TXQ_BC_SZ                4096u

#define IWL_VID 0x8086u
#define BAR_LEN 0x4000u

/* aneis */
#define CMDQ_N      128u          /* trans->cfg->min_txq_size do AX210 */
#define CMD_BUF     4096u
#define RXQ_N       256u
#define RB_SIZE     4096u

/* ---------- log ---------- */

#define LOG_MAX 131072
static char logb[LOG_MAX];
static int logn;
static const char* last_err = "";

static void ilog(const char* s) {
  serial_puts(s);
  while (*s && logn < LOG_MAX - 1) logb[logn++] = *s++;
  logb[logn] = 0;
}

static void ilog_hex(const char* s, uint32_t v) {
  static const char hx[] = "0123456789ABCDEF";
  char b[11];
  int i;
  ilog(s);
  b[0] = '0'; b[1] = 'x';
  for (i = 0; i < 8; i++) b[2 + i] = hx[(v >> (28 - 4 * i)) & 15u];
  b[10] = 0;
  ilog(b);
  ilog("\n");
}

static void ilog_mac(const char* s, const uint8_t* m) {
  static const char hx[] = "0123456789ABCDEF";
  char b[18];
  int i;
  for (i = 0; i < 6; i++) {
    b[i * 3] = hx[m[i] >> 4];
    b[i * 3 + 1] = hx[m[i] & 15u];
    b[i * 3 + 2] = i == 5 ? 0 : ':';
  }
  ilog(s);
  ilog(b);
  ilog("\n");
}

static int fail(const char* s) {
  last_err = s;
  ilog("[iwl] ERRO: ");
  ilog(s);
  ilog("\n");
  return -1;
}

/* ---------- PCI, MMIO e tempo ---------- */

static volatile uint8_t* mmio;
static int p_bus, p_dev, p_fun;
static uint8_t mac[6];

static inline void outl(uint16_t port, uint32_t v) {
  __asm__ volatile ("outl %0, %1" : : "a"(v), "Nd"(port));
}
static inline uint32_t inl(uint16_t port) {
  uint32_t v;
  __asm__ volatile ("inl %1, %0" : "=a"(v) : "Nd"(port));
  return v;
}
static uint32_t pci_rd(int bus, int dev, int fun, int off) {
  outl(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
              ((uint32_t)fun << 8) | ((uint32_t)off & 0xFCu));
  return inl(0xCFC);
}
static void pci_wr(int bus, int dev, int fun, int off, uint32_t v) {
  outl(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
              ((uint32_t)fun << 8) | ((uint32_t)off & 0xFCu));
  outl(0xCFC, v);
}

static uint32_t r32(uint32_t a) { return *(volatile uint32_t*)(mmio + a); }
static void w32(uint32_t a, uint32_t v) { *(volatile uint32_t*)(mmio + a) = v; }
static void w64(uint32_t a, uint64_t v) { w32(a, (uint32_t)v); w32(a + 4, (uint32_t)(v >> 32)); }
static void set32(uint32_t a, uint32_t b) { w32(a, r32(a) | b); }
static void clr32(uint32_t a, uint32_t b) { w32(a, r32(a) & ~b); }

static int late(uint32_t t0, uint32_t* spins, uint32_t ms) {
  __asm__ volatile ("pause");
  if (net_has_clock()) return (net_ms() - t0) >= ms;
  return ++(*spins) >= ms * 100000u;
}
static void msleep(uint32_t ms) {
  uint32_t t0 = net_ms(), spins = 0;
  while (!late(t0, &spins, ms)) { }
}
/* 0 quando (r32(a) & mask) == want antes de ms. */
static int poll32(uint32_t a, uint32_t mask, uint32_t want, uint32_t ms) {
  uint32_t t0 = net_ms(), spins = 0;
  for (;;) {
    if ((r32(a) & mask) == want) return 0;
    if (late(t0, &spins, ms)) return -1;
  }
}

/* iwl_trans_pcie_grab_nic_access: acorda a MAC para ler/escrever PRPH. */
static int grab_nic(void) {
  set32(CSR_GP_CNTRL, GP_MAC_ACCESS_REQ);
  if (poll32(CSR_GP_CNTRL, GP_MAC_CLOCK_READY | GP_GOING_TO_SLEEP, GP_MAC_CLOCK_READY, 15) != 0) {
    clr32(CSR_GP_CNTRL, GP_MAC_ACCESS_REQ);
    return -1;
  }
  return 0;
}
static void release_nic(void) { clr32(CSR_GP_CNTRL, GP_MAC_ACCESS_REQ); }

/* SRAM do firmware (iwl_trans_pcie_read_mem): o RDAT avanca sozinho. */
static void mem_rd(uint32_t a, uint32_t* out, int n) {
  int i;
  if (grab_nic() != 0) {
    for (i = 0; i < n; i++) out[i] = 0xA5A5A5A5u;
    return;
  }
  *(volatile uint32_t*)(mmio + 0x40C) = a;          /* HBUS_TARG_MEM_RADDR */
  for (i = 0; i < n; i++) out[i] = *(volatile uint32_t*)(mmio + 0x41C);  /* RDAT */
  release_nic();
}

static uint32_t prph_rd(uint32_t a) {
  uint32_t v;
  if (grab_nic() != 0) return 0xA5A5A5A5u;
  w32(HBUS_TARG_PRPH_RADDR, (a & 0x00FFFFFFu) | (3u << 24));
  v = r32(HBUS_TARG_PRPH_RDAT);
  release_nic();
  return v;
}
static int prph_wr(uint32_t a, uint32_t v) {
  if (grab_nic() != 0) return -1;
  w32(HBUS_TARG_PRPH_WADDR, (a & 0x00FFFFFFu) | (3u << 24));
  w32(HBUS_TARG_PRPH_WDAT, v);
  release_nic();
  return 0;
}

/* ---------- memoria de DMA (identidade, como no rtw89) ---------- */

static void bzero(void* p, uint32_t n) {
  uint8_t* d = (uint8_t*)p;
  while (n--) *d++ = 0;
}
static void bcopy(void* d, const void* s, uint32_t n) {
  uint8_t* a = (uint8_t*)d;
  const uint8_t* b = (const uint8_t*)s;
  while (n--) *a++ = *b++;
}
static uint8_t* dma_alloc(uint32_t n, uint32_t align) {
  uint8_t* raw = (uint8_t*)umalloc_owned(n + align, 0);
  uintptr_t a;
  if (!raw) return 0;
  a = ((uintptr_t)raw + align - 1u) & ~(uintptr_t)(align - 1u);
  bzero((void*)a, n);
  return (uint8_t*)a;
}
static uint64_t pa(const void* p) { return (uint64_t)(uintptr_t)p; }

static void put16(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t* p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
static void put64(uint8_t* p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }
static uint32_t get16(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static uint32_t get32(const uint8_t* p) { return get16(p) | (get16(p + 2) << 16); }

/* ---------- PCI ---------- */

static int find_card(void) {
  int bus, dev, fun;
  for (bus = 0; bus < 256; bus++)
    for (dev = 0; dev < 32; dev++)
      for (fun = 0; fun < 8; fun++) {
        uint32_t id = pci_rd(bus, dev, fun, 0), cls;
        if ((id & 0xFFFFu) == 0xFFFFu) { if (fun == 0) break; continue; }
        cls = pci_rd(bus, dev, fun, 8) >> 8;
        if ((id & 0xFFFFu) == IWL_VID && (cls >> 8) == 0x0280u) {
          p_bus = bus; p_dev = dev; p_fun = fun;
          return (int)(id >> 16);
        }
        if (fun == 0 && !(pci_rd(bus, dev, 0, 0x0C) & 0x00800000u)) break;
      }
  return -1;
}

int iwl_present(void) { return find_card() >= 0; }

static int p_pm_cap; /* offset da capability PM (0 = ausente) */

/* D3hot -> D0. delay_ms em cada lado. CNVi sticky precisa de ciclos longos. */
static void pci_pm_bounce(uint32_t delay_ms) {
  uint32_t pm;
  if (!p_pm_cap) return;
  pm = pci_rd(p_bus, p_dev, p_fun, p_pm_cap + 4);
  ilog_hex("[iwl] PMCSR ", pm & 0xFFFFu);
  pci_wr(p_bus, p_dev, p_fun, p_pm_cap + 4, (pm & ~3u) | 3u); /* D3hot */
  msleep(delay_ms);
  pci_wr(p_bus, p_dev, p_fun, p_pm_cap + 4, pm & ~3u);         /* D0 */
  msleep(delay_ms);
  ilog_hex("[iwl] PCI PM D3hot->D0 ms ", delay_ms);
}

static int pci_up(void) {
  uint32_t lo, hi = 0, cmd, cap;
  uint64_t bar;
  int did = find_card();
  if (did < 0) return fail("nenhuma placa Wi-Fi Intel no PCI");
  ilog_hex("[iwl] placa 8086:", (uint32_t)did);
  ilog_hex("[iwl] PCI bus/dev/fun ", ((uint32_t)p_bus << 16) | ((uint32_t)p_dev << 8) | (uint32_t)p_fun);
  ilog_hex("[iwl] subsistema ", pci_rd(p_bus, p_dev, p_fun, 0x2C));
  /* D3hot -> D0: CNVi AX203 fica sticky apos UMAC fatal (GP_INIT_DONE
   * sobrevive a warm reboot). Boot 444: 0x20100240 mesmo apos reclaim. */
  p_pm_cap = 0;
  cap = pci_rd(p_bus, p_dev, p_fun, 0x34) & 0xFCu;
  while (cap) {
    uint32_t c = pci_rd(p_bus, p_dev, p_fun, (int)cap);
    if ((c & 0xFFu) == 0x01u) { p_pm_cap = (int)cap; break; }
    cap = (c >> 8) & 0xFCu;
  }
  if (p_pm_cap) pci_pm_bounce(20);
  else ilog("[iwl] aviso: sem capability PM\n");
  lo = pci_rd(p_bus, p_dev, p_fun, 0x10);
  if ((lo & 6u) == 4u) hi = pci_rd(p_bus, p_dev, p_fun, 0x14);
  bar = ((uint64_t)hi << 32) | (lo & ~0xFu);
  ilog_hex("[iwl] BAR0 alto ", hi);
  ilog_hex("[iwl] BAR0 ", lo & ~0xFu);
  if (!bar) return fail("BAR0 sem endereco");
  /* memoria + bus master; INTx desligado (tudo por polling) */
  cmd = pci_rd(p_bus, p_dev, p_fun, 4) & 0xFFFFu;
  pci_wr(p_bus, p_dev, p_fun, 4, cmd | 0x0006u | 0x0400u);
  if (pci_mmio_map(bar, BAR_LEN) != 0) return fail("BAR fora do alcance");
  mmio = (volatile uint8_t*)(uintptr_t)bar;
  ilog_hex("[iwl] HW_REV ", r32(CSR_HW_REV));
  ilog_hex("[iwl] HW_RF_ID ", r32(CSR_HW_RF_ID));
  ilog_hex("[iwl] GP_CNTRL ", r32(CSR_GP_CNTRL));
  return 0;
}

/* ---------- partida da placa (trans.c / trans-gen2.c) ---------- */

static int set_hw_ready(void) {
  set32(CSR_HW_IF_CONFIG_REG, HW_IF_NIC_READY);
  if (poll32(CSR_HW_IF_CONFIG_REG, HW_IF_NIC_READY, HW_IF_NIC_READY, 2) != 0) return -1;
  set32(CSR_MBOX_SET_REG, MBOX_OS_ALIVE);
  return 0;
}

static int prepare_card_hw(void) {
  int t;
  if (set_hw_ready() == 0) return 0;
  set32(CSR_DBG_LINK_PWR_MGMT_REG, 0x80000000u);
  msleep(1);
  for (t = 0; t < 10; t++) {
    uint32_t t0 = net_ms(), spins = 0;
    set32(CSR_HW_IF_CONFIG_REG, HW_IF_PREPARE);
    do {
      if (set_hw_ready() == 0) return 0;
      msleep(1);
    } while (!late(t0, &spins, 150));
    msleep(25);
  }
  return -1;
}

static int apm_init(void) {
  set32(CSR_GIO_CHICKEN_BITS, GIO_DIS_L0S_EXIT_TIMER);
  set32(CSR_GIO_CHICKEN_BITS, GIO_L1A_NO_L0S_RX);
  set32(CSR_DBG_HPET_MEM_REG, HPET_MEM_REG_VAL);
  set32(CSR_HW_IF_CONFIG_REG, HW_IF_HAP_WAKE_L1A);
  /* iwl_finish_nic_init */
  set32(CSR_GP_CNTRL, GP_INIT_DONE);
  if (poll32(CSR_GP_CNTRL, GP_MAC_CLOCK_READY, GP_MAC_CLOCK_READY, 25) != 0)
    return -1;
  return 0;
}

/* iwl_trans_pcie_sw_reset: CSR_RESET precisa de write DWORD completo
 * (nao OR via set32) — ce836c7 no Linux. */
static int sw_reset(int retake) {
  w32(CSR_RESET, RESET_SW_RESET);
  msleep(6);
  if (retake) return prepare_card_hw();
  return 0;
}

static void stop_master(void) {
  set32(CSR_RESET, RESET_STOP_MASTER);
  if (poll32(CSR_RESET, RESET_MASTER_DISABLED, RESET_MASTER_DISABLED, 1) != 0)
    ilog("[iwl] aviso: STOP_MASTER timeout\n");
}

static void clear_init_done(void) {
  clr32(CSR_GP_CNTRL, GP_INIT_DONE);
}

/* iwl_trans_pcie_clear_persistence_bit (familia 22000). */
static void clear_persistence(void) {
  uint32_t hpm, wprot;
  hpm = prph_rd(HPM_DEBUG + UMAC_PRPH_OFFSET);
  ilog_hex("[iwl] HPM_DEBUG ", hpm);
  if (hpm == 0xA5A5A5A5u || hpm == 0xA5A5A5A0u) {
    ilog("[iwl] persistence: HPM inacessivel, seguindo\n");
    return;
  }
  if (!(hpm & PERSISTENCE_BIT)) {
    ilog("[iwl] persistence bit ja limpo\n");
    return;
  }
  wprot = prph_rd(PREG_PRPH_WPROT_22000 + UMAC_PRPH_OFFSET);
  if (wprot & PREG_WFPM_ACCESS) {
    ilog_hex("[iwl] aviso: WPROT bloqueia limpar persistence ", wprot);
    return;
  }
  if (prph_wr(HPM_DEBUG + UMAC_PRPH_OFFSET, hpm & ~PERSISTENCE_BIT) != 0)
    ilog("[iwl] aviso: falha ao gravar HPM_DEBUG\n");
  else
    ilog("[iwl] persistence bit limpo\n");
}

/* iwl_pcie_gen2_force_power_gating: obrigatorio em 22000 integrado (AX203). */
static int force_power_gating(void) {
  uint32_t a = HPM_HIPM_GEN_CFG + UMAC_PRPH_OFFSET;
  uint32_t v;
  if (apm_init() != 0) return -1;
  v = prph_rd(a);
  ilog_hex("[iwl] HPM_HIPM_GEN_CFG ", v);
  if (v == 0xA5A5A5A5u) {
    ilog("[iwl] aviso: HIPM inacessivel; so SW_RESET\n");
    return sw_reset(1);
  }
  if (prph_wr(a, v | HPM_CR_FORCE_ACTIVE) != 0) return -1;
  msleep(1);
  v = prph_rd(a);
  if (prph_wr(a, v | HPM_CR_PG_EN | HPM_CR_SLP_EN) != 0) return -1;
  msleep(1);
  v = prph_rd(a);
  if (prph_wr(a, v & ~HPM_CR_FORCE_ACTIVE) != 0) return -1;
  return sw_reset(1);
}

/* Sticky INIT_DONE na entrada do reclaim (sobrevive warm reboot no CNVi). */
static int reclaim_was_sticky;
/* PHY id 0 ja ADD'ado (scan); connect usa MODIFY. */
static int phy_ctxt_alive;

static void pci_reenable_master(void) {
  uint32_t cmd = pci_rd(p_bus, p_dev, p_fun, 4) & 0xFFFFu;
  pci_wr(p_bus, p_dev, p_fun, 4, cmd | 0x0006u | 0x0400u);
}

/* Entre layouts apos ALIVE fail: NMI + bounce; se sticky, tambem force_pg. */
static void alive_fail_bounce(void) {
  ilog(reclaim_was_sticky
           ? "[iwl] ALIVE fail — bounce PCI+pg sticky antes da proxima tentativa\n"
           : "[iwl] ALIVE fail — bounce PCI antes da proxima tentativa\n");
  w32(CSR_RESET, RESET_FORCE_NMI);
  msleep(reclaim_was_sticky ? 5u : 2u);
  stop_master();
  if (reclaim_was_sticky) {
    sw_reset(0);
    pci_pm_bounce(100);
    pci_reenable_master();
    (void)force_power_gating();
    clear_init_done();
    pci_pm_bounce(50);
  } else {
    pci_pm_bounce(80);
  }
  pci_reenable_master();
  clear_init_done();
}

/* Reclaim completo antes de carregar o firmware (start_hw do Linux).
 * Boot 444: GP ja 0x08040005, HPM persistence limpo, force_pg rodou, mas
 * ALIVE ainda 0x20100240 — mesmo padrao do 432. Reforço: FORCE_NMI +
 * segundo D3hot->D0 longo quando INIT_DONE sticky na entrada.
 * Build 446: entre layouts sticky tambem refaz force_pg + bounce longo. */
static int nic_reclaim(void) {
  uint32_t gp0 = r32(CSR_GP_CNTRL);
  int sticky = (gp0 & GP_INIT_DONE) != 0;
  reclaim_was_sticky = sticky;
  ilog_hex("[iwl] reclaim: GP_CNTRL antes ", gp0);
  if (sticky) ilog("[iwl] reclaim: INIT_DONE sticky — NMI + 2o D3hot->D0\n");
  if (prepare_card_hw() != 0) return fail("reclaim: placa nao pronta");
  if (sticky) {
    w32(CSR_RESET, RESET_FORCE_NMI);
    msleep(5);
    stop_master();
    sw_reset(0);
    pci_pm_bounce(100);
    /* reabilita MMIO/bus master apos bounce (PM pode dropar cmd) */
    pci_reenable_master();
    if (prepare_card_hw() != 0) return fail("reclaim: placa nao pronta pos-sticky");
  }
  clear_persistence();
  if (sw_reset(1) != 0) return fail("reclaim: SW_RESET falhou");
  if (force_power_gating() != 0) return fail("reclaim: force_power_gating falhou");
  clear_init_done();
  if (sticky) {
    /* Terceiro bounce curto apos gating — CNVi as vezes revive so assim. */
    pci_pm_bounce(50);
    pci_reenable_master();
    if (prepare_card_hw() != 0) return fail("reclaim: placa nao pronta pos-pg");
    clear_init_done();
  }
  ilog_hex("[iwl] reclaim: GP_CNTRL depois ", r32(CSR_GP_CNTRL));
  return 0;
}

/* ---------- firmware (TLV) ---------- */

#define MAX_SEC 64
struct sec { const uint8_t* data; uint32_t len; uint32_t off; };
static struct sec secs[MAX_SEC];
static int nsec;
static const uint8_t* iml;
static uint32_t iml_len;
static uint8_t* fw_buf;
static uint32_t fw_len;
static uint32_t fw_ver;
static uint32_t fw_phy_cfg, fw_calib_flow, fw_calib_event;
static uint32_t nvm_lar;                 /* NVM_GET_INFO: LAR ligado neste AX203 */
static uint32_t err_lmac, err_umac;    /* tabelas de erro na SRAM (do ALIVE) */

static int fw_read(void) {
  static const char* paths[] = { "D:\\NET\\IWLSOHR.BIN", "U:\\NET\\IWLSOHR.BIN", "U:\\SODOS\\NET\\IWLSOHR.BIN", 0 };
  const char* p = 0;
  int i, sz = 0;
  uint32_t off = 0;
  for (i = 0; paths[i]; i++) {
    sz = file_size(paths[i]);
    if (sz > 0) { p = paths[i]; break; }
  }
  if (!p) return fail("firmware IWLSOHR.BIN nao achado em D:\\NET nem U:\\NET");
  ilog("[iwl] firmware ");
  ilog(p);
  ilog_hex(" bytes ", (uint32_t)sz);
  if (!fw_buf) fw_buf = (uint8_t*)umalloc_owned((uint32_t)sz, 0);
  if (!fw_buf) return fail("sem memoria para o firmware");
  while (off < (uint32_t)sz) {
    int want = (uint32_t)sz - off > 65536u ? 65536 : (int)((uint32_t)sz - off);
    int got = file_read_at(p, off, (char*)fw_buf + off, want);
    if (got <= 0) return fail("erro lendo o firmware");
    off += (uint32_t)got;
  }
  fw_len = (uint32_t)sz;
  return 0;
}

static int fw_parse(void) {
  uint32_t o = 88;
  if (fw_len < 88 || get32(fw_buf) != 0 || get32(fw_buf + 4) != 0x0A4C5749u)
    return fail("firmware sem o cabecalho TLV (IWL)");
  fw_ver = get32(fw_buf + 72);
  ilog_hex("[iwl] versao do firmware ", fw_ver);
  nsec = 0;
  iml = 0;
  while (o + 8 <= fw_len) {
    uint32_t t = get32(fw_buf + o), l = get32(fw_buf + o + 4);
    const uint8_t* v = fw_buf + o + 8;
    if (o + 8 + l > fw_len) break;
    if (t == 19 && l >= 4 && nsec < MAX_SEC) {        /* IWL_UCODE_TLV_SEC_RT */
      secs[nsec].off = get32(v);
      secs[nsec].data = v + 4;
      secs[nsec].len = l - 4;
      nsec++;
    } else if (t == 52) {                             /* IWL_UCODE_TLV_IML */
      iml = v;
      iml_len = l;
    } else if (t == 23 && l >= 4) {                   /* IWL_UCODE_TLV_PHY_SKU */
      fw_phy_cfg = get32(v);
    } else if (t == 22 && l >= 12 && get32(v) == 0) { /* DEF_CALIB do REGULAR */
      fw_calib_flow = get32(v + 4);
      fw_calib_event = get32(v + 8);
    } else if (t == 54 && l >= 4) {                   /* UMAC_DEBUG_ADDRS */
      err_umac = get32(v);
    }
    o += 8 + ((l + 3u) & ~3u);
  }
  ilog_hex("[iwl] secoes RT ", (uint32_t)nsec);
  ilog_hex("[iwl] IML bytes ", iml_len);
  if (!nsec || !iml) return fail("firmware sem secoes RT ou sem IML");
  return 0;
}

/* ---------- aneis e context info gen3 ---------- */

static uint8_t* ctxt;        /* iwl_context_info_gen3 */
static uint8_t* scratch;     /* iwl_prph_scratch */
static uint8_t* prph_info;   /* 4 KB: info + tail arrays */
static uint8_t* iml_dma;
static uint8_t* cmd_tfd;     /* CMDQ_N x 256 */
static uint8_t* cmd_buf;     /* CMDQ_N x CMD_BUF */
static uint32_t cmd_wp;      /* write_ptr (mod 65536) */
/* Filas de TX (SCD_QUEUE_CONFIG): TFD + byte-count gen3 + buffers TX_CMD.
 * mgmt = TID 15 (auth/assoc); dados = TID 0 (dados sem QoS e EAPOL). */
struct txq {
  uint8_t* tfd;        /* n x TXQ_TFD_SZ */
  uint8_t* bc;         /* tabela de byte-count (le16 por TFD) */
  uint8_t* buf;        /* n x TXQ_BUF_SZ */
  uint32_t n;          /* TFDs (potencia de 2) */
  uint32_t qid;        /* 0 = ainda nao alocada */
  uint32_t wp;         /* write_ptr (mod 65536) */
  uint32_t sent, done; /* enfileirados e respondidos pelo firmware */
  uint32_t ok, fail;   /* respostas com ACK e sem */
  uint32_t fail_run, ok_run;
  uint32_t full;       /* envios recusados por fila cheia */
  uint32_t last_status;
  uint32_t stuck_at;   /* desde quando a fila esta cheia (ms; 0 = nao esta) */
  uint8_t tid;
};
static struct txq txq_mgmt, txq_data;
static void txq_reset(struct txq* q) {
  q->qid = 0;
  q->wp = 0;
  q->sent = q->done = q->ok = q->fail = 0;
  q->fail_run = q->ok_run = q->full = 0;
  q->last_status = 0;
  q->stuck_at = 0;
}
static uint8_t* rx_free;     /* RXQ_N x iwl_rx_transfer_desc (16) */
static uint8_t* rx_used;     /* RXQ_N x iwl_rx_completion_desc (32) */
static uint8_t* rb_stts;     /* __le16 closed_rb_num */
static uint8_t* rb[RXQ_N];
static uint32_t rx_read, rx_write;

static uint32_t log2u(uint32_t n) { uint32_t r = 0; while (n > 1) { n >>= 1; r++; } return r; }

static int rings_alloc(void) {
  uint32_t i;
  if (!cmd_tfd) {
    cmd_tfd = dma_alloc(CMDQ_N * 256u, 4096);
    cmd_buf = dma_alloc(CMDQ_N * CMD_BUF, 4096);
    rx_free = dma_alloc(RXQ_N * 16u, 4096);
    rx_used = dma_alloc(RXQ_N * 32u, 4096);
    rb_stts = dma_alloc(64, 64);
    prph_info = dma_alloc(4096, 4096);
    scratch = dma_alloc(4096, 4096);
    ctxt = dma_alloc(4096, 4096);
    if (!cmd_tfd || !cmd_buf || !rx_free || !rx_used || !rb_stts || !prph_info || !scratch || !ctxt)
      return fail("sem memoria para os aneis");
    for (i = 0; i < RXQ_N; i++)
      if (!(rb[i] = dma_alloc(RB_SIZE, 4096))) return fail("sem memoria para os buffers de RX");
  }
  bzero(cmd_tfd, CMDQ_N * 256u);
  bzero(rx_used, RXQ_N * 32u);
  bzero(rb_stts, 64);
  bzero(prph_info, 4096);
  cmd_wp = 0;
  txq_reset(&txq_mgmt);
  txq_reset(&txq_data);
  /* RX livre: rbid = indice + 1 (0 e invalido); deixa 8 de folga para o
   * ponteiro de escrita (multiplo de 8) nao dar a volta. */
  for (i = 0; i < RXQ_N; i++) {
    uint8_t* d = rx_free + i * 16u;
    bzero(d, 16);
    put16(d, i + 1u);
    put64(d + 8, pa(rb[i]));
  }
  rx_read = 0;
  rx_write = RXQ_N - 8u;
  return 0;
}

/* Copia cada secao do firmware para DMA propria (iwl_pcie_init_fw_sec),
 * uma vez so: sec_pa[0] = lmac, [1] = umac, [2] = paginacao. */
static uint64_t sec_pa[3][64];
static int sec_cnt[3] = { -1, -1, -1 };
static int fw_sections(void) {
  int i, lmac = 0, umac = 0, pg = 0, k;
  if (sec_cnt[0] >= 0) return 0;
  for (i = 0; i < nsec && secs[i].off != 0xFFFFCCCCu; i++) lmac++;
  for (i = lmac + 1; i < nsec && secs[i].off != 0xAAAABBBBu; i++) umac++;
  for (i = lmac + umac + 2; i < nsec; i++) pg++;
  ilog_hex("[iwl] secoes lmac/umac/paginacao ", ((uint32_t)lmac << 16) | ((uint32_t)umac << 8) | (uint32_t)pg);
  if (lmac > 64 || umac > 64 || pg > 64 || !lmac || !umac) return fail("secoes do firmware fora do esperado");
  for (k = 0; k < 3; k++) {
    int first = k == 0 ? 0 : (k == 1 ? lmac + 1 : lmac + umac + 2);
    int cnt = k == 0 ? lmac : (k == 1 ? umac : pg);
    for (i = 0; i < cnt; i++) {
      const struct sec* s = &secs[first + i];
      uint8_t* m = dma_alloc(s->len, 4096);
      if (!m) return fail("sem memoria para as secoes do firmware");
      bcopy(m, s->data, s->len);
      sec_pa[k][i] = pa(m);
    }
    sec_cnt[k] = cnt;
  }
  return 0;
}

static int ctxt_init(uint32_t scr_dram) {
  int i;
  uint8_t* c;
  uint32_t flags;
  bzero(scratch, 4096);
  bzero(ctxt, 4096);
  /* iwl_prph_scratch: ctrl_cfg (84 bytes) + fseq/step/reserved (48) + dram */
  c = scratch;
  put16(c + 0, r32(CSR_HW_REV) & 0xFFFFu);   /* version.mac_id */
  put16(c + 2, 0);                            /* version.version */
  put16(c + 4, (scr_dram + 1536u) / 4u);     /* version.size (dwords) */
  flags = PRPH_SCRATCH_MTR_MODE | PRPH_MTR_FORMAT_256B | PRPH_SCRATCH_RB_SIZE_4K;
  put32(c + 8, flags);                        /* control.control_flags */
  /* pnvm_cfg em 16, hwm_cfg em 32: zeros */
  put64(c + 48, pa(rx_free));                 /* rbd_cfg.free_rbd_addr */
  if (fw_sections() != 0) return -1;
  /* dram: umac_img[64], lmac_img[64], virtual_img[64] */
  for (i = 0; i < sec_cnt[1]; i++) put64(c + scr_dram + 8u * (uint32_t)i, sec_pa[1][i]);
  for (i = 0; i < sec_cnt[0]; i++) put64(c + scr_dram + 512u + 8u * (uint32_t)i, sec_pa[0][i]);
  for (i = 0; i < sec_cnt[2]; i++) put64(c + scr_dram + 1024u + 8u * (uint32_t)i, sec_pa[2][i]);
  /* iwl_context_info_gen3 */
  c = ctxt;
  /* version e size ficam 0, como no Linux */
  put64(c + 8, pa(prph_info));              /* prph_info_base_addr */
  put64(c + 16, pa(rb_stts));                 /* cr_head_idx_arr_base_addr */
  put64(c + 24, pa(prph_info) + 2048u);       /* tr_tail_idx_arr_base_addr */
  put64(c + 32, pa(prph_info) + 3072u);       /* cr_tail_idx_arr_base_addr */
  /* tr_head_idx_arr em 40, cr/tr_idx_arr_size em 48/50: zeros */
  put64(c + 52, pa(cmd_tfd));                 /* mtr_base_addr */
  put64(c + 60, pa(rx_used));                 /* mcr_base_addr */
  put16(c + 68, log2u(CMDQ_N) - 3u);          /* mtr_size = TFD_QUEUE_CB_SIZE */
  put16(c + 70, log2u(RXQ_N));                /* mcr_size = RX_QUEUE_CB_SIZE */
  /* doorbell/msi (72..79), opt header/footer (80..83), msg_rings_ctrl_flags
   * (84), prph_info_msi_vec (86): zeros */
  put64(c + 88, pa(scratch));                 /* prph_scratch_base_addr */
  put32(c + 96, scr_dram + 1536u);          /* prph_scratch_size */
  if (!iml_dma) iml_dma = dma_alloc(iml_len, 4096);
  if (!iml_dma) return fail("sem memoria para o IML");
  bcopy(iml_dma, iml, iml_len);
  return 0;
}

/* ---------- comandos e RX ---------- */

struct pkt { uint32_t len; uint8_t cmd, group; uint16_t seq; const uint8_t* data; };

static void rx_kick(void) {
  w32(RFH_Q0_FRBDCB_WIDX_TRG, rx_write & ~7u & (RXQ_N - 1u));
}

static int alive_seen, init_done_seen;
static uint32_t alive_status;

/* ---------- scan: redes ouvidas ---------- */

#define MAX_BSS 64
struct bss { uint8_t bssid[6]; char ssid[33]; int ch; int rssi; uint16_t cap; int rsn;
             uint16_t bi; uint8_t dtim;
             uint16_t brates;            /* taxas basicas (rate_bit) */
             char cc[2]; };              /* Country IE (0 = sem) */
static struct bss bss_list[MAX_BSS];
static int n_bss;
static int scan_done, scan_iter, n_mpdu, n_other;
static int auth_seen, auth_status;
static int auth_rx_n;                    /* quadros de auth do AP para nos */
static int assoc_seen;
static uint16_t assoc_status, assoc_aid;
static int deauth_seen;
static uint32_t deauth_reason;

/* Taxa em unidades de 500 kb/s -> bit: 0..3 = CCK 1/2/5.5/11, 4..11 = OFDM
 * 6/9/12/18/24/36/48/54. 0 = nao e taxa (seletor de BSS membership). */
static uint16_t rate_bit(uint32_t r) {
  static const uint8_t tab[12] = { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108 };
  int i;
  for (i = 0; i < 12; i++) if (tab[i] == r) return (uint16_t)(1u << i);
  return 0;
}

/* pad: MFLG2_PAD = 2 B apos o MAC hdr (24) antes do body do beacon/probe. */
static void bss_add(const uint8_t* f, uint32_t n, int rssi, int pad, int ch_rx) {
  const uint8_t* ie;
  uint32_t left, body, fixed;
  struct bss b;
  int i;
  body = 24u + (pad ? 2u : 0u);
  fixed = body + 12u; /* timestamp8 + interval2 + cap2 */
  if (n < fixed) return;
  bzero(&b, sizeof b);
  for (i = 0; i < 6; i++) b.bssid[i] = f[16 + i];
  b.bi = (uint16_t)get16(f + body + 8);
  b.cap = (uint16_t)get16(f + body + 10);
  b.rssi = rssi;
  ie = f + fixed;
  left = n - fixed;
  while (left >= 2 && (uint32_t)ie[1] + 2u <= left) {
    if (ie[0] == 0 && ie[1] <= 32) {
      for (i = 0; i < ie[1]; i++) b.ssid[i] = (char)((ie[2 + i] >= 0x20 && ie[2 + i] < 0x7F) ? ie[2 + i] : '?');
      b.ssid[ie[1]] = 0;
    } else if (ie[0] == 3 && ie[1] >= 1) {
      b.ch = ie[2];
    } else if (ie[0] == 61 && ie[1] >= 1) {  /* HT Operation: canal primario */
      if (!b.ch) b.ch = ie[2];
    } else if (ie[0] == 48) {
      b.rsn = 1;
    } else if (ie[0] == 5 && ie[1] >= 2) {   /* TIM: count, period */
      b.dtim = ie[3];
    } else if (ie[0] == 1 || ie[0] == 50) {  /* taxas; bit 7 = basica */
      for (i = 0; i < ie[1]; i++)
        if (ie[2 + i] & 0x80u) b.brates |= rate_bit(ie[2 + i] & 0x7Fu);
    } else if (ie[0] == 7 && ie[1] >= 2) {   /* Country: "BR" + ambiente */
      b.cc[0] = (char)ie[2];
      b.cc[1] = (char)ie[3];
    }
    left -= (uint32_t)ie[1] + 2u;
    ie += ie[1] + 2;
  }
  /* beacon de 5 GHz sem DS nem HT Operation: canal em que o radio ouviu */
  if (!b.ch) b.ch = ch_rx;
  for (i = 0; i < n_bss; i++) {
    int k, same = 1;
    for (k = 0; k < 6; k++) if (bss_list[i].bssid[k] != b.bssid[k]) same = 0;
    if (same) {
      if (rssi > bss_list[i].rssi) bss_list[i].rssi = rssi;
      return;
    }
  }
  if (n_bss < MAX_BSS) bss_list[n_bss++] = b;
}

/* ---------- conexao: estado que o RX usa (auth/assoc, WPA2, dados) ---------- */

static uint8_t ap_bssid[6];
static uint16_t ap_bi;                   /* beacon interval (TU) do AP */
static uint8_t ap_dtim;                  /* DTIM period do AP (TIM IE) */
static uint16_t ap_cap;                  /* capability do beacon do AP */
static uint16_t ap_brates;               /* taxas basicas do AP (rate_bit) */
static char ap_cc[3];                    /* pais do Country IE do AP ("" = sem) */
static struct wpa_sm iwl_sm;
/* 0 = parado; 1 = auth/assoc; 2 = associado, handshake WPA2; 3 = no ar */
static int conn_stage;
static int keys_ready;                   /* PTK instalada: dados cifrados (CCMP) */
static int eapol_hold;                   /* segura o EAPOL ate os comandos pos-assoc */
static uint8_t eapol_held[600];
static int eapol_held_len, eapol_held_clear;
static int link_dead;                    /* o AP desconectou ou o firmware parou */
static uint32_t link_reason;
static uint16_t tx_seq;                  /* sequencia 802.11 (mgmt e dados sem QoS) */
static uint32_t rx_last_sc[17];          /* ultimo seq-ctl por TID (16 = sem QoS) */
static uint64_t rx_pn_uni[17], rx_pn_grp;  /* menor PN CCMP ainda aceito (anti-replay) */
static uint32_t rx_trim;                 /* bytes que sobram depois do MIC */
static int rx_trim_ok;
static uint32_t n_ap_bcn;                /* beacons do nosso AP */
static uint32_t ap_heard_ms;             /* ultimo quadro do AP (net_ms) */
static uint32_t rx_data_n, rx_ucast, rx_eapol, rx_bad, rx_nokey, rx_dup, rx_replay;
static uint32_t rx_eth, rx_eth_drop, rx_unsup, rx_clear;
static uint32_t tx_data_n, tx_data_fail;
static uint32_t data_rate_idx = 4;       /* OFDM: 0 = 6M ... 4 = 24M ... 7 = 54M */
static uint32_t n_txresp, tx_last_status;
static int sp_started;                   /* SESSION_PROTECTION_NOTIF start=1 */
static uint32_t chub_mcc;                /* MCC_CHUB_UPDATE: pais que o firmware achou */
static uint32_t chub_src;                /* ... e a fonte (iwl_mcc_source) */
static int n_mpdu_drop;

/* Ethernet ja decifrada esperando a pilha (net_link.rx). */
#define ETHQ_N   64u
#define ETH_MAX  1600u
static uint8_t* ethq;                    /* ETHQ_N x ETH_MAX */
static uint16_t ethq_len[ETHQ_N];
static uint32_t ethq_h, ethq_t;          /* contadores livres; indice = & (N-1) */
static uint8_t rxf[2400];
static const uint8_t llc_snap[6] = { 0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00 };

static int tx_eapol(const uint8_t* body, int n, int clear);

static int mac_eq(const uint8_t* a, const uint8_t* b) {
  int i;
  for (i = 0; i < 6; i++) if (a[i] != b[i]) return 0;
  return 1;
}

/* p = LLC/SNAP (6) + ethertype (2) + dados; vira Ethernet II na fila. */
static void ethq_push(const uint8_t* da, const uint8_t* sa, const uint8_t* p, int plen) {
  uint32_t slot = ethq_h & (ETHQ_N - 1u);
  uint8_t* e;
  int k, n = 14 + plen - 8;
  if (!ethq || plen < 8 || n > (int)ETH_MAX || ethq_h - ethq_t >= ETHQ_N) {
    rx_eth_drop++;
    return;
  }
  e = ethq + slot * ETH_MAX;
  for (k = 0; k < 6; k++) {
    e[k] = da[k];
    e[6 + k] = sa[k];
  }
  e[12] = p[6];
  e[13] = p[7];
  bcopy(e + 14, p + 8, (uint32_t)(plen - 8));
  ethq_len[slot] = (uint16_t)n;
  ethq_h++;
  rx_eth++;
}

/* EAPOL-Key do AP (sem 802.11 nem LLC): handshake de 4 vias e de grupo. */
static void eapol_in(const uint8_t* e, int n, int clear) {
  static uint8_t out[600];
  uint32_t info = n >= 7 ? (((uint32_t)e[5] << 8) | e[6]) : 0;
  int r;
  if (eapol_hold) {
    /* Linux so responde depois do MAC marcado "associado" no firmware;
     * guarda a msg 1/4 que chegou no meio dos comandos pos-assoc. */
    if (n > 0 && n <= (int)sizeof eapol_held) {
      bcopy(eapol_held, e, (uint32_t)n);
      eapol_held_len = n;
      eapol_held_clear = clear;
    }
    return;
  }
  r = wpa_eapol_rx(&iwl_sm, e, n, out, (int)sizeof out);
  rx_eapol++;
  ilog_hex("[iwl] EAPOL do AP: info ", info);
  ilog_hex("[iwl] EAPOL do AP: bytes ", (uint32_t)n);
  if (r < 0) {
    ilog("[iwl] EAPOL recusado (MIC errado = senha errada, ou replay)\n");
    return;
  }
  if (info & 0x0100u) rx_pn_grp = 0;      /* msg 3/4 ou de grupo: GTK novo */
  if (r > 0) {
    /* a resposta sai como o pedido chegou: em claro no handshake de 4
     * vias (e numa msg 3/4 repetida), cifrada na troca da chave de grupo */
    int rc = tx_eapol(out, r, clear);
    ilog(rc == 0 ? "[iwl] EAPOL respondido\n" : "[iwl] EAPOL: a resposta NAO saiu (fila de TX)\n");
  }
  if (iwl_sm.state >= WPA_PTK_DONE && !keys_ready) {
    keys_ready = 1;                       /* a msg 4/4 ja saiu em claro */
    ilog("[iwl] WPA2: chaves instaladas\n");
  }
}

/* Quadro de dados (modelo: rx_frame do wifi.c). f = cabecalho 802.11;
 * mlen = bytes do MPDU, com os 2 de pad depois do cabecalho quando pad;
 * crc = bytes de MIC/CRC que o descritor diz que sobraram no fim. Sem
 * chave no firmware os dados chegam cifrados: CCMP aqui, como no swcrypto
 * do Linux. EAPOL vai para o handshake; o resto vira Ethernet na fila. */
static void rx_data_frame(const uint8_t* f, uint32_t mlen, int pad, uint32_t crc, uint32_t status) {
  uint32_t hl, body, blen, tid = 16u;
  const uint8_t* p;
  int plen, group;
  if (conn_stage < 1 || mlen < 24u) return;
  if ((f[1] & 3u) != 2u || !mac_eq(f + 10, ap_bssid)) return;   /* FromDS, do nosso AP */
  group = f[4] & 1;
  if (!group && !mac_eq(f + 4, mac)) return;
  ap_heard_ms = net_ms();
  if (f[0] & 0x40u) return;                                     /* Null: sem dados */
  if (mac_eq(f + 16, mac)) return;                              /* nosso broadcast voltando */
  hl = 24;
  if (f[0] & 0x80u) {
    hl += 2;
    if (f[1] & 0x80u) hl += 4;
    tid = f[24] & 0x0Fu;
  }
  body = hl + (pad ? 2u : 0u);
  if (mlen <= body) return;
  /* fragmento ou A-MSDU: so com QoS/HT, que a associacao nao pede */
  if ((f[1] & 0x04u) || (f[22] & 0x0Fu) || ((f[0] & 0x80u) && (f[24] & 0x80u))) {
    rx_unsup++;
    return;
  }
  blen = mlen - body;
  if (hl + blen > sizeof rxf) return;
  if (!group) {
    uint32_t sc = get16(f + 22);
    if ((f[1] & 0x08u) && rx_last_sc[tid] == sc) {              /* Retry repetido */
      rx_dup++;
      return;
    }
    rx_last_sc[tid] = sc;
    rx_ucast++;
  }
  rx_data_n++;
  if (rx_data_n <= 4u) {
    ilog_hex("[iwl] dados do AP: fc ", (uint32_t)f[0] | ((uint32_t)f[1] << 8));
    ilog_hex("[iwl] dados do AP: bytes | pad<<16 | sobra<<24 ", blen | ((uint32_t)pad << 16) | (crc << 24));
  }
  bcopy(rxf, f, hl);
  bcopy(rxf + hl, f + body, blen);
  if (rxf[1] & 0x40u) {
    static const uint8_t more[4] = { 0, 4, 8, 12 };
    const uint8_t* key = group ? iwl_sm.gtk : iwl_sm.ptk + 32;
    uint64_t pn = 0;
    uint64_t* last = group ? &rx_pn_grp : &rx_pn_uni[tid];
    uint32_t cand[6];
    int nc = 0, t, ok = 0;
    if (!keys_ready || (group && !iwl_sm.gtk_len)) {
      rx_nokey++;
      return;
    }
    /* Quantos bytes sobram depois do MIC: primeiro o que o descritor diz
     * (como o Linux), depois o que ja funcionou; enquanto nenhum quadro
     * decifrou, tenta tambem 0/4/8/12 e guarda o que der certo. */
    cand[nc++] = crc;
    if (rx_trim_ok && rx_trim != crc) cand[nc++] = rx_trim;
    if (!rx_trim_ok)
      for (t = 0; t < 4; t++) if (more[t] != crc) cand[nc++] = more[t];
    plen = 0;
    for (t = 0; t < nc && !ok; t++) {
      uint32_t trim = cand[t];
      if (blen < 16u + 8u + trim) continue;
      if (t > 0) bcopy(rxf + hl, f + body, blen);               /* o decrypt estraga rxf */
      plen = (int)(blen - 16u - trim);
      if (wpa_ccmp_decrypt(key, rxf, (int)hl, plen, &pn) == 0) {
        ok = 1;
        if (!rx_trim_ok || trim != rx_trim) {
          ilog_hex("[iwl] CCMP rx ok; bytes de sobra no fim ", trim);
          ilog_hex("[iwl] CCMP rx ok; o descritor dizia ", crc);
        }
        rx_trim = trim;
        rx_trim_ok = 1;
      }
    }
    if (!ok) {
      rx_bad++;
      if (rx_bad <= 4u) {
        ilog_hex("[iwl] CCMP rx: MIC errado, bytes ", blen);
        ilog_hex("[iwl] CCMP rx: status do MPDU ", status);
        ilog_hex("[iwl] CCMP rx: fc/grupo ", (uint32_t)f[0] | ((uint32_t)f[1] << 8) | ((uint32_t)group << 16));
      }
      return;
    }
    if (pn < *last) {                     /* *last = menor PN ainda aceito */
      rx_replay++;
      return;
    }
    *last = pn + 1u;
    p = rxf + hl + 8;
  } else {
    p = rxf + hl;
    plen = (int)blen;
  }
  if (plen < 8 || p[0] != 0xAA || p[1] != 0xAA || p[2] != 0x03) return;
  if (p[6] == 0x88 && p[7] == 0x8E) {
    eapol_in(p + 8, plen - 8, (rxf[1] & 0x40u) ? 0 : 1);
    return;
  }
  if (!(rxf[1] & 0x40u)) {                                      /* dado em claro numa rede WPA2 */
    rx_clear++;
    return;
  }
  ethq_push(rxf + 4, rxf + 16, p, plen);
}

/* AX203 (= familia AX210): iwl_rx_mpdu_desc com uniao v3 = 64 B.
 * Linux: frame comeca apos o descritor; nao usar (len - mlen) — padding
 * no fim deslocava o FC e o porte via 2 MPDU sem achar beacon. */
#define IWL_RX_MPDU_DESC_SIZE_V3  64u
#define IWL_RX_MPDU_MFLG2_PAD     0x20u
#define IWL_RX_MPDU_STATUS_CRC_OK 0x1u

static void on_mpdu(const struct pkt* p) {
  uint32_t mlen, status, crc, flen, body, sub;
  const uint8_t* f;
  int rssi = 0, pad = 0;
  n_mpdu++;
  if (p->len < IWL_RX_MPDU_DESC_SIZE_V3 + 24u) {
    n_mpdu_drop++;
    return;
  }
  mlen = get16(p->data);
  if (mlen < 24u || mlen + IWL_RX_MPDU_DESC_SIZE_V3 > p->len) {
    n_mpdu_drop++;
    if (n_mpdu <= 4) {
      ilog_hex("[iwl] MPDU drop mlen ", mlen);
      ilog_hex("[iwl] MPDU drop plen ", p->len);
    }
    return;
  }
  status = get32(p->data + 12);
  if (!(status & IWL_RX_MPDU_STATUS_CRC_OK)) {
    n_mpdu_drop++;
    return;
  }
  pad = (p->data[3] & IWL_RX_MPDU_MFLG2_PAD) ? 1 : 0;
  /* mac_flags1 bits 4..7: MIC/CRC que sobrou no fim do MPDU, em palavras
   * de 2 B (iwl_mvm_create_skb do Linux tira esses bytes do tamanho). */
  crc = ((uint32_t)(p->data[2] >> 4) & 0xFu) * 2u;
  f = p->data + IWL_RX_MPDU_DESC_SIZE_V3;
  /* v3: energy_a/b em +40/+41 — magnitude em dB (Linux: sem sinal) */
  {
    int ea = p->data[40], eb = p->data[41];
    int e = ea && (!eb || ea < eb) ? ea : eb;
    if (e) rssi = -e;
  }
  if (n_mpdu <= 4) {
    ilog_hex("[iwl] MPDU mlen ", mlen);
    ilog_hex("[iwl] MPDU fc ", (uint32_t)f[0] | ((uint32_t)f[1] << 8));
    ilog_hex("[iwl] MPDU status ", status);
    ilog_hex("[iwl] MPDU flags1/2 (pad = 0x2000) ", (uint32_t)p->data[2] | ((uint32_t)p->data[3] << 8));
  }
  if ((f[0] & 0x0Cu) == 0x08u) {                 /* dados */
    rx_data_frame(f, mlen, pad, crc, status);
    return;
  }
  if ((f[0] & 0x0Cu) != 0x00u) return;           /* controle */
  flen = mlen > crc + 24u ? mlen - crc : mlen;
  body = 24u + (pad ? 2u : 0u);
  sub = f[0] & 0xFCu;
  if (mac_eq(f + 10, ap_bssid)) ap_heard_ms = net_ms();
  if (sub == 0x80u || sub == 0x50u) {            /* beacon / probe response */
    bss_add(f, flen, rssi, pad, p->data[42]);
    if (sub == 0x80u && mac_eq(f + 16, ap_bssid)) n_ap_bcn++;
  } else if (sub == 0xB0u && flen >= body + 6u && mac_eq(f + 4, mac) && mac_eq(f + 10, ap_bssid)) {
    /* auth: algoritmo(2), numero da transacao(2), status(2) */
    uint32_t seq = get16(f + body + 2), st = get16(f + body + 4);
    auth_rx_n++;
    if (auth_rx_n <= 4) {
      ilog_hex("[iwl] auth do AP: transacao ", seq);
      ilog_hex("[iwl] auth do AP: status ", st);
    }
    if (seq == 2u) {
      auth_seen = 1;
      auth_status = (int)st;
    }
  } else if ((sub == 0x10u || sub == 0x30u) && flen >= body + 6u && mac_eq(f + 4, mac) &&
             mac_eq(f + 10, ap_bssid)) {
    /* (re)assoc response: capability(2), status(2), AID(2) */
    assoc_seen = 1;
    assoc_status = (uint16_t)get16(f + body + 2);
    assoc_aid = (uint16_t)(get16(f + body + 4) & 0x3FFFu);
  } else if ((sub == 0xC0u || sub == 0xA0u) && flen >= body + 2u && mac_eq(f + 10, ap_bssid) &&
             (mac_eq(f + 4, mac) || (f[4] & 1u))) {
    uint32_t why = get16(f + body);
    deauth_seen = 1;
    deauth_reason = why;
    if (conn_stage >= 1) {
      ilog(sub == 0xC0u ? "[iwl] deauth do AP, motivo " : "[iwl] disassoc do AP, motivo ");
      ilog_hex("", why);
    }
    if (conn_stage >= 2 && !link_dead) {
      link_dead = 1;
      link_reason = why | (sub == 0xC0u ? 0x10000u : 0x20000u);
    }
  }
}

/* Resposta de TX (iwl_mvm_tx_resp v6/v7) de uma fila de dados/mgmt:
 * seq = qid<<8 | indice do TFD. status (agg_tx_status) no offset 40: byte
 * baixo 0x01/0x02 = saiu e o AP confirmou (ACK); 0x8x = falhou (0x82/0x83
 * = sem ACK depois das retentativas). */
static void on_tx_resp(const struct pkt* p) {
  uint32_t st = p->len >= 42u ? get16(p->data + 40) : 0xFFFFu;
  /* tx_queue (le16 no offset 36) e o numero inteiro da fila; no seq so
   * cabem 5 bits dele */
  uint32_t qid = p->len >= 38u ? get16(p->data + 36) : ((p->seq >> 8) & 0x1Fu);
  struct txq* q = (txq_data.qid && qid == txq_data.qid) ? &txq_data : &txq_mgmt;
  int ok = (st & 0xFFu) == 0x01u || (st & 0xFFu) == 0x02u;
  n_txresp++;
  tx_last_status = st;
  if (q->done < q->sent) q->done++;
  q->last_status = st;
  q->stuck_at = 0;
  if (ok) {
    q->ok++;
    q->fail_run = 0;
    q->ok_run++;
  } else {
    q->fail++;
    q->fail_run++;
    q->ok_run = 0;
  }
  if (q == &txq_data) {
    /* Sem TLC a taxa e fixa (do host): cai para a mais baixa quando o AP
     * para de confirmar e volta para 24M depois de uma boa sequencia. */
    if (!ok && q->fail_run == 8u && data_rate_idx != 0) {
      data_rate_idx = 0;
      ilog("[iwl] TX: 8 falhas seguidas, dados na taxa mais baixa\n");
    } else if (ok && q->ok_run == 512u && data_rate_idx == 0) {
      data_rate_idx = 4;
    }
  }
  if (n_txresp <= 12u || (!ok && q->fail <= 16u)) {
    ilog_hex("[iwl] TX resp seq ", p->seq);
    ilog_hex("[iwl] TX resp status ", st);
    if (p->len >= 8u) {
      ilog_hex("[iwl] TX resp frames/bt/rts/retry ", get32(p->data));
      ilog_hex("[iwl] TX resp taxa inicial ", get32(p->data + 4));
    }
  }
}

static void on_pkt(const struct pkt* p) {
  if (p->group == LEGACY_GROUP && p->cmd == UCODE_ALIVE_NTFY) {
    alive_seen = 1;
    alive_status = p->len >= 2 ? get16(p->data) : 0;
    ilog_hex("[iwl] ALIVE status ", alive_status);
    if (p->len >= 8) ilog_hex("[iwl] ALIVE flags/ver ", get32(p->data + 4));
    /* iwl_alive_ntf v5+: lmac_data[2] (48 bytes cada) e umac_data */
    if (p->len >= 112) {
      err_lmac = get32(p->data + 4 + 16);
      err_umac = get32(p->data + 4 + 96 + 8);
      ilog_hex("[iwl] tabela de erro LMAC ", err_lmac);
      ilog_hex("[iwl] tabela de erro UMAC ", err_umac);
    }
  } else if (p->group == LEGACY_GROUP && p->cmd == INIT_COMPLETE_NOTIF) {
    init_done_seen = 1;
    ilog("[iwl] INIT_COMPLETE\n");
  } else if (p->group == LEGACY_GROUP && p->cmd == 0xC1) {
    on_mpdu(p);
  } else if (p->group == LEGACY_GROUP && p->cmd == 0x0F) {          /* SCAN_COMPLETE_UMAC */
    scan_done = 1;
    ilog_hex("[iwl] SCAN_COMPLETE status/ebs ", p->len >= 8 ? get32(p->data + 4) : 0);
  } else if (p->group == LEGACY_GROUP && p->cmd == 0xB5) {          /* SCAN_ITERATION_COMPLETE_UMAC */
    scan_iter++;
  } else if (p->group == MAC_CONF_GROUP && p->cmd == 0xFB) {
    /* SESSION_PROTECTION_NOTIF: mac_link_id, status, start, conf_id */
    uint32_t st = p->len >= 8u ? get32(p->data + 4) : 0, start = p->len >= 12u ? get32(p->data + 8) : 0;
    ilog_hex("[iwl] SESSION_PROTECTION notif status ", st);
    ilog_hex("[iwl] SESSION_PROTECTION notif start ", start);
    if (start) sp_started = 1;
  } else if (p->group == LEGACY_GROUP && p->cmd == TX_CMD && !(p->seq & 0x8000u)) {
    on_tx_resp(p);
  } else if ((p->group == LEGACY_GROUP || p->group == 1) && p->cmd == 0xC9) {
    /* MCC_CHUB_UPDATE_CMD: o firmware deduziu o pais pelos beacons */
    /* iwl_mcc_chub_notif: mcc (le16), source_id, reservado */
    chub_mcc = p->len >= 2u ? get16(p->data) : 0;
    chub_src = p->len >= 3u ? p->data[2] : 0;
    ilog_hex("[iwl] MCC_CHUB_UPDATE (pais que o firmware achou | fonte << 16) ", p->len >= 4u ? get32(p->data) : chub_mcc);
  } else if (n_other < 24 && (p->seq & 0x8000u)) {
    n_other++;
    ilog_hex("[iwl] notificacao (grupo<<8|cmd) ", ((uint32_t)p->group << 8) | p->cmd);
  }
}

/* Le o que chegou no RX. want_seq >= 0: devolve 1 ao achar a resposta com
 * esse numero de sequencia (copiada para resp). -1: so esvazia. -2: modo
 * da pilha de rede — para de consumir quando a fila de Ethernet enche, e o
 * resto fica no anel da placa para a proxima chamada. */
static uint8_t resp[2048];
static uint32_t resp_len;
static int in_rx;
static int rx_poll(int want_seq) {
  uint32_t closed = get16(rb_stts) & 0x0FFFu & (RXQ_N - 1u);
  int found = 0;
  if (in_rx) return 0;
  in_rx = 1;
  while (rx_read != closed) {
    const uint8_t* cd = rx_used + rx_read * 32u;
    uint32_t rbid = get16(cd + 4), off = 0;
    if (want_seq == -2 && ethq_h - ethq_t >= ETHQ_N / 2u) break;
    if (rbid >= 1 && rbid <= RXQ_N) {
      const uint8_t* b = rb[rbid - 1u];
      while (off + 8 <= RB_SIZE) {
        uint32_t lf = get32(b + off), ln;
        struct pkt p;
        if (lf == 0 || lf == 0x55550000u) break;
        ln = lf & 0x3FFFu;
        if (ln < 4 || off + 4 + ln > RB_SIZE) break;
        p.cmd = b[off + 4];
        p.group = b[off + 5];
        p.seq = (uint16_t)get16(b + off + 6);
        p.len = ln - 4u;
        p.data = b + off + 8;
        on_pkt(&p);
        if (want_seq >= 0 && !(p.seq & 0x8000u) && p.seq == (uint32_t)want_seq) {
          resp_len = p.len > sizeof resp ? sizeof resp : p.len;
          bcopy(resp, p.data, resp_len);
          found = 1;
        }
        off += (ln + 4u + 63u) & ~63u;
      }
      /* devolve o buffer ao anel livre */
      {
        uint8_t* d = rx_free + (rx_write & (RXQ_N - 1u)) * 16u;
        bzero(d, 16);
        put16(d, rbid);
        put64(d + 8, pa(rb[rbid - 1u]));
        rx_write++;
      }
    } else {
      ilog_hex("[iwl] rbid invalido ", rbid);
    }
    rx_read = (rx_read + 1u) & (RXQ_N - 1u);
  }
  in_rx = 0;
  rx_kick();
  return found;
}

/* Comando com cabecalho largo pela fila 0; espera a resposta (ms). */
static int send_cmd(uint8_t group, uint8_t cmd, uint8_t ver, const void* data, uint32_t len, uint32_t ms) {
  uint32_t slot = cmd_wp & (CMDQ_N - 1u), seq, t0, spins = 0;
  uint8_t* b = cmd_buf + slot * CMD_BUF;
  uint8_t* tfd = cmd_tfd + slot * 256u;
  if (len + 8u > CMD_BUF) return fail("comando grande demais");
  seq = (0u << 8) | (cmd_wp & 0xFFu);
  b[0] = cmd;
  /* iwl_trans_send_cmd: com cabecalho largo, comando do grupo 0 (legado)
   * vai como grupo 1 (DEF_ID = IWL_ALWAYS_LONG_GROUP); grupo 0 faz o
   * firmware travar (erro 0x20000038 com o id do comando). */
  b[1] = group ? group : 1;
  put16(b + 2, seq);
  put16(b + 4, len);
  b[6] = 0;
  b[7] = ver;
  if (len) bcopy(b + 8, data, len);
  /* iwl_tfh_tfd: num_tbs, tbs[25] {le16 len, le64 addr}, pad */
  bzero(tfd, 256);
  put16(tfd, 1);
  put16(tfd + 2, len + 8u);
  put64(tfd + 4, pa(b));
  __asm__ volatile ("mfence" ::: "memory");
  cmd_wp = (cmd_wp + 1u) & 0xFFFFu;
  w32(HBUS_TARG_WRPTR, cmd_wp | (0u << 16));
  t0 = net_ms();
  for (;;) {
    if (rx_poll((int)seq)) return 0;
    if (r32(CSR_INT) & (CSR_INT_BIT_SW_ERR | CSR_INT_BIT_HW_ERR)) break;
    if (late(t0, &spins, ms)) break;
  }
  ilog_hex("[iwl] sem resposta ao comando (grupo<<8|cmd) ", ((uint32_t)group << 8) | cmd);
  return -1;
}

static void dump_state(void) {
  ilog_hex("[iwl]   CSR_INT ", r32(CSR_INT));
  ilog_hex("[iwl]   FH_INT ", r32(CSR_FH_INT_STATUS));
  ilog_hex("[iwl]   GP_CNTRL ", r32(CSR_GP_CNTRL));
  ilog_hex("[iwl]   RESET ", r32(CSR_RESET));
  ilog_hex("[iwl]   UCODE_DRV_GP1 ", r32(CSR_UCODE_DRV_GP1));
  ilog_hex("[iwl]   IML_RESP (0xCC = IML falhou) ", r32(CSR_IML_RESP_ADDR));
  ilog_hex("[iwl]   boot_stage_mirror ", get32(prph_info));
  ilog_hex("[iwl]   ipc_status_mirror ", get32(prph_info + 4));
  ilog_hex("[iwl]   rb_stts ", get16(rb_stts));
  ilog_hex("[iwl]   UMAC PC ", prph_rd(UREG_UMAC_CURRENT_PC + UMAC_PRPH_OFFSET));
  ilog_hex("[iwl]   LMAC PC ", prph_rd(UREG_LMAC1_CURRENT_PC + UMAC_PRPH_OFFSET));
  ilog_hex("[iwl]   SB_CPU_1_STATUS ", prph_rd(UMAG_SB_CPU_1_STATUS + UMAC_PRPH_OFFSET));
  ilog_hex("[iwl]   SB_CPU_2_STATUS ", prph_rd(UMAG_SB_CPU_2_STATUS + UMAC_PRPH_OFFSET));
  /* tabelas de erro do firmware (iwl_umac_error_event_table e a da LMAC):
   * valid, error_id, blink1/2, ilink1/2, data1..3, ... */
  {
    static const char* nm_u[] = { "valid", "error_id", "blink1", "blink2", "ilink1", "ilink2",
                                  "data1", "data2", "data3", "umac_major", "umac_minor",
                                  "frame_ptr", "stack_ptr", "cmd_header", "nic_isr_pref" };
    static const char* nm_l[] = { "valid", "error_id", "trm_hw0", "trm_hw1", "blink2", "ilink1",
                                  "ilink2", "data1", "data2", "data3", "bcon_time", "tsf_low",
                                  "tsf_hi", "gp1", "gp2" };
    uint32_t t[15];
    int k, w;
    for (k = 0; k < 2; k++) {
      uint32_t a = k ? err_lmac : err_umac;
      if (!a) continue;
      ilog(k ? "[iwl]   erro LMAC:\n" : "[iwl]   erro UMAC:\n");
      mem_rd(a, t, 15);
      for (w = 0; w < 15; w++) {
        char s[40] = "[iwl]     ";
        int i = 10, j = 0;
        const char* n = k ? nm_l[w] : nm_u[w];
        while (n[j] && i < 30) s[i++] = n[j++];
        s[i++] = ' ';
        s[i] = 0;
        ilog_hex(s, t[w]);
      }
    }
  }
}

/* iwl_set_hw_address_from_csr (MAC no OTP/strap do AX210: base 0x380). */
static void read_mac(void) {
  static const uint32_t bases[2] = { 0x380, 0x30 };
  int k;
  for (k = 0; k < 2; k++) {
    int s;
    for (s = 0; s < 2; s++) {
      uint32_t a0 = r32(bases[k] + (s ? 0u : 8u)), a1 = r32(bases[k] + (s ? 4u : 12u));
      uint8_t m[6];
      m[0] = (uint8_t)(a0 >> 24); m[1] = (uint8_t)(a0 >> 16); m[2] = (uint8_t)(a0 >> 8); m[3] = (uint8_t)a0;
      m[4] = (uint8_t)(a1 >> 8); m[5] = (uint8_t)a1;
      ilog(k == 0 ? (s ? "[iwl] MAC (0x380 OTP)   " : "[iwl] MAC (0x380 strap) ")
                  : (s ? "[iwl] MAC (0x30 OTP)    " : "[iwl] MAC (0x30 strap)  "));
      ilog_mac("", m);
      if (!mac[0] && !mac[1] && !mac[2] && !(m[0] & 1u) && (m[0] | m[1] | m[2] | m[3] | m[4] | m[5]) &&
          !(m[0] == 0xFF && m[1] == 0xFF)) {
        int i;
        for (i = 0; i < 6; i++) mac[i] = m[i];
      }
    }
  }
}

const uint8_t* iwl_mac(void) { return mac; }

/* ---------- etapa 1 ---------- */

int iwl_up(void) {
  uint32_t t0, spins = 0, z = 0;
  /* o log comeca em iwl_start: uma nova tentativa (firmware reiniciado)
   * continua no mesmo arquivo */
  phy_ctxt_alive = 0;
  ilog("[iwl] Intel Wi-Fi: etapa 1 (firmware e NVM)\n");
  if (pci_up() != 0) return -1;
  if (!fw_buf && fw_read() != 0) return -1;
  if (fw_parse() != 0) return -1;
  /* bit 27 do GP_CNTRL ligado = radio liberado (iwl_is_rfkill_set) */
  if (!(r32(CSR_GP_CNTRL) & GP_HW_RF_KILL_SW)) ilog("[iwl] aviso: radio desligado pela chave (RF kill)\n");
  /* Build 432: apos UMAC fatal do 431, GP ja vinha 0x08040005 e o ALIVE
   * falhou (0x20100240). Reclaim = D3->D0 (pci_up) + persistence +
   * force_power_gating (22000 integrado) antes das tentativas de layout. */
  if (nic_reclaim() != 0) return -1;
  /* A posicao da tabela das secoes no prph_scratch mudou entre versoes do
   * iwlwifi; tenta as tres conhecidas, com reset completo entre elas. */
  {
    static const uint32_t layouts[3] = { 124u, 108u, 132u };
    int li;
    alive_seen = init_done_seen = 0;
    for (li = 0; li < 3 && !alive_seen; li++) {
      ilog_hex("[iwl] tentativa: tabela das secoes em ", layouts[li]);
      /* desliga interrupcoes, limpa pendencias, stop_master + SW_RESET */
      w32(CSR_INT_MASK, 0);
      w32(CSR_INT, 0xFFFFFFFFu);
      w32(CSR_FH_INT_STATUS, 0xFFFFFFFFu);
      stop_master();
      if (li > 0) {
        w32(CSR_RESET, RESET_FORCE_NMI);
        msleep(1);
      }
      if (sw_reset(1) != 0) return fail("a placa nao ficou pronta depois do reset");
      clear_init_done();
      w32(CSR_UCODE_DRV_GP1_CLR, GP1_SW_BIT_RFKILL);
      w32(CSR_UCODE_DRV_GP1_CLR, GP1_CMD_BLOCKED);
      w32(CSR_INT, 0xFFFFFFFFu);
      if (apm_init() != 0) return fail("o relogio da MAC nao ficou pronto (APM)");
      ilog_hex("[iwl] APM ok, GP_CNTRL ", r32(CSR_GP_CNTRL));
      w32(CSR_INT_COALESCING, 0x40);
      if (rings_alloc() != 0) return -1;
      set32(CSR_MAC_SHADOW_REG_CTRL, 0x800FFFFFu);
      if (ctxt_init(layouts[li]) != 0) return -1;
      rx_kick();
      alive_seen = init_done_seen = 0;
      /* partida: o firmware se carrega sozinho pelo context info */
      w64(CSR_CTXT_INFO_ADDR, pa(ctxt));
      w64(CSR_IML_DATA_ADDR, pa(iml_dma));
      w32(CSR_IML_SIZE_ADDR, iml_len);
      set32(CSR_CTXT_INFO_BOOT_CTRL, CSR_AUTO_FUNC_BOOT_ENA);
      if (prph_wr(UREG_CPU_INIT_RUN + UMAC_PRPH_OFFSET, 1) != 0) return fail("sem acesso a MAC para o CPU_INIT_RUN");
      ilog("[iwl] firmware em partida, esperando o ALIVE\n");
      t0 = net_ms();
      spins = 0;
      while (!alive_seen) {
        rx_poll(-1);
        if (r32(CSR_INT) & (CSR_INT_BIT_SW_ERR | CSR_INT_BIT_HW_ERR)) {
          ilog_hex("[iwl] erro do firmware na partida, ms ", net_ms() - t0);
          break;
        }
        if (late(t0, &spins, 2000)) break;
      }
      if (!alive_seen) {
        dump_state();
        /* Entre layouts: bounce PCI de novo (444 ficou morto apos 1a).
         * Sticky: force_pg + bounce longo (446). */
        if (li + 1 < 3) alive_fail_bounce();
      }
    }
  }
  if (!alive_seen) {
    ilog("[iwl] dica: se ALIVE sticky persistir, cold power-off (desliga da tomada)\n");
    return fail("o firmware nao mandou o ALIVE");
  }
  ilog_hex("[iwl] ALIVE em ms ", net_ms() - t0);
  if (alive_status != IWL_ALIVE_STATUS_OK) { dump_state(); return fail("ALIVE com status ruim"); }
  /* iwl_run_unified_mvm_ucode */
  {
    uint32_t init_flags = IWL_INIT_NVM;
    if (send_cmd(SYSTEM_GROUP, INIT_EXTENDED_CFG_CMD, 0, &init_flags, 4, 500) != 0) {
      dump_state();
      return fail("INIT_EXTENDED_CFG sem resposta");
    }
  }
  if (send_cmd(REGULATORY_NVM_GROUP, NVM_ACCESS_COMPLETE, 0, &z, 4, 500) != 0) {
    dump_state();
    return fail("NVM_ACCESS_COMPLETE sem resposta");
  }
  t0 = net_ms();
  spins = 0;
  while (!init_done_seen) {
    rx_poll(-1);
    if (late(t0, &spins, 2000)) break;
  }
  if (!init_done_seen) { dump_state(); return fail("sem INIT_COMPLETE"); }
  if (send_cmd(REGULATORY_NVM_GROUP, NVM_GET_INFO, 0, &z, 4, 500) != 0) {
    dump_state();
    return fail("NVM_GET_INFO sem resposta");
  }
  ilog_hex("[iwl] NVM resposta bytes ", resp_len);
  if (resp_len >= 20) {
    ilog_hex("[iwl] NVM flags/versao ", get32(resp));
    ilog_hex("[iwl] NVM placa/n_mac ", get32(resp + 4));
    ilog_hex("[iwl] NVM sku MAC ", get32(resp + 8));
    ilog_hex("[iwl] NVM cadeias TX ", get32(resp + 12));
    ilog_hex("[iwl] NVM cadeias RX ", get32(resp + 16));
    if (resp_len >= 24) {
      nvm_lar = get32(resp + 20);
      ilog_hex("[iwl] NVM LAR ", nvm_lar);
    }
  }
  read_mac();
  ilog_mac("[iwl] MAC escolhido ", mac);
  ilog("[iwl] etapa 1 ok: firmware no ar\n");
  return 0;
}

/* ---------- etapa 2: radio e scan passivo (mvm/fw.c iwl_mvm_up, scan.c) ----------
 *
 * IWLSOHR.BIN (so-a0-hr-b0-89) CMD_VERSIONS: PHY_CONTEXT 0x08/grp1 = ver 4;
 * SCAN_CFG 0x0C/grp1 = ver 5; SCAN_REQ 0x0D/grp1 = ver 17
 * (build 439: adwell-v2 0x714 → UMAC 0x201002FD data2=0x794=sizeof v17);
 * MAC_CONFIG 0x08/grp3 = ver 2; LINK_CONFIG 0x09/grp3 = ver 2.
 * CAPA MLD_API_SUPPORT (bit 110) ligada: MAC_CONTEXT legado 0x28 NAO esta
 * no CMD_VERSIONS do grupo longo; build 436 assertou 0x201002FF nele apos
 * PHY ok. Antes do scan: TX_ANT, POWER_TABLE, MCC, PHY, MAC_CONFIG, LINK. */

#define PHY_BAND_5               0
#define PHY_BAND_24              1
#define IWL_LMAC_24G_INDEX       0
#define IWL_LMAC_5G_INDEX        1
#define FW_CTXT_ACTION_ADD       1
#define FW_CTXT_ACTION_MODIFY    2
#define FW_CTXT_INVALID          0xFFFFFFFFu
#define FW_MAC_TYPE_BSS_STA      5
#define MAC_CFG_FILTER_ACCEPT_CONTROL_AND_MGMT  (1u << 1)
#define MAC_CFG_FILTER_ACCEPT_GRP               (1u << 2)
#define MAC_CFG_FILTER_ACCEPT_BEACON            (1u << 3)
#define LINK_CONTEXT_MODIFY_ACTIVE              (1u << 0)
#define LINK_CONTEXT_MODIFY_RATES_INFO          (1u << 1)
#define LINK_CONTEXT_MODIFY_PROTECT_FLAGS       (1u << 2)
#define LINK_CONTEXT_MODIFY_QOS_PARAMS          (1u << 3)
#define LINK_CONTEXT_MODIFY_BEACON_TIMING       (1u << 4)
#define IWL_PHY_CONTEXT_CMD_VER  4u      /* CMD_VERSIONS deste IWLSOHR.BIN */
#define IWL_MAC_CONFIG_CMD_VER   2u
#define IWL_LINK_CONFIG_CMD_VER  2u
#define IWL_SCAN_CFG_CMD_VER     5u
#define IWL_SCAN_REQ_CMD_VER     17u     /* CMD_VERSIONS; sizeof v17 = 0x794 */
#define IWL_MAC_CONFIG_SIZE      52u     /* iwl_mac_config_cmd_v3 */
#define IWL_LINK_CONFIG_SIZE     208u    /* sizeof(iwl_link_config_cmd) Linux */
#define IWL_SCAN_N_CHANNELS      67u     /* SCAN_MAX_NUM_CHANS_V3 */
#define IWL_SCAN_CHAN_CFG_SIZE   8u
#define IWL_SCAN_REQ_V17_SIZE    1940u   /* sizeof(iwl_scan_req_umac_v17) */
/* Offsets em iwl_scan_req_umac_v17 (uid+ooc + params_v17). */
#define IWL_SCAN_V17_GEN         8u
#define IWL_SCAN_V17_CHAN        44u     /* apos general_params_v11 (36 B) */
#define IWL_SCAN_V17_CHAN_CFG    48u     /* apos flags/count/n_aps[2] */
#define IWL_SCAN_V17_PERIODIC    584u    /* apos 67 canais */
#define IWL_SCAN_V17_PROBE       596u    /* apos periodic_params_v1 (12 B) */
/* general_params flags = IWL_UMAC_SCAN_GEN_FLAGS_V2_* (v12+) */
#define IWL_UMAC_SCAN_GEN_FLAGS_V2_PASS_ALL           (1u << 1)
#define IWL_UMAC_SCAN_GEN_FLAGS_V2_NTFY_ITER_COMPLETE (1u << 2)
#define IWL_UMAC_SCAN_GEN_FLAGS_V2_ADAPTIVE_DWELL     (1u << 7)
#define IWL_UMAC_SCAN_GEN_FLAGS_V2_FORCE_PASSIVE      (1u << 11)
#define IWL_UMAC_SCAN_GEN_FLAGS2_ALLOW_CHNL_REORDER   (1u << 1)
#define IWL_CHAN_CFG_FLAGS_BAND_POS                   30u

static uint8_t scmd[2048];
static uint8_t scan_ch = 52;             /* default = WIFI.CFG atual (5 GHz DFS) */
static uint8_t scan_band = PHY_BAND_5;
static uint8_t scan_ch_src;              /* 0=def 1=WIFI.CFG 2=IWLCH.TXT */
static uint8_t scan_chs[40];             /* multi-canal UMAC */
static int scan_nch;
static struct wifi_cfg iwl_nets[WIFI_CFG_MAX];
static int iwl_nets_n;
static struct wifi_cfg iwl_cfg;          /* rede escolhida (como cfg no Realtek) */
static int iwl_matched = -1;
static uint8_t iwl_pmk[32];
#define IWL_AP_STA_ID            0u
/* Regulatorio: pais pedido ao firmware ("00" = nenhum) e o que ele devolveu
 * para cada canal (NVM_CHANNEL_*: bit 0 valido, bit 3 ativo, bit 4
 * radar/DFS). */
#define MCC_SOURCE_BIOS          2u
#define MCC_SOURCE_GET_CURRENT   0x10u
static char mcc_want[3] = "00";
static uint32_t reg_flags[128];
static uint32_t reg_n;
static int mcc_zz_sent;                  /* o MCC "ZZ" entrou nesta tentativa */

/* Passos que o Linux faz mas que nao sao indispensaveis para trocar
 * quadros. Se um deles derrubar o firmware, iwl_start sobe a placa de novo
 * e segue sem ele, no mesmo boot e no mesmo log. */
#define OPT_RLC         (1u << 0)
#define OPT_SESSION     (1u << 1)
#define OPT_SESSION2    (1u << 2)
#define OPT_DATA_TXQ    (1u << 3)
#define OPT_STA_ASSOC   (1u << 4)
#define OPT_MAC_ASSOC   (1u << 5)
#define OPT_MCAST       (1u << 6)
#define OPT_TX_HOST     (1u << 7)
#define OPT_WIDE_SCAN   (1u << 8)
#define OPT_MCC_ZZ      (1u << 9)
#define OPT_MCC_CC      (1u << 10)
#define OPT_MCC_CHUB    (1u << 11)
static uint32_t opt_skip;                /* passos desligados */
static uint32_t opt_hit;                 /* o que derrubou o firmware nesta tentativa */

static uint32_t valid_tx_ant(void) {
  uint32_t a = (fw_phy_cfg >> 16) & 0xFu;
  return a ? a : 0x3u;
}
static uint32_t valid_rx_ant(void) {
  uint32_t a = (fw_phy_cfg >> 20) & 0xFu;
  return a ? a : 0x3u;
}
static uint32_t id_color(uint32_t id, uint32_t color) {
  return (id & 0xFFu) | ((color & 0xFFu) << 8);
}

static uint8_t band_of_channel(int ch) {
  return (ch >= 1 && ch <= 14) ? PHY_BAND_24 : PHY_BAND_5;
}

/* Uma linha com o numero do canal (ex. "36\n"); ignora comentario #. */
static int read_iwlch_file(const char* path) {
  char buf[64];
  int n, i = 0, ch = 0;
  n = file_load(path, buf, (int)sizeof buf - 1);
  if (n <= 0) return 0;
  buf[n] = 0;
  while (buf[i] == ' ' || buf[i] == '\t' || buf[i] == '\r' || buf[i] == '\n') i++;
  if (buf[i] == '#' || buf[i] == 0) return 0;
  while (buf[i] >= '0' && buf[i] <= '9') {
    ch = ch * 10 + (buf[i] - '0');
    i++;
    if (ch > 255) return 0;
  }
  return ch;
}

/* Build 447: DFS permitido no scan apos MCC/LAR (Wasem em ch52).
 * Removido remap DFS->36 (guard 0x20103403 do 433) — bloqueava UNII-2A. */
static void scan_add_ch(int ch) {
  int i;
  if (ch < 1 || ch > 196 || scan_nch >= (int)sizeof scan_chs) return;
  for (i = 0; i < scan_nch; i++) if (scan_chs[i] == (uint8_t)ch) return;
  scan_chs[scan_nch++] = (uint8_t)ch;
}

/* Multi-canal: WIFI.CFG + IWLCH + UNII-1 + UNII-2A DFS 52-64 (Wasem). */
static void load_scan_channels(void) {
  static const char* cfg_paths[] = {
    "D:\\NET\\WIFI.CFG", "U:\\NET\\WIFI.CFG", "U:\\SODOS\\NET\\WIFI.CFG", 0
  };
  static const char* ch_paths[] = {
    "D:\\NET\\IWLCH.TXT", "U:\\NET\\IWLCH.TXT", 0
  };
  static const uint8_t unii1[] = { 36, 40, 44, 48 };
  static const uint8_t unii2a[] = { 52, 56, 60, 64 };
  int i;
  scan_nch = 0;
  scan_ch_src = 0;
  iwl_nets_n = 0;

  for (i = 0; cfg_paths[i]; i++) {
    int n;
    if (file_size(cfg_paths[i]) < 0) continue;
    n = wifi_cfg_load(cfg_paths[i], iwl_nets, WIFI_CFG_MAX);
    if (n <= 0) continue;
    iwl_nets_n = n;
    ilog("[iwl] WIFI.CFG ");
    ilog(cfg_paths[i]);
    ilog("\n");
    break;
  }
  for (i = 0; i < iwl_nets_n; i++) {
    int ch = iwl_nets[i].channel ? iwl_nets[i].channel : WIFI_DEF_CHANNEL;
    ilog("[iwl] WIFI.CFG ssid ");
    ilog(iwl_nets[i].ssid);
    ilog("\n");
    if (iwl_nets[i].channel)
      ilog_hex("[iwl] WIFI.CFG channel ", (uint32_t)iwl_nets[i].channel);
    scan_add_ch(ch);
    scan_ch_src = 1;
  }
  for (i = 0; ch_paths[i]; i++) {
    int v;
    if (file_size(ch_paths[i]) < 0) continue;
    v = read_iwlch_file(ch_paths[i]);
    if (v <= 0) continue;
    scan_add_ch(v);
    if (!scan_ch_src) scan_ch_src = 2;
    ilog("[iwl] IWLCH.TXT ");
    ilog(ch_paths[i]);
    ilog("\n");
    break;
  }
  for (i = 0; i < (int)sizeof unii1; i++) scan_add_ch(unii1[i]);
  for (i = 0; i < (int)sizeof unii2a; i++) scan_add_ch(unii2a[i]);
  if (!scan_nch) scan_add_ch(36);
  scan_ch = scan_chs[0];
  scan_band = band_of_channel(scan_ch);
  ilog("[iwl] scan inclui UNII-1 + DFS 52-64 (pos-MCC/LAR)\n");
  ilog_hex("[iwl] scan N canais ", (uint32_t)scan_nch);
  for (i = 0; i < scan_nch; i++) ilog_hex("[iwl]   canal ", (uint32_t)scan_chs[i]);
}

static int ssid_eq(const char* a, const char* b) {
  int i;
  for (i = 0; a[i] || b[i]; i++) if (a[i] != b[i]) return 0;
  return 1;
}

/* Como Realtek: BSSID do CFG primeiro, depois SSID. */
static int match_wifi_cfg(void) {
  int i, k, j;
  iwl_matched = -1;
  for (i = 0; i < iwl_nets_n; i++) {
    if (!iwl_nets[i].has_bssid) continue;
    for (k = 0; k < n_bss; k++) {
      int same = 1;
      for (j = 0; j < 6; j++)
        if (bss_list[k].bssid[j] != iwl_nets[i].bssid[j]) same = 0;
      if (!same) continue;
      if (!bss_list[k].ssid[0]) {
        for (j = 0; j < iwl_nets[i].ssid_len && j < 32; j++)
          bss_list[k].ssid[j] = iwl_nets[i].ssid[j];
        bss_list[k].ssid[j] = 0;
      }
      iwl_matched = i;
      iwl_cfg = iwl_nets[i];
      for (j = 0; j < 6; j++) ap_bssid[j] = bss_list[k].bssid[j];
      ap_bi = bss_list[k].bi;
      ap_dtim = bss_list[k].dtim;
      ap_cap = bss_list[k].cap;
      ap_brates = bss_list[k].brates;
      ap_cc[0] = bss_list[k].cc[0];
      ap_cc[1] = bss_list[k].cc[1];
      ap_cc[2] = 0;
      if (bss_list[k].ch > 0) {
        scan_ch = (uint8_t)bss_list[k].ch;
        scan_band = band_of_channel(scan_ch);
      }
      return i;
    }
  }
  for (i = 0; i < iwl_nets_n; i++) {
    for (k = 0; k < n_bss; k++) {
      if (!bss_list[k].ssid[0] || !ssid_eq(bss_list[k].ssid, iwl_nets[i].ssid))
        continue;
      iwl_matched = i;
      iwl_cfg = iwl_nets[i];
      for (j = 0; j < 6; j++) ap_bssid[j] = bss_list[k].bssid[j];
      ap_bi = bss_list[k].bi;
      ap_dtim = bss_list[k].dtim;
      ap_cap = bss_list[k].cap;
      ap_brates = bss_list[k].brates;
      ap_cc[0] = bss_list[k].cc[0];
      ap_cc[1] = bss_list[k].cc[1];
      ap_cc[2] = 0;
      if (!iwl_cfg.has_bssid) {
        for (j = 0; j < 6; j++) iwl_cfg.bssid[j] = ap_bssid[j];
        iwl_cfg.has_bssid = 1;
      }
      if (bss_list[k].ch > 0) {
        scan_ch = (uint8_t)bss_list[k].ch;
        scan_band = band_of_channel(scan_ch);
      }
      return i;
    }
  }
  return -1;
}

/* Sem parse de IWL_UCODE_TLV_CAPA_CDB_SUPPORT: lmac=1 no 5 GHz (builds
 * 433/435) bateu com UMAC data2=1 + 0x20103403 ate no canal 36. Linux so
 * usa LMAC_5G se a capa CDB existir; default seguro = LMAC 0. */
static uint32_t phy_lmac_id(void) {
  (void)scan_band;
  return IWL_LMAC_24G_INDEX;
}

/* MCC_UPDATE_CMD (iwl_mcc_update_cmd, 28 B): mcc = alpha2[0] << 8 |
 * alpha2[1], source_id, 1 reservado, key, 20 reservados. Resposta v4 (capa
 * MCC_UPDATE_11AX): status, mcc, cap, time, geo_info, source_id + 3
 * reservados, n_channels em 16, flags de cada canal em 20. */
static int mcc_send(const char* cc, uint32_t src) {
  uint8_t b[28];
  uint32_t n, i;
  bzero(b, sizeof b);
  put16(b + 0, ((uint32_t)(uint8_t)cc[0] << 8) | (uint8_t)cc[1]);
  b[2] = (uint8_t)src;
  ilog("[iwl] MCC_UPDATE (LAR) pais ");
  ilog(cc);
  ilog_hex(", fonte ", src);
  if (send_cmd(LEGACY_GROUP, MCC_UPDATE_CMD, 0, b, sizeof b, 1000) != 0) {
    dump_state();
    return fail("MCC_UPDATE sem resposta");
  }
  if (resp_len >= 4) ilog_hex("[iwl] MCC status (0 = novo, 1 = igual, 4 = pais recusado) ", get32(resp));
  if (resp_len >= 6) {
    char s[3];
    s[0] = (char)resp[5];
    s[1] = (char)resp[4];
    s[2] = 0;
    if (s[0] < 0x20 || s[0] > 0x7E || s[1] < 0x20 || s[1] > 0x7E) s[0] = s[1] = '?';
    ilog("[iwl] MCC em vigor: ");
    ilog(s);
    ilog("\n");
  }
  if (resp_len >= 20) {
    n = get32(resp + 16);
    ilog_hex("[iwl] MCC fonte em vigor ", resp[12]);
    ilog_hex("[iwl] MCC n_channels ", n);
    if (n && n <= 128u && resp_len >= 20u + n * 4u) {
      for (i = 0; i < n; i++) reg_flags[i] = get32(resp + 20u + i * 4u);
      reg_n = n;
    }
  }
  return 0;
}

/* LAR ligado no NVM: como iwl_mvm_init_mcc, antes do PHY. Primeiro o
 * dominio em vigor ("ZZ", fonte GET_CURRENT). Ate o build 469 ia "00" com
 * fonte DEFAULT e o firmware respondia status 4 (pais recusado): o LAR
 * nunca recebia um MCC valido. Depois, se pedido, o pais do AP (como o do
 * ACPI no Linux, fonte BIOS). */
static int update_mcc(void) {
  reg_n = 0;
  if (opt_skip & OPT_MCC_ZZ) {
    if (mcc_send("00", MCC_SOURCE_DEFAULT) != 0) return -1;
  } else {
    if (mcc_send("ZZ", MCC_SOURCE_GET_CURRENT) != 0) {
      opt_hit |= OPT_MCC_ZZ;
      return -1;
    }
    mcc_zz_sent = 1;
  }
  if (mcc_want[0] != '0' && !(opt_skip & OPT_MCC_CC)) {
    if (mcc_send(mcc_want, MCC_SOURCE_BIOS) != 0) {
      opt_hit |= OPT_MCC_CC;
      return -1;
    }
  }
  return 0;
}

/* Indice do canal na lista do NVM (iwl_uhb_nvm_channels): 1..14, depois
 * 36..144 e 149..181 de 4 em 4. -1 = fora da lista. */
static int reg_index(int ch) {
  if (ch >= 1 && ch <= 14) return ch - 1;
  if (ch >= 36 && ch <= 144 && !(ch & 3)) return 14 + (ch - 36) / 4;
  if (ch >= 149 && ch <= 181 && !((ch - 149) & 3)) return 42 + (ch - 149) / 4;
  return -1;
}

/* PHY_CONTEXT_CMD ver 4 + channel_info UHB (CHANNEL_CONFIG_API_S_VER_2).
 * PHY id 0: ADD no scan, MODIFY no connect (448: 2o ADD ch52 → 0x20000906).
 * Nao usar v1 (apply_time/txchain): FW anuncia ver 4; assert 0x201002FD no
 * build 431 vinha do layout/tamanho errados (mandava 40 B / ver 1). */
static int add_phy_ctxt(void) {
  uint8_t b[32];
  uint32_t lmac = phy_lmac_id();
  uint32_t action = phy_ctxt_alive ? FW_CTXT_ACTION_MODIFY : FW_CTXT_ACTION_ADD;
  bzero(b, sizeof b);
  put32(b + 0, id_color(0, 0));          /* id_and_color */
  put32(b + 4, action);
  put32(b + 8, scan_ch);                 /* ci.channel */
  b[12] = scan_band;                     /* ci.band */
  b[13] = 0;                             /* ci.width = 20 MHz */
  b[14] = 0;                             /* ci.ctrl_pos */
  /* b[15] reserved */
  put32(b + 16, lmac);                   /* lmac_id */
  /* offset 20: rxchain_info reservado na ver 4 (RLC_CONFIG cuida) */
  /* offset 24: dsp_cfg_flags = 0; 28: secondary_ctrl + pad = 0 */
  ilog_hex("[iwl] PHY_CONTEXT action ", action);
  ilog_hex("[iwl] PHY_CONTEXT channel ", (uint32_t)scan_ch);
  ilog_hex("[iwl] PHY_CONTEXT ver ", IWL_PHY_CONTEXT_CMD_VER);
  ilog_hex("[iwl] PHY_CONTEXT bytes ", (uint32_t)sizeof b);
  ilog_hex("[iwl] PHY_CONTEXT lmac ", lmac);
  if (send_cmd(LEGACY_GROUP, 0x08, (uint8_t)IWL_PHY_CONTEXT_CMD_VER, b, sizeof b, 500) != 0) {
    dump_state();
    ilog("[iwl] dica PHY: IWLCH.TXT=1 (2.4) se 5G ainda assertar apos MCC/lmac0\n");
    return fail("PHY_CONTEXT sem resposta");
  }
  phy_ctxt_alive = 1;
  return 0;
}

/* MAC_CONFIG_CMD (MLD API, MAC_CONF_GROUP): BSS_STA id 0, nao associado.
 * Build 436: MAC_CONTEXT legado 0x28 → UMAC 0x201002FF (FW tem MLD capa). */
static int add_mac_ctxt(void) {
  uint8_t b[IWL_MAC_CONFIG_SIZE];
  int i;
  bzero(b, sizeof b);
  put32(b + 0, 0);                       /* id (sem color no MLD) */
  put32(b + 4, FW_CTXT_ACTION_ADD);
  put32(b + 8, FW_MAC_TYPE_BSS_STA);
  for (i = 0; i < 6; i++) b[12 + i] = mac[i];  /* local_mld_addr */
  put32(b + 20, MAC_CFG_FILTER_ACCEPT_GRP | MAC_CFG_FILTER_ACCEPT_BEACON |
                MAC_CFG_FILTER_ACCEPT_CONTROL_AND_MGMT);
  /* wifi_gen_v2 he/eht = 0; nic_not_ack = 0; client.is_assoc = 0 */
  ilog_hex("[iwl] MAC_CONFIG ver ", IWL_MAC_CONFIG_CMD_VER);
  ilog_hex("[iwl] MAC_CONFIG bytes ", (uint32_t)sizeof b);
  if (send_cmd(MAC_CONF_GROUP, MAC_CONFIG_CMD, (uint8_t)IWL_MAC_CONFIG_CMD_VER,
               b, sizeof b, 500) != 0) {
    dump_state();
    return fail("MAC_CONFIG sem resposta");
  }
  return 0;
}

/* LINK_CONFIG_CMD (MLD): ADD → bind PHY inativo.
 * Linux assign_vif_chanctx: ADD (phy INVALID) depois MODIFY rates com
 * active=0 para ligar o phy. ACTIVE so entra no data-path (assoc/chanctx
 * “ligado”); scan UMAC usa fw_link_id e nao exige link active
 * (mld/scan.c: sem active_links → link_id 0).
 * Build 437: MODIFY active+phy no mesmo passo → 0x2010330F.
 * Build 438: bind OK; ACTIVE → UMAC 0x2010303E / cmd_header 0xA0309 /
 * data2=1. Scan minimo: para no bind (sem ACTIVE). */
/* LINK_CONFIG MODIFY completo (iwl_link_config_cmd v2, 208 B). Linux
 * iwl_mvm_link_changed preenche SEMPRE todos os campos (phy, taxas, QoS,
 * bi/dtim) e so muda modify_mask/active. Build 451 mandava o ACTIVE com
 * taxas/QoS/bi zerados → UMAC 0x2010303E. */
static void link_fill(uint8_t* b, uint32_t mask, uint32_t active) {
  /* iwl_ac_qos por AC do firmware (BK, BE, VI, VO): cw_min, cw_max, aifsn,
   * fifos_mask, edca_txop. fifos_mask = BIT(fifo) com os FIFOs do TX novo
   * (enum iwl_gen2_tx_fifo: CMD 0, BK 1, BE 2, VI 3, VO 4), como
   * iwl_mvm_set_fw_qos_params + iwl_mvm_ac_to_gen2_tx_fifo. Ate o build
   * 469 iam os FIFOs do TX antigo (BK no FIFO 0, que e o de comandos) e
   * uma quinta entrada que o Linux deixa zerada numa estacao. */
  static const uint8_t qos[4][8] = {
    { 15, 0, 0xFF, 0x03, 7, 0x02, 0, 0 },    /* BK: fifo 1 */
    { 15, 0, 0xFF, 0x03, 3, 0x04, 0, 0 },    /* BE: fifo 2 */
    { 7, 0, 15, 0, 2, 0x08, 0xC0, 0x0B },    /* VI: fifo 3 */
    { 3, 0, 7, 0, 2, 0x10, 0xE0, 0x05 },     /* VO: fifo 4 */
  };
  uint32_t bi = ap_bi ? ap_bi : 100u, dtim = ap_dtim ? ap_dtim : 1u;
  uint32_t cck = ap_brates & 0x0Fu, ofdm = (ap_brates >> 4) & 0xFFu, lo;
  int i;
  /* iwl_mvm_ack_rates: as taxas basicas do AP mais as obrigatorias abaixo
   * da menor delas; e nessas que o firmware responde ACK/CTS. Com 0xFF
   * (tudo basico) o ACK de um quadro a 54 Mbps saia a 54 Mbps e o AP
   * esperava 24. */
  for (lo = 0; lo < 8 && !(ofdm & (1u << lo)); lo++) { }
  if (lo > 4) ofdm |= 1u << 4;           /* 24 Mbps */
  if (lo > 2) ofdm |= 1u << 2;           /* 12 Mbps */
  ofdm |= 1u;                            /* 6 Mbps */
  for (lo = 0; lo < 4 && !(cck & (1u << lo)); lo++) { }
  if (lo > 3) cck |= 1u << 3;            /* 11 Mbps */
  if (lo > 2) cck |= 1u << 2;            /* 5.5 Mbps */
  if (lo > 1) cck |= 1u << 1;            /* 2 Mbps */
  cck |= 1u;                             /* 1 Mbps */
  bzero(b, IWL_LINK_CONFIG_SIZE);
  put32(b + 0, FW_CTXT_ACTION_MODIFY);
  put32(b + 4, 0);                       /* link_id */
  put32(b + 8, 0);                       /* mac_id */
  put32(b + 12, 0);                      /* phy_id = PHY_CONTEXT 0 */
  for (i = 0; i < 6; i++) b[16 + i] = mac[i];
  put32(b + 24, mask);
  put32(b + 28, active);
  put32(b + 36, cck);                    /* cck_rates */
  put32(b + 40, ofdm);                   /* ofdm_rates */
  if (scan_band == PHY_BAND_24) {
    put32(b + 44, (ap_cap & 0x0020u) ? 1u : 0u);   /* short preamble */
    put32(b + 48, (ap_cap & 0x0400u) ? 1u : 0u);   /* short slot */
  } else {
    put32(b + 44, 1);                    /* short preamble (bool MLD) */
    put32(b + 48, 1);                    /* short slot (bool MLD) */
  }
  for (i = 0; i < 4; i++) bcopy(b + 60 + i * 8, qos[i], 8);
  put32(b + 136, bi);                    /* bi (TU) */
  put32(b + 140, bi * dtim);             /* dtim_interval (TU) */
  b[166] = 0;                            /* spec_link_id */
}

static int add_link_ctxt(void) {
  uint8_t b[IWL_LINK_CONFIG_SIZE];
  int i;

  bzero(b, sizeof b);
  put32(b + 0, FW_CTXT_ACTION_ADD);
  put32(b + 4, 0);                       /* link_id = mac id */
  put32(b + 8, 0);                       /* mac_id */
  put32(b + 12, FW_CTXT_INVALID);        /* phy ainda invalido no ADD */
  for (i = 0; i < 6; i++) b[16 + i] = mac[i];
  ilog("[iwl] LINK_CONFIG ADD (phy invalido)\n");
  if (send_cmd(MAC_CONF_GROUP, LINK_CONFIG_CMD, (uint8_t)IWL_LINK_CONFIG_CMD_VER,
               b, sizeof b, 500) != 0) {
    dump_state();
    return fail("LINK_CONFIG ADD sem resposta");
  }

  /* Bind PHY 0 com o link ainda inativo (rates/qos). Sem ACTIVE. */
  link_fill(b, LINK_CONTEXT_MODIFY_RATES_INFO | LINK_CONTEXT_MODIFY_QOS_PARAMS, 0);
  ilog("[iwl] LINK_CONFIG MODIFY bind phy (inativo, sem ACTIVE)\n");
  ilog_hex("[iwl] LINK_CONFIG phy ", 0);
  ilog_hex("[iwl] LINK_CONFIG ver ", IWL_LINK_CONFIG_CMD_VER);
  ilog_hex("[iwl] LINK_CONFIG bytes ", (uint32_t)sizeof b);
  if (send_cmd(MAC_CONF_GROUP, LINK_CONFIG_CMD, (uint8_t)IWL_LINK_CONFIG_CMD_VER,
               b, sizeof b, 500) != 0) {
    dump_state();
    return fail("LINK_CONFIG MODIFY bind sem resposta");
  }
  return 0;
}

/* Uma linha por rede: BSSID, canal, sinal, W = WPA2 (w = privacidade sem
 * RSN), SSID. s precisa de 96 bytes. */
static void bss_line(const struct bss* x, char* s) {
  static const char hx[] = "0123456789ABCDEF";
  int p = 0, j;
  const char* pre = "  ";
  while (*pre) s[p++] = *pre++;
  for (j = 0; j < 6; j++) {
    s[p++] = hx[x->bssid[j] >> 4];
    s[p++] = hx[x->bssid[j] & 15u];
    s[p++] = j == 5 ? ' ' : ':';
  }
  s[p++] = 'c'; s[p++] = 'h';
  if (x->ch >= 100) s[p++] = (char)('0' + x->ch / 100);
  if (x->ch >= 10) s[p++] = (char)('0' + (x->ch / 10) % 10);
  s[p++] = (char)('0' + x->ch % 10);
  s[p++] = ' ';
  if (x->rssi < 0) {
    int r = -x->rssi;
    s[p++] = '-';
    if (r >= 100) s[p++] = (char)('0' + r / 100);
    if (r >= 10) s[p++] = (char)('0' + (r / 10) % 10);
    s[p++] = (char)('0' + r % 10);
    s[p++] = 'd'; s[p++] = 'B'; s[p++] = 'm'; s[p++] = ' ';
  }
  s[p++] = x->rsn ? 'W' : (x->cap & 0x10u ? 'w' : '-');
  s[p++] = ' ';
  for (j = 0; x->ssid[j] && p < 92; j++) s[p++] = x->ssid[j];
  s[p++] = '\n';
  s[p] = 0;
}

static void log_bss_list(void) {
  char s[96];
  int k;
  for (k = 0; k < n_bss; k++) {
    bss_line(&bss_list[k], s);
    ilog(s);
  }
}

static int radio_up_for_scan(void) {
  uint8_t b[32];
  uint32_t txa = valid_tx_ant(), rxa = valid_rx_ant();
  ilog_hex("[iwl] phy_cfg do firmware ", fw_phy_cfg);
  ilog_hex("[iwl] antenas TX/RX ", (txa << 8) | rxa);
  bzero(b, sizeof b);
  put32(b, txa);
  if (send_cmd(LEGACY_GROUP, 0x98, 0, b, 4, 500) != 0) {
    dump_state();
    return fail("TX_ANT_CONFIG sem resposta");
  }
  bzero(b, sizeof b);
  if (send_cmd(LEGACY_GROUP, 0x77, 0, b, 4, 500) != 0) {
    dump_state();
    return fail("POWER_TABLE sem resposta");
  }
  if (nvm_lar) {
    if (update_mcc() != 0) return -1;
  } else {
    ilog("[iwl] LAR off — MCC_UPDATE pulado\n");
  }
  if (add_phy_ctxt() != 0) return -1;
  if (add_mac_ctxt() != 0) return -1;
  if (add_link_ctxt() != 0) return -1;
  bzero(b, sizeof b);
  put32(b + 4, txa);
  put32(b + 8, rxa);
  ilog_hex("[iwl] SCAN_CFG ver ", IWL_SCAN_CFG_CMD_VER);
  if (send_cmd(1, 0x0C, (uint8_t)IWL_SCAN_CFG_CMD_VER, b, 12, 500) != 0) {
    dump_state();
    return fail("SCAN_CFG sem resposta");
  }
  return 0;
}

/* Pedido de scan UMAC v17 passivo nos canais de scan_chs; espera o fim.
 * keep = 1 soma o resultado a lista de redes que ja existe. */
static int scan_run(int keep) {
  uint8_t* chans;
  uint8_t* tail;
  uint32_t t0, spins = 0, scan_len, wait_ms;
  uint16_t gen_flags;
  int i;

  scan_len = IWL_SCAN_REQ_V17_SIZE;
  if (scan_len > sizeof scmd) return fail("SCAN_REQ grande demais");
  bzero(scmd, scan_len);
  put32(scmd + 0, 0);
  put32(scmd + 4, 6);
  gen_flags = (uint16_t)(IWL_UMAC_SCAN_GEN_FLAGS_V2_FORCE_PASSIVE |
                         IWL_UMAC_SCAN_GEN_FLAGS_V2_PASS_ALL |
                         IWL_UMAC_SCAN_GEN_FLAGS_V2_NTFY_ITER_COMPLETE);
  put16(scmd + IWL_SCAN_V17_GEN + 0, gen_flags);
  scmd[IWL_SCAN_V17_GEN + 3] = 0;
  scmd[IWL_SCAN_V17_GEN + 4] = 10;
  scmd[IWL_SCAN_V17_GEN + 5] = 10;
  scmd[IWL_SCAN_V17_GEN + 6] = 2;
  scmd[IWL_SCAN_V17_GEN + 7] = 8;
  scmd[IWL_SCAN_V17_GEN + 8] = 10;
  scmd[IWL_SCAN_V17_GEN + 9] =
      (uint8_t)IWL_UMAC_SCAN_GEN_FLAGS2_ALLOW_CHNL_REORDER;
  put16(scmd + IWL_SCAN_V17_GEN + 10, 300);
  put32(scmd + IWL_SCAN_V17_GEN + 28, 6);
  scmd[IWL_SCAN_V17_GEN + 32] = 120;
  scmd[IWL_SCAN_V17_GEN + 33] = 120;

  scmd[IWL_SCAN_V17_CHAN + 0] = 0;
  scmd[IWL_SCAN_V17_CHAN + 1] = (uint8_t)scan_nch;
  chans = scmd + IWL_SCAN_V17_CHAN_CFG;
  for (i = 0; i < scan_nch; i++) {
    uint8_t* c = chans + (uint32_t)i * IWL_SCAN_CHAN_CFG_SIZE;
    uint8_t band = band_of_channel(scan_chs[i]);
    put32(c + 0, (uint32_t)band << IWL_CHAN_CFG_FLAGS_BAND_POS);
    c[4] = scan_chs[i];
    c[5] = 0;
    c[6] = 1;
    c[7] = 0;
  }
  tail = scmd + IWL_SCAN_V17_PERIODIC;
  tail[2] = 1;

  if (!keep) n_bss = 0;
  scan_done = scan_iter = n_mpdu = n_mpdu_drop = n_other = 0;
  ilog("[iwl] scan: layout UMAC v17 multi-canal\n");
  ilog_hex("[iwl] SCAN_REQ ver ", IWL_SCAN_REQ_CMD_VER);
  ilog_hex("[iwl] SCAN_REQ bytes ", scan_len);
  if (send_cmd(1, 0x0D, (uint8_t)IWL_SCAN_REQ_CMD_VER, scmd, scan_len, 1000) != 0) {
    dump_state();
    return fail("SCAN_REQ_UMAC sem resposta");
  }
  wait_ms = 5000u + (uint32_t)scan_nch * 250u;
  if (wait_ms > 20000u) wait_ms = 20000u;
  t0 = net_ms();
  while (!scan_done) {
    rx_poll(-1);
    if (r32(CSR_INT) & (CSR_INT_BIT_SW_ERR | CSR_INT_BIT_HW_ERR)) {
      ilog("[iwl] erro do firmware no scan\n");
      dump_state();
      break;
    }
    if (late(t0, &spins, wait_ms)) {
      ilog("[iwl] scan sem SCAN_COMPLETE a tempo\n");
      break;
    }
  }
  ilog_hex("[iwl] scan: ms ", net_ms() - t0);
  ilog_hex("[iwl] scan: quadros recebidos ", (uint32_t)n_mpdu);
  ilog_hex("[iwl] scan: MPDU drop ", (uint32_t)n_mpdu_drop);
  ilog_hex("[iwl] scan: redes ", (uint32_t)n_bss);
  log_bss_list();
  if (!scan_done) return fail("o scan nao terminou");
  return 0;
}

int iwl_scan(void) {
  ilog("[iwl] etapa 2: radio e scan passivo multi-canal\n");
  load_scan_channels();
  if (radio_up_for_scan() != 0) return -1;
  if (scan_run(0) != 0) return -1;
  ilog("[iwl] etapa 2 ok: scan feito\n");
  return 0;
}

/* O firmware marcou o canal como valido no dominio regulatorio? Sem a
 * tabela (resposta do MCC diferente do esperado), so os canais de sempre. */
static int reg_ok(int ch) {
  int i = reg_index(ch);
  if (!reg_n) return (ch >= 1 && ch <= 11) || (ch >= 36 && ch <= 64) || (ch >= 149 && ch <= 161);
  return i >= 0 && (uint32_t)i < reg_n && (reg_flags[i] & 1u);
}

/* Segundo scan, so quando nenhuma rede do WIFI.CFG apareceu no primeiro
 * (o AP pode ter mudado de canal): 2.4 GHz e o resto do 5 GHz, nos canais
 * que o firmware da como validos. */
static int scan_wide(void) {
  static const uint8_t more[] = { 1, 6, 11, 2, 3, 4, 5, 7, 8, 9, 10, 12, 13,
                                  149, 153, 157, 161, 165,
                                  100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144 };
  uint8_t done[sizeof scan_chs];
  int ndone = scan_nch, i, k;
  for (i = 0; i < ndone; i++) done[i] = scan_chs[i];
  scan_nch = 0;
  for (i = 0; i < (int)sizeof more; i++) {
    int seen = 0;
    for (k = 0; k < ndone; k++) if (done[k] == more[i]) seen = 1;
    if (!seen && reg_ok(more[i])) scan_add_ch(more[i]);
  }
  if (!scan_nch) return 0;
  ilog_hex("[iwl] scan amplo (2.4 GHz e o resto do 5 GHz): canais ", (uint32_t)scan_nch);
  return scan_run(1);
}

/* ---------- etapa 3: conexao (auth, assoc, WPA2, dados) ----------
 *
 * Ordem do Linux (mld-mac80211.c, mld-sta.c, time-event.c, tx.c):
 *   PHY_CONTEXT no canal do AP -> RLC_CONFIG -> LINK ativo -> STA do AP ->
 *   fila de mgmt -> SESSION_PROTECTION -> auth -> assoc -> STA com o AID ->
 *   MAC associado -> filtro de multicast -> fila de dados -> handshake
 *   WPA2 -> dados.
 * As chaves ficam aqui (CCMP por software, wpa.c): o firmware nao recebe
 * chave nenhuma e todo TX leva IWL_TX_FLAGS_ENCRYPT_DIS, como o swcrypto
 * do iwlwifi. A associacao e 802.11a/g simples (sem HT nem QoS): dados
 * sem QoS, na fila do TID 0. */

enum { FS_NONE = 0, FS_SETUP, FS_AUTH, FS_ASSOC, FS_WPA };
static int fail_stage;                   /* onde a tentativa parou */
static int rlc_sent;                     /* o RLC_CONFIG entrou nesta tentativa */
static uint32_t sp_until;                /* net_ms em que a protecao de sessao acaba */
static int tx_style;                     /* 0 = taxa dada pelo host; 1 = pelo firmware */
static int pmk_done;
static uint8_t txf[2400];

#define IWL_TXQ_CMD_HDR          4u      /* cabecalho curto: cmd, grupo, seq */
#define IWL_TX_CMD_GEN3_SIZE     28u     /* iwl_tx_cmd_gen3 ate o cabecalho 802.11 */

static int fw_dead(void) {
  return (r32(CSR_INT) & (CSR_INT_BIT_SW_ERR | CSR_INT_BIT_HW_ERR)) != 0;
}

/* Processa o RX ate ms; para quando *flag deixa de ser 0. 1 = flag,
 * 0 = tempo esgotado, -1 = o firmware parou. */
static int wait_rx(const int* flag, uint32_t ms) {
  uint32_t t0 = net_ms(), spins = 0;
  for (;;) {
    rx_poll(-1);
    if (flag && *flag) return 1;
    if (fw_dead()) return -1;
    if (late(t0, &spins, ms)) return 0;
  }
}

static void conn_reset(void) {
  int i;
  conn_stage = 0;
  keys_ready = 0;
  eapol_hold = 0;
  eapol_held_len = 0;
  link_dead = 0;
  link_reason = 0;
  deauth_seen = 0;
  deauth_reason = 0;
  auth_seen = auth_status = auth_rx_n = 0;
  assoc_seen = 0;
  assoc_status = assoc_aid = 0;
  tx_seq = 0;
  for (i = 0; i < 17; i++) {
    rx_last_sc[i] = 0xFFFFFFFFu;
    rx_pn_uni[i] = 0;
  }
  rx_pn_grp = 0;
  rx_trim = 0;
  rx_trim_ok = 0;
  n_ap_bcn = 0;
  rx_data_n = rx_ucast = rx_eapol = rx_bad = rx_nokey = rx_dup = rx_replay = 0;
  rx_eth = rx_eth_drop = rx_unsup = rx_clear = 0;
  tx_data_n = tx_data_fail = 0;
  data_rate_idx = 4;
  n_txresp = 0;
  tx_last_status = 0;
  sp_started = 0;
  sp_until = 0;
  chub_mcc = 0;
  chub_src = 0;
  rlc_sent = 0;
  tx_style = 0;
  ethq_h = ethq_t = 0;
  in_rx = 0;
}

static void txq_log(const struct txq* q, const char* nome) {
  if (!q->qid) return;
  ilog("[iwl]   fila de ");
  ilog(nome);
  ilog(":\n");
  ilog_hex("[iwl]     enviados ", q->sent);
  ilog_hex("[iwl]     respondidos pelo firmware ", q->done);
  ilog_hex("[iwl]     com ACK ", q->ok);
  ilog_hex("[iwl]     sem ACK / falha ", q->fail);
  ilog_hex("[iwl]     recusados (fila cheia) ", q->full);
  ilog_hex("[iwl]     ultimo status ", q->last_status);
}

static void log_counters(const char* tag) {
  ilog("[iwl] contadores (");
  ilog(tag);
  ilog(")\n");
  ilog_hex("[iwl]   MPDUs recebidos ", (uint32_t)n_mpdu);
  ilog_hex("[iwl]   beacons do AP ", n_ap_bcn);
  ilog_hex("[iwl]   rx dados do AP ", rx_data_n);
  ilog_hex("[iwl]   rx so para nos ", rx_ucast);
  ilog_hex("[iwl]   rx EAPOL ", rx_eapol);
  ilog_hex("[iwl]   rx que nao decifrou (MIC) ", rx_bad);
  ilog_hex("[iwl]   rx cifrado antes das chaves ", rx_nokey);
  ilog_hex("[iwl]   rx repetido ", rx_dup);
  ilog_hex("[iwl]   rx replay ", rx_replay);
  ilog_hex("[iwl]   rx em claro descartado ", rx_clear);
  ilog_hex("[iwl]   rx fragmento ou A-MSDU ", rx_unsup);
  ilog_hex("[iwl]   rx entregue como Ethernet ", rx_eth);
  ilog_hex("[iwl]   rx Ethernet perdido (fila cheia) ", rx_eth_drop);
  ilog_hex("[iwl]   tx pedidos pela pilha ", tx_data_n);
  ilog_hex("[iwl]   tx recusados ", tx_data_fail);
  txq_log(&txq_mgmt, "mgmt");
  txq_log(&txq_data, "dados");
}

/* Comando de um passo opcional. 0 = feito; 1 = pulado; -1 = o firmware nao
 * aceitou (o passo fica marcado para a proxima tentativa). */
static int opt_cmd(uint32_t bit, const char* nome, uint8_t group, uint8_t cmd, uint8_t ver,
                   const void* data, uint32_t len) {
  ilog("[iwl] ");
  ilog(nome);
  if (opt_skip & bit) {
    ilog(": pulado (derrubou o firmware numa tentativa anterior)\n");
    return 1;
  }
  ilog("\n");
  if (send_cmd(group, cmd, ver, data, len, 500) == 0) return 0;
  dump_state();
  opt_hit |= bit;
  ilog("[iwl] ");
  ilog(nome);
  ilog(": o firmware nao aceitou; a proxima tentativa segue sem este passo\n");
  last_err = "um passo opcional derrubou o firmware";
  return -1;
}

/* RLC_CONFIG_CMD (DATA_PATH 0x08, ver 2): cadeias de RX do contexto PHY.
 * O Linux manda depois de todo PHY_CONTEXT ADD/MODIFY (iwl_mvm_phy_send_rlc);
 * na ver 4 do PHY_CONTEXT o rxchain_info de la e reservado, entao sem isto
 * o canal de operacao fica sem as cadeias de RX configuradas.
 * iwl_rlc_config_cmd: phy_id, rlc { rx_chain_info, reservado }, sad (16 B),
 * flags + 3. rx_chain_info = antenas validas << 1 | ociosas << 10 | MIMO << 12. */
static int rlc_config(void) {
  uint8_t b[32];
  uint32_t rxa = valid_rx_ant(), cnt = (rxa == 3u) ? 2u : 1u;
  uint32_t info = (rxa << 1) | (cnt << 10) | (cnt << 12);
  bzero(b, sizeof b);
  put32(b + 0, 0);                       /* phy_id */
  put32(b + 4, info);
  ilog_hex("[iwl] RLC rx_chain_info ", info);
  return opt_cmd(OPT_RLC, "RLC_CONFIG (cadeias de RX no canal)", DATA_PATH_GROUP, RLC_CONFIG_CMD, 2,
                 b, sizeof b);
}

/* LINK ativo no canal do AP. Linux __iwl_mvm_mld_assign_vif_chanctx:
 * ACTIVE | RATES_INFO com o comando inteiro preenchido (link_fill). */
static int link_activate(void) {
  uint8_t b[IWL_LINK_CONFIG_SIZE];
  link_fill(b, LINK_CONTEXT_MODIFY_ACTIVE | LINK_CONTEXT_MODIFY_RATES_INFO, 1);
  ilog("[iwl] LINK_CONFIG MODIFY ACTIVE|RATES\n");
  ilog_hex("[iwl] LINK_CONFIG taxas cck ", get32(b + 36));
  ilog_hex("[iwl] LINK_CONFIG taxas ofdm ", get32(b + 40));
  ilog_hex("[iwl] LINK_CONFIG bi ", get32(b + 136));
  ilog_hex("[iwl] LINK_CONFIG dtim_interval ", get32(b + 140));
  if (send_cmd(MAC_CONF_GROUP, LINK_CONFIG_CMD, (uint8_t)IWL_LINK_CONFIG_CMD_VER,
               b, sizeof b, 500) != 0) {
    dump_state();
    return fail("LINK ACTIVE sem resposta");
  }
  return 0;
}

/* SESSION_PROTECTION_CMD ver 2 (iwl_mvm_session_prot_cmd, 24 B): id do
 * link, acao, conf_id, duracao em TU, repeticoes, intervalo. Mantem o
 * radio no canal do AP para auth e assoc. Linux (iwl_mvm_protect_assoc):
 * 900 ms, sem esperar a notificacao. */
static int session_protect(uint32_t bit) {
  uint8_t b[24];
  int rc;
  bzero(b, sizeof b);
  put32(b + 0, 0);                       /* fw_link_id */
  put32(b + 4, FW_CTXT_ACTION_ADD);
  put32(b + 8, SESSION_PROTECT_CONF_ASSOC);
  put32(b + 12, 900u * 1000u / 1024u);   /* 900 ms em TU */
  sp_started = 0;
  rc = opt_cmd(bit, "SESSION_PROTECTION (assoc, 900 ms)", MAC_CONF_GROUP, SESSION_PROTECTION_CMD,
               2, b, sizeof b);
  if (rc < 0) return -1;
  if (rc == 0) sp_until = net_ms() + 900u;
  return 0;
}

/* Renova a protecao quando faltam menos de need_ms (o Linux faz o mesmo
 * em cada mgd_prepare_tx). */
static int session_ensure(uint32_t need_ms) {
  if (opt_skip & OPT_SESSION) return 0;
  if (sp_until && (int32_t)(sp_until - net_ms()) >= (int32_t)need_ms) return 0;
  return session_protect(OPT_SESSION2);
}

/* STA_CONFIG_CMD (iwl_mvm_sta_cfg_cmd, 96 B): o AP como peer do link 0.
 * Estacao 802.11a/g simples: so enderecos, tipo e, depois do assoc, o AID. */
static void sta_fill(uint8_t* b, uint32_t aid) {
  bzero(b, 0x60);
  put32(b + 0, IWL_AP_STA_ID);
  put32(b + 4, 0);                       /* link_id */
  bcopy(b + 8, ap_bssid, 6);             /* peer_mld_address */
  bcopy(b + 16, ap_bssid, 6);            /* peer_link_address */
  put32(b + 24, STATION_TYPE_PEER);
  put32(b + 28, aid);                    /* assoc_id */
}

/* MAC_CONFIG MODIFY: o MAC passa a "associado" (client.is_assoc no offset
 * 36, assoc_id no 40), como iwl_mvm_mld_mac_ctxt_cmd_sta depois do assoc. */
static int mac_assoc(uint32_t aid) {
  uint8_t b[IWL_MAC_CONFIG_SIZE];
  int i;
  bzero(b, sizeof b);
  put32(b + 0, 0);
  put32(b + 4, FW_CTXT_ACTION_MODIFY);
  put32(b + 8, FW_MAC_TYPE_BSS_STA);
  for (i = 0; i < 6; i++) b[12 + i] = mac[i];
  put32(b + 20, MAC_CFG_FILTER_ACCEPT_GRP | MAC_CFG_FILTER_ACCEPT_BEACON |
                MAC_CFG_FILTER_ACCEPT_CONTROL_AND_MGMT);
  b[36] = 1;                             /* client.is_assoc */
  put16(b + 40, aid);                    /* client.assoc_id */
  return opt_cmd(OPT_MAC_ASSOC, "MAC_CONFIG MODIFY (associado)", MAC_CONF_GROUP, MAC_CONFIG_CMD,
                 (uint8_t)IWL_MAC_CONFIG_CMD_VER, b, sizeof b);
}

/* MCAST_FILTER_CMD (iwl_mcast_filter_cmd): filter_own, port_id, count,
 * pass_all, bssid[6], 2 reservados. pass_all: todo multicast/broadcast do
 * BSS sobe (ARP, DHCP). */
static int mcast_all(void) {
  uint8_t b[12];
  bzero(b, sizeof b);
  b[3] = 1;                              /* pass_all (filter_own fica 0, como no Linux) */
  bcopy(b + 4, ap_bssid, 6);
  return opt_cmd(OPT_MCAST, "MCAST_FILTER (todo multicast sobe)", LEGACY_GROUP, MCAST_FILTER_CMD, 0,
                 b, sizeof b);
}

/* ---------- filas de TX ---------- */

/* SCD_QUEUE_CONFIG ADD (DATA_PATH 0x17, ver 3 = iwl_scd_queue_cfg_cmd):
 * operation, sta_mask, tid + 3 reservados, flags, cb_size (log2(n) - 3),
 * bc_dram_addr, tfdq_dram_addr. Resposta iwl_tx_queue_cfg_rsp:
 * queue_number, flags, write_pointer, reservado (le16 cada). */
static int txq_alloc(struct txq* q, uint32_t n, uint8_t tid, const char* nome) {
  uint8_t cmd[36];
  if (q->qid) return 0;
  if (!q->tfd) {
    uint8_t* tfd = dma_alloc(n * TXQ_TFD_SZ, 4096);
    uint8_t* bc = dma_alloc(TXQ_BC_SZ, 4096);
    uint8_t* buf = dma_alloc(n * TXQ_BUF_SZ, 4096);
    if (!tfd || !bc || !buf) return fail("sem memoria para a fila de TX");
    q->tfd = tfd;
    q->bc = bc;
    q->buf = buf;
    q->n = n;
  }
  bzero(q->tfd, q->n * TXQ_TFD_SZ);
  bzero(q->bc, TXQ_BC_SZ);
  bzero(cmd, sizeof cmd);
  put32(cmd + 0, IWL_SCD_QUEUE_ADD);
  put32(cmd + 4, 1u << IWL_AP_STA_ID);   /* sta_mask */
  cmd[8] = tid;
  put32(cmd + 12, 0);                    /* flags */
  put32(cmd + 16, log2u(q->n) - 3u);     /* TFD_QUEUE_CB_SIZE */
  put64(cmd + 20, pa(q->bc));
  put64(cmd + 28, pa(q->tfd));
  q->tid = tid;
  ilog("[iwl] SCD_QUEUE_CONFIG ADD: fila de ");
  ilog(nome);
  ilog("\n");
  if (send_cmd(DATA_PATH_GROUP, SCD_QUEUE_CONFIG_CMD, (uint8_t)IWL_SCD_QUEUE_CFG_VER,
               cmd, (uint32_t)sizeof cmd, 1000) != 0) {
    dump_state();
    return fail("SCD_QUEUE_CONFIG sem resposta");
  }
  if (resp_len < 6u) return fail("SCD_QUEUE_CONFIG: resposta curta");
  ilog_hex("[iwl] TXQ id ", get16(resp + 0));
  ilog_hex("[iwl] TXQ flags da resposta ", get16(resp + 2));
  ilog_hex("[iwl] TXQ write_ptr ", get16(resp + 4));
  if (!get16(resp + 0)) return fail("SCD_QUEUE_CONFIG devolveu a fila 0");
  q->wp = get16(resp + 4);
  q->sent = q->done = q->ok = q->fail = 0;
  q->qid = get16(resp + 0);
  return 0;
}

/* Ha lugar na fila? Colhe as respostas de TX pendentes quando ela enche
 * (fora do RX: de dentro dele nao se le a placa de novo). */
static int txq_room(struct txq* q) {
  uint32_t now;
  if (!q->qid || !q->tfd) return 0;
  if (q->sent - q->done < q->n - 8u) return 1;
  if (!in_rx) rx_poll(-2);
  if (q->sent - q->done < q->n - 8u) return 1;
  now = net_ms();
  q->full++;
  if (!q->stuck_at) {
    q->stuck_at = now | 1u;
  } else if (now - q->stuck_at > 3000u) {
    ilog_hex("[iwl] TX: 3 s sem resposta do firmware; contagem zerada na fila ", q->qid);
    q->done = q->sent;
    q->stuck_at = 0;
    return 1;
  }
  return 0;
}

/* Um quadro 802.11 (cabecalho de 24 B) na fila: cabecalho curto de 4 B
 * (cmd, grupo 0, seq = fila << 8 | indice) + iwl_tx_cmd_gen3 de 28 B
 * (len, flags, offload_assist, dram_info, rate_n_flags, 8 reservados) +
 * o quadro, tudo num TB so. Tabela de byte-count do AX210: bytes do quadro
 * (nos 14 bits baixos) | pedacos de 64 B do TFD a buscar - 1 (aqui 0).
 * offload_assist leva o tamanho do cabecalho MAC em palavras de 16 bits:
 * com 0 (builds ate 469) o firmware nao sabia onde o cabecalho acabava. */
static int txq_send(struct txq* q, const uint8_t* frame, uint32_t flen, uint32_t rate, int important) {
  uint32_t slot, flags, rnf;
  uint8_t* b;
  uint8_t* tfd;
  if (!q->qid || !q->tfd) return -1;
  if (flen < 24u || flen + IWL_TXQ_CMD_HDR + IWL_TX_CMD_GEN3_SIZE > TXQ_BUF_SZ) return -1;
  if (q->sent - q->done >= q->n - 4u) {
    q->full++;
    return -1;
  }
  if (tx_style == 0) {
    flags = IWL_TX_FLAGS_CMD_RATE | IWL_TX_FLAGS_ENCRYPT_DIS;
    rnf = rate;
  } else {
    flags = IWL_TX_FLAGS_ENCRYPT_DIS | (important ? IWL_TX_FLAGS_HIGH_PRI : 0u);
    rnf = 0;
  }
  slot = q->wp & (q->n - 1u);
  b = q->buf + slot * TXQ_BUF_SZ;
  tfd = q->tfd + slot * TXQ_TFD_SZ;
  bzero(b, IWL_TXQ_CMD_HDR + IWL_TX_CMD_GEN3_SIZE);
  b[0] = TX_CMD;
  b[1] = 0;
  put16(b + 2, ((q->qid & 0x1Fu) << 8) | (slot & 0xFFu));
  put16(b + IWL_TXQ_CMD_HDR + 0, flen);
  put16(b + IWL_TXQ_CMD_HDR + 2, flags);
  put32(b + IWL_TXQ_CMD_HDR + 4, (24u / 2u) << IWL_TX_OFFLD_MH_SIZE_POS);
  put32(b + IWL_TXQ_CMD_HDR + 16, rnf);
  bcopy(b + IWL_TXQ_CMD_HDR + IWL_TX_CMD_GEN3_SIZE, frame, flen);
  bzero(tfd, TXQ_TFD_SZ);
  put16(tfd, 1);                         /* num_tbs */
  put16(tfd + 2, IWL_TXQ_CMD_HDR + IWL_TX_CMD_GEN3_SIZE + flen);
  put64(tfd + 4, pa(b));
  put16(q->bc + slot * 2u, flen & 0x3FFFu);
  __asm__ volatile ("mfence" ::: "memory");
  q->wp = (q->wp + 1u) & 0xFFFFu;
  q->sent++;
  w32(HBUS_TARG_WRPTR, q->wp | (q->qid << 16));
  if (q->sent <= 4u) {
    ilog_hex("[iwl] TX: fila ", q->qid);
    ilog_hex("[iwl] TX: fc ", (uint32_t)frame[0] | ((uint32_t)frame[1] << 8));
    ilog_hex("[iwl] TX: bytes ", flen);
    ilog_hex("[iwl] TX: flags ", flags);
    ilog_hex("[iwl] TX: rate_n_flags ", rnf);
    ilog_hex("[iwl] TX: write_ptr ", q->wp);
  }
  return 0;
}

/* ---------- quadros ---------- */

static uint32_t tx_ant_bit(void) {
  return ((valid_tx_ant() & 1u) ? 1u : 2u) << RATE_MCS_ANT_POS;
}
/* A taxa mais baixa do BSS e CCK (2.4 GHz com 802.11b)? */
static int low_is_cck(void) {
  return scan_band == PHY_BAND_24 && ((ap_brates & 0x000Fu) || !(ap_brates & 0x0FF0u));
}
/* auth, assoc e EAPOL: 6 Mbps OFDM (indice 0) ou 1 Mbps CCK (tipo 0). */
static uint32_t rate_low(void) {
  return tx_ant_bit() | (low_is_cck() ? 0u : RATE_MCS_MOD_TYPE_OFDM);
}
/* dados: 24 Mbps OFDM (obrigatoria em todo AP OFDM); on_tx_resp baixa
 * para a taxa minima quando o AP para de confirmar. */
static uint32_t rate_data(void) {
  if (!data_rate_idx) return rate_low();
  return tx_ant_bit() | RATE_MCS_MOD_TYPE_OFDM | data_rate_idx;
}
/* Duration: SIFS + ACK na taxa de resposta (us). */
static uint32_t dur_low(void) {
  return low_is_cck() ? 314u : 60u;
}

static void mgmt_hdr(uint8_t* f, uint8_t fc0) {
  int k;
  bzero(f, 24);
  f[0] = fc0;
  put16(f + 2, dur_low());
  for (k = 0; k < 6; k++) {
    f[4 + k] = ap_bssid[k];
    f[10 + k] = mac[k];
    f[16 + k] = ap_bssid[k];
  }
  put16(f + 22, (uint32_t)tx_seq << 4);
  tx_seq = (uint16_t)((tx_seq + 1u) & 0xFFFu);
}

/* Dados para o AP (ToDS). payload ja comeca com o LLC/SNAP. Cifra com o TK
 * depois do handshake; clear = em claro mesmo com chave (respostas do
 * handshake). low = taxa minima e prioridade (EAPOL). */
static int tx_data(const uint8_t* da, const uint8_t* payload, int len, int clear, int low) {
  const int hl = 24;
  struct txq* q = txq_data.qid ? &txq_data : &txq_mgmt;
  int k, n;
  if (len < 0 || hl + 8 + len + 8 > (int)sizeof txf) return -1;
  if (!txq_room(q)) return -1;
  bzero(txf, (uint32_t)hl);
  txf[0] = 0x08;
  txf[1] = 0x01;
  put16(txf + 2, (low || !data_rate_idx) ? dur_low() : 44u);
  for (k = 0; k < 6; k++) {
    txf[4 + k] = ap_bssid[k];
    txf[10 + k] = mac[k];
    txf[16 + k] = da[k];
  }
  put16(txf + 22, (uint32_t)tx_seq << 4);
  tx_seq = (uint16_t)((tx_seq + 1u) & 0xFFFu);
  if (clear || !keys_ready) {
    bcopy(txf + hl, payload, (uint32_t)len);
    n = hl + len;
  } else {
    bcopy(txf + hl + 8, payload, (uint32_t)len);
    wpa_ccmp_encrypt(iwl_sm.ptk + 32, iwl_sm.tx_pn++, 0, txf, hl, len);
    n = hl + 8 + len + 8;
  }
  return txq_send(q, txf, (uint32_t)n, low ? rate_low() : rate_data(), low);
}

static int tx_eapol(const uint8_t* body, int n, int clear) {
  static uint8_t eb[600];
  int k;
  if (n < 0 || n + 8 > (int)sizeof eb) return -1;
  for (k = 0; k < 6; k++) eb[k] = llc_snap[k];
  eb[6] = 0x88;
  eb[7] = 0x8E;
  bcopy(eb + 8, body, (uint32_t)n);
  return tx_data(ap_bssid, eb, n + 8, clear, 1);
}

/* ---------- auth e assoc ---------- */

/* Open System: algoritmo 0, transacao 1, status 0. (Ate o build 469 os
 * dois ultimos campos iam trocados: transacao 0 e status 1.) Duas rodadas:
 * a taxa dada pelo host (como o Linux manda quadro sem estacao) e depois a
 * escolhida pelo firmware (como manda mgmt para uma estacao).
 * 0 = aceito; >0 = status de recusa do AP; -1 = sem resposta. */
static int iwl_authenticate(void) {
  uint8_t f[30];
  uint32_t okr[2] = { 0, 0 };
  int round, tries, r;
  auth_seen = 0;
  auth_status = 0;
  auth_rx_n = 0;
  for (round = (opt_skip & OPT_TX_HOST) ? 1 : 0; round < 2 && !auth_seen; round++) {
    uint32_t sent0 = txq_mgmt.sent, done0 = txq_mgmt.done, ok0 = txq_mgmt.ok;
    tx_style = round;
    ilog(round == 0 ? "[iwl] auth: TX com a taxa dada pelo host (flags 0x3)\n"
                    : "[iwl] auth: TX com a taxa escolhida pelo firmware (flags 0x6)\n");
    if (session_ensure(round == 0 ? 400u : 600u) != 0) return -1;
    for (tries = 0; tries < 3 && !auth_seen; tries++) {
      mgmt_hdr(f, 0xB0);
      f[24] = 0; f[25] = 0;              /* algoritmo: open system */
      f[26] = 1; f[27] = 0;              /* numero da transacao */
      f[28] = 0; f[29] = 0;              /* status */
      if (!txq_room(&txq_mgmt) || txq_send(&txq_mgmt, f, (uint32_t)sizeof f, rate_low(), 1) != 0) {
        ilog("[iwl] auth: a fila de mgmt nao aceitou o quadro\n");
        break;
      }
      r = wait_rx(&auth_seen, 180);
      if (r < 0) {
        dump_state();
        if (round == 0) opt_hit |= OPT_TX_HOST;
        return fail("o firmware parou ao transmitir o auth");
      }
    }
    okr[round] = txq_mgmt.ok - ok0;
    ilog_hex("[iwl] auth: quadros enviados nesta rodada ", txq_mgmt.sent - sent0);
    ilog_hex("[iwl] auth: respostas de TX do firmware ", txq_mgmt.done - done0);
    ilog_hex("[iwl] auth: com ACK do AP ", okr[round]);
    ilog_hex("[iwl] auth: ultimo status de TX ", txq_mgmt.last_status);
  }
  /* fica o jeito de transmitir que o AP confirmou */
  if (okr[0]) tx_style = 0;
  else if (okr[1]) tx_style = 1;
  ilog_hex("[iwl] auth: quadros de auth vindos do AP ", (uint32_t)auth_rx_n);
  ilog_hex("[iwl] auth: beacons do AP no canal ", n_ap_bcn);
  if (!auth_seen) {
    if (!txq_mgmt.done)
      ilog("[iwl] auth: nenhuma resposta de TX: o firmware nao transmitiu (canal passivo sem beacon, sessao ou link)\n");
    else if (!txq_mgmt.ok) {
      /* iwl_tx_status: 0x82/0x83 = esgotou as retentativas sem ACK; o
       * resto (0x84 underrun, 0x86 rfkill, 0x87 tempo de vida, 0x8B
       * estacao invalida, 0x8E fifo esvaziada, 0x90 descartado) = o quadro
       * nem foi ao ar */
      uint32_t st = txq_mgmt.last_status & 0xFFu;
      if (st == 0x82u || st == 0x83u)
        ilog("[iwl] auth: o firmware transmitiu, mas o AP nao confirmou (sem ACK)\n");
      else
        ilog("[iwl] auth: o firmware NAO pos o quadro no ar (ver o status de TX acima)\n");
    } else
      ilog("[iwl] auth: o AP confirmou o quadro (ACK), mas a resposta nao chegou no RX\n");
    return fail("auth sem resposta do AP");
  }
  ilog_hex("[iwl] auth: status do AP ", (uint32_t)auth_status);
  return auth_status;
}

/* Pedido de associacao como o do mac80211 para um AP 802.11a/g: capability,
 * listen interval, SSID, taxas, [Power Capability + Supported Channels
 * quando o AP anuncia Spectrum Management (802.11h, canais DFS)], RSN.
 * plain = sem a parte 802.11h. Devolve o tamanho. */
static int assoc_build(uint8_t* f, int plain) {
  static const uint8_t r5[8] = { 0x0C, 0x12, 0x18, 0x24, 0x30, 0x48, 0x60, 0x6C };
  static const uint8_t r24[8] = { 0x02, 0x04, 0x0B, 0x16, 0x0C, 0x12, 0x18, 0x24 };
  static const uint8_t x24[4] = { 0x30, 0x48, 0x60, 0x6C };
  int g = scan_band == PHY_BAND_24;
  int spec = !plain && (ap_cap & 0x0100u);
  uint32_t cap = 0x0011u;                /* ESS + Privacy */
  int n = 24, k;
  mgmt_hdr(f, 0x00);
  if (g) cap |= 0x0420u;                 /* short preamble + short slot */
  if (spec) cap |= 0x0100u;              /* spectrum management */
  put16(f + n, cap);
  n += 2;
  put16(f + n, 10);                      /* listen interval */
  n += 2;
  f[n++] = 0;                            /* SSID */
  f[n++] = (uint8_t)iwl_cfg.ssid_len;
  for (k = 0; k < iwl_cfg.ssid_len; k++) f[n++] = (uint8_t)iwl_cfg.ssid[k];
  f[n++] = 1;                            /* Supported Rates */
  f[n++] = 8;
  for (k = 0; k < 8; k++) f[n++] = g ? r24[k] : r5[k];
  if (g) {
    f[n++] = 50;                         /* Extended Supported Rates */
    f[n++] = 4;
    for (k = 0; k < 4; k++) f[n++] = x24[k];
  }
  if (spec) {
    int at, ch;
    f[n++] = 33;                         /* Power Capability: min 0, max 20 dBm */
    f[n++] = 2;
    f[n++] = 0;
    f[n++] = 20;
    f[n++] = 36;                         /* Supported Channels: (canal, 1) */
    at = n++;
    if (g) {
      for (ch = 1; ch <= 13; ch++)
        if (reg_ok(ch)) {
          f[n++] = (uint8_t)ch;
          f[n++] = 1;
        }
    } else {
      for (ch = 36; ch <= 165; ch += (ch == 64 ? 36 : (ch == 144 ? 5 : 4)))
        if (reg_ok(ch)) {
          f[n++] = (uint8_t)ch;
          f[n++] = 1;
        }
    }
    if (n == at + 1) n = at - 1;         /* nenhum canal: sem o elemento */
    else f[at] = (uint8_t)(n - at - 1);
  }
  for (k = 0; k < (int)sizeof wpa_rsn_ie; k++) f[n++] = wpa_rsn_ie[k];
  return n;
}

/* 0 = associado (AID em assoc_aid); -1 = falhou. */
static int iwl_associate(void) {
  static uint8_t f[320];
  int plain, tries, n, r;
  for (plain = 0; plain < 2; plain++) {
    if (plain && !(ap_cap & 0x0100u)) break;   /* o pedido simples seria igual */
    n = assoc_build(f, plain);
    assoc_seen = 0;
    assoc_status = 0;
    assoc_aid = 0;
    ilog(plain ? "[iwl] assoc: pedido simples (sem a parte 802.11h)\n" : "[iwl] assoc: pedido\n");
    ilog_hex("[iwl] assoc: capability ", get16(f + 24));
    ilog_hex("[iwl] assoc: bytes ", (uint32_t)n);
    for (tries = 0; tries < 3 && !assoc_seen; tries++) {
      if (tries) mgmt_hdr(f, 0x00);      /* numero de sequencia novo */
      if (!txq_room(&txq_mgmt) || txq_send(&txq_mgmt, f, (uint32_t)n, rate_low(), 1) != 0) {
        ilog("[iwl] assoc: a fila de mgmt nao aceitou o quadro\n");
        break;
      }
      r = wait_rx(&assoc_seen, 300);
      if (r < 0) {
        dump_state();
        return fail("o firmware parou ao transmitir o assoc");
      }
    }
    if (!assoc_seen) {
      ilog_hex("[iwl] assoc: ultimo status de TX ", txq_mgmt.last_status);
      return fail("assoc sem resposta do AP");
    }
    ilog_hex("[iwl] assoc: status ", (uint32_t)assoc_status);
    ilog_hex("[iwl] assoc: AID ", (uint32_t)assoc_aid);
    if (assoc_status == 0) return 0;
    if (session_ensure(450) != 0) return -1;
  }
  return fail("o AP recusou a associacao (status no log)");
}

/* Do canal do AP ate as chaves WPA2 instaladas. 0 = pronto para dados. */
static int iwl_connect(void) {
  uint8_t b[0x60];
  uint32_t t0, spins;
  int rc, ri, dead = 0;

  fail_stage = FS_SETUP;
  ilog("[iwl] etapa 3: conexao com a rede do WIFI.CFG\n");
  if (iwl_matched < 0) return fail("nenhuma rede do WIFI.CFG no ar");
  ilog("[iwl] rede ");
  ilog(iwl_cfg.ssid);
  ilog("\n");
  ilog_mac("[iwl] BSSID ", ap_bssid);
  ilog_hex("[iwl] canal ", (uint32_t)scan_ch);
  ilog_hex("[iwl] capability do AP ", (uint32_t)ap_cap);
  ilog_hex("[iwl] taxas basicas do AP (bits 0..3 = 1/2/5.5/11, 4..11 = 6..54) ", (uint32_t)ap_brates);
  ilog_hex("[iwl] beacon interval ", (uint32_t)ap_bi);
  ilog_hex("[iwl] DTIM ", (uint32_t)ap_dtim);
  if (ap_cc[0] >= 'A' && ap_cc[0] <= 'Z' && ap_cc[1] >= 'A' && ap_cc[1] <= 'Z') {
    ilog("[iwl] pais no beacon do AP: ");
    ilog(ap_cc);
    ilog("\n");
  }
  ri = reg_index(scan_ch);
  if (reg_n && ri >= 0 && (uint32_t)ri < reg_n)
    ilog_hex("[iwl] regulatorio do canal (1 valido, 8 ativo, 0x10 radar) ", reg_flags[ri]);
  if (!pmk_done) {
    wpa_pmk(iwl_cfg.psk, (const uint8_t*)iwl_cfg.ssid, iwl_cfg.ssid_len, iwl_pmk);
    pmk_done = 1;
    ilog("[iwl] PMK calculada\n");
  }
  conn_stage = 1;

  /* PHY no canal do AP (o scan deixou no primeiro canal da lista) */
  if (add_phy_ctxt() != 0) return -1;
  rc = rlc_config();
  if (rc < 0) return -1;
  rlc_sent = rc == 0;
  if (link_activate() != 0) return -1;
  n_ap_bcn = 0;
  sta_fill(b, 0);
  ilog("[iwl] STA_CONFIG: o AP como peer\n");
  if (send_cmd(MAC_CONF_GROUP, STA_CONFIG_CMD, 1, b, sizeof b, 500) != 0) {
    dump_state();
    return fail("STA_CONFIG sem resposta");
  }
  if (txq_alloc(&txq_mgmt, TXQ_MGMT_N, (uint8_t)IWL_MGMT_TID, "mgmt (tid 15)") != 0) return -1;
  if (session_protect(OPT_SESSION) != 0) return -1;

  /* Canal passivo ou DFS (todo o 5 GHz no dominio mundial): o firmware so
   * transmite depois de ouvir um beacon no canal. Espera o do AP. */
  t0 = net_ms();
  spins = 0;
  while (!n_ap_bcn && !late(t0, &spins, 350)) {
    rx_poll(-1);
    if (fw_dead()) {
      dead = 1;
      break;
    }
  }
  if (dead || fw_dead()) {
    dump_state();
    if (!(opt_skip & OPT_SESSION)) opt_hit |= OPT_SESSION;
    else if (rlc_sent) opt_hit |= OPT_RLC;
    return fail("o firmware parou depois de ativar o link");
  }
  ilog_hex("[iwl] beacons do AP no canal de operacao ", n_ap_bcn);
  ilog_hex("[iwl] espera pelo beacon, ms ", net_ms() - t0);
  if (!n_ap_bcn)
    ilog("[iwl] aviso: nenhum beacon do AP no canal de operacao (RX parado ou o AP mudou de canal)\n");

  fail_stage = FS_AUTH;
  puts_k("  autenticando...\n");
  rc = iwl_authenticate();
  if (rc < 0) return -1;
  if (rc > 0) {
    fail_stage = FS_ASSOC;
    return fail("o AP recusou a autenticacao (status no log)");
  }
  ilog("[iwl] autenticado\n");

  fail_stage = FS_ASSOC;
  puts_k("  associando...\n");
  /* o AP manda o EAPOL 1/4 logo atras da resposta do assoc: o handshake
   * ja fica armado, e a mensagem espera os comandos de pos-associacao */
  wpa_sm_init(&iwl_sm, iwl_pmk, ap_bssid, mac);
  eapol_hold = 1;
  eapol_held_len = 0;
  if (session_ensure(450) != 0) return -1;
  if (iwl_associate() != 0) return -1;
  ilog("[iwl] associado\n");
  /* um deauth antigo (sessao anterior deste MAC no AP) nao conta daqui em diante */
  deauth_seen = 0;
  deauth_reason = 0;

  /* Como o Linux depois do assoc: a estacao ganha o AID, o MAC vira
   * "associado" e o multicast e liberado; os dados saem pela fila do TID 0. */
  sta_fill(b, assoc_aid);
  if (opt_cmd(OPT_STA_ASSOC, "STA_CONFIG com o AID", MAC_CONF_GROUP, STA_CONFIG_CMD, 1,
              b, sizeof b) < 0) return -1;
  if (mac_assoc(assoc_aid) < 0) return -1;
  if (mcast_all() < 0) return -1;
  if (opt_skip & OPT_DATA_TXQ) {
    ilog("[iwl] fila de dados: pulada; os dados vao pela fila de mgmt\n");
  } else if (txq_alloc(&txq_data, TXQ_DATA_N, (uint8_t)IWL_TID_NON_QOS, "dados (tid 0)") != 0) {
    if (fw_dead()) {
      opt_hit |= OPT_DATA_TXQ;
      return -1;
    }
    ilog("[iwl] sem fila de dados; os dados vao pela fila de mgmt\n");
  }

  fail_stage = FS_WPA;
  puts_k("  handshake WPA2...\n");
  conn_stage = 2;
  eapol_hold = 0;
  if (eapol_held_len) {
    int n = eapol_held_len;
    eapol_held_len = 0;
    ilog("[iwl] EAPOL 1/4 chegou durante os comandos; respondendo agora\n");
    eapol_in(eapol_held, n, eapol_held_clear);
  }
  t0 = net_ms();
  spins = 0;
  while (!keys_ready) {
    rx_poll(-1);
    if (fw_dead()) {
      dump_state();
      return fail("o firmware parou no handshake WPA2");
    }
    if (deauth_seen) break;
    if (late(t0, &spins, 6000)) break;
  }
  if (!keys_ready) {
    log_counters("handshake");
    ilog_hex("[iwl] WPA2: estado do handshake ", (uint32_t)iwl_sm.state);
    if (deauth_seen) {
      ilog_hex("[iwl] WPA2: o AP desconectou, motivo ", deauth_reason);
      return fail("o AP desconectou no handshake WPA2 (senha errada?)");
    }
    if (!rx_eapol) return fail("o AP nao mandou o EAPOL 1/4");
    return fail("o handshake WPA2 nao terminou (senha errada?)");
  }
  ilog_hex("[iwl] WPA2 ok em ms ", net_ms() - t0);
  ilog_hex("[iwl] WPA2: bytes da chave de grupo ", (uint32_t)iwl_sm.gtk_len);
  log_counters("conectado");
  ilog("[iwl] etapa 3 ok: associado e com as chaves\n");
  return 0;
}

/* ---------- link para a pilha de rede (net.c) ---------- */

static int iwl_link_tx(const uint8_t* fr, int len) {
  static uint8_t lb[1600];
  int k;
  if (conn_stage < 3 || link_dead || len < 14 || len - 14 + 8 > (int)sizeof lb) return -1;
  for (k = 0; k < 6; k++) lb[k] = llc_snap[k];
  lb[6] = fr[12];
  lb[7] = fr[13];
  bcopy(lb + 8, fr + 14, (uint32_t)(len - 14));
  tx_data_n++;
  if (tx_data(fr, lb, len - 14 + 8, 0, 0) == 0) return 0;
  tx_data_fail++;
  return -1;
}

static int iwl_link_rx(uint8_t* out, int cap) {
  uint32_t slot;
  int n;
  if (conn_stage < 3) return 0;
  if (ethq_h == ethq_t) rx_poll(-2);
  if (ethq_h == ethq_t) return 0;
  slot = ethq_t & (ETHQ_N - 1u);
  n = ethq_len[slot];
  ethq_t++;
  if (n <= 0 || n > cap) return 0;
  bcopy(out, ethq + slot * ETH_MAX, (uint32_t)n);
  return n;
}

/* Roda a cada net_poll, fora das esperas da pilha: o firmware parou ou o
 * AP desconectou -> solta a pilha (net wifi start conecta de novo). Sem
 * tela aqui: pode estar no meio do desktop. */
static void iwl_tick(void) {
  if (conn_stage < 3) return;
  if (!link_dead && fw_dead()) {
    link_dead = 1;
    link_reason = 0x30000u;
  }
  if (!link_dead) return;
  ilog_hex("[iwl] a conexao caiu (0x1.... deauth, 0x2.... disassoc, 0x30000 firmware) ", link_reason);
  if (link_reason == 0x30000u) dump_state();
  log_counters("queda");
  conn_stage = 0;
  keys_ready = 0;
  net_attach(0);
}

static const struct net_link iwl_link = { "WiFi Intel", mac, iwl_link_tx, iwl_link_rx, iwl_tick };

int iwl_linked(void) { return conn_stage >= 3; }

static void puts_u(uint32_t v) {
  char b[12];
  int i = 11;
  b[11] = 0;
  do {
    b[--i] = (char)('0' + v % 10u);
    v /= 10u;
  } while (v);
  puts_k(b + i);
}
static void puts_ip(uint32_t ip) {
  int i;
  for (i = 3; i >= 0; i--) {
    puts_u((ip >> (i * 8)) & 0xFFu);
    if (i) puts_k(".");
  }
}
static void puts_mac(const uint8_t* m) {
  static const char hx[] = "0123456789ABCDEF";
  char b[18];
  int i;
  for (i = 0; i < 6; i++) {
    b[i * 3] = hx[m[i] >> 4];
    b[i * 3 + 1] = hx[m[i] & 15u];
    b[i * 3 + 2] = i == 5 ? 0 : ':';
  }
  puts_k(b);
}

static void log_save(void) {
  file_save("D:\\NET\\IWL.LOG", logb, logn);
}

/* Falha de ARP/DNS/TCP da pilha com o link Intel ligado (net_note). */
void iwl_note(const char* what, uint32_t v) {
  static uint32_t n;
  if (++n > 200u) return;
  ilog("[net] ");
  ilog(what);
  ilog_hex(" ", v);
  ilog_hex("[net]   rx Ethernet ", rx_eth);
  ilog_hex("[net]   rx que nao decifrou ", rx_bad);
  ilog_hex("[net]   tx com ACK ", txq_data.ok);
  ilog_hex("[net]   tx sem ACK ", txq_data.fail);
}

void iwl_status(void) {
  puts_k("WiFi Intel: ");
  if (conn_stage >= 3) {
    puts_k("conectado a \"");
    puts_k(iwl_cfg.ssid);
    puts_k("\", canal ");
    puts_u(scan_ch);
    puts_k("\n");
  } else if (link_dead) {
    puts_k(link_reason == 0x30000u ? "a conexao caiu (o firmware parou); use: net wifi start\n"
                                   : "a conexao caiu (o AP desconectou); use: net wifi start\n");
  } else {
    puts_k("parado (use: net wifi start)\n");
  }
  if (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) {
    puts_k("  MAC ");
    puts_mac(mac);
    puts_k("\n");
  }
  if (conn_stage >= 3) {
    puts_k("  recebidos ");
    puts_u(rx_eth);
    puts_k(" (sem decifrar ");
    puts_u(rx_bad);
    puts_k("), enviados ");
    puts_u(txq_data.sent);
    puts_k(" (com ACK ");
    puts_u(txq_data.ok);
    puts_k(", sem ACK ");
    puts_u(txq_data.fail);
    puts_k(")\n");
    log_counters("status");
    log_save();
  }
}

/* Desliga: avisa o AP (deauth), solta a pilha e para o firmware. */
void iwl_stop(void) {
  if (conn_stage >= 3) {
    if (!link_dead && !fw_dead() && txq_mgmt.qid && txq_room(&txq_mgmt)) {
      uint8_t f[26];
      mgmt_hdr(f, 0xC0);
      f[24] = 3;                         /* motivo 3: a estacao esta saindo */
      f[25] = 0;
      txq_send(&txq_mgmt, f, (uint32_t)sizeof f, rate_low(), 1);
      wait_rx(0, 60);
    }
    net_attach(0);
  }
  conn_stage = 0;
  keys_ready = 0;
  link_dead = 0;
  if (mmio) {
    w32(CSR_INT_MASK, 0);
    stop_master();
    sw_reset(0);
  }
  puts_k("WiFi Intel desligado.\n");
}

/* Redes do scan na tela (o log tem a mesma lista). */
static void show_bss_list(void) {
  char s[96];
  int k;
  puts_k("  ");
  puts_u((uint32_t)n_bss);
  puts_k(" rede(s) no ar:\n");
  for (k = 0; k < n_bss && k < 24; k++) {
    bss_line(&bss_list[k], s);
    puts_k("  ");
    puts_k(s);
  }
  if (n_bss > 24) puts_k("    ... (lista completa no log)\n");
}

/* net wifi start / intel: WIFI.CFG -> firmware -> scan -> rede do CFG ->
 * auth/assoc -> WPA2 -> pilha de rede -> DHCP. Ate 8 tentativas no mesmo
 * boot quando um passo opcional derruba o firmware ou o auth nao sai. */
int iwl_start(const char* cfg_path) {
  int rc = -1, attempt, var_mcc = 0, reached, none, listed = 0;
  (void)cfg_path;
  if (conn_stage >= 3) net_attach(0);
  conn_stage = 0;
  logn = 0;
  logb[0] = 0;
  last_err = "";
  opt_skip = 0;
  pmk_done = 0;
  mcc_want[0] = '0';
  mcc_want[1] = '0';
  mcc_want[2] = 0;
  puts_k("WiFi Intel: WIFI.CFG, firmware, scan e conexao\n");
  rc = wpa_selftest();
  if (rc) {
    puts_k("  autoteste WPA2 falhou\n");
    return -1;
  }
  if (!ethq) ethq = dma_alloc(ETHQ_N * ETH_MAX, 4096);
  if (!ethq) {
    puts_k("  sem memoria para a fila de recepcao\n");
    return -1;
  }
  for (attempt = 1; attempt <= 8; attempt++) {
    conn_reset();
    opt_hit = 0;
    fail_stage = FS_NONE;
    reached = 0;
    none = 0;
    mcc_zz_sent = 0;
    iwl_matched = -1;
    ilog_hex("[iwl] ===== tentativa ", (uint32_t)attempt);
    ilog_hex("[iwl] passos opcionais desligados (bits) ", opt_skip);
    if (attempt > 1) {
      puts_k("  tentativa ");
      puts_u((uint32_t)attempt);
      puts_k(" (firmware reiniciado)...\n");
    }
    rc = iwl_up();
    if (rc == 0) {
      puts_k("  firmware no ar, MAC ");
      puts_mac(mac);
      puts_k("\n");
      rc = iwl_scan();
    }
    /* O firmware deduziu o pais pelos beacons do scan (MCC_CHUB_UPDATE): o
     * Linux responde aplicando esse pais (iwl_mvm_rx_chub_update_mcc). */
    if (rc == 0 && nvm_lar && chub_mcc && !(opt_skip & OPT_MCC_CHUB)) {
      char cc[3];
      cc[0] = (char)(chub_mcc >> 8);
      cc[1] = (char)(chub_mcc & 0xFFu);
      cc[2] = 0;
      if (cc[0] >= 'A' && cc[0] <= 'Z' && cc[1] >= 'A' && cc[1] <= 'Z' && mcc_send(cc, chub_src) != 0) {
        opt_hit |= OPT_MCC_CHUB;
        rc = -1;
      }
    }
    if (rc == 0 && match_wifi_cfg() < 0 && !(opt_skip & OPT_WIDE_SCAN)) {
      puts_k("  rede do WIFI.CFG fora dos canais de sempre: scan amplo...\n");
      if (scan_wide() != 0) {
        opt_hit |= OPT_WIDE_SCAN;
        rc = -1;
      } else {
        match_wifi_cfg();
      }
    }
    if (rc == 0 && !listed) {
      listed = 1;
      show_bss_list();
    }
    if (rc == 0 && iwl_matched < 0) {
      puts_k("  ");
      puts_u((uint32_t)n_bss);
      puts_k(" rede(s) no ar, nenhuma do WIFI.CFG\n");
      rc = fail("nenhuma rede do WIFI.CFG no ar");
      none = 1;
    } else if (rc == 0) {
      puts_k("  rede \"");
      puts_k(iwl_cfg.ssid);
      puts_k("\", canal ");
      puts_u(scan_ch);
      puts_k("\n");
      reached = 1;
      rc = iwl_connect();
    }
    if (rc == 0) break;
    /* Vale tentar de novo neste boot? Ate o connect, a unica diferenca
     * para o build 469 (que chegava la) e o MCC "ZZ": se a tentativa parou
     * depois dele e antes do connect (scan falhou, ou a rede do WIFI.CFG
     * nao apareceu), a proxima volta ao MCC antigo. */
    if (!opt_hit && !reached && mcc_zz_sent && (!none || iwl_nets_n > 0)) {
      ilog("[iwl] parou antes do connect: nova tentativa com o MCC \"00\" do build 469\n");
      opt_hit |= OPT_MCC_ZZ;
    }
    if (opt_hit) {
      opt_skip |= opt_hit;
      continue;
    }
    if (fail_stage == FS_AUTH && !fw_dead()) {
      if (rlc_sent && !n_ap_bcn && !(opt_skip & OPT_RLC)) {
        ilog("[iwl] sem beacons no canal de operacao: nova tentativa sem o RLC_CONFIG\n");
        opt_skip |= OPT_RLC;
        continue;
      }
      if (!var_mcc && nvm_lar && ap_cc[0] >= 'A' && ap_cc[0] <= 'Z' && ap_cc[1] >= 'A' && ap_cc[1] <= 'Z') {
        ilog("[iwl] nova tentativa com o pais do beacon do AP no MCC_UPDATE\n");
        var_mcc = 1;
        mcc_want[0] = ap_cc[0];
        mcc_want[1] = ap_cc[1];
        continue;
      }
      if (nvm_lar && !(opt_skip & OPT_MCC_ZZ)) {
        ilog("[iwl] nova tentativa com o regulatorio do build 469 (MCC \"00\", sem pais)\n");
        opt_skip |= OPT_MCC_ZZ | OPT_MCC_CC | OPT_MCC_CHUB;
        continue;
      }
    }
    break;
  }
  if (rc != 0) {
    conn_stage = 0;
    log_save();
    puts_k("WiFi Intel: nao conectou: ");
    puts_k(last_err);
    puts_k("\n  log em D:\\NET\\IWL.LOG\n");
    return rc;
  }
  conn_stage = 3;
  net_attach(&iwl_link);
  ilog("[iwl] link entregue a pilha de rede\n");
  puts_k("  WPA2 ok, link no ar\n");
  log_save();
  if (iwl_cfg.dhcp) {
    uint32_t ip, mask, gw, dns;
    int d;
    puts_k("  DHCP...\n");
    d = net_dhcp();
    ilog_hex("[iwl] DHCP resultado (0 = ok) ", (uint32_t)d);
    if (d != 0) {
      log_counters("DHCP sem resposta");
      log_save();
      puts_k("  o DHCP nao respondeu (a conexao Wi-Fi continua; tente: net dhcp)\n");
      puts_k("  log em D:\\NET\\IWL.LOG\n");
      return -1;
    }
    net_get_addr(&ip, &mask, &gw, &dns);
    puts_k("  conectado: ip ");
    puts_ip(ip);
    puts_k("  gateway ");
    puts_ip(gw);
    puts_k("  dns ");
    puts_ip(dns);
    puts_k("\n");
    ilog_hex("[iwl] DHCP ip ", ip);
    ilog_hex("[iwl] DHCP gateway ", gw);
    ilog_hex("[iwl] DHCP dns ", dns);
    if (gw) {
      int k, okc = 0;
      for (k = 0; k < 3; k++) {
        uint32_t rtt = 0;
        uint8_t ttl = 0;
        int pr = net_ping(gw, (uint16_t)(k + 1), 32, 1000, &rtt, &ttl);
        ilog_hex("[iwl] ping no gateway: resultado (0 = ok) ", (uint32_t)pr);
        if (pr == 0) {
          okc++;
          ilog_hex("[iwl] ping no gateway: ms ", rtt);
        }
      }
      puts_k("  ping no gateway: ");
      puts_u((uint32_t)okc);
      puts_k(" de 3\n");
    }
  } else {
    puts_k("  ip fixo no WIFI.CFG: sem DHCP\n");
  }
  log_counters("fim");
  log_save();
  puts_k("  log em D:\\NET\\IWL.LOG\n");
  return 0;
}

int iwl_cmd(void) {
  return iwl_start(0);
}
