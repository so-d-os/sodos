/*
 * exc32.c - Excecoes do WINE32 (i386): o exc.c dos EXEs de 32 bits.
 *
 * Falta da CPU: wow32.S (wow_fault64) monta struct wow_fault na pilha de quem
 * falhou e chama wow_fault32, aqui, em modo 32. Ela vira EXCEPTION_RECORD +
 * CONTEXT (layout x86) e passa por:
 *   1. handlers vetorizados (AddVectoredExceptionHandler);
 *   2. a cadeia do SEH em fs:[0] (EXCEPTION_REGISTRATION {next, handler}),
 *      como o try/except e o try/finally do Delphi e o __try do MSVC;
 *   3. o filtro de SetUnhandledExceptionFilter;
 *   4. os "continue handlers".
 * Quem mandar continuar retoma o CONTEXT (wow_resume32); ninguem: o processo
 * acaba. RaiseException e RtlUnwind seguem o Windows x86.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

/* CONTEXT x86 */
#define CTX_SIZE 0x2CC
#define CTX_FLAGS 0x00
#define CTX_FLOAT 0x1C
#define CTX_SEGGS 0x8C
#define CTX_SEGFS 0x90
#define CTX_SEGES 0x94
#define CTX_SEGDS 0x98
#define CTX_EDI 0x9C
#define CTX_ESI 0xA0
#define CTX_EBX 0xA4
#define CTX_EDX 0xA8
#define CTX_ECX 0xAC
#define CTX_EAX 0xB0
#define CTX_EBP 0xB4
#define CTX_EIP 0xB8
#define CTX_SEGCS 0xBC
#define CTX_EFLAGS 0xC0
#define CTX_ESP 0xC4
#define CTX_SEGSS 0xC8
#define CTX_EXT 0xCC
#define CTX_ALL 0x1003Fu
#define CTX_HAS_EXT 0x10020u

#define C32(c, o) (*(uint32_t*)((c) + (o)))

struct exc_record {
  DWORD code;
  DWORD flags;
  struct exc_record* next;
  void* address;
  DWORD nparams;
  uintptr_t info[15];
};
struct exc_pointers {
  struct exc_record* rec;
  uint8_t* ctx;
};
typedef int32_t(WINAPI* veh_fn)(struct exc_pointers*);

/* wow32.S */
struct wow_fault {
  uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi, eip, eflags, vec, err, cr2, cs, pad[2];
  uint8_t fx[512];
};
__attribute__((noreturn)) void wow_resume32(void);
int wow_call_handler(void* fn, void* a, void* b, void* c, void* d);
void WINAPI wow_RtlCaptureContext(uint8_t* ctx);
void WINAPI wow_RaiseException(DWORD code, DWORD fl, DWORD n, const uintptr_t* args);

#define EXC_NONCONTINUABLE 1
#define EXC_UNWINDING 2
#define EXC_EXIT_UNWIND 4
#define EXC_STACK_INVALID 8
#define EXC_NESTED_CALL 0x10
#define EXC_TARGET_UNWIND 0x20
#define EXC_COLLIDED_UNWIND 0x40
#define END_OF_CHAIN 0xFFFFFFFFu

/* Quem chamou: o topo cru da pilha (retorno de funcao sem quadro) e a cadeia
 * do ebp, com modulo e rva; nos 3 primeiros, o codigo antes do retorno (a
 * chamada e o que preparou os argumentos: EXE compactado nao tem copia em
 * disco). Retorno fora de modulo cai no WINE32 (WINE32.MAP). */
static void exc_frames(const uint8_t* ctx) {
  const uint32_t* sp = (const uint32_t*)(uintptr_t)C32(ctx, CTX_ESP);
  uint32_t bp = C32(ctx, CTX_EBP), lo = C32(ctx, CTX_ESP);
  int i;
  for (i = 0; i < 4; i++) {
    struct wmod* mm = pe_from_addr(sp[i]);
    wlogx("  [esp+4*i] ", sp[i]);
    if (mm) wlogx("    rva no modulo ", sp[i] - (uint32_t)(uintptr_t)mm->base);
  }
  for (i = 0; i < 10 && bp > lo && bp < lo + 0x100000 && !(bp & 3); i++) {
    uint32_t ret = ((const uint32_t*)(uintptr_t)bp)[1];
    struct wmod* mm = pe_from_addr(ret);
    if (mm) {
      wlog("  quadro: modulo ", mm->name);
      wlogx("    rva ", ret - (uint32_t)(uintptr_t)mm->base);
      if (i < 3 && ret >= (uint32_t)(uintptr_t)mm->base + 48 && ret + 16 <= (uint32_t)(uintptr_t)mm->base + mm->size) {
        static const char hx[] = "0123456789abcdef";
        char line[140];
        const uint8_t* c = (const uint8_t*)(uintptr_t)(ret - 48);
        int j, k = 0;
        for (j = 0; j < 64; j++) {
          line[k++] = hx[c[j] >> 4];
          line[k++] = hx[c[j] & 15];
        }
        line[k] = 0;
        wlog("    codigo ret-48..+16 ", line);
      }
    } else wlogx("  quadro: retorno fora de modulo ", ret);
    lo = bp;
    bp = ((const uint32_t*)(uintptr_t)bp)[0];
  }
}

static void exc_report(const char* what, const struct exc_record* rec, const uint8_t* ctx) {
  struct wmod* m;
  uint32_t eip = C32(ctx, CTX_EIP);
  wlogx(what, rec->code);
  wlogx("  eip ", eip);
  {
    extern char __executable_start[], etext[];
    if (eip >= (uint32_t)(uintptr_t)__executable_start && eip < (uint32_t)(uintptr_t)etext)
      wlogx("  no WINE32, deslocamento (WINE32.MAP) ", eip - (uint32_t)(uintptr_t)__executable_start);
  }
  m = pe_from_addr(eip);
  if (m) {
    wlog("  modulo ", m->name);
    wlogx("  rva ", eip - (uint32_t)(uintptr_t)m->base);
  }
  /* SET WINEDUMP=1: a imagem do modulo como esta na memoria (EXE compactado
   * com UPX ja aberto) vai para D:\TEMP\WINEDUMP.BIN na primeira excecao;
   * objdump -b binary -m i386 --adjust-vma=<base> desmonta */
  {
    static int dumped;
    char v[8];
    if (m && !dumped && k_getenv("WINEDUMP", v, (int)sizeof(v)) > 0 && v[0] == '1') {
      dumped = 1;
      if (k_fsave("D:\\TEMP\\WINEDUMP.BIN", (const char*)m->base, (int)m->size) >= 0)
        wlogx("  imagem gravada em D:\\TEMP\\WINEDUMP.BIN, base ", (uint32_t)(uintptr_t)m->base);
    }
  }
  wlogx("  esp ", C32(ctx, CTX_ESP));
  wlogx("  ebp ", C32(ctx, CTX_EBP));
  wlogx("  eax ", C32(ctx, CTX_EAX));
  if (rec->nparams >= 2) wlogx("  endereco ", rec->info[1]);
  /* resto dos registradores e o codigo em volta do eip (EXE compactado: sem
   * copia em disco para desmontar; objdump -b binary -m i386 nos bytes) */
  wlogx("  ebx ", C32(ctx, CTX_EBX));
  wlogx("  ecx ", C32(ctx, CTX_ECX));
  wlogx("  edx ", C32(ctx, CTX_EDX));
  wlogx("  esi ", C32(ctx, CTX_ESI));
  wlogx("  edi ", C32(ctx, CTX_EDI));
  /* fora de modulo (codigo gerado: thunks do CLR, JIT): os bytes tambem, se
   * a memoria em volta existe */
  if ((m && eip >= (uint32_t)(uintptr_t)m->base + 64 && eip + 32 <= (uint32_t)(uintptr_t)m->base + m->size) ||
      (!m && rec->code == 0xC0000005u && rec->nparams >= 2 && eip >= 0x10000u + 64 &&
       ((eip - 64) >> 12) == ((eip + 31) >> 12) &&
       rec->info[1] != eip /* a CPU buscou codigo nesta pagina: ela existe */)) {
    static const char hx[] = "0123456789abcdef";
    char line[200];
    const uint8_t* c = (const uint8_t*)(uintptr_t)(eip - 64);
    int i, k = 0;
    for (i = 0; i < 96; i++) {
      line[k++] = hx[c[i] >> 4];
      line[k++] = hx[c[i] & 15];
    }
    line[k] = 0;
    wlog("  codigo eip-64..+32 ", line);
  }
}

/* ---------- pilha no fim e faltas aninhadas ----------
 * O WINE32 roda no anel 0: o quadro do kernel, a struct wow_fault e o CONTEXT
 * de cada falta vao para a propria pilha da thread (~0x8b0 por falta), e essa
 * pilha (vm_reserve na arena baixa) nao tem pagina de guarda: abaixo do
 * StackLimit fica memoria de outro dono. 18/12/2026 13:03: o StorageService
 * do CefSharp falhou dentro do tratador de C++ (vcruntime140_clr0400 rva
 * 0x2b67, eax 0), o tratador falhou de novo, 51 vezes, cada uma 0x8b0 mais
 * abaixo, e o PC reiniciou (triple fault, sem CRASH.LOG). Agora, como o
 * Windows quando a pilha acaba sem reserva: o processo sai com
 * STATUS_STACK_OVERFLOW, por pilha perto do fim ou por faltas demais uma
 * dentro da outra.
 * TEB_FAULTS: [0] = n, [1..n] = endereco da wow_fault de cada falta em
 * andamento, com FAULT_COOKIE ^ endereco no pad[0] dela. Registro abaixo do
 * esp atual, ou cujo cookie sumiu (o catch do C++ pulou por cima da falta e o
 * programa reusou a pilha), e de falta que ja acabou. */
#define FAULT_MAX 15u
#define FAULT_NEST_MAX 12u
#define FAULT_COOKIE 0x464C5457u
#define STACK_MARGIN 0x8000u /* fora o que o tratador usa: o kernel quer 16 KB abaixo do quadro */

static uint32_t faults_live(uint32_t esp) {
  uint32_t* fs = (uint32_t*)(wteb() + TEB_FAULTS);
  uint32_t n = fs[0] <= FAULT_MAX ? fs[0] : 0, i, k = 0;
  for (i = 1; i <= n; i++) {
    uint32_t a = fs[i];
    if (a >= esp && ((const struct wow_fault*)(uintptr_t)a)->pad[0] == (FAULT_COOKIE ^ a)) fs[++k] = a;
  }
  fs[0] = k;
  return k;
}

/* here esta nesta pilha (ou logo abaixo dela, ja estourada)? lo = StackLimit */
static int on_thread_stack(uint32_t here, uint32_t* lo_out) {
  uint8_t* t = wteb();
  uint32_t lo = *(uint32_t*)(t + TEB_STACKLIMIT), hi = *(uint32_t*)(t + TEB_STACKBASE);
  *lo_out = lo;
  return lo && hi > lo && here < hi && here + 0x100000u > lo;
}

__attribute__((noreturn)) static void stack_overflow_exit(const char* why, const struct exc_record* rec,
                                                          const uint8_t* ctx, uint32_t here, uint32_t lo,
                                                          uint32_t nest) {
  wlog(why, 0);
  wlogx("  StackLimit ", lo);
  wlogx("  quadro atual ", here);
  wlogx("  faltas em andamento ", nest);
  exc_report("  excecao que estourou, codigo ", rec, ctx);
  k_puts("wine: pilha estourada durante uma excecao; o processo acaba (detalhes na serial)\n");
  wterminate((int)0xC00000FDu); /* STATUS_STACK_OVERFLOW */
}

/* ---------- retomar ---------- */
__attribute__((noreturn)) static void ctx_resume(const uint8_t* ctx) {
  uint32_t* rs = (uint32_t*)(wteb() + 0x1C00);
  uint8_t* fx = wteb() + 0x1C40; /* 16 alinhado: o TEB32 e alinhado a 64 */
  faults_live(C32(ctx, CTX_ESP)); /* as faltas abaixo de onde o programa volta acabaram */
  rs[0] = C32(ctx, CTX_EDI);
  rs[1] = C32(ctx, CTX_ESI);
  rs[2] = C32(ctx, CTX_EBX);
  rs[3] = C32(ctx, CTX_EDX);
  rs[4] = C32(ctx, CTX_ECX);
  rs[5] = C32(ctx, CTX_EAX);
  rs[6] = C32(ctx, CTX_EBP);
  rs[7] = C32(ctx, CTX_EIP);
  /* so os bits que um programa pode mudar; IF ligado, sem NT/IOPL */
  rs[8] = (C32(ctx, CTX_EFLAGS) & 0x00040DD5u) | 0x202u;
  rs[9] = C32(ctx, CTX_ESP);
  rs[10] = 0;
  if ((C32(ctx, CTX_FLAGS) & CTX_HAS_EXT) == CTX_HAS_EXT) {
    memcpy(fx, ctx + CTX_EXT, 512);
    *(uint32_t*)(fx + 24) &= 0xFFFFu; /* MXCSR: bits reservados dao #GP no fxrstor */
    rs[10] = (uint32_t)(uintptr_t)fx;
  }
  wow_resume32();
}

/* ---------- despacho ---------- */
static int stack_ok(const uint32_t* fr) {
  uint8_t* t = wteb();
  uintptr_t lo = *(uint32_t*)(t + TEB_STACKLIMIT), hi = *(uint32_t*)(t + TEB_STACKBASE), a = (uintptr_t)fr;
  if (a & 3) return 0;
  if (lo && hi && hi > lo) return a >= lo && a + 8 <= hi;
  return wptr_ok(fr);
}

/* Handler do registro do despachante (o RtlpExceptionHandler do Windows):
 * uma excecao nova dentro de um handler passa por ele e segue a busca. */
static int __attribute__((cdecl)) disp_frame_handler(void* rec, void* frame, void* ctx, void* disp) {
  (void)rec; (void)frame; (void)ctx; (void)disp;
  return 1; /* ExceptionContinueSearch */
}

static int seh_dispatch(struct exc_record* rec, uint8_t* ctx) {
  uint32_t* fr = *(uint32_t**)(wteb() + TEB_EXCLIST);
  int n = 0;
  while ((uintptr_t)fr != END_OF_CHAIN && fr && n++ < 10000) {
    void* disp = 0;
    int r;
    /* Como o RtlpExecuteHandlerForException: durante o handler, a cabeca do
     * fs:[0] e um registro do despachante. O runtime de C++ do MSVC conta
     * com isso: o _UnwindNestedFrames guarda o fs:[0], chama o RtlUnwind e
     * religa o guardado na frente (guardado->Next = fs:[0]); o
     * _JumpToContinuation tira a cabeca antes de pular. Sem este registro o
     * guardado era o da propria funcao do catch, que passava a apontar para
     * si mesmo: um throw dentro do catch girava nele e saia "nao tratado"
     * (OfficeSetup.exe: OException relancada como shared::Exception). */
    uint32_t disp_reg[2];
    if (!stack_ok(fr)) {
      rec->flags |= EXC_STACK_INVALID;
      if (wine_debug) wlogx("SEH: registro fora da pilha ", (uintptr_t)fr);
      return 0;
    }
    disp_reg[0] = (uint32_t)(uintptr_t) * (uint32_t**)(wteb() + TEB_EXCLIST);
    disp_reg[1] = (uint32_t)(uintptr_t)disp_frame_handler;
    *(uint32_t**)(wteb() + TEB_EXCLIST) = disp_reg;
    r = wow_call_handler((void*)(uintptr_t)fr[1], rec, fr, ctx, &disp);
    *(uint32_t**)(wteb() + TEB_EXCLIST) = (uint32_t*)(uintptr_t)disp_reg[0];
    if (wine_debug >= 2 && rec->code == 0xE06D7363u) {
      struct wmod* m = pe_from_addr(fr[1]);
      wlogx("SEH: registro ", (uintptr_t)fr);
      wlogx("  handler rva ", m && m->base ? fr[1] - (uint32_t)(uintptr_t)m->base : fr[1]);
      wlogx("  resposta ", (uint64_t)r);
    }
    if (r == 0) { /* ExceptionContinueExecution */
      if (rec->flags & EXC_NONCONTINUABLE) {
        wlogx("SEH: handler mandou continuar uma excecao nao continuavel ", rec->code);
        return 0;
      }
      return 1;
    }
    if ((uint32_t*)(uintptr_t)fr[0] == fr) {
      wlogx("SEH: registro aponta para si mesmo (cadeia quebrada) ", (uintptr_t)fr);
      return 0;
    }
    fr = (uint32_t*)(uintptr_t)fr[0];
  }
  return 0;
}

static int exc_dispatch(struct exc_record* rec, uint8_t* ctx) {
  struct wproc* p = wp();
  struct exc_pointers ep;
  int i, cont = 0;
  ep.rec = rec;
  ep.ctx = ctx;
  for (i = 0; i < WVEH_MAX && !cont; i++)
    if (p->veh[i] && ((veh_fn)p->veh[i])(&ep) == -1) cont = 1;
  if (!cont) cont = seh_dispatch(rec, ctx);
  if (!cont && p->unhandled_filter) {
    if (wine_debug >= 2 || p->unh_reports < 3) {
      p->unh_reports++;
      exc_report("excecao para o filtro do programa, codigo ", rec, ctx);
    }
    if (((veh_fn)p->unhandled_filter)(&ep) == -1) cont = 1;
  }
  for (i = 0; i < WVEH_MAX; i++)
    if (p->vch[i] && ((veh_fn)p->vch[i])(&ep) == -1) {
      cont = 1;
      break;
    }
  return cont;
}

__attribute__((noreturn)) static void exc_fatal(const struct exc_record* rec, const uint8_t* ctx) {
  wlock_drop_mine("excecao fatal com a trava global na mao; solta. tid ");
  exc_report("excecao nao tratada, codigo ", rec, ctx);
  k_puts("wine: excecao do Windows nao tratada (detalhes na serial)\n");
  wterminate((int)rec->code);
}

/* fxsave -> FLOATING_SAVE_AREA (formato do fnsave) */
static void float_from_fx(uint8_t* ctx, const uint8_t* fx) {
  uint8_t* f = ctx + CTX_FLOAT;
  uint32_t tag = 0;
  int i;
  memset(f, 0, 112);
  *(uint32_t*)(f + 0) = *(const uint16_t*)(fx + 0) | 0xFFFF0000u;
  *(uint32_t*)(f + 4) = *(const uint16_t*)(fx + 2) | 0xFFFF0000u;
  for (i = 0; i < 8; i++) tag |= ((fx[4] >> i) & 1 ? 0u : 3u) << (2 * i);
  *(uint32_t*)(f + 8) = tag | 0xFFFF0000u;
  *(uint32_t*)(f + 12) = *(const uint32_t*)(fx + 8);
  *(uint32_t*)(f + 16) = *(const uint16_t*)(fx + 12) | ((uint32_t)(*(const uint16_t*)(fx + 6) & 0x7FF) << 16);
  *(uint32_t*)(f + 20) = *(const uint32_t*)(fx + 16);
  *(uint32_t*)(f + 24) = *(const uint16_t*)(fx + 20);
  for (i = 0; i < 8; i++) memcpy(f + 28 + 10 * i, fx + 32 + 16 * i, 10);
}

static uint32_t fp_code(uint32_t st) {
  if (st & 1) return (st & 0x40) ? 0xC0000092u : 0xC0000090u; /* STACK_CHECK : INVALID_OPERATION */
  if (st & 4) return 0xC000008Eu;                              /* DIVIDE_BY_ZERO */
  if (st & 8) return 0xC0000091u;                              /* OVERFLOW */
  if (st & 0x10) return 0xC0000093u;                           /* UNDERFLOW */
  if (st & 2) return 0xC000008Du;                              /* DENORMAL_OPERAND */
  return 0xC000008Fu;                                          /* INEXACT_RESULT */
}

__attribute__((noreturn)) void wow_fault32(struct wow_fault* f) {
  uint8_t ctx[CTX_SIZE] __attribute__((aligned(16)));
  struct exc_record rec;
  uint32_t cw, sw;
  __asm__ volatile("fnclex"); /* #MF: a excecao pendente do x87 iria de novo no nosso codigo */
  memset(ctx, 0, sizeof(ctx));
  memset(&rec, 0, sizeof(rec));
  C32(ctx, CTX_FLAGS) = CTX_ALL;
  C32(ctx, CTX_EAX) = f->eax;
  C32(ctx, CTX_ECX) = f->ecx;
  C32(ctx, CTX_EDX) = f->edx;
  C32(ctx, CTX_EBX) = f->ebx;
  C32(ctx, CTX_ESP) = f->esp;
  C32(ctx, CTX_EBP) = f->ebp;
  C32(ctx, CTX_ESI) = f->esi;
  C32(ctx, CTX_EDI) = f->edi;
  C32(ctx, CTX_EIP) = f->eip;
  C32(ctx, CTX_EFLAGS) = f->eflags;
  C32(ctx, CTX_SEGCS) = 0x18;
  C32(ctx, CTX_SEGSS) = C32(ctx, CTX_SEGDS) = C32(ctx, CTX_SEGES) = C32(ctx, CTX_SEGFS) = 0x20;
  float_from_fx(ctx, f->fx);
  memcpy(ctx + CTX_EXT, f->fx, 512);
  rec.address = (void*)(uintptr_t)f->eip;
  switch (f->vec) {
    case 0: rec.code = 0xC0000094u; break; /* INT_DIVIDE_BY_ZERO */
    case 3:
      rec.code = 0x80000003u;
      rec.address = (void*)(uintptr_t)(f->eip - 1);
      C32(ctx, CTX_EIP) = f->eip - 1;
      rec.nparams = 1;
      break;
    case 4: rec.code = 0xC0000095u; break; /* INTEGER_OVERFLOW (into) */
    case 5: rec.code = 0xC000008Cu; break; /* ARRAY_BOUNDS_EXCEEDED */
    case 6: rec.code = 0xC000001Du; break; /* ILLEGAL_INSTRUCTION */
    case 14:
      rec.code = 0xC0000005u;
      rec.nparams = 2;
      rec.info[0] = (f->err & 0x10) ? 8 : ((f->err & 2) ? 1 : 0);
      rec.info[1] = f->cr2;
      break;
    case 13:
      rec.code = 0xC0000005u;
      rec.nparams = 2;
      rec.info[0] = 0;
      rec.info[1] = 0xFFFFFFFFu;
      break;
    case 16: /* x87 */
      cw = *(const uint16_t*)(f->fx + 0);
      sw = *(const uint16_t*)(f->fx + 2);
      rec.code = fp_code(sw & ~cw & 0x3F ? sw & ~cw & 0x3F : sw);
      break;
    case 17: rec.code = 0x80000002u; break; /* DATATYPE_MISALIGNMENT */
    case 19: { /* SSE */
      uint32_t mx = *(const uint32_t*)(f->fx + 24);
      rec.code = fp_code(mx & ~(mx >> 7) & 0x3F);
      break;
    }
    default: rec.code = 0xC0000090u; break;
  }
  {
    int dropped = wlock_drop_mine("falta da CPU com a trava global na mao; solta antes dos handlers. tid ");
    {
      uint32_t here = (uint32_t)(uintptr_t)f, lo;
      if (on_thread_stack(here, &lo)) {
        uint32_t* fs = (uint32_t*)(wteb() + TEB_FAULTS);
        uint32_t n = faults_live(f->esp);
        if (here < lo + STACK_MARGIN)
          stack_overflow_exit("falta da CPU com a pilha da thread no fim: o processo acaba", &rec, ctx, here, lo, n);
        if (n >= FAULT_NEST_MAX)
          stack_overflow_exit("faltas da CPU uma dentro da outra (o tratador falha de novo): o processo acaba", &rec,
                              ctx, here, lo, n);
        f->pad[0] = FAULT_COOKIE ^ here;
        if (n < FAULT_MAX) {
          fs[n + 1] = here;
          fs[0] = n + 1;
        }
      }
    }
    if (wine_debug) {
      wlogx("falta da CPU, codigo ", rec.code);
      wlogx("  eip ", f->eip);
      wlogx("  endereco ", rec.nparams >= 2 ? rec.info[1] : 0);
    }
    {
      extern char __executable_start[], etext[];
      if (f->eip >= (uint32_t)(uintptr_t)__executable_start && f->eip < (uint32_t)(uintptr_t)etext)
        exc_report("falta da CPU dentro do WINE32, codigo ", &rec, ctx);
    }
    {
      /* As primeiras violacoes de acesso, mesmo as que o programa trata (o
       * Delphi mostra "Access violation at address X" sem dizer a base em
       * que o EXE relocado caiu): modulo e rva para achar a instrucao. Poucas
       * por copia do WINE.DLL, para nao encher a serial. */
      static volatile int av_reports;
      if (rec.code == 0xC0000005u && __sync_fetch_and_add(&av_reports, 1) < 20) {
        /* e quem chamou: palavras da pilha que caem dentro de um modulo
         * (candidatas a endereco de retorno), ate 12 */
        exc_report("violacao de acesso (antes dos handlers), codigo ", &rec, ctx);
        exc_frames(ctx);
      }
    }
    if (!exc_dispatch(&rec, ctx)) exc_fatal(&rec, ctx);
    if (dropped && C32(ctx, CTX_EIP) == f->eip) wlock();
  }
  ctx_resume(ctx);
}

void exc_arm(void) {
  struct wproc* p = wp();
  if (p->fault_armed) return;
  if (k_fault_entry(0) == 0) p->fault_armed = 1;
  else wlog("k_fault_entry falhou: faltas da CPU nao viram excecoes", 0);
}

/* ---------- API ---------- */
static void* add_handler(void** tab, DWORD first, void* fn) {
  int i;
  wlock();
  if (first) {
    for (i = WVEH_MAX - 1; i > 0; i--) tab[i] = tab[i - 1];
    tab[0] = fn;
  } else {
    for (i = 0; i < WVEH_MAX && tab[i]; i++) {
    }
    if (i < WVEH_MAX) tab[i] = fn;
    else fn = 0;
  }
  wunlock();
  return fn;
}
static DWORD del_handler(void** tab, void* fn) {
  int i, j;
  for (i = 0; i < WVEH_MAX; i++)
    if (tab[i] == fn && fn) {
      for (j = i; j < WVEH_MAX - 1; j++) tab[j] = tab[j + 1];
      tab[WVEH_MAX - 1] = 0;
      return 1;
    }
  return 0;
}
static WINAPI void* AddVectoredExceptionHandler(DWORD first, void* fn) { return add_handler(wp()->veh, first, fn); }
static WINAPI void* AddVectoredContinueHandler(DWORD first, void* fn) { return add_handler(wp()->vch, first, fn); }
static WINAPI DWORD RemoveVectoredExceptionHandler(void* h) { return del_handler(wp()->veh, h); }
static WINAPI DWORD RemoveVectoredContinueHandler(void* h) { return del_handler(wp()->vch, h); }
static WINAPI void* SetUnhandledExceptionFilter(void* f) {
  struct wproc* p = wp();
  void* old = p->unhandled_filter;
  p->unhandled_filter = f;
  return old;
}
static WINAPI int32_t UnhandledExceptionFilter(void* e) {
  (void)e;
  return 1; /* EXCEPTION_EXECUTE_HANDLER */
}

/* Excecao do Delphi (0x0EEDFADE, info[1] = o objeto): classe e mensagem no
 * log. Objeto: [0] VMT, [4] FMessage (string; UTF-16 no Delphi 2009+). Nome da
 * classe: ShortString em VMT-56 (2009+) ou VMT-44 (antes). */
static void delphi_exc_log(const uint8_t* obj) {
  char b[200];
  int n = 0, i;
  const uint8_t *vmt, *cn = 0, *msg;
  static const int offs[2] = {-56, -44};
  if (!obj || !wptr_ok(obj)) return;
  vmt = *(const uint8_t* const*)obj;
  for (i = 0; i < 2 && !cn; i++) {
    const uint8_t* p;
    if (!vmt || !wptr_ok(vmt + offs[i])) continue;
    p = *(const uint8_t* const*)(vmt + offs[i]);
    if (p && wptr_ok(p) && p[0] > 0 && p[0] < 64 && p[1] >= 'A' && p[1] <= 'z') cn = p;
  }
  if (cn)
    for (i = 1; i <= cn[0] && n < 60; i++) b[n++] = (char)cn[i];
  b[n++] = ':';
  b[n++] = ' ';
  msg = *(const uint8_t* const*)(obj + 4);
  if (msg && wptr_ok(msg)) {
    int wide = msg[1] == 0 && msg[0] != 0;
    for (i = 0; n < (int)sizeof(b) - 2; i++) {
      unsigned c = wide ? ((const uint16_t*)msg)[i] : msg[i];
      if (!c) break;
      b[n++] = c >= 32 && c < 127 ? (char)c : (c == 10 || c == 13 ? ' ' : '?');
    }
  }
  b[n] = 0;
  wlog("  excecao do Delphi ", b);
}

/* Excecao do C++ da Microsoft (0xE06D7363; info[1] = objeto, info[2] =
 * ThrowInfo): o nome do primeiro tipo (".?AVstatus_exception@...") e as 6
 * primeiras palavras do objeto (no status_exception do Firebird 2.5: vtable,
 * 1, codigo ISC...). */
static void cxx_exc_log(const uint32_t* obj, const uint32_t* ti) {
  const uint32_t *cta, *ct;
  const char* td;
  int i;
  if (ti && wptr_ok(ti + 3)) {
    cta = (const uint32_t*)(uintptr_t)ti[3]; /* pCatchableTypeArray */
    if (cta && wptr_ok(cta + 1) && cta[0]) {
      ct = (const uint32_t*)(uintptr_t)cta[1];
      if (ct && wptr_ok(ct + 1)) {
        td = (const char*)(uintptr_t)ct[1]; /* TypeDescriptor: vftable, spare, nome */
        if (td && wptr_ok(td + 8)) wlog("  excecao do C++ ", td + 8);
      }
    }
  }
  for (i = 0; obj && i < 6 && wptr_ok(obj + i); i++) wlogx("  objeto ", obj[i]);
  /* campos que apontam para texto (o what() do std::exception, a mensagem
   * da shared::Exception do Office): ASCII ou UTF-16 */
  for (i = 1; obj && i < 6 && wptr_ok(obj + i); i++) {
    const char* c = (const char*)(uintptr_t)obj[i];
    char t[128];
    int k = 0;
    if (obj[i] < 0x10000 || !wptr_ok(c) || !wptr_ok(c + 64)) continue;
    if (c[0] >= 32 && c[0] < 127 && c[1] >= 32 && c[1] < 127) {
      for (k = 0; k < 127 && c[k] >= 32 && c[k] < 127; k++) t[k] = c[k];
    } else if (c[0] >= 32 && c[0] < 127 && c[1] == 0) {
      const uint16_t* w = (const uint16_t*)c;
      for (k = 0; k < 127 && w[k] >= 32 && w[k] < 127; k++) t[k] = (char)w[k];
    }
    t[k] = 0;
    if (k >= 6) {
      wlogx("  campo com texto ", (uint64_t)i);
      wlog("    ", t);
    }
  }
  /* texto UTF-16 logo depois do primeiro campo (a OException do Office:
   * codigo, depois a mensagem "ORegistryKey.Open failure: ...") */
  if (obj && wptr_ok(obj + 16)) {
    const uint16_t* w = (const uint16_t*)(obj + 1);
    char t[128];
    int k;
    for (k = 0; k < 127 && w[k] >= 32 && w[k] < 127; k++) t[k] = (char)w[k];
    t[k] = 0;
    if (k >= 8) wlog("  texto ", t);
  }
}

/* Excecao do CLR (0xE0434352; info[0] = HRESULT). O registro nao traz o
 * objeto, e o CLR aqui escreve "StackOverflowException" no console no lugar
 * da mensagem. O objeto esta na pilha de quem levantou (argumento do
 * IL_Throw): procura uma palavra que aponte para um System.Exception do .NET
 * 4 de 32 bits (_message em +0x10, _innerException em +0x18, _HResult em
 * +0x40 ou +0x48 igual ao do registro) e escreve a mensagem. So com WINEDEBUG. */
/* [a, a+n) e memoria commitada e legivel? Pelo VirtualQuery do proprio WINE
 * (as palavras da pilha sao quaisquer: ler direto derrubava o processo). Guarda
 * o ultimo trecho bom para nao perguntar de novo a cada palavra. */
static int clr_rd_ok(uint32_t a, uint32_t n) {
  struct {
    uint32_t base, alloc_base, alloc_protect, region, state, protect, type;
  } m;
  typedef uint32_t(WINAPI * vq_fn)(uint32_t, void*, uint32_t);
  static vq_fn vq;
  uint32_t lo = 0, hi = 0; /* sem cache: o __thread nao existe aqui */
  if (a < 0x10000 || a + n < a) return 0;
  if (a >= lo && a + n <= hi) return 1;
  if (!vq) vq = (vq_fn)builtin_lookup("VirtualQuery");
  if (!vq || !vq(a, &m, sizeof(m)) || m.state != 0x1000 /* MEM_COMMIT */) return 0;
  if (!(m.protect & 0xEE) || (m.protect & 0x100)) return 0; /* sem leitura, ou pagina de guarda */
  if (a + n > m.base + m.region) return 0;
  lo = m.base;
  hi = m.base + m.region;
  return 1;
}
static int clr_str_log(const char* tag, uint32_t sp) {
  const uint32_t* s = (const uint32_t*)(uintptr_t)sp;
  const uint16_t* w;
  char t[240];
  uint32_t n, k;
  if ((sp & 3) || !clr_rd_ok(sp, 12)) return 0;
  n = s[1];
  if (n < 4 || n > 600 || !clr_rd_ok(sp, 8 + n * 2)) return 0;
  w = (const uint16_t*)(s + 2);
  for (k = 0; k < n; k++)
    if (w[k] < 9 || (w[k] >= 0xD800 && w[k] < 0xE000)) return 0;
  for (k = 0; k < n && k < sizeof(t) - 1; k++) t[k] = w[k] >= 32 && w[k] < 127 ? (char)w[k] : (w[k] < 32 ? ' ' : '?');
  t[k] = 0;
  wlog(tag, t);
  return 1;
}
static void clr_exc_log(const uint8_t* ctx, uint32_t hr) {
  uint8_t* t = wteb();
  uint32_t esp = C32(ctx, CTX_ESP) & ~3u, hi = *(uint32_t*)(t + TEB_STACKBASE), a, tries = 0;
  if (hi < esp || hi - esp > 0x4000) hi = esp + 0x4000;
  if (!clr_rd_ok(esp, 16)) return;
  for (a = esp; a + 4 <= hi && tries < 600; a += 4) {
    uint32_t v;
    const uint32_t* o;
    if (!(a & 0xFFF) && !clr_rd_ok(a, 4)) break;
    v = *(const uint32_t*)(uintptr_t)a;
    o = (const uint32_t*)(uintptr_t)v;
    if (v < 0x10000 || (v & 3) || (v >= esp && v < hi)) continue;
    tries++;
    if (!clr_rd_ok(v, 0x60)) continue;
    /* MethodTable e _HResult (+0x40 no .NET 4.8 do ZLauncher; +0x48 em outros) */
    if (o[0] < 0x10000 || (o[0] & 3) || (o[0x10] != hr && o[0x12] != hr)) continue;
    if (!clr_str_log("  excecao do .NET: ", o[4])) continue;
    if (o[6] >= 0x10000 && !(o[6] & 3) && clr_rd_ok(o[6], 0x50))
      clr_str_log("    excecao de dentro: ", ((const uint32_t*)(uintptr_t)o[6])[4]);
    return;
  }
}

/* wow_RaiseException (wow32.S) chega aqui com o CONTEXT de quem chamou. */
void wow_raise(uint8_t* ctx, DWORD code, DWORD fl, DWORD n, const uintptr_t* args) {
  struct exc_record rec;
  DWORD i;
  C32(ctx, CTX_FLAGS) = 0x10007u; /* CONTROL | INTEGER | SEGMENTS */
  C32(ctx, CTX_SEGCS) = 0x18;
  C32(ctx, CTX_SEGSS) = C32(ctx, CTX_SEGDS) = C32(ctx, CTX_SEGES) = C32(ctx, CTX_SEGFS) = 0x20;
  memset(&rec, 0, sizeof(rec));
  rec.code = code;
  rec.flags = fl & EXC_NONCONTINUABLE;
  rec.address = (void*)(uintptr_t)C32(ctx, CTX_EIP);
  if (n > 15) n = 15;
  rec.nparams = args ? n : 0;
  for (i = 0; i < rec.nparams; i++) rec.info[i] = args[i];
  {
    /* throw dentro do catch, em laco: a mesma pilha sem guarda (acima) */
    uint32_t here = (uint32_t)(uintptr_t)ctx, lo;
    if (on_thread_stack(here, &lo) && here < lo + STACK_MARGIN)
      stack_overflow_exit("RaiseException com a pilha da thread no fim: o processo acaba", &rec, ctx, here, lo,
                          faults_live(C32(ctx, CTX_ESP)));
  }
  if (wine_debug) {
    wlogx("RaiseException, codigo ", code);
    wlogx("  eip ", C32(ctx, CTX_EIP));
    if (code == 0x0EEDFADEu && rec.nparams >= 2) {
      delphi_exc_log((const uint8_t*)(uintptr_t)rec.info[1]);
      exc_frames(ctx); /* quem levantou (EInvalidGraphic do IBOConsole) */
    }
    if (code == 0xE06D7363u && rec.nparams >= 3) {
      cxx_exc_log((const uint32_t*)(uintptr_t)rec.info[1], (const uint32_t*)(uintptr_t)rec.info[2]);
      exc_frames(ctx);
    }
    if (code == 0xE0434352u && rec.nparams >= 1) clr_exc_log(ctx, (uint32_t)rec.info[0]);
  } else if (code == 0xE06D7363u && rec.nparams >= 3 && __sync_fetch_and_add(&wp()->cxx_reports, 1) < 6) {
    /* as 6 primeiras de cada processo, como no x64: o OfficeSetup.exe saia
     * com 3 (shared::Exception sem catch) sem dizer de onde */
    wlogx("RaiseException do C++, eip ", C32(ctx, CTX_EIP));
    cxx_exc_log((const uint32_t*)(uintptr_t)rec.info[1], (const uint32_t*)(uintptr_t)rec.info[2]);
    exc_frames(ctx);
  }
  if (exc_dispatch(&rec, ctx)) ctx_resume(ctx);
  exc_fatal(&rec, ctx);
}

/* RtlUnwind(TargetFrame, TargetIp, ExceptionRecord, ReturnValue): chama os
 * handlers com EXCEPTION_UNWINDING e tira os registros da cadeia ate o
 * TargetFrame (exclusive); volta a quem chamou com eax = ReturnValue. */
static WINAPI uintptr_t RtlUnwind(void* target, void* ip, struct exc_record* rec, uintptr_t retval) {
  uint8_t ctx[CTX_SIZE] __attribute__((aligned(16)));
  struct exc_record own;
  uint8_t* t = wteb();
  uint32_t* fr;
  (void)ip;
  if (!rec) {
    memset(&own, 0, sizeof(own));
    own.code = 0xC0000027u; /* STATUS_UNWIND */
    own.address = __builtin_return_address(0);
    rec = &own;
  }
  rec->flags |= EXC_UNWINDING;
  if (!target) rec->flags |= EXC_EXIT_UNWIND;
  memset(ctx, 0, sizeof(ctx));
  C32(ctx, CTX_FLAGS) = 0x10007u;
  C32(ctx, CTX_EAX) = (uint32_t)retval;
  C32(ctx, CTX_EIP) = (uint32_t)(uintptr_t)__builtin_return_address(0);
  fr = *(uint32_t**)(t + TEB_EXCLIST);
  while ((uintptr_t)fr != END_OF_CHAIN && fr && fr != (uint32_t*)target) {
    void* disp = 0;
    if (!stack_ok(fr)) {
      wlogx("RtlUnwind: registro fora da pilha ", (uintptr_t)fr);
      break;
    }
    wow_call_handler((void*)(uintptr_t)fr[1], rec, fr, ctx, &disp);
    fr = (uint32_t*)(uintptr_t)fr[0];
    *(uint32_t**)(t + TEB_EXCLIST) = fr;
  }
  if (target && fr != (uint32_t*)target) wlogx("RtlUnwind: alvo nao achado na cadeia ", (uintptr_t)target);
  return retval;
}

static WINAPI void RaiseFailFastException(struct exc_record* rec, uint8_t* ctx, DWORD fl) {
  (void)ctx;
  (void)fl;
  wlogx("RaiseFailFastException, codigo ", rec ? rec->code : 0);
  k_puts("wine: o programa abortou (fail fast)\n");
  wterminate(rec ? (int)rec->code : (int)0xC0000409);
}
static WINAPI void RtlRestoreContext(uint8_t* ctx, void* rec) {
  (void)rec;
  ctx_resume(ctx);
}
static WINAPI int32_t NtContinue(uint8_t* ctx, BOOL alert) {
  (void)alert;
  ctx_resume(ctx);
}
static WINAPI DWORD WerSetFlags(DWORD f) {
  (void)f;
  return 0;
}
static WINAPI DWORD WerGetFlags(HANDLE h, DWORD* f) {
  (void)h;
  if (f) *f = 0;
  return 0;
}
static WINAPI DWORD SetErrorMode(DWORD m) {
  (void)m;
  return 0;
}
static WINAPI DWORD GetErrorMode(void) { return 0; }

/* Contextos de ativacao (SxS): nao ha. O Firebird 2.5 (mod_loader.cpp) pega
 * FindActCtxSectionStringA e as *ActCtx pelo GetProcAddress e chama a
 * primeira sem conferir NULL (antes: call 0). "Nao achou" e "nao criou" o
 * fazem seguir sem contexto. A versao W (msvcr80) esta no sys.c; ver
 * tambem o GetSystemDirectoryW (file.c). */
static WINAPI BOOL FindActCtxSectionStringA(DWORD fl, const void* guid, DWORD id, const char* name, void* data) {
  (void)fl;
  (void)guid;
  (void)id;
  (void)name;
  (void)data;
  wset_lasterr(14007); /* ERROR_SXS_KEY_NOT_FOUND */
  return 0;
}
static WINAPI HANDLE CreateActCtxA(const void* ac) {
  (void)ac;
  wset_lasterr(14001); /* ERROR_SXS_CANT_GEN_ACTCTX */
  return (HANDLE)(intptr_t)-1;
}
static WINAPI HANDLE CreateActCtxW(const void* ac) { return CreateActCtxA(ac); }
static WINAPI void ReleaseActCtx(HANDLE h) { (void)h; }
static WINAPI BOOL ActivateActCtx(HANDLE h, uintptr_t* cookie) {
  (void)h;
  if (cookie) *cookie = 0;
  return 1;
}
static WINAPI BOOL DeactivateActCtx(DWORD fl, uintptr_t cookie) {
  (void)fl;
  (void)cookie;
  return 1;
}

/* O clr.dll do .NET Framework guarda o contexto atual (AddRef) e pergunta a
 * ele pela classe 1: "sem contexto" (handle NULL), como no x64 (winapp.c). */
static WINAPI BOOL GetCurrentActCtx(HANDLE* h) {
  if (h) *h = 0;
  return 1;
}
static WINAPI void AddRefActCtx(HANDLE h) { (void)h; }
static WINAPI BOOL QueryActCtxW(DWORD fl, HANDLE ctx, void* sub, DWORD cls, void* buf, size_t n, size_t* ret) {
  (void)fl;
  (void)ctx;
  (void)sub;
  if (cls == 1) {
    if (ret) *ret = 2 * sizeof(void*);
    if (!buf || n < 2 * sizeof(void*)) {
      wset_lasterr(122u); /* ERROR_INSUFFICIENT_BUFFER */
      return 0;
    }
    memset(buf, 0, 2 * sizeof(void*));
    return 1;
  }
  if (ret) *ret = 0;
  wset_lasterr(87u);
  return 0;
}

#define S(n) {#n, (void*)n}
const struct wine_sym exc_syms[] = {
    S(AddVectoredExceptionHandler), S(AddVectoredContinueHandler), S(RemoveVectoredExceptionHandler),
    S(RemoveVectoredContinueHandler), S(SetUnhandledExceptionFilter), S(UnhandledExceptionFilter),
    {"RaiseException", (void*)wow_RaiseException}, S(RaiseFailFastException), S(RtlRestoreContext),
    S(NtContinue), {"RtlCaptureContext", (void*)wow_RtlCaptureContext}, S(RtlUnwind), S(WerSetFlags),
    S(WerGetFlags), S(SetErrorMode), S(GetErrorMode), S(FindActCtxSectionStringA), S(CreateActCtxA),
    S(CreateActCtxW), S(ReleaseActCtx), S(ActivateActCtx), S(DeactivateActCtx),
    S(GetCurrentActCtx), S(AddRefActCtx), S(QueryActCtxW),
    {0, 0}};
