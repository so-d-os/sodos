/*
 * exc.c - Excecoes do Windows: faltas da CPU, handlers vetorizados, contexto.
 *
 * O kernel entrega as excecoes da CPU do programa (#DE #UD #GP #PF #MF #XM)
 * a entrada registrada com k_fault_entry, na pilha de quem falhou:
 *   rdi = frame do isr_common (r11 r10 r9 r8 rdi rsi rbp rbx rdx rcx rax
 *         int_no err rip cs rflags rsp ss), rsi = CR2; r12-r15 e xmm intactos.
 * Aqui isso vira EXCEPTION_RECORD + CONTEXT (layout x64 do Windows), passa
 * pelos handlers vetorizados (AddVectoredExceptionHandler; e como o runtime do
 * Go trata nil pointer, divisao por zero...) e o contexto que eles deixarem e
 * retomado com iretq.
 *
 * Depois dos handlers vetorizados vem o SEH por tabela (.pdata, handlers de
 * linguagem, RtlUnwindEx): __try/__except e throw/catch do C++. Excecao que
 * ninguem trata vai para o filtro do programa e encerra.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

/* CONTEXT x64 */
#define CTX_SIZE 1232
#define CTX_UNW 0x300 /* ate o fim do FltSave: o que o Windows grava no CONTEXT do programa */
#define CTX_FLAGS 0x30
#define CTX_MXCSR 0x34
#define CTX_SEGCS 0x38
#define CTX_SEGSS 0x42
#define CTX_EFLAGS 0x44
#define CTX_RAX 0x78
#define CTX_RSP 0x98
#define CTX_RIP 0xF8
#define CTX_FLTSAVE 0x100
#define CTX_ALL 0x10000Bu /* AMD64 | CONTROL | INTEGER | FLOATING_POINT */

struct exc_record {
  DWORD code;
  DWORD flags;
  struct exc_record* next;
  void* address;
  DWORD nparams;
  DWORD pad;
  uintptr_t info[15];
};
struct exc_pointers {
  struct exc_record* rec;
  uint8_t* ctx;
};
/* LONG do Windows tem 32 bits (o long daqui tem 64): o retorno e int32_t */
typedef int32_t (WINAPI * veh_fn)(struct exc_pointers*);

enum { F_R11, F_R10, F_R9, F_R8, F_RDI, F_RSI, F_RBP, F_RBX, F_RDX, F_RCX,
       F_RAX, F_VEC, F_ERR, F_RIP, F_CS, F_RFLAGS, F_RSP, F_SS };

void wine_fault_entry(void);
__attribute__((noreturn)) void wine_ctx_resume(const uint8_t* ctx);
void wine_fault_dispatch(const uint64_t* fr, uint64_t cr2, uint8_t* ctx);

static void log_unwound_stack(const uint8_t* ctx);
static void exc_report(const char* what, const struct exc_record* rec, const uint8_t* ctx) {
  uint64_t rip = *(const uint64_t*)(ctx + CTX_RIP);
  struct wmod* m;
  wlogx(what, rec->code);
  wlogx("  rip ", rip);
  wlogx("  rsp ", *(const uint64_t*)(ctx + CTX_RSP));
  { /* CONTEXT: Rax Rcx Rdx Rbx Rsp Rbp Rsi Rdi R8..R15 a partir de CTX_RAX */
    const uint64_t* g = (const uint64_t*)(ctx + CTX_RAX);
    wlogx("  rax ", g[0]);
    wlogx("  rcx ", g[1]);
    wlogx("  rdx ", g[2]);
    wlogx("  rbx ", g[3]);
    wlogx("  rbp ", g[5]);
  }
  if (rec->code == 0xE06D7363u && rec->nparams >= 4 && rec->info[2] && rec->info[3]) {
    /* throw do C++ (MSVC x64): info = magia, objeto, ThrowInfo, base da imagem.
     * ThrowInfo{attr, unwind, compat, rva CatchableTypeArray};
     * array{n, rva CatchableType[]}; CatchableType{props, rva TypeDescriptor..};
     * TypeDescriptor{vftable, spare, nome ".?AV...@@"}. O primeiro e o tipo
     * lancado (os outros sao as bases). */
    const uint8_t* base = (const uint8_t*)rec->info[3];
    const uint32_t* ti = (const uint32_t*)rec->info[2];
    wlogx("  throw C++: objeto ", rec->info[1]);
    if (ti[3]) {
      const uint32_t* cta = (const uint32_t*)(base + ti[3]);
      uint32_t i, n = cta[0] < 4 ? cta[0] : 4;
      int is_std = 0;
      for (i = 0; i < n; i++) {
        const uint32_t* ct = (const uint32_t*)(base + cta[1 + i]);
        if (ct[1]) {
          const char* nm = (const char*)(base + ct[1] + 16);
          wlog("    tipo ", nm);
          if (!strcmp(nm, ".?AVexception@std@@")) is_std = 1;
        }
      }
      /* derivado de std::exception: {vftable, _What, _DoFree} -> what() */
      if (is_std && rec->info[1]) {
        const char* what = *(const char* const*)(rec->info[1] + 8);
        if ((uintptr_t)what >= 0x10000) wlog("    what(): ", what);
      }
    }
  } else if (rec->nparams >= 2) {
    wlogx("  endereco ", rec->info[1]);
    wlogx("  acesso (0 ler, 1 escrever, 8 executar) ", rec->info[0]);
    wvm_note(rec->info[1]);
  }
  m = pe_from_addr(rip);
  if (m) {
    wlog("  modulo ", m->name);
    wlogx("  rva ", rip - (uint64_t)(uintptr_t)m->base);
  } else {
    /* dentro do WINE.DLL: deslocamento a partir de wine_driver (ver LINK64_MAP) */
    extern const void* wine_driver(void);
    wlogx("  WINE.DLL, wine_driver + ", rip - (uint64_t)(uintptr_t)wine_driver);
  }
  if (wine_debug >= 2) { /* registradores; texto quando apontam para a imagem */
    static const char* const nm[16] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
                                       "r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15"};
    const uint64_t* g = (const uint64_t*)(ctx + CTX_RAX);
    uint64_t rsp = g[4];
    int i;
    for (i = 0; i < 16; i++) {
      char t[64];
      int k = 0;
      const char* n = nm[i];
      t[k++] = ' ';
      t[k++] = ' ';
      while (*n) t[k++] = *n++;
      t[k++] = ' ';
      t[k] = 0;
      wlogx(t, g[i]);
      /* ponteiro na pilha (uma struct como base::Location): campos que
       * apontam para texto na imagem */
      if (g[i] && g[i] - rsp < 0x10000 && g[i] + 0x60 <= *(uint64_t*)(wteb() + TEB_STACKBASE)) {
        const uint64_t* f = (const uint64_t*)(uintptr_t)g[i];
        const char* in = (const char*)(uintptr_t)g[i] + 1; /* std::string curta (libc++) */
        int j;
        if (in[0] >= 32 && in[0] <= 126 && in[1] >= 32 && in[1] <= 126 && in[2] >= 32 && in[2] <= 126)
          wlog("    texto curto: ", in);
        for (j = 0; j < 12; j++) {
          struct wmod* mm = pe_from_addr(f[j]);
          const char* str = (const char*)(uintptr_t)f[j];
          int c, ok = 1;
          /* imagem, ou heap abaixo de 4 GB (mapeado 1:1, sempre legivel) */
          if ((!mm || !mm->base) && (f[j] < 0x100000 || f[j] >= 0x100000000ull)) continue;
          for (c = 0; c < 4; c++)
            if (str[c] < 32 || str[c] > 126) ok = 0;
          if (ok) wlog("    texto: ", str);
        }
      }
    }
  }
  { /* enderecos de retorno na pilha que caem em algum modulo (rva) */
    const uint64_t* sp = (const uint64_t*)(uintptr_t)*(const uint64_t*)(ctx + CTX_RSP);
    int i, shown = 0;
    uint64_t top = *(uint64_t*)(wteb() + TEB_STACKBASE);
    int lim = 256;
    if (top > (uint64_t)(uintptr_t)sp && (top - (uint64_t)(uintptr_t)sp) / 8 < (uint64_t)lim)
      lim = (int)((top - (uint64_t)(uintptr_t)sp) / 8);
    for (i = 0; i < lim && shown < 12; i++) {
      struct wmod* mm = pe_from_addr(sp[i]);
      if (mm && mm->base) {
        wlog("  pilha: ", mm->name);
        wlogx("    rva ", sp[i] - (uint64_t)(uintptr_t)mm->base);
        shown++;
      }
    }
  }
  log_unwound_stack(ctx);
}

/* Pilha de verdade pelas tabelas de unwind (.pdata/UNWIND_INFO) do modulo,
 * so para o log. Comeca no primeiro endereco de retorno da pilha que vem
 * logo depois de uma instrucao call (o WINE.DLL nao tem .pdata). */
static const uint32_t* unw_entry(struct wmod* m, uint64_t pc) {
  const uint32_t* t;
  uint32_t rva, lo = 0, hi;
  if (!m || !m->pdata_rva) return 0;
  rva = (uint32_t)(pc - (uint64_t)(uintptr_t)m->base);
  t = (const uint32_t*)(m->base + m->pdata_rva);
  hi = m->pdata_size / 12;
  while (lo < hi) {
    uint32_t mid = (lo + hi) / 2;
    if (rva < t[mid * 3]) hi = mid;
    else if (rva >= t[mid * 3 + 1]) lo = mid + 1;
    else return &t[mid * 3];
  }
  return 0;
}
static int after_call(struct wmod* m, uint64_t ra) {
  const uint8_t* c = (const uint8_t*)(uintptr_t)ra;
  if (ra - (uint64_t)(uintptr_t)m->base < 0x1000) return 0;
  if (c[-5] == 0xE8) return 1;
  if (c[-6] == 0xFF && c[-5] == 0x15) return 1;
  if (c[-2] == 0xFF && (c[-1] & 0x38) == 0x10) return 1;
  if (c[-3] == 0xFF && (c[-2] & 0x38) == 0x10) return 1;
  return 0;
}
/* leitura da pilha so dentro da pilha da thread: com registros velhos o
 * unwind calculava enderecos como 0x1 e o proprio relatorio caia (#PF dentro
 * do WINE.DLL, a excecao original sumia do log) */
static uint64_t unw_lo, unw_hi;
static int unw_bad;
static uint64_t unw_rd(uint64_t a) {
  if (a < unw_lo || a + 8 > unw_hi || (a & 7)) {
    unw_bad = 1;
    return 0;
  }
  return *(const uint64_t*)(uintptr_t)a;
}
/* um passo: atualiza r[16] (rsp = r[4]) e devolve o endereco de retorno */
static uint64_t unw_step(struct wmod* m, uint64_t pc, uint64_t* r) {
  const uint32_t* e = unw_entry(m, pc);
  int guard = 0;
  if (!e) { /* folha: retorno no topo */
    uint64_t ra = unw_rd(r[4]);
    r[4] += 8;
    return ra;
  }
  for (;;) {
    const uint8_t* ui = m->base + e[2];
    uint8_t flags = ui[0] >> 3, ncodes = ui[2], freg = ui[3] & 15, foff = ui[3] >> 4;
    const uint16_t* code = (const uint16_t*)(ui + 4);
    uint32_t off_in = (uint32_t)(pc - (uint64_t)(uintptr_t)m->base) - e[0];
    int i = 0;
    while (i < ncodes) {
      uint8_t pro = code[i] & 0xFF, op = (code[i] >> 8) & 15, info = code[i] >> 12;
      int applies = guard || off_in >= pro;
      int used = 1;
      switch (op) {
      case 0: if (applies) { r[info] = unw_rd(r[4]); r[4] += 8; } break;
      case 1:
        if (info == 0) { if (applies) r[4] += (uint64_t)code[i + 1] * 8; used = 2; }
        else { if (applies) r[4] += (uint64_t)code[i + 1] | ((uint64_t)code[i + 2] << 16); used = 3; }
        break;
      case 2: if (applies) r[4] += (uint64_t)info * 8 + 8; break;
      case 3: if (applies) r[4] = r[freg] - (uint64_t)foff * 16; break;
      case 4: if (applies) r[info] = unw_rd(r[4] + (uint64_t)code[i + 1] * 8); used = 2; break;
      case 5: if (applies) r[info] = unw_rd(r[4] + ((uint64_t)code[i + 1] | ((uint64_t)code[i + 2] << 16))); used = 3; break;
      case 8: used = 2; break;
      case 9: used = 3; break;
      case 10: if (applies) r[4] = unw_rd(r[4] + (info ? 32 : 24)); return 0;
      default: return 0;
      }
      i += used;
      if (unw_bad) return 0;
    }
    if (!(flags & 4)) break; /* UNW_FLAG_CHAININFO: continua na funcao pai */
    e = (const uint32_t*)(code + ((ncodes + 1) & ~1));
    guard = 1;
  }
  {
    uint64_t ra = unw_rd(r[4]);
    r[4] += 8;
    return ra;
  }
}
static void log_unwound_stack(const uint8_t* ctx) {
  const uint64_t* sp = (const uint64_t*)(uintptr_t)*(const uint64_t*)(ctx + CTX_RSP);
  uint64_t top = *(uint64_t*)(wteb() + TEB_STACKBASE);
  int i, tries = 0;
  /* varios comecos: valores velhos na pilha tambem parecem retornos */
  for (i = 0; i < 512 && (uint64_t)(uintptr_t)(sp + i) < top && tries < 16; i++) {
    struct wmod* mm = pe_from_addr(sp[i]);
    uint64_t r[16], pc;
    int n;
    if (!mm || !mm->base || !mm->pdata_rva || !after_call(mm, sp[i])) continue;
    tries++;
    memcpy(r, ctx + CTX_RAX, sizeof(r));
    pc = sp[i];
    r[4] = (uint64_t)(uintptr_t)(sp + i + 1);
    wlogx("  pilha pelo unwind, a partir da posicao ", (uint64_t)i);
    unw_lo = (uint64_t)(uintptr_t)sp;
    unw_hi = top;
    unw_bad = 0;
    for (n = 0; n < 20 && pc; n++) {
      struct wmod* m2 = pe_from_addr(pc);
      if (!m2 || !m2->base) break;
      wlogx("    rva ", pc - (uint64_t)(uintptr_t)m2->base);
      if (r[4] < (uint64_t)(uintptr_t)sp || r[4] + 8 > top) break;
      pc = unw_step(m2, pc - 1, r);
      if (unw_bad) break;
    }
  }
  { /* posicoes da pilha que caem em claude.exe etc. (rva), com o indice */
    for (i = 0; i < 400 && (uint64_t)(uintptr_t)(sp + i) < top; i++) {
      struct wmod* mm = pe_from_addr(sp[i]);
      if (mm && mm->base && after_call(mm, sp[i])) {
        wlogx("  pilha crua, posicao ", (uint64_t)i);
        wlogx("    rva ", sp[i] - (uint64_t)(uintptr_t)mm->base);
      }
    }
  }
}

/* ---------- SEH por tabela (x64) ----------
 * Como o RtlDispatchException/RtlUnwindEx do Windows: desempilha pelos
 * UNWIND_INFO da .pdata e chama os handlers de linguagem
 * (__C_specific_handler, __CxxFrameHandler3/4). O throw do C++ chega ao catch
 * assim: RaiseException -> despacho -> __CxxFrameHandler acha o catch ->
 * RtlUnwindEx(STATUS_UNWIND_CONSOLIDATE) chama os destrutores ate o quadro
 * alvo e depois a callback (__CxxCallCatchBlock), que roda o catch e devolve
 * onde continuar.
 * O WINE.DLL nao tem .pdata: os handlers sao chamados por wine_seh_call, que
 * deixa em [rsp+32] o CONTEXT que o desempilhador assume ao passar por ali
 * (o do RaiseException, ou o do quadro alvo para a callback). Assim um
 * RtlUnwindEx de dentro do handler, ou um throw dentro do catch, atravessam
 * o WINE.DLL. Quadros do WINE.DLL fora disso (WndProc chamada pelo
 * DispatchMessage) param o desempilhamento. */
#define UNW_EHANDLER 1
#define UNW_UHANDLER 2
#define EH_NONCONTINUABLE 1
#define EH_UNWINDING 2
#define EH_EXIT_UNWIND 4
#define EH_TARGET_UNWIND 0x20
#define EH_COLLIDED_UNWIND 0x40
#define CTX_XMM0 0x1A0

struct dispatcher_ctx { /* DISPATCHER_CONTEXT x64 */
  uint64_t control_pc, image_base;
  const uint32_t* fentry;
  uint64_t frame, target_ip;
  uint8_t* ctx;
  void* handler;
  void* hdata;
  void* history;
  DWORD scope, fill;
};

uintptr_t wine_seh_call(void* fn, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, const uint8_t* resume);
extern const char wine_seh_call_ret[];
__asm__(
    ".text\n"
    ".globl wine_seh_call\n"
    ".type wine_seh_call,@function\n"
    "wine_seh_call:\n"
    "  pushq %rbp\n"
    "  movq %rsp, %rbp\n"
    "  subq $48, %rsp\n"
    "  movq %r9, 32(%rsp)\n"
    "  movq %rdi, %rax\n"
    "  movq %r8, %r9\n"
    "  movq %rcx, %r8\n"
    "  movq %rsi, %rcx\n"
    "  callq *%rax\n"
    ".globl wine_seh_call_ret\n"
    "wine_seh_call_ret:\n"
    "  leave\n"
    "  ret\n"
    ".size wine_seh_call, .-wine_seh_call\n");

static uint64_t* creg(uint8_t* ctx) { return (uint64_t*)(ctx + CTX_RAX); }
#define CRIP(c) (*(uint64_t*)((c) + CTX_RIP))

/* so le a pilha da thread, acima de quem chama */
static int stk_ok(uint64_t a, unsigned len) {
  uint64_t hi = *(uint64_t*)(wteb() + TEB_STACKBASE);
  uint64_t lo = (uint64_t)(uintptr_t)&hi;
  return a >= lo && a + len <= hi && a + len > a;
}

static int in_epilog(const uint8_t* pc, uint64_t base, const uint32_t* fe) {
  int guard;
  if ((pc[0] & 0xF8) == 0x48) {
    switch (pc[1]) {
      case 0x81: /* add $nnnn,%rsp */
        if (pc[0] == 0x48 && pc[2] == 0xC4) { pc += 7; break; }
        return 0;
      case 0x83: /* add $n,%rsp */
        if (pc[0] == 0x48 && pc[2] == 0xC4) { pc += 4; break; }
        return 0;
      case 0x8D: /* lea n(reg),%rsp */
        if (pc[0] & 6) return 0;
        if (((pc[2] >> 3) & 7) != 4) return 0;
        if ((pc[2] & 7) == 4) return 0;
        if ((pc[2] >> 6) == 1) { pc += 4; break; }
        if ((pc[2] >> 6) == 2) { pc += 7; break; }
        return 0;
    }
  }
  for (guard = 0; guard < 32; guard++) {
    uint64_t r;
    if ((*pc & 0xF0) == 0x40) pc++;
    switch (*pc) {
      case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
        pc++;
        continue;
      case 0xC2: case 0xC3: return 1;
      case 0xF3: return pc[1] == 0xC3;
      case 0xE9: pc += 5 + *(const int32_t*)(pc + 1); break;
      case 0xEB: pc += 2 + (int8_t)pc[1]; break;
      default: return 0;
    }
    r = (uint64_t)(uintptr_t)pc - base; /* jmp: so dentro da funcao */
    if (r < fe[0] || r >= fe[1]) return 0;
  }
  return 0;
}
static int do_epilog(const uint8_t* pc, uint8_t* ctx) {
  uint64_t* g = creg(ctx);
  int guard;
  for (guard = 0; guard < 64; guard++) {
    uint8_t rex = 0;
    if ((*pc & 0xF0) == 0x40) rex = *pc++ & 0x0F;
    switch (*pc) {
      case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
        if (!stk_ok(g[4], 8)) return 0;
        g[(*pc - 0x58) + (rex & 1) * 8] = *(const uint64_t*)(uintptr_t)g[4];
        g[4] += 8;
        pc++;
        continue;
      case 0x81: g[4] += (uint64_t)(int64_t)*(const int32_t*)(pc + 2); pc += 6; continue;
      case 0x83: g[4] += (uint64_t)(int64_t)(int8_t)pc[2]; pc += 3; continue;
      case 0x8D:
        if ((pc[1] >> 6) == 1) {
          g[4] = g[(pc[1] & 7) + (rex & 1) * 8] + (uint64_t)(int64_t)(int8_t)pc[2];
          pc += 3;
        } else {
          g[4] = g[(pc[1] & 7) + (rex & 1) * 8] + (uint64_t)(int64_t)*(const int32_t*)(pc + 2);
          pc += 6;
        }
        continue;
      case 0xC2: case 0xC3: case 0xF3:
        if (!stk_ok(g[4], 8)) return 0;
        CRIP(ctx) = *(const uint64_t*)(uintptr_t)g[4];
        g[4] += 8 + (*pc == 0xC2 ? *(const uint16_t*)(pc + 1) : 0);
        return 1;
      case 0xE9: pc += 5 + *(const int32_t*)(pc + 1); continue;
      case 0xEB: pc += 2 + (int8_t)pc[1]; continue;
    }
    return 0;
  }
  return 0;
}

/* RtlVirtualUnwind: desfaz o prologo de fe em ctx; devolve o handler de
 * linguagem que casa com type (fora do prologo/epilogo) */
static void* vunwind(DWORD type, uint64_t base, uint64_t pc, const uint32_t* fe, uint8_t* ctx,
                     void** hdata, uint64_t* frame_ret, int* bad) {
  uint64_t* g = creg(ctx);
  uint64_t frame;
  uint32_t rva = (uint32_t)(pc - base), prolog_off = ~0u;
  const uint16_t* hd = 0;
  uint8_t flags = 0;
  int mach = 0, first = 1;
  *bad = 0;
  if (hdata) *hdata = 0;
  frame = *frame_ret = g[4];
  for (;;) {
    const uint8_t* ui = (const uint8_t*)(uintptr_t)(base + fe[2]);
    uint8_t ver = ui[0] & 7, ncodes = ui[2], freg = ui[3] & 15, foff = ui[3] >> 4;
    const uint16_t* code = (const uint16_t*)(ui + 4);
    int i;
    flags = ui[0] >> 3;
    hd = code + ((ncodes + 1) & ~1);
    if (ver != 1 && ver != 2) goto fail;
    if (freg) frame = g[freg] - (uint64_t)foff * 16;
    if (rva >= fe[0] && rva < fe[0] + ui[1]) prolog_off = rva - fe[0];
    else {
      prolog_off = ~0u;
      if (first && in_epilog((const uint8_t*)(uintptr_t)pc, base, fe)) {
        if (!do_epilog((const uint8_t*)(uintptr_t)pc, ctx)) goto fail;
        *frame_ret = frame;
        return 0;
      }
    }
    for (i = 0; i < ncodes;) {
      uint8_t off = code[i] & 0xFF, op = (code[i] >> 8) & 15, info = code[i] >> 12;
      int size = 1;
      uint64_t a;
      switch (op) {
        case 1: size = info ? 3 : 2; break;
        case 4: case 6: case 8: size = 2; break;
        case 5: case 9: size = 3; break;
      }
      if (prolog_off < off) { /* instrucao do prologo que ainda nao rodou */
        i += size;
        continue;
      }
      switch (op) {
        case 0: /* push reg */
          if (!stk_ok(g[4], 8)) goto fail;
          g[info] = *(const uint64_t*)(uintptr_t)g[4];
          g[4] += 8;
          break;
        case 1: /* sub $nnnn,%rsp */
          g[4] += info ? (code[i + 1] | ((uint64_t)code[i + 2] << 16)) : (uint64_t)code[i + 1] * 8;
          break;
        case 2: g[4] += (uint64_t)info * 8 + 8; break;
        case 3: g[4] = *frame_ret = frame; break; /* lea n(%rsp),%fp */
        case 4: case 5: /* mov reg,n(%rsp) */
          a = frame + (op == 4 ? (uint64_t)code[i + 1] * 8 : (code[i + 1] | ((uint64_t)code[i + 2] << 16)));
          if (!stk_ok(a, 8)) goto fail;
          g[info] = *(const uint64_t*)(uintptr_t)a;
          break;
        case 8: case 9: /* movaps xmm,n(%rsp) */
          a = frame + (op == 8 ? (uint64_t)code[i + 1] * 16 : (code[i + 1] | ((uint64_t)code[i + 2] << 16)));
          if (!stk_ok(a, 16)) goto fail;
          memcpy(ctx + CTX_XMM0 + info * 16, (const void*)(uintptr_t)a, 16);
          break;
        case 10: /* quadro de maquina (interrupcao) */
          if (info) g[4] += 8;
          if (!stk_ok(g[4], 32)) goto fail;
          CRIP(ctx) = *(const uint64_t*)(uintptr_t)g[4];
          g[4] = *(const uint64_t*)(uintptr_t)(g[4] + 24);
          mach = 1;
          break;
        case 6: if (ver == 2) break; goto fail; /* UWOP_EPILOG (versao 2) */
        default: goto fail;
      }
      i += size;
    }
    if (!(flags & 4)) break; /* UNW_FLAG_CHAININFO: segue na funcao principal */
    fe = (const uint32_t*)hd;
    first = 0;
  }
  if (!mach) {
    if (!stk_ok(g[4], 8)) goto fail;
    CRIP(ctx) = *(const uint64_t*)(uintptr_t)g[4];
    g[4] += 8;
  }
  if (!(flags & type) || prolog_off != ~0u) return 0;
  if (hdata) *hdata = (void*)(hd + 2);
  return (void*)(uintptr_t)(base + *(const uint32_t*)hd);
fail:
  *bad = 1;
  return 0;
}

/* ---------- tabelas de funcao dinamicas ----------
 * Codigo gerado em tempo de execucao (o JIT do .NET) nao esta em modulo
 * nenhum: o programa diz onde ficam as RUNTIME_FUNCTION com
 * RtlAddFunctionTable (tabela pronta) ou RtlInstallFunctionTableCallback
 * (uma funcao dele acha a entrada de cada pc). Por processo, em wproc.dynft. */
struct dynft_ent {
  uint64_t id;     /* a tabela (RtlAddFunctionTable) ou o TableIdentifier */
  uint64_t base;   /* as RVAs das entradas sao relativas a base */
  uint64_t lo, hi; /* faixa de codigo [lo, hi) */
  const uint32_t* table;
  DWORD n;
  void* cb;
  void* cbctx;
};
struct dynft {
  volatile int lock;
  int count, cap;
  struct dynft_ent* e;
};
typedef void* (WINAPI* dynft_cb)(uint64_t pc, void* ctx);

static void dynft_lock(struct dynft* t) {
  while (__sync_lock_test_and_set(&t->lock, 1)) k_thread_yield();
}
static void dynft_unlock(struct dynft* t) { __sync_lock_release(&t->lock); }

static struct dynft* dynft_get(int create) {
  struct wproc* p = wp();
  struct dynft* t = (struct dynft*)p->dynft;
  if (!t && create) {
    struct dynft* n = (struct dynft*)wzalloc(sizeof(*n));
    if (!n) return 0;
    if (!__sync_bool_compare_and_swap(&p->dynft, 0, n)) k_free(n);
    t = (struct dynft*)p->dynft;
  }
  return t;
}
static BOOL dynft_add(const struct dynft_ent* x) {
  struct dynft* t = dynft_get(1);
  if (!t) return 0;
  dynft_lock(t);
  if (t->count == t->cap) {
    int cap = t->cap ? t->cap * 2 : 16;
    struct dynft_ent* ne = (struct dynft_ent*)wzalloc(sizeof(*ne) * (size_t)cap);
    if (!ne) {
      dynft_unlock(t);
      return 0;
    }
    if (t->e) {
      memcpy(ne, t->e, sizeof(*ne) * (size_t)t->count);
      k_free(t->e);
    }
    t->e = ne;
    t->cap = cap;
  }
  t->e[t->count++] = *x;
  dynft_unlock(t);
  return 1;
}
/* RUNTIME_FUNCTION do pc em codigo dinamico; 0 = nao e de nenhuma tabela */
static const uint32_t* dynft_lookup(uint64_t pc, uint64_t* base) {
  struct dynft* t = dynft_get(0);
  struct dynft_ent x;
  int i, found = 0;
  if (!t || !t->count) return 0;
  dynft_lock(t);
  for (i = t->count - 1; i >= 0; i--)
    if (pc >= t->e[i].lo && pc < t->e[i].hi) {
      x = t->e[i];
      found = 1;
      break;
    }
  dynft_unlock(t);
  if (!found) return 0;
  if (base) *base = x.base;
  if (x.cb) return (const uint32_t*)((dynft_cb)x.cb)(pc, x.cbctx); /* fora da trava: codigo do programa */
  {
    uint32_t rva = (uint32_t)(pc - x.base);
    DWORD k;
    for (k = 0; k < x.n; k++)
      if (rva >= x.table[k * 3] && rva < x.table[k * 3 + 1]) return &x.table[k * 3];
  }
  return 0;
}
static WINAPI BOOL RtlAddFunctionTable(const uint32_t* tab, DWORD n, uint64_t base) {
  struct dynft_ent x;
  DWORD k;
  uint32_t lo = 0xFFFFFFFFu, hi = 0;
  if (!tab || !n) return 0;
  for (k = 0; k < n; k++) {
    if (tab[k * 3] < lo) lo = tab[k * 3];
    if (tab[k * 3 + 1] > hi) hi = tab[k * 3 + 1];
  }
  memset(&x, 0, sizeof(x));
  x.id = (uint64_t)(uintptr_t)tab;
  x.base = base;
  x.lo = base + lo;
  x.hi = base + hi;
  x.table = tab;
  x.n = n;
  return dynft_add(&x);
}
static WINAPI BOOL RtlInstallFunctionTableCallback(uint64_t id, uint64_t base, DWORD len, void* cb, void* ctx,
                                                   const wchar16* dll) {
  struct dynft_ent x;
  (void)dll;
  if ((id & 3) != 3 || !cb) return 0; /* o Windows exige os dois bits baixos ligados */
  memset(&x, 0, sizeof(x));
  x.id = id;
  x.base = base;
  x.lo = base;
  x.hi = base + len;
  x.cb = cb;
  x.cbctx = ctx;
  return dynft_add(&x);
}
static WINAPI BOOL RtlDeleteFunctionTable(const void* id) {
  struct dynft* t = dynft_get(0);
  int i;
  if (!t) return 0;
  dynft_lock(t);
  for (i = 0; i < t->count; i++)
    if (t->e[i].id == (uint64_t)(uintptr_t)id) {
      t->e[i] = t->e[--t->count];
      dynft_unlock(t);
      return 1;
    }
  dynft_unlock(t);
  return 0;
}

void WINAPI wine_RaiseException(DWORD code, DWORD fl, DWORD n, const uintptr_t* args);
/* IP "dentro" do RaiseException no CONTEXT do despacho (wine_raise_impl) */
#define RAISE_IP ((uint64_t)(uintptr_t)wine_RaiseException + 4)

/* um quadro para cima; 0 = nao sabe desempilhar daqui (WINE.DLL, lixo) */
static int seh_step(DWORD type, struct dispatcher_ctx* d, uint8_t* ctx) {
  uint64_t* g = creg(ctx);
  uint64_t pc = CRIP(ctx);
  struct wmod* m;
  int bad;
  d->control_pc = pc;
  d->image_base = 0;
  d->fentry = 0;
  d->handler = 0;
  d->hdata = 0;
  d->scope = 0;
  if (pc == RAISE_IP) { /* quadro do RaiseException: so o endereco de retorno */
    if (!stk_ok(g[4], 8)) return 0;
    d->frame = g[4];
    CRIP(ctx) = *(const uint64_t*)(uintptr_t)g[4];
    g[4] += 8;
    return 1;
  }
  if (pc == (uint64_t)(uintptr_t)wine_seh_call_ret) {
    const uint8_t* r;
    if (!stk_ok(g[4] + 32, 8)) return 0;
    r = *(const uint8_t* const*)(uintptr_t)(g[4] + 32);
    if (!r) return 0;
    d->frame = g[4];
    memcpy(ctx, r, CTX_SIZE);
    return 1;
  }
  m = pe_from_addr(pc);
  if (!m || !m->base) {
    /* codigo do JIT: so com uma tabela dinamica que cubra o pc */
    uint64_t b = 0;
    const uint32_t* fe = dynft_lookup(pc, &b);
    if (!fe) return 0;
    d->image_base = b;
    d->fentry = fe;
    d->handler = vunwind(type, b, pc, fe, ctx, &d->hdata, &d->frame, &bad);
    return !bad;
  }
  d->image_base = (uint64_t)(uintptr_t)m->base;
  d->fentry = unw_entry(m, pc);
  if (d->fentry) {
    d->handler = vunwind(type, d->image_base, pc, d->fentry, ctx, &d->hdata, &d->frame, &bad);
    return !bad;
  }
  if (!stk_ok(g[4], 8)) return 0; /* folha: so o endereco de retorno */
  d->frame = g[4];
  CRIP(ctx) = *(const uint64_t*)(uintptr_t)g[4];
  g[4] += 8;
  return 1;
}

/* fase 1: procura um handler que trate. 1 = continuar com orig */
static int seh_dispatch(struct exc_record* rec, uint8_t* orig) {
  uint8_t ctx[CTX_SIZE] __attribute__((aligned(16)));
  struct dispatcher_ctx d;
  int n;
  memcpy(ctx, orig, CTX_SIZE);
  memset(&d, 0, sizeof(d));
  d.ctx = ctx;
  for (n = 0; n < 1000; n++) {
    uint64_t prev = creg(ctx)[4];
    if (!seh_step(UNW_EHANDLER, &d, ctx) || !d.frame) break;
    if (d.handler) {
      int r = (int)wine_seh_call(d.handler, (uintptr_t)rec, d.frame, (uintptr_t)orig, (uintptr_t)&d, orig);
      if (r == 0) { /* ExceptionContinueExecution */
        if (rec->flags & EH_NONCONTINUABLE) {
          wlogx("SEH: handler mandou continuar excecao nao continuavel, codigo ", rec->code);
          return 0;
        }
        return 1;
      }
      /* 1 continuar a busca; 2 aninhada; 3 colidida: segue para cima */
    }
    if (creg(ctx)[4] <= prev) break; /* sem progresso */
  }
  return 0;
}

static __attribute__((noreturn)) void restore_ctx(uint8_t* ctx, struct exc_record* rec) {
  if (rec && rec->code == 0x80000029u && rec->nparams >= 1 && rec->info[0]) {
    /* STATUS_UNWIND_CONSOLIDATE: a callback roda nesta pilha (abaixo do alvo)
     * e devolve onde continuar; o unwind por dentro dela volta ao alvo */
    CRIP(ctx) = wine_seh_call((void*)rec->info[0], (uintptr_t)rec, 0, 0, 0, ctx);
  } else if (rec && rec->code == 0x80000026u && rec->nparams >= 1 && rec->info[0]) {
    /* STATUS_LONGJUMP: _JUMP_BUFFER x64 */
    const uint64_t* j = (const uint64_t*)rec->info[0];
    uint64_t* g = creg(ctx);
    g[3] = j[1];
    g[4] = j[2];
    g[5] = j[3];
    g[6] = j[4];
    g[7] = j[5];
    g[12] = j[6];
    g[13] = j[7];
    g[14] = j[8];
    g[15] = j[9];
    CRIP(ctx) = j[10];
    memcpy(ctx + CTX_XMM0 + 6 * 16, (const uint8_t*)j + 96, 160);
  }
  wine_ctx_resume(ctx);
}

static void exc_fatal(const struct exc_record* rec, const uint8_t* ctx);

/* RtlUnwindEx; cap = contexto de quem chamou (pego na entrada em asm) */
__attribute__((noreturn, used)) void wine_unwind_impl(uint64_t end_frame, uint64_t target_ip, struct exc_record* rec,
                                                      uint64_t retval, uint8_t* context, const uint8_t* cap) {
  uint8_t newc[CTX_SIZE] __attribute__((aligned(16)));
  uint8_t own[CTX_SIZE] __attribute__((aligned(16)));
  struct exc_record local;
  struct dispatcher_ctx d;
  int n;
  if (!context) context = own;
  /* No CONTEXT de quem chamou, so ate o fim do FltSave (como o
   * RtlCaptureContext e o RtlpCopyContext do Windows): o Free Pascal reserva
   * 0x478 bytes para ele no _FPC_local_unwind (exit de dentro de um
   * try..finally), e os 0x4D0 inteiros apagavam o endereco de retorno. */
  memcpy(context, cap, CTX_UNW);
  memcpy(newc, cap, CTX_SIZE);
  if (!rec) {
    memset(&local, 0, sizeof(local));
    local.code = 0xC0000027u; /* STATUS_UNWIND */
    local.address = (void*)(uintptr_t)CRIP(context);
    rec = &local;
  }
  rec->flags |= EH_UNWINDING | (end_frame ? 0 : EH_EXIT_UNWIND);
  memset(&d, 0, sizeof(d));
  d.target_ip = target_ip;
  d.ctx = context;
  if (wine_debug >= 3) {
    wlogx("RtlUnwindEx: quadro alvo ", end_frame);
    wlogx("  ip alvo ", target_ip);
    wlogx("  rip de quem chamou ", CRIP(newc));
    wlogx("  rsp de quem chamou ", creg(newc)[4]);
  }
  for (n = 0; n < 1000; n++) {
    if (wine_debug >= 3) {
      wlogx("RtlUnwindEx: passo em ", CRIP(newc));
      wlogx("  rsp ", creg(newc)[4]);
    }
    if (!seh_step(UNW_UHANDLER, &d, newc)) {
      wlogx("RtlUnwindEx: nao deu para desempilhar em ", d.control_pc);
      wlogx("  quadro alvo ", end_frame);
      exc_fatal(rec, context);
    }
    if (!d.frame) break;
    if (end_frame && d.frame > end_frame) {
      wlogx("RtlUnwindEx: passou do quadro alvo ", end_frame);
      exc_fatal(rec, context);
    }
    if (d.handler) {
      if (d.frame == end_frame) rec->flags |= EH_TARGET_UNWIND;
      wine_seh_call(d.handler, (uintptr_t)rec, d.frame, (uintptr_t)context, (uintptr_t)&d, context);
      rec->flags &= ~EH_COLLIDED_UNWIND;
    }
    if (d.frame == end_frame) break;
    memcpy(context, newc, CTX_UNW);
  }
  creg(context)[0] = retval;
  CRIP(context) = target_ip;
  restore_ctx(context, rec);
}

int wmem_readable(const void* p, size_t n); /* vm.c */
/* excecao C++ cujo objeto leva E_NOTIMPL (0x80004001) nas primeiras palavras:
 * sai na serial mesmo depois das 6 primeiras (o repoman do Office lanca
 * dezenas antes da que interessa, 14/12/2026) */
static int cxx_has_notimpl(const struct exc_record* rec) {
  const uint32_t* o = (const uint32_t*)(uintptr_t)rec->info[1];
  int k;
  if (!o || !wmem_readable(o, 64)) return 0;
  for (k = 0; k < 16; k++)
    if (o[k] == 0x80004001u) return 1;
  return 0;
}
/* 1 = algum handler mandou continuar (o contexto pode ter mudado). */
static int exc_dispatch(struct exc_record* rec, uint8_t* ctx) {
  struct wproc* p = wp();
  struct exc_pointers ep;
  int i, cont = 0;
  ep.rec = rec;
  ep.ctx = ctx;
  if (wine_debug >= 3) {
    wlogx("excecao (primeira chance), codigo ", rec->code);
    wlogx("  rip ", *(const uint64_t*)(ctx + CTX_RIP));
    wlogx("  rsp ", *(const uint64_t*)(ctx + CTX_RSP));
  }
  /* acesso invalido dentro de um modulo (nao no codigo do JIT, onde o .NET faz
   * de proposito para o NullReferenceException): os 4 primeiros de cada
   * processo, antes de qualquer handler. O coreclr relanca os de codigo
   * nativo como "internal error" e o lugar original se perdia. */
  if (rec->code == 0xE06D7363u && rec->nparams >= 4 &&
      (p->cxx_reports < 6 || (p->cxx_reports < 12 && cxx_has_notimpl(rec)))) {
    /* excecao C++: o nome do primeiro tipo do ThrowInfo e o comeco do objeto */
    struct wmod* m = pe_from_addr((uint64_t)(uintptr_t)rec->address);
    const uint8_t* base = (const uint8_t*)(uintptr_t)rec->info[3];
    const uint32_t* ti = (const uint32_t*)(uintptr_t)rec->info[2];
    p->cxx_reports++;
    wlog("excecao C++ lancada em ", m ? m->name : "?");
    if (m) wlogx("  rva ", (uint64_t)(uintptr_t)rec->address - (uint64_t)(uintptr_t)m->base);
    if (base && ti && ti[3]) {
      const uint32_t* cta = (const uint32_t*)(base + ti[3]);
      if (cta[0]) {
        const uint32_t* ct = (const uint32_t*)(base + cta[1]);
        wlog("  tipo ", (const char*)(base + ct[1] + 16));
      }
    }
    if (rec->info[1]) {
      const uint64_t* o = (const uint64_t*)(uintptr_t)rec->info[1];
      int k;
      for (k = 0; k < 6; k++) wlogx("  obj ", o[k]);
      { /* texto UTF-16 dentro do objeto (OException do Office guarda a
         * mensagem nele; 6 palavras cortavam "Failed to retrieve pro...") */
        const uint16_t* w = (const uint16_t*)o;
        char txt[132];
        int n = 0, run = 0;
        for (k = 0; k < 128 && n < 130; k++) {
          uint16_t c = w[k];
          if (c >= 32 && c < 127) {
            txt[n++] = (char)c;
            run++;
          } else if (run && n && txt[n - 1] != '|') {
            txt[n++] = '|';
            run = 0;
          }
        }
        txt[n] = 0;
        if (n > 8) wlog("  texto ", txt);
      }
    }
    { /* quem lancou: enderecos de modulos na pilha (posicao em palavras) */
      const uint64_t* sp = (const uint64_t*)(uintptr_t)*(const uint64_t*)(ctx + CTX_RSP);
      uint64_t top = *(uint64_t*)(wteb() + TEB_STACKBASE);
      int k, shown = 0;
      for (k = 0; k < 400 && shown < 10 && (uint64_t)(uintptr_t)(sp + k) < top; k++) {
        struct wmod* mm = pe_from_addr(sp[k]);
        if (!mm || mm->builtin) continue;
        wlog("  pilha: ", mm->name);
        wlogx("    rva ", sp[k] - (uint64_t)(uintptr_t)mm->base);
        shown++;
      }
    }
  }
  if (rec->code == 0xC0000005u && p->fc_reports < 4 && pe_from_addr(*(const uint64_t*)(ctx + CTX_RIP))) {
    p->fc_reports++;
    exc_report("acesso invalido (primeira chance), codigo ", rec, ctx);
  } else if (rec->code == 0xC0000005u && p->fc_reports < 2 && rec->nparams >= 2 && rec->info[1] < 0x10000) {
    /* no codigo do JIT, perto de zero: o valor que virou ponteiro */
    static const int regs[] = {0x78, 0x80, 0x88, 0x90, 0x98, 0xA0, 0xA8, 0xB0, 0xB8, 0xC0, 0xC8, 0xD0};
    static const char* const nm[] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11"};
    const uint8_t* ip = (const uint8_t*)(uintptr_t)*(const uint64_t*)(ctx + CTX_RIP);
    int k;
    p->fc_reports++;
    wlogx("acesso invalido no codigo do JIT (primeira chance), endereco ", rec->info[1]);
    wlogx("  rip ", (uint64_t)(uintptr_t)ip);
    for (k = 0; k < 12; k++) wlogx(nm[k], *(const uint64_t*)(ctx + regs[k]));
    { /* o codigo que falhou esta mapeado (acabou de rodar) */
      uint64_t b0, b1;
      const uint64_t* sp = (const uint64_t*)(uintptr_t)*(const uint64_t*)(ctx + CTX_RSP);
      memcpy(&b0, ip - 8, 8);
      memcpy(&b1, ip, 8);
      wlogx("  bytes antes ", b0);
      wlogx("  bytes em rip ", b1);
      for (k = 0; k < 64; k++) {
        struct wmod* m = pe_from_addr(sp[k]);
        if (m && !m->builtin) {
          wlog("  pilha: ", m->name);
          wlogx("    rva ", sp[k] - (uint64_t)(uintptr_t)m->base);
        }
      }
    }
  }
  for (i = 0; i < WVEH_MAX && !cont; i++)
    if (p->veh[i] && ((veh_fn)p->veh[i])(&ep) == -1) cont = 1;
  if (!cont && seh_dispatch(rec, ctx)) cont = 1;
  if (cont && wine_debug >= 2) { /* tratada pelo VEH do programa: so o codigo e onde */
    static int n;
    if (n++ < 20) {
      wlogx("excecao tratada pelo programa (VEH), codigo ", rec->code);
      wlogx("  rip ", *(const uint64_t*)(ctx + CTX_RIP));
    }
  }
  if (!cont && p->unhandled_filter) {
    /* o filtro do programa (crashpad) costuma encerrar o processo sem dizer
     * o que houve: com WINEDEBUG=2 o registro sai antes */
    if (wine_debug >= 2 || p->unh_reports < 3) { /* sem WINEDEBUG: as 3 primeiras */
      p->unh_reports++;
      exc_report("excecao para o filtro do programa, codigo ", rec, ctx);
    }
    if (((veh_fn)p->unhandled_filter)(&ep) == -1) cont = 1;
  }
  /* O Windows chama os "continue handlers" nos dois casos. */
  for (i = 0; i < WVEH_MAX; i++)
    if (p->vch[i] && ((veh_fn)p->vch[i])(&ep) == -1) {
      cont = 1;
      break;
    }
  return cont;
}

static void exc_fatal(const struct exc_record* rec, const uint8_t* ctx) {
  /* obj.c: falha no WINE.DLL com a trava; o wexit a pede de novo */
  wlock_drop_mine("excecao fatal com a trava global na mao; solta. tid ");
  exc_report("excecao nao tratada, codigo ", rec, ctx);
  {
    /* rip fora de qualquer modulo (retorno para lixo, pilha pisada): as
     * palavras em volta do rsp mostram o que pisou e quem chamou */
    uint64_t rip = *(const uint64_t*)(ctx + CTX_RIP), rsp = *(const uint64_t*)(ctx + CTX_RSP);
    if (!pe_from_addr(rip) && rsp > 0x200 && wmem_readable((const void*)(uintptr_t)(rsp - 0x180), 0x380)) {
      int o;
      wlogx("pilha em volta do rsp, desde ", rsp - 0x180);
      for (o = -0x180; o < 0x200; o += 8) {
        uint64_t v = *(const uint64_t*)(uintptr_t)(rsp + (int64_t)o);
        struct wmod* m = pe_from_addr(v);
        if (m && m->base) {
          wlogx("  quadro ", (uint64_t)(int64_t)o);
          wlog("    modulo ", m->name);
          wlogx("    +", v - (uint64_t)(uintptr_t)m->base);
        } else
          wlogx(o < 0 ? "  - " : "  + ", v);
      }
    }
  }
  k_puts("wine: excecao do Windows nao tratada (detalhes na serial)\n");
  wterminate((int)rec->code);
}

void wine_fault_dispatch(const uint64_t* fr, uint64_t cr2, uint8_t* ctx) {
  struct exc_record rec;
  uint64_t* g = (uint64_t*)(ctx + CTX_RAX);
  uint64_t r12_15[4];
  memcpy(r12_15, ctx + 0xD8, sizeof(r12_15));
  memset(ctx, 0, CTX_FLTSAVE);
  memcpy(ctx + 0xD8, r12_15, sizeof(r12_15));
  memset(&rec, 0, sizeof(rec));
  *(DWORD*)(ctx + CTX_FLAGS) = CTX_ALL;
  *(DWORD*)(ctx + CTX_MXCSR) = *(DWORD*)(ctx + CTX_FLTSAVE + 0x18);
  *(uint16_t*)(ctx + CTX_SEGCS) = (uint16_t)fr[F_CS];
  *(uint16_t*)(ctx + CTX_SEGSS) = (uint16_t)fr[F_SS];
  *(DWORD*)(ctx + CTX_EFLAGS) = (DWORD)fr[F_RFLAGS];
  g[0] = fr[F_RAX];
  g[1] = fr[F_RCX];
  g[2] = fr[F_RDX];
  g[3] = fr[F_RBX];
  g[4] = fr[F_RSP];
  g[5] = fr[F_RBP];
  g[6] = fr[F_RSI];
  g[7] = fr[F_RDI];
  g[8] = fr[F_R8];
  g[9] = fr[F_R9];
  g[10] = fr[F_R10];
  g[11] = fr[F_R11];
  *(uint64_t*)(ctx + CTX_RIP) = fr[F_RIP];

  rec.address = (void*)(uintptr_t)fr[F_RIP];
  switch (fr[F_VEC]) {
    case 0: rec.code = 0xC0000094; break;          /* INT_DIVIDE_BY_ZERO */
    case 3:                                        /* int3: BREAKPOINT (o CHECK do Chromium) */
      rec.code = 0x80000003;
      rec.address = (void*)(uintptr_t)(fr[F_RIP] - 1);
      *(uint64_t*)(ctx + CTX_RIP) = fr[F_RIP] - 1;
      rec.nparams = 1;
      break;
    case 6: rec.code = 0xC000001D; break;          /* ILLEGAL_INSTRUCTION */
    case 14:
      rec.code = 0xC0000005;                       /* ACCESS_VIOLATION */
      rec.nparams = 2;
      rec.info[0] = (fr[F_ERR] & 0x10) ? 8 : ((fr[F_ERR] & 2) ? 1 : 0);
      rec.info[1] = cr2;
      break;
    case 13:
      rec.code = 0xC0000005;
      rec.nparams = 2;
      rec.info[0] = 0;
      rec.info[1] = ~(uintptr_t)0;
      break;
    case 17: rec.code = 0x80000002; break;         /* DATATYPE_MISALIGNMENT */
    default: rec.code = 0xC0000090; break;         /* FLT_INVALID_OPERATION */
  }
  /* Falta da CPU dentro do WINE.DLL com a trava global na mao (ex.: memcpy
   * para a memoria de um processo que ja acabou): os handlers e o filtro do
   * programa (crashpad) chamam a API do WINE, que pede a trava de novo; ela
   * nao e reentrante e a thread esperava por ela mesma, parando todos os EXEs
   * do Windows (Claude Desktop, 01/12/2026). A funcao que falhou nao vai
   * terminar normalmente: solta antes de chamar o programa. */
  {
    int dropped = wlock_drop_mine("falta da CPU com a trava global na mao; solta antes dos handlers. tid ");
    if (!exc_dispatch(&rec, ctx)) exc_fatal(&rec, ctx);
    /* um handler mandou repetir a mesma instrucao: a funcao do WINE.DLL
     * segue de onde estava e vai soltar a trava, entao ela volta a ser dela */
    if (dropped && *(const uint64_t*)(ctx + CTX_RIP) == fr[F_RIP]) wlock();
  }
  /* volta para a entrada em asm, que retoma ctx */
}

/* Entrada: [rsp] = 0 (retorno falso), rsp = 8 mod 16. */
__asm__(
    ".text\n"
    ".globl wine_fault_entry\n"
    ".type wine_fault_entry,@function\n"
    "wine_fault_entry:\n"
    "  subq $1248, %rsp\n"
    "  andq $-16, %rsp\n"
    "  fxsave64 0x100(%rsp)\n"
    "  movq %r12, 0xD8(%rsp)\n"
    "  movq %r13, 0xE0(%rsp)\n"
    "  movq %r14, 0xE8(%rsp)\n"
    "  movq %r15, 0xF0(%rsp)\n"
    "  movq %rsp, %rdx\n"
    "  movq %rsp, %rbx\n"
    "  movabsq $wine_fault_dispatch, %rax\n"
    "  callq *%rax\n"
    "  movq %rbx, %rdi\n"
    /* void wine_ctx_resume(const CONTEXT* rdi): retoma o contexto com iretq */
    ".globl wine_ctx_resume\n"
    ".type wine_ctx_resume,@function\n"
    "wine_ctx_resume:\n"
    "  movq %rdi, %rax\n"
    "  cli\n"
    "  fxrstor64 0x100(%rax)\n"
    "  movl %ss, %ecx\n"
    "  pushq %rcx\n"
    "  pushq 0x98(%rax)\n"
    "  movl 0x44(%rax), %ecx\n"
    "  orl $0x200, %ecx\n"
    "  pushq %rcx\n"
    "  movl %cs, %ecx\n"
    "  pushq %rcx\n"
    "  pushq 0xF8(%rax)\n"
    "  movq 0xB8(%rax), %r8\n"
    "  movq 0xC0(%rax), %r9\n"
    "  movq 0xC8(%rax), %r10\n"
    "  movq 0xD0(%rax), %r11\n"
    "  movq 0xD8(%rax), %r12\n"
    "  movq 0xE0(%rax), %r13\n"
    "  movq 0xE8(%rax), %r14\n"
    "  movq 0xF0(%rax), %r15\n"
    "  movq 0xB0(%rax), %rdi\n"
    "  movq 0xA8(%rax), %rsi\n"
    "  movq 0xA0(%rax), %rbp\n"
    "  movq 0x90(%rax), %rbx\n"
    "  movq 0x88(%rax), %rdx\n"
    "  movq 0x80(%rax), %rcx\n"
    "  movq 0x78(%rax), %rax\n"
    "  iretq\n"
    ".size wine_fault_entry, .-wine_fault_entry\n"
    /* void WINAPI RtlCaptureContext(CONTEXT* rcx): contexto de quem chamou */
    ".globl wine_RtlCaptureContext\n"
    ".type wine_RtlCaptureContext,@function\n"
    "wine_RtlCaptureContext:\n"
    "  pushfq\n"
    "  movq %rax, 0x78(%rcx)\n"
    "  movq %rcx, 0x80(%rcx)\n"
    "  movq %rdx, 0x88(%rcx)\n"
    "  movq %rbx, 0x90(%rcx)\n"
    "  leaq 16(%rsp), %rax\n"
    "  movq %rax, 0x98(%rcx)\n"
    "  movq %rbp, 0xA0(%rcx)\n"
    "  movq %rsi, 0xA8(%rcx)\n"
    "  movq %rdi, 0xB0(%rcx)\n"
    "  movq %r8, 0xB8(%rcx)\n"
    "  movq %r9, 0xC0(%rcx)\n"
    "  movq %r10, 0xC8(%rcx)\n"
    "  movq %r11, 0xD0(%rcx)\n"
    "  movq %r12, 0xD8(%rcx)\n"
    "  movq %r13, 0xE0(%rcx)\n"
    "  movq %r14, 0xE8(%rcx)\n"
    "  movq %r15, 0xF0(%rcx)\n"
    "  movq 8(%rsp), %rax\n"
    "  movq %rax, 0xF8(%rcx)\n"
    "  movq (%rsp), %rax\n"
    "  movl %eax, 0x44(%rcx)\n"
    "  movl $0x10000B, 0x30(%rcx)\n"
    "  movw %cs, 0x38(%rcx)\n"
    "  movw %ss, 0x42(%rcx)\n"
    "  fxsave64 0x100(%rcx)\n"
    "  stmxcsr 0x34(%rcx)\n"
    "  movq 0x78(%rcx), %rax\n"
    "  popfq\n"
    "  ret\n"
    ".size wine_RtlCaptureContext, .-wine_RtlCaptureContext\n");

void WINAPI wine_RtlCaptureContext(uint8_t* ctx);

void exc_arm(void) {
  struct wproc* p = wp();
  if (p->fault_armed) return;
  if (k_fault_entry((void*)wine_fault_entry) == 0) p->fault_armed = 1;
  else wlog("k_fault_entry falhou: faltas da CPU nao viram excecoes", 0);
}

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
static WINAPI long UnhandledExceptionFilter(void* e) {
  (void)e;
  return 1; /* EXCEPTION_EXECUTE_HANDLER */
}

/* RaiseException, RtlUnwindEx e RtlUnwind entram em asm e guardam o
 * CONTEXT de quem chamou (rip = retorno, rsp = depois dele, registros como
 * estavam): o desempilhamento comeca no programa, que tem .pdata. */
#define WCAP                                                                                   \
  "  subq $1240, %rsp\n"                                                                       \
  "  movq %rax, 0x78(%rsp)\n  movq %rcx, 0x80(%rsp)\n  movq %rdx, 0x88(%rsp)\n"                \
  "  movq %rbx, 0x90(%rsp)\n  leaq 1248(%rsp), %rax\n  movq %rax, 0x98(%rsp)\n"                \
  "  movq %rbp, 0xA0(%rsp)\n  movq %rsi, 0xA8(%rsp)\n  movq %rdi, 0xB0(%rsp)\n"                \
  "  movq %r8, 0xB8(%rsp)\n  movq %r9, 0xC0(%rsp)\n  movq %r10, 0xC8(%rsp)\n"                  \
  "  movq %r11, 0xD0(%rsp)\n  movq %r12, 0xD8(%rsp)\n  movq %r13, 0xE0(%rsp)\n"                \
  "  movq %r14, 0xE8(%rsp)\n  movq %r15, 0xF0(%rsp)\n  movq 1240(%rsp), %rax\n"                \
  "  movq %rax, 0xF8(%rsp)\n  pushfq\n  popq %rax\n  movl %eax, 0x44(%rsp)\n"                  \
  "  movl $0x10000B, 0x30(%rsp)\n  movw %cs, 0x38(%rsp)\n  movw %ss, 0x42(%rsp)\n"             \
  "  fxsave64 0x100(%rsp)\n  stmxcsr 0x34(%rsp)\n"
__asm__(
    ".text\n"
    ".globl wine_RaiseException\n"
    ".type wine_RaiseException,@function\n"
    "wine_RaiseException:\n" WCAP
    "  movq %rcx, %rdi\n"
    "  movq %rdx, %rsi\n"
    "  movq %r8, %rdx\n"
    "  movq %r9, %rcx\n"
    "  movq %rsp, %r8\n"
    "  movabsq $wine_raise_impl, %rax\n"
    "  callq *%rax\n"
    "  ud2\n"
    ".size wine_RaiseException, .-wine_RaiseException\n"
    /* RtlUnwindEx(frame, ip, rec, retval, [rsp+40] context, [rsp+48] tabela) */
    ".globl wine_RtlUnwindEx\n"
    ".type wine_RtlUnwindEx,@function\n"
    "wine_RtlUnwindEx:\n" WCAP
    "  movq 1280(%rsp), %r8\n"
    "  jmp 1f\n"
    /* RtlUnwind(frame, ip, rec, retval): sem CONTEXT de saida */
    ".globl wine_RtlUnwind\n"
    "wine_RtlUnwind:\n" WCAP
    "  xorl %r8d, %r8d\n"
    "1:\n"
    "  movq %rcx, %rdi\n"
    "  movq %rdx, %rsi\n"
    "  movq 0xB8(%rsp), %rdx\n" /* rec = r8 de entrada */
    "  movq %r9, %rcx\n"
    "  movq %rsp, %r9\n"
    "  movabsq $wine_unwind_impl, %rax\n"
    "  callq *%rax\n"
    "  ud2\n"
    ".size wine_RtlUnwindEx, .-wine_RtlUnwindEx\n");
void WINAPI wine_RaiseException(DWORD code, DWORD fl, DWORD n, const uintptr_t* args);
void WINAPI wine_RtlUnwindEx(void* a, void* b, void* c, void* d, void* e, void* f);
void WINAPI wine_RtlUnwind(void* a, void* b, void* c, void* d);

__attribute__((noreturn, used)) void wine_raise_impl(DWORD code, DWORD fl, DWORD n, const uintptr_t* args,
                                                     uint8_t* ctx) {
  struct exc_record rec;
  DWORD i;
  uint64_t ret = CRIP(ctx);
  memset(&rec, 0, sizeof(rec));
  rec.code = code;
  rec.flags = fl & EH_NONCONTINUABLE;
  rec.address = (void*)(uintptr_t)ret;
  if (n > 15) n = 15;
  rec.nparams = args ? n : 0;
  for (i = 0; i < rec.nparams; i++) rec.info[i] = args[i];
  /* Como no Windows: o CONTEXT esta DENTRO do RaiseException (o retorno
   * ainda na pilha) e so o ExceptionAddress e o chamador. O coreclr olha o
   * IP do CONTEXT: no coreclr.dll e "acesso invalido no runtime" e ele
   * encerrava ("internal error") em vez de lancar o NullReferenceException
   * que ele mesmo relancou (WhatsApp). seh_step desempilha este quadro. */
  creg(ctx)[4] -= 8;
  CRIP(ctx) = RAISE_IP;
  if (!exc_dispatch(&rec, ctx)) exc_fatal(&rec, ctx);
  if (CRIP(ctx) == RAISE_IP) { /* ninguem mudou: volta ao chamador */
    CRIP(ctx) = *(const uint64_t*)(uintptr_t)creg(ctx)[4];
    creg(ctx)[4] += 8;
  }
  wine_ctx_resume(ctx); /* volta ao chamador (ou onde o handler mandou) */
}
static WINAPI void RaiseFailFastException(struct exc_record* rec, uint8_t* ctx, DWORD fl) {
  (void)ctx;
  (void)fl;
  wlogx("RaiseFailFastException, codigo ", rec ? rec->code : 0);
  { /* onde: o WIL (Windows App SDK) aborta assim e so o chamador diz o motivo */
    uint64_t who[2];
    int i, shown = 0;
    volatile uintptr_t here = 0;
    const uintptr_t* sp = (const uintptr_t*)&here;
    uint64_t top = *(uintptr_t*)(wteb() + TEB_STACKBASE);
    who[0] = (uint64_t)(uintptr_t)__builtin_return_address(0);
    who[1] = rec ? (uint64_t)(uintptr_t)rec->address : 0;
    for (i = 0; i < 2; i++) {
      struct wmod* m = who[i] ? pe_from_addr(who[i]) : 0;
      wlog(i ? "  endereco no modulo " : "  chamado de ", m ? m->name : "?");
      wlogx("    rva ", m ? who[i] - (uint64_t)(uintptr_t)m->base : who[i]);
    }
    for (i = 0; rec && i < (int)rec->nparams && i < 4; i++) wlogx("  param ", rec->info[i]);
    { /* PROVISORIO: contexto do dispatcher do CoreMessagingXP nesta thread */
      struct wmod* cm = who[0] ? pe_from_addr(who[0]) : 0;
      if (cm && cm->base && wstreq(cm->name, "coremessagingxp.dll")) {
        uint32_t idx = *(const uint32_t*)(cm->base + 0x120ad0);
        const uint8_t* c = idx < TLS_SLOTS ? (const uint8_t*)((void**)(wteb() + TEB_TLSSLOTS))[idx] : 0;
        wlogx("  flag 122601 ", cm->base[0x122601]);
        wlogx("  flag 122530 ", cm->base[0x122530]);
        wlogx("  ctx ", (uint64_t)(uintptr_t)c);
        if (c) {
          int k;
          for (k = 0; k < 0x70; k += 8) wlogx("    ctx+ ", ((uint64_t)k << 48) | (*(const uint64_t*)(c + k) & 0xFFFFFFFFFFFFull));
        }
      }
    }
    for (i = 0; i < 4096 && shown < 48 && (uint64_t)(uintptr_t)(sp + i) < top; i++) {
      struct wmod* m = pe_from_addr(sp[i]);
      if (!m || m->builtin) continue;
      wlog("  pilha: ", m->name);
      wlogx("    rva ", sp[i] - (uint64_t)(uintptr_t)m->base);
      wlogx("    posicao ", (uint64_t)i);
      shown++;
    }
    { /* as palavras cruas perto do topo: o chamador pode nao estar num modulo PE */
      extern const void* wine_driver(void);
      uint64_t wd = (uint64_t)(uintptr_t)wine_driver;
      for (i = 0x1e; i < 0x200 && (uint64_t)(uintptr_t)(sp + i) < top; i++) {
        struct wmod* m = pe_from_addr(sp[i]);
        if (m && !m->builtin) continue; /* ja listado */
        if (sp[i] > wd - 0x10000 && sp[i] < wd + 0x300000) {
          wlogx("  WINE.DLL wine_driver+ ", sp[i] - wd);
          wlogx("    posicao ", (uint64_t)i);
        }
      }
    }
  }
  k_puts("wine: o programa abortou (fail fast)\n");
  wterminate(rec ? (int)rec->code : (int)0xC0000409);
}
static WINAPI __attribute__((noreturn)) void RtlRestoreContext(uint8_t* ctx, struct exc_record* rec) {
  restore_ctx(ctx, rec);
}
static WINAPI long NtContinue(uint8_t* ctx, BOOL alert) {
  (void)alert;
  wine_ctx_resume(ctx);
}

/* .pdata: RUNTIME_FUNCTION {begin, end, unwind} em ordem de endereco. */
static WINAPI void* RtlLookupFunctionEntry(uint64_t pc, uint64_t* base, void* hist) {
  struct wmod* m = pe_from_addr(pc);
  const uint32_t* t;
  uint32_t rva, lo = 0, hi;
  (void)hist;
  if (!m) return (void*)dynft_lookup(pc, base);
  if (!m->pdata_rva) return 0;
  if (base) *base = (uint64_t)(uintptr_t)m->base;
  rva = (uint32_t)(pc - (uint64_t)(uintptr_t)m->base);
  t = (const uint32_t*)(m->base + m->pdata_rva);
  hi = m->pdata_size / 12;
  while (lo < hi) {
    uint32_t mid = (lo + hi) / 2;
    if (rva < t[mid * 3]) hi = mid;
    else if (rva >= t[mid * 3 + 1]) lo = mid + 1;
    else return (void*)&t[mid * 3];
  }
  return 0;
}
static WINAPI void* RtlVirtualUnwind(DWORD t, uint64_t b, uint64_t pc, void* f, void* c, void** h,
                                     uint64_t* e, void* p) {
  uint64_t fr = 0;
  int bad;
  void* r;
  (void)p;
  r = vunwind(t, b, pc, (const uint32_t*)f, (uint8_t*)c, h, &fr, &bad);
  if (bad) wlogx("RtlVirtualUnwind: UNWIND_INFO que nao entendi, pc ", pc);
  if (e) *e = fr;
  return r;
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

#define S(n) {#n, (void*)n}
const struct wine_sym exc_syms[] = {
    S(AddVectoredExceptionHandler), S(AddVectoredContinueHandler), S(RemoveVectoredExceptionHandler),
    S(RemoveVectoredContinueHandler), S(SetUnhandledExceptionFilter), S(UnhandledExceptionFilter),
    {"RaiseException", (void*)wine_RaiseException}, S(RaiseFailFastException), S(RtlRestoreContext), S(NtContinue),
    {"RtlCaptureContext", (void*)wine_RtlCaptureContext}, S(RtlLookupFunctionEntry),
    S(RtlVirtualUnwind), {"RtlUnwindEx", (void*)wine_RtlUnwindEx},
    S(RtlAddFunctionTable), S(RtlInstallFunctionTableCallback), S(RtlDeleteFunctionTable),
    {"RtlUnwind", (void*)wine_RtlUnwind}, S(WerSetFlags), S(WerGetFlags), S(SetErrorMode),
    S(GetErrorMode),
    {0, 0}};
