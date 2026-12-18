/* visual/placa.c - PCI, Bochs VBE, VGA (texto e 13h), GOP do UEFI, pixel.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */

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

