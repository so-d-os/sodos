/*
 * kbd.c - KBDBR.DLL do SODOS: a DLL de layout de teclado do Windows
 * (KbdLayerDescriptor -> KBDTABLES), embutida no WINE.DLL.
 *
 * O GDK do GTK 3.24 (Inkscape) nao traduz tecla nenhuma sem ela: le no
 * registro HKLM\SYSTEM\CurrentControlSet\Control\Keyboard Layouts\00000416
 * o "Layout File", carrega a DLL e monta o mapa VK -> caractere pelas
 * tabelas. Sem isso: "Failed to translate keypress ... could not load the
 * layout" e nenhum atalho (Ctrl+Shift+T, F8...) funcionava.
 *
 * O teclado de verdade e o do SODOS: o WIN entrega o caractere pronto e o
 * user.c faz dele o VK da tecla US que o produz (vk_of). Estas tabelas sao
 * as mesmas desse mapeamento, para o GDK voltar ao mesmo caractere.
 * Acentuados (ABNT2) chegam so como WM_CHAR.
 *
 * Estruturas como no kbd.h do DDK (x64: ponteiros de 8 bytes).
 */
#include <so.h>
#include "wine_int.h"

#define WCH_NONE 0xF000
#define CAPLOK 0x01
#define KBDSHIFT 1
#define KBDCTRL 2
#define KBDALT 4

struct vk_to_bit {
  uint8_t vk, bits;
};
struct modifiers {
  const struct vk_to_bit* vk_to_bit;
  uint16_t max_mod_bits;
  uint8_t mod_number[4];
};
/* VK_TO_WCHARS4: tecla, atributos, normal / Shift / Ctrl / Ctrl+Shift */
struct vk_to_wchars4 {
  uint8_t vk, attr;
  uint16_t wch[4];
};
struct vk_to_wchar_table {
  const void* rows;
  uint8_t nmods, cbsize;
};
struct vsc_vk {
  uint8_t vsc;
  uint8_t pad;
  uint16_t vk;
};
struct vsc_lpwstr {
  uint8_t vsc;
  const wchar16* name;
};
struct kbdtables {
  const struct modifiers* char_modifiers;
  const struct vk_to_wchar_table* vk_to_wchar;
  const void* dead_key;
  const struct vsc_lpwstr* key_names;
  const struct vsc_lpwstr* key_names_ext;
  const wchar16* const* key_names_dead;
  const uint16_t* vsc_to_vk;
  uint8_t max_vsc_to_vk;
  const struct vsc_vk* vsc_to_vk_e0;
  const struct vsc_vk* vsc_to_vk_e1;
  DWORD locale_flags;
  uint8_t lg_max, lg_entry;
  const void* ligature;
  DWORD type, subtype;
};
_Static_assert(sizeof(struct vk_to_wchars4) == 10, "VK_TO_WCHARS4");

static const struct vk_to_bit vk_bits[] = {
    {0x10, KBDSHIFT}, {0x11, KBDCTRL}, {0x12, KBDALT}, {0, 0}};
static const struct modifiers mods = {vk_bits, 3, {0, 1, 2, 3}};

#define N WCH_NONE
#define L(c) {(uint8_t)((c) - 32), CAPLOK, {(c), (c) - 32, N, N}}
static const struct vk_to_wchars4 rows[] = {
    /* letras: VK = maiuscula */
    L('a'), L('b'), L('c'), L('d'), L('e'), L('f'), L('g'), L('h'), L('i'), L('j'), L('k'), L('l'), L('m'),
    L('n'), L('o'), L('p'), L('q'), L('r'), L('s'), L('t'), L('u'), L('v'), L('w'), L('x'), L('y'), L('z'),
    /* numeros da linha de cima, com o Shift do teclado US (o user.c faz igual) */
    {'1', 0, {'1', '!', N, N}}, {'2', 0, {'2', '@', N, N}}, {'3', 0, {'3', '#', N, N}},
    {'4', 0, {'4', '$', N, N}}, {'5', 0, {'5', '%', N, N}}, {'6', 0, {'6', '^', N, N}},
    {'7', 0, {'7', '&', N, N}}, {'8', 0, {'8', '*', N, N}}, {'9', 0, {'9', '(', N, N}},
    {'0', 0, {'0', ')', N, N}},
    {0x20, 0, {' ', ' ', ' ', N}},
    {0xBA, 0, {';', ':', N, N}}, {0xBB, 0, {'=', '+', N, N}}, {0xBC, 0, {',', '<', N, N}},
    {0xBD, 0, {'-', '_', N, 0x1F}}, {0xBE, 0, {'.', '>', N, N}}, {0xBF, 0, {'/', '?', N, N}},
    {0xC0, 0, {'`', '~', N, N}}, {0xDB, 0, {'[', '{', 0x1B, N}}, {0xDC, 0, {'\\', '|', 0x1C, N}},
    {0xDD, 0, {']', '}', 0x1D, N}}, {0xDE, 0, {'\'', '"', N, N}},
    /* teclas de controle */
    {0x08, 0, {0x08, 0x08, 0x7F, N}}, {0x09, 0, {0x09, 0x09, N, N}}, {0x0D, 0, {0x0D, 0x0D, 0x0A, N}},
    {0x1B, 0, {0x1B, 0x1B, 0x1B, N}}, {0x03, 0, {0x03, 0x03, 0x03, N}},
    /* teclado numerico */
    {0x60, 0, {'0', N, N, N}}, {0x61, 0, {'1', N, N, N}}, {0x62, 0, {'2', N, N, N}},
    {0x63, 0, {'3', N, N, N}}, {0x64, 0, {'4', N, N, N}}, {0x65, 0, {'5', N, N, N}},
    {0x66, 0, {'6', N, N, N}}, {0x67, 0, {'7', N, N, N}}, {0x68, 0, {'8', N, N, N}},
    {0x69, 0, {'9', N, N, N}}, {0x6A, 0, {'*', '*', N, N}}, {0x6B, 0, {'+', '+', N, N}},
    {0x6D, 0, {'-', '-', N, N}}, {0x6E, 0, {'.', '.', N, N}}, {0x6F, 0, {'/', '/', N, N}},
    {0, 0, {0, 0, 0, 0}}};
#undef L
#undef N
static const struct vk_to_wchar_table tables[] = {{rows, 4, (uint8_t)sizeof(struct vk_to_wchars4)}, {0, 0, 0}};

/* scancode (conjunto 1) -> VK, teclado US */
static const uint16_t vsc_to_vk[0x80] = {
    0x00, 0x1B, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', 0xBD, 0xBB, 0x08, 0x09,          /* 00 */
    'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', 0xDB, 0xDD, 0x0D, 0xA2, 'A', 'S',            /* 10 */
    'D', 'F', 'G', 'H', 'J', 'K', 'L', 0xBA, 0xDE, 0xC0, 0xA0, 0xDC, 'Z', 'X', 'C', 'V',          /* 20 */
    'B', 'N', 'M', 0xBC, 0xBE, 0xBF, 0xA1, 0x6A, 0xA4, 0x20, 0x14, 0x70, 0x71, 0x72, 0x73, 0x74,  /* 30 */
    0x75, 0x76, 0x77, 0x78, 0x79, 0x90, 0x91, 0x67, 0x68, 0x69, 0x6D, 0x64, 0x65, 0x66, 0x6B, 0x61, /* 40 */
    0x62, 0x63, 0x60, 0x6E, 0x2C, 0x00, 0xE2, 0x7A, 0x7B, 0x0C, 0, 0, 0, 0, 0, 0,                 /* 50 */
    0, 0, 0, 0, 0x7C, 0x7D, 0x7E, 0x7F, 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0,              /* 60 */
    0xE9, 0, 0, 0xC1, 0, 0, 0x87, 0, 0, 0, 0, 0, 0, 0, 0xEB, 0xC2};                               /* 70 */
static const struct vsc_vk vsc_e0[] = {
    {0x1C, 0, 0x0D}, {0x1D, 0, 0xA3}, {0x35, 0, 0x6F}, {0x37, 0, 0x2C}, {0x38, 0, 0xA5}, {0x47, 0, 0x24},
    {0x48, 0, 0x26}, {0x49, 0, 0x21}, {0x4B, 0, 0x25}, {0x4D, 0, 0x27}, {0x4F, 0, 0x23}, {0x50, 0, 0x28},
    {0x51, 0, 0x22}, {0x52, 0, 0x2D}, {0x53, 0, 0x2E}, {0x5B, 0, 0x5B}, {0x5C, 0, 0x5C}, {0x5D, 0, 0x5D},
    {0, 0, 0}};
static const struct vsc_vk vsc_e1[] = {{0x1D, 0, 0x13}, {0, 0, 0}};
static const struct vsc_lpwstr no_names[] = {{0, 0}};
static const wchar16* const no_dead_names[] = {0};
static const uint32_t no_dead[] = {0, 0}; /* DEADKEY {dwBoth, wchComposed, uFlags}: lista vazia */

static const struct kbdtables kbd = {
    &mods, tables, no_dead, no_names, no_names, no_dead_names, vsc_to_vk, 0x80, vsc_e0, vsc_e1,
    0x00010000u /* KBD_VERSION 1, sem AltGr */, 0, 0, 0, 4, 0};

static WINAPI const struct kbdtables* KbdLayerDescriptor(void) { return &kbd; }

#define S(n) {#n, (void*)n}
const struct wine_sym kbd_syms[] = {S(KbdLayerDescriptor), {0, 0}};
