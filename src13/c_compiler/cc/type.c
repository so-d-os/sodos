/* type.c - Tipos do C (alvo i386: int/long/ponteiro = 4 bytes, long long = 8).
 * float = 4 e double = long double = 8; no gerador ficam em eax / edx:eax. */
#include "cc.h"

static Type* new_type(int kind, int size, int align, int is_unsigned) {
  Type* t = (Type*)xalloc((int)sizeof(Type));
  t->kind = kind;
  t->size = size;
  t->align = align;
  t->is_unsigned = is_unsigned;
  return t;
}

static Type t_void = { TY_VOID, 1, 1, 0 };
static Type t_bool = { TY_BOOL, 1, 1, 1 };
static Type t_char = { TY_CHAR, 1, 1, 0 };
static Type t_uchar = { TY_CHAR, 1, 1, 1 };
static Type t_short = { TY_SHORT, 2, 2, 0 };
static Type t_ushort = { TY_SHORT, 2, 2, 1 };
static Type t_int = { TY_INT, 4, 4, 0 };
static Type t_uint = { TY_INT, 4, 4, 1 };
static Type t_long = { TY_LONG, 4, 4, 0 };
static Type t_ulong = { TY_LONG, 4, 4, 1 };
static Type t_llong = { TY_LLONG, 8, 4, 0 };
static Type t_ullong = { TY_LLONG, 8, 4, 1 };
static Type t_float = { TY_FLOAT, 4, 4, 0 };
static Type t_double = { TY_DOUBLE, 8, 4, 0 };

Type* ty_void = &t_void;
Type* ty_bool = &t_bool;
Type* ty_char = &t_char;
Type* ty_uchar = &t_uchar;
Type* ty_short = &t_short;
Type* ty_ushort = &t_ushort;
Type* ty_int = &t_int;
Type* ty_uint = &t_uint;
Type* ty_long = &t_long;
Type* ty_ulong = &t_ulong;
Type* ty_llong = &t_llong;
Type* ty_ullong = &t_ullong;
Type* ty_float = &t_float;
Type* ty_double = &t_double;
Type* ty_size_t = &t_uint;
Type* ty_intptr = &t_int;

int ptr_size(void) { return opt_lp64 ? 8 : 4; }

/* -m64: long, ponteiro, long long e double com 8 bytes e alinhamento 8,
 * como na ABI SysV x86-64 (o gcc -m64 que compilou a libc x64). */
void type_init(void) {
  if (!opt_lp64) return;
  t_long.size = t_long.align = 8;
  t_ulong.size = t_ulong.align = 8;
  t_llong.align = 8;
  t_ullong.align = 8;
  t_double.align = 8;
  ty_size_t = &t_ulong;
  ty_intptr = &t_long;
}

int is_integer(Type* t) {
  int k = t->kind;
  return k == TY_BOOL || k == TY_CHAR || k == TY_SHORT || k == TY_INT || k == TY_LONG ||
         k == TY_LLONG || k == TY_ENUM;
}

int is_ptr_like(Type* t) { return t->kind == TY_PTR || t->kind == TY_ARRAY; }
int is_flonum(Type* t) { return t->kind == TY_FLOAT || t->kind == TY_DOUBLE; }
int is_numeric(Type* t) { return is_integer(t) || is_flonum(t); }
int is_scalar(Type* t) { return is_numeric(t) || t->kind == TY_PTR; }
/* gen.c (x32): long long fica em edx:eax. No LP64 nao se usa. */
int is_64(Type* t) { return t->kind == TY_LLONG; }
int is_struct(Type* t) { return t->kind == TY_STRUCT || t->kind == TY_UNION; }

Type* copy_type(Type* t) {
  Type* c = (Type*)xalloc((int)sizeof(Type));
  *c = *t;
  c->origin = t;
  c->next = NULL;
  c->copies = NULL;
  c->copy_next = NULL;
  if (is_struct(t)) {
    /* a copia de uma struct ainda incompleta tem que ver os membros depois */
    Type* r = t;
    while (r->origin && is_struct(r->origin)) r = r->origin;
    c->copy_next = r->copies;
    r->copies = c;
  }
  return c;
}

void sync_struct(Type* root) {
  Type* c;
  for (c = root->copies; c; c = c->copy_next) {
    Type keep = *c;
    *c = *root;
    c->origin = keep.origin;
    c->is_const = keep.is_const;
    c->is_volatile = keep.is_volatile;
    c->name = keep.name;
    c->next = keep.next;
    c->def_tok = keep.def_tok;
    c->copies = NULL;
    c->copy_next = keep.copy_next;
    c->keep_align = keep.keep_align;
    if (keep.keep_align) c->align = keep.align;
  }
}

Type* pointer_to(Type* base) {
  Type* t = new_type(TY_PTR, ptr_size(), ptr_size(), 1);
  t->base = base;
  return t;
}

Type* array_of(Type* base, int len) {
  Type* t = new_type(TY_ARRAY, base->size * (len < 0 ? 0 : len), base->align, 0);
  t->base = base;
  t->array_len = len;
  return t;
}

Type* func_type(Type* ret) {
  Type* t = new_type(TY_FUNC, 1, 1, 0);
  t->base = ret;
  return t;
}

Type* enum_type(void) { return new_type(TY_ENUM, 4, 4, 0); }

Type* struct_type(void) { return new_type(TY_STRUCT, 0, 1, 0); }

int type_compatible(Type* a, Type* b) {
  if (a == b) return 1;
  if (a->origin) return type_compatible(a->origin, b);
  if (b->origin) return type_compatible(a, b->origin);
  if (a->kind != b->kind) {
    /* int e long sao o mesmo aqui; enum e int tambem */
    int ai = a->kind == TY_INT || a->kind == TY_LONG || a->kind == TY_ENUM || a->kind == TY_LLONG;
    int bi = b->kind == TY_INT || b->kind == TY_LONG || b->kind == TY_ENUM || b->kind == TY_LLONG;
    if (opt_lp64) return ai && bi && a->size == b->size && a->is_unsigned == b->is_unsigned;
    if (a->kind == TY_LLONG || b->kind == TY_LLONG) return 0;
    return ai && bi && a->is_unsigned == b->is_unsigned;
  }
  switch (a->kind) {
    case TY_CHAR: case TY_SHORT: case TY_INT: case TY_LONG: case TY_LLONG:
      return a->is_unsigned == b->is_unsigned;
    case TY_PTR:
      return type_compatible(a->base, b->base);
    case TY_ARRAY:
      return type_compatible(a->base, b->base);
    case TY_FUNC:
      return type_compatible(a->base, b->base);
  }
  return a->kind == TY_VOID || a->kind == TY_BOOL || is_flonum(a);
}

static Node* cast_node(Node* n, Type* ty) {
  Node* c = (Node*)xalloc((int)sizeof(Node));
  add_type(n);
  c->kind = ND_CAST;
  c->tok = n->tok;
  c->lhs = n;
  c->ty = copy_type(ty);
  return c;
}

static Type* promote(Type* t) {
  if (is_flonum(t)) return t;
  if (t->kind == TY_LLONG) return t->is_unsigned ? ty_ullong : ty_llong;
  if (opt_lp64 && t->kind == TY_LONG) return t->is_unsigned ? ty_ulong : ty_long;
  if (t->kind == TY_INT || t->kind == TY_LONG) return t->is_unsigned ? ty_uint : ty_int;
  return ty_int; /* bool, char, short, enum */
}

static Type* common_type(Type* a, Type* b) {
  if (a->base && (a->kind == TY_PTR || a->kind == TY_ARRAY)) return pointer_to(a->base);
  if (a->kind == TY_FUNC) return pointer_to(a);
  if (b->kind == TY_FUNC) return pointer_to(b);
  if (a->kind == TY_DOUBLE || b->kind == TY_DOUBLE) return ty_double;
  if (a->kind == TY_FLOAT || b->kind == TY_FLOAT) return ty_float;
  a = promote(a);
  b = promote(b);
  if (opt_lp64 && (a->size == 8 || b->size == 8)) {
    /* long e long long tem 64 bits: sem sinal se algum de 64 bits for */
    int uns = (a->size == 8 && a->is_unsigned) || (b->size == 8 && b->is_unsigned);
    if (a->kind == TY_LLONG || b->kind == TY_LLONG) return uns ? ty_ullong : ty_llong;
    return uns ? ty_ulong : ty_long;
  }
  if (a->kind == TY_LLONG || b->kind == TY_LLONG) {
    if ((a->kind == TY_LLONG && a->is_unsigned) || (b->kind == TY_LLONG && b->is_unsigned))
      return ty_ullong;
    return ty_llong;
  }
  if (a->is_unsigned || b->is_unsigned) return ty_uint;
  return ty_int;
}

static void int_only(Node* n) {
  if (is_flonum(n->lhs->ty) || (n->rhs && is_flonum(n->rhs->ty)))
    error_tok(n->tok, "operacao invalida com ponto flutuante");
}

static void usual_conv(Node* n) {
  Type* t = common_type(n->lhs->ty, n->rhs->ty);
  n->lhs = cast_node(n->lhs, t);
  n->rhs = cast_node(n->rhs, t);
}

/* Export do kernel achado com k_dl_sym(0, ...) e guardado num ponteiro de
 * funcao cujo nome nao comeca com k_: a chamada por ele levaria os argumentos
 * na pilha (is_kcall do gen.c olha o nome) e o kernel leria lixo dos
 * registradores. Derrubou o SODOS em 26/11/2026 (kc_modes) e em 06/12/2026
 * (ht no KTD.C). So no modo de 32 bits: no -m64 toda chamada e sysv. */
static Node* skip_casts(Node* n) {
  while (n && n->kind == ND_CAST) n = n->lhs;
  return n;
}

static void kptr_check(Node* n) {
  Node* r = skip_casts(n->rhs);
  Node* l = n->lhs;
  Node* h;
  Type* t = l->ty;
  if (opt_lp64 || !r || r->kind != ND_FUNCALL) return;
  if (!r->lhs || r->lhs->kind != ND_VAR || !r->lhs->var || !r->lhs->var->name) return;
  if (strcmp(r->lhs->var->name, "k_dl_sym") != 0) return;
  h = skip_casts(r->args);
  if (!h || h->kind != ND_NUM || h->val != 0) return;   /* de uma DLL: convencao do cc */
  if (!t || t->kind != TY_PTR || !t->base || t->base->kind != TY_FUNC) return;
  /* f(void): sem argumentos as duas convencoes dao no mesmo */
  if (!t->base->params && !t->base->no_proto && !t->base->is_variadic) return;
  if (l->kind == ND_VAR && l->var && l->var->name && l->var->name[0] == 'k' && l->var->name[1] == '_')
    return;
  error_tok(n->tok,
            "export do kernel (k_dl_sym(0, ...)) guardado em ponteiro de funcao sem o prefixo k_: "
            "a chamada passaria os argumentos na pilha e corromperia o kernel. "
            "Use uma variavel chamada k_<nome>");
}

void add_type(Node* n) {
  Node* x;
  if (!n || n->ty) return;
  add_type(n->lhs);
  add_type(n->rhs);
  add_type(n->cond);
  add_type(n->then);
  add_type(n->els);
  add_type(n->init);
  add_type(n->inc);
  for (x = n->body; x; x = x->next) add_type(x);
  for (x = n->args; x; x = x->next) add_type(x);

  switch (n->kind) {
    case ND_NUM:
      n->ty = ty_int;
      return;
    case ND_MOD: case ND_BAND: case ND_BOR: case ND_BXOR:
      int_only(n);
      usual_conv(n);
      n->ty = n->lhs->ty;
      return;
    case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV:
      usual_conv(n);
      n->ty = n->lhs->ty;
      return;
    case ND_NEG: {
      Type* t = promote(n->lhs->ty);
      n->lhs = cast_node(n->lhs, t);
      n->ty = t;
      return;
    }
    case ND_ASSIGN:
      if (n->lhs->ty->kind == TY_ARRAY) error_tok(n->tok, "nao da para atribuir a um array");
      kptr_check(n);
      if (!is_struct(n->lhs->ty)) n->rhs = cast_node(n->rhs, n->lhs->ty);
      n->ty = n->lhs->ty;
      return;
    case ND_EQ: case ND_NE: case ND_LT: case ND_LE:
      usual_conv(n);
      n->ty = ty_int;
      return;
    case ND_FUNCALL:
      n->ty = n->func_ty->base;
      return;
    case ND_NOT: case ND_LOGAND: case ND_LOGOR:
      n->ty = ty_int;
      return;
    case ND_BNOT: case ND_SHL: case ND_SHR: {
      Type* t;
      int_only(n);
      t = promote(n->lhs->ty);
      n->lhs = cast_node(n->lhs, t);
      if (n->rhs) n->rhs = cast_node(n->rhs, ty_int);
      n->ty = t;
      return;
    }
    case ND_VAR:
      n->ty = n->var->ty;
      return;
    case ND_COND:
      if (n->then->ty->kind == TY_VOID || n->els->ty->kind == TY_VOID) {
        n->ty = ty_void;
      } else if (is_numeric(n->then->ty) && is_numeric(n->els->ty)) {
        Type* t = common_type(n->then->ty, n->els->ty);
        n->then = cast_node(n->then, t);
        n->els = cast_node(n->els, t);
        n->ty = t;
      } else if (n->then->ty->kind == TY_PTR || n->then->ty->kind == TY_ARRAY) {
        n->ty = n->then->ty->kind == TY_ARRAY ? pointer_to(n->then->ty->base) : n->then->ty;
      } else if (n->els->ty->kind == TY_PTR || n->els->ty->kind == TY_ARRAY) {
        n->ty = n->els->ty->kind == TY_ARRAY ? pointer_to(n->els->ty->base) : n->els->ty;
      } else {
        n->ty = n->then->ty;
      }
      return;
    case ND_COMMA:
      n->ty = n->rhs->ty;
      return;
    case ND_MEMBER:
      n->ty = n->member->ty;
      return;
    case ND_ADDR:
      if (n->lhs->ty->kind == TY_ARRAY) n->ty = pointer_to(n->lhs->ty->base);
      else n->ty = pointer_to(n->lhs->ty);
      return;
    case ND_DEREF:
      if (n->lhs->ty->kind == TY_FUNC) {
        n->ty = n->lhs->ty;
        return;
      }
      if (!n->lhs->ty->base) error_tok(n->tok, "'*' em algo que nao e ponteiro");
      if (n->lhs->ty->base->kind == TY_VOID) error_tok(n->tok, "'*' em ponteiro void");
      n->ty = n->lhs->ty->base;
      return;
  }
}
