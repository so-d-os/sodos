/* stub32.c - WINE32: o que fica de fora (Claude Code, Chromium, WinRT,
 * camera, som) vira tabela vazia ou funcao que nao faz nada. */
#include "wine_int.h"

static const struct wine_sym none[] = {{0, 0}};

const struct wine_sym picker_syms[] = {{0, 0}};
const struct wine_sym winrt_syms[] = {{0, 0}};
const struct wine_sym sig_syms[] = {{0, 0}};
const struct wine_sym mf_syms[] = {{0, 0}};
const struct wine_sym dwrite_syms[] = {{0, 0}};

int wpicker_create(const void* clsid, void** out) {
  (void)clsid;
  if (out) *out = 0;
  return (int)0x80040154; /* REGDB_E_CLASSNOTREG */
}
void wpick_world_service(void) {}
int wmf_cocreate(const void* clsid, void** out) { return wpicker_create(clsid, out); }
int waudio_cocreate(const void* clsid, void** out) { return wpicker_create(clsid, out); }
void waudio_pid_gone(uint32_t kpid) { (void)kpid; }
int wine_noverify(void) { return 0; }
/* bash do Claude Code (bashbox.c): nao existe no WINE32 */
int wbash_wanted(void) { return 0; }
int wbash_terminate(HANDLE h, DWORD code) {
  (void)h;
  (void)code;
  return 0;
}
int wbash_terminate_obj(struct wobj* o, DWORD code) {
  (void)o;
  (void)code;
  return 0;
}
HANDLE wbash_start(int argc, char** argv, const char* dir, const HANDLE* std, DWORD* err) {
  (void)argc; (void)argv; (void)dir; (void)std;
  if (err) *err = 50;
  return 0;
}

/* libgcc: divisao com resto de 64 bits (o divdi.c da libc tem as outras) */
unsigned long long __udivmoddi4(unsigned long long n, unsigned long long d, unsigned long long* r);
long long __divmoddi4(long long n, long long d, long long* r) {
  int neg_q = (n < 0) != (d < 0), neg_r = n < 0;
  unsigned long long ur, q = __udivmoddi4(n < 0 ? -(unsigned long long)n : (unsigned long long)n,
                                          d < 0 ? -(unsigned long long)d : (unsigned long long)d, &ur);
  if (r) *r = neg_r ? -(long long)ur : (long long)ur;
  return neg_q ? -(long long)q : (long long)q;
}
