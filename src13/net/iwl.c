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
#define SESSION_PROTECT_CONF_ASSOC 1
/* AX210+ TX_CMD flags (iwl_tx_cmd_flags) — NAO os TX_CMD_FLG_* legados. */
#define IWL_TX_FLAGS_CMD_RATE    (1u << 0)
#define IWL_TX_FLAGS_ENCRYPT_DIS (1u << 1)
#define IWL_TX_FLAGS_HIGH_PRI    (1u << 2)
/* rate_n_flags V2 (rs.h): OFDM 6M + antena A/B. */
#define RATE_MCS_ANT_POS         14u
#define RATE_MCS_MOD_TYPE_POS    8u
#define RATE_MCS_MOD_TYPE_OFDM   (1u << RATE_MCS_MOD_TYPE_POS)
#define IWL_TX_CMD_LIFE_INFINITE 0xFFFFFFFFu
/* AX210 min_txq_size: mesma fila 128 do CMDQ; TID mgmt vira IWL_MGMT_TID. */
#define MGMT_TXQ_N               128u
#define MGMT_TXQ_TFD_SZ          256u
#define MGMT_TXQ_BUF_SZ          512u

#define IWL_VID 0x8086u
#define BAR_LEN 0x4000u

/* aneis */
#define CMDQ_N      128u          /* trans->cfg->min_txq_size do AX210 */
#define CMD_BUF     4096u
#define RXQ_N       256u
#define RB_SIZE     4096u

/* ---------- log ---------- */

#define LOG_MAX 16384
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
/* Fila de mgmt (SCD_QUEUE_CONFIG): TFD + byte-count gen3 + buffers TX_CMD. */
static uint8_t* mgmt_tfd;
static uint8_t* mgmt_bc;     /* MGMT_TXQ_N x le16 */
static uint8_t* mgmt_buf;    /* MGMT_TXQ_N x MGMT_TXQ_BUF_SZ */
static uint32_t mgmt_qid;    /* 0 = ainda nao alocada */
static uint32_t mgmt_wp;
static uint32_t mgmt_sta_id;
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
  mgmt_qid = 0;
  mgmt_wp = 0;
  mgmt_sta_id = 0;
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

#define MAX_BSS 32
struct bss { uint8_t bssid[6]; char ssid[33]; int ch; int rssi; uint16_t cap; int rsn;
             uint16_t bi; uint8_t dtim; };
static struct bss bss_list[MAX_BSS];
static int n_bss;
static int scan_done, scan_iter, n_mpdu, n_other;
static int auth_seen, auth_status;
static int assoc_seen;
static uint16_t assoc_status, assoc_aid;

/* pad: MFLG2_PAD = 2 B apos o MAC hdr (24) antes do body do beacon/probe. */
static void bss_add(const uint8_t* f, uint32_t n, int rssi, int pad) {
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
    } else if (ie[0] == 48) {
      b.rsn = 1;
    } else if (ie[0] == 5 && ie[1] >= 2) {   /* TIM: count, period */
      b.dtim = ie[3];
    }
    left -= (uint32_t)ie[1] + 2u;
    ie += ie[1] + 2;
  }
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

/* AX203 (= familia AX210): iwl_rx_mpdu_desc com uniao v3 = 64 B.
 * Linux: frame comeca apos o descritor; nao usar (len - mlen) — padding
 * no fim deslocava o FC e o porte via 2 MPDU sem achar beacon. */
#define IWL_RX_MPDU_DESC_SIZE_V3  64u
#define IWL_RX_MPDU_MFLG2_PAD     0x20u
#define IWL_RX_MPDU_STATUS_CRC_OK 0x1u
static int n_mpdu_drop;
static int n_txresp;
static uint32_t tx_last_status;
static int sp_started;                   /* SESSION_PROTECTION_NOTIF start=1 */

static void on_mpdu(const struct pkt* p) {
  uint32_t mlen, status;
  const uint8_t* f;
  int rssi = 0, pad = 0;
  n_mpdu++;
  if (p->len < IWL_RX_MPDU_DESC_SIZE_V3 + 24u) {
    n_mpdu_drop++;
    return;
  }
  mlen = get16(p->data);
  if (!mlen || mlen + IWL_RX_MPDU_DESC_SIZE_V3 > p->len) {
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
    ilog_hex("[iwl] MPDU pad ", (uint32_t)pad);
  }
  if ((f[0] & 0xFCu) == 0x80u || (f[0] & 0xFCu) == 0x50u)
    bss_add(f, mlen, rssi, pad);
  /* Auth seq2 / Assoc resp durante connect */
  if ((f[0] & 0xFCu) == 0xB0u && mlen >= 30) { /* auth */
    int j, to_us = 1;
    for (j = 0; j < 6; j++) if (f[4 + j] != mac[j]) to_us = 0;
    if (to_us && get16(f + 26) == 2) {
      auth_seen = 1;
      auth_status = (int)get16(f + 28);
    }
  }
  if ((f[0] & 0xFCu) == 0x10u && mlen >= 30) { /* assoc resp */
    int j, to_us = 1;
    for (j = 0; j < 6; j++) if (f[4 + j] != mac[j]) to_us = 0;
    if (to_us) {
      assoc_seen = 1;
      assoc_status = (uint16_t)get16(f + 26);
      assoc_aid = (uint16_t)get16(f + 28) & 0x3FFFu;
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
    /* Resposta TX (iwl_tx_resp v6+) da TXQ de mgmt: seq = qid<<8 | idx.
     * Antes caia fora sem log (so notificacoes com 0x8000 eram logadas).
     * status (agg_tx_status) no offset 40: byte baixo 0x01/0x02 = enviado
     * com ACK; 0x8x = falha (0x82/0x83 = sem ACK apos as retentativas). */
    n_txresp++;
    tx_last_status = p->len >= 42u ? get16(p->data + 40) : 0xFFFFu;
    if (n_txresp <= 8) {
      ilog_hex("[iwl] TX resp seq ", p->seq);
      ilog_hex("[iwl] TX resp bytes ", p->len);
      if (p->len >= 4u) ilog_hex("[iwl] TX resp frames/bt/rts/retry ", get32(p->data));
      ilog_hex("[iwl] TX resp status ", tx_last_status);
    }
  } else if (n_other < 24 && (p->seq & 0x8000u)) {
    n_other++;
    ilog_hex("[iwl] notificacao (grupo<<8|cmd) ", ((uint32_t)p->group << 8) | p->cmd);
  }
}

/* Le o que chegou no RX. want_seq >= 0: para e devolve 1 ao achar a resposta
 * com esse numero de sequencia (copiada para resp). */
static uint8_t resp[2048];
static uint32_t resp_len;
static int rx_poll(int want_seq) {
  uint32_t closed = get16(rb_stts) & 0x0FFFu & (RXQ_N - 1u);
  int found = 0;
  while (rx_read != closed) {
    const uint8_t* cd = rx_used + rx_read * 32u;
    uint32_t rbid = get16(cd + 4), off = 0;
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
  logn = 0;
  logb[0] = 0;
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
#define LINK_CONTEXT_MODIFY_QOS_PARAMS          (1u << 3)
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
static uint8_t scan_chs[12];             /* multi-canal UMAC */
static int scan_nch;
static struct wifi_cfg iwl_nets[WIFI_CFG_MAX];
static int iwl_nets_n;
static struct wifi_cfg iwl_cfg;          /* rede escolhida (como cfg no Realtek) */
static uint8_t ap_bssid[6];
static uint16_t ap_bi;                   /* beacon interval (TU) do AP */
static uint8_t ap_dtim;                  /* DTIM period do AP (TIM IE) */
static int iwl_matched = -1;
static uint8_t iwl_pmk[32];
#define IWL_AUX_STA_ID           1u
#define IWL_AP_STA_ID            0u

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

/* LAR ligado no NVM: iwl_mvm_init_mcc manda MCC_UPDATE antes do PHY.
 * Build 435: PHY falhou igual em ch 52 e 36 sem MCC. Dominio "00" (world). */
static int update_mcc(void) {
  uint8_t b[28];
  bzero(b, sizeof b);
  put16(b + 0, 0x3030u);                 /* mcc = '0''0' */
  b[2] = (uint8_t)MCC_SOURCE_DEFAULT;
  ilog("[iwl] MCC_UPDATE world (LAR)\n");
  if (send_cmd(LEGACY_GROUP, MCC_UPDATE_CMD, 0, b, sizeof b, 1000) != 0) {
    dump_state();
    return fail("MCC_UPDATE sem resposta");
  }
  if (resp_len >= 4) ilog_hex("[iwl] MCC status ", get32(resp));
  if (resp_len >= 6) ilog_hex("[iwl] MCC aplicado ", (uint32_t)get16(resp + 4));
  if (resp_len >= 16) ilog_hex("[iwl] MCC n_channels ", get32(resp + 12));
  return 0;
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
  static const uint8_t qos[5][8] = {
    { 15, 0, 0xFF, 0x03, 7, 0x01, 0, 0 },    /* BK fifo0 */
    { 15, 0, 0xFF, 0x03, 3, 0x02, 0, 0 },    /* BE fifo1 */
    { 7, 0, 15, 0, 2, 0x04, 0xC0, 0x0B },    /* VI fifo2 */
    { 3, 0, 7, 0, 2, 0x08, 0xE0, 0x05 },     /* VO fifo3 */
    { 15, 0, 0xFF, 0x03, 2, 0x10, 0, 0 },    /* MGMT fifo4 */
  };
  uint32_t bi = ap_bi ? ap_bi : 100u, dtim = ap_dtim ? ap_dtim : 1u;
  int i;
  bzero(b, IWL_LINK_CONFIG_SIZE);
  put32(b + 0, FW_CTXT_ACTION_MODIFY);
  put32(b + 4, 0);                       /* link_id */
  put32(b + 8, 0);                       /* mac_id */
  put32(b + 12, 0);                      /* phy_id = PHY_CONTEXT 0 */
  for (i = 0; i < 6; i++) b[16 + i] = mac[i];
  put32(b + 24, mask);
  put32(b + 28, active);
  put32(b + 36, (scan_band == PHY_BAND_24) ? 0x0Fu : 0);  /* cck */
  put32(b + 40, 0xFFu);                  /* ofdm */
  put32(b + 44, 1);                      /* short preamble (bool MLD) */
  put32(b + 48, 1);                      /* short slot (bool MLD) */
  for (i = 0; i < 5; i++) bcopy(b + 60 + i * 8, qos[i], 8);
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

static void log_bss_list(void) {
  int k;
  for (k = 0; k < n_bss; k++) {
    static const char hx[] = "0123456789ABCDEF";
    char s[96];
    int p = 0, j;
    const struct bss* x = &bss_list[k];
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

int iwl_scan(void) {
  uint8_t* chans;
  uint8_t* tail;
  uint32_t t0, spins = 0, scan_len, wait_ms;
  uint16_t gen_flags;
  int i;
  ilog("[iwl] etapa 2: radio e scan passivo multi-canal\n");
  load_scan_channels();
  if (radio_up_for_scan() != 0) return -1;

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

  n_bss = 0;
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
  ilog("[iwl] etapa 2 ok: scan feito\n");
  return 0;
}

/* LINK ACTIVE apos achar a rede (data-path / assoc).
 * Build 450: layout legado (id_color/modify_mask nos offsets errados) →
 * UMAC 0x20103309 data2=2 no MODIFY ACTIVE. Usar o mesmo layout MLD do bind. */
static int link_activate(void) {
  uint8_t b[IWL_LINK_CONFIG_SIZE];
  /* Igual Linux __iwl_mvm_mld_assign_vif_chanctx: ACTIVE | RATES_INFO,
   * com o comando inteiro preenchido (link_fill). */
  link_fill(b, LINK_CONTEXT_MODIFY_ACTIVE | LINK_CONTEXT_MODIFY_RATES_INFO, 1);
  ilog("[iwl] LINK_CONFIG MODIFY ACTIVE|RATES (comando completo)\n");
  ilog_hex("[iwl] LINK_CONFIG bi ", get32(b + 136));
  ilog_hex("[iwl] LINK_CONFIG dtim_interval ", get32(b + 140));
  if (send_cmd(MAC_CONF_GROUP, LINK_CONFIG_CMD, (uint8_t)IWL_LINK_CONFIG_CMD_VER,
               b, sizeof b, 500) != 0) {
    dump_state();
    return fail("LINK ACTIVE sem resposta");
  }
  return 0;
}

static int session_protect(void) {
  uint8_t b[24];
  bzero(b, sizeof b);
  put32(b + 0, 0); /* link_id 0 (SESSION_PROTECTION ver2) */
  put32(b + 4, FW_CTXT_ACTION_ADD);
  put32(b + 8, SESSION_PROTECT_CONF_ASSOC);
  put32(b + 12, 1000 * 1000 / 1024); /* ~1 s em TU: cobre as tentativas de auth */
  sp_started = 0;
  ilog("[iwl] SESSION_PROTECTION ASSOC\n");
  if (send_cmd(MAC_CONF_GROUP, SESSION_PROTECTION_CMD, 2, b, sizeof b, 500) != 0) {
    dump_state();
    return fail("SESSION_PROTECTION sem resposta");
  }
  /* Linux espera SESSION_PROTECTION_NOTIF (grupo 3, 0xFB) com start=1
   * antes do TX: so ai o radio esta no canal do AP. */
  {
    uint32_t t0 = net_ms(), spins = 0;
    while (!sp_started && !late(t0, &spins, 500)) rx_poll(-1);
  }
  if (!sp_started) ilog("[iwl] SESSION_PROTECTION: sem notificacao de inicio (seguindo)\n");
  return 0;
}

static int add_aux_sta(void) {
  uint8_t b[16];
  bzero(b, sizeof b);
  put32(b + 0, IWL_AUX_STA_ID);
  put32(b + 4, 0); /* lmac */
  bcopy(b + 8, mac, 6);
  ilog("[iwl] AUX_STA\n");
  if (send_cmd(MAC_CONF_GROUP, AUX_STA_CMD, 1, b, sizeof b, 500) != 0) {
    dump_state();
    return fail("AUX_STA sem resposta");
  }
  return 0;
}

static int add_ap_sta(void) {
  /* Build 453: 128 B → UMAC 0x201002FD data2=0x60 data3=0x80 (size check).
   * FW espera exatamente 96 B neste STA_CONFIG ver 1 (MAC_CONF). */
  uint8_t b[0x60];
  bzero(b, sizeof b);
  put32(b + 0, IWL_AP_STA_ID);
  put32(b + 4, 0); /* link_id */
  bcopy(b + 8, ap_bssid, 6);
  bcopy(b + 16, ap_bssid, 6);
  put32(b + 24, STATION_TYPE_PEER);
  ilog("[iwl] STA_CONFIG AP peer\n");
  ilog_hex("[iwl] STA_CONFIG bytes ", (uint32_t)sizeof b);
  if (send_cmd(MAC_CONF_GROUP, STA_CONFIG_CMD, 1, b, sizeof b, 500) != 0) {
    dump_state();
    return fail("STA_CONFIG sem resposta");
  }
  return 0;
}

/* TX_CMD AX210+ / VER_10 (iwl_tx_cmd / iwl_tx_cmd_gen3):
 *   le16 len | le16 flags | le32 offload_assist | dram_sec_info(8) |
 *   le32 rate_n_flags | u8 reserved[8] | ieee80211_hdr[]
 * Fixo = 28 B. Build 456: gen3 no HCMD (fila 0) ainda 0x201002FF —
 * Linux so manda TX_CMD numa TXQ (SCD_QUEUE_CONFIG); sta_id fica no
 * sta_mask da fila. */
#define IWL_TX_CMD_VER           10u
#define IWL_TX_CMD_GEN3_SIZE     28u

/* SCD_QUEUE_CONFIG ADD (DATA_PATH ver 3) → iwl_tx_queue_cfg_rsp. */
static int alloc_mgmt_txq(uint8_t sta_id) {
  uint8_t cmd[36];
  uint32_t cb, n;
  if (mgmt_qid) return 0;
  if (!mgmt_tfd) {
    mgmt_tfd = dma_alloc(MGMT_TXQ_N * MGMT_TXQ_TFD_SZ, 4096);
    mgmt_bc = dma_alloc(MGMT_TXQ_N * 2u, 256);
    mgmt_buf = dma_alloc(MGMT_TXQ_N * MGMT_TXQ_BUF_SZ, 4096);
    if (!mgmt_tfd || !mgmt_bc || !mgmt_buf) return fail("TXQ sem memoria");
  }
  bzero(mgmt_tfd, MGMT_TXQ_N * MGMT_TXQ_TFD_SZ);
  bzero(mgmt_bc, MGMT_TXQ_N * 2u);
  bzero(cmd, sizeof cmd);
  put32(cmd + 0, IWL_SCD_QUEUE_ADD);
  put32(cmd + 4, 1u << sta_id);          /* sta_mask */
  cmd[8] = (uint8_t)IWL_MGMT_TID;        /* tid 15; reserved[3]=0 */
  put32(cmd + 12, 0);                    /* flags: ENABLE nao vale no ver3 */
  cb = log2u(MGMT_TXQ_N);
  if (cb < 3u) return fail("TXQ cb_size");
  put32(cmd + 16, cb - 3u);              /* TFD_QUEUE_CB_SIZE */
  put64(cmd + 20, pa(mgmt_bc));
  put64(cmd + 28, pa(mgmt_tfd));
  ilog("[iwl] SCD_QUEUE_CONFIG ADD mgmt\n");
  ilog_hex("[iwl] TXQ sta_mask ", 1u << sta_id);
  ilog_hex("[iwl] TXQ tid ", IWL_MGMT_TID);
  ilog_hex("[iwl] TXQ n_tfd ", MGMT_TXQ_N);
  ilog_hex("[iwl] TXQ cb_size ", cb - 3u);
  if (send_cmd(DATA_PATH_GROUP, SCD_QUEUE_CONFIG_CMD, (uint8_t)IWL_SCD_QUEUE_CFG_VER,
               cmd, (uint32_t)sizeof cmd, 1000) != 0) {
    dump_state();
    return fail("SCD_QUEUE_CONFIG sem resposta");
  }
  if (resp_len < 6u) return fail("SCD_QUEUE_CONFIG rsp curta");
  mgmt_qid = get16(resp + 0);
  mgmt_wp = get16(resp + 4);
  mgmt_sta_id = sta_id;
  if (!mgmt_qid) return fail("SCD_QUEUE_CONFIG qid 0");
  ilog_hex("[iwl] TXQ id ", mgmt_qid);
  ilog_hex("[iwl] TXQ wr_ptr ", mgmt_wp);
  ilog_hex("[iwl] TXQ rsp flags ", get16(resp + 2));
  n = resp_len;
  ilog_hex("[iwl] TXQ rsp bytes ", n);
  return 0;
}

/* Enfileira TX_CMD gen3 na TXQ de mgmt (nao HCMD). Sem wait de resposta —
 * auth/assoc olham o RX do AP.
 * Linux iwl_device_tx_cmd: cabecalho CURTO 4 B (nao wide 8 B do HCMD) +
 * gen3; IWL_FIRST_TB_SIZE 20 = 4 + dram_info. Build 458: wide deslocava
 * len/flags/rate → enqueue ok, nada no ar. */
#define IWL_TXQ_CMD_HDR          4u
static int tx_mgmt(const uint8_t* frame, uint32_t flen, uint8_t sta_id) {
  uint32_t slot, n, filled, chunks, bc, rate;
  uint16_t flg, seq;
  uint8_t* b;
  uint8_t* tfd;
  if (alloc_mgmt_txq(sta_id) != 0) return -1;
  if (flen + IWL_TXQ_CMD_HDR + IWL_TX_CMD_GEN3_SIZE > MGMT_TXQ_BUF_SZ)
    return fail("TX_CMD frame grande");
  slot = mgmt_wp & (MGMT_TXQ_N - 1u);
  b = mgmt_buf + slot * MGMT_TXQ_BUF_SZ;
  tfd = mgmt_tfd + slot * MGMT_TXQ_TFD_SZ;
  bzero(b, MGMT_TXQ_BUF_SZ);
  /* short hdr: cmd | group_id=0 | sequence (qid<<8 | idx) */
  b[0] = TX_CMD;
  b[1] = 0;
  seq = (uint16_t)(((mgmt_qid & 0x1Fu) << 8) | (slot & 0xFFu));
  put16(b + 2, seq);
  {
    uint32_t ants = valid_tx_ant();
    uint32_t ant = (ants & 1u) ? 1u : 2u;
    rate = (ant << RATE_MCS_ANT_POS) | RATE_MCS_MOD_TYPE_OFDM | 0u;
    flg = (uint16_t)(IWL_TX_FLAGS_CMD_RATE | IWL_TX_FLAGS_ENCRYPT_DIS |
                     IWL_TX_FLAGS_HIGH_PRI);
    put16(b + IWL_TXQ_CMD_HDR + 0, (uint16_t)flen);
    put16(b + IWL_TXQ_CMD_HDR + 2, flg);
    put32(b + IWL_TXQ_CMD_HDR + 16, rate);
    ilog_hex("[iwl] TX_CMD flags ", (uint32_t)flg);
    ilog_hex("[iwl] TX_CMD rate ", rate);
  }
  bcopy(b + IWL_TXQ_CMD_HDR + IWL_TX_CMD_GEN3_SIZE, frame, flen);
  n = IWL_TXQ_CMD_HDR + IWL_TX_CMD_GEN3_SIZE + flen;
  bzero(tfd, MGMT_TXQ_TFD_SZ);
  put16(tfd, 1);                 /* num_tbs */
  put16(tfd + 2, (uint16_t)n);   /* tb_len */
  put64(tfd + 4, pa(b));
  /* gen3 bc_tbl: len | (num_fetch_chunks << 14); len = bytes do 802.11 */
  filled = 2u + 1u * 10u;        /* num_tbs + 1x iwl_tfh_tb */
  chunks = ((filled + 63u) / 64u) - 1u;
  bc = (flen & 0x3FFFu) | (chunks << 14);
  put16(mgmt_bc + slot * 2u, (uint16_t)bc);
  __asm__ volatile ("mfence" ::: "memory");
  mgmt_wp = (mgmt_wp + 1u) & 0xFFFFu;
  w32(HBUS_TARG_WRPTR, mgmt_wp | (mgmt_qid << 16));
  ilog_hex("[iwl] TX_CMD hdr ", IWL_TXQ_CMD_HDR);
  ilog_hex("[iwl] TX_CMD gen3 hdr ", IWL_TX_CMD_GEN3_SIZE);
  ilog_hex("[iwl] TX_CMD mgmt bytes ", n);
  ilog_hex("[iwl] TXQ enqueue id ", mgmt_qid);
  ilog_hex("[iwl] TXQ enqueue wr ", mgmt_wp);
  ilog_hex("[iwl] TXQ bc ", bc);
  if (r32(CSR_INT) & (CSR_INT_BIT_SW_ERR | CSR_INT_BIT_HW_ERR)) {
    dump_state();
    return fail("TXQ TX_CMD matou o FW");
  }
  return 0;
}

static int iwl_authenticate(void) {
  uint8_t f[30];
  uint32_t t0, spins = 0;
  int tries, k;
  auth_seen = auth_status = 0;
  bzero(f, sizeof f);
  f[0] = 0xB0;
  for (k = 0; k < 6; k++) {
    f[4 + k] = ap_bssid[k];
    f[10 + k] = mac[k];
    f[16 + k] = ap_bssid[k];
  }
  f[26] = 0; f[27] = 0; /* open system */
  f[28] = 1; f[29] = 0; /* seq 1 */
  for (tries = 0; tries < 6; tries++) {
    ilog_hex("[iwl] auth tentativa ", (uint32_t)tries + 1u);
    f[22] = (uint8_t)(tries << 4);
    /* Build 459: AUX TXQ enqueue ok sem auth RX. Auth dirigido ao AP
     * usa a TXQ do peer (Linux), nao AUX. */
    if (tx_mgmt(f, sizeof f, (uint8_t)IWL_AP_STA_ID) != 0) return -1;
    t0 = net_ms();
    spins = 0;
    /* 6 x 150 ms cabem na SESSION_PROTECTION de ~1 s */
    while (!auth_seen && !late(t0, &spins, 150)) rx_poll(-1);
    if (auth_seen) {
      ilog_hex("[iwl] auth status ", (uint32_t)auth_status);
      return auth_status;
    }
  }
  if (!n_txresp)
    ilog("[iwl] nenhuma resposta TX do firmware: quadro nao saiu da fila\n");
  else
    ilog_hex("[iwl] ultimo TX status ", tx_last_status);
  return fail("auth sem resposta do AP");
}

static int iwl_associate(uint32_t* aid_out) {
  uint8_t f[128];
  uint32_t t0, spins = 0;
  int n = 0, k, tries;
  assoc_seen = 0;
  assoc_status = 0;
  assoc_aid = 0;
  bzero(f, sizeof f);
  f[0] = 0x00; /* assoc req */
  for (k = 0; k < 6; k++) {
    f[4 + k] = ap_bssid[k];
    f[10 + k] = mac[k];
    f[16 + k] = ap_bssid[k];
  }
  n = 24;
  put16(f + n, 0x0411); n += 2; /* cap ESS+privacy+short */
  put16(f + n, 10); n += 2;     /* listen interval */
  f[n++] = 0;                   /* SSID IE */
  f[n++] = (uint8_t)iwl_cfg.ssid_len;
  for (k = 0; k < iwl_cfg.ssid_len; k++) f[n++] = (uint8_t)iwl_cfg.ssid[k];
  f[n++] = 1; f[n++] = 8;       /* rates */
  f[n++] = 0x8c; f[n++] = 0x12; f[n++] = 0x98; f[n++] = 0x24;
  f[n++] = 0xb0; f[n++] = 0x48; f[n++] = 0x60; f[n++] = 0x6c;
  for (k = 0; k < (int)sizeof wpa_rsn_ie; k++) f[n++] = wpa_rsn_ie[k];
  for (tries = 0; tries < 6; tries++) {
    ilog_hex("[iwl] assoc tentativa ", (uint32_t)tries + 1u);
    f[22] = (uint8_t)(tries << 4);
    if (tx_mgmt(f, (uint32_t)n, (uint8_t)IWL_AP_STA_ID) != 0) return -1;
    t0 = net_ms();
    spins = 0;
    while (!assoc_seen && !late(t0, &spins, 800)) rx_poll(-1);
    if (assoc_seen) {
      ilog_hex("[iwl] assoc status ", (uint32_t)assoc_status);
      ilog_hex("[iwl] assoc AID ", (uint32_t)assoc_aid);
      if (assoc_status != 0) return (int)assoc_status;
      *aid_out = assoc_aid;
      return 0;
    }
  }
  return fail("assoc sem resposta do AP");
}

/* Etapas pos-scan: igual Realtek chip_up apos beacons — PMK, auth, assoc. */
static int iwl_connect(void) {
  uint32_t aid = 0;
  int rc;
  ilog("[iwl] etapa 3: connect WIFI.CFG\n");
  if (iwl_matched < 0) return fail("nenhuma rede do WIFI.CFG no ar");
  ilog("[iwl] usando rede ");
  ilog(iwl_cfg.ssid);
  ilog("\n");
  wpa_pmk(iwl_cfg.psk, (const uint8_t*)iwl_cfg.ssid, iwl_cfg.ssid_len, iwl_pmk);
  ilog("[iwl] PMK calculada\n");

  /* Reaponta PHY ao canal do AP (scan pode ter ficado noutro). */
  if (add_phy_ctxt() != 0) return -1;
  /* Builds 451/452: LINK ACTIVE (0x2010303E) e SESSION_PROTECTION
   * (0x20003439) assertavam e foram pulados; build 468 provou que sem eles
   * o TX_CMD nem sai da fila (nenhuma resposta TX). Ordem do Linux:
   * link ACTIVE (chanctx) → STA do AP → session protection → auth. */
  if (link_activate() != 0) return -1;
  if (add_aux_sta() != 0) return -1;
  if (add_ap_sta() != 0) return -1;
  if (session_protect() != 0) return -1;

  ilog("[iwl] autenticando...\n");
  rc = iwl_authenticate();
  if (rc < 0) return -1;
  if (rc > 0) {
    ilog_hex("[iwl] AP recusou auth status ", (uint32_t)rc);
    return fail("AP recusou autenticacao");
  }
  ilog("[iwl] autenticado\n");

  ilog("[iwl] associando...\n");
  rc = iwl_associate(&aid);
  if (rc != 0) return rc < 0 ? -1 : fail("AP recusou associacao");
  ilog_hex("[iwl] associado AID ", aid);

  /* WPA/EAPOL + DHCP: falta TXQ de dados + net_link (proximo porte). */
  ilog("[iwl] WPA2/DHCP: TX de dados ainda nao ligado neste porte\n");
  ilog("[iwl] etapa 3 parcial: auth+assoc OK; IP fica para TXQ+net_attach\n");
  return 0;
}

static void iwl_finish_log(int rc) {
  puts_k(logb);
  if (file_save("D:\\NET\\IWL.LOG", logb, logn) == 0)
    puts_k("log gravado em D:\\NET\\IWL.LOG\n");
  if (rc != 0) {
    puts_k("Intel Wi-Fi: falhou: ");
    puts_k(last_err);
    puts_k("\n");
  }
}

/* net wifi start / intel: WIFI.CFG → scan multi → match → PMK → auth/assoc. */
int iwl_start(const char* cfg_path) {
  int rc, wt;
  (void)cfg_path;
  logn = 0;
  logb[0] = 0;
  last_err = "";
  puts_k("WiFi Intel: lendo WIFI.CFG e subindo a placa (como net wifi start)\n");
  rc = wpa_selftest();
  if (rc) {
    puts_k("  autoteste WPA2 falhou\n");
    return -1;
  }
  rc = iwl_up();
  if (rc != 0) { iwl_finish_log(rc); return rc; }
  rc = iwl_scan();
  if (rc != 0) { iwl_finish_log(rc); return rc; }
  wt = match_wifi_cfg();
  if (wt < 0) {
    ilog("[iwl] nenhuma rede do WIFI.CFG no ar\n");
    puts_k("  nenhuma rede do WIFI.CFG apareceu no scan multi-canal\n");
    iwl_finish_log(fail("WIFI.CFG sem match"));
    return -1;
  }
  puts_k("  usando a rede \"");
  puts_k(iwl_cfg.ssid);
  puts_k("\" (psk do WIFI.CFG)\n");
  rc = iwl_connect();
  iwl_finish_log(rc);
  if (rc == 0) {
    puts_k("  Intel: auth/assoc ok; DHCP/IP exige TXQ de dados (proximo passo)\n");
  }
  return rc;
}

int iwl_cmd(void) {
  return iwl_start(0);
}
