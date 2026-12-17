/* stub32.c - WINE32: o que fica de fora (Claude Code, Chromium, WinRT,
 * camera, som) vira tabela vazia ou funcao que nao faz nada. */
#include "wine_int.h"

static const struct wine_sym none[] = {{0, 0}};

const struct wine_sym picker_syms[] = {{0, 0}};
const struct wine_sym mf_syms[] = {{0, 0}};
/* dwrite_syms: dwrite.c (tambem no WINE32: o WPF do .NET Framework) */
const struct wine_sym mshtml_syms[] = {{0, 0}};

/* 0 = esta classe nao e daqui: o CoCreateInstance (sys.c) segue e responde
 * REGDB_E_CLASSNOTREG. Devolvia 0x80040154 (nao zero = "criei"), e todo
 * CoCreateInstance de 32 bits dava S_OK com o objeto NULL: o instalador do
 * Firebird (ITaskbarList3) lia o endereco 0. */
int wpicker_create(const void* clsid, void** out) {
  (void)clsid;
  if (out) *out = 0;
  return 0;
}
void wpick_world_service(void) {}
int wmf_cocreate(const void* clsid, void** out) { return wpicker_create(clsid, out); }
int wds_cocreate(const void* clsid, const void* iid, void** out, int* res) {
  (void)clsid;
  (void)iid;
  (void)out;
  (void)res;
  return 0;
}
int waudio_cocreate(const void* clsid, void** out) { return wpicker_create(clsid, out); }
int wtsf_cocreate(const void* clsid, void** out) { return wpicker_create(clsid, out); }
/* IE embutido (mshtml.c): so no x64 */
int wie_cocreate(const void* clsid, const void* iid, void** out) {
  (void)iid;
  return wpicker_create(clsid, out);
}
void waudio_pid_gone(uint32_t kpid) { (void)kpid; }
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
