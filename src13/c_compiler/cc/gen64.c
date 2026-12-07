/* gen64.c - AST -> texto NASM de x86-64 (ABI SysV, LP64), para -m64.
 *
 * O cc escreve o .asm e chama o nasm -f elf64; o ELF64 sai ligavel pelo
 * link64 (SOX2) ou pelo ld, junto com objetos do gcc -m64 (libc x64).
 *
 * Maquina de pilha: inteiro/ponteiro em rax, float/double em xmm0; os
 * operandos esperam em push de 8 bytes (depth conta, para alinhar o rsp em
 * 16 nas chamadas). Tipos de ate 4 bytes valem pelos 32 bits de baixo (eax);
 * os casts estendem para 64 quando preciso.
 *
 * Chamadas: inteiros em rdi, rsi, rdx, rcx, r8, r9; float/double em
 * xmm0..7; struct de ate 16 bytes em registradores pela classe de cada
 * metade (SSE se so tem float/double nela, senao INTEGER); maior vai na
 * pilha. Struct devolvida: ate 16 bytes em rax/rdx/xmm0/xmm1, maior pelo
 * ponteiro escondido em rdi. Funcao com "..." guarda rdi..r9 e xmm0..7 numa
 * area de 176 bytes; o __va_start (stdarg.h) monta o va_list sobre ela.
 *
 * Nomes do C saem com '$' na frente (no NASM, "$rax" e um simbolo, nao o
 * registrador); os que comecam com '.' (literais, ".L3") ganham "__cc". */
#include "cc.h"

static FILE* out;
static int depth;
static int nlabel;
static Obj* cur_fn;
static int ret_lab;
static int ret_ptr_off;     /* struct > 16: ponteiro escondido (rdi) guardado */
static int va_off;          /* area de 176 bytes das funcoes com ... */
static int va_gp, va_fp, va_stack;

static const char* R64[] = {"rdi", "rsi", "rdx", "rcx", "r8", "r9"};
static const char* R32[] = {"edi", "esi", "edx", "ecx", "r8d", "r9d"};
static const char* R16[] = {"di", "si", "dx", "cx", "r8w", "r9w"};
static const char* R8[] = {"dil", "sil", "dl", "cl", "r8b", "r9b"};

static void gen_expr(Node* n);
static void gen_stmt(Node* n);
static void gen_addr(Node* n);

/* Registradores: indice -> nome por tamanho (1, 2, 4, 8 bytes) e o "h". */
enum { RA, RB, RC, RD, RSI, RDI, R8_, R9_, R10_, R11_, R12_, R13_, R14_, R15_, NREG };
static const char* RN[NREG][4] = {
  {"al", "ax", "eax", "rax"}, {"bl", "bx", "ebx", "rbx"}, {"cl", "cx", "ecx", "rcx"},
  {"dl", "dx", "edx", "rdx"}, {"sil", "si", "esi", "rsi"}, {"dil", "di", "edi", "rdi"},
  {"r8b", "r8w", "r8d", "r8"}, {"r9b", "r9w", "r9d", "r9"}, {"r10b", "r10w", "r10d", "r10"},
  {"r11b", "r11w", "r11d", "r11"}, {"r12b", "r12w", "r12d", "r12"},
  {"r13b", "r13w", "r13d", "r13"}, {"r14b", "r14w", "r14d", "r14"},
  {"r15b", "r15w", "r15d", "r15"}};
static const char* RH[NREG] = {"ah", "bh", "ch", "dh", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
/* callee-saved da SysV que o asm pode usar: o cc guarda e devolve */
static int callee_saved(int r) { return r == RB || r >= R12_; }

static const char* reg_name(int r, int size) {
  int k = size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : 3;
  return RN[r][k];
}

/* nome de registrador (rax, eax, al, r8d, ...) -> indice; -1 se nao e um */
static int reg_index(const char* s) {
  int r, k;
  if (*s == '%') s++;
  for (r = 0; r < NREG; r++)
    for (k = 0; k < 4; k++)
      if (!strcmp(s, RN[r][k])) return r;
  for (r = 0; r < 4; r++)
    if (!strcmp(s, RH[r])) return r;
  return -1;
}


/* As linhas de uma funcao ficam num buffer ate o fim dela, para o peephole
 * (peep) olhar vizinhas antes de gravar; dados e cabecalho vao direto. */
static char** fl;
static int nfl, capfl;
static int buffering;

static void emit_line(const char* s) {
  int n;
  if (!buffering) {
    fputs(s, out);
    fputc('\n', out);
    return;
  }
  if (nfl >= capfl) {
    capfl = capfl ? capfl * 2 : 4096;
    fl = (char**)realloc(fl, sizeof(char*) * (size_t)capfl);
    if (!fl) error("sem memoria");
  }
  n = (int)strlen(s) + 1;
  fl[nfl] = (char*)malloc((size_t)n);
  if (!fl[nfl]) error("sem memoria");
  memcpy(fl[nfl], s, (size_t)n);
  nfl++;
}

static void P(const char* fmt, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  emit_line(buf);
}

static int starts(const char* s, const char* p) { return strncmp(s, p, strlen(p)) == 0; }

/* troca a 1a ocorrencia de "de" por "para" em s (linha nova) */
static char* subst(const char* s, const char* de, const char* para) {
  const char* at = strstr(s, de);
  char* r;
  int a, b, c;
  if (!at) return NULL;
  a = (int)(at - s);
  b = (int)strlen(para);
  c = (int)strlen(at + strlen(de));
  r = (char*)malloc((size_t)(a + b + c + 1));
  if (!r) error("sem memoria");
  memcpy(r, s, (size_t)a);
  memcpy(r + a, para, (size_t)b);
  memcpy(r + a + b, at + strlen(de), (size_t)c + 1);
  return r;
}

/* destino eax/rax (a carga troca o rax inteiro: o endereco antigo some) */
static int loads_rax(const char* b) {
  return starts(b, "  mov eax, ") || starts(b, "  mov rax, ") || starts(b, "  movzx eax, ") ||
         starts(b, "  movsx eax, ") || starts(b, "  movsxd rax, ") || starts(b, "  movsx rax, ");
}

/* Pares vizinhos:
 *  push rax / pop rdi            -> mov rdi, rax   (push rax / pop rax some)
 *  add rax, N / carga de [rax]   -> carga de [rax+N]
 *  mov [M], eax / carga de [M]   -> o valor ja esta no registrador
 *  jmp/jcc .Lk / .Lk:            -> so o rotulo                              */
static void peep(void) {
  int changed = 1;
  while (changed) {
    int i, k = 0;
    changed = 0;
    for (i = 0; i + 1 < nfl; i++) {
      char* a = fl[i];
      char* b = fl[i + 1];
      int n, len;
      if (!a || !b) continue;
      if (!strcmp(a, "  push rax") && !strcmp(b, "  pop rdi")) {
        free(a);
        fl[i] = subst("  pop rdi", "pop rdi", "mov rdi, rax");
        free(b);
        fl[i + 1] = NULL;
        changed = 1;
        continue;
      }
      /* movsxd rax, ... ja deixou o rax estendido */
      if (starts(a, "  movsxd rax, ") && !strcmp(b, "  movsxd rax, eax")) {
        free(b);
        fl[i + 1] = NULL;
        changed = 1;
        continue;
      }
      if (!strcmp(a, "  push rax") && !strcmp(b, "  pop rax")) {
        free(a);
        free(b);
        fl[i] = fl[i + 1] = NULL;
        changed = 1;
        continue;
      }
      if (sscanf(a, "  add rax, %d%n", &n, &len) == 1 && a[len] == 0 && loads_rax(b) &&
          strstr(b, "[rax]") && !strstr(strstr(b, "[rax]") + 5, "rax")) {
        char d[32];
        char* nb;
        sprintf(d, n >= 0 ? "[rax+%d]" : "[rax%d]", n);
        nb = subst(b, "[rax]", d);
        free(a);
        free(b);
        fl[i] = NULL;
        fl[i + 1] = nb;
        changed = 1;
        continue;
      }
      if (starts(a, "  jmp .L") || (starts(a, "  j") && strstr(a, " .L"))) {
        const char* t = strstr(a, " .L") + 1;
        int tl = (int)strlen(t);
        if (!strncmp(b, t, (size_t)tl) && b[tl] == ':' && b[tl + 1] == 0) {
          free(a);
          fl[i] = NULL;
          changed = 1;
          continue;
        }
      }
      /* gravou o registrador em [M] e a proxima le [M]: usa o registrador */
      if (starts(a, "  mov [") && !strstr(a, "rdi]") && !strstr(a, "rax]")) {
        const char* c = strstr(a, "], ");
        if (c) {
          char m[300], r[16];
          int ml = (int)(c + 1 - (a + 6));
          if (ml < 290 && strlen(c + 3) < 15) {
            char* nb = NULL;
            memcpy(m, a + 6, (size_t)ml);
            m[ml] = 0;          /* "[rbp-8]" */
            strcpy(r, c + 3);   /* "eax" */
            if (!strcmp(r, "eax") || !strcmp(r, "rax")) {
              char want[340];
              sprintf(want, "  mov %s, %s", r, m);
              if (!strcmp(b, want)) {
                free(b);
                fl[i + 1] = NULL;
                changed = 1;
                continue;
              }
              if (!strcmp(r, "eax")) {
                sprintf(want, "  movsxd rax, dword %s", m);
                if (!strcmp(b, want)) nb = subst("  movsxd rax, eax", "", "");
              }
            } else if (!strcmp(r, "al")) {
              char w1[340], w2[340];
              sprintf(w1, "  movzx eax, byte %s", m);
              sprintf(w2, "  movsx eax, byte %s", m);
              if (!strcmp(b, w1)) nb = subst("  movzx eax, al", "", "");
              else if (!strcmp(b, w2)) nb = subst("  movsx eax, al", "", "");
            } else if (!strcmp(r, "ax")) {
              char w1[340], w2[340];
              sprintf(w1, "  movzx eax, word %s", m);
              sprintf(w2, "  movsx eax, word %s", m);
              if (!strcmp(b, w1)) nb = subst("  movzx eax, ax", "", "");
              else if (!strcmp(b, w2)) nb = subst("  movsx eax, ax", "", "");
            }
            if (nb) {
              free(b);
              fl[i + 1] = nb;
              changed = 1;
              continue;
            }
          }
        }
      }
    }
    for (i = 0; i < nfl; i++)
      if (fl[i]) fl[k++] = fl[i];
    nfl = k;
  }
}

static void flush_fn(void) {
  int i;
  peep();
  for (i = 0; i < nfl; i++) {
    fputs(fl[i], out);
    fputc('\n', out);
    free(fl[i]);
  }
  nfl = 0;
}

static int new_lab(void) { return ++nlabel; }

/* nome do C -> simbolo do NASM (4 buffers: cabe numa linha com dois) */
static const char* S(const char* name) {
  static char bufs[4][512];
  static int k;
  char* b = bufs[k++ & 3];
  int i = 0;
  const char* p = name;
  b[i++] = '$';
  if (*p == '.') {
    memcpy(b + i, "__cc", 4);
    i += 4;
  }
  for (; *p && i < 500; p++) {
    char c = *p;
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
        c == '.' || c == '$' || c == '@' || c == '?' || c == '#' || c == '~')
      b[i++] = c;
    else
      i += sprintf(b + i, "_%02x", (unsigned char)c);
  }
  b[i] = 0;
  return b;
}

static void no_sse(Node* n) {
  if (opt_no_sse) error_tok(n->tok, "ponto flutuante com -mno-sse");
}

/* ---------- pilha ---------- */
static void push(void) {
  P("  push rax");
  depth++;
}
static void pop(const char* r) {
  P("  pop %s", r);
  depth--;
}
static void pushf(void) {
  P("  sub rsp, 8");
  P("  movsd [rsp], xmm0");
  depth++;
}
static void popf(int r) {
  P("  movsd xmm%d, [rsp]", r);
  P("  add rsp, 8");
  depth--;
}

static int is_wide8(Type* ty) { return ty->size == 8 || ty->kind == TY_PTR; }
static const char* AX(Type* ty) { return is_wide8(ty) ? "rax" : "eax"; }
static const char* DI(Type* ty) { return is_wide8(ty) ? "rdi" : "edi"; }
static int uns(Type* ty) { return ty->is_unsigned || ty->kind == TY_PTR || ty->kind == TY_BOOL; }

/* ---------- load / store ---------- */
static int is_scalar_val(Type* ty) {
  return is_integer(ty) || ty->kind == TY_PTR || is_flonum(ty);
}

/* valor do tipo ty em m ("[rax]", "[rbp-8]", "[rel $x]") -> rax/xmm0 */
static void load_mem(Type* ty, const char* m) {
  switch (ty->kind) {
    case TY_ARRAY: case TY_STRUCT: case TY_UNION: case TY_FUNC: case TY_VOID:
      return;
    case TY_FLOAT:
      P("  movss xmm0, %s", m);
      return;
    case TY_DOUBLE:
      P("  movsd xmm0, %s", m);
      return;
  }
  if (ty->size == 1) P(uns(ty) ? "  movzx eax, byte %s" : "  movsx eax, byte %s", m);
  else if (ty->size == 2) P(uns(ty) ? "  movzx eax, word %s" : "  movsx eax, word %s", m);
  else if (ty->size == 4) P(uns(ty) ? "  mov eax, %s" : "  movsxd rax, dword %s", m);
  else P("  mov rax, %s", m);
}

static void load(Type* ty) { load_mem(ty, "[rax]"); }

/* rax/xmm0 -> m (escalar) */
static void store_mem(Type* ty, const char* m) {
  if (ty->kind == TY_FLOAT) P("  movss %s, xmm0", m);
  else if (ty->kind == TY_DOUBLE) P("  movsd %s, xmm0", m);
  else if (ty->size == 1) P("  mov %s, al", m);
  else if (ty->size == 2) P("  mov %s, ax", m);
  else if (ty->size == 4) P("  mov %s, eax", m);
  else P("  mov %s, rax", m);
}

/* copia size bytes de [rax] para [rdi]; no fim rax = destino */
static void copy_struct(int size) {
  P("  mov rsi, rax");
  P("  mov rax, rdi");
  P("  mov ecx, %d", size);
  P("  rep movsb");
}

/* endereco no topo da pilha, valor em rax/xmm0 */
static void store(Type* ty) {
  pop("rdi");
  if (is_struct(ty)) {
    copy_struct(ty->size);
    return;
  }
  store_mem(ty, "[rdi]");
}

/* flags = valor comparado com zero */
static void cmp_zero(Type* ty) {
  if (ty->kind == TY_FLOAT) {
    P("  xorps xmm1, xmm1");
    P("  ucomiss xmm0, xmm1");
  } else if (ty->kind == TY_DOUBLE) {
    P("  xorpd xmm1, xmm1");
    P("  ucomisd xmm0, xmm1");
  } else if (is_wide8(ty)) {
    P("  test rax, rax");
  } else {
    P("  test eax, eax");
  }
}

/* ---------- conversoes ---------- */
/* inteiro em rax (tipo from) -> rax com 64 bits certos */
static void widen(Type* from) {
  if (is_wide8(from)) return;
  if (from->size == 4) P(uns(from) ? "  mov eax, eax" : "  movsxd rax, eax");
  else if (from->size == 2) P(uns(from) ? "  movzx eax, ax" : "  movsx rax, ax");
  else if (from->size == 1) P(uns(from) ? "  movzx eax, al" : "  movsx rax, al");
}

static void cast_flonum(Type* from, Type* to) {
  int tf = to->kind == TY_FLOAT;
  if (is_flonum(from) && is_flonum(to)) {
    if (from->kind == to->kind) return;
    P(tf ? "  cvtsd2ss xmm0, xmm0" : "  cvtss2sd xmm0, xmm0");
    return;
  }
  if (is_flonum(to)) {
    widen(from);
    if (is_wide8(from) && uns(from)) {
      /* acima de 2^63: metade (guardando o bit de baixo), converte, dobra */
      int big = new_lab(), done = new_lab();
      P("  test rax, rax");
      P("  js .L%d", big);
      P(tf ? "  cvtsi2ss xmm0, rax" : "  cvtsi2sd xmm0, rax");
      P("  jmp .L%d", done);
      P(".L%d:", big);
      P("  mov rdi, rax");
      P("  and eax, 1");
      P("  shr rdi, 1");
      P("  or rdi, rax");
      P(tf ? "  cvtsi2ss xmm0, rdi" : "  cvtsi2sd xmm0, rdi");
      P(tf ? "  addss xmm0, xmm0" : "  addsd xmm0, xmm0");
      P(".L%d:", done);
      return;
    }
    P(tf ? "  cvtsi2ss xmm0, rax" : "  cvtsi2sd xmm0, rax");
    return;
  }
  /* flonum -> inteiro */
  if (from->kind == TY_FLOAT) P("  cvtss2sd xmm0, xmm0");
  if (to->size == 8 && uns(to)) {
    int big = new_lab(), done = new_lab();
    P("  mov rax, 0x43e0000000000000");
    P("  movq xmm1, rax");
    P("  ucomisd xmm0, xmm1");
    P("  jae .L%d", big);
    P("  cvttsd2si rax, xmm0");
    P("  jmp .L%d", done);
    P(".L%d:", big);
    P("  subsd xmm0, xmm1");
    P("  cvttsd2si rax, xmm0");
    P("  btc rax, 63");
    P(".L%d:", done);
    return;
  }
  P("  cvttsd2si rax, xmm0");
  if (to->size == 2) P(uns(to) ? "  movzx eax, ax" : "  movsx eax, ax");
  else if (to->size == 1) P(uns(to) ? "  movzx eax, al" : "  movsx eax, al");
}

static void cast(Type* from, Type* to) {
  if (to->kind == TY_VOID) return;
  if (to->kind == TY_BOOL) {
    cmp_zero(from);
    P("  setne al");
    P("  movzx eax, al");
    return;
  }
  if (!is_scalar(from) || !is_scalar(to)) return; /* array/funcao/struct: endereco */
  if (is_flonum(from) || is_flonum(to)) {
    cast_flonum(from, to);
    return;
  }
  if (is_wide8(to)) {
    widen(from);
    return;
  }
  if (to->size == 4) {
    if (from->size == 2) P(uns(from) ? "  movzx eax, ax" : "  movsx eax, ax");
    else if (from->size == 1) P(uns(from) ? "  movzx eax, al" : "  movsx eax, al");
    return;
  }
  if (to->size == 2) P(uns(to) ? "  movzx eax, ax" : "  movsx eax, ax");
  else if (to->size == 1) P(uns(to) ? "  movzx eax, al" : "  movsx eax, al");
}

/* ---------- locais em registrador ---------- */
/* Local escalar (inteiro/ponteiro) sem endereco tomado mora num dos
 * callee-saved da SysV; o prologo guarda e o epilogo devolve. */
static const int VREGS[] = {RB, R12_, R13_, R14_, R15_};
#define NVREG 5

static int var_reg(Node* n) {
  if (n->kind == ND_VAR && n->var->is_local && n->var->vreg) return n->var->vreg - 1;
  return -1;
}

/* registrador da variavel -> rax, com a mesma extensao de load_mem */
static void load_reg(Type* ty, int r) {
  if (ty->size == 1) P(uns(ty) ? "  movzx eax, %s" : "  movsx eax, %s", reg_name(r, 1));
  else if (ty->size == 2) P(uns(ty) ? "  movzx eax, %s" : "  movsx eax, %s", reg_name(r, 2));
  else if (ty->size == 4) P(uns(ty) ? "  mov eax, %s" : "  movsxd rax, %s", reg_name(r, 4));
  else P("  mov rax, %s", reg_name(r, 8));
}

static void store_reg(Type* ty, int r) {
  P("  mov %s, %s", reg_name(r, ty->size >= 8 ? 8 : ty->size), reg_name(RA, ty->size >= 8 ? 8 : ty->size));
}

/* ---------- enderecos diretos e constantes ---------- */
/* Endereco que cabe num operando: variavel local/global e campos dela
 * (a.b.c). Escreve "[rbp-8]" ou "[rel $x+4]" em buf; 0 se for outra coisa. */
static int mem_of(Node* n, char* buf) {
  int off = 0;
  while (n->kind == ND_MEMBER && is_struct(n->lhs->ty)) {
    off += n->member->offset;
    n = n->lhs;
  }
  if (n->kind != ND_VAR) return 0;
  if (n->var->is_local && n->var->vreg) return 0;
  if (n->var->is_local) sprintf(buf, "[rbp%+d]", n->var->offset + off);
  else if (off) sprintf(buf, "[rel %s%+d]", S(n->var->name), off);
  else sprintf(buf, "[rel %s]", S(n->var->name));
  return 1;
}

/* valor de x lido como o tipo t (trunca/estende como o cast) */
static long long as_type(long long x, Type* t) {
  if (t->kind == TY_BOOL) return x != 0;
  if (t->size >= 8) return x;
  if (t->size == 4) return uns(t) ? (long long)(unsigned)x : (long long)(int)x;
  if (t->size == 2) return uns(t) ? (long long)(unsigned short)x : (long long)(short)x;
  return uns(t) ? (long long)(unsigned char)x : (long long)(signed char)x;
}

static int int_like(Type* t) { return is_integer(t) || t->kind == TY_PTR; }

/* constante inteira, atravessando casts entre inteiros */
static int const_int(Node* n, long long* v) {
  if (n->kind == ND_NUM && int_like(n->ty)) {
    *v = as_type(n->val, n->ty);
    return 1;
  }
  if (n->kind == ND_CAST && int_like(n->ty) && int_like(n->lhs->ty)) {
    long long x;
    if (!const_int(n->lhs, &x)) return 0;
    *v = as_type(x, n->ty);
    return 1;
  }
  /* p++ vira p + 1*tamanho: dobra soma/subtracao/produto de constantes */
  if ((n->kind == ND_MUL || n->kind == ND_ADD || n->kind == ND_SUB) && int_like(n->ty)) {
    long long a, b;
    if (!const_int(n->lhs, &a) || !const_int(n->rhs, &b)) return 0;
    *v = as_type(n->kind == ND_MUL ? (long long)((unsigned long long)a * (unsigned long long)b)
                 : n->kind == ND_ADD ? (long long)((unsigned long long)a + (unsigned long long)b)
                                     : (long long)((unsigned long long)a - (unsigned long long)b),
                 n->ty);
    return 1;
  }
  return 0;
}

/* tira casts que nao mudam bits: inteiro/ponteiro do mesmo tamanho */
static Node* strip_nop(Node* n) {
  while (n->kind == ND_CAST && int_like(n->ty) && int_like(n->lhs->ty) &&
         n->ty->kind != TY_BOOL && n->ty->size == n->lhs->ty->size)
    n = n->lhs;
  return n;
}

/* rhs que entra direto na instrucao: imediato de 32 bits com sinal ou uma
 * variavel inteira do mesmo tamanho da operacao (4 ou 8). */
static int simple_opnd(Node* n, int size, char* buf) {
  long long v;
  char m[320];
  if (const_int(n, &v)) {
    if (size == 8 && (v < -2147483647LL - 1 || v > 2147483647LL)) return 0;
    sprintf(buf, "%d", (int)v);
    return 1;
  }
  n = strip_nop(n);
  if (var_reg(n) >= 0 && n->ty->size == size) {
    strcpy(buf, reg_name(var_reg(n), size));
    return 1;
  }
  if ((n->kind == ND_VAR || n->kind == ND_MEMBER) && int_like(n->ty) && n->ty->size == size &&
      mem_of(n, m)) {
    sprintf(buf, "%s %s", size == 8 ? "qword" : "dword", m);
    return 1;
  }
  return 0;
}

/* calcula n mexendo so no rax (constante, variavel, casts entre inteiros) */
static int rax_only(Node* n) {
  long long v;
  char m[320];
  if (const_int(n, &v)) return 1;
  if (var_reg(n) >= 0) return 1;
  if ((n->kind == ND_VAR || n->kind == ND_MEMBER) && int_like(n->ty) && mem_of(n, m)) return 1;
  if (n->kind == ND_CAST && int_like(n->ty) && int_like(n->lhs->ty)) return rax_only(n->lhs);
  return 0;
}

static int log2_exact(long long v) {
  int k = 0;
  if (v <= 0 || (v & (v - 1))) return -1;
  while ((1LL << k) != v) k++;
  return k;
}

/* ---------- temporarios em registrador ---------- */
/* O valor que esperaria na pilha (push rax) vai para r8..r11 quando o que
 * vem depois nao chama funcao (a chamada usaria e estragaria esses). */
static const char* TR[] = {"r8", "r9", "r10", "r11"};
static int tdepth;

static int has_call(Node* n) {
  Node* x;
  if (!n) return 0;
  if (n->kind == ND_FUNCALL) return 1;
  if (has_call(n->lhs) || has_call(n->rhs) || has_call(n->cond) || has_call(n->then) ||
      has_call(n->els))
    return 1;
  for (x = n->args; x; x = x->next)
    if (has_call(x)) return 1;
  return 0;
}

/* guarda o rax enquanto "depois" e calculado; 1 = registrador, 0 = pilha */
static int save_tmp(Node* depois) {
  if (tdepth < 4 && !has_call(depois)) {
    P("  mov %s, rax", TR[tdepth++]);
    return 1;
  }
  push();
  return 0;
}

/* devolve o valor guardado em reg */
static void restore_tmp(int in_reg, const char* reg) {
  if (in_reg) P("  mov %s, %s", reg, TR[--tdepth]);
  else pop(reg);
}

/* p + i*S (S = 1, 2, 4, 8): base no rax e indice de 64 bits no rdi;
 * escreve "[rax+rdi*S]" em buf. 0 se p nao tem essa forma. */
static int scaled_addr(Node* p, char* buf) {
  Node* add = strip_nop(p);
  Node* off;
  Node* idx;
  long long sc = 1;
  if (add->kind != ND_ADD || add->ty->kind != TY_PTR) return 0;
  off = strip_nop(add->rhs);
  idx = off;
  if (off->kind == ND_MUL && const_int(off->rhs, &sc)) idx = off->lhs;
  if (sc != 1 && sc != 2 && sc != 4 && sc != 8) return 0;
  if (!is_wide8(idx->ty) || !is_wide8(add->lhs->ty)) return 0;
  if (rax_only(add->lhs)) {
    gen_expr(idx);
    P("  mov rdi, rax");
    gen_expr(add->lhs);
    sprintf(buf, "[rax+rdi*%d]", (int)sc);
  } else if (rax_only(idx)) {
    gen_expr(add->lhs);
    P("  mov rdi, rax");
    gen_expr(idx);
    sprintf(buf, "[rdi+rax*%d]", (int)sc);
  } else {
    int t;
    gen_expr(idx);
    t = save_tmp(add->lhs);
    gen_expr(add->lhs);
    restore_tmp(t, "rdi");
    sprintf(buf, "[rax+rdi*%d]", (int)sc);
  }
  return 1;
}

/* ---------- enderecos ---------- */
static void gen_addr(Node* n) {
  char m[320];
  if (var_reg(n) >= 0) error_tok(n->tok, "gen64: endereco de '%s', que esta num registrador", n->var->name);
  if ((n->kind == ND_VAR || n->kind == ND_MEMBER) && mem_of(n, m)) {
    P("  lea rax, %s", m);
    return;
  }
  switch (n->kind) {
    case ND_VAR:
      if (n->var->is_local) P("  lea rax, [rbp%+d]", n->var->offset);
      else P("  lea rax, [rel %s]", S(n->var->name));
      return;
    case ND_DEREF: {
      char b[64];
      if (scaled_addr(n->lhs, b)) {
        P("  lea rax, %s", b);
        return;
      }
      gen_expr(n->lhs);
      return;
    }
    case ND_COMMA:
      gen_expr(n->lhs);
      gen_addr(n->rhs);
      return;
    case ND_MEMBER:
      gen_addr(n->lhs);
      if (n->member->offset) P("  add rax, %d", n->member->offset);
      return;
    case ND_FUNCALL:
    case ND_ASSIGN:
    case ND_COND:
      if (is_struct(n->ty)) {
        gen_expr(n);
        return;
      }
      if (n->kind == ND_ASSIGN) {
        /* C++: (a = b) e um lvalue -- faz a atribuicao e da o endereco do destino */
        gen_expr(n);
        gen_addr(n->lhs);
        return;
      }
      break;
    case ND_CAST:
      if (is_struct(n->ty)) {
        gen_addr(n->lhs);
        return;
      }
      if (n->lhs->ty && n->lhs->ty->size == n->ty->size && is_flonum(n->lhs->ty) == is_flonum(n->ty)) {
        /* cast de mesmo tamanho (enum/int, com e sem sinal): o endereco e o do que esta dentro */
        gen_addr(n->lhs);
        return;
      }
      break;
  }
  error_tok(n->tok, "nao e um lvalue");
}

/* ---------- classificacao SysV de struct ---------- */
/* 1 se tudo que cai em [lo, hi) e float/double (classe SSE) */
static int only_flonum(Type* ty, int lo, int hi, int off) {
  if (is_struct(ty)) {
    Member* m;
    for (m = ty->members; m; m = m->next) {
      if (m->is_method || m->ty->kind == TY_FUNC) continue;
      if (!only_flonum(m->ty, lo, hi, off + m->offset)) return 0;
    }
    return 1;
  }
  if (ty->kind == TY_ARRAY) {
    int i;
    for (i = 0; i < ty->array_len; i++)
      if (!only_flonum(ty->base, lo, hi, off + ty->base->size * i)) return 0;
    return 1;
  }
  return off < lo || hi <= off || is_flonum(ty);
}

/* classes das metades: c[0], c[1]: 0 INTEGER, 1 SSE; devolve quantas metades */
static int classify(Type* ty, int* c) {
  int n = ty->size > 8 ? 2 : 1;
  c[0] = only_flonum(ty, 0, 8, 0);
  c[1] = n > 1 ? only_flonum(ty, 8, 16, 0) : 0;
  if (opt_no_sse) c[0] = c[1] = 0;
  return n;
}

/* carrega 'nb' bytes de [base+off] em reg (64 bits), sem ler alem do fim */
static void load_part(const char* reg, const char* base, int off, int nb) {
  int i;
  if (nb == 8) {
    P("  mov %s, [%s+%d]", reg, base, off);
    return;
  }
  P("  xor %s, %s", reg, reg);
  for (i = nb - 1; i >= 0; i--) {
    P("  shl %s, 8", reg);
    P("  movzx r10d, byte [%s+%d]", base, off + i);
    P("  or %s, r10", reg);
  }
}

/* ---------- chamadas ---------- */
typedef struct {
  Node* arg;
  int mem;      /* vai na pilha */
  int n;        /* metades (struct em registradores) */
  int c[2];
} ArgInfo;

static int stack_words(Type* ty) {
  if (is_struct(ty)) return (ty->size + 7) / 8;
  return 1;
}

/* empilha o valor de arg (ja avaliado em rax/xmm0) */
static void push_value(Type* ty, int words) {
  if (is_struct(ty)) {
    P("  sub rsp, %d", words * 8);
    P("  mov rsi, rax");
    P("  mov rdi, rsp");
    P("  mov ecx, %d", ty->size);
    P("  rep movsb");
    depth += words;
    return;
  }
  if (is_flonum(ty)) pushf();
  else push();
}

static int is_named(Node* fn, const char* name) {
  return fn->kind == ND_VAR && fn->var && fn->var->name && !strcmp(fn->var->name, name);
}

static void gen_va_start(Node* n) {
  if (!cur_fn->ty->is_variadic) error_tok(n->tok, "va_start fora de funcao com '...'");
  gen_expr(n->args);
  P("  mov dword [rax], %d", va_gp * 8);
  P("  mov dword [rax+4], %d", 48 + va_fp * 16);
  P("  lea rdx, [rbp+%d]", 16 + va_stack);
  P("  mov [rax+8], rdx");
  P("  lea rdx, [rbp%+d]", va_off);
  P("  mov [rax+16], rdx");
}

/* Convencao da Microsoft (UEFI): 4 primeiros em rcx, rdx, r8, r9, o resto
 * na pilha depois de 32 bytes de "shadow space"; retorno em rax. So inteiros
 * e ponteiros (o efistub nao passa struct nem float ao firmware). */
static void gen_funcall_ms(Node* n) {
  static const char* MR[] = {"rcx", "rdx", "r8", "r9"};
  Node* args[64];
  int nargs = 0, i, nstack, pad = 0;
  Node* a;
  int direct = n->lhs->kind == ND_VAR && n->lhs->var->ty->kind == TY_FUNC;
  for (a = n->args; a; a = a->next) {
    if (nargs >= 64) error_tok(n->tok, "argumentos demais");
    if (is_flonum(a->ty) || is_struct(a->ty)) error_tok(a->tok, "ms_abi: so inteiro e ponteiro");
    args[nargs++] = a;
  }
  if (is_struct(n->func_ty->base)) error_tok(n->tok, "ms_abi: retorno de struct nao suportado");
  nstack = nargs > 4 ? nargs - 4 : 0;
  if ((depth + nstack) % 2) {
    P("  sub rsp, 8");
    depth++;
    pad = 1;
  }
  for (i = nargs - 1; i >= 0; i--) {
    gen_expr(args[i]);
    push();
  }
  if (!direct) {
    gen_expr(n->lhs);
    P("  mov r11, rax");
  }
  for (i = 0; i < nargs && i < 4; i++) pop(MR[i]);
  P("  sub rsp, 32");
  if (direct) P("  call %s", S(n->lhs->var->name));
  else P("  call r11");
  P("  add rsp, %d", 32 + 8 * (nstack + pad));
  depth -= nstack + pad;
  {
    Type* rt = n->func_ty->base;
    if (rt->kind == TY_BOOL) P("  movzx eax, al");
    else if (is_integer(rt) && rt->size == 1) P(uns(rt) ? "  movzx eax, al" : "  movsx eax, al");
    else if (is_integer(rt) && rt->size == 2) P(uns(rt) ? "  movzx eax, ax" : "  movsx eax, ax");
  }
}

static void gen_funcall(Node* n) {
  ArgInfo ai[256];
  int nargs = 0, i, gp = 0, fp = 0, stack = 0, pad = 0;
  Node* a;
  Type* rt = n->func_ty->base;
  int big_ret = is_struct(rt) && rt->size > 16;
  int direct;
  if (is_named(n->lhs, "__va_start")) {
    gen_va_start(n);
    return;
  }
  if (n->func_ty->is_msabi) {
    gen_funcall_ms(n);
    return;
  }
  if (big_ret) gp = 1;
  for (a = n->args; a; a = a->next) {
    ArgInfo* x;
    Type* ty = a->ty;
    if (nargs >= 256) error_tok(n->tok, "argumentos demais");
    x = &ai[nargs++];
    x->arg = a;
    x->mem = 0;
    x->n = 1;
    x->c[0] = x->c[1] = 0;
    if (is_flonum(ty)) {
      no_sse(a);
      if (fp < 8) fp++;
      else x->mem = 1;
    } else if (is_struct(ty)) {
      int ng = 0, nf = 0, k;
      if (ty->size > 16 || ty->size == 0) {
        x->mem = 1;
      } else {
        x->n = classify(ty, x->c);
        for (k = 0; k < x->n; k++) {
          if (x->c[k]) nf++;
          else ng++;
        }
        if (gp + ng <= 6 && fp + nf <= 8) {
          gp += ng;
          fp += nf;
        } else {
          x->mem = 1;
        }
      }
    } else {
      if (gp < 6) gp++;
      else x->mem = 1;
    }
    if (x->mem) stack += stack_words(ty);
  }
  /* rsp alinhado em 16 no call: conta o que ja esta empilhado + os da pilha */
  if ((depth + stack) % 2) {
    P("  sub rsp, 8");
    depth++;
    pad = 1;
  }
  /* argumentos de pilha, do ultimo para o primeiro */
  for (i = nargs - 1; i >= 0; i--) {
    if (!ai[i].mem) continue;
    gen_expr(ai[i].arg);
    push_value(ai[i].arg->ty, stack_words(ai[i].arg->ty));
  }
  /* argumentos de registrador, idem: o primeiro fica no topo */
  for (i = nargs - 1; i >= 0; i--) {
    Type* ty;
    if (ai[i].mem) continue;
    ty = ai[i].arg->ty;
    gen_expr(ai[i].arg);
    if (is_struct(ty)) push_value(ty, 2);
    else push_value(ty, 1);
  }
  direct = n->lhs->kind == ND_VAR && n->lhs->var->ty->kind == TY_FUNC;
  if (!direct) {
    gen_expr(n->lhs);
    P("  mov r11, rax");
  }
  /* desempilha nos registradores, na ordem */
  gp = big_ret ? 1 : 0;
  fp = 0;
  for (i = 0; i < nargs; i++) {
    Type* ty;
    if (ai[i].mem) continue;
    ty = ai[i].arg->ty;
    if (is_struct(ty)) {
      int k;
      for (k = 0; k < 2; k++) {
        if (k < ai[i].n && ai[i].c[k]) {
          P("  movsd xmm%d, [rsp+%d]", fp++, k * 8);
        } else if (k < ai[i].n) {
          P("  mov %s, [rsp+%d]", R64[gp++], k * 8);
        }
      }
      P("  add rsp, 16");
      depth -= 2;
    } else if (is_flonum(ty)) {
      popf(fp++);
    } else {
      pop(R64[gp++]);
    }
  }
  if (big_ret) P("  lea rdi, [rbp%+d]", n->ret_buf->offset);
  P("  mov eax, %d", fp);
  if (direct) P("  call %s", S(n->lhs->var->name));
  else P("  call r11");
  if (stack + pad) P("  add rsp, %d", (stack + pad) * 8);
  depth -= stack + pad;

  /* o gcc nao estende char/short/_Bool no retorno */
  if (rt->kind == TY_BOOL) P("  movzx eax, al");
  else if (is_integer(rt) && rt->size == 1) P(uns(rt) ? "  movzx eax, al" : "  movsx eax, al");
  else if (is_integer(rt) && rt->size == 2) P(uns(rt) ? "  movzx eax, ax" : "  movsx eax, ax");
  if (is_struct(rt)) {
    int off = n->ret_buf->offset;
    if (!big_ret) {
      int c[2], nh = classify(rt, c), k, gi = 0, fi = 0;
      static const char* GR[] = {"rax", "rdx"};
      /* guarda as metades sem perder nenhuma (rax e a 1a INTEGER) */
      for (k = 0; k < nh; k++) {
        int nb = (k == 0) ? (rt->size < 8 ? rt->size : 8) : rt->size - 8;
        if (c[k]) {
          if (nb == 4) P("  movss [rbp%+d], xmm%d", off + k * 8, fi++);
          else P("  movsd [rbp%+d], xmm%d", off + k * 8, fi++);
        } else {
          const char* r = GR[gi++];
          int j;
          if (nb == 8) {
            P("  mov [rbp%+d], %s", off + k * 8, r);
          } else {
            for (j = 0; j < nb; j++) {
              P("  mov [rbp%+d], %s", off + k * 8 + j, strcmp(r, "rax") ? "dl" : "al");
              P("  shr %s, 8", r);
            }
          }
        }
      }
    }
    P("  lea rax, [rbp%+d]", off);
  }
}

/* ---------- builtins do gcc ---------- */
static int has(const char* s, const char* part) { return strstr(s, part) != NULL; }

/* nomes do rax/rdx/rsi/rdi por tamanho */
static const char* rsz(int r, int size) { return reg_name(r, size); }

static void gen_builtin(Node* n) {
  const char* nm = n->label;
  Node* a = n->args;
  if (has(nm, "fence") || has(nm, "synchronize")) {
    P("  mfence");
    return;
  }
  if (!strcmp(nm, "__builtin_ia32_pause")) {
    P("  pause");
    return;
  }
  if (!strcmp(nm, "__builtin_unreachable") || !strcmp(nm, "__builtin_trap")) {
    P("  ud2");
    return;
  }
  if (has(nm, "return_address") || has(nm, "frame_address")) {
    long long i;
    P("  mov rax, rbp");
    for (i = 0; i < n->val; i++) P("  mov rax, [rax]");
    if (has(nm, "return_address")) P("  mov rax, [rax+8]");
    return;
  }
  if (has(nm, "clz") || has(nm, "ctz")) {
    int w = a->ty->size == 8;
    gen_expr(a);
    if (has(nm, "clz")) {
      P(w ? "  bsr rax, rax" : "  bsr eax, eax");
      P(w ? "  xor eax, 63" : "  xor eax, 31");
    } else {
      P(w ? "  bsf rax, rax" : "  bsf eax, eax");
    }
    return;
  }
  /* __atomic_* / __sync_*: p em rdi, valor em rax (tamanho do apontado) */
  {
    Type* bt = a->ty->base;
    int sz = bt->size;
    const char* ax = rsz(RA, sz);
    const char* kw = sz == 1 ? "byte" : sz == 2 ? "word" : sz == 4 ? "dword" : "qword";
    if (has(nm, "load_n")) {
      gen_expr(a);
      load(bt);
      return;
    }
    if (has(nm, "lock_release")) {
      gen_expr(a);
      P("  mov %s [rax], 0", kw);
      return;
    }
    if (has(nm, "compare_exchange_n") || has(nm, "val_compare") || has(nm, "bool_compare")) {
      int ok = new_lab();
      int ptr_expected = has(nm, "compare_exchange_n");
      Node* e = a->next;      /* esperado (ponteiro no __atomic, valor no __sync) */
      Node* d = e->next;      /* desejado */
      gen_expr(a);
      push();
      gen_expr(e);
      push();
      gen_expr(d);
      P("  mov rdx, rax");
      pop("rsi");
      pop("rdi");
      if (ptr_expected) {
        if (sz == 1) P("  movzx eax, byte [rsi]");
        else if (sz == 2) P("  movzx eax, word [rsi]");
        else P("  mov %s, [rsi]", ax);
      } else {
        P("  mov rax, rsi");
      }
      P("  lock cmpxchg [rdi], %s", rsz(RD, sz));
      P("  sete cl");
      if (ptr_expected) {
        P("  je .L%d", ok);
        P("  mov [rsi], %s", ax);
        P(".L%d:", ok);
        P("  movzx eax, cl");
      } else if (has(nm, "bool_compare")) {
        P("  movzx eax, cl");
      }
      return;
    }
    /* ops de (p, v[, ordem]) */
    gen_expr(a);
    push();
    gen_expr(a->next);
    pop("rdi");
    if (has(nm, "store_n")) {
      Node* ord = a->next->next;
      int relaxed = ord && ord->kind == ND_NUM && ord->val != 5;
      if (relaxed) P("  mov [rdi], %s", ax);
      else P("  xchg [rdi], %s", ax);
      return;
    }
    if (has(nm, "exchange_n") || has(nm, "test_and_set")) {
      P("  xchg [rdi], %s", ax);
      return;
    }
    if (has(nm, "fetch_add") || has(nm, "fetch_sub") || has(nm, "add_fetch") ||
        has(nm, "sub_fetch") || has(nm, "fetch_and_add") || has(nm, "fetch_and_sub") ||
        has(nm, "add_and_fetch") || has(nm, "sub_and_fetch")) {
      int sub = has(nm, "sub");
      int after = has(nm, "add_fetch") || has(nm, "sub_fetch") || has(nm, "and_fetch");
      if (sub) P("  neg %s", ax);
      P("  mov rsi, rax");
      P("  lock xadd [rdi], %s", ax);
      if (after) P("  add %s, %s", ax, rsz(RSI, sz));
      return;
    }
    if (has(nm, "or_fetch") || has(nm, "and_fetch") || has(nm, "fetch_or") || has(nm, "fetch_and")) {
      int again = new_lab();
      const char* op = has(nm, "or") ? "or" : "and";
      int after = has(nm, "_fetch") && !has(nm, "fetch_");
      P("  mov rsi, rax");
      if (sz == 1) P("  movzx eax, byte [rdi]");
      else if (sz == 2) P("  movzx eax, word [rdi]");
      else P("  mov %s, [rdi]", ax);
      P(".L%d:", again);
      P("  mov rdx, rax");
      P("  %s %s, %s", op, rsz(RD, sz), rsz(RSI, sz));
      P("  lock cmpxchg [rdi], %s", rsz(RD, sz));
      P("  jne .L%d", again);
      if (after) P("  mov rax, rdx");
      return;
    }
  }
  error_tok(n->tok, "builtin '%s' nao suportado", nm);
}

/* ---------- operacoes inteiras ---------- */
/* lhs em rax e o rhs como operando: imediato, memoria ou rdi. */
static const char* bin_operands(Node* n, char* buf) {
  Type* ty = n->lhs->ty;
  if (simple_opnd(n->rhs, is_wide8(ty) ? 8 : 4, buf)) {
    gen_expr(n->lhs);
    return buf;
  }
  if (rax_only(n->lhs)) {
    gen_expr(n->rhs);
    P("  mov rdi, rax");
    gen_expr(n->lhs);
    return DI(ty);
  }
  {
    int t;
    gen_expr(n->rhs);
    t = save_tmp(n->lhs);
    gen_expr(n->lhs);
    restore_tmp(t, "rdi");
  }
  return DI(ty);
}

static int is_cmp(Node* n) {
  return (n->kind == ND_EQ || n->kind == ND_NE || n->kind == ND_LT || n->kind == ND_LE) &&
         !is_flonum(n->lhs->ty);
}

/* cmp/test da comparacao inteira; devolve o cc de "verdadeiro" */
static const char* gen_cmp(Node* n) {
  char buf[340];
  Type* ty = n->lhs->ty;
  int u = uns(ty);
  long long v;
  const char* ax = AX(ty);
  if ((n->kind == ND_EQ || n->kind == ND_NE) && const_int(n->rhs, &v) &&
      (is_wide8(ty) ? v : (long long)(int)v) == 0) {
    gen_expr(n->lhs);
    P("  test %s, %s", ax, ax);
  } else {
    const char* op = bin_operands(n, buf);
    P("  cmp %s, %s", ax, op);
  }
  if (n->kind == ND_EQ) return "e";
  if (n->kind == ND_NE) return "ne";
  if (n->kind == ND_LT) return u ? "b" : "l";
  return u ? "be" : "le";
}

static const char* cc_not(const char* cc) {
  static const char* t[][2] = {{"e", "ne"}, {"ne", "e"}, {"l", "ge"}, {"ge", "l"}, {"le", "g"},
                               {"g", "le"}, {"b", "ae"}, {"ae", "b"}, {"be", "a"}, {"a", "be"}};
  int i;
  for (i = 0; i < 10; i++)
    if (!strcmp(cc, t[i][0])) return t[i][1];
  error("gen64: cc %s", cc);
  return cc;
}

/* salta para lab se o valor de verdade de c for "truth" */
static void jump_if(Node* c, int truth, int lab) {
  int skip;
  switch (c->kind) {
    case ND_NOT:
      jump_if(c->lhs, !truth, lab);
      return;
    case ND_LOGAND:
      if (!truth) {
        jump_if(c->lhs, 0, lab);
        jump_if(c->rhs, 0, lab);
      } else {
        skip = new_lab();
        jump_if(c->lhs, 0, skip);
        jump_if(c->rhs, 1, lab);
        P(".L%d:", skip);
      }
      return;
    case ND_LOGOR:
      if (truth) {
        jump_if(c->lhs, 1, lab);
        jump_if(c->rhs, 1, lab);
      } else {
        skip = new_lab();
        jump_if(c->lhs, 1, skip);
        jump_if(c->rhs, 0, lab);
        P(".L%d:", skip);
      }
      return;
  }
  if (is_cmp(c)) {
    const char* cc = gen_cmp(c);
    P("  j%s .L%d", truth ? cc : cc_not(cc), lab);
    return;
  }
  gen_expr(c);
  cmp_zero(c->ty);
  P(truth ? "  jne .L%d" : "  je .L%d", lab);
}

static void gen_int_binary(Node* n) {
  char buf[340];
  Type* ty = n->lhs->ty;
  const char* ax = AX(ty);
  int w = is_wide8(ty);
  long long v;
  int k;
  if (is_cmp(n)) {
    const char* cc = gen_cmp(n);
    P("  set%s al", cc);
    P("  movzx eax, al");
    return;
  }
  /* potencia de 2: shift no lugar de imul/div */
  if (const_int(n->rhs, &v) && (k = log2_exact(w ? v : (long long)(unsigned)v)) >= 0) {
    if (n->kind == ND_MUL) {
      gen_expr(n->lhs);
      if (k) P("  shl %s, %d", ax, k);
      return;
    }
    if ((n->kind == ND_DIV || n->kind == ND_MOD) && uns(n->ty)) {
      gen_expr(n->lhs);
      if (n->kind == ND_DIV) {
        if (k) P("  shr %s, %d", ax, k);
      } else if (k < 31) {
        P("  and %s, %d", ax, (int)((1LL << k) - 1));
      } else {
        P(w ? "  mov rdi, 0x%llx" : "  mov edi, 0x%llx", (unsigned long long)((1ULL << k) - 1));
        P("  and %s, %s", ax, DI(ty));
      }
      return;
    }
    if (n->kind == ND_DIV && k >= 1 && (w ? v : (long long)(int)v) > 0) {
      /* com sinal: soma 2^k-1 nos negativos antes do sar (arredonda para 0) */
      const char* dx = w ? "rdx" : "edx";
      gen_expr(n->lhs);
      P("  mov %s, %s", dx, ax);
      P("  sar %s, %d", dx, w ? 63 : 31);
      P("  shr %s, %d", dx, (w ? 64 : 32) - k);
      P("  add %s, %s", ax, dx);
      P("  sar %s, %d", ax, k);
      return;
    }
  }
  if ((n->kind == ND_SHL || n->kind == ND_SHR) && const_int(n->rhs, &v)) {
    gen_expr(n->lhs);
    v &= w ? 63 : 31;
    if (n->kind == ND_SHL) P("  shl %s, %d", ax, (int)v);
    else P(uns(ty) ? "  shr %s, %d" : "  sar %s, %d", ax, (int)v);
    return;
  }
  if (n->kind == ND_DIV || n->kind == ND_MOD || n->kind == ND_SHL || n->kind == ND_SHR) {
    /* precisam do rhs em registrador (div/idiv aceitam memoria, mas nao imediato) */
    const char* di;
    gen_expr(n->rhs);
    if (rax_only(n->lhs)) {
      P("  mov rdi, rax");
      gen_expr(n->lhs);
    } else {
      int t = save_tmp(n->lhs);
      gen_expr(n->lhs);
      restore_tmp(t, "rdi");
    }
    di = DI(ty);
    if (n->kind == ND_SHL) {
      P("  mov ecx, edi");
      P("  shl %s, cl", ax);
      return;
    }
    if (n->kind == ND_SHR) {
      P("  mov ecx, edi");
      P(uns(ty) ? "  shr %s, cl" : "  sar %s, cl", ax);
      return;
    }
    if (uns(n->ty)) {
      P("  xor edx, edx");
      P("  div %s", di);
    } else {
      P(w ? "  cqo" : "  cdq");
      P("  idiv %s", di);
    }
    if (n->kind == ND_MOD) P(w ? "  mov rax, rdx" : "  mov eax, edx");
    return;
  }
  {
    const char* op = bin_operands(n, buf);
    switch (n->kind) {
      case ND_ADD: P("  add %s, %s", ax, op); return;
      case ND_SUB: P("  sub %s, %s", ax, op); return;
      case ND_MUL:
        /* imediato: forma de 3 operandos; constante grande foi para o rdi */
        if (op[0] == '-' || (op[0] >= '0' && op[0] <= '9')) P("  imul %s, %s, %s", ax, ax, op);
        else P("  imul %s, %s", ax, op);
        return;
      case ND_BAND: P("  and %s, %s", ax, op); return;
      case ND_BOR: P("  or %s, %s", ax, op); return;
      case ND_BXOR: P("  xor %s, %s", ax, op); return;
    }
  }
  error_tok(n->tok, "expressao invalida");
}

/* ---------- expressoes ---------- */
static void gen_expr(Node* n) {
  int l1, l2;
  switch (n->kind) {
    case ND_BUILTIN:
      gen_builtin(n);
      return;
    case ND_NULL_EXPR:
      return;
    case ND_NUM:
      if (n->ty->kind == TY_FLOAT) {
        float f = (float)n->fval;
        unsigned u;
        no_sse(n);
        memcpy(&u, &f, 4);
        P("  mov eax, 0x%x", u);
        P("  movd xmm0, eax");
        return;
      }
      if (n->ty->kind == TY_DOUBLE) {
        unsigned long long u;
        no_sse(n);
        memcpy(&u, &n->fval, 8);
        P("  mov rax, 0x%llx", u);
        P("  movq xmm0, rax");
        return;
      }
      if (is_wide8(n->ty)) P("  mov rax, 0x%llx", (unsigned long long)n->val);
      else P("  mov eax, 0x%x", (unsigned)n->val);
      return;
    case ND_NEG:
      gen_expr(n->lhs);
      if (n->ty->kind == TY_FLOAT) {
        P("  mov eax, 0x80000000");
        P("  movd xmm1, eax");
        P("  xorps xmm0, xmm1");
      } else if (n->ty->kind == TY_DOUBLE) {
        P("  mov rax, 0x8000000000000000");
        P("  movq xmm1, rax");
        P("  xorpd xmm0, xmm1");
      } else {
        P("  neg %s", AX(n->ty));
      }
      return;
    case ND_VAR:
    case ND_MEMBER: {
      char m[320];
      if (var_reg(n) >= 0) {
        load_reg(n->ty, var_reg(n));
        return;
      }
      if (is_scalar_val(n->ty) && mem_of(n, m)) {
        load_mem(n->ty, m);
        return;
      }
      gen_addr(n);
      load(n->ty);
      return;
    }
    case ND_DEREF: {
      char b[64];
      if (is_scalar_val(n->ty) && scaled_addr(n->lhs, b)) {
        load_mem(n->ty, b);
        return;
      }
      gen_expr(n->lhs);
      load(n->ty);
      return;
    }
    case ND_ADDR:
      gen_addr(n->lhs);
      return;
    case ND_ASSIGN: {
      char m[320];
      if (var_reg(n->lhs) >= 0) {
        gen_expr(n->rhs);
        store_reg(n->ty, var_reg(n->lhs));
        return;
      }
      if (is_scalar_val(n->ty) && mem_of(n->lhs, m)) {
        gen_expr(n->rhs);
        store_mem(n->ty, m);
        return;
      }
      if (is_scalar_val(n->ty) && rax_only(n->rhs)) {
        /* endereco primeiro, depois o valor (que so mexe no rax) */
        gen_addr(n->lhs);
        P("  mov rdi, rax");
        gen_expr(n->rhs);
        store_mem(n->ty, "[rdi]");
        return;
      }
      if (is_scalar_val(n->ty)) {
        int t;
        gen_addr(n->lhs);
        t = save_tmp(n->rhs);
        gen_expr(n->rhs);
        restore_tmp(t, "rdi");
        store_mem(n->ty, "[rdi]");
        return;
      }
      gen_addr(n->lhs);
      push();
      gen_expr(n->rhs);
      store(n->ty);
      return;
    }
    case ND_MEMZERO: {
      /* ate 64 bytes: movs com imediato 0; maior: rep stosb */
      int sz = n->var->ty->size, off = n->var->offset, k = 0;
      if (n->var->vreg) {
        P("  xor %s, %s", reg_name(n->var->vreg - 1, 4), reg_name(n->var->vreg - 1, 4));
        return;
      }
      if (sz <= 64) {
        while (k + 8 <= sz) { P("  mov qword [rbp%+d], 0", off + k); k += 8; }
        if (k + 4 <= sz) { P("  mov dword [rbp%+d], 0", off + k); k += 4; }
        if (k + 2 <= sz) { P("  mov word [rbp%+d], 0", off + k); k += 2; }
        if (k < sz) P("  mov byte [rbp%+d], 0", off + k);
        return;
      }
      P("  lea rdi, [rbp%+d]", off);
      P("  mov ecx, %d", sz);
      P("  xor eax, eax");
      P("  rep stosb");
      return;
    }
    case ND_COND:
      l1 = new_lab();
      l2 = new_lab();
      jump_if(n->cond, 0, l1);
      gen_expr(n->then);
      P("  jmp .L%d", l2);
      P(".L%d:", l1);
      gen_expr(n->els);
      P(".L%d:", l2);
      return;
    case ND_NOT:
      if (is_cmp(n->lhs)) {
        P("  set%s al", cc_not(gen_cmp(n->lhs)));
        P("  movzx eax, al");
        return;
      }
      gen_expr(n->lhs);
      cmp_zero(n->lhs->ty);
      P("  sete al");
      P("  movzx eax, al");
      return;
    case ND_BNOT:
      gen_expr(n->lhs);
      P("  not %s", AX(n->ty));
      return;
    case ND_LOGAND:
      l1 = new_lab();
      l2 = new_lab();
      jump_if(n->lhs, 0, l1);
      jump_if(n->rhs, 0, l1);
      P("  mov eax, 1");
      P("  jmp .L%d", l2);
      P(".L%d:", l1);
      P("  xor eax, eax");
      P(".L%d:", l2);
      return;
    case ND_LOGOR:
      l1 = new_lab();
      l2 = new_lab();
      jump_if(n->lhs, 1, l1);
      jump_if(n->rhs, 1, l1);
      P("  xor eax, eax");
      P("  jmp .L%d", l2);
      P(".L%d:", l1);
      P("  mov eax, 1");
      P(".L%d:", l2);
      return;
    case ND_FUNCALL:
      gen_funcall(n);
      return;
    case ND_CAST:
      gen_expr(n->lhs);
      cast(n->lhs->ty, n->ty);
      return;
    case ND_COMMA:
      gen_expr(n->lhs);
      gen_expr(n->rhs);
      return;
  }

  /* binarios */
  if (is_flonum(n->lhs->ty)) {
    const char* sx = n->lhs->ty->kind == TY_FLOAT ? "ss" : "sd";
    no_sse(n);
    gen_expr(n->rhs);
    pushf();
    gen_expr(n->lhs);
    popf(1);
    switch (n->kind) {
      case ND_ADD: P("  add%s xmm0, xmm1", sx); return;
      case ND_SUB: P("  sub%s xmm0, xmm1", sx); return;
      case ND_MUL: P("  mul%s xmm0, xmm1", sx); return;
      case ND_DIV: P("  div%s xmm0, xmm1", sx); return;
      case ND_EQ:
        P("  ucomi%s xmm0, xmm1", sx);
        P("  sete al");
        P("  setnp dl");
        P("  and al, dl");
        P("  movzx eax, al");
        return;
      case ND_NE:
        P("  ucomi%s xmm0, xmm1", sx);
        P("  setne al");
        P("  setp dl");
        P("  or al, dl");
        P("  movzx eax, al");
        return;
      case ND_LT:
        P("  ucomi%s xmm1, xmm0", sx);
        P("  seta al");
        P("  movzx eax, al");
        return;
      case ND_LE:
        P("  ucomi%s xmm1, xmm0", sx);
        P("  setae al");
        P("  movzx eax, al");
        return;
    }
    error_tok(n->tok, "expressao invalida");
  }

  gen_int_binary(n);
}

/* ---------- asm inline (GNU C, AT&T) ---------- */
typedef struct {
  AsmOp* op;
  int kind;     /* 0 registrador, 1 memoria [reg], 2 imediato */
  int reg;      /* registrador (ou o que guarda o endereco) */
  int size;
  int plus;     /* "+": entra e sai */
  int out;
  int slot;     /* posicao na pilha (ordem de push), -1 se nao empilhou */
} AOp;

static int fixed_reg(char c) {
  switch (c) {
    case 'a': return RA;
    case 'b': return RB;
    case 'c': return RC;
    case 'd': return RD;
    case 'S': return RSI;
    case 'D': return RDI;
  }
  return -1;
}

static int take_free(int* used, Node* where) {
  static const int pool[] = {R8_, R9_, R10_, R11_, RSI, RDI, RD, RC, RA, R12_, R13_, R14_, R15_};
  int i;
  for (i = 0; i < (int)(sizeof(pool) / sizeof(pool[0])); i++)
    if (!used[pool[i]]) {
      used[pool[i]] = 1;
      return pool[i];
    }
  error_tok(where->tok, "asm: registradores demais");
  return 0;
}

/* --- AT&T -> NASM, uma instrucao (ja com os operandos no lugar) --- */
static int is_sfx_base(const char* m) {
  static const char* t[] = {"mov", "push", "pop", "add", "sub", "and", "or", "xor", "cmp",
                            "test", "in", "out", "lea", "inc", "dec", "not", "neg", "shl",
                            "shr", "sar", "xchg", "cmpxchg", "xadd", "bt", "bts", "btr",
                            "adc", "sbb", "imul", "mul", "div", "idiv", 0};
  int i;
  for (i = 0; t[i]; i++)
    if (!strcmp(m, t[i])) return 1;
  return 0;
}
static int is_strop(const char* m) {
  static const char* t[] = {"movs", "stos", "lods", "ins", "outs", "scas", "cmps", 0};
  int i;
  for (i = 0; t[i]; i++)
    if (!strcmp(m, t[i])) return 1;
  return 0;
}

/* operando AT&T -> NASM; *mem = 1 se e memoria */
static void att_operand(const char* s, char* o, int* mem, Node* where) {
  char seg[8] = "";
  const char* p = s;
  const char* lp;
  while (*p == ' ') p++;
  *mem = 0;
  if (*p == '*') p++;                     /* call *%rax */
  if (*p == '$') {                        /* imediato */
    strcpy(o, p + 1);
    return;
  }
  if (*p == '%' && !strchr(p, ':') && !strchr(p, '(')) {
    strcpy(o, p + 1);                     /* registrador */
    return;
  }
  /* memoria: [%seg:]desloc(base,indice,escala) */
  *mem = 1;
  if (*p == '%' && strchr(p, ':')) {
    int k = 0;
    p++;
    while (*p != ':' && k < 6) seg[k++] = *p++;
    seg[k] = 0;
    p++;
  }
  lp = strchr(p, '(');
  {
    char disp[128] = "", base[16] = "", idx[16] = "", scale[8] = "";
    int n = lp ? (int)(lp - p) : (int)strlen(p);
    if (n > 120) error_tok(where->tok, "asm: operando grande demais");
    memcpy(disp, p, (size_t)n);
    disp[n] = 0;
    if (lp) {
      const char* q = lp + 1;
      int k = 0;
      if (*q == '%') q++;
      while (*q && *q != ',' && *q != ')' && k < 15) base[k++] = *q++;
      base[k] = 0;
      if (*q == ',') {
        q++;
        if (*q == '%') q++;
        k = 0;
        while (*q && *q != ',' && *q != ')' && k < 15) idx[k++] = *q++;
        idx[k] = 0;
        if (*q == ',') {
          q++;
          k = 0;
          while (*q && *q != ')' && k < 7) scale[k++] = *q++;
          scale[k] = 0;
        }
      }
    }
    o[0] = 0;
    strcat(o, "[");
    if (seg[0]) {
      strcat(o, seg);
      strcat(o, ":");
    } else if (!base[0] && !idx[0]) {
      strcat(o, "abs ");
    }
    if (base[0]) strcat(o, base);
    if (idx[0]) {
      if (base[0]) strcat(o, "+");
      strcat(o, idx);
      if (scale[0]) {
        strcat(o, "*");
        strcat(o, scale);
      }
    }
    if (disp[0]) {
      if (base[0] || idx[0]) strcat(o, disp[0] == '-' ? "" : "+");
      strcat(o, disp);
    }
    strcat(o, "]");
  }
}

static void att_line(char* line, Node* where) {
  char pfx[32] = "", mn[32], ops[3][160], conv[3][200];
  int nops = 0, mem[3] = {0, 0, 0}, i, n;
  char* p = line;
  char sfx = 0;
  while (*p == ' ' || *p == '\t') p++;
  if (!*p) return;
  /* prefixos */
  for (;;) {
    static const char* pf[] = {"lock", "rep", "repe", "repz", "repne", "repnz", 0};
    int k, hit = 0;
    for (k = 0; pf[k]; k++) {
      int l = (int)strlen(pf[k]);
      if (!strncmp(p, pf[k], (size_t)l) && (p[l] == ' ' || p[l] == '\t' || p[l] == 0)) {
        strcat(pfx, pf[k]);
        strcat(pfx, " ");
        p += l;
        while (*p == ' ' || *p == '\t') p++;
        hit = 1;
        break;
      }
    }
    if (!hit) break;
  }
  if (!*p) {
    /* prefixo sozinho ("rep;" antes do movsb): vai para a proxima linha */
    P("  db 0x%x", !strcmp(pfx, "lock ") ? 0xF0 : !strncmp(pfx, "repn", 4) ? 0xF2 : 0xF3);
    return;
  }
  n = 0;
  while (*p && *p != ' ' && *p != '\t' && n < 30) mn[n++] = *p++;
  mn[n] = 0;
  /* operandos, separados por ',' fora de parenteses */
  while (*p) {
    int depth_p = 0, k = 0;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) break;
    if (nops >= 3) error_tok(where->tok, "asm: operandos demais em '%s'", mn);
    while (*p && (depth_p || *p != ',') && k < 158) {
      if (*p == '(') depth_p++;
      if (*p == ')') depth_p--;
      ops[nops][k++] = *p++;
    }
    while (k && (ops[nops][k - 1] == ' ' || ops[nops][k - 1] == '\t')) k--;
    ops[nops][k] = 0;
    nops++;
    if (*p == ',') p++;
  }
  /* mnemonico: sufixo de tamanho do AT&T */
  n = (int)strlen(mn);
  if (n > 1 && strchr("bwlq", mn[n - 1])) {
    char base[32];
    memcpy(base, mn, (size_t)(n - 1));
    base[n - 1] = 0;
    if (is_sfx_base(base)) {
      sfx = mn[n - 1];
      strcpy(mn, base);
    } else if (is_strop(base)) {
      mn[n - 1] = mn[n - 1] == 'l' ? 'd' : mn[n - 1];
    }
  }
  if (!strcmp(mn, "cltq")) strcpy(mn, "cdqe");
  if (!strcmp(mn, "cqto")) strcpy(mn, "cqo");
  for (i = 0; i < nops; i++) att_operand(ops[i], conv[i], &mem[i], where);
  /* tamanho explicito quando nada mais diz (memoria sem registrador) */
  if (sfx) {
    int has_reg = 0;
    for (i = 0; i < nops; i++)
      if (!mem[i] && reg_index(conv[i]) >= 0) has_reg = 1;
    if (!has_reg) {
      for (i = 0; i < nops; i++)
        if (mem[i]) {
          char t[220];
          const char* kw = sfx == 'b' ? "byte " : sfx == 'w' ? "word " : sfx == 'l' ? "dword " : "qword ";
          strcpy(t, kw);
          strcat(t, conv[i]);
          strcpy(conv[i], t);
        }
    }
  }
  /* AT&T e origem,destino; NASM e destino,origem */
  {
    char buf[700];
    strcpy(buf, "  ");
    strcat(buf, pfx);
    strcat(buf, mn);
    for (i = nops - 1; i >= 0; i--) {
      strcat(buf, i == nops - 1 ? " " : ", ");
      strcat(buf, conv[i]);
    }
    P("%s", buf);
  }
}

static void att_text(char* text, Node* where) {
  char line[512];
  int k = 0;
  char* p;
  for (p = text;; p++) {
    if (*p == '\n' || *p == ';' || *p == 0) {
      line[k] = 0;
      {
        char* h = strchr(line, '#');  /* comentario do gas */
        if (h) *h = 0;
      }
      att_line(line, where);
      k = 0;
      if (!*p) break;
      continue;
    }
    if (k < 510) line[k++] = *p;
  }
}

static void gen_asm(Node* n) {
  AsmInfo* a = n->asmi;
  AOp ops[40];
  int nops = a->nout + a->nin;
  int used[NREG];
  int i, pushes = 0, save_rbx = 0, nregout = 0;
  int saved[NREG], nsaved = 0;
  Buf t;
  char* p;
  if (nops > 40) error_tok(n->tok, "asm: operandos demais");
  memset(used, 0, sizeof(used));
  /* clobbers tiram registradores do sorteio */
  for (i = 0; i < a->nclob; i++) {
    int r = reg_index(a->clob[i]);
    if (r >= 0) used[r] = 1;
  }
  /* 1. classifica: primeiro os fixos, depois memoria/imediato, depois "r" */
  for (i = 0; i < nops; i++) {
    AOp* o = &ops[i];
    AsmOp* op = i < a->nout ? &a->outs[i] : &a->ins[i - a->nout];
    const char* c = op->cons;
    o->op = op;
    o->out = i < a->nout;
    o->plus = 0;
    o->kind = -1;
    o->reg = -1;
    o->slot = -1;
    o->size = op->expr->ty->size;
    for (; *c; c++) {
      if (*c == '+') o->plus = 1;
      else if (*c == '=' || *c == '&' || *c == '%') continue;
      else break;
    }
    if (*c >= '0' && *c <= '9') {
      int m = *c - '0';
      if (o->out || m >= a->nout) error_tok(n->tok, "asm: restricao '%s' invalida", op->cons);
      o->kind = 3; /* casa com a saida m (resolvido depois) */
      o->reg = m;
      continue;
    }
    if (strchr(c, 'm') && !strpbrk(c, "rqgabcdSD")) {
      o->kind = 1;
      continue;
    }
    if (!o->out && op->is_const && (strpbrk(c, "inI") ||
                                    (strchr(c, 'N') && op->cval >= 0 && op->cval <= 255))) {
      o->kind = 2;
      continue;
    }
    {
      int k;
      for (k = 0; c[k]; k++) {
        int r = fixed_reg(c[k]);
        if (r >= 0) {
          if (used[r] && !(o->out == 0 && 0)) {
            /* o mesmo registrador fixo em saida e entrada e permitido */
          }
          o->kind = 0;
          o->reg = r;
          used[r] = 1;
          break;
        }
      }
    }
    if (o->kind < 0 && !strpbrk(c, "rqgRQlm")) {
      if (strpbrk(c, "inN")) error_tok(op->expr->tok, "asm: '%s' pede constante", op->cons);
      error_tok(op->expr->tok, "asm: restricao '%s' nao suportada", op->cons);
    }
  }
  for (i = 0; i < nops; i++) {
    AOp* o = &ops[i];
    if (o->kind == 1) o->reg = take_free(used, n);
    else if (o->kind < 0) {
      o->kind = 0;
      o->reg = take_free(used, n);
    }
  }
  for (i = 0; i < nops; i++)
    if (ops[i].kind == 3) {
      AOp* m = &ops[ops[i].reg];
      ops[i].kind = m->kind == 1 ? 1 : 0;
      ops[i].reg = m->reg;
    }
  for (i = 0; i < nops; i++) {
    if ((ops[i].kind == 0) && (ops[i].size > 8 || is_flonum(ops[i].op->expr->ty)))
      error_tok(ops[i].op->expr->tok, "asm: operando de registrador precisa ser inteiro");
    if (ops[i].kind == 0 && ops[i].size == 0) ops[i].size = 8;
  }

  /* 2. empilha enderecos das saidas e valores/enderecos das entradas */
  for (i = 0; i < nops; i++) {
    AOp* o = &ops[i];
    if (o->out) {
      gen_addr(o->op->expr);
      push();
      o->slot = pushes++;
    } else if (o->kind == 1) {
      gen_addr(o->op->expr);
      push();
      o->slot = pushes++;
    } else if (o->kind == 0) {
      gen_expr(o->op->expr);
      push();
      o->slot = pushes++;
    }
  }
  /* callee-saved usados (fixos, sorteados ou clobber): guarda na pilha */
  for (i = 0; i < NREG; i++)
    if (used[i] && callee_saved(i)) {
      saved[nsaved++] = i;
      P("  push %s", RN[i][3]);
      depth++;
    }
  save_rbx = nsaved; /* quantos slots acima dos operandos */
#define SLOT(s) (8 * ((pushes - 1 - (s)) + save_rbx))
  /* 3. carrega os registradores */
  for (i = 0; i < a->nout; i++) {
    AOp* o = &ops[i];
    if (o->kind == 1) {
      P("  mov %s, [rsp+%d]", RN[o->reg][3], SLOT(o->slot));
    } else if (o->plus) {
      P("  mov %s, [rsp+%d]", RN[o->reg][3], SLOT(o->slot));
      if (o->size == 1) P("  movzx %s, byte [%s]", RN[o->reg][2], RN[o->reg][3]);
      else if (o->size == 2) P("  movzx %s, word [%s]", RN[o->reg][2], RN[o->reg][3]);
      else P("  mov %s, [%s]", reg_name(o->reg, o->size), RN[o->reg][3]);
    }
  }
  for (i = a->nout; i < nops; i++) {
    AOp* o = &ops[i];
    if (o->kind == 0 || o->kind == 1) P("  mov %s, [rsp+%d]", RN[o->reg][3], SLOT(o->slot));
  }
  /* 4. template: %N, %%, modificadores b w k q h c P */
  memset(&t, 0, sizeof(t));
  for (p = a->tpl; *p; p++) {
    char mod = 0;
    int k = -1;
    char tmp[64];
    if (*p != '%') {
      buf_byte(&t, *p);
      continue;
    }
    p++;
    if (*p == '%') {
      buf_byte(&t, '%');
      continue;
    }
    if (*p == '=') {
      int l = sprintf(tmp, "%d", nlabel);
      buf_add(&t, tmp, l);
      continue;
    }
    if (strchr("bwkqhcP", *p) && (p[1] == '[' || (p[1] >= '0' && p[1] <= '9'))) mod = *p++;
    if (*p == '[') {
      char* e = strchr(p, ']');
      int j;
      if (!e) error_tok(n->tok, "asm: %%[ sem ]");
      for (j = 0; j < nops; j++)
        if (ops[j].op->name && (int)strlen(ops[j].op->name) == (int)(e - p - 1) &&
            !strncmp(ops[j].op->name, p + 1, (size_t)(e - p - 1)))
          k = j;
      if (k < 0) error_tok(n->tok, "asm: operando %%[%.*s] nao existe", (int)(e - p - 1), p + 1);
      p = e;
    } else if (*p >= '0' && *p <= '9') {
      k = *p - '0';
      if (p[1] >= '0' && p[1] <= '9') k = k * 10 + (*++p - '0');
    } else {
      error_tok(n->tok, "asm: '%%%c' nao suportado", *p);
    }
    if (k >= nops) error_tok(n->tok, "asm: %%%d alem dos operandos", k);
    {
      AOp* o = &ops[k];
      int l;
      if (o->kind == 2) {
        l = sprintf(tmp, (mod == 'c' || mod == 'P') ? "%lld" : "$%lld", o->op->cval);
      } else if (o->kind == 1) {
        l = sprintf(tmp, "(%%%s)", RN[o->reg][3]);
      } else {
        int sz = o->size;
        const char* r;
        if (mod == 'b') sz = 1;
        else if (mod == 'w') sz = 2;
        else if (mod == 'k') sz = 4;
        else if (mod == 'q') sz = 8;
        r = mod == 'h' ? RH[o->reg] : reg_name(o->reg, sz);
        if (!r) error_tok(n->tok, "asm: %%h sem registrador alto");
        l = sprintf(tmp, "%%%s", r);
      }
      buf_add(&t, tmp, l);
    }
  }
  buf_byte(&t, 0);
  P("  ; asm");
  att_text(t.p, n);
  P("  ; fim asm");
  /* 5. saidas de registrador: empilha, restaura rbx, grava nos lvalues */
  for (i = 0; i < a->nout; i++)
    if (ops[i].kind == 0) {
      P("  push %s", RN[ops[i].reg][3]);
      depth++;
      nregout++;
    }
  for (i = 0; i < nsaved; i++)
    P("  mov %s, [rsp+%d]", RN[saved[i]][3], 8 * nregout + 8 * (nsaved - 1 - i));
  {
    int v = 0;
    for (i = 0; i < a->nout; i++) {
      AOp* o = &ops[i];
      if (o->kind != 0) continue;
      P("  mov rdi, [rsp+%d]", 8 * nregout + 8 * save_rbx + 8 * (pushes - 1 - o->slot));
      P("  mov rax, [rsp+%d]", 8 * (nregout - 1 - v));
      P("  mov [rdi], %s", reg_name(RA, o->size));
      v++;
    }
  }
  P("  add rsp, %d", 8 * (pushes + save_rbx + nregout));
  depth -= pushes + save_rbx + nregout;
#undef SLOT
}

/* ---------- valor descartado ---------- */
/* "x = x + c" / "x = x - c" com x em registrador ou memoria direta: uma
 * instrucao (add/sub no lugar). O valor da expressao nao e usado. */
static int same_place(Node* a, Node* b) {
  char ma[320], mb[320];
  a = strip_nop(a);
  b = strip_nop(b);
  if (var_reg(a) >= 0 || var_reg(b) >= 0) return var_reg(a) == var_reg(b) && var_reg(a) >= 0;
  return mem_of(a, ma) && mem_of(b, mb) && !strcmp(ma, mb);
}

static int gen_update(Node* n) {
  Node* op;
  Node* x;
  long long v;
  char m[320];
  const char* kw;
  int sz;
  if (n->kind != ND_ASSIGN || !int_like(n->ty)) return 0;
  op = n->rhs;
  while (op->kind == ND_CAST && int_like(op->ty) && op->ty->size == n->ty->size && int_like(op->lhs->ty))
    op = op->lhs;
  if (op->kind != ND_ADD && op->kind != ND_SUB) return 0;
  x = op->lhs;
  while (x->kind == ND_CAST && int_like(x->ty) && int_like(x->lhs->ty)) x = x->lhs;
  if (x->ty->size != n->ty->size || !same_place(x, n->lhs) || !const_int(op->rhs, &v)) return 0;
  sz = n->ty->size;
  if (v < -2147483647LL - 1 || v > 2147483647LL) return 0;
  if (sz == 1 || sz == 2) v = as_type(v, n->ty);
  if (var_reg(n->lhs) >= 0) {
    P("  %s %s, %d", op->kind == ND_ADD ? "add" : "sub", reg_name(var_reg(n->lhs), sz), (int)v);
    return 1;
  }
  if (!mem_of(n->lhs, m)) return 0;
  kw = sz == 1 ? "byte" : sz == 2 ? "word" : sz == 4 ? "dword" : "qword";
  P("  %s %s %s, %d", op->kind == ND_ADD ? "add" : "sub", kw, m, (int)v);
  return 1;
}

/* calcula n so pelos efeitos */
static void gen_effect(Node* n) {
  long long v;
  if (n->kind == ND_CAST && n->ty->kind != TY_BOOL) {
    gen_effect(n->lhs);
    return;
  }
  /* i++ vira (i = i + 1) - 1: o "- 1" so serve ao valor */
  if ((n->kind == ND_ADD || n->kind == ND_SUB) && int_like(n->ty) && const_int(n->rhs, &v)) {
    gen_effect(n->lhs);
    return;
  }
  if (n->kind == ND_COMMA) {
    gen_effect(n->lhs);
    gen_effect(n->rhs);
    return;
  }
  if (gen_update(n)) return;
  gen_expr(n);
}

/* ---------- comandos ---------- */
static int find_label(char* name, Token* tok) {
  Node* l;
  for (l = cur_fn->labels; l; l = l->label_next)
    if (l->label == name) return l->label_id;
  error_tok(tok, "rotulo '%s' nao existe", name);
  return 0;
}

/* devolve struct: ate 16 bytes em rax/rdx/xmm0/xmm1, maior no ponteiro */
static void gen_ret_struct(Type* ty) {
  if (ty->size > 16) {
    P("  mov rdi, [rbp%+d]", ret_ptr_off);
    copy_struct(ty->size);
    return;
  }
  {
    int c[2], nh = classify(ty, c), k, gi = 0, fi = 0;
    static const char* GR[] = {"rax", "rdx"};
    const char* dst[2];
    int isx[2];
    P("  mov r11, rax");
    for (k = 0; k < nh; k++) {
      isx[k] = c[k];
      dst[k] = c[k] ? (fi++ ? "xmm1" : "xmm0") : GR[gi++];
    }
    for (k = nh - 1; k >= 0; k--) {
      int nb = k == 0 ? (ty->size < 8 ? ty->size : 8) : ty->size - 8;
      if (isx[k]) {
        if (nb == 4) P("  movss %s, [r11+%d]", dst[k], k * 8);
        else P("  movsd %s, [r11+%d]", dst[k], k * 8);
      } else {
        load_part(dst[k], "r11", k * 8, nb);
      }
    }
  }
}

static void gen_stmt(Node* n) {
  Node* x;
  int l1, l2;
  switch (n->kind) {
    case ND_IF:
      l1 = new_lab();
      l2 = new_lab();
      jump_if(n->cond, 0, l1);
      gen_stmt(n->then);
      P("  jmp .L%d", l2);
      P(".L%d:", l1);
      if (n->els) gen_stmt(n->els);
      P(".L%d:", l2);
      return;
    case ND_FOR:
      l1 = new_lab();
      n->brk = new_lab();
      n->cont = new_lab();
      if (n->init) gen_stmt(n->init);
      P(".L%d:", l1);
      if (n->cond) jump_if(n->cond, 0, n->brk);
      gen_stmt(n->then);
      P(".L%d:", n->cont);
      if (n->inc) gen_effect(n->inc);
      P("  jmp .L%d", l1);
      P(".L%d:", n->brk);
      return;
    case ND_DO:
      l1 = new_lab();
      n->brk = new_lab();
      n->cont = new_lab();
      P(".L%d:", l1);
      gen_stmt(n->then);
      P(".L%d:", n->cont);
      jump_if(n->cond, 1, l1);
      P(".L%d:", n->brk);
      return;
    case ND_SWITCH: {
      int wide = is_wide8(n->cond->ty);
      n->brk = new_lab();
      gen_expr(n->cond);
      for (x = n->case_next; x; x = x->case_next) {
        x->label_id = new_lab();
        if (wide) {
          P("  mov rdi, 0x%llx", (unsigned long long)x->val);
          P("  cmp rax, rdi");
        } else {
          P("  cmp eax, 0x%x", (unsigned)x->val);
        }
        P("  je .L%d", x->label_id);
      }
      if (n->default_case) {
        n->default_case->label_id = new_lab();
        P("  jmp .L%d", n->default_case->label_id);
      } else {
        P("  jmp .L%d", n->brk);
      }
      gen_stmt(n->then);
      P(".L%d:", n->brk);
      return;
    }
    case ND_CASE:
      P(".L%d:", n->label_id);
      gen_stmt(n->lhs);
      return;
    case ND_BLOCK:
      for (x = n->body; x; x = x->next) gen_stmt(x);
      return;
    case ND_GOTO:
      P("  jmp .L%d", find_label(n->label, n->tok));
      return;
    case ND_LABEL:
      P(".L%d:", n->label_id);
      gen_stmt(n->lhs);
      return;
    case ND_BREAK:
      P("  jmp .L%d", n->target->brk);
      return;
    case ND_CONTINUE:
      P("  jmp .L%d", n->target->cont);
      return;
    case ND_RETURN:
      if (n->lhs) {
        gen_expr(n->lhs);
        if (is_struct(cur_fn->ty->base)) gen_ret_struct(cur_fn->ty->base);
      }
      P("  jmp .L%d", ret_lab);
      return;
    case ND_EXPR_STMT:
      gen_effect(n->lhs);
      return;
    case ND_ASM:
      gen_asm(n);
      return;
  }
  error_tok(n->tok, "comando invalido");
}

/* ---------- funcoes ---------- */
static int frame_alloc(int* bottom, Type* ty) {
  int sz = ty->size > 0 ? ty->size : 8;
  int al = ty->align > 0 ? ty->align : 1;
  if (is_struct(ty)) sz = align_to(sz, 8); /* metades gravadas inteiras */
  if (al > 16) al = 16;
  *bottom = align_to(*bottom + sz, al);
  return -*bottom;
}

static void store_param(int reg, int off, int size) {
  if (size == 1) P("  mov [rbp%+d], %s", off, R8[reg]);
  else if (size == 2) P("  mov [rbp%+d], %s", off, R16[reg]);
  else if (size == 4) P("  mov [rbp%+d], %s", off, R32[reg]);
  else P("  mov [rbp%+d], %s", off, R64[reg]);
}

/* usos ponderados e enderecos tomados */
static void mark_noreg(Node* n) {
  while (n && n->kind == ND_MEMBER) n = n->lhs;
  if (n && n->kind == ND_VAR) n->var->noreg = 1;
}

static void any_noreg(Node* n) {
  Node* x;
  if (!n) return;
  if (n->kind == ND_VAR) n->var->noreg = 1;
  any_noreg(n->lhs);
  any_noreg(n->rhs);
  for (x = n->args; x; x = x->next) any_noreg(x);
}

static void scan_vars(Node* n, int w) {
  Node* x;
  if (!n) return;
  switch (n->kind) {
    case ND_VAR:
      if (n->var->is_local) n->var->uses += w;
      return;
    case ND_ADDR:
      mark_noreg(n->lhs);
      break;
    case ND_ASM: {
      int i;
      for (i = 0; i < n->asmi->nout; i++) any_noreg(n->asmi->outs[i].expr);
      for (i = 0; i < n->asmi->nin; i++) any_noreg(n->asmi->ins[i].expr);
      return;
    }
    case ND_FOR:
    case ND_DO:
      if (w < (1 << 20)) {
        scan_vars(n->init, w);
        scan_vars(n->cond, w * 8);
        scan_vars(n->inc, w * 8);
        scan_vars(n->then, w * 8);
        return;
      }
      break;
  }
  scan_vars(n->lhs, w);
  scan_vars(n->rhs, w);
  scan_vars(n->cond, w);
  scan_vars(n->then, w);
  scan_vars(n->els, w);
  scan_vars(n->init, w);
  scan_vars(n->inc, w);
  for (x = n->body; x; x = x->next) scan_vars(x, w);
  for (x = n->args; x; x = x->next) scan_vars(x, w);
}

static int reg_candidate(Obj* v) {
  return !v->noreg && v->uses > 0 && (is_integer(v->ty) || v->ty->kind == TY_PTR) &&
         v->ty->kind != TY_BOOL;
}

/* escolhe ate NVREG locais pelos usos; devolve quantos */
static int pick_vregs(Obj* fn) {
  Obj* v;
  int n = 0;
  for (v = fn->locals; v; v = v->next) v->vreg = v->noreg = v->uses = 0;
  for (v = fn->params; v; v = v->next) v->vreg = v->noreg = v->uses = 0;
  scan_vars(fn->body, 1);
  while (n < NVREG) {
    Obj* best = NULL;
    for (v = fn->locals; v; v = v->next)
      if (!v->vreg && reg_candidate(v) && (!best || v->uses > best->uses)) best = v;
    for (v = fn->params; v; v = v->next)
      if (!v->vreg && reg_candidate(v) && (!best || v->uses > best->uses)) best = v;
    if (!best) break;
    best->vreg = VREGS[n] + 1;
    n++;
  }
  return n;
}

static void gen_function(Obj* fn) {
  Obj* v;
  Node* l;
  int bottom = 0, gp = 0, fp = 0, stack = 16;
  Type* rt = fn->ty->base;
  int nvreg, save_off = 0, i;
  /* 0. locais em registrador: guarda dos callee-saved no comeco do frame */
  nvreg = pick_vregs(fn);
  if (nvreg) {
    bottom += 8 * nvreg;
    save_off = -bottom;
  }
  /* 1. espaco: ponteiro de retorno, area do va, locais e parametros */
  if (is_struct(rt) && rt->size > 16) {
    bottom += 8;
    ret_ptr_off = -bottom;
    gp = 1;
  }
  if (fn->ty->is_variadic) {
    bottom = align_to(bottom + 176, 16);
    va_off = -bottom;
  }
  for (v = fn->locals; v; v = v->next) v->offset = frame_alloc(&bottom, v->ty);
  /* 2. parametros: registrador -> local; pilha -> [rbp+16+...] */
  for (v = fn->params; v; v = v->next) {
    Type* ty = v->ty;
    v->is_local = 1;
    if (is_flonum(ty)) {
      if (fp < 8) {
        v->offset = frame_alloc(&bottom, ty);
        fp++;
      } else {
        v->offset = stack;
        stack += 8;
      }
    } else if (is_struct(ty)) {
      int c[2], nh, k, ng = 0, nf = 0;
      if (ty->size > 16 || ty->size == 0) {
        v->offset = stack;
        stack += align_to(ty->size, 8);
        continue;
      }
      nh = classify(ty, c);
      for (k = 0; k < nh; k++) {
        if (c[k]) nf++;
        else ng++;
      }
      if (gp + ng <= 6 && fp + nf <= 8) {
        v->offset = frame_alloc(&bottom, ty);
        gp += ng;
        fp += nf;
      } else {
        v->offset = stack;
        stack += align_to(ty->size, 8);
      }
    } else {
      if (gp < 6) {
        v->offset = frame_alloc(&bottom, ty);
        gp++;
      } else {
        v->offset = stack;
        stack += 8;
      }
    }
  }
  va_gp = gp;
  va_fp = fp;
  va_stack = stack - 16;
  bottom = align_to(bottom, 16);

  cur_fn = fn;
  depth = 0;
  buffering = 1;
  P("");
  P("section .text");
  /* tipo e tamanho no .symtab, como o gcc: o TROCA mede as funcoes e as
   * variaveis por eles (sem tamanho, contaria o alinhamento ate o proximo) */
  P("%s %s:function (%s.Lfim - %s)", fn->is_static ? "static" : "global", S(fn->name), S(fn->name),
    S(fn->name));
  P("align 16");
  P("%s:", S(fn->name));
  P("  push rbp");
  P("  mov rbp, rsp");
  if (bottom) P("  sub rsp, %d", bottom);
  for (i = 0; i < nvreg; i++) P("  mov [rbp%+d], %s", save_off + 8 * i, RN[VREGS[i]][3]);

  /* 3. registradores de entrada para as locais */
  gp = 0;
  fp = 0;
  if (is_struct(rt) && rt->size > 16) {
    P("  mov [rbp%+d], rdi", ret_ptr_off);
    gp = 1;
  }
  if (fn->ty->is_variadic) {
    int i;
    for (i = 0; i < 6; i++) P("  mov [rbp%+d], %s", va_off + i * 8, R64[i]);
    if (!opt_no_sse) {
      int skip = new_lab();
      P("  test al, al");
      P("  je .L%d", skip);
      for (i = 0; i < 8; i++) P("  movups [rbp%+d], xmm%d", va_off + 48 + i * 16, i);
      P(".L%d:", skip);
    }
  }
  for (v = fn->params; v; v = v->next) {
    Type* ty = v->ty;
    if (v->vreg) {
      /* parametro que mora em registrador */
      int r = v->vreg - 1, sz = ty->size >= 8 ? 8 : ty->size;
      if (v->offset > 0) P("  mov %s, [rbp%+d]", RN[r][3], v->offset);
      else P("  mov %s, %s", reg_name(r, sz),
             sz == 1 ? R8[gp] : sz == 2 ? R16[gp] : sz == 4 ? R32[gp] : R64[gp]);
      if (v->offset <= 0) gp++;
      continue;
    }
    if (v->offset > 0) continue; /* veio na pilha */
    if (is_flonum(ty)) {
      if (ty->kind == TY_FLOAT) P("  movss [rbp%+d], xmm%d", v->offset, fp++);
      else P("  movsd [rbp%+d], xmm%d", v->offset, fp++);
    } else if (is_struct(ty)) {
      int c[2], nh = classify(ty, c), k;
      for (k = 0; k < nh; k++) {
        if (c[k]) P("  movsd [rbp%+d], xmm%d", v->offset + k * 8, fp++);
        else P("  mov [rbp%+d], %s", v->offset + k * 8, R64[gp++]);
      }
    } else {
      store_param(gp++, v->offset, ty->size);
    }
  }

  ret_lab = new_lab();
  for (l = fn->labels; l; l = l->label_next) l->label_id = new_lab();
  gen_stmt(fn->body);
  if (depth != 0) error("gen64: pilha desbalanceada em %s (%d)", fn->name, depth);
  if (strcmp(fn->name, "main") == 0) P("  xor eax, eax");
  P(".L%d:", ret_lab);
  if (is_struct(rt) && rt->size > 16) P("  mov rax, [rbp%+d]", ret_ptr_off);
  for (i = 0; i < nvreg; i++) P("  mov %s, [rbp%+d]", RN[VREGS[i]][3], save_off + 8 * i);
  P("  mov rsp, rbp");
  P("  pop rbp");
  P("  ret");
  P("%s.Lfim:", S(fn->name));
  flush_fn();
  buffering = 0;
}

/* ---------- dados ---------- */
static void emit_bytes(const char* p, int n) {
  int i = 0;
  while (i < n) {
    int k, m = n - i > 16 ? 16 : n - i;
    fprintf(out, "  db ");
    for (k = 0; k < m; k++) fprintf(out, k ? ",%d" : "%d", (unsigned char)p[i + k]);
    fputc('\n', out);
    i += m;
  }
}

/* global/static com tipo e tamanho (ver gen_function) */
static void sym_data(Obj* v) {
  P("%s %s:data %d", v->is_static ? "static" : "global", S(v->name), v->ty->size > 0 ? v->ty->size : 1);
}

static void emit_data(Obj* v) {
  int al = v->ty->align > 0 ? v->ty->align : 1;
  if (v->ty->size < 0) error_tok(v->tok, "'%s' tem tipo incompleto", v->name);
  if (al > 4096) al = 4096; /* aligned(4096) das tabelas de pagina */
  if (v->section && !v->init_data) {
    /* zerado, mas com section(".data"): vai inteiro para la */
    P("");
    P("section %s", v->section);
    sym_data(v);
    P("align %d, db 0", al);
    P("%s:", S(v->name));
    P("  times %d db 0", v->ty->size > 0 ? v->ty->size : 1);
    return;
  }
  if (v->init_data) {
    Reloc* r;
    int pos = 0;
    P("");
    if (v->section) P("section %s", v->section);
    else P(v->is_string ? "section .rodata" : "section .data");
    sym_data(v);
    P("align %d, db 0", al);
    P("%s:", S(v->name));
    for (r = v->rel; r; r = r->next) {
      if (r->offset < pos) error_tok(v->tok, "relocacoes fora de ordem em '%s'", v->name);
      emit_bytes(v->init_data + pos, r->offset - pos);
      if (r->addend) P("  dq %s%+lld", S(r->target->name), r->addend);
      else P("  dq %s", S(r->target->name));
      pos = r->offset + 8;
    }
    emit_bytes(v->init_data + pos, v->ty->size - pos);
    return;
  }
  P("");
  P("section .bss");
  sym_data(v);
  P("alignb %d", al);
  P("%s:", S(v->name));
  P("  resb %d", v->ty->size > 0 ? v->ty->size : 1);
}

/* ---------- externos: varre a arvore atras de globais usados ---------- */
static void mark(Node* n);
static void mark_list(Node* n) {
  for (; n; n = n->next) mark(n);
}
static void mark(Node* n) {
  if (!n) return;
  if (n->kind == ND_VAR && n->var && !n->var->is_local) n->var->sym = 1;
  if (n->kind == ND_FUNCALL && is_named(n->lhs, "__va_start")) {
    mark_list(n->args);
    return;
  }
  mark(n->lhs);
  mark(n->rhs);
  mark(n->cond);
  mark(n->then);
  mark(n->els);
  mark(n->init);
  mark(n->inc);
  mark_list(n->body);
  mark_list(n->args);
  if (n->kind == ND_ASM) {
    int i;
    for (i = 0; i < n->asmi->nout; i++) mark(n->asmi->outs[i].expr);
    for (i = 0; i < n->asmi->nin; i++) mark(n->asmi->ins[i].expr);
  }
}

void codegen64(Obj* globals, FILE* f) {
  Obj* v;
  out = f;
  nlabel = 0;
  for (v = globals; v; v = v->next) v->sym = 0;
  for (v = globals; v; v = v->next) {
    Reloc* r;
    if (v->is_function && v->is_definition) mark(v->body);
    for (r = v->rel; r; r = r->next) r->target->sym = 1;
  }
  P("; gerado pelo cc -m64 do SODOS");
  P("bits 64");
  P("default rel");
  for (v = globals; v; v = v->next) {
    int defined = v->is_function ? v->is_definition : (v->is_definition && !v->is_extern);
    if (!defined && v->sym) P(v->is_weak ? "extern %s:weak" : "extern %s", S(v->name));
  }
  for (v = globals; v; v = v->next)
    if (v->is_function && v->is_definition) gen_function(v);
  for (v = globals; v; v = v->next)
    if (!v->is_function && v->is_definition && !v->is_extern) emit_data(v);
}
