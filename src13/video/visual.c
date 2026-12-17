/*
 * visual.c - Modo grafico
 * QEMU (-vga std, 16 MB) e v86 (WebAssembly, 16 MB) falam Bochs VBE.
 * Tenta 1920x1080, depois modos menores, em 32 bpp.
 * UEFI: usa o framebuffer GOP que o GRUB entregou (resolucao fixa).
 * Sem Bochs VBE: VGA modo 13h 320x200.
 */
#include "kthread.h"
#include <stdint.h>
#include "serial.h"
#include "shell.h"
#include "pic.h"
#include "ps2in.h"
#include "reboot.h"
#include "drives.h"
#include "mm.h"
#include "module.h"
#include "wine.h"
#include "kexports.h"
#include "net.h"
#include "sched.h"
int fs_held_by_me(void); /* kexports.c */
#include "irq.h"
#include "visual.h"
#include "prtscr.h"
#include "keymap.h"
#include "clip.h"
#include "bootinfo.h"
#include "fbcon.h"
#include "efistub.h"
#include "xhci.h"
#include "i2chid.h"
#include "vt.h"
#include "env.h"
#include "gpu.h"
#include "wfont.h"
#include "linkext.h"
#include "rec.h"
#include "smp.h"
#include "thermal.h"
#include "c_compiler/sox.h"
const char* sodos_version(void); /* kernel/version.c */

static inline void outl(uint16_t port, uint32_t v) {
  __asm__ volatile ("outl %0, %1" : : "a"(v), "Nd"(port));
}

static inline uint32_t inl(uint16_t port) {
  uint32_t v;
  __asm__ volatile ("inl %1, %0" : "=a"(v) : "Nd"(port));
  return v;
}

static uint32_t pci_cfg_read32(uint8_t bus, uint8_t dev, uint8_t fun, uint8_t off) {
  uint32_t addr = 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
                  ((uint32_t)fun << 8) | ((uint32_t)(off & 0xFCu));
  outl(0xCF8, addr);
  return inl(0xCFC);
}

static void pci_cfg_write32(uint8_t bus, uint8_t dev, uint8_t fun, uint8_t off, uint32_t val) {
  uint32_t addr = 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
                  ((uint32_t)fun << 8) | ((uint32_t)(off & 0xFCu));
  outl(0xCF8, addr);
  outl(0xCFC, val);
}

/* BAR0 memoria do primeiro dispositivo classe Display (PCI class 0x03).
 * id (se nao for NULL) recebe vendor << 16 | device. */
static uint32_t pci_find_display(uint32_t* id) {
  for (uint8_t dev = 0; dev < 32; dev++) {
    uint32_t vid = pci_cfg_read32(0, dev, 0, 0);
    if (vid == 0xFFFFFFFFu) continue;
    uint32_t cls = pci_cfg_read32(0, dev, 0, 0x08);
    if (((cls >> 24) & 0xFFu) != 0x03u) continue;
    uint32_t bar0 = pci_cfg_read32(0, dev, 0, 0x10);
    if (bar0 == 0 || bar0 == 0xFFFFFFFFu) continue;
    if (bar0 & 1u) continue;
    if (id) *id = (vid & 0xFFFFu) << 16 | vid >> 16;
    return bar0 & ~0xFu;
  }
  return 0;
}

static int lfb_probe_rw(volatile uint8_t* base) {
  volatile uint32_t* w = (volatile uint32_t*)base;
  uint32_t save = *w;
  uint32_t pat = 0x12345678u;
  *w = pat;
  int ok = (*w == pat);
  *w = save;
  return ok;
}

extern const uint8_t font8x8_basic[95][8];
extern const uint8_t font8x16_cp850[256][16];
extern uint32_t mod_depth;

/* Fonte 8x16 da BIOS (256 chars x 32 bytes na plane 2). */
static uint8_t vga_bios_font[256 * 32];
static int vga_bios_font_ok;
static int font_cell_w = 8;
static int font_cell_h = 16;

static void vga_font_plane_enter(void);
static void vga_font_plane_leave(void);
static void vga_restore_bios_font(void);

#define FB13_ADDR      0xA0000u
#define FB13_W         320u
#define FB13_H         200u

/* Bochs VBE (OSDev wiki) */
#define VBE_DISPI_IOPORT_INDEX     0x01CEu
#define VBE_DISPI_IOPORT_DATA      0x01CFu
#define VBE_DISPI_INDEX_ID         0x00u
#define VBE_DISPI_INDEX_XRES       0x01u
#define VBE_DISPI_INDEX_YRES       0x02u
#define VBE_DISPI_INDEX_BPP        0x03u
#define VBE_DISPI_INDEX_ENABLE     0x04u
#define VBE_DISPI_INDEX_VIRT_WIDTH 0x06u
#define VBE_DISPI_INDEX_VIRT_HEIGHT 0x07u
#define VBE_DISPI_INDEX_X_OFFSET   0x08u
#define VBE_DISPI_INDEX_Y_OFFSET   0x09u
#define VBE_DISPI_INDEX_VRAM_64K   0x0Au
#define VBE_DISPI_DISABLED         0x00u
#define VBE_DISPI_ENABLED          0x01u
#define VBE_DISPI_LFB_ENABLED      0x40u

#define BOCHS_LFB_PHYS           0xE0000000u

/* 1920x1080x32 com pagina dupla cabe em 16 MB (QEMU -vga std e v86). */
/* No UEFI a tabela vira a lista de modos da placa (efistub.c, gop_modes). */
#define GFX_MODE_MAX 12
static uint16_t gfx_mode_w[GFX_MODE_MAX] = { 1920u, 1600u, 1280u, 1024u, 800u, 640u };
static uint16_t gfx_mode_h[GFX_MODE_MAX] = { 1080u, 1200u, 1024u, 768u, 600u, 480u };
static char gfx_mode_txt[GFX_MODE_MAX][24];
static const char* gfx_mode_name[GFX_MODE_MAX] = {
  "1920x1080", "1600x1200", "1280x1024", "1024x768", "800x600", "640x480"
};
static int gfx_mode_n = 6;
#define GFX_MODE_N gfx_mode_n
/* -1 = a maior que couber (padrao ao abrir o win). Outro valor e a escolha do menu. */
static int gfx_mode_sel = -1;

/* BGRA em memoria: B,G,R,A — empacota em uint32 para APIs */
#define PIXA(r, g, b) \
  ((uint32_t)(uint8_t)(b) << 16 | (uint32_t)(uint8_t)(g) << 8 | (uint32_t)(uint8_t)(r) | (uint32_t)0xFFu << 24)

#define SCANCODE_LSHIFT  0x2A
#define SCANCODE_RSHIFT  0x36
#define SCANCODE_ESC     0x01

#define FONT_W  8
#define FONT_H  16

static inline void outb(uint16_t port, uint8_t data) {
  __asm__ volatile ("outb %0, %1" : : "a" (data), "Nd" (port));
}

static inline uint8_t inb(uint16_t port) {
  uint8_t data;
  __asm__ volatile ("inb %1, %0" : "=a" (data) : "Nd" (port));
  return data;
}

static inline void outw(uint16_t port, uint16_t v) {
  __asm__ volatile ("outw %0, %1" : : "a" (v), "Nd" (port));
}

static inline uint16_t inw(uint16_t port) {
  uint16_t v;
  __asm__ volatile ("inw %1, %0" : "=a" (v) : "Nd" (port));
  return v;
}

static void bochs_vbe_write(uint16_t index, uint16_t value) {
  outw(VBE_DISPI_IOPORT_INDEX, index);
  outw(VBE_DISPI_IOPORT_DATA, value);
}

static uint16_t bochs_vbe_read(uint16_t index) {
  outw(VBE_DISPI_IOPORT_INDEX, index);
  return inw(VBE_DISPI_IOPORT_DATA);
}

/* 1 = LFB 32 bpp (Bochs ou GOP); 0 = modo 13h 8 bpp */
static int gfx_bochs;
/* 1 = o LFB e o framebuffer GOP do UEFI: sem registros Bochs, sem troca de modo */
static int gfx_gop;
static int gfx_live;
/* 1 do inicio ao fim de uma sessao grafica, mesmo atras de uma tela do DOS
 * (gfx_live fica 0 nesse caso). So o TOP le, por win_vram_info. */
static int gfx_session_on;
static uint32_t gfx_w;
static uint32_t gfx_h;
static uint32_t gfx_pitch_bytes;
static volatile uint8_t* const fb13 = (volatile uint8_t*)FB13_ADDR;
static volatile uint8_t* gfx_lfb;

/* Segunda pagina de video (ou RAM em 1 MB) para desenhar fora da tela visivel. */
#define GFX_BACK_PHYS 0x100000u
static uint32_t gfx_draw_y0;
static uint32_t gfx_front_y;
static int gfx_dbuf;
static int gfx_offscreen;
static uint8_t* gfx_back;
/* Onde o gfx_offscreen desenha: 0 = gfx_back (o quadro do monitor). O print de
 * uma BOX (win_box_rgb) poe aqui um quadro so dele, e o gfx_back, que o present
 * e a seta da RIT (noutra CPU) leem, fica como esta. */
static uint8_t* gfx_alvo;
#define GFX_RAM (gfx_alvo ? gfx_alvo : gfx_back)
/* 1 so enquanto gfx_gpu_try() remonta o quadro para um driver de placa:
 * o driver usa o back buffer em RAM, entao a pagina dupla fica de fora. */
static int gfx_for_gpu;

static void set_palette_color(uint8_t index, uint8_t r, uint8_t g, uint8_t b) {
  outb(0x3C8, index);
  outb(0x3C9, r);
  outb(0x3C9, g);
  outb(0x3C9, b);
}

static void vga_mode13h(void) {
  outb(0x3D4, 0x11);
  outb(0x3D5, inb(0x3D5) & 0x7F);
  outb(0x3C2, 0x63);
  const uint8_t seq[] = { 0x03, 0x01, 0x0F, 0x00, 0x0E };
  for (int i = 0; i < 5; i++) {
    outb(0x3C4, i);
    outb(0x3C5, seq[i]);
  }
  const uint8_t crtc[] = {
    0x5F, 0x4F, 0x50, 0x82, 0x54, 0x80, 0xBF, 0x1F,
    0x00, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x9C, 0x8E, 0x8F, 0x28, 0x1F, 0x96, 0xB9, 0xA3, 0xFF
  };
  for (int i = 0; i < 25; i++) {
    outb(0x3D4, i);
    outb(0x3D5, crtc[i]);
  }
  for (int i = 0; i < 16; i++) {
    (void)inb(0x3DA);
    outb(0x3C0, i);
    outb(0x3C0, i);
  }
  (void)inb(0x3DA);
  outb(0x3C0, 0x20);
  const uint8_t gdc[] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x05, 0x0F, 0xFF };
  for (int i = 0; i < 9; i++) {
    outb(0x3CE, i);
    outb(0x3CF, gdc[i]);
  }
}

static void vga_font_plane_enter(void) {
  outb(0x3C4, 0x02);
  outb(0x3C5, 0x04);
  outb(0x3C4, 0x04);
  outb(0x3C5, 0x07);
  outb(0x3CE, 0x04);
  outb(0x3CF, 0x02);
  outb(0x3CE, 0x05);
  outb(0x3CF, 0x00);
  outb(0x3CE, 0x06);
  outb(0x3CF, 0x00);
}

static void vga_text_cursor_underline(void) {
  /* Cursor so nas 2 ultimas linhas do glifo 8x16 — evita a barra branca larga. */
  outb(0x3D4, 0x0A);
  outb(0x3D5, 0x0E);
  outb(0x3D4, 0x0B);
  outb(0x3D5, 0x0F);
}

static void vga_font_plane_leave(void) {
  outb(0x3C4, 0x00);
  outb(0x3C5, 0x03);
  outb(0x3C4, 0x01);
  outb(0x3C5, 0x00); /* 9 pontos (720x400), como o BIOS */
  outb(0x3C4, 0x02);
  outb(0x3C5, 0x03);
  outb(0x3C4, 0x03);
  outb(0x3C5, 0x00);
  outb(0x3C4, 0x04);
  outb(0x3C5, 0x02);
  outb(0x3CE, 0x04);
  outb(0x3CF, 0x00);
  outb(0x3CE, 0x05);
  outb(0x3CF, 0x10);
  outb(0x3CE, 0x06);
  outb(0x3CF, 0x0E);
  vga_text_cursor_underline();
}

/* Sem fonte na VGA (UEFI, ou BIOS que nao a deixou): usa a 8x16 embutida. */
static void font_load_builtin(void) {
  for (int ch = 0; ch < 256; ch++)
    for (int row = 0; row < 32; row++)
      vga_bios_font[ch * 32 + row] = row < 16 ? font8x16_cp850[ch][row] : 0;
  vga_bios_font_ok = 1;
}

/* A BIOS deixa a fonte CP437 (sem ã, õ, Á...). O SODOS usa CP850, a pagina
 * do DOS em portugues: a fonte embutida vai para a VGA no boot e volta para
 * la a cada saida do modo grafico. */
void vga_capture_bios_font(void) {
  font_load_builtin();
  if (!vga_legacy()) {
    serial_puts("[vga] UEFI: fonte 8x16 CP850 embutida\n");
    return;
  }
  vga_restore_bios_font();
  serial_puts("[vga] fonte 8x16 CP850 carregada\n");
}

static void vga_restore_bios_font(void) {
  volatile uint8_t* vga = (volatile uint8_t*)0xA0000;
  vga_font_plane_enter();
  if (vga_bios_font_ok) {
    for (int i = 0; i < 256 * 32; i++)
      vga[i] = vga_bios_font[i];
  } else {
    for (int ch = 0; ch < 256; ch++) {
      volatile uint8_t* dst = vga + ch * 32;
      const uint8_t* src = (ch >= 32 && ch <= 126) ? font8x8_basic[ch - 32] : 0;
      for (int row = 0; row < 32; row++) {
        if (src && row < 16)
          dst[row] = (row < 8) ? src[row] : 0;
        else
          dst[row] = 0;
      }
    }
  }
  vga_font_plane_leave();
}

/* Modo texto 80x25, 9 pontos, 720x400 — o mesmo do VGA BIOS (DOS). */
static void vga_mode_text(void) {
  outb(0x3C2, 0x67);
  outb(0x3D4, 0x11);
  outb(0x3D5, inb(0x3D5) & 0x7F);
  static const uint8_t crtc_mode3[] = {
    0x5F, 0x4F, 0x50, 0x82, 0x55, 0x81, 0xBF, 0x1F,
    0x00, 0x4F, 0x0D, 0x0E, 0x00, 0x00, 0x00, 0x00,
    0x9C, 0x8E, 0x8F, 0x28, 0x1F, 0x96, 0xB9, 0xA3, 0xFF
  };
  for (int i = 0; i < 25; i++) {
    outb(0x3D4, i);
    outb(0x3D5, crtc_mode3[i]);
  }
  static const uint8_t seq_mode3[] = { 0x03, 0x00, 0x03, 0x00, 0x02 };
  for (int i = 0; i < 5; i++) {
    outb(0x3C4, i);
    outb(0x3C5, seq_mode3[i]);
  }
  static const uint8_t gdc_mode3[] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x0E, 0x00, 0xFF };
  for (int i = 0; i < 9; i++) {
    outb(0x3CE, i);
    outb(0x3CF, gdc_mode3[i]);
  }
  (void)inb(0x3DA);
  for (int i = 0; i < 16; i++) {
    outb(0x3C0, i);
    outb(0x3C0, i);
  }
  outb(0x3C0, 0x10);
  outb(0x3C0, 0x0C);
  outb(0x3C0, 0x11);
  outb(0x3C0, 0x00);
  outb(0x3C0, 0x12);
  outb(0x3C0, 0x0F);
  outb(0x3C0, 0x13);
  outb(0x3C0, 0x08);
  outb(0x3C0, 0x14);
  outb(0x3C0, 0x00);
  (void)inb(0x3DA);
  outb(0x3C0, 0x20);
  vga_restore_bios_font();
  vga_text_cursor_underline();
}

static void vga_dac_restore_std16(void) {
  static const uint8_t rgb[16][3] = {
    {0, 0, 0}, {0, 0, 42}, {0, 42, 0}, {0, 42, 42},
    {42, 0, 0}, {42, 0, 42}, {42, 21, 0}, {42, 42, 42},
    {21, 21, 21}, {21, 21, 63}, {21, 63, 21}, {21, 63, 63},
    {63, 21, 21}, {63, 21, 63}, {63, 63, 21}, {63, 63, 63}
  };
  for (int i = 0; i < 16; i++) {
    outb(0x3C8, (uint8_t)i);
    outb(0x3C9, rgb[i][0]);
    outb(0x3C9, rgb[i][1]);
    outb(0x3C9, rgb[i][2]);
  }
}

void vga_force_text_mode(void) {
  if (!vga_legacy()) {
    fbcon_suspend(0);
    return;
  }
  bochs_vbe_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
  vga_mode_text();
  vga_dac_restore_std16();
}

static void serial_u16(uint16_t v) {
  char buf[8];
  int i = (int)sizeof(buf) - 1;
  buf[i] = '\0';
  if (v == 0) {
    serial_puts("0");
    return;
  }
  while (v && i > 0) {
    buf[--i] = (char)('0' + (v % 10u));
    v = (uint16_t)(v / 10u);
  }
  serial_puts(buf + i);
}

/* 1 se o indice 0x0A trouxe um tamanho crivel (v86 e QEMU). */
static int bochs_vram_bytes(uint32_t* out) {
  uint16_t vram64 = bochs_vbe_read(VBE_DISPI_INDEX_VRAM_64K);
  /* No Bochs/QEMU 0x0A e a VRAM em unidades de 64 KiB.  No VirtualBox o
   * mesmo indice e VBE_DISPI_INDEX_VBOX_VIDEO e devolve 1; 64 KiB nao cabe
   * nem o modo 640x480x32.  Nesse caso trate como desconhecido e deixe a
   * verificacao de XRES/YRES/BPP decidir. */
  if (vram64 <= 1u || vram64 >= 4096u) return 0;
  *out = (uint32_t)vram64 << 16;
  return 1;
}

static int bochs_present(void) {
  uint16_t id = bochs_vbe_read(VBE_DISPI_INDEX_ID);
  return !(id == 0 || id == 0xFFFFu || (id & 0xFF00u) != 0xB000u);
}

/* Programa um modo 32 bpp. Altura virtual = altura visivel: o dobro
 * fazia o QEMU esticar a imagem na janela. */
static int bochs_program(uint16_t w, uint16_t h) {
  uint32_t vram = 0;
  uint16_t vw;
  uint32_t need = (uint32_t)w * (uint32_t)h * 4u;

  bochs_vbe_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
  bochs_vbe_write(VBE_DISPI_INDEX_X_OFFSET, 0);
  bochs_vbe_write(VBE_DISPI_INDEX_Y_OFFSET, 0);
  bochs_vbe_write(VBE_DISPI_INDEX_XRES, w);
  bochs_vbe_write(VBE_DISPI_INDEX_YRES, h);
  bochs_vbe_write(VBE_DISPI_INDEX_BPP, 32);
  bochs_vbe_write(VBE_DISPI_INDEX_VIRT_WIDTH, w);
  bochs_vbe_write(VBE_DISPI_INDEX_VIRT_HEIGHT, h);
  bochs_vbe_write(VBE_DISPI_INDEX_ENABLE,
                  (uint16_t)(VBE_DISPI_ENABLED | VBE_DISPI_LFB_ENABLED));
  bochs_vbe_write(VBE_DISPI_INDEX_X_OFFSET, 0);
  bochs_vbe_write(VBE_DISPI_INDEX_Y_OFFSET, 0);
  if (bochs_vbe_read(VBE_DISPI_INDEX_VIRT_WIDTH) != w)
    bochs_vbe_write(VBE_DISPI_INDEX_VIRT_WIDTH, w);
  if (bochs_vbe_read(VBE_DISPI_INDEX_VIRT_HEIGHT) != h)
    bochs_vbe_write(VBE_DISPI_INDEX_VIRT_HEIGHT, h);

  if (bochs_vbe_read(VBE_DISPI_INDEX_XRES) != w ||
      bochs_vbe_read(VBE_DISPI_INDEX_YRES) != h ||
      bochs_vbe_read(VBE_DISPI_INDEX_BPP) != 32) {
    bochs_vbe_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
    return 0;
  }
  if (bochs_vram_bytes(&vram) && vram < need) {
    bochs_vbe_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
    return 0;
  }

  gfx_w = w;
  gfx_h = h;
  vw = bochs_vbe_read(VBE_DISPI_INDEX_VIRT_WIDTH);
  /* v86 devolve a largura da tela; valor 0 ou 1 nao e pitch. */
  if (vw < w || vw > 4096u) vw = w;
  gfx_pitch_bytes = (uint32_t)vw * 4u;
  return 1;
}

static int bochs_bind_lfb(void) {
  /* QEMU e v86: LFB em 0xE0000000. BAR PCI depois, para nao aceitar BAR errado. */
  uint32_t cand[4];
  int nc = 0;
  int j;
  cand[nc++] = BOCHS_LFB_PHYS;
  {
    uint32_t bar = pci_find_display(0);
    if (bar && bar != BOCHS_LFB_PHYS) cand[nc++] = bar;
  }
  cand[nc++] = 0xFD000000u;
  for (j = 0; j < nc; j++) {
    int k;
    for (k = 0; k < j; k++)
      if (cand[k] == cand[j]) break;
    if (k < j) continue;
    gfx_lfb = (volatile uint8_t*)(uint32_t)cand[j];
    serial_puts("[visual] teste LFB em 0x");
    serial_hex32(cand[j]);
    serial_puts("\n");
    if (lfb_probe_rw(gfx_lfb)) {
      serial_puts("[visual] LFB R/W OK; pitch=");
      serial_hex32(gfx_pitch_bytes);
      serial_puts("\n");
      /* 16 MB: a VRAM inteira do Bochs VBE, para qualquer modo de video. */
      if (mm_map_wc((uint64_t)cand[j], 16u << 20) > 0)
        serial_puts("[visual] LFB write-combining\n");
      gfx_bochs = 1;
      return 1;
    }
  }
  return 0;
}

static int bochs_try_mode(void) {
  int i;
  int want = gfx_mode_sel;
  if (!bochs_present()) {
    serial_puts("[visual] Bochs VBE nao detectado, usando 320x200 (modo 13h)\n");
    gfx_mode_sel = -1;
    return 0;
  }

  {
    int seq[8];
    int nseq = 0;
    int step;
    if (want >= 0 && want < GFX_MODE_N)
      seq[nseq++] = want;
    for (i = 0; i < GFX_MODE_N; i++) {
      if (nseq && i == seq[0]) continue;
      seq[nseq++] = i;
    }
    for (step = 0; step < nseq; step++) {
      i = seq[step];
      if (!bochs_program(gfx_mode_w[i], gfx_mode_h[i])) {
        serial_puts("[visual] modo recusado ");
        serial_u16(gfx_mode_w[i]);
        serial_puts("x");
        serial_u16(gfx_mode_h[i]);
        serial_puts("\n");
        continue;
      }
      if (!bochs_bind_lfb()) {
        serial_puts("[visual] nenhum endereco LFB respondeu — fallback 13h\n");
        bochs_vbe_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
        gfx_lfb = 0;
        gfx_mode_sel = -1;
        return 0;
      }
      serial_puts("[visual] modo ");
      serial_u16(gfx_mode_w[i]);
      serial_puts("x");
      serial_u16(gfx_mode_h[i]);
      serial_puts("x32\n");
      /* So guarda a escolha se ela entrou. Senao a proxima abertura volta ao padrao. */
      gfx_mode_sel = (want >= 0 && i == want) ? i : -1;
      return 1;
    }
  }

  serial_puts("[visual] nenhum modo Bochs coube, usando 320x200 (modo 13h)\n");
  bochs_vbe_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
  gfx_mode_sel = -1;
  return 0;
}

/* So o kernel_multiboot.elf tem efistub.o; no kernel.elf o simbolo e 0. */
extern const struct efistub_video* efistub_video(void) __attribute__((weak));

/* Escolha feita no WIN que so vale no proximo boot (GOP). 0 = nenhuma;
 * 0xFFFF = "Padrao" (tela=auto). */
static uint16_t gop_pend_w, gop_pend_h;

static void gop_mode_label(int i) {
  char* t = gfx_mode_txt[i];
  int n = 0;
  uint32_t v[2];
  int k;
  v[0] = gfx_mode_w[i];
  v[1] = gfx_mode_h[i];
  for (k = 0; k < 2; k++) {
    char d[6];
    int m = 0;
    uint32_t x = v[k];
    do { d[m++] = (char)('0' + x % 10u); x /= 10u; } while (x && m < 5);
    while (m) t[n++] = d[--m];
    if (k == 0) t[n++] = 'x';
  }
  if (gop_pend_w == gfx_mode_w[i] && gop_pend_h == gfx_mode_h[i]) {
    const char* s = " (reinicie)";
    while (*s && n < 23) t[n++] = *s++;
  }
  t[n] = 0;
  gfx_mode_name[i] = t;
}

/* UEFI: a lista de resolucoes e a dos modos da placa (GOP), maiores
 * primeiro, sem repetir e sem os menores que 640x480. Trocar so vale no
 * proximo boot: o firmware liga o modo antes do kernel (efistub.c). */
static void gop_modes(void) {
  const struct efistub_video* ev = efistub_video ? efistub_video() : 0;
  uint32_t i;
  int j, k;
  if (!ev) return;
  gfx_mode_n = 0;
  for (i = 0; i < ev->n; i++) {
    uint16_t w = ev->w[i], h = ev->h[i];
    if (w < 640 || h < 480) continue;
    for (j = 0; j < gfx_mode_n; j++)
      if (gfx_mode_w[j] == w && gfx_mode_h[j] == h) break;
    if (j < gfx_mode_n) continue;
    /* insere ordenado por area (maior primeiro) */
    for (j = 0; j < gfx_mode_n; j++)
      if ((uint32_t)w * h > (uint32_t)gfx_mode_w[j] * gfx_mode_h[j]) break;
    if (j >= GFX_MODE_MAX) continue;
    if (gfx_mode_n == GFX_MODE_MAX) gfx_mode_n--;
    for (k = gfx_mode_n; k > j; k--) {
      gfx_mode_w[k] = gfx_mode_w[k - 1];
      gfx_mode_h[k] = gfx_mode_h[k - 1];
    }
    gfx_mode_w[j] = w;
    gfx_mode_h[j] = h;
    gfx_mode_n++;
  }
  for (j = 0; j < gfx_mode_n; j++) gop_mode_label(j);
}

/* Grava D:\SODOS\TELA.CFG (tela=LxA ou tela=auto) para o proximo boot. */
static int gop_mode_save(int sel) {
  char t[32] = "tela=";
  int n = 5;
  int j;
  if (sel < 0) {
    const char* s = "auto\r\n";
    while (*s) t[n++] = *s++;
  } else {
    const char* s = gfx_mode_txt[sel];
    while (*s && *s != ' ') t[n++] = *s++;
    t[n++] = '\r';
    t[n++] = '\n';
  }
  t[n] = 0;
  if (file_save("D:\\SODOS\\TELA.CFG", t, n) != 0) {
    serial_puts("[visual] nao gravou D:\\SODOS\\TELA.CFG\n");
    return 0;
  }
  if (sel < 0) {
    gop_pend_w = gop_pend_h = 0xFFFFu;
  } else {
    gop_pend_w = gfx_mode_w[sel];
    gop_pend_h = gfx_mode_h[sel];
  }
  /* escolher a que ja esta na tela desfaz a pendencia */
  if (gop_pend_w == (uint16_t)gfx_w && gop_pend_h == (uint16_t)gfx_h) gop_pend_w = gop_pend_h = 0;
  for (j = 0; j < gfx_mode_n; j++) gop_mode_label(j);
  serial_puts("[visual] D:\\SODOS\\TELA.CFG: ");
  serial_puts(t);
  return 1;
}

/* UEFI: o framebuffer que o firmware ligou antes do kernel (efistub.c, com
 * o \SODOS\TELA.CFG) ou o que o GRUB pediu ao GOP. Nao troca sem reiniciar. */
static int gop_try_mode(void) {
  const struct BootInfo* bi = bootinfo_get();
  const struct efistub_video* ev;
  int j;
  if (vga_legacy() || !bi || !bi->fb_addr || bi->fb_bpp != 32) return 0;
  gfx_lfb = (volatile uint8_t*)(uintptr_t)bi->fb_addr;
  gfx_w = bi->fb_width;
  gfx_h = bi->fb_height;
  gfx_pitch_bytes = bi->fb_pitch;
  gfx_bochs = 1;
  gfx_gop = 1;
  gfx_mode_sel = -1;
  gop_modes();
  /* tela=LxA no TELA.CFG: a marca fica na resolucao, nao em "Padrao" */
  ev = efistub_video ? efistub_video() : 0;
  if (ev && ev->from_cfg)
    for (j = 0; j < gfx_mode_n; j++)
      if (gfx_mode_w[j] == gfx_w && gfx_mode_h[j] == gfx_h) gfx_mode_sel = j;
  serial_puts("[visual] GOP ");
  serial_u16((uint16_t)gfx_w);
  serial_puts("x");
  serial_u16((uint16_t)gfx_h);
  serial_puts("x32\n");
  return 1;
}

static void bochs_disable_if_needed(void) {
  if (gfx_gop) {
    gfx_gop = 0;
    gfx_bochs = 0;
    return;
  }
  if (gfx_bochs) {
    bochs_vbe_write(VBE_DISPI_INDEX_X_OFFSET, 0);
    bochs_vbe_write(VBE_DISPI_INDEX_Y_OFFSET, 0);
    bochs_vbe_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
    gfx_bochs = 0;
  }
}

/* 1 se a escolha muda a tela. sel < 0 pede de novo a maior que couber. */
static int gfx_mode_pick(int sel) {
  if (gfx_gop) {
    /* GOP: o modo so muda no proximo boot. Grava e fica na mesma tela. */
    if (sel >= gfx_mode_n) return 0;
    if (gop_mode_save(sel)) gfx_mode_sel = sel;
    return 0;
  }
  if (sel < 0) {
    if (gfx_mode_sel < 0) return 0;
    gfx_mode_sel = -1;
    return 1;
  }
  if (sel >= GFX_MODE_N) return 0;
  if (gfx_mode_sel == sel) return 0;
  if (gfx_mode_sel < 0 &&
      (uint32_t)gfx_w == gfx_mode_w[sel] && (uint32_t)gfx_h == gfx_mode_h[sel])
    return 0;
  gfx_mode_sel = sel;
  return 1;
}

static volatile uint8_t* gfx_at(int x, int y) {
  if (gfx_offscreen)
    return GFX_RAM + ((uint32_t)y * gfx_w + (uint32_t)x) * (gfx_bochs ? 4u : 1u);
  if (gfx_bochs)
    return gfx_lfb + ((uint32_t)y + gfx_draw_y0) * gfx_pitch_bytes + (uint32_t)x * 4u;
  return fb13 + (uint32_t)y * FB13_W + (uint32_t)x;
}

static void put_pixel(int x, int y, uint32_t c) {
  volatile uint8_t* p;
  if (x < 0 || y < 0 || (uint32_t)x >= gfx_w || (uint32_t)y >= gfx_h) return;
  p = gfx_at(x, y);
  if (gfx_bochs) {
    p[0] = (uint8_t)((c >> 16) & 0xFFu);
    p[1] = (uint8_t)((c >> 8) & 0xFFu);
    p[2] = (uint8_t)(c & 0xFFu);
    p[3] = (uint8_t)((c >> 24) & 0xFFu);
  } else {
    *p = (uint8_t)(c & 0xFFu);
  }
}

static uint32_t get_pixel(int x, int y) {
  volatile uint8_t* p;
  if (x < 0 || y < 0 || (uint32_t)x >= gfx_w || (uint32_t)y >= gfx_h) return 0;
  p = gfx_at(x, y);
  if (gfx_bochs)
    return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | (uint32_t)p[2] | (uint32_t)p[3] << 24;
  return (uint32_t)(*p);
}

static uint32_t pix32(uint32_t c) {
  return (uint32_t)((c >> 16) & 0xFFu) |
         (uint32_t)((c >> 8) & 0xFFu) << 8 |
         (uint32_t)(c & 0xFFu) << 16 |
         (uint32_t)((c >> 24) & 0xFFu) << 24;
}

static void fill32(volatile uint32_t* dst, uint32_t v, uint32_t n) {
  __asm__ volatile ("rep stosl" : "+D"(dst), "+c"(n) : "a"(v) : "memory");
}

static void gfx_clear(uint32_t c) {
  if (gfx_bochs) {
    uint32_t w32 = pix32(c);
    uint32_t y;
    for (y = 0; y < gfx_h; y++) {
      volatile uint32_t* row = gfx_offscreen
        ? (volatile uint32_t*)(GFX_RAM + y * gfx_w * 4u)
        : (volatile uint32_t*)(gfx_lfb + (y + gfx_draw_y0) * gfx_pitch_bytes);
      fill32(row, w32, gfx_w);
    }
  } else {
    uint8_t v = (uint8_t)(c & 0xFFu);
    volatile uint8_t* dst = gfx_offscreen ? GFX_RAM : fb13;
    uint32_t n = gfx_w * gfx_h;
    uint32_t i;
    for (i = 0; i < n; i++) dst[i] = v;
  }
}

/* ---------------------------------------------------------------------------
 * Temas (Configuracoes > Temas, TEMAS.EXE).
 *
 * Cada tema e uma pasta \SODOS\ICONS\<NOME> com TEMA.CFG (cores, estilo) e os
 * icones NOME.ICN. A escolha do usuario fica em D:\SODOS\TEMA.CFG
 * ("tema=MODERNO"); sem esse arquivo vale CLASSICO, que e o WIN de sempre: as
 * cores abaixo sao as dele e os icones continuam desenhados pelo kernel. Chave
 * que falta no TEMA.CFG de um tema fica com o valor classico, entao um tema
 * novo so precisa dizer o que muda.
 * Em 8bpp (modo 13h) nao ha mistura: tudo fica solido e sem icones de arquivo.
 * ------------------------------------------------------------------------- */
struct ui_theme {
  uint32_t bar, panel, title_a, title_i, text, ttext, dim, accent, border;
  uint32_t hot, hot_text, close, tbtn, desk, label, label_sh;
  int bar_a, panel_a, radius, label_sh_on, icon_px;
  int modern;          /* estilo=moderno: claro, chapado, cantos maiores */
  int icons;           /* icones=arquivo: usa os .ICN da pasta */
  char plate[12];      /* prato atras dos icones do desktop (FUNDO) */
  /* widgets dos programas (GUI.DLL, k_ui_theme) */
  uint32_t w_face, w_bg, w_panel, w_text, w_dim, w_dis, w_sel, w_sel_text, w_field,
      w_border, w_accent;
  int w_radius, w_btn_h, w_row_h;
  char name[16];       /* pasta em \SODOS\ICONS */
  char dir[40];        /* "X:\SODOS\ICONS\NOME\" ou "" */
  uint32_t gen;        /* muda a cada troca: programas redesenham */
  /* 2026-12-04 (temas XP e Glasses). Zero = como antes. */
  uint32_t title_a2, title_i2, bar2;   /* fim do degrade (titulo2, tituloin2, barra2) */
  uint32_t start, start2, start_text;  /* botao Iniciar (iniciar, iniciar2, iniciartexto) */
  uint32_t bar_text, bar_dim;          /* texto da barra (barratexto, barrafraco) */
  int title_g, title_ig, bar_g, start_on, start_g, start_text_on, bar_text_on, bar_dim_on;
  int title_alpha;     /* 0 = opaco; senao 1..254 (tituloalfa / titulotransparencia) */
  char start_label[12];/* iniciarrotulo: texto dentro do botao (SODOS) em vez do "S" */
  char icon_dir[40];   /* iconesde=OUTRO: icones da pasta de outro tema */
  int glass_b;         /* bordavidro: moldura de vidro em volta da janela (px) */
  int plate_glass;     /* prato=VIDRO: prato dos icones e o fundo borrado */
  uint32_t plate_tint; /* pratocor (BRANCO se faltar) */
  int plate_tint_a;    /* 0..255; pratotransparencia em % (75% se faltar) */
  int plate_tint_on;
};

static const struct ui_theme ui_th_classic = {
  0x0B1522u, 0x101C2Bu, 0x16283Eu, 0x1B2230u, 0xE8F0FAu, 0xE8F0FAu, 0x93A8C4u,
  0x2F80D0u, 0x2E4A6Cu, 0x2F80D0u, 0xE8F0FAu, 0xC23440u, 0x3A4250u, 0, 0xFFFFFFu, 0,
  205, 230, 8, 1, 32,
  0, 0, "",
  0xC0C0C0u, 0xC0C0C0u, 0xD4D0C8u, 0x000000u, 0x404040u, 0x808080u, 0x000080u,
  0xFFFFFFu, 0xFFFFFFu, 0x808080u, 0x000080u,
  0, 0, 0,
  "CLASSICO", "", 0
};
static struct ui_theme ui_th = {
  0x0B1522u, 0x101C2Bu, 0x16283Eu, 0x1B2230u, 0xE8F0FAu, 0xE8F0FAu, 0x93A8C4u,
  0x2F80D0u, 0x2E4A6Cu, 0x2F80D0u, 0xE8F0FAu, 0xC23440u, 0x3A4250u, 0, 0xFFFFFFu, 0,
  205, 230, 8, 1, 32,
  0, 0, "",
  0xC0C0C0u, 0xC0C0C0u, 0xD4D0C8u, 0x000000u, 0x404040u, 0x808080u, 0x000080u,
  0xFFFFFFu, 0xFFFFFFu, 0x808080u, 0x000080u,
  0, 0, 0,
  "CLASSICO", "", 0
};

#define UI_BAR        ui_th.bar
#define UI_BAR_A      ui_th.bar_a
#define UI_PANEL      ui_th.panel
#define UI_PANEL_A    ui_th.panel_a
#define UI_TITLE_A    ui_th.title_a
#define UI_TITLE_I    ui_th.title_i
#define UI_TEXT       ui_th.text
#define UI_TTEXT      ui_th.ttext
#define UI_DIM        ui_th.dim
#define UI_ACCENT     ui_th.accent
#define UI_BORDER     ui_th.border
#define UI_HOT        ui_th.hot
#define UI_HOT_TEXT   ui_th.hot_text
#define UI_RADIUS     ui_th.radius

static int th_streq(const char* a, const char* b) {
  while (*a && *a == *b) {
    a++;
    b++;
  }
  return *a == *b;
}

static void th_copy(char* d, int max, const char* s, int n) {
  int i;
  for (i = 0; i < n && s[i] && i < max - 1; i++) {
    char c = s[i];
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    d[i] = c;
  }
  d[i] = 0;
}

static int th_hex(const char* s, int n, uint32_t* out) {
  uint32_t v = 0;
  int i;
  if (n >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
    s += 2;
    n -= 2;
  }
  if (n < 6) return 0;
  for (i = 0; i < 6; i++) {
    char c = s[i];
    int d;
    if (c >= '0' && c <= '9') d = c - '0';
    else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
    else return 0;
    v = v * 16u + (uint32_t)d;
  }
  *out = v;
  return 1;
}

static int th_int(const char* s, int n) {
  int v = 0, i;
  for (i = 0; i < n && s[i] >= '0' && s[i] <= '9'; i++) v = v * 10 + (s[i] - '0');
  return v;
}

/* Cor por nome, para o TEMA.SET ("SET BARRA=AZUL"). Os tons puxam para os do
 * XP e do Vista; quem quiser outro usa o hexadecimal. */
static const struct { const char* n; uint32_t c; } th_names[] = {
  {"azul", 0x245EDCu},     {"azulclaro", 0x6FA8F5u}, {"azulescuro", 0x0A246Au},
  {"verde", 0x3C9A3Cu},    {"verdeclaro", 0x7BC86Fu},{"verdeescuro", 0x24702Au},
  {"branco", 0xFFFFFFu},   {"preto", 0x000000u},     {"cinza", 0x808080u},
  {"cinzaclaro", 0xD4D0C8u},{"cinzaescuro", 0x3C3C3Cu},{"prata", 0xC0C0C0u},
  {"grafite", 0x2B2F36u},  {"vermelho", 0xE0432Bu},  {"laranja", 0xF08A24u},
  {"amarelo", 0xF2C200u},  {"bege", 0xECE9D8u},      {"roxo", 0x7B4FA0u},
  {"vidro", 0x9CC3E6u},    {"vidroescuro", 0x1E2A38u},
};

/* Hexadecimal (RRGGBB, com ou sem 0x/#) ou nome da tabela acima. */
static int th_color(const char* s, int n, uint32_t* out) {
  char low[16];
  int i, k;
  if (n > 0 && s[0] == '#') {
    s++;
    n--;
  }
  if (th_hex(s, n, out)) return 1;
  if (n <= 0 || n >= (int)sizeof(low)) return 0;
  for (i = 0, k = 0; i < n; i++) {
    char c = s[i];
    if (c == '_' || c == ' ' || c == '-') continue;
    low[k++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
  }
  low[k] = 0;
  for (i = 0; i < (int)(sizeof(th_names) / sizeof(th_names[0])); i++)
    if (th_streq(low, th_names[i].n)) {
      *out = th_names[i].c;
      return 1;
    }
  return 0;
}

/* "30%" ou "30" -> 30 (0..100). */
static int th_pct(const char* s, int n) {
  int v = th_int(s, n);
  return v > 100 ? 100 : v;
}

static int th_find_dir(const char* name, char* out, int max);

/* Uma linha chave=valor do TEMA.CFG da pasta do tema. */
static void th_key(struct ui_theme* t, const char* k, int kn, const char* v, int vn) {
  static const struct { const char* k; int off; } cols[] = {
#define TC(n, f) { n, (int)__builtin_offsetof(struct ui_theme, f) }
    TC("barra", bar), TC("painel", panel), TC("titulo", title_a), TC("tituloin", title_i),
    TC("texto", text), TC("textotitulo", ttext), TC("fraco", dim), TC("destaque", accent),
    TC("borda", border), TC("realce", hot), TC("realcetexto", hot_text),
    TC("fechar", close), TC("botaotitulo", tbtn), TC("desk", desk), TC("rotulo", label),
    TC("w_face", w_face), TC("w_bg", w_bg), TC("w_panel", w_panel), TC("w_texto", w_text),
    TC("w_fraco", w_dim), TC("w_desab", w_dis), TC("w_sel", w_sel),
    TC("w_seltexto", w_sel_text), TC("w_campo", w_field), TC("w_borda", w_border),
    TC("w_destaque", w_accent),
#undef TC
  };
  char key[32];
  int i, j;
  if (kn <= 0 || kn >= (int)sizeof(key)) return;
  /* minusculas; no TEMA.SET "BARRA_TRANSPARENCIA" = "barratransparencia"
   * (o "_" so fica nas chaves w_*) */
  for (i = 0, j = 0; i < kn; i++) {
    char c = k[i];
    if (c == '_' && !(j == 1 && key[0] == 'w')) continue;
    key[j++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
  }
  key[j] = 0;
  for (i = 0; i < (int)(sizeof(cols) / sizeof(cols[0])); i++) {
    if (th_streq(key, cols[i].k)) {
      th_color(v, vn, (uint32_t*)((char*)t + cols[i].off));
      return;
    }
  }
  /* degrade, botao Iniciar e transparencias (temas XP e Glasses) */
  if (th_streq(key, "titulo2")) { t->title_g = th_color(v, vn, &t->title_a2); return; }
  if (th_streq(key, "tituloin2")) { t->title_ig = th_color(v, vn, &t->title_i2); return; }
  if (th_streq(key, "barra2")) { t->bar_g = th_color(v, vn, &t->bar2); return; }
  if (th_streq(key, "barratexto")) { t->bar_text_on = th_color(v, vn, &t->bar_text); return; }
  if (th_streq(key, "barrafraco")) { t->bar_dim_on = th_color(v, vn, &t->bar_dim); return; }
  if (th_streq(key, "iniciar")) { t->start_on = th_color(v, vn, &t->start); return; }
  if (th_streq(key, "iniciar2")) { t->start_g = th_color(v, vn, &t->start2); return; }
  if (th_streq(key, "iniciartexto")) {
    t->start_text_on = th_color(v, vn, &t->start_text);
    return;
  }
  if (th_streq(key, "iniciarrotulo")) {
    for (i = 0; i < vn && i < (int)sizeof(t->start_label) - 1; i++) t->start_label[i] = v[i];
    t->start_label[i] = 0;
    return;
  }
  if (th_streq(key, "iconesde")) {
    char nm[16];
    th_copy(nm, (int)sizeof(nm), v, vn);
    for (i = 0; nm[i]; i++)
      if (nm[i] == '\\' || nm[i] == '/' || nm[i] == ':' || nm[i] == '.') return;
    if (!th_find_dir(nm, t->icon_dir, (int)sizeof(t->icon_dir))) t->icon_dir[0] = 0;
    return;
  }
  if (th_streq(key, "bordavidro")) {
    t->glass_b = th_int(v, vn);
    if (t->glass_b > 12) t->glass_b = 12;
    return;
  }
  if (th_streq(key, "tituloalfa")) {
    t->title_alpha = th_int(v, vn);
    if (t->title_alpha >= 255) t->title_alpha = 0;
    return;
  }
  /* transparencia em %: 0 = opaco, 100 = invisivel */
  if (th_streq(key, "titulotransparencia") || th_streq(key, "barratransparencia") ||
      th_streq(key, "paineltransparencia")) {
    int a = 255 - th_pct(v, vn) * 255 / 100;
    if (a < 16) a = 16;   /* sumir de vez nao ajuda ninguem */
    if (key[0] == 't') t->title_alpha = a >= 255 ? 0 : a;
    else if (key[0] == 'b') t->bar_a = a;
    else t->panel_a = a;
    return;
  }
  if (th_streq(key, "estilo")) t->modern = vn >= 7 && (v[0] == 'm' || v[0] == 'M');
  else if (th_streq(key, "icones")) t->icons = vn >= 7 && (v[0] == 'a' || v[0] == 'A');
  else if (th_streq(key, "prato")) {
    th_copy(t->plate, (int)sizeof(t->plate), v, vn);
    t->plate_glass = th_streq(t->plate, "VIDRO");
  } else if (th_streq(key, "pratocor")) {
    t->plate_tint_on = th_color(v, vn, &t->plate_tint);
  } else if (th_streq(key, "pratotransparencia")) {
    t->plate_tint_a = 255 - th_pct(v, vn) * 255 / 100;
    if (t->plate_tint_a < 1) t->plate_tint_a = 1;
  }
  else if (th_streq(key, "rotulosombra")) {
    t->label_sh_on = th_color(v, vn, &t->label_sh);
  } else if (th_streq(key, "barraalfa")) t->bar_a = th_int(v, vn);
  else if (th_streq(key, "painelalfa")) t->panel_a = th_int(v, vn);
  else if (th_streq(key, "raio")) t->radius = th_int(v, vn);
  else if (th_streq(key, "icone")) t->icon_px = th_int(v, vn);
  else if (th_streq(key, "w_raio")) t->w_radius = th_int(v, vn);
  else if (th_streq(key, "w_btn")) t->w_btn_h = th_int(v, vn);
  else if (th_streq(key, "w_linha")) t->w_row_h = th_int(v, vn);
}

/* Le chave=valor de um arquivo de texto; ';' e '#' comecam comentario. */
static void th_parse(const char* cfg, int n, struct ui_theme* t, char* tema, int tmax) {
  int i = 0;
  while (i < n) {
    int j = i, e, kq;
    while (j < n && cfg[j] != '\n' && cfg[j] != '\r') j++;
    while (i < j && (cfg[i] == ' ' || cfg[i] == '\t')) i++;
    /* TEMA.SET: "SET CHAVE=VALOR", como no AUTOEXEC; "REM" e comentario */
    if (j - i > 4 && (cfg[i] | 32) == 's' && (cfg[i + 1] | 32) == 'e' &&
        (cfg[i + 2] | 32) == 't' && (cfg[i + 3] == ' ' || cfg[i + 3] == '\t')) {
      i += 4;
      while (i < j && (cfg[i] == ' ' || cfg[i] == '\t')) i++;
    }
    if (j - i >= 3 && (cfg[i] | 32) == 'r' && (cfg[i + 1] | 32) == 'e' &&
        (cfg[i + 2] | 32) == 'm' && (j - i == 3 || cfg[i + 3] == ' ')) i = j;
    if (i < j && cfg[i] != ';' && cfg[i] != '#') {
      for (kq = i; kq < j && cfg[kq] != '='; kq++) { }
      if (kq < j) {
        int ke = kq, vs = kq + 1;
        while (ke > i && cfg[ke - 1] == ' ') ke--;
        while (vs < j && cfg[vs] == ' ') vs++;
        e = j;
        while (e > vs && (cfg[e - 1] == ' ' || cfg[e - 1] == '\t')) e--;
        if (tema && ke - i == 4 && (cfg[i] == 't' || cfg[i] == 'T') &&
            (cfg[i + 1] == 'e' || cfg[i + 1] == 'E'))
          th_copy(tema, tmax, cfg + vs, e - vs);
        else if (t)
          th_key(t, cfg + i, ke - i, cfg + vs, e - vs);
      }
    }
    while (j < n && (cfg[j] == '\n' || cfg[j] == '\r')) j++;
    i = j;
  }
}

/* Acha "X:\SODOS\ICONS\<nome>\" na primeira unidade que tem a pasta. */
static int th_find_dir(const char* name, char* out, int max) {
  static const char order[] = "DUCEFGHIJKLMNOPQRSTVWXYZ";
  static const char pre[] = "X:\\SODOS\\ICONS\\";
  int d;
  for (d = 0; order[d]; d++) {
    char path[56];
    int i = 0, j;
    if (order[d] != 'U' && !drives_is_mounted(order[d])) continue;
    if (order[d] == 'U' && !drives_is_mounted('U')) continue;
    for (j = 0; pre[j]; j++) path[i++] = pre[j];
    for (j = 0; name[j] && i < 44; j++) path[i++] = name[j];
    path[i++] = '\\';
    path[i] = 0;
    path[0] = order[d];
    {
      char cfgp[64];
      int k;
      for (k = 0; path[k]; k++) cfgp[k] = path[k];
      for (j = 0; "TEMA.CFG"[j]; j++) cfgp[k++] = "TEMA.CFG"[j];
      cfgp[k] = 0;
      if (file_size(cfgp) < 0) {
        cfgp[k - 3] = 'S';   /* ou so o TEMA.SET */
        cfgp[k - 2] = 'E';
        cfgp[k - 1] = 'T';
        if (file_size(cfgp) < 0) continue;
      }
    }
    if (i >= max) return 0;
    for (j = 0; j <= i; j++) out[j] = path[j];
    return 1;
  }
  return 0;
}

static void icn_flush(void);   /* cache de icones, mais abaixo */
static int win_api_dirty;

/* Carrega o tema 'name' (pasta em \SODOS\ICONS). Sem a pasta, so CLASSICO
 * vale (as cores de sempre). 0 = trocou. */
static int ui_theme_load(const char* name) {
  struct ui_theme t = ui_th_classic;
  char nm[16];
  static char cfg[4096];   /* o TEMA.SET, com os comentarios, passa de 2 KB */
  int n;
  th_copy(nm, (int)sizeof(nm), name && name[0] ? name : "CLASSICO", 15);
  for (n = 0; nm[n]; n++)
    if (nm[n] == '\\' || nm[n] == '/' || nm[n] == ':' || nm[n] == '.') return -1;
  th_copy(t.name, (int)sizeof(t.name), nm, 15);
  if (th_find_dir(nm, t.dir, (int)sizeof(t.dir))) {
    char p[64];
    int i, j;
    for (i = 0; t.dir[i]; i++) p[i] = t.dir[i];
    for (j = 0; "TEMA.CFG"[j]; j++) p[i++] = "TEMA.CFG"[j];
    p[i] = 0;
    n = file_load(p, cfg, (int)sizeof(cfg));
    if (n > 0) th_parse(cfg, n, &t, 0, 0);
    /* TEMA.SET ("SET BARRA=AZUL", "SET BARRA_TRANSPARENCIA=30%") vem depois e
     * manda no que repetir */
    p[i - 3] = 'S';
    p[i - 2] = 'E';
    p[i - 1] = 'T';
    n = file_load(p, cfg, (int)sizeof(cfg));
    if (n > 0) th_parse(cfg, n, &t, 0, 0);
  } else if (!th_streq(nm, "CLASSICO")) {
    serial_puts("[tema] sem \\SODOS\\ICONS\\");
    serial_puts(nm);
    serial_puts("\n");
    return -1;
  }
  if (t.plate_glass) {   /* prato=VIDRO sem pratocor/pratotransparencia */
    if (!t.plate_tint_on) t.plate_tint = 0xFFFFFFu;
    if (!t.plate_tint_a) t.plate_tint_a = 64;
  }
  if (t.radius < 0 || t.radius > 20) t.radius = 8;
  if (t.icon_px < 16 || t.icon_px > 96) t.icon_px = 32;
  t.gen = ui_th.gen + 1;
  ui_th = t;
  icn_flush();
  win_api_dirty = 1;
  serial_puts("[tema] ");
  serial_puts(ui_th.name);
  serial_puts(ui_th.dir[0] ? " em " : " (interno)");
  if (ui_th.dir[0]) serial_puts(ui_th.dir);
  serial_puts("\n");
  return 0;
}

/* D:\SODOS\TEMA.CFG (escolha do usuario). */
static void ui_theme_boot(void) {
  static char cfg[256];
  char tema[16];
  int n;
  tema[0] = 0;
  n = file_load("D:\\SODOS\\TEMA.CFG", cfg, (int)sizeof(cfg));
  if (n <= 0) n = file_load("U:\\SODOS\\TEMA.CFG", cfg, (int)sizeof(cfg));
  if (n > 0) th_parse(cfg, n, 0, tema, (int)sizeof(tema));
  if (!tema[0] || ui_theme_load(tema) != 0) ui_theme_load("CLASSICO");
}

/* ---- icones do tema (NOME.ICN: "ICN1", u16 w, u16 h, RGBA) --------------
 * Cache por nome (inclusive os que faltam, para nao reler o disco a cada
 * quadro) e uma copia ja reduzida, em alfa pre-multiplicado, no ultimo
 * tamanho pedido. Memoria do alto (umalloc_top): sai na troca de tema. */
#define ICN_MAX 96
struct icn_ent {
  char name[12];
  uint8_t* src;     /* arquivo inteiro (cabecalho + RGBA) */
  int w, h;
  uint32_t* sc;     /* reduzida: 0xAARRGGBB pre-multiplicada */
  int ss, sw, sh;   /* lado pedido e tamanho real da reduzida; com miss, ss
                     * guarda o irq_ticks da ultima tentativa (sc e 0, entao
                     * o icn_scale nao o le; o tamanho fica, por causa do TROCA) */
  int miss;         /* 1 = nao carregou, tenta de novo; 2 = arquivo invalido */
};
static struct icn_ent icn_tab[ICN_MAX];
static int icn_n;

static void icn_flush(void) {
  int i;
  for (i = 0; i < icn_n; i++) {
    if (icn_tab[i].src) ufree(icn_tab[i].src);
    if (icn_tab[i].sc) ufree(icn_tab[i].sc);
    icn_tab[i].src = 0;
    icn_tab[i].sc = 0;
  }
  icn_n = 0;
}

/* Falha de leitura (disco ocupado por outra tarefa, memoria do alto cheia)
 * nao fica no cache para sempre: o menu Iniciar perdia NOTAS, GERENC, CONFIG
 * etc. ate a proxima troca de tema. Tenta de novo depois de ICN_RETRY_MS;
 * so o arquivo que nao existe (miss = 2) nao e relido. */
#define ICN_RETRY_MS 2000u
static void icn_fail(struct icn_ent* e, const char* why, int miss) {
  if (e->miss != miss) {   /* uma linha por mudanca, nao a cada quadro */
    serial_puts("[tema] icone ");
    serial_puts(e->name);
    serial_puts(": ");
    serial_puts(why);
    serial_puts("\n");
  }
  e->miss = miss;
  e->ss = (int)(uint32_t)irq_ticks();
}

static struct icn_ent* icn_get(const char* name) {
  struct icn_ent* e;
  char path[64];
  int i, j, sz, w, h, rd;
  uint8_t* b;
  if (!ui_th.icons || !ui_th.dir[0] || !gfx_bochs || !um_ready() || !name || !name[0])
    return 0;
  /* O nome guardado esta em maiusculas (th_copy, 11 letras): compara assim.
   * Com o th_streq, "Pasta" ou "arquivo" do desktop e "Claude" da barra nunca
   * achavam a propria entrada e criavam outra a cada quadro; as 96 enchiam e
   * os icones do menu Iniciar pedidos depois (NOTAS, GERENC...) ficavam sem. */
  {
    char up_name[12];
    th_copy(up_name, (int)sizeof(up_name), name, 11);
    for (i = 0; i < icn_n; i++)
      if (th_streq(icn_tab[i].name, up_name)) break;
  }
  if (i < icn_n) {
    e = &icn_tab[i];
    if (!e->miss) return e;
    if (e->miss == 2 || (uint32_t)irq_ticks() - (uint32_t)e->ss < ICN_RETRY_MS) return 0;
  } else {
    if (icn_n >= ICN_MAX) return 0;
    e = &icn_tab[icn_n++];
    th_copy(e->name, (int)sizeof(e->name), name, 11);
    e->miss = 0;
    e->src = 0;
    e->sc = 0;
    e->ss = 0;
  }
  {
    const char* d = ui_th.icon_dir[0] ? ui_th.icon_dir : ui_th.dir;   /* iconesde= */
    for (i = 0; d[i] && i < 40; i++) path[i] = d[i];
  }
  for (j = 0; e->name[j]; j++) path[i++] = e->name[j];
  path[i++] = '.';
  path[i++] = 'I';
  path[i++] = 'C';
  path[i++] = 'N';
  path[i] = 0;
  sz = file_size(path);
  if (sz < 0) {
    icn_fail(e, "sem arquivo ou leitura falhou", 1);
    return 0;
  }
  if (sz < 9 || sz > 8 + 128 * 128 * 4) {
    icn_fail(e, "tamanho invalido", 2);
    return 0;
  }
  b = (uint8_t*)umalloc_top((uint32_t)sz + 1);
  if (!b) {
    icn_fail(e, "sem memoria", 1);
    return 0;
  }
  rd = file_load(path, (char*)b, sz + 1);
  if (rd != sz) {
    ufree(b);
    icn_fail(e, "leitura curta", 1);
    return 0;
  }
  if (b[0] != 'I' || b[1] != 'C' || b[2] != 'N' || b[3] != '1') {
    ufree(b);
    icn_fail(e, "nao e ICN1", 2);
    return 0;
  }
  w = b[4] | (b[5] << 8);
  h = b[6] | (b[7] << 8);
  if (w < 1 || h < 1 || w > 128 || h > 128 || 8 + w * h * 4 > sz) {
    ufree(b);
    icn_fail(e, "cabecalho invalido", 2);
    return 0;
  }
  if (e->miss) serial_puts("[tema] icone carregado na nova tentativa\n");
  e->src = b;
  e->w = w;
  e->h = h;
  e->miss = 0;
  return e;
}

/* Reduz para caber em s x s (media da area; para cima, vizinho mais perto). */
static int icn_scale(struct icn_ent* e, int s) {
  int iw, ih, x, y;
  const uint8_t* px;
  if (s < 1) return 0;
  if (e->sc && e->ss == s) return 1;
  if (e->sc) ufree(e->sc);
  e->sc = 0;
  if (e->w >= e->h) {
    iw = s;
    ih = e->h * s / e->w;
  } else {
    ih = s;
    iw = e->w * s / e->h;
  }
  if (iw < 1) iw = 1;
  if (ih < 1) ih = 1;
  e->sc = (uint32_t*)umalloc_top((uint32_t)(iw * ih * 4));
  if (!e->sc) return 0;
  px = e->src + 8;
  for (y = 0; y < ih; y++) {
    int y0 = y * e->h / ih, y1 = (y + 1) * e->h / ih;
    if (y1 <= y0) y1 = y0 + 1;
    for (x = 0; x < iw; x++) {
      int x0 = x * e->w / iw, x1 = (x + 1) * e->w / iw, sx, sy;
      uint32_t ar = 0, ag = 0, ab = 0, aa = 0, n = 0;
      if (x1 <= x0) x1 = x0 + 1;
      for (sy = y0; sy < y1; sy++)
        for (sx = x0; sx < x1; sx++) {
          const uint8_t* p = px + (sy * e->w + sx) * 4;
          uint32_t a = p[3];
          ar += p[0] * a;
          ag += p[1] * a;
          ab += p[2] * a;
          aa += a;
          n++;
        }
      ar /= 255u * n;
      ag /= 255u * n;
      ab /= 255u * n;
      aa /= n;
      e->sc[y * iw + x] = (aa << 24) | (ar << 16) | (ag << 8) | ab;
    }
  }
  e->ss = s;
  e->sw = iw;
  e->sh = ih;
  return 1;
}

/* Desenha centrado no quadrado (x,y,s), misturando com o que ja esta na tela. */
static void icn_draw(struct icn_ent* e, int x, int y, int s) {
  int ox, oy, r;
  if (!e || !icn_scale(e, s)) return;
  ox = x + (s - e->sw) / 2;
  oy = y + (s - e->sh) / 2;
  for (r = 0; r < e->sh; r++) {
    int dy = oy + r, c0 = 0, c1 = e->sw, c;
    const uint32_t* src = e->sc + r * e->sw;
    volatile uint32_t* row;
    if (dy < 0 || dy >= (int)gfx_h) continue;
    if (ox < 0) c0 = -ox;
    if (ox + c1 > (int)gfx_w) c1 = (int)gfx_w - ox;
    if (c0 >= c1) continue;
    row = gfx_offscreen
      ? (volatile uint32_t*)(GFX_RAM + ((uint32_t)dy * gfx_w + (uint32_t)ox) * 4u)
      : (volatile uint32_t*)(gfx_lfb + ((uint32_t)dy + gfx_draw_y0) * gfx_pitch_bytes +
                             (uint32_t)ox * 4u);
    for (c = c0; c < c1; c++) {
      uint32_t p = src[c], a = p >> 24, k, d;
      if (!a) continue;
      if (a == 255) {
        row[c] = p & 0xFFFFFFu;
        continue;
      }
      k = 255u - a;
      d = row[c];
      row[c] = ((((d >> 16) & 0xFFu) * k / 255u + ((p >> 16) & 0xFFu)) << 16) |
               ((((d >> 8) & 0xFFu) * k / 255u + ((p >> 8) & 0xFFu)) << 8) |
               ((d & 0xFFu) * k / 255u + (p & 0xFFu));
    }
  }
}

/* ---------------------------------------------------------------------------
 * Prato de vidro (prato=VIDRO, 2026-12-04): no lugar do FUNDO.ICN, o mesmo
 * circulo (centro em 29/64, raio 25/64 do icone) com o que esta atras BORRADO,
 * como o vidro do iPhone: desfoque (caixa 2x nos dois eixos, quase gaussiano),
 * cor um pouco mais viva, um veu da pratocor, brilho em cima, um fio de luz na
 * borda (mais forte nas diagonais) e sombra macia embaixo. Le a tela: so serve
 * logo depois de pintar o fundo (desktop, barra), e e o que acontece; redesenhar
 * por cima dele mesmo borraria de novo.
 * ------------------------------------------------------------------------- */
#define PG_MAX 160
static uint32_t pg_a[PG_MAX * PG_MAX], pg_b[PG_MAX * PG_MAX];

static volatile uint32_t* pg_row(int y) {
  return gfx_offscreen
           ? (volatile uint32_t*)(GFX_RAM + (uint32_t)y * gfx_w * 4u)
           : (volatile uint32_t*)(gfx_lfb + ((uint32_t)y + gfx_draw_y0) * gfx_pitch_bytes);
}

/* Caixa de raio br ao longo de um eixo: n pontos de passo st, m linhas de passo ls. */
static void pg_box(const uint32_t* src, uint32_t* dst, int n, int st, int m, int ls, int br) {
  int l, i;
  for (l = 0; l < m; l++) {
    const uint32_t* s = src + l * ls;
    uint32_t* d = dst + l * ls;
    uint32_t sr = 0, sg = 0, sb = 0, cnt = (uint32_t)(2 * br + 1);
    for (i = -br; i <= br; i++) {
      uint32_t p = s[(i < 0 ? 0 : i >= n ? n - 1 : i) * st];
      sr += (p >> 16) & 0xFFu;
      sg += (p >> 8) & 0xFFu;
      sb += p & 0xFFu;
    }
    for (i = 0; i < n; i++) {
      uint32_t pin, pout;
      int a = i + br + 1, b = i - br;
      d[i * st] = ((sr / cnt) << 16) | ((sg / cnt) << 8) | (sb / cnt);
      pin = s[(a >= n ? n - 1 : a) * st];
      pout = s[(b < 0 ? 0 : b) * st];
      sr += ((pin >> 16) & 0xFFu) - ((pout >> 16) & 0xFFu);
      sg += ((pin >> 8) & 0xFFu) - ((pout >> 8) & 0xFFu);
      sb += (pin & 0xFFu) - (pout & 0xFFu);
    }
  }
}

static uint32_t pg_isqrt(uint32_t v) {
  uint32_t r = 0, b = 1u << 30;
  while (b > v) b >>= 2;
  while (b) {
    if (v >= r + b) {
      v -= r + b;
      r = (r >> 1) + b;
    } else {
      r >>= 1;
    }
    b >>= 2;
  }
  return r;
}

static uint32_t pg_mix(uint32_t c, uint32_t w, uint32_t a) {   /* a: 0..256 */
  uint32_t r = ((c >> 16) & 0xFFu) * (256u - a) + ((w >> 16) & 0xFFu) * a;
  uint32_t g = ((c >> 8) & 0xFFu) * (256u - a) + ((w >> 8) & 0xFFu) * a;
  uint32_t b = (c & 0xFFu) * (256u - a) + (w & 0xFFu) * a;
  return ((r >> 8) << 16) | ((g >> 8) << 8) | (b >> 8);
}

/* Cache do prato pronto (definido no fim do arquivo, por causa da TROCA). */
static int pgc_hit(int x, int y, int s, int bx0, int by0, int bw, int bh, uint64_t hsh);
static void pgc_put(int x, int y, int s, int bx0, int by0, int bw, int bh, uint64_t hsh);
static void pgc_limpa(void);
static void th_glass_draw(int bx0, int by0, int bw, int bh, int br, int r, int r4, int cx,
                          int cy, int cx4, int cy4, uint32_t tint, uint32_t ta);

/* 1 = desenhou o prato de vidro do icone (x,y,s) */
static int th_glass_plate(int x, int y, int s) {
  int cx4 = x * 4 + s * 29 / 16, cy4 = y * 4 + s * 29 / 16, r4 = s * 25 / 16;
  int r = r4 / 4, cx = cx4 / 4, cy = cy4 / 4, br, bx0, by0, bx1, by1, bw, bh, px, py;
  uint32_t tint = ui_th.plate_tint, ta = (uint32_t)ui_th.plate_tint_a;
  if (!gfx_bochs || r < 4) return 0;
  br = r / 3;
  if (br < 2) br = 2;
  if (br > 12) br = 12;
  bx0 = cx - r - br - 2;
  by0 = cy - r - br - 2;
  bx1 = cx + r + br + 3;
  by1 = cy + r + br + 6;
  if (bx0 < 0) bx0 = 0;
  if (by0 < 0) by0 = 0;
  if (bx1 > (int)gfx_w) bx1 = (int)gfx_w;
  if (by1 > (int)gfx_h) by1 = (int)gfx_h;
  bw = bx1 - bx0;
  bh = by1 - by0;
  if (bw <= 0 || bh <= 0 || bw > PG_MAX || bh > PG_MAX) return 0;
  {
    /* O prato so depende do fundo sob ele, da posicao e do veu do tema: com
     * o mesmo fundo, o pgc devolve o retangulo pronto e pula o desfoque. */
    uint64_t hsh = 1469598103934665603ull ^ ((uint64_t)tint << 9) ^ ta;
    for (py = 0; py < bh; py++) {
      volatile uint32_t* row = pg_row(by0 + py) + bx0;
      for (px = 0; px < bw; px++) {
        uint32_t v = row[px] & 0xFFFFFFu;
        pg_a[py * bw + px] = v;
        hsh = (hsh ^ v) * 1099511628211ull;
      }
    }
    if (pgc_hit(x, y, s, bx0, by0, bw, bh, hsh)) return 1;
    th_glass_draw(bx0, by0, bw, bh, br, r, r4, cx, cy, cx4, cy4, tint, ta);
    pgc_put(x, y, s, bx0, by0, bw, bh, hsh);
  }
  return 1;
}

/* O prato em si: desfoque do fundo (ja em pg_a), veu, brilho e sombra. */
static void th_glass_draw(int bx0, int by0, int bw, int bh, int br, int r, int r4, int cx,
                          int cy, int cx4, int cy4, uint32_t tint, uint32_t ta) {
  int bx1 = bx0 + bw, by1 = by0 + bh, px, py, k;
  for (k = 0; k < 2; k++) {
    pg_box(pg_a, pg_b, bw, 1, bh, bw, br);   /* na linha */
    pg_box(pg_b, pg_a, bh, bw, bw, 1, br);   /* na coluna */
  }
  for (py = cy - r - 2; py <= cy + r + 5; py++) {
    volatile uint32_t* row;
    if (py < by0 || py >= by1) continue;
    row = pg_row(py);
    for (px = cx - r - 3; px <= cx + r + 3; px++) {
      int dx4, dy4, d4, cov;
      uint32_t o, c, L, cr, cg, cb;
      if (px < bx0 || px >= bx1) continue;
      dx4 = px * 4 + 2 - cx4;
      dy4 = py * 4 + 2 - cy4;
      d4 = (int)pg_isqrt((uint32_t)(dx4 * dx4 + dy4 * dy4));
      o = row[px];
      if (d4 > r4 + 2) {
        /* sombra macia, 2 px abaixo, so fora do prato */
        int sy4 = dy4 - 8, e = (int)pg_isqrt((uint32_t)(dx4 * dx4 + sy4 * sy4));
        if (e < r4 + 14) {
          uint32_t a = (uint32_t)(r4 + 14 - e) * 40u / 14u;
          row[px] = pg_mix(o, 0, a);
        }
        continue;
      }
      c = pg_a[(py - by0) * bw + (px - bx0)];
      /* cor mais viva (saturacao x1,3) */
      cr = (c >> 16) & 0xFFu;
      cg = (c >> 8) & 0xFFu;
      cb = c & 0xFFu;
      L = (cr * 77u + cg * 150u + cb * 29u) >> 8;
      {
        int v[3] = {(int)cr, (int)cg, (int)cb}, j;
        for (j = 0; j < 3; j++) {
          v[j] = (int)L + (v[j] - (int)L) * 13 / 10;
          if (v[j] < 0) v[j] = 0;
          if (v[j] > 255) v[j] = 255;
        }
        c = ((uint32_t)v[0] << 16) | ((uint32_t)v[1] << 8) | (uint32_t)v[2];
      }
      c = pg_mix(c, tint, ta);                           /* veu */
      {
        int t = (py - (cy - r)) * 256 / (2 * r + 1);     /* 0 em cima, 256 embaixo */
        if (t < 0) t = 0;
        if (t > 256) t = 256;
        c = pg_mix(c, 0xFFFFFFu, (uint32_t)(48 * (256 - t) / 256));   /* brilho de cima */
      }
      {
        int e = r4 - d4;                                  /* ate a borda, em 1/4 px */
        if (e < 7) {
          int hh = dx4 + dy4;
          if (hh < 0) hh = -hh;
          hh = d4 > 0 ? hh * 181 / d4 : 0;                /* 0..256: forte nas diagonais */
          if (hh > 256) hh = 256;
          c = pg_mix(c, 0xFFFFFFu, (uint32_t)((60 + hh * 150 / 256) * (7 - (e < 0 ? 0 : e)) / 7));
        }
      }
      cov = (r4 + 2 - d4) * 64;                           /* borda lisa (1 px) */
      if (cov > 256) cov = 256;
      if (cov < 0) cov = 0;
      row[px] = pg_mix(o & 0xFFFFFFu, c, (uint32_t)cov);
    }
  }
}

/* Icone do desktop no tema: prato (FUNDO) e o glifo no centro dele.
 * O prato do mkicons.py tem o circulo centrado em 29/64. 1 = desenhou. */
static int th_desk_icon(const char* name, int x, int y, int s) {
  struct icn_ent* g = icn_get(name);
  struct icn_ent* p;
  if (!g) return 0;
  if (ui_th.plate_glass && th_glass_plate(x, y, s)) {
    int gs = s * 54 / 100, c = s * 29 / 64;
    icn_draw(g, x + c - gs / 2, y + c - gs / 2, gs);
    return 1;
  }
  p = ui_th.plate[0] && !ui_th.plate_glass ? icn_get(ui_th.plate) : 0;
  if (p) {
    int gs = s * 54 / 100, c = s * 29 / 64;
    icn_draw(p, x, y, s);
    icn_draw(g, x + c - gs / 2, y + c - gs / 2, gs);
  } else {
    icn_draw(g, x, y, s);
  }
  return 1;
}

/* Icone de uma linha de menu, pelo texto dela. */
static const char* th_menu_icon(const char* label) {
  static const char* const map[][2] = {
    {"Bloco de notas", "NOTAS"}, {"Gerenciador", "GERENC"}, {"Explorer", "EXPLORER"},
    {"Configuracoes", "CONFIG"}, {"Navegador", "NAVEGA"}, {"Command", "COMMAND"},
    {"Sair", "SAIR"}, {"Tela", "TELA"}, {"Fontes", "FONTES"},
    {"Fontes avancadas", "FONTADV"}, {"Design", "DESIGN"}, {"Menu", "MENU"},
    {"Abrir com", "ABRIRCOM"}, {"Temas", "TEMAS"}, {"Nova pasta", "PASTA"},
    {"Console", "CMD"}, {"Configuracoes de tela", "TELA"}, {"Novo arquivo", "ARQUIVO"},
    {"Fechar ambiente", "ATALHO"}, {"Reiniciar", "REINIC"}, {"Desligar", "SAIR"},
    {"Gerenciador de programas", "GERENC"}, {"Analisador de arena baixa", "TOP"},
    {"Fechar", "SAIR"},
    {"Novo ambiente", "AMBIENTE"},
  };
  int i;
  for (i = 0; i < (int)(sizeof(map) / sizeof(map[0])); i++)
    if (th_streq(map[i][0], label)) return map[i][1];
  return 0;
}

/* ---------------------------------------------------------------------------
 * Configuracao de video escolhida pelo VIDEOCFG.EXE:
 *   gfx_quality  0 = retro (como sempre foi: alfa binario, sem mistura)
 *                1 = avancado (mistura alfa em gui_pixels)
 *   desk_rgb     cor de fundo do desktop (0xRRGGBB; 0 = o teal padrao)
 *   desk_wall    papel de parede ja escalado para a tela, na ordem do LFB
 *                (palavra 0x00RRGGBB, que vira B,G,R no byte a byte)
 * ------------------------------------------------------------------------- */
static uint32_t* desk_wall;
static uint32_t desk_wall_w, desk_wall_h; /* tamanho em que desk_wall foi escalado */
static uint32_t desk_rgb;
static int gfx_quality;
/* Interface escolhida em Design (VIDEO.CFG). menu_pos: 0 esquerda, 1 centro, 2 direita. */
static int ui_menu_pos;
static int ui_glass;      /* 1 = menu Iniciar translucido */
static int ui_ia;         /* 1 = painel de IA ligado */
static int ui_ia_launch;  /* pedido de abrir o AIPANEL pendente */
/* pedido de abrir um programa no WIN (k_win_launch) */
static char launch_path[LINKEXT_PATH_MAX];
/* arquivo ou endereco (LINKEXT, ShellExecute de URL do WINE); "" = sem.
 * Enderecos de login passam de 500 caracteres: nao e o LINKEXT_PATH_MAX. */
static char launch_arg[2048];
static int launch_pending;
static void launch_drv_note(void);
/* BOX (docs/BOX.md): o pedido de abertura e o que se abre agora nascem nela.
 * *_quieto: sem tirar o foco do usuario. */
static int launch_box, launch_quieto;
static int bv_nasce, bv_quieto;
static int bv_pedido_quieto(void);
static int bv_nova(int ti, int* quieto);
static void bv_lugar(int i, int num, int th, int* x, int* y, int* w, int* h);
static void bv_poe(int i, int num, int quieto);
static void bv_abre(int num, int quieto);
static void bv_abriu(void);
static void bv_bomba(void);
static void bv_setas(void);
static int bv_seta_vista(int k, int* x, int* y, int* w, int* h);
/* Areas de trabalho virtuais (docs/AREAS.md; o codigo vem depois do minimizar) */
#define AV_N     4
#define AV_MIN0  32     /* min da janela escondida por estar noutra area */
#define AV_TODAS 0xFF   /* a janela aparece em todas (paineis, SODOS IA) */
#define AV_PRINC 0xFE   /* dois monitores: na tela da esquerda, que nao troca */
static int av_at;       /* a area que o monitor mostra (0..AV_N - 1) */
static uint8_t* av_jan(int i);   /* a area da janela i (BX_JAN) */
static int av_vista(void);
static int av_na(int i);
static int av_ve(int a);
static int av_na_a(int a);
static int av_x2(void);

/* D:\SODOS\WIN.CFG: cada linha run=<linha do prompt> abre um Command quando
 * o WIN sobe e roda a linha nele, a vista (a API e a PONTE do START.BAT, por
 * exemplo). Uma vez por boot: fechar e abrir o WIN de novo nao repete. Linhas
 * com ; ou sem run= sao ignoradas. Os Commands abrem um por quadro, na ordem. */
#define WINRUN_CFG "D:\\SODOS\\WIN.CFG"
#define WINRUN_MAX 8
#define WINRUN_LEN 200
/* Numa variavel so, com guardas nas pontas (TROCA KERNEL). */
static struct {
  uint64_t guarda0[4];
  char line[WINRUN_MAX][WINRUN_LEN];
  int n;       /* linhas run= lidas */
  int i;       /* proxima a abrir */
  int loaded;  /* o WIN.CFG ja foi lido neste boot */
  uint64_t guarda1[4];
} WR;
#define winrun_line WR.line
#define winrun_n WR.n
#define winrun_i WR.i
#define winrun_loaded WR.loaded

static void winrun_load(void) {
  static char cfg[2048];
  int n, i = 0;
  winrun_loaded = 1;
  n = file_load(WINRUN_CFG, cfg, (int)sizeof(cfg));
  if (n <= 0) return;
  if (n > (int)sizeof(cfg) - 1) n = (int)sizeof(cfg) - 1;
  cfg[n] = 0;
  while (i < n && winrun_n < WINRUN_MAX) {
    int j, k = 0;
    while (i < n && (cfg[i] == ' ' || cfg[i] == '\t')) i++;
    j = i;
    while (j < n && cfg[j] != '\n' && cfg[j] != '\r') j++;
    if (j - i > 4 && (cfg[i] == 'r' || cfg[i] == 'R') && (cfg[i + 1] == 'u' || cfg[i + 1] == 'U') &&
        (cfg[i + 2] == 'n' || cfg[i + 2] == 'N') && cfg[i + 3] == '=') {
      i += 4;
      while (i < j && cfg[i] == ' ') i++;
      while (i < j && k < WINRUN_LEN - 1) winrun_line[winrun_n][k++] = cfg[i++];
      while (k > 0 && winrun_line[winrun_n][k - 1] == ' ') k--;
      winrun_line[winrun_n][k] = 0;
      if (k > 0) {
        serial_puts("[visual] WIN.CFG run=");
        serial_puts(winrun_line[winrun_n]);
        serial_puts("\n");
        winrun_n++;
      }
    }
    i = j;
    while (i < n && (cfg[i] == '\n' || cfg[i] == '\r')) i++;
  }
}

/* Chamado a cada quadro do laco do WIN, antes de atender o pedido de abertura. */
static void winrun_service(void) {
  if (!winrun_loaded) winrun_load();
  if (winrun_i < winrun_n && !launch_pending && win_command(winrun_line[winrun_i]) == 0) winrun_i++;
}

/* D:\SODOS\WIN.CFG, secao [Launcher]: o botao SODOS/Iniciar abre o
 * LAUNCHER.EXE externo em vez do menu interno. Enabled=0 (ou o arquivo sem a
 * secao) deixa o menu do WIN como sempre. Mode=ondemand inicia o launcher no
 * primeiro clique e o mantem residente por CacheTimeout segundos depois de
 * fechar o menu; Mode=resident nao deixa o processo sair. O WIN acorda a
 * mesma instancia (k_winlauncher, como o WINMENU da tecla Win). */
#define LCFG_PATH "D:\\SODOS\\WIN.CFG"
#define LCFG_DEF_EXE "D:\\SODOS\\SYSTEM\\APPS\\LAUNCHER.EXE"
#define LCFG_EXE_MAX 200
#define LCFG_CACHE_DEF 30
static struct {
  uint64_t guarda0[4];
  int enabled;
  int sempre;      /* 1 = Mode=resident/always */
  int cache_sec;   /* CacheTimeout em segundos */
  char exe[LCFG_EXE_MAX];
  uint64_t guarda1[4];
} LC;

/* Hotkey= e o pedido de Reiniciar/Desligar do launcher. A variavel fica no
 * fim do arquivo (lcx), para a troca a quente (TROCA KERNEL) nao mudar o
 * lugar das que ja existiam. */
struct lcfg_extra {
  int hk_sc;       /* Hotkey=F1..F12: scancode (0 = sem tecla) */
  int hk_mods;     /* 1 Shift, 2 Ctrl, 4 Alt (Hotkey=Ctrl+F1) */
  int hk_preso;    /* a tecla esta apertada: a repeticao nao alterna */
  int sair;        /* pedido do launcher: 1 reiniciar, 2 desligar, 3 fechar o WIN */
};
static struct lcfg_extra* lcx(void);

/* a[0..n) igual a b (sem caixa), com b inteiro. */
static int lcfg_ci(const char* a, int n, const char* b) {
  int i;
  for (i = 0; i < n; i++) {
    unsigned char x = (unsigned char)a[i], y = (unsigned char)b[i];
    if (!y) return 0;
    if (x >= 'a' && x <= 'z') x = (unsigned char)(x - 32);
    if (y >= 'a' && y <= 'z') y = (unsigned char)(y - 32);
    if (x != y) return 0;
  }
  return b[n] == 0;
}

static void lcfg_copy(char* dst, int max, const char* s, int n) {
  int i = 0;
  if (max < 1) return;
  while (i < n && i < max - 1) { dst[i] = s[i]; i++; }
  dst[i] = 0;
}

static int lcfg_bool(const char* s, int n) {
  if (n < 1) return 0;
  return s[0] == '1' || s[0] == 't' || s[0] == 'T' || s[0] == 'y' || s[0] == 'Y' ||
         s[0] == 's' || s[0] == 'S' || s[0] == 'o' || s[0] == 'O';
}

static int lcfg_int(const char* s, int n) {
  int i = 0, v = 0, any = 0;
  while (i < n && (s[i] == ' ' || s[i] == '\t')) i++;
  if (i < n && (s[i] == '-' || s[i] == '+')) i++;
  while (i < n && s[i] >= '0' && s[i] <= '9') {
    if (v < 1000000) v = v * 10 + (s[i] - '0');
    i++;
    any = 1;
  }
  return any ? v : -1;
}

/* Hotkey=F1, Ctrl+F1, Shift+Alt+F12...: scancode da tecla F e modificadores.
 * Sem tecla F valida: sem atalho. */
static void lcfg_hotkey(const char* s, int n) {
  int i = 0, sc = 0, mods = 0;
  while (i < n) {
    int a = i, b;
    while (i < n && s[i] != '+') i++;
    b = i++;
    while (a < b && (s[a] == ' ' || s[a] == '\t')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) b--;
    if (lcfg_ci(s + a, b - a, "Ctrl") || lcfg_ci(s + a, b - a, "Control")) mods |= 2;
    else if (lcfg_ci(s + a, b - a, "Shift")) mods |= 1;
    else if (lcfg_ci(s + a, b - a, "Alt")) mods |= 4;
    else if (b - a >= 2 && (s[a] == 'F' || s[a] == 'f')) {
      int f = lcfg_int(s + a + 1, b - a - 1);
      if (f >= 1 && f <= 10) sc = 0x3B + f - 1;
      else if (f == 11 || f == 12) sc = 0x57 + f - 11;
    }
  }
  lcx()->hk_sc = sc;
  lcx()->hk_mods = sc ? mods : 0;
}

static void lcfg_load(void) {
  static char buf[2048];
  int n, i = 0, insec = 0;
  const char* def = LCFG_DEF_EXE;
  int dl = 0;
  LC.enabled = 0;
  LC.sempre = 0;
  LC.cache_sec = LCFG_CACHE_DEF;
  lcx()->hk_sc = 0;
  lcx()->hk_mods = 0;
  while (def[dl] && dl < LCFG_EXE_MAX - 1) { LC.exe[dl] = def[dl]; dl++; }
  LC.exe[dl] = 0;
  n = file_load(LCFG_PATH, buf, (int)sizeof(buf));
  if (n <= 0) return;
  if (n > (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 1;
  buf[n] = 0;
  while (i < n) {
    int a, b, eq, k, v;
    while (i < n && (buf[i] == '\n' || buf[i] == '\r')) i++;
    a = i;
    while (i < n && buf[i] != '\n' && buf[i] != '\r') i++;
    b = i;
    while (a < b && (buf[a] == ' ' || buf[a] == '\t')) a++;
    while (b > a && (buf[b - 1] == ' ' || buf[b - 1] == '\t' || buf[b - 1] == '\r')) b--;
    if (a >= b) continue;
    if (buf[a] == ';' || buf[a] == '#') continue;
    if (buf[a] == '[') {
      int e = a + 1;
      while (e < b && buf[e] != ']') e++;
      while (e > a + 1 && (buf[e - 1] == ' ' || buf[e - 1] == '\t')) e--;
      insec = lcfg_ci(buf + a + 1, e - (a + 1), "Launcher");
      continue;
    }
    if (!insec) continue;
    eq = a;
    while (eq < b && buf[eq] != '=') eq++;
    if (eq >= b) continue;
    k = eq;
    v = eq + 1;
    while (k > a && (buf[k - 1] == ' ' || buf[k - 1] == '\t')) k--;
    while (v < b && (buf[v] == ' ' || buf[v] == '\t')) v++;
    if (lcfg_ci(buf + a, k - a, "Enabled")) {
      LC.enabled = lcfg_bool(buf + v, b - v);
    } else if (lcfg_ci(buf + a, k - a, "Executable")) {
      if (v < b) lcfg_copy(LC.exe, LCFG_EXE_MAX, buf + v, b - v);
    } else if (lcfg_ci(buf + a, k - a, "Mode")) {
      if (lcfg_ci(buf + v, b - v, "resident") || lcfg_ci(buf + v, b - v, "always"))
        LC.sempre = 1;
      else
        LC.sempre = 0;
    } else if (lcfg_ci(buf + a, k - a, "CacheTimeout")) {
      int cv = lcfg_int(buf + v, b - v);
      if (cv >= 0) LC.cache_sec = cv > 86400 ? 86400 : cv;
    } else if (lcfg_ci(buf + a, k - a, "Hotkey")) {
      lcfg_hotkey(buf + v, b - v);
    }
  }
}

static uint32_t gui_col(uint32_t rgb);   /* definido mais abaixo */

/* 0xRRGGBB -> palavra no formato que fill_rect/gfx_clear esperam */
static uint32_t rgb_to_pixa(uint32_t rgb) {
  return ((rgb & 0xFFu) << 16) | (rgb & 0xFF00u) | ((rgb >> 16) & 0xFFu) |
         (0xFFu << 24);
}

/* A tela mudou de tamanho depois do papel de parede (tela estendida: gfx_w
 * 1920 -> 3840 no gfx_tela_estende, ou de volta no gfx_tela_uma). Sem isto o
 * gfx_desk_clear lia desk_wall com a largura nova e passava do fim do buffer
 * (ruido da metade da tela para baixo). Mesma altura e largura multipla: a
 * mesma imagem em cada tela. Senao reescala. Sem memoria fica a cor. */
static void desk_wall_fit(void) {
  uint32_t* nb;
  uint32_t x, y, ow = desk_wall_w, oh = desk_wall_h;
  if (!desk_wall || (ow == gfx_w && oh == gfx_h)) return;
  nb = (ow && oh && gfx_w && gfx_h) ? (uint32_t*)umalloc_owned(gfx_w * gfx_h * 4u, 0) : 0;
  if (nb) {
    int lado = (oh == gfx_h && gfx_w > ow && gfx_w % ow == 0);
    for (y = 0; y < gfx_h; y++) {
      const uint32_t* src = desk_wall + (size_t)(lado ? y : (uint32_t)((uint64_t)y * oh / gfx_h)) * ow;
      uint32_t* dst = nb + (size_t)y * gfx_w;
      if (lado)
        for (x = 0; x < gfx_w; x++) dst[x] = src[x % ow];
      else
        for (x = 0; x < gfx_w; x++) dst[x] = src[(uint64_t)x * ow / gfx_w];
    }
  }
  ufree(desk_wall);
  desk_wall = nb;
  desk_wall_w = nb ? gfx_w : 0;
  desk_wall_h = nb ? gfx_h : 0;
}

/* Fundo do desktop: papel de parede, cor escolhida ou o teal padrao. */
static void gfx_desk_clear(void) {
  desk_wall_fit();
  if (gfx_bochs && desk_wall) {
    uint32_t y;
    for (y = 0; y < gfx_h; y++) {
      uint32_t* src = desk_wall + y * gfx_w;
      volatile uint32_t* dst = gfx_offscreen
        ? (volatile uint32_t*)(GFX_RAM + y * gfx_w * 4u)
        : (volatile uint32_t*)(gfx_lfb + (y + gfx_draw_y0) * gfx_pitch_bytes);
      uint32_t n = gfx_w;
      __asm__ volatile ("rep movsl" : "+S"(src), "+D"(dst), "+c"(n) : : "memory");
    }
    return;
  }
  if (!gfx_bochs) {
    gfx_clear(0);
    return;
  }
  gfx_clear(desk_rgb ? rgb_to_pixa(desk_rgb)
            : ui_th.desk ? rgb_to_pixa(ui_th.desk) : gui_col(0x008080));
}

static void fill_rect(int x, int y, int w, int h, uint32_t color) {
  int x1, y1, x2, y2, dy;
  if (w <= 0 || h <= 0) return;
  x1 = x;
  y1 = y;
  x2 = x + w;
  y2 = y + h;
  if (x1 < 0) x1 = 0;
  if (y1 < 0) y1 = 0;
  if (x2 > (int)gfx_w) x2 = (int)gfx_w;
  if (y2 > (int)gfx_h) y2 = (int)gfx_h;
  if (x1 >= x2 || y1 >= y2) return;
  if (gfx_bochs) {
    uint32_t w32 = pix32(color);
    uint32_t rw = (uint32_t)(x2 - x1);
    for (dy = y1; dy < y2; dy++) {
      volatile uint32_t* row = gfx_offscreen
        ? (volatile uint32_t*)(GFX_RAM + ((uint32_t)dy * gfx_w + (uint32_t)x1) * 4u)
        : (volatile uint32_t*)(gfx_lfb + ((uint32_t)dy + gfx_draw_y0) * gfx_pitch_bytes + (uint32_t)x1 * 4u);
      fill32(row, w32, rw);
    }
  } else {
    for (dy = y1; dy < y2; dy++)
      for (x1 = x; x1 < x + w; x1++)
        put_pixel(x1, dy, color);
  }
}


/* Retangulo com alfa sobre o que ja esta na tela (alpha <= 0 = opaco). */
static void fill_rect_a(int x, int y, int w, int h, uint32_t rgb, int alpha) {
  int x1, y1, x2, y2, dy;
  uint32_t a, na, sr, sg, sb;
  if (w <= 0 || h <= 0) return;
  if (alpha >= 255) {
    fill_rect(x, y, w, h, rgb);       /* mesma convencao do fill_rect (PIXA) */
    return;
  }
  if (alpha <= 0) return;
  if (!gfx_bochs) return;
  x1 = x;
  y1 = y;
  x2 = x + w;
  y2 = y + h;
  if (x1 < 0) x1 = 0;
  if (y1 < 0) y1 = 0;
  if (x2 > (int)gfx_w) x2 = (int)gfx_w;
  if (y2 > (int)gfx_h) y2 = (int)gfx_h;
  if (x1 >= x2 || y1 >= y2) return;
  a = (uint32_t)alpha;
  na = 255u - a;
  /* rgb vem no formato PIXA (0xFF_BB_GG_RR): B no alto, R no byte baixo */
  sr = rgb & 0xFFu;
  sg = (rgb >> 8) & 0xFFu;
  sb = (rgb >> 16) & 0xFFu;
  for (dy = y1; dy < y2; dy++) {
    volatile uint32_t* row = gfx_offscreen
      ? (volatile uint32_t*)(GFX_RAM + ((uint32_t)dy * gfx_w + (uint32_t)x1) * 4u)
      : (volatile uint32_t*)(gfx_lfb + ((uint32_t)dy + gfx_draw_y0) * gfx_pitch_bytes +
                             (uint32_t)x1 * 4u);
    int dx;
    for (dx = 0; dx < x2 - x1; dx++) {
      uint32_t d = row[dx];
      uint32_t dr = (d >> 16) & 0xFFu, dg = (d >> 8) & 0xFFu, db = d & 0xFFu;
      row[dx] = (((sr * a + dr * na) / 255u) << 16) |
                (((sg * a + dg * na) / 255u) << 8) |
                ((sb * a + db * na) / 255u);
    }
  }
}

/* Retangulo de cantos arredondados (raio r), com alfa opcional. */
static void round_rect(int x, int y, int w, int h, int r, uint32_t rgb, int alpha) {
  int j, d;
  if (w <= 0 || h <= 0) return;
  if (r < 2) {
    fill_rect_a(x, y, w, h, rgb, alpha);
    return;
  }
  if (r * 2 > w) r = w / 2;
  if (r * 2 > h) r = h / 2;
  /* miolo */
  fill_rect_a(x + r, y, w - 2 * r, h, rgb, alpha);
  fill_rect_a(x, y + r, r, h - 2 * r, rgb, alpha);
  fill_rect_a(x + w - r, y + r, r, h - 2 * r, rgb, alpha);
  /* cantos: para cada linha do arco, acha o recuo d da circunferencia */
  for (j = 0; j < r; j++) {
    int dy = r - j;
    d = 0;
    while (d < r && (r - d) * (r - d) + dy * dy > r * r) d++;
    fill_rect_a(x + d, y + j, w - 2 * d, 1, rgb, alpha);
    fill_rect_a(x + d, y + h - 1 - j, w - 2 * d, 1, rgb, alpha);
  }
}

static void fill_round(int x, int y, int w, int h, int r, uint32_t rgb) {
  round_rect(x, y, w, h, r, rgb, 255);
}

/* Contorno de 1px (sem preencher o miolo). */
static void round_frame(int x, int y, int w, int h, int r, uint32_t rgb) {
  (void)r;
  if (w < 2 || h < 2) return;
  fill_rect(x + 1, y, w - 2, 1, rgb);
  fill_rect(x + 1, y + h - 1, w - 2, 1, rgb);
  fill_rect(x, y + 1, 1, h - 2, rgb);
  fill_rect(x + w - 1, y + 1, 1, h - 2, rgb);
}

/* Recuo da linha j (0 = topo) no arco de raio r. */
static int round_inset(int j, int r) {
  int dy = r - j, d = 0;
  while (d < r && (r - d) * (r - d) + dy * dy > r * r) d++;
  return d;
}

/* Retangulo opaco so com os cantos de cima arredondados. */
static void round_top(int x, int y, int w, int h, int r, uint32_t rgb) {
  int j;
  if (w <= 0 || h <= 0) return;
  if (r * 2 > w) r = w / 2;
  if (r > h) r = h;
  for (j = 0; j < r; j++) {
    int d = round_inset(j, r);
    fill_rect(x + d, y + j, w - 2 * d, 1, rgb);
  }
  fill_rect(x, y + r, w, h - r, rgb);
}

/* Mistura c1 -> c2 (0xRRGGBB) na fracao k/n. */
static uint32_t th_lerp(uint32_t c1, uint32_t c2, int k, int n) {
  uint32_t r = 0, sh;
  if (n <= 0) return c1;
  for (sh = 0; sh < 24; sh += 8) {
    int a = (int)((c1 >> sh) & 0xFFu), b = (int)((c2 >> sh) & 0xFFu);
    r |= (uint32_t)(a + (b - a) * k / n) << sh;
  }
  return r;
}

/* round_top com degrade vertical (c1 em cima, c2 embaixo; grad 0 = so c1) e
 * alfa (0 ou 255 = opaco). Cores em 0xRRGGBB: o gui_col e feito aqui. Sem
 * mistura na tela (8bpp), fica opaco. */
static void round_top_g(int x, int y, int w, int h, int r, uint32_t c1, uint32_t c2, int grad,
                        int alpha) {
  int j;
  if (w <= 0 || h <= 0) return;
  if (!gfx_bochs || alpha <= 0) alpha = 255;
  if (!grad && alpha >= 255) {
    round_top(x, y, w, h, r, gui_col(c1));
    return;
  }
  if (r * 2 > w) r = w / 2;
  if (r > h) r = h;
  for (j = 0; j < h; j++) {
    int d = j < r ? round_inset(j, r) : 0;
    uint32_t c = grad ? th_lerp(c1, c2, j, h - 1) : c1;
    fill_rect_a(x + d, y + j, w - 2 * d, 1, gui_col(c), alpha);
  }
}

/* Barra de titulo do tema: cor, degrade (titulo2/tituloin2) e alfa. */
static void title_bar(int x, int y, int w, int h, int active) {
  if (active)
    round_top_g(x, y, w, h, UI_RADIUS, ui_th.title_a, ui_th.title_a2, ui_th.title_g,
                ui_th.title_alpha);
  else
    round_top_g(x, y, w, h, UI_RADIUS, ui_th.title_i, ui_th.title_i2, ui_th.title_ig,
                ui_th.title_alpha);
}

/* Contorno de 1px que acompanha o round_top. */
static void round_top_frame(int x, int y, int w, int h, int r, uint32_t rgb) {
  int j, prev = 0;
  if (w < 2 || h < 2) return;
  if (r * 2 > w) r = w / 2;
  if (r > h) r = h;
  for (j = 0; j < r; j++) {
    int d = round_inset(j, r);
    /* no arco, a borda vai de d ate onde a linha de cima comecava */
    int len = j == 0 ? w - 2 * d : (prev - d > 1 ? prev - d : 1);
    if (j == 0) {
      fill_rect(x + d, y, len, 1, rgb);
    } else {
      fill_rect(x + d, y + j, len, 1, rgb);
      fill_rect(x + w - d - len, y + j, len, 1, rgb);
    }
    prev = d;
  }
  fill_rect(x, y + r, 1, h - r, rgb);
  fill_rect(x + w - 1, y + r, 1, h - r, rgb);
  fill_rect(x, y + h - 1, w, 1, rgb);
}

/* ---------------------------------------------------------------------------
 * Moldura de vidro (bordavidro=N, temas Glasses, 2026-12-04). A janela continua
 * com o mesmo retangulo (clique, tamanho e coordenadas dos programas nao
 * mudam): a moldura fica POR FORA dele. A barra de titulo cresce N px para
 * cada lado e as laterais e a base ganham uma faixa de N px, na cor do fim do
 * degrade do titulo e com a mesma transparencia. Maximizada: sem moldura.
 * ------------------------------------------------------------------------- */
static int glass_b(int maxed) {
  return !maxed && gfx_bochs ? ui_th.glass_b : 0;
}

static void glass_title_frame(int x, int y, int w, int h, int title_h, int active, int maxed) {
  int b = glass_b(maxed), a;
  uint32_t c;
  if (b <= 0) {
    title_bar(x, y, w, title_h, active);
    return;
  }
  title_bar(x - b, y, w + 2 * b, title_h, active);
  c = active ? (ui_th.title_g ? ui_th.title_a2 : ui_th.title_a)
             : (ui_th.title_ig ? ui_th.title_i2 : ui_th.title_i);
  a = ui_th.title_alpha ? ui_th.title_alpha : 255;
  if (h > title_h) {
    fill_rect_a(x - b, y + title_h, b, h - title_h + b, gui_col(c), a);
    fill_rect_a(x + w, y + title_h, b, h - title_h + b, gui_col(c), a);
  }
  fill_rect_a(x, y + h, w, b, gui_col(c), a);
}

/* Contorno: por fora da moldura e, com ela, um fio por dentro, onde o
 * conteudo da janela comeca (como no Vista). */
static void glass_outline(int x, int y, int w, int h, int title_h, int maxed) {
  int b = glass_b(maxed);
  uint32_t bc = gui_col(UI_BORDER);
  if (b <= 0) {
    round_top_frame(x, y, w, h, UI_RADIUS, bc);
    return;
  }
  round_top_frame(x - b, y, w + 2 * b, h + b, UI_RADIUS, bc);
  if (h > title_h + 1) {
    fill_rect_a(x - 1, y + title_h, 1, h - title_h + 1, bc, 160);
    fill_rect_a(x + w, y + title_h, 1, h - title_h + 1, bc, 160);
    fill_rect_a(x, y + h, w, 1, bc, 160);
  }
}

/* ---------------------------------------------------------------------------
 * Sombra das janelas: caixa desfocada, deslocada um pouco para baixo, bem
 * clara (estilo macOS). Ela escurece o que ja esta na tela (multiplica), entao
 * so pode ser desenhada uma vez sobre um fundo recem-pintado.
 * ------------------------------------------------------------------------- */
#define SH_R    18   /* raio do desfoque */
#define SH_DY   5    /* deslocamento para baixo */
#define SH_A    96   /* opacidade no miolo (0..255) */
#define SH_PL   SH_R
#define SH_PR   SH_R
#define SH_PT   (SH_R - SH_DY)
#define SH_PB   (SH_R + SH_DY)

static uint8_t sh_tab[2 * SH_R + 1];
static int sh_ready;

/* Perfil da borda: indice 0 = SH_R para dentro (cheio), 2*SH_R = fora (zero).
 * Smoothstep vezes (1 + s)/2: perto da borda ~metade, cauda longa e macia. */
static void sh_init(void) {
  int k;
  for (k = 0; k <= 2 * SH_R; k++) {
    int s = (2 * SH_R - k) * 1024 / (2 * SH_R);          /* 1024 = 1.0 */
    int v = s * s / 1024 * (3072 - 2 * s) / 1024;        /* smoothstep */
    v = v * (1024 + s) / 2048;
    sh_tab[k] = (uint8_t)(v * 255 / 1024);
  }
  sh_ready = 1;
}

/* Fator (0..255) na coordenada p para a caixa [b0,b1). */
static inline uint32_t sh_f(int p, int b0, int b1) {
  int t = b0 - p;
  if (p - (b1 - 1) > t) t = p - (b1 - 1);
  t += SH_R;
  if (t <= 0) return sh_tab[0];
  if (t >= 2 * SH_R) return 0;
  return sh_tab[t];
}

/* Escurece n pixels de row; a da coluna c = ay * sh_f(c) / 256. */
static void sh_span(volatile uint32_t* row, int c0, int c1, uint32_t ay, int bx0, int bx1) {
  int c;
  for (c = c0; c < c1; c++) {
    uint32_t a = (ay * sh_f(c, bx0, bx1)) >> 8;
    uint32_t k, p;
    if (!a) continue;
    k = 256u - a;
    p = row[c];
    row[c] = ((((p & 0xFF00FFu) * k) >> 8) & 0xFF00FFu) |
             ((((p & 0x00FF00u) * k) >> 8) & 0x00FF00u) | (p & 0xFF000000u);
  }
}

/* Alfa da linha r (ja vezes SH_A) para a janela em y com altura h. */
static inline uint32_t sh_row_a(int r, int y, int h) {
  return SH_A * sh_f(r, y + SH_DY, y + SH_DY + h) / 255u;
}

/* Sombra da janela (x,y,w,h), so dentro do retangulo de corte [cx0,cx1) x
 * [cy0,cy1). O miolo da janela (abaixo dos cantos redondos) fica de fora: ela
 * e pintada por cima. Linhas a partir de ylim (barra de tarefas) ficam sem. */
static void win_shadow(int x, int y, int w, int h, int cx0, int cy0, int cx1, int cy1,
                       int ylim) {
  int r, r0, r1, c0, c1;
  if (!gfx_bochs || w < 2 * UI_RADIUS || h < 2 * UI_RADIUS) return;
  if (!sh_ready) sh_init();
  /* maximizada (ocupa a tela): sombra nenhuma aparece */
  if (x <= 0 && y <= 0 && x + w >= (int)gfx_w) return;
  if (cx0 < 0) cx0 = 0;
  if (cy0 < 0) cy0 = 0;
  if (cx1 > (int)gfx_w) cx1 = (int)gfx_w;
  if (cy1 > (int)gfx_h) cy1 = (int)gfx_h;
  if (cy1 > ylim) cy1 = ylim;
  r0 = y - SH_PT > cy0 ? y - SH_PT : cy0;
  r1 = y + h + SH_PB < cy1 ? y + h + SH_PB : cy1;
  c0 = x - SH_PL > cx0 ? x - SH_PL : cx0;
  c1 = x + w + SH_PR < cx1 ? x + w + SH_PR : cx1;
  if (r0 >= r1 || c0 >= c1) return;
  for (r = r0; r < r1; r++) {
    volatile uint32_t* row = (volatile uint32_t*)gfx_at(0, r);
    uint32_t ay = sh_row_a(r, y, h);
    if (!ay) continue;
    if (r >= y + UI_RADIUS && r < y + h) {
      /* so as laterais: o meio e da janela */
      sh_span(row, c0, x < c1 ? (x > c0 ? x : c0) : c1, ay, x, x + w);
      sh_span(row, x + w > c0 ? (x + w < c1 ? x + w : c1) : c0, c1, ay, x, x + w);
    } else {
      sh_span(row, c0, c1, ay, x, x + w);
    }
  }
}

static int gfx_ram_ok(void) {
  uint32_t bytes = gfx_w * gfx_h * (gfx_bochs ? 4u : 1u);
  volatile uint32_t* p = (volatile uint32_t*)GFX_BACK_PHYS;
  volatile uint32_t* q;
  if (bytes < 8u) return 0;
  q = (volatile uint32_t*)(GFX_BACK_PHYS + bytes - 4u);
  uint32_t a = *p;
  uint32_t b = *q;
  int ok;
  *p = 0xA5A5A5A5u;
  *q = 0x5A5A5A5Au;
  ok = (*p == 0xA5A5A5A5u && *q == 0x5A5A5A5Au);
  *p = a;
  *q = b;
  return ok;
}

static int cursor_saved;             /* com o cursor, mais abaixo */
static volatile int rc_hidden;
static void rc_shown(void);
static int rc_active(void);
static uint64_t rc_take(void);
static void rc_drop(uint64_t f);
static int rc_copy_ok(void);
static void rc_copy_rect(int x0, int y0, int x1, int y1);
static volatile int rit_run;

static void gfx_copy_back_raw(void);
static void gfx_copy_back(void) {
  uint64_t f;
  if (!rit_run) {
    gfx_copy_back_raw();
    return;
  }
  /* A seta da RIT entra na copia, linha a linha (rc_copy_rect): a tela nao
   * fica nem um instante sem ela. Antes a copia (a tela inteira, 9 MB)
   * apagava a seta e so no fim rc_shown a punha de volta; com um programa
   * animando (o Claude: ~10 quadros/s com o mouse parado) o mouse piscava. */
  f = rc_take();
  if (rc_copy_ok()) {
    rc_copy_rect(0, 0, (int)gfx_w, (int)gfx_h);
  } else {
    gfx_copy_back_raw();
    if (rc_active()) rc_shown();
  }
  rc_drop(f);
}

static void gfx_copy_back_raw(void) {
  uint32_t y;
  if (gfx_bochs) {
    for (y = 0; y < gfx_h; y++) {
      uint32_t* src = (uint32_t*)(gfx_back + y * gfx_w * 4u);
      volatile uint32_t* dst = (volatile uint32_t*)(gfx_lfb + (y + gfx_front_y) * gfx_pitch_bytes);
      uint32_t n = gfx_w;
      __asm__ volatile ("rep movsl" : "+S"(src), "+D"(dst), "+c"(n) : : "memory");
    }
  } else {
    uint8_t* src = gfx_back;
    volatile uint8_t* dst = fb13;
    uint32_t n = gfx_w * gfx_h;
    __asm__ volatile ("rep movsb" : "+S"(src), "+D"(dst), "+c"(n) : : "memory");
  }
}

/* A tela em memoria mora na RAM de 1 MB a ~10 MB. Um EXE do Windows sem
 * relocacoes precisa carregar em 0x400000, bem ali (kernel/wine.c). Enquanto
 * um deles roda, a tela em memoria vai para o heap alto (gfx_back_heap) e a
 * faixa baixa fica com o programa; quando ele sai, volta. Sem EXE desses,
 * nada muda e nada e alocado. Chamado com o BKL, pela tarefa do mundo. */
static uint8_t* gfx_back_heap;
static int gfx_low_claimed;
static void gfx_gpu_try(void);

/* Tela estendida (docs/GPU.md, etapa M; telas=estendida no SODOS.CFG): o
 * driver de placa mostra uma imagem 2x mais larga nas duas telas. O quadro
 * em memoria vai para o heap alto (3840x1080 = 16,6 MB nao cabe na faixa de
 * 1 MB) e gfx_w passa a ser a largura das duas. Ao suspender, parar o driver
 * ou sair do WIN, volta a uma tela (o driver volta o fb do GOP). */
static int gfx_wide;
static uint32_t gfx_wide_x2;          /* onde a segunda tela comeca */
static uint32_t gfx_uma_w, gfx_uma_pitch;
static volatile uint8_t* gfx_uma_lfb;

/* Volta as variaveis de uma tela. O quadro largo (gfx_back_heap) fica: quem
 * chama remonta o quadro (gfx_buf_init) ou usa o largo, que tambem serve. */
static void gfx_tela_uma(void) {
  if (!gfx_wide) return;
  gfx_wide = 0;
  gfx_wide_x2 = 0;
  gfx_w = gfx_uma_w;
  gfx_pitch_bytes = gfx_uma_pitch;
  gfx_lfb = gfx_uma_lfb;
  serial_puts("[visual] uma tela de novo\n");
}

/* Monitor de um ponto: x0 e largura da tela onde x cai. */
static void gfx_tela_de(int x, int* x0, int* w) {
  if (gfx_wide && x >= (int)gfx_wide_x2) {
    *x0 = (int)gfx_wide_x2;
    *w = (int)gfx_w - (int)gfx_wide_x2;
  } else {
    *x0 = 0;
    *w = gfx_wide ? (int)gfx_wide_x2 : (int)gfx_w;
  }
}

static uint32_t gfx_back_bytes(void) { return gfx_w * gfx_h * (gfx_bochs ? 4u : 1u); }

int gfx_back_move(int to_heap) {
  uint32_t bytes = gfx_back_bytes(), i;
  if (to_heap) {
    gfx_low_claimed = 1;
    if (gfx_back == (uint8_t*)GFX_BACK_PHYS && bytes) {
      uint8_t* p = (uint8_t*)umalloc_top(bytes);
      if (!p) {
        gfx_low_claimed = 0;
        return -1;
      }
      gpu_suspend();   /* o driver da placa guarda o ponteiro do back buffer */
      for (i = 0; i < bytes; i++) p[i] = gfx_back[i];
      gfx_back = p;
      gfx_back_heap = p;
      if (gpu_suspended()) gfx_gpu_try();
      serial_puts("[visual] tela em memoria movida para o heap (EXE de base fixa)\n");
    }
    return 0;
  }
  gfx_low_claimed = 0;
  if (gfx_back_heap && !gfx_wide) {
    if (gfx_back == gfx_back_heap) {
      gpu_suspend();
      for (i = 0; i < bytes; i++) ((uint8_t*)GFX_BACK_PHYS)[i] = gfx_back_heap[i];
      gfx_back = (uint8_t*)GFX_BACK_PHYS;
      if (gpu_suspended()) gfx_gpu_try();
    }
    ufree(gfx_back_heap);
    gfx_back_heap = 0;
    serial_puts("[visual] tela em memoria de volta a 1 MB\n");
  }
  return 0;
}

/* Desenha o quadro inteiro fora da tela e so depois troca a pagina visivel. */
static void gfx_buf_init_u(void);
static void gfx_buf_init(void) {
  uint64_t f;
  if (!rit_run) {
    gfx_buf_init_u();
    return;
  }
  f = rc_take();               /* a RIT nao desenha no meio da troca */
  cursor_saved = 0;
  rc_hidden = 1;
  gfx_buf_init_u();
  rc_drop(f);
}
static void gfx_buf_init_u(void) {
  gfx_tela_uma();
  gfx_draw_y0 = 0;
  gfx_front_y = 0;
  gfx_offscreen = 0;
  gfx_dbuf = 0;
  gfx_back = 0;
  if (gfx_back_heap) {
    ufree(gfx_back_heap);
    gfx_back_heap = 0;
  }
  if (gfx_bochs && !gfx_gop && !gfx_for_gpu) {
    uint32_t vram = 0;
    uint32_t frame = gfx_w * gfx_h * 4u;
    uint16_t vh = bochs_vbe_read(VBE_DISPI_INDEX_VIRT_HEIGHT);
    int vram_known = bochs_vram_bytes(&vram);
    /* Pagina dupla so com altura virtual exatamente 2*h. Valor maior estica a janela. */
    if (vram_known && vram >= frame * 2u && vh == (uint16_t)(gfx_h * 2u)) {
      gfx_dbuf = 1;
      bochs_vbe_write(VBE_DISPI_INDEX_Y_OFFSET, 0);
      serial_puts("[visual] tela dupla\n");
      return;
    }
  }
  if (gfx_low_claimed) {
    /* troca de modo com a faixa baixa cedida a um EXE do Windows */
    gfx_back_heap = (uint8_t*)umalloc_top(gfx_back_bytes());
    gfx_back = gfx_back_heap;
    return;
  }
  if (gfx_ram_ok()) {
    gfx_back = (uint8_t*)GFX_BACK_PHYS;
    serial_puts("[visual] tela em memoria\n");
  }
}

static void gfx_frame_begin(void) {
  gfx_offscreen = 0;
  if (gfx_dbuf) {
    gfx_draw_y0 = gfx_front_y ? 0u : gfx_h;
    return;
  }
  if (gfx_back) {
    gfx_offscreen = 1;
    gfx_draw_y0 = 0;
  }
}

static void gfx_gpu_frame(void);   /* abaixo, depois do cursor */
static void shot_sync(const struct gpu_rect* r, int n);   /* captura (k_win_shot), abaixo */

static void gfx_frame_end(void) {
  if (gfx_dbuf) {
    uint64_t f = 0;
    if (rit_run) f = rc_take();
    bochs_vbe_write(VBE_DISPI_INDEX_Y_OFFSET, (uint16_t)gfx_draw_y0);
    gfx_front_y = gfx_draw_y0;
    gfx_draw_y0 = gfx_front_y;
    if (rit_run) {
      if (rc_active()) rc_shown();
      rc_drop(f);
    }
    return;
  }
  if (gfx_offscreen) {
    /* driver de placa: o unico teste dele por quadro (docs/GPU.md) */
    if (gpu_drv) {
      gfx_gpu_frame();
      return;
    }
    shot_sync(0, 0);
    gfx_copy_back();
    gfx_offscreen = 0;
  }
}

/* Na troca de modo do WIN: se ha placa com driver (ou gpudrv= no
 * VIDEO.CFG), monta o quadro em RAM e tenta o driver. Se nao der, volta a
 * escolha de sempre. Sem placa conhecida, so gpu_wanted() roda. */
static void gfx_hwcur_on(void);   /* com o cursor, mais abaixo */

/* Com o driver ativo e telas=estendida: pede ao driver a imagem larga e
 * passa a desenhar nela. Qualquer falha deixa uma tela. */
static void gfx_tela_estende(void) {
  struct gpu_telas t;
  struct gpu_mode mm;
  uint8_t* nb;
  uint32_t bytes, y, i;
  if (gfx_wide || !gpu_drv || !gfx_back || !gpu_telas_cfg()) return;
  if (gpu_telas(GPU_TELAS_CONSULTA, &t, 0) != 0 || t.n < 2 || t.h != gfx_h || t.w <= gfx_w) return;
  bytes = t.w * t.h * 4u;
  nb = (uint8_t*)umalloc_top(bytes);
  if (!nb) {
    serial_puts("[visual] sem memoria para a tela estendida\n");
    return;
  }
  /* a tela de agora na esquerda, a direita preta (o WIN redesenha tudo) */
  for (y = 0; y < gfx_h; y++) {
    uint32_t* d = (uint32_t*)(nb + y * t.w * 4u);
    const uint32_t* o = (const uint32_t*)(gfx_back + y * gfx_w * 4u);
    for (i = 0; i < gfx_w; i++) d[i] = o[i];
    for (; i < t.w; i++) d[i] = 0;
  }
  mm.w = t.w;
  mm.h = t.h;
  mm.pitch = t.w * 4u;
  mm.back = nb;
  mm.fb = t.fb;
  mm.fb_pitch = t.fb_pitch;
  mm.pci_id = mm.pci_bus = mm.pci_dev = mm.pci_fun = 0;
  if (gpu_telas(GPU_TELAS_ESTENDE, &t, &mm) != 0) {
    ufree(nb);
    serial_puts("[visual] o driver nao estendeu a tela\n");
    return;
  }
  gfx_uma_w = gfx_w;
  gfx_uma_pitch = gfx_pitch_bytes;
  gfx_uma_lfb = gfx_lfb;
  if (gfx_back_heap) ufree(gfx_back_heap);
  gfx_back_heap = nb;
  gfx_back = nb;
  gfx_w = t.w;
  gfx_pitch_bytes = t.fb_pitch;
  gfx_lfb = t.fb;
  gfx_wide = 1;
  gfx_wide_x2 = t.x2;
  serial_puts("[visual] tela estendida nas duas telas\n");
}

static void gfx_gpu_try(void) {
  struct gpu_mode m;
  int volta = gpu_suspended();
  if (!gfx_bochs || (!volta && !gpu_wanted())) return;
  if (gfx_dbuf || !gfx_back) {
    gfx_for_gpu = 1;
    gfx_buf_init();
    gfx_for_gpu = 0;
  }
  if (gfx_back) {
    m.w = gfx_w;
    m.h = gfx_h;
    m.pitch = gfx_w * 4u;
    m.back = gfx_back;
    m.fb = gfx_lfb;
    m.fb_pitch = gfx_pitch_bytes;
    m.pci_id = m.pci_bus = m.pci_dev = m.pci_fun = 0;
    if (volta ? gpu_resume(&m) == 0 : gpu_start(&m) == 0) {
      gfx_tela_estende();
      gfx_hwcur_on();
      return;
    }
  } else {
    serial_puts("[gpu] sem quadro em RAM: driver nao entra\n");
    gpu_stop("sem quadro em RAM");
  }
  gfx_buf_init();
}

static const uint8_t* glyph16(unsigned char c) {
  if (vga_bios_font_ok)
    return &vga_bios_font[(uint32_t)c * 32u];
  if (c >= 32 && c <= 126)
    return font8x8_basic[c - 32];
  return font8x8_basic['?' - 32];
}

static int glyph_rows(void) {
  return vga_bios_font_ok ? FONT_H : 8;
}

static void draw_char_scaled(int px, int py, char c, uint32_t fg, uint32_t bg, int scale) {
  const uint8_t* g = glyph16((unsigned char)c);
  int rows = glyph_rows();
  if (scale < 1) scale = 1;
  for (int i = 0; i < rows; i++) {
    uint8_t bits = g[i];
    for (int x = 0; x < FONT_W; x++) {
      uint32_t col = (bits & (uint8_t)(1 << (7 - x))) ? fg : bg;
      if (scale == 1)
        put_pixel(px + x, py + i, col);
      else
        fill_rect(px + x * scale, py + i * scale, scale, scale, col);
    }
  }
}

/* Texto sem pintar o fundo do glifo: para desenhar sobre vidro/papel. */
static void draw_char_t(int px, int py, char c, uint32_t fg, int scale) {
  const uint8_t* g = glyph16((unsigned char)c);
  int rows = glyph_rows();
  int i, x;
  if (scale < 1) scale = 1;
  for (i = 0; i < rows; i++) {
    uint8_t bits = g[i];
    for (x = 0; x < FONT_W; x++)
      if (bits & (uint8_t)(1 << (7 - x)))
        fill_rect(px + x * scale, py + i * scale, scale, scale, fg);
  }
}

static void draw_text_t(int px, int py, const char* s, uint32_t fg, int scale) {
  if (scale < 1) scale = 1;
  while (*s) {
    draw_char_t(px, py, *s++, fg, scale);
    px += FONT_W * scale;
  }
}

/* ---------------------------------------------------------------------------
 * Fonte TrueType dos titulos de janela e dos rotulos do desktop (wfont.c).
 * Ao abrir o WIN procura \SODOS\FONTS em D:, U: e nas outras unidades
 * montadas; sem o arquivo (ou em 8 bits) fica a fonte de bitmap de sempre.
 * ------------------------------------------------------------------------- */
#define WF_PX_BIG   16   /* tela >= 400 linhas (escala 2 da fonte de bitmap) */
#define WF_PX_SMALL 9
static const char* const wf_files[] = { "INTER.TTF", "ROBOTO.TTF", "NOTOSANS.TTF" };
static int wf_tried_px;   /* tamanho ja procurado: nao rele o disco a cada WIN */

static void* wf_alloc(uint32_t n) { return umalloc_top(n); }
static void wf_release(void* p) { ufree(p); }

static int wf_on(void) { return gfx_bochs && wfont_ready(); }

/* A mesma fonte em tamanho menor: o nome das BOX e os numeros delas na barra */
#define WF_PX_BOX 13
static struct wfont_face* wf_box;

static void wf_box_init(const uint8_t* ttf, int sz, int scale) {
  if (!wf_box) {
    unsigned i, n = wfont_face_size();
    wf_box = (struct wfont_face*)umalloc_top(n);
    if (!wf_box) return;
    for (i = 0; i < n; i++) ((uint8_t*)wf_box)[i] = 0;
  }
  (void)wfont_face_build(wf_box, ttf, sz, scale > 1 ? WF_PX_BOX : WF_PX_SMALL, wf_alloc,
                         wf_release);
}

static int wf_box_on(void) { return gfx_bochs && wf_box && wfont_face_height(wf_box) > 0; }

static void wf_init(int scale) {
  static const char order[] = "DUCEFGHIJKLMNOPQRSTVWXYZ";
  int want = scale > 1 ? WF_PX_BIG : WF_PX_SMALL;
  int d, f;
  if (!gfx_bochs || !um_ready()) return;
  if (wfont_ready() && wfont_px() == want) return;
  if (wf_tried_px == want) return;
  wf_tried_px = want;
  for (d = 0; order[d]; d++) {
    if (order[d] != 'U' && !drives_is_mounted(order[d])) continue;
    for (f = 0; f < (int)(sizeof(wf_files) / sizeof(wf_files[0])); f++) {
      static const char dir[] = "X:\\SODOS\\FONTS\\";
      char path[40];
      int i = 0, j, sz, rc;
      uint8_t* buf;
      for (j = 0; dir[j]; j++) path[i++] = dir[j];
      for (j = 0; wf_files[f][j]; j++) path[i++] = wf_files[f][j];
      path[i] = 0;
      path[0] = order[d];
      sz = file_size(path);
      if (sz < 1024 || sz > 8 * 1024 * 1024) continue;
      buf = (uint8_t*)umalloc_owned((uint32_t)sz + 1, 0);
      if (!buf) return;
      rc = file_load(path, (char*)buf, sz + 1) == sz
             ? wfont_build(buf, sz, want, wf_alloc, wf_release) : -9;
      if (rc == 0) wf_box_init(buf, sz, scale);
      ufree(buf);
      serial_puts("[wfont] ");
      serial_puts(path);
      serial_puts(rc == 0 ? " ok\n" : " falhou\n");
      if (rc == 0) return;
    }
  }
  serial_puts("[wfont] sem \\SODOS\\FONTS: titulos com a fonte de bitmap\n");
}

/* Texto com a fonte TrueType por cima do que ja esta na tela (cor PIXA, como
 * fill_rect). (x,y) = canto de cima da linha; nenhuma letra passa de x_lim
 * (0 = sem limite). Devolve a largura desenhada. */
static int wf_text_f(const struct wfont_face* f, int x, int y, const char* s, uint32_t color,
                     int x_lim) {
  uint32_t c = pix32(color);
  uint32_t cr = (c >> 16) & 0xFFu, cg = (c >> 8) & 0xFFu, cb = c & 0xFFu;
  int pen = x * 256, base = y + (f ? wfont_face_ascent(f) : wfont_ascent());
  int xr = (int)gfx_w;
  if (x_lim > 0 && x_lim < xr) xr = x_lim;
  for (; *s; s++) {
    const struct wfont_glyph* g =
        f ? wfont_face_glyph(f, (unsigned char)*s) : wfont_glyph((unsigned char)*s);
    int gx = ((pen + 128) >> 8) + g->left, gy = base - g->top, i, j;
    if (x_lim > 0 && ((pen + g->adv + 128) >> 8) > x_lim) break;
    for (j = 0; g->a && j < g->h; j++) {
      int yy = gy + j;
      volatile uint32_t* row;
      const uint8_t* al = g->a + j * g->w;
      if (yy < 0 || yy >= (int)gfx_h) continue;
      row = (volatile uint32_t*)gfx_at(0, yy);
      for (i = 0; i < g->w; i++) {
        int xx = gx + i;
        uint32_t a = al[i], na, d;
        if (!a || xx < 0 || xx >= xr) continue;
        if (a == 255) {
          row[xx] = c;
          continue;
        }
        na = 255u - a;
        d = row[xx];
        row[xx] = (c & 0xFF000000u) |
                  (((cr * a + ((d >> 16) & 0xFFu) * na + 127u) / 255u) << 16) |
                  (((cg * a + ((d >> 8) & 0xFFu) * na + 127u) / 255u) << 8) |
                  ((cb * a + (d & 0xFFu) * na + 127u) / 255u);
      }
    }
    pen += g->adv;
  }
  return ((pen + 128) >> 8) - x;
}

static int wf_text(int x, int y, const char* s, uint32_t color, int x_lim) {
  return wf_text_f(0, x, y, s, color, x_lim);
}

static void draw_char_font(int px, int py, char c, uint32_t fg, uint32_t bg) {
  draw_char_scaled(px, py, c, fg, bg, 1);
}

static void draw_string_font(int px, int py, const char* s, uint32_t fg, uint32_t bg) {
  int step = FONT_W;
  while (*s) {
    draw_char_font(px, py, *s++, fg, bg);
    px += step;
  }
}

static void draw_string_scaled(int px, int py, const char* s, uint32_t fg, uint32_t bg, int scale) {
  if (scale < 1) scale = 1;
  while (*s) {
    draw_char_scaled(px, py, *s++, fg, bg, scale);
    px += FONT_W * scale;
  }
}

static void delay_loop(void) {
  volatile int i;
  for (i = 0; i < 500000; i++) { }
}

/* 1 se o 8042 aceita um byte; 0 se ficou ocupado (~100 ms) ou nao existe.
 * Sem limite, um PC sem 8042 (0x64 = 0xFF) ou com o buffer travado prendia o
 * WIN aqui para sempre, antes de desenhar a tela. */
static int ps2_wait_write(void) {
  uint32_t t0 = net_ms(), spins = 0;
  for (;;) {
    uint8_t st = inb(0x64);
    if (st == 0xFF) return 0;
    if (!(st & 2)) return 1;
    if (net_has_clock() ? (net_ms() - t0) >= 100u : ++spins > 2000000u) return 0;
  }
}

/* 1 se um mouse PS/2 (de verdade ou emulado pelo firmware) respondeu 0xFA ao F4.
 * Sem porta auxiliar (notebooks atuais), o F4 vai ao teclado ou some. */
static int ps2_mouse_init(void) {
  uint32_t t0, spins = 0;
  int ack = 0;
  if (inb(0x64) == 0xFF) return 0;   /* sem controlador */
  if (!ps2_wait_write()) return 0;
  outb(0x64, 0xA8);
  for (volatile int i = 0; i < 10000; i++) { }
  if (!ps2_wait_write()) return 0;
  outb(0x64, 0xD4);
  if (!ps2_wait_write()) return 0;
  outb(0x60, 0xF4);
  t0 = net_ms();
  for (;;) {
    uint8_t st = inb(0x64);
    /* O limite vale tambem com dado pendente: 0xFF ou um buffer que nunca
     * esvazia nao podem segurar o laco. */
    if (net_has_clock() ? (net_ms() - t0) >= 50u : ++spins > 2000000u) break;
    if (st == 0xFF) break;
    if (st & 1) {
      uint8_t b = inb(0x60);
      if ((st & 0x20) && b == 0xFA) ack = 1;
      continue;
    }
    if (ack) break;
  }
  return ack;
}

/* Alguns controladores deixam a porta 1 (teclado) desativada apos comandos ao auxiliar. */
static void ps2_enable_keyboard_port(void) {
  if (!ps2_wait_write()) return;
  outb(0x64, 0xAE);
}

/* Seta do Windows: B = contorno preto, W = miolo branco, espaco = transparente.
 * A ponta (canto superior esquerdo) e o hotspot e pode encostar na borda.
 * O rabinho (linhas de baixo) e torto de proposito: nao "conserte". */
/* Todas as formas tem CUR_W x CUR_H (a seta com espacos a direita); o
 * hotspot (cur_hx, cur_hy) e o ponto do mouse, em pixels da forma. As outras
 * formas o programa pede pelo k_gui_cursor (o WINE: SetCursor), 14/12/26. */
#define CUR_W 17
#define CUR_H 17
#define CUR_SCALE_MAX 2
static const char cur_seta[CUR_H][CUR_W + 1] = {
  "B                ",
  "BB               ",
  "BWB              ",
  "BWWB             ",
  "BWWWB            ",
  "BWWWWB           ",
  "BWWWWWB          ",
  "BWWWWWWB         ",
  "BWWWWWWWB        ",
  "BWWWWWWWWB       ",
  "BWWWWBBBBBB      ",
  "BWWBWB           ",
  "BWB BWB          ",
  "BB   BWB         ",
  "B     BWB        ",
  "       BWB       ",
  "        BB       ",
};
static const char cur_we[CUR_H][CUR_W + 1] = {
  "                 ",
  "                 ",
  "                 ",
  "                 ",
  "    B       B    ",
  "   BWB     BWB   ",
  "  BWWB     BWWB  ",
  " BWWWBBBBBBBWWWB ",
  "BWWWWWWWWWWWWWWWB",
  " BWWWBBBBBBBWWWB ",
  "  BWWB     BWWB  ",
  "   BWB     BWB   ",
  "    B       B    ",
  "                 ",
  "                 ",
  "                 ",
  "                 ",
};
static const char cur_ns[CUR_H][CUR_W + 1] = {
  "        B        ",
  "       BWB       ",
  "      BWWWB      ",
  "     BWWWWWB     ",
  "    BWWWWWWWB    ",
  "     BBBWBBB     ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "     BBBWBBB     ",
  "    BWWWWWWWB    ",
  "     BWWWWWB     ",
  "      BWWWB      ",
  "       BWB       ",
  "        B        ",
};
static const char cur_nwse[CUR_H][CUR_W + 1] = {
  " BBBBBB          ",
  "BWWWWWWB         ",
  "BWWWWWB          ",
  "BWWWWB           ",
  "BWWWWB           ",
  "BWWBBWB          ",
  "BWB  BWB         ",
  " B    BWB        ",
  "       BWB       ",
  "        BWB    B ",
  "         BWB  BWB",
  "          BWBBWWB",
  "           BWWWWB",
  "           BWWWWB",
  "          BWWWWWB",
  "         BWWWWWWB",
  "          BBBBBB ",
};
static const char cur_nesw[CUR_H][CUR_W + 1] = {
  "          BBBBBB ",
  "         BWWWWWWB",
  "          BWWWWWB",
  "           BWWWWB",
  "           BWWWWB",
  "          BWBBWWB",
  "         BWB  BWB",
  "        BWB    B ",
  "       BWB       ",
  " B    BWB        ",
  "BWB  BWB         ",
  "BWWBBWB          ",
  "BWWWWB           ",
  "BWWWWB           ",
  "BWWWWWB          ",
  "BWWWWWWB         ",
  " BBBBBB          ",
};
static const char cur_tudo[CUR_H][CUR_W + 1] = {
  "        B        ",
  "       BWB       ",
  "      BWWWB      ",
  "     BWWWWWB     ",
  "    BWWWWWWWB    ",
  "   BWBBBWBBBWB   ",
  "  BWWB BWB BWWB  ",
  " BWWWBBBWBBBWWWB ",
  "BWWWWWWWWWWWWWWWB",
  " BWWWBBBWBBBWWWB ",
  "  BWWB BWB BWWB  ",
  "   BWBBBWBBBWB   ",
  "    BWWWWWWWB    ",
  "     BWWWWWB     ",
  "      BWWWB      ",
  "       BWB       ",
  "        B        ",
};
static const char cur_ibeam[CUR_H][CUR_W + 1] = {
  "      BB BB      ",
  "     BWWBWWB     ",
  "      BBWBB      ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "      BBWBB      ",
  "     BWWBWWB     ",
  "      BB BB      ",
};
/* SETA_NADA: seta escondida sobre a janela (jogo com a mira presa: o WINE
 * pede no SetCursor(NULL)/ShowCursor(FALSE)) */
#define CUR_VAZIA "                 "
static const char cur_nada[CUR_H][CUR_W + 1] = {
  CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA,
  CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA,
};
/* SETA_*: k_gui_cursor; a ordem e a do so.h */
static const struct {
  const char (*rows)[CUR_W + 1];
  int hx, hy;
} cur_formas[] = {
  {cur_seta, 0, 0}, {cur_we, 8, 8}, {cur_ns, 8, 8}, {cur_nwse, 8, 8},
  {cur_nesw, 8, 8}, {cur_tudo, 8, 8}, {cur_ibeam, 8, 8}, {cur_nada, 0, 0},
};
#define SETA_N ((int)(sizeof(cur_formas) / sizeof(cur_formas[0])))
static const char (*cur_row)[CUR_W + 1] = cur_seta; /* a forma na tela */
static int cur_hx, cur_hy, cur_n;
static uint32_t cursor_under[CUR_W * CUR_SCALE_MAX * CUR_H * CUR_SCALE_MAX];
static int cursor_saved;
static int old_mx, old_my, cur_bw, cur_bh;

static int cur_scale(void) {
  return (gfx_h >= 400u) ? 2 : 1;
}

/* ---------------------------------------------------------------------------
 * Cursor da RIT (Raw Input Thread, mais abaixo). Com a RIT ligada no WIN, a
 * seta mora so na pagina visivel e quem a move e a RIT, na CPU dela, assim
 * que o mouse anda: o mundo pode estar desenhando, rodando um programa ou
 * esperando o BKL que a seta nao para. Regras (rc_lk protege tudo):
 * - quadro em montagem (back buffer ou a outra pagina) nao leva a seta;
 *   gfx_copy_back / a troca de pagina a desenham em rit_x,rit_y (rc_shown);
 * - fora de quadro o mundo segue o protocolo de sempre: cursor_restore antes
 *   de desenhar na tela (rc_hidden = 1), cursor_redraw_at depois;
 * - o arrasto rapido (dc_*) compoe a seta ele mesmo (rc_hidden ate o quadro).
 * So com LFB de 32 bits sem driver de placa nem tela estendida; nos outros
 * modos o cursor fica como era (o mundo desenha). SET RITCUR=0 desliga. */
static volatile int rc_lk;
static volatile int rc_hidden;          /* o mundo esta desenhando na tela */
static volatile int rit_run;            /* RIT ligada (dentro do WIN) */
static volatile int rit_cur_on;         /* a RIT move a seta (rc_ok no inicio) */
static volatile int32_t rit_x, rit_y;   /* ponta da seta agora */
static uint32_t rc_draws, rc_busy;
int vt_win_fg(void);                    /* kernel/vt.c: o WIN e a tela visivel */

static uint64_t rc_take(void) {
  uint64_t f;
  __asm__ volatile ("pushfq; popq %0; cli" : "=r"(f) :: "memory");
  while (__atomic_exchange_n(&rc_lk, 1, __ATOMIC_ACQUIRE)) __builtin_ia32_pause();
  return f;
}
static int rc_try(uint64_t* f) {
  __asm__ volatile ("pushfq; popq %0; cli" : "=r"(*f) :: "memory");
  if (!__atomic_exchange_n(&rc_lk, 1, __ATOMIC_ACQUIRE)) return 1;
  if (*f & 0x200) __asm__ volatile ("sti" ::: "memory");
  return 0;
}
static void rc_drop(uint64_t f) {
  __atomic_store_n(&rc_lk, 0, __ATOMIC_RELEASE);
  if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
}

/* A RIT pode desenhar a seta neste modo de video? (com rc_lk) */
static int rc_active(void) {
  if (!(rit_run && rit_cur_on && gfx_live && gfx_bochs && gfx_lfb && gfx_w && gfx_h &&
        !gpu_hwcur && !gfx_wide && vt_win_fg()))
    return 0;
  /* driver de placa (AMDGOP): o back buffer e a tela e o present copia para
   * o LFB; sem ele: back buffer copiado ou pagina dupla do Bochs */
  if (gpu_drv) return gfx_back && !gfx_dbuf;
  return gfx_back || gfx_dbuf;
}

/* Com driver de placa o back buffer nunca tem a seta e e o que a tela
 * mostra: o fundo da seta vem dele (sem copia guardada). */
static int rc_from_back(void) {
  return gpu_drv && gfx_back;
}

/* Pixel da pagina visivel, no formato de put_pixel/get_pixel. */
static volatile uint8_t* rc_px(int x, int y) {
  return gfx_lfb + ((uint32_t)y + gfx_front_y) * gfx_pitch_bytes + (uint32_t)x * 4u;
}
static void rc_put(int x, int y, uint32_t c) {
  volatile uint8_t* p;
  if (x < 0 || y < 0 || (uint32_t)x >= gfx_w || (uint32_t)y >= gfx_h) return;
  p = rc_px(x, y);
  p[0] = (uint8_t)((c >> 16) & 0xFFu);
  p[1] = (uint8_t)((c >> 8) & 0xFFu);
  p[2] = (uint8_t)(c & 0xFFu);
  p[3] = (uint8_t)((c >> 24) & 0xFFu);
}
static uint32_t rc_get(int x, int y) {
  volatile uint8_t* p;
  if (x < 0 || y < 0 || (uint32_t)x >= gfx_w || (uint32_t)y >= gfx_h) return 0;
  p = rc_px(x, y);
  return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | (uint32_t)p[2] | (uint32_t)p[3] << 24;
}

/* Tira a seta da pagina visivel (repoe o que estava embaixo). */
static void rc_restore(void) {
  int k = 0, dy, dx;
  if (!cursor_saved) return;
  if (rc_from_back()) {
    for (dy = 0; dy < cur_bh; dy++) {
      int y = old_my + dy;
      if (y < 0 || (uint32_t)y >= gfx_h) continue;
      for (dx = 0; dx < cur_bw; dx++) {
        int x = old_mx + dx;
        if (x < 0 || (uint32_t)x >= gfx_w) continue;
        *(volatile uint32_t*)rc_px(x, y) = *(const uint32_t*)(gfx_back + ((uint32_t)y * gfx_w + (uint32_t)x) * 4u);
      }
    }
    cursor_saved = 0;
    return;
  }
  for (dy = 0; dy < cur_bh; dy++)
    for (dx = 0; dx < cur_bw; dx++)
      rc_put(old_mx + dx, old_my + dy, cursor_under[k++]);
  cursor_saved = 0;
}

/* Desenha a seta em (mx,my) na pagina visivel, guardando o fundo. */
static void rc_draw(int mx, int my) {
  int scale = cur_scale();
  int bw = CUR_W * scale, bh = CUR_H * scale;
  int k = 0, dy, dx, ry, rx, oy, ox;
  uint32_t black = PIXA(0, 0, 0), white = PIXA(255, 255, 255);
  mx -= cur_hx * scale; /* a caixa comeca antes do ponto do mouse */
  my -= cur_hy * scale;
  if (mx < 0) mx = 0;
  if (my < 0) my = 0;
  if ((uint32_t)mx >= gfx_w) mx = (int)gfx_w - 1;
  if ((uint32_t)my >= gfx_h) my = (int)gfx_h - 1;
  if (mx + bw > (int)gfx_w) bw = (int)gfx_w - mx;
  if (my + bh > (int)gfx_h) bh = (int)gfx_h - my;
  if (bw < 0) bw = 0;
  if (bh < 0) bh = 0;
  old_mx = mx;
  old_my = my;
  cur_bw = bw;
  cur_bh = bh;
  if (!rc_from_back())
    for (dy = 0; dy < bh; dy++)
      for (dx = 0; dx < bw; dx++)
        cursor_under[k++] = rc_get(mx + dx, my + dy);
  for (ry = 0; ry < CUR_H; ry++)
    for (rx = 0; rx < CUR_W; rx++) {
      char c = cur_row[ry][rx];
      if (c == ' ') continue;
      for (oy = 0; oy < scale; oy++)
        for (ox = 0; ox < scale; ox++)
          rc_put(mx + rx * scale + ox, my + ry * scale + oy, c == 'W' ? white : black);
    }
  cursor_saved = 1;
  rc_draws++;
}

/* Quadro novo na tela (copia do back buffer ou troca de pagina): a seta
 * velha sumiu com ele; desenha na posicao de agora. Com rc_lk. */
static void rc_shown(void) {
  cursor_saved = 0;
  if (!rc_hidden) rc_draw((int)rit_x, (int)rit_y);
}

/* Pixel do back buffer (o formato do LFB) <-> o de put_pixel/rc_put: os
 * bytes 0 e 2 trocados. A troca e a propria inversa. */
static uint32_t rc_swap02(uint32_t v) {
  return (v & 0xFF00FF00u) | ((v >> 16) & 0xFFu) | ((v & 0xFFu) << 16);
}

static void rc_movs(volatile uint32_t* dst, const uint32_t* src, uint32_t n) {
  __asm__ volatile ("rep movsl" : "+S"(src), "+D"(dst), "+c"(n) : : "memory");
}

/* A copia do back buffer para a tela pode levar a seta junto (rc_copy_rect)?
 * So com back buffer em RAM, sem pagina dupla nem driver de placa. Com rc_lk. */
static int rc_copy_ok(void) {
  return rc_active() && gfx_back && !gfx_dbuf && !gpu_drv;
}

/* Copia o retangulo [x0,x1) x [y0,y1) do back buffer para a pagina visivel
 * com a seta da RIT ja composta nas linhas dela: cada linha vai para a tela
 * uma vez, pronta, e a seta nunca some (o que sumia era a seta apagada pela
 * copia ate o rc_shown do fim). O fundo da seta sai do proprio back buffer.
 * Com rc_lk e rc_copy_ok(). */
static void rc_copy_rect(int x0, int y0, int x1, int y1) {
  int scale = cur_scale();
  int show = !rc_hidden;
  int nx = 0, ny = 0, bw = 0, bh = 0, keep = 0, r;
  uint32_t white = rc_swap02(PIXA(255, 255, 255)), black = rc_swap02(PIXA(0, 0, 0));
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > (int)gfx_w) x1 = (int)gfx_w;
  if (y1 > (int)gfx_h) y1 = (int)gfx_h;
  if (x0 >= x1 || y0 >= y1) return;
  if (show) {
    /* a mesma caixa de rc_draw */
    nx = (int)rit_x - cur_hx * scale;
    ny = (int)rit_y - cur_hy * scale;
    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    if ((uint32_t)nx >= gfx_w) nx = (int)gfx_w - 1;
    if ((uint32_t)ny >= gfx_h) ny = (int)gfx_h - 1;
    bw = CUR_W * scale;
    bh = CUR_H * scale;
    if (nx + bw > (int)gfx_w) bw = (int)gfx_w - nx;
    if (ny + bh > (int)gfx_h) bh = (int)gfx_h - ny;
    if (bw < 0) bw = 0;
    if (bh < 0) bh = 0;
  }
  if (cursor_saved) {
    if (show && nx == old_mx && ny == old_my && bw == cur_bw && bh == cur_bh)
      keep = 1;          /* mesma caixa: fora do retangulo a seta ja esta la */
    else if (old_mx >= x0 && old_my >= y0 && old_mx + cur_bw <= x1 && old_my + cur_bh <= y1)
      cursor_saved = 0;  /* a copia cobre a seta velha inteira */
    else
      rc_restore();
  }
  for (r = y0; r < y1; r++) {
    const uint32_t* src = (const uint32_t*)(gfx_back + (uint32_t)r * gfx_w * 4u);
    volatile uint32_t* dst = (volatile uint32_t*)(gfx_lfb + ((uint32_t)r + gfx_front_y) * gfx_pitch_bytes);
    int a, b, x, dy;
    if (!show || r < ny || r >= ny + bh || nx >= x1 || nx + bw <= x0) {
      rc_movs(dst + x0, src + x0, (uint32_t)(x1 - x0));
      continue;
    }
    a = nx > x0 ? nx : x0;
    b = nx + bw < x1 ? nx + bw : x1;
    dy = r - ny;
    if (a > x0) rc_movs(dst + x0, src + x0, (uint32_t)(a - x0));
    for (x = a; x < b; x++) {
      int dx = x - nx;
      uint32_t bg = src[x];
      char c = cur_row[dy / scale][dx / scale];
      cursor_under[dy * bw + dx] = rc_swap02(bg);
      dst[x] = c == ' ' ? bg : c == 'W' ? white : black;
    }
    if (x1 > b) rc_movs(dst + b, src + b, (uint32_t)(x1 - b));
  }
  if (!show) return;
  if (!keep) {
    /* pedaco da caixa fora do retangulo: o fundo e o que a tela tem */
    int dy, dx;
    for (dy = 0; dy < bh; dy++)
      for (dx = 0; dx < bw; dx++) {
        int x = nx + dx, y = ny + dy;
        char c;
        if (x >= x0 && x < x1 && y >= y0 && y < y1) continue;
        cursor_under[dy * bw + dx] = rc_get(x, y);
        c = cur_row[dy / scale][dx / scale];
        if (c != ' ') rc_put(x, y, c == 'W' ? PIXA(255, 255, 255) : PIXA(0, 0, 0));
      }
  }
  old_mx = nx;
  old_my = ny;
  cur_bw = bw;
  cur_bh = bh;
  cursor_saved = 1;
  rc_draws++;
}

/* 1 se o mundo esta desenhando direto na pagina visivel (fora de quadro). */
static int rc_world_on_front(void) {
  return !gfx_offscreen && gfx_draw_y0 == gfx_front_y;
}

/* Arrasto rapido e saida da tela do WIN: a seta sai e a RIT para de
 * desenhar ate o proximo quadro (cursor_redraw_at). keep = so marca. */
static void rc_hide(int keep) {
  uint64_t f = rc_take();
  if (rc_active()) {
    if (!keep) rc_restore();
    else cursor_saved = 0;
    rc_hidden = 1;
  }
  rc_drop(f);
}

static void cursor_restore(void) {
  int k = 0;
  int dy, dx;
  if (rit_run) {
    uint64_t f = rc_take();
    if (rc_active()) {
      /* em quadro a seta nao esta no back buffer: nada a tirar */
      if (rc_world_on_front()) {
        rc_restore();
        rc_hidden = 1;
      }
      rc_drop(f);
      return;
    }
    rc_drop(f);
  }
  if (!cursor_saved) return;
  for (dy = 0; dy < cur_bh; dy++)
    for (dx = 0; dx < cur_bw; dx++)
      put_pixel(old_mx + dx, old_my + dy, cursor_under[k++]);
  cursor_saved = 0;
}

/* Apaga o cursor na ultima posicao (repoe cursor_under) e desenha-o em (mx,my).
 * Para o rato: restore + redesenho. Para teclado: chamar cursor_restore ANTES de
 * desenhar texto na zona do cursor; depois so cursor_redraw_at (sem restore no inicio). */
static void gfx_hwcur_move(int x, int y);   /* abaixo */

static void cursor_redraw_at(int mx, int my, uint32_t cursor_color) {
  int scale = cur_scale();
  /* cursor da placa (docs/GPU.md, etapa 4): fica fora do quadro */
  if (gpu_hwcur) {
    gfx_hwcur_move(mx, my);
    return;
  }
  int bw = CUR_W * scale;
  int bh = CUR_H * scale;
  int k = 0;
  int dy, dx, ry, rx, oy, ox;
  uint32_t black = gfx_bochs ? PIXA(0, 0, 0) : 0u;
  if (rit_run) {
    uint64_t f = rc_take();
    if (rc_active()) {
      /* a seta vai na posicao da RIT (a de agora, nao a do evento); em
       * quadro, quem desenha e gfx_copy_back / a troca de pagina */
      if (rc_world_on_front()) {
        rc_restore();
        rc_hidden = 0;
        rc_draw((int)rit_x, (int)rit_y);
      } else {
        rc_hidden = 0;
      }
      rc_drop(f);
      return;
    }
    rc_drop(f);
  }
  uint32_t white = gfx_bochs ? PIXA(255, 255, 255) : 15u;
  (void)cursor_color;
  mx -= cur_hx * scale;
  my -= cur_hy * scale;
  if (mx < 0) mx = 0;
  if (my < 0) my = 0;
  if ((uint32_t)mx >= gfx_w) mx = (int)gfx_w - 1;
  if ((uint32_t)my >= gfx_h) my = (int)gfx_h - 1;
  if (mx + bw > (int)gfx_w) bw = (int)gfx_w - mx;
  if (my + bh > (int)gfx_h) bh = (int)gfx_h - my;
  if (bw < 0) bw = 0;
  if (bh < 0) bh = 0;
  old_mx = mx;
  old_my = my;
  cur_bw = bw;
  cur_bh = bh;
  for (dy = 0; dy < bh; dy++)
    for (dx = 0; dx < bw; dx++)
      cursor_under[k++] = get_pixel(mx + dx, my + dy);
  for (ry = 0; ry < CUR_H; ry++) {
    for (rx = 0; rx < CUR_W; rx++) {
      char c = cur_row[ry][rx];
      uint32_t col;
      if (c == ' ') continue;
      col = (c == 'W') ? white : black;
      for (oy = 0; oy < scale; oy++)
        for (ox = 0; ox < scale; ox++)
          put_pixel(mx + rx * scale + ox, my + ry * scale + oy, col);
    }
  }
  cursor_saved = 1;
}

/* ---------------------------------------------------------------------------
 * Areas alteradas para o driver de placa (docs/GPU.md, etapa 3). So sao
 * gravadas com driver ativo; sem ele nada aqui roda alem dos testes listados
 * na tabela de custo. Com driver, gfx_offscreen fica 1 entre os quadros: o
 * back buffer e a tela, e o que se desenha fora de um quadro (cursor,
 * arrasto) vai para ele e e apresentado so naquele retangulo.
 * ------------------------------------------------------------------------- */
#define GFX_DMG_MAX 10
static struct gpu_rect gfx_dmg[GFX_DMG_MAX];
static int gfx_dmg_n, gfx_dmg_over;
/* 1 = o quadro em montagem so mudou nas areas de gfx_dmg (need_draw == 2) */
static int gfx_frame_dmg;
/* cursor na tela pela ultima apresentacao */
static struct gpu_rect gfx_cur_shown;

static void gfx_dmg_add(int x, int y, int w, int h) {
  if (x < 0) {
    w += x;
    x = 0;
  }
  if (y < 0) {
    h += y;
    y = 0;
  }
  if (x + w > (int)gfx_w) w = (int)gfx_w - x;
  if (y + h > (int)gfx_h) h = (int)gfx_h - y;
  if (w <= 0 || h <= 0) return;
  if (gfx_dmg_n >= GFX_DMG_MAX) {
    gfx_dmg_over = 1;
    return;
  }
  gfx_dmg[gfx_dmg_n].x = x;
  gfx_dmg[gfx_dmg_n].y = y;
  gfx_dmg[gfx_dmg_n].w = w;
  gfx_dmg[gfx_dmg_n].h = h;
  gfx_dmg_n++;
}

/* ---------- captura da tela (k_win_shot: RECVID) ----------
 * O back buffer nem sempre e a tela: no meio da montagem de um quadro uma
 * janela de tras pode estar desenhada inteira, por cima das da frente, ate o
 * WIN as redesenhar. O k_win_shot lia o back buffer na hora e o RECVID
 * gravava esses estados (02/12/26: Commands e o Explorer de tras aparecendo e
 * sumindo por cima do Claude). Agora cada apresentacao copia o que foi
 * mostrado (as areas apresentadas, dentro do retangulo pedido) para shot_buf,
 * e o k_win_shot le dali: so quadros que foram para a tela. */
static struct {
  int x, y, w, h;
  uint32_t* buf;        /* w * h, 0x00RRGGBB como o back buffer */
  uint32_t t_req;       /* ultimo k_win_shot (irq_ticks) */
  int valid;            /* buf tem um quadro apresentado inteiro */
} shot;

static void shot_rows(int x0, int y0, int x1, int y1) {
  int y;
  if (x0 < shot.x) x0 = shot.x;
  if (y0 < shot.y) y0 = shot.y;
  if (x1 > shot.x + shot.w) x1 = shot.x + shot.w;
  if (y1 > shot.y + shot.h) y1 = shot.y + shot.h;
  if (x1 > (int)gfx_w) x1 = (int)gfx_w;
  if (y1 > (int)gfx_h) y1 = (int)gfx_h;
  for (y = y0; y < y1 && x0 < x1; y++) {
    const uint32_t* src = (const uint32_t*)(const void*)gfx_back + (uint32_t)y * gfx_w + (uint32_t)x0;
    uint32_t* dst = shot.buf + (uint32_t)(y - shot.y) * (uint32_t)shot.w + (uint32_t)(x0 - shot.x);
    uint32_t n = (uint32_t)(x1 - x0);
    __asm__ volatile ("rep movsl" : "+S"(src), "+D"(dst), "+c"(n) : : "memory");
  }
}

/* Na apresentacao: r/n = as areas mostradas (0 = a tela inteira). */
static void shot_sync(const struct gpu_rect* r, int n) {
  int i;
  if (!shot.buf) return;
  if ((uint32_t)irq_ticks() - shot.t_req > 5000u) {   /* ninguem mais captura */
    ufree(shot.buf);
    shot.buf = 0;
    shot.valid = 0;
    return;
  }
  if (!gfx_back) return;
  if (!r || n <= 0 || !shot.valid) {
    shot_rows(shot.x, shot.y, shot.x + shot.w, shot.y + shot.h);
    shot.valid = 1;
    return;
  }
  for (i = 0; i < n; i++) shot_rows(r[i].x, r[i].y, r[i].x + r[i].w, r[i].y + r[i].h);
}

/* Mostra o back buffer pela placa; se o driver cair, pela CPU. */
static int win_api_dirty;   /* definida mais abaixo */

static void sup_apos_present(const struct gpu_rect* r, int n);   /* J2, mais abaixo */
#define SUP_PRES 64
static int sup_corta(const struct gpu_rect* r, int n, struct gpu_rect* o);

static void gfx_gpu_show(const struct gpu_rect* r, int n) {
  int rc;
  struct gpu_rect rr[SUP_PRES];
  int nr;
  shot_sync(r, n);
  /* J2: o que a placa vai copiar de um BO nao sai do back buffer (la esta o
   * conteudo velho da RAM: piscaria ate a copia chegar) */
  nr = sup_corta(r, n, rr);
  if (nr < 0) rc = gpu_present(r, n);
  else rc = nr ? gpu_present(rr, nr) : 0;
  if (rc == 0) sup_apos_present(r, n);
  if (rc == 0 && rit_run) {
    /* o present pos o back buffer (sem a seta) por cima: a seta da RIT volta */
    uint64_t f = rc_take();
    if (rc_active()) {
      rc_restore();
      if (!rc_hidden) rc_draw((int)rit_x, (int)rit_y);
    }
    rc_drop(f);
  }
  if (rc != 0) {
    if (gfx_wide) {
      /* o fini do driver ja voltou o fb do GOP; o proximo quadro e inteiro */
      gfx_buf_init();
      win_api_dirty = 1;
      return;
    }
    gfx_copy_back();
    gfx_offscreen = 0;
  }
}

static void gfx_cur_mark(void) {
  gfx_cur_shown.x = old_mx;
  gfx_cur_shown.y = old_my;
  gfx_cur_shown.w = cursor_saved ? cur_bw : 0;
  gfx_cur_shown.h = cursor_saved ? cur_bh : 0;
}

static void gfx_gpu_frame(void) {
  const struct gpu_rect* r = 0;
  int n = 0;
  if (gfx_frame_dmg && !gfx_dmg_over && gfx_dmg_n > 0) {
    /* o quadro redesenha o cursor onde o mouse esta: as duas posicoes */
    gfx_dmg_add(gfx_cur_shown.x, gfx_cur_shown.y, gfx_cur_shown.w, gfx_cur_shown.h);
    if (cursor_saved) gfx_dmg_add(old_mx, old_my, cur_bw, cur_bh);
    if (!gfx_dmg_over) {
      r = gfx_dmg;
      n = gfx_dmg_n;
    }
  }
  gfx_cur_mark();
  gfx_dmg_n = 0;
  gfx_dmg_over = 0;
  gfx_frame_dmg = 0;
  gfx_gpu_show(r, n);
}

/* definidas mais abaixo (posicao do mouse e pedido de redesenho do WIN) */
static int32_t sys_mx, sys_my;
static int win_api_dirty;

/* Cursor da placa: so a posicao. Se o driver cair, o quadro volta a CPU e o
 * proximo quadro inteiro ja desenha o cursor por software. */
static void gfx_hwcur_move(int x, int y) {
  if (gpu_cursor_move(x, y) != 0) {
    if (gfx_wide) {
      gfx_buf_init();
      win_api_dirty = 1;
      return;
    }
    gfx_copy_back();
    gfx_offscreen = 0;
    win_api_dirty = 1;
  }
}

/* Entrega a forma da seta (cur_row, na escala da tela) ao driver. */
static int gfx_hwcur_img(void) {
  int scale = cur_scale(), w = CUR_W * scale, h = CUR_H * scale, x, y;
  uint32_t* img;
  if (!gpu_drv || !(gpu_drv->caps & GPU_CAP_CURSOR) || w > 64 || h > 64) return 0;
  img = (uint32_t*)umalloc_owned((uint32_t)(w * h) * 4u, 0);
  if (!img) return 0;
  for (y = 0; y < h; y++)
    for (x = 0; x < w; x++) {
      char c = cur_row[y / scale][x / scale];
      img[y * w + x] = c == 'W' ? 0xFFFFFFFFu : c == 'B' ? 0xFF000000u : 0u;
    }
  gpu_cursor_set(img, w, h, cur_hx * scale, cur_hy * scale);
  ufree(img);
  return 1;
}
static void gfx_hwcur_on(void) {
  if (!gfx_hwcur_img()) return;
  if (gpu_hwcur) {
    /* a seta saiu do quadro: o proximo quadro inteiro vem sem ela */
    cursor_saved = 0;
    gfx_cur_shown.w = gfx_cur_shown.h = 0;
    gfx_hwcur_move((int)sys_mx, (int)sys_my);
    win_api_dirty = 1;
  }
}

static void cursor_draw(int mx, int my, uint32_t cursor_color) {
  struct gpu_rect r[2];
  if (gpu_hwcur) {
    gfx_hwcur_move(mx, my);
    return;
  }
  cursor_restore();
  cursor_redraw_at(mx, my, cursor_color);
  /* com driver o cursor foi para o back buffer: mostra so as duas caixas */
  if (gpu_drv && gfx_offscreen) {
    r[0] = gfx_cur_shown;
    gfx_cur_mark();
    r[1] = gfx_cur_shown;
    gfx_gpu_show(r[0].w > 0 ? r : r + 1, r[0].w > 0 ? 2 : 1);
  }
}

/* Troca a forma da seta na tela (SETA_*). A caixa guardada (fundo) nao
 * depende da forma: tira a velha e desenha a nova no mesmo lugar. */
static void seta_forma(int n) {
  uint64_t f;
  if (n < 0 || n >= SETA_N) n = 0;
  if (n == cur_n) return;
  if (gpu_hwcur) {
    cur_row = cur_formas[n].rows;
    cur_hx = cur_formas[n].hx;
    cur_hy = cur_formas[n].hy;
    cur_n = n;
    gfx_hwcur_img();
    gfx_hwcur_move((int)sys_mx, (int)sys_my);
    return;
  }
  f = rc_take();
  if (rit_run && rc_active()) {
    rc_restore();
    cur_row = cur_formas[n].rows;
    cur_hx = cur_formas[n].hx;
    cur_hy = cur_formas[n].hy;
    cur_n = n;
    if (!rc_hidden) rc_draw((int)rit_x, (int)rit_y);
    rc_drop(f);
    return;
  }
  rc_drop(f);
  if (cursor_saved) cursor_restore();
  cur_row = cur_formas[n].rows;
  cur_hx = cur_formas[n].hx;
  cur_hy = cur_formas[n].hy;
  cur_n = n;
  cursor_draw((int)sys_mx, (int)sys_my, 0);
}

/* Uma so posicao para o desktop e para a janela canvas (navegador). */
static int32_t sys_mx = -1, sys_my = -1;

/* A ponta da seta pode ir ate o ultimo pixel. O desenho que sair da tela e cortado. */
static void sys_mouse_set(int32_t x, int32_t y) {
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  if (gfx_w > 0 && x >= (int32_t)gfx_w) x = (int32_t)gfx_w - 1;
  if (gfx_h > 0 && y >= (int32_t)gfx_h) y = (int32_t)gfx_h - 1;
  sys_mx = x;
  sys_my = y;
}
/* O mundo pondo o ponteiro num lugar (mouse_api, centralizar): a RIT segue
 * dali. Os eventos da propria RIT entram por sys_mouse_set. */
static void sys_mouse_place(int32_t x, int32_t y) {
  sys_mouse_set(x, y);
  if (rit_run) {
    rit_x = sys_mx;
    rit_y = sys_my;
  }
}

static void sys_mouse_init(void) {
  if (sys_mx >= 0) {
    sys_mouse_place(sys_mx, sys_my);
    return;
  }
  sys_mouse_place((int32_t)(gfx_w / 2u), (int32_t)(gfx_h / 2u));
}

/* Mouse pela API e pelo comando MOUSE: uma fila de pacotes (posicao e
 * estado dos botoes: bit 0 esquerdo, 1 direito, 2 meio), um por volta do
 * laco do WIN, para cada aperto e cada soltar virarem evento no lugar certo
 * mesmo com varios pedidos seguidos (um BAT). O ultimo estado dos botoes
 * vale para o proximo: MOUSE DESCE, MOUSE x y, MOUSE SOBE arrasta. */
#define API_BQ 32
static uint8_t api_bq[API_BQ];
static int32_t api_qx[API_BQ], api_qy[API_BQ];
static volatile uint32_t api_bh, api_bt;
static uint8_t api_last;        /* botoes do ultimo pacote posto na fila */
static int32_t api_lx, api_ly;  /* posicao do ultimo pacote posto na fila */

int mouse_api_seq(int x, int y, int move, const uint8_t* btn, int n) {
  int i, k = n > 0 ? n : 1;
  uint32_t h = api_bh;
  if ((uint32_t)k > API_BQ - (h - api_bt)) return -1;
  if (h == api_bt) {            /* fila vazia: parte de onde o cursor esta */
    api_lx = sys_mx;
    api_ly = sys_my;
  }
  if (move) {
    if (h == api_bt) sys_mouse_place(x, y); /* MOUSE POS ja mostra o lugar novo */
    api_lx = x;
    api_ly = y;
  }
  for (i = 0; i < k; i++) {
    if (n > 0) api_last = btn[i];
    api_bq[(h + (uint32_t)i) % API_BQ] = api_last;
    api_qx[(h + (uint32_t)i) % API_BQ] = api_lx;
    api_qy[(h + (uint32_t)i) % API_BQ] = api_ly;
  }
  __atomic_store_n(&api_bh, h + (uint32_t)k, __ATOMIC_RELEASE);
  win_api_dirty = 1;
  return 0;
}

void mouse_api(int x, int y, int click) {
  static const uint8_t c[2] = {1, 0};
  mouse_api_seq(x, y, 1, c, click ? 2 : 0);
}

int mouse_api_busy(void) {
  return (int)(api_bh - api_bt);
}

void mouse_api_pos(int* x, int* y) {
  if (x) *x = sys_mx < 0 ? 0 : (int)sys_mx;
  if (y) *y = sys_my < 0 ? 0 : (int)sys_my;
}

/* A seta agora, para quem grava a tela (RECVID, k_win_seta): o k_win_shot
 * le o back buffer, que nunca tem a seta. v[0..6] = x, y (o ponto do mouse
 * na tela estendida), hx, hy (o ponto dentro da forma), largura e altura da
 * forma, escala (cada pixel da forma vira escala x escala na tela). forma:
 * largura * altura caracteres, linha a linha: 'B' preto, 'W' branco, ' '
 * transparente (max menor que isso: so v). -1 = o WIN nao esta na tela. */
int win_seta_api(int* v, char* forma, int max) {
  const char (*rows)[CUR_W + 1] = cur_row;
  int ry, rx;
  if (!v || !gfx_live || sys_mx < 0) return -1;
  v[0] = (int)sys_mx;
  v[1] = (int)sys_my;
  v[2] = cur_hx;
  v[3] = cur_hy;
  v[4] = CUR_W;
  v[5] = CUR_H;
  v[6] = cur_scale();
  if (forma && max >= CUR_W * CUR_H)
    for (ry = 0; ry < CUR_H; ry++)
      for (rx = 0; rx < CUR_W; rx++) forma[ry * CUR_W + rx] = rows[ry][rx];
  return 0;
}

int win_screen_size(int* w, int* h) {
  /* Uma tela do DOS rodando ao fundo do WIN nao esta no WIN. */
  if (!gfx_live || !gfx_w || !gfx_h || vt_bg()) return 0;
  if (w) *w = (int)gfx_w;
  if (h) *h = (int)gfx_h;
  return 1;
}

/* PRTSC: o WIN e a tela que se ve agora, mesmo pedido de outra tela (PONTE,
 * HTTP numa tela do DOS ao fundo). O win_screen_size responde pela tela de
 * quem chama: de uma tela do DOS ao fundo dizia "sem WIN" e o print falhava. */
int win_shown_size(int* w, int* h) {
  if (!gfx_live || !gfx_w || !gfx_h || !vt_win_fg()) return 0;
  if (w) *w = (int)gfx_w;
  if (h) *h = (int)gfx_h;
  return 1;
}

/* Tela principal (a primeira, com a tela estendida): o que o Windows chama de
 * SM_CXSCREEN. Programas do Windows dimensionam e centralizam a janela por ela;
 * com 3840 o Claude (Electron) nao abria janela no PC de duas telas. */
int win_primary_size(int* w, int* h) {
  if (!win_screen_size(w, h)) return 0;
  if (gfx_wide && gfx_wide_x2 && w) *w = (int)gfx_wide_x2;
  return 1;
}

/* vga_bios_font e a fonte em uso: a saida do modo grafico e o fbcon leem dela. */
const uint8_t* vga_font_glyph(int ch) {
  return vga_bios_font_ok ? &vga_bios_font[ch * 32] : font8x16_cp850[ch];
}

/* A saida da plane 2 sublinha o cursor: k_cursor pode te-lo escondido. */
static void vga_font_load(int ch) {
  volatile uint8_t* vga = (volatile uint8_t*)0xA0000;
  uint8_t start;
  int i;
  if (!vga_legacy() || gfx_live) return;
  outb(0x3D4, 0x0A);
  start = inb(0x3D5);
  if (ch < 0) {
    vga_restore_bios_font();
  } else {
    vga_font_plane_enter();
    for (i = 0; i < 16; i++) vga[ch * 32 + i] = vga_bios_font[ch * 32 + i];
    vga_font_plane_leave();
  }
  outb(0x3D4, 0x0A);
  outb(0x3D5, start);
}

/* Modo do controlador de atributos, como em vga_mode_text. O fbcon sempre usa
 * o fundo claro: nada a fazer no UEFI. */
static int text_blink = 1;

int vga_text_blink_get(void) { return text_blink; }

void vga_text_blink(int on) {
  if (!vga_legacy() || gfx_live) return;
  text_blink = on ? 1 : 0;
  (void)inb(0x3DA);
  outb(0x3C0, 0x30);
  outb(0x3C0, on ? 0x0C : 0x04);
}

int vga_font_get(int ch, uint8_t* glyph) {
  const uint8_t* g;
  int i;
  if (ch < 0 || ch > 255 || !glyph) return -1;
  g = vga_font_glyph(ch);
  for (i = 0; i < 16; i++) glyph[i] = g[i];
  return 0;
}

int vga_font_set(int ch, const uint8_t* glyph) {
  int i;
  if (ch < 0 || ch > 255 || !glyph || gfx_live || !vga_bios_font_ok) return -1;
  for (i = 0; i < 16; i++) vga_bios_font[ch * 32 + i] = glyph[i];
  vga_font_load(ch);
  fbcon_font_changed(ch);
  return 0;
}

void vga_font_reset(void) {
  font_load_builtin();
  vga_font_load(-1);
  fbcon_font_changed(-1);
}

/* Uma linha BGR (BMP), y a partir do topo. max e em pixels. */
static void sup_shot_linha(int y, uint8_t* dst, int n);   /* J2: VRAM no print, abaixo */

int win_screen_bgr(int y, uint8_t* dst, int max) {
  int x, n;
  uint8_t* dst0 = dst;
  if (!gfx_live || !dst || y < 0 || (uint32_t)y >= gfx_h) return -1;
  n = (int)gfx_w;
  if (n > max) n = max;
  for (x = 0; x < n; x++) {
    const uint8_t* p;
    if (gfx_bochs) {
      if (gfx_dbuf && gfx_lfb)
        p = (const uint8_t*)(gfx_lfb + ((uint32_t)y + gfx_front_y) * gfx_pitch_bytes + (uint32_t)x * 4u);
      else if (gfx_back)
        p = gfx_back + ((uint32_t)y * gfx_w + (uint32_t)x) * 4u;
      else if (gfx_lfb)
        p = (const uint8_t*)(gfx_lfb + (uint32_t)y * gfx_pitch_bytes + (uint32_t)x * 4u);
      else
        return -1;
      dst[0] = p[0];
      dst[1] = p[1];
      dst[2] = p[2];
    } else {
      uint8_t ix = fb13[(uint32_t)y * gfx_w + (uint32_t)x];
      uint8_t r, g, b;
      outb(0x3C7, ix);
      r = (uint8_t)(inb(0x3C9) << 2);
      g = (uint8_t)(inb(0x3C9) << 2);
      b = (uint8_t)(inb(0x3C9) << 2);
      dst[0] = b;
      dst[1] = g;
      dst[2] = r;
    }
    dst += 3;
  }
  if (gfx_bochs) sup_shot_linha(y, dst0, n);
  return n;
}

/* amarelo, igual a bolinha do desktop */
static uint32_t sys_cursor_col(void) {
  return gfx_bochs ? PIXA(255, 255, 0) : 14u;
}

/* Rato absoluto do QEMU (-usb -device usb-tablet). O relatorio HID traz X e Y
 * em 0..32767, cobrindo a janela inteira: a seta fica no mesmo pixel do mouse
 * do emulador. Sem o tablet, continua o PS/2 relativo. */
#define TD_RUN (3u << 27 | 1u << 23)

struct uhci_td {
  volatile uint32_t link;
  volatile uint32_t sts;
  volatile uint32_t token;
  volatile uint32_t buf;
};

struct uhci_qh {
  volatile uint32_t head;
  volatile uint32_t elem;
  uint32_t pad0, pad1;
};

static volatile uint32_t* uhci_frame;
static struct uhci_qh* uhci_q;
static struct uhci_td* uhci_tds;
static volatile uint8_t* usb_setup;
static volatile uint8_t* usb_data;
static volatile uint8_t* usb_report;
static struct uhci_td* tablet_td;
static int usb_low;
static int mouse_abs_mode;
static int tablet_got;
static uint8_t tablet_btn;
static int tablet_dz;

static void* usb_mem(uint32_t n, uint32_t align) {
  uint8_t* raw;
  uint32_t a;
  if (!mm_ready()) return 0;
  raw = (uint8_t*)kmalloc(n + align);
  if (!raw) return 0;
  a = ((uint32_t)raw + align - 1u) & ~(align - 1u);
  return (void*)a;
}

static void usb_sleep(uint32_t ms) {
  uint32_t t0 = net_ms();
  uint32_t spins = 0;
  if (!net_has_clock()) {
    while (spins++ < ms * 200000u) __asm__ volatile ("pause");
    return;
  }
  while ((net_ms() - t0) < ms) __asm__ volatile ("pause");
}

static uint32_t uhci_tok(uint8_t pid, int addr, int ep, int toggle, int len) {
  uint32_t maxlen = (len == 0) ? 0x7FFu : (uint32_t)(len - 1);
  return (uint32_t)pid | ((uint32_t)addr << 8) | ((uint32_t)ep << 15) |
         ((uint32_t)toggle << 19) | (maxlen << 21);
}

static int uhci_wait(struct uhci_td* td, int n) {
  uint32_t t0 = net_ms();
  uint32_t spins = 0;
  for (;;) {
    int i, busy = 0;
    for (i = 0; i < n; i++) {
      uint32_t s = td[i].sts;
      if (s & ((1u << 22) | (1u << 21) | (1u << 20) | (1u << 18) | (1u << 17)))
        return -1;
      if (s & (1u << 23)) busy = 1;
    }
    if (!busy) return 0;
    if (net_has_clock()) {
      if ((net_ms() - t0) > 300u) return -1;
    } else if (++spins > 5000000u) {
      return -1;
    }
  }
}

/* 1 enquanto uma transferencia de controle usa a fila (tablet_take nao
 * religa o tablet por cima dela) */
static volatile int usb_ctrl_busy;
static int usb_ctrl_raw(uint8_t addr, uint8_t rtype, uint8_t req,
                        uint16_t val, uint16_t idx, int len, int din);
static int usb_ctrl(uint8_t addr, uint8_t rtype, uint8_t req,
                    uint16_t val, uint16_t idx, int len, int din) {
  int r;
  usb_ctrl_busy = 1;
  r = usb_ctrl_raw(addr, rtype, req, val, idx, len, din);
  usb_ctrl_busy = 0;
  return r;
}
static int usb_ctrl_raw(uint8_t addr, uint8_t rtype, uint8_t req,
                        uint16_t val, uint16_t idx, int len, int din) {
  struct uhci_td* td = uhci_tds;
  int n = 0;
  int toggle = 1;
  int off = 0;
  uint32_t ls = usb_low ? (1u << 26) : 0;
  if (!uhci_q || !td || len < 0 || len > 64) return -1;
  usb_setup[0] = rtype;
  usb_setup[1] = req;
  usb_setup[2] = (uint8_t)val;
  usb_setup[3] = (uint8_t)(val >> 8);
  usb_setup[4] = (uint8_t)idx;
  usb_setup[5] = (uint8_t)(idx >> 8);
  usb_setup[6] = (uint8_t)len;
  usb_setup[7] = (uint8_t)(len >> 8);
  td[0].link = 1;
  td[0].sts = TD_RUN | ls;
  td[0].token = uhci_tok(0x2D, addr, 0, 0, 8);
  td[0].buf = (uint32_t)usb_setup;
  n = 1;
  while (off < len) {
    int chunk = len - off;
    if (chunk > 8) chunk = 8;
    if (n >= 10) return -1;
    td[n].sts = TD_RUN | ls;
    td[n].token = uhci_tok(din ? 0x69 : 0xE1, addr, 0, toggle, chunk);
    td[n].buf = (uint32_t)usb_data + (uint32_t)off;
    td[n].link = 1;
    td[n - 1].link = (uint32_t)&td[n];
    toggle ^= 1;
    off += chunk;
    n++;
  }
  if (n >= 11) return -1;
  td[n].sts = TD_RUN | ls;
  td[n].token = uhci_tok((din && len) ? 0xE1 : 0x69, addr, 0, 1, 0);
  td[n].buf = 0;
  td[n].link = 1;
  td[n - 1].link = (uint32_t)&td[n];
  n++;
  uhci_q->elem = (uint32_t)&td[0];
  if (uhci_wait(td, n) != 0) return -1;
  return 0;
}

static int uhci_find(uint16_t* out_io) {
  uint8_t dev, fun;
  for (dev = 0; dev < 32; dev++) {
    for (fun = 0; fun < 8; fun++) {
      uint32_t id = pci_cfg_read32(0, dev, fun, 0);
      uint32_t cls, bar, cmd;
      if (id == 0xFFFFFFFFu || id == 0) continue;
      cls = pci_cfg_read32(0, dev, fun, 0x08);
      if (((cls >> 8) & 0xFFFFFFu) != 0x0C0300u) continue;
      bar = pci_cfg_read32(0, dev, fun, 0x20);
      if (!(bar & 1u)) continue;
      if ((bar & ~3u) == 0) {
        pci_cfg_write32(0, dev, fun, 0x20, 0xC001u);
        bar = pci_cfg_read32(0, dev, fun, 0x20);
      }
      cmd = pci_cfg_read32(0, dev, fun, 0x04);
      pci_cfg_write32(0, dev, fun, 0x04, (cmd & 0xFFFFu) | 0x5u);
      *out_io = (uint16_t)(bar & ~3u);
      return 0;
    }
  }
  return -1;
}

static void uhci_start(uint16_t io) {
  int i;
  uint32_t qh_p = (uint32_t)uhci_q;
  outw(io, 0x0002);
  for (i = 0; i < 100000; i++)
    if (!(inw(io) & 0x0002)) break;
  outw((uint16_t)(io + 4), 0);
  uhci_q->head = 1;
  uhci_q->elem = 1;
  for (i = 0; i < 1024; i++) uhci_frame[i] = qh_p | 2u;
  outl((uint16_t)(io + 8), (uint32_t)uhci_frame);
  outw((uint16_t)(io + 6), 0);
  outw(io, 0x00C1);
}

static int uhci_reset_port(uint16_t io, int port) {
  uint16_t reg = (uint16_t)(io + 0x10 + port * 2);
  uint16_t s = inw(reg);
  if (!(s & 1)) return 0;
  outw(reg, 0x0200);
  usb_sleep(50);
  outw(reg, 0);
  usb_sleep(10);
  outw(reg, 0x000E);
  usb_sleep(20);
  s = inw(reg);
  if (!(s & 0x0004)) return 0;
  usb_low = (s & 0x0100) ? 1 : 0;
  return 1;
}

static void tablet_arm(int addr, int ep) {
  struct uhci_td* td = &uhci_tds[11];
  uint32_t ls = usb_low ? (1u << 26) : 0;
  td->link = 1;
  td->sts = TD_RUN | ls;
  td->token = uhci_tok(0x69, addr, ep, 0, 8);
  td->buf = (uint32_t)usb_report;
  uhci_q->elem = (uint32_t)td;
  tablet_td = td;
}

static void tablet_rearm(void) {
  uint32_t ls = usb_low ? (1u << 26) : 0;
  if (!tablet_td || !uhci_q) return;
  tablet_td->link = 1;
  tablet_td->sts = TD_RUN | ls;
  uhci_q->elem = (uint32_t)tablet_td;
}

static void abs_from_report(const volatile uint8_t* r) {
  uint32_t x = (uint32_t)r[1] | ((uint32_t)r[2] << 8);
  uint32_t y = (uint32_t)r[3] | ((uint32_t)r[4] << 8);
  if (x > 32767u) x = 32767u;
  if (y > 32767u) y = 32767u;
  if (gfx_w < 2 || gfx_h < 2) return;
  tablet_btn = (uint8_t)(r[0] & 7u);
  sys_mouse_place((int32_t)((x * (gfx_w - 1u)) / 32767u),
                  (int32_t)((y * (gfx_h - 1u)) / 32767u));
  tablet_got = 1;
}

static int tablet_hw_init(void) {
  uint16_t io = 0;
  int port;
  int addr = 1;
  int ep = -1;
  int total, p;
  if (mouse_abs_mode) {
    int addr;
    if (!tablet_td || !uhci_q) return 0;
    addr = (int)((tablet_td->token >> 8) & 0x7Fu);
    uhci_q->elem = 1;
    usb_sleep(2);
    if (usb_ctrl((uint8_t)addr, 0xA1, 0x01, 0x0100, 0, 8, 1) == 0)
      abs_from_report(usb_data);
    tablet_rearm();
    return 0;
  }
  if (!uhci_frame) {
    uhci_frame = (volatile uint32_t*)usb_mem(4096u, 4096u);
    uhci_q = (struct uhci_qh*)usb_mem(sizeof(struct uhci_qh), 16u);
    uhci_tds = (struct uhci_td*)usb_mem(12u * sizeof(struct uhci_td), 16u);
    usb_setup = (volatile uint8_t*)usb_mem(8u, 16u);
    usb_data = (volatile uint8_t*)usb_mem(64u, 16u);
    usb_report = (volatile uint8_t*)usb_mem(8u, 16u);
  }
  if (!uhci_frame || !uhci_q || !uhci_tds || !usb_setup || !usb_data || !usb_report)
    return -1;
  if (uhci_find(&io) != 0) {
    serial_puts("[mouse] sem UHCI, ps/2\n");
    return -1;
  }
  uhci_start(io);
  for (port = 0; port < 2; port++) {
    ep = -1;
    usb_low = 0;
    if (!uhci_reset_port(io, port)) continue;
    if (usb_ctrl(0, 0x80, 6, 0x0100, 0, 8, 1) != 0) continue;
    if (usb_ctrl(0, 0x00, 5, (uint16_t)addr, 0, 0, 0) != 0) continue;
    usb_sleep(2);
    if (usb_ctrl((uint8_t)addr, 0x80, 6, 0x0200, 0, 9, 1) != 0) continue;
    total = (int)usb_data[2] | ((int)usb_data[3] << 8);
    if (total < 9) total = 9;
    if (total > 64) total = 64;
    if (usb_ctrl((uint8_t)addr, 0x80, 6, 0x0200, 0, total, 1) != 0) continue;
    if (usb_ctrl((uint8_t)addr, 0x00, 9, usb_data[5], 0, 0, 0) != 0) continue;
    p = 0;
    while (p + 1 < total) {
      int l = usb_data[p];
      int t = usb_data[p + 1];
      if (l < 2) break;
      if (t == 5 && l >= 7 && (usb_data[p + 2] & 0x80) && (usb_data[p + 3] & 3) == 3) {
        ep = usb_data[p + 2] & 0x0F;
        break;
      }
      p += l;
    }
    if (ep < 0) continue;
    (void)usb_ctrl((uint8_t)addr, 0x21, 0x0A, 0, 0, 0, 0);
    mouse_abs_mode = 1;
    if (usb_ctrl((uint8_t)addr, 0xA1, 0x01, 0x0100, 0, 8, 1) == 0)
      abs_from_report(usb_data);
    tablet_arm(addr, ep);
    serial_puts("[mouse] tablet absoluto\n");
    return 0;
  }
  outw(io, 0);
  serial_puts("[mouse] ps/2 relativo\n");
  return -1;
}

/* 1 se a posicao, os botoes ou a roda mudaram. sys_mx/sys_my e tablet_btn ja atualizados.
 * Byte 5 segue o HID: positivo = roda para cima. tablet_dz guarda o contrario
 * (positivo desce), que e o que as janelas usam para rolar. */
static void lat_note(uint32_t now);   /* medida da latencia, mais abaixo */
static void in_note(uint32_t t);      /* idem, com o tick de chegada da IRQ */

static int tablet_take(void) {
  struct uhci_td* td = tablet_td;
  uint32_t sts;
  int n, old_x, old_y, old_btn, was, z;
  if (!mouse_abs_mode || !td) return 0;
  sts = td->sts;
  __asm__ volatile ("" ::: "memory");
  if (sts & (1u << 23)) {
    /* TD do tablet ativo mas fora da fila: uma transferencia de controle
     * (usb_ctrl) usou a mesma QH e, no fim, a controladora deixou elem = T.
     * O mouse ficava parado para sempre (VM do Claude: captcha sem mouse). */
    if (uhci_q && !usb_ctrl_busy && (uhci_q->elem & ~0xFu) != ((uint32_t)(uintptr_t)td & ~0xFu))
      uhci_q->elem = (uint32_t)(uintptr_t)td;
    return 0;
  }
  lat_note((uint32_t)irq_ticks());
  if (sts & ((1u << 22) | (1u << 21) | (1u << 20) | (1u << 18))) {
    td->token &= ~(1u << 19);
    tablet_rearm();
    return 0;
  }
  n = (int)(sts & 0x7FFu) + 1;
  if (n < 5) {
    tablet_rearm();
    return 0;
  }
  old_x = (int)sys_mx;
  old_y = (int)sys_my;
  old_btn = (int)tablet_btn;
  was = tablet_got;
  abs_from_report(usb_report);
  z = 0;
  if (n >= 6) {
    z = -(int)(int8_t)usb_report[5];
    if (z >= 120) z = 1;
    else if (z <= -120) z = -1;
    else if (z > 3) z = 3;
    else if (z < -3) z = -3;
    tablet_dz += z;
  }
  tablet_rearm();
  if (!was) return 1;
  return z != 0 || old_x != (int)sys_mx || old_y != (int)sys_my || old_btn != (int)tablet_btn;
}

/* Um passo da roda por evento. Positivo desce, negativo sobe. */
static int mouse_wheel(void) {
  int z = tablet_dz;
  tablet_dz = 0;
  return z;
}

/* Devolve 1 com pacote de rato em packet[3] (*abs=1 se a posicao ja e absoluta).
 * Devolve 0 e o scancode em *sc. Devolve -1 se nao ha nada.
 * Byte de teclado tem prioridade para nao perder tecla enquanto o rato anda. */
/* ===========================================================================
 * RIT - Raw Input Thread (como a do Windows: win32k!RawInputThread).
 *
 * Uma thread do kernel de tempo real, presa a ultima CPU (reservada para ela
 * com 3+ CPUs; kt_thread_create_rt), que nunca pega o BKL. Ela:
 * - acorda na hora pela IRQ1/IRQ12 (ps2in_kick) e pelo MSI do xHCI (vetor
 *   0xF5); sem MSI olha o anel do xHCI e o tablet UHCI a cada 1 ms;
 * - le o mouse (PS/2, tablet UHCI do QEMU, mouse USB) e as teclas USB (que
 *   vao para a fila do PS/2, com a repeticao);
 * - move a seta na tela ela mesma (rc_*, acima), sem esperar o mundo;
 * - poe cada evento do mouse na rq (posicao absoluta, botoes, roda, tick de
 *   chegada) e acorda o mundo (kt_world_kick; o laco do WIN preempta o
 *   programa da vez quando ha entrada, gui_preempt_tick);
 * - o mundo, ao tirar o evento (input_poll), da boost de primeiro plano as
 *   threads do programa em foco (kt_boost_pid).
 * SET RIT=0 desliga (volta o caminho antigo, o mundo le tudo); RIT mostra a
 * latencia (chegada -> o WIN recebe) e os contadores.
 * ------------------------------------------------------------------------- */
static volatile uint32_t in_pend_t;   /* definida mais abaixo (gui_preempt_tick) */
#define RQ_N 256
struct rin {
  int32_t x, y;
  uint8_t btn;
  int8_t dz;
  uint16_t pad;
  uint32_t t;       /* tick de chegada (IRQ ou leitura do relatorio) */
};
static struct rin rq[RQ_N];
static volatile uint32_t rq_head, rq_tail;    /* produtor: RIT; consumidor: mundo */
static volatile int rit_word, rit_busy;
static int rit_tid, rit_cpu = -1, rit_msi, rit_tried;
static int rit_btn;
static uint8_t rit_pkt[3];
static int rit_pkt_i;
static uint32_t rit_wakes, rit_ev, rit_drop, rit_kicks, rit_irqs, rit_usb_t;
/* latencia: chegada -> o mundo recebe (mouse e teclado), em ms */
static uint32_t rl_n[2], rl_sum[2], rl_max[2], rl_hist[2][7];
static uint32_t rit_focus_pid(void);   /* abaixo (gwins) */

static void rl_note(int k, uint32_t t) {
  static const uint32_t lim[6] = {1, 2, 5, 10, 20, 50};
  uint32_t d;
  int b = 0;
  if (!t) return;
  d = (uint32_t)irq_ticks() - t;
  if (d > 100000u) return;
  while (b < 6 && d >= lim[b]) b++;
  rl_hist[k][b]++;
  rl_n[k]++;
  rl_sum[k] += d;
  if (d > rl_max[k]) rl_max[k] = d;
}

static int rq_has(void) {
  return __atomic_load_n(&rq_head, __ATOMIC_ACQUIRE) != rq_tail;
}

/* Novo estado do mouse: posicao (ja na tela), botoes, roda. */
static void rit_emit(int32_t x, int32_t y, int btn, int dz, uint32_t t) {
  uint32_t h = rq_head;
  struct rin* e;
  if (gfx_w && x >= (int32_t)gfx_w) x = (int32_t)gfx_w - 1;
  if (gfx_h && y >= (int32_t)gfx_h) y = (int32_t)gfx_h - 1;
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  rit_x = x;
  rit_y = y;
  rit_btn = btn;
  if (h - __atomic_load_n(&rq_tail, __ATOMIC_ACQUIRE) >= RQ_N) {
    rit_drop++;            /* o mundo parado ha muito: a posicao segue no rit_x */
    return;
  }
  e = &rq[h % RQ_N];
  e->x = x;
  e->y = y;
  e->btn = (uint8_t)btn;
  e->dz = (int8_t)(dz > 3 ? 3 : dz < -3 ? -3 : dz);
  e->t = t ? t : 1u;
  __atomic_store_n(&rq_head, h + 1, __ATOMIC_RELEASE);
  rit_ev++;
}

/* A seta para rit_x,rit_y, se a RIT cuida dela e o mundo nao esta
 * desenhando na tela. Ocupado (copia do quadro): o quadro a desenha. */
static void rit_cursor(void) {
  uint64_t f;
  if (!rit_cur_on) return;
  if (!rc_try(&f)) {
    rc_busy++;
    return;
  }
  if (rc_active() && !rc_hidden && (!cursor_saved || old_mx != rit_x || old_my != rit_y)) {
    rc_restore();
    rc_draw((int)rit_x, (int)rit_y);
  }
  rc_drop(f);
}

/* Tablet UHCI (QEMU -device usb-tablet): o relatorio do TD, se chegou. */
static int rit_tablet(uint32_t now) {
  struct uhci_td* td = tablet_td;
  uint32_t sts;
  int n, z = 0;
  uint32_t x, y;
  if (!mouse_abs_mode || !td) return 0;
  sts = td->sts;
  __asm__ volatile ("" ::: "memory");
  if (sts & (1u << 23)) {
    if (uhci_q && !usb_ctrl_busy && (uhci_q->elem & ~0xFu) != ((uint32_t)(uintptr_t)td & ~0xFu))
      uhci_q->elem = (uint32_t)(uintptr_t)td;
    return 0;
  }
  if (sts & ((1u << 22) | (1u << 21) | (1u << 20) | (1u << 18))) {
    td->token &= ~(1u << 19);
    tablet_rearm();
    return 0;
  }
  n = (int)(sts & 0x7FFu) + 1;
  if (n < 5 || gfx_w < 2 || gfx_h < 2) {
    tablet_rearm();
    return 0;
  }
  x = (uint32_t)usb_report[1] | ((uint32_t)usb_report[2] << 8);
  y = (uint32_t)usb_report[3] | ((uint32_t)usb_report[4] << 8);
  if (x > 32767u) x = 32767u;
  if (y > 32767u) y = 32767u;
  if (n >= 6) {
    z = -(int)(int8_t)usb_report[5];
    if (z >= 120) z = 1;
    else if (z <= -120) z = -1;
  }
  rit_emit((int32_t)((x * (gfx_w - 1u)) / 32767u), (int32_t)((y * (gfx_h - 1u)) / 32767u),
           usb_report[0] & 7, z, now);
  tablet_rearm();
  return 1;
}

/* Uma volta: tudo o que chegou vira evento; a seta anda; o mundo acorda. */
static void rit_pump(void) {
  uint32_t now = (uint32_t)irq_ticks();
  uint32_t ev0 = rit_ev, t;
  uint8_t b;
  int dx, dy, dz, bt, key = ps2in_kbd_has();
  /* mouse PS/2: pacotes de 3 bytes (9 bits de deslocamento) */
  while (ps2in_aux_pop(&b, &t)) {
    if (mouse_abs_mode) continue;          /* tablet USB manda; PS/2 e eco */
    if (rit_pkt_i > 0) {
      rit_pkt[rit_pkt_i++] = b;
      if (rit_pkt_i < 3) continue;
      rit_pkt_i = 0;
      dx = (int)rit_pkt[1] - ((rit_pkt[0] & 0x10) ? 256 : 0);
      dy = (int)rit_pkt[2] - ((rit_pkt[0] & 0x20) ? 256 : 0);
      if (rit_pkt[0] & 0xC0) dx = dy = 0;  /* estouro: descarta o movimento */
      rit_emit(rit_x + dx, rit_y - dy, rit_pkt[0] & 7, 0, t);
      continue;
    }
    if (b & 0x08) {                        /* bit 3: primeiro byte */
      rit_pkt[0] = b;
      rit_pkt_i = 1;
    }
  }
  (void)rit_tablet(now);
  /* USB: relatorios do mouse; as teclas vao para a fila do PS/2 */
  while (xhci_rit_poll(&dx, &dy, &dz, &bt)) {
    rit_usb_t = now;
    rit_emit(rit_x + dx, rit_y + dy, bt, -dz, now);
  }
  /* Touchpad I2C (notebooks sem mouse PS/2): o pino do GPIO diz se ha relatorio */
  while (i2chid_poll(&dx, &dy, &dz, &bt)) {
    rit_usb_t = now;
    rit_emit(rit_x + dx, rit_y + dy, bt, -dz, now);
  }
  if (!key && ps2in_kbd_has()) key = 1;    /* tecla USB recem-chegada */
  if (rit_ev != ev0) rit_cursor();
  if (rit_ev != ev0 || key) {
    if (!in_pend_t) in_pend_t = now ? now : 1;
    rit_kicks++;
    kt_world_kick();
  }
}

/* IRQ1/IRQ12 (CPU0) e MSI do xHCI: acorda a RIT. */
static void rit_kick(void) {
  if (!rit_tid) return;
  rit_word = 1;
  kt_futex_wake(&rit_word, 1);
}
void rit_irq(void) {
  rit_irqs++;
  xhci_rit_ack();
  rit_kick();
}

static int rit_main(void* arg) {
  (void)arg;
  for (;;) {
    int ms;
    if (!rit_run) {
      kt_futex_wait(&rit_word, 0, 100);
      rit_word = 0;
      continue;
    }
    /* Sem MSI o anel do xHCI e o tablet so se veem olhando: 1 ms. Com MSI
     * (ou so PS/2) a interrupcao acorda; 50 ms e so rede de seguranca. */
    ms = ((!rit_msi && xhci_rit_wanted()) || mouse_abs_mode || i2chid_wanted()) ? 1 : 50;
    if (!rit_word) kt_futex_wait(&rit_word, 0, ms);
    rit_word = 0;
    __atomic_store_n(&rit_busy, 1, __ATOMIC_SEQ_CST);
    if (rit_run) {
      rit_wakes++;
      rit_pump();
    }
    __atomic_store_n(&rit_busy, 0, __ATOMIC_SEQ_CST);
  }
  return 0;
}

/* Entrada no WIN: liga (e cria, na primeira vez) a RIT. */
static void rit_start(void) {
  const char* e = env_get("RIT");
  const char* ec = env_get("RITCUR");
  int n = kt_online_count();
  if (e && e[0] == '0') return;
  if (!rit_tid && !rit_tried) {
    rit_tried = 1;
    if (n < 2) {
      serial_puts("[rit] uma CPU so: o mundo le a entrada como antes\n");
      return;
    }
    rit_cpu = n - 1;
    {
      const char* er = env_get("RITRES");   /* SET RITRES=0: CPU dividida */
      rit_tid = kt_thread_create_rt(rit_main, 0, 16384, rit_cpu, !(er && er[0] == '0'));
    }
    if (rit_tid <= 0) {
      rit_tid = 0;
      serial_puts("[rit] thread nao criada: o mundo le a entrada como antes\n");
      return;
    }
    ps2in_kick = rit_kick;
    {
      uint32_t apic = smp_apic_id(rit_cpu);
      if (apic != 0xFFFFFFFFu) rit_msi = xhci_rit_irq(apic, 0xF5);
    }
    serial_puts("[rit] RIT na CPU ");
    serial_hex32((uint32_t)rit_cpu);
    serial_puts((kt_rt_mask() >> rit_cpu) & 1u ? " (reservada)" : " (dividida)");
    serial_puts(rit_msi ? ", xHCI por MSI\n" : ", sem MSI (USB/tablet por polling de 1 ms, PS/2 pela IRQ)\n");
  }
  if (!rit_tid) return;
  rq_tail = rq_head;
  rit_pkt_i = 0;
  rit_x = sys_mx < 0 ? 0 : sys_mx;
  rit_y = sys_my < 0 ? 0 : sys_my;
  rit_cur_on = !(ec && ec[0] == '0');
  {
    uint64_t f = rc_take();
    cursor_saved = 0;          /* o que estava salvo era do mundo */
    rc_hidden = 1;             /* ate o primeiro quadro */
    rit_run = 1;
    rc_drop(f);
  }
  rit_kick();
}

/* Saida do WIN (troca de modo, volta ao DOS): a seta e do mundo de novo. */
static void rit_stop(void) {
  uint64_t f;
  uint32_t spins = 0;
  if (!rit_run) return;
  f = rc_take();
  if (rc_active() && cursor_saved) rc_restore();
  cursor_saved = 0;
  rit_run = 0;
  rc_drop(f);
  while (__atomic_load_n(&rit_busy, __ATOMIC_SEQ_CST) && spins++ < 50000000u) __builtin_ia32_pause();
}

/* Ctrl+Fn saindo do WIN (kernel/vt.c): a seta sai antes da tela de texto. */
void rit_vt_leave(void) {
  if (rit_run) rc_hide(0);
}

int cmd_rit(int argc, char** argv) {
  static const char* nm[2] = {"mouse  ", "teclado"};
  static const char* bk[7] = {"<1", "<2", "<5", "<10", "<20", "<50", ">=50"};
  char num[16];
  int k, b;
  (void)argc;
  (void)argv;
  if (!rit_tid) {
    puts_k("RIT desligada (SET RIT=0, uma CPU so, ou o WIN ainda nao abriu)\n");
    return 0;
  }
  puts_k("RIT: CPU ");
  int32_to_string(rit_cpu, num, (int)sizeof num);
  puts_k(num);
  puts_k((kt_rt_mask() >> rit_cpu) & 1u ? " reservada" : " dividida");
  puts_k(rit_msi ? ", xHCI por MSI"
                 : ((xhci_rit_wanted() || mouse_abs_mode) ? ", USB/tablet por polling 1 ms"
                                                           : ", PS/2 pela IRQ"));
  puts_k(rit_run ? ", ligada" : ", parada (fora do WIN)");
  puts_k(rit_cur_on ? ", seta da RIT\n" : ", seta do mundo\n");
  {
    /* por que a seta e (ou nao e) da RIT neste modo de video */
    char m[96];
    int i = 0;
    const char* parts[9] = {gfx_live ? "" : " sem-gfx_live", gfx_bochs ? "" : " 8bits",
                            gpu_drv ? " driver-placa" : "", gpu_hwcur ? " cursor-placa" : "",
                            gfx_wide ? " tela-larga" : "", (gfx_back || gfx_dbuf) ? "" : " sem-back",
                            vt_win_fg() ? "" : " WIN-ao-fundo", rc_hidden ? " escondida" : "",
                            gfx_dbuf ? " pagina-dupla" : (gfx_back ? " back-buffer" : "")};
    int k2, j;
    m[0] = 0;
    for (k2 = 0; k2 < 9; k2++)
      for (j = 0; parts[k2][j] && i < (int)sizeof m - 1; j++) m[i++] = parts[k2][j];
    m[i] = 0;
    puts_k("  modo:");
    puts_k(m[0] ? m : " ok");
    puts_k("\n");
  }
  puts_k("  voltas=");
  int32_to_string((int32_t)rit_wakes, num, (int)sizeof num);
  puts_k(num);
  puts_k(" eventos=");
  int32_to_string((int32_t)rit_ev, num, (int)sizeof num);
  puts_k(num);
  puts_k(" perdidos=");
  int32_to_string((int32_t)rit_drop, num, (int)sizeof num);
  puts_k(num);
  puts_k(" msi=");
  int32_to_string((int32_t)rit_irqs, num, (int)sizeof num);
  puts_k(num);
  puts_k(" seta=");
  int32_to_string((int32_t)rc_draws, num, (int)sizeof num);
  puts_k(num);
  puts_k(" seta-ocupada=");
  int32_to_string((int32_t)rc_busy, num, (int)sizeof num);
  puts_k(num);
  puts_k("\n  latencia chegada -> WIN (ms):\n");
  for (k = 0; k < 2; k++) {
    puts_k("  ");
    puts_k(nm[k]);
    puts_k(" n=");
    int32_to_string((int32_t)rl_n[k], num, (int)sizeof num);
    puts_k(num);
    puts_k(" media=");
    int32_to_string(rl_n[k] ? (int32_t)(rl_sum[k] / rl_n[k]) : 0, num, (int)sizeof num);
    puts_k(num);
    puts_k(" max=");
    int32_to_string((int32_t)rl_max[k], num, (int)sizeof num);
    puts_k(num);
    puts_k(" |");
    for (b = 0; b < 7; b++) {
      puts_k(" ");
      puts_k(bk[b]);
      puts_k(":");
      int32_to_string((int32_t)rl_hist[k][b], num, (int)sizeof num);
      puts_k(num);
    }
    puts_k("\n");
  }
  if (argc > 1 && (argv[1][0] == 'z' || argv[1][0] == 'Z')) {
    for (k = 0; k < 2; k++) {
      rl_n[k] = rl_sum[k] = rl_max[k] = 0;
      for (b = 0; b < 7; b++) rl_hist[k][b] = 0;
    }
    puts_k("  (latencias zeradas)\n");
  }
  return 0;
}

/* O mundo tira um evento do mouse da RIT. Movimentos seguidos sem mudar
 * botao nem roda viram um so (a posicao mais nova). */
static int rit_take(uint8_t packet[3], int* abs_pos) {
  uint32_t tl = rq_tail, hd = __atomic_load_n(&rq_head, __ATOMIC_ACQUIRE);
  struct rin e;
  if (tl == hd) return 0;
  e = rq[tl % RQ_N];
  tl++;
  while (tl != hd && !e.dz) {
    const struct rin* n = &rq[tl % RQ_N];
    if (n->btn != e.btn || n->dz) break;
    e.x = n->x;
    e.y = n->y;
    tl++;
  }
  __atomic_store_n(&rq_tail, tl, __ATOMIC_RELEASE);
  rl_note(0, e.t);
  sys_mouse_set(e.x, e.y);
  tablet_btn = e.btn;
  tablet_got = 1;
  tablet_dz += e.dz;
  packet[0] = e.btn;
  packet[1] = 0;
  packet[2] = 0;
  *abs_pos = 1;
  kt_boost_pid(rit_focus_pid(), 100);
  return 1;
}

/* Gravacao de tela (kernel/rec.h): 0 = sem gravacao, 1 = ponto REC aceso,
 * 2 = apagado (pisca). Desligada, rec_win_fn e 0 e so o teste roda. Fica
 * aqui, no input_poll (chamado a cada volta do laco do WIN), e nao no laco:
 * o laco nunca volta, e um TROCA KERNEL so troca as funcoes que ele chama. */
static int rec_ponto;

static void rec_vigia(void) {
  int rf;
  if (!rec_win_fn && !rec_ponto) return;
  rf = rec_win_fn ? rec_win_fn() : 0;
  if (rf != rec_ponto) {
    rec_ponto = rf;
    win_api_dirty = 1;   /* o laco redesenha a barra */
  }
}

static int input_poll(uint8_t packet[3], int* pkt_idx, uint8_t* sc, int* abs_pos) {
  uint8_t data;
  rec_vigia();
  *abs_pos = 0;
  {
    /* A placa de rede no maximo uma vez por tick (1 ms): cada volta do laco
     * passa por aqui, e no QEMU (NE2000 por portas de I/O) o nic_poll era
     * mais da metade do tempo do WIN. Cada chamada esvazia ate 64 quadros. */
    static uint32_t net_t;
    uint32_t now = (uint32_t)irq_ticks();
    if (now != net_t) {
      net_t = now;
      net_poll();
    }
  }
  if (api_bt != __atomic_load_n(&api_bh, __ATOMIC_ACQUIRE)) {
    uint32_t t = api_bt % API_BQ;
    sys_mouse_place(api_qx[t], api_qy[t]);
    packet[0] = api_bq[t];
    packet[1] = 0;
    packet[2] = 0;
    *abs_pos = 1;
    __atomic_store_n(&api_bt, api_bt + 1, __ATOMIC_RELEASE);
    return 1;
  }
  {
    /* Bytes ja tirados do 8042 pela IRQ1/IRQ12 (kernel/ps2in.c), com o tick
     * de chegada. Teclado primeiro: uma tecla nunca espera o mouse, e um
     * byte de teclado nao entra mais no meio de um pacote do mouse. */
    uint32_t t;
    if (ps2in_kbd(&data, &t)) {
      if (rit_run) {
        rl_note(1, t);
        kt_boost_pid(rit_focus_pid(), 100);
      }
      in_note(t);
      *sc = data;
      return 0;
    }
    if (rit_run) {
      /* RIT: o mouse ja foi lido, posto na tela e enfileirado por ela. O que
       * pode esperar comando do xHCI (endpoint parado, portas) fica aqui. */
      static uint32_t maint_t;
      uint32_t now = (uint32_t)irq_ticks();
      if (now - maint_t >= 100u) {
        maint_t = now;
        xhci_mouse_maint();
      }
      if (rit_take(packet, abs_pos)) {
        in_note(0);
        return 1;
      }
      return -1;
    }
    /* Pacote inteiro de uma vez se os 3 bytes ja chegaram. */
    while (ps2in_aux(&data, &t)) {
      in_note(t);
      if (mouse_abs_mode) continue;          /* tablet USB manda; PS/2 e eco */
      if (*pkt_idx > 0) {
        packet[(*pkt_idx)++] = data;
        if (*pkt_idx < 3) continue;
        *pkt_idx = 0;
        return 1;
      }
      if (data & 0x08) {                     /* bit 3: primeiro byte */
        packet[0] = data;
        *pkt_idx = 1;
      }
      /* sem o bit 3: fora de sincronia, descarta ate achar o inicio */
    }
    if (*pkt_idx > 0) return -1;             /* resto do pacote ainda vem */
  }
  if (mouse_abs_mode && tablet_take()) {
    packet[0] = tablet_btn;
    packet[1] = 0;
    packet[2] = 0;
    *abs_pos = 1;
    return 1;
  }
  {
    /* Mouse USB no xHCI (PC de verdade): relativo, ja aplicado aqui como o tablet. */
    int dx, dy, dz, b;
    if (xhci_mouse_poll(&dx, &dy, &dz, &b) || i2chid_poll(&dx, &dy, &dz, &b)) {
      sys_mouse_place(sys_mx + dx, sys_my + dy);
      dz = -dz;
      if (dz > 3) dz = 3;
      if (dz < -3) dz = -3;
      tablet_dz += dz;
      packet[0] = (uint8_t)b;
      packet[1] = 0;
      packet[2] = 0;
      *abs_pos = 1;
      return 1;
    }
  }
  return -1;
}

#define GFX_SESSION_VISUAL 0
#define GFX_SESSION_WIN    1

/* Desktop tipo Windows 3.1/95 (escala para 320x200 ou 1024x768). */
static void draw_win_desktop(uint32_t col_desk, uint32_t col_win, uint32_t col_title,
                             uint32_t col_bar, uint32_t col_white, uint32_t col_black,
                             uint32_t col_btn, uint32_t *text_area_y0, uint32_t *text_x0,
                             uint32_t *text_y0, uint32_t *text_x1, uint32_t *text_y1) {
  int w = (int)gfx_w;
  int h = (int)gfx_h;
  int big = (h >= 400);
  int scale = big ? 2 : 1;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int bar_h = ch + (big ? 8 : 2);
  int icon = big ? 32 : 14;
  int win_x = big ? 80 : 36;
  int win_y = big ? 56 : 8;
  int win_w = big ? 640 : 232;
  int win_h = big ? 420 : 140;
  int title_h = ch + (big ? 4 : 2);
  int icon2_y = 12 + icon + (big ? 36 : 18);
  int title_ty = win_y + (title_h - ch) / 2;
  int bar_ty = h - bar_h + (bar_h - ch) / 2;

  if (win_x + win_w > w - 8) win_w = w - win_x - 8;
  if (win_y + win_h > h - bar_h - 4) win_h = h - bar_h - win_y - 4;

  gfx_desk_clear();

  fill_rect(12, 12, icon, icon, col_win);
  draw_string_scaled(12, 12 + icon + 2, "DOS", col_white, col_desk, scale);
  fill_rect(12, icon2_y, icon, icon, col_title);
  draw_string_scaled(12, icon2_y + icon + 2, "ARQ", col_white, col_desk, scale);

  fill_rect(win_x, win_y, win_w, win_h, col_win);
  fill_rect(win_x, win_y, win_w, title_h, col_title);
  draw_string_scaled(win_x + 4, title_ty, "Gerenciador", col_white, col_title, scale);
  fill_rect(win_x + win_w - (title_h - 2), win_y + 2, title_h - 4, title_h - 4, col_btn);
  draw_string_scaled(win_x + win_w - (title_h - 2) + 2, title_ty, "x", col_black, col_btn, scale);
  draw_string_scaled(win_x + 8, win_y + title_h + 6, sodos_version(), col_black, col_win, scale);

  fill_rect(0, h - bar_h, w, bar_h, col_bar);
  fill_rect(2, h - bar_h + 2, big ? 96 : 48, bar_h - 4, col_btn);
  draw_string_scaled(6, bar_ty, "Start", col_black, col_btn, scale);
  draw_string_scaled(big ? w - 8 * 8 * scale : w - 64, bar_ty, "ESC=DOS", col_white, col_bar, scale);

  *text_area_y0 = (uint32_t)(win_y + title_h + (big ? 8 : 4));
  *text_x0 = (uint32_t)(win_x + 8);
  *text_y0 = *text_area_y0;
  *text_x1 = (uint32_t)(win_x + win_w - 8);
  *text_y1 = (uint32_t)(win_y + win_h - 8);
}

/* Janelas do WIN (Command, Gerenciador, pastas, RUN). Eram 24: com programas
 * abertos pelo command (cada um ocupa um Command) acabavam (02/12/2026). */
#define WM_MAX 64
#define WM_MAX_TXT "64"
#define WM_KIND_MGR  0
#define WM_KIND_NOTE 1
#define WM_KIND_APP  2
#define WM_KIND_RUN  3
#define WM_KIND_DISP 4
#define WM_KIND_CMD  5
#define WM_KIND_FONT 6
#define SCANCODE_F2  0x3C

struct app_state;

struct wm_win {
  int used;
  int kind;
  int z;
  int x, y, w, h;
  char title[24];
  struct app_state* st;
  int auto_close;   /* RUN terminou com 0: o laco do WIN fecha a janela */
  int min;          /* minimizada: fora da tela e do clique, so o botao na barra
                       (1 = pelo botao "_", 2 = pelo "mostrar desktop") */
};

/* z maior fica na frente. gui_focus >= 0 quando a janela da frente e um .EXE. */
static int zseq;
static int gui_focus = -1;
static int gui_stole;
static int win_api_dirty;
static int run_close_pending;   /* alguma janela RUN marcada com auto_close */

static void wm_raise(struct wm_win* w) {
  w->z = ++zseq;
  w->min = 0;   /* trazer para a frente tambem restaura */
  gui_focus = -1;
  gui_stole = 0;
}

static char note_path[48];
static char note_buf[1024];
static int note_len;
static int note_scroll;
static int note_dirty;
static int note_missing;
static int note_caret;    /* cursor do texto: indice em note_buf */
static int note_anc = -1; /* inicio da marcacao; -1 = nada marcado */
static int note_file_menu;
static int note_dlg; /* 0=none 1=open 2=saveas */
static char note_dlg_name[40];
static int note_dlg_len;
static int note_dlg_caret;
static int note_dlg_sel;
static char note_dlg_drive;
static char note_list[12][48];
static int note_list_n;
static int note_list_off;
static int note_list_vis;

#define NOTE_DLG_OPEN   1
#define NOTE_DLG_SAVEAS 2

static int wm_pt(int px, int py, int x, int y, int w, int h) {
  return px >= x && py >= y && px < x + w && py < y + h;
}

static void wm_copy_str(char* dst, int max, const char* src) {
  int i = 0;
  while (src[i] && i < max - 1) {
    dst[i] = src[i];
    i++;
  }
  dst[i] = '\0';
}

static void note_load(const char* path) {
  int n;
  char L;
  wm_copy_str(note_path, (int)sizeof(note_path), path);
  L = path_letter(note_path);
  if (!drives_is_mounted(L) && (L == 'D' || L == 'd'))
    drives_mount_ram('D');
  n = file_load(note_path, note_buf, (int)sizeof(note_buf));
  if (n < 0) {
    const char* msg = "Arquivo nao encontrado";
    int i = 0;
    while (msg[i] && i < (int)sizeof(note_buf) - 1) {
      note_buf[i] = msg[i];
      i++;
    }
    note_buf[i] = '\0';
    note_len = i;
    note_missing = 1;
  } else {
    note_len = n;
    note_buf[note_len] = '\0';
    note_missing = 0;
  }
  note_dirty = 0;
  note_scroll = 0;
  note_caret = note_len;
  note_anc = -1;
}

static void note_save(void) {
  char L;
  if (note_missing && !note_dirty) return;
  note_missing = 0;
  note_buf[note_len] = '\0';
  L = path_letter(note_path);
  if (!drives_is_mounted(L) && (L == 'D' || L == 'd'))
    drives_mount_ram('D');
  if (file_save(note_path, note_buf, note_len) == 0)
    note_dirty = 0;
}

static void note_set_title(struct wm_win* w) {
  const char* s = note_path;
  const char* leaf = s;
  int i;
  if (!w) return;
  for (i = 0; s[i]; i++) {
    if (s[i] == '\\' || s[i] == '/' || s[i] == ':') leaf = s + i + 1;
  }
  if (leaf[0])
    wm_copy_str(w->title, (int)sizeof(w->title), leaf);
  else
    wm_copy_str(w->title, (int)sizeof(w->title), "Bloco de notas");
}

static void note_dlg_set_name(const char* s) {
  wm_copy_str(note_dlg_name, (int)sizeof(note_dlg_name), s ? s : "");
  note_dlg_len = 0;
  while (note_dlg_name[note_dlg_len]) note_dlg_len++;
  note_dlg_caret = note_dlg_len;
  note_dlg_sel = note_dlg_len > 0;
}

static void note_dlg_make_path(char* out, int max) {
  int i = 0;
  int j = 0;
  int has_colon = 0;
  int has_dot = 0;
  if (!out || max < 8) return;
  while (note_dlg_name[j]) {
    if (note_dlg_name[j] == ':') has_colon = 1;
    if (note_dlg_name[j] == '.') has_dot = 1;
    j++;
  }
  if (has_colon) {
    wm_copy_str(out, max, note_dlg_name);
    return;
  }
  out[i++] = note_dlg_drive ? note_dlg_drive : 'C';
  out[i++] = ':';
  out[i++] = '\\';
  j = 0;
  while (note_dlg_name[j] && i < max - 5) {
    char c = note_dlg_name[j++];
    if (c == '/') c = '\\';
    if (c == '\\' && i > 3 && out[i - 1] == '\\') continue;
    out[i++] = c;
  }
  if (!has_dot && i < max - 4) {
    out[i++] = '.';
    out[i++] = 't';
    out[i++] = 'x';
    out[i++] = 't';
  }
  out[i] = '\0';
}

static void note_dlg_insert(char c) {
  int i;
  if (note_dlg_sel) {
    note_dlg_name[0] = '\0';
    note_dlg_len = 0;
    note_dlg_caret = 0;
    note_dlg_sel = 0;
  }
  if (note_dlg_len >= (int)sizeof(note_dlg_name) - 1) return;
  for (i = note_dlg_len; i > note_dlg_caret; i--)
    note_dlg_name[i] = note_dlg_name[i - 1];
  note_dlg_name[note_dlg_caret++] = c;
  note_dlg_len++;
  note_dlg_name[note_dlg_len] = '\0';
}

static void note_dlg_backspace(void) {
  int i;
  if (note_dlg_sel) {
    note_dlg_name[0] = '\0';
    note_dlg_len = 0;
    note_dlg_caret = 0;
    note_dlg_sel = 0;
    return;
  }
  if (note_dlg_caret <= 0) return;
  for (i = note_dlg_caret - 1; i < note_dlg_len; i++)
    note_dlg_name[i] = note_dlg_name[i + 1];
  note_dlg_caret--;
  note_dlg_len--;
  note_dlg_name[note_dlg_len] = '\0';
}

static void note_open_dlg(int kind) {
  char L;
  note_dlg = kind;
  note_file_menu = 0;
  note_list_off = 0;
  L = path_letter(note_path);
  note_dlg_drive = L ? L : 'C';
  if (kind == NOTE_DLG_SAVEAS && note_path[0] == '\0')
    note_dlg_set_name("nota.txt");
  else if (note_path[0])
    note_dlg_set_name(note_path);
  else
    note_dlg_set_name("readme.txt");
  note_list_n = drives_enum_paths(note_list, 12);
}

/* Nome sem pasta: se nao esta na raiz, abre o mesmo nome na area de trabalho. */
static void note_try_desktop(char* path, int max) {
  char alt[48];
  const char* leaf;
  const char* pre = "D:\\user\\default\\desktop\\";
  int i;
  int j;
  int slashes;
  if (!path || max < 8 || file_size(path) >= 0) return;
  if (path[0] != 'D' && path[0] != 'd') return;
  slashes = 0;
  leaf = path;
  for (i = 0; path[i]; i++) {
    if (path[i] == '\\' || path[i] == '/') {
      slashes++;
      leaf = path + i + 1;
    }
  }
  if (slashes > 1 || !leaf[0]) return;
  i = 0;
  for (j = 0; pre[j] && i < 46; j++) alt[i++] = pre[j];
  for (j = 0; leaf[j] && i < 46; j++) alt[i++] = leaf[j];
  alt[i] = '\0';
  if (file_size(alt) < 0) return;
  i = 0;
  while (alt[i] && i < max - 1) {
    path[i] = alt[i];
    i++;
  }
  path[i] = '\0';
}

static void note_dlg_apply(struct wm_win* w) {
  char path[48];
  if (note_dlg_len < 1) return;
  note_dlg_name[note_dlg_len] = '\0';
  note_dlg_make_path(path, (int)sizeof(path));
  if (note_dlg == NOTE_DLG_OPEN) {
    note_try_desktop(path, (int)sizeof(path));
    note_load(path);
    note_set_title(w);
  } else if (note_dlg == NOTE_DLG_SAVEAS) {
    wm_copy_str(note_path, (int)sizeof(note_path), path);
    note_save();
    note_set_title(w);
  }
  note_dlg = 0;
}

static int note_menubar_h(int ch) {
  return ch + 4;
}

static int note_file_w(int scale) {
  return 4 * FONT_W * scale + 10;
}

/* Medidas desenhadas para 1024x768; em tela maior ocupam a mesma fracao. */
static int gfx_sx(int v) {
  if (v <= 0 || gfx_w <= 1024u) return v;
  return (int)(((uint32_t)v * gfx_w) / 1024u);
}

static int gfx_sy(int v) {
  if (v <= 0 || gfx_h <= 768u) return v;
  return (int)(((uint32_t)v * gfx_h) / 768u);
}

static void note_filemenu_rect(struct wm_win* w, int title_h, int ch, int big,
                               int* x, int* y, int* mw, int* mh, int* item_h) {
  *item_h = ch + (big ? 8 : 4);
  *x = w->x + 4;
  *y = w->y + title_h + note_menubar_h(ch);
  *mw = big ? gfx_sx(170) : 100;
  *mh = 4 * (*item_h) + 4;
}

static int note_dlg_rows(int list_h, int item_h) {
  int n;
  if (item_h < 1) item_h = 1;
  n = list_h / item_h;
  if (n < 1) n = 1;
  if (n > 12) n = 12;
  return n;
}

static void note_list_clamp(int vis) {
  int max;
  if (vis < 1) vis = 1;
  max = note_list_n - vis;
  if (max < 0) max = 0;
  if (note_list_off < 0) note_list_off = 0;
  if (note_list_off > max) note_list_off = max;
}

static void draw_fit(int x, int y, int max_w, const char* s,
                     uint32_t fg, uint32_t bg, int scale) {
  int cw = FONT_W * scale;
  int n = 0;
  int start = 0;
  if (cw < 1) cw = 1;
  if (!s) s = "";
  while (s[n]) n++;
  if (n * cw > max_w) {
    int fit = max_w / cw;
    if (fit < 1) fit = 1;
    start = n - fit;
  }
  draw_string_scaled(x, y, s + start, fg, bg, scale);
}

static void note_dlg_rect(int scr_w, int scr_h, int bar_h, int big,
                          int* x, int* y, int* dw, int* dh) {
  *dw = big ? gfx_sx(520) : 270;
  *dh = big ? gfx_sy(360) : 170;
  *x = (scr_w - *dw) / 2;
  *y = (scr_h - bar_h - *dh) / 2;
  if (*x < 8) *x = 8;
  if (*y < 8) *y = 8;
}

static int note_dlg_label_w(int scale) {
  return 11 * FONT_W * scale;
}

static void note_dlg_edit_geom(int dx, int dy, int dw, int dh, int ch, int scale,
                               int* ex, int* ey, int* ew, int* eh, int* btn_y) {
  *eh = ch + 10;
  *btn_y = dy + dh - ch - 14;
  *ey = *btn_y - *eh - 12;
  *ex = dx + 8 + note_dlg_label_w(scale);
  *ew = dw - 16 - note_dlg_label_w(scale);
  if (*ew < 40) *ew = 40;
}

static int note_text_lines(struct wm_win* w, int scale) {
  int cw = FONT_W * scale;
  int width = w->w - 14;
  int x = 0;
  int lines = 1;
  int i;
  if (width < cw) width = cw;
  if (note_len <= 0) return 1;
  for (i = 0; i < note_len; i++) {
    char c = note_buf[i];
    if (c == '\n') {
      lines++;
      x = 0;
      continue;
    }
    if (x + cw > width) {
      lines++;
      x = 0;
    }
    x += cw;
  }
  return lines;
}

static int note_vis_lines(struct wm_win* w, int top, int scale) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int y0 = w->y + top + 4;
  int y1 = w->y + w->h - 16;
  int n = (y1 - y0) / ch;
  if (n < 1) n = 1;
  return n;
}

static void note_scroll_by(struct wm_win* w, int top, int scale, int dz) {
  int total = note_text_lines(w, scale);
  int vis = note_vis_lines(w, top, scale);
  int max = total - vis;
  if (max < 0) max = 0;
  note_scroll += dz;
  if (note_scroll < 0) note_scroll = 0;
  if (note_scroll > max) note_scroll = max;
}

/* Colunas por linha do texto: a mesma conta de quebra de note_text_lines. */
static int note_cols(struct wm_win* w, int scale) {
  int cw = FONT_W * scale;
  int n = cw > 0 ? (w->w - 14) / cw : 1;
  return n < 1 ? 1 : n;
}

/* Linha (sem rolagem) e coluna do cursor posto antes de note_buf[idx]. */
static void note_rc(struct wm_win* w, int scale, int idx, int* r, int* c) {
  int cols = note_cols(w, scale);
  int line = 0, col = 0, i;
  for (i = 0; i < idx && i < note_len; i++) {
    if (note_buf[i] == '\n') {
      line++;
      col = 0;
      continue;
    }
    if (col >= cols) {
      line++;
      col = 0;
    }
    col++;
  }
  if (col >= cols && idx < note_len && note_buf[idx] != '\n') {
    line++;
    col = 0;
  }
  *r = line;
  *c = col;
}

/* Indice mais perto da linha tl, coluna tc. */
static int note_at_rc(struct wm_win* w, int scale, int tl, int tc) {
  int cols = note_cols(w, scale);
  int line = 0, col = 0, i, best = -1;
  if (tl < 0) return 0;
  for (i = 0; i <= note_len; i++) {
    int r = line, c = col;
    if (c >= cols && i < note_len && note_buf[i] != '\n') {
      r++;
      c = 0;
    }
    if (r > tl) break;
    if (r == tl && c <= tc) best = i;
    if (i == note_len) break;
    if (note_buf[i] == '\n') {
      line++;
      col = 0;
    } else {
      if (col >= cols) {
        line++;
        col = 0;
      }
      col++;
    }
  }
  return best < 0 ? note_len : best;
}

/* Indice do texto sob o ponto (mx, my) da tela; top = barra de titulo + menu. */
static int note_hit(struct wm_win* w, int top, int scale, int mx, int my) {
  int cw = FONT_W * scale;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int dy = my - (w->y + top + 4);
  int tl = note_scroll + (dy < 0 ? -1 : dy / ch);
  int tc = (mx - (w->x + 6) + cw / 2) / cw;
  if (tl < note_scroll) tl = note_scroll;
  if (tc < 0) tc = 0;
  return note_at_rc(w, scale, tl, tc);
}

/* Caractere sob o mouse (sem arredondar para a borda mais perto). */
static int note_dbl_pos(struct wm_win* w, int top, int scale, int mx, int my) {
  return note_hit(w, top, scale, mx - FONT_W * scale / 2, my);
}

/* Rola so o necessario para o cursor aparecer. */
static void note_follow_caret(struct wm_win* w, int top, int scale) {
  int r, c;
  int vis = note_vis_lines(w, top, scale);
  note_rc(w, scale, note_caret, &r, &c);
  if (r < note_scroll) note_scroll = r;
  if (r >= note_scroll + vis) note_scroll = r - vis + 1;
  note_scroll_by(w, top, scale, 0);
}

/* Trecho marcado [*a, *b); 0 se nada esta marcado. */
static int note_sel(int* a, int* b) {
  if (note_anc < 0 || note_anc > note_len || note_anc == note_caret) return 0;
  *a = note_anc < note_caret ? note_anc : note_caret;
  *b = note_anc < note_caret ? note_caret : note_anc;
  return 1;
}

/* Apaga o trecho marcado; 0 se nao havia. */
static int note_del_sel(void) {
  int a, b, i;
  if (!note_sel(&a, &b)) {
    note_anc = -1;
    return 0;
  }
  for (i = b; i <= note_len; i++) note_buf[a + i - b] = note_buf[i];
  note_len -= b - a;
  note_caret = a;
  note_anc = -1;
  note_dirty = 1;
  return 1;
}

/* Poe n bytes de s no cursor (o que nao cabe no buffer fica de fora). */
static void note_insert(const char* s, int n) {
  int room = (int)sizeof(note_buf) - 1 - note_len;
  int i;
  if (n > room) n = room;
  if (n <= 0) return;
  for (i = note_len; i >= note_caret; i--) note_buf[i + n] = note_buf[i];
  for (i = 0; i < n; i++) note_buf[note_caret + i] = s[i] == '\r' ? '\n' : s[i];
  note_len += n;
  note_caret += n;
  note_dirty = 1;
}

/* Setas, Home e End (scancode sem E0). Com Shift a marcacao acompanha. */
static void note_move(struct wm_win* w, int scale, uint8_t sc, int shift) {
  int r, c;
  if (shift) {
    if (note_anc < 0) note_anc = note_caret;
  } else {
    note_anc = -1;
  }
  note_rc(w, scale, note_caret, &r, &c);
  if (sc == 0x4B && note_caret > 0) note_caret--;
  else if (sc == 0x4D && note_caret < note_len) note_caret++;
  else if (sc == 0x48) note_caret = r > 0 ? note_at_rc(w, scale, r - 1, c) : 0;
  else if (sc == 0x50) note_caret = note_at_rc(w, scale, r + 1, c);
  else if (sc == 0x47) note_caret = note_at_rc(w, scale, r, 0);
  else if (sc == 0x4F) note_caret = note_at_rc(w, scale, r, 0x7FFF);
}

static void draw_note_text(struct wm_win* w, int title_h, uint32_t fg, uint32_t bg, int scale) {
  int cw = FONT_W * scale;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int cx = w->x + 6;
  int cy = w->y + title_h + 4;
  int x1 = w->x + w->w - 8;
  int y1 = w->y + w->h - 16;
  int x = cx;
  int y = cy;
  int line = 0;
  int skip;
  int i;
  int sa = 0, sb = 0;
  int cr, cc;
  note_scroll_by(w, title_h, scale, 0);
  skip = note_scroll;
  note_sel(&sa, &sb);
  for (i = 0; i < note_len; i++) {
    char c = note_buf[i];
    if (c == '\n') {
      x = cx;
      line++;
      if (line > skip) {
        y += ch;
        if (y + ch > y1) break;
      }
      continue;
    }
    if (x + cw > x1) {
      x = cx;
      line++;
      if (line > skip) {
        y += ch;
        if (y + ch > y1) break;
      }
    }
    if (line >= skip) {
      /* trecho marcado em video invertido */
      if (i >= sa && i < sb) draw_char_scaled(x, y, c, bg, fg, scale);
      else draw_char_scaled(x, y, c, fg, bg, scale);
    }
    x += cw;
  }
  /* cursor: barra fina antes do caractere */
  note_rc(w, scale, note_caret, &cr, &cc);
  cr -= skip;
  if (cr >= 0 && cy + (cr + 1) * ch <= y1) {
    int px = cx + cc * cw;
    if (px > x1 - 2) px = x1 - 2;
    fill_rect(px, cy + cr * ch, scale > 1 ? 2 : 1, ch, fg);
  }
}

#define APP_LINES 48
#define APP_COLS  28
#define WIN_MSG_INIT  1
#define WIN_MSG_CLICK 2
#define PROG_SLOT ((uint8_t*)0x58000u)
#define PROG_SLOT_N 0x8000u

/* Mesmo layout que explorer.asm le em esi. Nao inserir campo antes de idx. */
struct app_state {
  int click;
  int drive;
  int sel;
  char name[32];
  int idx;
  char lines[APP_LINES][APP_COLS];
  int nlines;
  char status[40];
  int view;
};
typedef char app_layout_ok[(__builtin_offsetof(struct app_state, idx) == 44) ? 1 : -1];

static char app_open_path[48];
static int app_open_req;
static int app_run_req;
static struct wm_win* app_win;
static struct app_state* run_out;
static int run_row;
static int run_col;

typedef int (*win_app_fn)(int msg, void* api, void* arg);
typedef int (*bin_fn)(void (*puts_fn)(const char*));
static win_app_fn app_entry;

static void app_copy(char* dst, int max, const char* src) {
  int i = 0;
  if (!dst || max < 1) return;
  if (!src) src = "";
  while (src[i] && i < max - 1) {
    dst[i] = src[i];
    i++;
  }
  dst[i] = '\0';
}

static struct app_state* app_st(void) {
  if (!app_win) return 0;
  return app_win->st;
}

static void app_zero(struct app_state* st) {
  unsigned char* p;
  int i;
  if (!st) return;
  p = (unsigned char*)st;
  for (i = 0; i < (int)sizeof(*st); i++) p[i] = 0;
  st->sel = -1;
  st->drive = 67;
}

static void app_set_title(const char* s) {
  if (app_win) app_copy(app_win->title, (int)sizeof(app_win->title), s);
}

static void app_clear(void) {
  struct app_state* st = app_st();
  int i;
  if (!st) return;
  st->nlines = 0;
  st->sel = -1;
  st->view = 0;
  for (i = 0; i < APP_LINES; i++) st->lines[i][0] = '\0';
}

static int app_vis_lines(struct wm_win* w, int title_h, int ch) {
  int vis = (w->h - title_h - ch - 10) / ch;
  if (vis < 1) vis = 1;
  return vis;
}

static void app_scroll_by(struct app_state* st, int vis, int dz) {
  int max;
  if (!st) return;
  if (vis < 1) vis = 1;
  max = st->nlines - vis;
  if (max < 0) max = 0;
  st->view += dz;
  if (st->view < 0) st->view = 0;
  if (st->view > max) st->view = max;
}

static int app_add(const char* s) {
  struct app_state* st = app_st();
  int row;
  if (!st || st->nlines >= APP_LINES) return -1;
  row = st->nlines++;
  app_copy(st->lines[row], APP_COLS, s);
  return row;
}

static int app_files(int letter) {
  char names[24][32];
  return drives_names((char)letter, names, 24);
}

static int app_fname(int letter, int index, char* dst, int n) {
  char names[24][32];
  int c;
  int i;
  c = drives_names((char)letter, names, 24);
  if (!dst || n < 2 || index < 0 || index >= c) return -1;
  i = 0;
  while (names[index][i] && i < n - 1) {
    dst[i] = names[index][i];
    i++;
  }
  dst[i] = '\0';
  return 0;
}

static void app_status_set(const char* s) {
  struct app_state* st = app_st();
  if (!st) return;
  app_copy(st->status, (int)sizeof(st->status), s);
}

static void app_select(int index) {
  struct app_state* st = app_st();
  if (!st) return;
  if (index < 0 || index >= st->nlines) st->sel = -1;
  else st->sel = index;
}

static int app_selected(void) {
  struct app_state* st = app_st();
  if (!st) return -1;
  return st->sel;
}

static int app_drive_ok(int letter) {
  return drives_is_mounted((char)letter);
}

static int app_fold(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A' + 'a';
  return (unsigned char)c;
}

static int app_is_prog(const char* name) {
  int n = 0;
  const char* ext;
  if (!name) return 0;
  while (name[n]) n++;
  if (n < 4 || name[n - 4] != '.') return 0;
  ext = name + n - 3;
  if (app_fold(ext[0]) == 'b' && app_fold(ext[1]) == 'i' && app_fold(ext[2]) == 'n')
    return 1;
  if (app_fold(ext[0]) == 'e' && app_fold(ext[1]) == 'x' && app_fold(ext[2]) == 'e')
    return 1;
  return 0;
}

static void app_open_file(int letter, int index) {
  char names[24][32];
  int c;
  int i;
  int j;
  char L;
  c = drives_names((char)letter, names, 24);
  if (index < 0 || index >= c) {
    app_status_set("arquivo invalido");
    return;
  }
  L = (char)letter;
  if (L >= 'a' && L <= 'z') L = (char)(L - 32);
  app_open_path[0] = L;
  app_open_path[1] = ':';
  app_open_path[2] = '\\';
  j = 3;
  for (i = 0; names[index][i] && j < (int)sizeof(app_open_path) - 1; i++)
    app_open_path[j++] = names[index][i];
  app_open_path[j] = '\0';
  app_open_req = 0;
  app_run_req = 0;
  if (app_is_prog(names[index])) app_run_req = 1;
  else app_open_req = 1;
  app_status_set(names[index]);
}

static void* app_api_table[10];

static void app_api_init(void) {
  app_api_table[0] = (void*)app_set_title;
  app_api_table[1] = (void*)app_clear;
  app_api_table[2] = (void*)app_add;
  app_api_table[3] = (void*)app_files;
  app_api_table[4] = (void*)app_fname;
  app_api_table[5] = (void*)app_status_set;
  app_api_table[6] = (void*)app_select;
  app_api_table[7] = (void*)app_selected;
  app_api_table[8] = (void*)app_drive_ok;
  app_api_table[9] = (void*)app_open_file;
}

static int disp_hot = -1;
static int disp_scroll;
static int font_sel;

static void disp_draw(struct wm_win* w, int title_h, int scale, int hot,
                      uint32_t col_win, uint32_t col_title, uint32_t col_white, uint32_t col_black);
static void font_draw(struct wm_win* w, int title_h, int scale,
                      uint32_t col_win, uint32_t col_title, uint32_t col_white, uint32_t col_black);

/* Prompt de comando: varias janelas, fundo preto, texto claro. */
/* Linhas guardadas (a roda do mouse e PgUp/PgDn rolam por elas). */
#define CMD_ROWS 400
#define CMD_COLS 80
#define CMD_IN 128
#define CMD_PMAX 128                 /* prompt: pasta + "> " */
#define CMD_TXT (CMD_PMAX + CMD_IN)  /* prompt + linha digitada */

/* Tela de texto de um programa que roda no Command: k_vput, k_cursor e k_getc
 * dele vem para ca (kexp_set_textscr). Pertence a tarefa; a janela so mostra.
 * E 80x25 ate o programa perguntar k_textsize: dai a grade segue o tamanho da
 * janela (cols x rows) e cada mudanca chega como a tecla KEY_RESIZE. As celulas
 * ficam sempre com o passo TTY_MC, para mudar de tamanho sem copiar nada. */
#define TTY_KQ 64
#define TTY_MC 256
#define TTY_MR 96
#define TCELL(y, r, k) ((y)->cell[(r) * TTY_MC + (k)])
struct con_tty {
  uint16_t cell[TTY_MR * TTY_MC];
  int cols, rows; /* tamanho que o programa ve */
  int dyn;        /* perguntou k_textsize: a grade acompanha a janela */
  int wcols, wrows; /* quanto cabe na janela agora (o desenho mede) */
  int on;      /* o programa usou a tela de celulas: a janela mostra a grade */
  int fit;     /* a janela ainda nao cresceu para caber 80x25 */
  int r, c;    /* cursor (onde k_putc escreve) */
  int hide;
  int font_on; /* o programa trocou glifos: font vale */
  uint8_t font[256 * 16];
  int kq[TTY_KQ];
  int kr, kn;
  int gone;    /* a janela fechou: k_getc devolve -1 */
};

struct cmd_con {
  struct con_tty* tty; /* programa rodando aqui (da tarefa), ou 0 */
  char line[CMD_ROWS][CMD_COLS];
  int n;
  char in[CMD_IN];
  int inlen;
  int ocol;
  int busy; /* um .EXE digitado aqui ainda roda: sem prompt */
  int hist; /* posicao no historico: 0 = linha nova, 1 = comando mais recente */
  int cur;  /* cursor na linha digitada */
  /* Marcacao de (ar, ac) ate (br, bc): linha virtual (0..n-1 = line[], n = a do
   * prompt) e coluna; na linha do prompt a coluna conta o prompt e depois in[]. */
  int sel;
  int ar, ac, br, bc;
  int view; /* linhas roladas para cima (roda/PgUp); 0 = o fim, com o prompt */
  /* Linha digitada maior que in[] (colar um comando grande): vai para inbig
   * (umalloc_top, inmax bytes) e volta para in[] no Enter. cmd_in() da a
   * que vale. */
  char* inbig;
  int inmax;
};

/* ---------- unidade e pastas de cada Command e de cada programa ----------
 * Cada Command e cada programa do WIN tem unidade e pastas proprias
 * (drives.h): o cd de um Command nao muda o dos outros, e o de um programa
 * (k_chdir, SetCurrentDirectory do WINE, o Claude) nao muda o de ninguem.
 * O programa comeca nas de quem o abriu (o Command, o desktop) e as threads
 * dele usam as dele. Em tabelas a parte, nao em struct cmd_con e struct
 * gui_task: assim o TROCA troca o kernel com Commands e programas abertos
 * (os de antes usam as em uso, como antes). Numa variavel so, com guardas
 * nas pontas (docs/TROCA.md). */
#define DV_CMDS 32
static struct {
  uint64_t guarda0[4];
  struct drives_state** task;              /* [TASK_MAX] por indice de gtasks (task_mem) */
  struct cmd_con* cmd[DV_CMDS];            /* Command de cmd_drv[i] (0 = livre) */
  struct drives_state* cmd_drv[DV_CMDS];   /* kmalloc */
  struct drives_state* launch;             /* de quem pediu a abertura (kmalloc) */
  int launch_ok;                           /* launch vale para o proximo Command ou programa */
  uint64_t guarda1[4];
} DV;

/* Pastas do Command c. Na primeira vez (Command aberto antes deste kernel)
 * comecam nas em uso. 0 = sem memoria: o Command usa as em uso. */
static struct drives_state* cmd_drv(struct cmd_con* c) {
  int i, fr = -1;
  if (!c) return 0;
  for (i = 0; i < DV_CMDS; i++) {
    if (DV.cmd[i] == c) return DV.cmd_drv[i];
    if (!DV.cmd[i] && fr < 0) fr = i;
  }
  if (fr < 0) return 0;
  DV.cmd_drv[fr] = (struct drives_state*)kmalloc(sizeof(struct drives_state));
  if (!DV.cmd_drv[fr]) return 0;
  drives_state_save(DV.cmd_drv[fr]);
  DV.cmd[fr] = c;
  return DV.cmd_drv[fr];
}

/* Solta as pastas dos Commands que ja fecharam (nenhuma janela de wins
 * aponta para eles). */
static void cmd_drv_sweep(struct wm_win* wins, int nwins) {
  int i, j;
  if (!wins) return;
  for (i = 0; i < DV_CMDS; i++) {
    if (!DV.cmd[i]) continue;
    for (j = 0; j < nwins; j++)
      if (wins[j].used && wins[j].st == (struct app_state*)DV.cmd[i]) break;
    if (j < nwins || drives_state_cur() == DV.cmd_drv[i]) continue;
    kfree(DV.cmd_drv[i]);
    DV.cmd_drv[i] = 0;
    DV.cmd[i] = 0;
  }
}

/* Pedido de abertura (win_launch, COMMAND pela API ou por um Command): o
 * Command ou programa novo comeca nas pastas de quem pediu. */
static void launch_drv_note(void) {
  if (!DV.launch) DV.launch = (struct drives_state*)kmalloc(sizeof(struct drives_state));
  DV.launch_ok = DV.launch != 0;
  if (DV.launch_ok) drives_state_save(DV.launch);
  launch_box = bv_nasce ? bv_nasce : win_box_minha();
  launch_quieto = launch_box && bv_pedido_quieto();
}

/* Copia para s as pastas de quem pediu a abertura (uma vez), ou as em uso. */
static void launch_drv_take(struct drives_state* s) {
  if (DV.launch_ok) {
    struct drives_state* prev = drives_state_use(DV.launch);
    drives_state_save(s);
    drives_state_use(prev);
    DV.launch_ok = 0;
  } else {
    drives_state_save(s);
  }
}

static struct cmd_con* cons_cap;
static int cons_painting;
static void (*cons_paint)(void);
static void cons_wipe(struct cmd_con* c);
static void cmd_push(struct cmd_con* c, const char* s);
static int in_task(void);
static int tty_emit(struct cmd_con* c, char ch);
static struct cmd_con* cons_dirty; /* Command com saida nova de uma tarefa */
static int cons_late;              /* saida que ainda nao foi para a tela */
static uint64_t cons_last;

#define CONS_GAP 30000000u   /* ciclos entre redesenhos: as linhas saem em rajada */

static uint64_t cons_tsc(void) {
  uint32_t a, d;
  __asm__ volatile ("rdtsc" : "=a"(a), "=d"(d));
  return ((uint64_t)d << 32) | a;
}

/* Mostra o que ficou para tras. O kernel chama antes de esperar uma tecla. */
static void cons_flush(void) {
  if (!cons_late || !cons_paint || cons_painting) return;
  cons_late = 0;
  cons_paint();
  cons_last = cons_tsc();
}

/* Numa tarefa o desktop redesenha quando ela ceder o turno. */
static void cons_refresh(void) {
  if (in_task()) {
    if (cons_dirty && cons_dirty != cons_cap) win_api_dirty = 1;
    cons_dirty = cons_cap;
    return;
  }
  cons_late = 1;
  if (cons_tsc() - cons_last >= CONS_GAP) cons_flush();
}

/* ---------- cores das linhas do Command ----------
 * ESC [ ... m que os programas mandam (git status colorido): o leitor ANSI
 * de cada Command (kernel.c, sgr_feed) e a cor de cada caractere das linhas
 * (CMD_ROWS x CMD_COLS bytes, umalloc_top, so quando aparece a primeira cor;
 * 0 = cor padrao da janela). Fora da struct cmd_con, que esta viva (TROCA),
 * numa variavel com guardas nas pontas. */
#define CA_N 32
static struct {
  uint64_t guarda0[4];
  struct cmd_con* cmd[CA_N];
  struct sgr sgr[CA_N];
  uint8_t* attr[CA_N];
  uint64_t guarda1[4];
} CA;

static struct wm_win* c_wins;   /* as janelas do WIN aberto (mais abaixo) */

/* Fechar um Command da kfree nele sem ca_forget (varios caminhos): a
 * entrada de quem nao tem mais janela volta a ficar livre. */
static void ca_sweep(void) {
  int i, j;
  if (!c_wins) return;
  for (i = 0; i < CA_N; i++) {
    if (!CA.cmd[i]) continue;
    for (j = 0; j < WM_MAX; j++)
      if (c_wins[j].used && c_wins[j].st == (struct app_state*)CA.cmd[i]) break;
    if (j < WM_MAX) continue;
    if (CA.attr[i]) ufree(CA.attr[i]);
    CA.attr[i] = 0;
    CA.cmd[i] = 0;
  }
}

static int ca_slot(struct cmd_con* c, int make) {
  int i, fr = -1;
  for (i = 0; i < CA_N; i++)
    if (CA.cmd[i] == c) return i;
  if (!make) return -1;
  ca_sweep();
  for (i = 0; i < CA_N && fr < 0; i++)
    if (!CA.cmd[i]) fr = i;
  if (fr < 0) return -1;
  {
    unsigned char* z = (unsigned char*)&CA.sgr[fr];
    for (i = 0; i < (int)sizeof(CA.sgr[fr]); i++) z[i] = 0;
  }
  CA.cmd[fr] = c;
  CA.attr[fr] = 0;
  return fr;
}

/* Command novo (o endereco pode ser de um que fechou) ou cls: sem cor */
static void ca_forget(struct cmd_con* c) {
  int s = ca_slot(c, 0);
  if (s < 0) return;
  if (CA.attr[s]) ufree(CA.attr[s]);
  CA.attr[s] = 0;
  CA.cmd[s] = 0;
}

/* cor (atributo do VGA: frente | fundo << 4) de line[row][col]; 0x07 e a
 * cor padrao da janela */
static void ca_set(int s, int row, int col, unsigned a) {
  if (s < 0 || row < 0 || row >= CMD_ROWS || col < 0 || col >= CMD_COLS) return;
  if (a == 0x07) a = 0;
  if (!CA.attr[s]) {
    int i;
    if (!a) return;
    CA.attr[s] = (uint8_t*)umalloc_top((uint32_t)(CMD_ROWS * CMD_COLS));
    if (!CA.attr[s]) return;
    for (i = 0; i < CMD_ROWS * CMD_COLS; i++) CA.attr[s][i] = 0;
  }
  CA.attr[s][row * CMD_COLS + col] = (uint8_t)a;
}

/* cor do caractere que acabou de ir para line[row][col] */
static void ca_put(int s, int row, int col) {
  ca_set(s, row, col, sgr_colored(&CA.sgr[s]) ? sgr_attr(&CA.sgr[s], 0x07) : 0x07);
}

/* cmd_push: as cores sobem junto com as linhas; a linha nova vem sem cor */
static void ca_push(struct cmd_con* c, int scrolled, int row) {
  int s = ca_slot(c, 0), i;
  uint8_t* a;
  if (s < 0 || !(a = CA.attr[s])) return;
  if (scrolled)
    for (i = 0; i < (CMD_ROWS - 1) * CMD_COLS; i++) a[i] = a[i + CMD_COLS];
  if (row >= 0 && row < CMD_ROWS)
    for (i = 0; i < CMD_COLS; i++) a[row * CMD_COLS + i] = 0;
}

static void cons_emit(char ch) {
  struct cmd_con* c = cons_cap;
  int s;
  if (!c) return;
  /* ESC [ ... m: muda a cor e nao vai para a tela */
  s = ca_slot(c, (unsigned char)ch == 27);
  if (s >= 0 && sgr_feed(&CA.sgr[s], (unsigned char)ch)) return;
  if (tty_emit(c, ch)) return;
  if (ch == '\f') {
    int busy = c->busy;
    struct con_tty* tty = c->tty;
    cons_wipe(c);
    c->busy = busy;
    c->tty = tty;
    cons_refresh();
    return;
  }
  if (ch == '\b') {
    /* eco do k_readline: apaga o ultimo caractere da linha */
    if (c->ocol > 0 && c->n > 0) {
      c->ocol--;
      c->line[c->n - 1][c->ocol] = '\0';
      cons_refresh();
    }
    return;
  }
  if (ch == '\r') return;
  if (ch == '\n') {
    if (c->ocol == 0) cmd_push(c, "");
    c->ocol = 0;
    cons_refresh();
    return;
  }
  if ((unsigned char)ch < 32 || (unsigned char)ch == 127) return;
  if (c->ocol == 0) cmd_push(c, "");
  if (c->n < 1) return;
  if (c->ocol >= CMD_COLS - 1) {
    c->ocol = 0;
    cmd_push(c, "");
  }
  c->line[c->n - 1][c->ocol++] = ch;
  c->line[c->n - 1][c->ocol] = '\0';
  if (s >= 0) ca_put(s, c->n - 1, c->ocol - 1);
  /* Numa tarefa so marca: um prompt sem \n aparece quando ela ceder a vez. */
  if (in_task()) cons_refresh();
}

/* k_con_color (kexports.c): a saida vai para a janela de um Command */
int cons_hook_is_cmd(void (*h)(char c)) { return h == cons_emit; }

static void cons_wipe(struct cmd_con* c) {
  unsigned char* p = (unsigned char*)c;
  int i;
  ca_forget(c);
  if (c->inbig) ufree(c->inbig); /* o Command novo zera inbig antes */
  for (i = 0; i < (int)sizeof(*c); i++) p[i] = 0;
}

static void cmd_push(struct cmd_con* c, const char* s) {
  int row, i, scrolled = 0;
  if (c->n >= CMD_ROWS) {
    /* sobe tudo uma linha (rep movsq: com 400 linhas o laco por byte pesa) */
    void* d = c->line[0];
    const void* src = c->line[1];
    uint64_t q = (uint64_t)(CMD_ROWS - 1) * CMD_COLS / 8u;
    __asm__ volatile ("rep movsq" : "+D"(d), "+S"(src), "+c"(q) : : "memory");
    c->n = CMD_ROWS - 1;
    scrolled = 1;
  } else if (c->view) {
    c->view++; /* quem esta lendo la em cima nao ve o texto andar */
  }
  c->sel = 0; /* as linhas mudam: a marcacao nao vale mais */
  row = c->n++;
  ca_push(c, scrolled, row);
  for (i = 0; i < CMD_COLS - 1 && s[i]; i++) c->line[row][i] = s[i];
  c->line[row][i] = '\0';
}

static int cmd_is_exit(const char* s) {
  int i;
  const char* w = "exit";
  for (i = 0; w[i]; i++) {
    char c = s[i];
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    if (c != w[i]) return 0;
  }
  return s[i] == '\0';
}

static int desk_refresh(void);
static int cmd_spawn(const char* path, int argc, char** argv);
static int cmd_spawn_screen(int (*cmd)(int, char**), int argc, char** argv);

/* Linha digitada: in[CMD_IN] fixo; passando disso, inbig do tamanho que
 * precisar (ate CMD_IN_BIG), que volta para o fixo quando a linha roda. */
#define CMD_IN_BIG (64 * 1024)
static char* cmd_in(struct cmd_con* c) { return c->inbig ? c->inbig : c->in; }
static int cmd_inmax(struct cmd_con* c) { return c->inbig ? c->inmax : CMD_IN; }

/* Espaco para need caracteres + NUL na linha digitada; 0 se nao deu. */
static int cmd_in_room(struct cmd_con* c, int need) {
  int m = cmd_inmax(c), i;
  char* nb;
  char* old;
  if (need + 1 <= m) return 1;
  if (need + 1 > CMD_IN_BIG) return 0;
  while (m < need + 1) m *= 2;
  if (m > CMD_IN_BIG) m = CMD_IN_BIG;
  nb = (char*)umalloc_top((uint32_t)m);
  if (!nb) return 0;
  old = cmd_in(c);
  for (i = 0; i < c->inlen && i < m - 1; i++) nb[i] = old[i];
  nb[i] = '\0';
  if (c->inbig) ufree(c->inbig);
  c->inbig = nb;
  c->inmax = m;
  return 1;
}

/* Texto de uma linha do Command (cmd_row_text): row[CMD_TXT] na pilha basta,
 * a nao ser com a linha digitada grande; ai um buffer que so cresce. */
static char* cmd_rowbig;
static int cmd_rowbig_n;
static char* cmd_rowbuf(struct cmd_con* c, char* fix, int* max) {
  int need = CMD_PMAX + c->inlen + 1;
  *max = CMD_TXT;
  if (need <= CMD_TXT) return fix;
  if (need > cmd_rowbig_n) {
    char* b = (char*)umalloc_top((uint32_t)need + 256u);
    if (!b) return fix;
    if (cmd_rowbig) ufree(cmd_rowbig);
    cmd_rowbig = b;
    cmd_rowbig_n = need + 256;
  }
  *max = cmd_rowbig_n;
  return cmd_rowbig;
}

/* Troca a linha digitada e sai da navegacao no historico (ESC, Enter). */
static void cmd_set_input(struct cmd_con* c, const char* s) {
  int i, n = 0;
  char* p;
  if (!c) return;
  while (s[n]) n++;
  if (n < CMD_IN) {
    if (c->inbig) ufree(c->inbig);
    c->inbig = 0;
    c->inmax = 0;
  } else if (!cmd_in_room(c, n)) {
    n = cmd_inmax(c) - 1;
  }
  p = cmd_in(c);
  for (i = 0; i < n; i++) p[i] = s[i];
  p[i] = '\0';
  c->inlen = i;
  c->cur = i;
  c->sel = 0;
  c->hist = 0;
}

/* Setas: dir 1 = mais antigo, -1 = mais novo. O historico e o mesmo do prompt
 * do DOS, gravado por shell_exec_line. */
static void cmd_hist(struct wm_win* w, int dir) {
  struct cmd_con* c = (struct cmd_con*)w->st;
  int n;
  if (!c || c->busy) return;
  n = c->hist + dir;
  if (n < 0 || n > history_count) return;
  cmd_set_input(c, n ? history[history_count - n] : "");
  c->hist = n;
}

static void cmd_run_in(struct cmd_con* c, char* buf);

static int cmd_enter(struct wm_win* w) {
  struct cmd_con* c = (struct cmd_con*)w->st;
  char fix[CMD_IN];
  char* buf = fix;
  char* p;
  int i;
  if (!c) return 0;
  p = cmd_in(c);
  if (cmd_is_exit(p)) return 1;
  if (c->inbig) {
    /* linha grande: o proprio inbig vai para a execucao e e solto depois */
    buf = c->inbig;
    buf[c->inlen] = '\0';
    c->inbig = 0;
    c->inmax = 0;
  } else {
    for (i = 0; i < c->inlen && i < CMD_IN - 1; i++) buf[i] = p[i];
    buf[i] = '\0';
  }
  cmd_set_input(c, "");
  cmd_run_in(c, buf);
  if (buf != fix) ufree(buf);
  return 0;
}

/* COMMAND linha: a linha chega pronta e roda como se fosse digitada (pode ser
 * maior que o campo de digitacao). Ate 255 na pilha; maior, umalloc_top. */
static void cmd_type_line(struct wm_win* w, const char* line) {
  struct cmd_con* c = (struct cmd_con*)w->st;
  char fix[256];
  char* buf = fix;
  int i, n = 0;
  if (!c || !line) return;
  while (line[n]) n++;
  if (n >= (int)sizeof(fix)) {
    buf = (char*)umalloc_top((uint32_t)n + 1u);
    if (!buf) {
      buf = fix;
      n = (int)sizeof(fix) - 1;
    }
  }
  for (i = 0; i < n; i++) buf[i] = line[i];
  buf[i] = '\0';
  serial_puts("[visual] Command roda: ");
  serial_puts(buf);
  serial_puts("\n");
  cmd_run_in(c, buf);
  if (buf != fix) ufree(buf);
}

/* As pastas do Command c passam a ser as em uso. Devolve as de antes, para
 * drives_state_use repor. */
static struct drives_state* cmd_drv_enter(struct cmd_con* c) {
  struct drives_state* s = cmd_drv(c);
  return s ? drives_state_use(s) : drives_state_cur();
}

/* Prompt do Command (C:\PASTA> ), com a unidade e a pasta dele. */
static void cmd_prompt(struct cmd_con* c, char* out, int max) {
  struct drives_state* prev = cmd_drv_enter(c);
  drives_prompt(out, max);
  drives_state_use(prev);
}

/* Mostra prompt + linha no Command e roda a linha nele, com a unidade e a
 * pasta dele (um .EXE aberto aqui comeca nelas: task_spawn). */
/* Prompt + s[0..n) no texto do Command; o que passa de uma linha continua na
 * de baixo (antes era cortado). */
static void cmd_push_typed(struct cmd_con* c, const char* s, int n) {
  char fix[CMD_PMAX + 256];
  char* t = fix;
  char part[CMD_COLS];
  int len = 0, i = 0, k, sl = 0, tmax = (int)sizeof(fix);
  while (sl < n && s[sl]) sl++;
  if (CMD_PMAX + sl + 1 > tmax) {
    char* b = (char*)umalloc_top((uint32_t)(CMD_PMAX + sl + 1));
    if (b) {
      t = b;
      tmax = CMD_PMAX + sl + 1;
    }
  }
  cmd_prompt(c, t, CMD_PMAX);
  while (t[len]) len++;
  for (k = 0; k < sl && len < tmax - 1; k++) t[len++] = s[k];
  t[len] = '\0';
  do {
    for (k = 0; k < CMD_COLS - 1 && i < len; k++) part[k] = t[i++];
    part[k] = '\0';
    cmd_push(c, part);
  } while (i < len);
  if (t != fix) ufree(t);
}

static void cmd_run_in(struct cmd_con* c, char* buf) {
  cmd_push_typed(c, buf, 0x7fffffff);
  c->ocol = 0;
  if (buf[0]) {
    struct drives_state* dprev = cmd_drv_enter(c);
    cons_cap = c;
    shell_set_out(cons_emit);
    shell_set_exec(cmd_spawn);
    shell_set_screen_exec(cmd_spawn_screen);
    shell_set_flush(cons_flush);
    shell_exec_line(buf);
    shell_set_flush(0);
    shell_set_screen_exec(0);
    shell_set_exec(0);
    shell_set_out(0);
    drives_state_use(dprev);
    cons_cap = 0;
    /* Com cons_cap, cons_paint refaz so esta janela. O desktop so se mudou. */
    if (!desk_refresh()) cons_cap = c;
  } else {
    cons_cap = c;
  }
  cons_late = 0;
  if (cons_paint && !cons_painting) cons_paint();
  cons_cap = 0;
}

static int cmd_plen_of(struct cmd_con* c) {
  char prompt[CMD_PMAX];
  int n = 0;
  cmd_prompt(c, prompt, (int)sizeof(prompt));
  while (prompt[n]) n++;
  return n;
}

/* Texto da linha virtual r (n = prompt + linha digitada). */
static int cmd_row_text(struct cmd_con* c, int r, char* out, int max) {
  int n = 0, k;
  if (max < 1) return 0;
  if (r >= 0 && r < c->n) {
    for (k = 0; c->line[r][k] && n < max - 1; k++) out[n++] = c->line[r][k];
  } else if (r == c->n) {
    const char* in = cmd_in(c);
    cmd_prompt(c, out, max < CMD_PMAX ? max : CMD_PMAX);
    while (out[n]) n++;
    for (k = 0; k < c->inlen && n < max - 1; k++) out[n++] = in[k];
  }
  out[n] = '\0';
  return n;
}

/* Marcacao em ordem: (*r0, *c0) antes de (*r1, *c1). 0 se vazia. */
static int cmd_sel_span(struct cmd_con* c, int* r0, int* c0, int* r1, int* c1) {
  int fwd;
  if (!c->sel) return 0;
  fwd = c->ar < c->br || (c->ar == c->br && c->ac <= c->bc);
  *r0 = fwd ? c->ar : c->br;
  *c0 = fwd ? c->ac : c->bc;
  *r1 = fwd ? c->br : c->ar;
  *c1 = fwd ? c->bc : c->ac;
  return *r0 != *r1 || *c0 != *c1;
}

/* Ctrl+C: o trecho marcado vai para a area de transferencia do kernel. */
static void cmd_clip_copy(struct cmd_con* c) {
  static char out[CLIP_MAX];
  char rowfix[CMD_TXT];
  int rmax;
  char* row = cmd_rowbuf(c, rowfix, &rmax);
  int r0, c0, r1, c1, r, n = 0;
  if (!cmd_sel_span(c, &r0, &c0, &r1, &c1)) return;
  for (r = r0; r <= r1; r++) {
    int len = cmd_row_text(c, r, row, rmax);
    int a = r == r0 ? c0 : 0;
    int b = r == r1 ? c1 : len;
    if (b > len) b = len;
    while (a < b && n < CLIP_MAX - 2) out[n++] = row[a++];
    if (r < r1) out[n++] = '\n';
  }
  clip_set(out, n);
}

/* Apaga o que esta marcado dentro da linha digitada; 1 se apagou. */
static int cmd_del_sel(struct cmd_con* c) {
  int r0, c0, r1, c1, plen, a, b, i;
  if (!cmd_sel_span(c, &r0, &c0, &r1, &c1) || r0 != c->n || r1 != c->n) {
    c->sel = 0;
    return 0;
  }
  plen = cmd_plen_of(c);
  a = c0 - plen;
  b = c1 - plen;
  c->sel = 0;
  if (a < 0) a = 0;
  if (b > c->inlen) b = c->inlen;
  if (b <= a) return 0;
  {
    char* in = cmd_in(c);
    for (i = b; i <= c->inlen; i++) in[a + i - b] = in[i];
  }
  c->inlen -= b - a;
  c->cur = a;
  return 1;
}

static void cmd_insert(struct cmd_con* c, const char* s, int n) {
  int i;
  char* in;
  if (c->cur > c->inlen) c->cur = c->inlen;
  if (n <= 0) return;
  /* nao coube no in[] fixo: a linha passa para um buffer maior */
  if (!cmd_in_room(c, c->inlen + n)) n = cmd_inmax(c) - 1 - c->inlen;
  if (n <= 0) return;
  in = cmd_in(c);
  for (i = c->inlen; i >= c->cur; i--) in[i + n] = in[i];
  for (i = 0; i < n; i++) in[c->cur + i] = s[i];
  c->inlen += n;
  c->cur += n;
}

/* Ctrl+V: cola na linha digitada; quebras de linha viram espaco. */
static void cmd_paste(struct cmd_con* c) {
  static char t[CLIP_MAX];
  int n = clip_get(t, (int)sizeof(t));
  int k, m = 0;
  if (c->busy) return;
  cmd_del_sel(c);
  while (n > 0 && (t[n - 1] == '\n' || t[n - 1] == '\r')) n--;
  for (k = 0; k < n; k++) {
    char ch = t[k];
    if (ch == '\n' || ch == '\t') ch = ' ';
    if ((unsigned char)ch < 32 || (unsigned char)ch == 127) continue;
    t[m++] = ch;
  }
  cmd_insert(c, t, m);
  c->hist = 0;
}

/* Botao direito no Command: cola linha por linha. Cada linha terminada em
 * quebra roda como se viesse do Enter; a seguinte espera o Command voltar ao
 * prompt (um .EXE da linha anterior acabar). A ultima, sem quebra no fim,
 * fica digitada esperando o Enter. Fora de struct cmd_con (TROCA). */
static char cpaste[CLIP_MAX];
static int cpaste_n, cpaste_i;
static struct cmd_con* cpaste_con;

static void cmd_paste_lines(struct cmd_con* c) {
  int n, k, m = 0;
  if (!c || c->busy) return;
  n = clip_get(cpaste, (int)sizeof(cpaste));
  for (k = 0; k < n; k++) {
    char ch = cpaste[k];
    if (ch == '\r') {
      if (k + 1 < n && cpaste[k + 1] == '\n') continue;
      ch = '\n';
    }
    if (ch == '\t') ch = ' ';
    if (ch != '\n' && ((unsigned char)ch < 32 || (unsigned char)ch == 127)) continue;
    cpaste[m++] = ch;
  }
  cmd_del_sel(c);
  c->sel = 0;
  cpaste_n = m;
  cpaste_i = 0;
  cpaste_con = m > 0 ? c : 0;
}

/* Uma linha da colagem por volta do laco; 1 se mudou algo na tela. */
static int cmd_paste_pump(struct wm_win* wins) {
  struct cmd_con* c = cpaste_con;
  struct wm_win* w = 0;
  int i, a, enter;
  if (!c || !wins) return 0;
  for (i = 0; i < WM_MAX; i++)
    if (wins[i].used && wins[i].kind == WM_KIND_CMD && wins[i].st == (void*)c) w = &wins[i];
  if (!w || cpaste_i >= cpaste_n) {
    cpaste_con = 0;
    return 0;
  }
  if (c->busy) return 0;
  a = cpaste_i;
  while (cpaste_i < cpaste_n && cpaste[cpaste_i] != '\n') cpaste_i++;
  enter = cpaste_i < cpaste_n;
  cmd_insert(c, cpaste + a, cpaste_i - a);
  if (enter) cpaste_i++;
  c->hist = 0;
  c->view = 0;
  if (cpaste_i >= cpaste_n) cpaste_con = 0;
  /* exit colado fica digitado: fechar a janela e com o Enter de verdade */
  if (enter && !cmd_is_exit(cmd_in(c))) {
    cmd_enter(w);
  } else if (enter) {
    cpaste_con = 0;
  }
  return 1;
}

/* Setas, Home e End (sem E0) na linha digitada; com Shift marcam. */
static void cmd_move(struct cmd_con* c, uint8_t sc, int shift) {
  int plen;
  if (c->busy) return;
  c->view = 0;
  plen = cmd_plen_of(c);
  if (shift && !(c->sel && c->ar == c->n)) {
    c->sel = 1;
    c->ar = c->n;
    c->ac = plen + c->cur;
  }
  if (sc == 0x4B && c->cur > 0) c->cur--;
  else if (sc == 0x4D && c->cur < c->inlen) c->cur++;
  else if (sc == 0x47) c->cur = 0;
  else if (sc == 0x4F) c->cur = c->inlen;
  if (shift) {
    c->br = c->n;
    c->bc = plen + c->cur;
  } else {
    c->sel = 0;
  }
}

/* Tab: completa o que esta antes do cursor (comando, arquivo, pasta), como no
 * prompt do DOS. Com varios candidatos a linha vai para o log e a lista embaixo. */
static char tab_out[2048];
static int tab_outn;
static void tab_cap(char ch) {
  if (tab_outn < (int)sizeof(tab_out) - 1) tab_out[tab_outn++] = ch;
}

static void cmd_tab(struct cmd_con* c) {
  char buf_fix[CMD_IN];
  char tail_fix[CMD_IN];
  char* buf = buf_fix;
  char* tail = tail_fix;
  char* in = cmd_in(c);
  /* o nome completado pode crescer ate CMD_IN alem do que ja esta digitado */
  int cap = c->inlen + CMD_IN;
  int len, tl, i;
  if (c->cur > c->inlen) c->cur = c->inlen;
  len = c->cur;
  tl = c->inlen - c->cur;
  if (c->inlen >= CMD_IN / 2) {
    buf = (char*)umalloc_top((uint32_t)cap * 2u);
    if (!buf) return;
    tail = buf + cap;
  } else {
    cap = CMD_IN;
  }
  for (i = 0; i < len; i++) buf[i] = in[i];
  buf[len] = '\0';
  for (i = 0; i < tl; i++) tail[i] = in[c->cur + i];
  tail[tl] = '\0';
  tab_outn = 0;
  {
    struct drives_state* dprev = cmd_drv_enter(c);   /* nomes da pasta dele */
    shell_set_out(tab_cap);
    shell_complete(buf, &len, cap - tl);
    shell_set_out(0);
    drives_state_use(dprev);
  }
  tab_out[tab_outn] = '\0';
  if (tab_outn > 0) {
    /* varios: mostra a linha como estava e a lista, igual ao DOS */
    cmd_push_typed(c, in, c->inlen);
    {
      struct cmd_con* saved = cons_cap;
      cons_cap = c;
      c->ocol = 0;
      for (i = 0; i < tab_outn; i++) cons_emit(tab_out[i]);
      if (c->ocol) cons_emit('\n');
      c->ocol = 0;
      cons_cap = saved;
    }
  }
  if (len + tl <= cap - 1 && cmd_in_room(c, len + tl)) {
    in = cmd_in(c);
    for (i = 0; i < len; i++) in[i] = buf[i];
    for (i = 0; i < tl; i++) in[len + i] = tail[i];
    c->inlen = len + tl;
    in[c->inlen] = '\0';
    c->cur = len;
    c->sel = 0;
  }
  if (buf != buf_fix) ufree(buf);
}

/* Acento que nao combina (~ e x): o keymap devolve o ~ e guarda o x em
 * keymap_pending(). No WIN o x vira uma tecla a mais no proximo giro do laco
 * (win_pend). Antes ele sumia aqui e reaparecia depois no prompt do DOS. */
static int win_pend, win_syn;
static int win_keychar(uint8_t sc) {
  int c = keymap_char(sc), p = keymap_pending();
  if (p) win_pend = p;
  return c;
}

static int cmd_key(struct wm_win* w, char ch) {
  struct cmd_con* c = (struct cmd_con*)w->st;
  if (!c || c->busy) return 0;
  c->view = 0; /* digitar volta para o prompt */
  if (ch == '\t') {
    cmd_tab(c);
    return 0;
  }
  c->hist = 0; /* editou a linha: as setas recomecam do mais recente */
  if (ch == '\b' || ch == 0x7f) {
    /* com algo marcado na linha, apaga a marcacao; senao o anterior (Del: o seguinte) */
    if (cmd_del_sel(c)) return 0;
    if (ch == 0x7f) {
      if (c->cur < c->inlen) {
        c->cur++;
        ch = '\b';
      } else {
        return 0;
      }
    }
    if (c->cur > 0) {
      int i;
      char* in = cmd_in(c);
      for (i = c->cur - 1; i < c->inlen; i++) in[i] = in[i + 1];
      c->inlen--;
      c->cur--;
    }
    return 0;
  }
  if (ch == '\n' || ch == '\r') return cmd_enter(w);
  /* ASCII e o CP850 de 0x80 em diante (ç é ã...): a fonte do WIN e CP850 */
  if ((unsigned char)ch >= 32 && (unsigned char)ch != 127) {
    cmd_del_sel(c);
    cmd_insert(c, &ch, 1);
  }
  return 0;
}

/* Onde cada coisa fica na janela do Command (desenho e mouse usam a mesma conta). */
struct cmd_geo {
  int ih, y0, x0, cell;
  int start;      /* primeira linha de line[] mostrada */
  int prompt_row; /* linha da tela com o prompt */
  int maxc;       /* colunas que cabem */
  int plen;       /* tamanho do prompt */
  int pr;         /* linhas da tela que o prompt + linha digitada ocupam */
  int poff;       /* primeira dessas linhas mostrada (linha maior que a janela) */
  int vis;        /* linhas que cabem */
};

static void cmd_geom(struct wm_win* w, struct cmd_con* c, int title_h, int scale,
                     struct cmd_geo* g) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int vis, tot, cr, inl, cur;
  g->ih = ch;
  g->y0 = w->y + title_h;
  g->x0 = w->x + 6;
  vis = (w->h - title_h) / ch;
  if (vis < 1) vis = 1;
  g->vis = vis;
  g->cell = FONT_W * scale;
  g->maxc = g->cell > 0 ? (w->w - 12) / g->cell : 40;
  if (g->maxc < 8) g->maxc = 8;
  if (g->maxc > CMD_COLS - 1) g->maxc = CMD_COLS - 1;
  g->plen = cmd_plen_of(c);
  /* Prompt + linha digitada quebram na largura da janela, como no DOS. O
   * cursor no fim de uma linha cheia ja fica no comeco da de baixo. */
  inl = c->busy ? 0 : c->inlen;
  cur = c->busy ? 0 : (c->cur < inl ? c->cur : inl);
  tot = (g->plen + inl) / g->maxc + 1;
  cr = (g->plen + cur) / g->maxc;
  g->poff = 0;
  g->pr = tot;
  if (tot > vis) {
    g->pr = vis;
    g->poff = cr - (vis - 1);
    if (g->poff < 0) g->poff = 0;
    if (g->poff > tot - vis) g->poff = tot - vis;
  }
  /* Nasce no topo. Desce com o texto. So fica no rodape quando a janela enche.
   * Rolado (view > 0), o prompt fica abaixo da janela (prompt_row >= vis). */
  if (c->n + g->pr <= vis) {
    c->view = 0;
    g->start = 0;
    g->prompt_row = c->n;
  } else {
    int maxv = c->n + g->pr - vis;
    if (c->view > maxv) c->view = maxv;
    if (c->view < 0) c->view = 0;
    g->start = c->n + g->pr - vis - c->view;
    g->prompt_row = vis - g->pr + c->view;
  }
}

/* Rola o texto do Command: dz > 0 desce (para o prompt), < 0 sobe. */
static void cmd_scroll(struct cmd_con* c, int dz) {
  if (!c || (c->tty && c->tty->on)) return;
  c->view -= dz;
  if (c->view < 0) c->view = 0;
  if (c->view > c->n) c->view = c->n; /* cmd_geom corta pelo tamanho da janela */
}

/* Linha virtual e coluna sob o ponto (mx, my). */
/* Letra de palavra para o duplo clique: letras, digitos, _ e acentos. */
static int word_ch(unsigned char ch) {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
         ch == '_' || ch >= 128;
}

/* Palavra em s[0..n) que contem k (ou termina em k): [*a, *b). 0 se nao ha. */
static int word_at(const char* s, int n, int k, int* a, int* b) {
  if (k > n) k = n;
  if (k >= n || !word_ch((unsigned char)s[k])) {
    if (k > 0 && word_ch((unsigned char)s[k - 1])) k--;
    else return 0;
  }
  *a = k;
  *b = k;
  while (*a > 0 && word_ch((unsigned char)s[*a - 1])) (*a)--;
  while (*b < n && word_ch((unsigned char)s[*b])) (*b)++;
  return 1;
}

/* Dois cliques na mesma janela, perto e em ate 450 ms. O terceiro clique
 * recomeca a contagem. */
static uint32_t dbl_t;
static int dbl_w = -1, dbl_x, dbl_y;

static int dbl_click(int win, int x, int y) {
  uint32_t now = (uint32_t)irq_ticks();
  int dx = x - dbl_x, dy = y - dbl_y;
  int hit = win == dbl_w && now - dbl_t < 450u && dx >= -4 && dx <= 4 && dy >= -4 && dy <= 4;
  dbl_t = now;
  dbl_w = hit ? -1 : win;
  dbl_x = x;
  dbl_y = y;
  return hit;
}

/* Duplo clique no Command: marca a palavra da linha r sob a coluna k. */
static void cmd_word(struct cmd_con* c, int r, int k) {
  char rowfix[CMD_TXT];
  int rmax;
  char* row = cmd_rowbuf(c, rowfix, &rmax);
  int len = cmd_row_text(c, r, row, rmax);
  int a, b;
  if (!word_at(row, len, k, &a, &b)) return;
  c->sel = 1;
  c->ar = c->br = r;
  c->ac = a;
  c->bc = b;
  if (r == c->n && !c->busy) {
    int plen = cmd_plen_of(c);
    if (b >= plen) c->cur = b - plen;
  }
}

static void cmd_hit(struct wm_win* w, struct cmd_con* c, int title_h, int scale, int mx, int my,
                    int* r, int* col) {
  struct cmd_geo g;
  int li, k;
  cmd_geom(w, c, title_h, scale, &g);
  li = my < g.y0 ? 0 : (my - g.y0) / g.ih;
  k = (mx - g.x0 + g.cell / 2) / (g.cell > 0 ? g.cell : 1);
  if (k < 0) k = 0;
  if (li >= g.prompt_row) {
    int sub = g.poff + li - g.prompt_row;
    if (sub > g.poff + g.pr - 1) sub = g.poff + g.pr - 1;
    if (k > g.maxc) k = g.maxc;
    *r = c->n;
    k += sub * g.maxc;
    if (k > g.plen + c->inlen) k = g.plen + c->inlen;
  } else {
    *r = g.start + li;
  }
  *col = k;
}

/* Como cmd_hit, mas a coluna e a da celula sob o mouse. */
static void cmd_hit_cell(struct wm_win* w, struct cmd_con* c, int title_h, int scale, int mx,
                         int my, int* r, int* col) {
  struct cmd_geo g;
  cmd_geom(w, c, title_h, scale, &g);
  cmd_hit(w, c, title_h, scale, mx - g.cell / 2, my, r, col);
}

/* Cores da VGA em modo texto. */
static const uint32_t tty_pal[16] = {
  0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
  0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF
};

static void tty_push(struct con_tty* y, int k);

/* A janela mudou de tamanho: a grade de quem perguntou k_textsize muda junto.
 * O que aparece de novo vem em branco; o programa redesenha com KEY_RESIZE. */
static void tty_fit_window(struct con_tty* y, int ncol, int nrow) {
  int r, k;
  if (ncol > TTY_MC) ncol = TTY_MC;
  if (nrow > TTY_MR) nrow = TTY_MR;
  if (ncol < 20) ncol = 20;
  if (nrow < 5) nrow = 5;
  y->wcols = ncol;
  y->wrows = nrow;
  if (!y->dyn || y->fit || (ncol == y->cols && nrow == y->rows)) return;
  for (r = 0; r < nrow; r++)
    for (k = (r < y->rows ? y->cols : 0); k < ncol; k++) TCELL(y, r, k) = 0x0720;
  y->cols = ncol;
  y->rows = nrow;
  if (y->r >= nrow) y->r = nrow - 1;
  if (y->c >= ncol) y->c = ncol - 1;
  tty_push(y, KEY_RESIZE);
}

/* Grade do programa. O bit 7 do atributo e fundo claro (sem piscar). */
static void tty_draw(struct wm_win* w, struct con_tty* y, int focus, int title_h, int scale) {
  int rows = glyph_rows();
  int cw = FONT_W * (scale < 1 ? 1 : scale);
  int chh = rows * (scale < 1 ? 1 : scale);
  int x0 = w->x + 6, y0 = w->y + title_h + 2;
  int ncol = (w->w - 12) / cw, nrow = (w->h - title_h - 4) / chh;
  int r, k, i, x;
  uint32_t pal[16];
  if (scale < 1) scale = 1;
  tty_fit_window(y, ncol, nrow);
  if (ncol > y->cols) ncol = y->cols;
  if (nrow > y->rows) nrow = y->rows;
  for (i = 0; i < 16; i++) pal[i] = gui_col(tty_pal[i]);
  fill_rect(w->x, w->y + title_h, w->w, w->h - title_h, pal[0]);
  for (r = 0; r < nrow; r++) {
    for (k = 0; k < ncol; k++) {
      uint16_t v = TCELL(y, r, k);
      unsigned char chr = (unsigned char)(v & 0xFF);
      uint32_t fg = pal[(v >> 8) & 15], bg = pal[(v >> 12) & 15];
      const uint8_t* g = y->font_on ? &y->font[chr * 16] : glyph16(chr);
      int px = x0 + k * cw, py = y0 + r * chh;
      for (i = 0; i < rows; i++) {
        uint8_t bits = g[i];
        if (scale == 1) {
          for (x = 0; x < FONT_W; x++)
            put_pixel(px + x, py + i, (bits & (uint8_t)(0x80 >> x)) ? fg : bg);
        } else {
          for (x = 0; x < FONT_W; x++)
            fill_rect(px + x * scale, py + i * scale, scale, scale,
                      (bits & (uint8_t)(0x80 >> x)) ? fg : bg);
        }
      }
    }
  }
  if (focus && !y->hide && y->r >= 0 && y->r < nrow && y->c >= 0 && y->c < ncol) {
    uint16_t v = TCELL(y, y->r, y->c);
    fill_rect(x0 + y->c * cw, y0 + y->r * chh + chh - 2 * scale, cw, 2 * scale,
              pal[(v >> 8) & 15] == pal[(v >> 12) & 15] ? pal[7] : pal[(v >> 8) & 15]);
  }
}

static void cmd_draw(struct wm_win* w, int focus, int title_h, int scale,
                     uint32_t col_white, uint32_t col_black) {
  struct cmd_con* c = (struct cmd_con*)w->st;
  struct cmd_geo g;
  char rowfix[CMD_TXT];
  char* row;
  int rmax;
  int r0 = 0, c0 = 0, r1 = 0, c1 = 0;
  int has;
  int li, k, last;
  const uint8_t* attr;
  if (c->tty && c->tty->on) {
    tty_draw(w, c->tty, focus, title_h, scale);
    return;
  }
  row = cmd_rowbuf(c, rowfix, &rmax);
  has = cmd_sel_span(c, &r0, &c0, &r1, &c1);
  cmd_geom(w, c, title_h, scale, &g);
  fill_rect(w->x, g.y0, w->w, w->h - title_h, col_black);
  {
    int s = ca_slot(c, 0);
    attr = s >= 0 ? CA.attr[s] : 0;   /* cores ANSI das linhas (ca_put) */
  }
  last = c->busy ? g.prompt_row - 1 : g.prompt_row + g.pr - 1;
  if (last > g.vis - 1) last = g.vis - 1;
  for (li = 0; li <= last; li++) {
    int r = li >= g.prompt_row ? c->n : g.start + li;
    /* o prompt + linha digitada ocupa g.pr linhas; base = 1o caractere desta */
    int base = li >= g.prompt_row ? (g.poff + li - g.prompt_row) * g.maxc : 0;
    int len, py = g.y0 + li * g.ih;
    if (r > c->n || (r == c->n && li < g.prompt_row)) break;
    len = cmd_row_text(c, r, row, rmax);
    for (k = 0; k < g.maxc; k++) {
      int src = base + k;
      int on = has && (r > r0 || (r == r0 && src >= c0)) && (r < r1 || (r == r1 && src < c1));
      int px = g.x0 + k * g.cell;
      char chr = src < len ? row[src] : ' ';
      uint32_t fg = col_white, bg = col_black;
      if (src >= len && !on) break;
      if (attr && r < c->n && src < CMD_COLS) {
        uint8_t a = attr[r * CMD_COLS + src];
        if (a) {
          fg = gui_col(tty_pal[a & 15]);
          if (a >> 4) bg = gui_col(tty_pal[a >> 4]);
        }
      }
      if (on) draw_char_scaled(px, py, chr, col_black, col_white, scale);
      else draw_char_scaled(px, py, chr, fg, bg, scale);
    }
    if (r == c->n && focus && (g.plen + c->cur) / g.maxc == g.poff + li - g.prompt_row) {
      int px = g.x0 + (g.plen + c->cur) % g.maxc * g.cell;
      fill_rect(px, py, g.cell > 0 ? g.cell : FONT_W, g.ih > 2 ? g.ih - 2 : g.ih, col_white);
      if (c->cur < c->inlen)
        draw_char_scaled(px, py, cmd_in(c)[c->cur], col_black, col_white, scale);
    }
  }
}

static int path_is_command(const char* path) {
  const char* b = path;
  const char* p;
  const char* want = "command.exe";
  int i;
  if (!path) return 0;
  for (p = path; *p; p++)
    if (*p == '\\' || *p == '/') b = p + 1;
  for (i = 0; want[i]; i++) {
    char c = b[i];
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    if (c != want[i]) return 0;
  }
  return b[i] == '\0';
}

static int wm_alloc(struct wm_win* wins);
static int wm_count_kind(struct wm_win* wins, int kind);
static void wm_clamp_rect(int* x, int* y, int* w, int* h, int big);

static int wm_open_command(struct wm_win* wins, int* focus, int big) {
  int i = wm_alloc(wins);
  int n;
  struct cmd_con* c;
  if (i < 0) return -1;
  c = (struct cmd_con*)kmalloc(sizeof(struct cmd_con));
  if (!c) return -1;
  c->inbig = 0; /* kmalloc nao zera: cons_wipe soltaria lixo */
  cons_wipe(c);
  /* Comeca nas pastas em uso (as do desktop) ou nas de quem pediu o Command
   * (COMMAND digitado num Command, launch_drv_note). Antes, as dos Commands
   * que ja fecharam saem; a deste endereco, se havia, e de um Command velho. */
  cmd_drv_sweep(wins, WM_MAX);
  {
    struct drives_state* s = cmd_drv(c);
    if (s) launch_drv_take(s);
  }
  cmd_push(c, "SO DOS Command");
  cmd_push(c, "Mesmos comandos do DOS. HELP lista.");
  n = wm_count_kind(wins, WM_KIND_CMD);
  wins[i].used = 1;
  wins[i].kind = WM_KIND_CMD;
  wins[i].st = (struct app_state*)c;
  wins[i].x = (big ? gfx_sx(70) : 12) + n * (big ? gfx_sx(28) : 12);
  wins[i].y = (big ? gfx_sy(36) : 8) + n * (big ? gfx_sy(24) : 10);
  /* metade da largura do monitor onde abre (com dois monitores, de um so) */
  {
    int mx0, mw;
    gfx_tela_de(wins[i].x, &mx0, &mw);
    wins[i].w = big ? mw / 2 : 280;
  }
  wins[i].h = big ? gfx_sy(340) : 150;
  wm_clamp_rect(&wins[i].x, &wins[i].y, &wins[i].w, &wins[i].h, big);
  wm_copy_str(wins[i].title, (int)sizeof(wins[i].title), "Command");
  wm_raise(&wins[i]);
  *focus = i;
  return i;
}

static void title_max_btn(int x, int y, int s, int maxed);
static void title_min_btn(int x, int y, int s);
static int wm_is_max(struct wm_win* w);
/* X e maximizar ficam TB_PAD pixels longe da borda direita: o canto de cima
 * a direita fica livre para redimensionar. */
#define TB_PAD 10

/* ---- redimensionar por qualquer canto ---------------------------------- */
#define RS_L 1
#define RS_R 2
#define RS_T 4
#define RS_B 8
static int rs_code, rs_mx0, rs_my0, rs_x0, rs_y0, rs_w0, rs_h0;

/* Canto (RS_L|RS_T, ...) sob o rato, ou 0. k = tamanho da zona do canto. */
static int win_corner(int mx, int my, int x, int y, int w, int h, int k) {
  int c = 0;
  if (mx < x || my < y || mx >= x + w || my >= y + h) return 0;
  if (mx < x + k) c |= RS_L;
  else if (mx >= x + w - k) c |= RS_R;
  if (my < y + k) c |= RS_T;
  else if (my >= y + h - k) c |= RS_B;
  /* so cantos: precisa de um lado horizontal e um vertical */
  if (!(c & (RS_L | RS_R)) || !(c & (RS_T | RS_B))) return 0;
  return c;
}

static void rs_begin(int code, int mx, int my, int x, int y, int w, int h) {
  rs_code = code;
  rs_mx0 = mx;
  rs_my0 = my;
  rs_x0 = x;
  rs_y0 = y;
  rs_w0 = w;
  rs_h0 = h;
}

/* Novo retangulo: o canto agarrado segue o rato, o oposto fica parado. */
static void rs_apply(int mx, int my, int min_w, int min_h, int max_x, int max_y,
                     int* x, int* y, int* w, int* h) {
  int dx = mx - rs_mx0, dy = my - rs_my0;
  int x0 = rs_x0, y0 = rs_y0, x1 = rs_x0 + rs_w0, y1 = rs_y0 + rs_h0;
  if (rs_code & RS_L) {
    x0 += dx;
    if (x0 > x1 - min_w) x0 = x1 - min_w;
    if (x0 < 0) x0 = 0;
  }
  if (rs_code & RS_R) {
    x1 += dx;
    if (x1 < x0 + min_w) x1 = x0 + min_w;
    if (x1 > max_x) x1 = max_x;
  }
  if (rs_code & RS_T) {
    y0 += dy;
    if (y0 > y1 - min_h) y0 = y1 - min_h;
    if (y0 < 0) y0 = 0;
  }
  if (rs_code & RS_B) {
    y1 += dy;
    if (y1 < y0 + min_h) y1 = y0 + min_h;
    if (y1 > max_y) y1 = max_y;
  }
  *x = x0;
  *y = y0;
  *w = x1 - x0;
  *h = y1 - y0;
}

/* Gerenciador: tela principal com o basico do PC (versao do SODOS, build,
 * processador, memoria, video, temperatura, tempo ligado), para identificar
 * de relance qual kernel esta rodando e em que maquina. */
const char* version_boot_note(void); /* kernel/version.c */
int sodos_build(void);                /* kernel/version.c */
#define MGR_LINES 12  /* linhas que mgr_draw_info desenha (altura da janela) */

static char mgr_cpu_name[49];
static struct k_hwstat mgr_hw;
static int mgr_hw_ok = -2;      /* -2 nunca leu; 0 ok; -1 sem historico ainda */
static uint32_t mgr_hw_ms;

static void mgr_cat(char* d, int max, const char* s) {
  int n = 0;
  while (d[n]) n++;
  while (*s && n < max - 1) d[n++] = *s++;
  d[n] = 0;
}

static void mgr_cat_u(char* d, int max, uint32_t v) {
  char t[12];
  int n = 0;
  do {
    t[n++] = (char)('0' + v % 10u);
    v /= 10u;
  } while (v && n < 11);
  {
    char r[12];
    int i;
    for (i = 0; i < n; i++) r[i] = t[n - 1 - i];
    r[n] = 0;
    mgr_cat(d, max, r);
  }
}

/* Nome do processador pelo CPUID (0x80000002..4), sem os espacos da frente. */
static const char* mgr_cpu(void) {
  if (!mgr_cpu_name[0]) {
    uint32_t a, b, c, d, r[12], i;
    const char* s;
    int k = 0;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000u), "c"(0));
    if (a < 0x80000004u) {
      mgr_cat(mgr_cpu_name, (int)sizeof mgr_cpu_name, "(CPUID sem nome)");
      return mgr_cpu_name;
    }
    for (i = 0; i < 3; i++)
      __asm__ volatile("cpuid"
                       : "=a"(r[i * 4]), "=b"(r[i * 4 + 1]), "=c"(r[i * 4 + 2]), "=d"(r[i * 4 + 3])
                       : "a"(0x80000002u + i), "c"(0));
    s = (const char*)r;
    while (*s == ' ') s++;
    while (s < (const char*)r + 48 && *s && k < 48) {
      if (*s == ' ' && k && mgr_cpu_name[k - 1] == ' ') { s++; continue; }
      mgr_cpu_name[k++] = *s++;
    }
    while (k && mgr_cpu_name[k - 1] == ' ') k--;
    mgr_cpu_name[k] = 0;
  }
  return mgr_cpu_name;
}

/* "Rotulo: valor", cortado na largura da janela. */
static void mgr_row(struct wm_win* w, int y, int scale, const char* label, const char* val,
                    uint32_t fg, uint32_t bg) {
  char b[128];
  int max = (w->w - 16) / (FONT_W * scale);
  b[0] = 0;
  mgr_cat(b, (int)sizeof b, label);
  {
    /* alinha os valores numa coluna (rotulos com ate 12 letras) */
    int n = 0;
    while (b[n]) n++;
    while (n < 13) b[n++] = ' ';
    b[n] = 0;
  }
  mgr_cat(b, (int)sizeof b, val);
  if (max < 1) return;
  if (max < (int)sizeof b) b[max] = 0;
  draw_string_scaled(w->x + 8, y, b, fg, bg, scale);
}

/* Menu "Arquivo" do Gerenciador: a barra fica logo abaixo do titulo; o menu
 * aberto e desenhado pelo laco do WIN por cima de tudo, como o "File" do Bloco
 * de notas embutido. */
#define MGR_MENU_N 3
static const char* const mgr_menu_item[MGR_MENU_N] = {"Gerenciador de programas",
                                                      "Analisador de arena baixa", "Fechar"};
static int mgr_menu;            /* 1 = menu aberto */
static int mgr_menu_hot = -1;   /* linha sob o mouse */

static void mgr_bar_rect(struct wm_win* w, int title_h, int scale, int* x, int* y, int* bw,
                         int* bh) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  *x = w->x + 4;
  *y = w->y + title_h;
  *bw = 7 * FONT_W * scale + 12;
  *bh = note_menubar_h(ch);
}

static void mgr_menu_rect(struct wm_win* w, int title_h, int scale, int* x, int* y, int* mw,
                          int* mh, int* item_h) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  *item_h = ch + (scale > 1 ? 8 : 4);
  *x = w->x + 4;
  *y = w->y + title_h + note_menubar_h(ch);
  *mw = 25 * FONT_W * scale + 28 + (ui_th.icons ? *item_h * 6 / 10 + 10 : 0);
  *mh = MGR_MENU_N * (*item_h) + 4;
  if (*x + *mw > (int)gfx_w - 2) *x = (int)gfx_w - 2 - *mw;
  if (*y + *mh > (int)gfx_h - 2) *y = (int)gfx_h - 2 - *mh;
  if (*x < 2) *x = 2;
}

/* Linha do menu sob (px,py), ou -1. */
static int mgr_menu_hit(struct wm_win* w, int title_h, int scale, int px, int py) {
  int x, y, mw, mh, ih, it;
  mgr_menu_rect(w, title_h, scale, &x, &y, &mw, &mh, &ih);
  if (!wm_pt(px, py, x, y + 2, mw, MGR_MENU_N * ih)) return -1;
  it = (py - (y + 2)) / ih;
  return it < MGR_MENU_N ? it : -1;
}

static void mgr_draw_info(struct wm_win* w, int title_h, int scale, uint32_t fg, uint32_t bg) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int lh = ch + 2 * scale;
  int y = w->y + title_h + 8;
  int n = smp_cpu_count(), on = 0, busy = 0, i;
  uint32_t now = net_ms();
  char b[96];
  struct k_cpu_stat st;
  for (i = 0; i < n; i++)
    if (smp_cpu_stat(i, &st) == 0 && st.online) {
      on++;
      if (st.state) busy++;
    }
  /* sensores e memoria: no maximo uma leitura por segundo */
  if (mgr_hw_ok == -2 || now - mgr_hw_ms >= 1000u) {
    mgr_hw_ok = thermal_stat(&mgr_hw);
    mgr_hw_ms = now;
  }

  draw_string_scaled(w->x + 8, y, sodos_version(), fg, bg, scale);
  y += lh;
  if (version_boot_note()[0]) draw_string_scaled(w->x + 8, y, version_boot_note(), fg, bg, scale);
  y += lh + 4 * scale;

  b[0] = 0;
  mgr_cat(b, (int)sizeof b, "build ");
  mgr_cat_u(b, (int)sizeof b, (uint32_t)sodos_build());
  mgr_row(w, y, scale, "Kernel:", b, fg, bg);
  y += lh;
  mgr_row(w, y, scale, "Processador:", mgr_cpu(), fg, bg);
  y += lh;

  b[0] = 0;
  mgr_cat_u(b, (int)sizeof b, (uint32_t)on);
  mgr_cat(b, (int)sizeof b, "/");
  mgr_cat_u(b, (int)sizeof b, (uint32_t)n);
  mgr_cat(b, (int)sizeof b, " online, ");
  mgr_cat_u(b, (int)sizeof b, (uint32_t)busy);
  mgr_cat(b, (int)sizeof b, " ativas");
  if (mgr_hw_ok == 0) {
    mgr_cat(b, (int)sizeof b, ", carga ");
    mgr_cat_u(b, (int)sizeof b, (uint32_t)(mgr_hw.load_pct < 0 ? 0 : mgr_hw.load_pct));
    mgr_cat(b, (int)sizeof b, "%");
  }
  mgr_row(w, y, scale, "CPUs:", b, fg, bg);
  y += lh;

  b[0] = 0;
  if (mgr_hw_ok != -2 && mgr_hw.mem_total_mb) {
    mgr_cat_u(b, (int)sizeof b, mgr_hw.mem_total_mb);
    mgr_cat(b, (int)sizeof b, " MB, livre ");
    mgr_cat_u(b, (int)sizeof b, mgr_hw.mem_free_mb);
    mgr_cat(b, (int)sizeof b, " MB");
  } else {
    mgr_cat(b, (int)sizeof b, "(sem leitura)");
  }
  mgr_row(w, y, scale, "Memoria:", b, fg, bg);
  y += lh;

  b[0] = 0;
  mgr_cat_u(b, (int)sizeof b, gfx_w);
  mgr_cat(b, (int)sizeof b, "x");
  mgr_cat_u(b, (int)sizeof b, gfx_h);
  if (gfx_wide && gfx_wide_x2) {
    mgr_cat(b, (int)sizeof b, " (2 monitores: ");
    mgr_cat_u(b, (int)sizeof b, gfx_wide_x2);
    mgr_cat(b, (int)sizeof b, " + ");
    mgr_cat_u(b, (int)sizeof b, gfx_w - gfx_wide_x2);
    mgr_cat(b, (int)sizeof b, ")");
  }
  mgr_row(w, y, scale, "Video:", b, fg, bg);
  y += lh;

  b[0] = 0;
  if (mgr_hw_ok != -2 && mgr_hw.gpu_n > 0) {
    for (i = 0; i < mgr_hw.gpu_n && i < HW_GPUS; i++) {
      char nm[17];
      int j;
      for (j = 0; j < 16 && mgr_hw.gpu_name[i][j]; j++) nm[j] = mgr_hw.gpu_name[i][j];
      nm[j] = 0;
      if (i) mgr_cat(b, (int)sizeof b, ", ");
      mgr_cat(b, (int)sizeof b, nm[0] ? nm : "?");
    }
  } else {
    mgr_cat(b, (int)sizeof b, gfx_bochs ? "Bochs/QEMU (VBE)" : "framebuffer do boot");
  }
  mgr_row(w, y, scale, "Placa video:", b, fg, bg);
  y += lh;

  b[0] = 0;
  if (mgr_hw_ok != -2 && mgr_hw.sensor && mgr_hw.cpu_c != HW_NONE) {
    mgr_cat(b, (int)sizeof b, "CPU ");
    mgr_cat_u(b, (int)sizeof b, (uint32_t)(mgr_hw.cpu_c < 0 ? 0 : mgr_hw.cpu_c));
    mgr_cat(b, (int)sizeof b, " C");
    if (mgr_hw.ssd_c != HW_NONE) {
      mgr_cat(b, (int)sizeof b, ", SSD ");
      mgr_cat_u(b, (int)sizeof b, (uint32_t)(mgr_hw.ssd_c < 0 ? 0 : mgr_hw.ssd_c));
      mgr_cat(b, (int)sizeof b, " C");
    }
  } else {
    mgr_cat(b, (int)sizeof b, "(sem sensor)");
  }
  mgr_row(w, y, scale, "Temperatura:", b, fg, bg);
  y += lh;

  {
    uint32_t s = now / 1000u, d = s / 86400u;
    b[0] = 0;
    if (d) {
      mgr_cat_u(b, (int)sizeof b, d);
      mgr_cat(b, (int)sizeof b, "d ");
    }
    mgr_cat_u(b, (int)sizeof b, s / 3600u % 24u);
    mgr_cat(b, (int)sizeof b, "h ");
    mgr_cat_u(b, (int)sizeof b, s / 60u % 60u);
    mgr_cat(b, (int)sizeof b, "min");
  }
  mgr_row(w, y, scale, "Ligado ha:", b, fg, bg);
  y += lh + 4 * scale;

  draw_string_scaled(w->x + 8, y, "Arraste a barra. Canto = tamanho.", fg, bg, scale);
  y += lh;
  draw_string_scaled(w->x + 8, y, "X fecha. Iniciar: Bloco de notas.", fg, bg, scale);
}

static void wm_draw_inner(struct wm_win* w, int focus, int title_h, int scale,
                          uint32_t col_win, uint32_t col_title, uint32_t col_white,
                          uint32_t col_black, uint32_t col_btn, uint32_t col_inactive) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int close_s = title_h - 4;
  int close_x = w->x + w->w - close_s - TB_PAD;
  uint32_t tc = focus ? col_title : col_inactive;
  int ty = w->y + (title_h - ch) / 2;
  /* barra de titulo de vidro, cantos de cima arredondados; nos cantos aparece
     o que esta atras da janela. Tela cheia (F11): o titulo fica acima da
     tela e nao e desenhado. */
  int sem_titulo = w->y + title_h <= 0;
  if (!sem_titulo) glass_title_frame(w->x, w->y, w->w, w->h, title_h, focus, wm_is_max(w));
  fill_rect(w->x, w->y + title_h, w->w, w->h - title_h, col_win);
  if (sem_titulo)
    ;
  else if (wf_on())
    wf_text(w->x + 12, w->y + (title_h - wfont_height()) / 2, w->title, gui_col(UI_TTEXT),
            close_x - 2 * close_s - 14);
  else
    draw_text_t(w->x + 12, ty, w->title, gui_col(UI_TTEXT), scale);
  if (!sem_titulo) {
    fill_round(close_x, w->y + 3, close_s, close_s, ui_th.modern ? close_s / 2 : 5,
               gui_col(ui_th.close));
    draw_text_t(close_x + (close_s > FONT_W * scale ? (close_s - FONT_W * scale) / 2 : 0),
                ty, "x", gui_col(ui_th.modern ? 0xFFFFFFu : UI_TEXT), scale);
    title_max_btn(close_x - close_s - 4, w->y + 3, close_s, wm_is_max(w));
    title_min_btn(close_x - 2 * close_s - 8, w->y + 3, close_s);
  }
  fill_rect(w->x + w->w - 12, w->y + w->h - 12, 10, 10, col_black);
  fill_rect(w->x + w->w - 11, w->y + w->h - 11, 8, 8, col_btn);
  if (w->kind == WM_KIND_NOTE) {
    int mb_h = note_menubar_h(ch);
    int fw = note_file_w(scale);
    uint32_t file_bg = note_file_menu ? col_title : col_win;
    uint32_t file_fg = note_file_menu ? col_white : col_black;
    fill_rect(w->x, w->y + title_h, w->w, mb_h, col_win);
    fill_rect(w->x + 4, w->y + title_h + 1, fw, mb_h - 2, file_bg);
    draw_string_scaled(w->x + 8, w->y + title_h + 2, "File", file_fg, file_bg, scale);
    draw_note_text(w, title_h + mb_h, col_black, col_win, scale);
  } else if ((w->kind == WM_KIND_APP || w->kind == WM_KIND_RUN) && w->st) {
    int ih = ch;
    int y0 = w->y + title_h + 2;
    int vis = app_vis_lines(w, title_h, ch);
    int li;
    int top;
    struct app_state* st = w->st;
    app_scroll_by(st, vis, 0);
    top = st->view;
    if (vis > st->nlines - top) vis = st->nlines - top;
    if (vis < 0) vis = 0;
    for (li = 0; li < vis; li++) {
      int src = top + li;
      int ry = y0 + li * ih;
      if (w->kind == WM_KIND_APP && src == st->sel) {
        fill_rect(w->x + 4, ry, w->w - 8, ih, col_title);
        draw_string_scaled(w->x + 8, ry + 1, st->lines[src], col_white, col_title, scale);
      } else {
        draw_string_scaled(w->x + 8, ry + 1, st->lines[src], col_black, col_win, scale);
      }
    }
    draw_string_scaled(w->x + 6, w->y + w->h - ch - 2, st->status, col_black, col_win, scale);
  } else if (w->kind == WM_KIND_CMD && w->st) {
    cmd_draw(w, focus, title_h, scale, col_white, col_black);
  } else if (w->kind == WM_KIND_DISP) {
    disp_draw(w, title_h, scale, disp_hot, col_win, col_title, col_white, col_black);
  } else if (w->kind == WM_KIND_FONT) {
    font_draw(w, title_h, scale, col_win, col_title, col_white, col_black);
  } else if (w->kind == WM_KIND_MGR) {
    int mbx, mby, mbw, mbh;
    uint32_t mbg = mgr_menu ? gui_col(UI_HOT) : col_win;
    mgr_bar_rect(w, title_h, scale, &mbx, &mby, &mbw, &mbh);
    fill_rect(mbx, mby + 1, mbw, mbh - 2, mbg);
    draw_string_scaled(mbx + 6, mby + 2, "Arquivo", mgr_menu ? gui_col(UI_HOT_TEXT) : col_black, mbg,
                       scale);
    fill_rect(w->x, mby + mbh - 1, w->w, 1, gui_col(UI_DIM));
    mgr_draw_info(w, title_h + mbh, scale, col_black, col_win);
  } else {
    mgr_draw_info(w, title_h, scale, col_black, col_win);
  }
}

static void wm_draw_window(struct wm_win* w, int focus, int title_h, int scale,
                           uint32_t col_win, uint32_t col_title, uint32_t col_white,
                           uint32_t col_black, uint32_t col_btn, uint32_t col_inactive) {
  wm_draw_inner(w, focus, title_h, scale, col_win, col_title, col_white, col_black, col_btn,
                col_inactive);
  if (w->y + title_h > 0) glass_outline(w->x, w->y, w->w, w->h, title_h, wm_is_max(w));
}

static int disp_row_h(int scale) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  return ch + (scale > 1 ? 4 : 2);
}

#define DISP_N (GFX_MODE_N + 1)

static int disp_vis_rows(struct wm_win* w, int title_h, int scale) {
  int ih = disp_row_h(scale);
  int vis = (w->h - title_h - 12) / ih;
  if (vis < 1) vis = 1;
  if (vis > DISP_N) vis = DISP_N;
  return vis;
}

static void disp_scroll_by(struct wm_win* w, int title_h, int scale, int dz) {
  int vis = disp_vis_rows(w, title_h, scale);
  int max = DISP_N - vis;
  if (max < 0) max = 0;
  disp_scroll += dz;
  if (disp_scroll < 0) disp_scroll = 0;
  if (disp_scroll > max) disp_scroll = max;
}

/* Lista de resolucoes da janela Configuracoes de tela. */
static void disp_draw(struct wm_win* w, int title_h, int scale, int hot,
                      uint32_t col_win, uint32_t col_title, uint32_t col_white, uint32_t col_black) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int ih = disp_row_h(scale);
  int mi;
  int row = 0;
  int y0 = w->y + title_h + 4;
  int y1 = w->y + w->h - 4;
  disp_scroll_by(w, title_h, scale, 0);
  for (mi = disp_scroll; mi < DISP_N; mi++) {
    int mode = mi - 1;
    int ry = y0 + row * ih;
    int on = mi == 0 ? gfx_mode_sel < 0
                     : ((uint32_t)gfx_w == gfx_mode_w[mode] && (uint32_t)gfx_h == gfx_mode_h[mode]);
    int hi = (mi == hot);
    uint32_t bg = hi ? col_title : col_win;
    uint32_t fg = hi ? col_white : col_black;
    const char* name = mi == 0 ? "Padrao" : gfx_mode_name[mode];
    if (ry + ih > y1) break;
    fill_rect(w->x + 4, ry, w->w - 8, ih, bg);
    draw_string_scaled(w->x + 10, ry + (ih - ch) / 2, name, fg, bg, scale);
    if (on)
      draw_string_scaled(w->x + w->w - FONT_W * scale - 12, ry + (ih - ch) / 2,
                         "*", fg, bg, scale);
    row++;
  }
}

static int wm_find_kind(struct wm_win* wins, int kind) {
  int i;
  for (i = 0; i < WM_MAX; i++)
    if (wins[i].used && wins[i].kind == kind) return i;
  return -1;
}

static int wm_alloc(struct wm_win* wins) {
  int i;
  for (i = 0; i < WM_MAX; i++)
    if (!wins[i].used) {
      /* vaga de uma janela RUN que fechou sem passar pelo laco do auto_close:
       * a marca velha fecharia a janela nova no proximo programa que acabar */
      wins[i].auto_close = 0;
      wins[i].min = 0;
      *av_jan(i) = (uint8_t)av_at;
      return i;
    }
  serial_puts("[visual] janelas do WIN: as " WM_MAX_TXT " estao em uso; a nova nao abriu\n");
  return -1;
}

static int gfx_bar_h(int big) {
  int scale = big ? 2 : 1;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  return ch + (big ? 8 : 2);
}

/* Mantem a janela dentro da resolucao escolhida (640x480 ate 1024x768). */
static void wm_clamp_rect(int* x, int* y, int* w, int* h, int big) {
  int limit_h = (int)gfx_h - gfx_bar_h(big) - 4;
  /* tela estendida: no maximo a largura de uma tela */
  int limit_w = (gfx_wide ? (int)gfx_wide_x2 : (int)gfx_w) - 8;
  if (limit_w < 40) limit_w = (int)gfx_w;
  if (limit_h < 40) limit_h = (int)gfx_h;
  if (*w > limit_w) *w = limit_w;
  if (*h > limit_h) *h = limit_h;
  if (*w < 40) *w = limit_w < 40 ? limit_w : 40;
  if (*h < 40) *h = limit_h < 40 ? limit_h : 40;
  if (*x < 0) *x = 0;
  if (*y < 0) *y = 0;
  if (*x + *w > (int)gfx_w) *x = (int)gfx_w - *w;
  if (*y + *h > limit_h) *y = limit_h - *h;
  if (*x < 0) *x = 0;
  if (*y < 0) *y = 0;
}

/* Bloco de notas do proprio WIN (sem o NOTEPAD.EXE no disco). */
static void wm_open_note_win(struct wm_win* wins, int* focus, int big) {
  int i = wm_find_kind(wins, WM_KIND_NOTE);
  if (i < 0) i = wm_alloc(wins);
  if (i < 0) return;
  if (!wins[i].used) {
    wins[i].used = 1;
    wins[i].kind = WM_KIND_NOTE;
    wins[i].x = big ? gfx_sx(160) : 20;
    wins[i].y = big ? gfx_sy(70) : 6;
    wins[i].w = big ? gfx_sx(620) : 260;
    wins[i].h = big ? gfx_sy(400) : 130;
    wm_clamp_rect(&wins[i].x, &wins[i].y, &wins[i].w, &wins[i].h, big);
    note_load("C:\\readme.txt");
    note_set_title(&wins[i]);
    note_file_menu = 0;
    note_dlg = 0;
  }
  wm_raise(&wins[i]);
  *focus = i;
}

static void wm_open_notepad_file(struct wm_win* wins, int* focus, int big, const char* file);
/* Iniciar > Bloco de notas, icone fixo, barra de tarefas: o NOTEPAD.EXE vazio. */
static void wm_open_notepad(struct wm_win* wins, int* focus, int big) {
  wm_open_notepad_file(wins, focus, big, 0);
}

static int wm_count_kind(struct wm_win* wins, int kind) {
  int i;
  int n = 0;
  for (i = 0; i < WM_MAX; i++)
    if (wins[i].used && wins[i].kind == kind) n++;
  return n;
}

static void wm_place(struct wm_win* w, struct wm_win* wins, int big, int kind) {
  int n = wm_count_kind(wins, kind);
  w->x = (big ? gfx_sx(28) : 4) + (n % 4) * (big ? gfx_sx(26) : 12);
  w->y = (big ? gfx_sy(28) : 2) + (n % 4) * (big ? gfx_sy(22) : 8);
  w->w = big ? gfx_sx(420) : 300;
  w->h = big ? gfx_sy(460) : 170;
  wm_clamp_rect(&w->x, &w->y, &w->w, &w->h, big);
}

static void run_scroll(struct app_state* st) {
  int r;
  int c;
  for (r = 1; r < APP_LINES; r++)
    for (c = 0; c < APP_COLS; c++) st->lines[r - 1][c] = st->lines[r][c];
  st->lines[APP_LINES - 1][0] = '\0';
  run_row = APP_LINES - 1;
}

static void run_add(char ch) {
  struct app_state* st = run_out;
  if (!st) return;
  if (in_task()) win_api_dirty = 1;
  if (ch == '\r') return;
  if (ch == '\b') {
    if (run_col > 0) st->lines[run_row][--run_col] = '\0';
    return;
  }
  if (ch == '\n' || run_col >= APP_COLS - 1) {
    st->lines[run_row][run_col] = '\0';
    st->nlines = run_row + 1;
    run_row++;
    run_col = 0;
    if (run_row >= APP_LINES) run_scroll(st);
    st->lines[run_row][0] = '\0';
    if (ch == '\n') return;
  }
  st->lines[run_row][run_col++] = ch;
  st->lines[run_row][run_col] = '\0';
  st->nlines = run_row + 1;
}

static void run_puts(const char* s) {
  if (!s) return;
  while (*s) run_add(*s++);
}

static void wm_slot_copy(uint8_t* dst, const uint8_t* src) {
  uint32_t i;
  for (i = 0; i < PROG_SLOT_N; i++) dst[i] = src[i];
}

/* Janela de saida para um programa; -1 se nao deu. */
static int wm_new_run_window(struct wm_win* wins, int big, const char* path,
                             struct wm_win* owner) {
  const char* base;
  const char* p;
  int i = wm_alloc(wins);
  if (i < 0) {
    app_status_set("sem janela");
    return -1;
  }
  wins[i].st = (struct app_state*)kmalloc(sizeof(struct app_state));
  if (!wins[i].st) {
    app_status_set("sem memoria");
    return -1;
  }
  app_zero(wins[i].st);
  wins[i].kind = WM_KIND_RUN;
  {
    int nrun = wm_count_kind(wins, WM_KIND_RUN);
    wins[i].x = (owner && owner->used ? owner->x : (big ? gfx_sx(40) : 8)) + nrun * (big ? gfx_sx(18) : 8);
    wins[i].y = (owner && owner->used ? owner->y : (big ? gfx_sy(40) : 8)) + nrun * (big ? gfx_sy(16) : 8);
  }
  wins[i].w = big ? gfx_sx(420) : 280;
  wins[i].h = big ? gfx_sy(300) : 120;
  wm_clamp_rect(&wins[i].x, &wins[i].y, &wins[i].w, &wins[i].h, big);
  wins[i].used = 1;
  wins[i].auto_close = 0;
  base = path;
  for (p = path; *p; p++)
    if (*p == '\\' || *p == ':') base = p + 1;
  app_copy(wins[i].title, (int)sizeof(wins[i].title), base);
  wm_raise(&wins[i]);
  run_out = wins[i].st;
  run_row = 0;
  run_col = 0;
  wins[i].st->lines[0][0] = '\0';
  return i;
}

static void wm_run_status(struct wm_win* w, int rc) {
  char num[16];
  char msg[40];
  int k = 0;
  int j = 0;
  if (rc <= MOD_ERR_NOTFOUND && rc >= MOD_ERR_DEPTH) {
    app_copy(w->st->status, (int)sizeof(w->st->status), mod_last_error());
    return;
  }
  if (rc == 0) {   /* terminou bem: a janela some sozinha */
    w->auto_close = 1;
    run_close_pending = 1;
    win_api_dirty = 1;
  }
  app_copy(msg, (int)sizeof(msg), "retornou ");
  int32_to_string(rc, num, (int)sizeof(num));
  while (msg[k]) k++;
  while (num[j] && k < (int)sizeof(msg) - 1) msg[k++] = num[j++];
  msg[k] = '\0';
  app_copy(w->st->status, (int)sizeof(w->st->status), msg);
}

/* ---------- janelas canvas (k_gui_*) ----------
 * Varios .EXE (navegador, fontes avancadas, ...) ficam abertos juntos.
 * Cada um tem o seu retangulo e a sua fila. Quem espera tecla ou rede
 * devolve o turno ao desktop; um clique traz essa janela para a frente. */
/* Janelas de programa (gui_open). Eram 16: com NOTEPADs, BROWSERs, o Firefox,
 * os paineis e as janelas do WINE acabavam, e o programa seguinte saia sem
 * janela (02/12/2026). Cada vaga tem ~1,2 KB (filas de eventos); a imagem da
 * janela so e alocada quando ela abre. */
#define GUI_MAX 64
#define GUI_MAX_TXT "64"
static void cons_puts(const char* s);
#define GUI_Q 64   /* com entrada crua cada tecla sao 2+ bytes */
#define TASK_MAX 4096 /* Claude (WINE): Electron + claude-code abrem 17+ processos em paralelo */
/* Tarefas: a tabela, a pilha, a tela de texto e o SSE/AVX salvo saem da arena
 * alta (umalloc_top). A do kernel (kmalloc) tem so 2 MB e acabava com ~20
 * programas abertos ("Sem vaga para outro programa", 2026-11-22). As voltas
 * pela tabela vao so ate task_n (a maior vaga ja usada + 1). */
static int task_n;
#define task_mem(n) umalloc_top((uint32_t)(n))
#define task_free(p) ufree(p)
#define TASK_STACK (48 * 1024)
#define TASK_ARGC 16      /* cabem em args sem alocar */
#define TASK_ARGBUF 192
#define TASK_ARGV_MAX 31  /* o loader passa ate 31 (pack_user_argv) */
#define WAKE_NONE  0
#define WAKE_BUSY  1
#define WAKE_POLL  2
#define WAKE_BLOCK 3
#define WAKE_DEAD  4
/* Esperando *wait_addr mudar (futex do mundo) ou o prazo vencer: nao pede
 * CPU, o laco do WIN pode fazer hlt (gui_coop_wait). */
#define WAKE_WAIT  5

struct gui_win {
  int open;
  int z;
  int ox, oy;
  int title_h;
  int scale;
  int cw, ch;
  uint32_t* pix;
  char title[64];
  int prev_left;
  int pkt_idx;
  uint8_t pkt[3];
  int shift, e0;
  int qn, qr;
  int qt[GUI_Q], qx[GUI_Q], qy[GUI_Q], qk[GUI_Q];
  int ask_close;
  int drag;
  int drag_ox, drag_oy;
  int raw;      /* k_gui_raw: scancodes e movimento crus (emuladores) */
  int raw_btn;  /* botoes apertados dentro da janela (captura do arrasto) */
  int clip;     /* k_gui_clip: o programa trata Ctrl+V (recebe 22) */
  int maxed;    /* maximizada pelo botao/duplo clique no titulo */
  int panel;    /* k_gui_panel: sem titulo nem moldura (WINTAB) */
  uint32_t pid; /* programa que abriu: as threads dele pintam aqui (gui_thread_enter) */
  /* Campos novos so no fim: o TROCA nao percebe struct com layout mudado
   * (docs/TROCA.md); aqui min ocupa o enchimento do fim e o sizeof fica. */
  int min;      /* minimizada (como em wm_win: 1 = botao "_", 2 = mostrar desktop) */
  /* k_gui_transp: o byte alto de cada pixel e a transparencia (0 opaco, 255
   * invisivel); a janela se mistura com o que esta atras e o clique num
   * pixel invisivel passa para tras (WINMENU sobre os icones do desktop). */
  int transp;
  /* k_gui_transp bit 2: antes de desenhar esta janela o quadro inteiro (o
   * que esta atras dela) vira preto e branco; ela e a barra ficam coloridas. */
  int cinza;
  /* k_gui_menu: painel de menu (o da bandeja do WINE); um clique fora dele
   * manda GUI_EV_FORA uma vez, e o programa fecha o menu */
  int menu;
  /* k_gui_win_open_ex / k_gui_win_estilo: o que a janela NAO tem, como os
   * WS_MAXIMIZEBOX/WS_MINIMIZEBOX/WS_THICKFRAME do Windows (dialogos do
   * WINE). GUI_EST_* no so.h; 0 = janela comum. Muda o sizeof: so com reboot. */
  int estilo;
};
#define GUI_EST_SEM_MAX 1    /* sem maximizar (botao, duplo clique, k_gui_max) */
#define GUI_EST_SEM_MIN 2    /* sem minimizar */
#define GUI_EST_SEM_RESIZE 4 /* sem mudar o tamanho pelos cantos */
/* Interno: aberta pelo k_gui_win_open_ex (dialogo do WINE). Fica sempre por
 * cima da principal do programa, como uma janela com dona no Windows. */
#define GUI_EST_MODELO 0x100
static void gui_modelo_acima(void);

/* Tela cheia (F11): onde a janela estava antes, para o F11 seguinte devolver.
 * w = 0: nada guardado. Tabelas a parte, para nao mudar o layout de gui_win e
 * wm_win. */
struct fs_rect {
  int x, y, w, h, maxed;
};
static struct fs_rect fs_g[GUI_MAX], fs_w[WM_MAX];

static void menu_fora(int x, int y);   /* clique fora do painel de menu */
static int (*task_pending_cmd)(int, char**); /* proximo task_spawn roda isto */

/* Estado do shell (shell_out, exec, flush, pipe) de um lado da troca. */
struct task_shell {
  struct con_state cs;
  int (*scr)(int (*)(int, char**), int, char**);
};

struct gui_task {
  int used;
  int wake;
  int gid;
  int argc;
  uint64_t rsp;
  struct mod_cpu cpu;
  struct wm_win* run;
  int logout;          /* SET PRODUCTION=1: sem janela, a saida vai ao log (Ctrl+F12) */
  struct cmd_con* con; /* aberto pelo Command: escreve la, nao numa janela propria */
  struct con_tty* tty; /* tela de texto e teclas do programa do Command */
  int (*cmd)(int, char**); /* comando interno (EDIT) em vez de .EXE */
  struct task_shell sh;    /* shell da tarefa entre uma fatia e outra */
  int sh_ok;
  int con_row, con_col;
  uint8_t* stack;
  uint8_t* xs_raw;     /* SSE/AVX salvos na preempcao (kmalloc, alinhado em uso) */
  uint32_t poll_t;     /* tick+1 do ultimo k_trygetc vazio (0 = nenhum): ver gui_coop_pause */
  volatile int* wait_addr; /* WAKE_WAIT: volta quando *wait_addr != wait_val */
  int wait_val;
  uint32_t wait_until;     /* ... ou quando irq_ticks passar disto */
  char path[80];
  char args[TASK_ARGBUF]; /* argc textos seguidos, cada um com o seu NUL */
  struct task_redir* redir; /* "PROG > arquivo" no Command (0 = sem) */
  /* Linha que nao cabe em args (mais de TASK_ARGBUF bytes ou TASK_ARGC
   * argumentos: o QEMU com todas as opcoes): os mesmos textos num task_mem
   * do tamanho dela, solto no task_reap. 0 = vale args. */
  char* argbig;
};

static struct gui_win* gwins;
static struct gui_task* gtasks;
/* BOX em que nascem as janelas da tarefa (0 = a regra do bv_nova); 0x80: sem
 * tirar o foco do usuario. */
static uint8_t bv_tar[TASK_MAX];
/* Janelas a mais de um programa (k_gui_win_open): gui_owner[g] = tarefa + 1
 * dona da janela g; 0 = livre ou a principal de uma tarefa (gtasks[].gid). O
 * Firefox abre uma por janela de topo (Ctrl+N). No heap, como gwins: o nucleo
 * tem de caber antes do slot 0x58000. Fica no fim do kexports.c: uma static
 * nova aqui mudava o lugar das outras e o TROCA KERNEL recusava a troca. */
extern int* gui_owner;
#define GOWN(g) (gui_owner ? gui_owner[g] : 0)
/* Quadro mostrado de cada janela canvas. O programa pinta em gui.pix e o
 * gui_present copia para ca; o WIN so copia daqui para a tela. Sem isto o WIN
 * redesenhava (mouse, relogio, outro programa) com o programa no meio do
 * quadro: o gui_fill do fundo ja feito e os botoes, listas e imagens ainda
 * nao, e a janela piscava (VIDEOCFG, TEMAS, MENUCFG...). Sem memoria para a
 * copia (pix 0), ou antes do primeiro present, vale o gui.pix como antes.
 * Fica no kexports.c, como o gui_owner (TROCA KERNEL). */
struct gui_front {
  uint32_t* pix;
  int cw, ch;
};
extern struct gui_front* gui_front;
static void gui_front_free(int g);
static int gui_ix;
static int gui_allowed;
static int gui_painting;
static int task_cur = -1;
/* tarefa do WIN rodando agora (-1 = o proprio desktop ou fora do WIN): a
 * captura de saida do kernel (k_exec_capture) fica presa a ela */
int win_task_current(void) { return task_cur; }
/* Tarefa do WIN em execucao (-1 = o laco do WIN / o mundo). kexports.c usa
 * para saber quem esta dentro do sistema de arquivos. */
int gui_task_cur(void) { return task_cur; }
static int host_on;
static uint64_t host_rsp;
static struct mod_cpu host_cpu;
static int task_rr;
#define gui (gwins[gui_ix])

static int in_task(void) {
  return host_on && task_cur >= 0;
}

/* ---------- tela de texto do programa do Command ---------- */
static void gui_yield(int wake);

void mod_exit(int code);

/* Fechar o Command encerra o programa dele, como Ctrl+C no DOS: sem janela
 * ele ficaria rodando para ninguem (TOP em laco de k_trygetc, por exemplo). */
static struct con_tty* tty_cur(void) {
  struct con_tty* y;
  if (!in_task() || kt_in_thread()) return 0;
  y = gtasks[task_cur].tty;
  if (y && y->gone && !gtasks[task_cur].cmd) mod_exit(1);
  return y;
}

static void tty_blank(struct con_tty* y) {
  int i;
  for (i = 0; i < TTY_MR * TTY_MC; i++) y->cell[i] = 0x0720;
  y->r = y->c = 0;
}

/* Primeira vez: a grade comeca com o que o Command mostrava, como no DOS. */
static void tty_start(struct con_tty* y) {
  struct cmd_con* c = gtasks[task_cur].con;
  int i, n = 0, first;
  if (y->on) return;
  y->on = 1;
  y->fit = 1;
  y->hide = 0;
  if (!y->dyn) {
    y->cols = 80;
    y->rows = 25;
  }
  tty_blank(y);
  if (!c) return;
  n = c->n < y->rows - 1 ? c->n : y->rows - 1;
  first = c->n - n;
  for (i = 0; i < n; i++) {
    const char* s = c->line[first + i];
    int k;
    for (k = 0; k < y->cols && s[k]; k++) TCELL(y, i, k) = (uint16_t)(0x0700 | (unsigned char)s[k]);
  }
  if (c->ocol > 0 && n > 0) {
    y->r = n - 1;
    y->c = c->ocol < y->cols ? c->ocol : y->cols - 1;
  } else {
    y->r = n < y->rows ? n : y->rows - 1;
  }
}

static void tty_scroll(struct con_tty* y) {
  int r, k;
  for (r = 0; r + 1 < y->rows; r++)
    for (k = 0; k < y->cols; k++) TCELL(y, r, k) = TCELL(y, r + 1, k);
  for (k = 0; k < y->cols; k++) TCELL(y, y->rows - 1, k) = 0x0720;
}

/* k_putc com a grade ligada: escreve no cursor, como o console do DOS. */
static int tty_emit(struct cmd_con* c, char ch) {
  struct con_tty* y = c->tty;
  unsigned char u = (unsigned char)ch;
  if (!y || !y->on) return 0;
  if (u == '\f') {
    tty_blank(y);
  } else if (u == '\r') {
    y->c = 0;
  } else if (u == '\n') {
    y->c = 0;
    y->r++;
  } else if (u == '\b') {
    if (y->c > 0) y->c--;
  } else if (u == '\t') {
    y->c = (y->c + 8) & ~7;
  } else if (u >= 32) {
    int s = ca_slot(c, 0);   /* cor ANSI atual do Command (cons_emit) */
    unsigned at = s >= 0 ? sgr_attr(&CA.sgr[s], 0x07) : 0x07;
    if (y->r < 0) y->r = 0;
    if (y->c < 0) y->c = 0;
    TCELL(y, y->r, y->c) = (uint16_t)((at << 8) | u);
    y->c++;
  }
  if (y->c >= y->cols) {
    y->c = 0;
    y->r++;
  }
  while (y->r >= y->rows) {
    tty_scroll(y);
    y->r--;
  }
  cons_refresh();
  return 1;
}

static int tty_vput(int row, int col, const uint16_t* cells, int n) {
  struct con_tty* y = tty_cur();
  int pos, i;
  if (!y) return -1;
  tty_start(y);
  if (!cells || row < 0 || row >= y->rows || col < 0 || col >= y->cols) return 0;
  pos = row * y->cols + col;
  if (n > y->cols * y->rows - pos) n = y->cols * y->rows - pos;
  for (i = 0; i < n; i++, pos++) TCELL(y, pos / y->cols, pos % y->cols) = cells[i];
  if (n > 0) cons_refresh();
  return 0;
}

static void tty_cursor(int row, int col) {
  struct con_tty* y = tty_cur();
  if (!y) return;
  if (row < 0 || row >= y->rows || col < 0 || col >= y->cols) {
    y->hide = 1;
  } else {
    tty_start(y);
    y->hide = 0;
    y->r = row;
    y->c = col;
  }
  if (y->on) cons_refresh();
}

static void tty_clear(void) {
  struct con_tty* y = tty_cur();
  if (!y) return;
  if (!y->on) {
    cons_emit('\f');
    return;
  }
  tty_blank(y);
  cons_refresh();
}

static int tty_font_get(int ch, uint8_t* glyph) {
  struct con_tty* y = tty_cur();
  const uint8_t* g;
  int i;
  if (ch < 0 || ch > 255 || !glyph) return -1;
  g = (y && y->font_on) ? &y->font[ch * 16] : vga_font_glyph(ch);
  for (i = 0; i < 16; i++) glyph[i] = g[i];
  return 0;
}

/* Glifos trocados valem so nesta janela; o desktop segue com a fonte dele. */
static int tty_font_set(int ch, const uint8_t* glyph) {
  struct con_tty* y = tty_cur();
  int i, k;
  if (!y || ch < 0 || ch > 255 || !glyph || !vga_bios_font_ok) return -1;
  if (!y->font_on) {
    for (k = 0; k < 256; k++)
      for (i = 0; i < 16; i++) y->font[k * 16 + i] = vga_bios_font[k * 32 + i];
    y->font_on = 1;
  }
  for (i = 0; i < 16; i++) y->font[ch * 16 + i] = glyph[i];
  if (y->on) cons_refresh();
  return 0;
}

static void tty_font_reset(void) {
  struct con_tty* y = tty_cur();
  if (!y) return;
  y->font_on = 0;
  if (y->on) cons_refresh();
}

/* Tecla da fila que o WIN enche. Vazia: cede a vez ao desktop (que desenha). */
static int tty_key(int wait) {
  for (;;) {
    struct con_tty* y = tty_cur();
    int k;
    if (!y) return -1;
    if (y->kn > 0) {
      k = y->kq[y->kr];
      y->kr = (y->kr + 1) % TTY_KQ;
      y->kn--;
      gtasks[task_cur].poll_t = 0;
      return k;
    }
    if (y->gone) return -1;
    gui_yield(WAKE_POLL);
    if (!wait) {
      y = tty_cur();
      if (!y || y->kn == 0) {
        /* sem tecla: um k_yield logo em seguida e espera, nao calculo */
        gtasks[task_cur].poll_t = (uint32_t)irq_ticks() + 1u;
        return (y && !y->gone) ? 0 : -1;
      }
    }
  }
}

/* k_textsize: quem pergunta passa a ter a grade do tamanho da janela. Antes de
 * a janela crescer para o programa (fit) vale 80x25, como no DOS. */
static void tty_size(int* cols, int* rows) {
  struct con_tty* y = tty_cur();
  if (!y) return;
  if (!y->dyn) {
    y->dyn = 1;
    if (!y->on) {
      y->cols = 80;
      y->rows = 25;
    }
    if (!y->fit && y->wcols > 0 && (y->wcols != y->cols || y->wrows != y->rows)) {
      int r, k;
      for (r = 0; r < y->wrows; r++)
        for (k = (r < y->rows ? y->cols : 0); k < y->wcols; k++) TCELL(y, r, k) = 0x0720;
      y->cols = y->wcols;
      y->rows = y->wrows;
    }
  }
  if (cols) *cols = y->cols;
  if (rows) *rows = y->rows;
}

static const struct kexp_textscr tty_ops = {
  tty_vput, tty_cursor, tty_clear, tty_font_get, tty_font_set, tty_font_reset, tty_key, tty_size
};

static void tty_push(struct con_tty* y, int k) {
  if (!y || !k || y->kn >= TTY_KQ) return;
  y->kq[(y->kr + y->kn) % TTY_KQ] = k;
  y->kn++;
}

/* Scancode (sem 0x80) para o valor de k_getc, como get_key do kernel. */
static int tty_key_of(uint8_t sc, int e0, int kp) {
  if (kp) return kp;
  if (e0) {
    switch (sc) {
      case 0x48: return KEY_UP;
      case 0x50: return KEY_DOWN;
      case 0x4B: return KEY_LEFT;
      case 0x4D: return KEY_RIGHT;
      case 0x49: return KEY_PGUP;
      case 0x51: return KEY_PGDN;
      case 0x47: return KEY_HOME;
      case 0x4F: return KEY_END;
      case 0x53: return KEY_DEL;
      case 0x52: return KEY_INS;
    }
    return 0;
  }
  if (sc >= 0x3B && sc <= 0x44) return KEY_F(sc - 0x3A);
  if (sc == 0x57 || sc == 0x58) return KEY_F(sc - 0x57 + 11);
  {
    int c = win_keychar(sc);
    if (c && kbd_ctrl_down()) {
      int l = c | 0x20;
      if (l >= 'a' && l <= 'z') return l - 'a' + 1;
    }
    return c;
  }
}

/* O programa acabou: o que ficou na grade vira o texto do Command, com a cor
 * de cada celula (o git status colorido nao fica branco no fim). */
static void tty_to_log(struct cmd_con* c, struct con_tty* y) {
  int r, k, sl = -1, last = y->c > 0 ? y->r : y->r - 1;
  int busy = c->busy;
  for (r = 0; r < y->rows; r++)
    for (k = 0; k < y->cols; k++) {
      unsigned char u = (unsigned char)(TCELL(y, r, k) & 0xFF);
      if (u > 32 && r > last) last = r;
    }
  cons_wipe(c);
  c->busy = busy;
  if (last - CMD_ROWS + 1 > 0) r = last - CMD_ROWS + 1; else r = 0;
  for (; r <= last && r < y->rows; r++) {
    char s[CMD_COLS];
    int n = 0;
    for (k = 0; k < y->cols && k < CMD_COLS - 1; k++) {
      unsigned char u = (unsigned char)(TCELL(y, r, k) & 0xFF);
      s[k] = (u >= 32 && u <= 126) ? (char)u : ' ';
      if (s[k] != ' ') n = k + 1;
    }
    s[n] = '\0';
    cmd_push(c, s);
    for (k = 0; k < n; k++) {
      unsigned a = (unsigned)(TCELL(y, r, k) >> 8) & 0xFFu;
      if (a == 0x07) continue;
      if (sl < 0) sl = ca_slot(c, 1);
      ca_set(sl, c->n - 1, k, a);
    }
  }
}

static void gui_zero(void* mem, uint32_t n) {
  uint8_t* p = (uint8_t*)mem;
  while (n--) *p++ = 0;
}

static struct drives_state* gui_thread_drv(void);

/* Fora do BSS: o nucleo tem de acabar antes do slot 0x58000. */
static int gui_ensure(void) {
  if (!gwins) {
    gwins = (struct gui_win*)kmalloc((uint32_t)sizeof(struct gui_win) * GUI_MAX);
    if (gwins) gui_zero(gwins, (uint32_t)sizeof(struct gui_win) * GUI_MAX);
  }
  if (!gui_owner) {
    gui_owner = (int*)kmalloc((uint32_t)sizeof(int) * GUI_MAX);
    if (gui_owner) gui_zero(gui_owner, (uint32_t)sizeof(int) * GUI_MAX);
  }
  if (!gui_front) {
    gui_front = (struct gui_front*)kmalloc((uint32_t)sizeof(struct gui_front) * GUI_MAX);
    if (gui_front) gui_zero(gui_front, (uint32_t)sizeof(struct gui_front) * GUI_MAX);
  }
  if (!gtasks) {
    gtasks = (struct gui_task*)task_mem(sizeof(struct gui_task) * TASK_MAX);
    if (gtasks) gui_zero(gtasks, (uint32_t)sizeof(struct gui_task) * TASK_MAX);
  }
  /* threads de programa usam as pastas do programa delas (drives.c) */
  drives_set_thread_state(gui_thread_drv);
  return gwins && gtasks;
}

static void gui_idle(void);
static void gui_clamp_pos(void);
static int gui_ok(void) {
  if (!gwins || !gtasks) return 0;
  if (gui_ix < 0 || gui_ix >= GUI_MAX || !gui.open) return 0;
  /* thread de programa: task_cur e do mundo; vale a janela do programa dela */
  if (kt_in_thread()) return gui.pid && gui.pid == kt_cur_pid();
  if (task_cur >= 0 && gtasks[task_cur].gid != gui_ix && GOWN(gui_ix) != task_cur + 1)
    return 0;
  return 1;
}

/* Thread de programa (kthread.c, outra CPU) dentro de um k_gui_*. gui_ix e
 * task_cur sao do mundo, que nessa hora pode estar rodando outro programa ou
 * o laco do WIN: os pixels da thread do compositor do Firefox iam para a
 * janela do programa da vez (conteudo de uma janela dentro de outra) ou eram
 * descartados (faixas velhas e novas misturadas, a janela piscava).
 * Aqui gui_ix passa a ser a janela aberta pelo programa da thread ate o
 * gui_thread_leave. A thread segura o BKL: o mundo so volta ao kernel depois
 * que ela soltar, entao ninguem ve o gui_ix trocado. Devolve o gui_ix a
 * repor, ou -1 (nao e thread, ou o programa nao tem janela: gui_ok recusa). */
int gui_thread_enter(void) {
  uint32_t pid;
  int i, save;
  if (!kt_in_thread() || !gwins) return -1;
  pid = kt_cur_pid();
  if (!pid) return -1;
  /* a principal antes das janelas a mais (k_gui_win_open) */
  for (i = 0; i < GUI_MAX; i++) {
    if (!gwins[i].open || gwins[i].pid != pid || GOWN(i)) continue;
    save = gui_ix;
    gui_ix = i;
    return save;
  }
  for (i = 0; i < GUI_MAX; i++) {
    if (!gwins[i].open || gwins[i].pid != pid) continue;
    save = gui_ix;
    gui_ix = i;
    return save;
  }
  return -1;
}

void gui_thread_leave(int save) {
  if (save >= 0) gui_ix = save;
}
static void (*chrome_under)(void);
static void (*chrome_over)(void);
static int (*chrome_click)(int x, int y);
static int tb_direito;   /* barra de tarefas: o clique que chega ao chrome e o direito */
static int* chrome_menu;
static int chrome_leave;

static const uint32_t gui_ega[16] = {
  0x000000, 0x0000AA, 0x00AA00, 0x008080, 0xAA0000, 0xAA00AA, 0xAA5500, 0xA8A8A8,
  0x545454, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF
};

/* cor do app -> cor do fill_rect/put_pixel (PIXA ou indice da paleta) */
static uint32_t gui_col(uint32_t rgb) {
  int i, best = 0;
  int32_t bd = 0x7FFFFFFF;
  int r = (int)((rgb >> 16) & 255), g = (int)((rgb >> 8) & 255), b = (int)(rgb & 255);
  if (gfx_bochs) return PIXA(r, g, b);
  for (i = 0; i < 16; i++) {
    int dr = r - (int)((gui_ega[i] >> 16) & 255);
    int dg = g - (int)((gui_ega[i] >> 8) & 255);
    int db = b - (int)(gui_ega[i] & 255);
    int32_t d = dr * dr + dg * dg + db * db;
    if (d < bd) {
      bd = d;
      best = i;
    }
  }
  return (uint32_t)best;
}

void gui_session(int allowed) {
  int i, save;
  gui_allowed = allowed;
  if (allowed || !gwins) return;
  save = gui_ix;
  for (i = 0; i < GUI_MAX; i++) {
    if (!gwins[i].open) continue;
    gui_ix = i;
    gui_close();
  }
  gui_ix = save;
}

/* Pedido de encaixe: a proxima gui_open nasce docada a direita. */
static int gui_dock_w;

int gui_dock_open(const char* title, int w) {
  gui_dock_w = w > 0 ? w : 360;
  return gui_open(title);
}

/* Pedido de tamanho: a proxima gui_open nasce com wpct% da largura da tela e
 * hpct% da altura acima da barra de tarefas (Explorer: 1/3 x 1/2). */
static int gui_pct_w, gui_pct_h;

int gui_open_pct(const char* title, int wpct, int hpct) {
  gui_pct_w = wpct > 0 && wpct <= 100 ? wpct : 0;
  gui_pct_h = hpct > 0 && hpct <= 100 ? hpct : 0;
  {
    int rc = gui_open(title);
    gui_pct_w = gui_pct_h = 0;
    return rc;
  }
}

int gui_open(const char* title) {
  uint32_t bytes;
  int i, n = 0, slot = -1, tw, docada = gui_dock_w > 0, nbox = 0, quieto = 0;
  if (!gui_ensure()) return -2;
  if (!gui_allowed || !gfx_live || vt_bg() || gfx_w == 0) return -1;
  /* a janela fica ligada a tarefa do mundo (task_cur): so ele abre e fecha */
  if (kt_in_thread()) return -1;
  if (task_cur >= 0 && gtasks[task_cur].gid >= 0 && gwins[gtasks[task_cur].gid].open) {
    gui_ix = gtasks[task_cur].gid;
    gui.pid = mod_current_pid();   /* programa aninhado (k_exec) herda a janela */
    gui_title(title);
    gui.z = ++zseq;
    win_api_dirty = 1;
    if (gui.min == AV_MIN0) return 0;   /* noutra area: nao puxa o usuario para la */
    gui.min = 0;
    gui_focus = gui_ix;
    gui_stole = 1;
    return 0;
  }
  for (i = 0; i < GUI_MAX; i++) {
    if (gwins[i].open) n++;
    else if (slot < 0) slot = i;
  }
  if (slot < 0) {
    /* sem vaga: antes o programa saia calado (o Command dele fica escondido) */
    serial_puts("[visual] janelas de programa: as " GUI_MAX_TXT " estao em uso; '");
    serial_puts(title ? title : "?");
    serial_puts("' ficou sem janela\n");
    cons_puts("WIN: as " GUI_MAX_TXT " janelas de programa estao em uso. Feche uma e abra de novo.\n");
    return -1;
  }
  gui_ix = slot;
  if (task_cur >= 0) gtasks[task_cur].gid = slot;
  /* Tela estendida: o tamanho e a posicao padrao saem da primeira tela,
   * para a janela nova nao nascer cortada na segunda (2026-11-19). */
  tw = gfx_wide ? (int)gfx_wide_x2 : (int)gfx_w;
  {
    int scale = (gfx_h >= 400u) ? 2 : 1;
    int font_h = (vga_bios_font_ok ? FONT_H : 8) * scale;
    int bar = font_h + (gfx_h >= 400u ? 8 : 2);
    int margin_l = tw / 8;
    int margin_r = tw / 24;
    int margin_t = (int)gfx_h / 16;
    if (margin_l < 36) margin_l = 36;
    if (margin_r < 12) margin_r = 12;
    if (margin_t < 8) margin_t = 8;
    gui.scale = scale;
    gui.title_h = font_h + (gfx_h >= 400u ? 4 : 2);
    gui.ox = margin_l;
    gui.oy = margin_t;
    gui.cw = tw - margin_l - margin_r;
    gui.ch = (int)gfx_h - margin_t - bar - 6 - gui.title_h;
    if (gui.cw < 160 || gui.ch < 48) {
      gui.ox = 0;
      gui.oy = 0;
      gui.cw = tw;
      gui.ch = (int)gfx_h - bar - gui.title_h;
      if (gui.ch < 32) gui.ch = (int)gfx_h - gui.title_h;
    }
  }
  /* Cada janela nasce um pouco mais para baixo e para a direita, menor
   * se precisar, para a barra de titulo da anterior continuar visivel. */
  gui.ox += n * 36;
  gui.oy += n * 28;
  if (gui.ox < 0) gui.ox = 0;
  if (gui.oy < 0) gui.oy = 0;
  if (gui.ox + gui.cw > tw) gui.cw = tw - gui.ox;
  {
    int scale = gui.scale > 0 ? gui.scale : 1;
    int bar = glyph_rows() * scale + (gfx_h >= 400u ? 8 : 2);
    int limit = (int)gfx_h - bar;
    if (gui.oy + gui.title_h + gui.ch > limit)
      gui.ch = limit - gui.oy - gui.title_h;
  }
  if (gui.cw < 160 || gui.ch < 48) {
    gui.ox -= n * 36;
    gui.oy -= n * 28;
    if (gui.ox < 0) gui.ox = 0;
    if (gui.oy < 0) gui.oy = 0;
    gui_clamp_pos();
  }
  if (gui_pct_w > 0 || gui_pct_h > 0) {
    int scale = gui.scale > 0 ? gui.scale : 1;
    int bar = glyph_rows() * scale + (gfx_h >= 400u ? 8 : 2);
    int avail = (int)gfx_h - bar;
    int w = gui_pct_w > 0 ? tw * gui_pct_w / 100 : gui.cw;
    int h = gui_pct_h > 0 ? avail * gui_pct_h / 100 - gui.title_h : gui.ch;
    if (w < 360) w = 360;
    if (h < 240) h = 240;
    if (w > tw) w = tw;
    if (h > avail - gui.title_h) h = avail - gui.title_h;
    gui.cw = w;
    gui.ch = h;
    if (gui.ox + gui.cw > tw) gui.ox = tw - gui.cw;
    if (gui.oy + gui.title_h + gui.ch > avail) gui.oy = avail - gui.title_h - gui.ch;
    if (gui.ox < 0) gui.ox = 0;
    if (gui.oy < 0) gui.oy = 0;
  }
  if (gui_dock_w > 0) {
    int scale = (gfx_h >= 400u) ? 2 : 1;
    int font_h = (vga_bios_font_ok ? FONT_H : 8) * scale;
    int bar = font_h + (gfx_h >= 400u ? 8 : 2);
    int w = gui_dock_w;
    if (w < 240) w = 240;
    if (w > (int)gfx_w / 2) w = (int)gfx_w / 2;
    gui.scale = scale;
    gui.title_h = font_h + (gfx_h >= 400u ? 4 : 2);
    gui.ox = (int)gfx_w - w - 4;
    gui.oy = 4;
    gui.cw = w;
    gui.ch = (int)gfx_h - bar - gui.title_h - 8;
    gui_dock_w = 0;
  }
  /* quem abriu esta numa BOX: a janela nasce dentro dela (docs/BOX.md) */
  bv_poe(WM_MAX + slot, 0, 0);
  if (docada) *av_jan(WM_MAX + slot) = AV_TODAS;
  else nbox = bv_nova(task_cur, &quieto);
  if (nbox) {
    int th = gui.title_h + gui.ch;
    bv_lugar(WM_MAX + slot, nbox, gui.title_h, &gui.ox, &gui.oy, &gui.cw, &th);
    gui.ch = th - gui.title_h;
  }
  bytes = (uint32_t)gui.cw * (uint32_t)gui.ch * 4u;
  gui.pix = (uint32_t*)umalloc_owned(bytes, 0);
  if (!gui.pix) {
    if (task_cur >= 0 && gtasks[task_cur].gid == gui_ix) gtasks[task_cur].gid = -1;
    return -2;
  }
  fill32(gui.pix, 0xFFFFFFu, (uint32_t)gui.cw * (uint32_t)gui.ch);
  gui.open = 1;
  sys_mouse_init();
  /* o clique que abriu o programa ainda esta apertado */
  gui.prev_left = 1;
  gui.pkt_idx = 0;
  gui.shift = 0;
  gui.e0 = 0;
  gui.qn = 0;
  gui.qr = 0;
  gui.ask_close = 0;
  gui.drag = 0;
  gui.clip = 0;
  /* A vaga pode ter sido de um jogo (k_gui_raw(1)): sem zerar, o programa
   * novo recebia so scancodes crus e as teclas sumiam (Chrome e Firefox
   * abertos depois do AssaultCube, 16/12/2026). */
  gui.raw = 0;
  gui.raw_btn = 0;
  gui.maxed = 0;
  fs_g[gui_ix].w = 0;
  gui.panel = 0;
  gui.min = 0;
  gui.transp = 0;
  gui.cinza = 0;
  gui.menu = 0;
  gui.estilo = 0;
  gui.pid = mod_current_pid();
  gui.z = ++zseq;
  if (nbox) bv_poe(WM_MAX + slot, nbox, quieto);
  if (!quieto) {
    gui_focus = gui_ix;
    gui_stole = 1;
  }
  gui_title(title);
  if (!host_on) sched_set_idle(gui_idle);
  serial_puts("[visual] janela\n");
  win_api_dirty = 1;
  if (!host_on) gui_present();
  return 0;
}

void gui_close(void) {
  if (gui_ix < 0 || gui_ix >= GUI_MAX) return;
  /* Um programa so fecha a propria janela. */
  if (task_cur >= 0 && gtasks[task_cur].gid != gui_ix && GOWN(gui_ix) != task_cur + 1)
    return;
  if (kt_in_thread()) return;   /* task_cur e do mundo, nao da thread */
  if (gui_owner) gui_owner[gui_ix] = 0;
  if (!host_on) sched_set_idle(0);
  gui_front_free(gui_ix);
  if (gui.pix) ufree(gui.pix);
  gui.pix = 0;
  gui.open = 0;
  gui.pid = 0;
  gui.min = 0;
  gui.transp = 0;
  gui.cinza = 0;
  gui.ask_close = 0;
  gui.drag = 0;
  gui.qn = 0;
  gui.qr = 0;
  if (gui_focus == gui_ix) gui_focus = -1;
  if (task_cur >= 0 && gtasks[task_cur].gid == gui_ix) gtasks[task_cur].gid = -1;
  win_api_dirty = 1;
}

void gui_title(const char* title) {
  if (!gui_ok()) return;
  app_copy(gui.title, (int)sizeof(gui.title), title ? title : "");
}

void gui_size(int* w, int* h) {
  int ok = gui_ok();
  if (w) *w = ok ? gui.cw : 0;
  if (h) *h = ok ? gui.ch : 0;
}

void gui_font(int* cw, int* ch) {
  if (cw) *cw = FONT_W;
  if (ch) *ch = glyph_rows();
}

void gui_pixels(int x, int y, int w, int h, const void* rgba, int stride) {
  const uint8_t* src = (const uint8_t*)rgba;
  int yy, xx;
  if (!gui_ok() || !src || w < 1 || h < 1 || stride < w * 4) return;
  for (yy = 0; yy < h; yy++) {
    int dy = y + yy;
    const uint8_t* row;
    if (dy < 0 || dy >= gui.ch) continue;
    row = src + (size_t)yy * (size_t)stride;
    for (xx = 0; xx < w; xx++) {
      int dx = x + xx;
      const uint8_t* p = row + xx * 4;
      if (dx < 0 || dx >= gui.cw) continue;
      if (gui.transp) {
        /* janela transparente: guarda o alfa (como transparencia no byte
         * alto); a mistura e com o que estiver atras, na hora de desenhar */
        gui.pix[dy * gui.cw + dx] = ((uint32_t)(255u - p[3]) << 24) |
                                    ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
        continue;
      }
      if (gfx_quality < 1 && !ui_th.modern) {
        /* retro: alfa binario (custo zero, como sempre foi) */
        if (p[3] < 128) continue;
        gui.pix[dy * gui.cw + dx] =
            ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
      } else if (p[3] >= 255) {
        gui.pix[dy * gui.cw + dx] =
            ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
      } else if (p[3]) {
        /* avancado: mistura alfa sobre o que ja esta na janela */
        uint32_t* d = &gui.pix[dy * gui.cw + dx];
        uint32_t a = p[3];
        uint32_t na = 255u - a;
        uint32_t dr = (*d >> 16) & 0xFFu, dg = (*d >> 8) & 0xFFu, db = *d & 0xFFu;
        uint32_t r = ((uint32_t)p[0] * a + dr * na) / 255u;
        uint32_t g = ((uint32_t)p[1] * a + dg * na) / 255u;
        uint32_t b = ((uint32_t)p[2] * a + db * na) / 255u;
        *d = (r << 16) | (g << 8) | b;
      }
    }
  }
}

/* k_gui_transp(1): a janela do programa vira transparente (comeca toda
 * invisivel); k_gui_pixels passa a gravar o alfa e o WIN mistura com o que
 * esta atras. k_gui_fill e k_gui_text continuam opacos. Bit 2: o que esta
 * atras da janela (a tela inteira) aparece em preto e branco. */
int gui_transp_set(int on) {
  if (!gui_ok() || kt_in_thread()) return -1;
  /* transp 2 = vidro (bit 4): atras dos pixels meio transparentes o WIN
   * borra o que esta embaixo antes de misturar (lateral do Explorer nos temas
   * Glasses). Fica no mesmo int: o struct gui_win nao muda. */
  gui.transp = (on & 1) ? ((on & 4) ? 2 : 1) : 0;
  gui.cinza = (on & 2) ? 1 : 0;
  if (gui.pix)
    fill32(gui.pix, gui.transp ? 0xFF000000u : 0u, (uint32_t)gui.cw * (uint32_t)gui.ch);
  win_api_dirty = 1;
  return 0;
}

void gui_fill(int x, int y, int w, int h, uint32_t rgb) {
  int x2 = x + w, y2 = y + h, yy;
  if (!gui_ok()) return;
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  if (x2 > gui.cw) x2 = gui.cw;
  if (y2 > gui.ch) y2 = gui.ch;
  if (x >= x2 || y >= y2) return;
  for (yy = y; yy < y2; yy++) fill32(gui.pix + yy * gui.cw + x, rgb & 0xFFFFFFu, (uint32_t)(x2 - x));
}

static void gui_glyph(int px, int py, unsigned char c, uint32_t fg, uint32_t bg, int flags) {
  const uint8_t* g = glyph16(c);
  int rows = glyph_rows();
  int i, x;
  for (i = 0; i < rows; i++) {
    int yy = py + i;
    uint8_t bits = g[i];
    uint32_t* row;
    if (yy < 0 || yy >= gui.ch) continue;
    if ((flags & GUI_TEXT_UNDERLINE) && i == rows - 1) bits = 0xFF;
    row = gui.pix + yy * gui.cw;
    for (x = 0; x < FONT_W; x++) {
      int xx = px + x;
      int on = (bits >> (7 - x)) & 1;
      if ((flags & GUI_TEXT_BOLD) && x > 0 && ((bits >> (8 - x)) & 1)) on = 1;
      if (xx < 0 || xx >= gui.cw) continue;
      if (on) row[xx] = fg;
      else if (!(flags & GUI_TEXT_NOBG)) row[xx] = bg;
    }
  }
}

void gui_text(int x, int y, const char* s, int n, uint32_t fg, uint32_t bg, int flags) {
  int i;
  if (!gui_ok() || !s) return;
  if (n < 0) {
    n = 0;
    while (s[n]) n++;
  }
  fg &= 0xFFFFFFu;
  bg &= 0xFFFFFFu;
  for (i = 0; i < n; i++, x += FONT_W) {
    if (x >= gui.cw) break;
    if (x + FONT_W <= 0) continue;
    gui_glyph(x, y, (unsigned char)s[i], fg, bg, flags);
  }
}

/* Copia do quadro mostrado (struct gui_front, acima). */
static void gui_front_free(int g) {
  if (!gui_front || g < 0 || g >= GUI_MAX) return;
  if (gui_front[g].pix) ufree(gui_front[g].pix);
  gui_front[g].pix = 0;
  gui_front[g].cw = gui_front[g].ch = 0;
}

/* gui_present: o quadro que o programa acabou de pintar vira o mostrado. */
static void gui_front_save(void) {
  struct gui_front* f;
  uint32_t n;
  if (!gui_front || gui_ix < 0 || gui_ix >= GUI_MAX || !gui.pix) return;
  if (gui.cw < 1 || gui.ch < 1) return;
  f = &gui_front[gui_ix];
  n = (uint32_t)gui.cw * (uint32_t)gui.ch;
  if (!f->pix || f->cw != gui.cw || f->ch != gui.ch) {
    gui_front_free(gui_ix);
    f->pix = (uint32_t*)umalloc_owned(n * 4u, 0);
    if (!f->pix) return;   /* sem memoria: o WIN usa o gui.pix, como antes */
    f->cw = gui.cw;
    f->ch = gui.ch;
  }
  {
    uint32_t* s = gui.pix;
    uint32_t* d = f->pix;
    __asm__ volatile ("rep movsl" : "+S"(s), "+D"(d), "+c"(n) : : "memory");
  }
}

/* O que o WIN copia para a tela: o quadro mostrado, se ele tem o tamanho
 * atual da janela (logo depois de mudar o tamanho, o gui.pix novo). */
static uint32_t* gui_shown_pix(struct gui_win* w) {
  int g;
  if (!gui_front || !gwins) return w->pix;
  g = (int)(w - gwins);
  if (g < 0 || g >= GUI_MAX) return w->pix;
  if (gui_front[g].pix && gui_front[g].cw == w->cw && gui_front[g].ch == w->ch)
    return gui_front[g].pix;
  return w->pix;
}

/* Vidro fosco (k_gui_transp bit 4): copia o que esta na tela atras dos pixels
 * meio transparentes da janela (o retangulo que os contem) e borra (caixa de
 * raio GV_R, duas vezes: quase gaussiano). gui_blit_win mistura a janela com
 * isso em vez da tela. Coordenadas gv_* no conteudo da janela. */
#define GV_R 14
static uint32_t* gv_a;
static uint32_t* gv_b;
static uint32_t gv_cap;
static int gv_n, gv_x0, gv_y0, gv_w, gv_h;
/* Pixel quase transparente (sombra, a <= 64) mistura com o fundo nitido: so
 * escurece, sem borrar. De 64 a 160 o fundo vai do nitido ao borrado; acima,
 * so o borrado (o vidro). a = opacidade 0..255; o byte alto de sharp fica. */
#define GV_A_LO 64u
#define GV_A_HI 160u
#define GV_T_MIN (255u - GV_A_LO - 1u)   /* transparencia do pixel que ainda borra */
static inline uint32_t gv_ramp(uint32_t sharp, uint32_t blur, uint32_t a) {
  uint32_t k;
  if (a <= GV_A_LO) return sharp;
  if (a >= GV_A_HI) return (sharp & 0xFF000000u) | (blur & 0xFFFFFFu);
  k = (a - GV_A_LO) * 256u / (GV_A_HI - GV_A_LO);
  return (sharp & 0xFF000000u) |
         ((((blur & 0xFF00FFu) * k + (sharp & 0xFF00FFu) * (256u - k)) >> 8) & 0xFF00FFu) |
         ((((blur & 0x00FF00u) * k + (sharp & 0x00FF00u) * (256u - k)) >> 8) & 0x00FF00u);
}

static void gv_blur(const uint32_t* pix, int cw, int left, int top, int x0, int x1, int y0, int y1) {
  int bx0 = x1, bx1 = x0, by0 = y1, by1 = y0, x, y, k;
  uint32_t need;
  for (y = y0; y < y1; y++) {
    const uint32_t* r = pix + y * cw;
    int seen = 0;
    for (x = x0; x < x1; x++) {
      uint32_t t = r[x] >> 24;
      if (t && t <= GV_T_MIN) {
        if (x < bx0) bx0 = x;
        seen = 1;
        break;
      }
    }
    if (!seen) continue;
    for (x = x1 - 1; x >= bx0; x--) {
      uint32_t t = r[x] >> 24;
      if (t && t <= GV_T_MIN) {
        if (x + 1 > bx1) bx1 = x + 1;
        break;
      }
    }
    if (y < by0) by0 = y;
    by1 = y + 1;
  }
  if (bx0 >= bx1 || by0 >= by1) return;
  gv_x0 = bx0;
  gv_y0 = by0;
  gv_w = bx1 - bx0;
  gv_h = by1 - by0;
  need = (uint32_t)gv_w * (uint32_t)gv_h;
  if (need > gv_cap) {
    if (gv_a) kfree(gv_a);
    if (gv_b) kfree(gv_b);
    gv_a = (uint32_t*)kmalloc(need * 4u);
    gv_b = (uint32_t*)kmalloc(need * 4u);
    gv_cap = gv_a && gv_b ? need : 0;
    if (!gv_cap) return;
  }
  for (y = 0; y < gv_h; y++) {
    volatile uint32_t* row = (volatile uint32_t*)gfx_at(left + gv_x0, top + gv_y0 + y);
    uint32_t* d = gv_a + y * gv_w;
    for (x = 0; x < gv_w; x++) d[x] = row[x] & 0xFFFFFFu;
  }
  for (k = 0; k < 2; k++) {
    pg_box(gv_a, gv_b, gv_w, 1, gv_h, gv_w, GV_R);   /* na linha */
    pg_box(gv_b, gv_a, gv_h, gv_w, gv_w, 1, GV_R);   /* na coluna */
  }
  gv_n = 1;
}

static void gui_blit_win(struct gui_win* w) {
  int y, x0, x1, y0, y1;
  int top = w->oy + w->title_h;
  int left = w->ox;
  uint32_t* shown;
  if (!w->pix || w->cw < 1 || w->ch < 1) return;
  shown = gui_shown_pix(w);
  /* A janela pode estar meio fora da tela (arrastada): so copia o pedaco
   * do buffer que cai dentro do quadro. */
  x0 = left < 0 ? -left : 0;
  x1 = left + w->cw > (int)gfx_w ? (int)gfx_w - left : w->cw;
  y0 = top < 0 ? -top : 0;
  y1 = top + w->ch > (int)gfx_h ? (int)gfx_h - top : w->ch;
  if (x0 >= x1 || y0 >= y1) return;
  gv_n = 0;
  if (w->transp == 2 && gfx_bochs) gv_blur(shown, w->cw, left, top, x0, x1, y0, y1);
  for (y = y0; y < y1; y++) {
    uint32_t* src = shown + y * w->cw;
    if (w->transp && gfx_bochs) {
      /* transparente: pula o invisivel, mistura o meio-termo com o quadro
       * (vidro: com o fundo borrado por gv_blur) */
      volatile uint32_t* dst = (volatile uint32_t*)gfx_at(left + x0, y + top);
      int x;
      for (x = x0; x < x1; x++, dst++) {
        uint32_t s = src[x], t = s >> 24, a, d;
        if (t >= 255u) continue;
        if (!t) {
          *dst = s;
          continue;
        }
        a = 255u - t;
        a += a >> 7;                         /* 0..256 */
        d = *dst;
        if (gv_n && y >= gv_y0 && y < gv_y0 + gv_h && x >= gv_x0 && x < gv_x0 + gv_w)
          d = gv_ramp(d, gv_a[(y - gv_y0) * gv_w + (x - gv_x0)], 255u - t);
        *dst = ((((s & 0xFF00FFu) * a + (d & 0xFF00FFu) * (256u - a)) >> 8) & 0xFF00FFu) |
               ((((s & 0x00FF00u) * a + (d & 0x00FF00u) * (256u - a)) >> 8) & 0x00FF00u);
      }
      continue;
    }
    if (gfx_bochs) {
      uint32_t* s = src + x0;
      volatile uint32_t* dst = gfx_offscreen
        ? (volatile uint32_t*)(GFX_RAM + (uint32_t)(y + top) * gfx_w * 4u +
                               (uint32_t)(left + x0) * 4u)
        : (volatile uint32_t*)(gfx_lfb + ((uint32_t)(y + top) + gfx_draw_y0) * gfx_pitch_bytes +
                               (uint32_t)(left + x0) * 4u);
      uint32_t n = (uint32_t)(x1 - x0);
      __asm__ volatile ("rep movsl" : "+S"(s), "+D"(dst), "+c"(n) : : "memory");
    } else {
      int x;
      uint32_t last = 0xFFFFFFFFu, idx = 0;
      for (x = x0; x < x1; x++) {
        uint32_t v = src[x];
        if (w->transp) {
          if ((v >> 24) >= 128u) continue;   /* 256 cores: alfa binario */
          v &= 0xFFFFFFu;
        }
        if (v != last) {
          last = v;
          idx = gui_col(last);
        }
        put_pixel(x + left, y + top, idx);
      }
    }
  }
}

static void gui_blit(void) { gui_blit_win(&gui); }


static void gui_clamp_pos(void) {
  int scale = gui.scale > 0 ? gui.scale : 1;
  int bar = glyph_rows() * scale + (gfx_h >= 400u ? 8 : 2);
  int limit = (int)gfx_h - bar;
  if (gui.ox < 0) gui.ox = 0;
  if (gui.oy < 0) gui.oy = 0;
  if (gui.cw <= (int)gfx_w && gui.ox + gui.cw > (int)gfx_w)
    gui.ox = (int)gfx_w - gui.cw;
  if (gui.title_h + gui.ch <= limit && gui.oy + gui.title_h + gui.ch > limit)
    gui.oy = limit - gui.title_h - gui.ch;
}

/* Arrastar pela barra de titulo: a janela pode sair da tela pela esquerda,
 * pela direita e por baixo. Ficam sempre na tela WIN_KEEP px de barra livre
 * (fora dos botoes, btn_w px na ponta direita) para pegar de volta, e a barra
 * inteira fica entre o topo da tela e a barra de tarefas (bar_h). */
#define WIN_KEEP 40
static void win_keep_title(int* x, int* y, int w, int title_h, int bar_h, int btn_w) {
  int keep_l = WIN_KEEP;           /* saindo pela direita: sobra o comeco */
  int keep_r = WIN_KEEP + btn_w;   /* saindo pela esquerda: botoes + barra livre */
  int ymax = (int)gfx_h - bar_h - title_h;
  if (keep_l > w) keep_l = w;
  if (keep_r > w) keep_r = w;
  if (keep_l > (int)gfx_w) keep_l = (int)gfx_w;
  if (keep_r > (int)gfx_w) keep_r = (int)gfx_w;
  if (*x > (int)gfx_w - keep_l) *x = (int)gfx_w - keep_l;
  if (*x < keep_r - w) *x = keep_r - w;
  if (*y > ymax) *y = ymax;
  if (*y < 0) *y = 0;
}

static void gui_move_to(int x, int y) {
  int scale = gui.scale > 0 ? gui.scale : 1;
  int bar = glyph_rows() * scale + (gfx_h >= 400u ? 8 : 2);
  gui.ox = x - gui.drag_ox;
  gui.oy = y - gui.drag_oy;
  /* sem o WIN so ha o botao de fechar (gui_present) */
  win_keep_title(&gui.ox, &gui.oy, gui.cw, gui.title_h, bar, gui.title_h - 4 + 2);
}

void gui_present(void) {
  int scale, ch, close_s, close_x, ty, xoff;
  uint32_t title_bg = gui_col(0x000080), white = gui_col(0xFFFFFF), btn = gui_col(0xC0C0C0);
  uint32_t edge = gui_col(0x000000);
  /* Thread de programa: so marca a janela dela. Com o mundo no laco do WIN
   * (task_cur < 0) ela cairia no desenho sem WIN, que limpa a tela inteira. */
  if (kt_in_thread()) {
    if (!host_on || !gui_ok()) return;
    gui_front_save();      /* minimizada tambem: o print da BOX e a volta dela usam */
    if (gui.min) return;   /* nada a mostrar ate restaurar */
    win_api_dirty |= 2;
    if (gpu_drv) gfx_dmg_add(gui.ox, gui.oy, gui.cw, gui.title_h + gui.ch);
    return;
  }
  if (host_on && task_cur >= 0) {
    gui_front_save();      /* minimizada tambem: o print da BOX e a volta dela usam */
    if (gui.min) return;   /* nada a mostrar ate restaurar */
    /* 2 = so o conteudo desta janela mudou; qualquer outro "= 1" vence */
    win_api_dirty |= 2;
    if (gpu_drv) gfx_dmg_add(gui.ox, gui.oy, gui.cw, gui.title_h + gui.ch);
    return;
  }
  if (!gui.open || gui_painting) return;
  gui_painting = 1;
  scale = gui.scale > 0 ? gui.scale : 1;
  ch = glyph_rows() * scale;
  close_s = gui.title_h - 4;
  close_x = gui.ox + gui.cw - close_s - 2;
  ty = gui.oy + (gui.title_h - ch) / 2;
  xoff = close_s > FONT_W * scale ? (close_s - FONT_W * scale) / 2 : 0;
  gfx_frame_begin();
  cursor_saved = 0;
  if (chrome_under) chrome_under();
  else gfx_desk_clear();
  fill_rect(gui.ox, gui.oy, gui.cw, gui.title_h, title_bg);
  draw_string_scaled(gui.ox + 4, ty, gui.title, white, title_bg, scale);
  fill_rect(close_x, gui.oy + 2, close_s, close_s, btn);
  draw_string_scaled(close_x + xoff, ty, "x", gui_col(0), btn, scale);
  gui_blit();
  fill_rect(gui.ox, gui.oy, gui.cw, 1, edge);
  fill_rect(gui.ox, gui.oy + gui.title_h + gui.ch - 1, gui.cw, 1, edge);
  fill_rect(gui.ox, gui.oy, 1, gui.title_h + gui.ch, edge);
  fill_rect(gui.ox + gui.cw - 1, gui.oy, 1, gui.title_h + gui.ch, edge);
  if (chrome_over) chrome_over();
  cursor_redraw_at((int)sys_mx, (int)sys_my, sys_cursor_col());
  gfx_frame_end();
  gui_painting = 0;
}

static int gui_key_ext(uint8_t sc) {
  switch (sc) {
    case 0x48: return GUI_KEY_UP;
    case 0x50: return GUI_KEY_DOWN;
    case 0x4B: return GUI_KEY_LEFT;
    case 0x4D: return GUI_KEY_RIGHT;
    case 0x49: return GUI_KEY_PGUP;
    case 0x51: return GUI_KEY_PGDN;
    case 0x47: return GUI_KEY_HOME;
    case 0x4F: return GUI_KEY_END;
    case 0x53: return GUI_KEY_DEL;
  }
  return 0;
}

/* 1 se ha tecla, clique ou fechar esperando. Movimento do rato nao conta, nem
 * o soltar do botao: no duplo clique num link, o soltar do segundo clique
 * ficava na fila e interrompia de novo cada conexao (a pagina parava em 5%). */
int gui_input_pending(void) {
  int k;
  if (!gui_ok()) return 0;
  if (gui.ask_close) return 1;
  for (k = 0; k < gui.qn; k++) {
    int t = gui.qt[(gui.qr + k) % GUI_Q];
    if (t == GUI_EV_KEY || t == GUI_EV_DOWN || t == GUI_EV_CLOSE) return 1;
  }
  return 0;
}

static void gq_push(struct gui_win* w, int type, int x, int y, int key) {
  int i;
  if (!w || !w->open) return;
  if (w->qn >= GUI_Q) {
    w->qr = (w->qr + 1) % GUI_Q;
    w->qn--;
  }
  i = (w->qr + w->qn) % GUI_Q;
  w->qt[i] = type;
  w->qx[i] = x;
  w->qy[i] = y;
  w->qk[i] = key;
  w->qn++;
}

/* on 1: teclado em scancodes e movimento cru (emuladores). on 2: so o
 * movimento do rato (GUI_EV_MOVE) com a janela em foco, o teclado e os
 * cliques seguem normais: realce de menu sob o rato (NOTEPAD). */
int gui_raw_set(int on) {
  if (!gui_ok()) return -1;
  gui.raw = on == 2 ? 2 : on ? 1 : 0;
  gui.raw_btn = 0;
  return 0;
}

int gui_clip_set(int on) {
  if (!gui_ok()) return -1;
  gui.clip = on ? 1 : 0;
  return 0;
}

/* Janela com foco em modo cru, ou -1. teclado 1: so o cru de verdade
 * (k_gui_raw(1)); 0: tambem a de so movimento (k_gui_raw(2)). */
static int gui_raw_focus(int teclado) {
  if (!gwins || gui_focus < 0 || gui_focus >= GUI_MAX) return -1;
  if (!gwins[gui_focus].open || !gwins[gui_focus].raw) return -1;
  if (teclado && gwins[gui_focus].raw != 1) return -1;
  return gui_focus;
}

/* k_gui_cursor: a forma que cada janela de programa quer (0 = seta), valida
 * enquanto o pid for o mesmo. Vale com o mouse na area dela e a janela com
 * foco, ou com um botao apertado que comecou nela (arrasto). */
static uint8_t gwin_seta[GUI_MAX];
static uint32_t gwin_seta_pid[GUI_MAX];
int gui_cursor_set(int n) {
  if (!gui_ok() || gui_ix < 0 || gui_ix >= GUI_MAX) return -1;
  if (n < 0 || n >= SETA_N) n = 0;
  gwin_seta[gui_ix] = (uint8_t)n;
  gwin_seta_pid[gui_ix] = gui.pid;
  return 0;
}
/* k_gui_warp: poe a seta em (x, y) do cliente da janela do programa, que
 * precisa estar com o foco (o SetCursorPos dos jogos com a mira presa: a
 * SDL recentraliza o cursor a cada movimento e le a diferenca). */
int gui_warp_set(int x, int y) {
  if (!gui_ok() || gui_ix != gui_focus || gui.min) return -1;
  if (x < 0 || y < 0 || x >= gui.cw || y >= gui.ch) return -1;
  sys_mouse_place(gui.ox + x, gui.oy + gui.title_h + y);
  win_api_dirty = 1;
  return 0;
}
static int seta_quer(void) {
  int rf = gui_raw_focus(0), rx, ry;
  struct gui_win* g;
  if (rf < 0 || !gwin_seta[rf] || gwin_seta_pid[rf] != gwins[rf].pid) return 0;
  g = &gwins[rf];
  if (g->min) return 0;
  if (g->raw_btn) return gwin_seta[rf];
  rx = (int)sys_mx - g->ox;
  ry = (int)sys_my - (g->oy + g->title_h);
  return rx >= 0 && ry >= 0 && rx < g->cw && ry < g->ch ? gwin_seta[rf] : 0;
}
/* Uma vez por volta do laco do WIN, entre quadros. */
static void seta_bomba(void) {
  int n;
  if (!gfx_live || !vt_win_fg()) return;
  n = seta_quer();
  if (n != cur_n) seta_forma(n);
}

/* Movimento cru: junta com o anterior se os botoes nao mudaram. */
static void gq_push_move(struct gui_win* w, int x, int y, int btn) {
  if (w->qn > 0) {
    int last = (w->qr + w->qn - 1) % GUI_Q;
    if (w->qt[last] == GUI_EV_MOVE && w->qk[last] == btn) {
      w->qx[last] = x;
      w->qy[last] = y;
      return;
    }
  }
  gq_push(w, GUI_EV_MOVE, x, y, btn);
}

/* Injeta uma tecla (ASCII) na janela GUI com foco. Usado pelo httpd, para
 * automatizar testes de digito sem teclado fisico. */
int win_api_key(int ch) {
  if (!gwins || gui_focus < 0 || gui_focus >= GUI_MAX || !gwins[gui_focus].open)
    return -1;
  gq_push(&gwins[gui_focus], GUI_EV_KEY, 0, 0, ch);
  win_api_dirty = 1;
  return 0;
}

/* Ctrl+V numa janela de programa que nao trata a area de transferencia: o
 * texto entra como teclas, aos poucos, porque a fila so tem GUI_Q lugares.
 * Quebras de linha e Tab viram espaco (Enter enviaria o campo no meio). */
static char gpaste[CLIP_MAX];
static int gpaste_n, gpaste_i;
static int gpaste_win = -1;

static void gui_paste_pump(void) {
  struct gui_win* w;
  /* a colagem do botao direito no Command anda junto (uma linha por volta) */
  if (cmd_paste_pump(c_wins)) win_api_dirty = 1;
  if (gpaste_win < 0) return;
  if (!gwins || gpaste_win != gui_focus || !gwins[gpaste_win].open) {
    gpaste_win = -1;
    return;
  }
  w = &gwins[gpaste_win];
  if (w->qn >= GUI_Q - 4) return;
  while (gpaste_i < gpaste_n && w->qn < GUI_Q - 4)
    gq_push(w, GUI_EV_KEY, 0, 0, (unsigned char)gpaste[gpaste_i++]);
  if (gpaste_i >= gpaste_n) gpaste_win = -1;
  win_api_dirty = 1;
}

static void gui_paste_start(int gid) {
  int n = clip_get(gpaste, (int)sizeof(gpaste));
  int k, m = 0;
  while (n > 0 && (gpaste[n - 1] == '\n' || gpaste[n - 1] == '\r')) n--;
  for (k = 0; k < n; k++) {
    unsigned char ch = (unsigned char)gpaste[k];
    if (ch == '\r') continue;
    if (ch == '\n' || ch == '\t') ch = ' ';
    if (ch < 32 || ch == 127) continue;
    gpaste[m++] = (char)ch;
  }
  gpaste_n = m;
  gpaste_i = 0;
  gpaste_win = m > 0 ? gid : -1;
  gui_paste_pump();
}


static void gui_q_push(int type, int x, int y, int key) {
  gq_push(&gui, type, x, y, key);
}

static int gui_q_pop(int* ev) {
  int i;
  if (gui.qn <= 0) return 0;
  i = gui.qr;
  ev[0] = gui.qt[i];
  ev[1] = gui.qx[i];
  ev[2] = gui.qy[i];
  ev[3] = gui.qk[i];
  gui.qr = (gui.qr + 1) % GUI_Q;
  gui.qn--;
  return ev[0];
}

/* 1 se o scancode vira uma tecla para o programa. */
static int gui_key_event(uint8_t data, int* key) {
  if (data == 0xE0) {
    gui.e0 = 1;
    return 0;
  }
  if (data == SCANCODE_LSHIFT || data == SCANCODE_RSHIFT) {
    gui.shift = 1;
    return 0;
  }
  if (data == (SCANCODE_LSHIFT | 0x80) || data == (SCANCODE_RSHIFT | 0x80)) {
    gui.shift = 0;
    return 0;
  }
  if (data & 0x80) {
    gui.e0 = 0;
    return 0;
  }
  {
    int was_e0 = gui.e0;
    int k = (was_e0 || keymap_kp_nav(data)) ? gui_key_ext(data) : 0;
    gui.e0 = 0;
    if (!k) {
      int c = was_e0 ? keymap_ext_char(data) : win_keychar(data);
      k = c;
      if (c == '\n') k = '\r';
    }
    if (!k) return 0;
    *key = k;
    return 1;
  }
}

/* run_row e run_col sao do programa que esta rodando: cada tarefa guarda os seus. */
static void console_detach(struct gui_task* t) {
  if (t && !t->con && run_out) {
    t->con_row = run_row;
    t->con_col = run_col;
  }
  kexp_set_console_hook(0);
  kexp_set_textscr(0);
  run_out = 0;
  cons_cap = 0;
}

/* "PROG > arquivo" no Command: a saida da tarefa vai para buf e o arquivo e
 * gravado quando ela acaba (task_reap). */
#define TASK_REDIR_MAX (256u * 1024u)
struct task_redir {
  char* buf;
  uint32_t len;
  int full, discard;
  char name[DRV_PATH];
};
static void cons_puts(const char* s);

static void task_redir_putc(char c) {
  struct task_redir* r;
  if (!gtasks || task_cur < 0 || c == '\f') return;
  r = gtasks[task_cur].redir;
  if (!r) return;
  if (r->len < TASK_REDIR_MAX) r->buf[r->len++] = c;
  else r->full = 1;
}

/* Fim de uma tarefa com "> arquivo": grava o que ela escreveu. */
static void task_redir_save(struct gui_task* t) {
  struct task_redir* r = t->redir;
  int bad = 0;
  if (!r) return;
  t->redir = 0;
  if (!r->discard && file_save(r->name, r->buf, (int)r->len) < 0) bad = 1;
  serial_puts(bad ? "[visual] redirecao: nao gravou " : "[visual] redirecao gravada: ");
  serial_puts(r->name);
  serial_puts("\n");
  if (t->con && (bad || r->full)) {
    struct cmd_con* save = cons_cap;
    cons_cap = t->con;
    if (r->full) cons_puts("redirecao: saida cortada em 256 KB\n");
    if (bad) {
      cons_puts("redirecao: nao gravou ");
      cons_puts(r->name);
      cons_puts("\n");
    }
    cons_cap = save;
  }
  task_free(r->buf);
  task_free(r);
}

/* Na abertura da tarefa: a linha do Command tinha "> arquivo"? */
static void task_redir_take(struct gui_task* t) {
  struct task_redir* r;
  if (!shell_redir_task.name || shell_redir_task.taken) return;
  r = (struct task_redir*)task_mem(sizeof(struct task_redir));
  if (!r) return;
  r->buf = (char*)task_mem(TASK_REDIR_MAX + 1u);
  if (!r->buf) {
    task_free(r);
    return;
  }
  r->len = 0;
  r->full = 0;
  r->discard = shell_redir_task.discard;
  wm_copy_str(r->name, (int)sizeof(r->name), shell_redir_task.name);
  if (shell_redir_task.append && !r->discard) {
    int had = file_load(r->name, r->buf, (int)TASK_REDIR_MAX + 1);
    if (had > 0) r->len = (uint32_t)(had > (int)TASK_REDIR_MAX ? (int)TASK_REDIR_MAX : had);
  }
  t->redir = r;
  shell_redir_task.taken = 1;
}

static void console_attach(struct gui_task* t) {
  if (!t) return;
  if (t->redir) {
    /* saida para o arquivo; sem tela de texto (como o "> arq" fora do WIN) */
    cons_cap = 0;
    kexp_set_console_hook(task_redir_putc);
  } else if (t->con) {
    cons_cap = t->con;
    kexp_set_console_hook(cons_emit);
    if (t->tty) kexp_set_textscr(&tty_ops);
  } else if (t->tty) {
    /* O Command fechou: a saida se perde e k_getc devolve -1 (fim). */
    cons_cap = 0;
    kexp_set_console_hook(cons_emit);
    kexp_set_textscr(&tty_ops);
  } else if (t->run && t->run->used && t->run->st) {
    run_out = t->run->st;
    run_row = t->con_row;
    run_col = t->con_col;
    kexp_set_console_hook(run_add);
  } else if (t->logout) {
    kexp_set_console_hook(syslog_putc);
  }
}

/* O programa fica parado nesta funcao ate o desktop retomar a tarefa.
 * Sem janela propria, gid fica -1: herdar gui_ix fazia o gui_open dele
 * tomar a janela de outro programa. */
static void gui_yield(int wake) {
  struct gui_task* t;
  /* Thread de programa (outra CPU): nao troca a tarefa do WIN, so cede. */
  if (kt_in_thread()) {
    kt_yield_in_thread();
    return;
  }
  if (task_cur < 0 || !host_on) return;
  t = &gtasks[task_cur];
  /* Trocar de tarefa sem o BKL guarda o pid de quem esta com ele (uma thread
   * de outro programa). Um k_* EXP_NOLOCK que espera no mundo sem pegar o
   * BKL (k_cam_frame ate 26/11) cai aqui: avisa uma vez por programa. */
  if (kt_bkl_depth() == 0) {
    static uint32_t warned;
    if (warned != t->cpu.pid + 1u) {
      warned = t->cpu.pid + 1u;
      serial_puts("[visual] gui_yield sem o BKL: ");
      serial_puts(t->path);
      serial_puts("\n");
    }
  }
  t->wake = wake;
  console_detach(t);
  mod_cpu_save(&t->cpu);
  mod_cpu_load(&host_cpu);
  ctx_switch(&t->rsp, host_rsp);
  console_attach(&gtasks[task_cur]);
}

/* k_yield de uma tarefa do WIN. Logo depois de um k_trygetc vazio (mesmo
 * tick ou o seguinte) e um programa esperando tecla em laco (TOP): cede como
 * WAKE_POLL, e o laco do WIN pode emprestar a CPU0 (hlt) em vez de girar.
 * Quem calcula entre um e outro (mais de 1 ms) continua WAKE_BUSY. */
int gui_coop_pause(void) {
  struct gui_task* t;
  int wake = WAKE_BUSY;
  if (task_cur < 0 || !host_on || kt_in_thread()) return 0;
  t = &gtasks[task_cur];
  if (t->poll_t && (uint32_t)irq_ticks() + 1u - t->poll_t <= 1u) wake = WAKE_POLL;
  t->poll_t = 0;
  gui_yield(wake);
  return 1;
}

/* Espera de futex de uma tarefa do WIN (world_wait no kthread.c): cede como
 * WAKE_WAIT ate *addr != val ou ms passarem. Antes cedia como WAKE_BUSY, e
 * cada processo do WINE (o laco do start() espera o ExitProcess de 20 em
 * 20 ms) contava como "calculando": o laco do WIN nunca chegava ao hlt e a
 * CPU0 ficava em 100% com o Claude parado (~15 W, ~82 C no notebook). */
int gui_coop_wait(volatile int* addr, int val, uint32_t ms) {
  struct gui_task* t;
  if (task_cur < 0 || !host_on || kt_in_thread()) return 0;
  t = &gtasks[task_cur];
  t->poll_t = 0;
  t->wait_addr = addr;
  t->wait_val = val;
  t->wait_until = (uint32_t)irq_ticks() + (ms ? ms : 1u);
  gui_yield(WAKE_WAIT);
  t = &gtasks[task_cur];
  t->wait_addr = 0;
  return 1;
}

/* HANG.LOG (kt_hang_text): onde o WIN estava quando o mundo parou. */
void gui_hang_state(int* tc, int* ho, int* wake, const char** path) {
  *tc = task_cur;
  *ho = host_on;
  if (gtasks && task_cur >= 0 && task_cur < TASK_MAX) {
    *wake = gtasks[task_cur].wake;
    *path = gtasks[task_cur].path;
  }
}

/* WAKE_WAIT pronta: o valor mudou ou o prazo venceu */
static int task_wait_ready(const struct gui_task* t) {
  if (!t->wait_addr) return 1;
  if (*t->wait_addr != t->wait_val) return 1;
  return (int32_t)((uint32_t)irq_ticks() - t->wait_until) >= 0;
}

/* WAKE_WAIT acordada: o valor mudou (alguem chamou o futex_wake), nao foi o
 * prazo. Quem espera assim e a thread principal de um programa esperando as
 * threads dele (Firefox: rede, DNS, cache), e cada volta pelo laco do WIN
 * custava ate uma fatia inteira de outra tarefa: ~8 ms medidos com o
 * PINGPONG.EXE num Command, contra microssegundos fora do WIN (2026-11-26). */
static int task_woken(const struct gui_task* t) {
  return t->used && t->wake == WAKE_WAIT && t->wait_addr && *t->wait_addr != t->wait_val;
}

/* ---------- preempcao das janelas de programa ----------
 * As tarefas do WIN sao cooperativas: um programa que calcula sem ceder a vez
 * (layout/JS do Firefox, por exemplo) prendia o laco do WIN, e com ele o
 * mouse, o teclado e a tela. No IRQ0, se a tarefa passou da fatia e o RIP
 * esta no codigo do proprio programa (nunca no kernel ou num driver), ela e
 * tirada da CPU como num k_yield. O estado SSE/AVX vai junto: outro programa
 * pode usa-lo enquanto esta espera. */
#define GUI_SLICE_MS 10
#define XS_MAX 4096
static volatile uint32_t task_slice_t0;
static int xs_mode = -1;      /* -1 = nao sondado, 0 = fxsave, 1 = xsave */
static uint32_t xs_lo, xs_hi; /* XCR0 */
static uint32_t gui_preempts;

/* Tarefa acordada passa na frente (task_pick) e tira a da vez depois de
 * WOKE_PREEMPT_MS em vez da fatia inteira (gui_preempt_tick). Para nao matar
 * de fome quem calcula, as escolhidas por "acordada" so passam na frente
 * enquanto somam menos de GUI_SLICE_MS e menos de WOKE_MAX_PICKS escolhas
 * seguidas (o irq_ticks e de 1 ms: uma acordada que roda microssegundos
 * somaria 0); dai uma volta normal do round-robin zera a conta (tasks_pump). */
#define WOKE_PREEMPT_MS 2
#define WOKE_MAX_PICKS 32
static uint32_t woke_ms;    /* tempo seguido das tarefas escolhidas por "acordada" */
static uint32_t woke_n;     /* ... e quantas escolhas seguidas */
static int pick_woke;       /* a ultima task_pick escolheu por "acordada" */
static uint32_t gui_woke_picks, gui_woke_preempts;

/* SET WINWOKE=0 desliga tudo isso (task_pick, a preempcao de 2 ms e o laco
 * do WIN voltam ao round-robin de antes do build 64), para comparar quando um
 * programa trava. Variavel nova numa struct com guardas (TROCA). */
static struct {
  uint64_t guarda0[4];
  volatile int off;
  uint64_t guarda1[4];
} WK;

void gui_woke_env_changed(void) {
  const char* v = env_get("WINWOKE");
  WK.off = v && v[0] == '0';
}

int gui_woke_off(void) { return WK.off; }

static int woke_budget(void) {
  return !WK.off && woke_ms < GUI_SLICE_MS && woke_n < WOKE_MAX_PICKS;
}

static int tasks_woken_other(int self) {
  int i;
  for (i = 0; i < task_n; i++)
    if (i != self && task_woken(&gtasks[i])) return 1;
  return 0;
}

/* Para o "smp": quantas vezes uma tarefa acordada foi escolhida e quantas
 * tirou a da vez antes do fim da fatia. */
void gui_woke_stats(uint32_t* picks, uint32_t* preempts) {
  if (picks) *picks = gui_woke_picks;
  if (preempts) *preempts = gui_woke_preempts;
}

static void xs_probe(void) {
  uint64_t cr4;
  uint32_t a, b, c, d;
  xs_mode = 0;
  __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
  if (!(cr4 & (1u << 18))) return;              /* OSXSAVE */
  __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0xD), "c"(0));
  if (b == 0 || b > XS_MAX) return;
  __asm__ volatile ("xgetbv" : "=a"(xs_lo), "=d"(xs_hi) : "c"(0));
  xs_mode = 1;
}

/* ---------- entrada esperando e latencia da entrada ----------
 * No tick (1 ms) so se olha se ha entrada esperando: o byte no 8042 ou o
 * relatorio do tablet USB do QEMU. Com entrada esperando, a tarefa GUI e
 * preemptada sem esperar o fim da fatia (gui_preempt_tick). lat_note marca
 * quando o WIN retirou o dado do hardware.
 *
 * WIN_INLAT_LOG 1: a cada 3 s vai para a serial o histograma da latencia
 * (chegada -> WIN le o dado), onde a CPU estava em cada tick (codigo do
 * programa, kernel a pedido dele, WIN) e o tempo do laco do WIN por parte.
 * Foi assim que se achou o LFB uncached (quadro de 38-197 ms). */
#define WIN_INLAT_LOG 0
static volatile uint32_t in_pend_t;   /* tick em que a entrada chegou; 0 = nada */
static uint32_t prof_pump, prof_draw, prof_frames, prof_poll;
#if WIN_INLAT_LOG
static uint32_t lat_n, lat_sum, lat_max, lat_hist[8];
static volatile uint32_t st_user, st_kern, st_host;
static uint32_t lat_rep_t;

static void lat_put(const char* k, uint32_t v) {
  char num[16];
  serial_puts(k);
  int32_to_string((int32_t)v, num, (int)sizeof(num));
  serial_puts(num);
}
#endif

static int input_peek(void) {
  if (ps2in_pending()) return 1;
  if (rit_run) return rq_has();
  if (mouse_abs_mode && tablet_td && !(tablet_td->sts & (1u << 23))) return 1;
  return 0;
}

/* Byte tirado da fila: a latencia conta desde a IRQ que o trouxe. */
static void in_note(uint32_t t) {
  uint32_t p = in_pend_t;
  if (t && (!p || (int32_t)(t - p) < 0)) in_pend_t = t;
  lat_note((uint32_t)irq_ticks());
}

static void lat_note(uint32_t now) {
#if WIN_INLAT_LOG
  static const uint32_t lim[7] = {2, 5, 10, 20, 50, 100, 200};
  uint32_t t0 = in_pend_t, d;
  int b = 0;
  in_pend_t = 0;
  if (t0) {
    d = now - t0;
    while (b < 7 && d >= lim[b]) b++;
    lat_hist[b]++;
    lat_n++;
    lat_sum += d;
    if (d > lat_max) lat_max = d;
  }
  if (now - lat_rep_t < 3000) return;
  lat_rep_t = now;
  if (!lat_n) return;
  lat_put("[inlat] n=", lat_n);
  lat_put(" media=", lat_sum / lat_n);
  lat_put(" max=", lat_max);
  lat_put(" ms | <2:", lat_hist[0]);
  lat_put(" <5:", lat_hist[1]);
  lat_put(" <10:", lat_hist[2]);
  lat_put(" <20:", lat_hist[3]);
  lat_put(" <50:", lat_hist[4]);
  lat_put(" <100:", lat_hist[5]);
  lat_put(" <200:", lat_hist[6]);
  lat_put(" >=200:", lat_hist[7]);
  lat_put(" | ticks prog=", st_user);
  lat_put(" kernel=", st_kern);
  lat_put(" win=", st_host);
  lat_put(" | pump=", prof_pump);
  lat_put(" desenho=", prof_draw);
  lat_put(" quadros=", prof_frames);
  lat_put(" poll=", prof_poll);
  serial_puts("\n");
  lat_n = lat_sum = lat_max = 0;
  for (b = 0; b < 8; b++) lat_hist[b] = 0;
  st_user = st_kern = st_host = 0;
  prof_pump = prof_draw = prof_frames = prof_poll = 0;
#else
  (void)now;
  in_pend_t = 0;
#endif
}

static void gui_preempt_now(struct gui_task* t, int irq);

static void gui_preempt_tick(uint64_t rip) {
  struct gui_task* t;
  if (host_on) {
    if (!in_pend_t && input_peek()) {
      uint32_t now = (uint32_t)irq_ticks();
      in_pend_t = now ? now : 1;
    }
#if WIN_INLAT_LOG
    if (task_cur < 0) st_host++;
    else if (mod_rip_preemptible(rip)) st_user++;
    else st_kern++;
#endif
  }
  if (task_cur < 0 || !host_on || !gtasks || sched_frozen()) return;
  t = &gtasks[task_cur];
  /* WAKE_NONE e a primeira fatia (ainda nao cedeu nenhuma vez): tambem vale.
   * Antes ficava de fora, e um programa que nao cedesse nela nunca mais
   * perdia a vez. */
  if (!t->used || t->wake == WAKE_DEAD) return;
  /* Entrada esperando (tecla, mouse): o WIN precisa da CPU ja, sem esperar a
   * fatia acabar. Outra tarefa acordada por futex tambem, depois de
   * WOKE_PREEMPT_MS (e so enquanto as acordadas tem a vez, ver woke_ms). */
  {
    uint32_t ran = (uint32_t)irq_ticks() - task_slice_t0;
    int early = 0;
    if (!in_pend_t && ran < GUI_SLICE_MS) {
      if (ran < WOKE_PREEMPT_MS || !woke_budget() || !tasks_woken_other(task_cur)) return;
      early = 1;
    }
    if (!mod_rip_preemptible(rip)) return;
    if (early) gui_woke_preempts++;
  }
  gui_preempt_now(t, 1);
}

/* Tira a tarefa t (a da vez) da CPU, com o SSE/AVX dela guardado. irq: veio
 * do IRQ0 (IF=0). */
static void gui_preempt_now(struct gui_task* t, int irq) {
  uint8_t* xs;
  int i;
  if (xs_mode < 0) xs_probe();
  /* Fora da pilha do programa: a de uma thread do Firefox pode ser pequena.
   * Uma area por tarefa basta: ela so e preemptada uma vez de cada vez. */
  if (!t->xs_raw) t->xs_raw = (uint8_t*)task_mem(XS_MAX + 64);
  if (!t->xs_raw) return;
  xs = (uint8_t*)(((uintptr_t)t->xs_raw + 63) & ~(uintptr_t)63);
  if (xs_mode) {
    for (i = 512; i < 576; i++) xs[i] = 0;      /* cabecalho XSAVE */
    __asm__ volatile ("xsave %0" : "=m"(*(uint8_t(*)[XS_MAX])xs) : "a"(xs_lo), "d"(xs_hi) : "memory");
  } else {
    __asm__ volatile ("fxsave %0" : "=m"(*(uint8_t(*)[512])xs) : : "memory");
  }
  gui_preempts++;
  /* O EOI ja foi: com IF=1 o desktop roda normal. Um IRQ aqui dentro cai no
   * kernel (RIP fora do programa) e so conta o tick. */
  if (irq) __asm__ volatile ("sti");
  gui_yield(WAKE_BUSY);
  if (irq) __asm__ volatile ("cli");
  if (xs_mode) {
    __asm__ volatile ("xrstor %0" : : "m"(*(uint8_t(*)[XS_MAX])xs), "a"(xs_lo), "d"(xs_hi) : "memory");
  } else {
    __asm__ volatile ("fxrstor %0" : : "m"(*(uint8_t(*)[512])xs) : "memory");
  }
}

/* Fim de um k_* de um programa no mundo (kt_thunk_leave), com o BKL. O IRQ0
 * so tira a vez de quem esta no codigo do proprio programa: um programa que
 * vive dentro dos k_* (chamada atras de chamada, ou esperando o BKL que as
 * threads do WINE disputam) quase nunca e pego ali, e o WIN inteiro parava
 * com ele (AIPANEL, 09/12/2026). Aqui vale a mesma regra do IRQ0, com o
 * endereco de volta no lugar do RIP. */
#define API_EXEC_MS 30000u
volatile uint32_t api_exec_t0;   /* httpd.c: tick em que a API abriu a linha; 0 = nenhuma */

static uint32_t api_exec_max(void) {
  const char* v = env_get("APITEMPO");   /* segundos; 0 = sem limite */
  uint32_t n = 0;
  if (!v || v[0] < '0' || v[0] > '9') return API_EXEC_MS;
  while (*v >= '0' && *v <= '9' && n < 86400u) n = n * 10u + (uint32_t)(*v++ - '0');
  return n * 1000u;
}

void gui_world_leave(uint64_t ret) {
  struct gui_task* t;
  uint32_t now;
  uint64_t fl;
  if (!host_on) return;
  now = (uint32_t)irq_ticks();
  if (task_cur < 0) {
    /* programa que a API do SODOS abriu direto no laco do WIN: o desktop
     * espera por ele. Passou do prazo, sai como num Ctrl+C (o DISKSYNC, que
     * nunca termina, prendeu o WIN em 09/12/2026). */
    uint32_t max;
    if (!api_exec_t0 || now - api_exec_t0 < 1000u) return;
    max = api_exec_max();
    if (!max || now - api_exec_t0 < max || !mod_rip_preemptible(ret)) return;
    serial_puts("[api] programa preso no laco do WIN: encerrado\n");
    puts_k("\n*** Encerrado: segurou o WIN tempo demais. Use COMMAND (ou SET APITEMPO).\n");
    mod_exit(MOD_EXIT_BREAK);
    return;
  }
  if (!in_pend_t && now - task_slice_t0 < GUI_SLICE_MS) return;
  /* O sched_in_yield nao conta: a primeira fatia de um programa aberto pela
   * API roda com ele ligado (httpd_poll dentro do sched_yield). */
  if (!gtasks || sched_frozen() || fs_held_by_me()) return;
  t = &gtasks[task_cur];
  if (!t->used || t->wake == WAKE_DEAD) return;
  __asm__ volatile ("pushfq; popq %0" : "=r"(fl));
  if (!(fl & 0x200u) || !mod_rip_preemptible(ret)) return;
  gui_preempt_now(t, 0);
}

/* Olhada na fila sem esperar (k_gui_event com prazo 0) que achou a fila
 * vazia: so cede a vez depois de GUI_POLL_FREE olhadas ou GUI_POLL_FREE_MS
 * na mesma vez da tarefa. O Firefox olha a fila entre um evento do Gecko e
 * outro (nsBaseAppShell -> PumpEvents): ceder sempre custava uma volta do
 * laco do WIN (ate o proximo tique, ~1 ms) por evento, milhares por pagina.
 * Quem so fica olhando a fila em laco ainda cede logo, e a preempcao do IRQ0
 * (entrada esperando, fim da fatia) vale para o resto. A contagem recomeca a
 * cada vez (task_slice_t0 muda quando a tarefa volta a CPU). */
#define GUI_POLL_FREE 64
#define GUI_POLL_FREE_MS 2
static uint32_t poll_free_t0;
static int poll_free_n;

static int gui_event_coop(int* ev, int timeout_ms) {
  uint32_t t0 = net_ms();
  int i;
  for (i = 0; i < 4; i++) ev[i] = 0;
  if (!gui_ok()) {
    /* sem janela: quem insiste num laco nao pode prender o WIN. A volta
     * tambem repoe a janela corrente (gui_ix) da tarefa. */
    gui_yield(WAKE_POLL);
    if (!gui_ok()) return -1;
  }
  for (;;) {
    if (gui.ask_close) {
      gui.ask_close = 0;
      ev[0] = GUI_EV_CLOSE;
      return GUI_EV_CLOSE;
    }
    if (gui_q_pop(ev)) return ev[0];
    if (timeout_ms == 0) {
      if (poll_free_t0 != task_slice_t0) {
        poll_free_t0 = task_slice_t0;
        poll_free_n = 0;
      }
      if (++poll_free_n <= GUI_POLL_FREE &&
          (uint32_t)irq_ticks() - task_slice_t0 < GUI_POLL_FREE_MS)
        return GUI_EV_NONE;
      gui_yield(WAKE_POLL);
      if (!gui_ok()) return -1;
      if (gui.ask_close) {
        gui.ask_close = 0;
        ev[0] = GUI_EV_CLOSE;
        return GUI_EV_CLOSE;
      }
      if (gui_q_pop(ev)) return ev[0];
      return GUI_EV_NONE;
    }
    if (timeout_ms > 0) {
      /* WAKE_BLOCK so acorda com evento: o prazo nunca venceria */
      if ((int)(net_ms() - t0) >= timeout_ms) return GUI_EV_NONE;
      gui_yield(WAKE_POLL);
    } else {
      gui_yield(WAKE_BLOCK);
    }
    if (!gui_ok()) return -1;
  }
}

/* Espera um evento ate timeout_ms (-1 = sem limite). 0 = nada aconteceu. */
int gui_event(int* ev, int timeout_ms) {
  /* Thread de programa: so tira da fila da janela dela, sem esperar (quem
   * espera e o k_gui_event, fora do gui_thread_enter). O caminho sem WIN
   * abaixo le o teclado e o mouse direto: e so do mundo. */
  if (kt_in_thread()) {
    ev[0] = ev[1] = ev[2] = ev[3] = 0;
    if (!gui_ok()) return -1;
    if (gui.ask_close) {
      gui.ask_close = 0;
      ev[0] = GUI_EV_CLOSE;
      return GUI_EV_CLOSE;
    }
    return gui_q_pop(ev);
  }
  if (host_on && task_cur >= 0) return gui_event_coop(ev, timeout_ms);
  uint32_t t0 = net_ms();
  int i;
  for (i = 0; i < 4; i++) ev[i] = 0;
  if (!gui.open) return -1;
  for (;;) {
    uint8_t scb = 0;
    int from_abs = 0;
    int kind;
    if (gui.ask_close) {
      gui.ask_close = 0;
      ev[0] = GUI_EV_CLOSE;
      return GUI_EV_CLOSE;
    }
    if (gui_q_pop(ev)) return ev[0];
    kind = input_poll(gui.pkt, &gui.pkt_idx, &scb, &from_abs);
    if (kind < 0) {
      if (timeout_ms >= 0 && (int)(net_ms() - t0) >= timeout_ms) return GUI_EV_NONE;
      __asm__ volatile ("pause");
      continue;
    }
    if (kind == 0 && gui.raw == 1) {
      ev[0] = GUI_EV_SCAN;
      ev[3] = scb;
      return GUI_EV_SCAN;
    }
    if (kind == 1) {
      int left, right, x, y;
      int dz = mouse_wheel();
      if (!from_abs)
        sys_mouse_place(sys_mx + (int8_t)gui.pkt[1], sys_my - (int8_t)gui.pkt[2]);
      if (chrome_menu && *chrome_menu) gui_present();
      else cursor_draw((int)sys_mx, (int)sys_my, sys_cursor_col());
      left = gui.pkt[0] & 1;
      right = (gui.pkt[0] >> 1) & 1;
      x = (int)sys_mx - gui.ox;
      y = (int)sys_my - (gui.oy + gui.title_h);
      ev[1] = x;
      ev[2] = y;
      if (gui.raw == 1 && !gui.drag) {
        int btn = gui.pkt[0] & 7;
        int inside = x >= 0 && y >= 0 && x < gui.cw && y < gui.ch;
        if (inside || gui.raw_btn) {
          gui.raw_btn = btn && (gui.raw_btn || inside);
          ev[0] = GUI_EV_MOVE;
          ev[3] = btn;
          return GUI_EV_MOVE;
        }
      }
      if (gui.drag) {
        if (left) {
          gui_move_to((int)sys_mx, (int)sys_my);
          gui_present();
        } else {
          gui.drag = 0;
          gui.prev_left = 0;
        }
        continue;
      }
      if ((left || right) && !gui.prev_left) {
        int close_s = gui.title_h - 4;
        int hit = 0;
        gui.prev_left = 1;
        tb_direito = right && !left;
        if (chrome_click) hit = chrome_click((int)sys_mx, (int)sys_my);
        tb_direito = 0;
        if (hit == 2) {
          ev[0] = GUI_EV_CLOSE;
          return GUI_EV_CLOSE;
        }
        if (hit == 1) {
          gui_present();
          continue;
        }
        if (wm_pt((int)sys_mx, (int)sys_my, gui.ox + gui.cw - close_s - 2, gui.oy + 2,
                  close_s, close_s)) {
          ev[0] = GUI_EV_CLOSE;
          return GUI_EV_CLOSE;
        }
        if (wm_pt((int)sys_mx, (int)sys_my, gui.ox, gui.oy, gui.cw, gui.title_h)) {
          gui.drag = 1;
          gui.drag_ox = (int)sys_mx - gui.ox;
          gui.drag_oy = (int)sys_my - gui.oy;
          continue;
        }
        if (y < 0 || x < 0 || x >= gui.cw || y >= gui.ch) continue;
        ev[0] = GUI_EV_DOWN;
        ev[3] = left ? 1 : 2;
        return GUI_EV_DOWN;
      }
      if (!left && !right && gui.prev_left) {
        gui.prev_left = 0;
        ev[0] = GUI_EV_UP;
        return GUI_EV_UP;
      }
      if (left && gui.prev_left && (from_abs || (int8_t)gui.pkt[1] || (int8_t)gui.pkt[2])) {
        ev[0] = GUI_EV_DRAG;
        return GUI_EV_DRAG;
      }
      if (dz && x >= 0 && y >= 0 && x < gui.cw && y < gui.ch) {
        ev[0] = GUI_EV_WHEEL;
        ev[3] = dz;
        return GUI_EV_WHEEL;
      }
      continue;
    }
    {
      int k = 0;
      if (!gui_key_event(scb, &k)) continue;
      ev[0] = GUI_EV_KEY;
      ev[3] = k;
      return GUI_EV_KEY;
    }
  }
}

/* Esvazia a fila do controlador. O cursor acompanha cada pacote.
 * So tecla, clique novo e fechar entram na fila: o soltar do clique que
 * comecou o carregamento nao pode cancela-lo. */
static void gui_idle(void) {
  int n, moved = 0, touch = 0, dragged = 0;
  if (!gui.open || gui_painting) return;
  for (n = 0; n < 24; n++) {
    uint8_t scb = 0;
    int from_abs = 0;
    int kind = input_poll(gui.pkt, &gui.pkt_idx, &scb, &from_abs);
    if (kind < 0) break;
    if (kind == 0) {
      int key = 0;
      if (gui.raw == 1) gui_q_push(GUI_EV_SCAN, 0, 0, scb);
      else if (gui_key_event(scb, &key)) gui_q_push(GUI_EV_KEY, 0, 0, key);
      continue;
    }
    moved = 1;
    {
      int dz = mouse_wheel();
      if (!from_abs)
        sys_mouse_place(sys_mx + (int8_t)gui.pkt[1], sys_my - (int8_t)gui.pkt[2]);
      if (gui.raw == 1 && !gui.drag) {
        int rx = (int)sys_mx - gui.ox, ry = (int)sys_my - (gui.oy + gui.title_h);
        int btn = gui.pkt[0] & 7;
        int inside = rx >= 0 && ry >= 0 && rx < gui.cw && ry < gui.ch;
        if (inside || gui.raw_btn) {
          gui.raw_btn = btn && (gui.raw_btn || inside);
          gq_push_move(&gui, rx, ry, btn);
          continue;
        }
      }
      if (dz) {
        int wx = (int)sys_mx - gui.ox, wy = (int)sys_my - (gui.oy + gui.title_h);
        if (wx >= 0 && wy >= 0 && wx < gui.cw && wy < gui.ch) gui_q_push(GUI_EV_WHEEL, wx, wy, dz);
      }
    }
    {
      int left = gui.pkt[0] & 1;
      int right = (gui.pkt[0] >> 1) & 1;
      if ((left || right) && !gui.prev_left) menu_fora((int)sys_mx, (int)sys_my);
      if ((left || right) && !gui.prev_left) {
        int close_s = gui.title_h - 4;
        int x = (int)sys_mx - gui.ox;
        int y = (int)sys_my - (gui.oy + gui.title_h);
        int hit = 0;
        gui.prev_left = 1;
        tb_direito = right && !left;
        if (chrome_click) hit = chrome_click((int)sys_mx, (int)sys_my);
        tb_direito = 0;
        if (hit == 2) {
          gui_q_push(GUI_EV_CLOSE, 0, 0, 0);
          touch = 1;
        } else if (hit == 1) {
          touch = 1;
        } else if (wm_pt((int)sys_mx, (int)sys_my, gui.ox + gui.cw - close_s - 2,
                         gui.oy + 2, close_s, close_s)) {
          gui_q_push(GUI_EV_CLOSE, 0, 0, 0);
        } else if (wm_pt((int)sys_mx, (int)sys_my, gui.ox, gui.oy, gui.cw, gui.title_h)) {
          gui.drag = 1;
          gui.drag_ox = (int)sys_mx - gui.ox;
          gui.drag_oy = (int)sys_my - gui.oy;
        } else if (y >= 0 && x >= 0 && x < gui.cw && y < gui.ch) {
          gui_q_push(GUI_EV_DOWN, x, y, left ? 1 : 2);
        }
      } else if (gui.drag && left) {
        gui_move_to((int)sys_mx, (int)sys_my);
        dragged = 1;
      } else if (!left && !right) {
        gui.drag = 0;
        gui.prev_left = 0;
      }
    }
  }
  if (touch || dragged) gui_present();
  else if (moved) cursor_draw((int)sys_mx, (int)sys_my, sys_cursor_col());
}

static int g_drag = -1;
static int g_drag_ox, g_drag_oy;
/* janela de programa sendo redimensionada pelo canto (contorno g_rs_*) */
static int g_rs = -1;
static int g_rs_x, g_rs_y, g_rs_w, g_rs_h;
static int g_cap = -1;
static int g_rcap = -1; /* janela de programa que recebeu o botao direito */

/* ---------------------------------------------------------------------------
 * Arrastar e soltar entre janelas (2026-11-29, k_gui_dnd). O EXPLORER, com o
 * botao apertado num item e o rato longe do ponto do clique, chama
 * gui_dnd(1, caminho): o WIN desenha o item seguindo a seta (dnd_desenha) e,
 * no soltar, decide o destino (dnd_soltar): a propria janela (o programa
 * trata), outra janela de programa (GUI_EV_DROP la, com o caminho em
 * gui_dnd(3)), a barra de tarefas (o WIN fixa) ou o desktop (o programa
 * move/copia para a pasta do desktop ou para a pasta do desktop sob a seta).
 * Estado em struct com guardas nas pontas (TROCA).
 * ------------------------------------------------------------------------- */
#define DND_PATH 300
static struct {
  uint32_t g0;
  int on;              /* 1 = levando um item */
  int src;             /* janela de origem (gwins) */
  int dir;             /* o item e pasta */
  int x, y;            /* seta na tela, para redesenhar so quando muda */
  int res, res_src;    /* resultado do ultimo soltar e para quem */
  int rx, ry;          /* ponto do soltar (tela) */
  int to;              /* janela que recebeu o GUI_EV_DROP */
  int got_dir;
  char path[DND_PATH];
  char res_dir[DND_PATH];
  char got[DND_PATH];  /* o que caiu na janela to */
  uint32_t g1;
} dnd = { 0x444E4430u, 0, -1, 0, 0, 0, 0, -1, 0, 0, -1, 0, {0}, {0}, {0}, 0x444E4431u };

static void dnd_desk_pos(const char* name);

static void dnd_cp(char* d, const char* s, int max) {
  int i = 0;
  while (s && s[i] && i < max - 1) {
    d[i] = s[i];
    i++;
  }
  d[i] = 0;
}

int gui_dnd(int op, char* buf, int max) {
  int r;
  if (!gui_ok()) return -1;
  switch (op) {
    case 0:
      if (dnd.on && dnd.src == gui_ix) {
        dnd.on = 0;
        win_api_dirty = 1;
      }
      return 0;
    case 1:
      if (!buf || !buf[0]) return -1;
      if (g_cap != gui_ix) return -2; /* o botao ja soltou (ou nao e desta janela) */
      dnd_cp(dnd.path, buf, DND_PATH);
      dnd.dir = max ? 1 : 0;
      dnd.src = gui_ix;
      dnd.res = GUI_DND_NADA;
      dnd.res_src = -1;
      dnd.x = (int)sys_mx;
      dnd.y = (int)sys_my;
      dnd.on = 1;
      win_api_dirty = 1;
      return 0;
    case 2:
      if (dnd.on && dnd.src == gui_ix) return GUI_DND_NADA;
      if (dnd.res_src != gui_ix) return GUI_DND_NADA;
      if (buf && max > 0) dnd_cp(buf, dnd.res_dir, max);
      r = dnd.res;
      dnd.res = GUI_DND_NADA;
      dnd.res_src = -1;
      return r;
    case 3:
      if (dnd.to != gui_ix || !dnd.got[0]) return -1;
      if (buf && max > 0) dnd_cp(buf, dnd.got, max);
      return dnd.got_dir;
    case 4:
      if (!buf || !buf[0]) return -1;
      dnd_desk_pos(buf);
      return 0;
  }
  return -1;
}

static void task_arm(struct gui_task* t, void (*fn)(void)) {
  uintptr_t top = ((uintptr_t)t->stack + TASK_STACK) & ~(uintptr_t)15;
  uint64_t* sp = (uint64_t*)top;
  /* 8 qwords: 6 registros, o endereco de fn, e um byte de alinhamento.
   * ctx_switch desempilha 6 e da ret; rsp fica % 16 == 8. */
  sp -= 8;
  sp[0] = sp[1] = sp[2] = sp[3] = sp[4] = sp[5] = 0;
  sp[6] = (uint64_t)(uintptr_t)fn;
  t->rsp = (uint64_t)(uintptr_t)sp;
}

static void cmd_refocus(struct cmd_con* c);

/* Pastas da tarefa ti (0 = nao tem: aberta antes deste kernel, ou sem
 * memoria; usa as em uso, como antes). */
static struct drives_state* task_drv(int ti) {
  return (DV.task && ti >= 0 && ti < TASK_MAX) ? DV.task[ti] : 0;
}

/* Tarefa nova em ti: pastas proprias, copia das em uso (as do Command que a
 * abriu, as do desktop) ou das de quem pediu a abertura. */
static void task_drv_new(int ti, int from_launch) {
  struct drives_state* s;
  if (!DV.task) {
    DV.task = (struct drives_state**)task_mem(sizeof(struct drives_state*) * TASK_MAX);
    if (!DV.task) return;
    gui_zero(DV.task, (uint32_t)(sizeof(struct drives_state*) * TASK_MAX));
  }
  s = DV.task[ti];
  if (!s) s = (struct drives_state*)task_mem(sizeof(struct drives_state));
  DV.task[ti] = s;
  if (!s) {
    serial_puts("[visual] sem memoria para as pastas do programa: usa as em uso\n");
    return;
  }
  if (from_launch) launch_drv_take(s);
  else drives_state_save(s);
}

/* Programa que ja rodava quando o kernel foi trocado (TROCA): nasceu sem
 * pastas proprias e o cd dele (o do Claude no WINE, a cada comando) mudava
 * as do desktop, e o das threads dele as de quem estivesse rodando. Na
 * proxima fatia ganha as suas, copia das em uso. Sem memoria, tenta de novo
 * na outra fatia, calado. */
static void task_drv_adopt(int ti) {
  struct drives_state* s;
  if (task_drv(ti)) return;
  if (!DV.task) {
    DV.task = (struct drives_state**)task_mem(sizeof(struct drives_state*) * TASK_MAX);
    if (!DV.task) return;
    gui_zero(DV.task, (uint32_t)(sizeof(struct drives_state*) * TASK_MAX));
  }
  s = (struct drives_state*)task_mem(sizeof(struct drives_state));
  if (!s) return;
  drives_state_save(s);
  DV.task[ti] = s;
  drives_set_thread_state(gui_thread_drv);   /* sem gui_ensure desde a troca */
}

/* Solta as pastas da tarefa ti. Se o mundo ainda as usasse (nao deveria: a
 * tarefa so sai pelo laco do WIN), volta para as da tela em vez de ficar
 * apontando para memoria livre. */
static void task_drv_free(int ti) {
  struct drives_state* s = task_drv(ti);
  if (!s) return;
  if (drives_state_cur() == s) {
    serial_puts("[visual] pastas da tarefa ainda em uso ao sair\n");
    drives_state_use(0);
  }
  DV.task[ti] = 0;
  task_free(s);
}

/* Thread de programa (outra CPU): a unidade e as pastas do programa dela.
 * O mundo pode estar no laco do WIN ou em outro programa nessa hora (as
 * threads do Claude no WINE trocavam a pasta de um Command qualquer). A
 * thread segura o BKL: gtasks nao muda enquanto isto roda. */
static struct drives_state* gui_thread_drv(void) {
  uint32_t pid = kt_cur_pid();
  int i;
  if (!pid || !host_on || !gtasks || !DV.task) return 0;
  for (i = 0; i < task_n; i++) {
    struct gui_task* t = &gtasks[i];
    uint32_t tp;
    if (!t->used || !DV.task[i] || t->wake == WAKE_DEAD) continue;
    tp = i == task_cur ? mod_current_pid() : t->cpu.pid;
    if (tp && mod_chain_has(tp, pid)) return DV.task[i];
  }
  return 0;
}

/* ---------- janelas a mais de um programa (k_gui_win_*) ----------
 * O WIN da uma janela por tarefa (gtasks[].gid). Um programa com varias
 * janelas de topo (Firefox: Ctrl+N) abre as outras com gui_win_open: cada
 * uma tem o seu retangulo, a sua fila e o seu botao na barra; o programa le a
 * fila de cada uma (gui_win_event, sem esperar) e desenha em cada uma pelo
 * numero (o mesmo da principal em gui_win_id). Fecham com o programa. */

/* A janela g e do programa que chama (o mundo ou uma thread dele)? */
static int gui_win_mine(int g) {
  if (!gwins || !gtasks || g < 0 || g >= GUI_MAX || !gwins[g].open) return 0;
  if (kt_in_thread()) return gwins[g].pid && gwins[g].pid == kt_cur_pid();
  if (task_cur < 0) return 0;
  return gtasks[task_cur].gid == g || GOWN(g) == task_cur + 1;
}

/* A janela corrente passa a ser g. Devolve o que gui_win_leave repoe, ou -2
 * se a janela nao e de quem chama. A thread segura o BKL, como no
 * gui_thread_enter: ninguem ve o gui_ix trocado. */
int gui_win_enter(int g) {
  int save;
  if (!gui_win_mine(g)) return -2;
  save = gui_ix;
  gui_ix = g;
  return save;
}

void gui_win_leave(int save) {
  if (save != -2) gui_ix = save;
}

/* Numero da janela principal de quem chama (-1: sem janela). */
int gui_win_id(void) {
  int g;
  if (!gwins || !gtasks) return -1;
  if (kt_in_thread()) {
    g = gui_thread_enter();
    if (g == -1) return -1;
    {
      int me = gui_ix;
      gui_thread_leave(g);
      return me;
    }
  }
  if (task_cur < 0) return -1;
  g = gtasks[task_cur].gid;
  return g >= 0 && g < GUI_MAX && gwins[g].open ? g : -1;
}

/* 1 se a janela da frente do WIN (gui_focus) e de quem chama: a principal ou
 * uma a mais, do mesmo pid. O WINE.DLL pergunta para mandar WM_KILLFOCUS e
 * WM_SETFOCUS quando o usuario troca de janela no WIN (o winit do WordCraft
 * apaga o cursor de texto sem o foco). */
int gui_foco_meu(void) {
  int me = gui_win_id();
  if (me < 0 || gui_focus < 0 || gui_focus >= GUI_MAX || !gwins[gui_focus].open) return 0;
  return gwins[gui_focus].pid == gwins[me].pid;
}

/* Abre mais uma janela para a tarefa (so o mundo). Devolve o numero dela. */
int gui_win_open(const char* title) {
  int g0, save, rc, g;
  if (!gui_ensure() || !gui_owner || kt_in_thread() || task_cur < 0) return -1;
  g0 = gtasks[task_cur].gid;
  if (g0 < 0 || g0 >= GUI_MAX || !gwins[g0].open) {
    /* sem a principal: esta vira a principal */
    rc = gui_open(title);
    return rc == 0 ? gui_ix : -1;
  }
  save = gui_ix;
  gtasks[task_cur].gid = -1;   /* o gui_open nao reaproveita a principal */
  rc = gui_open(title);
  g = gui_ix;
  gtasks[task_cur].gid = g0;
  gui_ix = save;
  if (rc != 0 || g == g0 || g < 0 || g >= GUI_MAX) return -1;
  gui_owner[g] = task_cur + 1;
  serial_puts("[visual] janela a mais\n");
  return g;
}

/* Fecha uma janela a mais (a principal fecha com k_gui_close). */
int gui_win_close(int g) {
  int save, g0;
  if (kt_in_thread() || task_cur < 0 || !gwins || g < 0 || g >= GUI_MAX) return -1;
  if (GOWN(g) != task_cur + 1 || !gwins[g].open) return -1;
  save = gui_ix;
  gui_ix = g;
  gui_close();
  gui_ix = save;
  /* o foco volta para a principal, nao para o desktop */
  g0 = gtasks[task_cur].gid;
  if (gui_focus < 0 && g0 >= 0 && g0 < GUI_MAX && gwins[g0].open && !gwins[g0].min) {
    gui_focus = g0;
    gwins[g0].z = ++zseq;
  }
  win_api_dirty = 1;
  return 0;
}

/* Proximo evento da janela g, sem esperar: 0 = nada, -1 = nao e dela. */
int gui_win_event(int g, int* ev) {
  int s, r;
  ev[0] = ev[1] = ev[2] = ev[3] = 0;
  s = gui_win_enter(g);
  if (s == -2) return -1;
  if (gui.ask_close) {
    gui.ask_close = 0;
    ev[0] = GUI_EV_CLOSE;
    r = GUI_EV_CLOSE;
  } else {
    r = gui_q_pop(ev);
  }
  gui_win_leave(s);
  return r;
}

/* Fecha as janelas a mais da tarefa ti (o programa saiu). */
static void gui_close_extras(int ti) {
  int g, save;
  if (!gui_owner || !gwins) return;
  for (g = 0; g < GUI_MAX; g++) {
    if (gui_owner[g] != ti + 1) continue;
    if (gwins[g].open) {
      /* gui_close so fecha janela da tarefa corrente: passa a ser dela */
      if (task_cur >= 0) gui_owner[g] = task_cur + 1;
      save = gui_ix;
      gui_ix = g;
      gui_close();
      gui_ix = save;
    }
    gui_owner[g] = 0;
  }
}

static void task_reap(int ti) {
  struct gui_task* t = &gtasks[ti];
  task_redir_save(t);
  if (t->gid >= 0 && t->gid < GUI_MAX && gwins[t->gid].open) {
    int save = gui_ix;
    gui_ix = t->gid;
    gui_close();
    gui_ix = save;
  }
  gui_close_extras(ti);
  if (t->con) cmd_refocus(t->con);
  if (t->stack) task_free(t->stack);
  t->stack = 0;
  if (t->xs_raw) task_free(t->xs_raw);
  t->xs_raw = 0;
  if (t->argbig) task_free(t->argbig);
  t->argbig = 0;
  if (t->tty) {
    if (t->con && t->con->tty == t->tty) t->con->tty = 0;
    task_free(t->tty);
  }
  t->tty = 0;
  task_drv_free(ti);
  t->run = 0;
  t->con = 0;
  t->used = 0;
  t->wake = WAKE_NONE;
  t->gid = -1;
}

/* ---------- encerrar programas a forca (KILL, KILLALL, DEL no TOP) ----------
 * Pedidos de qualquer lugar (comando, k_kill de um programa) vao para uma fila
 * e o laco do WIN atende: so ele pode fechar janelas e soltar a pilha de uma
 * tarefa que nao esta rodando. mod_kill solta a memoria do programa (heap,
 * imagem, DLLs, threads, memoria virtual, soquetes). */
#define KILLQ_MAX 16
static volatile uint32_t killq[KILLQ_MAX];
static volatile int killq_n, killq_all;
static volatile uint32_t killq_keep;   /* quem pediu o KILLALL nao morre */
static volatile uint32_t killq_req, killq_ack;
static volatile int killq_count;       /* tarefas encerradas no ultimo pedido */
/* Pedidos sem espera (isr.c: falta numa thread de programa sem entrada de
 * falhas). A thread morre na hora e o processo inteiro sai na proxima volta
 * do laco do WIN; sem isso so a thread morria e o resto do programa ficava
 * esperando por ela (ou a falha virava tela azul). Separado do killq_req para
 * nao trocar o ack de um win_kill que espera. */
static volatile uint32_t killq_async[KILLQ_MAX];

/* Do isr (IF desligado, qualquer CPU): nao espera nem chama nada. 1 se o
 * pedido ficou na fila. */
int win_kill_async(uint32_t pid) {
  int i;
  if (!pid || !host_on || !gtasks) return 0;
  for (i = 0; i < KILLQ_MAX; i++)
    if (__atomic_load_n(&killq_async[i], __ATOMIC_ACQUIRE) == pid) return 1;
  for (i = 0; i < KILLQ_MAX; i++) {
    uint32_t vazio = 0;
    if (__atomic_compare_exchange_n(&killq_async[i], &vazio, pid, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
      return 1;
  }
  return 0;
}

/* Tarefa sendo encerrada (task_force_kill): um aninhado que esta na cadeia
 * de outra tarefa fica para ela (mod_kill_tree). */
static int kill_tree_ti = -1;
static int pid_other_task(uint32_t c) {
  int j;
  for (j = 0; j < task_n; j++) {
    uint32_t p = gtasks[j].cpu.pid;
    if (j == kill_tree_ti || !gtasks[j].used || !p) continue;
    if (mod_chain_has(c, p) || mod_chain_has(p, c)) return 1;
  }
  return 0;
}

static int task_force_kill(int ti) {
  struct gui_task* t = &gtasks[ti];
  uint32_t pid = t->cpu.pid;
  if (!t->used || ti == task_cur) return 0;
  serial_puts("[visual] encerrando a forca a tarefa ");
  serial_puts(t->path);
  serial_puts("\n");
  /* com os aninhados: o EXE que um BAT rodava saia do kill so com o BAT */
  if (t->wake != WAKE_DEAD && t->wake != WAKE_NONE && pid) {
    kill_tree_ti = ti;
    mod_kill_tree(pid, pid_other_task);
    kill_tree_ti = -1;
  }
  if (t->run) { /* a janela de saida do programa fecha junto */
    t->run->auto_close = 1;
    run_close_pending = 1;
  }
  task_reap(ti);
  return 1;
}

static void killq_service(void) {
  int i, n = 0, k;
  uint32_t req = killq_req;
  /* LIMPA (shell/cmd_limpa.c): todas as tarefas, inclusive as de inicio,
   * saem ja (sem esperar o programa fechar sozinho) e o WIN fecha; o
   * vt_select do vt_win_entry recomeca as telas. */
  if (gtasks && limpa_pending() == 1) {
    for (i = 0; i < task_n; i++)
      if (gtasks[i].used && gtasks[i].cpu.pid) n += task_force_kill(i);
    (void)wine_reset_if_idle();
    serial_puts("[visual] LIMPA: tarefas encerradas: ");
    serial_hex32((uint32_t)n);
    serial_puts("; fechando o WIN\n");
    limpa_win_closing();
    chrome_leave = 1;
    n = 0;
  }
  if (gtasks) {
    int na = 0;
    for (k = 0; k < KILLQ_MAX; k++) {
      uint32_t want = __atomic_exchange_n(&killq_async[k], 0u, __ATOMIC_ACQ_REL);
      if (!want) continue;
      serial_puts("[visual] falta numa thread: encerrando o processo pid=");
      serial_hex32(want);
      serial_puts("\n");
      for (i = 0; i < task_n; i++)
        if (gtasks[i].used && gtasks[i].cpu.pid && mod_chain_has(gtasks[i].cpu.pid, want))
          na += task_force_kill(i);
    }
    if (na) (void)wine_reset_if_idle();
  }
  if (!gtasks || req == killq_ack) return;
  if (killq_all) {
    uint32_t mark;
    /* ninguem abriu nada ainda: tudo o que roda e do inicio */
    if (!mod_boot_mark()) mod_mark_boot();
    mark = mod_boot_mark();
    for (i = 0; i < task_n; i++) {
      uint32_t pid, root;
      if (!gtasks[i].used || i == task_cur) continue;
      pid = gtasks[i].cpu.pid;
      if (!pid) continue;                                /* comando interno */
      if (killq_keep && mod_chain_has(killq_keep, pid)) continue; /* quem pediu */
      root = mod_root_pid(pid);
      if (mark && root < mark) continue;                 /* programa de inicio */
      n += task_force_kill(i);
    }
  }
  for (k = 0; k < killq_n; k++) {
    uint32_t want = killq[k];
    int m = 0;
    /* want na cadeia da tarefa, ou aninhado abaixo do pid guardado nela */
    for (i = 0; i < task_n; i++)
      if (gtasks[i].used && gtasks[i].cpu.pid &&
          (mod_chain_has(gtasks[i].cpu.pid, want) || mod_chain_has(want, gtasks[i].cpu.pid)))
        m += task_force_kill(i);
    /* EXE do Windows vivo sem tarefa no WIN (o pai dele foi encerrado antes
     * deste kernel, ou aninhado abaixo do pid guardado na tarefa): so ele.
     * Se alguma tarefa o tem na cadeia, e dela: nao mexe. */
    if (!m && mod_pid_vivo(want) && mod_pid_is_pe(want) && !pid_other_task(want)) {
      m += mod_kill_one(want);
      if (m) {
        serial_puts("[visual] kill: EXE do Windows sem tarefa encerrado pid=");
        serial_hex32(want);
        serial_puts("\n");
      }
    }
    n += m;
  }
  killq_n = 0;
  killq_all = 0;
  killq_keep = 0;
  if (n) {
    (void)wine_reset_if_idle(); /* sem EXE do Windows: WINE.DLL e secoes saem */
    serial_puts("[visual] tarefas encerradas a forca: ");
    serial_hex32((uint32_t)n);
    serial_puts("\n");
  }
  killq_count = n;
  killq_ack = req;
}

/* pids das tarefas do WIN cujo programa tem esse nome (CLAUDE.EXE,
 * Claude.exe ou so CLAUDE). Quantos gravou em out. */
static int name_match(const char* path, const char* name) {
  const char* b = path;
  const char* q;
  int i;
  for (q = path; *q; q++)
    if (*q == '\\' || *q == ':' || *q == '/') b = q + 1;
  for (i = 0; name[i] && b[i]; i++) {
    char x = name[i], y = b[i];
    if (x >= 'a' && x <= 'z') x = (char)(x - 32);
    if (y >= 'a' && y <= 'z') y = (char)(y - 32);
    if (x != y) return 0;
  }
  return !name[i] && (!b[i] || b[i] == '.');
}
/* EXE do SODOS: o pid vem da tabela de modulos. A tarefa do WIN guarda o pid
 * na troca de tarefa, e um pid errado ali (26/11: o do bash do Claude na
 * tarefa do GESTURE) fazia o "kill gesture" encerrar o Claude. Pela tarefa
 * so os EXE do Windows (claude.exe), cujo pid e conferido como PE. */
int win_task_pids(const char* name, uint32_t* out, int max) {
  int i, n = 0;
  if (!host_on || !gtasks || !name) return -1;
  n = mod_pids_named(name, out, max);
  if (n > 0) return n;
  for (i = 0; i < task_n && n < max; i++) {
    uint32_t p = gtasks[i].cpu.pid;
    if (!gtasks[i].used || !p || !name_match(gtasks[i].path, name)) continue;
    if (!mod_pid_is_pe(p)) {
      serial_puts("[visual] kill: pid da tarefa nao confere com ");
      serial_puts(gtasks[i].path);
      serial_puts(" pid=");
      serial_hex32(p);
      serial_puts("\n");
      continue;
    }
    out[n++] = p;
  }
  return n;
}

/* Tarefas do WIN para o TOP (k_ps): nome do programa e pid. */
int win_task_list(char (*names)[32], uint32_t* pids, int max) {
  int i, n = 0, k;
  if (!host_on || !gtasks) return 0;
  for (i = 0; i < task_n && n < max; i++) {
    const char* b;
    const char* q;
    if (!gtasks[i].used || !gtasks[i].cpu.pid) continue;
    b = gtasks[i].path;
    for (q = b; *q; q++)
      if (*q == '\\' || *q == ':' || *q == '/') b = q + 1;
    for (k = 0; k < 31 && b[k]; k++) names[n][k] = b[k];
    names[n][k] = 0;
    pids[n++] = gtasks[i].cpu.pid;
  }
  return n;
}

/* 1 se o WIN esta aberto (na tela ou parado ao fundo). */
int win_open(void) { return host_on && gtasks; }

/* pid = 0 e all = 1: KILLALL (menos os de inicio e quem pediu).
 * Devolve quantas tarefas encerrou; -1 se o WIN nao esta aberto, -2 se nao
 * houve resposta (o WIN parado em outra tela). */
int win_kill(uint32_t pid, int all) {
  uint32_t me = mod_current_pid(), req, t0;
  if (!host_on || !gtasks) return -1;
  if (all) {
    killq_keep = me;
    killq_all = 1;
  } else if (killq_n < KILLQ_MAX) {
    killq[killq_n++] = pid;
  }
  req = killq_req + 1;
  killq_req = req;
  if (task_cur < 0 && !kt_in_thread()) { /* no laco do WIN (comando do Command) */
    killq_service();
    return killq_count;
  }
  t0 = net_ms();
  while (killq_ack != req) { /* tarefa ou thread (API HTTP): o laco atende */
    if (net_ms() - t0 > 5000) return -2;
    if (in_task()) gui_yield(WAKE_POLL);
    else if (kt_in_thread()) kt_yield_in_thread();
    else return -2; /* outra tela do mundo: o laco do WIN nao roda agora */
  }
  return killq_count;
}

static void cons_puts(const char* s) {
  while (s && *s) cons_emit(*s++);
}

static void task_entry(void) {
  struct gui_task* t = &gtasks[task_cur];
  char* av[TASK_ARGV_MAX + 1];
  char* p = t->argbig ? t->argbig : t->args;
  int rc, i;
  for (i = 0; i < t->argc; i++) {
    av[i] = p;
    while (*p) p++;
    p++;
  }
  av[i] = 0;
  console_attach(t);
  rc = t->cmd ? t->cmd(t->argc, av) : mod_exec(t->path, t->argc, av);
  console_detach(t);
  if (t->tty) {
    if (t->con && t->con->tty == t->tty) {
      if (t->tty->on) tty_to_log(t->con, t->tty);
      t->con->tty = 0;
    }
  }
  if (t->gid >= 0 && t->gid < GUI_MAX && gwins[t->gid].open) {
    gui_ix = t->gid;
    gui_close();
  }
  gui_close_extras(task_cur);
  if (t->con) {
    cons_cap = t->con;
    if (rc <= MOD_ERR_NOTFOUND && rc >= MOD_ERR_DEPTH) {
      cons_puts("Erro ao executar: ");
      cons_puts(mod_last_error());
      cons_puts("\n");
    }
    t->con->busy = 0;
    cons_cap = 0;
    win_api_dirty = 1;
  }
  /* .BAT aberto no Command: o cd do script vale para o Command, como no DOS
   * (o BAT.EXE e um programa; as pastas em uso aqui ainda sao as dele). Os
   * outros programas nao mudam a pasta de quem os abriu. */
  if (t->con && task_drv(task_cur) && name_match(t->path, "BAT")) {
    struct drives_state* cs = cmd_drv(t->con);
    if (cs) drives_state_save(cs);
  }
  if (t->run && t->run->used && t->run->st) wm_run_status(t->run, rc);
  if (t->logout && rc != 0) {
    serial_puts("[visual] producao: ");
    serial_puts(t->path);
    serial_puts(" falhou, veja Ctrl+F12\n");
  }
  t->wake = WAKE_DEAD;
  mod_cpu_load(&host_cpu);
  ctx_switch(&t->rsp, host_rsp);
  for (;;) __asm__ volatile ("hlt");
}

/* A tarefa nao herda o desvio do shell do desktop: o Command liga shell_out
 * durante shell_exec_line, e a primeira fatia do programa roda ali dentro.
 * Com ele ligado k_vput achava que a saida ia para um arquivo e recusava. */
static void task_shell_enter(struct task_shell* s, struct gui_task* t) {
  con_state_save(&s->cs);
  s->scr = shell_get_screen_exec();
  if (!t->sh_ok) {
    /* Primeira vez: so o pipe ("type x | prog") passa para o programa. */
    t->sh.cs = s->cs;
    t->sh.cs.out = 0;
    t->sh.cs.exec = 0;
    t->sh.cs.flush = 0;
    t->sh.scr = 0;
    t->sh_ok = 1;
  }
  con_state_load(&t->sh.cs);
  shell_set_screen_exec(t->sh.scr);
}

static void task_shell_leave(const struct task_shell* s, struct gui_task* t) {
  con_state_save(&t->sh.cs);
  t->sh.scr = shell_get_screen_exec();
  con_state_load(&s->cs);
  shell_set_screen_exec(s->scr);
}

static void task_switch_to(int ti) {
  struct task_shell sh;
  struct gui_task* t = &gtasks[ti];
  struct drives_state* dprev;
  if (!t->used || t->wake == WAKE_DEAD || t->wake == WAKE_NONE) return;
  mod_cpu_save(&host_cpu);
  mod_cpu_load(&t->cpu);
  task_cur = ti;
  gui_ix = (t->gid >= 0 && t->gid < GUI_MAX) ? t->gid : 0;
  task_slice_t0 = (uint32_t)irq_ticks();
  task_shell_enter(&sh, t);
  /* unidade e pastas do programa enquanto ele roda (fatia, k_yield, fim) */
  task_drv_adopt(ti);
  dprev = task_drv(ti) ? drives_state_use(task_drv(ti)) : drives_state_cur();
  ctx_switch(&host_rsp, t->rsp);
  drives_state_use(dprev);
  task_shell_leave(&sh, t);
  task_cur = -1;
  /* Volta da preempcao com IF=0 (veio do IRQ0). */
  __asm__ volatile ("sti");
  if (t->wake == WAKE_DEAD) task_reap(ti);
}

static void task_start(int ti) {
  struct gui_task* t = &gtasks[ti];
  struct task_shell sh;
  struct drives_state* dprev;
  mod_cpu_save(&host_cpu);
  task_cur = ti;
  gui_ix = 0;
  task_slice_t0 = (uint32_t)irq_ticks();
  task_shell_enter(&sh, t);
  dprev = task_drv(ti) ? drives_state_use(task_drv(ti)) : drives_state_cur();
  ctx_switch(&host_rsp, t->rsp);
  drives_state_use(dprev);
  task_shell_leave(&sh, t);
  task_cur = -1;
  __asm__ volatile ("sti");
  if (t->wake == WAKE_DEAD) task_reap(ti);
}

/* Copia o argv para t->args. Sem argv[0], usa o caminho. Linha maior que
 * args (bytes ou argumentos): t->argbig do tamanho dela. */
static void task_set_args(struct gui_task* t, int argc, char** argv) {
  int k = 0, a, total = 0, max = TASK_ARGBUF;
  char* dst = t->args;
  if (argc > TASK_ARGV_MAX) argc = TASK_ARGV_MAX;
  t->argbig = 0;
  for (a = 0; a < argc; a++) {
    const char* s = (argv && argv[a]) ? argv[a] : "";
    int n = 0;
    if (a == 0 && !s[0]) s = t->path;
    while (s[n]) n++;
    total += n + 1;
  }
  if (total > TASK_ARGBUF || argc > TASK_ARGC) {
    char* big = (char*)task_mem((uint32_t)total);
    if (big) {
      t->argbig = big;
      dst = big;
      max = total;
    } else if (argc > TASK_ARGC) {
      argc = TASK_ARGC; /* sem memoria: como antes, corta */
    }
  }
  t->argc = 0;
  for (a = 0; a < argc; a++) {
    const char* s = (argv && argv[a]) ? argv[a] : "";
    int n = 0;
    if (a == 0 && !s[0]) s = t->path;
    while (s[n]) n++;
    if (k + n + 1 > max) break;
    while (*s) dst[k++] = *s++;
    dst[k++] = '\0';
    t->argc++;
  }
  if (t->argc == 0) {
    if (t->argbig) task_free(t->argbig);
    t->argbig = 0;
    wm_copy_str(t->args, TASK_ARGBUF, t->path);
    t->argc = 1;
  }
}

/* ---------- aviso de pouca memoria (MEMAVISO.EXE) ----------
 * A arena baixa (~1,5 GB, abaixo de 4 GB) e de todos: quando acaba, nenhum
 * programa cria thread nem abre arquivo. O laco do WIN olha quanto sobra uma
 * vez por segundo (um_livre nao anda os blocos) e, abaixo do limite, abre o
 * MEMAVISO.EXE: a lista de quem ocupa, com Encerrar. Fechado o aviso, so
 * volta a avisar quando cair mais 1/4, ou depois de a memoria ter voltado.
 * SET MEMAVISO=n muda o limite (MB; 0 = nunca). */
#define MA_AVISO_MB 200u
#define MA_PESADO (32 << 20)     /* EXE do SODOS deste tamanho ou mais (Firefox) */
static uint32_t ma_t0, ma_nivel;

uint32_t win_mem_aviso_mb(void) {
  const char* v = env_get("MEMAVISO");
  uint32_t n = 0, tot = um_total() >> 20;
  if (v && v[0] >= '0' && v[0] <= '9') {
    while (*v >= '0' && *v <= '9' && n < 100000u) n = n * 10u + (uint32_t)(*v++ - '0');
    return n;
  }
  n = tot / 6u;
  return n > MA_AVISO_MB ? MA_AVISO_MB : n;
}

static const char* ma_folha(const char* p) {
  const char* b = p;
  for (; *p; p++)
    if (*p == '\\' || *p == '/' || *p == ':') b = p + 1;
  return b;
}

static int ma_rodando(void) {
  static const char nome[] = "MEMAVISO.EXE";
  int i, k;
  for (i = 0; gtasks && i < task_n; i++) {
    const char* b;
    if (!gtasks[i].used || gtasks[i].wake == WAKE_DEAD) continue;
    b = ma_folha(gtasks[i].path);
    for (k = 0; nome[k]; k++) {
      char c = b[k];
      if (c >= 'a' && c <= 'z') c = (char)(c - 32);
      if (c != nome[k]) break;
    }
    if (!nome[k] && !b[k]) return 1;
  }
  return 0;
}

static int desk_find(const char* path, char* out, int max);

/* motivo: o programa que nao abriu por falta de memoria, ou "" */
static void ma_abre(const char* motivo) {
  char exe[48];
  if (ma_rodando() || launch_pending) return;
  if (!desk_find("D:\\SODOS\\MEMAVISO.EXE", exe, (int)sizeof(exe))) {
    app_status_set("pouca memoria: encerre algum programa");
    return;
  }
  if (motivo[0]) (void)win_launch_arg(exe, motivo);
  else (void)win_launch(exe);
}

static void mem_aviso_service(void) {
  uint32_t now = (uint32_t)irq_ticks(), lim, mb;
  if (now - ma_t0 < 1000u || !um_ready()) return;
  ma_t0 = now;
  lim = win_mem_aviso_mb();
  if (!lim) return;
  mb = um_livre() >> 20;
  if (!ma_nivel || mb > lim + lim / 2u) ma_nivel = lim;
  if (mb >= ma_nivel || launch_pending) return;
  ma_nivel = mb * 3u / 4u;
  if (!ma_nivel) ma_nivel = 1;
  serial_puts("[mem] aviso de pouca memoria: arena baixa com (MB) ");
  serial_hex32(mb);
  serial_puts("\n");
  ma_abre("");
}

/* 1 = nao abrir: programa pesado do SODOS com a arena abaixo do limite. Os
 * EXEs do Windows ficam de fora (o Claude abre os filhos por aqui). */
static int ma_barra(const char* path) {
  uint32_t lim = win_mem_aviso_mb(), magic = 0;
  if (!path || !lim || (um_livre() >> 20) >= lim) return 0;
  if (file_size(path) < MA_PESADO) return 0;
  if (file_load(path, (char*)&magic, 5) < 4 && magic == 0) return 0;
  if ((magic & 0xFFFFu) == 0x5A4Du) return 0;
  serial_puts("[mem] pouca memoria, nao abri ");
  serial_puts(path);
  serial_puts("\n");
  ma_abre(ma_folha(path));
  return 1;
}

/* 1 = o proximo task_spawn sem Command roda sem janela (MKTHUMB do desktop) */
static int task_oculto;

/* con: o Command que abriu o programa recebe a saida. Sem ele, janela propria. */
static int task_spawn(struct wm_win* wins, int* focus, int big, const char* path,
                      struct wm_win* owner, int argc, char** argv, struct cmd_con* con) {
  int ti, i = -1;
  struct gui_task* t;
  if (!gui_ensure()) return -1;
  if (!task_pending_cmd && ma_barra(path)) return -2;
  for (ti = 0; ti < task_n; ti++)
    if (!gtasks[ti].used) break;
  if (ti >= TASK_MAX) {
    serial_puts("[visual] janelas de programa cheias\n");
    return -1;
  }
  if (ti >= task_n) task_n = ti + 1;
  t = &gtasks[ti];
  t->used = 1;
  t->wake = WAKE_NONE;
  t->poll_t = 0;
  t->gid = -1;
  bv_tar[ti] = (uint8_t)(bv_nasce | (bv_quieto ? 0x80 : 0));
  t->run = 0;
  t->logout = 0;
  t->con = con;
  t->tty = 0;
  t->cmd = task_pending_cmd;
  t->sh_ok = 0;
  t->con_row = 0;
  t->con_col = 0;
  t->rsp = 0;
  t->xs_raw = 0;
  t->argbig = 0;
  /* .EXE de "PROG > arquivo" no Command (exec_redir no kernel.c) */
  t->redir = 0;
  if (con) task_redir_take(t);
  /* pastas do programa: as do Command (em uso no cmd_run_in), as de quem
   * pediu a abertura (launch_drv_note) ou as do desktop */
  task_drv_new(ti, con == 0);
  if (con) {
    t->tty = (struct con_tty*)task_mem(sizeof(struct con_tty));
    if (t->tty) {
      gui_zero(t->tty, (uint32_t)sizeof(struct con_tty));
      t->tty->cols = 80;
      t->tty->rows = 25;
      con->tty = t->tty;
    }
  }
  t->stack = (uint8_t*)task_mem(TASK_STACK);
  if (!t->stack) {
    if (t->tty) task_free(t->tty);
    if (con) con->tty = 0;
    t->tty = 0;
    task_drv_free(ti);
    if (t->redir) {               /* a linha grava o arquivo como antes */
      task_free(t->redir->buf);
      task_free(t->redir);
      t->redir = 0;
      shell_redir_task.taken = 0;
    }
    t->used = 0;
    t->con = 0;
    serial_puts("[visual] sem pilha para o programa\n");
    return -1;
  }
  wm_copy_str(t->path, (int)sizeof(t->path), path ? path : "");
  task_set_args(t, argc, argv);
  if (!con && (syslog_production() || task_oculto)) {
    /* Producao: nada de janela de saida (o WINE abre varios filhos com
     * --wine-spawn=N); o texto e o codigo de saida ficam no Ctrl+F12. */
    t->logout = 1;
  } else if (!con) {
    i = wm_new_run_window(wins, big, path, owner);
    if (i >= 0) t->run = &wins[i];
  }
  task_arm(t, task_entry);
  task_start(ti);
  if (focus && !bv_quieto) {
    if (gui_focus >= 0) *focus = -1;
    else if (i >= 0) *focus = i;
  }
  return 0;
}

static int task_has_event(int ti) {
  struct gui_task* t = &gtasks[ti];
  if (!t->used || t->wake == WAKE_DEAD || t->wake == WAKE_NONE) return 0;
  if (t->gid < 0 || t->gid >= GUI_MAX || !gwins[t->gid].open) return 0;
  if (gwins[t->gid].qn > 0) return 1;
  if (gui_owner) {
    int g;
    for (g = 0; g < GUI_MAX; g++)
      if (gui_owner[g] == ti + 1 && gwins[g].open && gwins[g].qn > 0) return 1;
  }
  return 0;
}

static int task_pick(void) {
  int i, n, best = -1, bz = -1;
  if (!gtasks || !gwins) return -1;
  for (i = 0; i < task_n; i++) {
    if (!task_has_event(i)) continue;
    if (gwins[gtasks[i].gid].z >= bz) {
      bz = gwins[gtasks[i].gid].z;
      best = i;
    }
  }
  if (best >= 0) {
    pick_woke = 0;
    return best;
  }
  /* Acordada por futex: na frente de quem calcula (ver woke_budget). */
  if (woke_budget()) {
    for (n = 0; n < task_n; n++) {
      i = (task_rr + n) % task_n;
      if (task_woken(&gtasks[i])) {
        pick_woke = 1;
        return i;
      }
    }
  }
  pick_woke = 0;
  for (n = 0; n < task_n; n++) {
    i = (task_rr + n) % task_n;
    if (!gtasks[i].used) continue;
    if (gtasks[i].wake == WAKE_BUSY || gtasks[i].wake == WAKE_POLL) return i;
    if (gtasks[i].wake == WAKE_WAIT && task_wait_ready(&gtasks[i])) return i;
  }
  return -1;
}

/* alguma tarefa acordada por futex esperando a vez (e as acordadas ainda
 * podem passar na frente)? */
static int tasks_woken_any(void) {
  return gtasks && gwins && woke_budget() && tasks_woken_other(-1);
}

/* alguma tarefa do WIN quer CPU ja (evento na fila ou calculando)? */
static int tasks_want_cpu(void) {
  int i;
  if (!gtasks || !gwins) return 0;
  for (i = 0; i < task_n; i++) {
    if (!gtasks[i].used) continue;
    if (task_has_event(i) || gtasks[i].wake == WAKE_BUSY) return 1;
  }
  return 0;
}

static void tasks_pump(void) {
  int ti = task_pick();
  int woke = pick_woke;
  uint32_t t0;
  if (ti < 0) return;
  task_rr = ti + 1;
  t0 = (uint32_t)irq_ticks();
  task_switch_to(ti);
  if (woke) {
    gui_woke_picks++;
    woke_n++;
    woke_ms += (uint32_t)irq_ticks() - t0;
  } else {
    woke_ms = 0;
    woke_n = 0;
  }
}

static void tasks_shutdown(void) {
  int i, n;
  if (!gtasks) {
    host_on = 0;
    return;
  }
  for (i = 0; i < task_n; i++) {
    if (!gtasks[i].used) continue;
    if (gtasks[i].gid >= 0 && gtasks[i].gid < GUI_MAX && gwins[gtasks[i].gid].open)
      gq_push(&gwins[gtasks[i].gid], GUI_EV_CLOSE, 0, 0, 0);
    for (n = 0; n < 256 && gtasks[i].used && gtasks[i].wake != WAKE_DEAD; n++) {
      if (gtasks[i].wake == WAKE_NONE) break;
      task_switch_to(i);
    }
    if (gtasks[i].used && gtasks[i].wake != WAKE_DEAD) {
      /* Nao terminou sozinho (o Firefox demora a fechar): o mod_exec dele
       * nunca volta, entao a memoria do programa sai aqui. */
      if (gtasks[i].wake != WAKE_NONE) mod_kill(gtasks[i].cpu.pid);
      if (gtasks[i].stack) task_free(gtasks[i].stack);
      if (gtasks[i].xs_raw) task_free(gtasks[i].xs_raw);
      if (gtasks[i].argbig) task_free(gtasks[i].argbig);
      task_drv_free(i);
      gtasks[i].used = 0;
      gtasks[i].stack = 0;
      gtasks[i].xs_raw = 0;
      gtasks[i].argbig = 0;
    } else if (gtasks[i].used) {
      task_reap(i);
    }
  }
  gui_focus = -1;
  g_drag = -1;
  g_rs = -1;
  g_cap = -1;
  g_rcap = -1;
  host_on = 0;
}

/* A janela vai sumir: o programa que escrevia nela segue sem saida. */
static void task_forget_win(struct wm_win* w) {
  int i;
  if (!gtasks || !w) return;
  for (i = 0; i < task_n; i++) {
    if (gtasks[i].run == w) gtasks[i].run = 0;
    if (w->kind == WM_KIND_CMD && w->st && gtasks[i].con == (struct cmd_con*)w->st) {
      if (gtasks[i].tty) gtasks[i].tty->gone = 1;
      ((struct cmd_con*)w->st)->tty = 0;
      gtasks[i].con = 0;
    }
  }
}

static int win_ieq(const char* a, const char* b);

/* Borda esquerda do painel de IA docado (0 se ele nao esta aberto). */
static int gui_panel_left(void) {
  int i;
  if (!gwins) return 0;
  for (i = 0; i < GUI_MAX; i++) {
    if (!gwins[i].open || !win_ieq(gwins[i].title, "SODOS IA")) continue;
    /* Arrastado para fora pela direita: o "S" fica como se o painel
     * estivesse encostado na borda (senao cai em cima do relogio). */
    if (gwins[i].ox > (int)gfx_w - gwins[i].cw) return (int)gfx_w - gwins[i].cw;
    return gwins[i].ox;
  }
  return 0;
}

static int gui_raise_title(const char* title) {
  int i;
  if (!gwins) return 0;
  for (i = 0; i < GUI_MAX; i++) {
    if (!gwins[i].open || !win_ieq(gwins[i].title, title)) continue;
    gwins[i].z = ++zseq;
    gwins[i].min = 0;
    gui_focus = i;
    gui_stole = 1;
    win_api_dirty = 1;
    return 1;
  }
  return 0;
}

/* .EXE/.DLL do cc+link (SOX): loader de modulos, saida de texto na janela. */
static void wm_exec_sox(struct wm_win* wins, int* focus, int big, const char* path,
                        struct wm_win* owner, int argc, char** argv) {
  int i;
  if (host_on && task_cur < 0) {
    task_spawn(wins, focus, big, path, owner, argc, argv, 0);
    return;
  }
  if (mod_depth > 0) {
    serial_puts("[visual] programa ocupado, sem outro por cima\n");
    return;
  }
  int rc;
  if (syslog_production()) {   /* sem janela: saida e codigo no Ctrl+F12 */
    kexp_set_console_hook(syslog_putc);
    gui_session(1);
    rc = mod_exec(path, argc, argv);
    if (!host_on) gui_session(0);
    kexp_set_console_hook(0);
    (void)rc;
    return;
  }
  i = wm_new_run_window(wins, big, path, owner);
  if (i < 0) return;
  kexp_set_console_hook(run_add);
  gui_session(1);
  rc = mod_exec(path, argc, argv);
  if (!host_on) gui_session(0);
  kexp_set_console_hook(0);
  run_out = 0;
  wm_run_status(&wins[i], rc);
  *focus = i;
}

/* arg != 0: arquivo passado como argv[1] (abrir com, LINKEXT). */
/* 1 enquanto o WIN abre um programa sozinho (o AIPANEL do inicio) */
static int autostart_launch;

static int desk_ext_is(const char* name, const char* ext);
static void wm_exec_arg(struct wm_win* wins, int* focus, int big, const char* path,
                        const char* arg) {
  uint8_t* bak;
  int n;
  /* primeira abertura que nao e automatica: daqui em diante nao e "inicio"
   * (KILLALL). O pid do programa sai depois, no mod_exec da tarefa. */
  if (!autostart_launch && !mod_boot_mark()) {
    serial_puts("[visual] primeira abertura pelo usuario: ");
    serial_puts(path);
    serial_puts("\n");
    mod_mark_boot();
  }
  int i;
  int rc;
  uint32_t magic[2] = {0, 0};
  struct wm_win* owner = app_win;
  if (!path) return;
  if (path_is_command(path)) {
    /* COMMAND.EXE linha (comando COMMAND, k_win_launch): a linha roda no
     * Command novo como se fosse digitada nele, com tela de texto e teclado
     * proprios para o programa (TOP, AGENT2, EDIT...). */
    i = wm_open_command(wins, focus, big);
    if (i >= 0 && arg && arg[0]) cmd_type_line(&wins[i], arg);
    return;
  }
  /* file_load le no maximo max-1 bytes (poe um NUL no fim) */
  /* SOX (x32), SOX2 (LP64), ELF dinamico ou EXE do Windows (MZ/PE, que so
   * roda com SET WINE=1): o carregador de modulos decide. */
  if (file_load(path, (char*)magic, 5) == 4 &&
      (magic[0] == SOX_MAGIC || magic[0] == SOX_MAGIC2 || magic[0] == 0x464C457Fu ||
       ((magic[0] & 0xFFFFu) == 0x5A4Du && wine_is_pe(path)))) {
    char* argv[3];
    argv[0] = (char*)path;
    argv[1] = (char*)arg;
    argv[2] = 0;
    wm_exec_sox(wins, focus, big, path, owner, arg && arg[0] ? 2 : 1, argv);
    app_win = owner;
    if (owner && owner->st && gui_focus < 0) app_status_set("executou");
    return;
  }
  /* Nao e programa do SODOS nem do Windows: decide pelo tipo. Antes tudo caia
   * no binario plano abaixo e um .BAT (texto) aberto pelo /win/launch era
   * executado como codigo: #UD no kernel. */
  if (desk_ext_is(path, "BAT")) {
    char bexe[DRV_PATH];
    char* argv[4];
    if (mod_find_exe("BAT", bexe, (int)sizeof(bexe)) != 0) {
      app_status_set("BAT.EXE nao encontrado");
      return;
    }
    argv[0] = bexe;
    argv[1] = (char*)path;
    argv[2] = (char*)arg;
    argv[3] = 0;
    wm_exec_sox(wins, focus, big, bexe, owner, arg && arg[0] ? 3 : 2, argv);
    app_win = owner;
    if (owner && owner->st && gui_focus < 0) app_status_set("executou");
    return;
  }
  if ((magic[0] & 0xFFFFu) == 0x5A4Du) { /* MZ sem PE: DOS de 16 bits */
    serial_puts("[visual] EXE do DOS (16 bits) nao roda: ");
    serial_puts(path);
    serial_puts("\n");
    app_status_set("EXE do DOS: nao suportado");
    return;
  }
  if (!desk_ext_is(path, "BIN")) {
    /* dado (texto, imagem...): o programa associado, se houver */
    if (linkext_fn && linkext_fn(path) == 0) return;
    serial_puts("[visual] nao e programa: ");
    serial_puts(path);
    serial_puts("\n");
    app_status_set("nao e programa");
    return;
  }
  /* .BIN: binario plano antigo, carregado no PROG_SLOT */
  if (mod_depth > 0) {
    serial_puts("[visual] programa ocupado, sem outro por cima\n");
    return;
  }
  bak = (uint8_t*)kmalloc(PROG_SLOT_N);
  if (!bak) {
    app_status_set("sem memoria");
    return;
  }
  wm_slot_copy(bak, PROG_SLOT);
  n = file_load(path, (char*)PROG_SLOT, (int)PROG_SLOT_N);
  if (n <= 0) {
    wm_slot_copy(PROG_SLOT, bak);
    kfree(bak);
    app_status_set("nao executou");
    return;
  }
  for (i = n; i < (int)PROG_SLOT_N; i++) PROG_SLOT[i] = 0xC3;
  i = wm_new_run_window(wins, big, path, owner);
  if (i < 0) {
    wm_slot_copy(PROG_SLOT, bak);
    kfree(bak);
    return;
  }
  rc = ((bin_fn)PROG_SLOT)(run_puts);
  wm_slot_copy(PROG_SLOT, bak);
  kfree(bak);
  run_out = 0;
  wm_run_status(&wins[i], rc);
  *focus = i;
  app_win = owner;
  if (owner && owner->st)
    app_status_set("executou");
}

static void wm_exec(struct wm_win* wins, int* focus, int big, const char* path) {
  wm_exec_arg(wins, focus, big, path, 0);
}

/* Atalho gravado em D:\... e o arquivo ficou no pendrive: procura o mesmo
 * caminho em U: e depois so o nome na raiz de U:. 1 achou (caminho em out). */
static int desk_find(const char* path, char* out, int max) {
  char alt[300]; /* caminho com nome longo */
  const char* leaf;
  char L;
  int i, j;
  if (!path || !path[0] || max < 4) return 0;
  if (path[1] != ':') {
    if (file_size(path) < 0) return 0;
    wm_copy_str(out, max, path);
    return 1;
  }
  L = path[0];
  if (L >= 'a' && L <= 'z') L = (char)(L - 32);
  if (drives_is_mounted(L) && file_size(path) >= 0) {
    wm_copy_str(out, max, path);
    return 1;
  }
  if (!drives_is_mounted('U') && drives_mount_usb() != 0 && L == 'U') return 0;
  if (L != 'U') {
    wm_copy_str(alt, (int)sizeof(alt), path);
    alt[0] = 'U';
    if (file_size(alt) >= 0) {
      wm_copy_str(out, max, alt);
      return 1;
    }
  }
  leaf = path + 2;
  for (i = 2; path[i]; i++)
    if (path[i] == '\\' || path[i] == '/') leaf = path + i + 1;
  if (!leaf[0]) return 0;
  /* Pasta do sistema (PATHSODOS, padrao U:\SODOS): pendrive com tudo em
   * U:\SODOS e arquivos pessoais na raiz. */
  env_sodos_path(leaf, alt, (int)sizeof(alt));
  if (file_size(alt) >= 0) {
    wm_copy_str(out, max, alt);
    return 1;
  }
  if (L == 'U' || leaf == path + 3) return 0;
  j = 0;
  alt[j++] = 'U';
  alt[j++] = ':';
  alt[j++] = '\\';
  for (i = 0; leaf[i] && j < (int)sizeof(alt) - 1; i++) alt[j++] = leaf[i];
  alt[j] = '\0';
  if (file_size(alt) < 0) return 0;
  wm_copy_str(out, max, alt);
  return 1;
}

/* Icones de D:\user\default\desktop (ou da mesma pasta em U:). Pasta termina sem barra.
 * Imagem com miniatura ao lado (NOME.THM) aparece como a propria figura. */
#define DESK_MAX 1024
#define DESK_ROOT "D:\\user\\default\\desktop\\"
#define DESK_ROOT_USB "U:\\user\\default\\desktop\\"
/* Nome longo inteiro (FAT LFN, ate 255): antes so 8.3 (nome de mais de 12
 * nem aparecia). O rotulo e encurtado so na hora de desenhar (desk_short). */
#define DESK_NAME 256
#define DESK_LABEL 12 /* letras no rotulo (= label_w do desk_place); o resto vira ".." */
#define DESK_PATH 300
struct desk_item {
  char name[DESK_NAME];
  char path[DESK_PATH];
  int image;
  int dir;
  int lnk;   /* NOME.LNK: atalho, o conteudo e o caminho do programa */
  int tw, th;
  uint8_t* px;      /* NOME.THM inteiro (cabecalho THM1 + RGBA), kmalloc */
  uint32_t* sc;     /* px reduzida ao lado ss (icn_scale), cantos arredondados */
  int ss, sw, sh;
};
static struct desk_item desk_items[DESK_MAX];
static int desk_n;
/* Icone arrastado pelo usuario (2026-11-19): fica onde foi solto, inclusive
 * na segunda tela da tela estendida; os outros seguem a grade, na primeira
 * tela. As posicoes ficam em D:\SODOS\DESKPOS.CFG ("NOME x y" por linha). */
#define DESK_POS_CFG "D:\\SODOS\\DESKPOS.CFG"
#define DESK_POS_MAX 1024
static struct { char name[DESK_NAME]; int16_t x, y; } desk_pos[DESK_POS_MAX];
static int desk_pos_n;
static int desk_press = -1;          /* icone com o botao apertado em cima */
static int desk_press_mx, desk_press_my, desk_press_ox, desk_press_oy;
static int desk_arr;                 /* 1 = passou do limiar: e arrasto */
static int desk_drag_x, desk_drag_y; /* canto do icone durante o arrasto */
static int desk_soltou = -1;         /* soltou sem arrastar: abre este */

static int desk_nome_eq(const char* a, const char* b) {
  int i = 0;
  for (;; i++) {
    char x = a[i], y = b[i];
    if (x >= 'a' && x <= 'z') x = (char)(x - 32);
    if (y >= 'a' && y <= 'z') y = (char)(y - 32);
    if (x != y) return 0;
    if (!x) return 1;
  }
}

/* posicao gravada do item i; 0 = segue a grade */
static int desk_pos_de(int i, int* x, int* y) {
  int k;
  for (k = 0; k < desk_pos_n; k++)
    if (desk_nome_eq(desk_pos[k].name, desk_items[i].name)) {
      *x = desk_pos[k].x;
      *y = desk_pos[k].y;
      return 1;
    }
  return 0;
}

/* Le os dois numeros do fim de b[s..e) (x y); e passa a apontar para o fim
 * do nome. 0 se nao achou os dois. */
static int desk_pos_nums(const char* b, int s, int* e, int v[2]) {
  int c, q = *e;
  for (c = 1; c >= 0; c--) {
    int d = 1, val = 0, any = 0;
    while (q > s && b[q - 1] == ' ') q--;
    while (q > s && b[q - 1] >= '0' && b[q - 1] <= '9') {
      val += (b[q - 1] - '0') * d;
      d *= 10;
      q--;
      any = 1;
    }
    if (!any) return 0;
    if (q > s && b[q - 1] == '-') {
      val = -val;
      q--;
    }
    v[c] = val;
  }
  while (q > s && b[q - 1] == ' ') q--;
  *e = q;
  return 1;
}

static void desk_pos_load(void) {
  static char b[DESK_POS_MAX * (DESK_NAME + 16)];
  int n = file_load(DESK_POS_CFG, b, (int)sizeof(b) - 1), i = 0;
  desk_pos_n = 0;
  if (n <= 0) return;
  b[n] = 0;
  while (i < n && desk_pos_n < DESK_POS_MAX) {
    int s, e, k, v[2] = { 0, 0 };
    while (i < n && (b[i] == '\r' || b[i] == '\n' || b[i] == ' ')) i++;
    s = i;
    while (i < n && b[i] != '\r' && b[i] != '\n') i++;
    e = i;
    if (!desk_pos_nums(b, s, &e, v) || e <= s) continue;
    for (k = 0; s + k < e && k < DESK_NAME - 1; k++) desk_pos[desk_pos_n].name[k] = b[s + k];
    desk_pos[desk_pos_n].name[k] = 0;
    desk_pos[desk_pos_n].x = (int16_t)v[0];
    desk_pos[desk_pos_n].y = (int16_t)v[1];
    desk_pos_n++;
  }
}

static void desk_pos_save(void) {
  static char b[DESK_POS_MAX * (DESK_NAME + 16)];
  int n = 0, k, j;
  for (k = 0; k < desk_pos_n; k++) {
    int c;
    for (j = 0; desk_pos[k].name[j]; j++) b[n++] = desk_pos[k].name[j];
    for (c = 0; c < 2; c++) {
      int v = c ? desk_pos[k].y : desk_pos[k].x, d = 1;
      b[n++] = ' ';
      if (v < 0) {
        b[n++] = '-';
        v = -v;
      }
      while (v / d >= 10) d *= 10;
      for (; d; d /= 10) b[n++] = (char)('0' + (v / d) % 10);
    }
    b[n++] = '\r';
    b[n++] = '\n';
  }
  (void)drives_mkdir("D:\\SODOS");
  if (file_save(DESK_POS_CFG, b, n) != 0) serial_puts("[visual] DESKPOS.CFG nao gravou\n");
}

/* o item de nome name (pode ainda nao existir: arrastar e soltar) passa a
 * ficar em (x, y) */
static void desk_pos_set_nome(const char* name, int x, int y) {
  int k, j;
  for (k = 0; k < desk_pos_n; k++)
    if (desk_nome_eq(desk_pos[k].name, name)) break;
  if (k == desk_pos_n) {
    if (desk_pos_n >= DESK_POS_MAX) return;
    for (j = 0; j < DESK_NAME - 1 && name[j]; j++) desk_pos[k].name[j] = name[j];
    desk_pos[k].name[j] = 0;
    desk_pos_n++;
  }
  desk_pos[k].x = (int16_t)x;
  desk_pos[k].y = (int16_t)y;
  desk_pos_save();
}

/* o item i passa a ficar em (x, y) */
static void desk_pos_set(int i, int x, int y) { desk_pos_set_nome(desk_items[i].name, x, y); }
static volatile int desk_dirty;   /* win_desk_touch: rele no proximo quadro */
/* Renomear no desktop (depois de Nova pasta): indice, texto e nome antigo */
static int desk_ren = -1;
static char desk_ren_buf[DESK_NAME];
static int desk_ren_len;
static int desk_ren_all;   /* nome todo marcado: digitar substitui */
static int desk_ren_seln;  /* letras marcadas (o nome sem a extensao) */
static int desk_ren_caret; /* posicao do cursor no nome */
static char desk_ren_old[DESK_NAME];
/* 1 = o ultimo clique foi num icone do desktop: F2 renomeia o marcado */
static int desk_kbd;
/* Icone marcado pelo ultimo clique: so o rotulo dele tem fundo (os outros sao
 * transparentes). -1 nenhum, 0..desk_n-1 itens da pasta (desk_mark_name
 * guarda o nome para achar de novo quando a pasta e relida), DESK_MARK_FIXED
 * + 0..3 os fixos DOS/ARQ/WEB/CMD. */
#define DESK_MARK_FIXED 0x1000
static int desk_mark = -1;
static char desk_mark_name[DESK_NAME];

/* Solta a miniatura de um item (THM lido e a copia reduzida). */
static void desk_thm_solta(struct desk_item* it) {
  if (it->px) kfree(it->px);
  if (it->sc) ufree(it->sc);
  it->px = 0;
  it->sc = 0;
  it->ss = it->sw = it->sh = 0;
}

static void desk_free(void) {
  int i;
  for (i = 0; i < desk_n; i++) desk_thm_solta(&desk_items[i]);
  desk_n = 0;
}

static int desk_ext_is(const char* name, const char* ext) {
  int n = 0;
  int i;
  while (name[n]) n++;
  if (n < 4 || name[n - 4] != '.') return 0;
  for (i = 0; i < 3; i++) {
    char c = name[n - 3 + i];
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    if (c != ext[i]) return 0;
  }
  return 1;
}

static int desk_is_image(const char* name) {
  return desk_ext_is(name, "PNG") || desk_ext_is(name, "JPG") || desk_ext_is(name, "JPE") ||
         desk_ext_is(name, "GIF") || desk_ext_is(name, "ICO") || desk_ext_is(name, "BMP");
}

static int desk_is_video(const char* name) {
  return desk_ext_is(name, "MP4") || desk_ext_is(name, "MOV") || desk_ext_is(name, "M4V") ||
         desk_ext_is(name, "AVI") || desk_ext_is(name, "MPG") || desk_ext_is(name, "MPE") ||
         desk_ext_is(name, "MJG") || desk_ext_is(name, "MJP") || desk_ext_is(name, "3GP") ||
         desk_ext_is(name, "MKV") || desk_ext_is(name, "WMV") || desk_ext_is(name, "FLV") ||
         desk_ext_is(name, "OGV");
}

/* Miniatura NOME.THM ao lado da imagem: "THM1", largura e altura (16 bits) e
 * RGBA, ate DESK_THM_MAX de lado (o MKTHUMB.EXE grava ate 128; as antigas
 * tinham 48). 0 = carregou; 1 = nao ha .THM (ou e da versao de 48 px):
 * vale pedir ao MKTHUMB; -1 = nao serve. */
#define DESK_THM_MAX 128
static int desk_load_thm(struct desk_item* it) {
  char thm[DESK_PATH];
  int i, n = 0, dot = -1, sz, w, h;
  uint8_t* b;
  it->sc = 0;
  it->ss = it->sw = it->sh = 0;
  while (it->path[n]) n++;
  for (i = 0; i < n; i++)
    if (it->path[i] == '.') dot = i;
  if (dot <= 0 || n - dot != 4 || dot + 5 > (int)sizeof(thm)) return -1;
  for (i = 0; i < dot; i++) thm[i] = it->path[i];
  thm[dot] = '.';
  thm[dot + 1] = 'T';
  thm[dot + 2] = 'H';
  thm[dot + 3] = 'M';
  thm[dot + 4] = 0;
  sz = file_size(thm);
  if (sz < 0) return 1;
  if (sz < 8 || sz > 8 + DESK_THM_MAX * DESK_THM_MAX * 4) return -1;
  b = (uint8_t*)kmalloc((uint32_t)sz + 1);
  if (!b) return -1;
  if (file_load(thm, (char*)b, sz + 1) < 8 ||
      b[0] != 'T' || b[1] != 'H' || b[2] != 'M' || b[3] != '1') {
    kfree(b);
    return -1;
  }
  w = b[4] | (b[5] << 8);
  h = b[6] | (b[7] << 8);
  if (w < 1 || h < 1 || w > DESK_THM_MAX || h > DESK_THM_MAX || 8 + w * h * 4 > sz) {
    kfree(b);
    return -1;
  }
  it->tw = w;
  it->th = h;
  it->px = b;
  /* a de 48 px do mkthumb antigo: mostra, mas pede uma nova */
  return (w == 48 || h == 48) && w <= 48 && h <= 48 ? 1 : 0;
}

#define DESK_LIST 65536 /* ~250 nomes longos; os de 8.3 cabem aos milhares */
static char desk_last[DESK_LIST];
static int desk_last_n = -1;

static int desk_read_list(char* list, const char** prefix) {
  int n;
  *prefix = DESK_ROOT;
  n = drives_is_mounted('D') ? file_list_long(DESK_ROOT, list, DESK_LIST) : -1;
  if (n <= 0) {
    /* sem D: (notebook com boot pelo GRUB): a mesma pasta no pendrive */
    *prefix = DESK_ROOT_USB;
    if (!drives_is_mounted('U') && drives_mount_usb() != 0) return -1;
    n = file_list_long(*prefix, list, DESK_LIST);
  }
  return n;
}

static void desk_thm_pede(const char* path);   /* mais abaixo, junto do cmd_spawn */

static void desk_load(void) {
  static char list[DESK_LIST]; /* fora da pilha */
  int n, p;
  const char* prefix;
  int plen = 0;
  desk_free();
  desk_pos_load();
  desk_press = -1;
  desk_arr = 0;
  n = desk_read_list(list, &prefix);
  desk_last_n = n;
  for (p = 0; p < n && p < DESK_LIST; p++) desk_last[p] = list[p];
  if (n <= 0) return;
  while (prefix[plen]) plen++;
  p = 0;
  while (p < n && desk_n < DESK_MAX) {
    struct desk_item* it;
    int s = p, e, k, i, dir = 0;
    while (p < n && list[p] != '\n' && list[p] != '\r') p++;
    e = p;
    while (p < n && (list[p] == '\n' || list[p] == '\r')) p++;
    while (s < e && list[s] == ' ') s++;
    if (e > s && list[e - 1] == '\\') {
      dir = 1;
      e--;
    }
    while (e > s && list[e - 1] == ' ') e--;
    if (e <= s) continue;
    k = e - s;
    if (k >= DESK_NAME) continue;
    it = &desk_items[desk_n];
    /* nome como esta no disco (com minusculas): o 8.3 ja vem em maiusculas */
    for (i = 0; i < k; i++) it->name[i] = list[s + i];
    it->name[k] = 0;
    if (!dir && desk_ext_is(it->name, "THM")) continue;
    if (plen + k >= (int)sizeof(it->path)) continue;
    for (i = 0; i < plen; i++) it->path[i] = prefix[i];
    for (i = 0; i < k; i++) it->path[plen + i] = it->name[i];
    it->path[plen + k] = 0;
    it->dir = dir;
    it->image = 0;
    it->lnk = !dir && desk_ext_is(it->name, "LNK");
    if (!dir && desk_is_image(it->name)) it->image = 1;
    else if (!dir && desk_is_video(it->name)) it->image = 2;
    it->tw = it->th = 0;
    it->px = 0;
    it->sc = 0;
    if (it->image == 1 && desk_load_thm(it) == 1) desk_thm_pede(it->path);
    desk_n++;
  }
  desk_thm_pede(0);   /* manda os pedidos juntos ao MKTHUMB.EXE */
  if (desk_ren >= 0) {
    /* a lista mudou durante a edicao: acha o item pelo nome antigo */
    int i, j;
    desk_ren = -1;
    for (i = 0; i < desk_n; i++) {
      (void)j;
      if (desk_nome_eq(desk_items[i].name, desk_ren_old)) desk_ren = i;
    }
  }
  if (desk_mark >= 0 && desk_mark < DESK_MARK_FIXED) {
    /* o item marcado pode ter mudado de posicao (ou sumido) */
    int i, j;
    desk_mark = -1;
    for (i = 0; i < desk_n && desk_mark_name[0]; i++) {
      (void)j;
      if (desk_nome_eq(desk_items[i].name, desk_mark_name)) desk_mark = i;
    }
  }
}

/* Marca o item i da pasta (ou um fixo, i >= DESK_MARK_FIXED; -1 desmarca). */
static void desk_mark_item(int i) {
  int k = 0;
  desk_mark = i;
  desk_kbd = i >= 0 && i < desk_n;
  if (i >= 0 && i < desk_n)
    for (; desk_items[i].name[k] && k < (int)sizeof(desk_mark_name) - 1; k++)
      desk_mark_name[k] = desk_items[i].name[k];
  desk_mark_name[k] = 0;
}

/* Depois de um comando: rele as miniaturas so se a lista de arquivos mudou.
 * 1 se mudou (o desktop precisa de um quadro inteiro). */
static volatile int desk_thm_novo;   /* um .THM do desktop foi gravado */

static int desk_refresh(void) {
  static char list[DESK_LIST];
  const char* prefix;
  int n = desk_read_list(list, &prefix);
  int i;
  /* .THM regravado (o MKTHUMB trocando a de 48 px): mesma lista, outra imagem */
  if (desk_thm_novo) {
    desk_thm_novo = 0;
    desk_load();
    return 1;
  }
  if (n == desk_last_n) {
    for (i = 0; i < n && i < DESK_LIST && list[i] == desk_last[i]; i++) { }
    if (i >= n || i >= DESK_LIST) return 0;
  }
  desk_load();
  return 1;
}

/* Chamado por k_fsave/k_mkdir/k_fdelete/...: caminho com DESKTOP marca o
 * desktop para reler os icones (o laco do WIN olha desk_dirty). */
void win_desk_touch(const char* path) {
  static const char key[] = "DESKTOP";
  int i, j;
  if (!path) return;
  for (i = 0; path[i]; i++) {
    for (j = 0; key[j]; j++) {
      char c = path[i + j];
      if (c >= 'a' && c <= 'z') c = (char)(c - 32);
      if (c != key[j]) break;
    }
    if (!key[j]) {
      int n = i;
      while (path[n]) n++;
      if (n > 4 && path[n - 4] == '.' && (path[n - 3] | 32) == 't' && (path[n - 2] | 32) == 'h' &&
          (path[n - 1] | 32) == 'm')
        desk_thm_novo = 1;
      desk_dirty = 1;
      return;
    }
  }
}

static int desk_dir_ok(const char* p) {
  char buf[16];
  return file_list(p, buf, (int)sizeof(buf)) >= 0;
}

/* Pasta do desktop (D:, ou U: sem D:), criando USER\DEFAULT\DESKTOP se
 * faltar. out recebe o caminho com barra no fim. 0 = ok. */
static int desk_ensure_root(char* out, int max) {
  static const char* parts[3] = {"USER", "DEFAULT", "DESKTOP"};
  char p[48];
  int i, k, n;
  char L;
  {
    /* a pasta que o desktop ja mostra (D: com itens, ou a do pendrive) */
    static char list[DESK_LIST];
    const char* pre;
    if (desk_read_list(list, &pre) > 0) {
      wm_copy_str(out, max, pre);
      return 0;
    }
  }
  L = drives_is_mounted('D') ? 'D' : 'U';
  if (L == 'U' && !drives_is_mounted('U') && drives_mount_usb() != 0) return -1;
  n = 0;
  p[n++] = L;
  p[n++] = ':';
  p[n++] = '\\';
  for (i = 0; i < 3; i++) {
    for (k = 0; parts[i][k] && n < (int)sizeof(p) - 2; k++) p[n++] = parts[i][k];
    p[n] = 0;
    if (!desk_dir_ok(p)) drives_mkdir(p);
    p[n++] = '\\';
    p[n] = 0;
  }
  if (!desk_dir_ok(p)) return -1;
  wm_copy_str(out, max, p);
  return 0;
}

/* Nome do icone em edicao: Enter grava (rename no disco), Esc cancela.
 * Como no Windows, num arquivo so o nome fica marcado (a extensao nao):
 * digitar troca "arquivo" e o ".txt" continua. desk_ren_seln = letras
 * marcadas a partir do inicio; desk_ren_caret = onde a proxima letra entra. */
static void desk_ren_start(int i) {
  int k, dot = -1;
  if (i < 0 || i >= desk_n) return;
  for (k = 0; desk_items[i].name[k] && k < DESK_NAME - 1; k++) {
    desk_ren_buf[k] = desk_items[i].name[k];
    if (desk_ren_buf[k] == '.') dot = k;
  }
  desk_ren_buf[k] = 0;
  desk_ren_len = k;
  desk_ren_all = 1;
  desk_ren_seln = (!desk_items[i].dir && dot > 0) ? dot : k;
  desk_ren_caret = desk_ren_seln;
  wm_copy_str(desk_ren_old, (int)sizeof(desk_ren_old), desk_items[i].name);
  desk_ren = i;
}

static void desk_ren_commit(void) {
  struct desk_item* it;
  char to[DESK_PATH];
  int plen, nlen, i, same = 1;
  if (desk_ren < 0 || desk_ren >= desk_n) {
    desk_ren = -1;
    return;
  }
  it = &desk_items[desk_ren];
  desk_ren = -1;
  while (desk_ren_len > 0 && (desk_ren_buf[desk_ren_len - 1] == ' ' ||
                              desk_ren_buf[desk_ren_len - 1] == '.'))
    desk_ren_len--;
  desk_ren_buf[desk_ren_len] = 0;
  if (!desk_ren_len) return;
  for (i = 0; it->name[i] || desk_ren_buf[i]; i++)
    if (it->name[i] != desk_ren_buf[i]) same = 0;
  if (same) return;
  /* so maiusculas/minusculas mudaram: o FAT acharia o proprio arquivo */
  if (desk_nome_eq(it->name, desk_ren_buf)) same = 2;
  nlen = 0;
  while (it->name[nlen]) nlen++;
  plen = 0;
  while (it->path[plen]) plen++;
  plen -= nlen;
  if (plen <= 0 || plen + desk_ren_len >= (int)sizeof(to)) return;
  for (i = 0; i < plen; i++) to[i] = it->path[i];
  for (i = 0; i < desk_ren_len; i++) to[plen + i] = desk_ren_buf[i];
  to[plen + desk_ren_len] = 0;
  if (same != 2 && (desk_dir_ok(to) || file_size(to) >= 0)) {
    app_status_set("ja existe com esse nome");
    return;
  }
  if (drives_rename(it->path, to) != 0) {
    app_status_set("nao renomeou");
    return;
  }
  desk_load();
}

/* Tira as letras [a, b) do nome em edicao. */
static void desk_ren_cut(int a, int b) {
  int i;
  if (a < 0) a = 0;
  if (b > desk_ren_len) b = desk_ren_len;
  if (a >= b) return;
  for (i = b; i <= desk_ren_len; i++) desk_ren_buf[a + i - b] = desk_ren_buf[i];
  desk_ren_len -= b - a;
  if (desk_ren_caret > b) desk_ren_caret -= b - a;
  else if (desk_ren_caret > a) desk_ren_caret = a;
}

/* Tecla durante a edicao (ASCII; 0 ignora). Setas/Home/End: desk_ren_nav. */
static void desk_ren_key(int c) {
  if (desk_ren_all && c != '\r' && c != '\n' && c != 27) {
    desk_ren_all = 0;
    if (c == 8 || (c >= 32 && c < 127)) {
      /* digitar substitui o trecho marcado (o nome, sem a extensao) */
      desk_ren_cut(0, desk_ren_seln);
      desk_ren_caret = 0;
      if (c == 8) return;
    }
  }
  if (desk_ren_caret < 0 || desk_ren_caret > desk_ren_len) desk_ren_caret = desk_ren_len;
  if (c == '\r' || c == '\n') desk_ren_commit();
  else if (c == 27) desk_ren = -1;
  else if (c == 8) {
    if (desk_ren_caret > 0) desk_ren_cut(desk_ren_caret - 1, desk_ren_caret);
  } else if (c >= 32 && c < 127 && desk_ren_len < DESK_NAME - 1 && c != '\\' && c != '/' &&
             c != ':' && c != '*' && c != '?' && c != '"' && c != '<' && c != '>' && c != '|') {
    /* nome longo: aceita espaco e minusculas (antes so 8.3 em maiusculas) */
    int i;
    for (i = desk_ren_len; i >= desk_ren_caret; i--) desk_ren_buf[i + 1] = desk_ren_buf[i];
    desk_ren_buf[desk_ren_caret++] = (char)c;
    desk_ren_len++;
  }
}

/* Setas no nome em edicao: 0x4B esquerda, 0x4D direita, 0x47 Home, 0x4F
 * End, 0x53 Del (scancodes da tecla estendida). */
static void desk_ren_nav(int sc) {
  if (desk_ren_all) {
    desk_ren_all = 0;
    if (sc == 0x53) {
      desk_ren_cut(0, desk_ren_seln);
      desk_ren_caret = 0;
      return;
    }
    if (sc == 0x4B) desk_ren_caret = 0;
    else if (sc == 0x4D) desk_ren_caret = desk_ren_seln;
  }
  if (sc == 0x4B && desk_ren_caret > 0) desk_ren_caret--;
  else if (sc == 0x4D && desk_ren_caret < desk_ren_len) desk_ren_caret++;
  else if (sc == 0x47) desk_ren_caret = 0;
  else if (sc == 0x4F) desk_ren_caret = desk_ren_len;
  else if (sc == 0x53) desk_ren_cut(desk_ren_caret, desk_ren_caret + 1);
}

/* Botao direito no desktop > Novo arquivo: arquivo.txt vazio, depois
 * arquivo2.txt, arquivo3.txt... (como o "Novo Documento de Texto" do
 * Windows), ja com o nome em edicao. */
static void desk_new_file(void) {
  char root[48];
  char full[80];
  char name[24];
  int i, n, k;
  if (desk_ensure_root(root, (int)sizeof(root)) != 0) {
    app_status_set("sem pasta do desktop");
    return;
  }
  for (i = 1; i < 1000; i++) {
    n = 0;
    for (k = 0; "arquivo"[k]; k++) name[n++] = "arquivo"[k];
    if (i > 1) {
      if (i >= 100) name[n++] = (char)('0' + i / 100);
      if (i >= 10) name[n++] = (char)('0' + (i / 10) % 10);
      name[n++] = (char)('0' + i % 10);
    }
    name[n++] = '.';
    name[n++] = 't';
    name[n++] = 'x';
    name[n++] = 't';
    name[n] = 0;
    wm_copy_str(full, (int)sizeof(full), root);
    n = 0;
    while (full[n]) n++;
    wm_copy_str(full + n, (int)sizeof(full) - n, name);
    if (desk_dir_ok(full) || file_size(full) >= 0) continue;
    if (file_save(full, "", 0) < 0 || file_size(full) < 0) break;
    desk_load();
    for (k = 0; k < desk_n; k++)
      if (desk_nome_eq(desk_items[k].name, name)) {
        desk_mark_item(k);
        desk_ren_start(k);
        break;
      }
    return;
  }
  app_status_set("nao criou o arquivo");
}

/* Botao direito no desktop > Nova pasta: NOVAPASTA, NOVAP001, ... */
static void desk_new_folder(void) {
  char root[48];
  char full[64];
  int i, n;
  if (desk_ensure_root(root, (int)sizeof(root)) != 0) {
    app_status_set("sem pasta do desktop");
    return;
  }
  for (i = 0; i < 100; i++) {
    char name[12];
    if (i == 0) wm_copy_str(name, (int)sizeof(name), "NOVAPASTA");
    else {
      wm_copy_str(name, (int)sizeof(name), "NOVAP000");
      name[5] = (char)('0' + i / 100);
      name[6] = (char)('0' + (i / 10) % 10);
      name[7] = (char)('0' + i % 10);
    }
    wm_copy_str(full, (int)sizeof(full), root);
    n = 0;
    while (full[n]) n++;
    wm_copy_str(full + n, (int)sizeof(full) - n, name);
    if (desk_dir_ok(full) || file_size(full) >= 0) continue;
    if (drives_mkdir(full) == 0) {
      int k;
      desk_load();
      for (k = 0; k < desk_n; k++) {
        int j;
        for (j = 0; name[j] && desk_items[k].name[j] == name[j]; j++) { }
        if (!name[j] && !desk_items[k].name[j]) {
          desk_ren_start(k);
          break;
        }
      }
      return;
    }
  }
  app_status_set("nao criou a pasta");
}

/* Atalho .LNK: primeira linha do arquivo e o caminho do .EXE. */
static int desk_lnk_target(const char* lnk, char* out, int max) {
  char buf[300]; /* alvo com nome longo */
  int n = file_load(lnk, buf, (int)sizeof(buf));
  int i, j = 0;
  if (n <= 0) return 0;
  if (n >= (int)sizeof(buf)) n = (int)sizeof(buf) - 1;
  buf[n] = 0;
  i = 0;
  while (buf[i] == ' ' || buf[i] == '\t') i++;
  for (; buf[i] && buf[i] != '\r' && buf[i] != '\n' && j < max - 1; i++) out[j++] = buf[i];
  while (j > 0 && (out[j - 1] == ' ' || out[j - 1] == '\t')) j--;
  out[j] = 0;
  return j > 0;
}

static int desk_place(int index, int icon, int ch, int scale, int sw, int sh, int bar_h,
                      int* x, int* y) {
  int label_w = 12 * FONT_W * scale;
  int cell_w = icon + 16;
  int cell_h = icon + 6 + ch;
  int x0, cols, rows, col, row, px, py, i, slot;
  if (index == desk_press && desk_arr) {
    *x = desk_drag_x;
    *y = desk_drag_y;
    return 1;
  }
  /* posicao do usuario: so se o icone cabe na area de agora (sem a tela
   * estendida, um icone da segunda tela volta para a grade) */
  if (desk_pos_de(index, &px, &py) && px >= 0 && py >= 0 && px + icon <= sw &&
      py + icon <= sh - bar_h) {
    *x = px;
    *y = py;
    return 1;
  }
  /* a vaga na grade conta so os icones sem posicao propria */
  slot = 0;
  for (i = 0; i < index && i < desk_n; i++)
    if (!desk_pos_de(i, &px, &py) || px < 0 || py < 0 || px + icon > sw || py + icon > sh - bar_h)
      slot++;
  index = slot;
  /* tela estendida: a grade dos icones fica na primeira tela (2026-11-19) */
  if (gfx_wide && sw > (int)gfx_wide_x2) sw = (int)gfx_wide_x2;
  if (cell_w < label_w) cell_w = label_w;
  x0 = 12 + cell_w;
  cols = (sw - x0 - 4) / cell_w;
  rows = (sh - bar_h - 8) / cell_h;
  if (cols < 1) cols = 1;
  if (rows < 1) rows = 1;
  col = index % cols;
  row = index / cols;
  if (row >= rows) return 0;
  *x = x0 + col * cell_w;
  *y = 12 + row * cell_h;
  return 1;
}

static uint32_t desk_color(int r, int g, int b) {
  static const int pr[16] = {0, 0, 0, 0, 168, 168, 168, 168, 84, 84, 84, 84, 255, 255, 255, 255};
  static const int pg[16] = {0, 0, 168, 168, 0, 0, 84, 168, 84, 84, 255, 255, 84, 84, 255, 255};
  static const int pb[16] = {0, 168, 0, 168, 0, 168, 0, 168, 84, 255, 84, 255, 84, 255, 84, 255};
  int i, best = 0, bd = 1 << 30;
  if (gfx_bochs) return PIXA(r, g, b);
  for (i = 0; i < 16; i++) {
    int dr = r - pr[i], dg = g - pg[i], db = b - pb[i];
    int d = dr * dr + dg * dg + db * db;
    if (d < bd) {
      bd = d;
      best = i;
    }
  }
  return (uint32_t)best;
}

/* Cantos arredondados e lisos na miniatura reduzida (ARGB pre-multiplicada):
 * cada pixel do canto vale a fracao dele (4x4 amostras) dentro do arco. */
static void desk_thm_cantos(uint32_t* px, int w, int h, int rad) {
  int y, x;
  if (rad < 2) return;
  if (rad * 2 > w) rad = w / 2;
  if (rad * 2 > h) rad = h / 2;
  for (y = 0; y < h; y++) {
    int cy = y < rad ? rad : y >= h - rad ? h - rad : -1;
    if (cy < 0) continue;
    for (x = 0; x < w; x++) {
      int cx = x < rad ? rad : x >= w - rad ? w - rad : -1, a, b, in = 0;
      uint32_t p, k;
      if (cx < 0) continue;
      /* centro do arco em (cx, cy); amostras no meio de cada quarto de pixel */
      for (a = 0; a < 4; a++)
        for (b = 0; b < 4; b++) {
          int dx = (x * 4 + b) * 2 + 1 - cx * 8, dy = (y * 4 + a) * 2 + 1 - cy * 8;
          if (dx * dx + dy * dy <= rad * rad * 64) in++;
        }
      if (in == 16) continue;
      p = px[y * w + x];
      k = (uint32_t)in;
      px[y * w + x] = ((((p >> 24) & 0xFFu) * k / 16u) << 24) |
                      ((((p >> 16) & 0xFFu) * k / 16u) << 16) |
                      ((((p >> 8) & 0xFFu) * k / 16u) << 8) | ((p & 0xFFu) * k / 16u);
    }
  }
}

/* Miniatura (.THM) de uma imagem no quadrado (x, y, s) do icone. Com o prato
 * do tema (a bolha), vai dentro dela do tamanho dos outros icones e logos
 * (54%); sem prato, ocupa o quadrado. Reduz com media (icn_scale, a
 * mesma dos icones do tema) e mistura o alfa; a copia reduzida fica no item
 * ate o tamanho mudar. */
static void desk_thm_draw(struct desk_item* it, int x, int y, int s) {
  struct icn_ent e;
  int gs = s, ox = x, oy = y, prato = 0, nova;
  if (!it->px || it->tw < 1 || it->th < 1 || s < 1) return;
  if (ui_th.icons && ui_th.plate[0]) {
    if (ui_th.plate_glass) {
      prato = th_glass_plate(x, y, s);
    } else {
      struct icn_ent* p = icn_get(ui_th.plate);
      if (p) {
        icn_draw(p, x, y, s);
        prato = 1;
      }
    }
  }
  if (prato) {
    int c = s * 29 / 64;   /* centro do circulo do prato */
    gs = s * 54 / 100;   /* o tamanho do glifo e dos logos (th_desk_icon) */
    ox = x + c - gs / 2;
    oy = y + c - gs / 2;
  }
  e.src = it->px;
  e.w = it->tw;
  e.h = it->th;
  e.sc = it->sc;
  e.ss = it->ss;
  e.sw = it->sw;
  e.sh = it->sh;
  e.miss = 0;
  nova = !e.sc || e.ss != gs;
  if (!icn_scale(&e, gs)) {
    it->sc = e.sc;
    return;
  }
  if (nova) desk_thm_cantos(e.sc, e.sw, e.sh, (e.sw < e.sh ? e.sw : e.sh) / 5);
  it->sc = e.sc;
  it->ss = e.ss;
  it->sw = e.sw;
  it->sh = e.sh;
  icn_draw(&e, ox, oy, gs);
}

/* Rotulo de icone do desktop: letras com sombra direto sobre o fundo (cor ou
 * papel de parede aparecem); so o icone marcado ganha a faixa de selecao. */
/* iw = largura do icone: o rotulo fica centralizado embaixo dele. */
static void desk_label(int x, int iw, int y, const char* s, int marked, uint32_t fg,
                       uint32_t shadow, int scale) {
  int n = 0;
  {
    int tw;
    while (s[n]) n++;
    tw = wf_on() ? wfont_width(s) : n * FONT_W * scale;
    n = 0;
    /* prato do tema: o circulo tem o centro em 29/64 do icone */
    if (ui_th.icons && ui_th.plate[0] && (ui_th.plate_glass || icn_get(ui_th.plate)))
      iw = iw * 58 / 64;
    x += (iw - tw) / 2;
    if (x < 2) x = 2;
  }
  /* cores do tema so sobre o fundo do tema; com papel de parede ou cor do
   * usuario fica o rotulo claro com sombra de sempre */
  if (ui_th.modern && !desk_wall && !desk_rgb) {
    fg = gui_col(marked ? 0xFFFFFFu : ui_th.label);
    shadow = gui_col(ui_th.label_sh);
    if (!ui_th.label_sh_on && !marked) {
      if (wf_on()) {
        wf_text(x, y + 1, s, fg, 0);
        return;
      }
      draw_text_t(x, y, s, fg, scale);
      return;
    }
  }
  if (wf_on()) {
    if (marked)
      fill_round(x - 3, y, wfont_width(s) + 6, wfont_height() + 2, ui_th.modern ? 5 : 0,
                 ui_th.modern ? gui_col(UI_ACCENT) : desk_color(32, 96, 200));
    else
      wf_text(x + 1, y + 2, s, shadow, 0);
    wf_text(x, y + 1, s, fg, 0);
    return;
  }
  while (s[n]) n++;
  if (marked)
    fill_rect(x - 1, y - 1, n * FONT_W * scale + 2, glyph_rows() * scale + 2,
              desk_color(32, 96, 200));
  else
    draw_text_t(x + 1, y + 1, s, shadow, scale);
  draw_text_t(x, y, s, fg, scale);
}

/* Icone do tema para um item do desktop: o do proprio programa (FIREFOX.EXE
 * -> FIREFOX.ICN, CHROME.LNK -> CHROME.ICN), senao o do tipo. So programa e
 * atalho: um claude.txt nao ganha o logo do Claude. */
static int desk_theme_icon(const struct desk_item* it, int x, int y, int s) {
  char base[12];
  const char* kind;
  int i;
  for (i = 0; it->name[i] && it->name[i] != '.' && i < 11; i++) base[i] = it->name[i];
  base[i] = 0;
  if (!it->dir && (it->lnk || desk_ext_is(it->name, "EXE") || desk_ext_is(it->name, "BAT") ||
                   desk_ext_is(it->name, "COM")) &&
      th_desk_icon(base, x, y, s))
    return 1;
  if (it->dir) kind = "PASTA";
  else if (it->image == 1) kind = "IMAGEM";
  else if (it->image == 2) kind = "VIDEO";
  else if (it->lnk) kind = "ATALHO";
  else if (desk_ext_is(it->name, "EXE") || desk_ext_is(it->name, "BAT")) kind = "PROGRAMA";
  else kind = "ARQUIVO";
  return th_desk_icon(kind, x, y, s);
}

static void desk_draw(int icon, int ch, int scale, int sw, int sh, int bar_h,
                      uint32_t col_desk, uint32_t col_white, uint32_t col_black) {
  int i;
  (void)col_desk;   /* rotulos sem fundo (desk_label) */
  for (i = 0; i < desk_n; i++) {
    int x, y;
    struct desk_item* it = &desk_items[i];
    if (!desk_place(i, icon, ch, scale, sw, sh, bar_h, &x, &y)) break;
    if (it->px && it->tw > 0) {
      desk_thm_draw(it, x, y, icon);
    } else if (ui_th.icons && desk_theme_icon(it, x, y, icon)) {
      /* icone do tema */
    } else if (it->image == 2) {
      uint32_t bg = desk_color(24, 24, 28);
      uint32_t fg = desk_color(220, 48, 48);
      int s = icon / 5;
      int h1, h2;
      if (s < 2) s = 2;
      h1 = icon - 2 * s;
      h2 = icon - 3 * s;
      if (h1 < 1) h1 = 1;
      if (h2 < 1) h2 = 1;
      fill_rect(x, y, icon, icon, bg);
      fill_rect(x, y, icon, 1, col_black);
      fill_rect(x, y + icon - 1, icon, 1, col_black);
      fill_rect(x, y, 1, icon, col_black);
      fill_rect(x + icon - 1, y, 1, icon, col_black);
      fill_rect(x + s, y + s, s / 2 > 1 ? s / 2 : 1, h1, fg);
      fill_rect(x + s + s / 2, y + s + s / 2, s, h2, fg);
    } else if (it->dir) {
      int tab = icon / 3;
      int top = icon / 5;
      uint32_t yel = desk_color(220, 176, 32);
      if (tab < 4) tab = 4;
      if (top < 3) top = 3;
      fill_rect(x, y + top, tab, top, yel);
      fill_rect(x, y + top * 2, icon, icon - top * 2, yel);
      fill_rect(x, y + top * 2, icon, 1, col_black);
      fill_rect(x, y + icon - 1, icon, 1, col_black);
      fill_rect(x, y + top * 2, 1, icon - top * 2, col_black);
      fill_rect(x + icon - 1, y + top * 2, 1, icon - top * 2, col_black);
    } else {
      fill_rect(x, y, icon, icon, col_white);
      fill_rect(x, y, icon, 1, col_black);
      fill_rect(x, y + icon - 1, icon, 1, col_black);
      fill_rect(x, y, 1, icon, col_black);
      fill_rect(x + icon - 1, y, 1, icon, col_black);
      if (it->lnk) {
        /* seta de atalho no canto de baixo, a esquerda */
        int a = icon / 3;
        int t = a / 6 > 1 ? a / 6 : 1;
        int k;
        uint32_t blue = desk_color(32, 96, 200);
        if (a < 6) a = 6;
        fill_rect(x + 1, y + icon - 1 - a, a, a, col_white);
        fill_rect(x + 1, y + icon - 1 - a, a, 1, col_black);
        fill_rect(x + a, y + icon - 1 - a, 1, a, col_black);
        for (k = 0; k < a - 4; k++)
          fill_rect(x + 3 + k, y + icon - 4 - k - t, t, t, blue);
        fill_rect(x + a - 1 - a / 2, y + icon - a + 1, a / 2, t, blue);
        fill_rect(x + a - 2, y + icon - a + 1, t, a / 2, blue);
      }
    }
    if (i == desk_ren) {
      int bw = 12 * FONT_W * scale + 8;
      int bh = (vga_bios_font_ok ? FONT_H : 8) * scale + 4;
      /* caixa de 12 letras: nome maior rola, mostrando o cursor; marcado
       * (o nome sem a extensao) em azul */
      int cw1 = FONT_W * scale;
      int car = desk_ren_caret < 0 || desk_ren_caret > desk_ren_len ? desk_ren_len : desk_ren_caret;
      int v0 = 0, k2, nvis;
      char seg[16];
      if (car > 12) v0 = car - 12;
      if (desk_ren_all && desk_ren_seln <= 12) v0 = 0;
      nvis = desk_ren_len - v0;
      if (nvis > 12) nvis = 12;
      fill_rect(x - 2, y + icon, bw, bh, col_black);
      fill_rect(x - 1, y + icon + 1, bw - 2, bh - 2, col_white);
      for (k2 = 0; k2 < nvis; k2++) {
        int p = v0 + k2, on = desk_ren_all && p < desk_ren_seln;
        uint32_t sel = desk_color(32, 96, 200);
        seg[0] = desk_ren_buf[p];
        seg[1] = 0;
        if (on) fill_rect(x + 2 + k2 * cw1, y + icon + 2, cw1, bh - 4, sel);
        draw_string_scaled(x + 2 + k2 * cw1, y + icon + 2, seg, on ? col_white : col_black,
                           on ? sel : col_white, scale);
      }
      if (!desk_ren_all || desk_ren_seln >= desk_ren_len)
        fill_rect(x + 2 + (car - v0) * cw1, y + icon + 2, scale > 1 ? 2 : 1, bh - 4, col_black);
    } else {
      /* rotulo: o .LNK sem a extensao; nome longo encurtado com ".." para
       * nao invadir os vizinhos (o nome inteiro continua no item) */
      char lab[24];
      int k = 0, n = 0, last = -1;
      while (it->name[n]) n++;
      if (it->lnk)
        for (k = 0; k < n; k++)
          if (it->name[k] == '.') last = k;
      if (last > 0) n = last;
      if (n > DESK_LABEL) {
        for (k = 0; k < DESK_LABEL - 2; k++) lab[k] = it->name[k];
        lab[k++] = '.';
        lab[k++] = '.';
      } else {
        for (k = 0; k < n; k++) lab[k] = it->name[k];
      }
      lab[k] = 0;
      desk_label(x, icon, y + icon + 2, lab, i == desk_mark, col_white, col_black, scale);
    }
  }
}

/* icone sob (mx, my), sem contar o pulado (o que esta sendo arrastado) */
static int desk_hit_skip(int mx, int my, int icon, int ch, int scale, int sw, int sh, int bar_h,
                         int skip) {
  int i;
  for (i = 0; i < desk_n; i++) {
    int x, y;
    if (!desk_place(i, icon, ch, scale, sw, sh, bar_h, &x, &y)) break;
    if (i != skip && wm_pt(mx, my, x, y, icon, icon + 2 + ch)) return i;
  }
  return -1;
}

static int desk_hit(int mx, int my, int icon, int ch, int scale, int sw, int sh, int bar_h) {
  return desk_hit_skip(mx, my, icon, ch, scale, sw, sh, bar_h, -1);
}

static void wm_open_browser(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Navegador")) return;
  if (desk_find("D:\\BROWSER.EXE", exe, (int)sizeof(exe)) && file_size(exe) > 0) {
    wm_exec(wins, focus, big, exe);
    return;
  }
  {
    int nw = wm_new_run_window(wins, big, "Navegador", 0);
    serial_puts("[visual] sem D:BROWSER.EXE nem U:BROWSER.EXE (make disk-files)\n");
    if (nw >= 0) {
      run_puts("BROWSER.EXE nao encontrado em D:\\ nem em U:\\.\n\n"
               "Feche o QEMU e rode no Linux/WSL:\n"
               "  make disk-files\n"
               "  make run\n");
      run_out = 0;
      *focus = nw;
    }
  }
}

static void wm_open_video(struct wm_win* wins, int* focus, int big, const char* file) {
  char* argv[3];
  char exe[48];
  if (file && desk_find("D:\\VIDPLAY.EXE", exe, (int)sizeof(exe)) && file_size(exe) > 0) {
    argv[0] = exe;
    argv[1] = (char*)file;
    argv[2] = 0;
    wm_exec_sox(wins, focus, big, argv[0], app_win, 2, argv);
    return;
  }
  {
    int nw = wm_new_run_window(wins, big, "Video", 0);
    if (nw >= 0) {
      run_puts("VIDPLAY.EXE nao encontrado em D:\\ nem em U:\\.\n\n"
               "Feche o QEMU e rode:\n"
               "  make disk-files\n"
               "  make run\n");
      run_out = 0;
      *focus = nw;
    }
  }
}

static void wm_open_image(struct wm_win* wins, int* focus, int big, const char* file) {
  char* argv[3];
  char exe[48];
  if (file && desk_find("D:\\IMAGEVW.EXE", exe, (int)sizeof(exe)) && file_size(exe) > 0) {
    argv[0] = exe;
    argv[1] = (char*)file;
    argv[2] = 0;
    wm_exec_sox(wins, focus, big, argv[0], app_win, 2, argv);
    return;
  }
  {
    int nw = wm_new_run_window(wins, big, "Imagem", 0);
    if (nw >= 0) {
      run_puts("IMAGEVW.EXE nao encontrado em D:\\ nem em U:\\.\n\n"
               "Feche o QEMU e rode:\n"
               "  make disk-files\n"
               "  make run\n");
      run_out = 0;
      *focus = nw;
    }
  }
}

/* janela preta com ">_", o atalho do prompt no desktop */
static void draw_cmd_icon(int x, int y, int s, uint32_t fg, uint32_t bg) {
  int i;
  fill_rect(x, y, s, s, bg);
  fill_rect(x, y, s, 1, fg);
  fill_rect(x, y + s - 1, s, 1, fg);
  fill_rect(x, y, 1, s, fg);
  fill_rect(x + s - 1, y, 1, s, fg);
  if (s >= FONT_W * 2 + 6) {
    int rows = glyph_rows();
    draw_string_scaled(x + 4, y + (s - rows) / 2, ">_", fg, bg, 1);
    return;
  }
  for (i = 0; i < 4 && 3 + i < s; i++) {
    put_pixel(x + 3 + i, y + s / 2 - 3 + i, fg);
    put_pixel(x + 3 + i, y + s / 2 + 3 - i, fg);
  }
}

/* globo: circulo, equador e um meridiano, para o icone WEB do desktop */
static void draw_nav_icon(int x, int y, int s, uint32_t bg, uint32_t fg) {
  int cx, cy, r, i, j;
  fill_rect(x, y, s, s, bg);
  fill_rect(x, y, s, 1, fg);
  fill_rect(x, y + s - 1, s, 1, fg);
  fill_rect(x, y, 1, s, fg);
  fill_rect(x + s - 1, y, 1, s, fg);
  cx = x + s / 2;
  cy = y + s / 2;
  r = s / 2 - (s > 20 ? 4 : 2);
  if (r < 2) return;
  for (j = -r; j <= r; j++) {
    for (i = -r; i <= r; i++) {
      int d = i * i + j * j;
      int rim = d <= r * r && d >= (r - 1) * (r - 1);
      int eq = (j == 0) && d <= r * r;
      int mer = 0;
      if (d <= r * r) {
        int e = i * i * 4 + j * j;
        int inner = r > 2 ? (r - 2) * (r - 2) : 0;
        mer = e <= r * r && e >= inner;
      }
      if (rim || eq || mer) put_pixel(cx + i, cy + j, fg);
    }
  }
}

static void wm_open_app(struct wm_win* wins, int* focus, int big) {
  int i = wm_alloc(wins);
  struct app_state* st;
  if (i < 0) return;
  st = (struct app_state*)kmalloc(sizeof(struct app_state));
  if (!st) return;
  app_zero(st);
  wins[i].kind = WM_KIND_APP;
  wins[i].st = st;
  wm_place(&wins[i], wins, big, WM_KIND_APP);
  wins[i].used = 1;
  app_win = &wins[i];
  app_api_init();
  if (asm_build("explorer.asm") != 0) {
    app_set_title("Explorer");
    app_add("nao montou explorer.asm");
    app_status_set("asm explorer.asm no DOS");
    wm_raise(&wins[i]);
    *focus = i;
    return;
  }
  app_entry = (win_app_fn)PROG_SLOT;
  app_entry(WIN_MSG_INIT, app_api_table, st);
  wm_raise(&wins[i]);
  *focus = i;
}

/* Menu Iniciar: EXPLORER.EXE; sem ele no disco, o explorer.asm embutido. */
static void wm_open_explorer(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Explorer")) return;
  if (desk_find("D:\\EXPLORER.EXE", exe, (int)sizeof(exe)) && file_size(exe) > 0) {
    wm_exec(wins, focus, big, exe);
    return;
  }
  serial_puts("[visual] sem D:EXPLORER.EXE nem U:EXPLORER.EXE; usando explorer.asm\n");
  wm_open_app(wins, focus, big);
}

/* Clique numa pasta do desktop: Explorer em "visao de pasta" (EXPLORER /P
 * caminho). 0 se nao achou o EXPLORER.EXE (quem chama mostra a listagem). */
static int wm_open_folder(struct wm_win* wins, int* focus, int big, const char* path) {
  char exe[48];
  char* argv[4];
  if (!desk_find("D:\\EXPLORER.EXE", exe, (int)sizeof(exe)) || file_size(exe) <= 0) return 0;
  argv[0] = exe;
  argv[1] = (char*)"/P";
  argv[2] = (char*)path;
  argv[3] = 0;
  wm_exec_sox(wins, focus, big, exe, app_win, 3, argv);
  return 1;
}

static void wm_open_mgr(struct wm_win* wins, int* focus, int big) {
  int i = wm_find_kind(wins, WM_KIND_MGR);
  if (i < 0) i = wm_alloc(wins);
  if (i < 0) return;
  if (!wins[i].used) {
    wins[i].used = 1;
    wins[i].kind = WM_KIND_MGR;
    int scale = big ? 2 : 1;
    int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
    int title_h = ch + (big ? 4 : 2);
    int mx0, mw;
    wins[i].x = big ? gfx_sx(80) : 36;
    wins[i].y = big ? gfx_sy(56) : 8;
    /* largura: metade do monitor da esquerda (com dois monitores, so o 1o) */
    gfx_tela_de(0, &mx0, &mw);
    wins[i].w = big ? mw / 2 : 220;
    /* altura: a barra do menu e as MGR_LINES linhas, mais os dois respiros */
    wins[i].h = title_h + note_menubar_h(ch) + 8 + MGR_LINES * (ch + 2 * scale) + 8 * scale + 8;
    wm_clamp_rect(&wins[i].x, &wins[i].y, &wins[i].w, &wins[i].h, big);
    wm_copy_str(wins[i].title, (int)sizeof(wins[i].title), "Gerenciador");
  }
  wm_raise(&wins[i]);
  *focus = i;
}

static void wm_open_display(struct wm_win* wins, int* focus, int big) {
  int scale = big ? 2 : 1;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int ih = ch + (big ? 4 : 2);
  int title_h = ch + (big ? 4 : 2);
  int i = wm_find_kind(wins, WM_KIND_DISP);
  if (i < 0) i = wm_alloc(wins);
  if (i < 0) return;
  if (!wins[i].used) {
    wins[i].used = 1;
    wins[i].kind = WM_KIND_DISP;
    wins[i].st = 0;
    wins[i].w = (gfx_gop ? 21 : 12) * FONT_W * scale + 48;  /* GOP: "(reinicie)" */
    wins[i].h = title_h + 8 + DISP_N * ih + 8;
    wins[i].x = big ? gfx_sx(160) : 40;
    wins[i].y = big ? gfx_sy(80) : 16;
    wm_clamp_rect(&wins[i].x, &wins[i].y, &wins[i].w, &wins[i].h, big);
    wm_copy_str(wins[i].title, (int)sizeof(wins[i].title), "Configuracoes de tela");
  }
  disp_hot = -1;
  disp_scroll = 0;
  wm_raise(&wins[i]);
  *focus = i;
}

static int font_sample_h(int scale) {
  if (scale < 1) scale = 1;
  return FONT_H * scale;
}

static int font_list_y(struct wm_win* w, int title_h, int scale) {
  return w->y + title_h + 8 + font_sample_h(scale) + 8;
}

static void font_blit(int px, int py, int max_x, const char* s, int which, int scale,
                      uint32_t fg, uint32_t bg) {
  int rows = (which == 0 && vga_bios_font_ok) ? FONT_H : 8;
  if (scale < 1) scale = 1;
  while (*s) {
    unsigned char c = (unsigned char)*s++;
    const uint8_t* g;
    int i, x;
    if (px + FONT_W * scale > max_x) break;
    if (which == 0 && vga_bios_font_ok)
      g = &vga_bios_font[(uint32_t)c * 32u];
    else if (c >= 32 && c <= 126)
      g = font8x8_basic[c - 32];
    else
      g = font8x8_basic['?' - 32];
    for (i = 0; i < rows; i++) {
      uint8_t bits = g[i];
      for (x = 0; x < FONT_W; x++) {
        uint32_t col = (bits & (uint8_t)(1u << (7 - x))) ? fg : bg;
        if (scale == 1)
          put_pixel(px + x, py + i, col);
        else
          fill_rect(px + x * scale, py + i * scale, scale, scale, col);
      }
    }
    px += FONT_W * scale;
  }
}

static void font_draw(struct wm_win* w, int title_h, int scale,
                      uint32_t col_win, uint32_t col_title, uint32_t col_white, uint32_t col_black) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int ih = ch + (scale > 1 ? 4 : 2);
  int y0 = font_list_y(w, title_h, scale);
  int which = (font_sel == 0 && vga_bios_font_ok) ? 0 : 1;
  int i;
  font_blit(w->x + 8, w->y + title_h + 8, w->x + w->w - 4,
            "Exemplo de fonte digitada", which, scale, col_black, col_win);
  for (i = 0; i < 2; i++) {
    int on = (i == which);
    int ry = y0 + i * ih;
    const char* name = i == 0 ? "VGA" : "8x8";
    fill_rect(w->x + 4, ry, w->w - 8, ih, col_win);
    draw_string_scaled(w->x + 10, ry + (ih - ch) / 2, name, col_black, col_win, scale);
    if (on)
      draw_string_scaled(w->x + w->w - FONT_W * scale - 12, ry + (ih - ch) / 2,
                         "*", col_black, col_win, scale);
  }
  (void)col_title;
  (void)col_white;
}

static void wm_open_fonts(struct wm_win* wins, int* focus, int big) {
  int scale = big ? 2 : 1;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int ih = ch + (big ? 4 : 2);
  int title_h = ch + (big ? 4 : 2);
  int i = wm_find_kind(wins, WM_KIND_FONT);
  if (i < 0) i = wm_alloc(wins);
  if (i < 0) return;
  if (!wins[i].used) {
    wins[i].used = 1;
    wins[i].kind = WM_KIND_FONT;
    wins[i].st = 0;
    wins[i].w = 26 * FONT_W * scale + 24;
    wins[i].h = title_h + 8 + font_sample_h(scale) + 8 + 2 * ih + 8;
    wins[i].x = big ? gfx_sx(180) : 36;
    wins[i].y = big ? gfx_sy(90) : 18;
    wm_clamp_rect(&wins[i].x, &wins[i].y, &wins[i].w, &wins[i].h, big);
    wm_copy_str(wins[i].title, (int)sizeof(wins[i].title), "Fontes");
  }
  wm_raise(&wins[i]);
  *focus = i;
}

/* Texto que o bloco de notas abre sozinho (sem LINKEXT; a mesma lista do
 * @NOTEPAD do LINKEXT.CFG de exemplo). */
static int desk_is_text(const char* name) {
  static const char* const ext[] = {"TXT", "MD", "LOG", "INI", "CFG", "C", "H", "CSV"};
  int n = 0, dot = -1, i, k;
  while (name[n]) n++;
  for (i = 0; i < n; i++)
    if (name[i] == '.') dot = i;
  if (dot <= 0) return 0;
  for (k = 0; k < (int)(sizeof(ext) / sizeof(ext[0])); k++) {
    const char* e = ext[k];
    for (i = 0; e[i] && dot + 1 + i < n; i++) {
      char c = name[dot + 1 + i];
      if (c >= 'a' && c <= 'z') c = (char)(c - 32);
      if (c != e[i]) break;
    }
    if (!e[i] && dot + 1 + i == n) return 1;
  }
  return 0;
}

/* NOTEPAD.EXE (programa proprio: \SODOS ou a PATH). 0 = nao esta no disco. */
static int notepad_exe(char* out, int max) {
  if (desk_find("D:\\SODOS\\NOTEPAD.EXE", out, max)) return 1;
  return mod_find_exe("NOTEPAD", out, max) == 0;
}

/* Bloco de notas com o arquivo (file 0 = documento novo): o NOTEPAD.EXE,
 * uma janela por chamada como no Windows; sem ele, o do proprio WIN. */
static void wm_open_notepad_file(struct wm_win* wins, int* focus, int big, const char* file) {
  char exe[DRV_PATH];
  int ni;
  if (notepad_exe(exe, (int)sizeof(exe))) {
    wm_exec_arg(wins, focus, big, exe, file && file[0] ? file : 0);
    return;
  }
  wm_open_note_win(wins, focus, big);
  if (!file || !file[0]) return;
  note_load(file);
  ni = wm_find_kind(wins, WM_KIND_NOTE);
  if (ni >= 0) note_set_title(&wins[ni]);
}

/* Abre um item: do desktop ou um atalho de dentro de uma BOX. */
static void desk_abre(struct wm_win* wins, int* focus, int big,
                      const struct desk_item* it) {
  if (it->dir &&
      wm_open_folder(wins, focus, big, it->path)) {
    /* aberta no Explorer (visao de pasta) */
  } else if (it->dir) {
    char listing[512];
    int nw = wm_new_run_window(wins, big, it->name, 0);
    if (nw >= 0) {
      run_puts("Pasta ");
      run_puts(it->path);
      run_puts("\n");
      if (file_list(it->path, listing, (int)sizeof(listing)) > 0)
        run_puts(listing);
      else run_puts("(vazio)\n");
      run_out = 0;
      *focus = nw;
    }
  } else if (it->lnk) {
    char tgt[DESK_PATH];
    char exe[DESK_PATH];
    if (desk_lnk_target(it->path, tgt, (int)sizeof(tgt))) {
      /* atalho para uma pasta (a Lixeira: D:\USER\DEFAULT\Trash\): abre no
       * Explorer, como uma pasta do desktop */
      int tl = 0;
      char lst[8];
      while (tgt[tl]) tl++;
      if (tl > 3 && tgt[tl - 1] != '\\' && tl < (int)sizeof(tgt) - 1 && file_size(tgt) < 0) {
        tgt[tl++] = '\\';
        tgt[tl] = 0;
      }
      if (tl > 3 && tgt[tl - 1] == '\\' && file_list(tgt, lst, (int)sizeof(lst)) >= 0 &&
          wm_open_folder(wins, focus, big, tgt)) {
        desk_kbd = 0;
        return;
      }
      if (tl > 3 && tgt[tl - 1] == '\\') tgt[--tl] = 0;
      if (!desk_find(tgt, exe, (int)sizeof(exe)))
        wm_copy_str(exe, (int)sizeof(exe), tgt);
      wm_exec(wins, focus, big, exe);
    } else
      app_status_set("atalho vazio");
  } else if (linkext_fn && !app_is_prog(it->name) &&
             linkext_fn(it->path) == 0) {
    /* LINKEXT.DLL achou o programa da extensao (abre no proximo quadro) */
  } else if (it->image == 1)
    wm_open_image(wins, focus, big, it->path);
  else if (it->image == 2)
    wm_open_video(wins, focus, big, it->path);
  else if (app_is_prog(it->name)) {
    char exe[DESK_PATH];
    if (!desk_find(it->path, exe, (int)sizeof(exe)))
      wm_copy_str(exe, (int)sizeof(exe), it->path);
    wm_exec(wins, focus, big, exe);
  }
  else if (desk_is_text(it->name))
    wm_open_notepad_file(wins, focus, big, it->path);
  else {
    int nw = wm_new_run_window(wins, big, it->name, 0);
    if (nw >= 0) {
      run_puts(it->name);
      run_puts("\n");
      run_out = 0;
      *focus = nw;
    }
  }
  desk_kbd = 0;
}

/* Abre o icone i da pasta do desktop (clique, ou Abrir no botao direito). */
static void desk_activate(struct wm_win* wins, int* focus, int big, int i) {
  desk_abre(wins, focus, big, &desk_items[i]);
}

/* Menu de contexto do desktop. pop_kind 0 (fundo): Nova pasta, Novo arquivo,
 * Console, Configuracoes de tela, Design, Novo ambiente (BOX). pop_kind 1 (botao direito num
 * icone da pasta do desktop, pop_item): Abrir, Renomear. pop_kind 2 (atalho
 * de dentro de uma BOX): Abrir, Remover da BOX. */
#define POP_N 6
#define POP_ICON_N 2
static int pop_kind;
static int pop_item = -1;
static int pop_count(void) { return pop_kind ? POP_ICON_N : POP_N; }
static const char* pop_label(int i) {
  static const char* const fundo[POP_N] = {"Nova pasta", "Novo arquivo", "Console",
                                           "Configuracoes de tela", "Design",
                                           "Novo ambiente"};
  static const char* const icone[POP_ICON_N] = {"Abrir", "Renomear"};
  static const char* const atalho[POP_ICON_N] = {"Abrir", "Remover da BOX"};
  if (pop_kind == 2 && i >= 0 && i < POP_ICON_N) return atalho[i];
  if (i < 0 || i >= pop_count()) return "";
  return pop_kind ? icone[i] : fundo[i];
}
static void pop_geom(int ax, int ay, int scale, int scr_w, int scr_h, int bar_h,
                     int* x, int* y, int* rw, int* rh) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int item_h = ch + (scale > 1 ? 8 : 4);
  *rw = (pop_kind ? 16 : 22) * FONT_W * scale + 16;
  if (ui_th.icons) *rw += item_h * 6 / 10 + 10;   /* o icone do menu_row */
  *rh = item_h * pop_count() + 4;
  *x = ax;
  *y = ay;
  if (*x + *rw > scr_w - 2) *x = scr_w - 2 - *rw;
  if (*y + *rh > scr_h - bar_h - 2) *y = scr_h - bar_h - 2 - *rh;
  if (*x < 2) *x = 2;
  if (*y < 2) *y = 2;
}

static int ui_logo_x(int w, int lw);   /* definido junto da barra de tarefas */

/* Linhas do menu Iniciar. */
#define MENU_N 7
#define MENU_CFG 3    /* abre o submenu Configuracoes */
#define MENU_SAIR 6   /* abre o submenu do Sair */
static const char* const menu_labels[MENU_N] = {
  "Bloco de notas", "Gerenciador", "Explorer", "Configuracoes", "Navegador", "Command", "Sair"
};

struct start_menu {
  int x, y, w, h, item_h, n;
  int sub_x, sub_y, sub_w, sub_h;
  int mode_x, mode_y, mode_w, mode_h;
  int sair_x, sair_y, sair_w, sair_h;   /* submenu do Sair (menu_cfg == 2) */
};

/* Submenu do Sair: menu_cfg (e *c_cfg no desktop vivo) vale 1 para o de
 * Configuracoes e 2 para este. */
#define SAIR_N 3
static const char* const sair_labels[SAIR_N] = { "Fechar ambiente", "Reiniciar", "Desligar" };
int cmd_reboot(int argc, char** argv);     /* kernel/version.c */
int cmd_desligar(int argc, char** argv);

/* Reiniciar (1) ou Desligar (2) pelo menu S: registra nos logs e nao volta. */
static void sair_maquina(int item) {
  char* av[2];
  av[0] = item == 1 ? "reboot" : "desligar";
  av[1] = "(menu S do WIN)";
  serial_puts(item == 1 ? "[visual] Reiniciar (menu)\n" : "[visual] Desligar (menu)\n");
  if (item == 1) cmd_reboot(2, av);
  else cmd_desligar(2, av);
}

static void start_menu_geom(struct start_menu* m, int scr_w, int scr_h, int bar_h,
                            int menu_w, int menu_item_h, int scale) {
  m->n = MENU_N;
  if (ui_th.icons) menu_w += menu_item_h * 6 / 10 + 10;
  {
    int big = scr_h >= 400;
    int lw = (big ? 7 : 4) * FONT_W * scale + (big ? 16 : 8);
    m->x = ui_logo_x(scr_w, lw);
    if (m->x + menu_w > scr_w - 2) m->x = scr_w - menu_w - 2;
    if (m->x < 2) m->x = 2;
  }
  m->w = menu_w;
  m->item_h = menu_item_h;
  m->h = menu_item_h * m->n + 4;
  m->y = scr_h - bar_h - m->h;
  m->sub_w = 18 * FONT_W * scale + 16 + (ui_th.icons ? menu_item_h * 6 / 10 + 10 : 0);
  m->sub_h = menu_item_h * 7 + 4;
  m->sub_x = m->x + m->w - 4;
  m->sub_y = m->y + MENU_CFG * menu_item_h;
  if (m->sub_x + m->sub_w > scr_w - 2)
    m->sub_x = m->x - m->sub_w + 4;
  if (m->sub_y + m->sub_h > scr_h - bar_h)
    m->sub_y = scr_h - bar_h - m->sub_h;
  m->mode_w = (gfx_gop ? 21 : 10) * FONT_W * scale + 16;  /* GOP: "(reinicie)" */
  m->mode_h = DISP_N * menu_item_h + 4;
  m->mode_x = m->sub_x + m->sub_w - 4;
  m->mode_y = m->sub_y;
  if (m->mode_x + m->mode_w > scr_w - 2)
    m->mode_x = m->sub_x - m->mode_w + 4;
  if (m->mode_y + m->mode_h > scr_h - bar_h)
    m->mode_y = scr_h - bar_h - m->mode_h;
  if (m->mode_y < 2) m->mode_y = 2;
  m->sair_w = m->sub_w;
  m->sair_h = menu_item_h * SAIR_N + 4;
  m->sair_x = m->x + m->w - 4;
  m->sair_y = m->y + MENU_SAIR * menu_item_h;
  if (m->sair_x + m->sair_w > scr_w - 2)
    m->sair_x = m->x - m->sair_w + 4;
  if (m->sair_y + m->sair_h > scr_h - bar_h)
    m->sair_y = scr_h - bar_h - m->sair_h;
}

/* Linha do submenu do Sair sob (x,y), ou -1. */
static int sair_item(const struct start_menu* m, int x, int y) {
  int it;
  if (!wm_pt(x, y, m->sair_x, m->sair_y, m->sair_w, m->sair_h)) return -1;
  it = (y - m->sair_y - 2) / (m->item_h > 0 ? m->item_h : 1);
  if (it < 0) it = 0;
  if (it >= SAIR_N) it = SAIR_N - 1;
  return it;
}

static void menu_row(int x, int y, int w, int h, const char* label, int hot, int arrow,
                     uint32_t col_win, uint32_t col_title, uint32_t col_white,
                     uint32_t col_black, int scale) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int ty = y + (h - ch) / 2;
  (void)col_win;
  (void)col_black;
  (void)col_title;
  (void)col_white;
  const char* ic = th_menu_icon(label);
  struct icn_ent* ie = ic ? icn_get(ic) : 0;
  int tx = x + 12;
  if (hot) fill_round(x + 2, y, w - 4, h, ui_th.modern ? 8 : 6, gui_col(UI_HOT));
  if (ie) {
    int is = h * 6 / 10;
    icn_draw(ie, x + 12, y + (h - is) / 2, is);
    tx += is + 10;
  }
  draw_text_t(tx, ty, label, gui_col(hot ? UI_HOT_TEXT : UI_TEXT), scale);
  if (arrow)
    draw_text_t(x + w - FONT_W * scale - 14, ty, ">", gui_col(UI_DIM), scale);
}

static void menu_frame(int x, int y, int w, int h, uint32_t edge) {
  (void)edge;
  round_frame(x, y, w, h, UI_RADIUS, gui_col(UI_BORDER));
}

/* Desktop vivo enquanto um .EXE (o navegador) ocupa o processador. */
static struct wm_win* c_wins;
static int* c_focus;
static int* c_cfg;
static int* c_tela;
static int c_big, c_scale, c_bar_h, c_title_h, c_start_w, c_menu_w, c_item_h;
static int c_icon, c_icon2_y, c_icon3_y, c_icon4_y;
static uint32_t c_desk, c_win, c_title, c_bar, c_white, c_black, c_btn, c_inactive;

/* A janela de texto do .EXE fica escondida enquanto a janela grafica dele esta aberta. */
static int at_res_alive(void);
static int at_res_task = -1; /* WINTAB.EXE residente, esperando o proximo Alt+Tab */
static int wk_res_alive(void);
static int wk_res_task = -1; /* WINMENU.EXE residente, esperando a proxima tecla Win */
static int wk_res_pid = -1;
static int la_res_alive(void);
static int la_res_task = -1; /* LAUNCHER.EXE residente, esperando o botao SODOS */
static int la_res_pid = -1;
static volatile int la_seq;  /* +1 a cada abertura pedida pelo botao SODOS */
static uint32_t la_pedido_at;

static int run_hidden(struct wm_win* w) {
  int i;
  if (!w || !gtasks || !gwins || w->kind != WM_KIND_RUN) return 0;
  for (i = 0; i < task_n; i++) {
    if (!gtasks[i].used || gtasks[i].run != w) continue;
    if (i == at_res_task && at_res_alive()) return 1; /* WINTAB parado: sem janela */
    if (i == wk_res_task && wk_res_alive()) return 1; /* WINMENU idem */
    if (i == la_res_task && la_res_alive()) return 1; /* LAUNCHER residente idem */
    if (gtasks[i].gid >= 0 && gtasks[i].gid < GUI_MAX && gwins[gtasks[i].gid].open) return 1;
  }
  return 0;
}

static int bx_some(int i, int min);
static int stack_top_z(struct wm_win* wins) {
  int i, top = 0;
  if (wins) {
    for (i = 0; i < WM_MAX; i++)
      if (wins[i].used && !bx_some(i, wins[i].min) && !run_hidden(&wins[i]) && wins[i].z > top)
        top = wins[i].z;
  }
  if (gwins) for (i = 0; i < GUI_MAX; i++)
    if (gwins[i].open && !bx_some(WM_MAX + i, gwins[i].min) && gwins[i].z > top) top = gwins[i].z;
  return top;
}

/* ---------------------------------------------------------------------------
 * Arraste rapido. Refazer a tela a cada movimento custa dois quadros inteiros
 * (papel de parede e copia para o video). No primeiro movimento um quadro
 * normal guarda a tela sem a janela (bg) e a imagem da janela (win); depois so
 * se escreve a regiao que mudou, uma copia por pixel. O que esta atras fica
 * congelado ate soltar: o quadro inteiro pendente sai quando o arraste termina.
 *
 * Transparencia (2026-12-07): a janela e desenhada duas vezes na captura, sobre
 * preto e sobre branco. Sobre preto sai a cor ja multiplicada pelo alfa; a
 * diferenca para o branco da quanto do fundo passa. Assim win guarda cor e
 * alfa (byte alto, 255 = opaco) e a cada movimento as partes translucidas
 * (titulo, moldura de vidro, cantos, janelas k_gui_transp) misturam com o
 * fundo do lugar novo. As linhas guardam o maior trecho opaco, que continua
 * indo por copia direta. Vidro fosco: o fundo atras dos pixels meio
 * transparentes do conteudo e borrado de novo a cada posicao (como no quadro
 * normal, gv_blur).
 * ------------------------------------------------------------------------- */
#define DC_CLEAR 0x01010101u   /* canto arredondado: pixel que e do fundo (mn_*) */

static struct {
  int on;        /* bg e win prontos: use dc_present */
  int capture;   /* o proximo quadro inteiro guarda bg e win */
  int moved;     /* ha posicao nova para mostrar */
  int wm, gw;    /* janela arrastada: indice em wins ou em gwins (-1 = nao e) */
  int x, y, w, h;
  int ib;        /* moldura de vidro (bordavidro) por fora: esquerda, direita e base */
  int iw, ih;    /* imagem guardada: (x - ib, y), iw x ih */
  int cx, cy;    /* ultima posicao do cursor */
  int ylim;      /* linhas daqui para baixo sao da barra de tarefas: a janela fica atras */
  uint32_t* bg;
  uint32_t* win;  /* cor sobre preto | alfa << 24 */
  uint16_t* run;  /* por linha da imagem: [ini, fim) do maior trecho opaco */
  uint32_t* line; /* linha com cursor ou sombra: compoe aqui para nao piscar */
  /* vidro fosco: retangulo dos pixels meio transparentes do conteudo (na
   * imagem) e o fundo borrado dele na ultima posicao (na tela) */
  int gl, gx0, gy0, gx1, gy1;
  uint32_t* gb_a;
  uint32_t* gb_b;
  int bn, blx, bly, bx0, by0, bw, bh;
} dc = { .wm = -1, .gw = -1 };

static void dc_copy(volatile uint32_t* dst, const volatile uint32_t* src, uint32_t n) {
  __asm__ volatile ("rep movsl" : "+S"(src), "+D"(dst), "+c"(n) : : "memory");
}

static void dc_end(void) {
  if (dc.bg) ufree(dc.bg);
  if (dc.win) ufree(dc.win);
  if (dc.line) ufree(dc.line);
  if (dc.run) ufree(dc.run);
  if (dc.gb_a) ufree(dc.gb_a);
  if (dc.gb_b) ufree(dc.gb_b);
  dc.bg = dc.win = dc.line = dc.gb_a = dc.gb_b = 0;
  dc.run = 0;
  dc.gl = dc.bn = 0;
  dc.on = dc.capture = dc.moved = 0;
  dc.wm = dc.gw = -1;
}

/* A janela mudou de lugar. 1: dc_present cuida. 0: precisa do quadro inteiro
 * (o de captura, ou o caminho antigo se nao ha memoria para os buffers). */
static int dc_track(int wm, int gw, int w, int h) {
  uint32_t screen = gfx_w * gfx_h * 4u;
  if (dc.on) {
    dc.moved = 1;
    return 1;
  }
  int ib = glass_b(0), iw, ih;
  if (dc.capture || !gfx_bochs || !um_ready()) return 0;
  /* A imagem guardada e a janela inteira com a moldura de vidro
   * (dc_capture_pos a poe toda na tela para tirar a foto); maior que a tela
   * fica no caminho antigo. */
  if (ib < 0) ib = 0;
  iw = w + 2 * ib;
  ih = h + ib;
  if (iw > (int)gfx_w || ih > (int)gfx_h) return 0;
  if (w < 1 || h < 1) return 0;
  dc.bg = (uint32_t*)umalloc_owned(screen, 0);
  dc.win = (uint32_t*)umalloc_owned((uint32_t)iw * (uint32_t)ih * 4u, 0);
  dc.run = (uint16_t*)umalloc_owned((uint32_t)ih * 4u, 0);
  dc.line = (uint32_t*)umalloc_owned(gfx_w * 4u, 0);
  if (!dc.bg || !dc.win || !dc.run || !dc.line) {
    dc_end();
    return 0;
  }
  dc.wm = wm;
  dc.gw = gw;
  dc.w = w;
  dc.h = h;
  dc.ib = ib;
  dc.iw = iw;
  dc.ih = ih;
  dc.ylim = (int)gfx_h - (c_bar_h > 0 ? c_bar_h : 0);
  dc.capture = 1;
  return 0;
}

/* Onde desenhar a janela para a foto: a posicao mais perto de (x,y) com a
 * janela toda na tela. Fora dela nao ha pixel para guardar. */
static void dc_capture_pos(int x, int y, int* sx, int* sy) {
  if (x + dc.w + dc.ib > (int)gfx_w) x = (int)gfx_w - dc.w - dc.ib;
  if (y + dc.ih > (int)gfx_h) y = (int)gfx_h - dc.ih;
  if (x < dc.ib) x = dc.ib;
  if (y < 0) y = 0;
  *sx = x;
  *sy = y;
}

/* Pinta o retangulo da imagem (janela em x,y) de preto ou branco, para a
 * janela ser desenhada por cima (dc_snap_win). */
static void dc_fill_img(int x, int y, int white) {
  int r;
  for (r = 0; r < dc.ih; r++)
    fill32((volatile uint32_t*)gfx_at(x - dc.ib, y + r), white ? 0xFFFFFFFFu : 0xFF000000u,
           (uint32_t)dc.iw);
}

static void dc_snap_bg(void) {
  uint32_t y;
  for (y = 0; y < gfx_h; y++)
    dc_copy(dc.bg + y * gfx_w, (const volatile uint32_t*)gfx_at(0, (int)y), gfx_w);
}

/* A janela esta desenhada em (x,y), toda na tela, sobre o preto (pass 0) ou o
 * branco (pass 1) de dc_fill_img. pass 0 guarda a cor; pass 1 tira o alfa,
 * marca os trechos opacos e, com glass_top >= 0 (vidro fosco, conteudo a
 * partir dessa linha), o retangulo dos pixels meio transparentes dele. */
static void dc_snap_win(int x, int y, int cx, int cy, int pass, int glass_top) {
  int r, c;
  int ix = x - dc.ib;
  if (!pass) {
    for (r = 0; r < dc.ih; r++) {
      const volatile uint32_t* s = (const volatile uint32_t*)gfx_at(ix, y + r);
      uint32_t* dst = dc.win + r * dc.iw;
      for (c = 0; c < dc.iw; c++) dst[c] = s[c] & 0xFFFFFFu;
    }
    return;
  }
  dc.gx0 = dc.iw;
  dc.gy0 = dc.ih;
  dc.gx1 = dc.gy1 = 0;
  for (r = 0; r < dc.ih; r++) {
    const volatile uint32_t* s = (const volatile uint32_t*)gfx_at(ix, y + r);
    uint32_t* dst = dc.win + r * dc.iw;
    int best0 = 0, best1 = 0, run0 = -1;
    int gl_row = glass_top >= 0 && r >= glass_top && r < dc.h;
    for (c = 0; c < dc.iw; c++) {
      uint32_t b = dst[c], wv = s[c] & 0xFFFFFFu;
      int t = (int)((wv >> 8) & 0xFFu) - (int)((b >> 8) & 0xFFu);   /* quanto do fundo passa */
      uint32_t a;
      if (t < 0) t = 0;
      if (t > 255) t = 255;
      a = 255u - (uint32_t)t;
      dst[c] = a ? (b | a << 24) : 0;
      if (a == 255u) {
        if (run0 < 0) run0 = c;
        if (c + 1 - run0 > best1 - best0) {
          best0 = run0;
          best1 = c + 1;
        }
      } else {
        run0 = -1;
        if (a && gl_row && c >= dc.ib && c < dc.ib + dc.w) {
          if (c < dc.gx0) dc.gx0 = c;
          if (c + 1 > dc.gx1) dc.gx1 = c + 1;
          if (r < dc.gy0) dc.gy0 = r;
          dc.gy1 = r + 1;
        }
      }
    }
    dc.run[2 * r] = (uint16_t)best0;
    dc.run[2 * r + 1] = (uint16_t)best1;
  }
  dc.bn = 0;
  dc.gl = 0;
  if (glass_top >= 0 && dc.gx0 < dc.gx1 && dc.gy0 < dc.gy1) {
    uint32_t n = (uint32_t)(dc.gx1 - dc.gx0) * (uint32_t)(dc.gy1 - dc.gy0) * 4u;
    if (dc.gb_a) ufree(dc.gb_a);
    if (dc.gb_b) ufree(dc.gb_b);
    dc.gb_a = (uint32_t*)umalloc_owned(n, 0);
    dc.gb_b = (uint32_t*)umalloc_owned(n, 0);
    dc.gl = dc.gb_a && dc.gb_b;   /* sem memoria: mistura com o fundo nitido */
  }
  dc.x = x;
  dc.y = y;
  dc.cx = cx;
  dc.cy = cy;
  dc.capture = 0;
  dc.on = 1;
}

static void dc_grow(int* x0, int* y0, int* x1, int* y1, int x, int y, int w, int h) {
  if (x < *x0) *x0 = x;
  if (y < *y0) *y0 = y;
  if (x + w > *x1) *x1 = x + w;
  if (y + h > *y1) *y1 = y + h;
}

static void dc_rows(volatile uint8_t* base, uint32_t pitch, int x, int y, int x0, int y0,
                    int x1, int y1, int cx, int cy, int cur_rows);

/* janela arrastada em (x,y) com a sombra e a moldura de vidro em volta */
static void dc_grow_sh(int* x0, int* y0, int* x1, int* y1, int x, int y) {
  dc_grow(x0, y0, x1, y1, x - SH_PL, y - SH_PT, dc.w + SH_PL + SH_PR, dc.h + SH_PT + SH_PB);
  dc_grow(x0, y0, x1, y1, x - dc.ib, y, dc.iw, dc.ih);
}

/* Logo depois de dc_snap_win: a foto foi tirada com a janela toda na tela em
 * (dc.x,dc.y). Refaz, na pagina em montagem, o fundo ali e a janela na posicao
 * de verdade (x,y), meio fora da tela e atras da barra de tarefas se for o
 * caso. O cursor vem depois, com o resto do quadro. */
static void dc_place(int x, int y) {
  int x0 = x, y0 = y, x1 = x + dc.w, y1 = y + dc.h;
  volatile uint8_t* base;
  uint32_t pitch;
  dc_grow(&x0, &y0, &x1, &y1, dc.x, dc.y, dc.w, dc.h);
  dc_grow_sh(&x0, &y0, &x1, &y1, x, y);
  dc_grow_sh(&x0, &y0, &x1, &y1, dc.x, dc.y);
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > (int)gfx_w) x1 = (int)gfx_w;
  if (y1 > (int)gfx_h) y1 = (int)gfx_h;
  dc.x = x;
  dc.y = y;
  if (x0 >= x1 || y0 >= y1) return;
  if (gfx_offscreen) {
    base = gfx_back;
    pitch = gfx_w * 4u;
  } else {
    base = gfx_lfb + gfx_draw_y0 * gfx_pitch_bytes;
    pitch = gfx_pitch_bytes;
  }
  dc_rows(base, pitch, x, y, x0, y0, x1, y1, 0, 0, 0);
}

/* Compoe as linhas y0..y1 e colunas x0..x1 (ja dentro da tela) em base: fundo
 * guardado, janela em (x,y) cortada nas bordas e atras da barra de tarefas, e
 * cursor em (cx,cy) se cur_rows > 0. */
/* Pixel s da imagem (cor sobre preto, alfa no byte alto, nao opaco) sobre d:
 * s + d * (255 - alfa) / 255, saturado (os arredondamentos podem passar 1). */
static inline uint32_t dc_mix(uint32_t s, uint32_t d) {
  uint32_t t = 255u - (s >> 24), k = t + (t >> 7);
  uint32_t rb = (s & 0xFF00FFu) + ((((d & 0xFF00FFu) * k) >> 8) & 0xFF00FFu);
  uint32_t g = (s & 0x00FF00u) + ((((d & 0x00FF00u) * k) >> 8) & 0x00FF00u);
  if (rb & 0x01000100u) {
    if (rb & 0x100u) rb |= 0xFFu;
    if (rb & 0x1000000u) rb |= 0xFF0000u;
    rb &= 0xFF00FFu;
  }
  if (g & 0x10000u) g = 0xFF00u;
  return (d & 0xFF000000u) | rb | g;
}

/* Vidro fosco: borra o fundo guardado atras do retangulo de vidro da janela em
 * (x,y), como o gv_blur faz com a tela no quadro normal. So refaz se a janela
 * mudou de lugar. */
static void dc_glass(int x, int y) {
  int gx0 = x - dc.ib + dc.gx0, gx1 = x - dc.ib + dc.gx1;
  int gy0 = y + dc.gy0, gy1 = y + dc.gy1;
  int r, k, bw, bh;
  if (dc.bn && dc.blx == x && dc.bly == y) return;
  dc.bn = 0;
  dc.blx = x;
  dc.bly = y;
  if (gx0 < 0) gx0 = 0;
  if (gy0 < 0) gy0 = 0;
  if (gx1 > (int)gfx_w) gx1 = (int)gfx_w;
  if (gy1 > (int)gfx_h) gy1 = (int)gfx_h;
  if (gx0 >= gx1 || gy0 >= gy1) return;
  bw = gx1 - gx0;
  bh = gy1 - gy0;
  for (r = 0; r < bh; r++) {
    const uint32_t* s = dc.bg + (uint32_t)(gy0 + r) * gfx_w + (uint32_t)gx0;
    uint32_t* d = dc.gb_a + r * bw;
    int c;
    for (c = 0; c < bw; c++) d[c] = s[c] & 0xFFFFFFu;
  }
  for (k = 0; k < 2; k++) {
    pg_box(dc.gb_a, dc.gb_b, bw, 1, bh, bw, GV_R);   /* na linha */
    pg_box(dc.gb_b, dc.gb_a, bh, bw, bw, 1, GV_R);   /* na coluna */
  }
  dc.bx0 = gx0;
  dc.by0 = gy0;
  dc.bw = bw;
  dc.bh = bh;
  dc.bn = 1;
}

/* Colunas [c0,c1) da linha r da tela: imagem (src, indexada pela coluna da
 * tela) sobre o fundo bgr, em dst. dst pode ser o proprio bgr (dc.line). */
static void dc_mix_span(volatile uint32_t* dst, const uint32_t* src, const uint32_t* bgr, int r,
                        int c0, int c1) {
  int c;
  const uint32_t* gb = 0;
  int g0 = 0, g1 = 0;
  if (dc.bn && r >= dc.by0 && r < dc.by0 + dc.bh) {
    gb = dc.gb_a + (r - dc.by0) * dc.bw - dc.bx0;
    g0 = dc.bx0;
    g1 = dc.bx0 + dc.bw;
  }
  for (c = c0; c < c1; c++) {
    uint32_t s = src[c], a = s >> 24, d;
    if (a == 255u) {
      dst[c] = s;
      continue;
    }
    d = bgr[c];
    if (!a) {
      dst[c] = d;
      continue;
    }
    /* vidro: o retangulo so tem conteudo; ali todo meio transparente e vidro */
    if (gb && c >= g0 && c < g1) d = gv_ramp(d, gb[c], a);
    dst[c] = dc_mix(s, d);
  }
}

static void dc_rows(volatile uint8_t* base, uint32_t pitch, int x, int y, int x0, int y0,
                    int x1, int y1, int cx, int cy, int cur_rows) {
  int scale = cur_scale();
  int ix = x - dc.ib;   /* a imagem comeca na moldura de vidro */
  int wx0 = ix < x0 ? x0 : ix;
  int wx1 = ix + dc.iw > x1 ? x1 : ix + dc.iw;
  uint32_t black = pix32(PIXA(0, 0, 0)), white = pix32(PIXA(255, 255, 255));
  int sh_on = gfx_bochs && dc.w >= 2 * UI_RADIUS && dc.h >= 2 * UI_RADIUS &&
              !(x <= 0 && y <= 0 && x + dc.w >= (int)gfx_w);
  int r;
  if (sh_on && !sh_ready) sh_init();
  if (dc.gl) dc_glass(x, y);
  for (r = y0; r < y1; r++) {
    const uint32_t* bg = dc.bg + (uint32_t)r * gfx_w;
    volatile uint32_t* out = (volatile uint32_t*)(base + (uint32_t)r * pitch);
    int in_win = r >= y && r < y + dc.ih && r < dc.ylim && wx0 < wx1;
    const uint32_t* src = 0;      /* indexado pela coluna da tela */
    int o0 = 0, o1 = 0;           /* trecho opaco visivel */
    int in_cur = r >= cy && r < cy + cur_rows;
    uint32_t ay = sh_on && r >= y - SH_PT && r < y + dc.h + SH_PB && r < dc.ylim
                    ? sh_row_a(r, y, dc.h) : 0;
    if (in_win) {
      src = dc.win + (r - y) * dc.iw - ix;
      o0 = ix + dc.run[2 * (r - y)];
      o1 = ix + dc.run[2 * (r - y) + 1];
      if (o0 < wx0) o0 = wx0;
      if (o1 > wx1) o1 = wx1;
      if (o0 > o1) o0 = o1 = wx0;
    }
    if (!ay && !in_cur) {
      /* Caso comum: cada pedaco vai direto, sem copia intermediaria. */
      if (!in_win) {
        dc_copy(out + x0, bg + x0, (uint32_t)(x1 - x0));
        continue;
      }
      if (x0 < wx0) dc_copy(out + x0, bg + x0, (uint32_t)(wx0 - x0));
      if (wx0 < o0) dc_mix_span(out, src, bg, r, wx0, o0);
      if (o0 < o1) dc_copy(out + o0, src + o0, (uint32_t)(o1 - o0));
      if (o1 < wx1) dc_mix_span(out, src, bg, r, o1, wx1);
      if (wx1 < x1) dc_copy(out + wx1, bg + wx1, (uint32_t)(x1 - wx1));
      continue;
    }
    dc_copy(dc.line + x0, bg + x0, (uint32_t)(x1 - x0));
    if (ay) {
      /* sombra: fundo escurecido, depois a janela por cima; o miolo abaixo
       * dos cantos redondos fica de fora (como em win_shadow) */
      int s0 = x - SH_PL > x0 ? x - SH_PL : x0;
      int s1 = x + dc.w + SH_PR < x1 ? x + dc.w + SH_PR : x1;
      if (r >= y + UI_RADIUS && r < y + dc.h) {
        int m0 = x < s0 ? s0 : x > s1 ? s1 : x;
        int m1 = x + dc.w < s0 ? s0 : x + dc.w > s1 ? s1 : x + dc.w;
        sh_span(dc.line, s0, m0, ay, x, x + dc.w);
        sh_span(dc.line, m1, s1, ay, x, x + dc.w);
      } else if (s0 < s1) {
        sh_span(dc.line, s0, s1, ay, x, x + dc.w);
      }
    }
    if (in_win) {
      if (wx0 < o0) dc_mix_span(dc.line, src, dc.line, r, wx0, o0);
      if (o0 < o1) dc_copy(dc.line + o0, src + o0, (uint32_t)(o1 - o0));
      if (o1 < wx1) dc_mix_span(dc.line, src, dc.line, r, o1, wx1);
    }
    if (in_cur) {
      const char* row = cur_row[(r - cy) / scale];
      int rx, ox;
      for (rx = 0; rx < CUR_W; rx++) {
        if (row[rx] == ' ') continue;
        for (ox = 0; ox < scale; ox++) {
          int px = cx + rx * scale + ox;
          if (px >= x0 && px < x1) dc.line[px] = row[rx] == 'W' ? white : black;
        }
      }
    }
    dc_copy(out + x0, dc.line + x0, (uint32_t)(x1 - x0));
  }
}

/* Escreve fundo, janela e cursor na pagina visivel, so na regiao que mudou. Sem
 * trocar de pagina: a outra volta no quadro inteiro, ao soltar. */
static void dc_present(int x, int y, int cx, int cy) {
  int scale = cur_scale();
  int cw = CUR_W * scale, chh = CUR_H * scale;
  int x0 = x, y0 = y, x1 = x + dc.w, y1 = y + dc.h;
  volatile uint8_t* base = gfx_lfb + gfx_front_y * gfx_pitch_bytes;
  uint32_t pitch = gfx_pitch_bytes;
  int cur_rows = gpu_hwcur ? 0 : chh;   /* cursor da placa: nao entra na imagem */
  if (rit_run) rc_hide(1);              /* a seta vai na imagem do arrasto */
  dc_grow(&x0, &y0, &x1, &y1, dc.x, dc.y, dc.w, dc.h);
  dc_grow_sh(&x0, &y0, &x1, &y1, x, y);
  dc_grow_sh(&x0, &y0, &x1, &y1, dc.x, dc.y);
  dc_grow(&x0, &y0, &x1, &y1, dc.cx, dc.cy, cw, chh);
  dc_grow(&x0, &y0, &x1, &y1, cx, cy, cw, chh);
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > (int)gfx_w) x1 = (int)gfx_w;
  if (y1 > (int)gfx_h) y1 = (int)gfx_h;
  dc.moved = 0;
  cursor_saved = 0;
  dc.x = x;
  dc.y = y;
  dc.cx = cx;
  dc.cy = cy;
  if (x0 >= x1 || y0 >= y1) return;
  /* com driver a tela e o back buffer; sem ele, a pagina visivel do LFB */
  if (gpu_drv && gfx_offscreen) {
    base = gfx_back;
    pitch = gfx_w * 4u;
  }
  dc_rows(base, pitch, x, y, x0, y0, x1, y1, cx, cy, cur_rows);
  if (gpu_drv && gfx_offscreen) {
    struct gpu_rect d;
    d.x = x0;
    d.y = y0;
    d.w = x1 - x0;
    d.h = y1 - y0;
    gfx_cur_shown.x = cx;
    gfx_cur_shown.y = cy;
    gfx_cur_shown.w = cur_rows ? cw : 0;
    gfx_cur_shown.h = cur_rows;
    gfx_gpu_show(&d, 1);
    if (gpu_hwcur) gfx_hwcur_move(cx, cy);
  }
}

/* ---- maximizar / restaurar (botao ao lado do X e duplo clique no titulo) */
static int max_bar_h(int scale) {
  return (vga_bios_font_ok ? FONT_H : 8) * scale + (gfx_h >= 400u ? 8 : 2);
}

/* Botao de maximizar: quadrado vazado; maximizada, dois quadrados (restaurar). */
static void title_max_btn(int x, int y, int s, int maxed) {
  int m = s / 4 > 2 ? s / 4 : 2;
  int t = s >= 20 ? 2 : 1;
  uint32_t fg = gui_col(UI_TTEXT);
  fill_round(x, y, s, s, ui_th.modern ? s / 2 : 5, gui_col(ui_th.tbtn));
  if (!maxed) {
    int bx = x + m, by = y + m, bw = s - 2 * m, bh = s - 2 * m;
    fill_rect(bx, by, bw, t * 2, fg);
    fill_rect(bx, by + bh - t, bw, t, fg);
    fill_rect(bx, by, t, bh, fg);
    fill_rect(bx + bw - t, by, t, bh, fg);
  } else {
    int d = s / 6 > 1 ? s / 6 : 2;
    int bw = s - 2 * m - d, bh = bw;
    int bx = x + m + d, by = y + m;
    /* de tras (so as bordas de cima e da direita aparecem) */
    fill_rect(bx, by, bw, t, fg);
    fill_rect(bx + bw - t, by, t, bh, fg);
    fill_rect(bx, by, t, d, fg);
    fill_rect(bx + bw - d, by + bh - t, d, t, fg);
    /* da frente */
    bx -= d;
    by += d;
    fill_rect(bx, by, bw, t * 2, fg);
    fill_rect(bx, by + bh - t, bw, t, fg);
    fill_rect(bx, by, t, bh, fg);
    fill_rect(bx + bw - t, by, t, bh, fg);
  }
}

/* Botao de minimizar: um traco embaixo, no mesmo fundo do maximizar. */
static void title_min_btn(int x, int y, int s) {
  int m = s / 4 > 2 ? s / 4 : 2;
  int t = s >= 20 ? 2 : 1;
  fill_round(x, y, s, s, ui_th.modern ? s / 2 : 5, gui_col(ui_th.tbtn));
  fill_rect(x + m, y + s - m - t * 2, s - 2 * m, t * 2, gui_col(UI_TTEXT));
}

/* Retangulo de "restaurar": 80% da largura e da altura da tela, centrado
 * acima da barra de tarefas. */
static void max_restore_rect(int scale, int* x, int* y, int* w, int* h) {
  int bar = max_bar_h(scale), x0, tw;
  gfx_tela_de(*x, &x0, &tw);   /* *x: um ponto da janela (o monitor dela) */
  *w = tw * 8 / 10;
  *h = (int)gfx_h * 8 / 10;
  if (*h > (int)gfx_h - bar) *h = (int)gfx_h - bar;
  *x = x0 + (tw - *w) / 2;
  *y = ((int)gfx_h - bar - *h) / 2;
  if (*y < 0) *y = 0;
}

static int gw_is_max(struct gui_win* g) {
  int x0, tw;
  gfx_tela_de(g->ox + g->cw / 2, &x0, &tw);
  return g->maxed || (g->ox <= x0 && g->oy <= 0 && g->cw >= tw);
}

/* Troca o tamanho da area do programa: novo buffer com o que cabia do
 * antigo; o programa recebe GUI_EV_RESIZE e redesenha no proximo quadro. */
static int gw_set_rect(struct gui_win* g, int x, int y, int cw, int ch) {
  uint32_t* np;
  int yy, cpw, cph;
  if (cw < 160) cw = 160;
  if (ch < 48) ch = 48;
  np = (uint32_t*)umalloc_owned((uint32_t)cw * (uint32_t)ch * 4u, 0);
  if (!np) return -1;
  fill32(np, 0xFFFFFFu, (uint32_t)cw * (uint32_t)ch);
  cpw = cw < g->cw ? cw : g->cw;
  cph = ch < g->ch ? ch : g->ch;
  if (g->pix)
    for (yy = 0; yy < cph; yy++) {
      int xx;
      for (xx = 0; xx < cpw; xx++) np[yy * cw + xx] = g->pix[yy * g->cw + xx];
    }
  if (g->pix) ufree(g->pix);
  g->pix = np;
  g->ox = x;
  g->oy = y;
  g->cw = cw;
  g->ch = ch;
  gq_push(g, GUI_EV_RESIZE, cw, ch, 0);
  win_api_dirty = 1;
  return 0;
}

/* BOX (mais abaixo). Janela i (wins; gwins a partir de WM_MAX) que mora numa
 * BOX: lugar novo ao pedir para maximizar. O primeiro pedido ocupa a caixa; ja
 * ocupando, devolve 0 e vale o maximizar de sempre (a tela). cheia: ela esta
 * maximizada na tela e volta para dentro da caixa. */
static int bx_lugar_max(int i, int cheia, int* x, int* y, int* w, int* h);
static int bx_ocupa(int i);   /* 1 = a janela ocupa a BOX dela inteira */

static void gw_toggle_max(struct gui_win* g) {
  int scale = g->scale > 0 ? g->scale : 1;
  int bx0, by0, bw0, bh0;
  if (gwins && bx_lugar_max(WM_MAX + (int)(g - gwins), gw_is_max(g), &bx0, &by0, &bw0, &bh0)) {
    if (gw_set_rect(g, bx0, by0, bw0, bh0 - g->title_h) == 0) g->maxed = 0;
    return;
  }
  if (gw_is_max(g)) {
    int x = g->ox + g->cw / 2, y, w, h;
    max_restore_rect(scale, &x, &y, &w, &h);
    if (gw_set_rect(g, x, y, w, h - g->title_h) == 0) g->maxed = 0;
  } else {
    int h = (int)gfx_h - max_bar_h(scale), x0, tw;
    gfx_tela_de(g->ox + g->cw / 2, &x0, &tw);
    if (gw_set_rect(g, x0, 0, tw, h - g->title_h) == 0) g->maxed = 1;
  }
}

/* k_gui_max (o WINE.DLL chama no Ctrl+Enter que o programa nao usou): o
 * pedido fica aqui e o laco do WIN troca o tamanho (gui_max_pump), porque
 * gw_set_rect troca o buffer da janela e a chamada pode vir de uma thread do
 * programa. op: 0 restaura, 1 amplia, 2 troca; < 0 so consulta. Devolve 1 se
 * a janela esta ampliada agora, 0 se nao, -1 sem janela. */
static uint8_t gui_max_req[GUI_MAX];   /* 0 = nada; senao op + 1 */
int gui_max_set(int op) {
  if (!gui_ok()) return -1;
  if (op >= 0 && op <= 2 && !gui.panel) {
    gui_max_req[gui_ix] = (uint8_t)(op + 1);
    win_api_dirty = 1;
  }
  return gw_is_max(&gui);
}

/* k_gui_full (o Firefox chama): tela cheia do F11 na janela do programa. Pede
 * pela mesma fila do gui_max_set (op 3 sai, 4 entra). op: 0 sai, 1 entra;
 * < 0 so consulta. Devolve 1 em tela cheia, 0 nao, -1 sem janela. */
static int gw_is_full(struct gui_win* g);
static void gw_toggle_full(int i);
int gui_full_set(int op) {
  if (!gui_ok()) return -1;
  if (op >= 0 && op <= 1 && !gui.panel) {
    gui_max_req[gui_ix] = (uint8_t)(op + 4);
    win_api_dirty = 1;
  }
  return gw_is_full(&gui);
}

static void gui_max_pump(void) {
  int i;
  if (!gwins) return;
  for (i = 0; i < GUI_MAX; i++) {
    int op = gui_max_req[i];
    if (!op) continue;
    gui_max_req[i] = 0;
    op--;
    if (!gwins[i].open || gwins[i].panel || (gwins[i].min && gwins[i].min != AV_MIN0)) continue;
    if (op >= 3) {   /* tela cheia: 3 sai, 4 entra */
      if ((op == 4) != gw_is_full(&gwins[i]) && !gwins[i].raw) gw_toggle_full(i);
      continue;
    }
    if ((gwins[i].estilo & GUI_EST_SEM_MAX) && !gw_is_max(&gwins[i])) continue; /* sem maximizar */
    if (op == 0 && bx_ocupa(WM_MAX + i)) {   /* restaurar a que ocupa a BOX */
      int rx, ry, rw, rh;
      if (bx_lugar_max(WM_MAX + i, 1, &rx, &ry, &rw, &rh))
        (void)gw_set_rect(&gwins[i], rx, ry, rw, rh - gwins[i].title_h);
      continue;
    }
    if (op == 2 || op != gw_is_max(&gwins[i])) gw_toggle_max(&gwins[i]);
  }
}

static int wm_is_max(struct wm_win* w) {
  int x0, tw;
  gfx_tela_de(w->x + w->w / 2, &x0, &tw);
  return w->x <= x0 && w->y <= 0 && w->w >= tw;
}

static void wm_toggle_max(struct wm_win* w, int scale) {
  if (c_wins && bx_lugar_max((int)(w - c_wins), wm_is_max(w), &w->x, &w->y, &w->w, &w->h)) {
    win_api_dirty = 1;
    return;
  }
  if (wm_is_max(w)) {
    w->x += w->w / 2;
    max_restore_rect(scale, &w->x, &w->y, &w->w, &w->h);
  } else {
    int x0, tw;
    gfx_tela_de(w->x + w->w / 2, &x0, &tw);
    w->x = x0;
    w->y = 0;
    w->w = tw;
    w->h = (int)gfx_h - max_bar_h(scale);
  }
  win_api_dirty = 1;
}

/* ---- tela cheia (F11): a janela ocupa o monitor inteiro, tambem a faixa da
 * barra de tarefas. Enquanto a janela em foco esta assim (fs_ativa) a barra
 * nao e desenhada nem recebe clique; trocar de janela (Alt+Tab) traz a barra
 * de volta. A barra de titulo fica acima da tela (oy = -title_h): so o
 * conteudo aparece, e o F11 de novo devolve a janela com titulo. */
static int gw_is_full(struct gui_win* g) {
  int x0, tw;
  if (g->panel) return 0;
  gfx_tela_de(g->ox + g->cw / 2, &x0, &tw);
  return g->ox <= x0 && g->oy <= 0 && g->cw >= tw && g->oy + g->title_h + g->ch >= (int)gfx_h;
}

static int wm_is_full(struct wm_win* w) {
  return wm_is_max(w) && w->y + w->h >= (int)gfx_h;
}

static int fs_ativa(void) {
  if (gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open)
    return !gwins[gui_focus].min && gw_is_full(&gwins[gui_focus]);
  if (c_wins && c_focus && *c_focus >= 0 && *c_focus < WM_MAX && c_wins[*c_focus].used &&
      !c_wins[*c_focus].min)
    return wm_is_full(&c_wins[*c_focus]);
  return 0;
}

static void gw_toggle_full(int i) {
  struct gui_win* g = &gwins[i];
  int scale = g->scale > 0 ? g->scale : 1, x0, tw;
  gfx_tela_de(g->ox + g->cw / 2, &x0, &tw);
  if (gw_is_full(g)) {
    struct fs_rect r = fs_g[i];
    fs_g[i].w = 0;
    if (r.w > 0) {
      if (gw_set_rect(g, r.x, r.y, r.w, r.h) == 0) g->maxed = r.maxed;
    } else if (gw_set_rect(g, x0, 0, tw, (int)gfx_h - max_bar_h(scale) - g->title_h) == 0) {
      g->maxed = 1;
    }
  } else {
    if (g->estilo & GUI_EST_SEM_MAX) return;   /* dialogo de tamanho fixo */
    fs_g[i].x = g->ox;
    fs_g[i].y = g->oy;
    fs_g[i].w = g->cw;
    fs_g[i].h = g->ch;
    fs_g[i].maxed = g->maxed;
    if (gw_set_rect(g, x0, -g->title_h, tw, (int)gfx_h) == 0) g->maxed = 1;
    else fs_g[i].w = 0;
  }
}

static void wm_toggle_full(struct wm_win* wins, int i, int scale, int title_h) {
  struct wm_win* w = &wins[i];
  int x0, tw;
  gfx_tela_de(w->x + w->w / 2, &x0, &tw);
  if (wm_is_full(w)) {
    if (fs_w[i].w > 0) {
      w->x = fs_w[i].x;
      w->y = fs_w[i].y;
      w->w = fs_w[i].w;
      w->h = fs_w[i].h;
    } else {
      w->y = 0;
      w->h = (int)gfx_h - max_bar_h(scale);
    }
    fs_w[i].w = 0;
  } else {
    fs_w[i].x = w->x;
    fs_w[i].y = w->y;
    fs_w[i].w = w->w;
    fs_w[i].h = w->h;
    w->x = x0;
    w->y = -title_h;   /* titulo acima da tela */
    w->w = tw;
    w->h = (int)gfx_h + title_h;
  }
  win_api_dirty = 1;
}

/* x do botao da barra de titulo: 0 fechar, 1 maximizar, 2 minimizar; -1 = a
 * janela nao tem. Os que existem ficam encostados a direita, como no Windows. */
static int gw_btn_x(const struct gui_win* g, int which) {
  int s = g->title_h - 4, x = g->ox + g->cw - s - TB_PAD;
  if (which == 0) return x;
  if (!(g->estilo & GUI_EST_SEM_MAX)) {
    x -= s + 4;
    if (which == 1) return x;
  } else if (which == 1) {
    return -1;
  }
  if (g->estilo & GUI_EST_SEM_MIN) return -1;
  return x - s - 4;
}

static void gui_draw_frame(struct gui_win* w, int active, uint32_t col_title, uint32_t col_white,
                           uint32_t col_black, uint32_t col_btn, uint32_t col_inactive) {
  int scale = w->scale > 0 ? w->scale : 1;
  int ch = glyph_rows() * scale;
  int close_s = w->title_h - 4;
  int close_x = w->ox + w->cw - close_s - TB_PAD;
  int ty = w->oy + (w->title_h - ch) / 2;
  int xoff = close_s > FONT_W * scale ? (close_s - FONT_W * scale) / 2 : 0;
  int hh = w->title_h + w->ch;
  (void)col_title;
  (void)col_inactive;
  if (w->panel || w->oy + w->title_h <= 0) {   /* tela cheia: titulo fora da tela */
    gui_blit_win(w);
    return;
  }
  int max_x = gw_btn_x(w, 1), min_x = gw_btn_x(w, 2);
  int left_x = min_x >= 0 ? min_x : max_x >= 0 ? max_x : close_x; /* o botao mais a esquerda */
  glass_title_frame(w->ox, w->oy, w->cw, hh, w->title_h, active, gw_is_max(w));
  if (wf_on())
    wf_text(w->ox + 12, w->oy + (w->title_h - wfont_height()) / 2, w->title, gui_col(UI_TTEXT),
            left_x - 6);
  else
    draw_text_t(w->ox + 12, ty, w->title, gui_col(UI_TTEXT), scale);
  fill_round(close_x, w->oy + 3, close_s, close_s, ui_th.modern ? close_s / 2 : 5,
             gui_col(ui_th.close));
  draw_text_t(close_x + xoff, ty, "x", gui_col(ui_th.modern ? 0xFFFFFFu : UI_TEXT), scale);
  if (max_x >= 0) title_max_btn(max_x, w->oy + 3, close_s, gw_is_max(w));
  if (min_x >= 0) title_min_btn(min_x, w->oy + 3, close_s);
  gui_blit_win(w);
  (void)col_black;
  glass_outline(w->ox, w->oy, w->cw, hh, w->title_h, gw_is_max(w));
}

/* Com paint_only, paint_stacked so desenha o que esta da janela paint_z para
 * cima e encosta no retangulo: o resto da tela nao muda. */
static int paint_only, paint_z, paint_x, paint_y, paint_w, paint_h;
static int paint_body;   /* paint_only so do corpo (titulo translucido) */

static int paint_skip(int z, int x, int y, int w, int h) {
  if (!paint_only) return 0;
  /* a sombra de uma janela da frente pode cair no retangulo sem a janela */
  x -= SH_PL;
  y -= SH_PT;
  w += SH_PL + SH_PR;
  h += SH_PT + SH_PB;
  return z < paint_z || x >= paint_x + paint_w || x + w <= paint_x ||
         y >= paint_y + paint_h || y + h <= paint_y;
}

/* Sombra antes de pintar a janela de nivel z. No quadro inteiro o fundo acabou
 * de ser pintado. Com paint_only so o retangulo da janela paint_z foi refeito
 * (e sem os cantos redondos de cima, que sao fundo velho, ja com sombra):
 * corta ali, senao a sombra escurece de novo a cada redesenho. */
static void paint_shadow(int z, int x, int y, int w, int h) {
  int px0 = paint_x, py0 = paint_y, px1 = paint_x + paint_w, py1 = paint_y + paint_h;
  if (!paint_only) {
    win_shadow(x, y, w, h, 0, 0, (int)gfx_w, (int)gfx_h, (int)gfx_h);
    return;
  }
  if (z == paint_z) return;
  if (paint_body) {   /* so o corpo, todo refeito: sem cantos de fundo velho */
    win_shadow(x, y, w, h, px0, py0, px1, py1, (int)gfx_h);
    return;
  }
  win_shadow(x, y, w, h, px0, py0 + UI_RADIUS, px1, py1, (int)gfx_h);
  win_shadow(x, y, w, h, px0 + UI_RADIUS, py0, px1 - UI_RADIUS, py0 + UI_RADIUS, (int)gfx_h);
}

/* O que ja esta no quadro vira preto e branco (luminancia 0,30 R + 0,59 G +
 * 0,11 B). Na pintura parcial so o retangulo dela; cinza de cinza e o mesmo
 * cinza, entao refazer um pedaco nao muda nada. 256 cores: nao faz. */
static void paint_cinza(void) {
  int x0 = 0, y0 = 0, x1 = (int)gfx_w, y1 = (int)gfx_h, y;
  if (!gfx_bochs) return;
  if (paint_only) {
    x0 = paint_x < 0 ? 0 : paint_x;
    y0 = paint_y < 0 ? 0 : paint_y;
    if (paint_x + paint_w < x1) x1 = paint_x + paint_w;
    if (paint_y + paint_h < y1) y1 = paint_y + paint_h;
  }
  for (y = y0; y < y1; y++) {
    volatile uint32_t* p = (volatile uint32_t*)gfx_at(x0, y);
    int x;
    for (x = x0; x < x1; x++, p++) {
      uint32_t c = *p;
      uint32_t l = (((c >> 16) & 0xFFu) * 77u + ((c >> 8) & 0xFFu) * 150u + (c & 0xFFu) * 29u) >> 8;
      *p = (c & 0xFF000000u) | (l << 16) | (l << 8) | l;
    }
  }
}

/* ---------- G4d, etapa J2 (docs/GPU.md): janela com superficie na VRAM ----------
 * O programa entrega um BO dele (VRAM, linear, 32 bits por pixel, pitch e
 * linhas) como o conteudo da janela (k_gui_win_gpu). A placa copia as partes
 * visiveis do BO direto para a tela pela SDMA (GPU3D_COPIA_TELA): quando o
 * programa avisa quadro novo (k_gui_win_gpu_present, sem sujar o back buffer,
 * entao a area nao e reapresentada com o conteudo velho da RAM) e depois de
 * cada present do WIN que cruze a janela (o back buffer cobriu a tela com o
 * velho). Visivel = o retangulo do conteudo menos as janelas acima (pelo z)
 * e a barra de tarefas; com menu/popup/arrasto aberto a placa nao copia. */
#define SUP_FUROS 8
struct gui_gpu_sup {
  int bo;
  uint32_t pitch, alt, pid;
  /* furos: partes do conteudo (coordenadas da janela) que mostram a RAM, os
   * menus e dialogos que o programa compoe por cima (k_gui_win_gpu_furos) */
  int nfuros;
  struct { int x, y, w, h; } furo[SUP_FUROS];
};
static struct gui_gpu_sup gui_sup[GUI_MAX];
static int gui_sup_bloq = 1;            /* o laco do WIN atualiza a cada quadro */
static int gui_sup_barra_y = 1 << 30;   /* topo da barra (ou a altura da tela) */
static uint32_t gui_sup_copias, gui_sup_falhas;

struct sup_r { int x, y, w, h; };

/* A placa 3D esta ativa agora (o AMDGFX com o k_gpu). Sem ela (WIN ao fundo,
 * driver trocado ou parado, WINBASICO) as janelas com BO voltam aos pixels da
 * RAM: nada de furo no present nem de copia. */
static int sup_gpu_ok(void) {
  return gpu_drv && (gpu_drv->caps & GPU_CAP_3D);
}

/* Chamado pelo laco do WIN antes de compor o quadro inteiro. bloq: menu,
 * popup, item levado ou ajuste de tamanho (a placa para de copiar e o WIN
 * mostra a RAM). A RAM dessas janelas e o programa que mantem: ler o BO pela
 * janela da CPU na VRAM (nao cacheada) levava ~2 s por quadro de 1080 e
 * parava o WIN (kernel 389); o Firefox manda o que mudou para a RAM a cada
 * 0,5 s e, com o present dando -4, a cada quadro. */
static void sup_estado(int bloq, int barra_y) {
  gui_sup_bloq = bloq;
  gui_sup_barra_y = barra_y;
}

/* a menos b em ate 4 pedacos */
static int sup_menos(struct sup_r a, struct sup_r b, struct sup_r* o) {
  int n = 0, ax1 = a.x + a.w, ay1 = a.y + a.h, bx1 = b.x + b.w, by1 = b.y + b.h, y0, y1;
  if (b.x >= ax1 || bx1 <= a.x || b.y >= ay1 || by1 <= a.y) {
    o[0] = a;
    return 1;
  }
  if (b.y > a.y) o[n++] = (struct sup_r){a.x, a.y, a.w, b.y - a.y};
  if (by1 < ay1) o[n++] = (struct sup_r){a.x, by1, a.w, ay1 - by1};
  y0 = b.y > a.y ? b.y : a.y;
  y1 = by1 < ay1 ? by1 : ay1;
  if (b.x > a.x) o[n++] = (struct sup_r){a.x, y0, b.x - a.x, y1 - y0};
  if (bx1 < ax1) o[n++] = (struct sup_r){bx1, y0, ax1 - bx1, y1 - y0};
  return n;
}

#define SUP_CAP 32
/* folga em volta das janelas por cima: a moldura. A sombra (SH_R) fica de
 * fora: em cima da janela na VRAM sairia do conteudo velho da RAM. */
#define SUP_BORDA 2
/* tira r de todos os pedacos; -1 = pedacos demais */
static int sup_tira(struct sup_r* v, int n, struct sup_r r) {
  struct sup_r t[SUP_CAP], o[4];
  int i, k, m = 0, q;
  for (i = 0; i < n; i++) {
    q = sup_menos(v[i], r, o);
    for (k = 0; k < q; k++) {
      if (m == SUP_CAP) return -1;
      t[m++] = o[k];
    }
  }
  for (i = 0; i < m; i++) v[i] = t[i];
  return m;
}

/* BOX (mais abaixo): elas tem lugar na ordem das janelas (z) */
static int bx_rect(int i, int* z, int* x, int* y, int* w, int* h);
static void bx_draw_faixa(int z0, int z1, int scale);
/* Print de uma BOX (win_box_rgb): enquanto bx_so >= 0 so a caixa bx[bx_so] e as
 * janelas dela sao pintadas (BX_MAX + a: a area a, com as BOX dela). bx_some: a
 * janela i, com esse min, fica de fora. */
static int bx_so = -1;
static int bx_some(int i, int min);
static void chrome_paint_under(void);

/* partes visiveis (tela) do conteudo da janela g; -1 = nao da para dizer */
static int sup_visiveis(int g, struct sup_r* v) {
  struct gui_win* w = &gwins[g];
  struct gui_gpu_sup* s = &gui_sup[g];
  int i, n = 1, cw = w->cw < (int)s->pitch ? w->cw : (int)s->pitch;
  int chh = w->ch < (int)s->alt ? w->ch : (int)s->alt;
  int x0 = w->ox, y0 = w->oy + w->title_h, x1 = x0 + cw, y1 = y0 + chh;
  int lim_y = gui_sup_barra_y < (int)gfx_h ? gui_sup_barra_y : (int)gfx_h;
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > (int)gfx_w) x1 = (int)gfx_w;
  if (y1 > lim_y) y1 = lim_y;
  if (x1 <= x0 || y1 <= y0) return 0;
  v[0] = (struct sup_r){x0, y0, x1 - x0, y1 - y0};
  for (i = 0; gwins && i < GUI_MAX && n > 0; i++) {
    struct gui_win* o = &gwins[i];
    if (i == g || !o->open || bx_some(WM_MAX + i, o->min) || o->z <= w->z) continue;
    n = sup_tira(v, n, (struct sup_r){o->ox - SUP_BORDA, o->oy - SUP_BORDA, o->cw + 2 * SUP_BORDA,
                                      o->title_h + o->ch + 2 * SUP_BORDA});
  }
  for (i = 0; c_wins && i < WM_MAX && n > 0; i++) {
    struct wm_win* o = &c_wins[i];
    if (!o->used || bx_some(i, o->min) || o->z <= w->z) continue;
    n = sup_tira(v, n, (struct sup_r){o->x - SUP_BORDA, o->y - SUP_BORDA, o->w + 2 * SUP_BORDA,
                                      o->h + 2 * SUP_BORDA});
  }
  for (i = 0; n > 0; i++) {
    /* vidro de uma BOX na frente: ali a tela mostra a RAM, escurecida */
    struct sup_r b;
    int bz;
    if (!bx_rect(i, &bz, &b.x, &b.y, &b.w, &b.h)) break;
    if (bz > w->z) n = sup_tira(v, n, b);
  }
  for (i = 0; i < s->nfuros && n > 0; i++)
    n = sup_tira(v, n, (struct sup_r){w->ox + s->furo[i].x, w->oy + w->title_h + s->furo[i].y,
                                      s->furo[i].w, s->furo[i].h});
  for (i = 0; n > 0; i++) {
    /* a seta de uma BOX (bv_setas) esta no back buffer: a copia da placa a
     * apagava em cima do Firefox */
    struct sup_r b;
    int r = bv_seta_vista(i, &b.x, &b.y, &b.w, &b.h);
    if (r < 0) break;
    if (r) n = sup_tira(v, n, b);
  }
  return n;
}

/* o conteudo da janela g esta num BO da placa (o programa continua desenhando
 * nele com ela minimizada, ou com um menu do WIN aberto) */
static int sup_viva(int g) {
  struct gui_gpu_sup* s = &gui_sup[g];
  struct gui_win* w = gwins ? &gwins[g] : 0;
  return s->bo && w && w->open && w->pid == s->pid && sup_gpu_ok();
}

/* ... e a placa a copia para o monitor agora */
static int sup_ativa(int g) { return sup_viva(g) && !gwins[g].min && !gui_sup_bloq; }

/* ... e o print le o BO: o do monitor, so as que estao nele; o de uma BOX, as
 * dela (quem escolhe e o bx_some) */
static int sup_no_print(int g) { return bx_so >= 0 ? sup_viva(g) : sup_ativa(g); }

/* r (n 0 = a tela toda) menos as partes visiveis das janelas com BO: o que o
 * present ainda tira do back buffer. -1 = pedacos demais (present inteiro). */
static int sup_corta(const struct gpu_rect* r, int n, struct gpu_rect* o) {
  static struct sup_r a[SUP_PRES], t[SUP_PRES];   /* so o laco do WIN (BKL) */
  struct sup_r v[SUP_CAP];
  int g, i, k, m = 0, nv;
  for (g = 0; g < GUI_MAX; g++)
    if (sup_ativa(g)) break;
  if (g == GUI_MAX) return -1;   /* nenhuma: o present de sempre */
  if (!r || n <= 0) {
    a[m++] = (struct sup_r){0, 0, (int)gfx_w, (int)gfx_h};
  } else {
    if (n > SUP_PRES) return -1;
    for (i = 0; i < n; i++) a[m++] = (struct sup_r){r[i].x, r[i].y, r[i].w, r[i].h};
  }
  for (; g < GUI_MAX; g++) {
    if (!sup_ativa(g)) continue;
    nv = sup_visiveis(g, v);
    if (nv < 0) return -1;
    for (k = 0; k < nv && m > 0; k++) {
      struct sup_r q[4];
      int j, x, c, mm = 0;
      for (j = 0; j < m; j++) {
        c = sup_menos(a[j], v[k], q);
        for (x = 0; x < c; x++) {
          if (mm == SUP_PRES) return -1;
          t[mm++] = q[x];
        }
      }
      for (j = 0; j < mm; j++) a[j] = t[j];
      m = mm;
    }
  }
  for (i = 0; i < m; i++) o[i] = (struct gpu_rect){a[i].x, a[i].y, a[i].w, a[i].h};
  return m;
}

/* copia as partes visiveis da janela g (as que cruzam lim, se houver) */
static int sup_copia(int g, const struct gpu_rect* lim, int nlim) {
  struct gui_gpu_sup* s = &gui_sup[g];
  struct gui_win* w = &gwins[g];
  struct sup_r v[SUP_CAP];
  struct gpu3d_tela t;
  int i, j, nv, rc, cx, cy, nl = lim && nlim > 0 ? nlim : 1;
  if (!sup_ativa(g)) return 0;
  nv = sup_visiveis(g, v);
  if (nv <= 0) return nv;
  for (i = 0; i < (int)sizeof(t); i++) ((uint8_t*)&t)[i] = 0;
  t.id = s->bo;
  t.pitch = s->pitch;
  t.alt = s->alt;
  cx = w->ox;
  cy = w->oy + w->title_h;
  for (i = 0; i < nv; i++) {
    for (j = 0; j < nl; j++) {
      int x0 = v[i].x, y0 = v[i].y, x1 = v[i].x + v[i].w, y1 = v[i].y + v[i].h;
      if (lim && nlim > 0) {
        if (lim[j].x > x0) x0 = lim[j].x;
        if (lim[j].y > y0) y0 = lim[j].y;
        if (lim[j].x + lim[j].w < x1) x1 = lim[j].x + lim[j].w;
        if (lim[j].y + lim[j].h < y1) y1 = lim[j].y + lim[j].h;
      }
      if (x1 <= x0 || y1 <= y0) continue;
      if (t.n == GPU3D_TELA_MAX) {   /* cheio: manda e continua */
        if (gpu_3d(GPU3D_COPIA_TELA, &t, s->pid) < 0) gui_sup_falhas++;
        t.n = 0;
      }
      t.r[t.n].sx = x0 - cx;
      t.r[t.n].sy = y0 - cy;
      t.r[t.n].dx = x0;
      t.r[t.n].dy = y0;
      t.r[t.n].w = x1 - x0;
      t.r[t.n].h = y1 - y0;
      t.n++;
    }
  }
  if (!t.n) return 0;
  rc = gpu_3d(GPU3D_COPIA_TELA, &t, s->pid);
  if (rc < 0) gui_sup_falhas++;
  else gui_sup_copias++;
  if (rc == -2 || rc == -1) {
    /* o BO sumiu (o programa soltou, o driver recomecou) ou a SDMA parou: a
     * janela volta aos pixels da RAM em vez de ficar com a area sem nada; o
     * proximo k_gui_win_gpu_present do programa da -1 e ele volta a RAM */
    s->bo = 0;
    s->nfuros = 0;
    win_api_dirty |= 2;
    if (gpu_drv) gfx_dmg_add(w->ox, w->oy, w->cw, w->title_h + w->ch);
  }
  return rc;
}

static void sup_apos_present(const struct gpu_rect* r, int n) {
  int g;
  for (g = 0; g < GUI_MAX; g++)
    if (gui_sup[g].bo) (void)sup_copia(g, r, n);
}

/* Print (prtscr_save, linha a linha): onde a tela mostra um BO, os pixels
 * vem dele, nao do back buffer (que tem o conteudo velho da RAM). O
 * win_shot_vram(1) calcula as partes visiveis e as copia pela SDMA
 * (GPU3D_LE_BO, milissegundos); sem ela, pela janela da CPU na VRAM (nao
 * cacheada: ~2 s por quadro de 1080). Sem ponteiro da CPU, fica a RAM. */
#define SUP_SHOT_MAX 64
static struct {
  int n;
  struct sup_r r[SUP_SHOT_MAX];
  const volatile uint32_t* px[SUP_SHOT_MAX];   /* pixel (r.x, r.y) no BO ou na copia */
  uint32_t pitch[SUP_SHOT_MAX];
  uint32_t* buf;     /* copias lidas pela SDMA (GPU3D_LE_BO), uma atras da outra */
  uint32_t buf_px, usado;
} sup_shot;

static void sup_shot_solta(void) {
  if (sup_shot.buf) ufree(sup_shot.buf);
  sup_shot.buf = 0;
  sup_shot.buf_px = 0;
  sup_shot.n = 0;
}

/* Copia o retangulo do BO pela SDMA para o buffer do print; 0 = nao deu (o
 * print le pela janela da CPU, lento). */
static const uint32_t* sup_shot_le(const struct gui_gpu_sup* s, int sx, int sy, int w, int h) {
  struct gpu3d_le l;
  uint32_t n = (uint32_t)w * (uint32_t)h, i;
  if (!sup_shot.buf || sup_shot.usado + n > sup_shot.buf_px) return 0;
  for (i = 0; i < (uint32_t)sizeof(l); i++) ((uint8_t*)&l)[i] = 0;
  l.id = s->bo;
  l.pitch = s->pitch;
  l.alt = s->alt;
  l.sx = sx;
  l.sy = sy;
  l.w = w;
  l.h = h;
  l.dst = sup_shot.buf + sup_shot.usado;
  l.dst_pitch = (uint32_t)w;
  if (gpu_3d(GPU3D_LE_BO, &l, s->pid) < 0) return 0;
  sup_shot.usado += n;
  return l.dst;
}

static void sup_shot_prepara(void) {
  struct sup_r v[SUP_CAP];
  int g, i, nv;
  sup_shot_solta();
  sup_shot.usado = 0;
  for (g = 0; g < GUI_MAX; g++)
    if (sup_no_print(g)) break;
  if (g < GUI_MAX) {   /* o maior caso: a tela toda pela placa */
    sup_shot.buf_px = gfx_w * gfx_h;
    sup_shot.buf = (uint32_t*)umalloc_owned(sup_shot.buf_px * 4u, 0);
    if (!sup_shot.buf) sup_shot.buf_px = 0;
  }
  for (g = 0; g < GUI_MAX; g++) {
    struct gui_gpu_sup* s = &gui_sup[g];
    struct gui_win* w;
    struct gpu3d b;
    if (!sup_no_print(g)) continue;
    w = &gwins[g];
    if (bx_some(WM_MAX + g, w->min)) continue;
    for (i = 0; i < (int)sizeof(b); i++) ((uint8_t*)&b)[i] = 0;
    b.id = s->bo;
    if (gpu_3d(GPU3D_BO_INFO, &b, s->pid) < 0 || !b.cpu || b.flags != 1u) continue;
    nv = sup_visiveis(g, v);
    for (i = 0; i < nv && sup_shot.n < SUP_SHOT_MAX; i++) {
      int sx = v[i].x - w->ox, sy = v[i].y - (w->oy + w->title_h);
      if (sx < 0 || sy < 0 || (uint64_t)((uint32_t)(sy + v[i].h - 1) * s->pitch +
                                           (uint32_t)(sx + v[i].w)) * 4u > b.tam)
        continue;
      const uint32_t* c = sup_shot_le(s, sx, sy, v[i].w, v[i].h);
      sup_shot.r[sup_shot.n] = v[i];
      if (c) {
        sup_shot.px[sup_shot.n] = c;
        sup_shot.pitch[sup_shot.n] = (uint32_t)v[i].w;
      } else {
        sup_shot.px[sup_shot.n] =
            (const volatile uint32_t*)(uintptr_t)b.cpu + (uint32_t)sy * s->pitch + (uint32_t)sx;
        sup_shot.pitch[sup_shot.n] = s->pitch;
      }
      sup_shot.n++;
    }
  }
}

static void sup_shot_linha(int y, uint8_t* dst, int n) {
  int i, x, x0, x1;
  for (i = 0; i < sup_shot.n; i++) {
    const struct sup_r* r = &sup_shot.r[i];
    const volatile uint32_t* l;
    if (y < r->y || y >= r->y + r->h) continue;
    x0 = r->x;
    x1 = r->x + r->w < n ? r->x + r->w : n;
    l = sup_shot.px[i] + (uint32_t)(y - r->y) * sup_shot.pitch[i];
    for (x = x0; x < x1; x++) {
      uint32_t c = l[x - x0];   /* BGRX */
      uint8_t* d = dst + x * 3;
      d[0] = (uint8_t)c;
      d[1] = (uint8_t)(c >> 8);
      d[2] = (uint8_t)(c >> 16);
    }
  }
}

/* Em volta de um print linha a linha (prtscr_save, httpd): 1 le as partes na
 * VRAM uma vez, 0 solta. Sem isso o win_screen_bgr da so o back buffer. */
void win_shot_vram(int on) {
  if (on && gfx_bochs) sup_shot_prepara();
  else sup_shot_solta();
}

/* O mesmo para um retangulo RGBA da tela (Alt+PrtSc, k_win_shot). */
static void sup_shot_rgba(int x, int y, int w, int h, uint8_t* rgba) {
  int i, px, py;
  sup_shot_prepara();
  for (i = 0; i < sup_shot.n; i++) {
    const struct sup_r* r = &sup_shot.r[i];
    int x0 = r->x > x ? r->x : x, y0 = r->y > y ? r->y : y;
    int x1 = r->x + r->w < x + w ? r->x + r->w : x + w;
    int y1 = r->y + r->h < y + h ? r->y + r->h : y + h;
    for (py = y0; py < y1; py++) {
      const volatile uint32_t* l =
          sup_shot.px[i] + (uint32_t)(py - r->y) * sup_shot.pitch[i] + (uint32_t)(x0 - r->x);
      uint8_t* d = rgba + ((size_t)(py - y) * (size_t)w + (size_t)(x0 - x)) * 4u;
      for (px = x0; px < x1; px++, d += 4) {
        uint32_t c = *l++;   /* BGRX */
        d[0] = (uint8_t)(c >> 16);
        d[1] = (uint8_t)(c >> 8);
        d[2] = (uint8_t)c;
        d[3] = 255;
      }
    }
  }
  sup_shot_solta();
}

/* k_gui_win_gpu: bo 0 desliga (a janela volta a mostrar os pixels da RAM) */
int gui_win_gpu(int bo, unsigned pitch, unsigned alt, uint32_t pid) {
  struct gui_gpu_sup* s;
  if (!gwins || gui_ix < 0 || gui_ix >= GUI_MAX || !gui.open) return -1;
  s = &gui_sup[gui_ix];
  if (bo <= 0) {
    s->bo = 0;
    s->nfuros = 0;
    win_api_dirty |= 2;   /* repinta da RAM */
    if (gpu_drv) gfx_dmg_add(gui.ox, gui.oy, gui.cw, gui.title_h + gui.ch);
    return 0;
  }
  if (!pitch || !alt || pitch > 16384u || alt > 16384u || gui.pid != pid) return -2;
  if (!sup_gpu_ok()) return -3;
  s->bo = bo;
  s->pitch = pitch;
  s->alt = alt;
  s->pid = pid;
  return 0;
}

/* k_gui_win_gpu_present: quadro novo no BO; a placa copia agora. Devolve os
 * retangulos copiados, 0 sem nada visivel (ou com menu aberto), < 0 erro. */
int gui_win_gpu_present(void) {
  if (!gwins || gui_ix < 0 || gui_ix >= GUI_MAX || !gui_sup[gui_ix].bo) return -1;
  if (!sup_gpu_ok()) return -3;    /* sem a placa: o programa volta a RAM */
  if (gui_sup_bloq) return -4;     /* menu do WIN aberto: mande tambem a RAM */
  return sup_copia(gui_ix, 0, 0);
}

/* k_gui_win_gpu_furos: r = n retangulos (x, y, w, h no conteudo) onde a
 * janela mostra os pixels da RAM (k_gui_pixels) e nao o BO; n 0 tira todos.
 * O que deixou de ser furo recebe o BO na hora; o furo novo aparece com o
 * proximo present do WIN (o k_gui_pixels do programa suja a area). */
int gui_win_gpu_furos(const int* r, int n) {
  struct gui_gpu_sup* s;
  int i;
  if (!gwins || gui_ix < 0 || gui_ix >= GUI_MAX || !gui.open || n < 0 || n > SUP_FUROS)
    return -2;
  if (n && !r) return -2;
  s = &gui_sup[gui_ix];
  for (i = 0; i < n; i++) {
    s->furo[i].x = r[4 * i];
    s->furo[i].y = r[4 * i + 1];
    s->furo[i].w = r[4 * i + 2] > 0 ? r[4 * i + 2] : 0;
    s->furo[i].h = r[4 * i + 3] > 0 ? r[4 * i + 3] : 0;
  }
  s->nfuros = n;
  if (s->bo) (void)sup_copia(gui_ix, 0, 0);
  return 0;
}

/* Janela translucida (k_gui_transp: o LAUNCHER, com a sombra e o vidro no
 * proprio quadro) por cima da janela g com BO. Ali a placa nao copia (e parte
 * de cima) e o quadro mistura com os pixels da RAM do programa, que ficam
 * atrasados: o Firefox so manda a RAM de vez em quando, e a sombra mostrava
 * uma pagina velha. Logo depois de pintar g, o retangulo de cada uma delas
 * recebe o BO de agora pela SDMA (GPU3D_LE_BO, milissegundos, como o print). */
static void sup_sob_transp(int g) {
  struct gui_gpu_sup* s = &gui_sup[g];
  struct gui_win* w = &gwins[g];
  int i, cx0, cy0, cx1, cy1, lim_y;
  if (!gfx_bochs || !sup_ativa(g)) return;
  cx0 = w->ox;
  cy0 = w->oy + w->title_h;
  cx1 = cx0 + (w->cw < (int)s->pitch ? w->cw : (int)s->pitch);
  cy1 = cy0 + (w->ch < (int)s->alt ? w->ch : (int)s->alt);
  lim_y = gui_sup_barra_y < (int)gfx_h ? gui_sup_barra_y : (int)gfx_h;
  if (cx0 < 0) cx0 = 0;
  if (cy0 < 0) cy0 = 0;
  if (cx1 > (int)gfx_w) cx1 = (int)gfx_w;
  if (cy1 > lim_y) cy1 = lim_y;
  if (cx1 <= cx0 || cy1 <= cy0) return;
  for (i = 0; i < GUI_MAX; i++) {
    struct gui_win* o = &gwins[i];
    struct gpu3d_le l;
    uint32_t* buf;
    int x0, y0, x1, y1, rw, rh, r;
    if (i == g || !o->open || !o->transp || bx_some(WM_MAX + i, o->min) || o->z <= w->z) continue;
    /* o retangulo que sup_visiveis tira da copia da placa */
    x0 = o->ox - SUP_BORDA;
    y0 = o->oy - SUP_BORDA;
    x1 = o->ox + o->cw + SUP_BORDA;
    y1 = o->oy + o->title_h + o->ch + SUP_BORDA;
    if (x0 < cx0) x0 = cx0;
    if (y0 < cy0) y0 = cy0;
    if (x1 > cx1) x1 = cx1;
    if (y1 > cy1) y1 = cy1;
    if (x1 <= x0 || y1 <= y0) continue;
    rw = x1 - x0;
    rh = y1 - y0;
    buf = (uint32_t*)umalloc_owned((uint32_t)rw * (uint32_t)rh * 4u, 0);
    if (!buf) continue;
    for (r = 0; r < (int)sizeof(l); r++) ((uint8_t*)&l)[r] = 0;
    l.id = s->bo;
    l.pitch = s->pitch;
    l.alt = s->alt;
    l.sx = x0 - w->ox;
    l.sy = y0 - (w->oy + w->title_h);
    l.w = rw;
    l.h = rh;
    l.dst = buf;
    l.dst_pitch = (uint32_t)rw;
    if (gpu_3d(GPU3D_LE_BO, &l, s->pid) >= 0)
      for (r = 0; r < rh; r++)
        dc_copy((volatile uint32_t*)gfx_at(x0, y0 + r), buf + (uint32_t)r * (uint32_t)rw, (uint32_t)rw);
    ufree(buf);
  }
}

static void paint_stacked(struct wm_win* wins, int title_h, int scale, uint32_t col_win,
                          uint32_t col_title, uint32_t col_white, uint32_t col_black,
                          uint32_t col_btn, uint32_t col_inactive) {
  int order[WM_MAX + GUI_MAX];
  int kind[WM_MAX + GUI_MAX];
  int n = 0, i, top, zant = -1;
  if (!wins) return;
  for (i = 0; i < WM_MAX; i++) {
    if (!wins[i].used || bx_some(i, wins[i].min) || run_hidden(&wins[i])) continue;
    if (dc.capture && dc.wm == i) continue;
    if (paint_skip(wins[i].z, wins[i].x, wins[i].y, wins[i].w, wins[i].h)) continue;
    order[n] = i;
    kind[n] = 1;
    n++;
  }
  for (i = 0; gwins && i < GUI_MAX; i++) {
    if (!gwins[i].open || bx_some(WM_MAX + i, gwins[i].min)) continue;
    if (dc.capture && dc.gw == i) continue;
    if (paint_skip(gwins[i].z, gwins[i].ox, gwins[i].oy, gwins[i].cw,
                   gwins[i].title_h + gwins[i].ch)) continue;
    order[n] = i;
    kind[n] = 2;
    n++;
  }
  for (i = 1; i < n; i++) {
    int oz = order[i], kz = kind[i], jpos;
    int z = kz == 1 ? wins[oz].z : gwins[oz].z;
    jpos = i;
    while (jpos > 0) {
      int pz = kind[jpos - 1] == 1 ? wins[order[jpos - 1]].z : gwins[order[jpos - 1]].z;
      if (pz <= z) break;
      order[jpos] = order[jpos - 1];
      kind[jpos] = kind[jpos - 1];
      jpos--;
    }
    order[jpos] = oz;
    kind[jpos] = kz;
  }
  top = stack_top_z(wins);
  for (i = 0; i < n; i++) {
    int zi = kind[i] == 1 ? wins[order[i]].z : gwins[order[i]].z;
    bx_draw_faixa(zant, zi, scale);   /* as BOX entre esta janela e a de tras */
    zant = zi;
    if (kind[i] == 1) {
      struct wm_win* sw = &wins[order[i]];
      paint_shadow(sw->z, sw->x, sw->y, sw->w, sw->h);
    } else {
      struct gui_win* sg = &gwins[order[i]];
      if (sg->cinza) paint_cinza();   /* tudo atras dela em preto e branco */
      if (!sg->panel) paint_shadow(sg->z, sg->ox, sg->oy, sg->cw, sg->title_h + sg->ch);
    }
    if (kind[i] == 1)
      wm_draw_window(&wins[order[i]], wins[order[i]].z == top && top > 0, title_h, scale,
                     col_win, col_title, col_white, col_black, col_btn, col_inactive);
    else {
      gui_draw_frame(&gwins[order[i]], gwins[order[i]].z == top && top > 0,
                     col_title, col_white, col_black, col_btn, col_inactive);
      if (gui_sup[order[i]].bo) sup_sob_transp(order[i]);
    }
  }
  bx_draw_faixa(zant, 0x7FFFFFFF, scale);
}

/* ---------------------------------------------------------------------------
 * Alt+Tab. O WIN so guarda o pedido e as miniaturas; quem mostra a pilha e
 * escolhe e o WINTAB.EXE (\SODOS), que so roda enquanto o Alt esta apertado.
 * Ao apertar, cada janela e desenhada sozinha no quadro e reduzida para uma
 * miniatura (a de tras aparece inteira, sem o que a cobre); o quadro inteiro
 * sai de novo logo depois. Sem o WINTAB.EXE, Alt+Tab so passa para a proxima.
 * O primeiro Alt+Tab carrega o WINTAB.EXE; depois ele fica na memoria, parado
 * em k_alttab_wait (sem CPU), e os seguintes so o acordam (at_seq).
 * ------------------------------------------------------------------------- */
#define AT_MAX (WM_MAX + GUI_MAX)
#define AT_TW 360
#define AT_TH 240
#define AT_GUI 1000 /* id de janela de programa: AT_GUI + indice em gwins */

struct at_shot {
  int id;
  int x, y, w, h;
  int tw, th;
  char title[64];
  uint32_t* pix; /* 0xRRGGBB, tw x th */
};

static struct at_shot at_list[AT_MAX];
static int at_n;
static int at_on;        /* Alt+Tab em curso */
static int at_req;       /* o laco do WIN tira as miniaturas e chama o WINTAB */
static int at_tabs;      /* Tabs desde o Alt (Shift+Tab desconta) */
static int at_alt;       /* o Alt continua apertado */
static int at_gid = -1;  /* janela (painel) do WINTAB */
static int at_act = -1;  /* janela pedida por k_win_activate */
static uint32_t at_t0;
static int at_held;      /* Alt apertado, pelos bytes que o WIN ja leu */
static volatile int at_seq; /* +1 a cada Alt+Tab com miniaturas prontas */
static int at_res_pid = -1;

/* O WINTAB residente ainda e a mesma tarefa (nao saiu nem foi morto). */
static int at_res_alive(void) {
  struct gui_task* t;
  if (at_res_task < 0 || at_res_task >= TASK_MAX || !gtasks) return 0;
  t = &gtasks[at_res_task];
  if (!t->used || t->wake == WAKE_DEAD || (int)t->cpu.pid != at_res_pid) {
    at_res_task = -1;
    return 0;
  }
  return 1;
}

/* O WINMENU residente ainda e a mesma tarefa. */
static int wk_res_alive(void) {
  struct gui_task* t;
  if (wk_res_task < 0 || wk_res_task >= TASK_MAX || !gtasks) return 0;
  t = &gtasks[wk_res_task];
  if (!t->used || t->wake == WAKE_DEAD || (int)t->cpu.pid != wk_res_pid) {
    wk_res_task = -1;
    return 0;
  }
  return 1;
}

/* O LAUNCHER residente ainda e a mesma tarefa. */
static int la_res_alive(void) {
  struct gui_task* t;
  if (la_res_task < 0 || la_res_task >= TASK_MAX || !gtasks) return 0;
  t = &gtasks[la_res_task];
  if (!t->used || t->wake == WAKE_DEAD || (int)t->cpu.pid != la_res_pid) {
    la_res_task = -1;
    la_res_pid = -1;
    return 0;
  }
  return 1;
}

/* Tela em RAM (gfx_back, 32 bpp) com o quadro inteiro: ler dela e rapido.
 * Ler a memoria de video, como get_pixel faz fora do quadro, e lentissimo na
 * placa de verdade (GOP do notebook): o Alt+Tab levava segundos. */
static int at_back_ok(void) { return gfx_bochs && gfx_back && !gfx_dbuf; }

static void at_copy32(void* dst, const void* src, uint32_t n) {
  __asm__ volatile ("rep movsl" : "+D"(dst), "+S"(src), "+c"(n) : : "memory");
}

/* Pixel do quadro em 0xRRGGBB (get_pixel devolve no formato do PIXA). */
static uint32_t at_rgb(int x, int y) {
  uint32_t v;
  if (at_back_ok()) {
    if (x < 0 || y < 0 || (uint32_t)x >= gfx_w || (uint32_t)y >= gfx_h) return 0;
    return ((const uint32_t*)gfx_back)[(uint32_t)y * gfx_w + (uint32_t)x] & 0xFFFFFFu;
  }
  v = get_pixel(x, y);
  if (gfx_bochs) return (v & 0xFFu) << 16 | (v & 0xFF00u) | ((v >> 16) & 0xFFu);
  return gui_ega[v & 15u];
}

/* Reduz o retangulo (x,y,w,h) do quadro para s->tw x s->th, media de ate 3x3. */
static void at_grab(struct at_shot* s, int x, int y, int w, int h) {
  int tx, ty;
  for (ty = 0; ty < s->th; ty++) {
    int sy0 = y + ty * h / s->th, sy1 = y + (ty + 1) * h / s->th;
    if (sy1 <= sy0) sy1 = sy0 + 1;
    for (tx = 0; tx < s->tw; tx++) {
      int sx0 = x + tx * w / s->tw, sx1 = x + (tx + 1) * w / s->tw;
      uint32_t r = 0, g = 0, b = 0, n = 0;
      int dx = (sx1 - sx0 + 2) / 3, dy = (sy1 - sy0 + 2) / 3, px, py;
      if (sx1 <= sx0) sx1 = sx0 + 1;
      if (dx < 1) dx = 1;
      if (dy < 1) dy = 1;
      for (py = sy0; py < sy1; py += dy)
        for (px = sx0; px < sx1; px += dx) {
          uint32_t c = at_rgb(px, py);
          r += (c >> 16) & 0xFFu;
          g += (c >> 8) & 0xFFu;
          b += c & 0xFFu;
          n++;
        }
      if (!n) n = 1;
      s->pix[ty * s->tw + tx] = (r / n) << 16 | (g / n) << 8 | (b / n);
    }
  }
}

static void at_free(void) {
  int i;
  for (i = 0; i < at_n; i++) {
    if (at_list[i].pix) ufree(at_list[i].pix);
    at_list[i].pix = 0;
  }
  at_n = 0;
}

static void at_end(void) {
  at_free();
  at_on = 0;
  at_req = 0;
  at_alt = 0;
  at_tabs = 0;
  at_gid = -1;
}

/* Lista da frente para tras e miniaturas. Desenha por cima do quadro atual:
 * quem chama pede o quadro inteiro depois. */
static void at_snap(struct wm_win* wins, int title_h, int scale, uint32_t col_win,
                    uint32_t col_title, uint32_t col_white, uint32_t col_black,
                    uint32_t col_btn, uint32_t col_inactive) {
  int used[AT_MAX];
  int i, top = stack_top_z(wins);
  /* Cada janela e desenhada sozinha na tela em RAM e reduzida; depois a tela
   * em RAM volta como estava (nada disso chega a tela de verdade). */
  uint32_t* save = 0;
  uint32_t npx = gfx_w * gfx_h;
  int old_off = gfx_offscreen;
  uint32_t old_y0 = gfx_draw_y0;
  uint32_t t0 = (uint32_t)irq_ticks();
  if (at_back_ok()) save = (uint32_t*)umalloc_top(npx * 4u);
  if (save) {
    at_copy32(save, gfx_back, npx);
    gfx_offscreen = 1;
    gfx_draw_y0 = 0;
  }
  at_free();
  for (i = 0; i < AT_MAX; i++) used[i] = 0;
  for (;;) {
    int best = -1, bz = -1;
    struct at_shot* s;
    int x, y, w, h;
    for (i = 0; i < AT_MAX; i++) {
      int z;
      if (used[i]) continue;
      if (i < WM_MAX) {
        if (!wins[i].used || run_hidden(&wins[i]) || !av_na(i)) continue;
        z = wins[i].z;
      } else {
        struct gui_win* g = gwins ? &gwins[i - WM_MAX] : 0;
        if (!g || !g->open || g->panel || !av_na(i)) continue;
        z = g->z;
      }
      if (z > bz) {
        bz = z;
        best = i;
      }
    }
    if (best < 0 || at_n >= AT_MAX) break;
    used[best] = 1;
    s = &at_list[at_n];
    if (best < WM_MAX) {
      struct wm_win* ww = &wins[best];
      s->id = best;
      x = ww->x;
      y = ww->y;
      w = ww->w;
      h = ww->h;
      app_copy(s->title, (int)sizeof(s->title), ww->title);
      wm_draw_window(ww, ww->z == top, title_h, scale, col_win, col_title, col_white, col_black,
                     col_btn, col_inactive);
    } else {
      struct gui_win* g = &gwins[best - WM_MAX];
      s->id = AT_GUI + best - WM_MAX;
      x = g->ox;
      y = g->oy;
      w = g->cw;
      h = g->title_h + g->ch;
      app_copy(s->title, (int)sizeof(s->title), g->title);
      gui_draw_frame(g, g->z == top, col_title, col_white, col_black, col_btn, col_inactive);
    }
    s->x = x;
    s->y = y;
    s->w = w;
    s->h = h;
    /* so o pedaco na tela (a janela pode estar arrastada para fora) */
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)gfx_w) w = (int)gfx_w - x;
    if (y + h > (int)gfx_h) h = (int)gfx_h - y;
    if (w < 8 || h < 8) continue;
    s->tw = AT_TW;
    s->th = h * AT_TW / w;
    if (s->th > AT_TH) {
      s->th = AT_TH;
      s->tw = w * AT_TH / h;
    }
    if (s->tw < 1) s->tw = 1;
    if (s->th < 1) s->th = 1;
    s->pix = (uint32_t*)umalloc_owned((uint32_t)(s->tw * s->th * 4), 0);
    if (!s->pix) continue;
    at_grab(s, x, y, w, h);
    at_n++;
  }
  if (save) {
    at_copy32(gfx_back, save, npx);
    ufree(save);
    gfx_offscreen = old_off;
    gfx_draw_y0 = old_y0;
  }
  serial_puts(save ? "[alttab] miniaturas (RAM) ms=" : "[alttab] miniaturas (video) ms=");
  {
    char num[16];
    int32_to_string((int32_t)((uint32_t)irq_ticks() - t0), num, (int)sizeof(num));
    serial_puts(num);
    serial_puts("\n");
  }
}

/* --- chamadas do WINTAB.EXE (k_win_*, k_alttab, k_gui_panel) --- */

int win_list_api(struct k_win_info* out, int max) {
  int i;
  if (!out || max <= 0) return at_n;
  for (i = 0; i < at_n && i < max; i++) {
    out[i].id = at_list[i].id;
    out[i].x = at_list[i].x;
    out[i].y = at_list[i].y;
    out[i].w = at_list[i].w;
    out[i].h = at_list[i].h;
    out[i].tw = at_list[i].tw;
    out[i].th = at_list[i].th;
    app_copy(out[i].title, (int)sizeof(out[i].title), at_list[i].title);
  }
  return i;
}

/* Miniatura i reduzida/ampliada para w x h, RGBA (A = 255). */
int win_thumb_api(int i, void* rgba, int w, int h) {
  struct at_shot* s;
  uint8_t* d = (uint8_t*)rgba;
  int x, y;
  if (i < 0 || i >= at_n || !d || w < 1 || h < 1) return -1;
  s = &at_list[i];
  for (y = 0; y < h; y++) {
    const uint32_t* row = s->pix + (y * s->th / h) * s->tw;
    for (x = 0; x < w; x++) {
      uint32_t c = row[x * s->tw / w];
      d[0] = (uint8_t)(c >> 16);
      d[1] = (uint8_t)(c >> 8);
      d[2] = (uint8_t)c;
      d[3] = 255;
      d += 4;
    }
  }
  return 0;
}

/* O que esta na tela agora (antes do painel abrir), RGBA. */
int win_shot_api(int x, int y, int w, int h, void* rgba) {
  uint8_t* d = (uint8_t*)rgba;
  int px, py;
  if (!gfx_live || !d || w < 1 || h < 1) return -1;
  if (at_back_ok() && x >= 0 && y >= 0 && x + w <= (int)gfx_w && y + h <= (int)gfx_h) {
    /* o ultimo quadro apresentado (shot_sync), nao o back buffer de agora */
    if (!shot.buf || shot.x != x || shot.y != y || shot.w != w || shot.h != h) {
      if (shot.buf) ufree(shot.buf);
      shot.buf = (uint32_t*)umalloc_top((uint32_t)w * (uint32_t)h * 4u);
      shot.x = x;
      shot.y = y;
      shot.w = w;
      shot.h = h;
      shot.valid = 0;
    }
    shot.t_req = (uint32_t)irq_ticks();
    if (shot.buf && !shot.valid) {   /* o primeiro: espera um quadro inteiro */
      win_api_dirty = 1;
      shot_rows(x, y, x + w, y + h);   /* o de agora, ate a proxima apresentacao */
    }
    if (shot.buf) {
      const uint32_t* s = shot.buf;
      uint32_t k, n = (uint32_t)w * (uint32_t)h;
      for (k = 0; k < n; k++) {
        uint32_t c = s[k];
        d[0] = (uint8_t)(c >> 16);
        d[1] = (uint8_t)(c >> 8);
        d[2] = (uint8_t)c;
        d[3] = 255;
        d += 4;
      }
      sup_shot_rgba(x, y, w, h, (uint8_t*)rgba);
      return 0;
    }
  }
  for (py = y; py < y + h; py++)
    for (px = x; px < x + w; px++) {
      uint32_t c = at_rgb(px, py);
      d[0] = (uint8_t)(c >> 16);
      d[1] = (uint8_t)(c >> 8);
      d[2] = (uint8_t)c;
      d[3] = 255;
      d += 4;
    }
  if (x >= 0 && y >= 0) sup_shot_rgba(x, y, w, h, (uint8_t*)rgba);
  return 0;
}

/* Alt+PrtSc: so a janela em foco (a de cima entre wins[focus] e
 * gwins[gui_focus], com titulo e moldura) vira
 * D:\TEMP\printscreenwindow-AAAAMMDD-HHMMSS.png e vai para a area de
 * transferencia, como o Ctrl+Shift+S. Sem janela em foco: a tela inteira,
 * como o PrtSc. */
static void prtsc_janela(struct wm_win* wins, int focus) {
  int x = 0, y = 0, w = 0, h = 0, z = -1, px, py, r;
  uint8_t* rgba;
  uint8_t* d;
  if (wins && focus >= 0 && focus < WM_MAX && wins[focus].used && !wins[focus].min &&
      !run_hidden(&wins[focus])) {
    x = wins[focus].x;
    y = wins[focus].y;
    w = wins[focus].w;
    h = wins[focus].h;
    z = wins[focus].z;
  }
  if (gwins && gui_focus >= 0 && gui_focus < GUI_MAX) {
    struct gui_win* g = &gwins[gui_focus];
    if (g->open && !g->min && !g->panel && g->z > z) {
      x = g->ox;
      y = g->oy;
      w = g->cw;
      h = g->title_h + g->ch;
      z = g->z;
    }
  }
  /* so o pedaco na tela (a janela pode estar arrastada para fora) */
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > (int)gfx_w) w = (int)gfx_w - x;
  if (y + h > (int)gfx_h) h = (int)gfx_h - y;
  if (z < 0 || w < 1 || h < 1) {
    prtscr_save(0, 0);
    return;
  }
  rgba = (uint8_t*)umalloc_owned((uint32_t)w * (uint32_t)h * 4u, 0);
  if (!rgba) {
    serial_puts("[prtscr] Alt+PrtSc: sem memoria\n");
    return;
  }
  d = rgba;
  for (py = y; py < y + h; py++)
    for (px = x; px < x + w; px++) {
      uint32_t c = at_rgb(px, py);
      d[0] = (uint8_t)(c >> 16);
      d[1] = (uint8_t)(c >> 8);
      d[2] = (uint8_t)c;
      d[3] = 255;
      d += 4;
    }
  sup_shot_rgba(x, y, w, h, rgba);   /* janela com BO: o que a placa mostra */
  r = prtscr_area_as(rgba, w, h, "printscreenwindow-", 0, 0);
  ufree(rgba);
  if (r < 0) serial_puts("[prtscr] Alt+PrtSc falhou\n");
}

/* O laco do WIN poe a janela na frente (ele tem o foco das janelas internas). */
int win_activate_api(int id) {
  at_act = id;
  win_api_dirty = 1;
  return 0;
}

int alttab_api(int* tabs) {
  if (tabs) *tabs = at_tabs;
  return at_on && at_alt;
}

/* WINTAB residente: marca a tarefa e espera at_seq sair de seq (ou ms).
 * Devolve at_seq; -1 fora de uma tarefa do WIN (ai o WINTAB sai). */
int alttab_wait_api(int seq, int ms) {
  if (!gtasks || task_cur < 0 || !host_on || kt_in_thread()) return -1;
  at_res_task = task_cur;
  at_res_pid = (int)gtasks[task_cur].cpu.pid;
  if (seq == at_seq && ms > 0) gui_coop_wait(&at_seq, seq, (uint32_t)ms);
  return at_seq;
}

/* Janela sem barra de titulo nem moldura, no retangulo pedido (painel). */
/* k_gui_menu: o painel do programa vira menu (ou deixa de ser). */
int gui_menu_set(int on) {
  if (!gui_ok()) return -1;
  gui.menu = on ? 1 : 0;
  return 0;
}

/* Clique novo em (x, y) da tela: cada painel de menu aberto que nao foi
 * clicado recebe GUI_EV_FORA (uma vez so) e o programa fecha o menu. */
static void gq_push(struct gui_win* w, int type, int x, int y, int key);
static void menu_fora(int x, int y) {
  int i;
  for (i = 0; gwins && i < GUI_MAX; i++) {
    struct gui_win* g = &gwins[i];
    if (!g->open || !g->menu) continue;
    if (wm_pt(x, y, g->ox, g->oy, g->cw, g->title_h + g->ch)) continue;
    g->menu = 0;
    gq_push(g, GUI_EV_FORA, 0, 0, 0);
  }
}

int gui_panel_open(const char* title, int x, int y, int w, int h) {
  int rc = gui_open(title);
  uint32_t* pix;
  if (rc != 0) return rc;
  if (w < 16) w = 16;
  if (h < 16) h = 16;
  if (w > (int)gfx_w) w = (int)gfx_w;
  if (h > (int)gfx_h) h = (int)gfx_h;
  pix = (uint32_t*)umalloc_owned((uint32_t)w * (uint32_t)h * 4u, 0);
  if (!pix) {
    gui_close();
    return -2;
  }
  ufree(gui.pix);
  gui.pix = pix;
  fill32(gui.pix, 0, (uint32_t)w * (uint32_t)h);
  gui.ox = x;
  gui.oy = y;
  gui.cw = w;
  gui.ch = h;
  gui.title_h = 0;
  gui.panel = 1;
  gui.menu = 0;
  if (av_ve(*av_jan(WM_MAX + gui_ix))) *av_jan(WM_MAX + gui_ix) = AV_TODAS;
  if (at_on) at_gid = gui_ix;
  win_api_dirty = 1;
  return 0;
}

#define HIT_NONE 0
#define HIT_WM   1
#define HIT_GUI  2
#define HIT_BOX  3   /* vidro de uma BOX na frente de uma janela */

/* O ponto (x,y) da tela pega na janela g? Numa transparente (k_gui_transp),
 * pixel invisivel nao pega: o clique vai para o que esta atras (icones). */
static int gw_pega(const struct gui_win* g, int x, int y) {
  int px, py;
  if (!wm_pt(x, y, g->ox, g->oy, g->cw, g->title_h + g->ch)) return 0;
  if (!g->transp || !g->pix) return 1;
  px = x - g->ox;
  py = y - g->oy - g->title_h;
  if (py < 0) return 1;
  return (g->pix[py * g->cw + px] >> 24) < 255u;
}

static int bx_em(int x, int y);
static int bx_z(int k);

static int z_top(struct wm_win* wins, int x, int y, int* kind) {
  int i, best = -1, bk = HIT_NONE, bz = -1;
  /* A barra de tarefas fica na frente: a parte de uma janela arrastada para
   * baixo dela nao recebe clique nem roda. */
  if (c_wins && c_bar_h > 0 && y >= (int)gfx_h - c_bar_h && !fs_ativa()) {
    if (kind) *kind = HIT_NONE;
    return -1;
  }
  for (i = 0; i < WM_MAX; i++) {
    if (!wins[i].used || wins[i].min || run_hidden(&wins[i])) continue;
    if (!wm_pt(x, y, wins[i].x, wins[i].y, wins[i].w, wins[i].h)) continue;
    if (wins[i].z >= bz) {
      bz = wins[i].z;
      best = i;
      bk = HIT_WM;
    }
  }
  for (i = 0; gwins && i < GUI_MAX; i++) {
    struct gui_win* w = &gwins[i];
    if (!w->open || w->min) continue;
    if (!gw_pega(w, x, y)) continue;
    if (w->z >= bz) {
      bz = w->z;
      best = i;
      bk = HIT_GUI;
    }
  }
  /* BOX na frente da janela: o clique e dela. Sobre o papel de parede segue
   * HIT_NONE (os icones do desktop continuam clicaveis dentro da BOX). */
  if (bk != HIT_NONE) {
    i = bx_em(x, y);
    if (i >= 0 && bx_z(i) > bz) {
      bk = HIT_BOX;
      best = -1;
    }
  }
  if (kind) *kind = bk;
  return best;
}

/* 1 = nenhuma janela no ponto: o clique pode chegar aos icones do desktop. */
static int z_empty(struct wm_win* wins, int x, int y) {
  int hk = HIT_NONE;
  z_top(wins, x, y, &hk);
  return hk == HIT_NONE;
}

/* 1 = o clique chega a uma BOX, se houver uma no ponto (nenhuma janela na
 * frente dela) */
static int z_livre(struct wm_win* wins, int x, int y) {
  int hk = HIT_NONE;
  z_top(wins, x, y, &hk);
  return hk == HIT_NONE || hk == HIT_BOX;
}

/* ---------------------------------------------------------------------------
 * BOX: areas do desktop que agrupam janelas (Win+Enter desenha).
 *
 * A tecla Win apertada e o Enter ligam o modo de desenho: o primeiro clique
 * fixa um canto, arrastar mostra o retangulo e soltar cria a BOX (minimo de
 * 160x80). Win+Shift+Enter apaga a BOX sob o rato; Esc cancela o desenho ou
 * solta a selecao. Nada passa de uma abertura do WIN para a outra: ao abrir,
 * bx_inicio apaga o que sobrou em D:\SODOS\BOX.
 *
 * A BOX e uma placa de vidro escuro com um fio de borda e um titulo, e tem
 * lugar na ordem das janelas (z): ao abrir o WIN fica atras de todas; um clique
 * nela a traz para a frente, com as janelas dela por cima, e escurece o que
 * ficou atras. O titulo arrasta a caixa (duplo clique amplia) e tem, a direita,
 * minimizar, ampliar e fechar; o canto de baixo a direita muda o tamanho.
 *
 * Elementos (bx_elo): a janela solta com o centro dentro da caixa passa a ser
 * dela; solta fora, deixa de ser. O clique na caixa tambem adota as janelas
 * soltas que estao por cima dela, dentro. Elas andam junto, sobem junto,
 * maximizam dentro da caixa e somem com ela ao minimizar (o numero da BOX fica
 * ao lado da data, na barra). Fechar a BOX desfaz tudo: as janelas ficam onde
 * estao e os atalhos dela sao apagados. Arquivo ou icone solto dentro da caixa
 * vira um atalho: D:\SODOS\BOX\boxN_NOME.lnk, com o caminho do original na
 * primeira linha. Nada aqui muda struct de janela, mas o tamanho das estaticas muda: so
 * com boot, sem TROCA.
 * ------------------------------------------------------------------------- */
#define BX_MAX    8
#define BX_MIN_W  160
#define BX_MIN_H  80
#define BX_ABA    1   /* parte da BOX sob o rato: titulo (arrasta) */
#define BX_CANTO  2   /* canto de baixo a direita (muda o tamanho) */
#define BX_DENTRO 3   /* dentro do retangulo */
#define BX_FECHA  4   /* os botoes do titulo */
#define BX_AMPLIA 5
#define BX_ESCONDE 6
#define BX_MENU  7   /* as tres linhas a esquerda do titulo */
#define BX_NOME   28  /* nome da BOX salva, com o 0 (o arquivo, com .box, fica em 31) */
#define BX_MIN0   16  /* min das janelas escondidas com a BOX num: BX_MIN0 + num */
#define BX_JAN    (WM_MAX + GUI_MAX)   /* janela i: wins[i] ou gwins[i - WM_MAX] */

struct wmbox {
  int x, y, w, h;
  int z;   /* ordem com as janelas (zseq); 0 = atras de todas */
  int hid; /* bit 0 minimizada: so o numero na barra; bit 1 noutra area */
  int max; /* ocupa a tela onde esta; rx..rh = o lugar de antes */
  int rx, ry, rw, rh;
  int num; /* o numero dela (1..8): nao muda quando outra e fechada */
  char nome[BX_NOME];   /* o do arquivo dela (menu > Salvar); vazio = nunca salva */
  int av;  /* a area em que esta */
};

/* As ultimas AV_N sao as areas vistas como uma BOX do tamanho da tela, sem
 * moldura: assim o PRTSC, as JANELAS, a TECLA e o MOUSE da BOX servem para elas.
 * O numero da area a e AV_NUM(a); bx_n nunca chega nelas (bx_de_num as preenche). */
#define AV_NUM(a) (BX_MAX + 1 + (a))
static struct wmbox bx[BX_MAX + AV_N];
static int bx_n;
static int bx_sel = -1;
static int bx_modo;          /* 0 parado; 1 desenhando; 2 arrastando; 3 tamanho;
                              * 4 atalho apertado */
static int bx_ax, bx_ay;     /* canto oposto (desenho e tamanho) */
static int bx_ox, bx_oy;     /* rato dentro da caixa ao arrastar */
static int bx_sx, bx_sy, bx_sw, bx_sh; /* geometria ao comecar a arrastar/tamanho */

static int bx_espera;        /* modo 1 sem o primeiro clique ainda */
static int bx_px, bx_py;     /* rato no ultimo aperto do botao */
static uint8_t bx_elo[BX_JAN];   /* janela -> BOX + 1 (0 = de nenhuma) */
/* As janelas da caixa quando o tamanho dela comecou a mudar (bx_marca), com as
 * distancias contadas do canto da caixa */
#define BX_A_ESQ  1   /* mantem a margem esquerda e a largura */
#define BX_A_DIR  2   /* mantem a margem direita e a largura */
#define BX_A_MEIO 3   /* a largura acompanha a da caixa */
#define BX_A_CAIXA 4  /* ocupava a caixa inteira */
static struct bx_anc {
  int tipo, x, y, w, h;
} bx_an[BX_JAN];
static int bx_refw, bx_m0, bx_m1;   /* largura da caixa; pontas das do meio */
static int bx_ix[BX_MAX][2];     /* x do numero na barra de cada tela (-1 = nao esta) */
static int bx_ilado;

struct bx_mem {
  int id;    /* janela (BX_JAN) */
  int dx, dy;
};
static struct bx_mem bx_mem[BX_JAN];
static int bx_nmem;

static void av_vai(int n);
static void av_inicio(void);
/* altura do titulo da BOX */
static int bx_th(void) { return c_scale > 1 ? 26 : 14; }

static void mn_minimiza(int wm, int gw, int como);
static void mn_restaura(int wm, int gw, int sobe);

/* inteiro decimal em d; devolve quantos caracteres escreveu */
static int bx_num(char* d, int v) {
  char t[12];
  int n = 0, i;
  if (v < 0) {
    d[0] = '-';
    return 1 + bx_num(d + 1, -v);
  }
  do {
    t[n++] = (char)('0' + v % 10);
    v /= 10;
  } while (v > 0);
  for (i = 0; i < n; i++) d[i] = t[n - 1 - i];
  return n;
}

/* cabe na tela, acima da barra, com o tamanho minimo */
static void bx_limite(struct wmbox* b, int w, int h, int bar_h) {
  int maxh = h - bar_h - 6;
  if (maxh < BX_MIN_H) maxh = BX_MIN_H;
  if (b->w < BX_MIN_W) b->w = BX_MIN_W;
  if (b->h < BX_MIN_H) b->h = BX_MIN_H;
  if (b->w > w - 8) b->w = w - 8;
  if (b->h > maxh) b->h = maxh;
  if (b->x < 4) b->x = 4;
  if (b->y < 4) b->y = 4;
  if (b->x + b->w > w - 4) b->x = w - 4 - b->w;
  if (b->y + b->h > 6 + maxh) b->y = 6 + maxh - b->h;
  if (b->x < 4) b->x = 4;
  if (b->y < 4) b->y = 4;
}

/* ---- atalhos dentro da BOX ------------------------------------------------ */
#define BX_IC_MAX 64
#define BX_DIR "D:\\SODOS\\BOX"
struct bx_icone {
  int num;             /* numero da BOX (0 = vaga) */
  int x, y;            /* canto do icone, contado do canto da caixa */
  char rot[32];        /* o nome embaixo dele */
  char lnk[128];       /* o arquivo .lnk */
  struct desk_item it; /* o original */
};
static struct bx_icone* bx_ic;   /* BX_IC_MAX, no heap */
static int bx_ip = -1, bx_iarr;  /* modo 4: atalho apertado; passou a arrastar */
static int bx_idx, bx_idy;       /* rato dentro do icone */

static int dnd_pin(const char* path, int dir);
static int bx_em(int x, int y);
static int bxm_num;   /* menu da BOX, mais abaixo */
static void bxm_abre(int k);
static void bxm_fecha(void);
static int bxr_ativo;
static void bv_esquece(int num);
static void bv_arrastou(int k);
static void bv_ent_zera(int num);
static void mn_focus_top(void);

static int bx_ic_lado(void) { return c_icon > 0 ? c_icon : 32; }
static int bx_ic_ch(void) { return (vga_bios_font_ok ? FONT_H : 8) * c_scale; }

static int bx_ci(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* tira o atalho i da caixa e apaga o .lnk (o original fica) */
static void bx_ic_tira(int i) {
  if (!bx_ic || i < 0 || i >= BX_IC_MAX || !bx_ic[i].num) return;
  desk_thm_solta(&bx_ic[i].it);
  bx_ic[i].num = 0;
  (void)drives_del(bx_ic[i].lnk);
}

/* Ao abrir o WIN: nenhuma BOX, e nada do que uma sessao anterior deixou. So
 * apaga os boxN_*.lnk da pasta e o BOXES.CFG dos kernels ate o 440. */
static void bx_inicio(void) {
  char* lista;
  int n, p = 0, i;
  bx_n = 0;
  bx_sel = -1;
  bx_modo = 0;
  bx_nmem = 0;
  bx_ip = -1;
  bxm_fecha();
  bxr_ativo = 0;
  bv_esquece(0);
  av_inicio();
  for (i = 0; i < BX_JAN; i++) {
    bx_elo[i] = 0;
    bx_an[i].tipo = 0;
  }
  for (i = 0; i < BX_MAX; i++) bx_ix[i][0] = bx_ix[i][1] = -1;
  for (i = 0; bx_ic && i < BX_IC_MAX; i++) bx_ic_tira(i);
  if (!drives_is_mounted('D')) return;
  if (file_size("D:\\SODOS\\BOXES.CFG") >= 0) (void)drives_del("D:\\SODOS\\BOXES.CFG");
  lista = (char*)kmalloc(16384);
  if (!lista) return;
  n = file_list_long(BX_DIR "\\", lista, 16384);
  while (p < n) {
    char path[300];
    int a = p, q = 0, k;
    while (p < n && lista[p] != '\n' && lista[p] != '\r') p++;
    k = p - a;
    while (p < n && (lista[p] == '\n' || lista[p] == '\r')) p++;
    if (k < 9 || k > 255 || bx_ci(lista[a]) != 'b' || bx_ci(lista[a + 1]) != 'o' ||
        bx_ci(lista[a + 2]) != 'x' || lista[a + 3] < '1' || lista[a + 3] > '8' ||
        lista[a + 4] != '_')
      continue;
    for (i = 0; (BX_DIR "\\")[i]; i++) path[q++] = (BX_DIR "\\")[i];
    for (i = 0; i < k; i++) path[q++] = lista[a + i];
    path[q] = 0;
    if (desk_ext_is(path, "LNK")) (void)drives_del(path);
  }
  kfree(lista);
}

/* o ultimo nome de um caminho (a \ do fim nao conta) */
static void bx_folha(const char* path, char* out, int max) {
  int n = 0, a, i = 0;
  while (path[n]) n++;
  if (n > 0 && path[n - 1] == '\\') n--;
  for (a = n; a > 0 && path[a - 1] != '\\' && path[a - 1] != ':'; a--) { }
  for (; a < n && i < max - 1; a++) out[i++] = path[a];
  out[i] = 0;
}

/* canto do atalho na tela, sempre dentro da caixa */
static void bx_ic_lugar(int k, const struct bx_icone* c, int* x, int* y) {
  int s = bx_ic_lado(), xm = bx[k].w - s - 6, ym = bx[k].h - s - bx_ic_ch() - 10;
  *x = c->x > xm ? xm : c->x;
  *y = c->y > ym ? ym : c->y;
  if (*x < 6) *x = 6;
  if (*y < bx_th() + 4) *y = bx_th() + 4;
  *x += bx[k].x;
  *y += bx[k].y;
}

/* atalho da caixa k no ponto (-1 = nenhum) */
static int bx_ic_hit(int k, int mx, int my) {
  int i, x, y, s = bx_ic_lado();
  for (i = BX_IC_MAX - 1; bx_ic && k >= 0 && i >= 0; i--) {
    if (bx_ic[i].num != bx[k].num) continue;
    bx_ic_lugar(k, &bx_ic[i], &x, &y);
    if (wm_pt(mx, my, x, y, s, s + 2 + bx_ic_ch())) return i;
  }
  return -1;
}

static void bx_ic_pinta(int k, int scale) {
  int i, j, n, x, y, s = bx_ic_lado();
  for (i = 0; bx_ic && i < BX_IC_MAX; i++) {
    struct bx_icone* c = &bx_ic[i];
    char t[16];
    if (c->num != bx[k].num) continue;
    bx_ic_lugar(k, c, &x, &y);
    for (j = 0; c->rot[j] && c->rot[j] != '.' && j < 11; j++) t[j] = c->rot[j];
    t[j] = 0;
    if (c->it.px && c->it.tw > 0) desk_thm_draw(&c->it, x, y, s);
    else if (ui_th.icons && (th_desk_icon(t, x, y, s) || desk_theme_icon(&c->it, x, y, s)))
      ;   /* icone do tema */
    else fill_round(x, y, s, s, s / 5, gui_col(c->it.dir ? 0xD9A534u : 0x5A7FB0u));
    for (n = 0; c->rot[n]; n++) { }
    for (j = 0; j < (n > DESK_LABEL ? DESK_LABEL - 2 : n); j++) t[j] = c->rot[j];
    if (n > DESK_LABEL) {
      t[j++] = '.';
      t[j++] = '.';
    }
    t[j] = 0;
    desk_label(x, s, y + s + 2, t, 0, gui_col(0xFFFFFF), gui_col(0x000000), scale);
  }
}

/* Guarda em D:\SODOS\BOX um atalho para path e poe o icone na caixa k, com o
 * rato em (x, y). De um .LNK, o atalho vai para o alvo dele. rot: o nome do
 * icone (0 = o do arquivo). 1 = posto. */
static int bx_poe_icone(int k, const char* path, int dir, const char* rot, int x, int y) {
  struct bx_icone* c = 0;
  char alvo[DESK_PATH], nome[DESK_NAME], base[48], corpo[DESK_PATH + 4];
  int i, n, t, d;
  if (k < 0 || k >= bx_n || !path || !path[0]) return 0;
  if (!bx_ic) {
    bx_ic = (struct bx_icone*)umalloc_top((uint32_t)sizeof(struct bx_icone) * BX_IC_MAX);
    if (!bx_ic) {
      app_status_set("BOX: sem memoria");
      return 0;
    }
    for (i = 0; i < BX_IC_MAX; i++) {
      bx_ic[i].num = 0;
      bx_ic[i].it.px = 0;
      bx_ic[i].it.sc = 0;
    }
  }
  for (i = 0; i < BX_IC_MAX; i++)
    if (!bx_ic[i].num) c = &bx_ic[i];
  if (!c) {
    app_status_set("BOX: atalhos demais");
    return 0;
  }
  /* o alvo */
  bx_folha(path, nome, (int)sizeof(nome));
  if (!dir && desk_ext_is(path, "LNK")) {
    if (!desk_lnk_target(path, alvo, (int)sizeof(alvo))) {
      app_status_set("atalho vazio");
      return 0;
    }
    for (n = 0; nome[n]; n++) { }
    nome[n - 4] = 0;   /* sem o .LNK */
    for (n = 0; alvo[n]; n++) { }
    if (n > 3 && alvo[n - 1] == '\\') {
      dir = 1;
      alvo[n - 1] = 0;
    } else if (n > 2 && n < (int)sizeof(alvo) - 2 && alvo[1] == ':' && file_size(alvo) < 0) {
      /* pasta sem a \ no fim */
      char lst[8];
      alvo[n] = '\\';
      alvo[n + 1] = 0;
      if (file_list(alvo, lst, (int)sizeof(lst)) >= 0) dir = 1;
      alvo[n] = 0;
    }
  } else {
    wm_copy_str(alvo, (int)sizeof(alvo), path);
    for (n = 0; alvo[n]; n++) { }
    if (n > 3 && alvo[n - 1] == '\\') alvo[n - 1] = 0;
  }
  if (!nome[0]) bx_folha(alvo, nome, (int)sizeof(nome));
  for (i = 0; i < BX_IC_MAX; i++)
    if (bx_ic[i].num == bx[k].num && desk_nome_eq(bx_ic[i].it.path, alvo)) {
      app_status_set("ja esta na BOX");
      return 0;
    }
  /* box1_arquivo.lnk: o nome sem a extensao, e _2, _3... se ja houver */
  d = -1;
  for (i = 0; nome[i]; i++)
    if (nome[i] == '.' && i > 0) d = i;
  for (n = 0; nome[n] && n < (int)sizeof(base) - 1 && (dir || d < 0 || n < d); n++)
    base[n] = nome[n];
  base[n] = 0;
  (void)drives_mkdir(BX_DIR);
  for (t = 1; t < 100; t++) {
    char* q = c->lnk;
    for (i = 0; (BX_DIR "\\box")[i]; i++) *q++ = (BX_DIR "\\box")[i];
    *q++ = (char)('0' + bx[k].num);
    *q++ = '_';
    for (i = 0; base[i]; i++) *q++ = base[i];
    if (t > 1) {
      *q++ = '_';
      q += bx_num(q, t);
    }
    for (i = 0; ".lnk"[i]; i++) *q++ = ".lnk"[i];
    *q = 0;
    if (file_size(c->lnk) < 0) break;
  }
  for (n = 0; alvo[n]; n++) corpo[n] = alvo[n];
  if (dir) corpo[n++] = '\\';   /* pasta: com a \ no fim, como no Lixeira.LNK */
  corpo[n++] = '\r';
  corpo[n++] = '\n';
  if (t == 100 || file_save(c->lnk, corpo, n) < 0) {
    app_status_set("BOX: nao gravou o atalho");
    return 0;
  }
  bx_folha(alvo, c->it.name, (int)sizeof(c->it.name));
  wm_copy_str(c->it.path, (int)sizeof(c->it.path), alvo);
  wm_copy_str(c->rot, (int)sizeof(c->rot), rot ? rot : nome);
  c->it.dir = dir;
  c->it.lnk = 0;
  c->it.image = dir ? 0 : desk_is_image(alvo) ? 1 : desk_is_video(alvo) ? 2 : 0;
  c->it.tw = c->it.th = 0;
  c->it.px = 0;
  if (c->it.image == 1 && desk_load_thm(&c->it) == 1) {
    desk_thm_pede(c->it.path);
    desk_thm_pede(0);
  }
  c->x = x - bx[k].x - bx_ic_lado() / 2;
  c->y = y - bx[k].y - bx_ic_lado() / 2;
  c->num = bx[k].num;
  app_status_set("atalho posto na BOX");
  win_api_dirty = 1;
  return 1;
}

/* Abre o original do atalho i. */
static void bx_ic_abre(int i, struct wm_win* wins, int* focus, int big) {
  struct desk_item* it;
  if (!bx_ic || i < 0 || i >= BX_IC_MAX || !bx_ic[i].num) return;
  it = &bx_ic[i].it;
  if (!it->dir && it->path[0] && it->path[1] == ':' && file_size(it->path) < 0) {
    app_status_set("o arquivo original nao existe mais");
    return;
  }
  desk_abre(wins, focus, big, it);
}

/* Onde um item solto em (x, y) vira atalho: a BOX do ponto, ou -1. desk: e um
 * icone do desktop; arrastado dentro da propria area da caixa ele so anda. */
static int bx_alvo(int x, int y, int desk) {
  int k = bx_em(x, y);
  return k >= 0 && desk && k == bx_em(bx_px, bx_py) ? -1 : k;
}

/* Soltou o atalho i em (mx, my): na mesma caixa muda de lugar; em outra, passa
 * para ela; na barra, fixa; no desktop, sai da caixa. */
static void bx_ic_solta(int i, struct wm_win* wins, int mx, int my, int h, int bar_h) {
  struct bx_icone* c;
  int hk = HIT_NONE, k;
  if (!bx_ic || i < 0 || i >= BX_IC_MAX || !bx_ic[i].num) return;
  c = &bx_ic[i];
  (void)z_top(wins, mx, my, &hk);
  if (bar_h > 0 && my >= h - bar_h) {
    (void)dnd_pin(c->it.path, c->it.dir);
    return;
  }
  if (hk != HIT_NONE && hk != HIT_BOX) {
    app_status_set("nao pode soltar aqui");
    return;
  }
  k = bx_em(mx, my);
  if (k < 0) {
    bx_ic_tira(i);
    app_status_set("atalho tirado da BOX");
  } else if (bx[k].num == c->num) {
    c->x = mx - bx_idx - bx[k].x;
    c->y = my - bx_idy - bx[k].y;
  } else if (bx_poe_icone(k, c->it.path, c->it.dir, c->rot, mx, my)) {
    bx_ic_tira(i);
  }
}

/* a caixa k nao e pintada agora (no monitor, ou no print em curso) */
static int bx_fora(int k) {
  if (bx_so < 0) return bx[k].hid != 0;
  if (bx_so >= BX_MAX) return bx[k].av != bx_so - BX_MAX || (bx[k].hid & 1);
  return k != bx_so;
}

/* a BOX i, para quem corta por ela (sup_visiveis); 0 = acabou */
static int bx_rect(int i, int* z, int* x, int* y, int* w, int* h) {
  if (i < 0 || i >= bx_n) return 0;
  *z = bx_fora(i) ? -1 : bx[i].z;
  *x = bx[i].x;
  *y = bx[i].y;
  *w = bx[i].w;
  *h = bx[i].h;
  return 1;
}

static int bx_z(int k) { return bx[k].z; }

static int bx_some(int i, int min) {
  if (bx_so < 0) return min != 0;
  if (min == AV_MIN0) min = 0;
  if (bx_so >= BX_MAX) return !av_na(i) || min;
  return bx_elo[i] != bx_so + 1 || (min && min != BX_MIN0 + bx[bx_so].num);
}

/* a BOX mais da frente no ponto (-1 = nenhuma) */
static int bx_em(int x, int y) {
  int k, best = -1;
  for (k = 0; k < bx_n; k++) {
    if (bx[k].hid || !wm_pt(x, y, bx[k].x, bx[k].y, bx[k].w, bx[k].h)) continue;
    if (best < 0 || bx[k].z >= bx[best].z) best = k;
  }
  return best;
}

static int bx_cruza(const struct wmbox* b, int x, int y, int w, int h) {
  return x < b->x + b->w && x + w > b->x && y < b->y + b->h && y + h > b->y;
}

/* 1 = ha uma BOX na frente de z neste retangulo: refazer so a janela (o
 * wm_present_win) perderia o vidro por cima dela */
static int bx_cobre(int z, int x, int y, int w, int h) {
  int k;
  for (k = 0; k < bx_n; k++)
    if (!bx[k].hid && bx[k].z > z && bx_cruza(&bx[k], x, y, w, h)) return 1;
  return 0;
}

/* 1 = nenhuma janela atras da BOX: ela e pintada com o papel de parede, antes
 * dos icones do desktop, que assim ficam por cima do vidro */
static int bx_no_fundo(int k) {
  const struct wmbox* b = &bx[k];
  int i;
  for (i = 0; c_wins && i < WM_MAX; i++) {
    const struct wm_win* w = &c_wins[i];
    if (!w->used || bx_some(i, w->min) || run_hidden(&c_wins[i]) || w->z >= b->z) continue;
    if (bx_cruza(b, w->x, w->y, w->w, w->h)) return 0;
  }
  for (i = 0; gwins && i < GUI_MAX; i++) {
    const struct gui_win* g = &gwins[i];
    if (!g->open || bx_some(WM_MAX + i, g->min) || g->z >= b->z) continue;
    if (bx_cruza(b, g->ox, g->oy, g->cw, g->title_h + g->ch)) return 0;
  }
  return 1;
}

/* vidro escuro: o que ja esta no quadro fica com 3/4 do brilho */
static void bx_vidro(int x, int y, int w, int h) {
  int x1 = x + w, y1 = y + h;
  if (!gfx_bochs) return;
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  if (x1 > (int)gfx_w) x1 = (int)gfx_w;
  if (y1 > (int)gfx_h) y1 = (int)gfx_h;
  for (; y < y1; y++) {
    volatile uint32_t* p = (volatile uint32_t*)gfx_at(x, y);
    int n = x1 - x;
    for (; n > 1; n -= 2, p += 2) {   /* dois pixels de cada vez */
      uint64_t c = *(volatile uint64_t*)p;
      *(volatile uint64_t*)p =
          ((c >> 1) & 0x007F7F7F007F7F7Full) + ((c >> 2) & 0x003F3F3F003F3F3Full);
    }
    for (; n > 0; n--, p++) {
      uint32_t c = *p;
      *p = ((c >> 1) & 0x7F7F7Fu) + ((c >> 2) & 0x3F3F3Fu);
    }
  }
}

/* fio de 1 px em volta, misturado com o fundo (256 cores: opaco) */
static void bx_borda(int x, int y, int w, int h, uint32_t cor, int a) {
  if (!gfx_bochs) a = 255;
  fill_rect_a(x, y, w, 1, cor, a);
  fill_rect_a(x, y + h - 1, w, 1, cor, a);
  fill_rect_a(x, y + 1, 1, h - 2, cor, a);
  fill_rect_a(x + w - 1, y + 1, 1, h - 2, cor, a);
}

/* botao do titulo: 0 fechar, 1 ampliar, 2 minimizar, da direita para a esquerda */
static void bx_btn(const struct wmbox* b, int qual, int* x, int* y, int* s) {
  *s = bx_th() - 8;
  *x = b->x + b->w - 5 - *s - qual * (*s + 5);
  *y = b->y + 4;
}

/* o botao do menu, na ponta esquerda do titulo */
static void bx_btn_menu(const struct wmbox* b, int* x, int* y, int* s) {
  *s = bx_th() - 8;
  *x = b->x + 6;
  *y = b->y + 4;
}

/* titulo: o menu (tres linhas), o nome em letra pequena e os tres botoes, numa
 * faixa mais escura */
static void bx_titulo(int k, int scale) {
  struct wmbox* b = &bx[k];
  uint32_t texto = gui_col(0xE8EDF2), fg = gui_col(ui_th.modern ? 0xFFFFFFu : UI_TEXT);
  int th = bx_th(), x, y, s, m, i, q;
  int tx, e = scale > 1 ? 2 : 1;
  char nome[12 + BX_NOME];
  fill_rect_a(b->x + 1, b->y + 1, b->w - 2, th - 1, gui_col(0x000000), gfx_bochs ? 130 : 255);
  fill_rect_a(b->x + 1, b->y + th - 1, b->w - 2, 1, gui_col(0xFFFFFF), gfx_bochs ? 36 : 255);
  nome[0] = 'B';
  nome[1] = 'O';
  nome[2] = 'X';
  nome[3] = ' ';
  nome[4] = (char)('0' + b->num);
  nome[5] = 0;
  if (b->nome[0]) {
    nome[5] = nome[7] = ' ';
    nome[6] = '-';
    wm_copy_str(nome + 8, BX_NOME, b->nome);
  }
  bx_btn_menu(b, &x, &y, &s);
  if (bxm_num == b->num)
    fill_rect_a(x - 2, y - 1, s + 4, s + 2, gui_col(0xFFFFFF), gfx_bochs ? 50 : 255);
  for (i = -1; i <= 1; i++)
    fill_rect(x + 1, y + s / 2 - e / 2 + i * (s / 4 + 1), s - 2, e, texto);
  tx = x + s + 8;
  bx_btn(b, 2, &x, &y, &s);
  if (wf_box_on())
    wf_text_f(wf_box, tx, b->y + (th - wfont_face_height(wf_box)) / 2, nome, texto, x - 6);
  else if (wf_on())
    wf_text(tx, b->y + (th - wfont_height()) / 2, nome, texto, x - 6);
  else
    draw_text_t(tx, b->y + (th - glyph_rows()) / 2, nome, texto, 1);
  title_min_btn(x, y, s);
  bx_btn(b, 1, &x, &y, &s);
  title_max_btn(x, y, s, b->max);
  bx_btn(b, 0, &x, &y, &s);
  fill_round(x, y, s, s, ui_th.modern ? s / 2 : 4, gui_col(ui_th.close));
  m = s / 3;
  q = s - 2 * m;
  for (i = 0; i < q; i++) {
    fill_rect(x + m + i, y + m + i, scale > 1 ? 2 : 1, 1, fg);
    fill_rect(x + m + i, y + m + q - 1 - i, scale > 1 ? 2 : 1, 1, fg);
  }
}

static void bx_pinta(int k, int scale) {
  struct wmbox* b = &bx[k];
  uint32_t branco = gui_col(0xFFFFFF);
  if (b->w < 4 || b->h < 4) return;
  bx_vidro(b->x, b->y, b->w, b->h);
  bx_titulo(k, scale);
  if (k == bx_sel) bx_borda(b->x, b->y, b->w, b->h, gui_col(UI_ACCENT), 220);
  else bx_borda(b->x, b->y, b->w, b->h, branco, 70);
  bx_ic_pinta(k, scale);
  if (!b->max) {
    /* canto que muda o tamanho */
    fill_rect_a(b->x + b->w - 12, b->y + b->h - 4, 9, 1, branco, gfx_bochs ? 120 : 255);
    fill_rect_a(b->x + b->w - 4, b->y + b->h - 12, 1, 8, branco, gfx_bochs ? 120 : 255);
  }
}

/* as BOX com z em [z0, z1), da de tras para a da frente; fundo: so as que vao
 * com o papel de parede (1) ou so as outras (0) */
static void bx_draw_z(int z0, int z1, int fundo, int scale) {
  int feito[BX_MAX], k, m;
  for (k = 0; k < bx_n; k++)
    feito[k] = bx_fora(k) || bx[k].z < z0 || bx[k].z >= z1 || bx_no_fundo(k) != fundo;
  for (;;) {
    m = -1;
    for (k = 0; k < bx_n; k++)
      if (!feito[k] && (m < 0 || bx[k].z < bx[m].z)) m = k;
    if (m < 0) return;
    feito[m] = 1;
    bx_pinta(m, scale);
  }
}

/* paint_stacked: as BOX entre duas janelas. Na pintura parcial nao ha BOX na
 * frente da janela refeita (wm_present_win confere com bx_cobre). */
static void bx_draw_faixa(int z0, int z1, int scale) {
  if (bx_n && !paint_only) bx_draw_z(z0, z1, 0, scale);
}

/* as BOX sem janela atras: no papel de parede, antes dos icones */
static void bx_draw_fundo(int scale) {
  int i;
  if (!bx_n) return;
  /* vaga de janela fechada: a proxima janela dali nao herda a BOX */
  for (i = 0; i < BX_JAN; i++)
    if (bx_elo[i] && !(i < WM_MAX ? c_wins && c_wins[i].used
                                  : gwins && gwins[i - WM_MAX].open))
      bx_elo[i] = 0;
  bx_draw_z(-1, 0x7FFFFFFF, 1, scale);
}

/* o retangulo que esta sendo desenhado (por cima de tudo, com o tamanho) */
static void bx_draw_prev(int x0, int y0, int x1, int y1, int scale, uint32_t cor,
                         uint32_t texto) {
  int x, y, w, h, p = 0;
  char sz[24];
  if (x0 <= x1) {
    x = x0;
    w = x1 - x0;
  } else {
    x = x1;
    w = x0 - x1;
  }
  if (y0 <= y1) {
    y = y0;
    h = y1 - y0;
  } else {
    y = y1;
    h = y0 - y1;
  }
  if (w < 1 || h < 1) return;
  bx_vidro(x, y, w, h);
  bx_borda(x, y, w, h, cor, 220);
  p += bx_num(sz + p, w);
  sz[p++] = 'x';
  p += bx_num(sz + p, h);
  sz[p] = 0;
  draw_text_t(x + 6, y + 3, sz, texto, scale);
}

/* aviso de que o Win+Enter armou o desenho (some quando a BOX nasce) */
static void bx_dica(int w, int scale, int ch, uint32_t cor, uint32_t texto) {
  const char* dica = "BOX: clique e arraste; Esc cancela";
  int n = 0, x, y = 8, pad = 6, tw;
  while (dica[n]) n++;
  tw = n * FONT_W * scale + 2 * pad;
  x = (w - tw) / 2;
  if (x < 4) x = 4;
  if (gfx_bochs) fill_rect_a(x, y, tw, ch + 8, cor, 215);
  else fill_rect(x, y, tw, ch + 8, cor);
  draw_text_t(x + pad, y + 4, dica, texto, scale);
}

/* BOX sob o ponto (-1 = nenhuma). parte diz o que foi pego. */
static int bx_hit(int x, int y, int* parte) {
  static const int botao[3] = {BX_FECHA, BX_AMPLIA, BX_ESCONDE};
  int k = bx_em(x, y), q;
  *parte = BX_DENTRO;
  if (k < 0) return -1;
  if (y < bx[k].y + bx_th()) {
    *parte = BX_ABA;
    for (q = 0; q < 3; q++) {
      int px, py, s;
      bx_btn(&bx[k], q, &px, &py, &s);
      if (wm_pt(x, y, px - 2, py - 3, s + 4, s + 6)) *parte = botao[q];
    }
    {
      int px, py, s;
      bx_btn_menu(&bx[k], &px, &py, &s);
      if (wm_pt(x, y, px - 4, py - 3, s + 8, s + 6)) *parte = BX_MENU;
    }
  } else if (!bx[k].max && x >= bx[k].x + bx[k].w - 16 && y >= bx[k].y + bx[k].h - 16) {
    *parte = BX_CANTO;
  }
  return k;
}

/* janela i do WIN: 0 = vaga vazia ou painel. cheia: maximizada na tela */
struct bx_jan {
  int *x, *y, *z, *min;
  int w, h, cheia;
};
static int bx_janela(int i, struct wm_win* wins, struct bx_jan* j) {
  if (i < WM_MAX) {
    struct wm_win* w;
    if (!wins) return 0;
    w = &wins[i];
    if (!w->used || run_hidden(w)) return 0;
    j->x = &w->x;
    j->y = &w->y;
    j->z = &w->z;
    j->min = &w->min;
    j->w = w->w;
    j->h = w->h;
    j->cheia = wm_is_max(w);
  } else {
    struct gui_win* g;
    if (!gwins) return 0;
    g = &gwins[i - WM_MAX];
    if (!g->open || g->panel) return 0;
    j->x = &g->ox;
    j->y = &g->oy;
    j->z = &g->z;
    j->min = &g->min;
    j->w = g->cw;
    j->h = g->title_h + g->ch;
    j->cheia = gw_is_max(g);
  }
  return 1;
}

/* a parte da BOX k que a janela i ocupa ao maximizar nela */
static void bx_area(int i, int k, int* x, int* y, int* w, int* h) {
  int b = glass_b(0);   /* a moldura de vidro fica por fora da janela */
  *x = bx[k].x + 1 + b;
  *y = bx[k].y + bx_th();
  *w = bx[k].w - 2 - 2 * b;
  *h = bx[k].h - bx_th() - 1 - b;
  if (i >= WM_MAX && gwins) {   /* os minimos do gw_set_rect */
    if (*w < 160) *w = 160;
    if (*h < 48 + gwins[i - WM_MAX].title_h) *h = 48 + gwins[i - WM_MAX].title_h;
  }
}

static int bx_ocupa(int i) {
  struct bx_jan j;
  int k = bx_elo[i] - 1, x, y, w, h;
  if (k < 0 || k >= bx_n || !bx_janela(i, c_wins, &j)) return 0;
  bx_area(i, k, &x, &y, &w, &h);
  return *j.x == x && *j.y == y && j.w == w && j.h == h;
}

static int bx_lugar_max(int i, int cheia, int* x, int* y, int* w, int* h) {
  int k = bx_elo[i] - 1, ax, ay, aw, ah;
  if (k < 0 || k >= bx_n || bx[k].hid) return 0;
  if (!cheia && bx_ocupa(i)) {
    if (!bv_quieto) return 0;   /* o clique da IA (bv_bomba) nao sai da caixa */
    cheia = 1;
  }
  bx_area(i, k, &ax, &ay, &aw, &ah);
  *x = ax;
  *y = ay;
  *w = aw;
  *h = ah;
  if (cheia) {   /* de volta: 80% da caixa, no meio dela */
    *w = aw * 8 / 10;
    *h = ah * 8 / 10;
    *x = ax + (aw - *w) / 2;
    *y = ay + (ah - *h) / 2;
  }
  return 1;
}

/* A caixa vai mudar de tamanho: guarda onde esta cada janela dela e como ela
 * acompanha. A que tem outra de cada lado (na mesma altura), ou esta sozinha no
 * meio, e do meio; as outras sao da margem mais perto. */
static void bx_marca(int k, struct wm_win* wins) {
  struct wmbox* b = &bx[k];
  struct bx_jan j;
  int i, o;
  bx_refw = b->w;
  bx_m0 = b->w;
  bx_m1 = 0;
  for (i = 0; i < BX_JAN; i++) {
    struct bx_anc* a = &bx_an[i];
    a->tipo = 0;
    if (bx_elo[i] != k + 1 || !bx_janela(i, wins, &j) || j.cheia) continue;
    a->tipo = bx_ocupa(i) ? BX_A_CAIXA : BX_A_ESQ;
    a->x = *j.x - b->x;
    a->y = *j.y - b->y;
    a->w = j.w;
    a->h = j.h;
  }
  for (i = 0; i < BX_JAN; i++) {
    struct bx_anc* a = &bx_an[i];
    int esq = 0, dir = 0, dif;
    if (!a->tipo || a->tipo == BX_A_CAIXA) continue;
    for (o = 0; o < BX_JAN; o++) {
      const struct bx_anc* v = &bx_an[o];
      int folga;
      if (o == i || !v->tipo || v->tipo == BX_A_CAIXA) continue;
      if (v->y >= a->y + a->h || v->y + v->h <= a->y) continue;   /* outra altura */
      folga = (v->w < a->w ? v->w : a->w) / 5;   /* podem se cobrir um pouco */
      if (v->x < a->x && v->x + v->w <= a->x + folga) esq = 1;
      if (v->x + v->w > a->x + a->w && v->x >= a->x + a->w - folga) dir = 1;
    }
    dif = a->x - (b->w - a->x - a->w);   /* margem esquerda - margem direita */
    if ((esq && dir) || (!esq && !dir && dif <= b->w / 10 && dif >= -(b->w / 10))) {
      a->tipo = BX_A_MEIO;
      if (a->x < bx_m0) bx_m0 = a->x;
      if (a->x + a->w > bx_m1) bx_m1 = a->x + a->w;
    } else {
      a->tipo = dif > 0 ? BX_A_DIR : BX_A_ESQ;
    }
  }
}

/* Poe as janelas no lugar delas na caixa de agora. fim 0: no meio do arrasto
 * (a janela de programa so muda de largura no fim: troca o buffer dela). */
static void bx_aplica(int k, struct wm_win* wins, int fim) {
  struct wmbox* b = &bx[k];
  struct bx_jan j;
  int i, mw = bx_m1 - bx_m0, mn2 = b->w - bx_m0 - (bx_refw - bx_m1);
  if (mw < 1) mw = 1;
  if (mn2 < 1) mn2 = 1;
  for (i = 0; i < BX_JAN; i++) {
    const struct bx_anc* a = &bx_an[i];
    int x = b->x + a->x, y = b->y + a->y, w = a->w, h = a->h;
    if (!a->tipo || bx_elo[i] != k + 1 || !bx_janela(i, wins, &j)) continue;
    if (a->tipo == BX_A_CAIXA) {
      bx_area(i, k, &x, &y, &w, &h);
    } else if (a->tipo == BX_A_DIR) {
      x += b->w - bx_refw;
    } else if (a->tipo == BX_A_MEIO) {
      int vaga = a->w * mn2 / mw;
      x = b->x + bx_m0 + (a->x - bx_m0) * mn2 / mw;
      if (i >= WM_MAX && (gwins[i - WM_MAX].estilo & GUI_EST_SEM_RESIZE)) {
        x += (vaga - w) / 2;   /* tamanho fixo: so fica no meio */
      } else {
        w = vaga < 160 ? 160 : vaga;
      }
    }
    *j.x = x;
    *j.y = y;
    if (w == j.w && h == j.h) continue;
    if (i < WM_MAX) {
      wins[i].w = w;
      wins[i].h = h;
    } else if (fim) {
      struct gui_win* g = &gwins[i - WM_MAX];
      (void)gw_set_rect(g, x, y, w, h - g->title_h);
    }
  }
}

/* A janela e grande demais para morar na caixa (maior nos dois lados) */
static int bx_nao_cabe(int k, const struct bx_jan* j) {
  return j->w > bx[k].w && j->h > bx[k].h;
}

/* As janelas soltas que estao por cima da caixa, com o centro nela, passam a
 * ser dela. Na caixa ampliada nao: ali qualquer janela da tela cairia. */
static void bx_adota(int k, struct wm_win* wins) {
  struct bx_jan j;
  int i;
  if (bx[k].max) return;
  for (i = 0; i < BX_JAN; i++) {
    if (bx_elo[i] || !bx_janela(i, wins, &j)) continue;
    if (*j.min || j.cheia || *j.z <= bx[k].z || bx_nao_cabe(k, &j)) continue;
    if (wm_pt(*j.x + j.w / 2, *j.y + j.h / 2, bx[k].x, bx[k].y, bx[k].w, bx[k].h))
      bx_elo[i] = (uint8_t)(k + 1);
  }
}

/* as janelas a vista da caixa (as que andam junto) */
static void bx_grupo(int k, struct wm_win* wins) {
  struct bx_jan j;
  int i;
  bx_nmem = 0;
  for (i = 0; i < BX_JAN; i++) {
    if (bx_elo[i] != k + 1 || !bx_janela(i, wins, &j) || *j.min || j.cheia) continue;
    bx_mem[bx_nmem].id = i;
    bx_mem[bx_nmem].dx = *j.x - bx[k].x;
    bx_mem[bx_nmem].dy = *j.y - bx[k].y;
    bx_nmem++;
  }
}

/* A BOX vem para a frente como uma janela: ela acima de todas e as janelas
 * dela acima, na ordem em que estavam. A mais da frente ganha o foco. */
static void bx_frente(int k, struct wm_win* wins) {
  struct bx_jan j;
  int i, m, mz, topo = -1;
  if (k < 0 || k >= bx_n || !wins) return;
  bx_adota(k, wins);
  bx_grupo(k, wins);
  bx[k].z = ++zseq;
  for (;;) {
    m = -1;
    mz = 0;
    for (i = 0; i < bx_nmem; i++) {
      if (!bx_janela(bx_mem[i].id, wins, &j) || *j.z > bx[k].z) continue;   /* ja subiu */
      if (m < 0 || *j.z < mz) {
        m = i;
        mz = *j.z;
      }
    }
    if (m < 0) break;
    (void)bx_janela(bx_mem[m].id, wins, &j);
    *j.z = ++zseq;
    topo = bx_mem[m].id;
  }
  if (topo < 0) return;
  gui_stole = 0;
  gui_focus = topo >= WM_MAX ? topo - WM_MAX : -1;
  if (c_focus) *c_focus = topo >= WM_MAX ? -1 : topo;
}

/* leva as janelas do grupo junto com a caixa */
static void bx_leva(int nx, int ny, struct wm_win* wins) {
  struct bx_jan j;
  int i;
  for (i = 0; i < bx_nmem; i++) {
    if (!bx_janela(bx_mem[i].id, wins, &j)) continue;
    *j.x = nx + bx_mem[i].dx;
    *j.y = ny + bx_mem[i].dy;
  }
}

/* poe a janela dentro da caixa, abaixo do titulo. No lado em que nao cabe so
 * e puxada se o centro ficou de fora. */
static void bx_prende_uma(int k, struct bx_jan* j) {
  struct wmbox* b = &bx[k];
  int th = bx_th(), cx = *j->x + j->w / 2, cy = *j->y + j->h / 2;
  if (j->cheia) return;
  if (j->w + 4 <= b->w) {
    if (*j->x < b->x + 2) *j->x = b->x + 2;
    if (*j->x + j->w > b->x + b->w - 2) *j->x = b->x + b->w - 2 - j->w;
  } else if (cx < b->x || cx >= b->x + b->w) {
    *j->x = b->x + 2;
  }
  if (j->h + th + 2 <= b->h) {
    if (*j->y < b->y + th) *j->y = b->y + th;
    if (*j->y + j->h > b->y + b->h - 2) *j->y = b->y + b->h - 2 - j->h;
  } else if (cy < b->y || cy >= b->y + b->h) {
    *j->y = b->y + th;
  }
}

/* as janelas da caixa ficam dentro dela (depois de mudar o tamanho) */
static void bx_prende(int k, struct wm_win* wins) {
  struct bx_jan j;
  int i;
  for (i = 0; i < BX_JAN; i++)
    if (bx_elo[i] == k + 1 && bx_janela(i, wins, &j)) bx_prende_uma(k, &j);
}

/* Esc no meio de um arrasto/tamanho: volta a caixa e as janelas ao que eram */
static void bx_cancela(struct wm_win* wins) {
  int k = bx_sel;
  if ((bx_modo == 2 || bx_modo == 3) && k >= 0 && k < bx_n) {
    bx[k].x = bx_sx;
    bx[k].y = bx_sy;
    bx[k].w = bx_sw;
    bx[k].h = bx_sh;
    if (bx_modo == 2) bx_leva(bx_sx, bx_sy, wins);   /* os dx/dy sao do inicio */
  }
  if (bx_modo == 3 && k >= 0 && k < bx_n) bx_aplica(k, wins, 1);
  bx_modo = 0;
  bx_sel = -1;
  bx_ip = -1;
}

/* Amplia a caixa para a tela (monitor) onde ela esta, ou a devolve ao lugar. */
static void bx_amplia(int k, struct wm_win* wins) {
  struct wmbox* b = &bx[k];
  bx_marca(k, wins);
  if (!b->max) {
    int x0, tw;
    gfx_tela_de(b->x + b->w / 2, &x0, &tw);
    b->rx = b->x;
    b->ry = b->y;
    b->rw = b->w;
    b->rh = b->h;
    b->x = x0;
    b->y = 0;
    b->w = tw;
    b->h = (int)gfx_h - c_bar_h;
    b->max = 1;
  } else {
    b->x = b->rx;
    b->y = b->ry;
    b->w = b->rw;
    b->h = b->rh;
    b->max = 0;
  }
  bx_aplica(k, wins, 1);
  bx_prende(k, wins);
  win_api_dirty = 1;
}

/* Minimiza: a caixa e as janelas dela somem; fica o numero ao lado da data. */
static void bx_esconde(int k, struct wm_win* wins) {
  struct bx_jan j;
  int i;
  bx[k].hid = 1;
  bx_sel = -1;
  for (i = 0; i < BX_JAN; i++) {
    if (bx_elo[i] != k + 1 || !bx_janela(i, wins, &j) || *j.min) continue;
    if (i < WM_MAX) mn_minimiza(i, -1, BX_MIN0 + bx[k].num);
    else mn_minimiza(-1, i - WM_MAX, BX_MIN0 + bx[k].num);
  }
  app_status_set("BOX minimizada: o numero ao lado da data traz de volta");
  win_api_dirty = 1;
}

/* Clique no numero da barra: a caixa volta, na frente, com as janelas que
 * sumiram com ela, na ordem em que estavam. */
static void bx_volta(int k, struct wm_win* wins) {
  struct bx_jan j;
  if (k < 0 || k >= bx_n || !wins) return;
  if (!av_ve(bx[k].av)) av_vai(bx[k].av);   /* ela esta noutra area */
  if (!bx[k].hid) {
    bx_frente(k, wins);
    return;
  }
  bx[k].hid = 0;
  bx_frente(k, wins);
  for (;;) {
    int i, m = -1, mz = 0;
    for (i = 0; i < BX_JAN; i++) {
      if (!bx_janela(i, wins, &j) || *j.min != BX_MIN0 + bx[k].num || *j.z > bx[k].z) continue;
      if (m < 0 || *j.z < mz) {
        m = i;
        mz = *j.z;
      }
    }
    if (m < 0) break;
    (void)bx_janela(m, wins, &j);
    if (m < WM_MAX) mn_restaura(m, -1, 1);
    else mn_restaura(-1, m - WM_MAX, 1);
    if (*j.z <= bx[k].z) break;   /* nao subiu: nao ficar em laco */
  }
  win_api_dirty = 1;
}

/* Desfaz a caixa: nenhuma janela fica ligada a ela, todas ficam onde estao, e
 * os atalhos dela (os .lnk, nao os originais) sao apagados. */
static void bx_apaga(int k) {
  struct bx_jan j;
  int i;
  if (k < 0 || k >= bx_n) return;
  for (i = 0; i < BX_JAN; i++) {
    if (bx_elo[i] == k + 1) bx_elo[i] = 0;
    else if (bx_elo[i] > k + 1) bx_elo[i]--;
    if (bx_janela(i, c_wins, &j) && *j.min == BX_MIN0 + bx[k].num) *j.min = 1;
  }
  for (i = 0; bx_ic && i < BX_IC_MAX; i++)
    if (bx_ic[i].num == bx[k].num) bx_ic_tira(i);
  bv_esquece(bx[k].num);
  for (i = k; i < bx_n - 1; i++) bx[i] = bx[i + 1];
  bx_n--;
  bx_sel = -1;
  bx_modo = 0;
  bx_ip = -1;
  app_status_set("BOX fechada: janelas soltas");
}

/* clique na caixa: vem para a frente; o titulo arrasta, o canto muda o tamanho
 * e os botoes fecham, ampliam e minimizam */
static int bx_clique(int x, int y, struct wm_win* wins) {
  int k, parte = BX_DENTRO;
  k = bx_hit(x, y, &parte);
  if (k < 0) return 0;
  if (parte == BX_FECHA) {
    bx_apaga(k);
    return 1;
  }
  bx_sel = k;
  bx_frente(k, wins);
  if (parte == BX_MENU) {
    bxm_abre(k);
    return 1;
  }
  if (parte == BX_ESCONDE) {
    bx_esconde(k, wins);
    return 1;
  }
  if (parte == BX_AMPLIA || (parte == BX_ABA && dbl_click(3000 + bx[k].num, x, y))) {
    bx_amplia(k, wins);
    return 1;
  }
  if (parte == BX_DENTRO) {
    int i = bx_ic_hit(k, x, y);
    if (i >= 0) {   /* atalho: abre ao soltar, ou anda se for arrastado */
      int px, py;
      bx_ic_lugar(k, &bx_ic[i], &px, &py);
      bx_modo = 4;
      bx_ip = i;
      bx_iarr = 0;
      bx_idx = x - px;
      bx_idy = y - py;
      return 1;
    }
  }
  if (bx[k].max) return 1;   /* ampliada: nao anda */
  bx_sx = bx[k].x;
  bx_sy = bx[k].y;
  bx_sw = bx[k].w;
  bx_sh = bx[k].h;
  if (parte == BX_ABA) {
    bx_modo = 2;
    bx_ox = x - bx[k].x;
    bx_oy = y - bx[k].y;
    bx_grupo(k, wins);
    app_status_set("BOX: arraste para mover");
  } else if (parte == BX_CANTO) {
    bx_modo = 3;
    bx_ax = bx[k].x;
    bx_ay = bx[k].y;
    bx_marca(k, wins);
    app_status_set("BOX: arraste para o tamanho");
  }
  return 1;
}

static void bx_novo(int mx, int my) {
  if (bx_n >= BX_MAX) {
    app_status_set("BOX: ja tem 8");
    return;
  }
  bx_modo = 1;
  bx_espera = 1;
  bx_ax = mx;
  bx_ay = my;
  bx_sel = -1;
  app_status_set("BOX: arraste o rato; Esc cancela");
}

/* o menor numero de BOX livre */
static int bx_livre(void) {
  int num = 0, i;
  do {
    num++;
    for (i = 0; i < bx_n && bx[i].num != num; i++) { }
  } while (i < bx_n && num < BX_MAX);
  return num;
}

static void bx_criar(int x0, int y0, int x1, int y1, int w, int h, int bar_h,
                     struct wm_win* wins) {
  struct wmbox b;
  if (x0 <= x1) {
    b.x = x0;
    b.w = x1 - x0;
  } else {
    b.x = x1;
    b.w = x0 - x1;
  }
  if (y0 <= y1) {
    b.y = y0;
    b.h = y1 - y0;
  } else {
    b.y = y1;
    b.h = y0 - y1;
  }
  bx_modo = 0;
  if (b.w < BX_MIN_W || b.h < BX_MIN_H) {
    app_status_set("BOX: pequena demais");
    return;
  }
  b.z = b.hid = b.max = 0;
  b.av = av_at;
  b.rx = b.ry = b.rw = b.rh = 0;
  bx_limite(&b, w, h, bar_h);
  if (bx_n >= BX_MAX) {
    app_status_set("BOX: ja tem 8");
    return;
  }
  b.num = bx_livre();
  b.nome[0] = 0;
  bx[bx_n] = b;
  bx_sel = bx_n;
  bx_n++;
  bx_frente(bx_sel, wins);
  app_status_set("BOX criada: o menu dela salva");
  serial_puts("[visual] BOX criada\n");
}

static void bx_apaga_sob(int x, int y) {
  int k, parte = BX_DENTRO;
  k = bx_hit(x, y, &parte);
  if (k < 0) {
    app_status_set("BOX: nenhuma aqui");
    return;
  }
  bx_apaga(k);
}

/* Janela i solta depois de arrastada, com o rato em (mx, my): com o centro numa
 * caixa passa a ser dela, e fica presa dentro; fora de todas, fica solta. Um
 * clique sem arrastar e a maximizada na tela nao mudam nada. */
static void bx_soltou(int i, int mx, int my, struct wm_win* wins) {
  struct bx_jan j;
  int k, mudou, dx = mx - bx_px, dy = my - bx_py;
  if (dx > -4 && dx < 4 && dy > -4 && dy < 4) return;
  if (!bx_janela(i, wins, &j) || j.cheia) return;
  k = bx_em(*j.x + j.w / 2, *j.y + j.h / 2);
  if (k >= 0 && bx_nao_cabe(k, &j)) k = -1;
  mudou = bx_elo[i] != k + 1;
  bx_elo[i] = (uint8_t)(k + 1);
  if (k < 0) return;
  bx_sel = k;
  bx_prende_uma(k, &j);
  if (mudou) bv_arrastou(k);
}

/* ---- a BOX como espaco de trabalho (comando BOX, docs/BOX.md) --------------
 * Um programa esta na BOX em que a janela dele esta, e com ele os programas e
 * comandos que ele roda. BOX ENTRA n liga so um programa (uma sessao do Claude
 * Code, que nao tem janela propria) a caixa n, esteja a janela onde estiver.
 *
 * Quem pede pela API (o Bash do Claude Code roda no Linux) manda os pids do
 * SODOS de quem pediu: o programa, o pai dele... (bashbox.c, SODOS_PIDS). Os
 * outros sao o programa que roda agora ou o Command em que a linha roda. */
#define BV_MAX 16
static struct {
  uint32_t pid;
  int num;   /* a caixa; 0 = BOX SAI: nenhuma, mesmo com a janela numa */
} bv_liga[BV_MAX];
static int bv_prox;
static const char* bv_quem;   /* "12,7": pedido da API; "" = sem os pids */

/* a caixa num foi fechada (0 = o WIN abriu: todas) */
static void bv_esquece(int num) {
  int i;
  for (i = 0; i < BV_MAX; i++)
    if (!num || bv_liga[i].num == num) bv_liga[i].pid = 0;
  bv_ent_zera(num);
}


static int bx_de_num(int num) {
  int k;
  if (num > BX_MAX && num <= BX_MAX + AV_N) {   /* uma area: a tela inteira */
    struct wmbox* b = &bx[k = num - 1];
    b->x = av_x2();   /* dois monitores: a area e so a tela da direita */
    b->y = -bx_th();
    b->w = (int)gfx_w - b->x;
    b->h = (int)gfx_h + bx_th();
    b->z = 0;
    b->max = 1;   /* nao adota janelas */
    b->num = num;
    b->av = k - BX_MAX;
    b->hid = b->av != av_at;
    return k;
  }
  for (k = 0; k < bx_n; k++)
    if (num > 0 && bx[k].num == num) return k;
  return -1;
}

/* a janela i e da caixa (ou da area) k */
static int bv_da(int k, int i) {
  return k < BX_MAX ? bx_elo[i] == k + 1 : *av_jan(i) == k - BX_MAX;
}

/* a caixa ou area num nao esta no monitor */
static int av_num_fora(int num) {
  int k = bx_de_num(num);
  return k >= 0 && !av_ve(bx[k].av);
}

static int bv_parente(uint32_t a, uint32_t b) {
  return a && b && (mod_chain_has(a, b) || mod_chain_has(b, a));
}

/* os pids de quem pede, do mais perto para o mais longe */
static int bv_pids(uint32_t* v, int max) {
  const char* s = bv_quem;
  int n = 0;
  if (!s) {
    v[0] = kt_in_thread() ? kt_cur_pid() : mod_current_pid();
    return v[0] ? 1 : 0;
  }
  while (*s && n < max) {
    uint32_t p = 0;
    while (*s >= '0' && *s <= '9') p = p * 10u + (uint32_t)(*s++ - '0');
    if (p) v[n++] = p;
    while (*s && (*s < '0' || *s > '9')) s++;
  }
  return n;
}

static int bv_do_command(const struct cmd_con* c) {
  int i;
  for (i = 0; c && c_wins && i < WM_MAX; i++)
    if (c_wins[i].used && c_wins[i].kind == WM_KIND_CMD &&
        c_wins[i].st == (struct app_state*)(void*)c && bx_elo[i])
      return bx[bx_elo[i] - 1].num;
  return 0;
}

/* a caixa da janela do programa pid (0 = nenhuma) */
static int bv_da_janela(uint32_t pid) {
  int i, r;
  for (i = 0; gwins && i < GUI_MAX; i++)
    if (gwins[i].open && bx_elo[WM_MAX + i] && bv_parente(pid, gwins[i].pid))
      return bx[bx_elo[WM_MAX + i] - 1].num;
  for (i = 0; gtasks && i < TASK_MAX; i++) {
    if (!gtasks[i].used || !bv_parente(pid, gtasks[i].cpu.pid)) continue;
    r = bv_do_command(gtasks[i].con);
    if (r) return r;
    if (c_wins && gtasks[i].run) {
      int w = (int)(gtasks[i].run - c_wins);
      if (w >= 0 && w < WM_MAX && bx_elo[w]) return bx[bx_elo[w] - 1].num;
    }
  }
  return 0;
}

/* httpd: de quem e o pedido da API que vai rodar. Devolve o de antes. */
const char* win_box_quem(const char* pids) {
  const char* antes = bv_quem;
  bv_quem = pids;
  return antes;
}

static int av_de_quem(const uint32_t* v, int n, const struct cmd_con* c);
/* A BOX de quem pede agora (o numero dela; AV_NUM(a) = a area a); 0 = nenhuma. */
int win_box_minha(void) {
  uint32_t v[8];
  int n, i, j, r;
  if (!c_wins) return 0;
  for (i = 0; i < bx_n; i++)
    if (!bx[i].hid) bx_adota(i, c_wins);
  n = bv_pids(v, 8);
  for (i = 0; i < n; i++)
    for (j = 0; j < BV_MAX; j++)
      if (bv_liga[j].pid == v[i]) return bx_de_num(bv_liga[j].num) < 0 ? 0 : bv_liga[j].num;
  for (i = 0; i < n; i++)
    if ((r = bv_da_janela(v[i])) != 0) return r;
  if (!n && !bv_quem && (r = bv_do_command(cons_cap)) != 0) return r;
  /* a janela dele esta numa area que o monitor nao mostra: a tela dele e ela */
  return av_de_quem(v, n, !n && !bv_quem ? cons_cap : 0);
}

/* O usuario arrastou uma janela para a caixa k: desfaz o BOX SAI dos programas
 * dela (senao o SAI valia para sempre e arrastar nao tinha efeito). */
static void bv_arrastou(int k) {
  int j;
  for (j = 0; j < BV_MAX; j++)
    if (bv_liga[j].pid && !bv_liga[j].num && bv_da_janela(bv_liga[j].pid) == bx[k].num)
      bv_liga[j].pid = 0;
}

/* BOX ENTRA num / BOX SAI (0) / BOX AUTO (-1: a da janela, sem ENTRA nem SAI).
 * 0 ok; -1 nao ha essa caixa; -2 quem pede nao e um programa (o prompt). */
int win_box_entra(int num) {
  uint32_t v[8];
  int j;
  if (num > 0 && bx_de_num(num) < 0) return -1;
  if (bv_pids(v, 8) < 1) return -2;
  for (j = 0; j < BV_MAX && bv_liga[j].pid != v[0]; j++) { }
  if (j < BV_MAX) bv_liga[j].pid = 0;
  /* sair sem estar em nenhuma so desfaz o ENTRA: o automatico volta a valer */
  if (num < 0 || (num == 0 && !win_box_minha())) return 0;
  if (j == BV_MAX)
    for (j = 0; j < BV_MAX && bv_liga[j].pid; j++) { }
  if (j == BV_MAX) /* sem vaga: a de um programa que ja fechou */
    for (j = 0; j < BV_MAX && mod_pid_vivo(bv_liga[j].pid); j++) { }
  if (j == BV_MAX) j = bv_prox++ % BV_MAX;
  bv_liga[j].pid = v[0];
  bv_liga[j].num = num;
  return 0;
}

/* a parte da caixa abaixo do titulo: a "tela" dela */
static void bv_tela(int k, int* x, int* y, int* w, int* h) {
  *x = bx[k].x;
  *y = bx[k].y + bx_th();
  *w = bx[k].w;
  *h = bx[k].h - bx_th();
  if (*x < 0) { *w += *x; *x = 0; }
  if (*y < 0) { *h += *y; *y = 0; }
  if (*x + *w > (int)gfx_w) *w = (int)gfx_w - *x;
  if (*y + *h > (int)gfx_h) *h = (int)gfx_h - *y;
}

struct bv_txt {
  char* d;
  int n, max;
};
static void bv_s(struct bv_txt* t, const char* s) {
  while (*s && t->n < t->max - 1) t->d[t->n++] = *s++;
  t->d[t->n] = 0;
}
static void bv_n(struct bv_txt* t, int v) {
  char num[16];
  num[bx_num(num, v)] = 0;
  bv_s(t, num);
}
/* nome de arquivo ou de janela: sem caracteres de controle */
static void bv_nome(struct bv_txt* t, const char* s) {
  for (; *s && t->n < t->max - 1; s++)
    t->d[t->n++] = (unsigned char)*s < 32 ? ' ' : *s;
  t->d[t->n] = 0;
}

static void bv_arquivos(struct bv_txt* t, int k) {
  int i, n = 0;
  for (i = 0; bx_ic && i < BX_IC_MAX; i++) {
    if (bx_ic[i].num != bx[k].num) continue;
    bv_s(t, "  ");
    bv_nome(t, bx_ic[i].it.path);
    bv_s(t, bx_ic[i].it.dir ? "\\\n" : "\n");
    n++;
  }
  if (!n) bv_s(t, "  (nenhum)\n");
}

/* ---- etapa 2: o que nasce na BOX, e o teclado e o mouse dela (docs/BOX.md) --
 * Um programa aberto de dentro de uma BOX nasce nela. O que a IA abre ou clica
 * (quieto) nao tira o foco do usuario: as janelas sobem so entre as da caixa.
 *
 * TECLA e MOUSE de quem esta numa BOX nao passam pelo teclado e pelo mouse de
 * verdade: vao para uma fila (bv_q), e o laco do WIN entrega cada evento direto
 * na fila da janela (bv_bomba). gui_focus, c_focus e sys_mx/sys_my sao do
 * usuario e ficam como estao. Cada BOX tem a sua janela do teclado (jan) e a
 * sua seta, laranja. */
#define BV_Q 1024
struct bv_ev {
  uint8_t num, tipo;   /* a BOX; 0 = tecla, 1 = rato */
  uint8_t mods, ch;    /* tecla: 1 Shift 2 Ctrl 4 Alt, letra. rato: mods = botoes */
  uint16_t sc;         /* scancode (0x100 = com E0); 0 = so a letra */
  int16_t x, y;        /* rato, contados do canto da tela da BOX */
};
static struct bv_ev bv_q[BV_Q];
static uint32_t bv_qh, bv_qt;
static uint32_t bv_tmo;   /* desde quando a janela esta com a fila cheia */

static struct bv_ent {
  int usado;             /* a seta ja tem lugar */
  int jan;               /* janela do teclado + 1 (0 = a da frente) */
  int x, y, btn;         /* a seta: o que ja foi entregue */
  int lx, ly, lb;        /* ... e o ultimo pedido posto na fila */
  int cap, capb;         /* janela + 1 com o botao apertado, e qual botao */
  int arr, ox, oy;       /* arrastando a janela cap pelo titulo */
  int ic;                /* atalho + 1 apertado */
  int vis;               /* a seta aparece */
  int rato;              /* o mouse do usuario esta na caixa: ela espera */
  uint32_t t;            /* ultimo uso */
  uint32_t dono[4];      /* pids de quem pediu: a janela dele nao e alvo */
  int nd;
} bv_e[BX_MAX + 1 + AV_N];
#define BV_SETA_MS 30000u

static void bv_ent_zera(int num) {
  int i;
  for (i = 0; i <= BX_MAX + AV_N; i++)
    if (!num || i == num) gui_zero(&bv_e[i], (uint32_t)sizeof(bv_e[i]));
  if (!num) bv_qt = bv_qh;
}

static int* bv_pz(int i) {   /* o z da janela i, ou 0 se a vaga esta vazia */
  if (i < WM_MAX) return c_wins && c_wins[i].used ? &c_wins[i].z : 0;
  return gwins && gwins[i - WM_MAX].open ? &gwins[i - WM_MAX].z : 0;
}

/* Poe a janela i por cima das outras da caixa k, sem passar as de fora que
 * estao na frente da caixa (as do usuario). nova: i acabou de nascer, com o z
 * mais alto de todos. */
static void bv_sobe(int k, int i, int nova) {
  int a, ref = bx[k].z, *z, *zi = bv_pz(i);
  if (!zi) return;
  for (a = 0; a < BX_JAN; a++)
    if (a != i && bv_da(k, a) && (z = bv_pz(a)) != 0 && *z > ref) ref = *z;
  if (!nova && *zi > ref) return;
  for (a = 0; a < BX_JAN; a++)
    if (a != i && (z = bv_pz(a)) != 0 && *z > ref) ++*z;
  for (a = 0; a < bx_n; a++)
    if (bx[a].z > ref) bx[a].z++;
  *zi = ref + 1;
  zseq++;
  win_api_dirty = 1;
}

/* Tamanho e lugar de uma janela nova (h com o titulo th) dentro da BOX. */
static void bv_lugar(int i, int num, int th, int* x, int* y, int* w, int* h) {
  int k = bx_de_num(num), ax, ay, aw, ah, a, n = 0;
  if (k < 0 || k >= BX_MAX) return;   /* numa area: o lugar de sempre */
  bx_area(i, k, &ax, &ay, &aw, &ah);
  for (a = 0; a < BX_JAN; a++)
    if (a != i && bx_elo[a] == k + 1 && bv_pz(a)) n++;
  n %= 6;
  if (*w > aw * 9 / 10) *w = aw * 9 / 10;
  if (*h > ah * 9 / 10) *h = ah * 9 / 10;
  if (*w < 160) *w = 160;
  if (*h < th + 48) *h = th + 48;
  *x = ax + 12 + n * 28;
  *y = ay + 8 + n * 28;
  if (*x + *w > ax + aw) *x = ax + aw - *w;
  if (*y + *h > ay + ah) *y = ay + ah - *h;
  if (*x < ax) *x = ax;
  if (*y < ay) *y = ay;
}

/* A janela i acabou de nascer: fica na BOX num (0 = em nenhuma; a vaga podia
 * ter sido de outra). */
static void bv_poe(int i, int num, int quieto) {
  int k = bx_de_num(num), oc;
  if (i < 0 || i >= BX_JAN) return;
  bx_elo[i] = 0;
  *av_jan(i) = (uint8_t)av_at;
  if (k < 0) return;
  if (k < BX_MAX) bx_elo[i] = (uint8_t)(k + 1);
  *av_jan(i) = (uint8_t)bx[k].av;
  if (i < WM_MAX) {
    struct wm_win* w = &c_wins[i];
    bv_lugar(i, num, c_title_h, &w->x, &w->y, &w->w, &w->h);
  }
  oc = k < BX_MAX && (bx[k].hid & 1) ? BX_MIN0 + num : !av_ve(bx[k].av) ? AV_MIN0 : 0;
  if (oc && i < WM_MAX) c_wins[i].min = oc;
  else if (oc) gwins[i - WM_MAX].min = oc;
  if (quieto) {
    bv_sobe(k, i, 1);
    if (i < WM_MAX || !gwins[i - WM_MAX].panel) bv_e[num].jan = i + 1;
  }
  win_api_dirty = 1;
}

static int bv_tem_janela(uint32_t pid) {
  int i;
  for (i = 0; pid && gwins && i < GUI_MAX; i++)
    if (gwins[i].open && gwins[i].pid == pid) return 1;
  return 0;
}

/* O pedido de abertura nao veio do usuario: e da API (o Claude), do teclado ou
 * do mouse da BOX, ou de um programa em que o usuario nao esta. */
static int bv_pedido_quieto(void) {
  uint32_t v[8];
  if (bv_quieto || bv_quem) return 1;
  if (bv_pids(v, 8) < 1 || !bv_tem_janela(v[0])) return 0;
  return !(gui_focus >= 0 && gui_focus < GUI_MAX && bv_parente(v[0], gwins[gui_focus].pid));
}

static int av_do_prog(uint32_t pid, int ti, int so_dele);
/* A BOX (ou area) em que nasce a janela que a tarefa ti abre agora; 0 = nenhuma. */
static int bv_nova(int ti, int* quieto) {
  uint32_t pid = mod_current_pid();
  int r = 0, i;
  *quieto = 0;
  if (!c_wins || !gtasks || ti < 0 || ti >= TASK_MAX) return 0;
  r = bv_tar[ti] & 15;
  *quieto = (bv_tar[ti] & 0x80) != 0;
  if (!r) r = bv_do_command(gtasks[ti].con);
  /* outra janela do programa, ou a do programa que o abriu */
  for (i = 0; !r && gwins && i < GUI_MAX; i++)
    if (gwins[i].open && bx_elo[WM_MAX + i] && mod_chain_has(pid, gwins[i].pid))
      r = bx[bx_elo[WM_MAX + i] - 1].num;
  /* a area em que o programa (ou quem o abriu) ja tem janela */
  if (!r || r > BX_MAX) {
    i = av_do_prog(pid, ti, r != 0);
    if (i && (r || i - 1 != av_at)) r = AV_NUM(i - 1);
  }
  if (bx_de_num(r) < 0) return 0;
  /* O usuario esta no programa: a janela nova ganha o foco, como sempre. Esta em
   * outro, e o programa ja tinha janela: e a IA que mexe nele, sem tirar o foco. */
  if (gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) {
    if (gwins[gui_focus].pid == pid) *quieto = 0;
    else if (bv_tem_janela(pid)) *quieto = 1;
  }
  if (av_num_fora(r)) *quieto = 1;   /* noutra area: o foco fica com o usuario */
  return r;
}

/* Em volta de abrir um programa ou arquivo a pedido de quem esta na BOX num:
 * o que abrir nasce nela. quieto: o foco volta para onde estava. */
static struct {
  uint8_t antes[WM_MAX];
  int gf, f, jan;
} bv_ab;

static void bv_abre(int num, int quieto) {
  int i;
  bv_nasce = 0;
  if (!c_wins || bx_de_num(num) < 0) return;
  for (i = 0; i < WM_MAX; i++) bv_ab.antes[i] = c_wins[i].used != 0;
  bv_ab.gf = gui_focus;
  bv_ab.f = c_focus ? *c_focus : -1;
  bv_ab.jan = bv_e[num].jan;
  bv_nasce = num;
  bv_quieto = quieto || av_num_fora(num);
}

static void bv_abriu(void) {
  int i, num = bv_nasce, q = bv_quieto, jp = bv_e[num].jan;
  bv_nasce = 0;
  bv_quieto = 0;
  if (!num || !c_wins) return;
  for (i = 0; i < WM_MAX; i++)
    if (c_wins[i].used && !bv_ab.antes[i]) bv_poe(i, num, q);
  if (!q) return;
  if (jp > WM_MAX && jp != bv_ab.jan) {
    /* o programa ja abriu a janela dele: ela, e nao o Command, fica na frente */
    bv_e[num].jan = jp;
    if (bx_de_num(num) >= 0) bv_sobe(bx_de_num(num), jp - 1, 1);
  }
  gui_stole = 0;
  if (bv_ab.gf >= 0 && gwins && gwins[bv_ab.gf].open && !gwins[bv_ab.gf].min) {
    gui_focus = bv_ab.gf;
    if (c_focus) *c_focus = -1;
  } else if (bv_ab.f >= 0 && bv_ab.f < WM_MAX && c_wins[bv_ab.f].used && !c_wins[bv_ab.f].min) {
    gui_focus = -1;
    if (c_focus) *c_focus = bv_ab.f;
  }
  win_api_dirty = 1;
}

/* a janela i da BOX recebe teclas e cliques? (a minimizada junto com a BOX sim) */
static int bv_usavel(int k, int i) {
  struct bx_jan j;
  if (!bv_da(k, i) || !bx_janela(i, c_wins, &j)) return 0;
  return !*j.min || *j.min == AV_MIN0 || *j.min == BX_MIN0 + bx[k].num;
}

/* A janela que recebe o teclado da BOX: a ultima clicada por ela, ou a da
 * frente que nao e de quem pede. Com um dialogo aberto por cima, ele. -1 = nao ha. */
static int bv_alvo(int k) {
  struct bv_ent* e = &bv_e[bx[k].num];
  int i, a = e->jan - 1, m = -1, *z;
  if (a < 0 || a >= BX_JAN || !bv_usavel(k, a)) {
    a = -1;
    for (i = 0; i < BX_JAN; i++) {
      int q, meu = 0;
      if (!bv_usavel(k, i)) continue;
      for (q = 0; i >= WM_MAX && q < e->nd; q++)
        if (bv_parente(e->dono[q], gwins[i - WM_MAX].pid)) meu = 1;
      if (meu || !(z = bv_pz(i)) || (a >= 0 && *z < m)) continue;
      a = i;
      m = *z;
    }
  }
  if (a < WM_MAX) return a;
  m = -1;
  for (i = 0; gui_owner && i < GUI_MAX; i++) {
    int t = gui_owner[i] - 1;
    if (!gwins[i].open || !(gwins[i].estilo & GUI_EST_MODELO) || t < 0 || t >= TASK_MAX) continue;
    if (!gtasks[t].used || gtasks[t].gid != a - WM_MAX || i == a - WM_MAX) continue;
    if (m < 0 || gwins[i].z > gwins[m].z) m = i;
  }
  return m >= 0 ? WM_MAX + m : a;
}

static void bv_nome_jan(int a, char* d, int max) {
  wm_copy_str(d, max, a < WM_MAX ? c_wins[a].title : gwins[a - WM_MAX].title);
}

/* ---- a fila ---- */
static int bv_cabe(int n) { return (uint32_t)n <= BV_Q - (bv_qh - bv_qt); }

static void bv_por(const struct bv_ev* e) {
  bv_q[bv_qh % BV_Q] = *e;
  bv_qh++;
}

/* TECLA de quem esta na BOX num. nome: o titulo da janela que vai receber.
 * 0 ok; -1 nao ha essa caixa; -2 nao ha janela nela; -3 fila cheia. */
int win_box_tecla(int num, const struct win_box_key* v, int n, char* nome, int max) {
  int k = bx_de_num(num), a, i;
  struct bv_ev e;
  if (!c_wins || k < 0) return -1;
  if (!bx[k].hid) bx_adota(k, c_wins);
  bv_e[num].nd = bv_pids(bv_e[num].dono, 4);
  a = bv_alvo(k);
  if (a < 0) return -2;
  bv_nome_jan(a, nome, max);
  if (!bv_cabe(n)) return -3;
  e.num = (uint8_t)num;
  e.tipo = 0;
  e.x = e.y = 0;
  for (i = 0; i < n; i++) {
    e.mods = v[i].mods;
    e.ch = v[i].ch;
    e.sc = v[i].sc;
    bv_por(&e);
  }
  win_api_dirty = 1;
  return 0;
}

/* MOUSE de quem esta na BOX num: como o mouse_api_seq, com x y contados do
 * canto dela. Sem move, vale o ultimo lugar, que volta em x, y. 0 ok; -1 nao ha
 * essa caixa; -3 fila cheia; -4 fora dela. */
int win_box_mouse(int num, int* x, int* y, int move, const uint8_t* btn, int n) {
  int k = bx_de_num(num), i, qt = n > 0 ? n : (move ? 1 : 0), tx, ty, tw, th;
  struct bv_ent* b;
  struct bv_ev e;
  if (!c_wins || k < 0) return -1;
  bv_tela(k, &tx, &ty, &tw, &th);
  b = &bv_e[num];
  if (!b->usado) {
    b->usado = 1;
    b->lx = b->x = tw / 2;
    b->ly = b->y = th / 2;
  }
  if (move && (*x < 0 || *y < 0 || *x >= tw || *y >= th)) return -4;
  if (!bv_cabe(qt)) return -3;
  if (move) {
    b->lx = *x;
    b->ly = *y;
  }
  *x = b->lx;
  *y = b->ly;
  if (!qt) return 0;
  b->vis = 1;   /* ja: a entrega espera se a janela estiver ocupada */
  b->t = (uint32_t)irq_ticks();
  if (!bx[k].hid) bx_adota(k, c_wins);
  b->nd = bv_pids(b->dono, 4);
  e.num = (uint8_t)num;
  e.tipo = 1;
  e.ch = 0;
  e.sc = 0;
  e.x = (int16_t)b->lx;
  e.y = (int16_t)b->ly;
  for (i = 0; i < qt; i++) {
    if (n > 0) b->lb = btn[i];
    e.mods = (uint8_t)b->lb;
    bv_por(&e);
  }
  win_api_dirty = 1;
  return 0;
}

/* ---- entrega ---- */

/* letra do evento: as teclas com nome ({ENTER}, {TAB}...) vem so com o codigo */
static int bv_letra(const struct bv_ev* e) {
  if (e->ch) return e->ch;
  switch (e->sc) {
    case 0x01: return 27;
    case 0x0E: return '\b';
    case 0x0F: return '\t';
    case 0x1C: return '\n';
    case 0x39: return ' ';
  }
  return 0;
}

static int bv_fn(const struct bv_ev* e) {   /* F1..F12 = 0..11; -1 nao e */
  if (e->sc >= 0x3B && e->sc <= 0x44) return e->sc - 0x3B;
  return e->sc == 0x57 || e->sc == 0x58 ? 10 + (e->sc - 0x57) : -1;
}

/* Como o laco do WIN traduz a tecla para uma janela de programa (GUI_EV_KEY). */
static int bv_gui_tecla(const struct bv_ev* e, int* mods) {
  int c, fn = bv_fn(e);
  *mods = e->mods & 7;
  if ((e->sc & 0x100) && e->sc != 0x11C) return gui_key_ext((uint8_t)e->sc);
  *mods = e->mods & 3;
  if (fn >= 0) return 0x111 + fn;
  c = bv_letra(e);
  *mods = 0;
  if (c == 27) return 27;
  if (c == '\n' || c == '\r') c = (e->mods & 2) ? '\n' : '\r';
  if ((c == '\r' || c == '\t' || c == '\b') && (e->mods & 1)) *mods = 1;
  if (e->mods & 2) {
    int l = c | 0x20;
    if (l >= 'a' && l <= 'z') {
      *mods = e->mods & 3;
      c = l - 'a' + 1;
      if (l == 'h' || l == 'i' || l == 'j' || l == 'm') c = 0x140 + c;
    }
  }
  return c;
}

/* Ctrl+V numa janela de programa que nao trata a area de transferencia: como
 * o gui_paste_start, mas sem depender do foco do usuario. */
static char* bv_cola;   /* CLIP_MAX (kmalloc) */
static int bv_cola_n, bv_cola_i, bv_cola_jan;
static uint32_t bv_cola_t;   /* quando andou pela ultima vez */

static void bv_cola_comeca(int g) {
  int n, k, m = 0;
  if (!bv_cola) bv_cola = (char*)kmalloc(CLIP_MAX);
  if (!bv_cola) return;
  n = clip_get(bv_cola, CLIP_MAX);
  while (n > 0 && (bv_cola[n - 1] == '\n' || bv_cola[n - 1] == '\r')) n--;
  for (k = 0; k < n; k++) {
    unsigned char c = (unsigned char)bv_cola[k];
    if (c == '\n' || c == '\t') c = ' ';
    if (c >= 32 && c != 127) bv_cola[m++] = (char)c;
  }
  bv_cola_n = m;
  bv_cola_i = 0;
  bv_cola_jan = g;
  bv_cola_t = (uint32_t)irq_ticks();
}

/* 1 = ainda ha o que colar */
static int bv_cola_anda(void) {
  struct gui_win* g;
  if (bv_cola_i >= bv_cola_n) return 0;
  g = &gwins[bv_cola_jan];
  if (!g->open || (uint32_t)irq_ticks() - bv_cola_t > 5000u) {   /* fechou ou travou */
    bv_cola_n = bv_cola_i = 0;
    return 0;
  }
  if (g->qn < GUI_Q - 8) bv_cola_t = (uint32_t)irq_ticks();
  while (bv_cola_i < bv_cola_n && g->qn < GUI_Q - 8)
    gq_push(g, GUI_EV_KEY, 0, 0, (unsigned char)bv_cola[bv_cola_i++]);
  win_api_dirty = 1;
  return bv_cola_i < bv_cola_n;
}

/* Fecha a janela do WIN i, como o X do titulo. */
static void bv_fecha(int i) {
  if (c_wins[i].kind == WM_KIND_NOTE && note_dirty) note_save();
  task_forget_win(&c_wins[i]);
  if (c_wins[i].st) {
    kfree(c_wins[i].st);
    c_wins[i].st = 0;
  }
  if (app_win == &c_wins[i]) app_win = 0;
  c_wins[i].used = 0;
  bx_elo[i] = 0;
  if (c_focus && *c_focus == i) {
    *c_focus = -1;
    mn_focus_top();
  }
  win_api_dirty = 1;
}

/* Tecla para um Command. 0 = a fila do programa dele esta cheia. */
static int bv_cmd_tecla(int i, const struct bv_ev* e) {
  struct wm_win* w = &c_wins[i];
  struct cmd_con* cc = (struct cmd_con*)w->st;
  int c = bv_letra(e), ext = (e->sc & 0x100) && e->sc != 0x11C, l = c | 0x20;
  uint8_t sc = (uint8_t)e->sc;
  if (!cc) return 1;
  if (cc->tty) {
    if (cc->tty->kn >= TTY_KQ - 2) return 0;
    if (ext) c = tty_key_of(sc, 1, 0);
    else if (bv_fn(e) >= 0) c = KEY_F(bv_fn(e) + 1);
    else if ((e->mods & 2) && l >= 'a' && l <= 'z') c = l - 'a' + 1;
    tty_push(cc->tty, c);
    return 1;
  }
  if (ext) {
    if (sc == 0x48) cmd_hist(w, 1);
    else if (sc == 0x50) cmd_hist(w, -1);
    else if (sc == 0x53) (void)cmd_key(w, 0x7f);
    else if (sc == 0x49) cmd_scroll(cc, -10);
    else if (sc == 0x51) cmd_scroll(cc, 10);
    else if (sc == 0x4B || sc == 0x4D || sc == 0x47 || sc == 0x4F)
      cmd_move(cc, sc, e->mods & 1);
    return 1;
  }
  if (bv_fn(e) >= 0) return 1;
  if (c == 27) {
    cmd_set_input(cc, "");
    return 1;
  }
  if ((e->mods & 2) && l >= 'a' && l <= 'z') {
    if (l == 'c') cmd_clip_copy(cc);
    if (l == 'v') cmd_paste(cc);
    return 1;
  }
  if (c && cmd_key(w, (char)c)) bv_fecha(i);   /* EXIT */
  return 1;
}

/* Tecla para o Bloco de notas do WIN. */
static void bv_nota_tecla(int i, const struct bv_ev* e) {
  struct wm_win* w = &c_wins[i];
  int c = bv_letra(e), top = c_title_h + note_menubar_h(bx_ic_ch());
  uint8_t sc = (uint8_t)e->sc;
  if (note_missing) {
    note_buf[0] = 0;
    note_len = note_caret = 0;
    note_anc = -1;
    note_missing = 0;
  }
  if ((e->sc & 0x100) && e->sc != 0x11C) {
    if (sc == 0x53) {
      if (!note_del_sel() && note_caret < note_len) {
        note_anc = note_caret + 1;
        note_del_sel();
      }
    } else if (sc == 0x4B || sc == 0x4D || sc == 0x48 || sc == 0x50 || sc == 0x47 || sc == 0x4F) {
      note_move(w, c_scale, sc, e->mods & 1);
    }
  } else if (e->sc == SCANCODE_F2) {
    note_save();
    note_set_title(w);
  } else if (c == '\b') {
    if (!note_del_sel() && note_caret > 0) {
      note_anc = note_caret - 1;
      note_del_sel();
    }
  } else if (c && c != 27 && !(e->mods & 6)) {
    char ch = (char)(c == '\r' ? '\n' : c);
    note_del_sel();
    note_insert(&ch, 1);
  }
  note_follow_caret(w, top, c_scale);
}

/* 1 = entregue (ou sem quem receba); 0 = a janela ainda nao leu as de antes */
static int bv_da_tecla(int k, const struct bv_ev* e) {
  int a = bv_alvo(k);
  if (a < 0) return 1;
  if (a >= WM_MAX) {
    struct gui_win* g = &gwins[a - WM_MAX];
    int mods, t;
    if (g->qn > GUI_Q - 16) return 0;
    if (g->raw == 1) {   /* entrada crua: apertar e soltar, com os modificadores */
      static const uint8_t mk[3] = {0x2A, 0x1D, 0x38};
      int i;
      for (i = 0; i < 3; i++)
        if (e->mods & (1 << i)) gq_push(g, GUI_EV_SCAN, 0, 0, mk[i]);
      for (i = 0; i < 2 && (e->sc & 0x7F); i++) {
        if (e->sc & 0x100) gq_push(g, GUI_EV_SCAN, 0, 0, 0xE0);
        gq_push(g, GUI_EV_SCAN, 0, 0, (e->sc & 0x7F) | (i ? 0x80 : 0));
      }
      for (i = 2; i >= 0; i--)
        if (e->mods & (1 << i)) gq_push(g, GUI_EV_SCAN, 0, 0, mk[i] | 0x80);
      return 1;
    }
    if (e->sc == 0x3E && (e->mods & 4)) {   /* Alt+F4 */
      gq_push(g, GUI_EV_CLOSE, 0, 0, 0);
      return 1;
    }
    if ((e->mods & 2) && (e->ch | 0x20) == 'v' && !g->clip) {
      bv_cola_comeca(a - WM_MAX);
      return 1;
    }
    t = bv_gui_tecla(e, &mods);
    if (t) gq_push(g, GUI_EV_KEY, mods, 0, t);
    return 1;
  }
  if (c_wins[a].kind == WM_KIND_CMD) return bv_cmd_tecla(a, e);
  if (c_wins[a].kind == WM_KIND_NOTE) bv_nota_tecla(a, e);
  return 1;
}

/* a janela (ou o painel de menu) da BOX no ponto da tela; -1 = nenhuma */
static int bv_no_ponto(int k, int x, int y) {
  int i, best = -1, bz = -1, oc = BX_MIN0 + bx[k].num;
  for (i = 0; i < WM_MAX; i++) {
    struct wm_win* w = &c_wins[i];
    if (!w->used || !bv_da(k, i) || (w->min && w->min != oc && w->min != AV_MIN0) || run_hidden(w))
      continue;
    if (w->z < bz || !wm_pt(x, y, w->x, w->y, w->w, w->h)) continue;
    bz = w->z;
    best = i;
  }
  for (i = 0; gwins && i < GUI_MAX; i++) {
    struct gui_win* g = &gwins[i];
    if (!g->open || !bv_da(k, WM_MAX + i) || (g->min && g->min != oc && g->min != AV_MIN0)) continue;
    if (g->z < bz || !gw_pega(g, x, y)) continue;
    bz = g->z;
    best = WM_MAX + i;
  }
  return best;
}

/* botao esquerdo apertado na janela a */
static void bv_aperta(int k, struct bv_ent* b, int a, int x, int y) {
  struct bx_jan j;
  int s, th, jx, jy, jw;
  if (a >= WM_MAX && gwins[a - WM_MAX].panel) {
    struct gui_win* g = &gwins[a - WM_MAX];
    gq_push(g, GUI_EV_DOWN, x - g->ox, y - g->oy, 1);
    b->cap = a + 1;
    b->capb = 1;
    return;
  }
  if (!bx_janela(a, c_wins, &j)) return;
  b->jan = a + 1;
  bv_sobe(k, a, 0);
  if ((s = bv_alvo(k)) != a) bv_sobe(k, s, 0);   /* o dialogo dela continua por cima */
  jx = *j.x;
  jy = *j.y;
  jw = j.w;
  th = a < WM_MAX ? c_title_h : gwins[a - WM_MAX].title_h;
  s = th - 4;
  if (y >= jy + th) {   /* dentro */
    if (a >= WM_MAX) {
      gq_push(&gwins[a - WM_MAX], GUI_EV_DOWN, x - jx, y - jy - th, 1);
      b->cap = a + 1;
      b->capb = 1;
    }
    return;
  }
  if (wm_pt(x, y, jx + jw - s - TB_PAD, jy + 2, s, s)) {   /* X */
    if (a >= WM_MAX) gq_push(&gwins[a - WM_MAX], GUI_EV_CLOSE, 0, 0, 0);
    else bv_fecha(a);
    return;
  }
  if (a >= WM_MAX) {
    struct gui_win* g = &gwins[a - WM_MAX];
    if (gw_btn_x(g, 1) >= 0 && wm_pt(x, y, gw_btn_x(g, 1), jy + 2, s, s)) {
      gw_toggle_max(g);   /* na BOX: ocupa a caixa, e de volta */
      return;
    }
  } else if (wm_pt(x, y, jx + jw - 2 * s - TB_PAD - 4, jy + 2, s, s)) {
    wm_toggle_max(&c_wins[a], c_scale);
    return;
  }
  b->cap = a + 1;   /* o titulo arrasta */
  b->capb = 1;
  b->arr = 1;
  b->ox = x - jx;
  b->oy = y - jy;
}

/* 1 = entregue; 0 = a janela ainda nao leu os eventos de antes */
static int bv_da_rato(int k, const struct bv_ev* e) {
  struct bv_ent* b = &bv_e[bx[k].num];
  struct bx_jan j;
  struct gui_win* g = 0;
  int tx, ty, tw, th, x, y, a, i, rx, ry, ant = b->btn, agora = e->mods;
  int desce = agora & ~ant, sobe = ant & ~agora;
  bv_tela(k, &tx, &ty, &tw, &th);
  x = tx + e->x;
  y = ty + e->y;
  if (b->cap && (!bv_da(k, b->cap - 1) || !bv_pz(b->cap - 1))) b->cap = b->arr = 0;
  a = b->cap ? b->cap - 1 : bv_no_ponto(k, x, y);
  if (a >= WM_MAX) g = &gwins[a - WM_MAX];
  if (g && g->qn > GUI_Q - 8) return 0;
  b->x = e->x;
  b->y = e->y;
  b->btn = agora;
  b->t = (uint32_t)irq_ticks();
  b->vis = 1;
  rx = g ? x - g->ox : 0;
  ry = g ? y - g->oy - g->title_h : 0;
  if (b->arr) {   /* arrastando pelo titulo: nao sai da caixa */
    if (bx_janela(a, c_wins, &j)) {
      *j.x = x - b->ox;
      *j.y = y - b->oy;
      bx_prende_uma(k, &j);
    }
    if (sobe & 1) b->cap = b->arr = 0;
    return 1;
  }
  if (g && g->raw && (b->cap || (rx >= 0 && ry >= 0 && rx < g->cw && ry < g->ch)))
    gq_push_move(g, rx, ry, agora & 7);
  if (b->cap) {
    if (sobe & b->capb) {
      if (g) gq_push(g, GUI_EV_UP, rx, ry, b->capb);
      b->cap = 0;
    } else if (g && b->capb == 1) {
      gq_push(g, GUI_EV_DRAG, rx, ry, 1);
    }
    return 1;
  }
  if (b->ic) {   /* atalho: abre ao soltar em cima dele */
    if (sobe & 1) {
      i = b->ic - 1;
      b->ic = 0;
      if (bx_ic_hit(k, x, y) == i) {
        bv_abre(bx[k].num, 1);
        bx_ic_abre(i, c_wins, c_focus, c_big);
        bv_abriu();
      }
    }
    return 1;
  }
  if (desce) {   /* clique fora de um painel de menu da BOX: ele fecha */
    for (i = 0; gwins && i < GUI_MAX; i++) {
      struct gui_win* m = &gwins[i];
      if (!m->open || !m->menu || !bv_da(k, WM_MAX + i) || WM_MAX + i == a) continue;
      m->menu = 0;
      gq_push(m, GUI_EV_FORA, 0, 0, 0);
    }
  }
  if (desce & 1) {
    if (a >= 0) bv_aperta(k, b, a, x, y);
    else if ((i = bx_ic_hit(k, x, y)) >= 0) b->ic = i + 1;
  } else if ((desce & 2) && g && rx >= 0 && ry >= 0 && rx < g->cw && ry < g->ch) {
    if (!g->panel) {
      b->jan = a + 1;
      bv_sobe(k, a, 0);
    }
    gq_push(g, GUI_EV_DOWN, rx, ry, 2);
    b->cap = a + 1;
    b->capb = 2;
  }
  return 1;
}

/* A seta da BOX sai enquanto o mouse do usuario esta na caixa (sem uma janela
 * de fora na frente) e volta, no lugar dela, quando ele sai. */
static void bv_rato(void) {
  int k, x = (int)sys_mx, y = (int)sys_my, hk = HIT_NONE, a = z_top(c_wins, x, y, &hk);
  int em = bx_em(x, y);
  for (k = 0; k < bx_n; k++) {
    struct bv_ent* b = &bv_e[bx[k].num];
    int d = k == em;
    if (hk == HIT_WM && bx_elo[a] != k + 1) d = 0;
    if (hk == HIT_GUI && bx_elo[WM_MAX + a] != k + 1) d = 0;
    if (d == b->rato) continue;
    b->rato = d;
    if (!b->usado) continue;
    if (!d) {   /* saiu: a seta volta, mesmo apagada pelo tempo */
      b->vis = 1;
      b->t = (uint32_t)irq_ticks();
    }
    win_api_dirty = 1;
  }
}

/* Uma volta do laco do WIN: entrega o que houver na fila. */
static void bv_bomba(void) {
  uint32_t now = (uint32_t)irq_ticks();
  int n, i;
  if (bx_n) bv_rato();
  for (i = 1; i <= BX_MAX + AV_N; i++)
    if (bv_e[i].vis && now - bv_e[i].t > BV_SETA_MS) {
      bv_e[i].vis = 0;   /* parada ha um tempo: a seta some */
      win_api_dirty = 1;
    }
  if (bv_cola_anda()) return;
  for (n = 0; n < 32 && bv_qt != bv_qh; n++) {
    struct bv_ev e = bv_q[bv_qt % BV_Q];
    int k = bx_de_num(e.num), ok = 1, fim = 0;
    bv_qt++;   /* antes: a entrega pode rodar um comando que poe mais na fila */
    if (k >= 0) {
      int a = e.tipo ? -1 : bv_alvo(k);
      fim = a >= 0 && a < WM_MAX && c_wins[a].kind == WM_KIND_CMD && bv_letra(&e) == '\n';
      bv_quieto = 1;
      ok = e.tipo ? bv_da_rato(k, &e) : bv_da_tecla(k, &e);
      bv_quieto = 0;
    }
    if (!ok) {
      bv_qt--;
      if (!bv_tmo) bv_tmo = now | 1u;
      else if (now - bv_tmo > 5000u) {   /* o programa nao le: desiste */
        serial_puts("[visual] BOX: a janela nao le a entrada; descartada\n");
        bv_qt = bv_qh;
        bv_tmo = 0;
      }
      return;
    }
    bv_tmo = 0;
    win_api_dirty = 1;
    if (fim || bv_cola_i < bv_cola_n) return;   /* o programa do Command abre antes do resto */
  }
}

/* A seta da BOX bx[k] aparece agora? 1 e o lugar dela na tela, 0 se nao, -1
 * se nao ha essa caixa. Uma janela de fora que cobre a BOX a esconde. */
static int bv_seta_vista(int k, int* x, int* y, int* w, int* h) {
  const struct bv_ent* b;
  int s = cur_scale(), tx, ty, tw, th;
  if (k < 0 || k >= bx_n + AV_N || !c_wins) return -1;
  if (k >= bx_n) {   /* depois das BOX, as areas */
    k = bx_de_num(AV_NUM(k - bx_n));
    b = &bv_e[bx[k].num];
    if (!b->vis || (bx_so < 0 ? bx[k].hid : k != bx_so)) return 0;
    *x = b->x;
    *y = b->y;
    *w = CUR_W * s;
    *h = CUR_H * s;
    return 1;
  }
  b = &bv_e[bx[k].num];
  if (!b->vis || (bx_so < 0 ? bx[k].hid || b->rato : bx_fora(k))) return 0;
  bv_tela(k, &tx, &ty, &tw, &th);
  *x = tx + b->x;
  *y = ty + b->y;
  *w = CUR_W * s;
  *h = CUR_H * s;
  if (bx_so < 0) {
    int hk = HIT_NONE, a = z_top(c_wins, *x, *y, &hk);
    if (hk == HIT_WM && bx_elo[a] != k + 1) return 0;
    if (hk == HIT_GUI && bx_elo[WM_MAX + a] != k + 1) return 0;
  }
  return 1;
}

/* As setas das BOX, por cima das janelas. */
static void bv_setas(void) {
  int k, r, s = cur_scale(), dx, dy, x, y, w, h;
  for (k = 0; (r = bv_seta_vista(k, &x, &y, &w, &h)) >= 0; k++) {
    if (!r) continue;
    for (dy = 0; dy < h; dy++)
      for (dx = 0; dx < w; dx++) {
        char c = cur_row[dy / s][dx / s];
        if (c == ' ' || x + dx >= (int)gfx_w || y + dy >= (int)gfx_h) continue;
        put_pixel(x + dx, y + dy, gui_col(c == 'W' ? 0xFF9A3Cu : 0x000000u));
      }
  }
}

/* da frente para tras; posicao contada do canto da tela da caixa */
static void bv_janelas(struct bv_txt* t, int k) {
  uint8_t feito[BX_JAN];
  struct bx_jan j;
  int i, m, n = 0, tx, ty, tw, th, alvo;
  bv_tela(k, &tx, &ty, &tw, &th);
  bv_e[bx[k].num].nd = bv_pids(bv_e[bx[k].num].dono, 4);
  alvo = bv_alvo(k);
  for (i = 0; i < BX_JAN; i++) feito[i] = !bv_da(k, i) || !bx_janela(i, c_wins, &j);
  for (;;) {
    int mz = -1;
    m = -1;
    for (i = 0; i < BX_JAN; i++) {
      if (feito[i] || !bx_janela(i, c_wins, &j)) continue;
      if (m < 0 || *j.z > mz) {
        m = i;
        mz = *j.z;
      }
    }
    if (m < 0) break;
    feito[m] = 1;
    n++;
    (void)bx_janela(m, c_wins, &j);
    bv_s(t, (m < WM_MAX ? c_focus && *c_focus == m : gui_focus == m - WM_MAX) ? " *" : "  ");
    bv_nome(t, m < WM_MAX ? c_wins[m].title : gwins[m - WM_MAX].title);
    bv_s(t, " ");
    bv_n(t, *j.x - tx);
    bv_s(t, " ");
    bv_n(t, *j.y - ty);
    bv_s(t, " ");
    bv_n(t, j.w);
    bv_s(t, " ");
    bv_n(t, j.h);
    if (*j.min && *j.min != BX_MIN0 + bx[k].num && *j.min != AV_MIN0) bv_s(t, " (minimizada)");
    if (m == alvo) bv_s(t, k < BX_MAX ? " (teclado da BOX)" : " (teclado da area)");
    bv_s(t, "\n");
  }
  if (!n) bv_s(t, "  (nenhuma)\n");
}

static int av_quantas(int a);
/* Texto sobre a BOX num: 0 = os arquivos; 1 = as janelas; 2 = uma linha (numero,
 * tamanho, lugar). Devolve o tamanho; -1 nao ha essa caixa. */
int win_box_txt(int num, int que, char* out, int max) {
  struct bv_txt t;
  int k = bx_de_num(num), x, y, w, h, i;
  if (!out || max < 2) return -1;
  out[0] = 0;
  if (!c_wins || k < 0) return -1;
  t.d = out;
  t.n = 0;
  t.max = max;
  if (!bx[k].hid) bx_adota(k, c_wins);
  if (que == 0) {
    bv_arquivos(&t, k);
  } else if (que == 1) {
    bv_janelas(&t, k);
  } else if (k >= BX_MAX) {
    bv_tela(k, &x, &y, &w, &h);
    bv_s(&t, "AREA ");
    bv_n(&t, k - BX_MAX + 1);
    bv_s(&t, ": ");
    bv_n(&t, w);
    bv_s(&t, "x");
    bv_n(&t, h);
    bv_s(&t, " pixels, ");
    i = av_quantas(k - BX_MAX);
    bv_n(&t, i);
    bv_s(&t, i == 1 ? " janela" : " janelas");
    bv_s(&t, bx[k].hid ? "" : ", no monitor agora");
  } else {
    bv_tela(k, &x, &y, &w, &h);
    bv_s(&t, "BOX ");
    bv_n(&t, num);
    bv_s(&t, ": ");
    bv_n(&t, w);
    bv_s(&t, "x");
    bv_n(&t, h);
    bv_s(&t, " pixels, em ");
    bv_n(&t, x);
    bv_s(&t, ",");
    bv_n(&t, y);
    bv_s(&t, " do monitor");
    if (bx[k].hid & 1) bv_s(&t, ", minimizada");
    if (bx[k].hid & 2) {
      bv_s(&t, ", na area ");
      bv_n(&t, bx[k].av + 1);
    }
  }
  return t.n;
}

static void draw_taskbar(int w, int h, int bar_h, int ch, int scale, int start_w);
/* Print da BOX num: so a caixa e as janelas dela, mesmo com outras por cima ou
 * com ela minimizada. Pinta tudo num quadro so do print (gfx_alvo); o do monitor
 * nao muda. Sem memoria para ele, sai o que o monitor mostra ali. *rgb (3 bytes por pixel) e de quem chama
 * (ufree). 0 ok; -1 sem essa caixa ou o WIN fora da tela; -3 sem memoria. */
int win_box_rgb(int num, uint8_t** rgb, int* pw, int* ph) {
  int k = bx_de_num(num), x, y, w, h, px, py, ant_only = paint_only, ant_off = gfx_offscreen;
  uint32_t ant_y0 = gfx_draw_y0, npx = gfx_w * gfx_h;
  uint32_t* quadro = 0;
  uint8_t *d, *linha;
  if (!c_wins || k < 0 || !win_shown_size(0, 0)) return -1;
  if (!bx[k].hid) bx_adota(k, c_wins);
  bv_tela(k, &x, &y, &w, &h);
  if (w < 1 || h < 1) return -1;
  linha = (uint8_t*)kmalloc(gfx_w * 3u);
  d = (uint8_t*)umalloc_owned((uint32_t)w * (uint32_t)h * 3u, 0);
  if (gfx_bochs) quadro = (uint32_t*)umalloc_top(npx * 4u);
  if (!linha || !d || (!quadro && bx[k].hid)) {
    if (linha) kfree(linha);
    if (d) ufree(d);
    if (quadro) ufree(quadro);
    return -3;
  }
  if (quadro) {
    bx_so = k;
    gfx_alvo = (uint8_t*)quadro;
    gfx_offscreen = 1;
    gfx_draw_y0 = 0;
    paint_only = 0;
    chrome_paint_under();
    if (k >= BX_MAX) {   /* uma area: com a barra de tarefas dela */
      draw_taskbar((int)gfx_w, (int)gfx_h, c_bar_h, (vga_bios_font_ok ? FONT_H : 8) * c_scale,
                   c_scale, c_start_w);
      win_api_dirty = 1;   /* os botoes da barra voltam a ser os do monitor */
    }
    sup_shot_prepara();   /* as janelas dela que estao na VRAM */
  } else {
    win_shot_vram(1);
  }
  for (py = 0; py < h; py++) {
    uint8_t* o = d + (uint32_t)py * (uint32_t)w * 3u;
    if (quadro) {
      for (px = x; px < x + w; px++) {
        uint32_t c = quadro[(uint32_t)(y + py) * gfx_w + (uint32_t)px];   /* 0xRRGGBB */
        linha[px * 3] = (uint8_t)c;
        linha[px * 3 + 1] = (uint8_t)(c >> 8);
        linha[px * 3 + 2] = (uint8_t)(c >> 16);
      }
      sup_shot_linha(y + py, linha, (int)gfx_w);
    } else {
      (void)win_screen_bgr(y + py, linha, (int)gfx_w);
    }
    for (px = 0; px < w; px++, o += 3) {
      o[0] = linha[(x + px) * 3 + 2];
      o[1] = linha[(x + px) * 3 + 1];
      o[2] = linha[(x + px) * 3];
    }
  }
  win_shot_vram(0);
  bx_so = -1;
  if (quadro) {
    gfx_alvo = 0;
    ufree(quadro);
    gfx_offscreen = ant_off;
    gfx_draw_y0 = ant_y0;
    paint_only = ant_only;
  }
  kfree(linha);
  *rgb = d;
  *pw = w;
  *ph = h;
  return 0;
}

static void chrome_unbind(void) {
  dc_end();
  tasks_shutdown();
  gui_session(0);
  chrome_under = 0;
  chrome_over = 0;
  chrome_click = 0;
  chrome_menu = 0;
  cons_paint = 0;
  c_wins = 0;
  c_focus = 0;
  c_cfg = 0;
  c_tela = 0;
}

static int win_ieq(const char* a, const char* b) {
  if (!a || !b) return 0;
  while (*a && *b) {
    char ca = *a;
    char cb = *b;
    if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
    if (ca != cb) return 0;
    a++;
    b++;
  }
  return *a == *b;
}

/* Botao direito em (x,y): se cai no texto de um Command, ele vem para a
 * frente com o foco e copia o que esta marcado ou, sem marcacao, cola a area
 * de transferencia linha por linha (cmd_paste_lines). 1 se tratou o clique. */
static int cmd_right_click(struct wm_win* wins, int* focus, int x, int y, int title_h) {
  int hk = HIT_NONE;
  int id = z_top(wins, x, y, &hk);
  struct cmd_con* cc;
  if (hk != HIT_WM || id < 0 || wins[id].kind != WM_KIND_CMD || !wins[id].st) return 0;
  if (y < wins[id].y + title_h) return 0; /* barra de titulo: o de sempre */
  cc = (struct cmd_con*)wins[id].st;
  wins[id].z = ++zseq;
  if (focus) *focus = id;
  gui_focus = -1;
  if (cc->sel) {
    cmd_clip_copy(cc);
    cc->sel = 0;
  } else {
    cmd_paste_lines(cc);
  }
  return 1;
}

/* .EXE digitado no Command: vira tarefa e escreve nesta janela, que fica sem
 * prompt ate ele acabar. O desktop e os outros programas seguem rodando. */
static int cmd_spawn(const char* path, int argc, char** argv) {
  struct cmd_con* c = cons_cap;
  int i;
  if (!host_on || task_cur >= 0 || !c_wins || !c) return 0;
  c->busy = 1;
  i = task_spawn(c_wins, c_focus, c_big, path, 0, argc, argv, c);
  if (i != 0) {
    c->busy = 0;
    puts_k(i == -2 ? "Pouca memoria: encerre algum programa antes.\n"
                   : "Sem vaga para outro programa.\n");
  }
  return 1;
}

/* Miniaturas do desktop: imagem sem .THM (ou com a antiga de 48 px) vai para
 * o D:\MKTHUMB.EXE, sem janela, todas de uma vez: desk_thm_pede(path) junta,
 * desk_thm_pede(0) manda. Cada imagem e pedida uma vez por boot (se nao
 * decodificar, nao fica pedindo de novo). Quando o .THM aparece, a lista da
 * pasta muda e o desk_refresh rele as miniaturas. */
#define DESK_THM_EXE "D:\\MKTHUMB.EXE"
#define DESK_THM_PEDIDOS 64
#define DESK_THM_LOTE 16
static char desk_thm_ja[DESK_THM_PEDIDOS][DESK_PATH];
static int desk_thm_nja;
static char desk_thm_lote[DESK_THM_LOTE][DESK_PATH];
static int desk_thm_nlote;

static void desk_thm_pede(const char* path) {
  char* argv[DESK_THM_LOTE + 1];
  int i, r;
  if (path) {
    for (i = 0; i < desk_thm_nja; i++)
      if (desk_nome_eq(desk_thm_ja[i], path)) return;
    if (desk_thm_nja >= DESK_THM_PEDIDOS || desk_thm_nlote >= DESK_THM_LOTE) return;
    wm_copy_str(desk_thm_ja[desk_thm_nja++], DESK_PATH, path);
    wm_copy_str(desk_thm_lote[desk_thm_nlote++], DESK_PATH, path);
    return;
  }
  if (!desk_thm_nlote) return;
  if (!host_on || task_cur >= 0 || !c_wins || file_size(DESK_THM_EXE) <= 0) {
    /* nao deu para mandar agora (WIN subindo...): fica para a proxima leitura */
    desk_thm_nja -= desk_thm_nlote;
    desk_thm_nlote = 0;
    return;
  }
  argv[0] = (char*)DESK_THM_EXE;
  for (i = 0; i < desk_thm_nlote; i++) argv[i + 1] = desk_thm_lote[i];
  task_oculto = 1;
  r = task_spawn(c_wins, 0, c_big, DESK_THM_EXE, 0, desk_thm_nlote + 1, argv, 0);
  task_oculto = 0;
  serial_puts(r == 0 ? "[desk] MKTHUMB pedido\n" : "[desk] MKTHUMB nao rodou\n");
  desk_thm_nlote = 0;
}

/* Comando interno de tela cheia (EDIT): tarefa como um .EXE, com a tela da janela. */
static int cmd_spawn_screen(int (*cmd)(int, char**), int argc, char** argv) {
  struct cmd_con* c = cons_cap;
  if (!host_on || task_cur >= 0 || !c_wins || !c) return 0;
  c->busy = 1;
  task_pending_cmd = cmd;
  if (task_spawn(c_wins, c_focus, c_big, argv && argv[0] ? argv[0] : "EDIT", 0, argc, argv, c) != 0) {
    task_pending_cmd = 0;
    c->busy = 0;
    return 0;
  }
  task_pending_cmd = 0;
  return 1;
}

/* O programa do Command acabou e nada tem foco: o teclado volta para o Command. */
static void cmd_refocus(struct cmd_con* c) {
  int i;
  if (!c_wins || !c_focus || *c_focus >= 0 || gui_focus >= 0) return;
  for (i = 0; i < WM_MAX; i++) {
    if (!c_wins[i].used || c_wins[i].kind != WM_KIND_CMD) continue;
    if (c_wins[i].st != (struct app_state*)c) continue;
    if (c_wins[i].min) return;   /* minimizada: continua na barra */
    wm_raise(&c_wins[i]);
    *c_focus = i;
    win_api_dirty = 1;
    return;
  }
}

int win_windows(char* out, int max) {
  int i, n = 0, pos = 0;
  if (!out || max < 2) return -1;
  out[0] = 0;
  if (!c_wins) return -1;
  for (i = 0; i < WM_MAX; i++) {
    int k;
    char num[16];
    if (!c_wins[i].used) continue;
    if (c_focus && *c_focus == i && pos < max - 1) out[pos++] = '*';
    if (pos < max - 1) out[pos++] = ' ';
    for (k = 0; c_wins[i].title[k] && pos < max - 2; k++) out[pos++] = c_wins[i].title[k];
    int32_to_string(c_wins[i].x, num, (int)sizeof(num));
    if (pos < max - 1) out[pos++] = ' ';
    for (k = 0; num[k] && pos < max - 2; k++) out[pos++] = num[k];
    int32_to_string(c_wins[i].y, num, (int)sizeof(num));
    if (pos < max - 1) out[pos++] = ' ';
    for (k = 0; num[k] && pos < max - 2; k++) out[pos++] = num[k];
    int32_to_string(c_wins[i].w, num, (int)sizeof(num));
    if (pos < max - 1) out[pos++] = ' ';
    for (k = 0; num[k] && pos < max - 2; k++) out[pos++] = num[k];
    int32_to_string(c_wins[i].h, num, (int)sizeof(num));
    if (pos < max - 1) out[pos++] = ' ';
    for (k = 0; num[k] && pos < max - 2; k++) out[pos++] = num[k];
    if (!av_ve(*av_jan(i))) {
      const char* z = " (area ";
      for (k = 0; z[k] && pos < max - 4; k++) out[pos++] = z[k];
      if (pos < max - 4) out[pos++] = (char)('1' + *av_jan(i));
      if (pos < max - 4) out[pos++] = ')';
    }
    if (pos < max - 1) out[pos++] = '\n';
    n++;
  }
  /* as de programa (Claude, Explorer, SODOS IA...) */
  {
    struct bv_txt t;
    t.d = out;
    t.n = pos;
    t.max = max;
    for (i = 0; gwins && i < GUI_MAX; i++) {
      const struct gui_win* g = &gwins[i];
      if (!g->open || g->panel) continue;
      bv_s(&t, gui_focus == i ? "* " : " ");
      bv_nome(&t, g->title);
      bv_s(&t, " ");
      bv_n(&t, g->ox);
      bv_s(&t, " ");
      bv_n(&t, g->oy);
      bv_s(&t, " ");
      bv_n(&t, g->cw);
      bv_s(&t, " ");
      bv_n(&t, g->title_h + g->ch);
      if (!av_ve(*av_jan(WM_MAX + i))) {
        bv_s(&t, " (area ");
        bv_n(&t, *av_jan(WM_MAX + i) + 1);
        bv_s(&t, ")");
      }
      bv_s(&t, g->min && g->min != AV_MIN0 ? " (minimizada)\n" : "\n");
      n++;
    }
    pos = t.n;
  }
  if (n == 0 && pos < max - 1) {
    const char* z = "nenhuma\n";
    for (i = 0; z[i] && pos < max - 1; i++) out[pos++] = z[i];
  }
  out[pos] = 0;
  return n;
}

int win_close(const char* name) {
  int i;
  if (!c_wins || !name || !name[0]) return -1;
  for (i = 0; i < WM_MAX; i++) {
    int j;
    if (!c_wins[i].used || !win_ieq(c_wins[i].title, name)) continue;
    task_forget_win(&c_wins[i]);
    if (c_wins[i].st) {
      kfree(c_wins[i].st);
      c_wins[i].st = 0;
    }
    c_wins[i].used = 0;
    if (c_focus && *c_focus == i) {
      *c_focus = -1;
      for (j = 0; j < WM_MAX; j++)
        if (c_wins[j].used) { *c_focus = j; break; }
    }
    win_api_dirty = 1;
    return 0;
  }
  return -1;
}

/* ---- o menu da BOX (as tres linhas a esquerda do titulo) -------------------
 * Arquivo > (Abrir BOX, Salvar, Salvar como), Excluir e Sair. Uma BOX salva e
 * um arquivo de texto, D:\user\default\box\NOME.box: o lugar, o tamanho, os
 * atalhos e os programas dela (bxr_*). Com o menu ou um dialogo
 * aberto, o mouse e o teclado do usuario sao dele (bxm_rato, bxm_tecla). */
#define BXA_DIR  "D:\\user\\default\\box"
#define BXA_MAX  64      /* arquivos na lista do Abrir */
#define BXA_BUF  32768
#define BXM_N    3       /* Arquivo, Excluir, Sair */
#define BXM_SUB  3       /* Abrir BOX..., Salvar, Salvar como... */
#define BXD_ABRIR   1
#define BXD_SALVAR  2
#define BXD_EXCLUIR 3
#define BXD_REABRIR 4    /* a BOX aberta tinha programas: abre tambem? */
#define BXD_LINHAS  8    /* da lista, a vista */
static void menu_panel(int x, int y, int w, int h);
static int bxm_num;      /* o menu esta aberto nesta BOX (0 = fechado) */
static int bxm_sub;      /* com o submenu do Arquivo */
static int bxm_hot, bxm_shot;   /* linha marcada de cada um (-1 = nenhuma) */
static int bxd_tipo;     /* dialogo aberto (BXD_*; 0 = nenhum) */
static int bxd_num;      /* a BOX dele */
static int bxd_hot;      /* botao sob o mouse: 0 ok, 1 cancelar, -1 */
static char bxd_txt[BX_NOME];   /* o nome em edicao */
static int bxd_len, bxd_car;
static int bxd_de_novo;  /* ja existe um arquivo com esse nome: avisou */
static const char* bxd_msg;     /* aviso no dialogo */
static char (*bxd_lista)[BX_NOME];
static int bxd_ln, bxd_sel, bxd_off;

/* 1 = o menu ou um dialogo da BOX esta aberto. A BOX sumiu: fecha. */
static int bxm_on(void) {
  int k;
  if (bxm_num && ((k = bx_de_num(bxm_num)) < 0 || bx[k].hid)) bxm_num = 0;
  if (bxd_tipo && bx_de_num(bxd_num) < 0) bxd_tipo = 0;
  return bxm_num || bxd_tipo;
}

static void bxm_fecha(void) {
  bxm_num = 0;
  bxd_tipo = 0;
}

static void bxm_abre(int k) {
  bxd_tipo = 0;
  bxm_num = bx[k].num;
  bxm_sub = 0;
  bxm_hot = bxm_shot = -1;
}

/* ---- o arquivo ---- */

static void bxa_caminho(char* d, int max, const char* nome) {
  struct bv_txt t;
  t.d = d;
  t.n = 0;
  t.max = max;
  bv_s(&t, BXA_DIR "\\");
  bv_s(&t, nome);
  bv_s(&t, ".box");
}

/* um inteiro da linha, e o espaco depois dele */
static int bxa_int(const char** s) {
  int v = 0, neg = 0;
  if (**s == '-') {
    neg = 1;
    (*s)++;
  }
  while (**s >= '0' && **s <= '9') {
    if (v < 100000) v = v * 10 + (**s - '0');
    (*s)++;
  }
  while (**s == ' ') (*s)++;
  return neg ? -v : v;
}

static int bxa_comeca(const char* s, const char* p) {
  while (*p)
    if (*s++ != *p++) return 0;
  return 1;
}

/* ---- reabrir os programas ---------------------------------------------------
 * A BOX salva guarda tambem os programas que estavam nela: o que abre cada um
 * (o caminho, ou "#Command" e os outros do WIN, como nos fixados da barra) e o
 * lugar da janela, contado do canto da caixa. Ao abrir a BOX o WIN pergunta; no
 * Sim, o bxr_passo abre um por vez, sem argumentos (a tela inicial), e poe a
 * janela no lugar quando ela aparece. */
#define BXR_MAX 16
#define BXR_KEY 80       /* = TB_KEY */
#define BXR_ESPERA 120000u   /* quanto se espera a janela de um programa */
static void tb_abre(const char* key);
static int tb_interno(const char* key, int abre);
static void tb_key_wm(const struct wm_win* w, char* key);
static int tb_eq(const char* a, const char* b);
static void tb_nome(const char* key, char* out);
static struct bxr {
  char key[BXR_KEY];
  int x, y, w, h, ocupa;   /* ocupa: a janela tomava a caixa inteira */
  int est;                 /* 0 vago, 1 na fila, 2 aberto (espera a janela), 3 posta */
  int jan;                 /* est 3: a janela */
  int acerto;              /* est 3: falta conferir o lugar mais uma vez */
  uint32_t t;
} bxr[BXR_MAX];
static int bxr_num;        /* a BOX deles */
static int bxr_ativo;
static uint32_t bxr_t;     /* quando abriu o ultimo */
static uint8_t bxr_viu[BX_JAN];   /* janela que ja existia */

static int bxr_existe(int i) {
  return i < WM_MAX ? c_wins && c_wins[i].used : gwins && gwins[i - WM_MAX].open;
}

/* O programa da tarefa t: o caminho dele, ou o do .BAT que o BAT.EXE roda. */
static int bxr_tarefa(int t, char* key) {
  const char* p = gtasks[t].path;
  int n = 0, i = 0;
  while (p[n]) n++;
  for (i = n; i > 0 && p[i - 1] != '\\' && p[i - 1] != ':'; i--) { }
  if (desk_nome_eq(p + i, "BAT.EXE")) {
    p = gtasks[t].argbig ? gtasks[t].argbig : gtasks[t].args;
    if (gtasks[t].argc < 2) return 0;
    while (*p) p++;
    p++;
    for (n = 0; p[n]; n++) { }
  }
  if (n < 7 || n >= BXR_KEY || p[1] != ':' || p[2] != '\\') return 0;
  wm_copy_str(key, BXR_KEY, p);
  return file_size(key) >= 0;
}

/* O que abre de novo a janela i; 0 = nada. Um programa com varias janelas so
 * conta na maior. */
static int bxr_chave(int i, char* key) {
  int t, g, o;
  if (!bxr_existe(i)) return 0;
  if (i < WM_MAX) {
    const struct wm_win* w = &c_wins[i];
    if (w->kind != WM_KIND_RUN) {
      tb_key_wm(w, key);
      return tb_interno(key, 0);
    }
    for (t = 0; gtasks && t < task_n; t++)
      if (gtasks[t].used && gtasks[t].run == w) return bxr_tarefa(t, key);
    return 0;
  }
  g = i - WM_MAX;
  for (t = 0; gtasks && t < task_n; t++) {
    if (!gtasks[t].used || (gtasks[t].gid != g && GOWN(g) != t + 1)) continue;
    for (o = 0; o < GUI_MAX; o++) {
      int ao = gwins[o].cw * gwins[o].ch, ag = gwins[g].cw * gwins[g].ch;
      if (o == g || !gwins[o].open || gwins[o].panel) continue;
      if (gtasks[t].gid != o && GOWN(o) != t + 1) continue;
      if (bx_elo[WM_MAX + o] == bx_elo[i] && (ao > ag || (ao == ag && o < g))) return 0;
    }
    return bxr_tarefa(t, key);
  }
  return 0;
}

/* as linhas "janela" do arquivo, da de tras para a da frente */
static void bxr_salva(struct bv_txt* t, int k) {
  uint8_t feito[BX_JAN];
  struct bx_jan j;
  char key[BXR_KEY];
  int i, m, n = 0;
  for (i = 0; i < BX_JAN; i++) feito[i] = bx_elo[i] != k + 1 || !bx_janela(i, c_wins, &j);
  while (n < BXR_MAX) {
    int mz = 0;
    m = -1;
    for (i = 0; i < BX_JAN; i++) {
      if (feito[i] || !bx_janela(i, c_wins, &j)) continue;
      if (m < 0 || *j.z < mz) {
        m = i;
        mz = *j.z;
      }
    }
    if (m < 0) break;
    feito[m] = 1;
    if (!bxr_chave(m, key) || !bx_janela(m, c_wins, &j)) continue;
    bv_s(t, "janela ");
    bv_n(t, *j.x - bx[k].x);
    bv_s(t, " ");
    bv_n(t, *j.y - bx[k].y);
    bv_s(t, " ");
    bv_n(t, j.w);
    bv_s(t, " ");
    bv_n(t, j.h);
    bv_s(t, bx_ocupa(m) || j.cheia ? " 1 " : " 0 ");
    bv_s(t, key);
    bv_s(t, "\r\n");
    n++;
  }
}

/* uma linha "janela" do arquivo: s depois da palavra, fim = o fim dela */
static void bxr_le(const char* s, const char* fim) {
  struct bxr* r = 0;
  int i, q = 0;
  for (i = 0; i < BXR_MAX && !r; i++)
    if (!bxr[i].est) r = &bxr[i];
  if (!r) return;
  r->x = bxa_int(&s);
  r->y = bxa_int(&s);
  r->w = bxa_int(&s);
  r->h = bxa_int(&s);
  r->ocupa = bxa_int(&s);
  while (s < fim && *s != '\r' && *s != '\n' && q < BXR_KEY - 1) r->key[q++] = *s++;
  r->key[q] = 0;
  if (s < fim && *s != '\r' && *s != '\n') return;   /* caminho grande demais */
  if (r->key[0] == '#' ? !tb_interno(r->key, 0) : q < 7 || file_size(r->key) < 0) return;
  r->est = 1;
  r->jan = -1;
  r->acerto = 0;
}

/* Programa que ficou aberto no mesmo lugar (a BOX foi fechada e aberta de
 * novo): a janela dele volta a ser dela e ele nao abre outra vez. */
static void bxr_adota(int k) {
  struct bx_jan j;
  char key[BXR_KEY];
  int e, i;
  for (e = 0; e < BXR_MAX; e++) {
    struct bxr* r = &bxr[e];
    if (r->est != 1) continue;
    for (i = 0; i < BX_JAN; i++) {
      int dx, dy;
      if (bx_elo[i] || !bx_janela(i, c_wins, &j) || *j.min || j.cheia) continue;
      dx = *j.x - bx[k].x - r->x;
      dy = *j.y - bx[k].y - r->y;
      if (dx < -40 || dx > 40 || dy < -40 || dy > 40) continue;
      if (!bxr_chave(i, key) || !tb_eq(key, r->key)) continue;
      bx_elo[i] = (uint8_t)(k + 1);
      *j.z = ++zseq;
      r->est = 0;
      break;
    }
  }
}

static int bxr_quantos(void) {
  int e, n = 0;
  for (e = 0; e < BXR_MAX; e++) n += bxr[e].est == 1;
  return n;
}

/* a pergunta respondida com Sim */
static void bxr_comeca(void) {
  int i;
  for (i = 0; i < BX_JAN; i++) bxr_viu[i] = (uint8_t)bxr_existe(i);
  bxr_t = (uint32_t)irq_ticks() - 1000u;
  bxr_ativo = 1;
}

/* a janela i no lugar e no tamanho que o programa tinha */
static void bxr_poe(int k, const struct bxr* r, int i) {
  struct bx_jan j;
  int x = bx[k].x + r->x, y = bx[k].y + r->y, w = r->w, h = r->h;
  if (!bx_janela(i, c_wins, &j)) return;
  if (w > bx[k].w - 4) w = bx[k].w - 4;
  if (h > bx[k].h - bx_th() - 4) h = bx[k].h - bx_th() - 4;
  if (w < 160) w = 160;
  if (h < 90) h = 90;
  if (r->ocupa) bx_area(i, k, &x, &y, &w, &h);
  if (i < WM_MAX) {
    c_wins[i].w = w;
    c_wins[i].h = h;
  } else {
    struct gui_win* g = &gwins[i - WM_MAX];
    if (!(g->estilo & GUI_EST_SEM_RESIZE) && g->raw != 1 && (w != j.w || h != j.h) &&
        gw_set_rect(g, x, y, w, h - g->title_h) == 0)
      g->maxed = 0;
  }
  if (!bx_janela(i, c_wins, &j)) return;
  *j.x = x;
  *j.y = y;
  if (!r->ocupa) bx_prende_uma(k, &j);
  win_api_dirty = 1;
}

/* Uma volta do laco do WIN, com programas a reabrir. */
static void bxr_passo(void) {
  uint32_t now = (uint32_t)irq_ticks();
  char key[BXR_KEY];
  int k = bx_de_num(bxr_num), e, i, falta = 0, fila = -1;
  if (k < 0) {   /* a BOX fechou no meio */
    bxr_ativo = 0;
    return;
  }
  for (i = 0; i < BX_JAN; i++) {
    int ha = bxr_existe(i);
    if (!ha && bxr_viu[i]) {
      /* fechou: se era a de abertura do programa (a "splash"), vale a outra,
       * que pode ter aparecido antes de ela fechar */
      for (e = 0; e < BXR_MAX; e++)
        if (bxr[e].est == 3 && bxr[e].jan == i) {
          int o, v;
          bxr[e].est = 2;
          bxr[e].t = now;
          for (o = 0; o < BX_JAN; o++) {
            for (v = 0; v < BXR_MAX && !(bxr[v].est == 3 && bxr[v].jan == o); v++) { }
            if (v == BXR_MAX && bx_elo[o] == k + 1 && bxr_chave(o, key) && tb_eq(key, bxr[e].key))
              bxr_viu[o] = 0;
          }
        }
      bxr_viu[i] = 0;
    }
    if (!ha || bxr_viu[i] || bx_elo[i] != k + 1) continue;
    if (i >= WM_MAX && gwins[i - WM_MAX].panel) continue;   /* menu, dica */
    bxr_viu[i] = 1;
    if (!bxr_chave(i, key)) continue;
    for (e = 0; e < BXR_MAX; e++) {
      struct bxr* r = &bxr[e];
      if (r->est != 2 || !tb_eq(r->key, key)) continue;
      r->est = 3;
      r->jan = i;
      r->t = now;
      r->acerto = 1;
      bxr_poe(k, r, i);
      break;
    }
  }
  for (e = 0; e < BXR_MAX; e++) {
    struct bxr* r = &bxr[e];
    if (r->est == 1 && fila < 0) fila = e;
    if (r->est == 3 && r->acerto && now - r->t > 800u) {
      r->acerto = 0;   /* o programa pode ter mexido nela ao comecar */
      bxr_poe(k, r, r->jan);
    }
    if (r->est == 2 && now - r->t > BXR_ESPERA) r->est = 0;   /* nao abriu janela */
    if (r->est == 3 && now - r->t > BXR_ESPERA) r->est = 0;
    if (r->est == 1 || r->est == 2 || r->est == 3) falta = 1;
  }
  if (!falta) {
    bxr_ativo = 0;
    return;
  }
  if (fila < 0 || now - bxr_t < 500u) return;
  bxr[fila].est = 2;
  bxr[fila].t = bxr_t = now;
  bv_abre(bxr_num, 0);
  if (bxr[fila].key[0] == '#') (void)tb_interno(bxr[fila].key, 1);
  else tb_abre(bxr[fila].key);
  bv_abriu();
  win_api_dirty = 1;
}

/* Grava a BOX k com o nome dado. 1 = gravou. */
static int bxa_salva(int k, const char* nome) {
  struct wmbox* b = &bx[k];
  struct bv_txt t;
  char path[120];
  int i, ok;
  t.n = 0;
  t.max = BXA_BUF;
  t.d = (char*)kmalloc(BXA_BUF);
  if (!t.d) {
    app_status_set("BOX: sem memoria");
    return 0;
  }
  bv_s(&t, "SODOS-BOX 1\r\ncaixa ");
  /* ampliada: o lugar para onde ela volta */
  bv_n(&t, b->max ? b->rx : b->x);
  bv_s(&t, " ");
  bv_n(&t, b->max ? b->ry : b->y);
  bv_s(&t, " ");
  bv_n(&t, b->max ? b->rw : b->w);
  bv_s(&t, " ");
  bv_n(&t, b->max ? b->rh : b->h);
  bv_s(&t, " ");
  bv_n(&t, b->max);
  bv_s(&t, "\r\n");
  for (i = 0; bx_ic && i < BX_IC_MAX; i++) {
    const struct bx_icone* c = &bx_ic[i];
    if (c->num != b->num) continue;
    bv_s(&t, "atalho ");
    bv_n(&t, c->x);
    bv_s(&t, " ");
    bv_n(&t, c->y);
    bv_s(&t, c->it.dir ? " 1 " : " 0 ");
    bv_nome(&t, c->it.path);
    bv_s(&t, "|");   /* nao existe em nome de arquivo */
    bv_nome(&t, c->rot);
    bv_s(&t, "\r\n");
  }
  bxr_salva(&t, k);
  (void)drives_mkdir(BXA_DIR);
  bxa_caminho(path, (int)sizeof(path), nome);
  ok = t.n < t.max - 1 && file_save(path, t.d, t.n) >= 0;
  kfree(t.d);
  if (!ok) {
    app_status_set("BOX: nao gravou");
    return 0;
  }
  wm_copy_str(b->nome, (int)sizeof(b->nome), nome);
  app_status_set("BOX salva");
  return 1;
}

/* Abre a BOX salva com esse nome (a que ja esta aberta vem para a frente). */
static void bxa_abre(const char* nome, struct wm_win* wins) {
  struct wmbox b;
  char path[120], *d, *l;
  int n, k, i, max, outra;
  for (k = 0; k < bx_n; k++)
    if (desk_nome_eq(bx[k].nome, nome)) {
      if (bx[k].hid) bx_volta(k, wins);
      else bx_frente(k, wins);
      bx_sel = k;
      app_status_set("essa BOX ja esta aberta");
      return;
    }
  if (bx_n >= BX_MAX) {
    app_status_set("BOX: ja tem 8");
    return;
  }
  bxa_caminho(path, (int)sizeof(path), nome);
  d = (char*)kmalloc(BXA_BUF);
  if (!d) {
    app_status_set("BOX: sem memoria");
    return;
  }
  n = file_load(path, d, BXA_BUF - 1);
  if (n < 0) n = 0;
  if (n > BXA_BUF - 1) n = BXA_BUF - 1;
  d[n] = 0;
  for (l = d; *l && *l != '\n'; l++) { }
  if (!bxa_comeca(d, "SODOS-BOX 1") || !*l || !bxa_comeca(l + 1, "caixa ")) {
    kfree(d);
    app_status_set("BOX: arquivo invalido");
    return;
  }
  {
    const char* s = l + 7;
    b.x = bxa_int(&s);
    b.y = bxa_int(&s);
    b.w = bxa_int(&s);
    b.h = bxa_int(&s);
    max = bxa_int(&s);
  }
  b.hid = b.max = 0;
  b.av = av_at;
  b.rx = b.ry = b.rw = b.rh = 0;
  wm_copy_str(b.nome, (int)sizeof(b.nome), nome);
  bxr_ativo = 0;
  for (i = 0; i < BXR_MAX; i++) bxr[i].est = 0;
  do {   /* em cima de outra: um pouco para o lado */
    outra = 0;
    for (i = 0; i < bx_n; i++)
      if (bx[i].x == b.x && bx[i].y == b.y) outra = 1;
    if (outra) {
      b.x += 28;
      b.y += 28;
    }
  } while (outra);
  bx_limite(&b, (int)gfx_w, (int)gfx_h, c_bar_h);
  b.num = bx_livre();
  b.z = ++zseq;   /* acima das janelas do lugar: elas nao passam a ser dela */
  k = bx_n;
  bx[k] = b;
  bx_n++;
  bx_sel = k;
  while (*l) {
    char* p = ++l;   /* o comeco da linha */
    while (*l && *l != '\n') l++;
    if (bxa_comeca(p, "atalho ")) {
      const char* s = p + 7;
      char alvo[DESK_PATH], rot[32];
      int x = bxa_int(&s), y = bxa_int(&s), dir = bxa_int(&s), q = 0;
      while (s < l && *s != '|' && *s != '\r' && q < (int)sizeof(alvo) - 1) alvo[q++] = *s++;
      alvo[q] = 0;
      q = 0;
      if (*s == '|')
        for (s++; s < l && *s != '\r' && q < (int)sizeof(rot) - 1;) rot[q++] = *s++;
      rot[q] = 0;
      if (alvo[0])
        (void)bx_poe_icone(k, alvo, dir != 0, rot[0] ? rot : 0, bx[k].x + x + bx_ic_lado() / 2,
                           bx[k].y + y + bx_ic_lado() / 2);
    } else if (bxa_comeca(p, "janela ")) {
      bxr_le(p + 7, l);
    }
  }
  kfree(d);
  bx_frente(k, wins);
  if (max) bx_amplia(k, wins);
  bxr_num = bx[k].num;
  bxr_adota(k);
  if (bxr_quantos()) {   /* pergunta; o bxd_ok chama o bxr_comeca */
    bxd_tipo = BXD_REABRIR;
    bxd_num = bxr_num;
    bxd_hot = -1;
    bxd_msg = 0;
  }
  app_status_set("BOX aberta");
  win_api_dirty = 1;
}

/* a lista do Abrir: os NOME.box da pasta */
static void bxa_lista(void) {
  char* t;
  int n, p = 0;
  bxd_ln = 0;
  if (!bxd_lista) bxd_lista = (char (*)[BX_NOME])kmalloc((uint32_t)BXA_MAX * BX_NOME);
  t = (char*)kmalloc(BXA_BUF);
  if (!t || !bxd_lista) {
    if (t) kfree(t);
    return;
  }
  n = file_list_long(BXA_DIR "\\", t, BXA_BUF);
  while (p < n && bxd_ln < BXA_MAX) {
    int a = p, k;
    while (p < n && t[p] != '\n' && t[p] != '\r') p++;
    k = p - a;
    if (p < n) t[p++] = 0;
    if (k < 5 || k - 4 >= BX_NOME || !desk_ext_is(t + a, "BOX")) continue;
    t[a + k - 4] = 0;
    /* por ordem de nome: os maiores andam uma linha */
    for (k = bxd_ln++; k > 0; k--) {
      const char *u = bxd_lista[k - 1], *v = t + a;
      while (*u && bx_ci(*u) == bx_ci(*v)) u++, v++;
      if (bx_ci(*u) <= bx_ci(*v)) break;
      wm_copy_str(bxd_lista[k], BX_NOME, bxd_lista[k - 1]);
    }
    wm_copy_str(bxd_lista[k], BX_NOME, t + a);
  }
  kfree(t);
}

/* ---- os dialogos ---- */

static void bxd_abre(int tipo, int num) {
  int k = bx_de_num(num);
  if (k < 0) return;
  bxm_num = 0;
  bxd_tipo = tipo;
  bxd_num = num;
  bxd_hot = -1;
  bxd_msg = 0;
  bxd_de_novo = 0;
  bxd_sel = bxd_off = 0;
  bxd_len = 0;
  if (tipo == BXD_SALVAR) {
    wm_copy_str(bxd_txt, (int)sizeof(bxd_txt), bx[k].nome);
    while (bxd_txt[bxd_len]) bxd_len++;
  }
  bxd_car = bxd_len;
  bxd_txt[bxd_len] = 0;
  if (tipo == BXD_ABRIR) bxa_lista();
}

/* o botao da esquerda do dialogo (ou Enter) */
static void bxd_ok(struct wm_win* wins) {
  int k = bx_de_num(bxd_num);
  char path[120];
  if (k < 0) {
    bxd_tipo = 0;
    return;
  }
  if (bxd_tipo == BXD_ABRIR) {
    char nome[BX_NOME];
    if (bxd_sel < 0 || bxd_sel >= bxd_ln) return;
    wm_copy_str(nome, (int)sizeof(nome), bxd_lista[bxd_sel]);
    bxd_tipo = 0;
    bxa_abre(nome, wins);
  } else if (bxd_tipo == BXD_SALVAR) {
    while (bxd_len > 0 && (bxd_txt[bxd_len - 1] == ' ' || bxd_txt[bxd_len - 1] == '.'))
      bxd_txt[--bxd_len] = 0;
    if (bxd_car > bxd_len) bxd_car = bxd_len;
    if (!bxd_len) {
      bxd_msg = "Digite um nome.";
      return;
    }
    bxa_caminho(path, (int)sizeof(path), bxd_txt);
    if (!bxd_de_novo && !desk_nome_eq(bxd_txt, bx[k].nome) && file_size(path) >= 0) {
      bxd_de_novo = 1;
      bxd_msg = "Ja existe. Salvar de novo troca.";
      return;
    }
    if (bxa_salva(k, bxd_txt)) bxd_tipo = 0;
    else bxd_msg = "Nao foi possivel gravar.";
  } else if (bxd_tipo == BXD_REABRIR) {
    bxd_tipo = 0;
    bxr_comeca();
  } else if (bxd_tipo == BXD_EXCLUIR) {
    char nome[BX_NOME];
    wm_copy_str(nome, (int)sizeof(nome), bx[k].nome);
    bxd_tipo = 0;
    if (nome[0]) {
      bxa_caminho(path, (int)sizeof(path), nome);
      if (file_size(path) >= 0 && drives_del(path) != 0) {
        app_status_set("BOX: nao apagou o arquivo");
        return;
      }
    }
    bx_apaga(k);
    app_status_set("BOX excluida");
  }
}

static int bxd_tw(const char* s, int n, int scale);

/* Texto na fonte do WIN (TrueType, se ha). Devolve a largura. */
static int bxd_texto(int x, int y, const char* s, uint32_t cor, int x_lim, int scale) {
  int n = 0;
  if (wf_on()) return wf_text(x, y, s, cor, x_lim);
  while (s[n]) n++;
  draw_text_t(x, y, s, cor, scale);
  return bxd_tw(s, n, scale);
}
static int bxd_tw(const char* s, int n, int scale) {
  (void)s;
  return n * FONT_W * scale;
}
static int bxd_ch(int scale) {
  return wf_on() ? wfont_height() : glyph_rows() * scale;
}

struct bxd_geo {
  int x, y, w, h, m;        /* o dialogo e a margem */
  int cx, cy, cw, chh;      /* o campo do nome ou a lista */
  int lh;                   /* altura de uma linha */
  int bx0, bx1, by, bw, bh; /* os dois botoes */
};
static void bxd_geom(struct bxd_geo* g, int scale) {
  int k = bx_de_num(bxd_num), ch = bxd_ch(scale), meio, topo, x0, tw;
  int corpo;
  g->m = scale > 1 ? 16 : 8;
  g->lh = ch + (scale > 1 ? 10 : 4);
  g->w = scale > 1 ? 460 : 230;
  corpo = bxd_tipo == BXD_ABRIR ? g->lh * BXD_LINHAS + 4
        : bxd_tipo == BXD_SALVAR ? g->lh + 6 : 0;
  g->bh = g->lh + 4;
  g->bw = (g->w - 3 * g->m) / 2;
  /* titulo, corpo, linha de aviso (duas no Excluir) e botoes */
  g->h = g->m + g->lh + corpo + g->lh * (bxd_tipo >= BXD_EXCLUIR ? 2 : 1) + g->bh + 2 * g->m;
  if (g->h > (int)gfx_h - 8) g->h = (int)gfx_h - 8;
  meio = k >= 0 ? bx[k].x + bx[k].w / 2 : (int)gfx_w / 2;
  topo = k >= 0 ? bx[k].y + (bx[k].h - g->h) / 2 : 0;
  gfx_tela_de(meio, &x0, &tw);
  g->x = meio - g->w / 2;
  if (g->x + g->w > x0 + tw - 4) g->x = x0 + tw - 4 - g->w;
  if (g->x < x0 + 4) g->x = x0 + 4;
  g->y = topo;
  if (g->y + g->h > (int)gfx_h - c_bar_h - 4) g->y = (int)gfx_h - c_bar_h - 4 - g->h;
  if (g->y < 4) g->y = 4;
  g->cx = g->x + g->m;
  g->cy = g->y + g->m + g->lh;
  g->cw = g->w - 2 * g->m;
  g->chh = corpo;
  g->by = g->y + g->h - g->m - g->bh;
  g->bx0 = g->x + g->m;
  g->bx1 = g->bx0 + g->bw + g->m;
}

static int bxd_botao(const struct bxd_geo* g, int x, int y) {
  if (wm_pt(x, y, g->bx0, g->by, g->bw, g->bh)) return 0;
  if (wm_pt(x, y, g->bx1, g->by, g->bw, g->bh)) return 1;
  return -1;
}

static void bxd_rola(int d) {
  bxd_off += d;
  if (bxd_off > bxd_ln - BXD_LINHAS) bxd_off = bxd_ln - BXD_LINHAS;
  if (bxd_off < 0) bxd_off = 0;
}

static void bxd_anda(int d) {
  bxd_sel += d;
  if (bxd_sel >= bxd_ln) bxd_sel = bxd_ln - 1;
  if (bxd_sel < 0) bxd_sel = 0;
  if (bxd_sel < bxd_off) bxd_off = bxd_sel;
  if (bxd_sel >= bxd_off + BXD_LINHAS) bxd_off = bxd_sel - BXD_LINHAS + 1;
}

static void bxd_pinta(int scale) {
  static const char* const titulo[5] = {"", "Abrir BOX", "Salvar BOX como", "Excluir a BOX",
                                        "Reabrir os programas desta BOX?"};
  static const char* const botao[5] = {"", "Abrir", "Salvar", "Excluir", "Sim"};
  struct bxd_geo g;
  uint32_t texto = gui_col(UI_TEXT), fraco = gui_col(UI_DIM);
  int i, xl, ch = bxd_ch(scale), k = bx_de_num(bxd_num);
  if (k < 0) return;
  bxd_geom(&g, scale);
  xl = g.x + g.w - g.m;
  fill_round(g.x, g.y, g.w, g.h, UI_RADIUS, gui_col(UI_PANEL));
  menu_frame(g.x, g.y, g.w, g.h, 0);
  (void)bxd_texto(g.cx, g.y + g.m, titulo[bxd_tipo], texto, xl, scale);
  if (bxd_tipo == BXD_ABRIR) {
    bx_borda(g.cx, g.cy, g.cw, g.chh, gui_col(UI_BORDER), 255);
    if (!bxd_ln)
      (void)bxd_texto(g.cx + 8, g.cy + 2 + (g.lh - ch) / 2, "Nenhuma BOX salva.", fraco, xl, scale);
    for (i = 0; i < BXD_LINHAS && bxd_off + i < bxd_ln; i++) {
      int y = g.cy + 2 + i * g.lh, s = bxd_off + i == bxd_sel;
      if (s) fill_round(g.cx + 2, y, g.cw - 4, g.lh, 4, gui_col(UI_HOT));
      (void)bxd_texto(g.cx + 10, y + (g.lh - ch) / 2, bxd_lista[bxd_off + i],
                      gui_col(s ? UI_HOT_TEXT : UI_TEXT), xl - 8, scale);
    }
    if (bxd_ln > BXD_LINHAS) {   /* barra: quanto da lista esta a vista */
      int tam = (g.chh - 4) * BXD_LINHAS / bxd_ln;
      int pos = (g.chh - 4 - tam) * bxd_off / (bxd_ln - BXD_LINHAS);
      fill_rect(g.cx + g.cw - 5, g.cy + 2 + pos, 3, tam, fraco);
    }
  } else if (bxd_tipo == BXD_SALVAR) {
    char c = bxd_txt[bxd_car];
    int y = g.cy + (g.chh - ch) / 2, x = g.cx + 8, p;
    bx_borda(g.cx, g.cy, g.cw, g.chh, gui_col(UI_ACCENT), 255);
    bxd_txt[bxd_car] = 0;
    p = bxd_car ? bxd_texto(x, y, bxd_txt, texto, xl - 4, scale) : 0;
    bxd_txt[bxd_car] = c;
    if (bxd_car < bxd_len) (void)bxd_texto(x + p, y, bxd_txt + bxd_car, texto, xl - 4, scale);
    fill_rect(x + p, y, scale > 1 ? 2 : 1, ch, texto);
  } else if (bxd_tipo == BXD_EXCLUIR) {
    struct bv_txt t;
    char l[80];
    t.d = l;
    t.n = 0;
    t.max = (int)sizeof(l);
    bv_s(&t, bx[k].nome[0] ? "Apagar o arquivo salvo \"" : "Desfazer a BOX ");
    if (bx[k].nome[0]) {
      bv_s(&t, bx[k].nome);
      bv_s(&t, "\"?");
    } else {
      bv_n(&t, bx[k].num);
      bv_s(&t, "?");
    }
    (void)bxd_texto(g.cx, g.cy, l, texto, xl, scale);
    (void)bxd_texto(g.cx, g.cy + g.lh, "As janelas e os originais ficam.", fraco, xl, scale);
  }
  if (bxd_tipo == BXD_REABRIR) {
    struct bv_txt t;
    char l[160], nm[16];
    t.d = l;
    t.n = 0;
    t.max = (int)sizeof(l);
    l[0] = 0;
    for (i = 0; i < BXR_MAX; i++) {
      if (bxr[i].est != 1) continue;
      if (t.n) bv_s(&t, ", ");
      tb_nome(bxr[i].key, nm);
      bv_s(&t, nm);
    }
    (void)bxd_texto(g.cx, g.cy, l, texto, xl, scale);
    (void)bxd_texto(g.cx, g.cy + g.lh, "Eles abrem na tela inicial.", fraco, xl, scale);
  }
  if (bxd_msg) (void)bxd_texto(g.cx, g.cy + g.chh + 4, bxd_msg, fraco, xl, scale);
  for (i = 0; i < 2; i++) {
    int x = i ? g.bx1 : g.bx0, v = bxd_hot == i;
    uint32_t f = i ? UI_PANEL : bxd_tipo == BXD_EXCLUIR ? ui_th.close : UI_ACCENT;
    fill_round(x, g.by, g.bw, g.bh, 6, gui_col(v && i ? UI_HOT : f));
    bx_borda(x, g.by, g.bw, g.bh, gui_col(v ? UI_TEXT : UI_BORDER), i ? 255 : v ? 255 : 0);
    (void)bxd_texto(x + g.m, g.by + (g.bh - ch) / 2, !i ? botao[bxd_tipo] : bxd_tipo == BXD_REABRIR ? "Nao" : "Cancelar",
                    i ? gui_col(v ? UI_HOT_TEXT : UI_TEXT) : gui_col(0xFFFFFF), x + g.bw, scale);
  }
}

/* ---- o menu ---- */

static void bxm_geom(int scale, int* x, int* y, int* w, int* ih, int* sx, int* sy, int* sw) {
  int k = bx_de_num(bxm_num), cw = FONT_W * scale, x0, tw, h;
  *ih = glyph_rows() * scale + (scale > 1 ? 8 : 4);
  *w = 14 * cw + 16;
  *sw = 18 * cw + 16;
  h = *ih * BXM_N + 4;
  *x = k >= 0 ? bx[k].x + 4 : 4;
  *y = k >= 0 ? bx[k].y + bx_th() : 4;
  gfx_tela_de(k >= 0 ? bx[k].x + bx_th() : 0, &x0, &tw);
  if (*x + *w > x0 + tw - 2) *x = x0 + tw - 2 - *w;
  if (*x < x0 + 2) *x = x0 + 2;
  if (*y + h > (int)gfx_h - c_bar_h - 2) *y = (int)gfx_h - c_bar_h - 2 - h;
  if (*y < 2) *y = 2;
  *sx = *x + *w - 4;
  *sy = *y;
  if (*sx + *sw > x0 + tw - 2) *sx = *x - *sw + 4;
  if (*sx < x0 + 2) *sx = x0 + 2;
}

static void bxm_pinta(int scale) {
  static const char* const linha[BXM_N] = {"Arquivo", "Excluir", "Sair"};
  static const char* const sub[BXM_SUB] = {"Abrir BOX...", "Salvar", "Salvar como..."};
  int x, y, w, ih, sx, sy, sw, i;
  if (bxd_tipo) {
    bxd_pinta(scale);
    return;
  }
  bxm_geom(scale, &x, &y, &w, &ih, &sx, &sy, &sw);
  menu_panel(x, y, w, ih * BXM_N + 4);
  for (i = 0; i < BXM_N; i++)
    menu_row(x + 1, y + 2 + i * ih, w - 2, ih, linha[i], bxm_hot == i || (!i && bxm_sub), i == 0,
             0, 0, 0, 0, scale);
  menu_frame(x, y, w, ih * BXM_N + 4, 0);
  if (!bxm_sub) return;
  menu_panel(sx, sy, sw, ih * BXM_SUB + 4);
  for (i = 0; i < BXM_SUB; i++)
    menu_row(sx + 1, sy + 2 + i * ih, sw - 2, ih, sub[i], bxm_shot == i, 0, 0, 0, 0, 0, scale);
  menu_frame(sx, sy, sw, ih * BXM_SUB + 4, 0);
}

/* escolheu a linha (sub 1: do submenu) */
static void bxm_faz(int sub, int item) {
  int num = bxm_num, k = bx_de_num(num);
  if (k < 0) {
    bxm_num = 0;
    return;
  }
  if (!sub && item == 0) {   /* Arquivo */
    bxm_sub = 1;
    return;
  }
  bxm_num = 0;
  if (!sub) {
    if (item == 1) bxd_abre(BXD_EXCLUIR, num);
    else bx_apaga(k);   /* Sair: como o X; o arquivo salvo fica */
  } else if (item == 0) {
    bxd_abre(BXD_ABRIR, num);
  } else if (item == 1 && bx[k].nome[0]) {
    (void)bxa_salva(k, bx[k].nome);
  } else {
    bxd_abre(BXD_SALVAR, num);
  }
}

/* Mouse do usuario com o menu ou o dialogo aberto. clique: o botao esquerdo
 * acabou de descer; dir: o direito. 1 = redesenhar. */
static int bxm_rato(int mx, int my, int clique, int dir, int roda, int scale,
                    struct wm_win* wins) {
  int x, y, w, ih, sx, sy, sw, hot, shot = -1, sub;
  if (bxd_tipo) {
    struct bxd_geo g;
    int b, red = 0;
    bxd_geom(&g, scale);
    b = bxd_botao(&g, mx, my);
    if (b != bxd_hot) {
      bxd_hot = b;
      red = 1;
    }
    if (roda && bxd_tipo == BXD_ABRIR) {
      bxd_rola(roda);
      red = 1;
    }
    if (dir || !clique) return red;
    if (b == 0) {
      bxd_ok(wins);
    } else if (b == 1 || !wm_pt(mx, my, g.x, g.y, g.w, g.h)) {
      bxd_tipo = 0;
    } else if (bxd_tipo == BXD_ABRIR && wm_pt(mx, my, g.cx, g.cy + 2, g.cw, g.lh * BXD_LINHAS)) {
      int i = bxd_off + (my - g.cy - 2) / g.lh;
      if (i < bxd_ln) {
        bxd_sel = i;
        if (dbl_click(3100 + i, mx, my)) bxd_ok(wins);
      }
    }
    return 1;
  }
  bxm_geom(scale, &x, &y, &w, &ih, &sx, &sy, &sw);
  sub = bxm_sub;
  hot = wm_pt(mx, my, x, y + 2, w, ih * BXM_N) ? (my - y - 2) / ih : -1;
  if (sub && wm_pt(mx, my, sx, sy + 2, sw, ih * BXM_SUB)) {
    shot = (my - sy - 2) / ih;
    hot = -1;
  }
  if (hot >= 0) sub = hot == 0;   /* parar no Arquivo abre o submenu */
  if (clique || dir) {
    if (shot >= 0) bxm_faz(1, shot);
    else if (hot >= 0) bxm_faz(0, hot);
    else bxm_num = 0;
    return 1;
  }
  if (hot == bxm_hot && shot == bxm_shot && sub == bxm_sub) return 0;
  bxm_hot = hot;
  bxm_shot = shot;
  bxm_sub = sub;
  return 1;
}

/* Tecla do usuario: c = o caractere, ou 0 e ext = o codigo da tecla estendida
 * (setas, Home, End, Del). */
static void bxm_tecla(int c, int ext, struct wm_win* wins) {
  int i;
  if (c == 27) {
    if (bxm_num && bxm_sub) {
      bxm_sub = 0;
      bxm_hot = 0;
      bxm_shot = -1;
    } else {
      bxm_fecha();
    }
    return;
  }
  if (bxm_num) {
    int* p = bxm_sub ? &bxm_shot : &bxm_hot;
    int n = bxm_sub ? BXM_SUB : BXM_N;
    if (ext == 0x50) *p = (*p + 1) % n;
    else if (ext == 0x48) *p = (*p <= 0 ? n : *p) - 1;
    else if (ext == 0x4D && !bxm_sub && bxm_hot <= 0) {
      bxm_sub = 1;
      bxm_hot = -1;
      bxm_shot = 0;
    } else if (ext == 0x4B && bxm_sub) {
      bxm_sub = 0;
      bxm_hot = 0;
      bxm_shot = -1;
    } else if ((c == '\r' || c == '\n') && *p >= 0) {
      int s = bxm_sub;
      bxm_faz(s, *p);
      if (!s && bxm_num && bxm_sub) bxm_shot = 0;
    }
    return;
  }
  if (c == '\r' || c == '\n') {
    bxd_ok(wins);
    return;
  }
  if (bxd_tipo == BXD_ABRIR) {
    if (ext == 0x50) bxd_anda(1);
    else if (ext == 0x48) bxd_anda(-1);
    else if (ext == 0x51) bxd_anda(BXD_LINHAS);
    else if (ext == 0x49) bxd_anda(-BXD_LINHAS);
    else if (ext == 0x47) bxd_anda(-bxd_ln);
    else if (ext == 0x4F) bxd_anda(bxd_ln);
    return;
  }
  if (bxd_tipo == BXD_REABRIR) {
    if (c == 's' || c == 'S') bxd_ok(wins);
    else if (c == 'n' || c == 'N') bxd_tipo = 0;
    return;
  }
  if (bxd_tipo != BXD_SALVAR) return;
  if (ext == 0x4B) {
    if (bxd_car > 0) bxd_car--;
  } else if (ext == 0x4D) {
    if (bxd_car < bxd_len) bxd_car++;
  } else if (ext == 0x47) {
    bxd_car = 0;
  } else if (ext == 0x4F) {
    bxd_car = bxd_len;
  } else if (c == 8 || ext == 0x53) {
    int a = c == 8 ? bxd_car - 1 : bxd_car;
    if (a < 0 || a >= bxd_len) return;
    for (i = a; i < bxd_len; i++) bxd_txt[i] = bxd_txt[i + 1];
    bxd_len--;
    bxd_car = a;
  } else if (c >= 32 && c < 127 && bxd_len < BX_NOME - 1 && c != '\\' && c != '/' && c != ':' &&
             c != '*' && c != '?' && c != '"' && c != '<' && c != '>' && c != '|' &&
             !(c == ' ' && !bxd_len)) {
    for (i = bxd_len; i >= bxd_car; i--) bxd_txt[i + 1] = bxd_txt[i];
    bxd_txt[bxd_car++] = (char)c;
    bxd_len++;
  } else {
    return;
  }
  bxd_msg = 0;
  bxd_de_novo = 0;
}

static void chrome_paint_under(void) {
  int w = (int)gfx_w;
  int h = (int)gfx_h;
  gfx_desk_clear();
  if (!c_wins) return;
  bx_draw_fundo(c_scale);
  if (!th_desk_icon("DOS", 12, 12, c_icon)) fill_rect(12, 12, c_icon, c_icon, c_win);
  desk_label(12, c_icon, 12 + c_icon + 2, "DOS", desk_mark == DESK_MARK_FIXED + 0, c_white, c_black,
             c_scale);
  if (!th_desk_icon("ARQ", 12, c_icon2_y, c_icon))
    fill_rect(12, c_icon2_y, c_icon, c_icon, c_title);
  desk_label(12, c_icon, c_icon2_y + c_icon + 2, "ARQ", desk_mark == DESK_MARK_FIXED + 1, c_white,
             c_black, c_scale);
  if (!th_desk_icon("WEB", 12, c_icon3_y, c_icon))
    draw_nav_icon(12, c_icon3_y, c_icon, c_title, c_white);
  desk_label(12, c_icon, c_icon3_y + c_icon + 2, "WEB", desk_mark == DESK_MARK_FIXED + 2, c_white,
             c_black, c_scale);
  if (!th_desk_icon("CMD", 12, c_icon4_y, c_icon))
    draw_cmd_icon(12, c_icon4_y, c_icon, c_white, c_black);
  desk_label(12, c_icon, c_icon4_y + c_icon + 2, "CMD", desk_mark == DESK_MARK_FIXED + 3, c_white,
             c_black, c_scale);
  desk_draw(c_icon, (vga_bios_font_ok ? FONT_H : 8) * c_scale, c_scale, w, h, c_bar_h,
            c_desk, c_white, c_black);
  paint_stacked(c_wins, c_title_h, c_scale, c_win, c_title, c_white, c_black, c_btn, c_inactive);
  bv_setas();
}

/* Fundo dos menus: opaco ou translucido conforme a opcao "glass". */
static void menu_panel(int x, int y, int w, int h) {
  round_rect(x, y, w, h, UI_RADIUS, gui_col(UI_PANEL), ui_glass ? 215 : 255);
}

/* X do botao "S" na barra: 0 = esquerda, 1 = junto ao painel (lateral direita). */
static int gui_panel_left(void);
static int sd_larg(int bar_h);   /* "mostrar desktop", no canto direito da barra */

static int ui_logo_x(int w, int lw) {
  if (ui_menu_pos == 1) {
    int px = gui_panel_left();
    if (px > lw + 40) return px - lw - 10;
    return w - lw - 8 - sd_larg(c_bar_h);   /* o canto e do "mostrar desktop" */
  }
  return 6;
}


/* ---------------------------------------------------------------------------
 * Barra de tarefas com programas (2026-11-19). Cada programa aberto ganha um
 * botao com icone; varias janelas do mesmo programa ficam empilhadas no mesmo
 * botao (como no Windows) e o clique passa de uma para a outra. Um tracinho
 * embaixo marca o que esta aberto (comprido no da frente). Botao direito
 * fixa ou desafixa o programa: os fixados ficam na barra mesmo fechados (o
 * clique abre) e vao para D:\SODOS\BARRA.CFG, um por linha. Programas do
 * proprio WIN ficam como "#Nome" (#Command, #Explorer...).
 * ------------------------------------------------------------------------- */
#define TB_MAX 16
#define TB_KEY 80
#define TB_CFG "D:\\SODOS\\BARRA.CFG"
struct tb_item {
  char key[TB_KEY];
  char nome[16];
  int fixo, n, foco;
  int nmin;   /* quantas das n estao minimizadas */
};
static struct tb_item tb[TB_MAX];
static int tb_n;
static char tb_fix[TB_MAX][TB_KEY];
static int tb_nfix, tb_fix_lido;

/* minimizar / restaurar e "mostrar desktop" (mais abaixo, depois da barra) */
static void mn_minimiza(int wm, int gw, int como);
static void mn_restaura(int wm, int gw, int sobe);
static int sd_larg(int bar_h);
static int sd_ligado(void);

static int tb_eq(const char* a, const char* b) {
  int i = 0;
  for (;; i++) {
    char x = a[i], y = b[i];
    if (x >= 'a' && x <= 'z') x = (char)(x - 32);
    if (y >= 'a' && y <= 'z') y = (char)(y - 32);
    if (x != y) return 0;
    if (!x) return 1;
  }
}

static void tb_cp(char* d, const char* o, int max) {
  int i = 0;
  while (o[i] && i < max - 1) {
    d[i] = o[i];
    i++;
  }
  d[i] = 0;
}

static void tb_fix_load(void) {
  char b[TB_MAX * TB_KEY];
  int n, i = 0;
  tb_fix_lido = 1;
  tb_nfix = 0;
  n = file_load(TB_CFG, b, (int)sizeof(b) - 1);
  if (n <= 0) return;
  b[n] = 0;
  while (i < n && tb_nfix < TB_MAX) {
    int k = 0;
    while (i < n && (b[i] == '\r' || b[i] == '\n')) i++;
    while (i < n && b[i] != '\r' && b[i] != '\n' && k < TB_KEY - 1) tb_fix[tb_nfix][k++] = b[i++];
    while (i < n && b[i] != '\n') i++;
    tb_fix[tb_nfix][k] = 0;
    if (k > 0) tb_nfix++;
  }
}

static void tb_fix_save(void) {
  char b[TB_MAX * (TB_KEY + 2)];
  int n = 0, i, k;
  for (i = 0; i < tb_nfix; i++) {
    for (k = 0; tb_fix[i][k]; k++) b[n++] = tb_fix[i][k];
    b[n++] = '\r';
    b[n++] = '\n';
  }
  (void)drives_mkdir("D:\\SODOS");
  if (file_save(TB_CFG, b, n) != 0) serial_puts("[visual] BARRA.CFG nao gravou\n");
}

/* nome curto: "D:\X\TELAS.EXE" -> "TELAS"; "#Command" -> "Command";
 * pasta fixada (com \ no fim): "D:\SOURCE\" -> "SOURCE" */
static void tb_nome(const char* key, char* out) {
  const char* b = key;
  int i, k = 0, n = 0, pasta;
  if (key[0] == '#') {
    tb_cp(out, key + 1, 16);
    return;
  }
  while (key[n]) n++;
  pasta = n > 0 && key[n - 1] == '\\';
  if (pasta) n--;
  for (i = 0; i < n; i++)
    if (key[i] == '\\' || key[i] == '/' || key[i] == ':') b = key + i + 1;
  if (pasta) {
    if (b >= key + n) b = key; /* raiz: "D:\" -> "D:" */
    while (b + k < key + n && k < 15) {
      out[k] = b[k];
      k++;
    }
    out[k] = 0;
    return;
  }
  while (b[k] && b[k] != '.' && k < 15) {
    out[k] = b[k];
    k++;
  }
  out[k] = 0;
}

static int tb_add(const char* key, int fixo) {
  int i;
  for (i = 0; i < tb_n; i++)
    if (tb_eq(tb[i].key, key)) return i;
  if (tb_n >= TB_MAX) return -1;
  tb_cp(tb[tb_n].key, key, TB_KEY);
  tb_nome(key, tb[tb_n].nome);
  tb[tb_n].fixo = fixo;
  tb[tb_n].n = 0;
  tb[tb_n].foco = 0;
  tb[tb_n].nmin = 0;
  return tb_n++;
}

/* chave do programa de uma janela */
static void tb_key_wm(const struct wm_win* w, char* key) {
  const char* t = w->title;
  if (w->kind == WM_KIND_MGR) t = "Gerenciador";
  else if (w->kind == WM_KIND_NOTE) t = "Bloco de notas";
  else if (w->kind == WM_KIND_CMD) t = "Command";
  else if (w->kind == WM_KIND_DISP) t = "Configuracoes de tela";
  else if (w->kind == WM_KIND_FONT) t = "Fontes";
  key[0] = '#';
  tb_cp(key + 1, t, TB_KEY - 1);
}

static void tb_key_gui(int g, char* key) {
  int t;
  for (t = 0; gtasks && t < task_n; t++)
    if (gtasks[t].used && (gtasks[t].gid == g || GOWN(g) == t + 1) && gtasks[t].path[0]) {
      tb_cp(key, gtasks[t].path, TB_KEY);
      return;
    }
  key[0] = '#';
  tb_cp(key + 1, gwins[g].title, TB_KEY - 1);
}

/* fixados primeiro (na ordem do arquivo), depois os abertos */
static void tb_monta(void) {
  char key[TB_KEY];
  int i, j;
  if (!tb_fix_lido) tb_fix_load();
  tb_n = 0;
  for (i = 0; i < tb_nfix; i++) (void)tb_add(tb_fix[i], 1);
  for (i = 0; c_wins && i < WM_MAX; i++) {
    if (!c_wins[i].used || run_hidden(&c_wins[i]) || !av_na(i)) continue;
    tb_key_wm(&c_wins[i], key);
    if ((j = tb_add(key, 0)) < 0) continue;
    tb[j].n++;
    if (c_wins[i].min && c_wins[i].min != AV_MIN0) tb[j].nmin++;
    else if (gui_focus < 0 && c_focus && *c_focus == i) tb[j].foco = 1;
  }
  for (i = 0; gwins && i < GUI_MAX; i++) {
    if (!gwins[i].open || gwins[i].panel || !av_na(WM_MAX + i)) continue;
    tb_key_gui(i, key);
    if ((j = tb_add(key, 0)) < 0) continue;
    tb[j].n++;
    if (gwins[i].min && gwins[i].min != AV_MIN0) tb[j].nmin++;
    else if (gui_focus == i) tb[j].foco = 1;
  }
}

/* x do primeiro botao e lado do botao */
static int tb_x0(int w, int scale) {
  int lw = c_start_w > 0 ? c_start_w : 44, cw = FONT_W * scale;
  if (ui_menu_pos == 1) return 10;
  if (ui_th.start_label[0]) return ui_logo_x(w, lw) + lw + 16;   /* "SODOS" dentro do botao */
  return ui_logo_x(w, lw) + lw + 14 + 5 * cw + 24;
}

static int tb_lado(int bar_h) { return bar_h - 12 > 16 ? bar_h - 12 : 16; }

/* Tela estendida: x onde comeca a segunda tela (0 = uma tela so). */
static int tela2_x(void) {
  return (gfx_wide && gfx_wide_x2 && (int)gfx_wide_x2 < (int)gfx_w) ? (int)gfx_wide_x2 : 0;
}

/* Gravacao de tela (kernel/rec.h): onde comeca a segunda tela (0 = uma so). */
int win_tela2_x(void) { return tela2_x(); }

/* Os botoes param antes do relogio da tela principal. */
static int tb_lim(int w) {
  int x2 = tela2_x();
  return (x2 ? x2 : w) - 320;
}

/* botao sob (x, y); -1 = nenhum */
static int tb_em(int x, int y) {
  int w = (int)gfx_w, h = (int)gfx_h, bh = c_bar_h, s, i, x0;
  if (!c_wins || bh <= 0 || y < h - bh || y >= h || fs_ativa()) return -1;
  tb_monta();
  s = tb_lado(bh);
  x0 = tb_x0(w, c_scale > 0 ? c_scale : 1);
  for (i = 0; i < tb_n; i++) {
    int bx = x0 + i * (s + 12);
    if (x >= bx - 4 && x < bx + s + 4) return i;
  }
  return -1;
}

static void tb_icone(const struct tb_item* t, int x, int y, int s, int scale) {
  static const uint32_t cores[6] = { 0x2F6FB0, 0x7A4FB0, 0x2E8B57, 0xB06A2F, 0xA8324A, 0x3A8C99 };
  char l[3];
  uint32_t hsh = 0;
  int i, cw = FONT_W * scale, ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  if (t->key[0] != '#') {
    /* pasta ou arquivo fixado (arrastado do Explorer): icone do tipo */
    int n = 0;
    while (t->key[n]) n++;
    if (n > 0 && t->key[n - 1] == '\\') {
      if (th_desk_icon("PASTA", x, y, s)) return;
    } else if (!app_is_prog(t->key) && !desk_ext_is(t->key, "BAT")) {
      if (th_desk_icon(t->nome, x, y, s) || th_desk_icon("ARQUIVO", x, y, s)) return;
    }
  }
  if (th_desk_icon(t->nome, x, y, s)) return;
  for (i = 0; t->nome[i]; i++) hsh = hsh * 31u + (uint8_t)t->nome[i];
  fill_round(x, y, s, s, s / 5, gui_col(cores[hsh % 6u]));
  l[0] = t->nome[0] ? t->nome[0] : '?';
  if (l[0] >= 'a' && l[0] <= 'z') l[0] = (char)(l[0] - 32);
  l[1] = 0;
  draw_text_t(x + (s - cw) / 2, y + (s - ch) / 2, l, 0xFFFFFFu, scale);
}

static void tb_desenha(int w, int h, int bar_h, int scale) {
  int s = tb_lado(bar_h), x = tb_x0(w, scale), by = h - bar_h, i, lim = tb_lim(w);
  if (!c_wins) return;
  tb_monta();
  for (i = 0; i < tb_n && x + s < lim; i++, x += s + 12) {
    struct tb_item* t = &tb[i];
    int y = by + (bar_h - s) / 2 - 1;
    if (t->foco) fill_round(x - 4, by + 3, s + 8, bar_h - 6, 6, gui_col(UI_BORDER));
    if (t->n > 1) {   /* empilhadas: duas folhas atras */
      if (t->n > 2) fill_round(x + 6, y - 6, s, s, s / 5, gui_col(UI_BORDER));
      fill_round(x + 3, y - 3, s, s, s / 5, gui_col(UI_DIM));
    }
    tb_icone(t, x, y, s, scale);
    if (t->n > 0) {
      /* todas minimizadas: tracinho apagado */
      int lw = t->foco ? s / 2 : 6;
      fill_round(x + (s - lw) / 2, h - 4, lw, 3, 1,
                 gui_col(t->nmin >= t->n ? UI_DIM : UI_ACCENT));
    }
  }
}

/* Onde fica o botao do programa key na barra (a animacao de minimizar vai
 * ate ele). 0 = nao esta a vista: o meio da barra. */
static int tb_botao(const char* key, int* bx, int* by, int* bs) {
  int w = (int)gfx_w, h = (int)gfx_h, bh = c_bar_h > 0 ? c_bar_h : 24, i;
  int s = tb_lado(bh), x = tb_x0(w, c_scale > 0 ? c_scale : 1);
  *bs = s;
  *by = h - bh + (bh - s) / 2 - 1;
  tb_monta();
  for (i = 0; i < tb_n && x + s < tb_lim(w); i++, x += s + 12)
    if (tb_eq(tb[i].key, key)) {
      *bx = x;
      return 1;
    }
  *bx = (w - s) / 2;
  return 0;
}

/* Abre o fixado key (caminho): pasta (com \ no fim) no Explorer, programa
 * pelo wm_exec, o resto pelo programa associado, como no desktop. */
static void tb_abre(const char* key) {
  int n = 0;
  while (key[n]) n++;
  if (n > 0 && key[n - 1] == '\\') {
    if (!wm_open_folder(c_wins, c_focus, c_big, key)) app_status_set("nao achei o EXPLORER.EXE");
  } else if (app_is_prog(key) || desk_ext_is(key, "BAT"))
    wm_exec(c_wins, c_focus, c_big, key);
  else if (linkext_fn && linkext_fn(key) == 0) {
    /* LINKEXT.DLL achou o programa da extensao */
  } else if (desk_is_image(key))
    wm_open_image(c_wins, c_focus, c_big, key);
  else if (desk_is_video(key))
    wm_open_video(c_wins, c_focus, c_big, key);
  else if (desk_is_text(key))
    wm_open_notepad_file(c_wins, c_focus, c_big, key);
  else
    app_status_set("nao sei abrir este arquivo");
}

/* Os programas do proprio WIN (#Command...). 1 = conhece; abre: abre tambem. */
static int tb_interno(const char* key, int abre) {
  static const char* const nome[] = {"#Command", "#Bloco de notas", "#Gerenciador", "#Explorer",
                                     "#Navegador", "#Configuracoes de tela", "#Fontes"};
  int i, n = (int)(sizeof(nome) / sizeof(nome[0]));
  for (i = 0; i < n && !tb_eq(key, nome[i]); i++) { }
  if (i == n) return 0;
  if (!abre) return 1;
  if (i == 0) wm_open_command(c_wins, c_focus, c_big);
  else if (i == 1) wm_open_notepad(c_wins, c_focus, c_big);
  else if (i == 2) wm_open_mgr(c_wins, c_focus, c_big);
  else if (i == 3) wm_open_explorer(c_wins, c_focus, c_big);
  else if (i == 4) wm_open_browser(c_wins, c_focus, c_big);
  else if (i == 5) wm_open_display(c_wins, c_focus, c_big);
  else wm_open_fonts(c_wins, c_focus, c_big);
  return 1;
}

/* Clique num botao da barra. 1 = tratado. Esquerdo: abre o fixado fechado
 * ou traz para a frente a proxima janela do programa. Direito (tb_direito):
 * fixa ou desafixa. */
static int tb_clique(int x, int y) {
  int i = tb_em(x, y), k, prox = -1, prox_gui = 0, achou_foco = 0, prim = -1, prim_gui = 0;
  char key[TB_KEY];
  struct tb_item* t;
  if (i < 0) return 0;
  t = &tb[i];
  if (tb_direito) {
    for (k = 0; k < tb_nfix; k++)
      if (tb_eq(tb_fix[k], t->key)) break;
    if (k < tb_nfix) {
      for (; k + 1 < tb_nfix; k++) tb_cp(tb_fix[k], tb_fix[k + 1], TB_KEY);
      tb_nfix--;
      app_status_set("removido da barra");
    } else if (tb_nfix < TB_MAX) {
      tb_cp(tb_fix[tb_nfix++], t->key, TB_KEY);
      app_status_set("fixado na barra");
    }
    tb_fix_save();
    win_api_dirty = 1;
    return 1;
  }
  if (t->n == 0) {
    if (t->key[0] != '#') tb_abre(t->key);
    else if (!tb_interno(t->key, 1)) app_status_set("nao sei abrir este atalho");
    win_api_dirty = 1;
    return 1;
  }
  /* a janela seguinte do programa, depois da que esta na frente */
  for (k = 0; k < WM_MAX + GUI_MAX; k++) {
    int g = k >= WM_MAX, ix = g ? k - WM_MAX : k, eh_foco;
    if (!av_na(k)) continue;
    if (g) {
      if (!gwins || !gwins[ix].open || gwins[ix].panel) continue;
      tb_key_gui(ix, key);
      eh_foco = gui_focus == ix && !gwins[ix].min;
    } else {
      if (!c_wins[ix].used || run_hidden(&c_wins[ix])) continue;
      tb_key_wm(&c_wins[ix], key);
      eh_foco = gui_focus < 0 && c_focus && *c_focus == ix && !c_wins[ix].min;
    }
    if (!tb_eq(key, t->key)) continue;
    if (prim < 0) {
      prim = ix;
      prim_gui = g;
    }
    if (achou_foco && prox < 0) {
      prox = ix;
      prox_gui = g;
    }
    if (eh_foco) achou_foco = 1;
  }
  if (prox < 0) {
    prox = prim;
    prox_gui = prim_gui;
  }
  if (prox < 0) return 1;
  /* uma janela so, e ela e a da frente: o clique minimiza (como no Windows) */
  if (t->n == 1 && achou_foco) {
    mn_minimiza(prim_gui ? -1 : prim, prim_gui ? prim : -1, 1);
    return 1;
  }
  /* minimizada: volta, crescendo do botao ate o lugar dela */
  if (prox_gui ? gwins[prox].min : c_wins[prox].min) {
    mn_restaura(prox_gui ? -1 : prox, prox_gui ? prox : -1, 1);
    return 1;
  }
  if (prox_gui) {
    gwins[prox].z = ++zseq;
    gui_focus = prox;
    gui_stole = 1;
  } else {
    wm_raise(&c_wins[prox]);
    if (c_focus) *c_focus = prox;
  }
  win_api_dirty = 1;
  return 1;
}

/* ---- arrastar e soltar (o comeco do bloco esta junto do g_cap) ---- */

/* Fixa path na barra (arrastado do Explorer ou do desktop). Atalho .LNK vira
 * o programa dele; pasta fica com \ no fim (o clique abre no Explorer). */
static int dnd_pin(const char* path, int dir) {
  char key[TB_KEY];
  int k, n = 0;
  if (!tb_fix_lido) tb_fix_load();
  if (!dir && desk_ext_is(path, "LNK")) {
    if (!desk_lnk_target(path, key, TB_KEY)) {
      app_status_set("atalho vazio");
      return 0;
    }
  } else {
    while (path[n]) n++;
    if (n == 0 || n >= TB_KEY - 2) {
      app_status_set("caminho longo demais para a barra");
      return 0;
    }
    tb_cp(key, path, TB_KEY);
    if (dir && key[n - 1] != '\\') {
      key[n] = '\\';
      key[n + 1] = 0;
    }
  }
  for (k = 0; k < tb_nfix; k++)
    if (tb_eq(tb_fix[k], key)) {
      app_status_set("ja esta na barra");
      return 1;
    }
  if (tb_nfix >= TB_MAX) {
    app_status_set("barra cheia");
    return 0;
  }
  tb_cp(tb_fix[tb_nfix++], key, TB_KEY);
  tb_fix_save();
  app_status_set("fixado na barra");
  win_api_dirty = 1;
  return 1;
}

/* Entrega path a janela de programa id como GUI_EV_DROP em (x, y) da tela. */
static int dnd_entrega(int id, const char* path, int dir, int x, int y) {
  struct gui_win* gw;
  int ry;
  if (!gwins || id < 0 || id >= GUI_MAX || !gwins[id].open || gwins[id].panel) return 0;
  gw = &gwins[id];
  ry = y - (gw->oy + gw->title_h);
  if (ry < 0) return 0; /* na barra de titulo */
  dnd_cp(dnd.got, path, DND_PATH);
  dnd.got_dir = dir ? 1 : 0;
  dnd.to = id;
  gq_push(gw, GUI_EV_DROP, x - gw->ox, ry, dnd.got_dir);
  win_api_dirty = 1;
  return 1;
}

/* gui_dnd(4): o item novo name do desktop fica no ponto do ultimo soltar */
static void dnd_desk_pos(const char* name) {
  int s = c_icon > 0 ? c_icon : 48, x = dnd.rx - s / 2, y = dnd.ry - s / 2;
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  desk_pos_set_nome(name, x, y);
  desk_dirty = 1;
}

/* O que fica sob (x, y) se soltar agora: GUI_DND_* e, para o desktop, o item
 * pasta sob a seta (*di, -1 nenhum). id: janela de programa. */
#define GUI_DND_BOX 6   /* so aqui no WIN: vira atalho na BOX do ponto */
static int dnd_alvo(struct wm_win* wins, int src, int x, int y, int icon, int ch, int scale, int w,
                    int h, int bar_h, int* id, int* di) {
  int hk = HIT_NONE, i;
  *id = -1;
  *di = -1;
  if (bar_h > 0 && y >= h - bar_h) return GUI_DND_BARRA;
  i = z_top(wins, x, y, &hk);
  /* src -2: um atalho tirado de uma BOX (bx_ic_solta) */
  if (src == -2 && hk != HIT_NONE && hk != HIT_BOX) return GUI_DND_RECUSA;
  if ((hk == HIT_NONE || hk == HIT_BOX) && bx_alvo(x, y, src == -1) >= 0) return GUI_DND_BOX;
  if (src == -2) return GUI_DND_PASTA;
  if (hk == HIT_GUI && i >= 0) {
    *id = i;
    if (i == src) return GUI_DND_PROPRIA;
    if (gwins[i].panel || y < gwins[i].oy + gwins[i].title_h) return GUI_DND_RECUSA;
    return GUI_DND_JANELA;
  }
  if (hk != HIT_NONE) return GUI_DND_RECUSA;
  i = desk_hit(x, y, icon, ch, scale, w, h, bar_h);
  if (i >= 0 && i < desk_n && desk_items[i].dir) *di = i;
  return GUI_DND_PASTA;
}

/* Soltou o item do gui_dnd(1) em (x, y). O resultado fica para a janela de
 * origem ler com gui_dnd(2) quando o GUI_EV_UP chegar la. */
static void dnd_soltar(struct wm_win* wins, int x, int y, int icon, int ch, int scale, int w,
                       int h, int bar_h) {
  int id, di, r = dnd_alvo(wins, dnd.src, x, y, icon, ch, scale, w, h, bar_h, &id, &di);
  dnd.on = 0;
  dnd.rx = x;
  dnd.ry = y;
  dnd.res_dir[0] = 0;
  dnd.res_src = dnd.src;
  if (r == GUI_DND_BOX) {
    /* para o programa de origem e como ir para outra janela: nao move nada */
    r = bx_poe_icone(bx_em(x, y), dnd.path, dnd.dir, 0, x, y) ? GUI_DND_JANELA : GUI_DND_RECUSA;
  } else if (r == GUI_DND_BARRA) {
    if (!dnd_pin(dnd.path, dnd.dir)) r = GUI_DND_RECUSA;
  } else if (r == GUI_DND_JANELA) {
    if (!dnd_entrega(id, dnd.path, dnd.dir, x, y)) r = GUI_DND_RECUSA;
  } else if (r == GUI_DND_PASTA) {
    if (di >= 0) {
      int n = 0;
      dnd_cp(dnd.res_dir, desk_items[di].path, DND_PATH - 2);
      while (dnd.res_dir[n]) n++;
      if (n > 0 && dnd.res_dir[n - 1] != '\\') {
        dnd.res_dir[n] = '\\';
        dnd.res_dir[n + 1] = 0;
      }
    } else if (desk_ensure_root(dnd.res_dir, DND_PATH) == 0)
      r = GUI_DND_PASTA | GUI_DND_DESK;
    else
      r = GUI_DND_RECUSA;
  }
  dnd.res = r;
  win_api_dirty = 1;
}

/* O item levado (path, de src: janela, -1 = desktop), junto da seta, com o
 * que acontece se soltar ali. */
static void dnd_desenha(struct wm_win* wins, const char* path, int dir, int src, int mx, int my,
                        int icon, int ch, int scale, int w, int h, int bar_h) {
  const char* nome = path;
  const char* kind;
  const char* dica = 0;
  char linha[96];
  int i, n, s = icon > 36 ? icon * 2 / 3 : 24, x = mx + 14, y = my + 12, id, di, cw, tw;
  int r = dnd_alvo(wins, src, mx, my, icon, ch, scale, w, h, bar_h, &id, &di);
  for (i = 0; path[i]; i++)
    if ((path[i] == '\\' || path[i] == ':') && path[i + 1]) nome = path + i + 1;
  if (dir) kind = "PASTA";
  else if (desk_ext_is(path, "LNK")) kind = "ATALHO";
  else if (app_is_prog(path) || desk_ext_is(path, "BAT")) kind = "PROGRAMA";
  else if (desk_is_image(path)) kind = "IMAGEM";
  else kind = "ARQUIVO";
  if (x + s > w) x = mx - 14 - s;
  if (y + s + ch + 8 > h) y = my - 12 - s - ch - 8;
  if (!th_desk_icon(kind, x, y, s))
    fill_round(x, y, s, s, s / 5, gui_col(dir ? 0xD9A534u : 0x5A7FB0u));
  if (r == GUI_DND_BARRA) dica = "Fixar na barra";
  else if (r == GUI_DND_BOX) dica = src == -2 ? "Na BOX" : "Atalho na BOX";
  else if (r == GUI_DND_PASTA && src == -2) dica = "Tirar da BOX";
  else if (r == GUI_DND_JANELA) dica = "Soltar na janela";
  else if (r == GUI_DND_RECUSA) dica = "Nao pode soltar aqui";
  else if (r == GUI_DND_PASTA && di >= 0) dica = "Mover para a pasta";
  else if (r == GUI_DND_PASTA) dica = "Area de trabalho";
  n = 0;
  for (i = 0; nome[i] && nome[i] != '\\' && n < 40; i++) linha[n++] = nome[i];
  if (dica) {
    const char* sep = "  > ";
    for (i = 0; sep[i]; i++) linha[n++] = sep[i];
    for (i = 0; dica[i] && n < (int)sizeof(linha) - 1; i++) linha[n++] = dica[i];
  }
  linha[n] = 0;
  cw = FONT_W * scale;
  tw = n * cw + 12;
  {
    int lx = x, ly = y + s + 4;
    if (lx + tw > w) lx = w - tw;
    if (lx < 0) lx = 0;
    fill_round(lx, ly, tw, ch + 6, 4, gui_col(r == GUI_DND_RECUSA ? 0xA8324Au : UI_ACCENT));
    draw_text_t(lx + 6, ly + 3, linha, 0xFFFFFFu, scale);
  }
}

/* ---------------------------------------------------------------------------
 * Bandeja (2026-12-02): icones que os programas do Windows poem com o
 * Shell_NotifyIconW (WINE.DLL), a esquerda da data. So com SET BANDEJA=1:
 * desligada, o k_tray recusa e o WINE.DLL nem guarda o icone. O Chrome e o
 * Claude Desktop, ao fechar a janela, continuam rodando "na bandeja"; sem o
 * icone nao havia como chegar ao menu deles (Sair) e o processo ficava na
 * memoria com a arena baixa presa. O clique vai para uma fila; o WINE.DLL do
 * programa busca (BJ_EVENTO) e manda a mensagem que o programa pediu.
 * Tudo sob o BKL (as threads do WINE entram no kernel com ele).
 * ------------------------------------------------------------------------- */
#define BJ_MAX  12
#define BJ_FILA 16
#define BJ_LIGADA 0   /* k_tray: 1 = SET BANDEJA ligado */
#define BJ_POE    1   /* poe ou troca o icone id do programa */
#define BJ_TIRA   2   /* tira o icone id */
#define BJ_LIMPA  3   /* tira todos os do programa */
#define BJ_EVENTO 4   /* proximo clique: devolve o id (0 = nenhum), ev = botao, x, y */
struct bj_item {
  int usado;
  uint32_t pid, id;
  char nome[16];   /* nome do EXE, sem .exe: icone do tema (CHROME, CLAUDE...) */
  char dica[64];   /* szTip, em CP850 */
  int x[2];        /* posicao do ultimo desenho em cada tela; -1 = nao coube */
};
static struct bj_item bj[BJ_MAX];
static struct {
  uint32_t pid, id;
  int botao, x, y;
} bj_fila[BJ_FILA];
static int bj_nfila;
static int bj_lado_px;   /* lado do icone no ultimo desenho */

static int bandeja_ligada(void) {
  const char* v = env_get("BANDEJA");
  return v && v[0] && v[0] != '0';
}

static void bj_copia(char* d, const char* s, int max) {
  int i = 0;
  if (s)
    for (; s[i] && i < max - 1; i++) d[i] = s[i];
  d[i] = 0;
}

static void bj_fila_tira(int i) {
  for (; i + 1 < bj_nfila; i++) bj_fila[i] = bj_fila[i + 1];
  bj_nfila--;
}

/* Fim do processo (module.c): os icones e os cliques dele saem. */
void bandeja_pid_gone(uint32_t pid) {
  int i, mudou = 0;
  for (i = 0; i < BJ_MAX; i++)
    if (bj[i].usado && bj[i].pid == pid) {
      bj[i].usado = 0;
      mudou = 1;
    }
  for (i = 0; i < bj_nfila;)
    if (bj_fila[i].pid == pid) bj_fila_tira(i);
    else i++;
  if (mudou) win_api_dirty = 1;
}

int bandeja_api(uint32_t pid, int op, uint32_t id, const char* nome, const char* dica, int* ev) {
  int i, livre = -1;
  if (op == BJ_LIGADA) return bandeja_ligada();
  if (!pid) return -1;
  if (op == BJ_LIMPA) {
    bandeja_pid_gone(pid);
    return 0;
  }
  if (op == BJ_EVENTO) {
    for (i = 0; i < bj_nfila; i++) {
      uint32_t r;
      if (bj_fila[i].pid != pid) continue;
      r = bj_fila[i].id;
      if (ev) {
        ev[0] = bj_fila[i].botao;
        ev[1] = bj_fila[i].x;
        ev[2] = bj_fila[i].y;
      }
      bj_fila_tira(i);
      return (int)r;
    }
    return 0;
  }
  for (i = 0; i < BJ_MAX; i++) {
    if (!bj[i].usado) {
      if (livre < 0) livre = i;
      continue;
    }
    if (bj[i].pid == pid && bj[i].id == id) break;
  }
  if (op == BJ_TIRA) {
    if (i < BJ_MAX) {
      bj[i].usado = 0;
      win_api_dirty = 1;
    }
    return 0;
  }
  if (op != BJ_POE || !bandeja_ligada() || !id) return -1;
  if (i == BJ_MAX) {
    if (livre < 0) return -1;
    i = livre;
    bj[i].usado = 1;
    bj[i].pid = pid;
    bj[i].id = id;
    bj[i].x[0] = bj[i].x[1] = -1;
    serial_puts("[bandeja] icone novo de ");
    serial_puts(nome ? nome : "?");
    serial_puts("\n");
  }
  if (nome) bj_copia(bj[i].nome, nome, (int)sizeof(bj[i].nome));
  if (dica) bj_copia(bj[i].dica, dica, (int)sizeof(bj[i].dica));
  win_api_dirty = 1;
  return 0;
}

static void tb_icone(const struct tb_item* t, int x, int y, int s, int scale);

/* Desenha os icones da direita (xr) para a esquerda, sem passar de xmin, na
 * tela (0 = principal, 1 = segunda). Devolve o x que sobra. */
static int bj_desenha(int xr, int xmin, int by, int bar_h, int scale, int tela) {
  int i, s = tb_lado(bar_h) - 4;
  if (s < 14) s = 14;
  bj_lado_px = s;
  for (i = BJ_MAX - 1; i >= 0; i--) {
    struct tb_item t;
    if (!bj[i].usado) continue;
    bj[i].x[tela] = -1;
    if (xr - s < xmin) continue;
    xr -= s;
    {
      char* z = (char*)&t;
      unsigned k;
      for (k = 0; k < sizeof(t); k++) z[k] = 0;
    }
    t.key[0] = '#';
    bj_copia(t.nome, bj[i].nome[0] ? bj[i].nome : "?", (int)sizeof(t.nome));
    tb_icone(&t, xr, by + (bar_h - s) / 2, s, scale);
    bj[i].x[tela] = xr;
    xr -= 8;
  }
  return xr;
}

/* Clique na bandeja: botao 1 = esquerdo, 2 = direito. 1 = era um icone. */
static int bj_clique(int x, int y, int botao) {
  int i, bh = c_bar_h, s = bj_lado_px;
  if (bh <= 0 || y < (int)gfx_h - bh || y >= (int)gfx_h || fs_ativa()) return 0;
  for (i = 0; i < BJ_MAX; i++) {
    int k, em = 0;
    if (!bj[i].usado) continue;
    for (k = 0; k < 2; k++)
      if (bj[i].x[k] >= 0 && x >= bj[i].x[k] - 3 && x < bj[i].x[k] + s + 3) em = 1;
    if (!em) continue;
    if (bj_nfila == BJ_FILA) bj_fila_tira(0);
    bj_fila[bj_nfila].pid = bj[i].pid;
    bj_fila[bj_nfila].id = bj[i].id;
    bj_fila[bj_nfila].botao = botao;
    bj_fila[bj_nfila].x = x;
    bj_fila[bj_nfila].y = y;
    bj_nfila++;
    if (bj[i].dica[0]) app_status_set(bj[i].dica);
    return 1;
  }
  return 0;
}

/* BOX minimizadas: um quadrado com o numero de cada uma, a esquerda da data.
 * Devolve o x que sobra para a bandeja. */
static int bx_barra(int xr, int xmin, int by, int bar_h, int scale, int tela) {
  int k, s = tb_lado(bar_h) - 4;
  if (s < 14) s = 14;
  bx_ilado = s;
  for (k = 0; k < BX_MAX; k++) bx_ix[k][tela] = -1;
  for (k = bx_n - 1; k >= 0; k--) {
    char num[2];
    int y = by + (bar_h - s) / 2, tw;
    if (!(bx[k].hid & 1) || !av_na_a(bx[k].av) || xr - s < xmin) continue;
    xr -= s;
    bx_ix[k][tela] = xr;
    num[0] = (char)('0' + bx[k].num);
    num[1] = 0;
    fill_round(xr, y, s, s, 5, gui_col(UI_ACCENT));
    fill_round(xr + 2, y + 2, s - 4, s - 4, 4, gui_col(UI_PANEL));
    if (wf_box_on()) {
      tw = (wfont_face_glyph(wf_box, (unsigned char)num[0])->adv + 128) >> 8;
      wf_text_f(wf_box, xr + (s - tw) / 2, y + (s - wfont_face_height(wf_box)) / 2, num,
                gui_col(UI_TEXT), 0);
    } else {
      draw_text_t(xr + (s - FONT_W) / 2, y + (s - glyph_rows()) / 2, num, gui_col(UI_TEXT), 1);
    }
    (void)scale;
    xr -= 8;
  }
  return xr;
}

/* Clique num numero de BOX na barra: traz a caixa de volta. 1 = era um. */
static int bx_barra_clique(int x, int y) {
  int k, t, bh = c_bar_h;
  if (!c_wins || bh <= 0 || y < (int)gfx_h - bh || y >= (int)gfx_h || fs_ativa()) return 0;
  for (k = 0; k < bx_n; k++)
    for (t = 0; t < 2; t++)
      if ((bx[k].hid & 1) && av_ve(bx[k].av) && bx_ix[k][t] >= 0 && x >= bx_ix[k][t] - 3 &&
          x < bx_ix[k][t] + bx_ilado + 3) {
        bx_volta(k, c_wins);
        return 1;
      }
  return 0;
}

static int av_barra(int xr, int xmin, int by, int bar_h, int tela);
static int av_barra_clique(int x, int y);
/* Fim de uma tela na barra (xr = borda direita): "mostrar desktop", hora,
 * data e bandeja, da direita para a esquerda, sem passar de xmin. */
static void bar_direita(int xr, int xmin, int by, int bar_h, int ty, int cw, int scale, int tela) {
  static const char* mon[12] = {"JAN", "FEV", "MAR", "ABR", "MAI", "JUN",
                                "JUL", "AGO", "SET", "OUT", "NOV", "DEZ"};
  int t, d, x = xr - sd_larg(bar_h) - 10 - 5 * cw;
  char clk[8];
  char dat[12];
  t = rtc_time();
  if (t >= 0 && t <= 235959) {
    int hh = t / 10000, mm = (t / 100) % 100;
    clk[0] = (char)('0' + (hh / 10) % 10);
    clk[1] = (char)('0' + hh % 10);
    clk[2] = ':';
    clk[3] = (char)('0' + (mm / 10) % 10);
    clk[4] = (char)('0' + mm % 10);
    clk[5] = 0;
    draw_text_t(x, ty, clk, gui_col(UI_TEXT), scale);
    d = rtc_date();
    if (d > 0) {
      int dd = d % 100, mo = (d / 100) % 100, n = 0;
      if (dd >= 10) dat[n++] = (char)('0' + dd / 10);
      dat[n++] = (char)('0' + dd % 10);
      dat[n++] = ' ';
      if (mo >= 1 && mo <= 12) {
        dat[n++] = mon[mo - 1][0];
        dat[n++] = mon[mo - 1][1];
        dat[n++] = mon[mo - 1][2];
      }
      dat[n] = 0;
      x -= 14 + n * cw;
      draw_text_t(x, ty, dat, gui_col(UI_DIM), scale);
    }
  }
  /* bandeja (SET BANDEJA=1), a esquerda da data */
  x = av_barra(x - 14, xmin, by, bar_h, tela);
  x = bx_barra(x - 14, xmin, by, bar_h, scale, tela);
  (void)bj_desenha(x, xmin, by, bar_h, scale, tela);
  {
    /* "Mostrar desktop" no canto direito: separador e uma telinha; aceso
     * enquanto as janelas estao escondidas por ele (estado 1). */
    int sw = sd_larg(bar_h), sx = xr - sw, on = sd_ligado();
    int gw = sw - 12 < 10 ? 10 : sw - 12, gh = gw * 2 / 3, t2 = scale > 1 ? 2 : 1;
    int gx = sx + (sw - gw) / 2, gy = by + (bar_h - gh) / 2 - 2;
    uint32_t c = gui_col(on ? UI_ACCENT : UI_DIM);
    fill_rect(sx, by + 6, 1, bar_h - 12, gui_col(UI_BORDER));
    if (on) fill_round(sx + 3, by + 4, sw - 6, bar_h - 8, 5, gui_col(UI_BORDER));
    fill_rect(gx, gy, gw, t2, c);
    fill_rect(gx, gy + gh - t2, gw, t2, c);
    fill_rect(gx, gy, t2, gh, c);
    fill_rect(gx + gw - t2, gy, t2, gh, c);
    if (on) fill_rect(gx + t2, gy + t2, gw - 2 * t2, gh - 2 * t2, gui_col(UI_ACCENT));
    fill_rect(gx + gw / 3, gy + gh + 2, gw - 2 * (gw / 3), t2, c);
    if (rec_ponto == 1) {
      /* gravando (kernel/rec.h): ponto vermelho no canto esquerdo de cima */
      int d = 4 * t2 + 2;
      fill_round(gx - d / 2, gy - d / 2, d, d, d / 2, gui_col(0xE8202A));   /* 0xRRGGBB -> tela */
    }
  }
}

/* Barra de tarefas: logo "S" (abre o menu), marca, programas e data/hora. */
static void draw_taskbar(int w, int h, int bar_h, int ch, int scale, int start_w) {
  int by = h - bar_h;
  int ty = by + (bar_h - ch) / 2;
  int lw = start_w > 0 ? start_w : 44;
  int cw = FONT_W * scale;

  int lx = ui_logo_x(w, lw);
  int ba = ui_th.modern && gfx_bochs && UI_BAR_A < 255 ? UI_BAR_A : 255;
  uint32_t stc = ui_th.start_text_on ? ui_th.start_text
                                     : ui_th.modern ? 0xFFFFFFu : UI_TEXT;
  if (fs_ativa()) return;   /* janela em tela cheia (F11) em foco: sem barra */
  if (ui_th.bar_g && gfx_bochs) {
    int j;   /* barra2: degrade de cima para baixo, como a do XP */
    for (j = 0; j < bar_h; j++)
      fill_rect_a(0, by + j, w, 1, gui_col(th_lerp(UI_BAR, ui_th.bar2, j, bar_h - 1)), ba);
  } else if (ba < 255) {
    fill_rect_a(0, by, w, bar_h, gui_col(UI_BAR), ba);
  } else {
    fill_rect(0, by, w, bar_h, gui_col(UI_BAR));
  }
  fill_rect(0, by, w, 1, gui_col(UI_BORDER));
  if (ui_th.start_on && ui_th.start_g && gfx_bochs) {
    /* iniciar/iniciar2: botao em degrade, cantos redondos (o verde do XP) */
    int bh = bar_h - 10, j, r = UI_RADIUS * 2 > bh ? bh / 2 : UI_RADIUS;
    for (j = 0; j < bh; j++) {
      int d = j < r ? round_inset(j, r) : j >= bh - r ? round_inset(bh - 1 - j, r) : 0;
      fill_rect(lx + d, by + 5 + j, lw - 2 * d, 1,
                gui_col(th_lerp(ui_th.start, ui_th.start2, j, bh - 1)));
    }
  } else {
    fill_round(lx, by + 5, lw, bar_h - 10, UI_RADIUS,
               gui_col(ui_th.start_on ? ui_th.start : UI_ACCENT));
  }
  if (ui_th.start_label[0]) {
    /* iniciarrotulo=SODOS: o nome vai dentro do botao, como o "Iniciar" do XP */
    const char* s = ui_th.start_label;
    int n = 0;
    while (s[n]) n++;
    if (wf_on())
      wf_text(lx + (lw - wfont_width(s)) / 2, by + (bar_h - wfont_height()) / 2, s,
              gui_col(stc), lx + lw - 2);
    else
      draw_text_t(lx + (lw - n * cw) / 2, ty, s, gui_col(stc), scale);
  } else {
    draw_text_t(lx + (lw - cw) / 2, by + (bar_h - ch) / 2, "S", gui_col(stc), scale);
    if (ui_menu_pos == 1)
      draw_text_t(lx - 14 - 5 * cw, ty, "SODOS", gui_col(UI_TEXT), scale);
    else
      draw_text_t(lx + lw + 14, ty, "SODOS", gui_col(UI_TEXT), scale);
  }

  {
    /* barratexto/barrafraco: a barra azul do XP pede texto claro, e o menu
     * (painel branco) continua com o texto escuro. So durante a barra. */
    uint32_t sv_text = UI_TEXT, sv_dim = UI_DIM;
    if (ui_th.bar_text_on) UI_TEXT = ui_th.bar_text;
    if (ui_th.bar_dim_on) UI_DIM = ui_th.bar_dim;
    {
      /* Tela estendida: relogio, bandeja e "mostrar desktop" no fim de cada tela */
      int x2 = tela2_x();
      if (x2) bar_direita(x2, x2 / 2, by, bar_h, ty, cw, scale, 0);
      bar_direita(w, x2 ? x2 + (w - x2) / 2 : w / 2, by, bar_h, ty, cw, scale, x2 ? 1 : 0);
    }
    tb_desenha(w, h, bar_h, scale);
    UI_TEXT = sv_text;
    UI_DIM = sv_dim;
  }
}

/* ---------------------------------------------------------------------------
 * Minimizar e restaurar (2026-11-26). A janela minimizada (min != 0) sai da
 * pintura, do clique e do foco, mas fica com o botao na barra (tracinho
 * apagado). O pedido (mn_minimiza / mn_restaura) muda o estado na hora e o
 * proximo quadro inteiro faz a animacao: guarda o fundo sem as janelas,
 * desenha cada uma sozinha, tira a foto e a mostra encolhendo ate o botao
 * dela na barra (ao restaurar, crescendo do botao ate o lugar), cada vez mais
 * transparente. Sem tela em memoria ou sem memoria, so muda o estado.
 * ------------------------------------------------------------------------- */
#define MN_MAX    12
#define MN_PASSOS 10
#define MN_MS     180   /* duracao da animacao inteira */

struct mn_foto {
  int wm, gw;       /* janela: indice em c_wins ou em gwins (-1 = nao e) */
  int z;
  int x, y, w, h;   /* pedaco da janela na tela, acima da barra */
  int bx, by, bs;   /* botao do programa na barra */
  uint32_t* pix;    /* w x h, palavras do quadro; DC_CLEAR = fundo (canto redondo) */
};

static struct {
  int pede;   /* o proximo quadro inteiro anima */
  int abre;   /* 1 = restaurar (botao -> janela), 0 = minimizar */
  int n;
  struct mn_foto f[MN_MAX];
  uint32_t* bg;
} mn;

/* Foco para a janela visivel mais da frente (nenhuma: foco nenhum). Os
 * paineis (WINTAB, IA) nao entram: nao tomam o teclado sozinhos. */
static void mn_focus_top(void) {
  int i, bz = -1, bw = -1, bg = -1;
  for (i = 0; c_wins && i < WM_MAX; i++) {
    struct wm_win* w = &c_wins[i];
    if (!w->used || w->min || run_hidden(w) || w->z <= bz) continue;
    bz = w->z;
    bw = i;
    bg = -1;
  }
  for (i = 0; gwins && i < GUI_MAX; i++) {
    struct gui_win* g = &gwins[i];
    if (!g->open || g->min || g->panel || g->z <= bz) continue;
    bz = g->z;
    bg = i;
    bw = -1;
  }
  gui_focus = bg;
  gui_stole = 0;
  if (c_focus) *c_focus = bw;
  win_api_dirty = 1;
}

/* Fim do pedido: as restauradas aparecem de verdade e ganham o foco. */
static void mn_fim(void) {
  int i, abriu = 0;
  for (i = 0; i < mn.n; i++) {
    struct mn_foto* f = &mn.f[i];
    if (mn.abre) {
      if (f->wm >= 0 && c_wins && c_wins[f->wm].used) c_wins[f->wm].min = 0;
      if (f->gw >= 0 && gwins && gwins[f->gw].open) gwins[f->gw].min = 0;
      abriu = 1;
    }
    if (f->pix) ufree(f->pix);
    f->pix = 0;
  }
  if (mn.bg) ufree(mn.bg);
  mn.bg = 0;
  mn.n = 0;
  mn.pede = 0;
  if (abriu) mn_focus_top();
  win_api_dirty = 1;
}

/* Poe a janela no pedido. Pedido no outro sentido ainda sem quadro: termina
 * antes, sem animar. 0 = nao coube (quem chama muda o estado sem animar). */
static int mn_add(int wm, int gw, int abre) {
  struct mn_foto* f;
  int i;
  if (mn.pede && mn.abre != abre) mn_fim();
  for (i = 0; i < mn.n; i++)
    if (mn.f[i].wm == wm && mn.f[i].gw == gw) return 1;
  if (mn.n >= MN_MAX) return 0;
  f = &mn.f[mn.n++];
  f->wm = wm;
  f->gw = gw;
  f->pix = 0;
  mn.abre = abre;
  mn.pede = 1;
  win_api_dirty = 1;
  return 1;
}

/* como: 1 = botao "_" ou clique na barra, 2 = "mostrar desktop" */
static void mn_minimiza(int wm, int gw, int como) {
  if (wm >= 0 && c_wins && wm < WM_MAX && c_wins[wm].used && !c_wins[wm].min) {
    c_wins[wm].min = como;
  } else if (gw >= 0 && gwins && gw < GUI_MAX && gwins[gw].open && !gwins[gw].panel &&
             !gwins[gw].min) {
    gwins[gw].min = como;
  } else {
    return;
  }
  (void)mn_add(wm, gw, 0);
  mn_focus_top();
}

/* sobe: 1 = vem para a frente (clique na barra); 0 = fica onde estava na
 * pilha (o "mostrar desktop" devolvendo todas). A janela continua min ate o
 * fim da animacao: o fundo da foto e sem ela. */
static void mn_restaura(int wm, int gw, int sobe) {
  if (wm >= 0 && c_wins && wm < WM_MAX && c_wins[wm].used && c_wins[wm].min) {
    if (sobe) c_wins[wm].z = ++zseq;
    if (!mn_add(wm, -1, 1)) {
      c_wins[wm].min = 0;
      mn_focus_top();
    }
  } else if (gw >= 0 && gwins && gw < GUI_MAX && gwins[gw].open && gwins[gw].min) {
    if (sobe) gwins[gw].z = ++zseq;
    if (!mn_add(-1, gw, 1)) {
      gwins[gw].min = 0;
      mn_focus_top();
    }
  }
}

/* No quadro inteiro ja montado (sem as janelas do pedido, que estao min):
 * guarda o fundo e tira a foto de cada janela desenhada sozinha sobre ele,
 * apagando-a em seguida. A pagina em montagem termina igual ao fundo.
 * 0 = nao da para animar. */
static int mn_fotos(int title_h, int scale, uint32_t col_win, uint32_t col_title,
                    uint32_t col_white, uint32_t col_black, uint32_t col_btn,
                    uint32_t col_inactive) {
  uint32_t y;
  int i, j, top = -1, ok = 0;
  int ylim = (int)gfx_h - (c_bar_h > 0 ? c_bar_h : 0);
  char key[TB_KEY];
  if (!gfx_bochs || (!gfx_dbuf && !gfx_back) || !um_ready() || dc.on || dc.capture || !c_wins)
    return 0;
  mn.bg = (uint32_t*)umalloc_owned(gfx_w * gfx_h * 4u, 0);
  if (!mn.bg) return 0;
  for (y = 0; y < gfx_h; y++)
    dc_copy(mn.bg + y * gfx_w, (const volatile uint32_t*)gfx_at(0, (int)y), gfx_w);
  /* de tras para a frente: a animacao desenha nesta ordem */
  for (i = 0; i < mn.n; i++) {
    struct mn_foto* f = &mn.f[i];
    f->z = f->wm >= 0 ? c_wins[f->wm].z : gwins[f->gw].z;
    if (f->z > top) top = f->z;
  }
  for (i = 1; i < mn.n; i++) {
    struct mn_foto t = mn.f[i];
    for (j = i; j > 0 && mn.f[j - 1].z > t.z; j--) mn.f[j] = mn.f[j - 1];
    mn.f[j] = t;
  }
  for (i = 0; i < mn.n; i++) {
    struct mn_foto* f = &mn.f[i];
    int wx, wy, ww, wh, x0, y0, x1, y1, r, c;
    if (f->wm >= 0) {
      struct wm_win* w = &c_wins[f->wm];
      if (!w->used || run_hidden(w)) continue;
      wx = w->x;
      wy = w->y;
      ww = w->w;
      wh = w->h;
      wm_draw_window(w, f->z == top, title_h, scale, col_win, col_title, col_white, col_black,
                     col_btn, col_inactive);
      tb_key_wm(w, key);
    } else {
      struct gui_win* g = &gwins[f->gw];
      if (!g->open) continue;
      wx = g->ox;
      wy = g->oy;
      ww = g->cw;
      wh = g->title_h + g->ch;
      gui_draw_frame(g, f->z == top, col_title, col_white, col_black, col_btn, col_inactive);
      tb_key_gui(f->gw, key);
    }
    x0 = wx < 0 ? 0 : wx;
    y0 = wy < 0 ? 0 : wy;
    x1 = wx + ww > (int)gfx_w ? (int)gfx_w : wx + ww;
    y1 = wy + wh > ylim ? ylim : wy + wh;
    if (x1 - x0 >= 4 && y1 - y0 >= 4)
      f->pix = (uint32_t*)umalloc_owned((uint32_t)(x1 - x0) * (uint32_t)(y1 - y0) * 4u, 0);
    if (f->pix) {
      f->x = x0;
      f->y = y0;
      f->w = x1 - x0;
      f->h = y1 - y0;
      for (r = 0; r < f->h; r++) {
        const volatile uint32_t* src = (const volatile uint32_t*)gfx_at(x0, y0 + r);
        uint32_t* dst = f->pix + r * f->w;
        const uint32_t* bg = mn.bg + (uint32_t)(y0 + r) * gfx_w + (uint32_t)x0;
        dc_copy(dst, src, (uint32_t)f->w);
        /* cantos redondos da barra de titulo: ali e fundo */
        if (y0 + r - wy < UI_RADIUS)
          for (c = 0; c < f->w; c++)
            if (dst[c] == bg[c]) dst[c] = DC_CLEAR;
      }
      (void)tb_botao(key, &f->bx, &f->by, &f->bs);
      ok = 1;
    }
    /* apaga a janela (inclusive o que caiu sobre a barra) */
    if (y0 < (int)gfx_h && x0 < x1) {
      int ye = wy + wh > (int)gfx_h ? (int)gfx_h : wy + wh;
      for (r = y0; r < ye; r++)
        dc_copy((volatile uint32_t*)gfx_at(x0, r), mn.bg + (uint32_t)r * gfx_w + (uint32_t)x0,
                (uint32_t)(x1 - x0));
    }
  }
  return ok;
}

/* a e 0..256 */
static inline uint32_t mn_mist(uint32_t s, uint32_t d, uint32_t a) {
  uint32_t rb = (((s & 0xFF00FFu) * a + (d & 0xFF00FFu) * (256u - a)) >> 8) & 0xFF00FFu;
  uint32_t g = (((s & 0x00FF00u) * a + (d & 0x00FF00u) * (256u - a)) >> 8) & 0x00FF00u;
  return rb | g | (d & 0xFF000000u);
}

/* Foto f reduzida (vizinho mais perto) para rw x rh em (rx,ry), com alfa a. */
static void mn_desenha(const struct mn_foto* f, int rx, int ry, int rw, int rh, uint32_t a) {
  int r, c, r0, r1, c0, c1;
  uint64_t sx_step, sy_step;
  if (rw < 1 || rh < 1 || !f->pix) return;
  sx_step = ((uint64_t)f->w << 16) / (uint64_t)rw;
  sy_step = ((uint64_t)f->h << 16) / (uint64_t)rh;
  r0 = ry < 0 ? 0 : ry;
  r1 = ry + rh > (int)gfx_h ? (int)gfx_h : ry + rh;
  c0 = rx < 0 ? 0 : rx;
  c1 = rx + rw > (int)gfx_w ? (int)gfx_w : rx + rw;
  for (r = r0; r < r1; r++) {
    uint64_t sy = ((uint64_t)(r - ry) * sy_step) >> 16;
    const uint32_t* src = f->pix + (uint32_t)(sy < (uint64_t)f->h ? sy : (uint64_t)(f->h - 1)) * f->w;
    volatile uint32_t* out = (volatile uint32_t*)gfx_at(0, r);
    uint64_t sx = (uint64_t)(c0 - rx) * sx_step;
    for (c = c0; c < c1; c++, sx += sx_step) {
      uint32_t s = src[(sx >> 16) < (uint64_t)f->w ? (sx >> 16) : (uint64_t)(f->w - 1)];
      if (s == DC_CLEAR) continue;
      out[c] = a >= 256u ? s : mn_mist(s, out[c], a);
    }
  }
}

/* Toca a animacao (bloqueia uns MN_MS ms). Cada passo: fundo guardado, as
 * fotos no tamanho do passo, cursor, apresentar. */
static void mn_toca(int mx, int my, uint32_t col_cursor) {
  int k, i, bx0 = (int)gfx_w, by0 = (int)gfx_h, bx1 = 0, by1 = 0;
  uint32_t t0 = (uint32_t)irq_ticks();
  for (i = 0; i < mn.n; i++) {
    struct mn_foto* f = &mn.f[i];
    if (!f->pix) continue;
    dc_grow(&bx0, &by0, &bx1, &by1, f->x, f->y, f->w, f->h);
    dc_grow(&bx0, &by0, &bx1, &by1, f->bx, f->by, f->bs, f->bs);
  }
  if (bx0 < 0) bx0 = 0;
  if (by0 < 0) by0 = 0;
  if (bx1 > (int)gfx_w) bx1 = (int)gfx_w;
  if (by1 > (int)gfx_h) by1 = (int)gfx_h;
  if (bx0 >= bx1 || by0 >= by1) return;
  for (k = 0; k <= MN_PASSOS; k++) {
    int p = k * 256 / MN_PASSOS;
    int e = p * p * (768 - 2 * p) / 65536;   /* suave no comeco e no fim, 0..256 */
    uint32_t a, y;
    if (mn.abre) e = 256 - e;                /* 0 = janela, 256 = botao */
    a = (uint32_t)(256 - e * 3 / 4);
    gfx_frame_begin();
    /* Os dois primeiros quadros refazem a tela toda: com pagina dupla a
     * outra pagina ainda tem o quadro de antes do pedido. */
    if (k <= 1) {
      for (y = 0; y < gfx_h; y++)
        dc_copy((volatile uint32_t*)gfx_at(0, (int)y), mn.bg + y * gfx_w, gfx_w);
    } else {
      for (y = (uint32_t)by0; y < (uint32_t)by1; y++)
        dc_copy((volatile uint32_t*)gfx_at(bx0, (int)y), mn.bg + y * gfx_w + (uint32_t)bx0,
                (uint32_t)(bx1 - bx0));
    }
    for (i = 0; i < mn.n; i++) {
      const struct mn_foto* f = &mn.f[i];
      int tw = f->bs, th = f->bs, cx, cy;
      if (!f->pix) continue;
      /* no botao, mantendo a proporcao da janela */
      if (f->w >= f->h) th = f->bs * f->h / f->w;
      else tw = f->bs * f->w / f->h;
      if (tw < 2) tw = 2;
      if (th < 2) th = 2;
      cx = f->bx + (f->bs - tw) / 2;
      cy = f->by + (f->bs - th) / 2;
      mn_desenha(f, f->x + (cx - f->x) * e / 256, f->y + (cy - f->y) * e / 256,
                 f->w + (tw - f->w) * e / 256, f->h + (th - f->h) * e / 256, a);
    }
    if (gpu_drv) {
      /* os dois primeiros saem inteiros (o quadro do pedido pode ter vindo
       * com need_draw == 2 e so as areas sujas); depois so o retangulo */
      gfx_frame_dmg = k > 1;
      if (k > 1) gfx_dmg_add(bx0, by0, bx1 - bx0, by1 - by0);
    }
    cursor_saved = 0;
    cursor_redraw_at(mx, my, col_cursor);
    gfx_frame_end();
    while ((uint32_t)irq_ticks() - t0 < (uint32_t)(MN_MS * (k + 1) / (MN_PASSOS + 1)))
      __asm__ volatile("pause");
  }
}

/* ---------------------------------------------------------------------------
 * Areas de trabalho virtuais (2026-12-11, docs/AREAS.md): AV_N areas, e o
 * monitor mostra uma (av_at). Cada janela tem a sua (av_de); a das outras areas
 * fica com min = AV_MIN0, e assim a pintura, o clique, o foco e a placa a deixam
 * de fora, como uma minimizada. O programa continua rodando.
 *   Ctrl+Win+setas, Win+1..4   mostra outra area
 *   Win+Shift+1..4             leva a janela em foco (e a BOX dela) para la
 * Tudo estatico novo: so com boot, sem TROCA.
 * ------------------------------------------------------------------------- */
static uint8_t av_de[BX_JAN];
static int av_pede;         /* comando AREA n: n, o laco do WIN atende */
static int av_ix[2] = {-1, -1};   /* x dos quadradinhos na barra de cada tela (-1 = nao ha) */
static int av_lw;           /* largura de um */
#define AV_VAO 5

static uint8_t* av_jan(int i) { return &av_de[i]; }

/* Dois monitores (tela estendida): a tela da esquerda e a principal e nao troca
 * de area; so a da direita mostra as AV_N areas. Uma janela (ou BOX) a vista
 * com o centro na esquerda fica com AV_PRINC; levada para a direita, passa a
 * ser da area do monitor (av_reclassifica). O x onde comeca a tela das areas;
 * 0 = uma tela so, ou areas=juntas no [video] do SODOS.CFG (as duas trocam). */
static int av_x2(void) {
  int x2 = tela2_x();
#ifdef AV_TESTE_X2   /* so no teste do QEMU: finge a segunda tela na metade da direita */
  if (!x2) x2 = (int)gfx_w / 2;
#endif
  return x2 && !gpu_areas_juntas() ? x2 : 0;
}

/* a area a aparece no monitor agora */
static int av_ve(int a) { return a == av_at || a == AV_PRINC || a == AV_TODAS; }

/* a area que esta sendo pintada: a do monitor, ou a do print em curso */
static int av_vista(void) { return bx_so >= BX_MAX ? bx_so - BX_MAX : av_at; }
/* o que esta na area a entra na pintura de agora (o print de uma area nao leva
 * a tela principal) */
static int av_na_a(int a) {
  return a == AV_TODAS || a == av_vista() || (a == AV_PRINC && bx_so < BX_MAX);
}
static int av_na(int i) { return av_na_a(av_de[i]); }
/* a area (+ 1) de quem esta na tela principal e a do monitor */
static int av_um(int a) { return (a == AV_PRINC ? av_at : a) + 1; }

static void av_inicio(void) {
  int i;
  av_at = av_pede = 0;
  av_ix[0] = av_ix[1] = -1;
  for (i = 0; i < BX_JAN; i++) av_de[i] = 0;
}

/* o min da janela i (0 = a vaga esta vazia) */
static int* av_min(int i) {
  if (i < WM_MAX) return c_wins && c_wins[i].used ? &c_wins[i].min : 0;
  return gwins && gwins[i - WM_MAX].open ? &gwins[i - WM_MAX].min : 0;
}

/* a janela i some ou volta conforme a area dela */
static void av_acerta(int i) {
  int* m = av_min(i);
  if (!m || av_de[i] == AV_TODAS) return;
  if (av_de[i] == AV_PRINC) {
    if (*m == AV_MIN0) *m = 0;
    return;
  }
  if (av_de[i] != av_at) {
    if (!*m) *m = AV_MIN0;
  } else if (*m == AV_MIN0) {
    *m = 0;
  }
}

static void av_diz(const char* t, int a) {
  char s[48];
  int n = 0;
  while (*t && n < (int)sizeof(s) - 2) s[n++] = *t++;
  s[n++] = (char)('1' + a);
  s[n] = 0;
  app_status_set(s);
}

/* Dois monitores: a janela i, que nao esta numa BOX, vai para a tela das areas
 * se o centro dela esta na principal. */
static void av_pra_direita(int i, int x2) {
  struct bx_jan j;
  if (!x2 || bx_elo[i] || !bx_janela(i, c_wins, &j) || *j.x + j.w / 2 >= x2) return;
  *j.x += x2;
  if (*j.x + j.w > (int)gfx_w && j.w <= (int)gfx_w - x2) *j.x = (int)gfx_w - j.w;
}

/* ... e a BOX k, com as janelas dela */
static void av_box_pra_direita(int k, int x2) {
  struct bx_jan j;
  int i;
  if (!x2 || k < 0 || k >= bx_n || bx[k].x + bx[k].w / 2 >= x2) return;
  bx[k].x += x2;
  for (i = 0; i < BX_JAN; i++)
    if (bx_elo[i] == k + 1 && bx_janela(i, c_wins, &j)) *j.x += x2;
}

/* A janela em foco (BX_JAN; -1 = nenhuma) */
static int av_foco(void) {
  return gui_focus >= 0 ? WM_MAX + gui_focus : c_focus ? *c_focus : -1;
}

/* O monitor passa a mostrar a area n. Com dois monitores, so a tela da direita
 * troca: o que a area n deixou na esquerda vai para a direita, e o foco fica
 * na janela da tela principal em que o usuario esta. */
static void av_vai(int n) {
  int i, x2 = av_x2(), f;
  if (n < 0 || n >= AV_N || n == av_at || !c_wins) return;
  if (mn.pede || mn.n) mn_fim();   /* uma animacao no meio poria min = 0 depois */
  for (i = 0; x2 && i < BX_JAN; i++)
    if (av_de[i] == n) av_pra_direita(i, x2);
  for (i = 0; x2 && i < bx_n; i++)
    if (bx[i].av == n) av_box_pra_direita(i, x2);
  av_at = n;
  for (i = 0; i < BX_JAN; i++) av_acerta(i);
  for (i = 0; i < bx_n; i++) bx[i].hid = (bx[i].hid & 1) | (!av_ve(bx[i].av) ? 2 : 0);
  bx_sel = -1;
  f = av_foco();
  if (!(x2 && f >= 0 && f < BX_JAN && av_de[f] == AV_PRINC && av_min(f) && !*av_min(f)))
    mn_focus_top();
  av_diz(x2 ? "tela da direita: area " : "area ", n);
  win_api_dirty = 1;
}

/* A cada volta do laco, com dois monitores: a janela (ou BOX) a vista com o
 * centro na tela da esquerda fica na principal (AV_PRINC); com o centro na da
 * direita, na area do monitor. Uma tela so: a principal volta a ser uma area. */
static void av_reclassifica(void) {
  struct bx_jan j;
  int i, k, x2 = av_x2(), novo;
  for (k = 0; k < bx_n; k++) {
    if (bx[k].av != AV_PRINC && bx[k].av != av_at) continue;
    novo = x2 && !(bx[k].hid & 1) && bx[k].x + bx[k].w / 2 < x2 ? AV_PRINC
         : x2 && (bx[k].hid & 1) ? bx[k].av : av_at;
    if (novo == bx[k].av) continue;
    bx[k].av = novo;
    for (i = 0; i < BX_JAN; i++)
      if (bx_elo[i] == k + 1 && av_de[i] != AV_TODAS) av_de[i] = (uint8_t)novo;
    win_api_dirty = 1;
  }
  for (i = 0; i < BX_JAN; i++) {
    if (av_de[i] != AV_PRINC && av_de[i] != av_at) continue;
    if (!x2) {
      if (av_de[i] == AV_PRINC) av_de[i] = (uint8_t)av_at;
      continue;
    }
    /* a minimizada fica onde estava; a da BOX segue a BOX */
    if (bx_elo[i] || !bx_janela(i, c_wins, &j) || *j.min) continue;
    novo = *j.x + j.w / 2 < x2 ? AV_PRINC : av_at;
    if (novo != av_de[i]) {
      av_de[i] = (uint8_t)novo;
      win_api_dirty = 1;
    }
  }
}

/* Leva para a area n a janela em foco, com os dialogos do programa; a que esta
 * numa BOX vai com a BOX inteira. O monitor fica onde esta. */
static void av_leva(int n) {
  struct bx_jan j;
  int i, k, dono = 0, f = av_foco(), x2 = av_x2(), princ;
  if (n < 0 || n >= AV_N || f < 0 || !bx_janela(f, c_wins, &j)) return;
  if (av_de[f] == AV_TODAS) return;
  /* dois monitores: a da tela principal vai para a da direita, na area n */
  princ = x2 && av_de[f] == AV_PRINC;
  if (n == av_at && !princ) return;
  if (mn.pede || mn.n) mn_fim();
  k = bx_elo[f] - 1;
  if (k >= 0 && k < bx_n) {
    if (princ) av_box_pra_direita(k, x2);
    bx[k].av = n;
    if (n != av_at) bx[k].hid |= 2;
    bx_sel = -1;
  } else {
    k = -1;
    for (i = 0; f >= WM_MAX && i < GUI_MAX; i++)   /* ha um dialogo: vao todas */
      if (gwins[i].open && gwins[i].pid == gwins[f - WM_MAX].pid &&
          (gwins[i].estilo & GUI_EST_MODELO))
        dono = 1;
  }
  for (i = 0; i < BX_JAN; i++) {
    if (!av_min(i) || av_de[i] == AV_TODAS) continue;
    if (i != f && !(k >= 0 && bx_elo[i] == k + 1) &&
        !(dono && i >= WM_MAX && !gwins[i - WM_MAX].panel &&
          gwins[i - WM_MAX].pid == gwins[f - WM_MAX].pid))
      continue;
    if (princ && k < 0) av_pra_direita(i, x2);
    av_de[i] = (uint8_t)n;
    av_acerta(i);
  }
  mn_focus_top();
  av_diz(k >= 0 ? (princ ? "BOX levada para a direita, area " : "BOX levada para a area ")
                : (princ ? "janela levada para a direita, area " : "janela levada para a area "),
         n);
  win_api_dirty = 1;
}

/* A cada volta do laco do WIN: a janela de outra area que alguem trouxe para a
 * frente (min 0) leva o monitor ate ela. A janela de saida de um programa segue
 * a do programa. */
static void av_vigia(void) {
  int i, t, m = -1, mz = 0;
  if (av_pede) {
    i = av_pede - 1;
    av_pede = 0;
    av_vai(i);
  }
  av_reclassifica();
  for (i = 0; i < BX_JAN; i++) {
    int z, *p;
    if (av_de[i] == AV_TODAS || !(p = av_min(i)) || (av_ve(av_de[i]) && *p != AV_MIN0)) continue;
    if (i < WM_MAX && run_hidden(&c_wins[i])) {
      for (t = 0; t < task_n; t++)
        if (gtasks[t].used && gtasks[t].run == &c_wins[i] && gtasks[t].gid >= 0 &&
            gtasks[t].gid < GUI_MAX && av_de[WM_MAX + gtasks[t].gid] != AV_TODAS)
          av_de[i] = av_de[WM_MAX + gtasks[t].gid];
      av_acerta(i);
      continue;
    }
    if (*p) {
      av_acerta(i);
      continue;
    }
    z = i < WM_MAX ? c_wins[i].z : gwins[i - WM_MAX].z;
    if (m < 0 || z > mz) {
      m = i;
      mz = z;
    }
  }
  if (m >= 0) av_vai(av_de[m]);
}

/* quantas janelas a area a tem */
static int av_quantas(int a) {
  struct bx_jan j;
  int i, n = 0;
  for (i = 0; i < BX_JAN; i++)
    if (av_de[i] == a && bx_janela(i, c_wins, &j)) n++;
  return n;
}

/* A area (+ 1) da janela do Command c. 0 = nao tem. */
static int av_do_command(const struct cmd_con* c) {
  int i;
  for (i = 0; c && c_wins && i < WM_MAX; i++)
    if (c_wins[i].used && c_wins[i].kind == WM_KIND_CMD &&
        c_wins[i].st == (struct app_state*)(void*)c)
      return av_um(av_de[i]);
  return 0;
}

/* A area (+ 1) do programa pid, na tarefa ti: a da janela dele em foco, a de
 * outra dele e, sem so_dele, a de quem o abriu. 0 = ninguem tem janela. */
static int av_do_prog(uint32_t pid, int ti, int so_dele) {
  int i, volta, r;
  for (volta = 0; gwins && pid && volta < (so_dele ? 2 : 3); volta++)
    for (i = 0; i < GUI_MAX; i++) {
      if (!gwins[i].open || gwins[i].panel || av_de[WM_MAX + i] == AV_TODAS) continue;
      if (volta == 0 && (i != gui_focus || gwins[i].pid != pid)) continue;
      if (volta == 1 && gwins[i].pid != pid) continue;
      if (volta == 2 && !mod_chain_has(pid, gwins[i].pid)) continue;
      return av_um(av_de[WM_MAX + i]);
    }
  if (so_dele) return 0;
  r = av_do_command(gtasks[ti].con);
  if (!r && gtasks[ti].run && c_wins) r = av_um(av_de[gtasks[ti].run - c_wins]);
  return r;
}

/* Quem pede (pids v, ou o Command c) tem janela so em areas que o monitor nao
 * mostra: o numero (AV_NUM) da area dele. 0 = esta no monitor, ou nao tem. */
static int av_de_quem(const uint32_t* v, int n, const struct cmd_con* c) {
  int i, q, r = av_do_command(c);
  for (q = 0; !r && q < n; q++) {
    for (i = 0; gwins && i < GUI_MAX; i++) {
      if (!gwins[i].open || gwins[i].panel || !bv_parente(v[q], gwins[i].pid)) continue;
      if (av_ve(av_de[WM_MAX + i])) return 0;
      r = av_de[WM_MAX + i] + 1;
    }
    for (i = 0; !r && gtasks && i < task_n; i++)
      if (gtasks[i].used && gtasks[i].con && bv_parente(v[q], gtasks[i].cpu.pid))
        r = av_do_command(gtasks[i].con);
  }
  return r && r - 1 != av_at && r <= AV_N ? AV_NUM(r - 1) : 0;
}

/* Os quadradinhos das areas na barra, a esquerda da data: cheio = a que o
 * monitor mostra; claro = tem janelas. Devolve o x que sobra. */
static int av_barra(int xr, int xmin, int by, int bar_h, int tela) {
  int a, w = tb_lado(bar_h) * 5 / 8, h, y;
  if (w < 8) w = 8;
  h = w * 11 / 16;
  y = by + (bar_h - h) / 2;
  av_lw = w;
  av_ix[tela] = -1;
  /* dois monitores: a tela principal nao troca, os quadradinhos so na direita */
  if (tela == 0 && av_x2()) return xr;
  if (xr - AV_N * (w + AV_VAO) < xmin) return xr;
  xr -= AV_N * (w + AV_VAO) - AV_VAO;
  av_ix[tela] = xr;
  for (a = 0; a < AV_N; a++) {
    int x = xr + a * (w + AV_VAO), b = w > 12 ? 2 : 1, q = av_quantas(a);
    uint32_t c = gui_col(a == av_vista() ? UI_ACCENT : q ? UI_TEXT : UI_DIM);
    if (a == av_vista()) {
      fill_round(x, y, w, h, 2, c);
      continue;
    }
    fill_rect(x, y, w, b, c);
    fill_rect(x, y + h - b, w, b, c);
    fill_rect(x, y, b, h, c);
    fill_rect(x + w - b, y, b, h, c);
    if (q) fill_rect(x + w / 4, y + h / 3, w / 2, h / 3, c);   /* uma janelinha dentro */
  }
  return xr;
}

/* Clique num quadradinho da barra. 1 = era um. */
static int av_barra_clique(int x, int y) {
  int t, d, bh = c_bar_h;
  if (!c_wins || bh <= 0 || y < (int)gfx_h - bh || y >= (int)gfx_h || fs_ativa()) return 0;
  for (t = 0; t < 2; t++) {
    if (av_ix[t] < 0) continue;
    d = x - av_ix[t] + AV_VAO / 2;
    if (d < 0 || d >= AV_N * (av_lw + AV_VAO)) continue;
    av_vai(d / (av_lw + AV_VAO));
    return 1;
  }
  return 0;
}

/* Comando AREA. op 0: a area do monitor (1..AV_N); 1: mostra a area n; 2:
 * quantas janelas a area n tem. -1 = nao ha essa area, ou o WIN nao abriu. */
int win_area(int op, int n) {
  if (!c_wins) return -1;
  if (op == 0) return av_at + 1;
  if (n < 1 || n > AV_N) return -1;
  if (op == 2) return av_quantas(n - 1);
  av_pede = n;
  win_api_dirty = 1;
  return 0;
}

/* Win+1..4, Win+Shift+1..4 e Ctrl+Win+setas (sc = o scancode). preso: o botao do
 * mouse esta apertado (um arrasto no meio segura a troca). */
static void av_tecla(uint8_t sc, int shift, int preso) {
  if (preso || note_dlg || bxd_tipo) return;
  if (sc == 0x4B || sc == 0x4D) av_vai(av_at + (sc == 0x4D ? 1 : -1));
  else if (shift) av_leva(sc - 0x02);
  else av_vai(sc - 0x02);
}

/* ---- "Mostrar desktop" (canto direito da barra) --------------------------- */
static int sd_larg(int bar_h) {
  int s = bar_h * 3 / 4;
  return s < 14 ? 14 : s;
}

static int sd_vistas(void) {
  int i, n = 0;
  for (i = 0; c_wins && i < WM_MAX; i++)
    if (c_wins[i].used && !c_wins[i].min && !run_hidden(&c_wins[i])) n++;
  for (i = 0; gwins && i < GUI_MAX; i++)
    if (gwins[i].open && !gwins[i].min && !gwins[i].panel) n++;
  return n;
}

static int sd_escondidas(void) {
  int i, n = 0;
  for (i = 0; c_wins && i < WM_MAX; i++)
    if (c_wins[i].used && c_wins[i].min == 2 && av_na(i)) n++;
  for (i = 0; gwins && i < GUI_MAX; i++)
    if (gwins[i].open && gwins[i].min == 2 && av_na(WM_MAX + i)) n++;
  return n;
}

/* Estado 1: nenhuma janela a vista e ha janelas que o botao escondeu. */
static int sd_ligado(void) { return sd_vistas() == 0 && sd_escondidas() > 0; }

/* Estado 0 -> 1: esconde todas as janelas a vista (as que ele escondeu antes
 * e ninguem trouxe de volta viram minimizadas comuns). 1 -> 0: devolve as que
 * ele escondeu, na mesma ordem da pilha. */
static void sd_alterna(void) {
  int i;
  if (sd_vistas() > 0) {
    for (i = 0; c_wins && i < WM_MAX; i++)
      if (c_wins[i].used && c_wins[i].min == 2 && av_na(i)) c_wins[i].min = 1;
    for (i = 0; gwins && i < GUI_MAX; i++)
      if (gwins[i].open && gwins[i].min == 2 && av_na(WM_MAX + i)) gwins[i].min = 1;
    for (i = 0; c_wins && i < WM_MAX; i++)
      if (c_wins[i].used && !c_wins[i].min && !run_hidden(&c_wins[i])) mn_minimiza(i, -1, 2);
    for (i = 0; gwins && i < GUI_MAX; i++)
      if (gwins[i].open && !gwins[i].min && !gwins[i].panel) mn_minimiza(-1, i, 2);
    serial_puts("[visual] mostrar desktop: 1\n");
  } else {
    for (i = 0; c_wins && i < WM_MAX; i++)
      if (c_wins[i].used && c_wins[i].min == 2 && av_na(i)) mn_restaura(i, -1, 0);
    for (i = 0; gwins && i < GUI_MAX; i++)
      if (gwins[i].open && gwins[i].min == 2 && av_na(WM_MAX + i)) mn_restaura(-1, i, 0);
    serial_puts("[visual] mostrar desktop: 0\n");
  }
  win_api_dirty = 1;
}

/* Clique esquerdo no canto da barra. 1 = era o botao. */
static int sd_clique(int x, int y) {
  int bh = c_bar_h;
  int x2 = tela2_x();
  if (!c_wins || bh <= 0 || y < (int)gfx_h - bh || fs_ativa()) return 0;
  if (x < (int)gfx_w - sd_larg(bh) && !(x2 && x >= x2 - sd_larg(bh) && x < x2)) return 0;
  sd_alterna();
  return 1;
}

/* ---------------------------------------------------------------------------
 * Tecla Win: WINMENU.EXE (D:\SODOS), busca num painel transparente da metade
 * da tela para baixo. O primeiro aperto abre o programa; depois ele fica na
 * memoria parado em k_winmenu(WK_ESPERA) (sem CPU) e os apertos seguintes so
 * o acordam (wk_seq), como o WINTAB. Abrir mostra o desktop (sd_alterna);
 * apertar de novo (ou Esc no menu) fecha e devolve as janelas que ele
 * escondeu. Uma janela que aparece (programa aberto pelo menu ou pelos
 * icones, que o painel deixa clicar) fecha o menu.
 * ------------------------------------------------------------------------- */
#define WK_ESPERA 0   /* arg = seq: espera a proxima tecla (ate 60 s); -1 so le */
#define WK_FECHOU 1   /* o painel fechou; arg 1 = devolver as janelas escondidas */
#define WK_BARRA  2   /* altura da barra de tarefas */

static volatile int wk_seq;   /* +1 a cada tecla Win que abre o menu */
static int wk_escondeu;       /* este menu escondeu as janelas (fechar devolve) */
static int wk_fechando;       /* GUI_EV_CLOSE ja mandado ao painel */
static int wk_held, wk_outra; /* Win apertada; outra tecla no meio (Win+X) */
static int wk_limpo;          /* so modificadores desde o Win (Win+Shift+Enter) */
static int ce_held;           /* Ctrl+Esc apertado: repeticao nao reabre, soltar engole */
static uint32_t wk_t_abriu;   /* tique em que o WINMENU.EXE foi aberto (0 = nunca) */

/* Painel aberto do WINMENU (-1 = nenhum). */
static int wk_gid(void) {
  int g;
  if (!gwins || !wk_res_alive()) return -1;
  g = gtasks[wk_res_task].gid;
  return g >= 0 && g < GUI_MAX && gwins[g].open ? g : -1;
}

/* Painel aberto do LAUNCHER (-1 = nenhum). */
static int la_gid(void) {
  int g;
  if (!gwins || !la_res_alive()) return -1;
  g = gtasks[la_res_task].gid;
  return g >= 0 && g < GUI_MAX && gwins[g].open ? g : -1;
}

static void wk_volta(int devolve) {
  if (devolve && wk_escondeu && sd_ligado()) sd_alterna();
  wk_escondeu = 0;
}

/* A tecla Win sozinha: abre o menu (mostrando o desktop) ou fecha. */
static void wk_toca(struct wm_win* wins, int* focus, int big) {
  char exe[DESK_PATH];
  int g = wk_gid();
  if (g >= 0) {
    if (!wk_fechando) gq_push(&gwins[g], GUI_EV_CLOSE, 0, 0, 0);
    wk_fechando = 1;
    wk_volta(1);
    win_api_dirty = 1;
    return;
  }
  /* aberto ha pouco e ainda sem chegar ao k_winmenu: nao abre outro */
  if (!wk_res_alive() && wk_t_abriu && (uint32_t)irq_ticks() - wk_t_abriu < 5000u) return;
  wk_escondeu = 0;
  wk_fechando = 0;
  if (sd_vistas() > 0) {
    sd_alterna();
    wk_escondeu = 1;
  }
  wk_seq++;
  if (wk_res_alive()) {          /* ja na memoria: so acorda */
    win_api_dirty = 1;
    return;
  }
  if (desk_find("D:\\SODOS\\WINMENU.EXE", exe, (int)sizeof(exe))) {
    autostart_launch = 1;        /* nao conta como abertura do usuario */
    wm_exec(wins, focus, big, exe);
    autostart_launch = 0;
    wk_t_abriu = (uint32_t)irq_ticks() | 1u;
  } else {
    serial_puts("[visual] tecla Win: sem D:\\SODOS\\WINMENU.EXE\n");
    app_status_set("sem D:\\SODOS\\WINMENU.EXE");
  }
  win_api_dirty = 1;
}

/* A cada volta do laco: com o menu aberto, uma janela que aparece o fecha. */
static void wk_vigia(void) {
  int g;
  if (wk_res_task < 0) return;
  g = wk_gid();
  if (g < 0) {
    wk_fechando = 0;
    return;
  }
  if (!wk_fechando && sd_vistas() > 0) {
    gq_push(&gwins[g], GUI_EV_CLOSE, 0, 0, 0);
    wk_fechando = 1;
    wk_escondeu = 0;             /* as escondidas ficam minimizadas */
    win_api_dirty = 1;
  }
}

/* k_winmenu (WINMENU.EXE). -1 = fora de uma tarefa do WIN. */
int winmenu_api(int op, int arg) {
  if (!gtasks || task_cur < 0 || !host_on || kt_in_thread()) return -1;
  if (op == WK_ESPERA) {
    wk_res_task = task_cur;
    wk_res_pid = (int)gtasks[task_cur].cpu.pid;
    if (arg >= 0 && arg == wk_seq) gui_coop_wait(&wk_seq, arg, 60000u);
    return wk_seq;
  }
  if (op == WK_FECHOU) {
    wk_volta(arg);
    wk_fechando = 0;
    win_api_dirty = 1;
    return 0;
  }
  if (op == WK_BARRA) return c_bar_h;
  return -1;
}

/* k_winlauncher (LAUNCHER.EXE). -1 = fora de uma tarefa do WIN.
 * op 0 (K_WL_ESPERA): arg -1 so registra e devolve o contador; com arg >= 0
 * espera o proximo clique do botao SODOS (ou o cache expirar, no Mode=
 * ondemand). Devolve o contador: igual ao arg = expirou; mudou = abrir.
 * op 1 (K_WL_SAIR): o programa vai sair; o WIN esquece a instancia.
 * op 2 (K_WL_BARRA): altura da barra de tarefas.
 * op 3 (K_WL_MAQUINA): arg 1 reiniciar, 2 desligar, 3 fechar o WIN; o laco
 *   do WIN faz no proximo quadro (sair_maquina, como o menu S).
 * op 4 (K_WL_BOTAO): x do botao SODOS na barra (o menu se alinha a ele). */
int winlauncher_api(int op, int arg) {
  if (!gtasks || task_cur < 0 || !host_on || kt_in_thread()) return -1;
  if (op == 0) {
    if (arg < 0) {
      if (la_res_alive() && la_res_task != task_cur) return -1;
      la_res_task = task_cur;
      la_res_pid = (int)gtasks[task_cur].cpu.pid;
      la_pedido_at = 0;
      win_api_dirty = 1;
      return la_seq;
    }
    if (la_res_task != task_cur) return -1;
    if (arg != la_seq) return la_seq;
    lcfg_load();
    if (LC.sempre) {
      while (arg == la_seq) {
        gui_coop_wait(&la_seq, arg, 60000u);
        if (!gtasks || task_cur < 0 || !host_on || kt_in_thread()) return -1;
      }
    } else if (LC.cache_sec > 0) {
      uint32_t ms = (uint32_t)LC.cache_sec * 1000u;
      gui_coop_wait(&la_seq, arg, ms);
    }
    return la_seq;
  }
  if (op == 1) {
    if (la_res_task == task_cur) {
      la_res_task = -1;
      la_res_pid = -1;
    }
    la_pedido_at = 0;
    win_api_dirty = 1;
    return 0;
  }
  if (op == 2) return c_bar_h;
  if (op == 3) {
    if (la_res_task != task_cur || arg < 1 || arg > 3) return -1;
    lcx()->sair = arg;
    win_api_dirty = 1;
    return 0;
  }
  if (op == 4) return ui_logo_x((int)gfx_w, c_start_w > 0 ? c_start_w : 44);
  return -1;
}

/* Hotkey= do [Launcher] (scancode sc, apertar ou soltar). 1 = a tecla e do
 * launcher (abriu ou fechou o menu; a repeticao e o soltar sao engolidos). So
 * le o WIN.CFG nas teclas F, entao mudar o Hotkey vale na proxima tecla. */
static int launcher_botao(struct wm_win* wins, int* focus, int big);
static int launcher_tecla(struct wm_win* wins, int* focus, int big, int sc, int e0) {
  int mods, k = sc & 0x7F;
  if (e0 || !((k >= 0x3B && k <= 0x44) || k == 0x57 || k == 0x58)) return 0;
  if (sc & 0x80) {
    if (lcx()->hk_preso && k == lcx()->hk_sc) {
      lcx()->hk_preso = 0;
      return 1;
    }
    return 0;
  }
  if (lcx()->hk_preso && k == lcx()->hk_sc) return 1;   /* repeticao */
  lcfg_load();
  if (!LC.enabled || k != lcx()->hk_sc) return 0;
  mods = (keymap_shift() ? 1 : 0) | (kbd_ctrl_down() ? 2 : 0) | (kbd_alt_down() ? 4 : 0);
  if (mods != lcx()->hk_mods) return 0;
  lcx()->hk_preso = 1;
  launcher_botao(wins, focus, big);
  return 1;
}

static void chrome_paint_over(void) {
  int w = (int)gfx_w;
  int h = (int)gfx_h;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * c_scale;
  int bar_ty = h - c_bar_h + (c_bar_h - ch) / 2;
  struct start_menu gm;
  int mi;
  if (!chrome_menu) return;
  start_menu_geom(&gm, w, h, c_bar_h, c_menu_w, c_item_h, c_scale);
  draw_taskbar(w, h, c_bar_h, ch, c_scale, c_start_w);
  if (bxm_on()) bxm_pinta(c_scale);
  if (!*chrome_menu) return;
  {
    menu_panel(gm.x, gm.y, gm.w, gm.h);
    for (mi = 0; mi < gm.n; mi++) {
      int hot = (mi == MENU_CFG && c_cfg && *c_cfg == 1) || (mi == MENU_SAIR && c_cfg && *c_cfg == 2) ||
                ((int)sys_mx >= gm.x && (int)sys_mx < gm.x + gm.w &&
                 (int)sys_my >= gm.y + mi * gm.item_h &&
                 (int)sys_my < gm.y + (mi + 1) * gm.item_h);
      menu_row(gm.x + 1, gm.y + 2 + mi * gm.item_h, gm.w - 2, gm.item_h - 2,
               menu_labels[mi], hot, mi == MENU_CFG || mi == MENU_SAIR, c_win, c_title, c_white, c_black, c_scale);
    }
    menu_frame(gm.x, gm.y, gm.w, gm.h, c_black);
  }
  if (c_cfg && *c_cfg == 2) {
    int si = sair_item(&gm, (int)sys_mx, (int)sys_my);
    menu_panel(gm.sair_x, gm.sair_y, gm.sair_w, gm.sair_h);
    for (mi = 0; mi < SAIR_N; mi++)
      menu_row(gm.sair_x + 1, gm.sair_y + 2 + mi * gm.item_h, gm.sair_w - 2, gm.item_h - 2,
               sair_labels[mi], si == mi, 0, c_win, c_title, c_white, c_black, c_scale);
    menu_frame(gm.sair_x, gm.sair_y, gm.sair_w, gm.sair_h, c_black);
  }
  if (c_cfg && *c_cfg == 1) {
    int tela_hot = (c_tela && *c_tela) ||
                   wm_pt((int)sys_mx, (int)sys_my, gm.sub_x, gm.sub_y, gm.sub_w, gm.item_h);
    int font_hot = wm_pt((int)sys_mx, (int)sys_my, gm.sub_x, gm.sub_y + gm.item_h,
                         gm.sub_w, gm.item_h);
    int adv_hot = wm_pt((int)sys_mx, (int)sys_my, gm.sub_x, gm.sub_y + 2 * gm.item_h,
                        gm.sub_w, gm.item_h);
    int design_hot = wm_pt((int)sys_mx, (int)sys_my, gm.sub_x,
                           gm.sub_y + 3 * gm.item_h, gm.sub_w, gm.item_h);
    int menu_hot = wm_pt((int)sys_mx, (int)sys_my, gm.sub_x,
                         gm.sub_y + 4 * gm.item_h, gm.sub_w, gm.item_h);
    int lx_hot = wm_pt((int)sys_mx, (int)sys_my, gm.sub_x,
                       gm.sub_y + 5 * gm.item_h, gm.sub_w, gm.item_h);
    int th_hot = wm_pt((int)sys_mx, (int)sys_my, gm.sub_x,
                       gm.sub_y + 6 * gm.item_h, gm.sub_w, gm.item_h);
    menu_panel(gm.sub_x, gm.sub_y, gm.sub_w, gm.sub_h);
    menu_row(gm.sub_x + 1, gm.sub_y + 2, gm.sub_w - 2, gm.item_h - 2,
             "Tela", tela_hot, 1, c_win, c_title, c_white, c_black, c_scale);
    menu_row(gm.sub_x + 1, gm.sub_y + 2 + gm.item_h, gm.sub_w - 2, gm.item_h - 2,
             "Fontes", font_hot, 0, c_win, c_title, c_white, c_black, c_scale);
    menu_row(gm.sub_x + 1, gm.sub_y + 2 + 2 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
             "Fontes avancadas", adv_hot, 0, c_win, c_title, c_white, c_black, c_scale);
    menu_row(gm.sub_x + 1, gm.sub_y + 2 + 3 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
             "Design", design_hot, 0, c_win, c_title, c_white, c_black, c_scale);
    menu_row(gm.sub_x + 1, gm.sub_y + 2 + 4 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
             "Menu", menu_hot, 0, c_win, c_title, c_white, c_black, c_scale);
    menu_row(gm.sub_x + 1, gm.sub_y + 2 + 5 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
             "Abrir com", lx_hot, 0, c_win, c_title, c_white, c_black, c_scale);
    menu_row(gm.sub_x + 1, gm.sub_y + 2 + 6 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
             "Temas", th_hot, 0, c_win, c_title, c_white, c_black, c_scale);
    menu_frame(gm.sub_x, gm.sub_y, gm.sub_w, gm.sub_h, c_black);
  }
  if (c_cfg && *c_cfg == 1 && c_tela && *c_tela) {
    menu_panel(gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h);
    for (mi = 0; mi < DISP_N; mi++) {
      int mode = mi - 1;
      int hot = (int)sys_mx >= gm.mode_x && (int)sys_mx < gm.mode_x + gm.mode_w &&
                (int)sys_my >= gm.mode_y + 2 + mi * c_item_h &&
                (int)sys_my < gm.mode_y + 2 + (mi + 1) * c_item_h;
      int on = mi == 0 ? gfx_mode_sel < 0
                       : ((uint32_t)gfx_w == gfx_mode_w[mode] &&
                          (uint32_t)gfx_h == gfx_mode_h[mode]);
      menu_row(gm.mode_x + 1, gm.mode_y + 2 + mi * c_item_h, gm.mode_w - 2, c_item_h,
               mi == 0 ? "Padrao" : gfx_mode_name[mode], hot, 0,
               c_win, c_title, c_white, c_black, c_scale);
      if (on)
        draw_string_scaled(gm.mode_x + gm.mode_w - FONT_W * c_scale - 6,
                           gm.mode_y + 2 + mi * c_item_h +
                           (c_item_h - ch) / 2,
                           "*", hot ? c_white : c_black, hot ? c_title : c_win, c_scale);
    }
    menu_frame(gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h, c_black);
  }
}

static void host_open_advanced(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Fontes avancadas")) return;
  if (!desk_find("D:\\SODOS\\FONTADV.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\SODOS\\FONTADV.EXE");
  wm_exec(wins, focus, big, exe);
}

static void host_open_design(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Configurar tela")) return;
  if (!desk_find("D:\\SODOS\\VIDEOCFG.EXE", exe, (int)sizeof(exe)) &&
      !desk_find("D:\\VIDEOCFG.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\SODOS\\VIDEOCFG.EXE");
  wm_exec(wins, focus, big, exe);
}

static void host_open_ai(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("SODOS IA")) return;
  if (!desk_find("D:\\SODOS\\AIPANEL.EXE", exe, (int)sizeof(exe)) &&
      !desk_find("D:\\AIPANEL.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\SODOS\\AIPANEL.EXE");
  wm_exec(wins, focus, big, exe);
}

static void host_open_menu_cfg(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Menu")) return;
  if (!desk_find("D:\\SODOS\\MENUCFG.EXE", exe, (int)sizeof(exe)) &&
      !desk_find("D:\\MENUCFG.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\SODOS\\MENUCFG.EXE");
  wm_exec(wins, focus, big, exe);
}

/* Gerenciador > Arquivo > Gerenciador de programas: TASKMGR.EXE. */
static void host_open_taskmgr(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Gerenciador de Processos")) return;
  if (!desk_find("D:\\SODOS\\TASKMGR.EXE", exe, (int)sizeof(exe)) &&
      !desk_find("D:\\TASKMGR.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\TASKMGR.EXE");
  wm_exec(wins, focus, big, exe);
}

/* Gerenciador > Arquivo > Analisador de arena baixa: MEMAVISO.EXE, o mesmo
 * aviso que o mem_aviso_service abre sozinho. Os titulos vem em CP850. */
static void host_open_memaviso(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Analisador de Mem\xa2ria") ||
      gui_raise_title("Analisador de Mem\xa2ria - Pouca mem\xa2ria") ||
      gui_raise_title("Pouca mem\xa2ria") || ma_rodando())
    return;
  if (!desk_find("D:\\SODOS\\MEMAVISO.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\SODOS\\MEMAVISO.EXE");
  wm_exec(wins, focus, big, exe);
}

/* Iniciar > Configuracoes > Abrir com: LINKEXT.EXE (associacoes). */
static void host_open_linkext(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Abrir com")) return;
  if (!desk_find("D:\\SODOS\\LINKEXT.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\SODOS\\LINKEXT.EXE");
  wm_exec(wins, focus, big, exe);
}

/* Iniciar > Configuracoes > Temas: TEMAS.EXE (\SODOS\ICONS\<tema>). */
static void host_open_temas(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Temas")) return;
  if (!desk_find("D:\\SODOS\\TEMAS.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\SODOS\\TEMAS.EXE");
  wm_exec(wins, focus, big, exe);
}

/* Botao SODOS/Iniciar: com [Launcher] Enabled=1, abre o menu externo no
 * lugar do menu do WIN. 1 = o clique foi do launcher (nao abrir o menu do
 * WIN); 0 = use o menu interno. */
static int launcher_botao(struct wm_win* wins, int* focus, int big) {
  char exe[300];
  int g;
  uint32_t now;
  lcfg_load();
  g = la_gid();
  if (!LC.enabled) {
    if (g >= 0) {
      gq_push(&gwins[g], GUI_EV_CLOSE, 0, 0, 0);
      win_api_dirty = 1;
    }
    return 0;
  }
  if (g >= 0) {                 /* o menu esta aberto: o botao fecha */
    gq_push(&gwins[g], GUI_EV_CLOSE, 0, 0, 0);
    win_api_dirty = 1;
    return 1;
  }
  if (la_res_alive()) {         /* residente em cache: acorda a mesma instancia */
    la_seq++;
    win_api_dirty = 1;
    return 1;
  }
  now = (uint32_t)irq_ticks();
  if (la_pedido_at && (uint32_t)(now - la_pedido_at) < 3000u) return 1;
  if (!desk_find(LC.exe, exe, (int)sizeof(exe))) {
    serial_puts("[visual] Launcher: executavel nao encontrado: ");
    serial_puts(LC.exe);
    serial_puts("\n");
    app_status_set("LAUNCHER.EXE nao encontrado");
    return 0;
  }
  la_seq++;
  la_pedido_at = now ? now : 1u;
  serial_puts("[visual] Launcher: abrindo ");
  serial_puts(exe);
  serial_puts("\n");
  wm_exec(wins, focus, big, exe);
  win_api_dirty = 1;
  return 1;
}

/* Pedido do LINKEXT.DLL (win_launch_arg): programa com o arquivo, ou um dos
 * visores do proprio WIN (@NOTEPAD, @IMAGEM, @VIDEO). */
static void wm_open_with(struct wm_win* wins, int* focus, int big, const char* exe,
                         const char* file) {
  if (exe[0] == '@') {
    const char* k = exe + 1;
    if ((k[0] == 'I' || k[0] == 'i') && (k[1] == 'M' || k[1] == 'm')) {
      wm_open_image(wins, focus, big, file);
    } else if ((k[0] == 'V' || k[0] == 'v') && (k[1] == 'I' || k[1] == 'i')) {
      wm_open_video(wins, focus, big, file);
    } else if ((k[0] == 'E' || k[0] == 'e') && (k[1] == 'X' || k[1] == 'x')) {
      /* @EXPLORER (win_open_doc sem programa): EXPLORER /A arquivo */
      char ex[48];
      char* argv[4];
      if (!desk_find("D:\\EXPLORER.EXE", ex, (int)sizeof(ex)) || file_size(ex) <= 0) {
        app_status_set("EXPLORER.EXE nao encontrado");
        return;
      }
      argv[0] = ex;
      argv[1] = (char*)"/A";
      argv[2] = (char*)file;
      argv[3] = 0;
      wm_exec_sox(wins, focus, big, ex, app_win, 3, argv);
    } else {
      wm_open_notepad_file(wins, focus, big, file);
    }
    return;
  }
  wm_exec_arg(wins, focus, big, exe, file);
}

static int chrome_in_browser(int x, int y) {
  return gui.open && x >= gui.ox && y >= gui.oy &&
         x < gui.ox + gui.cw && y < gui.oy + gui.title_h + gui.ch;
}

/* 0 = o navegador trata o clique. 1 = o desktop consumiu. 2 = fechar o .EXE. */
static int chrome_on_click(int x, int y) {
  struct start_menu gm;
  int w = (int)gfx_w;
  int h = (int)gfx_h;
  if (!c_wins || !chrome_menu || !c_focus) return 0;
  start_menu_geom(&gm, w, h, c_bar_h, c_menu_w, c_item_h, c_scale);
  if (*chrome_menu && c_tela && *c_tela &&
      wm_pt(x, y, gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h)) {
    int item = (y - (gm.mode_y + 2)) / c_item_h;
    if (item >= 0 && item < DISP_N && gfx_mode_pick(item - 1)) {
      serial_puts("[visual] tela ");
      serial_puts(item == 0 ? "padrao" : gfx_mode_name[item - 1]);
      serial_puts("\n");
      chrome_leave = 2;
      return 2;
    }
    return 1;
  }
  if (*chrome_menu && c_cfg && *c_cfg == 2 && sair_item(&gm, x, y) >= 0) {
    int item = sair_item(&gm, x, y);
    *chrome_menu = 0;
    *c_cfg = 0;
    *c_tela = 0;
    if (item == 0) {
      serial_puts("[visual] Sair (menu)\n");
      chrome_leave = 1;
      return 2;
    }
    sair_maquina(item);
    return 1;
  }
  if (*chrome_menu && c_cfg && *c_cfg == 1 &&
      wm_pt(x, y, gm.sub_x, gm.sub_y, gm.sub_w, gm.sub_h)) {
    int item = (y - gm.sub_y) / c_item_h;
    if (item <= 0) {
      *c_tela = 1;
    } else if (item == 1) {
      *chrome_menu = 0;
      *c_cfg = 0;
      *c_tela = 0;
      wm_open_fonts(c_wins, c_focus, c_big);
    } else if (item == 2) {
      *chrome_menu = 0;
      *c_cfg = 0;
      *c_tela = 0;
      host_open_advanced(c_wins, c_focus, c_big);
    } else if (item == 3) {
      *chrome_menu = 0;
      *c_cfg = 0;
      *c_tela = 0;
      host_open_design(c_wins, c_focus, c_big);
    } else if (item == 4) {
      *chrome_menu = 0;
      *c_cfg = 0;
      *c_tela = 0;
      host_open_menu_cfg(c_wins, c_focus, c_big);
    } else if (item == 5) {
      *chrome_menu = 0;
      *c_cfg = 0;
      *c_tela = 0;
      host_open_linkext(c_wins, c_focus, c_big);
    } else {
      *chrome_menu = 0;
      *c_cfg = 0;
      *c_tela = 0;
      host_open_temas(c_wins, c_focus, c_big);
    }
    return 1;
  }
  if (*chrome_menu && wm_pt(x, y, gm.x, gm.y, gm.w, gm.h)) {
    int item = (y - gm.y) / c_item_h;
    if (item == MENU_CFG) {
      *c_cfg = 1;
      *c_tela = 0;
    } else if (item >= MENU_SAIR) {
      *c_cfg = 2;   /* submenu: Fechar ambiente, Reiniciar, Desligar */
      *c_tela = 0;
    } else {
      *chrome_menu = 0;
      *c_cfg = 0;
      *c_tela = 0;
      if (item <= 0) wm_open_notepad(c_wins, c_focus, c_big);
      else if (item == 1) wm_open_mgr(c_wins, c_focus, c_big);
      else if (item == 2) wm_open_explorer(c_wins, c_focus, c_big);
      else if (item == 4) wm_open_browser(c_wins, c_focus, c_big);
      else if (item == 5) wm_open_command(c_wins, c_focus, c_big);
    }
    return 1;
  }
  if (!fs_ativa() && wm_pt(x, y, ui_logo_x(w, c_start_w), h - c_bar_h + 2, c_start_w, c_bar_h - 4)) {
    *chrome_menu = !*chrome_menu;
    *c_cfg = 0;
    *c_tela = 0;
    return 1;
  }
  if (!*chrome_menu && !tb_direito && (av_barra_clique(x, y) || bx_barra_clique(x, y))) return 1;
  if (!*chrome_menu && bj_clique(x, y, tb_direito ? 2 : 1)) return 1;
  if (!*chrome_menu && tb_clique(x, y)) return 1;
  if (*chrome_menu) {
    *chrome_menu = 0;
    *c_cfg = 0;
    *c_tela = 0;
    return 1;
  }
  if (z_empty(c_wins, x, y)) {
    if (wm_pt(x, y, 12, c_icon4_y, c_icon, c_icon)) {
      desk_mark_item(DESK_MARK_FIXED + 3);
      wm_open_command(c_wins, c_focus, c_big);
      return 1;
    }
    if (wm_pt(x, y, 12, c_icon3_y, c_icon, c_icon)) {
      desk_mark_item(DESK_MARK_FIXED + 2);
      wm_open_browser(c_wins, c_focus, c_big);
      return 1;
    }
    if (wm_pt(x, y, 12, c_icon2_y, c_icon, c_icon)) {
      desk_mark_item(DESK_MARK_FIXED + 1);
      wm_open_notepad(c_wins, c_focus, c_big);
      return 1;
    }
    if (wm_pt(x, y, 12, 12, c_icon, c_icon)) {
      desk_mark_item(DESK_MARK_FIXED + 0);
      wm_open_mgr(c_wins, c_focus, c_big);
      return 1;
    }
  }
  if (!chrome_in_browser(x, y)) return 1;
  return 0;
}

static int wm_no_partial; /* menu ou dialogo aberto: ficam sobre a janela */

/* Refaz so a janela w e o que esta na frente dela, e copia so esse retangulo
 * para a pagina visivel. 0: nao da, precisa do quadro inteiro. O quadro de tras
 * fica com o retangulo novo, sem problema: o proximo quadro inteiro refaz tudo. */
static int wm_present_win(struct wm_win* w) {
  int x0 = w->x, y0 = w->y, x1 = w->x + w->w, y1 = w->y + w->h;
  int over, r, rcm;
  if (w->min) return 1;   /* minimizada: nada aparece */
  if (!gfx_bochs || !c_wins || wm_no_partial || dc.on || dc.capture) return 0;
  if (!gfx_dbuf && !gfx_back) return 0;
  if (chrome_menu && *chrome_menu) return 0;
  /* Fora da area livre (sobre a barra de tarefas, por exemplo). */
  if (x0 < 0 || y0 < 0 || x1 > (int)gfx_w || y1 > (int)gfx_h - c_bar_h) return 0;
  if (bx_cobre(w->z, x0, y0, w->w, w->h)) return 0;   /* sob o vidro de uma BOX */
  for (r = 0;; r++) {   /* com a seta de uma BOX em cima: so o quadro inteiro a pinta */
    int sx, sy, sw, sh, v = bv_seta_vista(r, &sx, &sy, &sw, &sh);
    if (v < 0) break;
    if (v && sx < x1 && sx + sw > x0 && sy < y1 && sy + sh > y0) return 0;
  }
  /* Seta da RIT: fica na tela enquanto a janela e pintada no back buffer, e a
   * copia a compoe (rc_copy_rect). Tirar antes fazia a seta sumir durante a
   * pintura inteira: piscava a cada tecla no Command. */
  rcm = rit_run && rc_copy_ok();
  over = !rcm && cursor_saved && old_mx < x1 && old_mx + cur_bw > x0 &&
         old_my < y1 && old_my + cur_bh > y0;
  if (over) cursor_restore();
  /* Titulo translucido: o retangulo refeito nao tem o fundo de baixo, entao a
   * barra misturaria de novo sobre ela mesma e ficaria mais opaca a cada
   * redesenho. So o corpo da janela e copiado; a barra fica como estava. */
  if (ui_th.title_alpha && gfx_bochs && c_title_h > 0 && c_title_h < w->h) {
    y0 += c_title_h;
    paint_body = 1;
  }
  gfx_frame_begin();
  paint_only = 1;
  paint_z = w->z;
  paint_x = x0;
  paint_y = y0;
  paint_w = w->w;
  paint_h = y1 - y0;
  paint_stacked(c_wins, c_title_h, c_scale, c_win, c_title, c_white, c_black, c_btn, c_inactive);
  paint_only = 0;
  paint_body = 0;
  if (rcm) {
    uint64_t f = rc_take();
    if (rc_copy_ok()) {
      rc_copy_rect(x0, y0, x1, y1);
      rcm = 2;
    }
    rc_drop(f);
  }
  if (rcm != 2)
    for (r = y0; r < y1; r++)
      dc_copy((volatile uint32_t*)(gfx_lfb + ((uint32_t)r + gfx_front_y) * gfx_pitch_bytes + (uint32_t)x0 * 4u),
              (const volatile uint32_t*)gfx_at(x0, r), (uint32_t)(x1 - x0));
  gfx_offscreen = 0;
  gfx_draw_y0 = gfx_front_y;
  if (over) cursor_redraw_at(old_mx, old_my, sys_cursor_col());
  return 1;
}

static int cons_present(struct cmd_con* c) {
  int i;
  for (i = 0; c_wins && i < WM_MAX; i++)
    if (c_wins[i].used && c_wins[i].kind == WM_KIND_CMD && c_wins[i].st == (struct app_state*)c)
      return wm_present_win(&c_wins[i]);
  return 0;
}

static void cons_redraw(void) {
  if (!c_wins || cons_painting) return;
  cons_painting = 1;
  if (!cons_cap || !cons_present(cons_cap)) {
    gfx_frame_begin();
    cursor_saved = 0;
    chrome_paint_under();
    chrome_paint_over();
    cursor_redraw_at((int)sys_mx, (int)sys_my, sys_cursor_col());
    gfx_frame_end();
  }
  cons_painting = 0;
}

static void chrome_bind(struct wm_win* wins, int* focus, int* menu, int* cfg, int* tela,
                        int big, int scale, int bar_h, int title_h, int start_w,
                        int menu_w, int item_h, int icon, int icon2, int icon3, int icon4,
                        uint32_t desk, uint32_t win, uint32_t title, uint32_t bar,
                        uint32_t white, uint32_t black, uint32_t btn, uint32_t inactive) {
  c_wins = wins;
  c_focus = focus;
  chrome_menu = menu;
  c_cfg = cfg;
  c_tela = tela;
  c_big = big;
  c_scale = scale;
  c_bar_h = bar_h;
  c_title_h = title_h;
  c_start_w = start_w;
  c_menu_w = menu_w;
  c_item_h = item_h;
  c_icon = icon;
  c_icon2_y = icon2;
  c_icon3_y = icon3;
  c_icon4_y = icon4;
  c_desk = desk;
  c_win = win;
  c_title = title;
  c_bar = bar;
  c_white = white;
  c_black = black;
  c_btn = btn;
  c_inactive = inactive;
  chrome_under = chrome_paint_under;
  chrome_over = chrome_paint_over;
  chrome_click = chrome_on_click;
  cons_paint = cons_redraw;
  host_on = 1;
  gui_session(1);
  sched_set_idle(0);
}

/* 0 = voltar ao DOS. 1 = aplicar outra resolucao e redesenhar o desktop. */
/* Ctrl+F1..F12 no WIN: a tela volta ao modo texto da tela do SO pedida.
 * O WIN fica parado ate alguem voltar a ele (Ctrl+F7); ai o modo grafico
 * e reprogramado e o quadro inteiro e desenhado de novo. */
static void win_vt_away(int to) {
  serial_puts("[visual] WIN sai para a tela de texto\n");
  cursor_restore();
  gfx_live = 0;
  gpu_suspend();
  gfx_tela_uma();
  if (gfx_gop) {
    fbcon_suspend(0);
  } else {
    if (gfx_bochs) {
      bochs_vbe_write(VBE_DISPI_INDEX_X_OFFSET, 0);
      bochs_vbe_write(VBE_DISPI_INDEX_Y_OFFSET, 0);
      bochs_vbe_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
    }
    vga_mode_text();
    vga_dac_restore_std16();
  }

  vt_select(to);

  serial_puts("[visual] WIN volta a tela\n");
  if (gfx_gop) {
    fbcon_suspend(1);
    gfx_gpu_try();
  } else if (gfx_bochs) {
    if (!bochs_program((uint16_t)gfx_w, (uint16_t)gfx_h))
      serial_puts("[visual] modo grafico nao voltou\n");
    gfx_buf_init();
    gfx_gpu_try();
  } else {
    vga_mode13h();
    set_palette_color(0, 0, 0, 0);
    set_palette_color(1, 0, 0, 42);
    set_palette_color(2, 0, 42, 0);
    set_palette_color(3, 0, 32, 32);
    set_palette_color(7, 42, 42, 42);
    set_palette_color(8, 21, 21, 21);
    set_palette_color(14, 63, 63, 0);
    set_palette_color(15, 63, 63, 63);
  }
  gfx_live = 1;
  cursor_saved = 0;
  win_api_dirty = 1;
}

/* Ctrl+Alt+Del com o WIN preso (hang.c, pelo IRQ0 da CPU0): o mesmo caminho
 * do Ctrl+F1, so que de onde o WIN parou. Quando alguem voltar ao WIN
 * (Ctrl+F7) o laco dele redesenha tudo (win_rescued). */
static volatile int win_rescued;
void win_rescue_vt(int to) {
  serial_puts("[visual] Ctrl+Alt+Del: WIN sai a forca para a tela de texto\n");
  win_vt_away(to);
  win_rescued = 1;
}

/* Fim do WIN (Esc, menu Sair ou Ctrl+Backspace): desfaz o ambiente grafico e
 * devolve a memoria. As janelas, as tarefas, o papel de parede, o driver da
 * placa e os buffers do desktop saem agora; a tarefa do WIN em vt.c fica
 * marcada como fechada e o Ctrl+F7 cria outra. */
static void win_session_free(struct wm_win* wins) {
  int i;
  if (wins) {
    for (i = 0; i < WM_MAX; i++) {
      if (!wins[i].used) continue;
      task_forget_win(&wins[i]);   /* ninguem mais aponta para esta janela */
    }
  }
  chrome_unbind();   /* fecha janelas canvas e encerra as tarefas */
  if (wins) {
    for (i = 0; i < WM_MAX; i++) {
      if (wins[i].st) kfree(wins[i].st);
      wins[i].st = 0;
      wins[i].used = 0;
    }
  }
  desk_free();
  if (desk_wall) {
    ufree(desk_wall);
    desk_wall = 0;
  }
  /* As tabelas do desktop sao pequenas, mas tambem sao do ambiente grafico. */
  if (gwins) {
    kfree(gwins);
    gwins = 0;
  }
  if (gtasks) {
    kfree(gtasks);
    gtasks = 0;
  }
  run_out = 0;
  cons_cap = 0;
  app_win = 0;
  gui_focus = -1;
  win_api_dirty = 1;
}

int win_was_rescued(void) { return win_rescued; }

/* ---------- KILL WIN (shell/cmd_kill.c) ----------
 * O WIN preso (03/12/2026, build 334: laco sem fim no umalloc_top ao voltar
 * a tela) nao atende o KILL, o KILLALL nem o LIMPA: todos pedem ao laco dele.
 * Aqui, de uma tela de texto, com o WIN parado ao fundo (Ctrl+F1 ou
 * Ctrl+Alt+Del), o WIN e desmontado sem nunca ser retomado: os programas dele
 * saem (mod_kill: memoria, threads, DLLs, soquetes), as janelas, o desktop, os
 * buffers da tela e o driver da placa sao soltos, a RIT para, o WINE.DLL sai
 * se nao sobrou EXE do Windows, e a tarefa do WIN (vt.c) e largada com a
 * pilha. O Ctrl+F7 seguinte abre um WIN novo, do zero.
 * Com o WIN na tela (o comando veio de um Command): fecha pelo laco, como o
 * menu Sair, depois de encerrar os outros programas. */
int win_kill_hard(void) {
  int i, n = 0;
  uint32_t wpid = 0, pids[64];
  uint64_t f;
  uint32_t spins = 0;
  if (!gfx_session_on && !host_on && !gtasks) return -1;
  if (kt_in_thread()) return -2;
  if (vt_cur_index() == VT_WIN) {
    if (gtasks)
      for (i = 0; i < task_n; i++)
        if (gtasks[i].used && gtasks[i].cpu.pid && i != task_cur) n += task_force_kill(i);
    (void)wine_reset_if_idle();
    chrome_leave = 1;   /* o laco sai: win_session_free e a tela de texto */
    serial_puts("[visual] KILL WIN de dentro do WIN: fechando pelo laco\n");
    return n;
  }
  if (vt_win_discard(&wpid) != 0) return -3;
  serial_puts("[visual] KILL WIN: desmontando o WIN parado\n");
  /* a RIT para de desenhar a seta (sem restaurar: a tela ja e de texto) */
  f = rc_take();
  cursor_saved = 0;
  rit_run = 0;
  rc_drop(f);
  while (__atomic_load_n(&rit_busy, __ATOMIC_SEQ_CST) && spins++ < 50000000u) __builtin_ia32_pause();
  gfx_live = 0;
  task_cur = -1;   /* o WIN pode ter parado dentro de uma tarefa */
  /* ninguem mais aponta para as janelas do gerenciador */
  if (c_wins)
    for (i = 0; i < WM_MAX; i++)
      if (c_wins[i].used) task_forget_win(&c_wins[i]);
  if (gtasks) {
    for (i = 0; i < task_n; i++) {
      struct gui_task* t = &gtasks[i];
      if (!t->used) continue;
      if (t->cpu.pid && t->wake != WAKE_DEAD && t->wake != WAKE_NONE) {
        serial_puts("[visual] KILL WIN: encerrando ");
        serial_puts(t->path);
        serial_puts("\n");
        mod_kill(t->cpu.pid);
        n++;
      }
      t->run = 0;
      task_reap(i);
    }
  }
  if (wpid) {
    serial_puts("[visual] KILL WIN: encerrando o programa do laco do WIN pid=");
    serial_hex32(wpid);
    serial_puts("\n");
    mod_kill(wpid);
    n++;
  }
  /* EXE do Windows que sobrou (filho sem tarefa do WIN) */
  {
    int k = wine_pids(pids, 64);
    for (i = 0; i < k; i++) {
      serial_puts("[visual] KILL WIN: EXE do Windows sem tarefa pid=");
      serial_hex32(pids[i]);
      serial_puts("\n");
      mod_kill(pids[i]);
      n++;
    }
  }
  dc_end();
  gui_session(0);   /* janelas de programa: pixels soltos */
  chrome_under = 0;
  chrome_over = 0;
  chrome_click = 0;
  chrome_menu = 0;
  cons_paint = 0;
  c_focus = 0;
  c_cfg = 0;
  c_tela = 0;
  if (c_wins) {
    for (i = 0; i < WM_MAX; i++) {
      if (c_wins[i].st) kfree(c_wins[i].st);
      c_wins[i].st = 0;
      c_wins[i].used = 0;
    }
  }
  c_wins = 0;
  desk_free();
  if (desk_wall) {
    ufree(desk_wall);
    desk_wall = 0;
  }
  if (gwins) {
    kfree(gwins);
    gwins = 0;
  }
  if (gtasks) {
    kfree(gtasks);
    gtasks = 0;
  }
  task_n = 0;
  run_out = 0;
  cons_cap = 0;
  app_win = 0;
  gui_focus = -1;
  g_drag = -1;
  g_rs = -1;
  g_cap = -1;
  g_rcap = -1;
  run_close_pending = 0;
  killq_n = 0;
  killq_all = 0;
  killq_keep = 0;
  killq_ack = killq_req;
  chrome_leave = 0;
  win_rescued = 0;
  host_on = 0;
  /* modo grafico: driver da placa, tela em memoria, uma tela so */
  gfx_session_on = 0;
  gpu_close();
  gfx_tela_uma();
  gfx_offscreen = 0;
  gfx_back = 0;
  if (gfx_back_heap) {
    ufree(gfx_back_heap);
    gfx_back_heap = 0;
  }
  gfx_mode_sel = -1;
  (void)wine_reset_if_idle();   /* sem EXE do Windows: WINE.DLL e secoes saem */
  if (!um_check_lists()) serial_puts("[visual] KILL WIN: arena alta tinha listas estragadas (refeitas)\n");
  serial_puts("[visual] KILL WIN: WIN desmontado, programas encerrados: ");
  serial_hex32((uint32_t)n);
  serial_puts("\n");
  return n;
}

/* Tecla que pertence ao SO e nao pode chegar a janela (nem ao guest do
 * QEMU): Ctrl+F1..F12 troca de tela e Ctrl+Backspace fecha o WIN. */
static int win_os_key(uint8_t sc) {
  uint8_t k = sc & 0x7F;
  if (!kbd_ctrl_down()) return 0;
  if (k == 0x0E) return 1;                       /* Backspace */
  return (k >= 0x3B && k <= 0x44) || k == 0x57 || k == 0x58;  /* F1..F12 */
}

static int win_wm_run_u(void);
static int win_wm_run(void) {
  int r;
  rit_start();
  r = win_wm_run_u();
  rit_stop();
  return r;
}

static uint32_t rit_focus_pid(void) {
  if (!gwins || gui_focus < 0 || gui_focus >= GUI_MAX || !gwins[gui_focus].open) return 0;
  return gwins[gui_focus].pid;
}

static int win_wm_run_u(void) {
  /* estatico: com WM_MAX 64 sao ~4,6 KB, demais para a pilha do WIN; o laco
   * abaixo zera as vagas a cada vez que o WIN abre (so existe um WIN) */
  static struct wm_win wins[WM_MAX];
  int focus = 0;
  int menu_open = 0;
  int menu_cfg = 0;
  int menu_tela = 0;
  int drag = -1;
  int drag_mode = 0;
  int drag_ox = 0;
  int drag_oy = 0;
  int prev_left = 0;
  int prev_right = 0;
  int sel_drag = -1; /* Bloco de notas ou Command em que o botao marca texto */
  int pop_open = 0;
  int pop_x = 0;
  int pop_y = 0;
  int pop_hot = 0;
  int menu_row_hot = -1; /* linha do menu Iniciar sob o mouse (ver menu_hover_row) */
  int shift_on = 0;
  int kbd_e0 = 0;
  int draw_skip = 0;
  int pkt_idx = 0;
  uint32_t in_ms = 0;   /* ultimo evento de entrada */
  uint32_t pump_ms = 0; /* ultima vez que um programa ganhou a CPU */
  uint8_t packet[3];
  int32_t mx;
  int32_t my;
  int w = (int)gfx_w;
  int h = (int)gfx_h;
  int big = (h >= 400);
  int scale = big ? 2 : 1;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int bar_h = ch + (big ? 8 : 2);
  int title_h = ch + (big ? 4 : 2);
  int start_w = (big ? 7 : 4) * FONT_W * scale + (big ? 16 : 8);
  int menu_w = 14 * FONT_W * scale + FONT_W * scale + 20;
  int menu_item_h = ch + (big ? 8 : 4);
  int icon = big ? gfx_sx(ui_th.icon_px) : 14;
  int icon_gap = big ? gfx_sy(36) : 18;
  int icon2_y = 12 + icon + icon_gap;
  int icon3_y = icon2_y + icon + icon_gap;
  int icon4_y = icon3_y + icon + icon_gap;
  uint32_t col_desk, col_win, col_title, col_bar, col_white, col_black, col_btn, col_cursor, col_inactive;
  uint32_t th_gen_seen;
  int need_draw = 1;
  int i;
  int desk_i;

  if (!gfx_bochs) {
    set_palette_color(3, 0, 32, 32);
    set_palette_color(7, 42, 42, 42);
    set_palette_color(8, 21, 21, 21);
    col_desk = 3u;
    col_win = 7u;
    col_title = 1u;
    col_bar = 8u;
    col_white = 15u;
    col_black = 0u;
    col_btn = 7u;
    col_cursor = sys_cursor_col();
    col_inactive = 8u;
  } else {
    col_desk = PIXA(0, 128, 128);
    col_win = PIXA(192, 192, 192);
    col_title = PIXA(0, 0, 128);
    col_bar = PIXA(128, 128, 128);
    col_white = PIXA(255, 255, 255);
    col_black = PIXA(0, 0, 0);
    col_btn = PIXA(192, 192, 192);
    col_cursor = sys_cursor_col();
    col_inactive = PIXA(128, 128, 128);
  }

  for (i = 0; i < WM_MAX; i++) {
    wins[i].used = 0;
    wins[i].st = 0;
    wins[i].z = 0;
    wins[i].min = 0;
  }
  mn.pede = 0;   /* pedido de minimizar de uma sessao anterior do WIN */
  mn.n = 0;
  note_dlg = 0;
  note_file_menu = 0;
  mgr_menu = 0;
  note_dlg_len = 0;
  note_dlg_caret = 0;
  note_dlg_sel = 0;
  note_dlg_name[0] = '\0';
  note_dlg_drive = 'C';
  wm_open_mgr(wins, &focus, big);

  sys_mouse_init();
  mx = sys_mx;
  my = sys_my;
  irq_set_tick_hook(gui_preempt_tick);
  desk_load();
  bx_inicio();
  wf_init(scale);   /* fonte TrueType dos titulos e rotulos (ou fica a de bitmap) */
  chrome_leave = 0;
  gui_ensure();
  chrome_bind(wins, &focus, &menu_open, &menu_cfg, &menu_tela, big, scale, bar_h, title_h,
              start_w, menu_w, menu_item_h, icon, icon2_y, icon3_y, icon4_y,
              col_desk, col_win, col_title, col_bar, col_white, col_black, col_btn, col_inactive);

  th_gen_seen = ui_th.gen;
  for (;;) {
    uint8_t data = 0;

    kt_bkl_breathe();
    if (win_rescued) {   /* voltou de um Ctrl+Alt+Del (win_rescue_vt) */
      win_rescued = 0;
      pkt_idx = 0;
      shift_on = 0;
      need_draw = 1;
    }
    if (th_gen_seen != ui_th.gen) {
      /* tema novo (TEMAS.EXE): tamanho dos icones do desktop pode mudar */
      th_gen_seen = ui_th.gen;
      icon = big ? gfx_sx(ui_th.icon_px) : 14;
      icon2_y = 12 + icon + icon_gap;
      icon3_y = icon2_y + icon + icon_gap;
      icon4_y = icon3_y + icon + icon_gap;
      chrome_bind(wins, &focus, &menu_open, &menu_cfg, &menu_tela, big, scale, bar_h, title_h,
                  start_w, menu_w, menu_item_h, icon, icon2_y, icon3_y, icon4_y, col_desk,
                  col_win, col_title, col_bar, col_white, col_black, col_btn, col_inactive);
      need_draw = 1;
    }   /* threads de programas esperando o kernel */
    if (gui_stole) {
      focus = -1;
      gui_stole = 0;
      need_draw = 1;
    }
    {
      /* Entrada primeiro: um pacote de mouse sao 3 bytes e cada volta do
       * laco dava uma fatia inteira ao programa (Firefox) antes do proximo
       * byte. Com entrada chegando, so cede a cada 30 ms. */
      uint32_t now = (uint32_t)irq_ticks();
      int pend = pkt_idx > 0 || ps2in_pending() || rq_has() || (now - in_ms) < 3;
      if ((!pend || now - pump_ms >= 30) && task_pick() >= 0) {
        pump_ms = now;
        tasks_pump();
        /* Acordadas por futex (a thread principal do Firefox esperando as
         * threads dela): rodam em seguida, sem esperar um quadro nem a volta
         * inteira do laco, por ate 2 ms. */
        if (!pend) {
          int k;
          for (k = 0; k < 16 && (uint32_t)irq_ticks() - now < 2u && tasks_woken_any(); k++) {
            kt_bkl_breathe();
            tasks_pump();
          }
        }
        prof_pump += (uint32_t)irq_ticks() - now;
      }
    }
    gui_paste_pump();
    gui_max_pump();
    bv_bomba();   /* teclado e mouse das BOX e das areas */
    av_vigia();
    gui_modelo_acima();
    seta_bomba();
    if (win_api_dirty) {
      /* 2: so janelas de programa mudaram; vira need_draw 2 se nada mais pediu */
      need_draw = win_api_dirty == 2 && need_draw != 1 ? 2 : 1;
      win_api_dirty = 0;
    }
    if (chrome_leave) {
      int leave = chrome_leave;
      chrome_leave = 0;
      if (leave == 1) {
        if (focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_NOTE && note_dirty)
          note_save();
        win_session_free(wins);
        return 0;
      }
      chrome_unbind();
      desk_free();
      return 1;
    }
    mx = sys_mx;
    my = sys_my;
    winrun_service();
    mem_aviso_service();
    if (lcx()->sair) {
      /* Reiniciar / Desligar / fechar o WIN pedido pelo LAUNCHER.EXE */
      int s = lcx()->sair;
      lcx()->sair = 0;
      if (s == 3) {
        serial_puts("[visual] Sair (launcher)\n");
        win_session_free(wins);
        return 0;
      }
      sair_maquina(s);
    }
    if (launch_pending) {
      launch_pending = 0;
      bv_abre(launch_box, launch_quieto);
      launch_box = 0;
      launch_quieto = 0;
      if (launch_arg[0]) wm_open_with(wins, &focus, big, launch_path, launch_arg);
      else wm_exec(wins, &focus, big, launch_path);
      bv_abriu();
      DV.launch_ok = 0;   /* nao abriu Command nem programa: nao fica para o proximo */
      need_draw = 1;
    } else if (bxr_ativo) {
      bxr_passo();   /* os programas de uma BOX salva */
    }
    killq_service();
    if (run_close_pending) {
      int k;
      run_close_pending = 0;
      for (k = 0; k < WM_MAX; k++) {
        if (!wins[k].used || !wins[k].auto_close) continue;
        task_forget_win(&wins[k]);
        if (wins[k].st) {
          kfree(wins[k].st);
          wins[k].st = 0;
        }
        if (app_win == &wins[k]) app_win = 0;
        wins[k].auto_close = 0;
        wins[k].used = 0;
        if (focus == k) {
          int j;
          focus = -1;
          for (j = 0; j < WM_MAX; j++)
            if (wins[j].used) { focus = j; break; }
        }
      }
      need_draw = 1;
    }
    if (desk_dirty) {
      desk_dirty = 0;
      if (desk_refresh()) need_draw = 1;
    }
    if (ui_ia_launch) {
      ui_ia_launch = 0;
      if (!gui_raise_title("SODOS IA")) {
        autostart_launch = 1;
        host_open_ai(wins, &focus, big);
        autostart_launch = 0;
        need_draw = 1;
      }
    }
    /* Alt+Tab: miniaturas com o quadro de agora, depois o WINTAB.EXE. */
    if (at_req) {
      char exe[48];
      at_req = 0;
      at_snap(wins, title_h, scale, col_win, col_title, col_white, col_black, col_btn,
              col_inactive);
      need_draw = 1;
      if (at_n < 2) {
        at_end();
      } else if (at_res_alive()) {
        at_seq++; /* WINTAB ja na memoria: so acorda */
      } else if (desk_find("D:\\SODOS\\WINTAB.EXE", exe, (int)sizeof(exe))) {
        at_seq++;
        autostart_launch = 1; /* nao conta como abertura do usuario (KILLALL) */
        wm_exec(wins, &focus, big, exe);
        autostart_launch = 0;
      } else {
        /* sem o WINTAB: so passa para a janela de tras */
        at_act = at_list[1].id;
      }
    }
    if (at_act >= 0) {
      int id = at_act;
      at_act = -1;
      if (id >= AT_GUI && id < AT_GUI + GUI_MAX && gwins && gwins[id - AT_GUI].open) {
        gwins[id - AT_GUI].z = ++zseq;
        gwins[id - AT_GUI].min = 0;   /* Alt+Tab tambem traz a minimizada */
        gui_focus = id - AT_GUI;
        focus = -1;
      } else if (id >= 0 && id < WM_MAX && wins[id].used) {
        wm_raise(&wins[id]);
        focus = id;
      }
      at_end();
      need_draw = 1;
    }
    if (at_on && !at_req) {
      /* painel fechado (Esc ou fim do WINTAB), ou o WINTAB nunca abriu */
      if (at_gid >= 0 ? !(gwins && gwins[at_gid].open)
                      : (uint32_t)irq_ticks() - at_t0 > 1500u) {
        at_end();
        need_draw = 1;
      }
    }
    if (mgr_menu) {
      /* o menu do Gerenciador some com a janela, ou quando outra vem para a
       * frente, ou com outro menu aberto */
      int gi = wm_find_kind(wins, WM_KIND_MGR);
      if (gi < 0 || wins[gi].min || focus != gi || gui_focus >= 0 || menu_open || pop_open ||
          note_dlg || note_file_menu) {
        mgr_menu = 0;
        need_draw = 1;
      }
    }
    wm_no_partial = menu_open || pop_open || note_dlg || note_file_menu || mgr_menu || bxm_on();
    wk_vigia();   /* menu da tecla Win aberto e uma janela apareceu: fecha */
    /* Programa do Command passou a usar a tela 80x25: a janela cresce. */
    if (cons_dirty && cons_dirty->tty && cons_dirty->tty->on && cons_dirty->tty->fit) {
      int fi;
      cons_dirty->tty->fit = 0;
      for (fi = 0; fi < WM_MAX; fi++) {
        struct wm_win* fw = &wins[fi];
        int need_w = 80 * FONT_W * scale + 12;
        int need_h = title_h + 25 * glyph_rows() * scale + 6;
        if (!fw->used || fw->kind != WM_KIND_CMD || fw->st != (struct app_state*)cons_dirty) continue;
        if (wm_is_max(fw)) break;
        if (fw->w < need_w) fw->w = need_w;
        if (fw->h < need_h) fw->h = need_h;
        wm_clamp_rect(&fw->x, &fw->y, &fw->w, &fw->h, big);
        if (bx_elo[fi] && bx_elo[fi] <= bx_n) {   /* continua dentro da BOX dele */
          struct bx_jan bj;
          if (bx_janela(fi, wins, &bj)) bx_prende_uma(bx_elo[fi] - 1, &bj);
        }
        need_draw = 1;
        break;
      }
    }
    if (need_draw) {
      cons_dirty = 0; /* o quadro inteiro ja mostra */
    } else if (cons_dirty && !dc.on) {
      struct cmd_con* cd = cons_dirty;
      cons_dirty = 0;
      if (!cons_present(cd)) need_draw = 1;
    }
    /* A janela arrastada sumiu (programa fechou, por exemplo). */
    if ((dc.on || dc.capture) &&
        !(dc.wm >= 0 ? (drag == dc.wm && wins[dc.wm].used)
                     : (g_drag == dc.gw && gwins && gwins[dc.gw].open))) {
      dc_end();
      need_draw = 1;
    }
    /* Com entrada na fila, um quadro agora so mostraria uma posicao velha.
     * O limite garante um quadro mesmo com o mouse sem parar. */
    if ((need_draw || dc.moved) && (ps2in_pending() || rq_has()) && ++draw_skip < 64) {
      /* desenha depois de ler */
    } else if (dc.on) {
      draw_skip = 0;
      if (dc.moved) {
        if (dc.wm >= 0) dc_present(wins[dc.wm].x, wins[dc.wm].y, (int)mx, (int)my);
        else dc_present(gwins[dc.gw].ox, gwins[dc.gw].oy, (int)mx, (int)my);
      }
    } else if (need_draw) {
      uint32_t prof_t0 = (uint32_t)irq_ticks();
      int bar_ty = h - bar_h + (bar_h - ch) / 2;
      struct start_menu gm;
      int mi;
      start_menu_geom(&gm, w, h, bar_h, menu_w, menu_item_h, scale);
      gfx_frame_dmg = need_draw == 2;
      gfx_frame_begin();
      cursor_saved = 0;
      gfx_desk_clear();
      /* BOX sem janela atras: os icones do desktop ficam por cima. As outras
       * saem no paint_stacked, entre as janelas. */
      bx_draw_fundo(scale);
      if (!th_desk_icon("DOS", 12, 12, icon)) fill_rect(12, 12, icon, icon, col_win);
      desk_label(12, icon, 12 + icon + 2, "DOS", desk_mark == DESK_MARK_FIXED + 0, col_white,
                 col_black, scale);
      if (!th_desk_icon("ARQ", 12, icon2_y, icon))
        fill_rect(12, icon2_y, icon, icon, col_title);
      desk_label(12, icon, icon2_y + icon + 2, "ARQ", desk_mark == DESK_MARK_FIXED + 1, col_white,
                 col_black, scale);
      if (!th_desk_icon("WEB", 12, icon3_y, icon))
        draw_nav_icon(12, icon3_y, icon, col_title, col_white);
      desk_label(12, icon, icon3_y + icon + 2, "WEB", desk_mark == DESK_MARK_FIXED + 2, col_white,
                 col_black, scale);
      if (!th_desk_icon("CMD", 12, icon4_y, icon))
        draw_cmd_icon(12, icon4_y, icon, col_white, col_black);
      desk_label(12, icon, icon4_y + icon + 2, "CMD", desk_mark == DESK_MARK_FIXED + 3, col_white,
                 col_black, scale);
      desk_draw(icon, ch, scale, w, h, bar_h, col_desk, col_white, col_black);
      /* J2: com menu, popup, item levado (k_gui_dnd) ou ajuste de tamanho na
       * tela a placa nao copia as janelas com superficie na VRAM (o que esta
       * por cima delas nao entra na conta das partes visiveis). O arraste de
       * janela nao entra: o dc_present passa pelo gfx_gpu_show com a posicao
       * nova, e a janela arrastada sai das partes visiveis pelo z; so a foto
       * dele sai da RAM. Este estado so muda em quadro inteiro, e o arraste
       * rapido nao faz nenhum. */
      sup_estado(menu_open || pop_open || note_dlg || note_file_menu || mgr_menu || bxm_on() || dnd.on ||
                     g_rs >= 0 || bx_modo == 4,
                 fs_ativa() ? h : h - bar_h);
      paint_stacked(wins, title_h, scale, col_win, col_title, col_white, col_black,
                    col_btn, col_inactive);
      bv_setas();
      draw_taskbar(w, h, bar_h, ch, scale, start_w);
      if (gwins && g_rs >= 0) {
        /* contorno do novo tamanho enquanto arrasta o canto */
        uint32_t oc = gui_col(UI_ACCENT);
        fill_rect(g_rs_x, g_rs_y, g_rs_w, 2, oc);
        fill_rect(g_rs_x, g_rs_y + g_rs_h - 2, g_rs_w, 2, oc);
        fill_rect(g_rs_x, g_rs_y, 2, g_rs_h, oc);
        fill_rect(g_rs_x + g_rs_w - 2, g_rs_y, 2, g_rs_h, oc);
      }
      if (bx_modo == 4 && bx_iarr && bx_ic && bx_ip >= 0)
        dnd_desenha(wins, bx_ic[bx_ip].it.path, bx_ic[bx_ip].it.dir, -2, (int)mx, (int)my, icon,
                    ch, scale, w, h, bar_h);
      else if (dnd.on)
        dnd_desenha(wins, dnd.path, dnd.dir, dnd.src, (int)mx, (int)my, icon, ch, scale, w, h,
                    bar_h);
      else if (desk_press >= 0 && desk_press < desk_n && desk_arr &&
               (((int)my >= h - bar_h) || !z_empty(wins, (int)mx, (int)my) ||
                bx_alvo((int)mx, (int)my, 1) >= 0))
        /* icone do desktop sobre uma janela ou a barra: o desenho dele fica
         * atras, entao vai uma copia junto da seta */
        dnd_desenha(wins, desk_items[desk_press].path, desk_items[desk_press].dir, -1, (int)mx,
                    (int)my, icon, ch, scale, w, h, bar_h);
      if (menu_open) {
        menu_panel(gm.x, gm.y, gm.w, gm.h);
        for (mi = 0; mi < gm.n; mi++) {
          int hot = (mi == MENU_CFG && menu_cfg == 1) || (mi == MENU_SAIR && menu_cfg == 2) ||
                    ((int)mx >= gm.x && (int)mx < gm.x + gm.w &&
                     (int)my >= gm.y + mi * gm.item_h &&
                     (int)my < gm.y + (mi + 1) * gm.item_h);
          menu_row(gm.x + 1, gm.y + 2 + mi * gm.item_h, gm.w - 2, gm.item_h - 2,
                   menu_labels[mi], hot, mi == MENU_CFG || mi == MENU_SAIR, col_win, col_title, col_white, col_black,
                   scale);
        }
        menu_frame(gm.x, gm.y, gm.w, gm.h, col_black);
      }
      if (menu_open && menu_cfg == 2) {
        int si = sair_item(&gm, (int)mx, (int)my);
        menu_panel(gm.sair_x, gm.sair_y, gm.sair_w, gm.sair_h);
        for (mi = 0; mi < SAIR_N; mi++)
          menu_row(gm.sair_x + 1, gm.sair_y + 2 + mi * gm.item_h, gm.sair_w - 2, gm.item_h - 2,
                   sair_labels[mi], si == mi, 0, col_win, col_title, col_white, col_black, scale);
        menu_frame(gm.sair_x, gm.sair_y, gm.sair_w, gm.sair_h, col_black);
      }
      if (menu_open && menu_cfg == 1) {
        int tela_hot = menu_tela ||
                       wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y, gm.sub_w, gm.item_h);
        int font_hot = wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + gm.item_h,
                             gm.sub_w, gm.item_h);
        int adv_hot = wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + 2 * gm.item_h,
                            gm.sub_w, gm.item_h);
        int design_hot = wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + 3 * gm.item_h,
                               gm.sub_w, gm.item_h);
        int menu_hot = wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + 4 * gm.item_h,
                             gm.sub_w, gm.item_h);
        int lx_hot = wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + 5 * gm.item_h,
                           gm.sub_w, gm.item_h);
        int th_hot = wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + 6 * gm.item_h,
                           gm.sub_w, gm.item_h);
        menu_panel(gm.sub_x, gm.sub_y, gm.sub_w, gm.sub_h);
        menu_row(gm.sub_x + 1, gm.sub_y + 2, gm.sub_w - 2, gm.item_h - 2,
                 "Tela", tela_hot, 1, col_win, col_title, col_white, col_black, scale);
        menu_row(gm.sub_x + 1, gm.sub_y + 2 + gm.item_h, gm.sub_w - 2, gm.item_h - 2,
                 "Fontes", font_hot, 0, col_win, col_title, col_white, col_black, scale);
        menu_row(gm.sub_x + 1, gm.sub_y + 2 + 2 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
                 "Fontes avancadas", adv_hot, 0, col_win, col_title, col_white, col_black, scale);
        menu_row(gm.sub_x + 1, gm.sub_y + 2 + 3 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
                 "Design", design_hot, 0, col_win, col_title, col_white, col_black, scale);
        menu_row(gm.sub_x + 1, gm.sub_y + 2 + 4 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
                 "Menu", menu_hot, 0, col_win, col_title, col_white, col_black, scale);
        menu_row(gm.sub_x + 1, gm.sub_y + 2 + 5 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
                 "Abrir com", lx_hot, 0, col_win, col_title, col_white, col_black, scale);
        menu_row(gm.sub_x + 1, gm.sub_y + 2 + 6 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
                 "Temas", th_hot, 0, col_win, col_title, col_white, col_black, scale);
        menu_frame(gm.sub_x, gm.sub_y, gm.sub_w, gm.sub_h, col_black);
      }
      if (menu_open && menu_cfg == 1 && menu_tela) {
        menu_panel(gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h);
        for (mi = 0; mi < DISP_N; mi++) {
          int mode = mi - 1;
          int hot = (int)mx >= gm.mode_x && (int)mx < gm.mode_x + gm.mode_w &&
                    (int)my >= gm.mode_y + 2 + mi * gm.item_h &&
                    (int)my < gm.mode_y + 2 + (mi + 1) * gm.item_h;
          int on = mi == 0 ? gfx_mode_sel < 0
                           : ((uint32_t)gfx_w == gfx_mode_w[mode] &&
                              (uint32_t)gfx_h == gfx_mode_h[mode]);
          menu_row(gm.mode_x + 1, gm.mode_y + 2 + mi * gm.item_h, gm.mode_w - 2, gm.item_h,
                   mi == 0 ? "Padrao" : gfx_mode_name[mode], hot, 0,
                   col_win, col_title, col_white, col_black, scale);
          if (on)
            draw_string_scaled(gm.mode_x + gm.mode_w - FONT_W * scale - 6,
                               gm.mode_y + 2 + mi * gm.item_h +
                               (gm.item_h - (vga_bios_font_ok ? FONT_H : 8) * scale) / 2,
                               "*", hot ? col_white : col_black, hot ? col_title : col_win, scale);
        }
        menu_frame(gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h, col_black);
      }
      if (mgr_menu) {
        int gi = wm_find_kind(wins, WM_KIND_MGR);
        if (gi >= 0) {
          int fx, fy, fw, fh, ih;
          mgr_menu_rect(&wins[gi], title_h, scale, &fx, &fy, &fw, &fh, &ih);
          menu_panel(fx, fy, fw, fh);
          for (mi = 0; mi < MGR_MENU_N; mi++)
            menu_row(fx + 1, fy + 2 + mi * ih, fw - 2, ih, mgr_menu_item[mi], mgr_menu_hot == mi,
                     0, col_win, col_title, col_white, col_black, scale);
          menu_frame(fx, fy, fw, fh, col_black);
        }
      }
      {
        int ni = wm_find_kind(wins, WM_KIND_NOTE);
        if (ni >= 0 && wins[ni].used && note_file_menu) {
          int fx, fy, fw, fh, ih;
          note_filemenu_rect(&wins[ni], title_h, ch, big, &fx, &fy, &fw, &fh, &ih);
          fill_rect(fx, fy, fw, fh, col_win);
          fill_rect(fx, fy, fw, 1, col_black);
          fill_rect(fx, fy + fh - 1, fw, 1, col_black);
          fill_rect(fx, fy, 1, fh, col_black);
          fill_rect(fx + fw - 1, fy, 1, fh, col_black);
          draw_string_scaled(fx + 8, fy + 2, "Open", col_black, col_win, scale);
          draw_string_scaled(fx + 8, fy + 2 + ih, "Save", col_black, col_win, scale);
          draw_string_scaled(fx + 8, fy + 2 + 2 * ih, "Save as...", col_black, col_win, scale);
          draw_string_scaled(fx + 8, fy + 2 + 3 * ih, "Exit", col_black, col_win, scale);
        }
        if (note_dlg) {
          int dx, dy, dw, dh;
          int ex, ey, ew, eh, btn_y, list_y, li, shown;
          int item_h = ch + (big ? 4 : 2);
          int save_w = 5 * FONT_W * scale + 16;
          int cancel_w = 7 * FONT_W * scale + 12;
          uint32_t col_hi = gfx_bochs ? PIXA(0, 0, 128) : 1u;
          note_dlg_rect(w, h, bar_h, big, &dx, &dy, &dw, &dh);
          note_dlg_edit_geom(dx, dy, dw, dh, ch, scale, &ex, &ey, &ew, &eh, &btn_y);
          fill_rect(dx, dy, dw, dh, col_win);
          fill_rect(dx, dy, dw, title_h, col_title);
          draw_string_scaled(dx + 8, dy + 2,
                             note_dlg == NOTE_DLG_OPEN ? "Open" : "Save as...",
                             col_white, col_title, scale);
          list_y = dy + title_h + 8;
          fill_rect(dx + 8, list_y, dw - 16, ey - list_y - 8, col_white);
          note_list_vis = note_dlg_rows(ey - list_y - 8, item_h);
          note_list_clamp(note_list_vis);
          shown = note_list_n - note_list_off;
          if (shown > note_list_vis) shown = note_list_vis;
          if (shown < 0) shown = 0;
          for (li = 0; li < shown; li++)
            draw_fit(dx + 12, list_y + 4 + li * item_h, dw - 28,
                     note_list[note_list_off + li], col_black, col_white, scale);
          draw_string_scaled(dx + 8, ey + 4, "File name:", col_black, col_win, scale);
          fill_rect(ex - 2, ey - 2, ew + 4, eh + 4, col_black);
          if (note_dlg_sel && note_dlg_len > 0) {
            fill_rect(ex, ey, ew, eh, col_hi);
            draw_fit(ex + 4, ey + 4, ew - 8, note_dlg_name, col_white, col_hi, scale);
          } else {
            fill_rect(ex, ey, ew, eh, col_white);
            draw_fit(ex + 4, ey + 4, ew - 8, note_dlg_name, col_black, col_white, scale);
            fill_rect(ex + 4 + note_dlg_caret * FONT_W * scale, ey + 3, scale > 1 ? 2 : 1, ch, col_black);
          }
          fill_rect(dx + 8, btn_y, save_w, ch + 6, col_btn);
          draw_string_scaled(dx + 12, btn_y + 2,
                             note_dlg == NOTE_DLG_OPEN ? "Open" : "Save",
                             col_black, col_btn, scale);
          fill_rect(dx + dw - cancel_w - 8, btn_y, cancel_w, ch + 6, col_btn);
          draw_string_scaled(dx + dw - cancel_w - 4, btn_y + 2, "Cancel", col_black, col_btn, scale);
        }
      }
      if (pop_open) {
        int px, py, pw, ph;
        pop_geom(pop_x, pop_y, scale, w, h, bar_h, &px, &py, &pw, &ph);
        menu_panel(px, py, pw, ph);
        {
          int ih = (ph - 4) / pop_count(), k;
          for (k = 0; k < pop_count(); k++)
            menu_row(px + 1, py + 2 + k * ih, pw - 2, ih, pop_label(k), pop_hot == k, 0,
                     col_win, col_title, col_white, col_black, scale);
        }
        menu_frame(px, py, pw, ph, col_black);
      }
      if (bxm_on()) bxm_pinta(scale);
      if (dc.capture) {
        /* A janela pode estar meio fora da tela: a foto e tirada com ela
         * toda dentro (sx,sy) e depois dc_place a poe no lugar certo. */
        /* Duas fotos, sobre preto e sobre branco: dao a cor e o alfa. */
        int rx, ry, sx, sy, pass;
        /* vidro fosco: o conteudo comeca abaixo do titulo (gui_blit_win) */
        int gtop = dc.gw >= 0 && gwins[dc.gw].transp == 2 ? gwins[dc.gw].title_h : -1;
        dc_snap_bg();
        if (dc.wm >= 0) {
          rx = wins[dc.wm].x;
          ry = wins[dc.wm].y;
        } else {
          rx = gwins[dc.gw].ox;
          ry = gwins[dc.gw].oy;
        }
        dc_capture_pos(rx, ry, &sx, &sy);
        for (pass = 0; pass < 2; pass++) {
          dc_fill_img(sx, sy, pass);
          if (dc.wm >= 0) {
            wins[dc.wm].x = sx;
            wins[dc.wm].y = sy;
            wm_draw_window(&wins[dc.wm], 1, title_h, scale, col_win, col_title, col_white,
                           col_black, col_btn, col_inactive);
            wins[dc.wm].x = rx;
            wins[dc.wm].y = ry;
          } else {
            gwins[dc.gw].ox = sx;
            gwins[dc.gw].oy = sy;
            gui_draw_frame(&gwins[dc.gw], 1, col_title, col_white, col_black, col_btn,
                           col_inactive);
            gwins[dc.gw].ox = rx;
            gwins[dc.gw].oy = ry;
          }
          dc_snap_win(sx, sy, (int)mx, (int)my, pass, gtop);
        }
        dc_place(rx, ry);
      }
      if (mn.pede) {
        /* minimizar/restaurar: fotos sobre este quadro e a animacao (que
         * apresenta os quadros dela); o proximo quadro inteiro fecha */
        if (mn_fotos(title_h, scale, col_win, col_title, col_white, col_black, col_btn,
                     col_inactive)) {
          mn_toca((int)mx, (int)my, col_cursor);
        } else {
          cursor_redraw_at((int)mx, (int)my, col_cursor);
          gfx_frame_end();
        }
        mn_fim();
      } else {
        if (bx_modo == 1) {
          if (!bx_espera)
            bx_draw_prev(bx_ax, bx_ay, (int)mx, (int)my, scale, gui_col(UI_ACCENT), col_white);
          bx_dica(w, scale, ch, gui_col(UI_ACCENT), col_white);
        }
        cursor_redraw_at((int)mx, (int)my, col_cursor);
        gfx_frame_end();
      }
      prof_draw += (uint32_t)irq_ticks() - prof_t0;
      prof_frames++;
      need_draw = 0;
      draw_skip = 0;
    }

    {
      uint8_t scb = 0;
      int from_abs = 0;
      uint32_t prof_p0 = (uint32_t)irq_ticks();
      int kind;
      if (win_pend) {               /* a letra que sobrou do acento */
        win_syn = win_pend;
        win_pend = 0;
        kbd_e0 = 0;
        data = 0x39;                /* scancode qualquer de caractere */
        goto wm_key;
      }
      kind = input_poll(packet, &pkt_idx, &scb, &from_abs);
      prof_poll += (uint32_t)irq_ticks() - prof_p0;
      if (kind < 0) {
        vt_idle();   /* as telas do DOS ao fundo andam */
        /* Nada a fazer: empresta a CPU0 e o BKL as threads por 1 ms (o tique
         * do PIT acorda). Antes girava aqui com o BKL, e as threads dos
         * programas (o Claude no WINE: ~150) esperavam no bkl_take. */
        if (!need_draw && !win_api_dirty && !tasks_want_cpu()) kt_world_idle(1);
        else __asm__ volatile ("pause");
        continue;
      }
      in_ms = (uint32_t)irq_ticks();
      if (kind == 0) {
        int rf = gui_raw_focus(1);
        /* Janela crua (emulador): o byte vai inteiro, exceto as teclas do SO. */
        if (rf >= 0 && !win_os_key(scb) && !bxm_on()) {
          gq_push(&gwins[rf], GUI_EV_SCAN, 0, 0, scb);
          win_api_dirty = 1;
          continue;
        }
        data = scb;
        goto wm_key;
      }
      {
        int left;
        if (!from_abs)
          sys_mouse_place(mx + (int8_t)packet[1], my - (int8_t)packet[2]);
        mx = sys_mx;
        my = sys_my;
        if (bxm_on()) {   /* menu ou dialogo de uma BOX: o mouse e dele */
          int l = packet[0] & 1, r = (packet[0] >> 1) & 1;
          if (bxm_rato((int)mx, (int)my, l && !prev_left, r && !prev_right, mouse_wheel(), scale,
                       wins))
            need_draw = 1;
          prev_left = l;
          prev_right = r;
          if (!need_draw && !dc.on) cursor_draw((int)mx, (int)my, col_cursor);
          continue;
        }
        {
          int rf = gui_raw_focus(0);
          if (rf >= 0) {
            struct gui_win* g = &gwins[rf];
            int rx = (int)mx - g->ox, ry = (int)my - (g->oy + g->title_h);
            int btn = packet[0] & 7;
            int inside = rx >= 0 && ry >= 0 && rx < g->cw && ry < g->ch;
            if (inside || g->raw_btn) {
              gq_push_move(g, rx, ry, btn);
              win_api_dirty = 1;
            }
            g->raw_btn = btn && (g->raw_btn || inside);
          }
        }
        if (menu_open) {
          struct start_menu gm;
          int cfg = menu_cfg;
          int tela = menu_tela;
          int over_cfg, over_tela, over_font, over_adv, over_modes, over_main, over_sair;
          start_menu_geom(&gm, w, h, bar_h, menu_w, menu_item_h, scale);
          over_cfg = wm_pt((int)mx, (int)my, gm.x, gm.y + MENU_CFG * gm.item_h, gm.w, gm.item_h);
          over_tela = menu_cfg == 1 && wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y, gm.sub_w, gm.item_h);
          over_font = menu_cfg == 1 && wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + gm.item_h,
                                            gm.sub_w, gm.item_h);
          over_adv = menu_cfg == 1 && wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + 2 * gm.item_h,
                                           gm.sub_w, gm.item_h);
          over_modes = menu_tela && wm_pt((int)mx, (int)my, gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h);
          over_main = wm_pt((int)mx, (int)my, gm.x, gm.y, gm.w, gm.h);
          /* a linha do Sair, ou o proprio submenu dele ja aberto */
          over_sair = wm_pt((int)mx, (int)my, gm.x, gm.y + MENU_SAIR * gm.item_h, gm.w, gm.item_h) ||
                      (menu_cfg == 2 && sair_item(&gm, (int)mx, (int)my) >= 0);
          if (over_modes || over_tela) {
            cfg = 1;
            tela = 1;
          } else if (over_font || over_adv || over_cfg) {
            cfg = 1;
            tela = 0;
          } else if (over_sair) {
            cfg = 2;
            tela = 0;
          } else if (over_main) {
            cfg = 0;
            tela = 0;
          }
          if (cfg != menu_cfg || tela != menu_tela) {
            menu_cfg = cfg;
            menu_tela = tela;
            need_draw = 1;
          }
          {
            /* O destaque e calculado no desenho a partir do mouse: trocar de
             * linha precisa de um quadro inteiro. Sem isso so um redesenho
             * de janela de programa (need_draw 2, que com driver de placa so
             * mostra o retangulo dela) atualizava, e o menu ficava pela metade. */
            int row = -1;
            if (menu_tela && wm_pt((int)mx, (int)my, gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h))
              row = 200 + ((int)my - (gm.mode_y + 2)) / (gm.item_h > 0 ? gm.item_h : 1);
            else if (menu_cfg == 1 && wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y, gm.sub_w, gm.sub_h))
              row = 100 + ((int)my - gm.sub_y) / (gm.item_h > 0 ? gm.item_h : 1);
            else if (menu_cfg == 2 && sair_item(&gm, (int)mx, (int)my) >= 0)
              row = 300 + sair_item(&gm, (int)mx, (int)my);
            else if (over_main)
              row = ((int)my - gm.y) / (gm.item_h > 0 ? gm.item_h : 1);
            if (row != menu_row_hot) {
              menu_row_hot = row;
              need_draw = 1;
            }
          }
        }
        {
          int di = wm_find_kind(wins, WM_KIND_DISP);
          int hot = -1;
          if (di >= 0 && wins[di].used) {
            int ih = disp_row_h(scale);
            int vis = disp_vis_rows(&wins[di], title_h, scale);
            int y0 = wins[di].y + title_h + 4;
            disp_scroll_by(&wins[di], title_h, scale, 0);
            if (wm_pt((int)mx, (int)my, wins[di].x + 4, y0, wins[di].w - 8, vis * ih)) {
              hot = ((int)my - y0) / ih + disp_scroll;
              if (hot < 0 || hot >= DISP_N) hot = -1;
            }
          }
          if (hot != disp_hot) {
            disp_hot = hot;
            need_draw = 1;
          }
        }
        if (mgr_menu) {
          int gi = wm_find_kind(wins, WM_KIND_MGR);
          int hot = gi < 0 ? -1 : mgr_menu_hit(&wins[gi], title_h, scale, (int)mx, (int)my);
          if (hot != mgr_menu_hot) {
            mgr_menu_hot = hot;
            need_draw = 1;
          }
        }
        if (pop_open) {
          int px, py, pw, ph, hot;
          pop_geom(pop_x, pop_y, scale, w, h, bar_h, &px, &py, &pw, &ph);
          hot = -1;
          if (wm_pt((int)mx, (int)my, px, py, pw, ph)) {
            int ih = (ph - 4) / pop_count();
            if (ih > 0) hot = ((int)my - (py + 2)) / ih;
            if (hot < 0 || hot >= pop_count()) hot = -1;
          }
          if (hot != pop_hot) {
            pop_hot = hot;
            need_draw = 1;
          }
        }
        {
          int dz = mouse_wheel();
          int wh = -1;
          if (dz && note_dlg) {
            note_list_off += dz;
            note_list_clamp(note_list_vis > 0 ? note_list_vis : 6);
            need_draw = 1;
          } else if (dz) {
            int hk = HIT_NONE;
            int id = z_top(wins, (int)mx, (int)my, &hk);
            if (hk == HIT_WM) wh = id;
            if (hk == HIT_GUI && id >= 0) {
              /* janela de programa (navegador etc.): a roda vira evento dela */
              struct gui_win* gw = &gwins[id];
              int ry = (int)my - (gw->oy + gw->title_h);
              if (ry >= 0) gq_push(gw, GUI_EV_WHEEL, (int)mx - gw->ox, ry, dz);
            }
            if (wh >= 0) {
              if (wins[wh].kind == WM_KIND_NOTE) {
                note_scroll_by(&wins[wh], title_h + note_menubar_h(ch), scale, dz);
              } else if (wins[wh].kind == WM_KIND_CMD && wins[wh].st) {
                cmd_scroll((struct cmd_con*)wins[wh].st, dz * 3);
              } else if ((wins[wh].kind == WM_KIND_APP || wins[wh].kind == WM_KIND_RUN) &&
                         wins[wh].st) {
                app_scroll_by(wins[wh].st, app_vis_lines(&wins[wh], title_h, ch), dz);
              } else if (wins[wh].kind == WM_KIND_DISP) {
                disp_scroll_by(&wins[wh], title_h, scale, dz);
                if (disp_hot >= 0 &&
                    (disp_hot < disp_scroll ||
                     disp_hot >= disp_scroll + disp_vis_rows(&wins[wh], title_h, scale)))
                  disp_hot = -1;
              }
              need_draw = 1;
            }
          }
        }
        left = packet[0] & 1;
        /* BOX: com o modo ligado o rato e so da caixa (desenho, movimento ou
         * tamanho). Win+Enter liga o desenho; Esc cancela pelo teclado. */
        if (bx_modo && !menu_open && !note_dlg) {
          if (bx_modo == 1) {
            if (left && !prev_left) {
              bx_espera = 0;
              bx_ax = (int)mx;
              bx_ay = (int)my;
              need_draw = 1;
            } else if (bx_espera) {
              /* ainda sem o primeiro clique (o botao pode estar apertado no
               * "Novo ambiente" do menu) */
            } else if (left) {
              need_draw = 1;   /* a previa segue o rato */
            } else if (!left && prev_left) {
              bx_criar(bx_ax, bx_ay, (int)mx, (int)my, w, h, bar_h, wins);
              need_draw = 1;
            }
          } else if (bx_modo == 4) {
            /* atalho da BOX: solto no lugar, abre; arrastado, muda de lugar */
            int dx = (int)mx - bx_px, dy = (int)my - bx_py;
            if (!bx_iarr && (dx > 6 || dx < -6 || dy > 6 || dy < -6)) bx_iarr = 1;
            if (bx_iarr) need_draw = 1;
            if (!left) {
              int bi = bx_ip;
              bx_modo = 0;
              bx_ip = -1;
              if (bx_iarr) bx_ic_solta(bi, wins, (int)mx, (int)my, h, bar_h);
              else {
                /* o que abre por um atalho da BOX nasce nela */
                bv_abre(bx_ic && bi >= 0 && bi < BX_IC_MAX ? bx_ic[bi].num : 0, 0);
                bx_ic_abre(bi, wins, &focus, big);
                bv_abriu();
              }
              bx_iarr = 0;
              need_draw = 1;
            }
          } else {
            int bk = bx_sel;
            if (bk >= 0 && bk < bx_n) {
              if (bx_modo == 2) {
                int nx = (int)mx - bx_ox, ny = (int)my - bx_oy;
                if (nx < 4) nx = 4;
                if (ny < 4) ny = 4;
                if (nx + bx[bk].w > w - 4) nx = w - 4 - bx[bk].w;
                if (ny + bx[bk].h > h - bar_h - 4) ny = h - bar_h - 4 - bx[bk].h;
                if (nx != bx[bk].x || ny != bx[bk].y) {
                  bx_leva(nx, ny, wins);
                  bx[bk].x = nx;
                  bx[bk].y = ny;
                  need_draw = 1;
                }
              } else if (bx_modo == 3) {
                int nw = (int)mx - bx_ax, nh = (int)my - bx_ay;
                if (nw < BX_MIN_W) nw = BX_MIN_W;
                if (nh < BX_MIN_H) nh = BX_MIN_H;
                if (bx_ax + nw > w - 4) nw = w - 4 - bx_ax;
                if (bx_ay + nh > h - bar_h - 4) nh = h - bar_h - 4 - bx_ay;
                if (nw < BX_MIN_W) nw = BX_MIN_W;
                if (nh < BX_MIN_H) nh = BX_MIN_H;
                if (nw != bx[bk].w || nh != bx[bk].h) {
                  bx[bk].w = nw;
                  bx[bk].h = nh;
                  bx_aplica(bk, wins, 0);
                  need_draw = 1;
                }
              }
              if (!left && prev_left) {
                if (bx_modo == 3) bx_aplica(bk, wins, 1);
                bx_modo = 0;
                bx_prende(bk, wins);
                need_draw = 1;
              }
            } else {
              bx_modo = 0;
            }
          }
          prev_left = left;
          goto mouse_fim;
        }
        if ((left && !prev_left) || (((packet[0] >> 1) & 1) && !prev_right)) menu_fora((int)mx, (int)my);
        if (!left && prev_left && desk_press >= 0 && !desk_arr) {
          /* abre so no segundo clique (o soltar dos dois, perto e em ate 450 ms);
           * o primeiro so marca o icone */
          if (dbl_click(6000 + desk_press, (int)mx, (int)my)) desk_soltou = desk_press;
          desk_press = -1;
        }
        if (left && gwins && g_rs >= 0 && g_rs < GUI_MAX && gwins[g_rs].open) {
          rs_apply((int)mx, (int)my, 200, gwins[g_rs].title_h + 60, w, h - bar_h, &g_rs_x,
                   &g_rs_y, &g_rs_w, &g_rs_h);
          need_draw = 1;
        } else if (left && gwins && g_drag >= 0 && g_drag < GUI_MAX && gwins[g_drag].open) {
          struct gui_win* gd = &gwins[g_drag];
          int gcs = gd->title_h - 4;
          gd->ox = (int)mx - g_drag_ox;
          gd->oy = (int)my - g_drag_oy;
          /* pode sair da tela; a barra de titulo continua alcancavel */
          win_keep_title(&gd->ox, &gd->oy, gd->cw, gd->title_h, bar_h, TB_PAD + 2 * gcs + 4);
          if (!dc_track(-1, g_drag, gwins[g_drag].cw, gwins[g_drag].title_h + gwins[g_drag].ch))
            need_draw = 1;
        } else if (left && gwins && g_cap >= 0 && g_cap < GUI_MAX && gwins[g_cap].open) {
          gq_push(&gwins[g_cap], GUI_EV_DRAG, (int)mx - gwins[g_cap].ox,
                  (int)my - (gwins[g_cap].oy + gwins[g_cap].title_h), 1);
          /* levando um item (k_gui_dnd): ele segue a seta */
          if (dnd.on && dnd.src == g_cap && ((int)mx != dnd.x || (int)my != dnd.y)) {
            dnd.x = (int)mx;
            dnd.y = (int)my;
            need_draw = 1;
          }
        } else if (left && drag >= 0 && wins[drag].used) {
          int min_w = big ? 180 : 120;
          int min_h = big ? 100 : 70;
          if (drag_mode == 0) {
            wins[drag].x = (int)mx - drag_ox;
            wins[drag].y = (int)my - drag_oy;
          } else {
            rs_apply((int)mx, (int)my, min_w, min_h, w, h - bar_h, &wins[drag].x,
                     &wins[drag].y, &wins[drag].w, &wins[drag].h);
          }
          /* Pode sair pela esquerda, direita e por baixo (o desenho e cortado
           * nas bordas); a barra de titulo fica alcancavel. */
          win_keep_title(&wins[drag].x, &wins[drag].y, wins[drag].w, title_h, bar_h,
                         TB_PAD + 2 * (title_h - 4) + 4);
          if (drag_mode != 0 || !dc_track(drag, -1, wins[drag].w, wins[drag].h))
            need_draw = 1;
        } else if (left && prev_left && sel_drag >= 0 && wins[sel_drag].used) {
          /* arrastando: a ponta da marcacao segue o mouse */
          struct wm_win* sw = &wins[sel_drag];
          if (sw->kind == WM_KIND_NOTE) {
            int top = title_h + note_menubar_h(ch);
            int k = note_hit(sw, top, scale, (int)mx, (int)my);
            if (k != note_caret) {
              note_caret = k;
              note_follow_caret(sw, top, scale);
              need_draw = 1;
            }
          } else if (sw->kind == WM_KIND_CMD && sw->st) {
            struct cmd_con* cc = (struct cmd_con*)sw->st;
            int r, k;
            cmd_hit(sw, cc, title_h, scale, (int)mx, (int)my, &r, &k);
            if (r != cc->br || k != cc->bc) {
              cc->br = r;
              cc->bc = k;
              need_draw = 1;
            }
          }
        } else if (left && prev_left && desk_press >= 0 && desk_press < desk_n) {
          int dx = (int)mx - desk_press_mx, dy = (int)my - desk_press_my;
          if (!desk_arr && (dx > 6 || dx < -6 || dy > 6 || dy < -6)) {
            desk_arr = 1;
            pgc_limpa(); /* os pratos guardados valem ate um icone sair do lugar */
          }
          if (desk_arr) {
            int nx = (int)mx - desk_press_ox, ny = (int)my - desk_press_oy;
            if (nx < 0) nx = 0;
            if (ny < 0) ny = 0;
            if (nx > (int)w - icon) nx = (int)w - icon;
            if (ny > (int)h - bar_h - icon - ch - 6) ny = (int)h - bar_h - icon - ch - 6;
            if (nx != desk_drag_x || ny != desk_drag_y) {
              desk_drag_x = nx;
              desk_drag_y = ny;
              need_draw = 1;
            }
          }
        } else if ((left && !prev_left) || desk_soltou >= 0) {
          int handled = 0;
          int icons_on;
          if (left && !prev_left) {
            desk_kbd = 0;
            bx_px = (int)mx;
            bx_py = (int)my;
          }
          if (desk_ren >= 0) {
            desk_ren_commit();
            handled = 1;
            need_draw = 1;
          } else if (pop_open) {
            int px, py, pw, ph;
            pop_geom(pop_x, pop_y, scale, w, h, bar_h, &px, &py, &pw, &ph);
            pop_open = 0;
            if (wm_pt((int)mx, (int)my, px, py, pw, ph)) {
              int ih = (ph - 4) / pop_count();
              int item = ih > 0 ? ((int)my - (py + 2)) / ih : 0;
              if (pop_kind == 2) {
                /* atalho numa BOX: Abrir / Remover da BOX */
                if (item <= 0) {
                  bv_abre(bx_ic && pop_item >= 0 && pop_item < BX_IC_MAX ? bx_ic[pop_item].num : 0, 0);
                  bx_ic_abre(pop_item, wins, &focus, big);
                  bv_abriu();
                } else {
                  bx_ic_tira(pop_item);
                }
              } else if (pop_kind == 1) {
                /* icone: Abrir / Renomear */
                if (pop_item >= 0 && pop_item < desk_n) {
                  desk_mark_item(pop_item);
                  if (item <= 0) desk_activate(wins, &focus, big, pop_item);
                  else desk_ren_start(pop_item);
                }
              } else if (item <= 0) desk_new_folder();
              else if (item == 1) desk_new_file();
              else if (item == 2) wm_open_command(wins, &focus, big);
              else if (item == 3) wm_open_display(wins, &focus, big);
              else if (item == 5) bx_novo((int)mx, (int)my);
              else host_open_design(wins, &focus, big);
            }
            handled = 1;
            need_draw = 1;
          } else if (note_dlg) {
            int dx, dy, dw, dh;
            int ex, ey, ew, eh, btn_y, list_y, item_h, shown, li;
            int save_w = 5 * FONT_W * scale + 16;
            int cancel_w = 7 * FONT_W * scale + 12;
            int ni = wm_find_kind(wins, WM_KIND_NOTE);
            note_dlg_rect(w, h, bar_h, big, &dx, &dy, &dw, &dh);
            note_dlg_edit_geom(dx, dy, dw, dh, ch, scale, &ex, &ey, &ew, &eh, &btn_y);
            item_h = ch + (big ? 4 : 2);
            list_y = dy + title_h + 8;
            note_list_vis = note_dlg_rows(ey - list_y - 8, item_h);
            note_list_clamp(note_list_vis);
            shown = note_list_n - note_list_off;
            if (shown > note_list_vis) shown = note_list_vis;
            if (shown < 0) shown = 0;
            if (wm_pt((int)mx, (int)my, dx + 8, btn_y, save_w, ch + 6)) {
              if (ni >= 0) note_dlg_apply(&wins[ni]);
              else note_dlg = 0;
            } else if (wm_pt((int)mx, (int)my, dx + dw - cancel_w - 8, btn_y, cancel_w, ch + 6) ||
                       !wm_pt((int)mx, (int)my, dx, dy, dw, dh)) {
              note_dlg = 0;
            } else if (wm_pt((int)mx, (int)my, ex, ey, ew, eh)) {
              int col = ((int)mx - ex - 4) / (FONT_W * scale);
              if (col < 0) col = 0;
              if (col > note_dlg_len) col = note_dlg_len;
              note_dlg_caret = col;
              note_dlg_sel = 0;
            } else {
              for (li = 0; li < shown; li++) {
                if (wm_pt((int)mx, (int)my, dx + 8, list_y + 4 + li * item_h, dw - 16, item_h)) {
                  const char* row = note_list[note_list_off + li];
                  if (row[0] && row[1] == ':') note_dlg_drive = row[0];
                  note_dlg_set_name(row);
                  break;
                }
              }
            }
            handled = 1;
            need_draw = 1;
          } else if (note_file_menu) {
            int ni = wm_find_kind(wins, WM_KIND_NOTE);
            int fx, fy, fw, fh, ih;
            if (ni >= 0 && wins[ni].used) {
              note_filemenu_rect(&wins[ni], title_h, ch, big, &fx, &fy, &fw, &fh, &ih);
              if (wm_pt((int)mx, (int)my, fx, fy, fw, fh)) {
                int item = ((int)my - fy) / ih;
                note_file_menu = 0;
                if (item <= 0) note_open_dlg(NOTE_DLG_OPEN);
                else if (item == 1) {
                  note_save();
                  note_set_title(&wins[ni]);
                } else if (item == 2) note_open_dlg(NOTE_DLG_SAVEAS);
                else {
                  if (note_dirty) note_save();
                  wins[ni].used = 0;
                  focus = wm_find_kind(wins, WM_KIND_MGR);
                  if (focus < 0) focus = 0;
                }
              } else {
                note_file_menu = 0;
              }
            } else {
              note_file_menu = 0;
            }
            handled = 1;
            need_draw = 1;
          }
          if (!handled && mgr_menu) {
            int gi = wm_find_kind(wins, WM_KIND_MGR);
            int item = gi < 0 ? -1 : mgr_menu_hit(&wins[gi], title_h, scale, (int)mx, (int)my);
            mgr_menu = 0;
            if (item == 0) {
              host_open_taskmgr(wins, &focus, big);
            } else if (item == 1) {
              host_open_memaviso(wins, &focus, big);
            } else if (item == 2) {
              wins[gi].used = 0;
              focus = -1;
              mn_focus_top();   /* o foco vai para a janela de tras */
            }
            handled = 1;
            need_draw = 1;
          }
          if (handled) {
            /* ja tratado */
          } else if (!fs_ativa() &&
                     wm_pt((int)mx, (int)my, ui_logo_x(w, start_w), h - bar_h + 2, start_w, bar_h - 4)) {
            /* [Launcher] Enabled=1 no WIN.CFG: o LAUNCHER.EXE no lugar do menu */
            if (!menu_open && left && launcher_botao(wins, &focus, big)) menu_open = 0;
            else menu_open = !menu_open;
            menu_cfg = 0;
            menu_tela = 0;
            note_file_menu = 0;
            handled = 1;
            need_draw = 1;
          } else if (!menu_open && left &&
                     (av_barra_clique((int)mx, (int)my) || bx_barra_clique((int)mx, (int)my))) {
            handled = 1;
            need_draw = 1;
          } else if (!menu_open && left && bj_clique((int)mx, (int)my, 1)) {
            handled = 1;
            need_draw = 1;
          } else if (!menu_open && left && sd_clique((int)mx, (int)my)) {
            handled = 1;
            need_draw = 1;
          } else if (!menu_open && left && tb_clique((int)mx, (int)my)) {
            handled = 1;
            need_draw = 1;
          } else if (menu_open) {
            struct start_menu gm;
            start_menu_geom(&gm, w, h, bar_h, menu_w, menu_item_h, scale);
            if (menu_tela && wm_pt((int)mx, (int)my, gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h)) {
              int item = ((int)my - (gm.mode_y + 2)) / gm.item_h;
              if (item >= 0 && item < DISP_N && gfx_mode_pick(item - 1)) {
                serial_puts("[visual] tela ");
                serial_puts(item == 0 ? "padrao" : gfx_mode_name[item - 1]);
                serial_puts("\n");
                chrome_unbind();
                desk_free();
                return 1;
              }
              handled = 1;
              need_draw = 1;
            } else if (menu_cfg == 2 && sair_item(&gm, (int)mx, (int)my) >= 0) {
              int item = sair_item(&gm, (int)mx, (int)my);
              menu_open = 0;
              menu_cfg = 0;
              menu_tela = 0;
              if (item == 0) {
                serial_puts("[visual] Sair (menu)\n");
                win_session_free(wins);
                return 0;
              }
              sair_maquina(item);
              handled = 1;
              need_draw = 1;
            } else if (menu_cfg == 1 && wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y, gm.sub_w, gm.sub_h)) {
              int item = ((int)my - gm.sub_y) / gm.item_h;
              if (item <= 0) {
                menu_tela = 1;
              } else if (item == 1) {
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                wm_open_fonts(wins, &focus, big);
              } else if (item == 2) {
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                host_open_advanced(wins, &focus, big);
              } else if (item == 3) {
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                host_open_design(wins, &focus, big);
              } else if (item == 4) {
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                host_open_menu_cfg(wins, &focus, big);
              } else if (item == 5) {
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                host_open_linkext(wins, &focus, big);
              } else {
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                host_open_temas(wins, &focus, big);
              }
              handled = 1;
              need_draw = 1;
            } else if (wm_pt((int)mx, (int)my, gm.x, gm.y, gm.w, gm.h)) {
              int item = ((int)my - gm.y) / gm.item_h;
              if (item == MENU_CFG) {
                menu_cfg = 1;
                menu_tela = 0;
              } else if (item >= MENU_SAIR) {
                menu_cfg = 2;   /* submenu: Fechar ambiente, Reiniciar, Desligar */
                menu_tela = 0;
              } else {
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                if (item <= 0) wm_open_notepad(wins, &focus, big);
                else if (item == 1) wm_open_mgr(wins, &focus, big);
                else if (item == 2) wm_open_explorer(wins, &focus, big);
                else if (item == 4) wm_open_browser(wins, &focus, big);
                else if (item == 5) wm_open_command(wins, &focus, big);
              }
              handled = 1;
              need_draw = 1;
            }
          }
          /* janela na frente: os icones do fundo nao recebem o clique */
          icons_on = z_empty(wins, (int)mx, (int)my);
          if (handled) {
            /* ja tratado */
          } else if (icons_on && wm_pt((int)mx, (int)my, 12, icon4_y, icon, icon)) {
            menu_open = 0;
            menu_cfg = 0;
            menu_tela = 0;
            desk_mark_item(DESK_MARK_FIXED + 3);
            if (dbl_click(5903, (int)mx, (int)my)) wm_open_command(wins, &focus, big);
            handled = 1;
            need_draw = 1;
          } else if (icons_on && wm_pt((int)mx, (int)my, 12, icon3_y, icon, icon)) {
            menu_open = 0;
            menu_cfg = 0;
            menu_tela = 0;
            desk_mark_item(DESK_MARK_FIXED + 2);
            if (dbl_click(5902, (int)mx, (int)my)) wm_open_browser(wins, &focus, big);
            handled = 1;
            need_draw = 1;
          } else if (icons_on && wm_pt((int)mx, (int)my, 12, icon2_y, icon, icon)) {
            menu_open = 0;
            menu_cfg = 0;
            menu_tela = 0;
            desk_mark_item(DESK_MARK_FIXED + 1);
            if (dbl_click(5901, (int)mx, (int)my)) wm_open_notepad(wins, &focus, big);
            handled = 1;
            need_draw = 1;
          } else if (icons_on && wm_pt((int)mx, (int)my, 12, 12, icon, icon)) {
            menu_open = 0;
            menu_cfg = 0;
            menu_tela = 0;
            desk_mark_item(DESK_MARK_FIXED + 0);
            if (dbl_click(5900, (int)mx, (int)my)) wm_open_mgr(wins, &focus, big);
            handled = 1;
            need_draw = 1;
          } else if (icons_on && desk_soltou < 0 &&
                     (desk_i = desk_hit((int)mx, (int)my, icon, ch, scale, w, h, bar_h)) >= 0) {
            int ix = 0, iy = 0;
            menu_open = 0;
            menu_cfg = 0;
            menu_tela = 0;
            desk_mark_item(desk_i);
            (void)desk_place(desk_i, icon, ch, scale, w, h, bar_h, &ix, &iy);
            desk_press = desk_i;
            desk_press_mx = (int)mx;
            desk_press_my = (int)my;
            desk_press_ox = (int)mx - ix;
            desk_press_oy = (int)my - iy;
            desk_drag_x = ix;
            desk_drag_y = iy;
            desk_arr = 0;
            handled = 1;
            need_draw = 1;
          } else if (icons_on && desk_soltou >= 0 && desk_soltou < desk_n &&
                     (desk_i = desk_soltou) >= 0) {
            desk_soltou = -1;
            menu_open = 0;
            menu_cfg = 0;
            menu_tela = 0;
            desk_mark_item(desk_i);
            desk_activate(wins, &focus, big, desk_i);
            handled = 1;
            need_draw = 1;
          } else if (!menu_open && left && z_livre(wins, (int)mx, (int)my) &&
                     bx_clique((int)mx, (int)my, wins)) {
            handled = 1;
            need_draw = 1;
          } else {
            int hit = -1;
            int hk = HIT_NONE;
            int id = z_top(wins, (int)mx, (int)my, &hk);
            if (menu_open) {
              menu_open = 0;
              menu_cfg = 0;
              menu_tela = 0;
              need_draw = 1;
            }
            if (hk == HIT_NONE && (int)my < h - bar_h && desk_mark != -1) {
              /* clique no desktop vazio: nenhum icone fica marcado */
              desk_mark_item(-1);
              need_draw = 1;
            }
            if (hk == HIT_NONE && (int)my < h - bar_h && bx_sel >= 0) {
              /* clique fora das BOX: nenhuma fica selecionada */
              bx_sel = -1;
              need_draw = 1;
            }
            if (hk == HIT_GUI) {
              struct gui_win* gw = &gwins[id];
              int relx = (int)mx - gw->ox;
              int rely = (int)my - (gw->oy + gw->title_h);
              int close_s = gw->title_h - 4;
              gw->z = ++zseq;
              gui_focus = id;
              focus = -1;
              int rc;
              if (gw->panel) {
                gq_push(gw, GUI_EV_DOWN, relx, rely, 1);
                g_cap = id;
              } else if (wm_pt((int)mx, (int)my, gw->ox + gw->cw - close_s - TB_PAD, gw->oy + 2,
                        close_s, close_s)) {
                gq_push(gw, GUI_EV_CLOSE, 0, 0, 0);
              } else if (gw_btn_x(gw, 1) >= 0 &&
                         wm_pt((int)mx, (int)my, gw_btn_x(gw, 1), gw->oy + 2, close_s, close_s)) {
                gw_toggle_max(gw);
              } else if (gw_btn_x(gw, 2) >= 0 &&
                         wm_pt((int)mx, (int)my, gw_btn_x(gw, 2), gw->oy + 2, close_s, close_s)) {
                mn_minimiza(-1, id, 1);   /* o foco vai para a de tras (c_focus = &focus) */
              } else if (!(gw->estilo & GUI_EST_SEM_RESIZE) &&
                         (rc = win_corner((int)mx, (int)my, gw->ox, gw->oy, gw->cw,
                                          gw->title_h + gw->ch, big ? 12 : 8)) != 0) {
                /* canto: o contorno segue o rato; o buffer muda ao soltar */
                rs_begin(rc, (int)mx, (int)my, gw->ox, gw->oy, gw->cw, gw->title_h + gw->ch);
                g_rs = id;
                g_rs_x = gw->ox;
                g_rs_y = gw->oy;
                g_rs_w = gw->cw;
                g_rs_h = gw->title_h + gw->ch;
              } else if (rely < 0 && !(gw->estilo & GUI_EST_SEM_MAX) &&
                         dbl_click(1000 + id, (int)mx, (int)my)) {
                gw_toggle_max(gw);
              } else if (rely < 0) {
                g_drag = id;
                g_drag_ox = (int)mx - gw->ox;
                g_drag_oy = (int)my - gw->oy;
              } else {
                gq_push(gw, GUI_EV_DOWN, relx, rely, 1);
                g_cap = id;
              }
              need_draw = 1;
              handled = 1;
            } else if (hk == HIT_WM) {
              hit = id;
            }
            if (hit >= 0) {
              int close_s = title_h - 4;
              int close_x = wins[hit].x + wins[hit].w - close_s - TB_PAD;
              int rc = win_corner((int)mx, (int)my, wins[hit].x, wins[hit].y, wins[hit].w,
                                  wins[hit].h, big ? 12 : 8);
              int mb_h = note_menubar_h(ch);
              int fw = note_file_w(scale);
              wm_raise(&wins[hit]);
              focus = hit;
              if (wm_pt((int)mx, (int)my, close_x, wins[hit].y + 2, close_s, close_s)) {
                task_forget_win(&wins[hit]);
                if (wins[hit].st) {
                  kfree(wins[hit].st);
                  wins[hit].st = 0;
                }
                if (app_win == &wins[hit]) app_win = 0;
                wins[hit].used = 0;
                if (wins[hit].kind == WM_KIND_NOTE && note_dirty) note_save();
                note_file_menu = 0;
                note_dlg = 0;
                focus = wm_find_kind(wins, WM_KIND_MGR);
                if (focus < 0) focus = wm_find_kind(wins, WM_KIND_NOTE);
                if (focus < 0) focus = wm_find_kind(wins, WM_KIND_APP);
                if (focus < 0) focus = 0;
                if (focus >= 0 && focus < WM_MAX && wins[focus].used && !wins[focus].min)
                  wm_raise(&wins[focus]);
                else
                  mn_focus_top();   /* a escolhida esta minimizada (ou a vaga e vazia) */
              } else if (wm_pt((int)mx, (int)my, close_x - 2 * close_s - 8, wins[hit].y + 2,
                               close_s, close_s)) {
                mn_minimiza(hit, -1, 1);
              } else if (wm_pt((int)mx, (int)my, close_x - close_s - 4, wins[hit].y + 2, close_s,
                               close_s) ||
                         (wm_pt((int)mx, (int)my, wins[hit].x, wins[hit].y, wins[hit].w, title_h) &&
                          dbl_click(hit, (int)mx, (int)my))) {
                wm_toggle_max(&wins[hit], scale);
              } else if (rc) {
                drag = hit;
                drag_mode = rc;
                rs_begin(rc, (int)mx, (int)my, wins[hit].x, wins[hit].y, wins[hit].w,
                         wins[hit].h);
              } else if (wins[hit].kind == WM_KIND_APP && wins[hit].st && app_entry &&
                         wm_pt((int)mx, (int)my, wins[hit].x + 4,
                               wins[hit].y + title_h + 2, wins[hit].w - 8,
                               wins[hit].h - title_h - ch - 8)) {
                int ih = ch;
                int idx = ((int)my - (wins[hit].y + title_h + 2)) / ih;
                int cap = app_vis_lines(&wins[hit], title_h, ch);
                int row;
                app_scroll_by(wins[hit].st, cap, 0);
                row = wins[hit].st->view + idx;
                app_win = &wins[hit];
                if (idx >= 0 && idx < cap && row < wins[hit].st->nlines) {
                  wins[hit].st->click = row;
                  app_entry(WIN_MSG_CLICK, app_api_table, wins[hit].st);
                  if (app_open_req) {
                    app_open_req = 0;
                    if (linkext_fn && linkext_fn(app_open_path) == 0) {
                      /* LINKEXT.DLL abriu */
                    } else if (desk_is_video(app_open_path))
                      wm_open_video(wins, &focus, big, app_open_path);
                    else {
                      wm_open_notepad_file(wins, &focus, big, app_open_path);
                    }
                  }
                  if (app_run_req) {
                    app_run_req = 0;
                    wm_exec(wins, &focus, big, app_open_path);
                  }
                }
              } else if (wins[hit].kind == WM_KIND_NOTE &&
                         wm_pt((int)mx, (int)my, wins[hit].x + 4, wins[hit].y + title_h, fw, mb_h)) {
                note_file_menu = !note_file_menu;
                menu_open = 0;
              } else if (wins[hit].kind == WM_KIND_MGR &&
                         wm_pt((int)mx, (int)my, wins[hit].x + 4, wins[hit].y + title_h,
                               7 * FONT_W * scale + 12, mb_h)) {
                mgr_menu = 1;
                mgr_menu_hot = -1;
                menu_open = 0;
              } else if (wins[hit].kind == WM_KIND_FONT &&
                         wm_pt((int)mx, (int)my, wins[hit].x + 4,
                               font_list_y(&wins[hit], title_h, scale),
                               wins[hit].w - 8, 2 * (ch + (big ? 4 : 2)))) {
                int ih = ch + (big ? 4 : 2);
                int y0 = font_list_y(&wins[hit], title_h, scale);
                int item = ((int)my - y0) / ih;
                if (item <= 0) font_sel = vga_bios_font_ok ? 0 : 1;
                else if (item == 1) font_sel = 1;
              } else if (wins[hit].kind == WM_KIND_DISP &&
                         wm_pt((int)mx, (int)my, wins[hit].x + 4,
                               wins[hit].y + title_h + 4, wins[hit].w - 8,
                               disp_vis_rows(&wins[hit], title_h, scale) * disp_row_h(scale))) {
                int ih = disp_row_h(scale);
                int y0 = wins[hit].y + title_h + 4;
                int item = ((int)my - y0) / ih + disp_scroll;
                if (item >= 0 && item < DISP_N && gfx_mode_pick(item - 1)) {
                  serial_puts("[visual] tela ");
                  serial_puts(item == 0 ? "padrao" : gfx_mode_name[item - 1]);
                  serial_puts("\n");
                  chrome_unbind();
                  desk_free();
                  return 1;
                }
              } else if (wm_pt((int)mx, (int)my, wins[hit].x + wins[hit].w - 14,
                               wins[hit].y + wins[hit].h - 14, 14, 14)) {
                drag = hit;
                drag_mode = RS_R | RS_B;
                rs_begin(drag_mode, (int)mx, (int)my, wins[hit].x, wins[hit].y, wins[hit].w,
                         wins[hit].h);
              } else if (wm_pt((int)mx, (int)my, wins[hit].x, wins[hit].y, wins[hit].w, title_h)) {
                drag = hit;
                drag_mode = 0;
                drag_ox = (int)mx - wins[hit].x;
                drag_oy = (int)my - wins[hit].y;
              } else if (wins[hit].kind == WM_KIND_NOTE && !note_missing &&
                         wm_pt((int)mx, (int)my, wins[hit].x, wins[hit].y + title_h + mb_h,
                               wins[hit].w, wins[hit].h - title_h - mb_h)) {
                /* clicar poe o cursor e comeca a marcar; com Shift estende */
                int k = note_hit(&wins[hit], title_h + mb_h, scale, (int)mx, (int)my);
                int wa, wb;
                if (!keymap_shift()) note_anc = k;
                else if (note_anc < 0) note_anc = note_caret;
                note_caret = k;
                sel_drag = hit;
                if (dbl_click(hit, (int)mx, (int)my) &&
                    word_at(note_buf, note_len, note_dbl_pos(&wins[hit], title_h + mb_h, scale,
                                                             (int)mx, (int)my), &wa, &wb)) {
                  note_anc = wa;
                  note_caret = wb;
                  sel_drag = -1; /* arrastar nao desfaz a palavra */
                }
              } else if (wins[hit].kind == WM_KIND_CMD && wins[hit].st &&
                         wm_pt((int)mx, (int)my, wins[hit].x, wins[hit].y + title_h,
                               wins[hit].w, wins[hit].h - title_h)) {
                struct cmd_con* cc = (struct cmd_con*)wins[hit].st;
                int r, k;
                cmd_hit(&wins[hit], cc, title_h, scale, (int)mx, (int)my, &r, &k);
                if (!(keymap_shift() && cc->sel)) {
                  cc->ar = r;
                  cc->ac = k;
                }
                cc->br = r;
                cc->bc = k;
                cc->sel = 1;
                sel_drag = hit;
                if (dbl_click(hit, (int)mx, (int)my)) {
                  cmd_hit_cell(&wins[hit], cc, title_h, scale, (int)mx, (int)my, &r, &k);
                  cmd_word(cc, r, k);
                  sel_drag = -1;
                }
              }
              need_draw = 1;
              handled = 1;
            }
          }
          (void)handled;
        }
        if (!left) {
          if (desk_press >= 0 && desk_press < desk_n && desk_arr) {
            /* icone do desktop solto: na barra fixa; numa janela de programa
             * (Explorer) vai como GUI_EV_DROP; numa pasta do desktop entra
             * nela; senao fica onde soltou */
            struct desk_item* di = &desk_items[desk_press];
            int hk = HIT_NONE, id = z_top(wins, (int)mx, (int)my, &hk), alvo;
            if (bar_h > 0 && (int)my >= h - bar_h) {
              (void)dnd_pin(di->path, di->dir);
            } else if ((hk == HIT_NONE || hk == HIT_BOX) &&
                       bx_alvo((int)mx, (int)my, 1) >= 0) {
              /* dentro de uma BOX: fica um atalho la, e o icone no lugar dele */
              (void)bx_poe_icone(bx_em((int)mx, (int)my), di->path, di->dir, 0, (int)mx,
                                 (int)my);
            } else if (hk == HIT_GUI && id >= 0) {
              dnd.src = -1;
              if (!dnd_entrega(id, di->path, di->dir, (int)mx, (int)my))
                app_status_set("nao pode soltar aqui");
            } else if (hk == HIT_NONE &&
                       (alvo = desk_hit_skip((int)mx, (int)my, icon, ch, scale, w, h, bar_h,
                                             desk_press)) >= 0 &&
                       alvo < desk_n && desk_items[alvo].dir) {
              char to[DESK_PATH + DESK_NAME + 2];
              int n = 0, k, rc;
              for (k = 0; desk_items[alvo].path[k] && n < DESK_PATH; k++)
                to[n++] = desk_items[alvo].path[k];
              to[n++] = '\\';
              for (k = 0; di->name[k] && n < (int)sizeof(to) - 1; k++) to[n++] = di->name[k];
              to[n] = 0;
              rc = drives_rename(di->path, to);
              if (rc == 0) app_status_set("movido para a pasta");
              else if (rc == -3) app_status_set("ja existe um item com esse nome la");
              else app_status_set("nao foi possivel mover");
              desk_dirty = 1;
            } else if (hk == HIT_NONE) {
              desk_pos_set(desk_press, desk_drag_x, desk_drag_y);
            }
            need_draw = 1;
          }
          if (dnd.on) {
            dnd_soltar(wins, (int)mx, (int)my, icon, ch, scale, w, h, bar_h);
            need_draw = 1;
          }
          /* janela solta: se caiu numa BOX, fica presa dentro dela */
          if (drag >= 0 && drag < WM_MAX && wins[drag].used)
            bx_soltou(drag, (int)mx, (int)my, wins);
          if (g_drag >= 0 && gwins && g_drag < GUI_MAX && gwins[g_drag].open)
            bx_soltou(WM_MAX + g_drag, (int)mx, (int)my, wins);
          desk_press = -1;
          desk_arr = 0;
          desk_soltou = -1;
          if (gwins && g_rs >= 0 && g_rs < GUI_MAX && gwins[g_rs].open) {
            struct gui_win* rg = &gwins[g_rs];
            if (g_rs_x != rg->ox || g_rs_y != rg->oy || g_rs_w != rg->cw ||
                g_rs_h != rg->title_h + rg->ch) {
              if (gw_set_rect(rg, g_rs_x, g_rs_y, g_rs_w, g_rs_h - rg->title_h) == 0)
                rg->maxed = 0;
            }
            need_draw = 1;
          }
          g_rs = -1;
          if (gwins && g_cap >= 0 && g_cap < GUI_MAX && gwins[g_cap].open)
            gq_push(&gwins[g_cap], GUI_EV_UP, (int)mx - gwins[g_cap].ox,
                    (int)my - (gwins[g_cap].oy + gwins[g_cap].title_h), 1);
          g_cap = -1;
          g_drag = -1;
          drag = -1;
          sel_drag = -1;
          if (dc.on || dc.capture) {
            dc_end();
            need_draw = 1;
          }
        }
      mouse_fim:
        prev_left = left;
        {
          int right = (packet[0] >> 1) & 1;
          /* Botao direito numa janela de programa (Firefox: menu de contexto)
           * vai para ela como DOWN/UP com botao 2, como o esquerdo. */
          if (gwins && right && !prev_right && !note_dlg && !menu_open) {
            int hk = HIT_NONE;
            int id = z_top(wins, (int)mx, (int)my, &hk);
            if (hk == HIT_GUI && id >= 0 && id < GUI_MAX && gwins[id].open) {
              struct gui_win* gw = &gwins[id];
              int relx = (int)mx - gw->ox;
              int rely = (int)my - (gw->oy + gw->title_h);
              if (rely >= 0 && relx >= 0 && relx < gw->cw && rely < gw->ch) {
                gw->z = ++zseq;
                gui_focus = id;
                focus = -1;
                pop_open = 0;
                gq_push(gw, GUI_EV_DOWN, relx, rely, 2);
                g_rcap = id;
                need_draw = 1;
              }
            }
          } else if (!right && prev_right && g_rcap >= 0) {
            if (gwins && g_rcap < GUI_MAX && gwins[g_rcap].open)
              gq_push(&gwins[g_rcap], GUI_EV_UP, (int)mx - gwins[g_rcap].ox,
                      (int)my - (gwins[g_rcap].oy + gwins[g_rcap].title_h), 2);
            g_rcap = -1;
          }
          /* Botao direito num Command: copia o marcado ou cola (cmd_right_click). */
          if (right && !prev_right && !note_dlg && !menu_open && !pop_open &&
              cmd_right_click(wins, &focus, (int)mx, (int)my, title_h)) {
            need_draw = 1;
            prev_right = right;
            continue;
          }
          if (right && !prev_right && !note_dlg && !menu_open &&
              z_livre(wins, (int)mx, (int)my) &&
              bx_ic_hit(bx_em((int)mx, (int)my), (int)mx, (int)my) >= 0) {
            pop_kind = 2;
            pop_item = bx_ic_hit(bx_em((int)mx, (int)my), (int)mx, (int)my);
            pop_open = 1;
            pop_x = (int)mx;
            pop_y = (int)my;
            pop_hot = 0;
            note_file_menu = 0;
            need_draw = 1;
          } else if (right && !prev_right && !note_dlg && !menu_open &&
                     bj_clique((int)mx, (int)my, 2)) {
            need_draw = 1;
          } else if (right && !prev_right && !note_dlg && !menu_open && tb_em((int)mx, (int)my) >= 0) {
            tb_direito = 1;
            (void)tb_clique((int)mx, (int)my);
            tb_direito = 0;
            need_draw = 1;
          } else if (right && !prev_right && !note_dlg) {
            int t, on = 0;
            if (wm_pt((int)mx, (int)my, 0, h - bar_h, w, bar_h)) on = 1;
            if (menu_open) on = 1;
            if (wm_pt((int)mx, (int)my, 12, 12, icon, icon)) on = 1;
            if (wm_pt((int)mx, (int)my, 12, icon2_y, icon, icon)) on = 1;
            if (wm_pt((int)mx, (int)my, 12, icon3_y, icon, icon)) on = 1;
            if (wm_pt((int)mx, (int)my, 12, icon4_y, icon, icon)) on = 1;
            int di = -1;
            if ((di = desk_hit((int)mx, (int)my, icon, ch, scale, w, h, bar_h)) >= 0) on = 1;
            for (t = 0; t < WM_MAX && !on; t++) {
              if (wins[t].used && !wins[t].min && !run_hidden(&wins[t]) &&
                  wm_pt((int)mx, (int)my, wins[t].x, wins[t].y, wins[t].w, wins[t].h))
                on = 1;
            }
            for (t = 0; gwins && t < GUI_MAX && !on; t++) {
              if (gwins[t].open && !gwins[t].min && gw_pega(&gwins[t], (int)mx, (int)my))
                on = 1;
            }
            /* icone da pasta do desktop sem janela na frente: Abrir / Renomear */
            if (di >= 0 && !menu_open && z_empty(wins, (int)mx, (int)my)) {
              int t2, sobre = 0;
              for (t2 = 0; gwins && t2 < GUI_MAX && !sobre; t2++)
                if (gwins[t2].open && !gwins[t2].min && gw_pega(&gwins[t2], (int)mx, (int)my))
                  sobre = 1;
              if (!sobre) {
                if (desk_ren >= 0) desk_ren_commit();
                desk_mark_item(di);
                pop_kind = 1;
                pop_item = di;
                pop_open = 1;
                pop_x = (int)mx;
                pop_y = (int)my;
                pop_hot = 0;
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                note_file_menu = 0;
                need_draw = 1;
                prev_right = right;
                continue;
              }
            }
            if (!on) {
              if (desk_ren >= 0) desk_ren_commit();
              pop_kind = 0;
              pop_item = -1;
              pop_open = 1;
              pop_x = (int)mx;
              pop_y = (int)my;
              pop_hot = 0;
              menu_open = 0;
              menu_cfg = 0;
              menu_tela = 0;
              note_file_menu = 0;
              need_draw = 1;
            } else if (pop_open) {
              pop_open = 0;
              need_draw = 1;
            }
          }
          prev_right = right;
        }
        if (!need_draw && !dc.on) cursor_draw((int)mx, (int)my, col_cursor);
      }
      continue;
    }

    wm_key:
    {
      uint8_t sc = data;
      int kp = 0; /* Enter e / do teclado numerico: seguem como tecla comum */
      int syn = win_syn; /* != 0: tecla que sobrou do acento (win_pend) */
      win_syn = 0;
      int vt_to;
      /* Ctrl+F1..F12: telas do SO. Ctrl+F7 e esta. */
      vt_to = (!(sc & 0x80) && !kbd_e0 && kbd_ctrl_down()) ? vt_hotkey(sc) : -1;
      if (vt_to >= 0) {
        if (vt_to != VT_WIN) {
          win_vt_away(vt_to);
          pkt_idx = 0;
          shift_on = 0;
          need_draw = 1;
        }
        continue;
      }
      /* Ctrl+Backspace: sai do WIN e devolve a memoria do ambiente grafico.
       * Fica antes de qualquer janela, dialogo ou janela crua para nenhum
       * programa receber a combinacao. */
      if (!(sc & 0x80) && sc == 0x0E && kbd_ctrl_down()) {
        serial_puts("[visual] Ctrl+Backspace: fim do WIN\n");
        /* Antes de encerrar os programas: o que cada thread do Windows
         * espera. Quem sai pelo Ctrl+Backspace costuma ser quem viu um
         * programa parado (o Claude sem janela logo depois do boot). */
        wine_dump_waits();
        if (focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_NOTE && note_dirty)
          note_save();
        win_session_free(wins);
        return 0;
      }
      /* PrintScreen (E0 2A E0 37): a tela inteira vai para
       * Z:\SAVE\SCREENSHOT em PNG. Alt+PrtSc (o teclado manda 54; alguns
       * mandam E0 37 com o Alt apertado): so a janela em foco, em
       * D:\TEMP\printscreenwindow-*.png e na area de transferencia
       * (prtsc_janela). Nenhuma janela recebe a tecla. */
      if (!(sc & 0x80) && ((kbd_e0 && sc == 0x37) || sc == 0x54)) {
        int alt = sc == 0x54 || at_held;
        kbd_e0 = 0;
        shift_on = 0;   /* o E0 2A da sequencia e um Shift falso */
        if (alt) prtsc_janela(wins, focus);
        else prtscr_save(0, 0);
        continue;
      }
      /* Ctrl+Shift+S: recorte. O RECORTE.EXE (\SODOS) congela a tela, o
       * usuario marca um retangulo com o rato e o pedaco vai para
       * D:\TEMP\printscreenpartial-*.png e para a area de transferencia
       * (k_clip_area). Nenhuma janela recebe a tecla. */
      if (!(sc & 0x80) && sc == 0x1F && !kbd_e0 && shift_on && kbd_ctrl_down()) {
        static uint32_t rec_t;
        char exe[DESK_PATH];
        uint32_t now = (uint32_t)irq_ticks();
        if (gui_raise_title("Recorte")) {
          need_draw = 1;
        } else if (rec_t && now - rec_t < 2000u) {
          /* aberto ha pouco, o painel ainda nao apareceu */
        } else if (desk_find("D:\\SODOS\\RECORTE.EXE", exe, (int)sizeof(exe))) {
          rec_t = now | 1u;
          autostart_launch = 1;   /* nao conta como abertura do usuario */
          wm_exec(wins, &focus, big, exe);
          autostart_launch = 0;
          need_draw = 1;
        } else {
          serial_puts("[visual] Ctrl+Shift+S: sem D:\\SODOS\\RECORTE.EXE\n");
          app_status_set("sem D:\\SODOS\\RECORTE.EXE");
        }
        continue;
      }
      /* Alt+Tab: troca de janela. O WINTAB.EXE mostra a pilha enquanto o Alt
       * esta apertado e soltar o Alt escolhe; nenhuma janela recebe o Tab. */
      if ((sc & 0x7F) == 0x38) {
        at_held = !(sc & 0x80);
        if (!at_held && at_on) at_alt = 0;
      }
      if (sc == 0x0F && !kbd_e0 && at_held) {
        if (!at_on) {
          at_on = 1;
          at_req = 1;
          at_tabs = 0;
          at_gid = -1;
          at_t0 = (uint32_t)irq_ticks();
        }
        at_alt = 1;
        at_tabs += shift_on ? -1 : 1;
        continue;
      }
      /* Tecla Win (E0 5B / E0 5C): apertar e soltar sem outra tecla no meio
       * abre ou fecha o WINMENU (wk_toca). Nenhuma janela recebe a tecla. */
      if (kbd_e0 && ((sc & 0x7F) == 0x5B || (sc & 0x7F) == 0x5C)) {
        kbd_e0 = 0;
        if (!(sc & 0x80)) {
          if (!wk_held) {
            wk_outra = 0;
            wk_limpo = 1;
          }
          wk_held = 1;
        } else {
          if (wk_held && !wk_outra) {
            wk_toca(wins, &focus, big);
            need_draw = 1;
          }
          wk_held = 0;
        }
        continue;
      }
      /* Win+Enter: nova BOX (o rato desenha o quadrado). Win+Shift+Enter:
       * apaga a BOX sob o rato. Nenhuma janela recebe a tecla. */
      if (wk_held && wk_limpo && !(sc & 0x80) && !kbd_e0 && sc == 0x1C && wk_gid() < 0 &&
          !kbd_ctrl_down() && !kbd_alt_down()) {
        wk_outra = 1;
        if (keymap_shift()) bx_apaga_sob((int)mx, (int)my);
        else bx_novo((int)mx, (int)my);
        need_draw = 1;
        continue;
      }
      /* Areas: Win+1..4, Win+Shift+1..4, Ctrl+Win+setas (com o menu da tecla Win
       * aberto ele fecha antes, devolvendo as janelas que escondeu) */
      if (wk_held && wk_limpo && !(sc & 0x80) && sc != 0xE0 && !kbd_alt_down() &&
          ((kbd_e0 && kbd_ctrl_down() && (sc == 0x4B || sc == 0x4D)) ||
           (!kbd_e0 && !kbd_ctrl_down() && sc >= 0x02 && sc < 0x02 + AV_N))) {
        wk_outra = 1;
        if (wk_gid() >= 0) wk_toca(wins, &focus, big);
        /* o Shift do teclado: o shift_on fica preso quando a soltura vai para
         * o programa do Command em foco (o Win+3 seguinte virava Win+Shift+3) */
        av_tecla(sc, keymap_shift(), prev_left);
        kbd_e0 = 0;
        need_draw = 1;
        continue;
      }
      /* Ctrl+Esc: o mesmo que a tecla Win (teclados e notebooks sem ela, ou
       * com ela presa pelo Fn). O Esc nao vai a janela nenhuma, nem o de
       * soltar: no desktop um Esc sozinho fecha o WIN. */
      if (!kbd_e0 && (sc & 0x7F) == SCANCODE_ESC && (kbd_ctrl_down() || ce_held)) {
        if (!(sc & 0x80)) {
          if (!ce_held) {
            wk_toca(wins, &focus, big);
            need_draw = 1;
          }
          ce_held = 1;
        } else {
          ce_held = 0;
        }
        continue;
      }
      /* Hotkey= do [Launcher] (WIN.CFG): abre ou fecha o LAUNCHER.EXE */
      if (launcher_tecla(wins, &focus, big, sc, kbd_e0)) {
        need_draw = 1;
        continue;
      }
      /* Shift/Ctrl/Alt nao contam para o BOX (Win+Shift+Enter), mas contam
       * como "outra tecla" para o WINMENU, como antes. */
      if (wk_held && !(sc & 0x80) && sc != 0xE0) {
        wk_outra = 1;
        if (sc != 0x2A && sc != 0x36 && sc != 0x1D && sc != 0x38) wk_limpo = 0;
      }
      /* Alt+F4: fecha a janela em foco, como o X do titulo. A de programa
       * recebe GUI_EV_CLOSE (o WINE faz dele o SC_CLOSE). Sem janela em foco
       * nao faz nada: o WIN nao fecha por aqui. */
      if (!(sc & 0x80) && sc == 0x3E && !kbd_e0 && (at_held || kbd_alt_down())) {
        if (gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) {
          if (!gwins[gui_focus].panel) gq_push(&gwins[gui_focus], GUI_EV_CLOSE, 0, 0, 0);
        } else if (focus >= 0 && focus < WM_MAX && wins[focus].used && !wins[focus].min) {
          int was_note = wins[focus].kind == WM_KIND_NOTE;
          task_forget_win(&wins[focus]);
          if (wins[focus].st) {
            kfree(wins[focus].st);
            wins[focus].st = 0;
          }
          if (app_win == &wins[focus]) app_win = 0;
          wins[focus].used = 0;
          if (was_note && note_dirty) note_save();
          note_file_menu = 0;
          note_dlg = 0;
          focus = -1;
          mn_focus_top();   /* o foco vai para a janela de tras */
          need_draw = 1;
        }
        continue;
      }
      /* F11 (sem Shift, Ctrl nem Alt): tela cheia na janela em foco, por cima
       * da barra de tarefas; de novo, volta ao que era. O programa nao recebe
       * a tecla. Com modificador o F11 segue para o programa, como antes. */
      if (!(sc & 0x80) && sc == 0x57 && !kbd_e0 && !kbd_alt_down() && !kbd_ctrl_down() &&
          !keymap_shift() && !note_dlg && !menu_open) {
        if (gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) {
          if (!gwins[gui_focus].panel && !gwins[gui_focus].min && !gwins[gui_focus].raw) {
            gw_toggle_full(gui_focus);
            need_draw = 1;
            continue;
          }
        } else if (focus >= 0 && focus < WM_MAX && wins[focus].used && !wins[focus].min) {
          wm_toggle_full(wins, focus, scale, title_h);
          need_draw = 1;
          continue;
        }
      }
      if (keymap_kp_nav(sc)) kbd_e0 = 1; /* NumLock desligado: vira seta, Home... */
      if (kbd_e0 && !(sc & 0x80)) kp = keymap_ext_char(sc);
      if (bxm_on()) {
        /* menu ou dialogo de uma BOX: o teclado e dele */
        if (sc == 0xE0) {
          kbd_e0 = 1;
          continue;
        }
        if (!(sc & 0x80) && sc != SCANCODE_LSHIFT && sc != SCANCODE_RSHIFT) {
          if (kbd_e0 && !kp) bxm_tecla(0, sc, wins);
          else bxm_tecla(syn ? syn : kp ? kp : win_keychar(sc), 0, wins);
          need_draw = 1;
        }
        kbd_e0 = 0;
        continue;
      }
      if (desk_ren >= 0) {
        /* nome de icone do desktop em edicao: o teclado e dele. Setas, Home,
         * End e Del (E0 + codigo) andam no nome; antes o E0 se perdia aqui. */
        if (sc == 0xE0) {
          kbd_e0 = 1;
          continue;
        }
        if (!(sc & 0x80) && sc != SCANCODE_LSHIFT && sc != SCANCODE_RSHIFT) {
          if (kbd_e0 && !kp) desk_ren_nav(sc);
          else desk_ren_key(syn ? syn : kp ? kp : win_keychar(sc));
          need_draw = 1;
        }
        kbd_e0 = 0;
        continue;
      }
      /* Programa rodando no Command em foco: as teclas sao dele (k_getc). */
      if (!(gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) &&
          focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_CMD && wins[focus].st &&
          ((struct cmd_con*)wins[focus].st)->tty) {
        struct con_tty* ty = ((struct cmd_con*)wins[focus].st)->tty;
        if (sc == 0xE0) {
          kbd_e0 = 1;
          continue;
        }
        if (!(sc & 0x80) && sc != SCANCODE_LSHIFT && sc != SCANCODE_RSHIFT)
          tty_push(ty, syn ? syn : tty_key_of(sc, kbd_e0, kp));
        kbd_e0 = 0;
        continue;
      }
      if (kbd_e0 && !kp) {
        kbd_e0 = 0;
        if (!(sc & 0x80) && gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) {
          /* Setas, Home, End...: o ev[1] leva os modificadores (bit 0 Shift,
           * 1 Ctrl, 2 Alt). O WINE faz deles WM_KEYDOWN e GetKeyState: no
           * Chromium Ctrl+seta pula palavra e Shift+seta marca o texto. */
          int k = gui_key_ext(sc);
          int mods = (keymap_shift() ? 1 : 0) | (kbd_ctrl_down() ? 2 : 0) | (kbd_alt_down() ? 4 : 0);
          if (k) gq_push(&gwins[gui_focus], GUI_EV_KEY, mods, 0, k);
          continue;
        }
        if (note_dlg && !(sc & 0x80)) {
          if (sc == 0x4B && note_dlg_caret > 0) {
            note_dlg_sel = 0;
            note_dlg_caret--;
            need_draw = 1;
          } else if (sc == 0x4D && note_dlg_caret < note_dlg_len) {
            note_dlg_sel = 0;
            note_dlg_caret++;
            need_draw = 1;
          } else if (sc == 0x47) {
            note_dlg_sel = 0;
            note_dlg_caret = 0;
            need_draw = 1;
          } else if (sc == 0x4F) {
            note_dlg_sel = 0;
            note_dlg_caret = note_dlg_len;
            need_draw = 1;
          }
        } else if (!(sc & 0x80) && focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_CMD) {
          struct cmd_con* cc = (struct cmd_con*)wins[focus].st;
          struct cmd_geo cg;
          int pg = 1;
          if (cc) {
            cmd_geom(&wins[focus], cc, title_h, scale, &cg);
            pg = cg.vis > 2 ? cg.vis - 1 : 1;
          }
          if (sc == 0x48) cmd_hist(&wins[focus], 1);
          else if (sc == 0x50) cmd_hist(&wins[focus], -1);
          else if (sc == 0x53) cmd_key(&wins[focus], 0x7f);
          else if (cc && sc == 0x49) cmd_scroll(cc, -pg);            /* PgUp */
          else if (cc && sc == 0x51) cmd_scroll(cc, pg);             /* PgDn */
          else if (cc && kbd_ctrl_down() && sc == 0x47) cmd_scroll(cc, -CMD_ROWS); /* Ctrl+Home */
          else if (cc && kbd_ctrl_down() && sc == 0x4F) cmd_scroll(cc, CMD_ROWS);  /* Ctrl+End */
          else if (cc && (sc == 0x4B || sc == 0x4D || sc == 0x47 || sc == 0x4F))
            cmd_move(cc, sc, keymap_shift());
          if (!wm_present_win(&wins[focus])) need_draw = 1;
        } else if (!(sc & 0x80) && focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_NOTE) {
          int top = title_h + note_menubar_h(ch);
          if (sc == 0x53) {
            /* Del: apaga a marcacao ou o caractere sob o cursor */
            if (!note_del_sel() && note_caret < note_len) {
              note_anc = note_caret + 1;
              note_del_sel();
            }
          } else if (sc == 0x4B || sc == 0x4D || sc == 0x48 || sc == 0x50 ||
                     sc == 0x47 || sc == 0x4F) {
            note_move(&wins[focus], scale, sc, keymap_shift());
          }
          note_follow_caret(&wins[focus], top, scale);
          need_draw = 1;
        }
        continue;
      }
      kbd_e0 = 0;
      if (sc == 0xE0) {
        kbd_e0 = 1;
        continue;
      }
      if (sc == SCANCODE_LSHIFT || sc == SCANCODE_RSHIFT) {
        shift_on = 1;
        continue;
      }
      if (sc == (SCANCODE_LSHIFT | 0x80) || sc == (SCANCODE_RSHIFT | 0x80)) {
        shift_on = 0;
        continue;
      }
      if (sc & 0x80) continue;
      if (sc >= 128) continue;
      if (sc == SCANCODE_ESC) {
        if (bx_modo) {
          /* desenhando ou arrastando uma BOX: Esc so cancela (volta tudo) */
          bx_cancela(wins);
          app_status_set("BOX: cancelada");
          need_draw = 1;
          continue;
        }
        if (menu_open) {
          menu_open = 0;
          menu_cfg = 0;
          menu_tela = 0;
          need_draw = 1;
          continue;
        }
        if (note_dlg) {
          note_dlg = 0;
          need_draw = 1;
          continue;
        }
        if (note_file_menu) {
          note_file_menu = 0;
          need_draw = 1;
          continue;
        }
        if (mgr_menu) {
          mgr_menu = 0;
          need_draw = 1;
          continue;
        }
        if (gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) {
          gq_push(&gwins[gui_focus], GUI_EV_KEY, 0, 0, 27);
          continue;
        }
        if (focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_CMD) {
          cmd_set_input((struct cmd_con*)wins[focus].st, "");
          if (!wm_present_win(&wins[focus])) need_draw = 1;
          continue;
        }
        if (focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_NOTE && note_dirty)
          note_save();
        if (bx_sel >= 0) {
          /* no desktop, Esc solta a BOX em vez de fechar o WIN */
          bx_sel = -1;
          need_draw = 1;
          continue;
        }
        serial_puts("[visual] ESC\n");
        win_session_free(wins);
        return 0;
      }
      if (sc == SCANCODE_F2 && desk_kbd && desk_mark >= 0 && desk_mark < desk_n) {
        /* icone do desktop marcado pelo ultimo clique: F2 renomeia */
        desk_ren_start(desk_mark);
        need_draw = 1;
        continue;
      }
      if (((sc >= 0x3B && sc <= 0x44) || sc == 0x57 || sc == 0x58) && !kbd_alt_down() &&
          gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open &&
          !note_dlg && !menu_open) {
        /* F1..F12 para o programa (GUI_KEY_F1 + n; ev[1] = Shift/Ctrl como
         * nas setas): F3 Localizar proxima e F5 Hora/Data no NOTEPAD, F2
         * renomear e F5 atualizar no Explorer. */
        int fn = sc <= 0x44 ? sc - 0x3B : 10 + (sc - 0x57);
        int mods = (keymap_shift() ? 1 : 0) | (kbd_ctrl_down() ? 2 : 0);
        gq_push(&gwins[gui_focus], GUI_EV_KEY, mods, 0, 0x111 + fn);
        continue;
      }
      if (sc == SCANCODE_F2) {
        if (focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_NOTE) {
          note_save();
          note_set_title(&wins[focus]);
          need_draw = 1;
        }
        continue;
      }
      {
        char c = syn ? (char)syn : kp ? (char)kp : (char)win_keychar(sc);
        if (c == 27) {
          if (note_dlg) {
            note_dlg = 0;
            need_draw = 1;
            continue;
          }
          if (gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) {
            gq_push(&gwins[gui_focus], GUI_EV_KEY, 0, 0, 27);
            continue;
          }
          if (focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_NOTE && note_dirty)
            note_save();
          serial_puts("[visual] ESC (map)\n");
          win_session_free(wins);
          return 0;
        }
        if (c == 0) continue;
        if (note_dlg) {
          if (c == '\b') {
            note_dlg_backspace();
            need_draw = 1;
          } else if (c == '\n' || c == '\r') {
            int ni = wm_find_kind(wins, WM_KIND_NOTE);
            if (ni >= 0) note_dlg_apply(&wins[ni]);
            else note_dlg = 0;
            need_draw = 1;
          } else if ((unsigned char)c >= 32 && (unsigned char)c != 127) {
            note_dlg_insert(c);
            need_draw = 1;
          }
          continue;
        }
        if (gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) {
          /* Enter chega como 13 e Ctrl+Enter como 10 (o LF do DOS): o
           * programa decide. O WINE.DLL faz dele o Ctrl+Enter do Windows
           * (quebra de linha no campo; sem campo, amplia por k_gui_max); quem
           * trata 10 como Enter (gui.c, Firefox) segue igual. */
          int k = (c == '\n') ? (kbd_ctrl_down() ? '\n' : '\r') : (unsigned char)c;
          /* Ctrl+letra chega como caractere de controle (Ctrl+C = 3), como no
           * terminal. Ctrl+V cola a area de transferencia do kernel como
           * teclas, a nao ser que o programa a trate (k_gui_clip). Ctrl+H, I,
           * J e M seriam Backspace, Tab e Enter: chegam como GUI_KEY_CTRL +
           * letra (0x148 = Ctrl+H, Substituir no NOTEPAD). Com o Ctrl, ev[1]
           * leva os modificadores (bit 0 Shift, 1 Ctrl): Ctrl+Shift+S. */
          {
            /* Enter, Tab e Backspace levam o Shift no ev[1] (bit 0), como as
             * setas: Shift+Enter quebra a linha nos programas do Windows. */
            int mods = (k == '\r' || k == '\t' || k == '\b') && keymap_shift() ? 1 : 0;
            if (kbd_ctrl_down()) {
              int l = (unsigned char)c | 0x20;
              if (l >= 'a' && l <= 'z') {
                if (l == 'v' && !gwins[gui_focus].clip) {
                  gui_paste_start(gui_focus);
                  continue;
                }
                mods = (keymap_shift() ? 1 : 0) | 2;
                k = l - 'a' + 1;
                if (l == 'h' || l == 'i' || l == 'j' || l == 'm') k = 0x140 + k;
              }
            }
            gq_push(&gwins[gui_focus], GUI_EV_KEY, mods, 0, k);
          }
          continue;
        }
        /* Ctrl+Enter numa janela do WIN: no Bloco de notas e quebra de linha
         * (segue abaixo, como o Enter); nas outras (Command no prompt,
         * gerenciador, configuracoes...) amplia ou restaura, como o botao ao
         * lado do X. Programa rodando no Command recebe a tecla (tty, acima). */
        if (c == '\n' && kbd_ctrl_down() && focus >= 0 && wins[focus].used &&
            !wins[focus].min && wins[focus].kind != WM_KIND_NOTE) {
          wm_toggle_max(&wins[focus], scale);
          need_draw = 1;
          continue;
        }
        /* Ctrl+C copia, Ctrl+X recorta, Ctrl+V cola e Ctrl+A marca tudo, no
         * Command e no Bloco de notas. A area de transferencia e a do kernel,
         * a mesma do prompt do DOS. */
        if (kbd_ctrl_down() && focus >= 0 && wins[focus].used &&
            (wins[focus].kind == WM_KIND_CMD || wins[focus].kind == WM_KIND_NOTE)) {
          int l = (unsigned char)c | 0x20;
          if (l == 'c' || l == 'x' || l == 'v' || l == 'a') {
            if (wins[focus].kind == WM_KIND_CMD && wins[focus].st) {
              struct cmd_con* cc = (struct cmd_con*)wins[focus].st;
              if (l == 'c' || l == 'x') cmd_clip_copy(cc);
              if (l == 'x' && !cc->busy) cmd_del_sel(cc);
              if (l == 'v') cmd_paste(cc);
              if (l == 'a' && !cc->busy) {
                cc->sel = 1;
                cc->ar = cc->n;
                cc->ac = cmd_plen_of(cc);
                cc->br = cc->n;
                cc->bc = cc->ac + cc->inlen;
                cc->cur = cc->inlen;
              }
            } else if (wins[focus].kind == WM_KIND_NOTE) {
              int a, b;
              if (note_missing) {
                note_buf[0] = '\0';
                note_len = 0;
                note_caret = 0;
                note_anc = -1;
                note_missing = 0;
              }
              if ((l == 'c' || l == 'x') && note_sel(&a, &b)) clip_set(note_buf + a, b - a);
              if (l == 'x') note_del_sel();
              if (l == 'v') {
                static char t[CLIP_MAX];
                int n = clip_get(t, (int)sizeof(t));
                note_del_sel();
                note_insert(t, n);
              }
              if (l == 'a') {
                note_anc = 0;
                note_caret = note_len;
              }
              note_follow_caret(&wins[focus], title_h + note_menubar_h(ch), scale);
            }
            need_draw = 1;
            continue;
          }
        }
        if (focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_CMD) {
          if (cmd_key(&wins[focus], c)) {
            if (wins[focus].st) kfree(wins[focus].st);
            wins[focus].st = 0;
            wins[focus].used = 0;
            focus = wm_find_kind(wins, WM_KIND_MGR);
            if (focus < 0) focus = 0;
            need_draw = 1;
          } else if (c != '\n' && c != '\r' && !wm_present_win(&wins[focus])) {
            need_draw = 1; /* Enter: cmd_enter ja redesenhou */
          }
          continue;
        }
        if (!(focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_NOTE))
          continue;
        if (note_missing) {
          note_buf[0] = '\0';
          note_len = 0;
          note_caret = 0;
          note_anc = -1;
          note_missing = 0;
        }
        if (c == '\b') {
          /* apaga a marcacao ou o caractere antes do cursor */
          if (!note_del_sel() && note_caret > 0) {
            note_anc = note_caret - 1;
            note_del_sel();
          }
          note_follow_caret(&wins[focus], title_h + note_menubar_h(ch), scale);
          need_draw = 1;
          continue;
        }
        if (c == '\n' || c == '\r') c = '\n';
        note_del_sel(); /* digitar troca o que esta marcado */
        note_insert(&c, 1);
        note_follow_caret(&wins[focus], title_h + note_menubar_h(ch), scale);
        need_draw = 1;
      }
    }
  }
}

/* ---------------------------------------------------------------------------
 * API de configuracao de video (exportada como k_gui_quality, k_win_bg e
 * k_win_wallpaper). Usada pelo VIDEOCFG.EXE.
 * ------------------------------------------------------------------------- */
int gui_quality_get(void) { return gfx_quality; }

int gui_quality_set(int mode) {
  int old = gfx_quality;
  gfx_quality = mode ? 1 : 0;
  win_api_dirty = 1;
  return old;
}

int win_bg_set(uint32_t rgb) {
  if (desk_wall) {
    ufree(desk_wall);
    desk_wall = 0;
  }
  desk_rgb = rgb & 0xFFFFFFu;
  win_api_dirty = 1;
  return 0;
}

/* rgba: w*h*4 (R,G,B,A). Escala para a tela e guarda como fundo. */
int ui_menu_pos_set(int pos) {
  int old = ui_menu_pos;
  ui_menu_pos = pos ? 1 : 0;
  win_api_dirty = 1;
  return old;
}

int ui_glass_set(int on) {
  int old = ui_glass;
  ui_glass = on ? 1 : 0;
  win_api_dirty = 1;
  return old;
}

/* Pedido de abrir um programa no WIN (o laco executa no proximo quadro). */
int win_launch(const char* path) {
  int i = 0;
  if (!path || !path[0]) return -1;
  while (path[i] && i < (int)sizeof(launch_path) - 1) {
    launch_path[i] = path[i];
    i++;
  }
  launch_path[i] = 0;
  launch_arg[0] = 0;
  launch_drv_note();
  launch_pending = 1;
  return 0;
}

/* COMMAND [linha] (shell, API): o WIN abre um Command novo e roda a linha
 * nele, como se fosse digitada (no proximo quadro). 0 = pedido aceito; -1 o
 * WIN nao esta aberto; -2 ja ha outro pedido de abertura na fila. */
int win_command(const char* line) {
  if (!c_wins) return -1;
  return win_launch_arg("COMMAND.EXE", line ? line : "") == 0 ? 0 : -2;
}

/* LINKEXT.DLL: abrir exe com o arquivo (o laco do WIN executa no proximo quadro). */
int win_launch_arg(const char* exe, const char* arg) {
  int i;
  if (!exe || !exe[0] || !arg) return -1;
  if (launch_pending) return -1;
  for (i = 0; exe[i] && i < (int)sizeof(launch_path) - 1; i++) launch_path[i] = exe[i];
  launch_path[i] = 0;
  for (i = 0; arg[i] && i < (int)sizeof(launch_arg) - 1; i++) launch_arg[i] = arg[i];
  launch_arg[i] = 0;
  launch_drv_note();
  launch_pending = 1;
  return 0;
}

int win_is_doc(const char* name) {
  static const char* const prog[] = {"EXE", "BAT", "CMD", "COM", "BIN", "SOX", "ELF"};
  int i;
  if (!name || !name[0]) return 0;
  for (i = 0; i < (int)(sizeof(prog) / sizeof(prog[0])); i++)
    if (desk_ext_is(name, prog[i])) return 0;
  return 1;
}

/* Mesma ordem do duplo clique no desktop (desk_activate). */
int win_open_doc(const char* path) {
  if (!c_wins) return -1;
  if (!path || !path[0] || launch_pending) return -2;
  if (linkext_fn && linkext_fn(path) == 0) return 0;
  if (launch_pending) return -2;
  if (desk_is_image(path)) return win_launch_arg("@IMAGEM", path) == 0 ? 0 : -2;
  if (desk_is_video(path)) return win_launch_arg("@VIDEO", path) == 0 ? 0 : -2;
  if (desk_is_text(path)) return win_launch_arg("@NOTEPAD", path) == 0 ? 0 : -2;
  return win_launch_arg("@EXPLORER", path) == 0 ? 0 : -2;
}

int ui_ia_set(int on) {
  int old = ui_ia;
  ui_ia = on ? 1 : 0;
  if (ui_ia) ui_ia_launch = 1;
  win_api_dirty = 1;
  return old;
}

int ui_menu_pos_get(void) { return ui_menu_pos; }

int ui_theme_api(const char* set, struct ui_theme_info* out) {
  int rc = 0;
  if (set) rc = ui_theme_load(set);
  if (out) {
    int i;
    out->gen = ui_th.gen;
    out->modern = ui_th.modern;
    out->icons = ui_th.icons;
    for (i = 0; i < 15 && ui_th.name[i]; i++) out->name[i] = ui_th.name[i];
    out->name[i] = 0;
    {
      /* os programas usam dir para achar os .ICN: com iconesde=, a outra pasta */
      const char* d = ui_th.icon_dir[0] ? ui_th.icon_dir : ui_th.dir;
      for (i = 0; i < 39 && d[i]; i++) out->dir[i] = d[i];
      out->dir[i] = 0;
    }
    out->face = ui_th.w_face;
    out->bg = ui_th.w_bg;
    out->panel = ui_th.w_panel;
    out->text = ui_th.w_text;
    out->text_dim = ui_th.w_dim;
    out->text_dis = ui_th.w_dis;
    out->sel_bg = ui_th.w_sel;
    out->sel_text = ui_th.w_sel_text;
    out->field_bg = ui_th.w_field;
    out->border = ui_th.w_border;
    out->accent = ui_th.w_accent;
    out->radius = ui_th.w_radius;
    out->btn_h = ui_th.w_btn_h;
    out->row_h = ui_th.w_row_h;
  }
  return set ? rc : (int)ui_th.gen;
}
int ui_glass_get(void) { return ui_glass; }
int ui_ia_get(void) { return ui_ia; }

int win_wall_set(const uint8_t* rgba, int sw, int sh) {
  uint32_t* buf;
  int x, y;
  if (desk_wall) {
    ufree(desk_wall);
    desk_wall = 0;
  }
  if (!rgba || sw <= 0 || sh <= 0 || sw > 8192 || sh > 8192 || !gfx_bochs)
    return -1;
  buf = (uint32_t*)umalloc_owned((uint32_t)(gfx_w * gfx_h * 4u), 0);
  if (!buf) return -1;
  /* escala por passo fixo (16.16): sem divisao por pixel */
  for (y = 0; y < (int)gfx_h; y++) {
    uint32_t sy = (uint32_t)(((uint64_t)(uint32_t)y * (uint32_t)sh) / gfx_h);
    const uint8_t* row = rgba + (size_t)sy * (size_t)sw * 4;
    uint32_t acc = 0;
    uint32_t step = (uint32_t)(((uint64_t)(uint32_t)sw << 16) / gfx_w);
    uint32_t* out = buf + (size_t)y * (size_t)gfx_w;
    for (x = 0; x < (int)gfx_w; x++) {
      const uint8_t* p = row + (size_t)(acc >> 16) * 4u;
      out[x] = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
      acc += step;
    }
  }
  desk_wall = buf;
  desk_wall_w = gfx_w;
  desk_wall_h = gfx_h;
  win_api_dirty = 1;
  return 0;
}

/* Le D:\SODOS\VIDEO.CFG (mode=0|1, bg=RRGGBB, wall=1) e aplica.
 * O papel de parede vem de D:\SODOS\WALL.RAW: "SODW", u16 w, u16 h, RGB. */
static int cfg_hex(const char* s) {
  int v = 0, i;
  for (i = 0; i < 6; i++) {
    char c = s[i];
    int d;
    if (c >= '0' && c <= '9') d = c - '0';
    else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
    else break;
    v = v * 16 + d;
  }
  return v;
}

static void win_load_wall(void) {
  int sz;
  uint8_t* raw;
  unsigned w, h;
  uint8_t* rgba;
  unsigned k;
  sz = file_size("D:\\SODOS\\WALL.RAW");
  if (sz < 16 || sz > (24 << 20)) return;
  /* file_load escreve um NUL no fim e le no maximo max-1: reserva +1 */
  raw = (uint8_t*)umalloc_owned((uint32_t)sz + 1u, 0);
  if (!raw) return;
  if (file_load("D:\\SODOS\\WALL.RAW", (char*)raw, sz + 1) != sz) {
    ufree(raw);
    return;
  }
  if (!(raw[0] == 'S' && raw[1] == 'O' && raw[2] == 'D' && raw[3] == 'W')) {
    ufree(raw);
    return;
  }
  w = (unsigned)raw[4] | ((unsigned)raw[5] << 8);
  h = (unsigned)raw[6] | ((unsigned)raw[7] << 8);
  if (!w || !h || w > 4096 || h > 4096 ||
      8u + w * h * 3u > (unsigned)sz) {
    ufree(raw);
    return;
  }
  rgba = (uint8_t*)umalloc_owned(w * h * 4u, 0);
  if (rgba) {
    for (k = 0; k < w * h; k++) {
      rgba[k * 4] = raw[8 + k * 3];
      rgba[k * 4 + 1] = raw[9 + k * 3];
      rgba[k * 4 + 2] = raw[10 + k * 3];
      rgba[k * 4 + 3] = 255;
    }
    win_wall_set(rgba, (int)w, (int)h);
    ufree(rgba);
  }
  ufree(raw);
}

static void win_load_cfg(void) {
  static char cfg[1024]; /* wall= com nome longo (ate 255) */
  int n, i, mode = 0, wall = 0;
  uint32_t bg = 0;
  gpu_cfg_line(0, 0);
  n = file_load("D:\\SODOS\\VIDEO.CFG", cfg, (int)sizeof(cfg) - 1);
  if (n <= 0) return;
  cfg[n] = 0;
  i = 0;
  while (i < n) {
    int j = i, k;
    while (j < n && cfg[j] != '\n' && cfg[j] != '\r') j++;
    k = i;
    if (k + 5 <= j && cfg[k] == 'm' && cfg[k + 1] == 'o' && cfg[k + 2] == 'd' &&
        cfg[k + 3] == 'e' && cfg[k + 4] == '=') {
      mode = cfg[k + 5] == '1' ? 1 : 0;
    } else if (k + 3 <= j && cfg[k] == 'b' && cfg[k + 1] == 'g' &&
               cfg[k + 2] == '=') {
      bg = (uint32_t)cfg_hex(cfg + k + 3);
    } else if (k + 5 <= j && cfg[k] == 'w' && cfg[k + 1] == 'a' &&
               cfg[k + 2] == 'l' && cfg[k + 3] == 'l' && cfg[k + 4] == '=') {
      wall = (cfg[k + 5] != 0 && cfg[k + 5] != '\r' && cfg[k + 5] != '\n');
    } else if (k + 8 <= j && cfg[k] == 'm' && cfg[k + 1] == 'e' && cfg[k + 2] == 'n' &&
               cfg[k + 3] == 'u' && cfg[k + 4] == 'p' && cfg[k + 5] == 'o' &&
               cfg[k + 6] == 's' && cfg[k + 7] == '=') {
      ui_menu_pos = (cfg[k + 8] == '1' || cfg[k + 8] == '2') ? 1 : 0;
    } else if (k + 6 <= j && cfg[k] == 'g' && cfg[k + 1] == 'l' && cfg[k + 2] == 'a' &&
               cfg[k + 3] == 's' && cfg[k + 4] == 's' && cfg[k + 5] == '=') {
      ui_glass = cfg[k + 6] == '1';
    } else if (k + 3 <= j && cfg[k] == 'i' && cfg[k + 1] == 'a' && cfg[k + 2] == '=') {
      ui_ia = cfg[k + 3] == '1';
      if (ui_ia) ui_ia_launch = 1;
    } else if (k + 4 <= j && cfg[k] == 'g' && cfg[k + 1] == 'p' && cfg[k + 2] == 'u') {
      gpu_cfg_line(cfg + k, j - k);
    }
    while (j < n && (cfg[j] == '\n' || cfg[j] == '\r')) j++;
    i = j;
  }
  gfx_quality = mode ? 1 : 0;
  desk_rgb = bg;
  if (wall) win_load_wall();
  ui_theme_boot();
  serial_puts("[visual] cfg mode=");
  serial_u16((uint16_t)(mode + 1));
  serial_puts(" bg=");
  serial_hex32(bg);
  serial_puts("\n");
}

static void gfx_session_run(int session) {
  static int shift_on;
  static int kbd_e0;
  int pkt_idx;
  uint8_t packet[3];
  int32_t mx;
  int32_t my;
  int tx;
  int ty;
  uint32_t text_area_y0;
  uint32_t text_x0;
  uint32_t text_y0;
  uint32_t text_x1;
  uint32_t text_y1;
  uint32_t col_bg;
  uint32_t col_fg;
  uint32_t col_accent;
  uint32_t col_frame;
  uint32_t col_cursor;
  int vt_to = -1;   /* tela pedida com Ctrl+Fn durante o modo grafico */

  serial_puts("[visual] enter\n");
  (void)serial_log_save();   /* PC sem serial: D:\LOG\SERIAL.LOG ate aqui */
  if (!vga_bios_font_ok)
    vga_capture_bios_font();
  shift_on = 0;
  kbd_e0 = 0;
  pkt_idx = 0;
  cursor_saved = 0;
gfx_restart:
  gfx_bochs = 0;
  gfx_gop = 0;

  if (!gop_try_mode() && !bochs_try_mode()) {
    vga_mode13h();
    gfx_w = FB13_W;
    gfx_h = FB13_H;
    gfx_pitch_bytes = FB13_W;
    set_palette_color(0, 0, 0, 0);
    set_palette_color(1, 0, 0, 42);
    set_palette_color(2, 0, 42, 0);
    set_palette_color(14, 63, 63, 0);
    set_palette_color(15, 63, 63, 63);
    col_bg = 1u;
    col_fg = 15u;
    col_accent = 14u;
    col_frame = 15u;
    col_cursor = 14u;
    text_area_y0 = 128;
    text_x0 = 16;
    text_y0 = 132;
    text_x1 = (uint32_t)gfx_w - 16u;
    text_y1 = (uint32_t)gfx_h - 10u;
  } else {
    col_bg = PIXA(0, 0, 170);
    col_fg = PIXA(255, 255, 255);
    col_accent = PIXA(255, 255, 0);
    col_frame = PIXA(255, 255, 255);
    col_cursor = PIXA(255, 255, 0);
    text_area_y0 = (gfx_h * 2u) / 3u;
    text_x0 = 40;
    text_y0 = text_area_y0 + 24;
    text_x1 = gfx_w - 40;
    text_y1 = gfx_h - 24;
  }

  gfx_buf_init();
  gfx_live = 1;
  gfx_session_on = 1;
  if (session == GFX_SESSION_WIN) {
    win_load_cfg();
    gfx_gpu_try();
  }
  fbcon_suspend(1);
  font_cell_w = FONT_W;
  font_cell_h = vga_bios_font_ok ? FONT_H : 8;

  if (session == GFX_SESSION_WIN) {
    serial_puts("[visual] win desktop\n");
  } else {
    serial_puts("[visual] gfx_clear...\n");
    gfx_clear(col_bg);
    serial_puts("[visual] gfx_clear fim\n");
    {
      int m = (int)(gfx_w > 40 ? 20 : 10);
      fill_rect(m, m, (int)gfx_w - 2 * m, 6, col_frame);
      fill_rect(m, (int)gfx_h - 14, (int)gfx_w - 2 * m, 6, col_frame);
      fill_rect(m, m, 6, (int)gfx_h - 2 * m, col_frame);
      fill_rect((int)gfx_w - 14, m, 6, (int)gfx_h - 2 * m, col_frame);
    }

    {
      int title_x = (int)(gfx_w / 2u) - 16;
      int sub_x = (int)(gfx_w / 2u) - 144;
      if (title_x < 8) title_x = 8;
      if (sub_x < 8) sub_x = 8;
      draw_string_font(title_x, 60, "SO", col_fg, col_bg);
      draw_string_font(sub_x, 100, "Modo grafico", col_accent, col_bg);
      draw_string_font(24, 140, "ESC = sair | digite na area azul", col_fg, col_bg);
    }

    fill_rect((int)text_x0 - 4, (int)text_area_y0, (int)(text_x1 - text_x0 + 8),
              (int)(gfx_h - 8 - text_area_y0), col_bg);
  }

  {
    int ps2_ok;
    ps2in_raw(1);      /* o ACK do F4 e nosso, nao da IRQ12 */
    ps2_ok = ps2_mouse_init();
    ps2_enable_keyboard_port();
    ps2in_raw(0);
    if (tablet_hw_init() != 0) (void)xhci_mouse_init(ps2_ok);
    if (!ps2_ok) (void)i2chid_init();   /* touchpad I2C (notebook sem PS/2) */
  }
  ps2in_flush();       /* sobras de antes do WIN (eco do mouse, teclas velhas) */
  delay_loop();

  serial_puts("[visual] entrada no loop (ESC sai)\n");

  /* IRQ0 (timer), IRQ1 (teclado) e IRQ12 (mouse) ligadas: teclado e mouse
   * chegam pela fila de kernel/ps2in.c. */

  if (session == GFX_SESSION_WIN) {
    if (win_wm_run()) {
      bochs_disable_if_needed();
      serial_puts("[visual] troca de tela\n");
      (void)serial_log_save();
      goto gfx_restart;
    }
    goto gfx_session_leave;
  }

  sys_mouse_init();
  mx = sys_mx;
  my = sys_my;
  tx = (int)text_x0;
  ty = (int)text_y0;
  cursor_draw((int)mx, (int)my, col_cursor);

  /* PS/2: teclado (porto 1) vs rato (porto 2). Status bit 5 = auxiliar.
   * Pacote de rato: 3 bytes; o 1º tem sempre bit 3 (0x08). A meio do pacote
   * so aceitamos bytes como rato. Caso contrario e teclado (ou byte aux sem
   * cabecalho valido = tratar como tecla, nunca descartar em loop apertado). */
  for (;;) {
    uint8_t data = 0;
    uint8_t scb = 0;
    int from_abs = 0;
    int kind = input_poll(packet, &pkt_idx, &scb, &from_abs);
    if (kind < 0) {
      __asm__ volatile ("pause");
      continue;
    }
    if (kind == 1) {
      (void)mouse_wheel();
      if (from_abs) {
        mx = sys_mx;
        my = sys_my;
      } else {
        sys_mouse_place(mx + (int8_t)packet[1], my - (int8_t)packet[2]);
        mx = sys_mx;
        my = sys_my;
      }
      cursor_draw((int)mx, (int)my, col_cursor);
      continue;
    }
    data = scb;

    {
      uint8_t sc = data;
      int kp = 0;

      /* Ctrl+F1..F12 tambem troca de tela com o "visual" aberto: sai do modo
       * grafico e so entao seleciona a tela pedida. */
      if (!(sc & 0x80) && kbd_ctrl_down() && vt_hotkey(sc) >= 0) {
        vt_to = vt_hotkey(sc);
        break;
      }
      if (kbd_e0) {
        kbd_e0 = 0;
        if (!(sc & 0x80)) kp = keymap_ext_char(sc);
        if (!kp) continue;
      }
      if (sc == 0xE0) {
        kbd_e0 = 1;
        continue;
      }
      if (sc == SCANCODE_LSHIFT || sc == SCANCODE_RSHIFT) {
        shift_on = 1;
        continue;
      }
      if (sc == (SCANCODE_LSHIFT | 0x80) || sc == (SCANCODE_RSHIFT | 0x80)) {
        shift_on = 0;
        continue;
      }
      if (sc & 0x80)
        continue;

      if (sc >= 128)
        continue;

      if (sc == SCANCODE_ESC) {
        serial_puts("[visual] ESC\n");
        break;
      }

      {
        char c = kp ? (char)kp : (char)keymap_char(sc);
        if (c == 27) {
          serial_puts("[visual] ESC (map)\n");
          break;
        }
        if (c == 0)
          continue;

        if (c == '\b') {
          if (tx > (int)text_x0) {
            cursor_restore();
            tx -= font_cell_w;
            fill_rect(tx, ty, font_cell_w, font_cell_h, col_bg);
          }
          cursor_redraw_at((int)mx, (int)my, col_cursor);
          continue;
        }
        if (c == '\n' || c == '\r') {
          tx = (int)text_x0;
          ty += font_cell_h;
          if (ty + font_cell_h > (int)text_y1) {
            cursor_restore();
            fill_rect((int)text_x0 - 4, (int)text_area_y0, (int)(text_x1 - text_x0 + 8),
                      (int)(gfx_h - 8 - text_area_y0), col_bg);
            tx = (int)text_x0;
            ty = (int)text_y0;
          }
          cursor_redraw_at((int)mx, (int)my, col_cursor);
          continue;
        }
        if (c == '\t') {
          {
            int col = (tx - (int)text_x0) / font_cell_w;
            int next_col = ((col / 4) + 1) * 4;
            tx = (int)text_x0 + next_col * font_cell_w;
          }
          if (tx > (int)text_x1 - font_cell_w) {
            tx = (int)text_x0;
            ty += font_cell_h;
            if (ty + font_cell_h > (int)text_y1) {
              cursor_restore();
              fill_rect((int)text_x0 - 4, (int)text_area_y0, (int)(text_x1 - text_x0 + 8),
                        (int)(gfx_h - 8 - text_area_y0), col_bg);
              tx = (int)text_x0;
              ty = (int)text_y0;
            }
          }
          cursor_redraw_at((int)mx, (int)my, col_cursor);
          continue;
        }

        if (tx + font_cell_w > (int)text_x1) {
          tx = (int)text_x0;
          ty += font_cell_h;
          if (ty + font_cell_h > (int)text_y1) {
            cursor_restore();
            fill_rect((int)text_x0 - 4, (int)text_area_y0, (int)(text_x1 - text_x0 + 8),
                      (int)(gfx_h - 8 - text_area_y0), col_bg);
            tx = (int)text_x0;
            ty = (int)text_y0;
          }
        }
        cursor_restore();
        draw_char_font(tx, ty, c, col_fg, col_bg);
        tx += font_cell_w;
        cursor_redraw_at((int)mx, (int)my, col_cursor);
      }
    }
  }

gfx_session_leave:
  gfx_live = 0;
  gfx_session_on = 0;
  gpu_close();
  gfx_tela_uma();
  gfx_offscreen = 0;   /* com driver ele ficava 1 entre os quadros */

  cursor_restore();
  gfx_mode_sel = -1;
  serial_puts("[visual] modo texto 80x25 + DAC\n");
  bochs_disable_if_needed();
  if (vga_legacy()) {
    vga_mode_text();
    vga_dac_restore_std16();
  } else {
    fbcon_suspend(0);
  }
  clear_screen();
  if (vt_to >= 0 && session != GFX_SESSION_WIN) {
    int to = vt_to;
    vt_to = -1;
    vt_select(to);
  }
  serial_puts("[visual] fim\n");
}

void visual_run(void) {
  gfx_session_run(GFX_SESSION_VISUAL);
}

void win_run(void) {
  gfx_session_run(GFX_SESSION_WIN);
}

static void vram_name(char* d, const char* s) {
  int i;
  for (i = 0; i < 23 && s[i]; i++) d[i] = s[i];
  for (; i < 24; i++) d[i] = 0;
}

/* Para o TOP: a placa, a memoria de video e o que o modo grafico ocupa.
 * Le so o estado que ja existe; nao reprograma nada. */
int win_vram_info(struct k_vram* v) {
  uint32_t vram = 0, frame, n = 0, kb = 0;
  int i;
  if (!v) return -1;
  for (i = 0; i < (int)sizeof(*v); i++) ((uint8_t*)v)[i] = 0;
  v->lfb = pci_find_display(&v->pci_id);
  /* a placa pode estar atras de uma ponte (notebook: barramento 4) */
  if (!v->pci_id) v->pci_id = gpu_find_display();
  if (gfx_gop || (!gfx_session_on && !vga_legacy())) {
    const struct BootInfo* bi = bootinfo_get();
    vram_name(v->dev, "GOP (UEFI)");
    if (bi && bi->fb_addr) {
      v->lfb = (uint32_t)bi->fb_addr;
      /* o GOP so conta o quadro visivel; o resto da placa nao aparece */
      v->vram_kb = (uint32_t)(((uint64_t)bi->fb_pitch * bi->fb_height + 1023u) >> 10);
    }
  } else if (bochs_present()) {
    vram_name(v->dev, "Bochs VBE");
    if (bochs_vram_bytes(&vram)) v->vram_kb = vram >> 10;
  } else {
    vram_name(v->dev, "VGA");
    v->vram_kb = 256;
  }
  if (gpu_name()) {
    vram_name(v->drv, gpu_name());
    v->gpu_kb = gpu_mem_kb();
  }
  if (!gfx_session_on) {
    v->state = 0;
    /* tela de texto 80x25 (4 KB) + fonte no plano 2 (8 KB); no GOP o fbcon
     * desenha o texto no proprio framebuffer */
    if (vga_legacy()) {
      v->w = 80;
      v->h = 25;
      v->bpp = 4;
      v->pitch = 160;
      v->text_kb = 12;
    } else {
      v->front_kb = v->vram_kb;
    }
    return 0;
  }
  v->state = gfx_live ? 1 : 2;
  v->w = gfx_w;
  v->h = gfx_h;
  v->bpp = gfx_bochs ? 32 : 8;
  v->pitch = gfx_bochs ? gfx_pitch_bytes : FB13_W;
  frame = gfx_bochs ? gfx_pitch_bytes * gfx_h : FB13_W * FB13_H;
  v->front_kb = (frame + 1023u) >> 10;
  if (gfx_dbuf) v->page2_kb = v->front_kb;
  if (gfx_back) {
    v->back_addr = (uint32_t)(uintptr_t)gfx_back;
    v->back_kb = (gfx_w * gfx_h * (gfx_bochs ? 4u : 1u) + 1023u) >> 10;
  }
  if (desk_wall) v->wall_kb = (gfx_w * gfx_h * 4u + 1023u) >> 10;
  if (gwins) {
    for (i = 0; i < GUI_MAX; i++) {
      if (!gwins[i].open || !gwins[i].pix) continue;
      n++;
      kb += ((uint32_t)gwins[i].cw * (uint32_t)gwins[i].ch * 4u + 1023u) >> 10;
    }
  }
  v->win_n = n;
  v->win_kb = kb;
  return 0;
}

/* ---- janela-modelo com tamanho e estilo (dialogos do WINE) ----
 * k_gui_win_open_ex: abre uma janela a mais com a area do programa em cw x ch
 * (<= 0: o tamanho padrao), no meio da janela principal do programa (ou da
 * tela), e com o estilo pedido (GUI_EST_*: sem maximizar, sem minimizar, sem
 * mudar o tamanho), como os WS_* de um dialogo do Windows. Devolve o numero
 * da janela ou -1. */
int gui_win_open_ex(const char* title, int cw, int ch, int estilo) {
  int g = gui_win_open(title), g0, save, x0, tw, avail, scale, bar;
  if (g < 0 || !gwins) return g;
  save = gui_ix;
  gui_ix = g;
  gui.estilo = estilo & (GUI_EST_SEM_MAX | GUI_EST_SEM_MIN | GUI_EST_SEM_RESIZE);
  if (GOWN(g)) gui.estilo |= GUI_EST_MODELO; /* janela a mais: tem dona */
  if (cw > 0 && ch > 0) {
    uint32_t* pix;
    scale = gui.scale > 0 ? gui.scale : 1;
    bar = glyph_rows() * scale + (gfx_h >= 400u ? 8 : 2);
    avail = (int)gfx_h - bar;
    g0 = task_cur >= 0 ? gtasks[task_cur].gid : -1;
    if (g0 >= 0 && g0 < GUI_MAX && gwins[g0].open && !gwins[g0].min)
      gfx_tela_de(gwins[g0].ox + gwins[g0].cw / 2, &x0, &tw);
    else
      gfx_tela_de(gui.ox, &x0, &tw);
    if (cw < 64) cw = 64;
    if (ch < 32) ch = 32;
    if (cw > tw) cw = tw;
    if (ch > avail - gui.title_h) ch = avail - gui.title_h;
    pix = (uint32_t*)umalloc_owned((uint32_t)cw * (uint32_t)ch * 4u, 0);
    if (pix) {
      fill32(pix, 0xFFFFFFu, (uint32_t)cw * (uint32_t)ch);
      if (gui.pix) ufree(gui.pix);
      gui.pix = pix;
      gui.cw = cw;
      gui.ch = ch;
      if (g0 >= 0 && g0 < GUI_MAX && gwins[g0].open && !gwins[g0].min) {
        gui.ox = gwins[g0].ox + (gwins[g0].cw - cw) / 2;
        gui.oy = gwins[g0].oy + (gwins[g0].title_h + gwins[g0].ch - gui.title_h - ch) / 2;
      } else {
        gui.ox = x0 + (tw - cw) / 2;
        gui.oy = (avail - gui.title_h - ch) / 2;
      }
      if (gui.ox + cw > x0 + tw) gui.ox = x0 + tw - cw;
      if (gui.ox < x0) gui.ox = x0;
      if (gui.oy + gui.title_h + ch > avail) gui.oy = avail - gui.title_h - ch;
      if (gui.oy < 0) gui.oy = 0;
    }
  }
  gui_ix = save;
  win_api_dirty = 1;
  return g;
}

/* k_gui_win_estilo: troca o estilo de uma janela do programa (a principal
 * tambem). Devolve 0, ou -1 se a janela nao e de quem chama. */
int gui_win_estilo(int g, int estilo) {
  int s = gui_win_enter(g);
  if (s == -2) return -1;
  gui.estilo = (gui.estilo & GUI_EST_MODELO) | (estilo & (GUI_EST_SEM_MAX | GUI_EST_SEM_MIN | GUI_EST_SEM_RESIZE));
  gui_win_leave(s);
  win_api_dirty = 1;
  return 0;
}

/* Janela-modelo por cima da principal do programa, como as janelas com dona
 * do Windows. O clique na barra, o Alt+Tab e o clique na principal so sobem a
 * principal: o login do IBOConsole (modal) ficava escondido atras dela e o
 * programa parecia travado (05/12/2026). Roda a cada volta do laco do WIN;
 * sobe na ordem de z de agora, para dialogo de dialogo ficar por cima. O foco
 * da principal passa para o dialogo (num modal a principal nao aceita nada). */
static void gui_modelo_acima(void) {
  int g, t, g0, best;
  if (!gwins || !gtasks || !gui_owner) return;
  for (;;) {
    best = -1;
    for (g = 0; g < GUI_MAX; g++) {
      if (!gwins[g].open || gwins[g].min || !(gwins[g].estilo & GUI_EST_MODELO)) continue;
      t = gui_owner[g] - 1;
      if (t < 0 || t >= TASK_MAX || !gtasks[t].used) continue;
      g0 = gtasks[t].gid;
      if (g0 < 0 || g0 >= GUI_MAX || g0 == g || !gwins[g0].open) continue;
      if (gwins[g0].z < gwins[g].z) continue;
      if (best < 0 || gwins[g].z < gwins[best].z) best = g;
    }
    if (best < 0) return;
    t = gui_owner[best] - 1;
    g0 = gtasks[t].gid;
    gwins[best].z = ++zseq;
    if (gui_focus == g0) gui_focus = best;
    win_api_dirty = 1;
  }
}

/* ---------------------------------------------------------------------------
 * Cache do prato de vidro dos icones (th_glass_plate), 2026-12-09.
 * O prato e um desfoque de 4 passes do fundo com uma raiz por pixel: no perfil
 * do Speedometer no Firefox, redesenhar os pratos a cada quadro levava ~25% da
 * CPU0. O resultado so muda se o fundo sob o icone, a posicao ou o veu do tema
 * mudarem, entao cada entrada guarda o retangulo pronto com o hash do fundo e,
 * no proximo redesenho igual, so copia de volta. O arraste de um icone limpa
 * tudo (pgc_limpa); o icone arrastado ocupa uma vaga so (a menos usada).
 * Fica no fim do arquivo: variaveis novas no fim nao baguncam a TROCA.
 * ------------------------------------------------------------------------- */
#define PGC_N 96
struct pgc_ent {
  int x, y, s, bw, bh;
  uint32_t uso; /* relogio do ultimo uso (vaga menos usada sai primeiro) */
  uint32_t cap; /* pixels que cabem em px */
  uint64_t hsh;
  uint32_t* px; /* bw * bh pixels prontos (kmalloc; >= 16 KB vai para a alta) */
};
static struct pgc_ent* pgc_tab;
static uint32_t pgc_relogio;

static void pgc_limpa(void) {
  int i;
  if (!pgc_tab) return;
  for (i = 0; i < PGC_N; i++) pgc_tab[i].bw = 0; /* buffers ficam para reuso */
}

static int pgc_hit(int x, int y, int s, int bx0, int by0, int bw, int bh, uint64_t hsh) {
  int i, px, py;
  if (!pgc_tab) return 0;
  for (i = 0; i < PGC_N; i++) {
    struct pgc_ent* e = &pgc_tab[i];
    if (e->bw != bw || e->hsh != hsh || e->x != x || e->y != y || e->s != s || e->bh != bh)
      continue;
    for (py = 0; py < bh; py++) {
      volatile uint32_t* row = pg_row(by0 + py) + bx0;
      const uint32_t* src = e->px + py * bw;
      for (px = 0; px < bw; px++) row[px] = src[px];
    }
    e->uso = ++pgc_relogio;
    return 1;
  }
  return 0;
}

static void pgc_put(int x, int y, int s, int bx0, int by0, int bw, int bh, uint64_t hsh) {
  struct pgc_ent* e;
  uint32_t need = (uint32_t)(bw * bh);
  int i, px, py;
  if (!pgc_tab) {
    pgc_tab = (struct pgc_ent*)kmalloc((uint32_t)sizeof(struct pgc_ent) * PGC_N);
    if (!pgc_tab) return;
    for (i = 0; i < PGC_N; i++) {
      pgc_tab[i].bw = 0;
      pgc_tab[i].uso = 0;
      pgc_tab[i].cap = 0;
      pgc_tab[i].px = 0;
    }
  }
  e = &pgc_tab[0];
  for (i = 0; i < PGC_N; i++) {
    if (!pgc_tab[i].bw) {
      e = &pgc_tab[i];
      break;
    }
    if (pgc_tab[i].uso < e->uso) e = &pgc_tab[i];
  }
  if (e->cap < need) {
    if (e->px) kfree(e->px);
    e->px = (uint32_t*)kmalloc(need * 4u);
    e->cap = e->px ? need : 0;
    if (!e->px) {
      e->bw = 0;
      return;
    }
  }
  for (py = 0; py < bh; py++) {
    volatile uint32_t* row = pg_row(by0 + py) + bx0;
    uint32_t* dst = e->px + py * bw;
    for (px = 0; px < bw; px++) dst[px] = row[px];
  }
  e->x = x;
  e->y = y;
  e->s = s;
  e->bw = bw;
  e->bh = bh;
  e->hsh = hsh;
  e->uso = ++pgc_relogio;
}

/* HANG.LOG (hang.c): a tarefa com a vez no WIN. vez_ms = ha quanto tempo ela
 * roda sem ceder (o desktop fica parado esse tempo todo); ix = a janela
 * corrente, gid = a da tarefa, ok = o gui_ok dela (0 = as chamadas de janela
 * dela voltam com erro). Devolve 0 se o laco do WIN e que esta com a vez. */
int gui_hang_task(uint32_t* vez_ms, int* ix, int* gid, int* ok) {
  if (!host_on || !gtasks || task_cur < 0 || task_cur >= TASK_MAX) return 0;
  *vez_ms = (uint32_t)irq_ticks() - task_slice_t0;
  *ix = gui_ix;
  *gid = gtasks[task_cur].gid;
  *ok = gwins && gui_ix >= 0 && gui_ix < GUI_MAX && gui.open &&
        (gtasks[task_cur].gid == gui_ix || GOWN(gui_ix) == task_cur + 1);
  return 1;
}

/* k_gui_min (WINE.DLL: SC_MINIMIZE e ShowWindow(SW_MINIMIZE/SW_RESTORE) do
 * programa; e o "_" que o Claude Desktop e o DeepSeek Harness, Electron sem
 * moldura, desenham no proprio titulo). op 1 minimiza (como o botao "_" do
 * WIN, com a animacao), 0 restaura e traz para a frente, < 0 so consulta.
 * Devolve 1 minimizada, 0 nao, -1 sem janela. A escondida por estar noutra
 * area (AV_MIN0) nao conta como minimizada. Funcao nova no fim do arquivo:
 * o TROCA KERNEL nao mexe nas do laco do WIN. */
int gui_min_set(int op) {
  int m;
  if (!gui_ok()) return -1;
  m = gui.min && gui.min != AV_MIN0;
  if (op == 1 && !gui.min && !gui.panel && !(gui.estilo & GUI_EST_SEM_MIN)) {
    mn_minimiza(-1, gui_ix, 1);
    m = gui.min != 0;
  } else if (op == 0 && m) {
    mn_restaura(-1, gui_ix, 1);
    m = 0; /* volta no fim da animacao */
  }
  return m;
}

/* [Launcher] do WIN.CFG: Hotkey= e o pedido do launcher (ver lcfg_extra).
 * No fim do arquivo de proposito (troca a quente). */
static struct lcfg_extra lcfg_x;
static struct lcfg_extra* lcx(void) { return &lcfg_x; }
