/* parse.c - Tokens -> AST com tipos. C89 + partes do C99 (declaracao no meio
 * do bloco, for (int i...), //, long long, _Bool), sem ponto flutuante nem
 * campos de bits. __export marca funcao/variavel para a tabela da DLL.
 * Tambem aceita um C++ enxuto: class, metodo, heranca publica, construtor,
 * destrutor, new/delete, referencia, namespace e nullptr; sobrecarga (so em
 * .cpp), valor padrao de parametro e metodo virtual. O que falta para C++ de
 * verdade esta em docs/CPP.md. */
#include "cc.h"
#include "sox.h"

/* ---------- escopos ---------- */
typedef struct VarScope VarScope;
struct VarScope {
  VarScope* next;
  char* name;
  Obj* var;
  Type* type_def;
  Type* enum_ty;
  int enum_val;
  void* tmpl;      /* C++: o nome e um template (parametro template, ou template de dentro de classe) */
  void* pack;      /* C++: o nome e um pacote de parametros (class... Ts): a lista */
  int is_pack;
  int hidden;      /* C++: esconde o nome dos escopos de fora (variavel capturada por uma lambda) */
};

typedef struct TagScope TagScope;
struct TagScope {
  TagScope* next;
  char* name;
  Type* ty;
};

#define SHASH 64
typedef struct Scope Scope;
struct Scope {
  Scope* next;
  VarScope* vars[SHASH];
  TagScope* tags;
};

typedef struct {
  int is_typedef;
  int is_static;
  int is_extern;
  int is_inline;
  int is_export;
  int is_auto;       /* C++: auto x = valor; o tipo vem do valor */
  int is_constexpr;  /* veio com constexpr (que liga is_static) */
  int static_kw;     /* a palavra static estava escrita */
} VarAttr;

typedef struct Initializer Initializer;
struct Initializer {
  Type* ty;
  Token* tok;
  int is_flexible;
  Node* expr;
  Initializer** children;
  int union_idx;   /* union: membro escolhido (.campo =); 0 sem designador */
};

static Obj* locals;
static Obj* globals;
static Scope* scope;
static Obj* cur_fn;
static Node* cur_loop;   /* para continue */
static Node* cur_brk;    /* para break: laco ou switch */
static Node* cur_switch;
static int uniq;
static int scope_depth;
static int local_ctor_ok; /* declaracao local: T x(args) e construtor */
static int raw_symbol;    /* nome ja esta mangled; take_symbol nao prefixa */
static char* ns_name;     /* namespace corrente, ou NULL */
/* cur_class (declarado acima): classe do metodo que esta sendo analisado */
static Type* pend_cls;    /* Class::metodo visto pelo declarador */
static int pend_kind;     /* 1 metodo, 2 construtor, 3 destrutor */
static int call_direct;   /* Base::metodo(...): a proxima chamada nao passa pela vtable */
static char* k_tilde;     /* nome do destrutor na vtable */
/* tipos de C++ iguais a outro na maquina, mas diferentes na sobrecarga */
static Type* ty_schar;    /* signed char (char e outro tipo) */
static Type* ty_ldouble;  /* long double */
static Type* ty_wchar;    /* wchar_t */
static Type* ty_c16;      /* char16_t */
static Type* ty_c32;      /* char32_t */
static Type* ty_nullptr;  /* o tipo de nullptr */
static Type* ty_auto;     /* "auto" como tipo de retorno sem "-> tipo": sai do primeiro return */
static Member* last_member;   /* o membro que o start_method acabou de criar, ou NULL */
static int have_ops;      /* este arquivo declarou algum operator */

enum { MK_FN = 1, MK_CTOR = 2, MK_DTOR = 3 };
enum { AC_PUBLIC = 0, AC_PRIVATE = 1, AC_PROTECTED = 2 };

typedef struct NsName NsName;
struct NsName {
  NsName* next;
  char* name;
};
static NsName* namespaces;
static NsName* used_ns;     /* using namespace X: onde mais procurar um nome */
static NsName* inline_ns;   /* inline namespace (nome completo): some dos nomes qualificados */
static char* blk_mid[32];   /* namespace A::B { : os de fora que nao tem bloco proprio (A), e... */
static int blk_mid_at[32];  /* ...o bloco a que pertencem */
static int blk_mid_n;
static char* blk_ns[32];    /* blocos abertos no topo (namespace, extern "C"): o ns de fora */
static int blk_n;

typedef struct DtorUse DtorUse;
struct DtorUse {
  DtorUse* next;
  Obj* var;       /* local: o argumento e &var */
  Obj* self;      /* sem var: o argumento e this, convertido para as_ty */
  Member* mem;    /* com self: o argumento e &this->mem (objeto membro) */
  Type* as_ty;
  char* mangle;
  char* txt;      /* vetor local de objetos: o comando (texto) que desfaz os elementos */
  int depth;
};
static DtorUse* dtor_stack;

/* Objeto temporario com destrutor, criado dentro da expressao completa em
 * andamento (Classe(args), retorno de funcao, conversao de argumento). No
 * fim da expressao o end_full chama o destrutor de cada um. */
typedef struct TempUse TempUse;
struct TempUse {
  TempUse* next;
  Obj* var;
  char* mangle;   /* o destrutor */
  Obj* flag;      /* criado so as vezes (dentro de &&, ||, ?:): 1 se foi criado */
  int moved;      /* os bytes foram para outro dono: nao destruir */
};
static TempUse* temps;

/* ---- templates ---- */
typedef struct TParam TParam;
struct TParam {
  TParam* next;
  char* name;
  int is_type;     /* typename T / class T; senao e um valor (int N) */
  int is_tt;       /* template <...> class F: o argumento e um template */
  int is_pack;     /* class... Ts: recebe todos os argumentos que sobram */
  Token* ty_tok;   /* parametro de valor: onde comeca o tipo dele (pode nao existir para certos argumentos) */
  char* alt;       /* outro nome do mesmo parametro: o que a definicao fora da classe usa */
  Token* def;      /* comeco do valor padrao, ou NULL */
};
typedef struct TArg TArg;
struct TArg {
  TArg* next;
  Type* ty;        /* argumento de tipo; NULL = valor em val (ou template em tt) */
  long long val;
  void* tt;        /* argumento que e um template */
  TArg* pack;      /* is_pack: os argumentos do pacote */
  int is_pack;
  int pack_ph;     /* num molde: pacote ainda sem valor (casa com o resto da lista) */
  Obj* obj;        /* elemento de um pacote de parametros de funcao: a variavel */
};
typedef struct MemDef MemDef;
struct MemDef {    /* template <...> T Classe<...>::membro ... fora da classe */
  MemDef* next;
  TParam* params;
  Token* start;
  Token* args;     /* depois do '<' de Classe<...>: diz de qual especializacao e o membro */
  TParam* mparams; /* template <...> template <...>: os parametros do proprio membro (ele e um template) */
};
typedef struct Inst Inst;
struct Inst {
  Inst* next;
  char* key;       /* nome da instancia: Vec_Ti */
  Type* ty;
  Inst* log_next;  /* ordem de criacao, para desfazer uma tentativa que falhou */
  int busy;        /* sendo instanciada agora */
  void* tm;        /* o template dono */
};
typedef struct Spec Spec;
struct Spec {      /* template <...> class Nome<molde> { ... }: especializacao parcial */
  Spec* next;
  TParam* params;
  Token* args;     /* depois do '<' de Nome<...> */
  Token* start;    /* no class/struct */
  int is_st;
};
typedef struct Tmpl Tmpl;
struct Tmpl {
  Tmpl* next;
  Spec* specs;
  Token* alias;    /* template <...> using Nome = tipo: o comeco do tipo */
  Scope* sc;       /* template de dentro de classe: o escopo onde foi declarado */
  Type* owner;     /* e a classe */
  Tmpl* mnext;     /* proximo template da mesma classe */
  int ovl;         /* template de funcao: numero entre os de mesmo nome (vai no simbolo) */
  int is_ctor;     /* template de construtor da classe owner */
  int is_static_fn;/* template de funcao static da classe owner */
  int has_def;     /* ja recebeu a definicao escrita fora da classe */
  Token* decl_start; /* ...e a declaracao de dentro da classe, que e quem tem os valores padrao */
  int has_body;    /* template de classe: ja apareceu com o corpo ({...}), nao so declarado */
  int is_var;      /* template de variavel: template <class T> constexpr bool x_v = ...; */
  int tt_ph;       /* marca de um parametro que e template (num molde): indice + 1 */
  char* name;
  char* ns;
  int is_class;
  int is_st;       /* declarado com struct */
  TParam* params;
  Token* start;    /* classe: no class/struct; funcao: comeco da declaracao */
  MemDef* defs;
  Inst* insts;
};
typedef struct FnSpec FnSpec;
struct FnSpec {    /* template <> R f<args>(...): especializacao de funcao escrita a mao */
  FnSpec* next;
  char* name;
  char* ns;
  Token* targs;    /* depois do '<' de f<args> */
  Token* start;    /* a declaracao, ja sem o <args> */
  int has_body;
};
static FnSpec* fn_specs;
typedef struct Lazy Lazy;
struct Lazy {      /* corpo de metodo de instancia: so e compilado se alguem usar */
  Lazy* next;
  Obj* fn;
  Type* ty;        /* tipo da definicao fora da classe (nomes dos parametros), ou NULL */
  Token* at;
  Scope* sc;
  char* ns;
  int done;
};
typedef struct ScopedTy ScopedTy;
struct ScopedTy {
  ScopedTy* next;
  char* name;
  Type* ty;
};
static Tmpl* tmpls;
static int have_tmpl;       /* o arquivo declarou algum template */
typedef struct XvUse XvUse;
struct XvUse {       /* vtable de uma base extra dentro de uma classe: onde fica o ponteiro e a tabela */
  XvUse* next;
  int off;
  Obj* vt;
};
static int lam_is_next;     /* a proxima classe lida e a de uma lambda */
static Inst* inst_log;      /* instancias de classe, da mais nova para a mais velha */
static Inst* busy_stack[256];  /* instancias de classe sendo preenchidas agora */
static int busy_n;
static int inst_defer;      /* o proximo tmpl_apply so declara a instancia (typedef X<A> nome;) */
static int inst_decl_only;
static Obj* fn_trying;      /* instancias de funcao em andamento */
static int no_gt;           /* lendo um valor dentro de <...> */
static int ph_mode;         /* lendo um molde: os parametros do template valem tipos-marca */
static int ph_dep;          /* o molde tinha parte que depende dos parametros sem poder deduzi-los */
#define DEP_TPARAM 99       /* tparam de um tipo "depende dos parametros" */
#define PH_DEP_VAL 0x7F3AFFFF
#define PH_BASE 0x7F3A0000   /* valor-marca de um parametro de valor ainda sem valor */
static Lazy* lazies;
static char* inst_alias;    /* instanciando Vec<int>: dentro da classe, "Vec" e ela mesma */
static char* inst_fn_name;  /* instanciando uma funcao: o nome do simbolo */
static char* inst_fn_key;   /* idem, para o corpo saber quem entrou na pilha de tentativas */
static int inst_depth;
static int cond_depth;    /* dentro do lado direito de && e || ou de um braco de ?: */
static Obj* ret_moved;    /* return x: o x local sai pelo retorno, sem destrutor */
static int conv_busy;     /* ja dentro de uma conversao: nao encadeia outra */

/* palavras-chave internadas */
static char *k_void, *k_bool, *k_char, *k_short, *k_int, *k_long, *k_signed, *k_unsigned,
    *k_struct, *k_union, *k_enum, *k_typedef, *k_static, *k_extern, *k_auto, *k_register,
    *k_inline, *k_const, *k_volatile, *k_export, *k_float, *k_double, *k_sizeof, *k_if,
    *k_else, *k_for, *k_while, *k_do, *k_switch, *k_case, *k_default, *k_break, *k_continue,
    *k_goto, *k_return, *k_attribute, *k_noreturn, *k_extension, *k_func, *k_alignof,
    *k_builtin_va, *k_asm, *k_class, *k_public, *k_private, *k_protected, *k_new, *k_delete,
    *k_this, *k_namespace, *k_bool2, *k_nullptr, *k_template, *k_typename, *k_try, *k_catch,
    *k_throw, *k_virtual, *k_operator, *k_friend, *k_constexpr, *k_static_assert;

static char* K(const char* s) { return intern(s, (int)strlen(s)); }

static void init_keywords(void) {
  k_void = K("void"); k_bool = K("_Bool"); k_char = K("char"); k_short = K("short");
  k_int = K("int"); k_long = K("long"); k_signed = K("signed"); k_unsigned = K("unsigned");
  k_struct = K("struct"); k_union = K("union"); k_enum = K("enum"); k_typedef = K("typedef");
  k_static = K("static"); k_extern = K("extern"); k_auto = K("auto"); k_register = K("register");
  k_inline = K("inline"); k_const = K("const"); k_volatile = K("volatile");
  k_export = K("__export"); k_float = K("float"); k_double = K("double"); k_sizeof = K("sizeof");
  k_if = K("if"); k_else = K("else"); k_for = K("for"); k_while = K("while"); k_do = K("do");
  k_switch = K("switch"); k_case = K("case"); k_default = K("default"); k_break = K("break");
  k_continue = K("continue"); k_goto = K("goto"); k_return = K("return");
  k_attribute = K("__attribute__"); k_noreturn = K("_Noreturn"); k_extension = K("__extension__");
  k_func = K("__func__"); k_alignof = K("_Alignof"); k_builtin_va = K("__builtin_va_list");
  k_asm = K("__asm__");
  k_class = K("class"); k_public = K("public"); k_private = K("private");
  k_protected = K("protected"); k_new = K("new"); k_delete = K("delete"); k_this = K("this");
  k_namespace = K("namespace"); k_bool2 = K("bool"); k_nullptr = K("nullptr");
  k_template = K("template"); k_typename = K("typename"); k_try = K("try"); k_catch = K("catch");
  k_throw = K("throw"); k_virtual = K("virtual"); k_operator = K("operator");
  k_friend = K("friend"); k_constexpr = K("constexpr");
  k_static_assert = K("_Static_assert");
  k_tilde = K("~");
  /* -std=c99/c11...: C puro, as palavras so de C++ voltam a ser nomes
   * (o NASM usa class, new, this, private... como variaveis). "\1" nunca
   * aparece num identificador, entao is_kw nunca casa. */
  if (opt_c_only) {
    char* none = K("\1");
    k_class = k_public = k_private = k_protected = k_new = k_delete = k_this = none;
    k_namespace = k_template = k_typename = k_try = k_catch = k_throw = none;
    k_virtual = k_operator = k_friend = k_constexpr = none;
  }
}

static int is_kw(Token* t, char* k) { return t->kind == TK_IDENT && t->name == k; }

static int is_keyword(Token* t) {
  char* n;
  if (t->kind != TK_IDENT) return 0;
  n = t->name;
  return n == k_void || n == k_bool || n == k_bool2 || n == k_char || n == k_short || n == k_int ||
         n == k_long || n == k_signed || n == k_unsigned || n == k_struct || n == k_union ||
         n == k_enum || n == k_typedef || n == k_static || n == k_extern || n == k_auto ||
         n == k_register || n == k_inline || n == k_const || n == k_volatile || n == k_export ||
         n == k_float || n == k_double || n == k_sizeof || n == k_if || n == k_else || n == k_for ||
         n == k_while || n == k_do || n == k_switch || n == k_case || n == k_default ||
         n == k_break || n == k_continue || n == k_goto || n == k_return || n == k_attribute ||
         n == k_noreturn || n == k_extension || n == k_alignof || n == k_class || n == k_public ||
         n == k_private || n == k_protected || n == k_new || n == k_delete || n == k_this ||
         n == k_namespace || n == k_nullptr || n == k_template || n == k_typename || n == k_try ||
         n == k_catch || n == k_throw || n == k_virtual || n == k_operator || n == k_friend ||
         n == k_constexpr;
}

static Token* skip(Token* t, int p) {
  if (!tok_punct(t, p)) {
    if (p < 256) error_tok(t, "esperava '%c'", p);
    error_tok(t, "token inesperado");
  }
  return t->next;
}

static int consume(Token** rest, Token* t, int p) {
  if (tok_punct(t, p)) {
    *rest = t->next;
    return 1;
  }
  *rest = t;
  return 0;
}

static int unsupported_kw(Token* t) {
  char* n;
  if (!t || t->kind != TK_IDENT) return 0;
  n = t->name;
  if (opt_cpp) return 0;   /* try/catch/throw: ver stmt e unary (sem excecoes de verdade ainda) */
  return n == k_try || n == k_catch || n == k_throw || n == k_friend;
}

static char* get_ident(Token* t) {
  if (unsupported_kw(t))
    error_tok(t, "'%s' ainda nao entra neste C++", t->name);
  if (t->kind != TK_IDENT || is_keyword(t)) error_tok(t, "esperava um nome");
  return t->name;
}

static void enter_scope(void) {
  Scope* s = (Scope*)xalloc((int)sizeof(Scope));
  s->next = scope;
  scope = s;
  scope_depth++;
}

static void leave_scope(void) {
  scope = scope->next;
  scope_depth--;
}

static unsigned shash(char* name) { return (unsigned)(((unsigned long)name >> 3) & (SHASH - 1)); }

static VarScope* find_var(Token* t) {
  Scope* s;
  if (t->kind != TK_IDENT) return NULL;
  for (s = scope; s; s = s->next) {
    VarScope* v;
    for (v = s->vars[shash(t->name)]; v; v = v->next)
      if (v->name == t->name) return v->hidden ? NULL : v;
  }
  return NULL;
}

/* o nome de uma struct/enum pode virar nome de tipo? Nao, se ja e outra
 * coisa -- menos quando a struct e de um namespace e o outro e uma funcao
 * (Scintilla::Rectangle e a Rectangle() do Windows): ai o tipo esconde. */
static int tag_name_free(Token* tag) {
  VarScope* v = find_var(tag);
  if (!v) return 1;
  return ns_name && v->var && v->var->is_function && !v->var->is_local;
}

static VarScope* find_var_here(char* name) {
  VarScope* v;
  for (v = scope->vars[shash(name)]; v; v = v->next)
    if (v->name == name) return v;
  return NULL;
}

static Type* find_tag(Token* t) {
  Scope* s;
  for (s = scope; s; s = s->next) {
    TagScope* ts;
    for (ts = s->tags; ts; ts = ts->next)
      if (ts->name == t->name) return ts->ty;
  }
  return NULL;
}

static VarScope* push_scope(char* name) {
  VarScope* v = (VarScope*)xalloc((int)sizeof(VarScope));
  unsigned h = shash(name);
  v->name = name;
  v->next = scope->vars[h];
  scope->vars[h] = v;
  return v;
}

static void push_tag(Token* t, Type* ty) {
  TagScope* ts = (TagScope*)xalloc((int)sizeof(TagScope));
  ts->name = t->name;
  ts->ty = ty;
  ts->next = scope->tags;
  scope->tags = ts;
}

static Type* scoped_type(Type* cls, char* name);
static Type* cur_class;

static int targ_defer;   /* o proximo tipo lido e um argumento de template (ver declspec) */
static int ns_dup_n;   /* classes de mesmo nome em namespaces diferentes (ver ns_dup_find) */
static Type* ns_dup_find(Token* t);

static Type* find_typedef(Token* t) {
  if (t->kind == TK_IDENT && !is_keyword(t)) {
    Scope* s;
    if (ns_dup_n) {
      Type* d = ns_dup_find(t);
      if (d) return d;
    }
    /* uma entrada que so liga o nome a um template (construtor que e
     * template, por exemplo) nao esconde o tipo de mesmo nome */
    for (s = scope; s; s = s->next) {
      VarScope* v;
      for (v = s->vars[shash(t->name)]; v; v = v->next)
        if (v->name == t->name && !(v->tmpl && !v->type_def && !v->var && !v->enum_ty)) return v->type_def;
    }
    /* num metodo definido fora da classe: os tipos de dentro dela */
    if (cur_class) return scoped_type(cur_class, t->name);
  }
  return NULL;
}

/* ---------- nos ---------- */
static Node* new_node(int kind, Token* tok) {
  Node* n = (Node*)xalloc((int)sizeof(Node));
  n->kind = kind;
  n->tok = tok;
  return n;
}

static Node* new_binary(int kind, Node* l, Node* r, Token* tok) {
  Node* n = new_node(kind, tok);
  n->lhs = l;
  n->rhs = r;
  return n;
}

static Node* new_unary(int kind, Node* e, Token* tok) {
  Node* n = new_node(kind, tok);
  n->lhs = e;
  return n;
}

static Node* new_num(long long v, Token* tok) {
  Node* n = new_node(ND_NUM, tok);
  n->val = v;
  return n;
}

static Node* new_typed_num(long long v, Type* ty, Token* tok) {
  Node* n = new_num(v, tok);
  n->ty = ty;
  return n;
}

static Node* new_var_node(Obj* v, Token* tok) {
  Node* n = new_node(ND_VAR, tok);
  n->var = v;
  /* nome com varias versoes: so a escolhida na chamada conta como usada (o
   * corpo das outras, numa instancia de template, pode nem compilar) */
  if (!(v->is_function && v->ovl_next && v->has_lazy)) v->used = 1;
  return n;
}

static Node* new_cast(Node* e, Type* ty) {
  Node* n;
  add_type(e);
  n = new_node(ND_CAST, e->tok);
  n->lhs = e;
  n->ty = copy_type(ty);
  return n;
}

/* ---------- variaveis ---------- */
static Obj* new_var(char* name, Type* ty) {
  Obj* v = (Obj*)xalloc((int)sizeof(Obj));
  v->name = name;
  v->ty = ty;
  v->sym = -1;
  push_scope(name)->var = v;
  return v;
}

static Obj* new_lvar(char* name, Type* ty) {
  Obj* v = new_var(name, ty);
  v->is_local = 1;
  v->next = locals;
  locals = v;
  return v;
}

static Obj* new_gvar(char* name, Type* ty) {
  Obj* v = new_var(name, ty);
  v->next = globals;
  globals = v;
  return v;
}

static Obj* new_anon_gvar(Type* ty) {
  char* name = format(".L%d", uniq++);
  Obj* v = (Obj*)xalloc((int)sizeof(Obj));
  v->name = name;
  v->ty = ty;
  v->sym = -1;
  v->is_static = 1;
  v->is_definition = 1;
  v->next = globals;
  globals = v;
  return v;
}

static Obj* new_string_literal(char* s, int len) {
  Obj* v = new_anon_gvar(array_of(ty_char, len));
  v->init_data = s;
  v->is_string = 1;
  return v;
}

/* Variavel global ja declarada com esse nome no escopo global? */
static Obj* find_global(char* name) {
  Scope* s = scope;
  VarScope* v;
  while (s->next) s = s->next;
  for (v = s->vars[shash(name)]; v; v = v->next)
    if (v->name == name && v->var) return v->var;
  return NULL;
}

/* ---------- declaracoes ---------- */
static Type* declspec(Token** rest, Token* tok, VarAttr* attr);
static Type* declarator(Token** rest, Token* tok, Type* ty);
static Type* abstract_declarator(Token** rest, Token* tok, Type* ty);
static Type* type_suffix(Token** rest, Token* tok, Type* ty);
static Type* struct_decl(Token** rest, Token* tok, int is_union);
static Type* enum_specifier(Token** rest, Token* tok);
static Obj* declare_function(Type* ty, VarAttr* attr, Token* name_tok);
static Token* global_variable(Token* tok, Type* base, VarAttr* attr, int first);
static Token* parse_fn_body(Token* tok, Obj* fn);
static Member* find_special(Type* ty, int kind);
static Node* funcall(Token** rest, Token* tok, Node* fn, Node* first);
static Node* declaration(Token** rest, Token* tok, Type* base, VarAttr* attr);
static Node* compound_stmt(Token** rest, Token* tok);
static Node* stmt(Token** rest, Token* tok);
static Node* expr(Token** rest, Token* tok);
static Node* assign(Token** rest, Token* tok);
static Node* conditional(Token** rest, Token* tok);
static Node* logor(Token** rest, Token* tok);
static Node* cast(Token** rest, Token* tok);
static Node* unary(Token** rest, Token* tok);
static Node* postfix(Token** rest, Token* tok);
static Node* primary(Token** rest, Token* tok);
static Type* type_name(Token** rest, Token* tok);
static int is_typename(Token* t);
static long long eval(Node* n);
static long long eval2(Node* n, Obj** label);
static char cev_bad[64];      /* ...argumento que nao e numero (endereco, objeto): so nao pode ser usado */
static Obj* cev_var[64];      /* funcao constexpr sendo calculada: parametros e seus valores */
static long long cev_val[64];
static int cev_n;
static double eval_double(Node* n);
static void initializer2(Token** rest, Token* tok, Initializer* init);
static Node* new_add(Node* l, Node* r, Token* tok);
static Node* build_call(Node* fn, Node* first, Node** raw, int n, Token* tok, int direct);
static Obj* ctor_head(Type* cls);
static Node* default_ctor_call(Type* cls, Node* self, Token* tok);
static Member* find_dtor_up(Type* cls);
static Node* vtable_fn(Node* self, int off, int slot, Type* fty, Token* tok);
static Obj* this_param_of(Obj* fn);
static int derives_from(Type* a, Type* b);
static Member* get_member(Type* ty, Token* name);
static Node* struct_ref(Node* n, Token* name);
static int has_default_ctor(Type* cls);
static void prepend_this(Type* fn, Type* cls);
static Obj* start_method(Type* cls, Type* ft, Token* name, int kind, int access);
static int is_using(Token* tok);
static Token* arg_pack_dots(Token* tok);
static int pack_len_in(Token* from, Token* dots);
static void bind_pack_elems(Token* from, Token* dots, int i);
static int is_lvalue(Node* e);
static void need_complete(Type* ty, Token* tok);
static void want(Type* ty, Token* tok);
static int is_xbase(Type* cls, Member* m);
static Node* adjust_base(Node* p, Type* from, Type* to, Token* tok);
static Token* static_assert_decl(Token* tok);
static void force_body(Obj* fn);
static Obj* ctor_chain(Type* cls);
static Obj* pick_fn(Obj* head, Node* first, Node** raw, int n, Token* tok);
static Obj* inst_fn_call2(Obj* ph, Node* first, Node** raw, int n, Token* tok, int soft);
static Token* method_quals(Token* tok, int* pure);
static void add_ginit(Obj* v, Type* ty, Token* from, Token* to, int is_eq);
static void global_init(void);
static Token* function(Token* tok, Type* base, VarAttr* attr);
static Type* dep_type(void);
static int has_ph(Type* t);
static Node* type_builtin(Token** rest, Token* tok);
static int is_type_builtin(Token* tok);
static void split_shr(Token* tok);
static Tmpl* find_tmpl(char* name, int is_class);
static Tmpl* find_tmpl_tok(Token* t, int is_class);
static Token* qual_tok;
static Token* glob_tok;    /* o nome depois de um "::" inicial: e o global, nao o membro da classe */
static char* qual_ns;
static int targ_count(TArg* a);
static int tmpl_id_is_type(Token* t);
static TArg* parse_targs(Token** rest, Token* tok, Tmpl* t, int partial);
static Type* tmpl_type(Token** rest, Token* tok);
static Type* tmpl_apply(Tmpl* t, TArg* as, Token* tok);
static Tmpl* class_tmpl(Type* cls, char* name);
static Type* scope_suffix(Token** rest, Token* tok, Type* ty);
static Token* template_decl2(Token* tok, Type* owner);
static Type* scoped_type(Type* cls, char* name);
static void add_scoped(Type* cls, char* name, Type* ty);
static int class_named(Type* cls, char* name);
static void add_lazy(Obj* fn, Type* ty, Token* at);
static Token* template_decl(Token* tok);
static void run_lazies(void);
static Obj* inst_fn_call(Obj* ph, Node* first, Node** raw, int n, Token* tok);
static Node* tmpl_fn_ref(Token** rest, Token* nm, Tmpl* t, Obj* plain);
static Node* tmpl_var_value(Token** rest, Token* tok);
static int call_score(Obj* o, Node* first, Node** raw, int n);
static void bind_placeholders(TParam* p, Token* at);
static void bind_one(char* name, TArg* a);
static int lt_opens(Token* prev);
static Node* temp_object(Token** rest, Token* lp, Type* cls, Token* tok);
static Node* end_full(Node* e, TempUse* mark, int want_value);
static Node* temp_made(Node* n, Obj* var, Type* cls, Token* tok);
static int temp_moved(Node* e);
static void keep_temps(TempUse* mark);
static Node* user_conv(Node* arg, Type* param, Token* tok);
static Node* pass_value(Node* arg, Type* param, Token* tok);
static Obj* copy_ctor_of(Type* cls);
static int has_copy_assign(Type* cls);
static char* op_fn_name(const char* suffix);
static Obj* ensure_fn(char* name, Type* ret);
static Node* cond_expr(Token** rest, Token* tok);
static Node* call_mangle(char* mang, Node* arg, Token* tok);
static void push_dtor(Obj* var, char* mangle);
static Node* conv_cond(Node* e, Token* tok);
static Node* construct_from(Type* cls, Node* self, Node** raw, int n, Token* tok);
static int member_needs(Type* cls, int dtor);
static Token* named_tok(Token* src, char* name);
static int is_range_for(Token* t);
static Node* range_for(Token** rest, Token* tok, Type* base, VarAttr* attr, Node* n, int depth);
static Token* operator_name(Token** rest, Token* tok, Type** conv);
static Token* pointers(Token* tok, Type** ty);
static Type* class_type_of(Token* tok);
static Type* mp_class_of(Token* tok);
static Token* txt_tokens(const char* s, Token* ref);
static Token* tok_join(Token* a, Token* b);
static Node* op_call(const char* suffix, Node* l, Node* r, Token* tok);
static Node* bin_node(int p, Node* l, Node* r, Token* op);
static Node* to_assign(Node* binary);
static Obj* resolve_overload(Obj* head, Node* first, Node** raw, int n, Token* tok, int soft);
static Member* find_member_deep(Type* ty, Token* name);
static Node* addr_of_value(Node* e, Token* tok);
static Obj* global_obj(char* name, Type* ty, Token* tok);
static void gvar_initializer(Token** rest, Token* tok, Obj* var);
static Token* skip_braces(Token* tok);
static Type* class_decl(Token** rest, Token* tok, int is_st);
static Token* using_decl(Token* tok);
static Node* bind_ref(Node* arg, Type* param);

/* Atributos que mudam o codigo: packed (layout da struct), aligned(N)
 * (alinhamento do tipo/variavel) e weak. Ficam aqui ate quem precisa ler:
 * struct_decl (packed/aligned da struct), declarator (aligned da variavel)
 * e as declaracoes globais (weak). Os outros (noreturn, unused...) passam. */
static int at_packed, at_aligned, at_weak, at_msabi;
static char* at_section;

static Token* skip_balanced(Token* tok) {
  int depth = 0;
  if (!tok_punct(tok, '(')) error_tok(tok, "esperava '('");
  do {
    if (tok_punct(tok, '(')) depth++;
    else if (tok_punct(tok, ')')) depth--;
    else if (tok->kind == TK_EOF) error_tok(tok, "fim inesperado em __attribute__");
    tok = tok->next;
  } while (depth > 0);
  return tok;
}

static Node* conditional(Token** rest, Token* tok);
static long long eval(Node* n);

static Token* skip_attribute(Token* tok) {
  while (is_kw(tok, k_attribute) || is_kw(tok, k_asm)) {
    if (is_kw(tok, k_asm)) {
      tok = skip_balanced(tok->next);
      continue;
    }
    tok = skip(tok->next, '(');
    tok = skip(tok, '(');
    while (!tok_punct(tok, ')')) {
      if (tok->kind == TK_IDENT) {
        if (tok_is(tok, "packed") || tok_is(tok, "__packed__")) {
          at_packed = 1;
          tok = tok->next;
        } else if (tok_is(tok, "aligned") || tok_is(tok, "__aligned__")) {
          int al = 16;
          tok = tok->next;
          if (tok_punct(tok, '(')) {
            Node* e = conditional(&tok, tok->next);
            al = (int)eval(e);
            tok = skip(tok, ')');
          }
          if (al > at_aligned) at_aligned = al;
        } else if (tok_is(tok, "weak") || tok_is(tok, "__weak__")) {
          at_weak = 1;
          tok = tok->next;
        } else if (tok_is(tok, "ms_abi") || tok_is(tok, "__ms_abi__")) {
          at_msabi = 1;
          tok = tok->next;
        } else if (tok_is(tok, "section") || tok_is(tok, "__section__")) {
          tok = skip(tok->next, '(');
          if (tok->kind != TK_STR) error_tok(tok, "section precisa de um nome");
          at_section = tok->str;
          tok = skip(tok->next, ')');
        } else {
          tok = tok->next;
          if (tok_punct(tok, '(')) tok = skip_balanced(tok);
        }
      } else if (tok->kind == TK_EOF) {
        error_tok(tok, "fim inesperado em __attribute__");
      } else {
        tok = tok->next; /* const, virgulas... */
      }
    }
    tok = skip(tok, ')');
    tok = skip(tok, ')');
  }
  return tok;
}

static int is_namespace(char* name);
static char* join_name(char* a, char* b);
static char* link_name(Type* cls);
static void brace_init_fix(Token* lb, Type* ty);
static void brace_to_paren(Token* lb);
static void fix_init_braces(Token* colon);
static Node* tmpl_method_call(Token** rest, Token* tok, Node* obj, Token* nm);
static Node* brace_value(Token** rest, Token* lb, Type* ty);
static Token* sb_rewrite(Token* tok, int in_for);
static Token* sb_pending;
static Node* fold_expr(Token** rest, Token* lp);
static Token* copy_toks(Token* from, Token* to, Token* ref);
static int try_const_init(Token** rest, Token* tok, Obj* v);
static Type* ilist_elem(Type* cls);
static Type* ilist_ctor_elem(Type* cls);
static Node* ilist_value(Token** rest, Token* lb, Type* ilt);
static Node* brace_assign_value(Token** rest, Token* lb, Type* ty);
static Node* conv_to_scalar(Node* e, Type* to, Token* tok);
static Member* conv_op_of(Type* from, Type* to);
static Node* lambda_expr(Token** rest, Token* tok);
static Type* unqual(Type* t);
static int class_aggregate(Type* cls);
static Node* agg_class_init(Token** rest, Token* lb, Type* cls, Obj* var);
static int is_brace_arg(Node* n);
static void friend_define(Token* start);
static void xbase_vtables(Type* cls, Token* at);
static int brought_by_using(char* name);
static Node* ctor_args_call(Token** rest, Token* tok, Type* cls, Node* self, Token* at);
static Obj* plain_or_tmpl(Obj* o, Obj* head, Node* first, Node** raw, int n, Token* tok);
static Node* adjust_base(Node* p, Type* from, Type* to, Token* tok);
static Token* skip_angle(Token* tok);

/* "a::b::" na frente de um nome: devolve o token do nome e, em *ns, o
 * namespace junto ("a_b"). Sem prefixo devolve o proprio token e *ns NULL. */
static Token* skip_ns_qual(Token* t, char** ns) {
  char* pre = NULL;
  while (t->kind == TK_IDENT && tok_punct(t->next, P_SCOPE)) {
    char* cand = pre ? join_name(pre, t->name) : t->name;
    NsName* in;
    int skip_it = 0;
    for (in = inline_ns; in; in = in->next)
      if (in->name == cand) skip_it = 1;
    if (!skip_it && !pre && ns_name && inline_ns) {
      /* inline namespace citado de dentro (literals::x dentro de std::chrono): std_chrono_literals, std_literals */
      char* p = ns_name;
      for (;;) {
        char* c2 = join_name(p, t->name);
        int n;
        for (in = inline_ns; in; in = in->next)
          if (in->name == c2) skip_it = 1;
        if (skip_it) break;
        for (n = (int)strlen(p) - 1; n > 0 && p[n] != '_'; n--) {}
        if (n <= 0) break;
        p = intern(p, n);
      }
    }
    if (skip_it) {   /* std::__1::x e std::x */
      t = t->next->next;
      continue;
    }
    if (!is_namespace(cand) && !pre && ns_name) {
      /* nome relativo: um namespace de dentro do atual (ou de um de fora) */
      char* in = ns_name;
      char* c2 = join_name(in, t->name);
      int i;
      for (i = blk_n - 1; !is_namespace(c2) && i >= 0; i--)
        if (blk_ns[i]) c2 = join_name(blk_ns[i], t->name);
      for (i = blk_mid_n - 1; !is_namespace(c2) && i >= 0; i--) c2 = join_name(blk_mid[i], t->name);
      if (!is_namespace(c2)) {
        /* numa instancia de template os blocos de fora ja fecharam: tira as
         * partes do fim do namespace (a_b_c: a_b, a) e tenta em cada uma */
        char* p = in;
        for (;;) {
          int n;
          for (n = (int)strlen(p) - 1; n > 0 && p[n] != '_'; n--) {}
          if (n <= 0) break;
          p = intern(p, n);
          if (!is_namespace(p)) continue;   /* "std_this" nao e parte de std_this_thread */
          c2 = join_name(p, t->name);
          if (is_namespace(c2)) break;
        }
      }
      if (is_namespace(c2)) cand = c2;
    }
    if (!is_namespace(cand) && !pre) {
      /* ...ou de dentro de um namespace trazido por "using namespace" */
      NsName* u;
      for (u = used_ns; u; u = u->next) {
        char* c2 = join_name(u->name, t->name);
        if (is_namespace(c2)) {
          cand = c2;
          break;
        }
      }
    }
    if (!is_namespace(cand)) break;
    pre = cand;
    t = t->next->next;
  }
  if (ns) *ns = pre;
  if (pre) {
    qual_tok = t;
    qual_ns = pre;
  }
  return t;
}

static int is_typename(Token* t) {
  char* n;
  if (t->kind != TK_IDENT) return 0;
  if (namespaces && tok_punct(t->next, P_SCOPE)) {
    /* ns::Tipo: os tipos nao levam o namespace no nome */
    Token* u = skip_ns_qual(t, NULL);
    if (u != t) return u->kind == TK_IDENT && !is_keyword(u) && is_typename(u);   /* ns::Tipo, ns::Modelo<...> */
  }
  n = t->name;
  if (n == k_void || n == k_bool || n == k_bool2 || n == k_char || n == k_short || n == k_int ||
      n == k_long || n == k_signed || n == k_unsigned || n == k_struct || n == k_union ||
      n == k_enum || n == k_class || n == k_typedef || n == k_static || n == k_extern ||
      n == k_auto || n == k_register || n == k_inline || n == k_const || n == k_volatile ||
      n == k_export || n == k_float || n == k_double || n == k_noreturn || n == k_attribute ||
      n == k_extension || n == k_builtin_va || n == k_constexpr)
    return 1;
  if (n == k_typename) return 1;
  if (opt_cpp && t->len == 8 && tok_is(t, "explicit")) return 1;
  if (opt_cpp && t->len == 7 && tok_is(t, "mutable")) return 1;
  if (opt_cpp && tok_punct(t->next, '(') &&
      (tok_is(t, "decltype") || tok_is(t, "__underlying_type") || tok_is(t, "__sodos_typeof")))
    return 1;
  if (have_tmpl && tok_punct(t->next, '<') && find_tmpl_tok(t, 1)) return tmpl_id_is_type(t);
  if (!find_typedef(t)) return 0;
  if (tok_punct(t->next, P_SCOPE)) {
    /* Tipo:: so comeca uma declaracao se for o construtor/destrutor
     * (Tipo::Tipo, Tipo::~Tipo, Tipo::operator) ou um tipo de dentro da
     * classe (Tipo::Outro x). Tipo::membro e uma expressao. */
    Token* n2 = t->next->next;
    if (tok_punct(n2, '~')) return 1;
    if (n2->kind != TK_IDENT) return 0;
    return n2->name == t->name || n2->name == k_operator || find_typedef(n2) != NULL ||
           scoped_type(find_typedef(t), n2->name) != NULL || class_named(find_typedef(t), n2->name) ||
           (tok_punct(n2->next, '<') && class_tmpl(find_typedef(t), n2->name) &&
            class_tmpl(find_typedef(t), n2->name)->is_class);
  }
  return 1;
}

enum {
  S_VOID = 1 << 0, S_BOOL = 1 << 2, S_CHAR = 1 << 4, S_SHORT = 1 << 6, S_INT = 1 << 8,
  S_LONG = 1 << 10, S_OTHER = 1 << 12, S_SIGNED = 1 << 13, S_UNSIGNED = 1 << 14,
  S_FLOAT = 1 << 16, S_DOUBLE = 1 << 18
};

/* struct Nome { ... } num .cpp: e uma classe (tudo public) se tem base,
 * metodo, construtor, virtual, static ou secao de acesso. Struct de C puro
 * continua no struct_decl, que conhece packed e aligned. */
static int struct_is_class(Token* t) {
  int d = 0;
  int par = 0;
  if (t->kind != TK_IDENT || is_keyword(t)) return 0;
  t = t->next;
  if (tok_is(t, "final") && (tok_punct(t->next, '{') || tok_punct(t->next, ':'))) return 1;   /* struct X final { */
  if (tok_punct(t, ':')) return 1;
  if (!tok_punct(t, '{')) return 0;
  for (;; t = t->next) {
    if (t->kind == TK_EOF) return 0;
    if (tok_punct(t, '{')) d++;
    else if (tok_punct(t, '}')) {
      if (--d == 0) return 0;
    } else if (tok_punct(t, '(')) par++;
    else if (tok_punct(t, ')')) par--;
    if (d != 1 || par != 0) continue;
    if (tok_punct(t, '~')) return 1;
    if (tok_punct(t, ']') && tok_punct(t->next, '{')) return 1;   /* campo v[N]{} */
    if (t->kind != TK_IDENT) continue;
    if (t->name == k_public || t->name == k_private || t->name == k_protected ||
        t->name == k_virtual || t->name == k_static || t->name == k_operator || t->name == k_template ||
        t->name == k_typedef || tok_is(t, "using"))
      return 1;
    if (!is_keyword(t) && tok_punct(t->next, '(')) return 1;   /* nome( : metodo ou construtor */
    if (!is_keyword(t) && (tok_punct(t->next, '=') || tok_punct(t->next, '{'))) return 1;   /* campo com valor inicial */
    if (have_tmpl && tok_punct(t->next, '<') && find_tmpl_tok(t, 1)) return 1;   /* campo Vec<int> */
    if (!is_keyword(t)) {
      /* campo que e objeto com construtor ou destrutor: a struct precisa dos seus */
      Type* td = find_typedef(t);
      if (td && td->is_class && (ctor_head(td) || find_dtor_up(td))) return 1;
    }
  }
}

static Type* class_root(Type* t);

static Type* declspec(Token** rest, Token* tok, VarAttr* attr) {
  Type* ty = ty_int;
  int counter = 0;
  int q_const = 0;
  int q_vol = 0;
  int defer_arg = targ_defer;   /* este tipo e um argumento de template: nao precisa ficar completo */
  int force = 0;   /* depois de "typename": o que vem e um tipo, mesmo que nao pareca */
  int was_tn = 0;  /* o tipo que esta sendo lido veio depois de "typename" */
  targ_defer = 0;
  if (opt_cpp && tok_punct(tok, P_SCOPE) && is_typename(tok->next)) tok = tok->next;   /* ::Tipo */
  while (is_typename(tok) || (force && tok->kind == TK_IDENT && !counter)) {
    char* n;
    Type* td;
    if (namespaces && tok_punct(tok->next, P_SCOPE)) tok = skip_ns_qual(tok, NULL);
    if (tok->name == k_typename || (opt_cpp && tok->len == 8 && tok_is(tok, "explicit")) ||
        (opt_cpp && tok->len == 7 && tok_is(tok, "mutable"))) {
      /* typename T::tipo so avisa que e um tipo; explicit nao muda nada aqui */
      if (tok->name == k_typename) force = 1;
      tok = tok->next;
      if (force && tok_punct(tok, P_SCOPE)) tok = tok->next;   /* typename ::std::X */
      if (force && namespaces && tok_punct(tok->next, P_SCOPE)) tok = skip_ns_qual(tok, NULL);
      continue;
    }
    was_tn = force;
    force = 0;
    if (opt_cpp && tok_punct(tok->next, '(') && tok_is(tok, "__underlying_type")) {
      /* o inteiro por baixo de um enum: aqui e sempre o proprio tipo ou int */
      if (counter) break;
      ty = type_name(&tok, tok->next->next);
      tok = skip(tok, ')');
      if (ty->kind == TY_ENUM) ty = ty_int;
      counter += S_OTHER;
      continue;
    }
    if (opt_cpp && tok_punct(tok->next, '(') && tok_is(tok, "__sodos_typeof")) {
      /* __sodos_typeof(tipo ou expr): o tipo, sem referencia nem const (para o
       * __uuidof dos headers do Windows, que aceita os dois) */
      TempUse* mark = temps;
      if (counter) break;
      if (ph_mode) {
        tok = skip_balanced(tok->next);
        ty = dep_type();
      } else if (is_typename(tok->next->next)) {
        ty = type_name(&tok, tok->next->next);
        tok = skip(tok, ')');
      } else {
        Node* e = expr(&tok, tok->next->next);
        tok = skip(tok, ')');
        add_type(e);
        temps = mark;
        ty = e->ty;
      }
      if (is_struct(ty)) ty = class_root(ty);
      counter += S_OTHER;
      continue;
    }
    if (opt_cpp && tok_punct(tok->next, '(') && tok_is(tok, "decltype")) {
      /* decltype(expr): o tipo da expressao, que nao e avaliada */
      TempUse* mark = temps;
      Node* e;
      if (counter) break;
      if (ph_mode) {   /* num molde a expressao ainda nao tem tipo */
        tok = skip_balanced(tok->next);
        ty = dep_type();
        ty = scope_suffix(&tok, tok, ty);   /* decltype(...)::tipo */
        counter += S_OTHER;
        continue;
      }
      e = expr(&tok, tok->next->next);
      tok = skip(tok, ')');
      add_type(e);
      temps = mark;
      ty = e->ty;
      /* a expressao e uma referencia (variavel T& ou chamada que devolve T&): o tipo e T& */
      if (e->kind == ND_DEREF && e->lhs->ty && e->lhs->ty->kind == TY_PTR && e->lhs->ty->is_ref) ty = e->lhs->ty;
      if (tok_punct(tok, P_SCOPE) && is_struct(ty)) ty = scope_suffix(&tok, tok, ty);   /* decltype(...)::tipo */
      counter += S_OTHER;
      continue;
    }
    if (have_tmpl && tok_punct(tok->next, '<') && find_tmpl_tok(tok, 1)) {
      /* Classe<args>, e talvez Classe<args>::Tipo */
      if (counter) break;
      if ((attr && attr->is_typedef && inst_depth > 0 && cur_class && !ph_mode) || (defer_arg && !ph_mode)) {
        /* typedef X<A> nome; dentro de uma classe: nao instancia X<A> agora
         * (pode precisar de um typedef desta classe que vem depois) */
        Tmpl* dt = find_tmpl_tok(tok, 1);
        Token* at = tok;
        TArg* das = parse_targs(&tok, tok->next->next, dt, 0);
        inst_defer = !tok_punct(tok, P_SCOPE) && !dt->alias;
        ty = tmpl_apply(dt, das, at);
        inst_defer = 0;
      } else
      ty = tmpl_type(&tok, tok);
      ty = scope_suffix(&tok, tok, ty);
      if (was_tn && !ph_mode && tok_punct(tok, P_SCOPE) && tok->next->kind == TK_IDENT && is_struct(ty) &&
          !ty->tparam && !has_ph(ty) && !class_named(ty, tok->next->name))
        error_tok(tok->next, "'%s' nao e um tipo de dentro de '%s'", tok->next->name,
                  class_root(ty)->tag_name ? class_root(ty)->tag_name : "?");   /* typename X<a>::nome */
      if (!(attr && attr->is_typedef) && !ph_mode) want(ty, tok);   /* X<a>::tipo pode ter ficado so declarado */
      counter += S_OTHER;
      continue;
    }
    /* Classe::Tipo: o tipo declarado dentro da classe; sem ele, um global */
    if (tok_punct(tok->next, P_SCOPE) && tok->next->next->kind == TK_IDENT && find_typedef(tok) &&
        tok->next->next->name != tok->name && tok->next->next->name != k_operator &&
        !class_named(find_typedef(tok), tok->next->next->name)) {
      Type* base0 = find_typedef(tok);
      Token* after;
      Type* st = scope_suffix(&after, tok->next, base0);
      if (st != base0 || after != tok->next) {   /* o tipo de dentro pode ser a propria classe (ratio<>::type) */
        if (counter) break;
        ty = st;
        if (!(attr && attr->is_typedef) && !ph_mode) want(ty, tok);
        tok = after;
        counter += S_OTHER;
        continue;
      }
      if (find_typedef(tok->next->next) && !counter) tok = tok->next->next;
      else if (counter) break;   /* Tipo Classe::Nome(...): o metodo Nome da Classe, nao o tipo Nome */
      else if (was_tn && !ph_mode && is_struct(base0) && !base0->tparam && !has_ph(base0))
        error_tok(tok->next->next, "'%s' nao e um tipo de dentro de '%s'", tok->next->next->name,
                  class_root(base0)->tag_name ? class_root(base0)->tag_name : "?");
    }
    n = tok->name;
    if (n == k_constexpr) {
      /* constexpr: constante com ligacao interna (variavel) ou inline (funcao) */
      if (attr) attr->is_static = attr->is_inline = attr->is_constexpr = 1;
      tok = tok->next;
      continue;
    }
    if (n == k_typedef || n == k_static || n == k_extern || n == k_inline || n == k_export ||
        n == k_auto || n == k_register || n == k_noreturn) {
      if (!attr) error_tok(tok, "classe de armazenamento nao permitida aqui");
      if (n == k_auto && opt_cpp) attr->is_auto = 1;
      if (n == k_typedef) attr->is_typedef = 1;
      else if (n == k_static) attr->is_static = attr->static_kw = 1;
      else if (n == k_extern) attr->is_extern = 1;
      else if (n == k_inline) attr->is_inline = 1;
      else if (n == k_export) attr->is_export = 1;
      tok = tok->next;
      continue;
    }
    if (n == k_const || n == k_volatile || n == k_extension) {
      if (n == k_const) q_const = 1;
      else if (n == k_volatile) q_vol = 1;
      tok = tok->next;
      continue;
    }
    if (n == k_attribute) {
      tok = skip_attribute(tok);
      continue;
    }
    td = find_typedef(tok);
    if (n == k_struct || n == k_union || n == k_enum || n == k_class || td || n == k_builtin_va) {
      if (counter) break;
      if (n == k_struct && opt_cpp && struct_is_class(tok->next)) ty = class_decl(&tok, tok->next, 1);
      else if (n == k_struct) ty = struct_decl(&tok, tok->next, 0);
      else if (n == k_union) ty = struct_decl(&tok, tok->next, 1);
      else if (n == k_class) ty = class_decl(&tok, tok->next, 0);
      else if (n == k_enum) ty = enum_specifier(&tok, tok->next);
      else if (n == k_builtin_va) {
        ty = pointer_to(ty_char);
        tok = tok->next;
      } else {
        ty = td;
        /* typedef de uma instancia pedida quando o template so estava declarado
         * (typedef basic_string<char> string;): agora pode ter corpo */
        if (opt_cpp && is_struct(td) && td->tmpl && !td->is_complete) need_complete(td, tok);
        tok = tok->next;
      }
      counter += S_OTHER;
      continue;
    }
    if (n == k_void) counter += S_VOID;
    else if (n == k_bool || n == k_bool2) counter += S_BOOL;
    else if (n == k_char) counter += S_CHAR;
    else if (n == k_short) counter += S_SHORT;
    else if (n == k_int) counter += S_INT;
    else if (n == k_long) counter += S_LONG;
    else if (n == k_float) counter += S_FLOAT;
    else if (n == k_double) counter += S_DOUBLE;
    else if (n == k_signed) counter |= S_SIGNED;
    else if (n == k_unsigned) counter |= S_UNSIGNED;
    switch (counter) {
      case S_VOID: ty = ty_void; break;
      case S_BOOL: ty = ty_bool; break;
      case S_CHAR: ty = ty_char; break;
      case S_SIGNED + S_CHAR: ty = opt_cpp ? ty_schar : ty_char; break;
      case S_UNSIGNED + S_CHAR: ty = ty_uchar; break;
      case S_SHORT: case S_SHORT + S_INT: case S_SIGNED + S_SHORT:
      case S_SIGNED + S_SHORT + S_INT: ty = ty_short; break;
      case S_UNSIGNED + S_SHORT: case S_UNSIGNED + S_SHORT + S_INT: ty = ty_ushort; break;
      case S_INT: case S_SIGNED: case S_SIGNED + S_INT: ty = ty_int; break;
      case S_UNSIGNED: case S_UNSIGNED + S_INT: ty = ty_uint; break;
      case S_LONG: case S_LONG + S_INT: case S_SIGNED + S_LONG:
      case S_SIGNED + S_LONG + S_INT: ty = ty_long; break;
      case S_UNSIGNED + S_LONG: case S_UNSIGNED + S_LONG + S_INT: ty = ty_ulong; break;
      case S_LONG + S_LONG: case S_LONG + S_LONG + S_INT: case S_SIGNED + S_LONG + S_LONG:
      case S_SIGNED + S_LONG + S_LONG + S_INT: ty = ty_llong; break;
      case S_UNSIGNED + S_LONG + S_LONG: case S_UNSIGNED + S_LONG + S_LONG + S_INT:
        ty = ty_ullong; break;
      case S_FLOAT: ty = ty_float; break;
      case S_DOUBLE: ty = ty_double; break;
      case S_LONG + S_DOUBLE: ty = opt_cpp ? ty_ldouble : ty_double; break;
      default: error_tok(tok, "tipo invalido");
    }
    tok = tok->next;
  }
  if (opt_cpp && attr && attr->is_auto && !counter && !q_const && !q_vol) ty = ty_auto;
  if (opt_cpp && (q_const || q_vol)) {
    /* num .cpp o const faz parte do tipo: uma copia marcada do tipo sem const */
    ty = copy_type(ty);
    if (q_const) ty->is_const = 1;
    if (q_vol) ty->is_volatile = 1;
  }
  *rest = tok;
  return ty;
}

/* ---------- C++: assinatura dos parametros ---------- */
/* Tipo de classe sem as copias do copy_type: e nele que ficam a base, a
 * vtable e o nome. */
static Type* class_root(Type* t) {
  while (t && is_struct(t) && t->origin && is_struct(t->origin)) t = t->origin;
  return t;
}

static void sig_type2(Buf* b, Type* t, int top);

/* a letra do tipo, com K na frente de cada parte const */
static void sig_type(Buf* b, Type* t) { sig_type2(b, t, 0); }

/* top: o const do proprio tipo nao conta (f(const int) e f(int)) */
static void sig_type2(Buf* b, Type* t, int top) {
  char tmp[40];
  Type* r;
  if (t->is_const && !top) buf_byte(b, 'K');
  if (t->is_volatile && !top) buf_byte(b, 'V');
  if (t->mp_cls) {
    buf_byte(b, 'M');
    sig_type(b, t->mp_cls);
    sig_type(b, t->mp_ty);
    return;
  }
  if (t->sigc) {
    buf_byte(b, t->sigc);
    return;
  }
  if (opt_cpp && t->tag_name && !is_struct(t) && t->kind != TY_PTR && t->kind != TY_ARRAY && t->kind != TY_FUNC) {
    /* enum com nome: cada um e um tipo (f(CorA) e f(CorB) sao funcoes diferentes) */
    sprintf(tmp, "E%d", (int)strlen(t->tag_name));
    buf_add(b, tmp, (int)strlen(tmp));
    buf_add(b, t->tag_name, (int)strlen(t->tag_name));
    return;
  }
  switch (t->kind) {
    case TY_VOID: buf_byte(b, 'v'); return;
    case TY_BOOL: buf_byte(b, 'b'); return;
    case TY_CHAR: buf_byte(b, t->is_unsigned ? 'h' : 'c'); return;
    case TY_SHORT: buf_byte(b, t->is_unsigned ? 't' : 's'); return;
    case TY_INT: case TY_ENUM: buf_byte(b, t->is_unsigned ? 'j' : 'i'); return;
    case TY_LONG: buf_byte(b, t->is_unsigned ? 'm' : 'l'); return;
    case TY_LLONG: buf_byte(b, t->is_unsigned ? 'y' : 'x'); return;
    case TY_FLOAT: buf_byte(b, 'f'); return;
    case TY_DOUBLE: buf_byte(b, 'd'); return;
    case TY_PTR:
      buf_byte(b, t->is_ref == 2 ? 'O' : t->is_ref ? 'R' : 'P');
      sig_type(b, t->base);
      return;
    case TY_ARRAY:
      buf_byte(b, 'P');
      sig_type(b, t->base);
      return;
    case TY_FUNC: buf_byte(b, 'F'); return;
  }
  r = class_root(t);
  if (r->tag_name) {
    char* ln = link_name(r);
    sprintf(tmp, "%d", (int)strlen(ln));
    buf_add(b, tmp, (int)strlen(tmp));
    buf_add(b, ln, (int)strlen(ln));
  } else {
    sprintf(tmp, "S%d_", r->size);
    buf_add(b, tmp, (int)strlen(tmp));
  }
}

/* assinatura do tipo como valor: o const de fora nao conta */
static char* type_sig(Type* t) {
  Buf b;
  memset(&b, 0, sizeof(b));
  sig_type2(&b, t, 1);
  return intern(b.p, b.len);
}

/* assinatura inteira, com o const de fora (argumento de template) */
static char* full_sig(Type* t) {
  Buf b;
  memset(&b, 0, sizeof(b));
  sig_type(&b, t);
  return intern(b.p, b.len);
}

/* o tipo sem const/volatile de fora */
static Type* unqual(Type* t) {
  while ((t->is_const || t->is_volatile) && t->origin) t = t->origin;
  return t;
}

/* Parametros de uma funcao, sem o this: "v" para nenhum, "z" no fim se
 * aceita mais (...). Vai no nome do simbolo das sobrecargas. O cc nao guarda
 * const, entao f(char*) e f(const char*) sao a mesma funcao. */
static char* sig_of(Type* fn) {
  Buf b;
  Type* p = fn->params;
  memset(&b, 0, sizeof(b));
  if (p && p->name && p->name->name == k_this) p = p->next;
  if (!p) buf_byte(&b, 'v');
  for (; p; p = p->next) sig_type2(&b, p, 1);
  if (fn->is_variadic) buf_byte(&b, 'z');
  if (fn->is_const_fn) buf_byte(&b, 'K');   /* f() e f() const sao duas funcoes */
  return intern(b.p, b.len);
}

/* ---------- C++: operadores ---------- */
/* O operador vira uma funcao de nome operator_<sufixo> (metodo:
 * Classe_operator_<sufixo>), com as sobrecargas de sempre. */
static const char* op_suffix(int p) {
  switch (p) {
    case '+': return "add";
    case '-': return "sub";
    case '*': return "mul";
    case '/': return "div";
    case '%': return "mod";
    case '&': return "and";
    case '|': return "or";
    case '^': return "xor";
    case '~': return "not";
    case '!': return "lnot";
    case '<': return "lt";
    case '>': return "gt";
    case '=': return "assign";
    case ',': return "comma";
    case P_EQ: return "eq";
    case P_NE: return "ne";
    case P_LE: return "le";
    case P_GE: return "ge";
    case P_SHL: return "shl";
    case P_SHR: return "shr";
    case P_LAND: return "land";
    case P_LOR: return "lor";
    case P_INC: return "inc";
    case P_DEC: return "dec";
    case P_ARROW: return "arrow";
    case P_ADD_EQ: return "add_eq";
    case P_SUB_EQ: return "sub_eq";
    case P_MUL_EQ: return "mul_eq";
    case P_DIV_EQ: return "div_eq";
    case P_MOD_EQ: return "mod_eq";
    case P_AND_EQ: return "and_eq";
    case P_OR_EQ: return "or_eq";
    case P_XOR_EQ: return "xor_eq";
    case P_SHL_EQ: return "shl_eq";
    case P_SHR_EQ: return "shr_eq";
  }
  return NULL;
}

static char* op_fn_name(const char* suffix) {
  char* s = format("operator_%s", suffix);
  return intern(s, (int)strlen(s));
}

/* tok esta em "operator": devolve o nome da funcao e para depois do simbolo.
 * "operator tipo" (conversao) devolve o tipo em *conv. */
static Token* operator_name(Token** rest, Token* tok, Type** conv) {
  Token* op = tok->next;
  const char* sfx = NULL;
  *conv = NULL;
  have_ops = 1;
  if (op->kind == TK_STR && op->next->kind == TK_IDENT) {
    /* operator "" sufixo: literal definido pelo usuario; aqui so a funcao */
    *rest = op->next->next;
    return named_tok(tok, op_fn_name(format("lit_%s", op->next->name)));
  }
  if (op->kind == TK_PUNCT) {
    if (op->punct == '(') {
      *rest = skip(op->next, ')');
      return named_tok(tok, op_fn_name("call"));
    }
    if (op->punct == '[') {
      *rest = skip(op->next, ']');
      return named_tok(tok, op_fn_name("index"));
    }
    sfx = op_suffix(op->punct);
    if (!sfx) error_tok(op, "operador que nao pode ser redefinido");
    *rest = op->next;
    return named_tok(tok, op_fn_name(sfx));
  }
  if (is_kw(op, k_new) || is_kw(op, k_delete)) {
    /* operator new, new[], delete, delete[]: funcoes comuns com esses nomes */
    int arr = tok_punct(op->next, '[') && tok_punct(op->next->next, ']');
    *rest = arr ? op->next->next->next : op->next;
    return named_tok(tok, op_fn_name(is_kw(op, k_new) ? (arr ? "new_arr" : "new") : (arr ? "delete_arr" : "delete")));
  }
  {
    Type* ty = declspec(&op, op, NULL);
    char* s;
    op = pointers(op, &ty);
    s = format("operator_to_%s", type_sig(ty));
    *conv = ty;
    *rest = op;
    return named_tok(tok, intern(s, (int)strlen(s)));
  }
}

/* Pula o valor padrao de um parametro: ate a ',' ou o ')' do mesmo nivel. */
static Token* skip_default(Token* tok) {
  int d = 0;
  for (;;) {
    if (tok->kind == TK_EOF) error_tok(tok, "fim inesperado no valor padrao");
    if (tok_punct(tok, '(') || tok_punct(tok, '[') || tok_punct(tok, '{')) d++;
    else if (tok_punct(tok, ')') || tok_punct(tok, ']') || tok_punct(tok, '}')) {
      if (d == 0) return tok;
      d--;
    } else if (tok_punct(tok, ',') && d == 0) return tok;
    tok = tok->next;
  }
}

/* C++: "const" e "noexcept" depois da lista de parametros nao mudam nada aqui. */
static Token* fn_quals(Token* tok, Type* fn) {
  if (opt_c_only) return tok;
  while (is_kw(tok, k_const) || is_kw(tok, k_volatile) || tok_punct(tok, '&') || tok_punct(tok, P_LAND) ||
         (tok->kind == TK_IDENT && tok_is(tok, "noexcept")) ||
         (opt_cpp && is_kw(tok, k_throw) && tok_punct(tok->next, '('))) {
    if (is_kw(tok, k_const)) fn->is_const_fn = 1;
    if (is_kw(tok, k_throw)) {
      tok = skip_balanced(tok->next);   /* throw() / throw(Tipo): a forma antiga do noexcept */
      continue;
    }
    /* "&" e "&&" depois dos parametros (so para objeto variavel/temporario): o cc nao distingue */
    if ((tok_punct(tok, '&') || tok_punct(tok, P_LAND)) && !opt_cpp) break;
    if (tok_is(tok, "noexcept") && tok_punct(tok->next, '(')) {
      tok = skip_balanced(tok->next);   /* noexcept(expr) */
      continue;
    }
    tok = tok->next;
  }
  if (opt_cpp && tok_punct(tok, P_ARROW)) {
    /* auto f(...) -> tipo: o tipo de retorno escrito no fim. Ele enxerga os
     * parametros: -> decltype(a.metodo(b)) */
    Type* p;
    enter_scope();
    for (p = fn->params; p; p = p->next) {
      Obj* o;
      if (!p->name || p->name->kind != TK_IDENT) continue;
      o = (Obj*)xalloc((int)sizeof(Obj));
      o->name = p->name->name;
      o->ty = p;
      o->is_local = 1;
      o->sym = -1;
      push_scope(o->name)->var = o;
    }
    fn->base = type_name(&tok, tok->next);
    leave_scope();
  }
  return tok;
}

static Type* func_params(Token** rest, Token* tok, Type* ty) {
  Type head;
  Type* cur = &head;
  int variadic = 0;
  Type* fn;
  NsName* epacks = NULL;
  head.next = NULL;
  if (is_kw(tok, k_void) && tok_punct(tok->next, ')')) {
    fn = func_type(ty);
    *rest = fn_quals(tok->next->next, fn);
    return fn;
  }
  if (tok_punct(tok, ')')) {
    fn = func_type(ty);
    fn->no_proto = !opt_cpp;   /* num .cpp, f() e f(void) */
    *rest = fn_quals(tok->next, fn);
    return fn;
  }
  while (!tok_punct(tok, ')')) {
    Type* t;
    Type* base;
    Token* name;
    Token* def = NULL;
    if (cur != &head) tok = skip(tok, ',');
    if (tok_punct(tok, P_ELLIPSIS)) {
      variadic = 1;
      tok = tok->next;
      break;
    }
    if (opt_cpp) {
      /* "Tipos&&... nome": um parametro por elemento do pacote Tipos */
      Token* end;
      Token* dots = NULL;
      Token* prev = NULL;
      Token* u;
      int d = 0;
      for (end = tok;; prev = end, end = end->next) {
        if (end->kind == TK_EOF) error_tok(tok, "falta ')'");
        if (tok_punct(end, '(') || tok_punct(end, '[')) d++;
        else if (tok_punct(end, ')') || tok_punct(end, ']')) {
          if (d == 0) break;
          d--;
        } else if (tok_punct(end, '<') && lt_opens(prev)) d++;
        else if (tok_punct(end, '>') && d > 0) d--;
        else if (tok_punct(end, P_SHR) && d > 1) d -= 2;
        else if (d == 0 && (tok_punct(end, ',') || tok_punct(end, '='))) break;
        else if (d == 0 && tok_punct(end, P_ELLIPSIS)) dots = end;
      }
      if (dots) {
        /* copia dos tokens do parametro sem o "..." */
        Token h2;
        Token* c2 = &h2;
        VarScope* pv = NULL;
        TArg* e;
        int i = 0;
        h2.next = NULL;
        for (u = tok; u != end; u = u->next) {
          Token* c;
          if (u == dots) continue;
          c = (Token*)xalloc((int)sizeof(Token));
          *c = *u;
          c2 = c2->next = c;
        }
        c2->next = end;
        for (u = tok; u != dots && !pv; u = u->next)
          if (u->kind == TK_IDENT) {
            VarScope* v = find_var(u);
            if (v && v->is_pack) pv = v;
          }
        if (!pv) error_tok(dots, "'...' sem um pacote de parametros");
        if (!pv->pack && c2 != &h2 && c2->kind == TK_IDENT && !is_keyword(c2)) {
          /* pacote vazio: nenhum parametro, mas o nome existe (sizeof...(a), f(a...)) */
          NsName* en = (NsName*)xalloc((int)sizeof(NsName));
          en->name = c2->name;
          en->next = epacks;
          epacks = en;
        }
        for (e = (TArg*)pv->pack; e; e = e->next, i++) {
          Token* r;
          enter_scope();
          for (u = tok; u != dots; u = u->next)
            if (u->kind == TK_IDENT) {
              VarScope* v = find_var(u);
              if (v && v->is_pack) {
                TArg* x = (TArg*)v->pack;
                int k;
                for (k = 0; k < i && x; k++) x = x->next;
                if (x) bind_one(u->name, x);
              }
            }
          base = declspec(&r, h2.next, NULL);
          t = declarator(&r, r, base);
          leave_scope();
          if (t->kind == TY_ARRAY) t = pointer_to(t->base);
          cur = cur->next = copy_type(t);
          if (e->pack_ph) {
            cur->is_ppack = 1;   /* molde: casa com o resto dos argumentos */
          } else if (t->name) {
            char* nn = format("%s#%d", t->name->name, i);
            cur->pack_base = t->name->name;
            cur->name = named_tok(t->name, intern(nn, (int)strlen(nn)));
          }
        }
        tok = end;
        continue;
      }
    }
    base = declspec(&tok, tok, NULL);
    t = declarator(&tok, tok, base);
    name = t->name;
    if (t->kind == TY_ARRAY) {
      t = pointer_to(t->base);
      t->name = name;
    } else if (t->kind == TY_FUNC) {
      t = pointer_to(t);
      t->name = name;
    }
    if (!opt_c_only && tok_punct(tok, '=')) {
      def = tok->next;
      tok = skip_default(def);
    }
    cur = cur->next = copy_type(t);
    cur->def_tok = def;
  }
  fn = func_type(ty);
  fn->params = head.next;
  fn->epacks = epacks;
  fn->is_variadic = variadic;
  *rest = fn_quals(skip(tok, ')'), fn);
  return fn;
}

static Type* array_dimensions(Token** rest, Token* tok, Type* ty) {
  Node* n;
  int len;
  while (is_kw(tok, k_static) || is_kw(tok, k_const)) tok = tok->next;
  if (tok_punct(tok, ']')) {
    ty = type_suffix(rest, tok->next, ty);
    return array_of(ty, -1);
  }
  n = conditional(&tok, tok);
  tok = skip(tok, ']');
  len = (int)eval(n);
  if (len < 0) error_tok(n->tok, "tamanho de array negativo");
  ty = type_suffix(rest, tok, ty);
  return array_of(ty, len);
}

static Type* type_suffix(Token** rest, Token* tok, Type* ty) {
  if (tok_punct(tok, '(')) return func_params(rest, tok->next, ty);
  if (tok_punct(tok, '[')) return array_dimensions(rest, tok->next, ty);
  *rest = tok;
  return ty;
}

static Token* pointers(Token* tok, Type** ty) {
  for (;;) {
    Token* op = tok;
    if (opt_cpp && tok->kind == TK_IDENT && !is_keyword(tok) && tok_punct(tok->next, P_SCOPE) &&
        tok_punct(tok->next->next, '*') && mp_class_of(tok)) {
      /* M Classe::* : ponteiro para um campo da classe. E um inteiro com o
       * deslocamento do campo mais 1 (0 e o nullptr). */
      Type* r = copy_type(ty_long);
      r->mp_cls = class_root(mp_class_of(tok));
      r->mp_ty = *ty;
      *ty = r;
      tok = tok->next->next->next;
    } else if (consume(&tok, tok, '*')) {
      if ((*ty)->is_ref && !err_soft && !inst_depth) error_tok(op, "ponteiro para referencia nao e suportado");
      if ((*ty)->is_ref) error_tok(op, "ponteiro para referencia");
      *ty = pointer_to(*ty);
    } else if (consume(&tok, tok, '&') || (!opt_c_only && consume(&tok, tok, P_LAND))) {
      Type* r;
      if ((*ty)->is_ref) {
        /* referencia de referencia (T&& com T = int&) colapsa: so && de && continua && */
        if ((*ty)->is_ref == 2 && tok_punct(op, '&')) {
          r = copy_type(*ty);
          r->is_ref = 1;
          *ty = r;
        }
      } else {
        /* nao existe referencia para void (um template que tenta isso e descartado) */
        if ((*ty)->kind == TY_VOID) error_tok(op, "referencia para void");
        r = pointer_to(*ty);
        r->is_ref = tok_punct(op, P_LAND) ? 2 : 1;   /* 2: T&&, que prefere um valor temporario */
        *ty = r;
      }
    } else {
      break;
    }
    while (is_kw(tok, k_const) || is_kw(tok, k_volatile) || is_kw(tok, k_attribute)) {
      if (is_kw(tok, k_attribute)) {
        tok = skip_attribute(tok);
        continue;
      }
      if (opt_cpp && is_kw(tok, k_const)) (*ty)->is_const = 1;   /* T* const */
      tok = tok->next;
    }
  }
  return tok;
}

static int is_namespace(char* name) {
  NsName* n;
  for (n = namespaces; n; n = n->next)
    if (n->name == name) return 1;
  return 0;
}

static char* join_name(char* a, char* b) {
  char buf[4096];
  int n = snprintf(buf, sizeof(buf), "%s_%s", a, b);
  if (n < 0 || n >= (int)sizeof(buf)) error("nome longo demais");
  return intern(buf, n);
}

static Token* named_tok(Token* src, char* name) {
  Token* t = (Token*)xalloc((int)sizeof(Token));
  if (src) *t = *src;
  t->kind = TK_IDENT;
  t->name = name;
  t->next = NULL;
  return t;
}

static Type* class_type_of(Token* tok) {
  Type* t = find_typedef(tok);
  if (t && t->is_class) return t;
  t = find_tag(tok);
  if (t && t->is_class) return t;
  return NULL;
}

/* a classe de "M Classe::*" e "&Classe::campo": serve tambem a struct sem metodos */
static Type* mp_class_of(Token* tok) {
  Type* t = find_typedef(tok);
  if (t && is_struct(t)) return t;
  t = find_tag(tok);
  if (t && is_struct(t)) return t;
  return NULL;
}

static void prepend_this(Type* fn, Type* cls) {
  Type* p = copy_type(pointer_to(cls));
  p->name = named_tok(NULL, k_this);
  p->next = fn->params;
  fn->params = p;
}

/* Nome da classe nos simbolos e nas assinaturas. A classe declarada dentro
 * de outra leva o nome da de fora na frente: o __rep de basic_string<char>
 * nao e o de basic_string<wchar_t>. */
static char* link_name(Type* cls) {
  Type* r = class_root(cls);
  if (!r->tag_name) return NULL;
  if (!r->outer || !class_root(r->outer)->tag_name) {
    /* classe de namespace: o namespace vai na frente (std::experimental::X nao e std::X);
     * "std" fica de fora, que e onde esta quase tudo */
    if (!r->cns || r->tmpl || !strcmp(r->cns, "std")) return r->tag_name;
    if (!r->link_tag) r->link_tag = join_name(r->cns, r->tag_name);
    return r->link_tag;
  }
  if (!r->link_tag) r->link_tag = join_name(link_name(r->outer), r->tag_name);
  return r->link_tag;
}

/* instancia de um construtor-template: o numero do template entra no nome
 * (dois templates podem dar os mesmos parametros e nao sao a mesma funcao) */
static char* method_tag;

static char* mangle_method(Type* cls, int kind, char* name) {
  char buf[2048];
  int n;
  char* cn;
  if (!cls || !cls->tag_name) error("classe sem nome");
  cn = link_name(cls);
  if (kind == MK_CTOR) n = snprintf(buf, sizeof(buf), "%s__ctor%s", cn, method_tag ? method_tag : "");
  else if (kind == MK_DTOR) n = snprintf(buf, sizeof(buf), "%s__dtor", cn);
  else n = snprintf(buf, sizeof(buf), "%s_%s", cn, name);
  if (n < 0 || n >= (int)sizeof(buf)) error("nome de metodo longo demais");
  return intern(buf, n);
}

static int mem_data(Member* m) {
  return m && !m->is_method && !m->is_ctor && !m->is_dtor && !m->is_static;
}

/* Class::nome ou ns::nome. Devolve o tipo ja com 'this' se for metodo. */
static Type* qualified_declarator(Token** rest, Token* tok, Type* ty, Type* cls, char* qns) {
  int kind = MK_FN;
  Token* name;
  char* sym;
  int qualified = 1;
  if (tok_punct(tok, '~')) {
    kind = MK_DTOR;
    tok = tok->next;
    if (!cls || tok->kind != TK_IDENT || !class_named(cls, tok->name))
      error_tok(tok, "destrutor invalido");
    name = tok;
    tok = tok->next;
    ty = ty_void;
  } else if (is_kw(tok, k_operator)) {
    Type* conv;
    name = operator_name(&tok, tok, &conv);
    if (conv) ty = conv;
  } else {
    name = tok;
    if (name->kind != TK_IDENT || is_keyword(name)) error_tok(name, "esperava um nome");
    tok = tok->next;
    if (cls && class_named(cls, name->name)) {
      kind = MK_CTOR;
      ty = ty_void;
    }
  }
  if (!tok_punct(tok, '(')) {
    /* Classe::variavel: a definicao de um membro static */
    if (!cls || kind != MK_FN) error_tok(tok, "esperava '('");
    ty = type_suffix(&tok, tok, ty);
    if (!is_struct(ty) && ty->kind != TY_ENUM) ty = copy_type(ty);
    ty->name = named_tok(name, join_name(link_name(cls), name->name));
    pend_cls = NULL;
    pend_kind = 0;
    raw_symbol = 1;
    *rest = tok;
    return ty;
  }
  {
    /* os parametros de Classe::metodo(...) ja enxergam os tipos de dentro da classe */
    Type* save_cc = cur_class;
    Scope* save_sc = scope;
    if (cls) cur_class = cls;
    if (cls && opt_cpp && class_root(cls)->cscope) {
      /* ...inclusive enums e apelidos, que so existem no escopo do corpo da classe */
      Scope* s;
      Scope* cs = (Scope*)class_root(cls)->cscope;
      for (s = scope; s && s != cs; s = s->next) {}
      if (!s) scope = cs;
    }
    ty = type_suffix(&tok, tok, ty);
    scope = save_sc;
    cur_class = save_cc;
  }
  if (ty->kind != TY_FUNC) error_tok(name, "esperava uma funcao");
  if (cls && ty->no_proto) ty->no_proto = 0; /* C++: () e lista vazia */
  if (cls) {
    Member* sm = kind == MK_FN ? find_member_deep(cls, name) : NULL;
    sym = mangle_method(cls, kind, name->name);
    if (!(sm && sm->is_method && sm->is_static)) prepend_this(ty, cls);
    pend_cls = cls;
    pend_kind = kind;
  } else {
    sym = join_name(qns, name->name);
    pend_cls = NULL;
    pend_kind = 0;
  }
  if (!is_struct(ty) && ty->kind != TY_ENUM) ty = copy_type(ty);
  ty->name = named_tok(name, sym);
  raw_symbol = qualified;
  *rest = tok;
  return ty;
}

/* "(" que abre um declarador aninhado, e nao a lista de parametros:
 * (*f)(...), (nome), e (__attribute__((ms_abi)) *f)(...) do UEFI */
static int nested_paren(Token* t) {
  Token* x;
  if (!tok_punct(t, '(')) return 0;
  x = t->next;
  while (is_kw(x, k_attribute)) {
    int depth = 0;
    x = x->next;
    do {
      if (tok_punct(x, '(')) depth++;
      else if (tok_punct(x, ')')) depth--;
      else if (x->kind == TK_EOF) return 0;
      x = x->next;
    } while (depth > 0);
  }
  if (x != t->next) return tok_punct(x, '*');
  return !is_typename(x) && !tok_punct(x, ')');
}

/* ms_abi visto nos atributos: marca a funcao (ou a apontada) */
static void apply_msabi(Type* ty) {
  Type* t = ty;
  if (!at_msabi) return;
  while (t && t->kind == TY_PTR) t = t->base;
  if (t && t->kind == TY_FUNC) {
    t->is_msabi = 1;
    at_msabi = 0;
  }
}

/* o nome, aqui, e uma variavel ou um campo da classe (e nao so um tipo de mesmo nome)? */
static int names_value(Token* t) {
  VarScope* v;
  if (t->kind != TK_IDENT || is_keyword(t)) return 0;
  if (cur_class && cur_fn) {
    Member* m = find_member_deep(cur_class, t);
    if (m && !m->is_method) return 1;
  }
  v = find_var(t);
  return v && v->var != NULL;
}

/* Classe::Tipo::valor / Classe::constante / Enum::valor: o nome com "::" acaba
 * num valor (e nao num tipo)? Decide "T x(Classe::Enum::v)": objeto, nao funcao. */
static int qual_names_value(Token* t) {
  Type* c;
  if (t->kind != TK_IDENT || is_keyword(t) || !tok_punct(t->next, P_SCOPE)) return 0;
  c = class_type_of(t);
  if (!c) {
    Type* e = find_typedef(t);
    return e && !is_struct(e) && e->evals && t->next->next->kind == TK_IDENT &&
           !tok_punct(t->next->next->next, P_SCOPE);
  }
  t = t->next->next;
  for (;;) {
    Type* in;
    if (t->kind != TK_IDENT) return 0;
    if (tok_punct(t->next, '<')) return 0;   /* Classe::Modelo<...>: deixa como estava */
    in = scoped_type(c, t->name);
    if (!in) return 1;   /* nao e tipo de dentro: constante, campo static, valor de enum */
    if (!tok_punct(t->next, P_SCOPE)) return 0;
    if (!is_struct(in)) return in->evals != NULL;
    c = in;
    t = t->next->next;
  }
}

static Type* declarator(Token** rest, Token* tok, Type* ty) {
  Token* name = NULL;
  int qualified = 0;
  tok = skip_attribute(tok);   /* (EFIAPI* f)(...): atributo antes do '*' */
  tok = pointers(tok, &ty);
  tok = skip_attribute(tok);
  apply_msabi(ty);
  if (tok_punct(tok, P_SCOPE)) {
    Type* cls = ty->is_class ? ty : (ty->origin && ty->origin->is_class ? ty->origin : NULL);
    if (!cls) error_tok(tok, "'::' sem classe");
    return qualified_declarator(rest, tok->next, ty, cls, NULL);
  }
  if (nested_paren(tok)) {
    Token* start = tok;
    Type dummy;
    Type* inner;
    dummy = *ty_int;   /* so para achar o ')': (&r)[N], (*p)(...) */
    declarator(&tok, start->next, &dummy);
    tok = skip(tok, ')');
    ty = type_suffix(rest, tok, ty);
    inner = declarator(&tok, start->next, ty);
    return inner;
  }
  if (have_tmpl && tok->kind == TK_IDENT && tok_punct(tok->next, '<') && find_tmpl_tok(tok, 1)) {
    Token* at = tok;
    Type* cls = tmpl_type(&tok, tok);
    if (!tok_punct(tok, P_SCOPE)) error_tok(at, "esperava '::' depois de %s<...>", at->name);
    return qualified_declarator(rest, tok->next, ty, cls, NULL);
  }
  if (tok->kind == TK_IDENT && !is_keyword(tok) && tok_punct(tok->next, P_SCOPE)) {
    Type* cls = class_type_of(tok);
    if (cls) return qualified_declarator(rest, tok->next->next, ty, cls, NULL);
    if (opt_cpp && namespaces) {
      /* a::b::funcao(...) { }  e  a::b::Classe::metodo(...) { } */
      char* qns = NULL;
      Token* nm = skip_ns_qual(tok, &qns);
      if (qns && nm != tok) {
        Type* c2 = tok_punct(nm->next, P_SCOPE) ? class_type_of(nm) : NULL;
        if (c2) return qualified_declarator(rest, nm->next->next, ty, c2, NULL);
        return qualified_declarator(rest, nm, ty, NULL, qns);
      }
    }
    if (is_namespace(tok->name))
      return qualified_declarator(rest, tok->next->next, ty, NULL, tok->name);
    error_tok(tok, "'%s' nao e classe nem namespace", tok->name);
  }
  if (is_kw(tok, k_operator)) {
    Type* conv;
    name = operator_name(&tok, tok, &conv);
    if (conv) ty = conv;   /* operator tipo(): devolve o tipo */
  } else if (tok->kind == TK_IDENT && !is_keyword(tok)) {
    name = tok;
    tok = tok->next;
  }
  if (name && local_ctor_ok == 1 && is_struct(ty) && ty->is_class && ctor_head(ty)) brace_init_fix(tok, ty);   /* T x{a, b}; */
  if (name && local_ctor_ok == 2 && ty->is_class && tok_punct(tok, '(') &&
      (tok_punct(tok->next, ')') || is_typename(tok->next))) {
    /* no arquivo, T x() e T x(int) sao declaracoes de funcao */
  } else if (name && local_ctor_ok == 1 && opt_cpp && !is_struct(ty) && ty->kind != TY_VOID &&
             ty->kind != TY_FUNC && tok_punct(tok, '(') && !tok_punct(tok->next, ')') &&
             !is_typename(tok->next)) {
    /* int x(valor); T* p(valor); T& r(valor): valor inicial entre parenteses */
    ty = copy_type(ty);
    ty->name = name;
    raw_symbol = 0;
    *rest = tok;
    return ty;
  } else if (name && local_ctor_ok && ty->is_class && tok_punct(tok, '(')) {
    /* o primeiro argumento e um tipo? Um nome que tambem e variavel ou campo
     * daqui vale como valor (guard(mutex, ...)), e Tipo(variavel) e um
     * objeto temporario, nao um parametro */
    int first_type = is_typename(tok->next) && !tok_punct(tok->next, ')') && !(opt_cpp && names_value(tok->next)) &&
                     !(opt_cpp && qual_names_value(tok->next)) &&
                     !(opt_cpp && tok_punct(tok->next->next, '(') && names_value(tok->next->next->next));
    int ctor_call = !first_type || tok_punct(tok->next, ')');
    /* T x() e T x(1) sao construtor; T x(int) continua funcao */
    if (ctor_call && !first_type) {
      if (!is_struct(ty)) ty = copy_type(ty);
      ty->name = name;
      raw_symbol = 0;
      *rest = tok;
      return ty;
    }
  }
  ty = type_suffix(&tok, tok, ty);
  tok = skip_attribute(tok);
  apply_msabi(ty);
  /* struct/union/enum nao sao copiados: um typedef feito antes da definicao
   * completa ("typedef struct T T;") tem que ver os membros depois. O nome so
   * e lido logo em seguida por quem chamou. */
  if ((!is_struct(ty) && ty->kind != TY_ENUM) || at_aligned) ty = copy_type(ty);
  if (at_aligned) {
    ty->keep_align = 1;
    if (at_aligned > ty->align) ty->align = at_aligned;
    at_aligned = 0;
  }
  ty->name = name;
  raw_symbol = qualified;
  *rest = tok;
  return ty;
}

static Type* abstract_declarator(Token** rest, Token* tok, Type* ty) {
  tok = skip_attribute(tok);
  tok = pointers(tok, &ty);
  tok = skip_attribute(tok);
  apply_msabi(ty);
  if (nested_paren(tok)) {
    Token* start = tok;
    Type dummy;
    memset(&dummy, 0, sizeof(dummy));
    abstract_declarator(&tok, start->next, &dummy);
    tok = skip(tok, ')');
    ty = type_suffix(rest, tok, ty);
    return abstract_declarator(&tok, start->next, ty);
  }
  ty = type_suffix(rest, tok, ty);
  apply_msabi(ty);
  return ty;
}

static Type* type_name(Token** rest, Token* tok) {
  Type* ty = declspec(&tok, tok, NULL);
  return abstract_declarator(rest, tok, ty);
}

static void struct_members(Token** rest, Token* tok, Type* ty) {
  Member head;
  Member* cur = &head;
  head.next = NULL;
  while (!tok_punct(tok, '}')) {
    VarAttr attr;
    Type* base;
    int first = 1;
    memset(&attr, 0, sizeof(attr));
    base = declspec(&tok, tok, &attr);
    /* struct/union anonima dentro de outra */
    if (is_struct(base) && tok_punct(tok, ';')) {
      Member* m = (Member*)xalloc((int)sizeof(Member));
      m->ty = base;
      cur = cur->next = m;
      tok = tok->next;
      continue;
    }
    while (!consume(&tok, tok, ';')) {
      Member* m;
      if (!first) tok = skip(tok, ',');
      first = 0;
      m = (Member*)xalloc((int)sizeof(Member));
      m->ty = declarator(&tok, tok, base);
      m->name = m->ty->name;
      if (opt_cpp && tok_punct(tok, ':')) {
        /* campo de bits num .cpp: a largura e lida e ignorada (o campo ocupa o tipo inteiro) */
        conditional(&tok, tok->next);
      }
      if (tok_punct(tok, ':')) error_tok(tok, "campos de bits nao sao suportados");
      cur = cur->next = m;
    }
  }
  *rest = tok->next;
  ty->members = head.next;
}

static Type* struct_decl(Token** rest, Token* tok, int is_union) {
  Token* tag = NULL;
  Type* ty;
  Member* m;
  int offset = 0;
  int packed, aligned;
  at_packed = at_aligned = 0;
  tok = skip_attribute(tok);
  packed = at_packed;
  aligned = at_aligned;
  at_packed = at_aligned = 0;
  if (tok->kind == TK_IDENT) {
    tag = tok;
    tok = tok->next;
  }
  if (tag && !tok_punct(tok, '{')) {
    Type* t = find_tag(tag);
    *rest = tok;
    if (t) return t;
    t = struct_type();
    if (opt_cpp && cur_class && !cur_fn) t->outer = cur_class;
    t->kind = is_union ? TY_UNION : TY_STRUCT;
    t->size = -1;
    t->tag_name = tag->name;
    push_tag(tag, t);
    /* num .cpp "struct X;" ja deixa X valendo como tipo */
    if (opt_cpp && tag_name_free(tag)) push_scope(tag->name)->type_def = t;
    return t;
  }
  tok = skip(tok, '{');
  ty = NULL;
  if (tag) {
    TagScope* ts;
    for (ts = scope->tags; ts; ts = ts->next)
      if (ts->name == tag->name) {
        ty = ts->ty;
        break;
      }
    if (ty && ty->is_complete) ty = NULL; /* redefinicao em outro bloco: tipo novo */
  }
  if (!ty) {
    ty = struct_type();
    if (opt_cpp && cur_class && !cur_fn) ty->outer = cur_class;
    if (tag) push_tag(tag, ty);
  }
  ty->kind = is_union ? TY_UNION : TY_STRUCT;
  if (tag && !ty->tag_name) ty->tag_name = tag->name;
  struct_members(rest, tok, ty);
  at_packed = 0;
  *rest = skip_attribute(*rest);
  if (at_packed) packed = 1;
  if (at_aligned > aligned) aligned = at_aligned;
  at_packed = at_aligned = 0;
  ty->align = 1;
  ty->size = 0;
  for (m = ty->members; m; m = m->next) {
    int mal;
    if (!mem_data(m)) continue;
    want(m->ty, m->name ? m->name : tok);
    if (m->ty->size < 0 || (m->ty->kind == TY_ARRAY && m->ty->array_len < 0 && m->next))
      error_tok(m->name ? m->name : tok, "membro com tipo incompleto");
    mal = packed ? 1 : m->ty->align;   /* packed: sem buracos, alinhamento 1 */
    if (is_union) {
      m->offset = 0;
      ty->size = MAX(ty->size, m->ty->size);
    } else {
      offset = align_to(offset, mal);
      m->offset = offset;
      offset += m->ty->size;
    }
    ty->align = MAX(ty->align, mal);
  }
  if (aligned > ty->align) ty->align = aligned;
  if (!is_union) ty->size = offset;
  ty->size = align_to(ty->size, ty->align);
  ty->is_complete = 1;
  /* num .cpp o nome do struct ja e um tipo, se nao houver outra coisa com ele */
  if (tag && opt_cpp && tag_name_free(tag)) push_scope(tag->name)->type_def = ty;
  if (ty->copies) sync_struct(ty);
  return ty;
}

static Type* enum_specifier(Token** rest, Token* tok) {
  Type* ty = enum_type();
  Token* tag = NULL;
  int val = 0;
  int first = 1;
  int scoped = 0;
  EnumVal** elink;
  if (!opt_c_only && (is_kw(tok, k_class) || is_kw(tok, k_struct))) {
    scoped = 1;   /* enum class: os nomes so valem como Tipo::NOME */
    tok = tok->next;
  }
  if (tok->kind == TK_IDENT && !is_keyword(tok)) {
    tag = tok;
    tok = tok->next;
  }
  if (!opt_c_only && tok_punct(tok, ':')) {
    /* enum X : tipo  -- o enum passa a ser esse inteiro */
    Type* under = declspec(&tok, tok->next, NULL);
    if (!is_integer(under)) error_tok(tok, "enum precisa de um tipo inteiro");
    ty = copy_type(under);
    ty->origin = NULL;
  }
  if (tag && !tok_punct(tok, '{')) {
    Type* t = find_tag(tag);
    *rest = tok;
    if (t) return t;
    push_tag(tag, ty);
    return ty;
  }
  tok = skip(tok, '{');
  elink = &ty->evals;
  if (opt_cpp && tag) ty->tag_name = tag->name;   /* para Classe::Enum::valor */
  if (scoped) enter_scope();   /* um nome ve os anteriores so aqui dentro */
  while (!tok_punct(tok, '}')) {
    VarScope* v;
    char* name;
    if (!first) {
      tok = skip(tok, ',');
      if (tok_punct(tok, '}')) break;
    }
    first = 0;
    name = get_ident(tok);
    tok = tok->next;
    if (tok_punct(tok, '=')) val = (int)eval(conditional(&tok, tok->next));
    if (!opt_c_only) {
      EnumVal* ev = (EnumVal*)xalloc((int)sizeof(EnumVal));
      ev->name = name;
      ev->val = val;
      *elink = ev;
      elink = &ev->next;
    }
    v = push_scope(name);
    v->enum_ty = ty;
    v->enum_val = val++;
  }
  if (scoped) leave_scope();
  *rest = tok->next;
  if (tag) push_tag(tag, ty);
  /* num .cpp o nome do enum ja e um tipo, sem a palavra enum */
  if (tag && opt_cpp && tag_name_free(tag)) push_scope(tag->name)->type_def = ty;
  return ty;
}

static Member* find_special(Type* ty, int kind) {
  Member* m;
  if (!ty) return NULL;
  for (m = ty->members; m; m = m->next) {
    if (kind == MK_CTOR && m->is_ctor) return m;
    if (kind == MK_DTOR && m->is_dtor) return m;
  }
  return NULL;
}

static int ctor_needs_args(Member* ctor) {
  Type* p;
  if (!ctor || !ctor->ty || !ctor->ty->params) return 0;
  p = ctor->ty->params->next; /* o primeiro e this */
  return p != NULL;
}

static Token* skip_braces(Token* tok) {
  int d = 0;
  if (!tok_punct(tok, '{')) error_tok(tok, "esperava '{'");
  do {
    if (tok_punct(tok, '{')) d++;
    else if (tok_punct(tok, '}')) d--;
    else if (tok->kind == TK_EOF) error_tok(tok, "falta '}'");
    tok = tok->next;
  } while (d > 0);
  return tok;
}

static void layout_class(Type* ty, Token* tok) {
  Member* m;
  int offset = 0;
  ty->align = 1;
  ty->size = 0;
  for (m = ty->members; m; m = m->next) {
    if (!mem_data(m)) continue;
    if (opt_cpp && is_struct(m->ty) && m->ty->size < 0) need_complete(m->ty, m->name ? m->name : tok);
    if (opt_trace_soft && m->ty->size < 0)
      fprintf(stderr, "    membro incompleto: tipo %s kind=%d tmpl=%d origin=%d\n", full_sig(m->ty), m->ty->kind,
              m->ty->tmpl != NULL, m->ty->origin != NULL);
    if (m->ty->size < 0 || (m->ty->kind == TY_ARRAY && m->ty->array_len < 0 && m->next))
      error_tok(m->name ? m->name : tok, "membro com tipo incompleto");
    offset = align_to(offset, m->ty->align ? m->ty->align : 1);
    m->offset = offset;
    offset += m->ty->size;
    ty->align = MAX(ty->align, m->ty->align);
  }
  ty->size = align_to(offset, ty->align ? ty->align : 1);
  ty->is_complete = 1;
}

static Obj* start_method(Type* cls, Type* ft, Token* name, int kind, int access) {
  VarAttr attr;
  Obj* fn;
  Member* m;
  char* mang = mangle_method(cls, kind, name ? name->name : cls->tag_name);
  Token* nt = named_tok(name, mang);
  int seen = 0;
  memset(&attr, 0, sizeof(attr));
  if (kind == MK_CTOR && (find_special(cls, MK_CTOR) || method_tag)) seen = 1;
  if (kind == MK_DTOR && find_special(cls, MK_DTOR))
    error_tok(name, "destrutor definido duas vezes");
  if (kind == MK_FN) {
    for (m = cls->members; m; m = m->next)
      if (m->is_method && m->name && m->name->name == name->name) {
        seen = 1;
        /* o membro representa todas as versoes: vale o acesso mais aberto */
        if (access == AC_PUBLIC || (access == AC_PROTECTED && m->access == AC_PRIVATE)) m->access = access;
      }
  }
  /* Sobrecarga: a primeira versao fica com o nome de sempre (Classe_metodo)
   * e so ela entra em members; as outras vao na lista ovl_next da funcao,
   * com os parametros no nome do simbolo. */
  if (seen && !opt_cpp)
    error_tok(name, "sobrecarga de '%s' so em arquivo .cpp", name ? name->name : cls->tag_name);
  ft->name = nt;
  raw_symbol = 1;
  fn = declare_function(ft, &attr, nt);
  fn->method_cls = cls;
  fn->method_kind = kind;
  fn->ty = ft;
  if (inst_depth > 0) fn->is_static = 1;
  last_member = NULL;
  if (seen) return fn;
  m = (Member*)xalloc((int)sizeof(Member));
  last_member = m;
  m->ty = ft;
  m->name = (kind == MK_FN) ? name : NULL;
  m->is_method = kind == MK_FN;
  m->is_ctor = kind == MK_CTOR;
  m->is_dtor = kind == MK_DTOR;
  m->access = access;
  m->mangle = mang;
  m->owner = cls;
  m->next = cls->members;
  cls->members = m;
  return fn;
}

/* Classes com o mesmo nome em namespaces diferentes (std::X e
 * std::experimental::X): o nome sozinho vale a do namespace corrente (ou do
 * mais proximo em volta), e ns::X a do namespace escrito. */
typedef struct NsDup NsDup;
struct NsDup {
  NsDup* next;
  char* name;
  char* ns;
  Type* ty;
};
static NsDup* ns_dups;

static void ns_dup_add(char* name, char* ns, Type* ty) {
  NsDup* d;
  for (d = ns_dups; d; d = d->next)
    if (d->name == name && d->ns == ns) {
      d->ty = ty;
      return;
    }
  d = (NsDup*)xalloc((int)sizeof(NsDup));
  d->name = name;
  d->ns = ns;
  d->ty = ty;
  d->next = ns_dups;
  ns_dups = d;
  ns_dup_n++;
}

static Type* ns_dup_find(Token* t) {
  NsDup* d;
  char* ns;
  int any = 0;
  for (d = ns_dups; d; d = d->next)
    if (d->name == t->name) any = 1;
  if (!any) return NULL;
  if (t == qual_tok && qual_ns) {
    for (d = ns_dups; d; d = d->next)
      if (d->name == t->name && d->ns == qual_ns) return d->ty;
    return NULL;
  }
  /* o namespace corrente e os de fora: a_b_c, a_b, a */
  for (ns = ns_name; ns;) {
    int n;
    for (d = ns_dups; d; d = d->next)
      if (d->name == t->name && d->ns == ns) return d->ty;
    for (n = (int)strlen(ns) - 1; n > 0 && ns[n] != '_'; n--) {}
    if (n <= 0) break;
    ns = intern(ns, n);
  }
  return NULL;
}

static void remember_class(Type* ty, Token* tag) {
  ty->is_class = 1;
  ty->tag_name = tag->name;
  if (!ty->cns && !ty->tmpl && !ty->outer) ty->cns = ns_name;
  if (opt_cpp && !ty->tmpl && !ty->outer && !cur_fn && !cur_class) {
    Type* old = find_typedef(tag);
    if (old && is_struct(old) && class_root(old) != ty && !class_root(old)->tmpl && !class_root(old)->outer &&
        class_root(old)->tag_name == tag->name && class_root(old)->cns != ns_name) {
      ns_dup_add(tag->name, class_root(old)->cns, class_root(old));
      ns_dup_add(tag->name, ns_name, ty);
    }
  }
  /* a classe de dentro de outra esconde a de mesmo nome de fora (shared_ptr::__nat e std::__nat) */
  if (!find_typedef(tag) || (opt_cpp && cur_class && !find_var_here(tag->name))) push_scope(tag->name)->type_def = ty;
}

/* ---------- C++: metodos virtuais ---------- */
static VSlot* find_vslot(Type* cls, char* name, char* sig) {
  VSlot* s;
  cls = class_root(cls);
  for (s = cls ? cls->vslots : NULL; s; s = s->next)
    if (s->name == name && (name == k_tilde || s->sig == sig)) return s;
  return NULL;
}

/* Metodo declarado na classe: ocupa a entrada da base com o mesmo nome e os
 * mesmos parametros (com ou sem a palavra virtual), ou abre uma nova. */
static void note_virtual(Type* cls, Obj* fn, char* name, int is_virtual, int is_pure) {
  char* sg = sig_of(fn->ty);
  VSlot* s = find_vslot(cls, name, sg);
  if (!s) {
    VSlot* last = cls->vslots;
    if (!is_virtual) return;
    s = (VSlot*)xalloc((int)sizeof(VSlot));
    s->name = name;
    s->sig = sg;
    s->idx = cls->nvslots++;
    if (!last) cls->vslots = s;
    else {
      while (last->next) last = last->next;
      last->next = s;
    }
  }
  s->fn = is_pure ? NULL : fn;
  s->fty = fn->ty;
  fn->vslot = s->idx + 1;
}

/* A vtable da classe neste arquivo: um ponteiro por entrada, 0 no virtual
 * puro. So existe onde um construtor da classe e compilado. */
static Obj* ensure_vtbl(Type* cls) {
  VSlot* s;
  Reloc head;
  Reloc* cur = &head;
  Obj* v;
  cls = class_root(cls);
  if (cls->vtbl) return cls->vtbl;
  v = new_anon_gvar(array_of(pointer_to(ty_void), cls->nvslots));
  v->init_data = (char*)xalloc(v->ty->size > 0 ? v->ty->size : 1);
  head.next = NULL;
  for (s = cls->vslots; s; s = s->next) {
    Reloc* r;
    if (!s->fn) continue;
    r = (Reloc*)xalloc((int)sizeof(Reloc));
    r->offset = s->idx * ptr_size();
    r->target = s->fn;
    s->fn->used = 1;
    cur = cur->next = r;
  }
  v->rel = head.next;
  cls->vtbl = v;
  return v;
}

/* Depois dos parametros de um metodo na classe: override, final, "= 0". */
static Token* method_quals(Token* tok, int* pure) {
  for (;;) {
    if (tok->kind == TK_IDENT && (tok_is(tok, "override") || tok_is(tok, "final"))) {
      tok = tok->next;
    } else if (tok_punct(tok, '=') && tok->next->kind == TK_NUM && tok->next->ival == 0 &&
               (tok_punct(tok->next->next, ';') || tok_punct(tok->next->next, ','))) {
      *pure = 1;
      tok = tok->next->next;
    } else {
      return tok;
    }
  }
}

static Type* class_decl(Token** rest, Token* tok, int is_st) {
  Token* tag = NULL;
  Type* ty = NULL;
  Type* parent = NULL;
  Member head;
  Member* tail;
  Member* vp = NULL;
  char* alias = inst_alias;
  int has_init = 0;   /* algum campo tem valor inicial escrito */
  Type* xb[8];
  int nxb = 0;
  Type* save_cur_class = cur_class;
  int had_ctor;
  int access = is_st ? AC_PUBLIC : AC_PRIVATE;
  typedef struct PendMeth PendMeth;
  struct PendMeth {
    PendMeth* next;
    Token* at;
    Obj* fn;
  };
  PendMeth* pends = NULL;
  Token* friend_defs[32];
  int nfriend = 0;
  PendMeth** ptail = &pends;
  tok = skip_attribute(tok);
  if (opt_cpp && tok->kind == TK_IDENT && !is_keyword(tok) && tok_punct(tok->next, P_SCOPE) &&
      tok->next->next->kind == TK_IDENT && class_type_of(tok) && class_root(class_type_of(tok))->cscope) {
    /* class De_fora::De_dentro { ... }: a classe declarada dentro de outra,
     * escrita depois; e lida no escopo da de fora */
    Type* oc = class_root(class_type_of(tok));
    Scope* save_scope = scope;
    Type* r;
    scope = (Scope*)oc->cscope;
    cur_class = oc;
    r = class_decl(rest, tok->next->next, is_st);
    scope = save_scope;
    cur_class = save_cur_class;
    return r;
  }
  if (tok->kind == TK_IDENT && !is_keyword(tok)) {
    tag = tok;
    tok = tok->next;
  }
  if (!tag) error_tok(tok, "class precisa de nome");
  if (tok->kind == TK_IDENT && tok_is(tok, "final")) tok = tok->next;
  if (tok_punct(tok, ':')) {
    tok = tok->next;
    /* Lista de bases. Heranca private/protected vale como public (o cc nao
     * esconde a base). "Base<Ts>..." vira uma base por elemento do pacote.
     * A primeira e a principal (offset 0); as outras sao subobjetos. */
    for (;;) {
      Token* at;
      Token* end;
      Token* last = NULL;
      Token* prev = NULL;
      Token* u;
      int d = 0;
      int n = 1;
      int i;
      if (is_kw(tok, k_public) || is_kw(tok, k_private) || is_kw(tok, k_protected)) tok = tok->next;
      if (is_kw(tok, k_virtual)) tok = tok->next;
      if (is_kw(tok, k_public) || is_kw(tok, k_private) || is_kw(tok, k_protected)) tok = tok->next;
      at = tok;
      for (end = tok;; prev = end, end = end->next) {
        if (end->kind == TK_EOF) error_tok(at, "falta '{'");
        if (tok_punct(end, '(') || tok_punct(end, '[')) d++;
        else if (tok_punct(end, ')') || tok_punct(end, ']')) d--;
        else if (tok_punct(end, '<') && lt_opens(prev)) d++;
        else if (tok_punct(end, '>')) d--;
        else if (tok_punct(end, P_SHR)) d -= 2;
        else if (d <= 0 && (tok_punct(end, ',') || tok_punct(end, '{'))) break;
        last = end;
      }
      if (last && tok_punct(last, P_ELLIPSIS)) {
        n = -1;
        for (u = at; u != last; u = u->next)
          if (u->kind == TK_IDENT) {
            VarScope* v = find_var(u);
            if (v && v->is_pack && n < 0) n = targ_count((TArg*)v->pack);
          }
        if (n < 0) error_tok(last, "'...' sem um pacote de parametros");
      }
      for (i = 0; i < n; i++) {
        Type* b;
        Token* after;
        if (last && tok_punct(last, P_ELLIPSIS)) {
          enter_scope();
          for (u = at; u != last; u = u->next)
            if (u->kind == TK_IDENT) {
              VarScope* v = find_var(u);
              if (v && v->is_pack) {
                TArg* e = (TArg*)v->pack;
                int k;
                for (k = 0; k < i && e; k++) e = e->next;
                if (e) bind_one(u->name, e);
              }
            }
        }
        if (is_typename(at) ||
            (have_tmpl && skip_ns_qual(at, NULL)->kind == TK_IDENT && tok_punct(skip_ns_qual(at, NULL)->next, '<') &&
             find_tmpl(skip_ns_qual(at, NULL)->name, 1))) {
          /* qualquer tipo de classe: Base, ns::Base, Base<T>, typename X<T>::tipo */
          b = declspec(&after, at, NULL);
          if (!is_struct(b)) error_tok(at, "a base nao e uma classe");
          b = class_root(b);
        } else {
          b = class_type_of(at);
          if (!b) error_tok(at, "classe base desconhecida");
        }
        if (last && tok_punct(last, P_ELLIPSIS)) leave_scope();
        want(b, at);
        if (!b->is_complete) error_tok(at, "classe base incompleta");
        if (!parent) {
          parent = b;
        } else {
          if (nxb >= 8) error_tok(at, "bases demais");
          xb[nxb++] = b;
        }
      }
      tok = end;
      if (!tok_punct(tok, ',')) break;
      tok = tok->next;
    }
  }
  if (!tok_punct(tok, '{')) {
    ty = find_tag(tag);
    if (!ty) {
      ty = struct_type();
      if (cur_class && !cur_fn) ty->outer = cur_class;
      ty->kind = TY_STRUCT;
      ty->size = -1;
      push_tag(tag, ty);
    }
    remember_class(ty, tag);
    *rest = tok;
    return ty;
  }
  {
    TagScope* ts;
    for (ts = scope->tags; ts; ts = ts->next)
      if (ts->name == tag->name) {
        ty = ts->ty;
        break;
      }
    if (ty && ty->is_complete) ty = NULL;
  }
  if (!ty) {
    ty = struct_type();
    if (cur_class && !cur_fn) ty->outer = cur_class;
    push_tag(tag, ty);
  }
  ty->kind = TY_STRUCT;
  ty->is_class = 1;
  ty->parent = parent;
  remember_class(ty, tag);
  inst_alias = NULL;
  /* O corpo da classe tem escopo proprio: tipos, enums, templates e
   * variaveis static de dentro dela nao aparecem fora (so com Classe::). Os
   * corpos dos metodos sao lidos dentro desse escopo. */
  if (nxb) {
    int i;
    ty->xbl = (Type**)xalloc((int)sizeof(Type*) * nxb);
    for (i = 0; i < nxb; i++) ty->xbl[i] = xb[i];
    ty->nxbl = nxb;
  }
  enter_scope();
  ty->cscope = scope;
  save_cur_class = cur_class;
  if (!ty->outer && !ty->tmpl) ty->outer = cur_class;
  if (lam_is_next) {
    ty->is_lambda = 1;
    lam_is_next = 0;
  }
  cur_class = ty;   /* no corpo da classe valem tambem os tipos herdados das bases */
  if (alias) push_scope(alias)->type_def = ty;
  tok = skip(tok, '{');
  head.next = NULL;
  tail = &head;
  if (parent) {
    Member* b = (Member*)xalloc((int)sizeof(Member));
    int i;
    b->ty = parent;
    b->is_base = 1;
    tail = tail->next = b;
    for (i = 0; i < nxb; i++) {
      b = (Member*)xalloc((int)sizeof(Member));
      b->ty = xb[i];
      b->is_base = 1;
      tail = tail->next = b;
    }
  }
  ty->members = NULL;
  ty->vslots = NULL;
  ty->nvslots = 0;
  ty->has_vptr = 0;
  if (parent) {
    /* a vtable comeca igual a da base; cada metodo redefinido troca a sua entrada */
    Type* pr = class_root(parent);
    VSlot* s;
    VSlot** link = &ty->vslots;
    for (s = pr->vslots; s; s = s->next) {
      VSlot* c = (VSlot*)xalloc((int)sizeof(VSlot));
      *c = *s;
      c->next = NULL;
      *link = c;
      link = &c->next;
    }
    ty->nvslots = pr->nvslots;
    ty->has_vptr = pr->has_vptr;
    ty->vptr_off = pr->vptr_off;
  }
  while (!tok_punct(tok, '}')) {
    VarAttr attr;
    Type* base;
    int first;
    int is_virtual = 0;
    int is_pure = 0;
    if (tok->kind == TK_EOF) error_tok(tok, "falta '}'");
    while (is_kw(tok, k_virtual) || (tok->kind == TK_IDENT && tok_is(tok, "explicit"))) {
      if (is_kw(tok, k_virtual)) is_virtual = 1;
      tok = tok->next;
    }
    {
      /* constexpr/inline/explicit na frente de um construtor ou destrutor */
      Token* c = tok;
      while (is_kw(c, k_constexpr) || is_kw(c, k_inline) || is_kw(c, k_virtual) || is_kw(c, k_attribute) ||
             (c->kind == TK_IDENT && tok_is(c, "explicit"))) {
        if (is_kw(c, k_virtual)) is_virtual = 1;
        if (is_kw(c, k_attribute)) c = skip_balanced(c->next);
        else c = c->next;
      }
      if (c != tok && (tok_punct(c, '~') || (c->kind == TK_IDENT && (c->name == tag->name || c->name == alias) &&
                                             tok_punct(c->next, '('))))
        tok = c;
    }
    {
      /* __attribute__((...)) friend ...; inline friend ...; constexpr friend ... */
      Token* fk = tok;
      for (;;) {
        if (is_kw(fk, k_attribute) && tok_punct(fk->next, '(')) fk = skip_balanced(fk->next);
        else if (is_kw(fk, k_inline) || is_kw(fk, k_constexpr)) fk = fk->next;
        else break;
      }
      if (is_kw(fk, k_friend)) tok = fk;
    }
    if (is_kw(tok, k_friend)) {
      /* friend: o cc nao guarda quem e amigo; pula a declaracao e deixa de
       * conferir o acesso aos membros desta classe */
      Token* fstart = tok->next;
      int fpar = 0;
      ty->has_friends = 1;
      while (!tok_punct(tok, ';') && !tok_punct(tok, '{')) {
        if (tok->kind == TK_EOF) error_tok(tok, "falta ';'");
        if (tok_punct(tok, '(')) fpar = 1;
        tok = tok->next;
      }
      /* friend com corpo: uma funcao comum, definida aqui; compila depois da classe */
      if (tok_punct(tok, '{') && fpar && nfriend < 32) friend_defs[nfriend++] = fstart;
      tok = tok_punct(tok, '{') ? skip_braces(tok) : tok->next;
      continue;
    }
    if (is_using(tok) && is_kw(tok->next, k_typename)) {
      /* using typename Base<T>::tipo;  -- o tipo da base ja se enxerga daqui */
      while (!tok_punct(tok, ';')) {
        if (tok->kind == TK_EOF) error_tok(tok, "falta ';'");
        tok = tok->next;
      }
      tok = tok->next;
      continue;
    }
    if (is_using(tok) && tok->next->kind == TK_IDENT && !is_kw(tok->next, k_namespace) &&
        ((tok_punct(tok->next->next, P_SCOPE) && find_typedef(tok->next) && is_struct(find_typedef(tok->next))) ||
         (have_tmpl && tok_punct(tok->next->next, '<') && find_tmpl_tok(tok->next, 1) &&
          tok_punct(skip_angle(tok->next->next), P_SCOPE)))) {
      /* using Base::nome;  -- o que e da base ja se enxerga daqui. Se o nome
       * e o da propria base (using Base::Base;), herda os construtores: um
       * construtor que repassa os argumentos para a base. */
      Token* bn = tok->next;
      Token* last = bn;
      Token* u;
      Type* bt = tok_punct(bn->next, '<') ? NULL : find_typedef(bn);
      Token* bend = tok_punct(bn->next, '<') ? skip_angle(bn->next) : bn->next;   /* o '::' depois da base */
      for (u = bn; !tok_punct(u, ';'); u = u->next) {
        if (u->kind == TK_EOF) error_tok(tok, "falta ';'");
        if (u->kind == TK_IDENT) last = u;
      }
      if (last != bn && bend->next == last && (last->name == bn->name || (bt && class_named(bt, last->name)))) {
        char* cname = alias ? alias : tag->name;
        char bname[1024];
        int bl = 0;
        Token* w;
        Token* inj;
        for (w = bn; w != bend; w = w->next) {   /* o texto da base, como foi escrito */
          if (bl + w->len + 2 >= (int)sizeof(bname)) error_tok(bn, "nome de base longo demais");
          memcpy(bname + bl, w->loc, w->len);
          bl += w->len;
          bname[bl++] = ' ';
        }
        bname[bl] = 0;
        inj = tokenize_string(
            format("template <class... __IA> %s(__IA&&... __ia) : %s(static_cast<__IA&&>(__ia)...) {}", cname, bname),
            tok->file, tok->line);
        template_decl2(inj, ty);
      }
      tok = u->next;
      continue;
    }
    if (is_using(tok)) {
      Token* nm = tok->next;
      tok = using_decl(tok);
      if (tok_punct(nm->next, '=') && find_typedef(nm)) add_scoped(ty, nm->name, find_typedef(nm));
      continue;
    }
    if (tok_punct(tok, ';')) {
      tok = tok->next;
      continue;
    }
    if (unsupported_kw(tok)) error_tok(tok, "'%s' ainda nao entra neste C++", tok->name);
    if ((is_kw(tok, k_public) || is_kw(tok, k_private) || is_kw(tok, k_protected)) &&
        tok_punct(tok->next, ':')) {
      if (is_kw(tok, k_public)) access = AC_PUBLIC;
      else if (is_kw(tok, k_private)) access = AC_PRIVATE;
      else access = AC_PROTECTED;
      tok = tok->next->next;
      continue;
    }
    if (is_kw(tok, k_template)) {
      tok = template_decl2(tok, ty);
      continue;
    }
    if (is_kw(tok, k_static_assert)) {
      tok = static_assert_decl(tok);
      continue;
    }
    if (tok_punct(tok, '~') ||
        (tok->kind == TK_IDENT && !is_keyword(tok) && (tok->name == tag->name || tok->name == alias) &&
         tok_punct(tok->next, '('))) {
      int kind = tok_punct(tok, '~') ? MK_DTOR : MK_CTOR;
      Type* ft;
      Obj* fn;
      Token* nm = tok;
      PendMeth* p;
      if (kind == MK_DTOR) {
        tok = tok->next;
        if (tok->kind != TK_IDENT || (tok->name != tag->name && tok->name != alias))
          error_tok(tok, "destrutor invalido");
        nm = tok;
        tok = tok->next;
      } else {
        tok = tok->next;
      }
      if (!tok_punct(tok, '(')) error_tok(tok, "esperava '('");
      ft = func_params(&tok, tok->next, ty_void);
      if (ft->no_proto) ft->no_proto = 0;
      prepend_this(ft, ty);
      tok = method_quals(tok, &is_pure);
      if (tok_punct(tok, '=') && is_kw(tok->next, k_default)) {
        /* = default: o de copia/movimento fica por conta do cc (como se nao
         * fosse declarado); o sem argumentos e o destrutor ganham corpo vazio */
        tok = skip(tok->next->next, ';');
        if (kind == MK_CTOR && ft->params->next) continue;
        fn = start_method(ty, ft, nm, kind, access);
        if (kind == MK_DTOR) note_virtual(ty, fn, k_tilde, is_virtual, 0);
        else fn->is_trivial = 1;
        p = (PendMeth*)xalloc((int)sizeof(PendMeth));
        p->at = tokenize_string(xstrdup("{}"), nm->file, nm->line);
        p->fn = fn;
        *ptail = p;
        ptail = &p->next;
        continue;
      }
      if (tok_punct(tok, '=') && is_kw(tok->next, k_delete)) tok = tok->next->next;   /* = delete: so a declaracao */
      /* o membro entra em ty->members; o layout usa a lista final */
      fn = start_method(ty, ft, nm, kind, access);
      if (kind == MK_CTOR) ty->user_ctor = 1;
      if (kind == MK_DTOR) note_virtual(ty, fn, k_tilde, is_virtual, is_pure);
      else if (is_virtual) error_tok(nm, "construtor nao pode ser virtual");
      if (tok_punct(tok, ':') || tok_punct(tok, '{')) {
        p = (PendMeth*)xalloc((int)sizeof(PendMeth));
        p->at = tok;
        p->fn = fn;
        *ptail = p;
        ptail = &p->next;
        if (tok_punct(tok, ':')) {
          fix_init_braces(tok);
          while (!tok_punct(tok, '{')) {
            if (tok->kind == TK_EOF) error_tok(tok, "falta '{'");
            tok = tok->next;
          }
        }
        tok = skip_braces(tok);
      } else {
        tok = skip(tok, ';');
      }
      continue;
    }
    memset(&attr, 0, sizeof(attr));
    base = declspec(&tok, tok, &attr);
    if (attr.is_constexpr && !attr.static_kw) attr.is_static = 0;   /* metodo constexpr nao e static */
    if (attr.is_typedef) {
      /* typedef dentro da classe: o nome fica visivel no escopo de fora */
      while (!consume(&tok, tok, ';')) {
        Type* td = declarator(&tok, tok, base);
        if (!td->name) error_tok(tok, "typedef sem nome");
        push_scope(td->name->name)->type_def = td;
        add_scoped(ty, td->name->name, td);
        consume(&tok, tok, ',');
      }
      continue;
    }
    if (is_struct(base) && base->tag_name && base != ty && tok_punct(tok, ';'))
      add_scoped(ty, base->tag_name, base);   /* classe declarada dentro desta */
    if (!is_struct(base) && base->evals) {
      /* enum dentro da classe: os nomes valem como Classe::NOME */
      EnumVal* ev;
      if (base->tag_name) add_scoped(ty, base->tag_name, base);   /* e o tipo, como Classe::Enum */
      for (ev = base->evals; ev; ev = ev->next) {
        EnumVal* c = (EnumVal*)xalloc((int)sizeof(EnumVal));
        c->name = ev->name;
        c->val = ev->val;
        c->next = ty->evals;
        ty->evals = c;
      }
    }
    /* struct/union sem nome dentro da classe: os campos sao da classe */
    if (is_struct(base) && tok_punct(tok, ';') && !base->tag_name) {
      Member* am = (Member*)xalloc((int)sizeof(Member));
      am->ty = base;
      am->owner = ty;
      tail = tail->next = am;
      tok = tok->next;
      continue;
    }
    first = 1;
    while (!consume(&tok, tok, ';')) {
      Type* mt;
      if (!first) tok = skip(tok, ',');
      first = 0;
      mt = declarator(&tok, tok, base);
      if (mt->kind == TY_FUNC) {
        Obj* fn;
        PendMeth* p;
        Token* nm = mt->name;
        if (!nm) error_tok(tok, "metodo sem nome");
        if (mt->no_proto) mt->no_proto = 0;
        if (!attr.is_static) prepend_this(mt, ty);
        tok = method_quals(tok, &is_pure);
        if (tok_punct(tok, '=') && is_kw(tok->next, k_default)) {
          tok = tok->next->next;   /* operator= = default: fica o do cc */
          continue;
        }
        if (tok_punct(tok, '=') && is_kw(tok->next, k_delete)) tok = tok->next->next;
        fn = start_method(ty, mt, nm, MK_FN, access);
        if (attr.is_static) {
          if (last_member) last_member->is_static = 1;
        } else {
          note_virtual(ty, fn, nm->name, is_virtual, is_pure);
        }
        if (tok_punct(tok, '{')) {
          p = (PendMeth*)xalloc((int)sizeof(PendMeth));
          p->at = tok;
          p->fn = fn;
          *ptail = p;
          ptail = &p->next;
          tok = skip_braces(tok);
          break;
        }
        continue;
      }
      if (!mt->name) error_tok(tok, "membro sem nome");
      if (attr.is_static) {
        /* variavel static da classe: uma global Classe_nome. Com valor aqui
         * (static const int N = 4) cada arquivo tem a sua copia. */
        char* sym = join_name(link_name(ty), mt->name->name);
        Obj* g = global_obj(sym, mt, mt->name);
        Member* sf = (Member*)xalloc((int)sizeof(Member));
        if (tok_punct(tok, '=')) {
          g->is_definition = 1;
          g->is_extern = 0;
          g->is_static = 1;
          gvar_initializer(&tok, tok->next, g);
        } else if (opt_cpp && tok_punct(tok, '{') && !(is_struct(mt) && mt->is_class && ctor_head(mt))) {
          /* static constexpr T x {a, b};  static constexpr int n {2}; */
          g->is_definition = 1;
          g->is_extern = 0;
          g->is_static = 1;
          if (tok_punct(tok->next, '}') && !is_struct(mt) && mt->kind != TY_ARRAY) {
            g->is_tentative = 1;
            tok = tok->next->next;
          } else {
            gvar_initializer(&tok, tok, g);
          }
        }
        push_scope(mt->name->name)->var = g;   /* visivel no resto da classe e nos metodos */
        sf->ty = mt;
        sf->name = mt->name;
        sf->is_static = 1;
        sf->mangle = sym;
        sf->access = access;
        sf->owner = ty;
        tail = tail->next = sf;
        continue;
      }
      if (opt_cpp && tok_punct(tok, ':')) conditional(&tok, tok->next);   /* campo de bits: largura ignorada */
      {
        Member* field = (Member*)xalloc((int)sizeof(Member));
        field->ty = mt;
        field->name = mt->name;
        field->access = access;
        field->owner = ty;
        tail = tail->next = field;
        if (opt_cpp && (tok_punct(tok, '=') || tok_punct(tok, '{'))) {
          /* int x = 5; / int x{5}; / T v[4] = {};  -- guardado para os construtores */
          int d = 0;
          Token* u;
          field->init_tok = tok_punct(tok, '=') ? tok->next : tok;
          if (tok_punct(field->init_tok, '{') && tok_punct(field->init_tok->next, '}')) field->init_zero = 1;
          for (u = tok;; u = u->next) {
            if (u->kind == TK_EOF) error_tok(tok, "falta ';'");
            if (tok_punct(u, '(') || tok_punct(u, '{') || tok_punct(u, '[')) d++;
            else if (tok_punct(u, ')') || tok_punct(u, '}') || tok_punct(u, ']')) d--;
            else if (d == 0 && (tok_punct(u, ';') || tok_punct(u, ','))) break;
          }
          tok = u;
          has_init = 1;
        }
      }
    }
  }
  /* Primeira classe da cadeia com metodo virtual: ganha o ponteiro da
   * vtable. Fica depois da base, que tem que continuar no offset 0. */
  if (ty->nvslots && !ty->has_vptr) {
    vp = (Member*)xalloc((int)sizeof(Member));
    vp->ty = pointer_to(pointer_to(ty_void));
    vp->name = named_tok(tag, intern("__vptr", 6));
    vp->owner = ty;
    if (parent) {
      Member* lb = head.next;
      while (lb->next && lb->next->is_base) lb = lb->next;
      vp->next = lb->next;
      lb->next = vp;
    } else {
      vp->next = head.next;
      head.next = vp;
    }
    ty->has_vptr = 1;
  }
  /* metodos foram empilhados na frente; campos estao em head. Junta campos e depois metodos. */
  {
    Member* methods = ty->members;
    Member* lastf = head.next;
    ty->members = head.next;
    if (lastf) {
      while (lastf->next) lastf = lastf->next;
      lastf->next = methods;
    } else {
      ty->members = methods;
    }
  }
  *rest = tok->next;
  layout_class(ty, tag);
  if (vp) ty->vptr_off = vp->offset;
  if (opt_cpp) xbase_vtables(ty, tag);   /* antes dos construtores, que poem os ponteiros */
  /* Sem destrutor declarado, mas com objeto membro que tem: o cc escreve um
   * vazio (o corpo de todo destrutor ja desfaz os membros e a base). Vem
   * antes do construtor, que tira a foto da vtable. */
  if (!find_special(ty, MK_DTOR) && member_needs(ty, 1)) {
    Type* ft = func_type(ty_void);
    Obj* fn;
    prepend_this(ft, ty);
    fn = start_method(ty, ft, tag, MK_DTOR, AC_PUBLIC);
    fn->is_static = 1;
    note_virtual(ty, fn, k_tilde, 0, 0);
    /* corpo vazio escrito pelo cc: so e compilado se for usado (os membros
     * podem ser de tipos que so ficam completos mais adiante no arquivo) */
    fn->has_lazy = 1;
    add_lazy(fn, NULL, tokenize_string(xstrdup("{}"), tag->file, tag->line));
  }
  had_ctor = find_special(ty, MK_CTOR) != NULL || ty->tctor != NULL;
  if (opt_cpp && !copy_ctor_of(ty)) {
    /* Copiar os bytes nao basta se a base ou um objeto membro tem
     * construtor de copia, ou se ha vtable (copiar de uma derivada traria o
     * ponteiro dela): o cc escreve Classe(const Classe& __o) : Base(__o),
     * m(__o.m)... {}, que copia os bytes e refaz essas partes. */
    Member* m;
    int need = ty->has_vptr || (parent && copy_ctor_of(parent));
    for (m = ty->members; m && !need; m = m->next)
      if (mem_data(m) && m->name && m->ty->is_class && copy_ctor_of(m->ty)) need = 1;
    if (need) {
      Buf b;
      Type* ft = func_type(ty_void);
      Type* pr = pointer_to(ty);
      Obj* fn;
      char* txt;
      int first_item = 1;
      memset(&b, 0, sizeof(b));
      if (parent && ctor_head(parent)) {
        txt = format(": %s(__o)", parent->tag_name);
        buf_add(&b, txt, (int)strlen(txt));
        first_item = 0;
      }
      for (m = ty->members; m; m = m->next) {
        if (is_xbase(ty, m) && ctor_head(m->ty)) {
          txt = format("%s %s(__o)", first_item ? ":" : ",", class_root(m->ty)->tag_name);
          buf_add(&b, txt, (int)strlen(txt));
          first_item = 0;
          continue;
        }
        if (!mem_data(m) || !m->name || !m->ty->is_class || !ctor_head(m->ty)) continue;
        txt = format("%s %s(__o.%s)", first_item ? ":" : ",", m->name->name, m->name->name);
        buf_add(&b, txt, (int)strlen(txt));
        first_item = 0;
      }
      buf_add(&b, " {}", 4);
      pr->is_ref = 1;
      pr->name = named_tok(tag, intern("__o", 3));
      ft->params = pr;
      prepend_this(ft, ty);
      fn = start_method(ty, ft, tag, MK_CTOR, AC_PUBLIC);
      fn->is_static = 1;
      fn->is_copy_impl = 1;
      /* o corpo so e compilado se alguem copiar um objeto desta classe */
      fn->has_lazy = 1;
      add_lazy(fn, NULL, tokenize_string(b.p, tag->file, tag->line));
    }
  }
  if (opt_cpp && !has_copy_assign(ty)) {
    /* a = b copiando os bytes nao serve se a base ou um objeto membro tem
     * operator=: o cc escreve um que atribui a base e cada campo. */
    Member* m;
    int need = parent && has_copy_assign(parent);
    for (m = ty->members; m && !need; m = m->next)
      if (mem_data(m) && m->name && m->ty->is_class && has_copy_assign(m->ty)) need = 1;
    if (need) {
      Buf b;
      Type* pr = pointer_to(ty);
      Type* rt = pointer_to(ty);
      Type* ft;
      Obj* fn;
      char* txt;
      memset(&b, 0, sizeof(b));
      buf_add(&b, "{ ", 2);
      if (parent) {
        /* a base entra no texto por um apelido proprio (o nome dela pode nao
         * se enxergar daqui: instancia de template, classe de dentro de outra) */
        static int nalias;
        char* an = format("__base_t%d", nalias++);
        an = intern(an, (int)strlen(an));
        push_scope(an)->type_def = parent;
        txt = format("*static_cast<%s*>(this) = *static_cast<%s*>(&__o); ", an, an);
        buf_add(&b, txt, (int)strlen(txt));
      }
      for (m = ty->members; m; m = m->next) {
        if (!mem_data(m) || !m->name || m == vp) continue;
        if (m->ty->kind == TY_PTR && m->ty->is_ref) continue;   /* referencia nao muda de alvo */
        if (m->ty->kind == TY_ARRAY)
          txt = format("memcpy(%s, __o.%s, sizeof(%s)); ", m->name->name, m->name->name, m->name->name);
        else txt = format("%s = __o.%s; ", m->name->name, m->name->name);
        buf_add(&b, txt, (int)strlen(txt));
      }
      buf_add(&b, "return *this; }", 16);
      ensure_fn((char*)"memcpy", pointer_to(ty_void));
      pr->is_ref = 1;
      pr->name = named_tok(tag, intern("__o", 3));
      rt->is_ref = 1;
      ft = func_type(rt);
      ft->params = pr;
      prepend_this(ft, ty);
      have_ops = 1;
      fn = start_method(ty, ft, named_tok(tag, op_fn_name("assign")), MK_FN, AC_PUBLIC);
      fn->is_static = 1;
      /* o corpo so e compilado se alguem copiar um objeto desta classe */
      fn->has_lazy = 1;
      add_lazy(fn, NULL, tokenize_string(b.p, tag->file, tag->line));
    }
  }
  /* Sem construtor declarado, mas com vtable para apontar, base ou membro
   * para construir: o cc escreve um vazio, static, em cada arquivo. */
  if (!had_ctor &&
      (ty->has_vptr || (parent && ctor_head(parent)) || member_needs(ty, 0) || has_init) &&
      (!parent || !ctor_head(parent) || has_default_ctor(parent)) && member_needs(ty, 2) == 0) {
    Type* ft = func_type(ty_void);
    Obj* fn;
    prepend_this(ft, ty);
    fn = start_method(ty, ft, tag, MK_CTOR, AC_PUBLIC);
    fn->is_static = 1;
    /* corpo vazio escrito pelo cc: so e compilado se for usado (os membros
     * podem ser de tipos que so ficam completos mais adiante no arquivo) */
    fn->has_lazy = 1;
    add_lazy(fn, NULL, tokenize_string(xstrdup("{}"), tag->file, tag->line));
  }
  if (ty->copies) sync_struct(ty);   /* antes dos corpos, que ja usam a classe pronta */
  while (pends) {
    /* numa instancia de template o corpo espera: so compila se for usado */
    if (opt_cpp) pends->fn->is_static = 1;   /* corpo escrito na classe: inline, local ao arquivo */
    if (inst_depth > 0 && !ty->is_lambda) pends->fn->has_lazy = 1;
    if (inst_depth > 0 && !ty->is_lambda) add_lazy(pends->fn, NULL, pends->at);
    else parse_fn_body(pends->at, pends->fn);
    pends = pends->next;
  }
  {
    int fi;
    for (fi = 0; fi < nfriend; fi++) friend_define(friend_defs[fi]);
  }
  leave_scope();
  cur_class = save_cur_class;
  return ty;
}

/* ---------- inicializadores ---------- */
static Initializer* new_initializer(Type* ty, int is_flexible) {
  Initializer* init = (Initializer*)xalloc((int)sizeof(Initializer));
  init->ty = ty;
  if (ty->kind == TY_ARRAY) {
    int i;
    if (is_flexible && ty->array_len < 0) {
      init->is_flexible = 1;
      return init;
    }
    init->children = (Initializer**)xalloc((int)sizeof(Initializer*) * (ty->array_len + 1));
    for (i = 0; i < ty->array_len; i++) init->children[i] = new_initializer(ty->base, 0);
    return init;
  }
  if (is_struct(ty)) {
    int n = 0, i = 0;
    Member* m;
    for (m = ty->members; m; m = m->next)
      if (mem_data(m)) n++;
    init->children = (Initializer**)xalloc((int)sizeof(Initializer*) * (n + 1));
    for (m = ty->members; m; m = m->next)
      if (mem_data(m)) init->children[i++] = new_initializer(m->ty, 0);
  }
  return init;
}

static Token* skip_excess(Token* tok) {
  if (tok_punct(tok, '{')) {
    tok = skip_excess(tok->next);
    return skip(tok, '}');
  }
  assign(&tok, tok);
  return tok;
}

static int is_end(Token* t) {
  return tok_punct(t, '}') || (tok_punct(t, ',') && tok_punct(t->next, '}'));
}

static int consume_end(Token** rest, Token* tok) {
  if (tok_punct(tok, '}')) {
    *rest = tok->next;
    return 1;
  }
  if (tok_punct(tok, ',') && tok_punct(tok->next, '}')) {
    *rest = tok->next->next;
    return 1;
  }
  return 0;
}

static void string_initializer(Token** rest, Token* tok, Initializer* init) {
  int len, i;
  Token* t;
  Buf b;
  memset(&b, 0, sizeof(b));
  if (tok->ival) {
    /* wchar_t s[] = L"...": um elemento por caractere largo */
    int w = (int)tok->ival;
    int nel;
    for (t = tok; t->kind == TK_STR; t = t->next) buf_add(&b, t->str, t->slen - w);
    for (i = 0; i < w; i++) buf_byte(&b, 0);
    nel = b.len / w;
    if (init->is_flexible) {
      Initializer* n = new_initializer(array_of(init->ty->base, nel), 0);
      *init = *n;
    }
    len = MIN(init->ty->array_len, nel);
    for (i = 0; i < len; i++) {
      unsigned c = 0;
      int k;
      for (k = w - 1; k >= 0; k--) c = (c << 8) | (unsigned char)b.p[i * w + k];
      init->children[i]->expr = new_num((long long)c, tok);
    }
    *rest = t;
    return;
  }
  /* strings vizinhas ja juntas em primary(); aqui juntamos tambem */
  for (t = tok; t->kind == TK_STR; t = t->next) buf_add(&b, t->str, t->slen - 1);
  buf_byte(&b, 0);
  if (init->is_flexible) {
    Initializer* n = new_initializer(array_of(init->ty->base, b.len), 0);
    *init = *n;
  }
  len = MIN(init->ty->array_len, b.len);
  for (i = 0; i < len; i++) init->children[i]->expr = new_num(b.p[i], tok);
  *rest = t;
}

/* ---- designadores do C99: [i] = ..., [a ... b] = ..., .campo = ... ---- */
static void array_designator(Token** rest, Token* tok, Type* ty, int* begin, int* end) {
  Node* e = conditional(&tok, tok->next);
  *begin = (int)eval(e);
  *end = *begin;
  if (tok_punct(tok, P_ELLIPSIS)) {
    e = conditional(&tok, tok->next);
    *end = (int)eval(e);
  }
  if (*begin < 0 || (ty->array_len >= 0 && *end >= ty->array_len) || *end < *begin)
    error_tok(tok, "indice do designador fora do array");
  *rest = skip(tok, ']');
}

/* .campo: devolve o indice entre os membros de dado */
static int struct_designator(Token** rest, Token* tok, Type* ty) {
  Member* m;
  int i = 0;
  char* name;
  tok = skip(tok, '.');
  if (tok->kind != TK_IDENT) error_tok(tok, "esperava o nome do campo");
  name = tok->name;
  for (m = ty->members; m; m = m->next) {
    if (!mem_data(m)) continue;
    if (m->name && m->name->name == name) {
      *rest = tok->next;
      return i;
    }
    i++;
  }
  error_tok(tok, "o campo '%s' nao existe", name);
  return 0;
}

static void designation(Token** rest, Token* tok, Initializer* init) {
  if (tok_punct(tok, '[')) {
    int begin, end, j;
    Token* t2 = tok;
    if (init->ty->kind != TY_ARRAY) error_tok(tok, "designador [] em algo que nao e array");
    array_designator(&tok, tok, init->ty, &begin, &end);
    for (j = begin; j <= end; j++) designation(&t2, tok, init->children[j]);
    *rest = t2;
    return;
  }
  if (tok_punct(tok, '.') && is_struct(init->ty)) {
    int idx = struct_designator(&tok, tok, init->ty);
    if (init->ty->kind == TY_UNION) init->union_idx = idx;
    designation(rest, tok, init->children[idx]);
    return;
  }
  if (tok_punct(tok, '=')) tok = tok->next;
  initializer2(rest, tok, init);
}

static int count_array_elems(Token* tok, Type* ty) {
  Initializer* dummy = new_initializer(ty->base, 0);
  int i = 0, max = 0;
  int first = 1;
  for (; !consume_end(&tok, tok); i++) {
    if (!first) tok = skip(tok, ',');
    first = 0;
    if (tok_punct(tok, '[')) {
      Node* e = conditional(&tok, tok->next);
      i = (int)eval(e);
      if (tok_punct(tok, P_ELLIPSIS)) {
        e = conditional(&tok, tok->next);
        i = (int)eval(e);
      }
      tok = skip(tok, ']');
      designation(&tok, tok, dummy);
    } else {
      initializer2(&tok, tok, dummy);
    }
    if (i + 1 > max) max = i + 1;
  }
  return max;
}

static void array_initializer1(Token** rest, Token* tok, Initializer* init) {
  int i;
  int first = 1;
  tok = skip(tok, '{');
  if (init->is_flexible) {
    int len = count_array_elems(tok, init->ty);
    Initializer* n = new_initializer(array_of(init->ty->base, len), 0);
    *init = *n;
  }
  for (i = 0; !consume_end(rest, tok); i++) {
    if (!first) tok = skip(tok, ',');
    first = 0;
    if (tok_punct(tok, '[')) {
      int begin, end, j;
      Token* t2 = tok;
      array_designator(&tok, tok, init->ty, &begin, &end);
      for (j = begin; j <= end; j++) designation(&t2, tok, init->children[j]);
      tok = t2;
      i = end;
      continue;
    }
    if (i < init->ty->array_len) initializer2(&tok, tok, init->children[i]);
    else tok = skip_excess(tok);
  }
}

static void array_initializer2(Token** rest, Token* tok, Initializer* init) {
  int i;
  if (init->is_flexible) {
    int len = count_array_elems(tok, init->ty);
    Initializer* n = new_initializer(array_of(init->ty->base, len), 0);
    *init = *n;
  }
  for (i = 0; i < init->ty->array_len && !is_end(tok); i++) {
    if (i > 0) tok = skip(tok, ',');
    initializer2(&tok, tok, init->children[i]);
  }
  *rest = tok;
}

static Member* next_data(Member* m) {
  while (m && !mem_data(m)) m = m->next;
  return m;
}

static void struct_initializer1(Token** rest, Token* tok, Initializer* init) {
  Member* m = next_data(init->ty->members);
  int i = 0;
  int first = 1;
  tok = skip(tok, '{');
  while (!consume_end(rest, tok)) {
    if (!first) tok = skip(tok, ',');
    first = 0;
    if (tok_punct(tok, '.')) {
      int idx = struct_designator(&tok, tok, init->ty);
      int k;
      designation(&tok, tok, init->children[idx]);
      /* segue do membro depois do designado */
      m = next_data(init->ty->members);
      for (k = 0; k <= idx && m; k++) m = next_data(m->next);
      i = idx + 1;
      continue;
    }
    if (m) {
      initializer2(&tok, tok, init->children[i++]);
      m = next_data(m->next);
    } else {
      tok = skip_excess(tok);
    }
  }
}

static void struct_initializer2(Token** rest, Token* tok, Initializer* init) {
  Member* m;
  int i = 0;
  for (m = next_data(init->ty->members); m && !is_end(tok); m = next_data(m->next)) {
    if (i > 0) tok = skip(tok, ',');
    initializer2(&tok, tok, init->children[i++]);
  }
  *rest = tok;
}

static void union_initializer(Token** rest, Token* tok, Initializer* init) {
  if (tok_punct(tok, '{') && tok_punct(tok->next, '.')) {
    int idx = struct_designator(&tok, tok->next, init->ty);
    init->union_idx = idx;
    designation(&tok, tok, init->children[idx]);
    consume(&tok, tok, ',');
    *rest = skip(tok, '}');
    return;
  }
  if (tok_punct(tok, '{')) {
    initializer2(&tok, tok->next, init->children[0]);
    consume(&tok, tok, ',');
    *rest = skip(tok, '}');
  } else {
    initializer2(rest, tok, init->children[0]);
  }
}

static void initializer2(Token** rest, Token* tok, Initializer* init) {
  if (init->ty->kind == TY_ARRAY && tok->kind == TK_STR) {
    string_initializer(rest, tok, init);
    return;
  }
  if (init->ty->kind == TY_ARRAY) {
    if (tok_punct(tok, '{') && tok->next->kind == TK_STR && init->ty->base->size == 1 &&
        (tok_punct(tok->next->next, '}') ||
         (tok_punct(tok->next->next, ',') && tok_punct(tok->next->next->next, '}')))) {
      string_initializer(&tok, tok->next, init);
      consume(&tok, tok, ',');
      *rest = skip(tok, '}');
      return;
    }
    if (tok_punct(tok, '{')) array_initializer1(rest, tok, init);
    else array_initializer2(rest, tok, init);
    return;
  }
  if (init->ty->kind == TY_STRUCT) {
    if (tok_punct(tok, '{')) {
      struct_initializer1(rest, tok, init);
      return;
    }
    {
      Token* t2;
      Node* e = assign(&t2, tok);
      add_type(e);
      if (is_struct(e->ty)) {
        init->expr = e;
        *rest = t2;
        return;
      }
    }
    struct_initializer2(rest, tok, init);
    return;
  }
  if (init->ty->kind == TY_UNION) {
    union_initializer(rest, tok, init);
    return;
  }
  if (tok_punct(tok, '{') && tok_punct(tok->next, '}')) {
    /* int x = {};  -- zero */
    init->expr = new_typed_num(0, ty_int, tok);
    *rest = tok->next->next;
    return;
  }
  if (tok_punct(tok, '{')) {
    initializer2(&tok, tok->next, init);
    consume(&tok, tok, ',');
    *rest = skip(tok, '}');
    return;
  }
  init->expr = assign(rest, tok);
}

static Initializer* initializer(Token** rest, Token* tok, Type* ty, Type** new_ty) {
  Initializer* init = new_initializer(ty, 1);
  initializer2(rest, tok, init);
  *new_ty = init->ty;
  return init;
}

/* local: zera tudo e atribui campo a campo */
typedef struct Desig Desig;
struct Desig {
  Desig* next;
  int idx;
  Member* member;
  Obj* var;
};

static Node* new_add(Node* l, Node* r, Token* tok);

static Node* init_desg_expr(Desig* d, Token* tok) {
  Node* n;
  if (d->var) return new_var_node(d->var, tok);
  if (d->member) {
    n = new_unary(ND_MEMBER, init_desg_expr(d->next, tok), tok);
    n->member = d->member;
    return n;
  }
  n = init_desg_expr(d->next, tok);
  n = new_add(n, new_num(d->idx, tok), tok);
  return new_unary(ND_DEREF, n, tok);
}

static Node* create_lvar_init(Initializer* init, Type* ty, Desig* d, Token* tok) {
  Node* n;
  if (ty->kind == TY_ARRAY) {
    int i;
    n = new_node(ND_NULL_EXPR, tok);
    for (i = 0; i < ty->array_len; i++) {
      Desig d2;
      d2.next = d;
      d2.idx = i;
      d2.member = NULL;
      d2.var = NULL;
      n = new_binary(ND_COMMA, n, create_lvar_init(init->children[i], ty->base, &d2, tok), tok);
    }
    return n;
  }
  if (is_struct(ty) && !init->expr) {
    Member* m;
    int i = 0;
    n = new_node(ND_NULL_EXPR, tok);
    for (m = ty->members; m; m = m->next) {
      Desig d2;
      if (!mem_data(m)) continue;
      if (ty->kind == TY_UNION && i != init->union_idx) {
        i++;
        continue;
      }
      d2.next = d;
      d2.idx = 0;
      d2.member = m;
      d2.var = NULL;
      n = new_binary(ND_COMMA, n, create_lvar_init(init->children[i], m->ty, &d2, tok), tok);
      i++;
      if (ty->kind == TY_UNION) break;
    }
    return n;
  }
  if (!init->expr) return new_node(ND_NULL_EXPR, tok);
  return new_binary(ND_ASSIGN, init_desg_expr(d, tok), init->expr, tok);
}

static Node* lvar_initializer(Token** rest, Token* tok, Obj* var) {
  Initializer* init = initializer(rest, tok, var->ty, &var->ty);
  Desig d;
  Node* lhs;
  Node* rhs;
  d.next = NULL;
  d.idx = 0;
  d.member = NULL;
  d.var = var;
  lhs = new_node(ND_MEMZERO, tok);
  lhs->var = var;
  rhs = create_lvar_init(init, var->ty, &d, tok);
  if (!var->is_local) return rhs;   /* static local de C++ iniciado na hora: a global ja comeca zerada */
  return new_binary(ND_COMMA, lhs, rhs, tok);
}

/* global: bytes + relocacoes */
static void write_buf(char* buf, long long v, int size) {
  int i;
  for (i = 0; i < size; i++) buf[i] = (char)(v >> (i * 8));
}

static Reloc* write_gvar_data(Reloc* cur, Initializer* init, Type* ty, char* buf, int offset) {
  if (ty->kind == TY_ARRAY) {
    int i;
    for (i = 0; i < ty->array_len; i++)
      cur = write_gvar_data(cur, init->children[i], ty->base, buf, offset + ty->base->size * i);
    return cur;
  }
  if (is_struct(ty)) {
    Member* m;
    int i = 0;
    if (init->expr) error_tok(init->expr->tok, "inicializador de struct global precisa de { }");
    for (m = ty->members; m; m = m->next) {
      if (!mem_data(m)) continue;
      if (ty->kind == TY_UNION && i != init->union_idx) {
        i++;
        continue;
      }
      cur = write_gvar_data(cur, init->children[i], m->ty, buf, offset + m->offset);
      i++;
      if (ty->kind == TY_UNION) break;
    }
    return cur;
  }
  if (!init->expr) return cur;
  if (is_flonum(ty)) {
    double d = eval_double(init->expr);
    if (ty->kind == TY_FLOAT) {
      float f = (float)d;
      memcpy(buf + offset, &f, 4);
    } else {
      memcpy(buf + offset, &d, 8);
    }
    return cur;
  }
  {
    Obj* label = NULL;
    long long v = eval2(init->expr, &label);
    if (!label) {
      write_buf(buf + offset, v, ty->size);
      return cur;
    }
    if (ty->size != ptr_size())
      error_tok(init->expr->tok, "endereco precisa de %d bytes", ptr_size());
    {
      Reloc* r = (Reloc*)xalloc((int)sizeof(Reloc));
      r->offset = offset;
      r->target = label;
      r->addend = v;
      label->used = 1;
      cur->next = r;
      return r;
    }
  }
}

static void gvar_initializer(Token** rest, Token* tok, Obj* var) {
  Initializer* init = initializer(rest, tok, var->ty, &var->ty);
  Reloc head;
  char* buf;
  head.next = NULL;
  buf = (char*)xalloc(var->ty->size > 0 ? var->ty->size : 1);
  write_gvar_data(&head, init, var->ty, buf, 0);
  var->init_data = buf;
  var->rel = head.next;
}

/* ---------- avaliacao de constantes ---------- */
static long long eval_rval(Node* n, Obj** label);

static long long trunc_to(long long v, Type* ty) {
  if (ty->kind == TY_BOOL) return v != 0;
  if (ty->size == 1) return ty->is_unsigned ? (long long)(unsigned char)v : (long long)(signed char)v;
  if (ty->size == 2) return ty->is_unsigned ? (long long)(unsigned short)v : (long long)(short)v;
  if (ty->size == 4) return ty->is_unsigned ? (long long)(unsigned)v : (long long)(int)v;
  return v;
}

/* Constante de ponto flutuante (inicializador global, conta entre literais). */
static double eval_double(Node* n) {
  add_type(n);
  if (is_integer(n->ty)) {
    long long v = eval(n);
    if (n->ty->is_unsigned && n->ty->size == 8) return (double)(unsigned long long)v;
    return (double)v;
  }
  switch (n->kind) {
    case ND_ADD: return eval_double(n->lhs) + eval_double(n->rhs);
    case ND_SUB: return eval_double(n->lhs) - eval_double(n->rhs);
    case ND_MUL: return eval_double(n->lhs) * eval_double(n->rhs);
    case ND_DIV: return eval_double(n->lhs) / eval_double(n->rhs);
    case ND_NEG: return -eval_double(n->lhs);
    case ND_COND: return eval(n->cond) ? eval_double(n->then) : eval_double(n->els);
    case ND_COMMA: return eval_double(n->rhs);
    case ND_CAST: {
      double d = eval_double(n->lhs);
      if (n->ty->kind == TY_FLOAT) d = (float)d;
      return d;
    }
    case ND_NUM:
      if (is_flonum(n->ty)) return n->fval;
      return (double)n->val;
  }
  error_tok(n->tok, "nao e uma constante");
  return 0;
}

/* comparacao entre constantes; algum lado e flonum */
static long long eval_fcmp(Node* n) {
  double a = eval_double(n->lhs);
  double b = eval_double(n->rhs);
  switch (n->kind) {
    case ND_EQ: return a == b;
    case ND_NE: return a != b;
    case ND_LT: return a < b;
  }
  return a <= b;
}

static long long eval2(Node* n, Obj** label) {
  add_type(n);
  if (is_flonum(n->ty)) error_tok(n->tok, "esperava constante inteira");
  if ((n->kind == ND_EQ || n->kind == ND_NE || n->kind == ND_LT || n->kind == ND_LE) &&
      is_flonum(n->lhs->ty))
    return eval_fcmp(n);
  if (n->kind == ND_VAR && cev_n) {
    int ci;   /* parametro de uma funcao constexpr que esta sendo calculada */
    for (ci = cev_n - 1; ci >= 0; ci--)
      if (cev_var[ci] == n->var) {
        if (cev_bad[ci]) error_tok(n->tok, "nao e uma constante");
        return cev_val[ci];
      }
  }
  if (n->kind == ND_FUNCALL && opt_cpp && n->lhs->kind == ND_VAR && n->lhs->var->is_function &&
      n->lhs->var->method_kind && n->args && !n->args->next) {
    /* x.size() / x.length() com x = constexpr Tipo x("texto") */
    Node* a = n->args;
    char* fnm = n->lhs->var->name;
    int fl = (int)strlen(fnm);
    while (a && (a->kind == ND_CAST || a->kind == ND_ADDR)) a = a->lhs;
    if (a && a->kind == ND_VAR && a->var->cstr_len > 0 &&
        ((fl > 5 && !strcmp(fnm + fl - 5, "_size")) || (fl > 7 && !strcmp(fnm + fl - 7, "_length"))))
      return a->var->cstr_len - 1;
  }
  if (n->kind == ND_FUNCALL && opt_cpp && n->lhs->kind == ND_VAR && n->lhs->var->is_function)
    force_body(n->lhs->var);
  if (n->kind == ND_FUNCALL && opt_cpp && n->lhs->kind == ND_VAR && n->lhs->var->is_function &&
      n->lhs->var->body && !n->lhs->var->method_kind) {
    /* constexpr: funcao cujo corpo e so "return expr;" vale a expr, com os
     * parametros valendo os argumentos (que tambem tem de ser constantes) */
    Obj* cf = n->lhs->var;
    Node* st = cf->body->body;
    while (st && st->kind == ND_BLOCK && !st->next) st = st->body;
    if (st && st->kind == ND_RETURN && st->lhs && !st->next) {
      long long vals[16];
      char bad[16];
      Obj* p;
      Node* a;
      int na = 0;
      int i;
      long long r;
      for (a = n->args; a; a = a->next) {
        if (na >= 16) error_tok(n->tok, "nao e uma constante");
        /* size(vetor): o argumento e um endereco, e o corpo (return N;) nem olha */
        bad[na] = a->ty && !is_integer(a->ty) && !is_flonum(a->ty) && a->ty->kind != TY_BOOL;
        vals[na] = bad[na] ? 0 : eval(a);
        na++;
      }
      for (p = cf->params, i = 0; p; p = p->next, i++) {}
      if (i != na || cev_n + na > 64) error_tok(n->tok, "nao e uma constante");
      for (p = cf->params, i = 0; p; p = p->next, i++) {
        cev_var[cev_n + i] = p;
        cev_val[cev_n + i] = vals[i];
        cev_bad[cev_n + i] = bad[i];
      }
      cev_n += na;
      r = eval(st->lhs);
      cev_n -= na;
      return r;
    }
  }
  switch (n->kind) {
    case ND_ADD: return eval2(n->lhs, label) + eval(n->rhs);
    case ND_SUB: return eval2(n->lhs, label) - eval(n->rhs);
    case ND_MUL: return eval(n->lhs) * eval(n->rhs);
    case ND_DIV: {
      long long b = eval(n->rhs);
      if (!b) error_tok(n->tok, "divisao por zero");
      if (n->ty->is_unsigned) return (long long)((unsigned long long)eval(n->lhs) / (unsigned long long)b);
      return eval(n->lhs) / b;
    }
    case ND_MOD: {
      long long b = eval(n->rhs);
      if (!b) error_tok(n->tok, "divisao por zero");
      if (n->ty->is_unsigned) return (long long)((unsigned long long)eval(n->lhs) % (unsigned long long)b);
      return eval(n->lhs) % b;
    }
    case ND_NEG: return -eval(n->lhs);
    case ND_BAND: return eval(n->lhs) & eval(n->rhs);
    case ND_BOR: return eval(n->lhs) | eval(n->rhs);
    case ND_BXOR: return eval(n->lhs) ^ eval(n->rhs);
    case ND_SHL: return trunc_to(eval(n->lhs) << eval(n->rhs), n->ty);
    case ND_SHR:
      if (n->ty->is_unsigned && n->ty->size == 4)
        return (long long)((unsigned)eval(n->lhs) >> eval(n->rhs));
      if (n->ty->is_unsigned) return (long long)((unsigned long long)eval(n->lhs) >> eval(n->rhs));
      return eval(n->lhs) >> eval(n->rhs);
    case ND_EQ: return eval(n->lhs) == eval(n->rhs);
    case ND_NE: return eval(n->lhs) != eval(n->rhs);
    case ND_LT:
      if (n->lhs->ty->is_unsigned)
        return (unsigned long long)eval(n->lhs) < (unsigned long long)eval(n->rhs);
      return eval(n->lhs) < eval(n->rhs);
    case ND_LE:
      if (n->lhs->ty->is_unsigned)
        return (unsigned long long)eval(n->lhs) <= (unsigned long long)eval(n->rhs);
      return eval(n->lhs) <= eval(n->rhs);
    case ND_COND: return eval(n->cond) ? eval2(n->then, label) : eval2(n->els, label);
    case ND_COMMA: return eval2(n->rhs, label);
    case ND_NOT: return !eval(n->lhs);
    case ND_BNOT: return trunc_to(~eval(n->lhs), n->ty);
    case ND_LOGAND: return eval(n->lhs) && eval(n->rhs);
    case ND_LOGOR: return eval(n->lhs) || eval(n->rhs);
    case ND_CAST: {
      long long v;
      if (is_flonum(n->lhs->ty)) {
        double d = eval_double(n->lhs);
        if (n->ty->kind == TY_BOOL) return d != 0;
        if (n->ty->is_unsigned && n->ty->size == 8) return (long long)(unsigned long long)d;
        return trunc_to((long long)d, n->ty);
      }
      v = eval2(n->lhs, label);
      if (is_integer(n->ty) && !(label && *label)) return trunc_to(v, n->ty);
      return v;
    }
    case ND_ADDR: return eval_rval(n->lhs, label);
    case ND_MEMBER:
      if (!label) error_tok(n->tok, "nao e uma constante");
      if (n->ty->kind != TY_ARRAY) error_tok(n->tok, "inicializador invalido");
      return eval_rval(n->lhs, label) + n->member->offset;
    case ND_VAR:
      if (opt_cpp && n->var->has_lconst) return n->var->lconst;
      /* num .cpp, "const int N = 4;" e constexpr valem como constante */
      if (!label && !(opt_cpp && !n->var->is_local && is_integer(n->var->ty) && n->var->init_data))
        error_tok(n->tok, "nao e uma constante");
      if (!n->var->is_local && is_integer(n->var->ty) && n->var->init_data && !n->var->rel) {
        /* extensao do gcc: "static const int x = 204;" dentro de um
         * inicializador estatico vale o valor */
        long long v = 0;
        int i;
        for (i = n->var->ty->size - 1; i >= 0; i--)
          v = (long long)(((unsigned long long)v << 8) | (unsigned char)n->var->init_data[i]);
        return trunc_to(v, n->var->ty);
      }
      if (n->var->ty->kind != TY_ARRAY && n->var->ty->kind != TY_FUNC)
        error_tok(n->tok, "inicializador invalido");
      if (n->var->is_local) error_tok(n->tok, "endereco de variavel local nao e constante");
      *label = n->var;
      return 0;
    case ND_NUM: return n->val;
  }
  error_tok(n->tok, "nao e uma constante");
  return 0;
}

static long long eval_rval(Node* n, Obj** label) {
  switch (n->kind) {
    case ND_VAR:
      if (n->var->is_local) error_tok(n->tok, "endereco de variavel local nao e constante");
      if (!label) error_tok(n->tok, "nao e uma constante");   /* &x num lugar que so aceita numero */
      *label = n->var;
      return 0;
    case ND_DEREF: return eval2(n->lhs, label);
    case ND_MEMBER: return eval_rval(n->lhs, label) + n->member->offset;
  }
  error_tok(n->tok, "inicializador invalido");
  return 0;
}

static long long eval(Node* n) { return eval2(n, NULL); }

long long const_expr_value(Node* n) { return eval(n); }

static int is_const_expr(Node* n) {
  add_type(n);
  switch (n->kind) {
    case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_BAND: case ND_BOR:
    case ND_BXOR: case ND_SHL: case ND_SHR: case ND_EQ: case ND_NE: case ND_LT: case ND_LE:
    case ND_LOGAND: case ND_LOGOR:
      return is_const_expr(n->lhs) && is_const_expr(n->rhs);
    case ND_COND:
      if (!is_const_expr(n->cond)) return 0;
      return is_const_expr(eval(n->cond) ? n->then : n->els);
    case ND_COMMA: return is_const_expr(n->rhs);
    case ND_NEG: case ND_NOT: case ND_BNOT: case ND_CAST: return is_const_expr(n->lhs);
    case ND_NUM: return 1;
    case ND_VAR:
      if (!opt_cpp || !is_integer(n->var->ty)) return 0;
      if (n->var->has_lconst) return 1;
      return !n->var->is_local && n->var->ty->is_const && n->var->init_data && !n->var->rel;
  }
  return 0;
}

/* ---------- C++: chamadas, new/delete, destruidores ---------- */
static char* take_symbol(char* name) {
  if (raw_symbol) {
    raw_symbol = 0;
    return name;
  }
  if (ns_name) return join_name(ns_name, name);
  return name;
}

static void add_ns(char* name) {
  NsName* n;
  if (is_namespace(name)) return;
  n = (NsName*)xalloc((int)sizeof(NsName));
  n->name = name;
  n->next = namespaces;
  namespaces = n;
}

static Node* addr_of_var(Obj* v, Token* tok) {
  return new_unary(ND_ADDR, new_var_node(v, tok), tok);
}

static Node* call_mangle(char* mang, Node* arg, Token* tok) {
  Obj* fn;
  mang = intern(mang, (int)strlen(mang));
  fn = find_global(mang);
  Node* n;
  if (!fn) error_tok(tok, "nao achei '%s'", mang);
  add_type(arg);
  arg->next = NULL;
  n = new_unary(ND_FUNCALL, new_var_node(fn, tok), tok);
  n->func_ty = fn->ty;
  n->ty = fn->ty->base;
  n->args = arg;
  if (is_struct(n->ty)) n->ret_buf = new_lvar("", n->ty);
  return n;
}

static Obj* ensure_fn(char* name, Type* ret) {
  Obj* g;
  name = intern(name, (int)strlen(name));
  g = find_global(name);
  Scope* save;
  Type* ft;
  if (g) return g;
  save = scope;
  while (scope->next) scope = scope->next;
  ft = func_type(ret);
  ft->no_proto = 1;
  g = new_gvar(name, ft);
  g->is_function = 1;
  scope = save;
  return g;
}

static void push_dtor(Obj* var, char* mangle) {
  DtorUse* d = (DtorUse*)xalloc((int)sizeof(DtorUse));
  d->var = var;
  d->mangle = mangle;
  d->depth = scope_depth;
  d->next = dtor_stack;
  dtor_stack = d;
}

static Node* dtor_call(DtorUse* d, Token* tok) {
  Node* arg;
  if (d->var) arg = addr_of_var(d->var, tok);
  else if (d->mem) {
    Node* m = new_unary(ND_MEMBER, new_unary(ND_DEREF, new_var_node(d->self, tok), tok), tok);
    m->member = d->mem;
    add_type(m->lhs);
    arg = new_unary(ND_ADDR, m, tok);
  } else arg = new_cast(new_var_node(d->self, tok), pointer_to(d->as_ty));
  return call_mangle(d->mangle, arg, tok);
}

static Node* dtor_stmt(DtorUse* d, Token* tok) {
  if (d->txt) {
    Token* dummy;
    Node* st = stmt(&dummy, txt_tokens(d->txt, tok));
    add_type(st);
    return st;
  }
  return new_unary(ND_EXPR_STMT, dtor_call(d, tok), tok);
}

static Node* take_dtor_stmts(int depth, Token* tok) {
  Node head;
  Node* cur = &head;
  head.next = NULL;
  while (dtor_stack && dtor_stack->depth == depth) {
    DtorUse* d = dtor_stack;
    dtor_stack = d->next;
    cur = cur->next = dtor_stmt(d, tok);
  }
  return head.next;
}

/* Endereco de um valor: o da propria variavel ou, para um valor calculado,
 * o de uma variavel escondida que o guarda ate o fim da funcao. */
static Node* addr_of_value(Node* e, Token* tok) {
  Obj* tmp;
  Node* p;
  add_type(e);
  /* cast para o mesmo tipo (o add_type poe um em cada lado do ?:) nao conta */
  while (e->kind == ND_CAST && e->lhs->ty && !is_struct(e->ty) && e->lhs->ty->kind != TY_ARRAY &&
         e->lhs->ty->kind != TY_FUNC && type_sig(e->lhs->ty) == type_sig(e->ty))
    e = e->lhs;
  if (e->kind == ND_DEREF) return e->lhs;
  if (e->kind == ND_VAR || e->kind == ND_MEMBER) return new_unary(ND_ADDR, e, tok);
  if (e->kind == ND_COND) {
    /* c ? a : b  ->  c ? &a : &b */
    Node* c = new_node(ND_COND, tok);
    c->cond = e->cond;
    c->then = addr_of_value(e->then, tok);
    c->els = addr_of_value(e->els, tok);
    add_type(c);
    return c;
  }
  if (e->kind == ND_COMMA) {
    Node* c = new_binary(ND_COMMA, e->lhs, addr_of_value(e->rhs, tok), tok);
    add_type(c);
    return c;
  }
  if (e->kind == ND_FUNCALL && e->ret_buf) {
    /* objeto devolvido por valor: ja esta numa variavel escondida */
    Node* c = new_binary(ND_COMMA, e, new_unary(ND_ADDR, new_var_node(e->ret_buf, tok), tok), tok);
    add_type(c);
    return c;
  }
  if (!cur_fn && opt_cpp) {
    /* fora de funcao so pode ser dentro de um decltype: o valor nao existe, vale o tipo */
    Node* tn = new_node(ND_NULL_EXPR, tok);
    tn->ty = pointer_to(e->ty);
    return tn;
  }
  if (!cur_fn) error_tok(tok, "referencia precisa de uma variavel");
  tmp = new_lvar("", e->ty);
  p = new_binary(ND_COMMA, new_binary(ND_ASSIGN, new_var_node(tmp, tok), e, tok),
                 new_unary(ND_ADDR, new_var_node(tmp, tok), tok), tok);
  add_type(p);
  return p;
}

static Node* bind_ref(Node* arg, Type* param) {
  add_type(arg);
  /* T (&a)[N] com um vetor: a propria memoria do vetor */
  if (param->base && param->base->kind == TY_ARRAY && arg->ty->kind == TY_ARRAY)
    return new_cast(new_unary(ND_ADDR, arg, arg->tok), param);
  if (opt_cpp && !is_struct(arg->ty) && param->base && !is_struct(param->base)) {
    /* int& r = (x |= y);  return x += y;  -- a atribuicao e um lvalue: vale o destino */
    Node* q = arg;
    while (q->kind == ND_COMMA) q = q->rhs;
    if (q->kind == ND_ASSIGN && (q->lhs->kind == ND_VAR || q->lhs->kind == ND_MEMBER || q->lhs->kind == ND_DEREF) &&
        q->lhs->ty && type_sig(q->lhs->ty) == type_sig(param->base))
      return new_cast(new_unary(ND_ADDR, arg, arg->tok), param);
  }
  /* valor de outro tipo simples (f(5) com const long& ...): converte antes */
  if (!is_struct(arg->ty) && param->base && !is_struct(param->base) && param->base->kind != TY_VOID &&
      ((arg->kind != ND_DEREF && arg->kind != ND_VAR && arg->kind != ND_MEMBER) ||
       ((arg->ty->kind == TY_ARRAY || arg->ty->kind == TY_FUNC) && param->base->kind == TY_PTR) ||
       type_sig(arg->ty) != type_sig(param->base)))
    arg = new_cast(arg, param->base);   /* inclui "texto" para const char*&: o ponteiro, nao as letras */
  return new_cast(adjust_base(addr_of_value(arg, arg->tok), arg->ty, param->base, arg->tok), param);
}

static Member* find_member_deep(Type* ty, Token* name) {
  Member* m = get_member(ty, name);
  while (m && !m->name) m = get_member(m->ty, name);
  return m;
}

/* Variavel global declarada de dentro de qualquer escopo (extern ate alguem definir). */
static Obj* global_obj(char* name, Type* ty, Token* tok) {
  Obj* g = find_global(name);
  Scope* save;
  if (g) return g;
  save = scope;
  while (scope->next) scope = scope->next;
  g = new_gvar(name, ty);
  scope = save;
  g->is_extern = 1;
  g->tok = tok;
  return g;
}

/* auto x = valor;  auto* p = valor;  auto& r = valor;  -- o tipo e o do valor */
static Type* auto_base(Token* tok) {
  Token* t = tok;
  Token* dummy;
  Node* e;
  Type* ty;
  int stars = 0;
  while (tok_punct(t, '*') || tok_punct(t, '&') || tok_punct(t, P_LAND) || is_kw(t, k_const)) {
    if (tok_punct(t, '*')) stars++;
    t = t->next;
  }
  if (t->kind != TK_IDENT || !tok_punct(t->next, '='))
    error_tok(t, "auto precisa de um valor inicial");
  {
    TempUse* mark = temps;
    e = assign(&dummy, t->next->next);
    add_type(e);
    temps = mark;
  }
  ty = e->ty;
  if (ty->kind == TY_ARRAY) ty = pointer_to(ty->base);
  else if (ty->kind == TY_FUNC) ty = pointer_to(ty);
  while (stars-- > 0) {
    if (ty->kind != TY_PTR) error_tok(t, "auto*: o valor nao e um ponteiro");
    ty = ty->base;
  }
  if (ty->kind == TY_VOID) error_tok(t, "auto com valor void");
  return ty;
}

/* break/continue: antes do salto, os destrutores dos objetos dos blocos que
 * ficam para tras (os declarados dentro do laco ou do switch) */
static Node* jump_with_dtors(Node* jmp, Token* tok) {
  Node head;
  Node* cur = &head;
  Node* blk;
  DtorUse* d;
  if (!opt_cpp) return jmp;
  head.next = NULL;
  for (d = dtor_stack; d && d->depth > jmp->target->sdepth; d = d->next) cur = cur->next = dtor_stmt(d, tok);
  if (!head.next) return jmp;
  cur->next = jmp;
  blk = new_node(ND_BLOCK, tok);
  blk->body = head.next;
  return blk;
}

static Node* return_with_dtors(Node* ret, Token* tok) {
  Node* blk;
  Node head;
  Node* cur;
  DtorUse* d;
  if (!dtor_stack) return ret;
  blk = new_node(ND_BLOCK, tok);
  cur = &head;
  head.next = NULL;
  if (ret->lhs && ret->lhs->ty && ret->lhs->ty->kind != TY_VOID) {
    Obj* tmp = new_lvar("", ret->lhs->ty);
    Node* asg = new_binary(ND_ASSIGN, new_var_node(tmp, tok), ret->lhs, tok);
    cur = cur->next = new_unary(ND_EXPR_STMT, asg, tok);
    ret->lhs = new_var_node(tmp, tok);
  }
  for (d = dtor_stack; d; d = d->next) {
    if (d->var && d->var == ret_moved) continue;
    cur = cur->next = dtor_stmt(d, tok);
  }
  cur->next = ret;
  blk->body = head.next;
  return blk;
}

static int can_access(Member* m) {
  Type* c;
  if (!m || m->access == AC_PUBLIC) return 1;
  if (m->owner && class_root(m->owner)->has_friends) return 1;
  if (!cur_class || !m->owner) return 0;
  {
    /* a classe de dentro enxerga o que a de fora enxerga */
    Type* o;
    for (o = cur_class; o; o = class_root(o)->outer) {
      if (m->access == AC_PRIVATE) {
        if (o == m->owner) return 1;
        continue;
      }
      for (c = o; c; c = c->parent)
        if (c == m->owner) return 1;
    }
  }
  return 0;
}

/* o elemento (classe) de um vetor de objetos; NULL se nao e isso */
static Type* arr_obj_elem(Type* ty) {
  Type* el = ty;
  if (!ty || ty->kind != TY_ARRAY) return NULL;
  while (el->kind == TY_ARRAY) el = el->base;
  if (!is_struct(el) || !el->is_class || el->size <= 0) return NULL;
  return el;
}

/* nomes escondidos para o elemento e para a variavel de um vetor local de
 * objetos: os comandos de construir e desfazer sao escritos como texto */
static void arr_obj_names(Obj* var, Type* el, char** tn, char** vn) {
  static int nla;
  char* a = format("__lat%d", nla);
  char* b = format("__lav%d", nla++);
  a = intern(a, (int)strlen(a));
  b = intern(b, (int)strlen(b));
  push_scope(a)->type_def = class_root(el);
  push_scope(b)->var = var;
  *tn = a;
  *vn = b;
}

/* Vetor local de objetos com construtor: T v[N];  T v[N] = {a, b};  T v[] = {a, b};
 * Cada valor da lista constroi um elemento (um {x, y} da os argumentos do
 * construtor); os que sobram usam o construtor sem argumentos. tok depois do
 * declarador; devolve o token depois do valor inicial. */
static Token* arr_obj_construct(Node** pcur, Token* tok, Obj* var, Token* at) {
  Type* el = arr_obj_elem(var->ty);
  Node* cur = *pcur;
  Token* lb = NULL;
  Token* dummy;
  Node* st;
  char* tn;
  char* vn;
  int count;
  int i = 0;
  if (tok_punct(tok, '=') && tok_punct(tok->next, '{')) lb = tok->next;
  else if (tok_punct(tok, '{')) lb = tok;
  else if (tok_punct(tok, '=')) error_tok(tok, "vetor de objetos: esperava uma lista entre chaves");
  if (lb) {
    Token* u;
    int n = 0;
    int d = 0;
    int some = 0;
    if (var->ty->base->kind == TY_ARRAY) error_tok(lb, "lista de valores para vetor de objetos com mais de uma dimensao");
    for (u = lb->next;; u = u->next) {
      if (u->kind == TK_EOF) error_tok(lb, "falta '}'");
      if (tok_punct(u, '(') || tok_punct(u, '{') || tok_punct(u, '[')) d++;
      else if (tok_punct(u, ')') || tok_punct(u, ']')) d--;
      else if (tok_punct(u, '}')) {
        if (d == 0) break;
        d--;
      } else if (d == 0 && tok_punct(u, ',')) {
        if (some) n++;
        some = 0;
        continue;
      }
      some = 1;
    }
    if (some) n++;
    if (var->ty->array_len < 0) var->ty = array_of(var->ty->base, n);
    else if (n > var->ty->array_len) error_tok(lb, "valores demais para o vetor");
  }
  if (var->ty->size < 0) error_tok(at, "vetor sem tamanho");
  arr_obj_names(var, el, &tn, &vn);
  if (lb) {
    Token* u = lb->next;
    while (!tok_punct(u, '}')) {
      Token* from = u;
      Token* e;
      Token* to;
      Token* toks;
      int d = 0;
      for (e = u;; e = e->next) {
        if (tok_punct(e, '(') || tok_punct(e, '{') || tok_punct(e, '[')) d++;
        else if (tok_punct(e, ')') || tok_punct(e, ']')) d--;
        else if (tok_punct(e, '}')) {
          if (d == 0) break;
          d--;
        } else if (d == 0 && tok_punct(e, ',')) break;
      }
      to = e;
      if (tok_punct(from, '{') && skip_braces(from) == e) {
        /* {x, y}: os argumentos do construtor do elemento */
        Token* cb;
        for (cb = from; cb->next != e; cb = cb->next) {}
        from = from->next;
        to = cb;
      }
      toks = txt_tokens(format("new ((%s*)%s + %d) %s(", tn, vn, i, tn), at);
      toks = tok_join(toks, copy_toks(from, to, at));
      toks = tok_join(toks, txt_tokens(");", at));
      st = stmt(&dummy, toks);
      add_type(st);
      cur = cur->next = st;
      i++;
      u = tok_punct(e, ',') ? e->next : e;
    }
    tok = u->next;
  }
  count = var->ty->size / el->size;
  if (i < count) {
    if (!has_default_ctor(el)) error_tok(at, "os elementos do vetor precisam de valor");
    st = stmt(&dummy, txt_tokens(format("for (unsigned __ai = %d; __ai < %d; __ai++) new ((%s*)%s + __ai) %s();",
                                        i, count, tn, vn, tn), at));
    add_type(st);
    cur = cur->next = st;
  }
  *pcur = cur;
  return tok;
}

/* ...e, no fim do bloco, o destrutor de cada elemento, de tras para frente */
static void arr_obj_push_dtor(Obj* var, Token* at) {
  Type* el = arr_obj_elem(var->ty);
  DtorUse* d;
  char* tn;
  char* vn;
  (void)at;
  if (!el || !find_dtor_up(el) || var->ty->size <= 0) return;
  arr_obj_names(var, el, &tn, &vn);
  d = (DtorUse*)xalloc((int)sizeof(DtorUse));
  d->txt = format("for (unsigned __ai = %d; __ai > 0; __ai--) ((%s*)%s + (__ai - 1))->~%s();", var->ty->size / el->size,
                  tn, vn, tn);
  d->depth = scope_depth;
  d->next = dtor_stack;
  dtor_stack = d;
}

/* ---------- declaracoes locais ---------- */
static Node* declaration(Token** rest, Token* tok, Type* base, VarAttr* attr) {
  Node head;
  Node* cur = &head;
  int i = 0;
  head.next = NULL;
  while (!tok_punct(tok, ';')) {
    Type* ty;
    char* name;
    Obj* var;
    Obj* dyn = NULL;      /* static local de C++ iniciado na primeira passada */
    Node* before = NULL;
    TempUse* mark = temps;
    if (i++ > 0) tok = skip(tok, ',');
    if (attr && attr->is_auto) base = auto_base(tok);
    local_ctor_ok = 1;
    ty = declarator(&tok, tok, base);
    local_ctor_ok = 0;
    if (ty->kind == TY_VOID) error_tok(tok, "variavel do tipo void");
    if (!ty->name) error_tok(tok, "falta o nome da variavel");
    name = ty->name->name;
    if (opt_cpp && tok_punct(tok, '=') && tok_punct(tok->next, '{') && is_struct(ty) && ty->is_class && ctor_head(ty) &&
        !(class_aggregate(ty) && !tok_punct(tok->next->next, '}')) &&
        !(ilist_ctor_elem(ty) && !tok_punct(tok->next->next, '}'))) {
      /* T x = {a, b};  com construtor: o mesmo que T x(a, b); */
      tok = tok->next;
      brace_to_paren(tok);
    }
    if (opt_cpp && attr && attr->is_constexpr && !attr->static_kw && !is_struct(ty) && ty->kind != TY_ARRAY &&
        tok_punct(tok, '=')) {
      /* constexpr local com valor que o cc calcula: constante com nome unico;
       * se nao calcula (funcao constexpr com mais de um comando), e uma
       * variavel local comum, iniciada na hora */
      Obj* g = new_anon_gvar(ty);
      Token* t2;
      g->name = format("%s.%d", name, uniq++);
      g->tok = ty->name;
      if (try_const_init(&t2, tok->next, g)) {
        push_scope(name)->var = g;
        tok = t2;
        continue;
      }
      g->is_definition = 0;
      g->is_tentative = 0;
      g->is_extern = 1;
    } else if (attr && attr->is_static &&
               !(opt_cpp && attr->is_constexpr && !attr->static_kw && (is_struct(ty) || !tok_punct(tok, '='))) &&
               /* static constexpr de classe com construtor: vale como local comum (refeito a cada chamada) */
               !(opt_cpp && attr->is_constexpr && attr->static_kw && is_struct(ty) && ty->is_class && ctor_head(ty))) {
      /* static local: global com nome unico "nome.N", como o gcc (o TROCA
       * tira o ".N" e acha a mesma variavel no kernel do gcc) */
      Obj* g = new_anon_gvar(ty);
      g->name = format("%s.%d", name, uniq++);
      push_scope(name)->var = g;
      g->tok = ty->name;
      if (!opt_cpp || cur_fn == NULL) {
        if (tok_punct(tok, '=')) gvar_initializer(&tok, tok->next, g);
        else g->is_tentative = 1;
        continue;
      }
      /* C++: o valor pode ser calculado na hora (static const auto& loc =
       * f();) ou vir de um construtor. O que da para calcular agora vira
       * dado; o resto roda na primeira passada, guardado por uma marca. */
      if (!ty->is_ref && !(is_struct(ty) && ty->is_class && ctor_head(ty)) && !tok_punct(tok, '(') &&
          !tok_punct(tok, '{')) {
        Token* t2;
        if (!tok_punct(tok, '=')) {
          g->is_tentative = 1;
          continue;
        }
        if (try_const_init(&t2, tok->next, g)) {
          tok = t2;
          continue;
        }
      }
      dyn = g;
    }
    if (dyn) {
      var = dyn;
      before = cur;
      goto init_value;
    }
    if (attr && attr->is_extern) {
      Obj* g = find_global(name);
      if (!g) {
        Scope* save = scope;
        while (scope->next) scope = scope->next;
        g = new_gvar(name, ty);
        g->is_extern = 1;
        g->is_function = ty->kind == TY_FUNC;
        g->tok = ty->name;
        scope = save;
      }
      push_scope(name)->var = g;
      continue;
    }
    if (ty->kind == TY_FUNC) {
      Obj* g = find_global(name);
      if (!g) {
        Scope* save = scope;
        while (scope->next) scope = scope->next;
        g = new_gvar(name, ty);
        g->is_function = 1;
        g->tok = ty->name;
        scope = save;
      }
      push_scope(name)->var = g;
      continue;
    }
    var = new_lvar(name, ty);
    var->tok = ty->name;
  init_value:
    if (ty->is_ref) {
      Node* rhs;
      Node* slot;
      if (opt_cpp && (tok_punct(tok, '(') || tok_punct(tok, '{'))) {
        int close = tok_punct(tok, '(') ? ')' : '}';   /* T& r(x) e T& r{x} */
        rhs = bind_ref(assign(&tok, tok->next), ty);
        tok = skip(tok, close);
      } else {
        if (!tok_punct(tok, '=')) error_tok(ty->name, "referencia sem valor inicial");
        rhs = bind_ref(assign(&tok, tok->next), ty);
      }
      slot = new_var_node(var, ty->name);
      cur = cur->next = new_unary(ND_EXPR_STMT, new_binary(ND_ASSIGN, slot, rhs, ty->name), ty->name);
    } else if (opt_cpp && !is_struct(ty) && ty->kind != TY_ARRAY && (tok_punct(tok, '(') || tok_punct(tok, '{'))) {
      /* int x(valor), int x{valor}, int x{}: tipo simples com valor entre parenteses ou chaves */
      Token* at = tok;
      int close = tok_punct(tok, '(') ? ')' : '}';
      Node* v;
      if (tok_punct(tok->next, close)) {
        v = new_typed_num(0, ty_int, at);
        tok = tok->next->next;
      } else {
        v = assign(&tok, tok->next);
        tok = skip(tok, close);
      }
      v = new_cast(user_conv(v, ty, at), ty);
      cur = cur->next = new_unary(ND_EXPR_STMT, new_binary(ND_ASSIGN, new_var_node(var, at), v, at), at);
    } else if (ty->is_class && tok_punct(tok, '(')) {
      Node* call;
      /* T x(args): o construtor que aceita; T x(outro T) sem construtor de copia copia os bytes */
      if (opt_cpp && attr && attr->is_constexpr && tok->next->kind == TK_STR) {
        /* constexpr string_view x("..." "..."): o tamanho e conhecido */
        Token* st = tok->next;
        int total = 1;
        for (; st->kind == TK_STR; st = st->next) total += st->slen - 1;
        if (tok_punct(st, ')')) var->cstr_len = total;
      }
      call = ctor_args_call(&tok, tok->next, ty, addr_of_var(var, ty->name), ty->name);
      add_type(call);
      cur = cur->next = new_unary(ND_EXPR_STMT, call, ty->name);
    } else if (tok_punct(tok, '=') && ty->is_class && ctor_head(ty) && !(opt_cpp && tok_punct(tok->next, '{'))) {
      /* T x = valor: o construtor que aceita o valor; se o valor ja e um T
       * e nao ha construtor de copia, copia os bytes */
      Token* at = tok;
      Node* raw[1];
      Node* e;
      raw[0] = assign(&tok, tok->next);
      add_type(raw[0]);
      e = addr_of_var(var, at);
      add_type(e);
      if (is_struct(raw[0]->ty) && derives_from(raw[0]->ty, ty) == 1 && temp_moved(raw[0])) {
        /* o valor e um temporario da mesma classe: fica sendo a variavel */
        e = new_binary(ND_ASSIGN, new_var_node(var, at), raw[0], at);
      } else {
        e = construct_from(ty, e, raw, 1, at);
      }
      cur = cur->next = new_unary(ND_EXPR_STMT, e, at);
    } else if (opt_cpp && is_struct(ty) && ty->is_class && ilist_ctor_elem(ty) &&
               ((tok_punct(tok, '{') && !tok_punct(tok->next, '}')) ||
                (tok_punct(tok, '=') && tok_punct(tok->next, '{') && !tok_punct(tok->next->next, '}')))) {
      /* T x{a, b, c};  T x = {a, b, c};  -- pelo construtor de lista */
      Node* raw[1];
      Node* e;
      Token* lb2 = tok_punct(tok, '=') ? tok->next : tok;
      raw[0] = ilist_value(&tok, lb2, ilist_ctor_elem(ty));
      e = construct_from(class_root(ty), addr_of_var(var, ty->name), raw, 1, ty->name);
      add_type(e);
      cur = cur->next = new_unary(ND_EXPR_STMT, e, ty->name);
    } else if (opt_cpp && is_struct(ty) && ty->is_class && ctor_head(ty) && class_aggregate(ty) && has_default_ctor(ty) &&
               (tok_punct(tok, '{') || (tok_punct(tok, '=') && tok_punct(tok->next, '{')))) {
      /* agregado com construtor implicito: T x{a, b};  T x = {a, b}; */
      Node* e = agg_class_init(&tok, tok_punct(tok, '=') ? tok->next : tok, class_root(ty), var);
      cur = cur->next = new_unary(ND_EXPR_STMT, e, ty->name);
    } else if (opt_cpp && arr_obj_elem(ty) && ctor_head(arr_obj_elem(ty))) {
      tok = arr_obj_construct(&cur, tok, var, ty->name);
    } else if (tok_punct(tok, '=') || (opt_cpp && tok_punct(tok, '{'))) {
      Node* e;
      /* T x = {...};  e, num .cpp,  T x{...};  int v[4]{}; */
      if (opt_cpp && tok_punct(tok, '=') && is_integer(ty) && ty->is_const) {
        /* const int N = 128; com valor simples: N serve de constante (char buf[N]) */
        Token* u;
        int simple = 1;
        for (u = tok->next; !tok_punct(u, ';') && !tok_punct(u, ','); u = u->next)
          if (u->kind == TK_EOF || u->kind == TK_STR || tok_punct(u, '{') || tok_punct(u, '[') || tok_punct(u, '(')) {
            simple = 0;
            break;
          }
        if (simple) {
          Token* t2;
          Node* ce = assign(&t2, tok->next);
          if ((tok_punct(t2, ';') || tok_punct(t2, ',')) && is_const_expr(ce)) {
            var->lconst = eval(new_cast(ce, ty));
            var->has_lconst = 1;
          }
        }
      }
      e = lvar_initializer(&tok, tok_punct(tok, '=') ? tok->next : tok, var);
      cur = cur->next = new_unary(ND_EXPR_STMT, e, tok);
    } else if (ty->is_class && ctor_head(ty)) {
      cur = cur->next = new_unary(ND_EXPR_STMT, default_ctor_call(ty, addr_of_var(var, ty->name), ty->name), ty->name);
    }
    if (temps != mark) {
      /* referencia presa a um temporario: ele vive ate o fim do bloco;
       * senao os temporarios do valor inicial morrem aqui */
      if (ty->kind == TY_PTR && ty->is_ref) keep_temps(mark);
      else cur->lhs = end_full(cur->lhs, mark, 0);
    }
    if (dyn) {
      /* static local: if (!marca) { marca = 1; valor inicial }  (o destrutor nao roda) */
      Obj* guard = new_anon_gvar(ty_int);
      Node* blk = new_node(ND_BLOCK, ty->name);
      Node* ifn = new_node(ND_IF, ty->name);
      Node* set = new_unary(ND_EXPR_STMT,
                            new_binary(ND_ASSIGN, new_var_node(guard, ty->name), new_num(1, ty->name), ty->name),
                            ty->name);
      set->next = before->next;
      blk->body = set;
      ifn->cond = new_unary(ND_NOT, new_var_node(guard, ty->name), ty->name);
      ifn->then = blk;
      before->next = ifn;
      cur = ifn;
      continue;
    }
    if (ty->is_class) {
      Member* d = find_dtor_up(ty);
      if (d) push_dtor(var, d->mangle);
    } else if (opt_cpp && arr_obj_elem(var->ty)) {
      arr_obj_push_dtor(var, ty->name);
    }
    if (var->ty->size < 0 || (var->ty->kind == TY_ARRAY && var->ty->array_len < 0))
      error_tok(ty->name, "variavel com tipo incompleto");
    if (var->ty->kind == TY_VOID) error_tok(ty->name, "variavel void");
  }
  {
    Node* n = new_node(ND_BLOCK, tok);
    n->body = head.next;
    *rest = tok->next;
    return n;
  }
}

/* ---------- comandos ---------- */
static int is_label(Token* tok) {
  return tok->kind == TK_IDENT && !is_keyword(tok) && tok_punct(tok->next, ':');
}

/* _Static_assert(expr, "msg");  (C11) -- no topo do arquivo e em blocos */
static Token* static_assert_decl(Token* tok) {
  Token* start = tok;
  Node* n;
  tok = skip(tok->next, '(');
  n = conditional(&tok, tok);
  if (consume(&tok, tok, ','))
    while (tok->kind == TK_STR) tok = tok->next;
  tok = skip(tok, ')');
  tok = skip(tok, ';');
  if (!eval(n)) error_tok(start, "_Static_assert falhou");
  return tok;
}

/* Comando que comeca por um tipo mas e uma expressao: Tipo(args)(x);
 * Tipo<T>(args).metodo();  -- um objeto temporario usado na hora. */
static int temp_expr_start(Token* tok) {
  Token* a;
  Token* e;
  if (!opt_cpp || tok->kind != TK_IDENT || is_keyword(tok)) return 0;
  if (namespaces && tok_punct(tok->next, P_SCOPE)) tok = skip_ns_qual(tok, NULL);   /* std::string().swap(x); */
  if (tok->kind != TK_IDENT || is_keyword(tok)) return 0;
  a = tok->next;
  if (have_tmpl && tok_punct(a, '<') && find_tmpl_tok(tok, 1)) a = skip_angle(a);
  if (!tok_punct(a, '(')) return 0;
  e = skip_balanced(a);
  return tok_punct(e, '(') || tok_punct(e, '.') || tok_punct(e, P_ARROW);
}

static Node* compound_stmt(Token** rest, Token* tok) {
  Node* n = new_node(ND_BLOCK, tok);
  Node head;
  Node* cur = &head;
  int depth;
  head.next = NULL;
  enter_scope();
  depth = scope_depth;
  while (!tok_punct(tok, '}')) {
    if (tok->kind == TK_EOF) error_tok(tok, "falta '}'");
    if (is_kw(tok, k_static_assert)) {
      tok = static_assert_decl(tok);
      continue;
    }
    if (is_using(tok)) {
      tok = using_decl(tok);
      continue;
    }
    if (opt_cpp && (is_kw(tok, k_auto) || is_kw(tok, k_const))) {
      Token* sb = sb_rewrite(tok, 0);
      if (sb) tok = sb;
    }
    if (is_typename(tok) && !is_label(tok) && !temp_expr_start(tok)) {
      VarAttr attr;
      Type* base;
      memset(&attr, 0, sizeof(attr));
      base = declspec(&tok, tok, &attr);
      if (attr.is_typedef) {
        int first = 1;
        while (!consume(&tok, tok, ';')) {
          Type* ty;
          if (!first) tok = skip(tok, ',');
          first = 0;
          ty = declarator(&tok, tok, base);
          if (!ty->name) error_tok(tok, "typedef sem nome");
          push_scope(ty->name->name)->type_def = ty;
        }
        continue;
      }
      if (tok_punct(tok, ';') && (is_struct(base) || base->kind == TY_ENUM)) {
        tok = tok->next;
        continue;
      }
      cur = cur->next = declaration(&tok, tok, base, &attr);
    } else {
      cur = cur->next = stmt(&tok, tok);
    }
    add_type(cur);
  }
  {
    Node* c = take_dtor_stmts(depth, tok);
    while (c) {
      Node* nx = c->next;
      c->next = NULL;
      cur = cur->next = c;
      c = nx;
    }
  }
  leave_scope();
  n->body = head.next;
  *rest = tok->next;
  return n;
}

static Node* expr_stmt(Token** rest, Token* tok) {
  Node* n;
  if (tok_punct(tok, ';')) {
    *rest = tok->next;
    return new_node(ND_BLOCK, tok);
  }
  n = new_node(ND_EXPR_STMT, tok);
  {
    TempUse* mark = temps;
    n->lhs = expr(&tok, tok);
    n->lhs = end_full(n->lhs, mark, 0);
  }
  *rest = skip(tok, ';');
  return n;
}

/* "::" sai do lexer como um token so (C++); no asm conta como dois ':' */
static int asm_colons(Token** tok) {
  if (tok_punct(*tok, P_SCOPE)) {
    *tok = (*tok)->next;
    return 2;
  }
  if (tok_punct(*tok, ':')) {
    *tok = (*tok)->next;
    return 1;
  }
  return 0;
}

static int is_asm_kw(Token* t) {
  return t->kind == TK_IDENT && (is_kw(t, k_asm) || tok_is(t, "__asm") || tok_is(t, "asm")) &&
         (tok_punct(t->next, '(') || is_kw(t->next, k_volatile) || tok_is(t->next, "goto") ||
          is_kw(t->next, k_inline));
}

static AsmOp* asm_operands(Token** rest, Token* tok, int* count, int is_out) {
  AsmOp* ops = NULL;
  int n = 0, cap = 0;
  while (!tok_punct(tok, ':') && !tok_punct(tok, P_SCOPE) && !tok_punct(tok, ')')) {
    AsmOp* op;
    if (n >= cap) {
      AsmOp* no;
      cap = cap ? cap * 2 : 8;
      no = (AsmOp*)xalloc((int)sizeof(AsmOp) * cap);
      if (n) memcpy(no, ops, sizeof(AsmOp) * (size_t)n);
      ops = no;
    }
    op = &ops[n++];
    memset(op, 0, sizeof(*op));
    if (tok_punct(tok, '[')) {
      op->name = get_ident(tok->next);
      tok = skip(tok->next->next, ']');
    }
    if (tok->kind != TK_STR) error_tok(tok, "esperava a restricao do asm");
    op->cons = tok->str;
    tok = skip(tok->next, '(');
    op->expr = expr(&tok, tok);
    tok = skip(tok, ')');
    add_type(op->expr);
    if (!is_out && is_integer(op->expr->ty) && is_const_expr(op->expr)) {
      op->is_const = 1;
      op->cval = eval(op->expr);
    }
    if (!consume(&tok, tok, ',')) break;
  }
  *count = n;
  *rest = tok;
  return ops;
}

static Node* asm_stmt(Token** rest, Token* tok) {
  Node* n = new_node(ND_ASM, tok);
  AsmInfo* a = (AsmInfo*)xalloc((int)sizeof(AsmInfo));
  Buf b;
  int sec = 0;
  n->asmi = a;
  tok = tok->next;
  while (is_kw(tok, k_volatile) || tok_is(tok, "goto") || is_kw(tok, k_inline)) {
    if (tok_is(tok, "goto")) error_tok(tok, "asm goto nao e suportado");
    tok = tok->next;
  }
  tok = skip(tok, '(');
  memset(&b, 0, sizeof(b));
  if (tok->kind != TK_STR) error_tok(tok, "esperava o texto do asm");
  while (tok->kind == TK_STR) {
    buf_add(&b, tok->str, tok->slen - 1);
    tok = tok->next;
  }
  buf_byte(&b, 0);
  a->tpl = b.p;
  for (;;) {
    int c = asm_colons(&tok);
    if (!c) break;
    sec += c;
    if (c == 2) {
      /* secao vazia antes desta */
      if (sec == 2) a->outs = NULL;
    }
    if (sec == 1) a->outs = asm_operands(&tok, tok, &a->nout, 1);
    else if (sec == 2) a->ins = asm_operands(&tok, tok, &a->nin, 0);
    else if (sec == 3) {
      int cap = 8;
      a->clob = (char**)xalloc((int)sizeof(char*) * cap);
      while (tok->kind == TK_STR) {
        if (a->nclob >= cap) {
          char** nc = (char**)xalloc((int)sizeof(char*) * cap * 2);
          memcpy(nc, a->clob, sizeof(char*) * (size_t)cap);
          a->clob = nc;
          cap *= 2;
        }
        a->clob[a->nclob++] = tok->str;
        tok = tok->next;
        if (!consume(&tok, tok, ',')) break;
      }
    } else {
      error_tok(tok, "asm com ':' demais");
    }
  }
  tok = skip(tok, ')');
  *rest = skip(tok, ';');
  return n;
}

/* ---------- C++: for (decl : lista) ---------- */
static int is_range_for(Token* t) {
  while (tok_punct(t, '*') || tok_punct(t, '&') || tok_punct(t, P_LAND) || is_kw(t, k_const)) t = t->next;
  return t->kind == TK_IDENT && !is_keyword(t) && tok_punct(t->next, ':');
}

/* obj.nome() sem argumentos */
static Node* method0(Node* obj, const char* name, Token* tok) {
  Member* m;
  Obj* head;
  add_type(obj);
  if (!is_struct(obj->ty)) error_tok(tok, "for (x : v): v tem que ser array ou classe com begin()/end()");
  m = find_member_deep(obj->ty, named_tok(tok, intern(name, (int)strlen(name))));
  head = m && m->is_method ? find_global(m->mangle) : NULL;
  if (!head) error_tok(tok, "a classe nao tem %s()", name);
  return build_call(new_var_node(head, tok), addr_of_value(obj, tok), NULL, 0, tok, 0);
}

static Node* expr_stmt_of(Node* e, Token* tok) {
  Node* st = new_unary(ND_EXPR_STMT, e, tok);
  add_type(e);
  return st;
}

/* for (T x : v) corpo   vira
 *   { it = inicio; fim = final; for (; it != fim; ++it) { T x = *it; corpo } }
 * com inicio/final = v e v + N (array) ou v.begin() e v.end() (classe).
 * tok esta no declarador de x; n e o ND_FOR ja criado; o escopo ja esta aberto. */
static Node* range_for(Token** rest, Token* tok, Type* base, VarAttr* attr, Node* n, int depth) {
  Token* dtok = tok;
  Token* name = tok;
  Token* dummy;
  Node* range;
  Node* bexp;
  Node* eexp;
  Node* deref;
  Node* o;
  Node* init;
  Node* body;
  Node* blk;
  Node* clean;
  Node head;
  Node* cur = &head;
  Obj* vb;
  Obj* ve;
  Obj* var;
  Type* ty;
  Node* save_loop = cur_loop;
  Node* save_brk = cur_brk;
  TempUse* mark = temps;
  head.next = NULL;
  while (!(name->kind == TK_IDENT && tok_punct(name->next, ':'))) name = name->next;
  range = expr(&tok, name->next->next);
  tok = skip(tok, ')');
  add_type(range);
  if (range->ty->kind == TY_ARRAY) {
    if (range->ty->array_len < 0) error_tok(name, "for (x : v): array sem tamanho");
    bexp = new_cast(range, pointer_to(range->ty->base));
    add_type(bexp);
    vb = new_lvar("", bexp->ty);
    cur = cur->next = expr_stmt_of(new_binary(ND_ASSIGN, new_var_node(vb, name), bexp, name), name);
    eexp = new_add(new_var_node(vb, name), new_typed_num(range->ty->array_len, ty_int, name), name);
  } else {
    Node* rp = addr_of_value(range, name);
    Obj* rv;
    add_type(rp);
    rv = new_lvar("", rp->ty);
    cur = cur->next = expr_stmt_of(new_binary(ND_ASSIGN, new_var_node(rv, name), rp, name), name);
    bexp = method0(new_unary(ND_DEREF, new_var_node(rv, name), name), "begin", name);
    add_type(bexp);
    vb = new_lvar("", bexp->ty);
    cur = cur->next = expr_stmt_of(new_binary(ND_ASSIGN, new_var_node(vb, name), bexp, name), name);
    eexp = method0(new_unary(ND_DEREF, new_var_node(rv, name), name), "end", name);
  }
  add_type(eexp);
  ve = new_lvar("", eexp->ty);
  cur = cur->next = expr_stmt_of(new_binary(ND_ASSIGN, new_var_node(ve, name), eexp, name), name);
  keep_temps(mark);
  o = have_ops ? op_call("mul", new_var_node(vb, name), NULL, name) : NULL;
  deref = o ? o : new_unary(ND_DEREF, new_var_node(vb, name), name);
  add_type(deref);
  if (attr->is_auto) base = deref->ty;
  ty = declarator(&dummy, dtok, base);
  var = new_lvar(ty->name->name, ty);
  var->tok = ty->name;
  if (ty->kind == TY_PTR && ty->is_ref) init = new_binary(ND_ASSIGN, new_var_node(var, name), bind_ref(deref, ty), name);
  else if (is_struct(ty)) init = new_binary(ND_ASSIGN, new_var_node(var, name), deref, name);
  else init = new_binary(ND_ASSIGN, new_var_node(var, name), new_cast(deref, ty), name);
  n->cond = bin_node(P_NE, new_var_node(vb, name), new_var_node(ve, name), name);
  add_type(n->cond);
  o = have_ops ? op_call("inc", new_var_node(vb, name), NULL, name) : NULL;
  n->inc = o ? o : to_assign(new_add(new_var_node(vb, name), new_typed_num(1, ty_int, name), name));
  add_type(n->inc);
  cur_loop = n;
  cur_brk = n;
  n->sdepth = scope_depth;
  if (sb_pending) {
    /* for (auto& [a, b] : x): os nomes, declarados no comeco de cada volta */
    Token* pt = sb_pending;
    Node dh;
    Node* dc = &dh;
    sb_pending = NULL;
    dh.next = NULL;
    while (pt->kind != TK_EOF) {
      VarAttr da;
      Type* db;
      memset(&da, 0, sizeof(da));
      db = declspec(&pt, pt, &da);
      dc = dc->next = declaration(&pt, pt, db, &da);
    }
    body = stmt(rest, tok);
    dc->next = body;
    body = new_node(ND_BLOCK, name);
    body->body = dh.next;
  } else
  body = stmt(rest, tok);
  cur_loop = save_loop;
  cur_brk = save_brk;
  init = expr_stmt_of(init, name);
  init->next = body;
  n->then = new_node(ND_BLOCK, name);
  n->then->body = init;
  cur = cur->next = n;
  clean = take_dtor_stmts(depth, name);
  leave_scope();
  cur->next = clean;
  blk = new_node(ND_BLOCK, name);
  blk->body = head.next;
  return blk;
}

/* depois do '(' de um if/switch: tem um ';' antes do ')' que fecha? (C++17) */
static Token* stmt_init_semi(Token* lp) {
  Token* u;
  int d = 0;
  for (u = lp->next;; u = u->next) {
    if (u->kind == TK_EOF) return NULL;
    if (tok_punct(u, '(') || tok_punct(u, '[') || tok_punct(u, '{')) d++;
    else if (tok_punct(u, ')') || tok_punct(u, ']') || tok_punct(u, '}')) {
      if (d == 0) return NULL;
      d--;
    } else if (d == 0 && tok_punct(u, ';')) return u;
  }
}

static Node* stmt(Token** rest, Token* tok) {
  if (is_asm_kw(tok)) return asm_stmt(rest, tok);
  Node* n;
  if (opt_cpp && is_kw(tok, k_try) && tok_punct(tok->next, '{')) {
    /* Sem excecoes por enquanto: nada e lancado (throw encerra o programa),
     * entao o bloco do try roda direto e os catch nunca rodam. */
    n = compound_stmt(&tok, tok->next->next);
    while (is_kw(tok, k_catch)) {
      tok = skip_balanced(tok->next);
      tok = skip_braces(tok);
    }
    *rest = tok;
    return n;
  }
  if (is_kw(tok, k_return)) {
    n = new_node(ND_RETURN, tok);
    if (consume(rest, tok->next, ';')) {
      if (cur_fn->ty->base->kind != TY_VOID) warn_tok(tok, "return sem valor");
      return return_with_dtors(n, tok);
    }
    {
      TempUse* mark = temps;
      Type* rb = cur_fn->ty->base;
      Node* e = (opt_cpp && tok_punct(tok->next, '{') && rb->kind != TY_VOID && !(rb->kind == TY_PTR && rb->is_ref))
                    ? brace_value(&tok, tok->next, rb)   /* return {a, b}; */
                    : expr(&tok, tok->next);
      *rest = skip(tok, ';');
      add_type(e);
      if (opt_cpp && cur_fn->ty->base == ty_auto) {
        /* auto f() { return x; }: o tipo de retorno e o do primeiro return */
        Type* rt = e->ty;
        if (rt->kind == TY_ARRAY) rt = pointer_to(rt->base);
        else if (rt->kind == TY_FUNC) rt = pointer_to(rt);
        else if (is_struct(rt)) rt = class_root(rt);
        else rt = unqual(rt);
        cur_fn->ty->base = rt;
        cur_fn->ret_struct = is_struct(rt);
      }
      if (cur_fn->ty->base->kind == TY_VOID) {
        if (e->ty->kind != TY_VOID) warn_tok(e->tok, "return com valor em funcao void");
        n->lhs = e;
      } else if (cur_fn->ty->base->kind == TY_PTR && cur_fn->ty->base->is_ref) {
        n->lhs = bind_ref(e, cur_fn->ty->base);
      } else if (!is_struct(cur_fn->ty->base)) {
        n->lhs = new_cast(user_conv(e, cur_fn->ty->base, tok), cur_fn->ty->base);
      } else {
        Type* cls = class_root(cur_fn->ty->base);
        int same = is_struct(e->ty) && derives_from(e->ty, cls) == 1;
        if (same && !(cls->is_class && (copy_ctor_of(cls) || find_dtor_up(cls)))) {
          n->lhs = e;   /* classe simples: os bytes */
        } else if (same && e->kind == ND_VAR && e->var->is_local) {
          ret_moved = e->var;   /* return x: o proprio x sai, sem copia nem destrutor */
          n->lhs = e;
        } else if (same && temp_moved(e)) {
          n->lhs = e;
        } else {
          /* copia (ou converte) para uma variavel que sai pelo retorno */
          Obj* tmp = new_lvar("", cls);
          Node* raw[1];
          raw[0] = e;
          n->lhs = new_binary(ND_COMMA,
                              construct_from(cls, new_unary(ND_ADDR, new_var_node(tmp, tok), tok), raw, 1, tok),
                              new_var_node(tmp, tok), tok);
          add_type(n->lhs);
        }
      }
      if (n->lhs) n->lhs = end_full(n->lhs, mark, 1);
    }
    {
      Node* r = return_with_dtors(n, tok);
      ret_moved = NULL;
      return r;
    }
  }
  if (opt_cpp && (is_kw(tok, k_if) || is_kw(tok, k_switch)) && tok_punct(tok->next, '(') && stmt_init_semi(tok->next)) {
    /* if (inicio; cond) ...  e  switch (inicio; valor) ...  =  { inicio; if (cond) ... } */
    Token* kw = tok;
    Token* t2 = tok->next->next;
    Token* k2 = (Token*)xalloc((int)sizeof(Token));
    Token* lp = (Token*)xalloc((int)sizeof(Token));
    Node* init;
    Node* inner;
    Node* blk;
    int depth;
    enter_scope();
    depth = scope_depth;
    if (is_typename(t2)) {
      VarAttr attr;
      Type* base;
      memset(&attr, 0, sizeof(attr));
      base = declspec(&t2, t2, &attr);
      init = declaration(&t2, t2, base, &attr);
    } else {
      init = expr_stmt(&t2, t2);
    }
    *k2 = *kw;
    *lp = *kw->next;
    k2->next = lp;
    lp->next = t2;
    inner = stmt(rest, k2);
    inner->next = take_dtor_stmts(depth, kw);
    leave_scope();
    blk = new_node(ND_BLOCK, kw);
    if (init) {
      init->next = inner;
      blk->body = init;
    } else {
      blk->body = inner;
    }
    return blk;
  }
  if (is_kw(tok, k_if)) {
    n = new_node(ND_IF, tok);
    if (opt_cpp && is_kw(tok->next, k_constexpr)) tok = tok->next;   /* if constexpr: aqui os dois lados sao compilados */
    tok = skip(tok->next, '(');
    n->cond = cond_expr(&tok, tok);
    tok = skip(tok, ')');
    n->then = stmt(&tok, tok);
    if (is_kw(tok, k_else)) n->els = stmt(&tok, tok->next);
    *rest = tok;
    return n;
  }
  if (is_kw(tok, k_switch)) {
    Node* save_sw = cur_switch;
    Node* save_brk = cur_brk;
    n = new_node(ND_SWITCH, tok);
    tok = skip(tok->next, '(');
    n->cond = expr(&tok, tok);
    tok = skip(tok, ')');
    add_type(n->cond);
    if (!is_integer(n->cond->ty)) error_tok(n->cond->tok, "switch precisa de inteiro");
    if (opt_lp64 ? n->cond->ty->size < 8 : !is_64(n->cond->ty)) n->cond = new_cast(n->cond, ty_int);
    cur_switch = n;
    cur_brk = n;
    n->sdepth = scope_depth;
    n->then = stmt(rest, tok);
    cur_switch = save_sw;
    cur_brk = save_brk;
    return n;
  }
  if (is_kw(tok, k_case)) {
    Node* e;
    if (!cur_switch) error_tok(tok, "case fora de switch");
    n = new_node(ND_CASE, tok);
    e = conditional(&tok, tok->next);
    n->val = eval(e);
    tok = skip(tok, ':');
    if (opt_cpp && is_typename(tok) && !is_label(tok) && !temp_expr_start(tok)) {
      /* case X: seguido de uma declaracao, que o bloco le */
      n->lhs = new_node(ND_BLOCK, tok);
      *rest = tok;
    } else
    n->lhs = stmt(rest, tok);
    n->case_next = cur_switch->case_next;
    cur_switch->case_next = n;
    return n;
  }
  if (is_kw(tok, k_default)) {
    if (!cur_switch) error_tok(tok, "default fora de switch");
    n = new_node(ND_CASE, tok);
    tok = skip(tok->next, ':');
    n->lhs = stmt(rest, tok);
    cur_switch->default_case = n;
    return n;
  }
  if (is_kw(tok, k_for)) {
    Node* save_loop = cur_loop;
    Node* save_brk = cur_brk;
    Node* clean;
    int depth;
    n = new_node(ND_FOR, tok);
    tok = skip(tok->next, '(');
    enter_scope();
    depth = scope_depth;
    if (opt_cpp && (is_kw(tok, k_auto) || is_kw(tok, k_const))) {
      Token* sb = sb_rewrite(tok, 1);
      if (sb) tok = sb;
    }
    if (is_typename(tok)) {
      VarAttr attr;
      Type* base;
      memset(&attr, 0, sizeof(attr));
      base = declspec(&tok, tok, &attr);
      if (opt_cpp && is_range_for(tok)) return range_for(rest, tok, base, &attr, n, depth);
      n->init = declaration(&tok, tok, base, &attr);
    } else {
      n->init = expr_stmt(&tok, tok);
    }
    if (!tok_punct(tok, ';')) n->cond = cond_expr(&tok, tok);
    tok = skip(tok, ';');
    if (!tok_punct(tok, ')')) n->inc = expr(&tok, tok);
    tok = skip(tok, ')');
    cur_loop = n;
    cur_brk = n;
    n->sdepth = scope_depth;
    n->then = stmt(rest, tok);
    cur_loop = save_loop;
    cur_brk = save_brk;
    clean = take_dtor_stmts(depth, n->tok);
    leave_scope();
    if (clean) {
      Node* blk = new_node(ND_BLOCK, n->tok);
      n->next = clean;
      blk->body = n;
      return blk;
    }
    return n;
  }
  if (is_kw(tok, k_while)) {
    Node* save_loop = cur_loop;
    Node* save_brk = cur_brk;
    n = new_node(ND_FOR, tok);
    tok = skip(tok->next, '(');
    n->cond = cond_expr(&tok, tok);
    tok = skip(tok, ')');
    cur_loop = n;
    cur_brk = n;
    n->sdepth = scope_depth;
    n->then = stmt(rest, tok);
    cur_loop = save_loop;
    cur_brk = save_brk;
    return n;
  }
  if (is_kw(tok, k_do)) {
    Node* save_loop = cur_loop;
    Node* save_brk = cur_brk;
    n = new_node(ND_DO, tok);
    cur_loop = n;
    cur_brk = n;
    n->sdepth = scope_depth;
    n->then = stmt(&tok, tok->next);
    cur_loop = save_loop;
    cur_brk = save_brk;
    if (!is_kw(tok, k_while)) error_tok(tok, "esperava 'while'");
    tok = skip(tok->next, '(');
    n->cond = cond_expr(&tok, tok);
    tok = skip(tok, ')');
    *rest = skip(tok, ';');
    return n;
  }
  if (is_kw(tok, k_goto)) {
    n = new_node(ND_GOTO, tok);
    n->label = get_ident(tok->next);
    n->goto_next = cur_fn->gotos;
    cur_fn->gotos = n;
    *rest = skip(tok->next->next, ';');
    return n;
  }
  if (is_kw(tok, k_break)) {
    if (!cur_brk) error_tok(tok, "break fora de laco/switch");
    n = new_node(ND_BREAK, tok);
    n->target = cur_brk;
    *rest = skip(tok->next, ';');
    return jump_with_dtors(n, tok);
  }
  if (is_kw(tok, k_continue)) {
    if (!cur_loop) error_tok(tok, "continue fora de laco");
    n = new_node(ND_CONTINUE, tok);
    n->target = cur_loop;
    *rest = skip(tok->next, ';');
    return jump_with_dtors(n, tok);
  }
  if (is_label(tok)) {
    n = new_node(ND_LABEL, tok);
    n->label = tok->name;
    if (opt_cpp && is_typename(tok->next->next) && !is_label(tok->next->next)) {
      /* rotulo: seguido de uma declaracao; o rotulo marca um comando vazio e
       * a declaracao e lida pelo bloco */
      n->lhs = new_node(ND_BLOCK, tok);
      *rest = tok->next->next;
    } else
    n->lhs = stmt(rest, tok->next->next);
    n->label_next = cur_fn->labels;
    cur_fn->labels = n;
    return n;
  }
  if (tok_punct(tok, '{')) return compound_stmt(rest, tok->next);
  return expr_stmt(rest, tok);
}

/* ---------- expressoes ---------- */
static Node* expr(Token** rest, Token* tok) {
  Node* n = assign(&tok, tok);
  if (tok_punct(tok, ',')) return new_binary(ND_COMMA, n, expr(rest, tok->next), tok);
  *rest = tok;
  return n;
}

/* A op= B  ->  tmp = &A, *tmp = *tmp op B */
/* lvalue sem efeito colateral e barato de achar de novo: variavel, campo
 * de variavel (a.b.c) ou *p com p variavel */
static int simple_lvalue(Node* n) {
  while (n->kind == ND_MEMBER && is_struct(n->lhs->ty)) n = n->lhs;
  if (n->kind == ND_VAR) return 1;
  return n->kind == ND_DEREF && n->lhs->kind == ND_VAR;
}

static Node* to_assign(Node* binary) {
  Token* tok = binary->tok;
  Obj* var;
  Node* e1;
  Node* e2;
  Node* e3;
  add_type(binary->lhs);
  add_type(binary->rhs);
  /* -m64: "x += y" com x simples vira "x = x + y", sem o ponteiro
   * temporario (o x 32 bits continua como era) */
  if (opt_lp64 && simple_lvalue(binary->lhs) && !is_struct(binary->lhs->ty))
    return new_binary(ND_ASSIGN, binary->lhs, binary, tok);
  var = new_lvar("", pointer_to(binary->lhs->ty));
  e1 = new_binary(ND_ASSIGN, new_var_node(var, tok), new_unary(ND_ADDR, binary->lhs, tok), tok);
  e2 = new_unary(ND_DEREF, new_var_node(var, tok), tok);
  e3 = new_unary(ND_DEREF, new_var_node(var, tok), tok);
  binary->lhs = e3;
  return new_binary(ND_COMMA, e1, new_binary(ND_ASSIGN, e2, binary, tok), tok);
}

static Node* new_add(Node* l, Node* r, Token* tok) {
  add_type(l);
  add_type(r);
  if (is_numeric(l->ty) && is_numeric(r->ty)) return new_binary(ND_ADD, l, r, tok);
  if (l->ty->base && r->ty->base) error_tok(tok, "soma de dois ponteiros");
  if (!l->ty->base && r->ty->base) {
    Node* t = l;
    l = r;
    r = t;
  }
  if (!l->ty->base) error_tok(tok, "operandos invalidos para '+'");
  /* void* e ponteiro de funcao contam em bytes (sizeof == 1), como no gcc */
  if (opt_lp64) r = new_cast(r, ty_long); /* indice de 64 bits, com sinal */
  else if (is_64(r->ty)) r = new_cast(r, ty_int);
  r = new_binary(ND_MUL, r, new_typed_num(l->ty->base->size, ty_intptr, tok), tok);
  return new_binary(ND_ADD, l, r, tok);
}

static Node* new_sub(Node* l, Node* r, Token* tok) {
  add_type(l);
  add_type(r);
  if (is_numeric(l->ty) && is_numeric(r->ty)) return new_binary(ND_SUB, l, r, tok);
  if (l->ty->base && is_integer(r->ty)) {
    if (opt_lp64) r = new_cast(r, ty_long);
    else if (is_64(r->ty)) r = new_cast(r, ty_int);
    r = new_binary(ND_MUL, r, new_typed_num(l->ty->base->size, ty_intptr, tok), tok);
    return new_binary(ND_SUB, l, r, tok);
  }
  if (l->ty->base && r->ty->base) {
    int sz = l->ty->base->size;
    Node* n = new_binary(ND_SUB, new_cast(l, ty_intptr), new_cast(r, ty_intptr), tok);
    n->ty = ty_intptr;
    if (sz <= 1) return n;
    return new_binary(ND_DIV, n, new_typed_num(sz, ty_intptr, tok), tok);
  }
  error_tok(tok, "operandos invalidos para '-'");
  return NULL;
}

static int is_assign_op(int p) {
  return p == '=' || p == P_ADD_EQ || p == P_SUB_EQ || p == P_MUL_EQ || p == P_DIV_EQ ||
         p == P_MOD_EQ || p == P_AND_EQ || p == P_OR_EQ || p == P_XOR_EQ || p == P_SHL_EQ ||
         p == P_SHR_EQ;
}

static Node* assign(Token** rest, Token* tok) {
  Node* n = conditional(&tok, tok);
  Token* op = tok;
  Node* r;
  if (tok->kind != TK_PUNCT || !is_assign_op(tok->punct)) {
    *rest = tok;
    return n;
  }
  if (opt_cpp && op->punct == '=' && tok_punct(tok->next, '{')) {
    /* x = {a, b};  x = {};  -- um valor do tipo de x */
    add_type(n);
    r = brace_assign_value(rest, tok->next, n->ty);
  } else
  r = assign(rest, tok->next);
  if (have_ops) {
    Node* o = op_call(op_suffix(op->punct), n, r, op);
    if (o) return o;
  }
  switch (op->punct) {
    case P_ADD_EQ: return to_assign(new_add(n, r, op));
    case P_SUB_EQ: return to_assign(new_sub(n, r, op));
    case P_MUL_EQ: return to_assign(new_binary(ND_MUL, n, r, op));
    case P_DIV_EQ: return to_assign(new_binary(ND_DIV, n, r, op));
    case P_MOD_EQ: return to_assign(new_binary(ND_MOD, n, r, op));
    case P_AND_EQ: return to_assign(new_binary(ND_BAND, n, r, op));
    case P_OR_EQ: return to_assign(new_binary(ND_BOR, n, r, op));
    case P_XOR_EQ: return to_assign(new_binary(ND_BXOR, n, r, op));
    case P_SHL_EQ: return to_assign(new_binary(ND_SHL, n, r, op));
    case P_SHR_EQ: return to_assign(new_binary(ND_SHR, n, r, op));
  }
  return new_binary(ND_ASSIGN, n, r, op);
}

static Node* conditional(Token** rest, Token* tok) {
  Node* c = logor(&tok, tok);
  Node* n;
  if (!tok_punct(tok, '?')) {
    *rest = tok;
    return c;
  }
  n = new_node(ND_COND, tok);
  n->cond = conv_cond(c, tok);
  cond_depth++;
  n->then = expr(&tok, tok->next);
  tok = skip(tok, ':');
  n->els = conditional(rest, tok);
  cond_depth--;
  return n;
}

static Node* binop_level(Token** rest, Token* tok, int level);

/* Operador sobrecarregado: l op r (ou op l, com r NULL) quando um dos lados
 * e um objeto. Procura o metodo operator_<sufixo> na classe de l e depois a
 * funcao solta. Devolve NULL se nenhum serve: vale o operador comum. */
/* nome pendente de um template de funcao (como o que tmpl_fn_ref faz para uma chamada escrita) */
static Obj* op_placeholder(char* name, Tmpl* t, Obj* plain) {
  Obj* ph = (Obj*)xalloc((int)sizeof(Obj));
  ph->name = name;
  ph->ty = func_type(ty_int);
  ph->ty->no_proto = 1;
  ph->is_function = 1;
  ph->sym = -1;
  ph->tmpl = t;
  ph->tplain = plain;
  return ph;
}

static Node* op_call(const char* suffix, Node* l, Node* r, Token* tok) {
  Node* raw[2];
  char* name;
  Obj* head;
  Obj* o;
  if (!suffix) return NULL;
  add_type(l);
  if (r) add_type(r);
  if (!is_struct(l->ty) && !(r && is_struct(r->ty))) return NULL;
  name = op_fn_name(suffix);
  if (is_struct(l->ty)) {
    Member* m = find_member_deep(l->ty, named_tok(tok, name));
    if (m && m->is_method) {
      Node* self;
      head = find_global(m->mangle);
      if (head) {
        self = addr_of_value(l, tok);
        add_type(self);
        raw[0] = r;
        o = resolve_overload(head, self, raw, r ? 1 : 0, tok, 1);
        if (o) return build_call(new_var_node(o, tok), self, raw, r ? 1 : 0, tok, 2);
      }
    }
  }
  head = find_global(name);
  if (head && head->is_function) {
    raw[0] = l;
    raw[1] = r;
    o = resolve_overload(head, NULL, raw, r ? 2 : 1, tok, 1);
    if (o && have_tmpl && find_tmpl(name, 0) && !find_tmpl(name, 0)->owner)   /* um template pode servir melhor */
      o = plain_or_tmpl(o, op_placeholder(name, find_tmpl(name, 0), NULL), NULL, raw, r ? 2 : 1, tok);
    if (o && opt_trace_soft) fprintf(stderr, "    operador %s (global): %s %s\n", name, o->name, sig_of(o->ty));
    if (o) return build_call(new_var_node(o, tok), NULL, raw, r ? 2 : 1, tok, 2);
  }
  if (have_tmpl && is_struct(l->ty) && r) {
    /* operador que e template de metodo da classe da esquerda */
    Tmpl* mt = class_tmpl(l->ty, name);
    if (mt && !mt->is_class && !mt->is_static_fn) {
      Node* self = addr_of_value(l, tok);
      add_type(self);
      raw[0] = r;
      o = inst_fn_call2(op_placeholder(name, mt, NULL), self, raw, 1, tok, 1);
      if (o) return build_call(new_var_node(o, tok), self, raw, 1, tok, 2);
    }
  }
  {
    /* operador solto num namespace (o da classe de um dos lados, o corrente,
     * os trazidos por using) e os que sao templates */
    Obj* plain = NULL;
    Tmpl* ot = have_tmpl ? find_tmpl(name, 0) : NULL;
    NsName* u;
    Type* st = is_struct(l->ty) ? class_root(l->ty) : class_root(r->ty);
    char* cns = st->tmpl ? ((Tmpl*)st->tmpl)->ns : NULL;
    raw[0] = l;
    raw[1] = r;
    if (cns) plain = find_global(join_name(cns, name));
    if (!plain && ns_name) plain = find_global(join_name(ns_name, name));
    for (u = used_ns; u && !plain; u = u->next) plain = find_global(join_name(u->name, name));
    if (!plain && namespaces) plain = find_global(join_name(intern("std", 3), name));
    if (plain && !plain->is_function) plain = NULL;
    if (plain) {
      o = resolve_overload(plain, NULL, raw, r ? 2 : 1, tok, 1);
      if (o && ot) o = plain_or_tmpl(o, op_placeholder(name, ot, NULL), NULL, raw, r ? 2 : 1, tok);
      if (o && opt_trace_soft) fprintf(stderr, "    operador %s (comum ou template): %s %s\n", name, o->name, sig_of(o->ty));
      if (o) return build_call(new_var_node(o, tok), NULL, raw, r ? 2 : 1, tok, 2);
    }
    if (ot && !ot->owner) {
      o = inst_fn_call2(op_placeholder(name, ot, NULL), NULL, raw, r ? 2 : 1, tok, 1);
      if (o && opt_trace_soft) fprintf(stderr, "    operador %s: %s %s\n", name, o->name, sig_of(o->ty));
      if (o) return build_call(new_var_node(o, tok), NULL, raw, r ? 2 : 1, tok, 2);
    }
  }
  return NULL;
}

/* Objeto convertido para um tipo simples: o operator desse tipo exato ou, sem
 * ele, o unico operator de numero/ponteiro que a classe tiver. */
static Node* conv_to_scalar(Node* e, Type* to, Token* tok) {
  Member* m = conv_op_of(e->ty, to);
  Type* c;
  Obj* head;
  if (!m) {
    for (c = class_root(e->ty); c && !m; c = c->parent ? class_root(c->parent) : NULL) {
      Member* k;
      for (k = c->members; k; k = k->next) {
        if (!k->is_method || !k->name || strncmp(k->name->name, "operator_to_", 12) != 0) continue;
        if (k->ty && k->ty->base && !is_struct(k->ty->base) && k->ty->base->kind != TY_VOID) {
          m = k;
          break;
        }
      }
    }
  }
  head = m ? find_global(m->mangle) : NULL;
  if (!head) return e;
  return build_call(new_var_node(head, tok), addr_of_value(e, tok), NULL, 0, tok, 0);
}

/* Objeto usado como condicao (if (obj), !obj, obj && x): chama o
 * operator bool() da classe ou, sem ele, o primeiro operator tipo(). */
static Node* conv_cond(Node* e, Token* tok) {
  Type* c;
  Member* pick = NULL;
  Obj* head;
  if (!have_ops) return e;
  add_type(e);
  if (!is_struct(e->ty)) return e;
  for (c = class_root(e->ty); c && !pick; c = c->parent ? class_root(c->parent) : NULL) {
    Member* m;
    for (m = c->members; m; m = m->next) {
      if (!m->is_method || !m->name || strncmp(m->name->name, "operator_to_", 12) != 0) continue;
      if (!pick || strcmp(m->name->name, "operator_to_b") == 0) pick = m;
    }
  }
  if (!pick) return e;
  head = find_global(pick->mangle);
  if (!head) return e;
  return build_call(new_var_node(head, tok), addr_of_value(e, tok), NULL, 0, tok, 0);
}

/* niveis: 0 || , 1 &&, 2 |, 3 ^, 4 &, 5 == !=, 6 < > <= >=, 7 << >>, 8 + -, 9 * / % */
static int op_level(int p) {
  switch (p) {
    case P_LOR: return 0;
    case P_LAND: return 1;
    case '|': return 2;
    case '^': return 3;
    case '&': return 4;
    case P_EQ: case P_NE: return 5;
    case '<': case '>': case P_LE: case P_GE: return 6;
    case P_SHL: case P_SHR: return 7;
    case '+': case '-': return 8;
    case '*': case '/': case '%': return 9;
  }
  return -1;
}

static Node* bin_node(int p, Node* l, Node* r, Token* op) {
  if (have_ops) {
    Node* o = op_call(op_suffix(p), l, r, op);
    if (o) return o;
  }
  switch (p) {
    case P_LOR: return new_binary(ND_LOGOR, conv_cond(l, op), conv_cond(r, op), op);
    case P_LAND: return new_binary(ND_LOGAND, conv_cond(l, op), conv_cond(r, op), op);
    case '|': return new_binary(ND_BOR, l, r, op);
    case '^': return new_binary(ND_BXOR, l, r, op);
    case '&': return new_binary(ND_BAND, l, r, op);
    case P_EQ: return new_binary(ND_EQ, l, r, op);
    case P_NE: return new_binary(ND_NE, l, r, op);
    case '<': return new_binary(ND_LT, l, r, op);
    case P_LE: return new_binary(ND_LE, l, r, op);
    case '>': return new_binary(ND_LT, r, l, op);
    case P_GE: return new_binary(ND_LE, r, l, op);
    case P_SHL: return new_binary(ND_SHL, l, r, op);
    case P_SHR: return new_binary(ND_SHR, l, r, op);
    case '+': return new_add(l, r, op);
    case '-': return new_sub(l, r, op);
    case '*': return new_binary(ND_MUL, l, r, op);
    case '/': return new_binary(ND_DIV, l, r, op);
  }
  return new_binary(ND_MOD, l, r, op);
}

static Node* binop_level(Token** rest, Token* tok, int level) {
  Node* n;
  if (level == 10) return cast(rest, tok);
  n = binop_level(&tok, tok, level + 1);
  while (tok->kind == TK_PUNCT && op_level(tok->punct) == level) {
    /* dentro de <...> o '>' fecha a lista, nao compara */
    if (no_gt && (tok->punct == '>' || tok->punct == P_SHR)) break;
    Token* op = tok;
    Node* r;
    if (level <= 1) cond_depth++;
    r = binop_level(&tok, tok->next, level + 1);
    if (level <= 1) cond_depth--;
    n = bin_node(op->punct, n, r, op);
  }
  *rest = tok;
  return n;
}

static Node* logor(Token** rest, Token* tok) { return binop_level(rest, tok, 0); }

/* "(int(x))" num .cpp: parenteses em volta de um cast no estilo de funcao,
 * e nao o cast "(int (*)(void))p". */
static int paren_fn_cast(Token* tok) {
  Token* a = tok->next->next;
  if (opt_cpp && have_tmpl && tok_punct(a, '<') && find_tmpl_tok(tok->next, 1) && tok_punct(skip_angle(a), '{'))
    return 1;   /* (T<x>{a}.m()) */
  if (opt_cpp && tok_punct(a, '{')) return 1;   /* (T{a, b}.m()): objeto temporario, nao cast */
  if (!opt_cpp || !tok_punct(a, '(')) return 0;
  a = a->next;
  return !tok_punct(a, '*') && !tok_punct(a, ')') && !tok_punct(a, '&') && !is_kw(a, k_attribute) &&
         !is_typename(a);
}

/* (T&)expr e static_cast<T&>(expr): a mesma memoria vista como T quando expr
 * e um lvalue (variavel, campo, *p, ou uma atribuicao: vale o destino dela);
 * senao, uma referencia para o valor guardado num temporario. */
static Node* ref_cast(Node* e, Type* ty, Token* start) {
  Node* q;
  int lv;
  add_type(e);
  lv = is_lvalue(e);
  if (!lv && !is_struct(e->ty)) {
    q = e;
    while (q->kind == ND_COMMA) q = q->rhs;
    if (q->kind == ND_ASSIGN && is_lvalue(q->lhs)) lv = 1;
  }
  if (lv && !(is_struct(e->ty) && is_struct(ty->base)))
    e = new_unary(ND_DEREF, new_cast(new_unary(ND_ADDR, e, start), ty), start);
  else
    e = new_unary(ND_DEREF, bind_ref(e, ty), start);
  add_type(e);
  return e;
}

static Node* cast(Token** rest, Token* tok) {
  if (tok_punct(tok, '(') && is_typename(tok->next) && !paren_fn_cast(tok)) {
    Token* start = tok;
    Type* ty = type_name(&tok, tok->next);
    Node* n;
    tok = skip(tok, ')');
    if (tok_punct(tok, '{')) error_tok(start, "literal composto nao e suportado");
    n = cast(rest, tok);
    if (opt_cpp && ty->kind == TY_PTR && !ty->is_ref && is_struct(ty->base)) {
      /* (Base*)derivada: a base pode nao ficar no comeco do objeto */
      add_type(n);
      if (n->ty && n->ty->kind == TY_PTR && is_struct(n->ty->base) && class_root(n->ty->base) != class_root(ty->base) &&
          derives_from(n->ty->base, ty->base))
        n = adjust_base(n, n->ty->base, ty->base, start);
    }
    if (opt_cpp && !is_struct(ty) && ty->kind != TY_VOID) {
      /* (int)objeto: o operator int() da classe, ou outro operator de numero */
      add_type(n);
      if (n->ty && is_struct(n->ty)) n = conv_to_scalar(n, ty, start);
    }
    if (opt_cpp && ty->kind == TY_PTR && ty->is_ref) return ref_cast(n, ty, start);
    n = new_cast(n, ty);
    n->tok = start;
    return n;
  }
  return unary(rest, tok);
}

static Node* expr_new(Token** rest, Token* tok) {
  /* new (lugar) T(args): constroi na memoria dada, sem malloc */
  Node* place = NULL;
  Type* ty;
  if (tok_punct(tok, '(') && !is_typename(tok->next)) {
    place = expr(&tok, tok->next);
    tok = skip(tok, ')');
  }
  /* declspec + ponteiros. O '(' seguinte e o construtor, nao um tipo funcao. */
  ty = declspec(&tok, tok, NULL);
  tok = pointers(tok, &ty);
  int is_arr = 0;
  int zero_arr = 0;
  Node* ne = NULL;
  Node* sz;
  Node* seq;
  Obj* slot;
  Node* call;
  want(ty, tok);
  if (ty->size < 0) error_tok(tok, "new de tipo incompleto");
  brace_init_fix(tok, ty);   /* new T{a, b} */
  if (tok_punct(tok, '[')) {
    is_arr = 1;
    ne = expr(&tok, tok->next);
    tok = skip(tok, ']');
    if (ty->is_class && (ctor_head(ty) || find_special(ty, MK_DTOR)))
      error_tok(tok, "new[] nao chama construtor nem destrutor");
    if ((tok_punct(tok, '(') && tok_punct(tok->next, ')')) || (tok_punct(tok, '{') && tok_punct(tok->next, '}'))) {
      zero_arr = 1;   /* new T[n]() / new T[n]{}: comeca zerado */
      tok = tok->next->next;
    }
  }
  ensure_fn("malloc", pointer_to(ty_void));
  if (is_arr)
    sz = new_binary(ND_MUL, new_cast(ne, ty_uint), new_typed_num(ty->size, ty_uint, tok), tok);
  else sz = new_typed_num(ty->size, ty_uint, tok);
  add_type(sz);
  slot = new_lvar("", pointer_to(ty));
  call = place ? place : call_mangle("malloc", sz, tok);
  seq = new_binary(ND_ASSIGN, new_var_node(slot, tok), new_cast(call, pointer_to(ty)), tok);
  if (zero_arr) {
    Obj* ms = ensure_fn((char*)"memset", pointer_to(ty_void));
    Node* z = new_unary(ND_FUNCALL, new_var_node(ms, tok), tok);
    Node* sz2 = new_binary(ND_MUL, new_cast(ne, ty_uint), new_typed_num(ty->size, ty_uint, tok), tok);
    z->func_ty = ms->ty;
    z->ty = ms->ty->base;
    z->args = new_cast(new_var_node(slot, tok), pointer_to(ty_void));
    z->args->next = new_typed_num(0, ty_int, tok);
    z->args->next->next = sz2;
    add_type(sz2);
    seq = new_binary(ND_COMMA, seq, z, tok);
  }
  if (!is_arr && tok_punct(tok, '(') && !tok_punct(tok->next, ')') &&
      !(ty->is_class && ctor_head(ty))) {
    /* new T(valor) de um tipo sem construtor: guarda o valor */
    Token* dots = opt_cpp && have_tmpl ? arg_pack_dots(tok->next) : NULL;
    Node* v = NULL;
    Node* dst = new_unary(ND_DEREF, new_var_node(slot, tok), tok);
    if (dots) {
      /* new T(args...): o pacote tem um valor, ou nenhum (T comeca zerado) */
      int len = pack_len_in(tok->next, dots);
      if (len > 1) error_tok(tok, "valores demais para um tipo sem construtor");
      if (len == 1) {
        Token* dummy;
        enter_scope();
        bind_pack_elems(tok->next, dots, 0);
        v = assign(&dummy, tok->next);
        add_type(v);
        leave_scope();
      } else if (!is_struct(ty)) {
        v = new_typed_num(0, ty_int, tok);
      }
      tok = dots->next;
    } else {
      v = expr(&tok, tok->next);
    }
    tok = skip(tok, ')');
    if (v) {
      add_type(v);
      seq = new_binary(ND_COMMA, seq, new_binary(ND_ASSIGN, dst, is_struct(ty) ? v : new_cast(v, ty), tok), tok);
    }
  } else if (!is_arr && tok_punct(tok, '(') && tok_punct(tok->next, ')') &&
      !(ty->is_class && ctor_head(ty))) {
    tok = tok->next->next;   /* new T(): nada para construir */
  } else if (!is_arr && tok_punct(tok, '(')) {
    Node* cc;
    if (!is_struct(ty)) error_tok(tok, "tipo sem construtor");
    cc = ctor_args_call(&tok, tok->next, ty, new_var_node(slot, tok), tok);
    seq = new_binary(ND_COMMA, seq, cc, tok);
  } else if (!is_arr && ty->is_class && ctor_head(ty)) {
    seq = new_binary(ND_COMMA, seq, default_ctor_call(ty, new_var_node(slot, tok), tok), tok);
  }
  seq = new_binary(ND_COMMA, seq, new_var_node(slot, tok), tok);
  add_type(seq);
  *rest = tok;
  return seq;
}

static Node* expr_delete(Token** rest, Token* tok) {
  int arr = 0;
  Node* p;
  Node* seq;
  Obj* slot;
  Type* base;
  if (tok_punct(tok, '[')) {
    tok = skip(tok, '[');
    tok = skip(tok, ']');
    arr = 1;
  }
  p = cast(&tok, tok);
  add_type(p);
  *rest = tok;
  if (!p->ty || p->ty->kind != TY_PTR) error_tok(p->tok, "delete precisa de um ponteiro");
  base = p->ty->base;
  if (arr && base && base->is_class && find_special(base, MK_DTOR))
    error_tok(p->tok, "delete[] nao chama destrutor");
  ensure_fn("free", ty_void);
  slot = new_lvar("", p->ty);
  seq = new_binary(ND_ASSIGN, new_var_node(slot, p->tok), p, p->tok);
  if (!arr && base && base->is_class) {
    VSlot* vs = find_vslot(base, k_tilde, NULL);
    Member* d = find_dtor_up(base);
    if (vs) {
      /* destrutor virtual: o do objeto de verdade, pela vtable */
      Node* c = new_unary(ND_FUNCALL,
                          vtable_fn(new_var_node(slot, p->tok), class_root(base)->vptr_off, vs->idx, vs->fty, p->tok),
                          p->tok);
      c->func_ty = vs->fty;
      c->ty = ty_void;
      c->args = new_cast(new_var_node(slot, p->tok), vs->fty->params);
      add_type(c->args);
      seq = new_binary(ND_COMMA, seq, c, p->tok);
    } else if (d) {
      seq = new_binary(ND_COMMA, seq, call_mangle(d->mangle, new_var_node(slot, p->tok), p->tok), p->tok);
    }
  }
  seq = new_binary(ND_COMMA, seq, call_mangle("free", new_var_node(slot, p->tok), p->tok), p->tok);
  add_type(seq);
  return seq;
}

static Node* unary(Token** rest, Token* tok) {
  if (unsupported_kw(tok)) error_tok(tok, "'%s' ainda nao entra neste C++", tok->name);
  if (opt_cpp && tok_punct(tok, P_SCOPE) && (is_kw(tok->next, k_new) || is_kw(tok->next, k_delete)))
    tok = tok->next;   /* ::new, ::delete */
  if (opt_cpp && is_kw(tok, k_throw)) {
    /* throw valor / throw: sem excecoes ainda, encerra o programa */
    Token* u;
    int d = 0;
    Node* ab;
    Obj* fn = ensure_fn((char*)"abort", ty_void);
    for (u = tok->next;; u = u->next) {
      if (u->kind == TK_EOF) error_tok(tok, "falta ';'");
      if (tok_punct(u, '(') || tok_punct(u, '{') || tok_punct(u, '[')) d++;
      else if (tok_punct(u, ')') || tok_punct(u, '}') || tok_punct(u, ']')) {
        if (d == 0) break;
        d--;
      } else if (d == 0 && (tok_punct(u, ';') || tok_punct(u, ',') || tok_punct(u, ':'))) break;
    }
    *rest = u;
    ab = new_unary(ND_FUNCALL, new_var_node(fn, tok), tok);
    ab->func_ty = fn->ty;
    ab->ty = ty_void;
    return ab;
  }
  if (is_kw(tok, k_new)) return expr_new(rest, tok->next);
  if (is_kw(tok, k_delete)) return expr_delete(rest, tok->next);
  if (tok_punct(tok, '+')) return cast(rest, tok->next);
  if (have_ops && tok->kind == TK_PUNCT &&
      (tok->punct == '-' || tok->punct == '!' || tok->punct == '~' || tok->punct == '*' ||
       tok->punct == P_INC || tok->punct == P_DEC)) {
    /* operador de um operando so sobre um objeto */
    Token* after;
    TempUse* mark = temps;
    Node* e = (tok->punct == P_INC || tok->punct == P_DEC) ? unary(&after, tok->next) : cast(&after, tok->next);
    Node* o = op_call(op_suffix(tok->punct), e, NULL, tok);
    if (o) {
      *rest = after;
      return o;
    }
    temps = mark;   /* vai ler de novo pelo caminho comum */
  }
  if (tok_punct(tok, '-')) return new_unary(ND_NEG, cast(rest, tok->next), tok);
  if (opt_cpp && tok_punct(tok, '&') && tok->next->kind == TK_IDENT && !is_keyword(tok->next) &&
      tok_punct(tok->next->next, P_SCOPE) && tok->next->next->next->kind == TK_IDENT &&
      !tok_punct(tok->next->next->next->next, P_SCOPE) && !tok_punct(tok->next->next->next->next, '(') &&
      !tok_punct(tok->next->next->next->next, '<') && mp_class_of(tok->next)) {
    /* &Classe::campo: ponteiro para membro (o deslocamento do campo mais 1) */
    Type* cls = class_root(mp_class_of(tok->next));
    Token* nm = tok->next->next->next;
    Member* m = find_member_deep(cls, nm);
    if (m && !m->is_method && !m->is_static) {
      Type* r = copy_type(ty_long);
      Node* obj = new_unary(ND_DEREF, new_cast(new_typed_num(4096, ty_long, tok), pointer_to(cls)), tok);
      Node* ref;
      Node* v;
      add_type(obj);
      ref = struct_ref(obj, nm);
      add_type(ref);
      r->mp_cls = cls;
      r->mp_ty = ref->ty;
      v = new_binary(ND_SUB, new_cast(new_unary(ND_ADDR, ref, tok), ty_long), new_typed_num(4095, ty_long, tok), tok);
      add_type(v);
      *rest = nm->next;
      return new_cast(v, r);
    }
  }
  if (tok_punct(tok, '&')) {
    Node* l = cast(rest, tok->next);
    add_type(l);
    if (opt_cpp && have_ops && l->ty && is_struct(l->ty)) {
      /* &objeto com operator&() na classe (ComPtr): o resultado e o do operador */
      Member* am = find_member_deep(l->ty, named_tok(tok, op_fn_name("and")));
      if (am && am->is_method) {
        Node* o = op_call("and", l, NULL, tok);
        if (o) return o;
      }
    }
    return new_unary(ND_ADDR, l, tok);
  }
  if (tok_punct(tok, '*')) {
    Node* l = cast(rest, tok->next);
    add_type(l);
    if (l->ty->kind == TY_FUNC) return l;
    if (opt_cpp && is_struct(l->ty)) {
      /* *objeto sem operator*: pelo operator Tipo*() da classe */
      Type* c;
      Member* pm = NULL;
      for (c = class_root(l->ty); c && !pm; c = c->parent ? class_root(c->parent) : NULL) {
        Member* k;
        for (k = c->members; k; k = k->next)
          if (k->is_method && k->name && strncmp(k->name->name, "operator_to_", 12) == 0 && k->ty && k->ty->base &&
              k->ty->base->kind == TY_PTR) {
            pm = k;
            break;
          }
      }
      if (pm && find_global(pm->mangle)) {
        l = build_call(new_var_node(find_global(pm->mangle), tok), addr_of_value(l, tok), NULL, 0, tok, 0);
        add_type(l);
      }
    }
    return new_unary(ND_DEREF, l, tok);
  }
  if (tok_punct(tok, '!')) return new_unary(ND_NOT, conv_cond(cast(rest, tok->next), tok), tok);
  if (tok_punct(tok, '~')) return new_unary(ND_BNOT, cast(rest, tok->next), tok);
  if (tok_punct(tok, P_INC))
    return to_assign(new_add(unary(rest, tok->next), new_num(1, tok), tok));
  if (tok_punct(tok, P_DEC))
    return to_assign(new_sub(unary(rest, tok->next), new_num(1, tok), tok));
  if (is_kw(tok, k_sizeof) && tok_punct(tok->next, P_ELLIPSIS)) {
    /* sizeof...(Ts): quantos argumentos o pacote tem */
    Token* nm = skip(tok->next->next, '(');
    VarScope* v = nm->kind == TK_IDENT ? find_var(nm) : NULL;
    if (!v || !v->is_pack) error_tok(nm, "esperava um pacote de parametros");
    *rest = skip(nm->next, ')');
    return new_typed_num(targ_count((TArg*)v->pack), ty_size_t, tok);
  }
  if (is_kw(tok, k_sizeof) || is_kw(tok, k_alignof)) {
    int al = is_kw(tok, k_alignof);
    Type* ty;
    if (tok_punct(tok->next, '(') && is_typename(tok->next->next)) {
      ty = type_name(&tok, tok->next->next);
      *rest = skip(tok, ')');
    } else {
      Node* n = unary(rest, tok->next);
      add_type(n);
      ty = n->ty;
    }
    want(ty, tok);
    if (ty->size < 0 || (ty->kind == TY_ARRAY && ty->array_len < 0 && !al))
      error_tok(tok, "sizeof de tipo incompleto");
    return new_typed_num(al ? ty->align : ty->size, ty_size_t, tok);
  }
  return postfix(rest, tok);
}

static Member* get_member(Type* ty, Token* name) {
  Member* m;
  if (!ty) return NULL;
  for (m = ty->members; m; m = m->next)
    if (m->name && m->name->name == name->name) return m;
  for (m = ty->members; m; m = m->next)
    if (!m->name && is_struct(m->ty) && get_member(m->ty, name)) return m;
  return NULL;
}

static Node* struct_ref(Node* n, Token* name) {
  add_type(n);
  want(n->ty, name);
  if (!is_struct(n->ty)) error_tok(n->tok, "nao e struct nem union");
  for (;;) {
    Member* m = get_member(n->ty, name);
    Node* r;
    if (!m) error_tok(name, "membro '%s' nao existe em '%s'", name->name, class_root(n->ty)->tag_name ? class_root(n->ty)->tag_name : "?");
    if (m->name && m->is_static && !m->is_method) {
      Obj* g = find_global(m->mangle);
      if (!g) error_tok(name, "'%s' nao foi declarado", name->name);
      return new_var_node(g, name);
    }
    r = new_unary(ND_MEMBER, n, name);
    r->member = m;
    if (m->name) {
      if (!can_access(m)) {
        /* o nome pode ter outra versao (sobrecarga) que e acessivel */
        Member* o;
        int ok = 0;
        for (o = m->is_method ? class_root(n->ty)->members : NULL; o && !ok; o = o->next)
          if (o != m && o->is_method && o->name && o->name->name == name->name && can_access(o)) ok = 1;
        if (!ok) error_tok(name, "'%s' nao e acessivel aqui", name->name);
      }
      if (m->ty->kind == TY_PTR && m->ty->is_ref && !m->is_method) {
        add_type(r);
        r = new_unary(ND_DEREF, r, name);
        add_type(r);
      }
      return r;
    }
    n = r;
    add_type(n);
  }
}

/* (typeof A)((A += 1) - 1) */
static Node* new_post(Node* n, int addend, Token* tok) {
  Node* a;
  add_type(n);
  a = to_assign(new_add(n, new_num(addend, tok), tok));
  return new_cast(new_add(a, new_num(-addend, tok), tok), n->ty);
}

/* ---------- C++: escolha da sobrecarga ---------- */
/* a e b ou deriva de b: 1 se e a mesma classe, 2 para a base direta... 0 se nao. */
static int derives_from(Type* a, Type* b) {
  Member* m;
  int best = 0;
  a = class_root(a);
  b = class_root(b);
  if (a == b) return 1;
  if (a->size < 0 && a->tmpl && !a->is_complete && have_tmpl) {
    /* instancia que ficou so declarada: para saber as bases precisa do corpo */
    static Token* nowhere;
    if (!nowhere) nowhere = new_eof(NULL);
    need_complete(a, nowhere);
  }
  for (m = a->members; m; m = m->next) {
    int d;
    if (!m->is_base) continue;
    d = derives_from(m->ty, b);
    if (d && (!best || d + 1 < best)) best = d + 1;
  }
  return best;
}

/* m e uma base de cls que nao e a primeira (a primeira tem tratamento proprio) */
static int is_xbase(Type* cls, Member* m) {
  cls = class_root(cls);
  return m->is_base && !(cls->parent && class_root(m->ty) == class_root(cls->parent));
}

/* onde o subobjeto da base 'to' fica dentro de um objeto 'from'; -1 se nao e base */
static int base_offset(Type* from, Type* to) {
  Member* m;
  from = class_root(from);
  to = class_root(to);
  if (from == to) return 0;
  for (m = from->members; m; m = m->next) {
    int o;
    if (!m->is_base) continue;
    o = base_offset(m->ty, to);
    if (o >= 0) return m->offset + o;
  }
  return -1;
}

/* p aponta para um objeto 'from': devolve o ponteiro para a base 'to' dele
 * (soma o deslocamento quando a base nao e a primeira) */
static Node* adjust_base(Node* p, Type* from, Type* to, Token* tok) {
  int off;
  if (!is_struct(from) || !is_struct(to)) return p;
  off = base_offset(from, to);
  if (off <= 0) return p;
  p = new_add(new_cast(p, pointer_to(ty_char)), new_typed_num(off, ty_int, tok), tok);
  add_type(p);
  return p;
}

/* Conversao do usuario, nota 1: o construtor da classe do parametro aceita o
 * argumento, ou a classe do argumento tem operator <tipo do parametro>(). */
static int arg_rank(Node* arg, Type* p);

static Member* conv_op_of(Type* from, Type* to) {
  char* s = format("operator_to_%s", type_sig(to));
  Member* m = find_member_deep(from, named_tok(NULL, intern(s, (int)strlen(s))));
  return m && m->is_method ? m : NULL;
}

static int conv_rank(Node* arg, Type* p) {
  if (conv_busy || opt_c_only) return 0;
  /* a classe do argumento pode estar so declarada (instancia adiada): os
   * operadores de conversao dela so aparecem com o corpo lido */
  if (arg->ty && is_struct(arg->ty) && class_root(arg->ty)->tmpl) want(arg->ty, arg->tok);
  if (is_struct(p)) {
    Type* cls = class_root(p);
    Obj* h = cls->is_class ? ctor_head(cls) : NULL;
    Node* raw[1];
    Obj* o;
    if (!h) return 0;
    raw[0] = arg;
    if (is_struct(arg->ty) && conv_op_of(arg->ty, cls)) return 1;   /* operator Classe() do argumento */
    conv_busy = 1;
    o = pick_fn(h, new_typed_num(0, pointer_to(cls), arg->tok), raw, 1, arg->tok);
    conv_busy = 0;
    return o ? 1 : 0;
  }
  if (is_struct(arg->ty) && p->kind != TY_VOID) return conv_op_of(arg->ty, p) ? 1 : 0;
  return 0;
}

/* variavel, campo ou *p (olhando por baixo de um cast para o mesmo tipo) */
static int is_lvalue(Node* e) {
  while (e->kind == ND_CAST && e->lhs->ty && e->ty && !is_struct(e->ty) && e->lhs->ty->kind != TY_ARRAY &&
         type_sig(e->lhs->ty) == type_sig(e->ty))
    e = e->lhs;
  /* o resultado de uma funcao que devolve T&& (std::move) e um temporario */
  if (e->kind == ND_DEREF && e->lhs && e->lhs->kind == ND_FUNCALL && e->lhs->ty && e->lhs->ty->kind == TY_PTR &&
      e->lhs->ty->is_ref == 2)
    return 0;
  return e->kind == ND_VAR || e->kind == ND_MEMBER || e->kind == ND_DEREF;
}

/* Referencia p para um argumento do mesmo tipo: T& quer uma variavel que
 * nao seja const; T&& quer um valor temporario; const T& aceita tudo. */
static int ref_rank(Type* p, Type* a, int lv) {
  if (p->is_ref == 2) return lv ? 2 : 5;
  if (p->base->is_const) return 4;
  if (!lv || a->is_const) return 2;
  return 5;
}

/* Quanto o argumento serve para o parametro: 5 igual, 4 promocao ou classe
 * derivada, 3 e 2 conversoes comuns, 1 conversao que perde, 0 nao serve. */
static Node* soft_assign(Token* tok);

static int arg_rank(Node* arg, Type* p) {
  Type* a = arg->ty;
  if (is_brace_arg(arg)) {
    /* {a, b}: serve para um parametro por valor, const T& ou T&&; uma
     * initializer_list (ou classe construida por uma) vem antes */
    Type* pb = (p->kind == TY_PTR && p->is_ref) ? p->base : p;
    Token* u;
    int d = 0;
    int n = 0;
    int some = 0;
    if (p->kind == TY_PTR && p->is_ref == 1 && !p->base->is_const) return 0;
    for (u = arg->tok->next;; u = u->next) {
      if (u->kind == TK_EOF) break;
      if (tok_punct(u, '(') || tok_punct(u, '{') || tok_punct(u, '[')) d++;
      else if (tok_punct(u, ')') || tok_punct(u, ']')) d--;
      else if (tok_punct(u, '}')) {
        if (d == 0) break;
        d--;
      } else if (d == 0 && tok_punct(u, ',')) {
        n++;
        continue;
      }
      some = 1;
    }
    if (some) n++;
    if (ilist_elem(pb)) {
      /* a lista so serve se o primeiro valor vira um elemento: com
       * insert({chave, valor}) quem serve e o insert(par), nao o da lista */
      Token* first = arg->tok->next;
      if (n > 0 && !tok_punct(first, '{') && is_struct(ilist_elem(pb))) {
        static int busy;
        Node* it;
        int r;
        if (busy) return 4;
        busy = 1;
        it = soft_assign(first);
        r = it ? arg_rank(it, ilist_elem(pb)) : 1;
        busy = 0;
        if (!r) return 0;
      }
      return 4;
    }
    if (is_struct(pb) && n > 0 && ilist_ctor_elem(pb)) return 3;
    if (!is_struct(pb) && n > 1) return 0;   /* varios valores nao viram um numero ou ponteiro */
    return 2;
  }
  if (p->kind == TY_PTR && p->is_ref) {
    Type* pb = p->base;
    int lv = is_lvalue(arg);
    if (is_struct(pb)) {
      int d = is_struct(a) ? derives_from(a, pb) : 0;
      if (d) return ref_rank(p, a, lv) - (d == 1 ? 0 : 1);
      if (p->is_ref == 1 && !pb->is_const) return 0;   /* T& nao aceita um objeto convertido */
      return conv_rank(arg, pb);
    }
    if (is_struct(a)) return 0;
    if (pb->kind == TY_ARRAY && a->kind == TY_ARRAY && pb->array_len == a->array_len &&
        type_sig(unqual(pb->base)) == type_sig(unqual(a->base)) && (pb->base->is_const || !a->base->is_const))
      return 4;   /* const T (&)[N] com um T[N] */
    if (type_sig(a) == type_sig(pb)) return ref_rank(p, a, lv);
    if (pb->is_const && is_numeric(a) && is_numeric(pb)) return 2;   /* const T& aceita um valor convertido */
    if ((pb->is_const || p->is_ref == 2) && pb->kind == TY_PTR && !pb->is_ref) {
      /* const Base*& / Base*&& com um ponteiro que converte (derivada, ganho de const) */
      int r = arg_rank(arg, unqual(pb));
      return r > 2 ? 2 : r;
    }
    return 0;
  }
  if (is_struct(p)) {
    int d = is_struct(a) ? derives_from(a, p) : 0;
    if (d == 1) return 5;
    if (d > 1) return 3;   /* derivada passada como a base, por valor: vai so a parte da base */
    return conv_rank(arg, p);
  }
  if (is_struct(a)) return conv_rank(arg, p);
  if (a->kind == TY_VOID) return 0;
  if (p->mp_cls || a->mp_cls) {
    /* ponteiro para membro: so o mesmo tipo, ou o nullptr */
    if (p->mp_cls && a->mp_cls) return type_sig(a) == type_sig(p) ? 5 : 0;
    if (p->mp_cls)
      return (a->kind == TY_PTR && a->sigc == 'n') || (arg->kind == ND_NUM && is_integer(a) && arg->val == 0) ? 3 : 0;
    return p->kind == TY_BOOL ? 1 : 0;
  }
  if (p->kind == TY_PTR && p->sigc == 'n') {
    /* nullptr_t so aceita nullptr (ou o 0 escrito) */
    if (a->kind == TY_PTR && a->sigc == 'n') return 5;
    return arg->kind == ND_NUM && is_integer(a) && arg->val == 0 ? 2 : 0;
  }
  if (p->kind == TY_PTR) {
    if (a->kind == TY_PTR || a->kind == TY_ARRAY) {
      Type* ab = a->base;
      Type* pb = p->base;
      if (full_sig(ab) == full_sig(pb)) return 5;
      /* T* para const T* e a conversao normal; tirar o const, so em ultimo caso */
      if (type_sig(ab) == type_sig(pb)) return ab->is_const && !pb->is_const ? 1 : 4;
      if (is_struct(ab) && is_struct(pb) && derives_from(ab, pb)) return 4;
      /* T(*)[] para const T(*)[]: so ganha o const nos elementos */
      if (ab->kind == TY_ARRAY && pb->kind == TY_ARRAY && type_sig(unqual(ab->base)) == type_sig(unqual(pb->base)) &&
          (pb->base->is_const || !ab->base->is_const))
        return 4;
      if (pb->kind == TY_VOID) return 3;
      if (ab->kind == TY_VOID) return 2;
      return 0;
    }
    if (a->kind == TY_FUNC) return p->base->kind == TY_FUNC ? 5 : p->base->kind == TY_VOID ? 3 : 0;
    if (arg->kind == ND_NUM && is_integer(a) && arg->val == 0) return 2;
    return 0;
  }
  if (a->kind == TY_PTR || a->kind == TY_ARRAY || a->kind == TY_FUNC)
    return p->kind == TY_BOOL ? 1 : 0;
  if (type_sig(a) == type_sig(p)) return 5;
  if (is_flonum(a) != is_flonum(p)) return 1;
  if (is_integer(a) && a->size < 4 && p->kind == TY_INT && !p->is_unsigned) return 4;
  if (a->kind == TY_FLOAT && p->kind == TY_DOUBLE) return 4;
  return 2;
}

/* Entre as funcoes de mesmo nome, a que aceita os argumentos com a maior
 * soma; no empate vale a declarada primeiro. */
/* Nota da funcao o para a chamada com esses argumentos; -1 se nao serve. */
static int call_score(Obj* o, Node* first, Node** raw, int n) {
  Type* p = o->ty->params;
  int score = 0;
  int i;
  if (first) {
    int r;
    if (!p) return -1;
    r = arg_rank(first, p);
    if (!r) return -1;
    score += r;
    p = p->next;
  }
  for (i = 0; i < n; i++) {
    int r;
    if (!p) {
      if (!o->ty->is_variadic) return -1;
      break;
    }
    r = arg_rank(raw[i], p);
    if (!r) return -1;
    score += r;
    p = p->next;
  }
  while (p && p->def_tok) p = p->next;
  if (p) return -1;
  return score * 2 + (o->ty->is_const_fn ? 0 : 1);
}

static Obj* resolve_overload(Obj* head, Node* first, Node** raw, int n, Token* tok, int soft) {
  Obj* o;
  Obj* best = NULL;
  int best_score = -1;
  for (o = head; o; o = o->ovl_next) {
    int score = call_score(o, first, raw, n);
    if (score > best_score) {
      best = o;
      best_score = score;
    }
  }
  if (!best && opt_cpp && first && head->method_cls && class_root(head->method_cls)->parent) {
    /* nenhuma versao da classe serve: as de mesmo nome da base (o que o
     * "using Base::metodo;" pede; aqui vale sempre) */
    Type* c = class_root(head->method_cls);
    Member* m;
    for (m = c->members; m; m = m->next)
      if (m->is_method && m->name && m->mangle && find_global(m->mangle) == head) break;
    if (m) {
      Member* bm = find_member_deep(c->parent, m->name);
      Obj* h2 = bm && bm->is_method && bm->mangle ? find_global(bm->mangle) : NULL;
      if (h2 && h2 != head && h2->method_cls && class_root(h2->method_cls) != c) {
        Obj* r = resolve_overload(h2, first, raw, n, tok, 1);
        if (r) return r;
      }
    }
  }
  if (!best && !soft && opt_trace_soft) {
    /* cada versao e a nota de cada argumento */
    for (o = head; o; o = o->ovl_next) {
      Type* pp = o->ty->params;
      int k;
      fprintf(stderr, "    versao %s(%s):", o->name, sig_of(o->ty));
      if (first && pp) {
        fprintf(stderr, " [this %s->%s=%d]", full_sig(first->ty), full_sig(pp), arg_rank(first, pp));
        pp = pp->next;
      }
      for (k = 0; k < n && pp; k++, pp = pp->next)
        fprintf(stderr, " %s->%s=%d", full_sig(raw[k]->ty), full_sig(pp), arg_rank(raw[k], pp));
      fprintf(stderr, "%s\n", k < n ? " (argumentos demais)" : (pp && !pp->def_tok ? " (faltam argumentos)" : ""));
    }
  }
  if (!best && !soft) error_tok(tok, "nenhuma versao de '%s' aceita esses argumentos", head->name);
  return best;
}

/* Le a entrada 'slot' da vtable do objeto apontado por self (sem efeitos
 * colaterais: e avaliado aqui e de novo como argumento). */
static Node* vtable_fn(Node* self, int off, int slot, Type* fty, Token* tok) {
  Node* p = new_cast(self, pointer_to(ty_char));
  p = new_add(p, new_typed_num(off, ty_int, tok), tok);
  p = new_cast(p, pointer_to(pointer_to(pointer_to(ty_void))));
  p = new_unary(ND_DEREF, p, tok);
  add_type(p);
  p = new_add(p, new_typed_num(slot, ty_int, tok), tok);
  p = new_unary(ND_DEREF, p, tok);
  add_type(p);
  p = new_cast(p, pointer_to(fty));
  add_type(p);
  return p;
}

/* os construtores comuns da classe (o primeiro; os outros em ovl_next) */
static Obj* ctor_chain(Type* cls) {
  Member* c = find_special(class_root(cls), MK_CTOR);
  return c ? find_global(c->mangle) : NULL;
}

/* O que chamar para construir: os construtores comuns ou, se a classe tem
 * construtor que e template, o nome pendente que a chamada resolve. NULL se
 * a classe nao tem construtor nenhum. */
static Obj* ctor_head(Type* cls) {
  Type* r = class_root(cls);
  if (r->tctor) {
    r->tctor->tplain = ctor_chain(r);
    return r->tctor;
  }
  return ctor_chain(r);
}

/* A funcao (comum ou instancia de template) que aceita os argumentos, ou NULL. */
/* a funcao comum so aceita esses argumentos convertendo algum deles (ou pelo "...") */
static int weak_match(Obj* o, Node* first, Node** raw, int n) {
  Type* p = o->ty->params;
  int i;
  if (o->ty->is_variadic) return 1;
  if (first && p) p = p->next;
  for (i = 0; i < n && p; i++, p = p->next)
    if (arg_rank(raw[i], p) < 4) return 1;   /* qualquer conversao que nao seja promocao: um template exato ganha */
  return 0;
}

/* entre a comum que serviu e os templates do mesmo nome: se a comum so
 * serviu com conversao, um template que aceite melhor vem antes */
static Obj* plain_or_tmpl(Obj* o, Obj* head, Node* first, Node** raw, int n, Token* tok) {
  Obj* t2;
  if (!o || !weak_match(o, first, raw, n)) return o;
  t2 = inst_fn_call2(head, first, raw, n, tok, 1);
  if (t2 && call_score(t2, first, raw, n) > call_score(o, first, raw, n)) return t2;
  return o;
}

static Obj* pick_fn(Obj* head, Node* first, Node** raw, int n, Token* tok) {
  Obj* o = NULL;
  if (!head) return NULL;
  if (!head->tmpl) return resolve_overload(head, first, raw, n, tok, 1);
  if (head->tplain) o = resolve_overload(head->tplain, first, raw, n, tok, 1);
  o = plain_or_tmpl(o, head, first, raw, n, tok);
  if (!o) o = inst_fn_call2(head, first, raw, n, tok, 1);
  return o;
}

/* Tem um construtor que roda sem argumentos? */
static int has_default_ctor(Type* cls) {
  Obj* o;
  Type* r = class_root(cls);
  for (o = ctor_chain(cls); o; o = o->ovl_next) {
    Type* p = o->ty->params;
    if (p) p = p->next; /* this */
    while (p && p->def_tok) p = p->next;
    if (!p) return 1;
  }
  if (r->tctor) {
    /* construtor que e template e aceita zero argumentos */
    Node* self = new_node(ND_NULL_EXPR, NULL);
    self->ty = pointer_to(r);
    r->tctor->tplain = NULL;
    return inst_fn_call2(r->tctor, self, NULL, 0, r->tctor->tok, 1) != NULL;
  }
  return 0;
}

static Node* default_ctor_call(Type* cls, Node* self, Token* tok) {
  Obj* h = ctor_head(cls);
  if (!h) error_tok(tok, "classe sem construtor");
  if (!has_default_ctor(cls)) error_tok(tok, "construtor precisa de argumentos");
  return build_call(new_var_node(h, tok), self, NULL, 0, tok, 0);
}

/* ---------- C++: temporarios, copia e conversoes ---------- */
/* n acabou de criar o objeto var: se a classe tem destrutor, entra na lista
 * da expressao completa. Criado dentro de && / || / ?: leva uma marca. */
static Node* temp_made(Node* n, Obj* var, Type* cls, Token* tok) {
  Member* d = cls->is_class ? find_dtor_up(cls) : NULL;
  TempUse* t;
  if (!d || !cur_fn) return n;
  t = (TempUse*)xalloc((int)sizeof(TempUse));
  t->var = var;
  t->mangle = d->mangle;
  t->next = temps;
  temps = t;
  if (cond_depth > 0) {
    t->flag = new_lvar("", ty_char);
    n = new_binary(ND_COMMA,
                   new_binary(ND_ASSIGN, new_var_node(t->flag, tok), new_typed_num(1, ty_char, tok), tok),
                   n, tok);
    add_type(n);
  }
  return n;
}

/* e e um temporario da lista? Entao quem chamou fica com os bytes e ele
 * nao sera destruido. */
static int temp_moved(Node* e) {
  Obj* v = NULL;
  TempUse* t;
  while (e->kind == ND_COMMA) e = e->rhs;
  if (e->kind == ND_VAR) v = e->var;
  else if (e->kind == ND_FUNCALL) v = e->ret_buf;
  if (!v) return 0;
  for (t = temps; t; t = t->next)
    if (t->var == v && !t->moved) {
      t->moved = 1;
      return 1;
    }
  return 0;
}

/* Os temporarios criados desde mark passam a viver ate o fim do bloco
 * (referencia presa a eles, lista de um for). */
static void keep_temps(TempUse* mark) {
  TempUse* t;
  for (t = temps; t && t != mark; t = t->next)
    if (!t->moved) push_dtor(t->var, t->mangle);
  temps = mark;
}

/* Fim de uma expressao completa: destroi os temporarios criados desde mark,
 * do mais novo para o mais velho. Com want_value o valor de e sobrevive. */
static Node* end_full(Node* e, TempUse* mark, int want_value) {
  TempUse* t;
  Token* tok = e->tok;
  Node* pre = NULL;
  Node* post = NULL;
  Node* r;
  if (temps == mark) return e;
  for (t = temps; t && t != mark; t = t->next) {
    Node* d;
    if (t->flag) {
      Node* z = new_binary(ND_ASSIGN, new_var_node(t->flag, tok), new_typed_num(0, ty_char, tok), tok);
      pre = pre ? new_binary(ND_COMMA, z, pre, tok) : z;
    }
    if (t->moved) continue;
    d = call_mangle(t->mangle, new_unary(ND_ADDR, new_var_node(t->var, tok), tok), tok);
    if (t->flag) {
      Node* c = new_node(ND_COND, tok);
      c->cond = new_var_node(t->flag, tok);
      c->then = new_binary(ND_COMMA, d, new_typed_num(0, ty_int, tok), tok);
      c->els = new_typed_num(0, ty_int, tok);
      d = c;
    }
    post = post ? new_binary(ND_COMMA, post, d, tok) : d;
  }
  temps = mark;
  if (!pre && !post) return e;
  add_type(e);
  if (want_value && e->ty->kind != TY_VOID && post) {
    Obj* tv = new_lvar("", e->ty->kind == TY_ARRAY ? pointer_to(e->ty->base) : e->ty);
    r = new_binary(ND_ASSIGN, new_var_node(tv, tok), e, tok);
    r = new_binary(ND_COMMA, r, post, tok);
    r = new_binary(ND_COMMA, r, new_var_node(tv, tok), tok);
  } else {
    r = post ? new_binary(ND_COMMA, e, post, tok) : e;
  }
  if (pre) r = new_binary(ND_COMMA, pre, r, tok);
  add_type(r);
  return r;
}

/* condicao de if/while/for: converte o objeto e fecha a expressao completa */
static int cond_is_decl(Token* tok);

static Node* cond_expr(Token** rest, Token* tok) {
  TempUse* mark = temps;
  Node* e;
  if (opt_cpp && cond_is_decl(tok)) {
    /* if (T x = valor) / while (T x = valor): a variavel e criada aqui e a
     * condicao e a atribuicao (ela fica visivel ate o fim do bloco de fora) */
    VarAttr attr;
    Type* base;
    Type* ty;
    Obj* var;
    Token* at = tok;
    memset(&attr, 0, sizeof(attr));
    base = declspec(&tok, tok, &attr);
    if (attr.is_auto) base = auto_base(tok);
    ty = declarator(&tok, tok, base);
    if (ty->name && is_struct(ty) && tok_punct(tok, '{')) brace_init_fix(tok, ty);   /* if (Classe x{args}) */
    if (ty->name && is_struct(ty) && (tok_punct(tok, '=') || tok_punct(tok, '('))) {
      /* if (Classe x = valor): o objeto e construido e a condicao e ele mesmo (operator bool) */
      Node* raw[1];
      Node* init;
      Member* dm;
      var = new_lvar(ty->name->name, ty);
      var->tok = ty->name;
      if (tok_punct(tok, '(')) {
        init = ctor_args_call(&tok, tok->next, ty, addr_of_var(var, at), at);
        raw[0] = NULL;
      } else {
      raw[0] = assign(&tok, tok->next);
      add_type(raw[0]);
      if (is_struct(raw[0]->ty) && derives_from(raw[0]->ty, ty) == 1 && temp_moved(raw[0]))
        init = new_binary(ND_ASSIGN, new_var_node(var, at), raw[0], at);
      else
        init = construct_from(ty, addr_of_var(var, at), raw, 1, at);
      }
      add_type(init);
      dm = ty->is_class ? find_dtor_up(ty) : NULL;
      if (dm) push_dtor(var, dm->mangle);
      e = new_binary(ND_COMMA, init, conv_cond(new_var_node(var, at), at), at);
      add_type(e);
      *rest = tok;
      return end_full(e, mark, 1);
    }
    if (!ty->name || is_struct(ty) || !tok_punct(tok, '=')) error_tok(at, "esperava 'tipo nome = valor' na condicao");
    var = new_lvar(ty->name->name, ty);
    var->tok = ty->name;
    e = assign(&tok, tok->next);
    e = new_binary(ND_ASSIGN, new_var_node(var, at), new_cast(user_conv(e, ty, at), ty), at);
    add_type(e);
    *rest = tok;
    return end_full(e, mark, 1);
  }
  e = conv_cond(expr(rest, tok), tok);
  return end_full(e, mark, 1);
}

/* O construtor de copia da classe: recebe so uma referencia para ela. */
static Obj* copy_ctor_of(Type* cls) {
  Obj* o;
  cls = class_root(cls);
  if (!cls->is_class) return NULL;
  for (o = ctor_chain(cls); o; o = o->ovl_next) {
    Type* p = o->ty->params;
    Type* q;
    if (p) p = p->next;
    if (!p || !(p->kind == TY_PTR && p->is_ref == 1) || !is_struct(p->base)) continue;
    if (class_root(p->base) != cls) continue;
    for (q = p->next; q && q->def_tok; q = q->next) {}
    if (!q) return o;
  }
  return NULL;
}

/* A classe tem operator=(const Classe&), dela mesma (nao o herdado)? */
static int has_copy_assign(Type* cls) {
  Member* m;
  Obj* o;
  char* name = op_fn_name("assign");
  cls = class_root(cls);
  if (!cls || !cls->is_class) return 0;
  for (m = cls->members; m; m = m->next) {
    if (!m->is_method || !m->name || m->name->name != name) continue;
    for (o = find_global(m->mangle); o; o = o->ovl_next) {
      Type* p = o->ty->params;
      if (p) p = p->next;
      if (p && !p->next && p->kind == TY_PTR && p->is_ref == 1 && is_struct(p->base) &&
          class_root(p->base) == cls)
        return 1;
    }
  }
  return 0;
}

/* Argumento de um tipo, parametro de outro, e um dos dois e classe:
 * constroi um temporario pelo construtor, ou chama o operator tipo(). */
static Node* user_conv(Node* arg, Type* param, Token* tok) {
  Type* pb = (param->kind == TY_PTR && param->is_ref) ? param->base : param;
  add_type(arg);
  if (opt_c_only || !pb) return arg;
  if (is_struct(pb)) {
    Type* cls = class_root(pb);
    Obj* tmp;
    Node* raw[1];
    Node* n;
    if (is_struct(arg->ty) && derives_from(arg->ty, pb)) return arg;
    if (is_struct(arg->ty)) {
      /* o argumento sabe virar essa classe: operator Classe() */
      Member* cm = conv_op_of(arg->ty, cls);
      Obj* ch = cm ? find_global(cm->mangle) : NULL;
      if (ch) return build_call(new_var_node(ch, tok), addr_of_value(arg, tok), NULL, 0, tok, 0);
    }
    if (!cls->is_class || !ctor_head(cls) || !cur_fn) return arg;
    tmp = new_lvar("", cls);
    raw[0] = arg;
    n = new_binary(ND_COMMA,
                   construct_from(cls, new_unary(ND_ADDR, new_var_node(tmp, tok), tok), raw, 1, tok),
                   new_var_node(tmp, tok), tok);
    add_type(n);
    return temp_made(n, tmp, cls, tok);
  }
  if (is_struct(arg->ty) && pb->kind != TY_VOID) {
    Member* m = conv_op_of(arg->ty, pb);
    Obj* head = m ? find_global(m->mangle) : NULL;
    if (head) return build_call(new_var_node(head, tok), addr_of_value(arg, tok), NULL, 0, tok, 0);
  }
  return arg;
}

/* Objeto passado por valor: se a classe tem construtor de copia ou
 * destrutor, a funcao chamada recebe um objeto so dela (e o destroi). Um
 * temporario vai direto; o resto e copiado. */
static Node* pass_value(Node* arg, Type* param, Token* tok) {
  Type* cls = class_root(param);
  Obj* tmp;
  Node* raw[1];
  Node* n;
  if (is_struct(arg->ty) && derives_from(arg->ty, cls) > 1) {
    /* objeto de classe derivada: o parametro recebe a parte da base */
    arg = new_unary(ND_DEREF, new_cast(adjust_base(addr_of_value(arg, tok), arg->ty, cls, tok), pointer_to(cls)), tok);
    add_type(arg);
  }
  if (!cls->is_class || !(copy_ctor_of(cls) || find_dtor_up(cls)) || !cur_fn) return arg;
  if (temp_moved(arg)) return arg;
  tmp = new_lvar("", cls);
  raw[0] = arg;
  n = new_binary(ND_COMMA,
                 construct_from(cls, new_unary(ND_ADDR, new_var_node(tmp, tok), tok), raw, 1, tok),
                 new_var_node(tmp, tok), tok);
  add_type(n);
  return n;
}

/* Constroi um objeto da classe em *self com os argumentos dados: o
 * construtor que os aceita; com um so argumento da mesma classe e sem
 * construtor de copia, copia os bytes; sem argumento e sem construtor, nada. */
static Node* construct_from(Type* cls, Node* self, Node** raw, int n, Token* tok) {
  Obj* head = cls->is_class ? ctor_head(cls) : NULL;
  Obj* o = NULL;
  Node* e;
  add_type(self);
  if (head) o = pick_fn(head, self, raw, n, tok);
  if (o) {
    static int depth;
    Node* r;
    if (depth > 40)
      error_tok(tok, "construtor de '%s' precisa de uma copia do proprio argumento (%s)",
                cls->tag_name ? cls->tag_name : "?", o->name);
    depth++;
    r = build_call(new_var_node(o, tok), self, raw, n, tok, 2);
    depth--;
    return r;
  }
  if (n == 1 && is_struct(raw[0]->ty) && derives_from(raw[0]->ty, cls)) {
    Node* src = raw[0];
    if (derives_from(raw[0]->ty, cls) != 1) {   /* derivada: so a parte da base */
      src = new_unary(ND_DEREF,
                      new_cast(adjust_base(addr_of_value(raw[0], tok), raw[0]->ty, cls, tok), pointer_to(cls)), tok);
      add_type(src);
    }
    e = new_binary(ND_ASSIGN, new_unary(ND_DEREF, new_cast(self, pointer_to(cls)), tok), src, tok);
    add_type(e);
    return e;
  }
  if (n == 0 && !head) {
    e = new_typed_num(0, ty_int, tok);
    return e;
  }
  if (n == 1 && is_struct(raw[0]->ty)) {
    /* Classe(obj) com obj de outra classe que tem operator Classe() */
    Member* cm = conv_op_of(raw[0]->ty, cls);
    Obj* ch = cm ? find_global(cm->mangle) : NULL;
    if (ch) {
      Node* v = build_call(new_var_node(ch, tok), addr_of_value(raw[0], tok), NULL, 0, tok, 0);
      add_type(v);
      e = new_binary(ND_ASSIGN, new_unary(ND_DEREF, new_cast(self, pointer_to(cls)), tok), v, tok);
      add_type(e);
      return e;
    }
  }
  if (opt_trace_soft) {
    /* cada construtor comum e a nota de cada argumento */
    Obj* co;
    for (co = ctor_chain(cls); co; co = co->ovl_next) {
      Type* pp = co->ty->params ? co->ty->params->next : NULL;
      int k;
      fprintf(stderr, "    construtor %s(%s):", co->name, sig_of(co->ty));
      for (k = 0; k < n && pp; k++, pp = pp->next) fprintf(stderr, " %s->%s=%d", full_sig(raw[k]->ty), full_sig(pp), arg_rank(raw[k], pp));
      fprintf(stderr, "%s\n", k < n ? " (argumentos demais)" : (pp && !pp->def_tok ? " (faltam argumentos)" : ""));
    }
  }
  error_tok(tok, "nenhum construtor de '%s' aceita esses argumentos", cls->tag_name ? cls->tag_name : "?");
  return NULL;
}

/* A classe tem objeto membro (campo proprio) com construtor (dtor=0) ou com
 * destrutor (dtor=1)? Com dtor=2: algum deles nao tem construtor sem argumentos? */
static int member_needs(Type* cls, int dtor) {
  Member* m;
  for (m = cls->members; m; m = m->next) {
    Type* mt = m->ty;
    while (mt->kind == TY_ARRAY) mt = mt->base;   /* vetor de objetos: vale o elemento */
    if (!mem_data(m) || !(m->name || is_xbase(cls, m)) || !mt->is_class) continue;
    if (dtor == 1 && find_dtor_up(mt)) return 1;
    if (dtor == 0 && ctor_head(mt)) return 1;
    if (dtor == 2 && ctor_head(mt) && !has_default_ctor(mt)) return 1;
  }
  return 0;
}

/* Campo que e um vetor de objetos: o comando que constroi (ou desfaz, de tras
 * para frente) cada elemento. NULL se o elemento nao precisa. Escrito como
 * texto e lido dentro do metodo. */
static Node* arr_member_stmt(Member* m, int dtor, Token* at) {
  static int nalias;
  Type* el = m->ty;
  char* an;
  char* txt;
  Token* dummy;
  int count;
  if (m->ty->kind != TY_ARRAY || !m->name) return NULL;
  while (el->kind == TY_ARRAY) el = el->base;
  if (!is_struct(el) || !el->is_class || el->size <= 0) return NULL;
  if (dtor ? !find_dtor_up(el) : !ctor_head(el)) return NULL;
  if (!dtor && !has_default_ctor(el)) error_tok(at, "os elementos do campo '%s' precisam de valor no construtor", m->name->name);
  count = m->ty->size / el->size;
  an = format("__ael%d", nalias++);
  an = intern(an, (int)strlen(an));
  push_scope(an)->type_def = class_root(el);
  if (dtor)
    txt = format("for (unsigned __ai = %d; __ai > 0; __ai--) ((%s*)this->%s + (__ai - 1))->~%s();", count, an,
                 m->name->name, an);
  else
    txt = format("for (unsigned __ai = 0; __ai < %d; __ai++) new ((%s*)this->%s + __ai) %s();", count, an,
                 m->name->name, an);
  {
    Node* st = stmt(&dummy, tokenize_string(txt, at->file, at->line));
    add_type(st);
    return st;
  }
}

/* Destrutor da classe ou da base mais proxima que tem um. */
static Member* find_dtor_up(Type* cls) {
  Type* c;
  for (c = class_root(cls); c; c = c->parent ? class_root(c->parent) : NULL) {
    Member* d = find_special(c, MK_DTOR);
    if (d) return d;
  }
  return NULL;
}

#define MAX_ARGS 128

/* o argumento que comeca em tok termina em "..."? devolve o token do "..." */
static Token* arg_pack_dots(Token* tok) {
  Token* last = NULL;
  int d = 0;
  for (;; tok = tok->next) {
    if (tok->kind == TK_EOF) return NULL;
    if (tok_punct(tok, '(') || tok_punct(tok, '[') || tok_punct(tok, '{')) d++;
    else if (tok_punct(tok, ')') || tok_punct(tok, ']') || tok_punct(tok, '}')) {
      if (d == 0) break;
      d--;
    } else if (d == 0 && tok_punct(tok, ',')) break;
    last = tok;
  }
  return last && tok_punct(last, P_ELLIPSIS) ? last : NULL;
}

/* tamanho do primeiro pacote citado em [from, dots) */
static int pack_len_in(Token* from, Token* dots) {
  Token* u;
  for (u = from; u != dots; u = u->next)
    if (u->kind == TK_IDENT) {
      VarScope* v = find_var(u);
      if (v && v->is_pack) return targ_count((TArg*)v->pack);
    }
  error_tok(dots, "'...' sem um pacote de parametros");
  return 0;
}

/* liga cada pacote citado em [from, dots) ao seu elemento i (no escopo atual) */
static void bind_pack_elems(Token* from, Token* dots, int i) {
  Token* u;
  for (u = from; u != dots; u = u->next)
    if (u->kind == TK_IDENT) {
      VarScope* v = find_var(u);
      if (v && v->is_pack) {
        TArg* e = (TArg*)v->pack;
        int k;
        for (k = 0; k < i && e; k++) e = e->next;
        if (e) bind_one(u->name, e);
      }
    }
}

static int call_args(Token** rest, Token* tok, Node** raw);

/* Classe(args) num objeto que ja tem memoria (self): o construtor que aceita
 * os argumentos, ou a conversao do argumento (operator Classe()). tok depois do '('. */
static Node* ctor_args_call(Token** rest, Token* tok, Type* cls, Node* self, Token* at) {
  Node* raw[MAX_ARGS];
  int n = call_args(rest, tok, raw);
  return construct_from(cls, self, raw, n, at);
}

static Node* funcall(Token** rest, Token* tok, Node* fn, Node* first) {
  Node* raw[MAX_ARGS];
  int n;
  int direct = call_direct;
  call_direct = 0;
  n = call_args(&tok, tok, raw);
  *rest = tok;
  return build_call(fn, first, raw, n, tok, direct);
}

/* le os argumentos ate o ')' (que tambem consome); "expr..." vira um por elemento do pacote */
static int call_args(Token** rest, Token* tok, Node** raw) {
  int n = 0;
  int seen = 0;
  while (!tok_punct(tok, ')')) {
    Token* dots = NULL;
    if (seen) tok = skip(tok, ',');
    seen = 1;
    if (n >= MAX_ARGS) error_tok(tok, "argumentos demais");
    if (opt_cpp && have_tmpl) dots = arg_pack_dots(tok);
    if (dots) {
      /* f(args...), g(std::forward<Ts>(args)...): um argumento por elemento */
      int len = pack_len_in(tok, dots);
      int i;
      for (i = 0; i < len; i++) {
        Token* dummy;
        if (n >= MAX_ARGS) error_tok(tok, "argumentos demais");
        enter_scope();
        bind_pack_elems(tok, dots, i);
        raw[n] = assign(&dummy, tok);
        add_type(raw[n]);
        leave_scope();
        n++;
      }
      tok = dots->next;
      continue;
    }
    if (opt_cpp && tok_punct(tok, '{')) {
      /* f({a, b}): o valor nasce quando o parametro for conhecido */
      Node* bn = new_node(ND_NULL_EXPR, tok);
      bn->label_id = -77;
      bn->ty = ty_int;
      raw[n++] = bn;
      tok = skip_braces(tok);
      continue;
    }
    raw[n] = assign(&tok, tok);
    add_type(raw[n]);
    n++;
  }
  *rest = skip(tok, ')');
  return n;
}

/* Monta a chamada com os argumentos ja lidos: escolhe a sobrecarga, converte
 * cada argumento para o parametro, completa com os valores padrao e, se o
 * metodo e virtual, chama pela vtable. */
static Node* build_call(Node* fn, Node* first, Node** raw, int nraw, Token* tok, int direct) {
  Type* fty = NULL;
  Type* param;
  Node head;
  Node* cur = &head;
  Node* n;
  Obj* target = NULL;
  int ai = 0;
  if (first) add_type(first);
  if (fn->kind == ND_VAR && fn->var->tmpl) {
    /* nome de template: a funcao comum que serve, senao a instancia deduzida */
    Obj* o = NULL;
    Tmpl* mt = (Tmpl*)fn->var->tmpl;
    if (!first && mt->owner && !mt->is_static_fn && !mt->is_ctor && cur_class && cur_fn && this_param_of(cur_fn) &&
        derives_from(cur_class, mt->owner)) {
      /* metodo-template chamado sem "this->" de dentro de outro metodo */
      first = new_cast(adjust_base(new_var_node(this_param_of(cur_fn), tok), cur_class, mt->owner, tok),
                       pointer_to(mt->owner));
      add_type(first);
    }
    if (fn->var->tplain && !fn->var->targs) o = resolve_overload(fn->var->tplain, first, raw, nraw, tok, 1);
    if (o && o->ty->is_variadic) {
      /* a comum so serviu pelo "...": um template que aceite os argumentos vem antes */
      Obj* t2 = inst_fn_call2(fn->var, first, raw, nraw, tok, 1);
      if (t2 && !t2->ty->is_variadic) o = t2;
    } else if (o && !fn->var->targs) {
      o = plain_or_tmpl(o, fn->var, first, raw, nraw, tok);
    }
    if (!o) o = inst_fn_call(fn->var, first, raw, nraw, tok);
    if (opt_trace_soft) fprintf(stderr, "    escolhida para '%s': %s %s\n", fn->var->name, o->name, full_sig(o->ty));
    o->used = 1;
    fn->var = o;
    fn->ty = o->ty;
    direct |= 2;
  }
  if (fn->kind == ND_VAR && fn->var->is_function) {
    if (fn->var->ovl_next && !(direct & 2)) {   /* direct & 2: quem chamou ja escolheu */
      fn->var = resolve_overload(fn->var, first, raw, nraw, tok, 0);
      fn->var->used = 1;
      fn->ty = fn->var->ty;
    }
    target = fn->var;
    target->used = 1;
    if (opt_cpp && target->ty->base == ty_auto && target->has_lazy && !target->body) {
      /* retorno auto de um corpo que esperava o fim do arquivo (metodo de
       * template, lambda generica): quem chama precisa do tipo agora */
      force_body(target);
      fn->ty = target->ty;
    }
    /* numa tentativa (SFINAE) a funcao unica tambem tem que aceitar os
     * argumentos: decltype(a.destroy(p)) so vale se a chamada vale */
    if (opt_cpp && err_soft && !(direct & 2) && !target->ovl_next && !target->ty->no_proto &&
        call_score(target, first, raw, nraw) < 0)
      error_tok(tok, "'%s' nao aceita esses argumentos", target->name);
  }
  add_type(fn);
  if (fn->ty->kind == TY_FUNC) fty = fn->ty;
  else if (fn->ty->kind == TY_PTR && fn->ty->base->kind == TY_FUNC) fty = fn->ty->base;
  else error_tok(fn->tok, "nao e uma funcao");
  param = fty->params;
  head.next = NULL;
  {
  if (first) {
    if (param) {
      if (param->is_ref) first = bind_ref(first, param);
      else if (!is_struct(param)) first = new_cast(first, param);
      param = param->next;
    }
    first->next = NULL;
    cur = cur->next = first;
  }
  for (;;) {
    Node* arg;
    if (ai < nraw) {
      arg = raw[ai++];
      if (is_brace_arg(arg)) {
        Token* dummy;
        Type* pt = param ? ((param->kind == TY_PTR && param->is_ref) ? param->base : param) : NULL;
        if (!pt) error_tok(arg->tok, "{...} sem um parametro que diga o tipo");
        arg = brace_value(&dummy, arg->tok, pt);
      }
    } else if (param && param->def_tok) {
      Token* dummy;
      /* o valor padrao de um metodo enxerga os nomes da classe (n = npos) */
      Type* dcls = target && target->method_cls ? class_root(target->method_cls) : NULL;
      Type* save_cc = cur_class;
      Scope* save_sc = scope;
      if (opt_cpp && target && target->tscope) {
        /* instancia de template: o valor padrao enxerga os argumentos dela (A() com A = allocator<E>) */
        scope = (Scope*)target->tscope;
        if (dcls) cur_class = dcls;
      } else if (dcls && opt_cpp && dcls->cscope) {
        Scope* s;
        for (s = scope; s && s != (Scope*)dcls->cscope; s = s->next) {}
        if (!s) {
          /* os nomes locais de quem chama continuam valendo so pelo que ja foi lido:
           * o valor padrao e lido no escopo da classe */
          scope = (Scope*)dcls->cscope;
          cur_class = dcls;
        }
      }
      if (opt_cpp && tok_punct(param->def_tok, '{'))   /* parametro = {}: um valor vazio do tipo dele */
        arg = brace_value(&dummy, param->def_tok, (param->kind == TY_PTR && param->is_ref) ? param->base : param);
      else
      arg = assign(&dummy, param->def_tok);
      scope = save_sc;
      cur_class = save_cc;
    } else {
      break;
    }
    add_type(arg);
    if (param) {
      arg = user_conv(arg, param, tok);
      if (param->is_ref) arg = bind_ref(arg, param);
      else if (param->kind == TY_PTR && arg->ty->kind == TY_PTR && is_struct(param->base) && is_struct(arg->ty->base))
        arg = new_cast(adjust_base(arg, arg->ty->base, param->base, tok), param);   /* Derivada* para Base* */
      else if (!is_struct(param)) arg = new_cast(arg, param);
      else arg = pass_value(arg, param, tok);
      param = param->next;
    } else {
      if (!fty->is_variadic && !fty->no_proto) error_tok(arg->tok, "argumentos demais");
      if (arg->ty->kind == TY_BOOL || arg->ty->kind == TY_CHAR || arg->ty->kind == TY_SHORT)
        arg = new_cast(arg, ty_int);
      else if (arg->ty->kind == TY_FLOAT) arg = new_cast(arg, ty_double);
      else if (arg->ty->kind == TY_ARRAY) arg = new_cast(arg, pointer_to(arg->ty->base));
      else if (arg->ty->kind == TY_FUNC) arg = new_cast(arg, pointer_to(arg->ty));
    }
    add_type(arg);
    if (arg->ty->kind == TY_VOID) error_tok(arg->tok, "argumento void");
    cur = cur->next = arg;
  }
  }
  if (param) error_tok(tok, "argumentos de menos");
  if (target && target->vslot && first && !(direct & 1) && target->method_cls) {
    /* virtual: (tmp = this, (*tmp->vptr[slot])(tmp, ...)) */
    Type* cls = class_root(target->method_cls);
    Node* self = head.next;
    Node* others = self->next;
    Obj* tmp = new_lvar("", self->ty);
    Node* keep;
    Node* arg0;
    self->next = NULL;
    keep = new_binary(ND_ASSIGN, new_var_node(tmp, tok), self, tok);
    arg0 = new_var_node(tmp, tok);
    add_type(arg0);
    arg0->next = others;
    n = new_unary(ND_FUNCALL, vtable_fn(new_var_node(tmp, tok), cls->vptr_off, target->vslot - 1, fty, tok), tok);
    n->func_ty = fty;
    n->ty = fty->base;
    n->args = arg0;
    if (is_struct(n->ty)) n->ret_buf = new_lvar("", n->ty);
    n = new_binary(ND_COMMA, keep, n, tok);
    add_type(n);
  } else {
    n = new_unary(ND_FUNCALL, fn, tok);
    n->func_ty = fty;
    n->ty = fty->base;
    n->args = head.next;
    if (is_struct(n->ty)) {
      n->ret_buf = new_lvar("", n->ty);
      n = temp_made(n, n->ret_buf, n->ty, tok);
    }
  }
  if (fty->base->kind == TY_PTR && fty->base->is_ref) {
    /* T& f(): a chamada vale o objeto apontado */
    n = new_unary(ND_DEREF, n, tok);
    add_type(n);
  }
  return n;
}

/* o nome depois de '.' ou '->': um nome comum, "operator ==" (vira o nome
 * da funcao do operador) ou "template nome" */
static Token* member_name(Token** rest, Token* t) {
  if (is_kw(t, k_template)) t = t->next;
  if (is_kw(t, k_operator)) {
    Type* cv;
    return operator_name(rest, t, &cv);
  }
  *rest = t->next;
  return t;
}

/* C++: T{a, b} e T x{a, b} chamam o construtor como T(a, b). Troca, na
 * propria lista de tokens, o '{' e o '}' que fecha por '(' e ')'. */
static Token* brace_undo[512][2];
static int brace_undo_n;

static void brace_to_paren(Token* lb) {
  Token* u;
  int d = 0;
  for (u = lb;; u = u->next) {
    if (u->kind == TK_EOF) error_tok(lb, "falta '}'");
    if (tok_punct(u, '{')) d++;
    else if (tok_punct(u, '}') && --d == 0) break;
  }
  lb->punct = '(';
  u->punct = ')';
  if (brace_undo_n < 512) {
    brace_undo[brace_undo_n][0] = lb;
    brace_undo[brace_undo_n][1] = u;
    brace_undo_n++;
  }
}

/* desfaz as trocas feitas desde mark: o corpo de um template e lido de novo
 * para outros tipos, e ai a mesma lista pode nao ser uma chamada */
static void braces_restore(int mark) {
  while (brace_undo_n > mark) {
    brace_undo_n--;
    brace_undo[brace_undo_n][0]->punct = '{';
    brace_undo[brace_undo_n][1]->punct = '}';
  }
}

/* Lista do construtor (": base{a}, campo{}, outro(1) {"): cada "nome{...}"
 * vira "nome(...)", para o '{' que sobra ser o do corpo. colon no ':'. */
static void fix_init_braces(Token* colon) {
  Token* t = colon->next;
  if (!opt_cpp) return;
  for (;;) {
    Token* prev = NULL;
    for (;; prev = t, t = t->next) {
      if (t->kind == TK_EOF || tok_punct(t, ';')) return;
      if (tok_punct(t, '(') || tok_punct(t, '{')) break;
      if (tok_punct(t, '<') && prev && prev->kind == TK_IDENT) {
        Token* e = skip_angle(t);
        for (; t->next != e; t = t->next) {}
      }
    }
    if (!prev) return;
    if (tok_punct(t, '{')) brace_to_paren(t);
    t = skip_balanced(t);
    if (tok_punct(t, P_ELLIPSIS)) t = t->next;
    if (!tok_punct(t, ',')) return;
    t = t->next;
  }
}

/* A classe e um agregado para o C++: nenhum construtor escrito pelo usuario
 * (os que o cc escreve por causa de valores iniciais ou de membros nao contam). */
static int class_aggregate(Type* cls) {
  cls = class_root(cls);
  return is_struct(cls) && !cls->user_ctor && !cls->has_vptr && !cls->parent;
}

/* Agregado{a, b} numa classe que tem construtor implicito: o objeto nasce
 * pelo construtor sem argumentos (valores iniciais dos campos, membros que
 * sao objetos) e depois cada campo citado recebe o seu valor, na ordem.
 * lb no '{'; var e o objeto. */
static Node* agg_class_init(Token** rest, Token* lb, Type* cls, Obj* var) {
  Token* tok = lb->next;
  Member* m = cls->members;
  Node* n = default_ctor_call(cls, addr_of_var(var, lb), lb);
  int first = 1;
  add_type(n);
  while (!tok_punct(tok, '}')) {
    Node* lhs;
    Node* r;
    Node* a;
    if (!first) tok = skip(tok, ',');
    first = 0;
    if (tok_punct(tok, '}')) break;
    while (m && !(mem_data(m) && m->name)) m = m->next;
    if (!m) error_tok(tok, "valores demais para '%s'", cls->tag_name ? cls->tag_name : "?");
    lhs = new_unary(ND_MEMBER, new_var_node(var, tok), tok);
    lhs->member = m;
    add_type(lhs);
    if (m->ty->kind == TY_ARRAY && !is_struct(m->ty->base) && m->ty->base->kind != TY_ARRAY && tok->kind != TK_STR) {
      /* campo que e um vetor de numeros: {a, b} proprio ou os valores soltos
       * na lista de fora (T x{a, b} com "char v[2]" dentro) */
      int inner = tok_punct(tok, '{');
      int i = 0;
      if (inner) tok = tok->next;
      while (i < m->ty->array_len && !tok_punct(tok, '}')) {
        Node* el;
        Node* v;
        if (i > 0) {
          if (!tok_punct(tok, ',')) break;
          tok = tok->next;
          if (tok_punct(tok, '}')) break;
        }
        el = new_unary(ND_DEREF, new_add(lhs, new_typed_num(i, ty_int, tok), tok), tok);
        add_type(el);
        v = assign(&tok, tok);
        a = new_binary(ND_ASSIGN, el, new_cast(v, m->ty->base), lb);
        add_type(a);
        n = new_binary(ND_COMMA, n, a, lb);
        add_type(n);
        i++;
      }
      if (inner) {
        if (tok_punct(tok, ',')) tok = tok->next;
        tok = skip(tok, '}');
      }
      m = m->next;
      continue;
    }
    if (tok_punct(tok, '{')) r = brace_value(&tok, tok, m->ty);
    else r = assign(&tok, tok);
    add_type(r);
    a = NULL;
    if (is_struct(m->ty) && have_ops) a = op_call("assign", lhs, r, lb);
    if (!a) a = new_binary(ND_ASSIGN, lhs, is_struct(m->ty) ? user_conv(r, m->ty, lb) : new_cast(user_conv(r, m->ty, lb), m->ty), lb);
    add_type(a);
    n = new_binary(ND_COMMA, n, a, lb);
    add_type(n);
    m = m->next;
  }
  *rest = tok->next;
  return n;
}

/* std::initializer_list<E>: devolve E; NULL se a classe nao e isso */
static Type* ilist_elem(Type* cls) {
  Type* r;
  TArg* a;
  if (!cls || !is_struct(cls)) return NULL;
  r = class_root(cls);
  if (!r->tmpl || strcmp(((Tmpl*)r->tmpl)->name, "initializer_list") != 0) return NULL;
  a = (TArg*)r->targs;
  return a ? a->ty : NULL;
}

/* a classe tem construtor que recebe uma initializer_list<E>? devolve o tipo da lista */
static Type* ilist_ctor_elem(Type* cls) {
  Obj* o;
  if (!cls || !is_struct(cls) || !class_root(cls)->is_class) return NULL;
  for (o = ctor_chain(cls); o; o = o->ovl_next) {
    Type* p = o->ty->params;
    if (p) p = p->next;   /* this */
    if (!p) continue;
    if (p->kind == TY_PTR && p->is_ref) {
      if (ilist_elem(p->base) && (!p->next || p->next->def_tok)) return class_root(p->base);
    } else if (ilist_elem(p) && (!p->next || p->next->def_tok)) {
      return class_root(p);
    }
  }
  return NULL;
}

/* {a, b, c} como std::initializer_list<E>: os valores vao para um vetor
 * escondido e o objeto guarda o comeco e a quantidade. lb no '{'. */
static Node* ilist_value(Token** rest, Token* lb, Type* ilt) {
  Type* el = ilist_elem(ilt);
  Token* u;
  Token* tok;
  int n = 0;
  int d = 0;
  int i;
  int some = 0;
  Obj* arr;
  Obj* tmp;
  Node* seq;
  Member* mb;
  Member* ms;
  ilt = class_root(ilt);
  want(ilt, lb);
  if (is_struct(el)) want(el, lb);
  if (el->size <= 0) error_tok(lb, "initializer_list de tipo incompleto");
  for (u = lb->next;; u = u->next) {
    if (u->kind == TK_EOF) error_tok(lb, "falta '}'");
    if (tok_punct(u, '(') || tok_punct(u, '{') || tok_punct(u, '[')) d++;
    else if (tok_punct(u, ')') || tok_punct(u, ']')) d--;
    else if (tok_punct(u, '}')) {
      if (d == 0) break;
      d--;
    } else if (d == 0 && tok_punct(u, ',')) {
      if (!tok_punct(u->next, '}')) n++;
      continue;
    }
    some = 1;
  }
  if (some) n++;
  arr = new_lvar("", array_of(el, n > 0 ? n : 1));
  tmp = new_lvar("", ilt);
  seq = new_node(ND_MEMZERO, lb);
  seq->var = tmp;
  tok = lb->next;
  for (i = 0; i < n; i++) {
    Node* dst = new_unary(ND_DEREF, new_add(new_var_node(arr, tok), new_typed_num(i, ty_int, tok), tok), tok);
    Node* v;
    Node* a;
    if (i) tok = skip(tok, ',');
    add_type(dst);
    if (tok_punct(tok, '{')) v = brace_value(&tok, tok, el);
    else v = assign(&tok, tok);
    add_type(v);
    if (is_struct(el) && el->is_class && (ctor_head(el) || copy_ctor_of(el))) {
      Node* raw[1];
      raw[0] = v;
      if (is_struct(v->ty) && derives_from(v->ty, el) == 1 && temp_moved(v))
        a = new_binary(ND_ASSIGN, dst, v, tok);
      else
        a = construct_from(el, new_unary(ND_ADDR, dst, tok), raw, 1, tok);
    } else {
      a = new_binary(ND_ASSIGN, dst, is_struct(el) ? v : new_cast(user_conv(v, el, tok), el), tok);
    }
    add_type(a);
    seq = new_binary(ND_COMMA, seq, a, tok);
  }
  consume(&tok, tok, ',');
  *rest = skip(tok, '}');
  mb = find_member_deep(ilt, named_tok(lb, intern("__begin_", 8)));
  ms = find_member_deep(ilt, named_tok(lb, intern("__size_", 7)));
  if (!mb || !ms) error_tok(lb, "initializer_list sem os campos esperados");
  {
    Node* fb = new_unary(ND_MEMBER, new_var_node(tmp, lb), lb);
    Node* fs = new_unary(ND_MEMBER, new_var_node(tmp, lb), lb);
    Node* a1;
    Node* a2;
    fb->member = mb;
    fs->member = ms;
    add_type(fb);
    add_type(fs);
    a1 = new_binary(ND_ASSIGN, fb, new_cast(new_var_node(arr, lb), mb->ty), lb);
    a2 = new_binary(ND_ASSIGN, fs, new_typed_num(n, ms->ty, lb), lb);
    add_type(a1);
    add_type(a2);
    seq = new_binary(ND_COMMA, seq, a1, lb);
    seq = new_binary(ND_COMMA, seq, a2, lb);
  }
  seq = new_binary(ND_COMMA, seq, new_var_node(tmp, lb), lb);
  add_type(seq);
  return seq;
}

/* {a, b} onde se espera um valor do tipo ty (return {..}; f({..})): um
 * objeto temporario construido com esses valores. lb no '{'. */
static Node* brace_value(Token** rest, Token* lb, Type* ty) {
  Type* cls = is_struct(ty) ? class_root(ty) : ty;
  Obj* tmp;
  Node* mk;
  Node* n;
  if (is_struct(cls)) want(cls, lb);
  if (cls->size < 0) error_tok(lb, "tipo incompleto");
  if (ilist_elem(cls)) return ilist_value(rest, lb, cls);   /* a propria lista */
  if (is_struct(cls) && !tok_punct(lb->next, '}') && ilist_ctor_elem(cls)) {
    /* Classe{a, b, c} com construtor de lista (vector, map...): a lista inteira e um argumento so */
    Node* raw[1];
    Node* mk2;
    Node* n2;
    raw[0] = ilist_value(rest, lb, ilist_ctor_elem(cls));
    tmp = new_lvar("", cls);
    mk2 = construct_from(cls, addr_of_var(tmp, lb), raw, 1, lb);
    n2 = new_binary(ND_COMMA, mk2, new_var_node(tmp, lb), lb);
    add_type(n2);
    return temp_made(n2, tmp, cls, lb);
  }
  tmp = new_lvar("", cls);
  if (is_struct(cls) && cls->is_class && ctor_head(cls) && class_aggregate(cls) && !tok_punct(lb->next, '}') &&
      has_default_ctor(cls)) {
    mk = agg_class_init(rest, lb, cls, tmp);
  } else if (is_struct(cls) && cls->is_class && ctor_head(cls)) {
    Token* t2;
    brace_to_paren(lb);
    mk = ctor_args_call(&t2, lb->next, cls, addr_of_var(tmp, lb), lb);
    lb->punct = '{';   /* a lista pode ser lida de novo (corpo de template) */
    {
      Token* u;
      for (u = lb; u->next != t2; u = u->next) {}
      u->punct = '}';
    }
    *rest = t2;
  } else {
    mk = lvar_initializer(rest, lb, tmp);
  }
  n = new_binary(ND_COMMA, mk, new_var_node(tmp, lb), lb);
  add_type(n);
  return is_struct(cls) ? temp_made(n, tmp, cls, lb) : n;
}

/* argumento escrito como {a, b}: so se sabe o tipo quando a funcao e escolhida */
static int is_brace_arg(Node* n) { return n && n->kind == ND_NULL_EXPR && n->label_id == -77; }

/* depois de um nome de tipo: "{...}" que vale como "(...)" */
static void brace_init_fix(Token* lb, Type* ty) {
  if (!opt_cpp || !tok_punct(lb, '{') || !ty) return;
  if (is_struct(ty) && !(class_root(ty)->is_class && ctor_head(ty)) && !tok_punct(lb->next, '}')) return;   /* agregado */
  if (is_struct(ty) && class_aggregate(ty) && !tok_punct(lb->next, '}')) return;   /* agregado com construtor implicito */
  if (is_struct(ty) && !tok_punct(lb->next, '}') && ilist_ctor_elem(ty)) return;   /* construtor de lista */
  if (ty->kind == TY_ARRAY || ty->kind == TY_FUNC || ty->kind == TY_VOID) return;
  brace_to_paren(lb);
}

/* obj.metodo(args) / obj.metodo<T>(args) quando a classe tem um template de
 * metodo com esse nome: o metodo comum de mesmo nome concorre. tok esta
 * depois do nome. Devolve NULL se nao e o caso. */
static Node* tmpl_method_call(Token** rest, Token* tok, Node* obj, Token* nm) {
  Type* ot;
  Tmpl* mt;
  Member* pm;
  Obj* plain = NULL;
  Node* ref;
  Node* self = NULL;
  if (nm->kind != TK_IDENT || nm->next != tok || !(tok_punct(tok, '(') || tok_punct(tok, '<'))) return NULL;
  add_type(obj);
  ot = obj->ty;
  if (!ot || !is_struct(ot)) return NULL;
  mt = class_tmpl(ot, nm->name);
  if (!mt || mt->is_class || mt->is_ctor || mt->is_var) return NULL;
  pm = find_member_deep(ot, nm);
  if (pm && !pm->is_method) return NULL;
  if (pm) plain = find_global(pm->mangle);
  ref = tmpl_fn_ref(&tok, nm, mt, plain);
  if (!mt->is_static_fn) {
    self = addr_of_value(obj, nm);
    add_type(self);
    /* o template e de uma base: o this vai convertido para ela -- menos quando
     * o metodo comum de mesmo nome e de outra classe (a derivada redefiniu):
     * ai cada candidato converte o this que recebe */
    if (mt->owner && class_root(mt->owner) != class_root(ot) &&
        !(plain && plain->method_cls && class_root(plain->method_cls) != class_root(mt->owner)))
      self = new_cast(adjust_base(self, ot, mt->owner, nm), pointer_to(mt->owner));
  }
  return funcall(rest, tok->next, ref, self);
}

static Node* postfix(Token** rest, Token* tok) {
  Node* n = primary(&tok, tok);
  for (;;) {
    if (have_ops && tok_punct(tok, '(') && !(n->kind == ND_MEMBER && n->member && n->member->is_method)) {
      add_type(n);
      if (is_struct(n->ty)) {
        /* objeto(args): operator() */
        Member* m = find_member_deep(n->ty, named_tok(tok, op_fn_name("call")));
        Obj* fn = m && m->is_method ? find_global(m->mangle) : NULL;
        Tmpl* ct = have_tmpl ? class_tmpl(n->ty, op_fn_name("call")) : NULL;
        if (ct && !ct->is_class) {
          /* operator() que e template de metodo (o comum, se houver, concorre) */
          Token* nm = named_tok(tok, op_fn_name("call"));
          Token* t2;
          Node* ref;
          nm->next = tok;
          ref = tmpl_fn_ref(&t2, nm, ct, fn);
          n = funcall(&tok, tok->next, ref, addr_of_value(n, tok));
          continue;
        }
        if (!fn) error_tok(tok, "a classe nao tem operator()");
        n = funcall(&tok, tok->next, new_var_node(fn, tok), addr_of_value(n, tok));
        continue;
      }
    }
    if (tok_punct(tok, '(')) {
      if (n->kind == ND_MEMBER && n->member && n->member->is_method) {
        Obj* fn = find_global(n->member->mangle);
        if (!fn) error_tok(n->tok, "metodo '%s' nao declarado", n->member->mangle);
        if (n->member->is_static) n = funcall(&tok, tok->next, new_var_node(fn, n->tok), NULL);
        else n = funcall(&tok, tok->next, new_var_node(fn, n->tok), addr_of_value(n->lhs, n->tok));
      } else {
        n = funcall(&tok, tok->next, n, NULL);
      }
      continue;
    }
    if (tok_punct(tok, '[')) {
      Token* start = tok;
      Node* idx = expr(&tok, tok->next);
      tok = skip(tok, ']');
      if (have_ops) {
        Node* o = op_call("index", n, idx, start);
        if (o) {
          n = o;
          continue;
        }
      }
      n = new_unary(ND_DEREF, new_add(n, idx, start), start);
      continue;
    }
    if (opt_cpp && (tok_punct(tok, '.') || tok_punct(tok, P_ARROW)) && tok_punct(tok->next, '*')) {
      /* obj.*p e ptr->*p: o campo que o ponteiro para membro indica */
      Token* at = tok;
      Node* base;
      Node* mp;
      Node* ad;
      add_type(n);
      base = tok_punct(tok, '.') ? new_unary(ND_ADDR, n, at) : n;
      mp = cast(&tok, tok->next->next);
      add_type(mp);
      if (!mp->ty->mp_cls) error_tok(at, "depois de .* ou ->* esperava um ponteiro para membro");
      ad = new_binary(ND_ADD, new_cast(base, ty_long),
                      new_binary(ND_SUB, new_cast(mp, ty_long), new_typed_num(1, ty_long, at), at), at);
      add_type(ad);
      n = new_unary(ND_DEREF, new_cast(ad, pointer_to(mp->ty->mp_ty)), at);
      add_type(n);
      continue;
    }
    if (opt_cpp && (tok_punct(tok, '.') || tok_punct(tok, P_ARROW)) && tok_punct(tok->next, '~')) {
      /* p->~T() / x.~T() com T que nao e classe (int, ponteiro): nao faz nada */
      Type* ot;
      add_type(n);
      ot = n->ty;
      if (tok_punct(tok, P_ARROW) && ot && (ot->kind == TY_PTR || ot->kind == TY_ARRAY)) ot = ot->base;
      if (ot && is_struct(ot)) {
        /* p->~T() / x.~T() numa classe: chama o destrutor, se tiver */
        Token* u = tok->next->next;
        Token* at = tok;
        Member* dm = find_dtor_up(ot);
        Node* self = tok_punct(tok, P_ARROW) ? n : addr_of_value(n, tok);
        while (u->kind != TK_EOF && !tok_punct(u, '(') && !tok_punct(u, ';')) u = u->next;
        if (!tok_punct(u, '(') || !tok_punct(u->next, ')')) error_tok(tok, "esperava ~Tipo()");
        tok = u->next->next;
        n = dm ? call_mangle(dm->mangle, new_cast(self, pointer_to(class_root(dm->owner ? dm->owner : ot))), at)
               : new_cast(self, ty_void);
        add_type(n);
        continue;
      }
      if (ot && !is_struct(ot)) {
        Token* u = tok->next->next;
        while (u->kind != TK_EOF && !tok_punct(u, '(') && !tok_punct(u, ';')) u = u->next;
        if (!tok_punct(u, '(') || !tok_punct(u->next, ')')) error_tok(tok, "esperava ~Tipo()");
        tok = u->next->next;
        n = new_cast(n, ty_void);
        continue;
      }
    }
    if (tok_punct(tok, '.')) {
      Token* nm = member_name(&tok, tok->next);
      Node* tc = have_tmpl ? tmpl_method_call(&tok, tok, n, nm) : NULL;
      if (tc) {
        n = tc;
        continue;
      }
      n = struct_ref(n, nm);
      continue;
    }
    if (tok_punct(tok, P_ARROW)) {
      if (have_ops) {
        Node* o = op_call("arrow", n, NULL, tok);   /* operator->: devolve o ponteiro */
        if (o) n = o;
      }
      n = new_unary(ND_DEREF, n, tok);
      {
        Token* nm = member_name(&tok, tok->next);
        Node* tc = have_tmpl ? tmpl_method_call(&tok, tok, n, nm) : NULL;
        if (tc) {
          n = tc;
          continue;
        }
        n = struct_ref(n, nm);
      }
      continue;
    }
    if (have_ops && (tok_punct(tok, P_INC) || tok_punct(tok, P_DEC))) {
      /* x++ num objeto: operator++(int), com um 0 de enfeite */
      Node* o = op_call(op_suffix(tok->punct), n, new_typed_num(0, ty_int, tok), tok);
      if (o) {
        n = o;
        tok = tok->next;
        continue;
      }
    }
    if (tok_punct(tok, P_INC)) {
      n = new_post(n, 1, tok);
      tok = tok->next;
      continue;
    }
    if (tok_punct(tok, P_DEC)) {
      n = new_post(n, -1, tok);
      tok = tok->next;
      continue;
    }
    if (n->kind == ND_MEMBER && n->member && n->member->is_method)
      error_tok(n->tok, "metodo precisa ser chamado");
    *rest = tok;
    return n;
  }
}

/* ---- builtins do gcc (so -m64): o gen64.c gera cada um inline ---- */
static const char* builtin_names[] = {
  "__atomic_load_n", "__atomic_store_n", "__atomic_exchange_n", "__atomic_compare_exchange_n",
  "__atomic_fetch_add", "__atomic_fetch_sub", "__atomic_fetch_or", "__atomic_fetch_and",
  "__atomic_add_fetch", "__atomic_sub_fetch", "__atomic_or_fetch", "__atomic_and_fetch",
  "__atomic_thread_fence", "__atomic_signal_fence", "__sync_synchronize",
  "__sync_lock_test_and_set", "__sync_lock_release", "__sync_fetch_and_add",
  "__sync_fetch_and_sub", "__sync_add_and_fetch", "__sync_sub_and_fetch",
  "__sync_val_compare_and_swap", "__sync_bool_compare_and_swap",
  "__builtin_ia32_pause", "__builtin_return_address", "__builtin_frame_address",
  "__builtin_clz", "__builtin_clzl", "__builtin_clzll", "__builtin_ctz", "__builtin_ctzl",
  "__builtin_ctzll", "__builtin_expect", "__builtin_unreachable", "__builtin_trap",
  "__builtin_offsetof", 0};

static int is_builtin(char* name) {
  int i;
  if (name[0] != '_' || name[1] != '_') return 0;
  for (i = 0; builtin_names[i]; i++)
    if (!strcmp(name, builtin_names[i])) return 1;
  return 0;
}

static int name_has(const char* s, const char* part) { return strstr(s, part) != NULL; }

/* __builtin_offsetof(tipo, a.b[3].c) */
static Node* builtin_offsetof(Token** rest, Token* tok) {
  Token* start = tok;
  Type* ty;
  long long off = 0;
  tok = skip(tok->next, '(');
  ty = type_name(&tok, tok);
  tok = skip(tok, ',');
  for (;;) {
    Member* m;
    char* name;
    if (tok->kind != TK_IDENT) error_tok(tok, "esperava o nome do campo");
    if (!is_struct(ty)) error_tok(tok, "offsetof em algo que nao e struct");
    name = tok->name;
    for (m = ty->members; m; m = m->next)
      if (mem_data(m) && m->name && m->name->name == name) break;
    if (!m) error_tok(tok, "o campo '%s' nao existe", name);
    off += m->offset;
    ty = m->ty;
    tok = tok->next;
    while (tok_punct(tok, '[')) {
      Node* e = expr(&tok, tok->next);
      if (ty->kind != TY_ARRAY) error_tok(tok, "[] em algo que nao e array");
      off += eval(e) * ty->base->size;
      ty = ty->base;
      tok = skip(tok, ']');
    }
    if (!tok_punct(tok, '.')) break;
    tok = tok->next;
  }
  *rest = skip(tok, ')');
  return new_typed_num(off, ty_size_t, start);
}

static Node* builtin_call(Token** rest, Token* tok) {
  Node* n;
  Node head;
  Node* cur = &head;
  char* name = tok->name;
  Node* a;
  if (!strcmp(name, "__builtin_offsetof")) return builtin_offsetof(rest, tok);
  n = new_node(ND_BUILTIN, tok);
  n->label = name;
  head.next = NULL;
  tok = skip(tok->next, '(');
  while (!tok_punct(tok, ')')) {
    Node* x;
    if (cur != &head) tok = skip(tok, ',');
    x = assign(&tok, tok);
    add_type(x);
    cur = cur->next = x;
  }
  *rest = skip(tok, ')');
  n->args = head.next;
  a = n->args;
  if (name_has(name, "__atomic_") || name_has(name, "__sync_")) {
    Type* base;
    Node* x;
    Node* prev;
    if (name_has(name, "fence") || name_has(name, "synchronize")) {
      n->ty = ty_void;
      return n;
    }
    if (!a || !a->ty->base) error_tok(n->tok, "'%s' precisa de um ponteiro", name);
    base = a->ty->base;
    if (!is_integer(base) && base->kind != TY_PTR)
      error_tok(n->tok, "'%s' so com inteiro ou ponteiro", name);
    /* os valores (nao as ordens de memoria) viram o tipo apontado */
    prev = a;
    for (x = a->next; x; x = x->next) {
      int is_val;
      if (name_has(name, "compare_exchange_n"))
        is_val = (x == a->next->next); /* (p, esperado*, desejado, ...) */
      else if (name_has(name, "val_compare") || name_has(name, "bool_compare"))
        is_val = 1;
      else
        is_val = (x == a->next) && !name_has(name, "load_n");
      if (is_val) {
        Node* c = new_cast(x, base);
        add_type(c);
        c->next = x->next;
        prev->next = c;
        x = c;
      }
      prev = x;
    }
    if (name_has(name, "store_n") || name_has(name, "lock_release")) n->ty = ty_void;
    else if (name_has(name, "compare_exchange_n") || name_has(name, "bool_compare")) n->ty = ty_int;
    else n->ty = base;
    return n;
  }
  if (name_has(name, "return_address") || name_has(name, "frame_address")) {
    n->ty = pointer_to(ty_void);
    if (!a || !is_const_expr(a)) error_tok(n->tok, "'%s' precisa de uma constante", name);
    n->val = eval(a);
    return n;
  }
  if (name_has(name, "clz") || name_has(name, "ctz")) {
    Type* t = (name[strlen(name) - 1] == 'l') ? ty_ulong : ty_uint;
    if (!a) error_tok(n->tok, "'%s' precisa de um argumento", name);
    n->args = new_cast(a, t);
    add_type(n->args);
    n->ty = ty_int;
    return n;
  }
  if (!strcmp(name, "__builtin_expect")) {
    if (!a) error_tok(n->tok, "__builtin_expect sem argumento");
    a->next = NULL;
    return a;
  }
  n->ty = ty_void; /* pause, unreachable, trap */
  return n;
}

static Node* primary(Token** rest, Token* tok) {
  /* ::nome -- o nome global; aqui a procura ja comeca por ele */
  if (opt_cpp && tok_punct(tok, P_SCOPE) && tok->next->kind == TK_IDENT) {
    glob_tok = tok->next;
    return primary(rest, tok->next);
  }
  if (opt_cpp && have_tmpl && tok_punct(tok, '(')) {
    Node* f = fold_expr(rest, tok);
    if (f) return f;
  }
  if (tok_punct(tok, '(')) {
    Node* n;
    int save_gt = no_gt;
    if (tok_punct(tok->next, '{')) error_tok(tok, "expressao-comando ({...}) nao e suportada");
    no_gt = 0;   /* entre parenteses o '>' volta a comparar */
    n = expr(&tok, tok->next);
    no_gt = save_gt;
    *rest = skip(tok, ')');
    return n;
  }
  if (tok->kind == TK_NUM) {
    Node* n;
    if (!tok->ty) convert_number(tok);
    n = new_typed_num(tok->ival, tok->ty, tok);
    n->fval = tok->fval;
    *rest = tok->next;
    return n;
  }
  if (tok->kind == TK_CHAR) {
    *rest = tok->next;
    /* em C++ 'a' e um char (em C e int); L'a' continua inteiro */
    if (opt_cpp && tok->loc[0] == '\'') return new_typed_num(tok->ival, ty_char, tok);
    if (opt_cpp && tok->loc[0] == 'L') return new_typed_num(tok->ival, ty_wchar, tok);
    return new_typed_num(tok->ival, ty_int, tok);
  }
  if (tok->kind == TK_STR) {
    Buf b;
    Token* t;
    Obj* v;
    memset(&b, 0, sizeof(b));
    if (tok->ival) {
      /* L"...": array de wchar_t */
      int w = (int)tok->ival;
      int i;
      for (t = tok; t->kind == TK_STR; t = t->next) {
        if (t->ival != w) error_tok(t, "string larga junto de string comum");
        buf_add(&b, t->str, t->slen - w);
      }
      for (i = 0; i < w; i++) buf_byte(&b, 0);
      v = new_anon_gvar(array_of(w == 2 ? ty_ushort : ty_int, b.len / w));
      if (opt_cpp) {
        /* em C++ o texto e um array de const wchar_t (um tipo proprio) */
        Type* wc = copy_type(ty_wchar);
        wc->is_const = 1;
        v->ty = array_of(wc, b.len / w);
      }
      v->init_data = b.p;
      v->is_string = 1;
      *rest = t;
      return new_var_node(v, tok);
    }
    for (t = tok; t->kind == TK_STR; t = t->next) buf_add(&b, t->str, t->slen - 1);
    buf_byte(&b, 0);
    v = new_string_literal(b.p, b.len);
    if (opt_cpp) {
      /* em C++ o texto e um array de const char */
      Type* cc = copy_type(ty_char);
      cc->is_const = 1;
      v->ty = array_of(cc, b.len);
    }
    *rest = t;
    return new_var_node(v, tok);
  }
  if (opt_lp64 && tok->kind == TK_IDENT && tok_is(tok, "__builtin_va_arg")) {
    /* va_arg(ap, T) da ABI SysV: o stdarg.h traz __va_arg_gp/_fp/_mem, que
     * devolvem o endereco do proximo argumento; aqui so se escolhe qual. */
    Node* ap;
    Node* call;
    Type* ty;
    const char* h;
    tok = skip(tok->next, '(');
    ap = assign(&tok, tok);
    tok = skip(tok, ',');
    ty = type_name(&tok, tok);
    *rest = skip(tok, ')');
    if (is_flonum(ty)) h = "__va_arg_fp";
    else if (is_struct(ty) && ty->size > 16) h = "__va_arg_mem";
    else h = "__va_arg_gp";
    add_type(ap);
    ap = new_cast(ap, pointer_to(ty_void));
    ap->next = NULL;
    call = call_mangle((char*)h, ap, tok);
    {
      Node* sz = new_typed_num(ty->size, ty_int, tok);
      add_type(sz);
      call->args->next = sz;
    }
    return new_unary(ND_DEREF, new_cast(call, pointer_to(ty)), tok);
  }
  if (is_kw(tok, k_func) && cur_fn) {
    Obj* v = new_string_literal(cur_fn->name, (int)strlen(cur_fn->name) + 1);
    *rest = tok->next;
    return new_var_node(v, tok);
  }
  if (opt_cpp && tok->kind == TK_IDENT && tok_punct(tok->next, '(') && tok_punct(tok->next->next, ')') &&
      tok_is(tok, "__builtin_is_constant_evaluated")) {
    *rest = tok->next->next->next;   /* o cc nao avalia funcao em tempo de compilacao */
    return new_typed_num(0, ty_bool, tok);
  }
  if (opt_cpp && tok->kind == TK_IDENT && tok_punct(tok->next, '(') && is_type_builtin(tok))
    return type_builtin(rest, tok);
  if (is_kw(tok, k_operator)) {
    /* operator==(x) chamado pelo nome: e a funcao (ou o metodo, dentro da classe) do operador */
    Type* cv;
    Token* after;
    Token* nm = operator_name(&after, tok, &cv);
    nm->next = after;
    return primary(rest, nm);
  }
  if (is_kw(tok, k_nullptr)) {
    *rest = tok->next;
    return new_typed_num(0, opt_cpp ? ty_nullptr : pointer_to(ty_void), tok);
  }
  if (is_kw(tok, k_this)) {
    Obj* p;
    if (cur_fn) {
      for (p = cur_fn->params; p; p = p->next)
        if (p->name == k_this) {
          *rest = tok->next;
          return new_var_node(p, tok);
        }
    }
    error_tok(tok, "'this' fora de um metodo");
  }
  if (tok->kind == TK_IDENT && !is_keyword(tok) && tok_punct(tok->next, P_SCOPE) && namespaces) {
    char* ns = NULL;
    Token* name = skip_ns_qual(tok, &ns);
    if (ns) {
      Obj* g;
      if (name->kind != TK_IDENT || is_keyword(name)) error_tok(name, "esperava um nome");
      g = find_global(join_name(ns, name->name));
      /* funcao comum com templates do mesmo nome (std::swap): quem escolhe e a chamada */
      if (g && g->is_function && have_tmpl && (tok_punct(name->next, '(') || tok_punct(name->next, '<')) &&
          find_tmpl_tok(name, 0))
        g = NULL;
      if (g) {
        *rest = name->next;
        return new_var_node(g, name);
      }
      /* tipos, templates, enums e o que veio de extern "C" nao levam o namespace */
      return primary(rest, name);
    } else if (name != tok) {
      return primary(rest, name);   /* so namespaces inline na frente */
    }
  }
  if (tok->kind == TK_IDENT && !is_keyword(tok) && tok_punct(tok->next, P_SCOPE) &&
      tok->next->next->kind == TK_IDENT) {
    /* Enum::NOME */
    Type* et = find_typedef(tok);
    if (!et) et = find_tag(tok);
    if (et && et->evals) {
      Token* name = tok->next->next;
      EnumVal* ev;
      for (ev = et->evals; ev; ev = ev->next)
        if (ev->name == name->name) {
          *rest = name->next;
          return new_typed_num(ev->val, et->kind == TY_ENUM || is_struct(et) ? ty_int : et, name);
        }
      /* numa classe pode ser outro membro: os casos seguintes resolvem */
      if (!is_struct(et)) error_tok(name, "'%s' nao e um valor de '%s'", name->name, tok->name);
    }
  }
  if (opt_cpp && tok->kind == TK_IDENT && (tok_is(tok, "true") || tok_is(tok, "false")) && !find_var(tok)) {
    *rest = tok->next;
    return new_typed_num(tok_is(tok, "true"), ty_bool, tok);
  }
  if (!opt_c_only && tok->kind == TK_IDENT && tok_punct(tok->next, '<') &&
      (tok_is(tok, "static_cast") || tok_is(tok, "reinterpret_cast") || tok_is(tok, "const_cast") ||
       tok_is(tok, "dynamic_cast"))) {   /* dynamic_cast: sem conferir o tipo em execucao, por enquanto */
    /* cast nomeado: aqui os tres fazem o mesmo que (T)valor */
    Token* start = tok;
    Type* ty = type_name(&tok, tok->next->next);
    Node* e;
    tok = skip(tok, '>');
    tok = skip(tok, '(');
    e = expr(&tok, tok);
    *rest = skip(tok, ')');
    add_type(e);
    if (ty->kind == TY_PTR && ty->is_ref) return ref_cast(e, ty, start);
    if (is_struct(ty)) error_tok(start, "cast para classe nao e suportado");
    if (ty->kind == TY_PTR && e->ty->kind == TY_PTR && is_struct(ty->base) && is_struct(e->ty->base))
      e = adjust_base(e, e->ty->base, ty->base, start);   /* static_cast<Base*>(derivada) */
    e = new_cast(e, ty);
    e->tok = start;
    return e;
  }
  if (have_tmpl && tok->kind == TK_IDENT && tok_punct(tok->next, '<') && find_tmpl_tok(tok, 1)) {
    /* Classe<args>(...) temporario, ou Classe<args>::membro static */
    Token* at = tok;
    Type* cls = tmpl_type(&tok, tok);
    cls = scope_suffix(&tok, tok, cls);   /* ...::Tipo::Tipo antes do membro */
    brace_init_fix(tok, cls);
    if (tok_punct(tok, '(')) return temp_object(rest, tok, cls, at);
    if (tok_punct(tok, P_SCOPE) && is_kw(tok->next, k_template)) {
      /* X<T>::template f<U>(): um "::" de mentira que aponta direto para o nome */
      Token* t2 = (Token*)xalloc((int)sizeof(Token));
      *t2 = *tok;
      t2->next = tok->next->next;
      tok = t2;
    }
    if (tok_punct(tok, P_SCOPE) && tok->next->kind == TK_IDENT) {
      Member* m = find_member_deep(cls, tok->next);
      Obj* g = m && m->is_static ? find_global(m->mangle) : NULL;
      Type* c;
      Tmpl* ft = m ? NULL : class_tmpl(cls, tok->next->name);
      if (ft && !ft->is_class) return tmpl_fn_ref(rest, tok->next, ft, NULL);
      for (c = class_root(cls); c && !g; c = c->parent ? class_root(c->parent) : NULL) {
        EnumVal* ev;   /* constante de um enum da classe (ou de uma base) */
        for (ev = c->evals; ev; ev = ev->next)
          if (ev->name == tok->next->name) {
            *rest = tok->next->next;
            return new_typed_num(ev->val, ty_int, tok->next);
          }
      }
      if (!g && m && !m->is_static && cur_class && cur_fn && this_param_of(cur_fn) && derives_from(cur_class, cls)) {
        /* Base<T>::campo e Base<T>::metodo(...) dentro de um metodo da derivada: o da base, em this */
        Type* bc = class_root(cls);
        Node* self = new_cast(adjust_base(new_var_node(this_param_of(cur_fn), tok), cur_class, bc, tok), pointer_to(bc));
        *rest = tok->next->next;
        if (m->is_method) call_direct = 1;
        return struct_ref(new_unary(ND_DEREF, self, tok), tok->next);
      }
      if (!g) error_tok(tok->next, "'%s' nao e um membro static", tok->next->name);
      *rest = tok->next->next;
      return new_var_node(g, tok->next);
    }
    error_tok(at, "esperava '(' ou '::' depois de %s<...>", at->name);
  }
  if (have_tmpl && tok->kind == TK_IDENT && tok_punct(tok->next, '<') && find_tmpl_tok(tok, 0) &&
      find_tmpl_tok(tok, 0)->is_var) {
    return tmpl_var_value(rest, tok);
  }
  if (have_tmpl && tok->kind == TK_IDENT && !is_keyword(tok) && (tok_punct(tok->next, '(') || tok_punct(tok->next, '<')) &&
      cur_class && cur_fn && this_param_of(cur_fn) && !(tok == qual_tok && qual_ns) && tok != glob_tok && !find_tmpl_tok(tok, 0)) {
    /* metodo-template herdado de uma base, chamado sem "this->" */
    Tmpl* ct = class_tmpl(cur_class, tok->name);
    VarScope* lv = find_var(tok);
    if (ct && !ct->is_class && !ct->is_ctor && !ct->is_var && !(lv && lv->var && lv->var->is_local)) {
      Member* mm = find_member_deep(cur_class, tok);
      if (!mm || mm->is_method) return tmpl_fn_ref(rest, tok, ct, mm ? find_global(mm->mangle) : NULL);
    }
  }
  if (have_tmpl && tok->kind == TK_IDENT && (tok_punct(tok->next, '(') || tok_punct(tok->next, '<')) &&
      find_tmpl_tok(tok, 0) && !find_tmpl_tok(tok, 0)->is_ctor) {   /* Classe(args) com construtor-template e um objeto: mais abaixo */
    /* nome de template de funcao: quem resolve e a chamada, pelos argumentos */
    VarScope* sc = find_var(tok);
    /* dentro de um metodo, o membro de mesmo nome vem antes do template solto */
    Member* mm = cur_class && !(tok == qual_tok && qual_ns) && tok != glob_tok ? find_member_deep(cur_class, tok) : NULL;   /* std::nome nao e o membro */
    int member = mm && cur_fn && this_param_of(cur_fn) && !(mm->is_method && mm->is_static) &&
                 !brought_by_using(tok->name);
    Tmpl* ftm = find_tmpl_tok(tok, 0);
    if (member && mm->is_method && ftm->owner && !ftm->is_ctor && !ftm->is_static_fn &&
        derives_from(cur_class, ftm->owner)) {
      /* metodo-template da propria classe, chamado sem "this->": o metodo
       * comum de mesmo nome concorre; o this entra na hora da chamada */
      return tmpl_fn_ref(rest, tok, ftm, find_global(mm->mangle));
    }
    if (!member && (!sc || !sc->var || (sc->var->is_function && !sc->var->is_local))) {
      /* a funcao comum de mesmo nome (global, ou static da classe) concorre com os templates */
      Obj* plain = sc ? sc->var : NULL;
      if (!plain) {
        /* a funcao comum pode estar no namespace corrente (ou num trazido por using) */
        NsName* u;
        if (tok == qual_tok && qual_ns) plain = find_global(join_name(qual_ns, tok->name));
        else if (ns_name) plain = find_global(join_name(ns_name, tok->name));
        for (u = used_ns; u && !plain; u = u->next) plain = find_global(join_name(u->name, tok->name));
        if (plain && !plain->is_function) plain = NULL;
      }
      if (mm && mm->is_method && mm->is_static) plain = find_global(mm->mangle);
      return tmpl_fn_ref(rest, tok, find_tmpl_tok(tok, 0), plain);
    }
  }
  if (opt_cpp && tok->kind == TK_IDENT && tok_is(tok, "__builtin_member") && tok_punct(tok->next, '(')) {
    /* uso interno (auto [a, b] = x): o i-esimo campo de dados do objeto */
    Token* t2;
    Node* obj = assign(&t2, tok->next->next);
    int idx;
    Member* m;
    Node* r;
    t2 = skip(t2, ',');
    idx = (int)eval(conditional(&t2, t2));
    add_type(obj);
    want(obj->ty, tok);
    if (!is_struct(obj->ty)) error_tok(tok, "auto [a, b] precisa de uma classe ou struct");
    for (m = class_root(obj->ty)->members; m; m = m->next) {
      if (!mem_data(m) || !m->name) continue;
      if (idx-- == 0) break;
    }
    if (!m) error_tok(tok, "auto [a, b]: nomes demais para os campos da classe");
    *rest = skip(t2, ')');
    r = new_unary(ND_MEMBER, obj, tok);
    r->member = m;
    add_type(r);
    if (m->ty->kind == TY_PTR && m->ty->is_ref) {
      r = new_unary(ND_DEREF, r, tok);
      add_type(r);
    }
    return r;
  }
  if (opt_cpp && tok_punct(tok, '[') && cur_fn) return lambda_expr(rest, tok);
  if (opt_cpp && !cur_fn && tok->kind == TK_IDENT && !is_keyword(tok) &&
      (tok_punct(tok->next, '(') || tok_punct(tok->next, '{')) && find_typedef(tok) && is_struct(find_typedef(tok))) {
    /* Tipo() / Tipo{} fora de funcao (dentro de um decltype): so o tipo interessa */
    Node* tn = new_node(ND_NULL_EXPR, tok);
    tn->ty = find_typedef(tok);
    *rest = tok_punct(tok->next, '(') ? skip_balanced(tok->next) : skip_braces(tok->next);
    return tn;
  }
  if (opt_cpp && tok->kind == TK_IDENT && tok_is(tok, "typename")) {
    /* typename X<T>::tipo(args): um valor desse tipo */
    Token* at = tok;
    Token* lp;
    Type* ty = declspec(&lp, tok, NULL);
    if ((ty->tparam || (is_struct(ty) && has_ph(ty)) || ph_mode) && (tok_punct(lp, '(') || tok_punct(lp, '{'))) {
      /* num molde: o valor ainda nao existe */
      Node* tn = new_typed_num(PH_DEP_VAL, ty_int, at);
      ph_dep = 1;
      *rest = tok_punct(lp, '(') ? skip_balanced(lp) : skip_braces(lp);
      return tn;
    }
    brace_init_fix(lp, ty);
    if (!tok_punct(lp, '(')) error_tok(at, "esperava '(' depois do tipo");
    if (is_struct(ty)) return temp_object(rest, lp, ty, at);
    if (tok_punct(lp->next, ')')) {
      *rest = lp->next->next;
      return new_cast(new_typed_num(0, ty_int, at), ty);
    } else {
      Node* e = expr(&lp, lp->next);
      *rest = skip(lp, ')');
      return new_cast(e, ty);
    }
  }
  if (opt_cpp && tok->kind == TK_IDENT && tok_punct(tok->next, '{') && !is_keyword(tok) && find_typedef(tok) &&
      (cur_fn || !is_struct(find_typedef(tok))))
    brace_init_fix(tok->next, find_typedef(tok));   /* Tipo{...} */
  if (opt_cpp && tok->kind == TK_IDENT && tok_punct(tok->next, '{') && cur_fn && !is_keyword(tok) && find_typedef(tok) &&
      is_struct(find_typedef(tok)))
    return brace_value(rest, tok->next, find_typedef(tok));   /* Agregado{a, b}: valores campo a campo */
  if (opt_cpp && tok->kind == TK_IDENT && tok_punct(tok->next, '{') && cur_fn && is_keyword(tok) &&
      (tok->name == k_int || tok->name == k_char || tok->name == k_bool2 || tok->name == k_long ||
       tok->name == k_short || tok->name == k_unsigned || tok->name == k_float || tok->name == k_double))
    brace_to_paren(tok->next);   /* int{}, bool{x} */
  if (opt_cpp && tok->kind == TK_IDENT && tok_punct(tok->next, '(') && cur_fn && find_typedef(tok) &&
      is_struct(find_typedef(tok))) {
    /* Classe(args): objeto temporario, que vive ate o fim da funcao */
    Type* cls = find_typedef(tok);
    Obj* tmp = new_lvar("", cls);
    Obj* ctor = cls->is_class ? ctor_head(cls) : NULL;
    Node* mk;
    Node* n;
    want(cls, tok);
    if (cls->size < 0) error_tok(tok, "tipo incompleto");
    if (ctor || !tok_punct(tok->next->next, ')')) {
      mk = ctor_args_call(&tok, tok->next->next, cls, addr_of_var(tmp, tok), tok);
    } else {
      mk = new_node(ND_MEMZERO, tok);
      mk->var = tmp;
      tok = skip(tok->next->next, ')');
    }
    *rest = tok;
    n = new_binary(ND_COMMA, mk, new_var_node(tmp, tok), tok);
    add_type(n);
    return temp_made(n, tmp, cls, tok);
  }
  if (opt_cpp && tok->kind == TK_IDENT && tok_is(tok, "decltype") && tok_punct(tok->next, '(') &&
      tok_punct(skip_balanced(tok->next), P_SCOPE)) {
    /* decltype(expr)::membro: o tipo ganha um nome so para a consulta */
    static int nd;
    Token* after;
    Type* dt = declspec(&after, tok, NULL);
    if (is_struct(dt) && tok_punct(after, P_SCOPE)) {
      char* an = format("__dty%d", nd++);
      Token* nm;
      an = intern(an, (int)strlen(an));
      push_scope(an)->type_def = dt;
      nm = named_tok(tok, an);
      nm->next = after;
      return primary(rest, nm);
    }
  }
  if (opt_cpp && is_kw(tok, k_void) && tok_punct(tok->next, '(') && !tok_punct(tok->next->next, ')')) {
    /* void(expr): calcula e joga fora */
    Token* t2;
    Node* e = expr(&t2, tok->next->next);
    *rest = skip(t2, ')');
    return new_cast(e, ty_void);
  }
  if (opt_cpp && tok->kind == TK_IDENT && tok_punct(tok->next, '(') && is_typename(tok)) {
    /* tipo(valor): cast no estilo de funcao, para tipos simples */
    Type* ty = find_typedef(tok);
    char* n = tok->name;
    if (!ty) {
      if (n == k_int) ty = ty_int;
      else if (n == k_char) ty = ty_char;
      else if (n == k_bool2) ty = ty_bool;
      else if (n == k_long) ty = ty_long;
      else if (n == k_short) ty = ty_short;
      else if (n == k_unsigned) ty = ty_uint;
      else if (n == k_float) ty = ty_float;
      else if (n == k_double) ty = ty_double;
    }
    if (ty && !is_struct(ty) && ty->kind != TY_FUNC && ty->kind != TY_ARRAY && ty->kind != TY_VOID &&
        tok_punct(tok->next->next, ')')) {
      /* tipo(): o valor zero desse tipo */
      *rest = tok->next->next->next;
      return new_cast(new_typed_num(0, ty_int, tok), ty);
    }
    if (ty && !is_struct(ty) && ty->kind != TY_FUNC && ty->kind != TY_ARRAY && ty->kind != TY_VOID) {
      Token* at = tok;
      Node* e = expr(&tok, tok->next->next);
      *rest = skip(tok, ')');
      if (ty->kind == TY_PTR && ty->is_ref) {
        /* Ref(valor) com Ref = T&: o mesmo objeto, visto pela referencia */
        add_type(e);
        if (is_lvalue(e) && !is_struct(e->ty)) e = new_unary(ND_DEREF, new_cast(new_unary(ND_ADDR, e, at), ty), at);
        else e = new_unary(ND_DEREF, bind_ref(e, ty), at);
        add_type(e);
        return e;
      }
      return new_cast(e, ty);
    }
  }
  if (tok->kind == TK_IDENT && !is_keyword(tok) && tok_punct(tok->next, P_SCOPE) &&
      tok->next->next->kind == TK_IDENT && class_type_of(tok)) {
    /* Classe::membro static; um enum ou tipo de dentro da classe e global */
    Token* name = is_kw(tok->next->next, k_template) ? tok->next->next->next : tok->next->next;
    Type* qcls = class_type_of(tok);
    Member* m;
    /* Classe::Tipo::membro: desce pelos tipos de dentro da classe */
    while (tok_punct(name->next, P_SCOPE) && name->next->next->kind == TK_IDENT) {
      Type* in = scoped_type(qcls, name->name);
      if (in && !is_struct(in) && in->evals) {
        /* Classe::Enum::valor */
        EnumVal* ev;
        for (ev = in->evals; ev; ev = ev->next)
          if (ev->name == name->next->next->name) {
            *rest = name->next->next->next;
            return new_typed_num(ev->val, in->kind == TY_ENUM ? ty_int : in, name);
          }
        error_tok(name->next->next, "'%s' nao e um valor de '%s'", name->next->next->name, name->name);
      }
      if (!in || !is_struct(in)) break;
      qcls = in;
      name = name->next->next;
    }
    m = find_member_deep(qcls, name);
    if (!m && cur_fn && scoped_type(qcls, name->name) && is_struct(scoped_type(qcls, name->name))) {
      /* Classe::Tipo(args) / Classe::Tipo{}: objeto temporario do tipo de dentro */
      Type* in = scoped_type(qcls, name->name);
      brace_init_fix(name->next, in);
      if (tok_punct(name->next, '(')) return temp_object(rest, name->next, in, name);
    }
    if (m && m->is_static) {
      Obj* g = find_global(m->mangle);
      Tmpl* ft2 = have_tmpl && m->is_method && (tok_punct(name->next, '(') || tok_punct(name->next, '<'))
                      ? class_tmpl(qcls, name->name) : NULL;
      if (!g) error_tok(name, "'%s' nao foi declarado", name->name);
      if (ft2 && !ft2->is_class && !ft2->is_var) return tmpl_fn_ref(rest, name, ft2, g);   /* a comum concorre com o template */
      *rest = name->next;
      return new_var_node(g, name);
    }
    if (!m) {
      /* Classe::funcao<args>(...): template de funcao da classe */
      Tmpl* ft = class_tmpl(qcls, name->name);
      if (ft && !ft->is_class) return tmpl_fn_ref(rest, name, ft, NULL);
      tok = name;
    }
  }
  if (tok->kind == TK_IDENT && !is_keyword(tok) && tok_punct(tok->next, P_SCOPE) && cur_class &&
      cur_fn && this_param_of(cur_fn)) {
    /* Base::metodo(...) dentro de um metodo: chama o da base, sem vtable */
    Type* bc = class_type_of(tok);
    Token* name = tok->next->next;
    if (bc && derives_from(cur_class, bc) && name->kind == TK_IDENT) {
      Member* m = get_member(bc, name);
      while (m && !m->name) m = get_member(m->ty, name);   /* herdado: desce ate a base que tem */
      if (m && m->is_method && tok_punct(name->next, '(')) {
        Node* self = new_cast(adjust_base(new_var_node(this_param_of(cur_fn), tok), cur_class, bc, tok), pointer_to(bc));
        *rest = name->next;
        call_direct = 1;
        return struct_ref(new_unary(ND_DEREF, self, tok), name);
      }
    }
  }
  if (opt_lp64 && tok->kind == TK_IDENT && tok_punct(tok->next, '(') && is_builtin(tok->name) &&
      !find_var(tok))
    return builtin_call(rest, tok);
  if (tok->kind == TK_IDENT && !is_keyword(tok)) {
    VarScope* sc = find_var(tok);
    *rest = tok->next;
    /* dentro de um metodo, o membro da classe vem antes de um global de mesmo nome */
    if (sc && !(sc->var && sc->var->is_local) && cur_class && cur_fn && !(tok == qual_tok && qual_ns) && tok != glob_tok &&
        get_member(cur_class, tok))
      sc = NULL;
    if (sc) {
      if (sc->var) {
        Node* nv = new_var_node(sc->var, tok);
        add_type(nv);
        if (nv->ty && nv->ty->is_ref) {
          nv = new_unary(ND_DEREF, nv, tok);
          add_type(nv);
        }
        return nv;
      }
      if (sc->enum_ty) return new_typed_num(sc->enum_val, ty_int, tok);
      error_tok(tok, "'%s' e um tipo, nao um valor", tok->name);
    }
    if (cur_class && cur_fn && !(tok == qual_tok && qual_ns) && tok != glob_tok && get_member(cur_class, tok)) {
      Obj* th = NULL;
      Obj* p;
      Member* sm = find_member_deep(cur_class, tok);
      if (sm && sm->is_static) {
        Obj* g = find_global(sm->mangle);
        if (!g) error_tok(tok, "'%s' nao foi declarado", tok->name);
        *rest = tok->next;
        return new_var_node(g, tok);
      }
      for (p = cur_fn->params; p; p = p->next)
        if (p->name == k_this) th = p;
      if (!th) error_tok(tok, "'%s' nao foi declarado", tok->name);
      *rest = tok->next;
      return struct_ref(new_unary(ND_DEREF, new_var_node(th, tok), tok), tok);
    }
    if (ns_name) {
      Obj* g = find_global(join_name(ns_name, tok->name));
      int i;
      if (g) return new_var_node(g, tok);
      for (i = blk_n - 1; i >= 0; i--) {   /* namespaces de fora */
        if (!blk_ns[i]) continue;
        g = find_global(join_name(blk_ns[i], tok->name));
        if (g) return new_var_node(g, tok);
      }
      for (i = blk_mid_n - 1; i >= 0; i--) {   /* o A de "namespace A::B {" */
        g = find_global(join_name(blk_mid[i], tok->name));
        if (g) return new_var_node(g, tok);
      }
    }
    {
      NsName* u;
      for (u = used_ns; u; u = u->next) {
        Obj* g = find_global(join_name(u->name, tok->name));
        if (g) return new_var_node(g, tok);
      }
    }
    if (tok_punct(tok->next, '(')) {
      /* C89: funcao nao declarada = int f() */
      Scope* save = scope;
      Obj* g;
      Type* ft = func_type(ty_int);
      ft->no_proto = 1;
      warn_tok(tok, "funcao '%s' sem declaracao", tok->name);
      while (scope->next) scope = scope->next;
      g = new_gvar(tok->name, ft);
      g->is_function = 1;
      g->tok = tok;
      scope = save;
      return new_var_node(g, tok);
    }
    error_tok(tok, "'%s' nao foi declarado", tok->name);
  }
  error_tok(tok, "esperava uma expressao");
  return NULL;
}

/* ---------- topo ---------- */
static int is_using(Token* tok) {
  return opt_cpp && tok->kind == TK_IDENT && tok_is(tok, "using") &&
         (tok->next->kind == TK_IDENT || tok_punct(tok->next, P_SCOPE));
}

/* using Nome = tipo;   using namespace a::b;   using a::nome; */
static char* using_names[64];   /* using ns::nome; escritos dentro da funcao que esta sendo lida */
static int using_n;

static int brought_by_using(char* name) {
  int i;
  for (i = 0; i < using_n; i++)
    if (using_names[i] == name) return 1;
  return 0;
}

static Token* using_decl(Token* tok) {
  char* ns = NULL;
  Token* name;
  tok = tok->next;
  if (tok_punct(tok, P_SCOPE)) {
    /* using ::nome;  -- traz um nome global, que aqui ja se ve de todo lugar */
    while (!tok_punct(tok, ';')) {
      if (tok->kind == TK_EOF) error_tok(tok, "falta ';'");
      tok = tok->next;
    }
    return tok->next;
  }
  if (is_kw(tok, k_namespace)) {
    NsName* u;
    name = skip_ns_qual(tok->next, &ns);
    if (name->kind != TK_IDENT) error_tok(name, "esperava um namespace");
    ns = ns ? join_name(ns, name->name) : name->name;
    add_ns(ns);
    u = (NsName*)xalloc((int)sizeof(NsName));
    u->name = ns;
    u->next = used_ns;
    used_ns = u;
    return skip(name->next, ';');
  }
  if (tok_punct(tok->next, '=')) {
    Token* nm = tok;
    Type* ty = type_name(&tok, tok->next->next);
    push_scope(get_ident(nm))->type_def = ty;
    return skip(tok, ';');
  }
  name = skip_ns_qual(tok, &ns);
  if (name->kind != TK_IDENT) error_tok(name, "esperava um nome");
  if (ns) {
    Obj* g = find_global(join_name(ns, name->name));
    if (g) push_scope(name->name)->var = g;
    /* dentro de uma funcao, o nome trazido esconde o membro da classe de mesmo nome */
    if (cur_fn && using_n < 64) using_names[using_n++] = name->name;
  }
  return skip(name->next, ';');
}

static Token* parse_typedef(Token* tok, Type* base) {
  int first = 1;
  /* typedef enum { ... } Nome;  o enum sem etiqueta fica com o nome do typedef:
   * e um tipo proprio nas sobrecargas (f(Nome) nao e f(int)) */
  if (opt_cpp && base->kind == TY_ENUM && !base->tag_name && tok->kind == TK_IDENT && !is_keyword(tok))
    base->tag_name = tok->name;
  while (!consume(&tok, tok, ';')) {
    Type* ty;
    if (!first) tok = skip(tok, ',');
    first = 0;
    ty = declarator(&tok, tok, base);
    if (!ty->name) error_tok(tok, "typedef sem nome");
    push_scope(ty->name->name)->type_def = ty;
  }
  return tok;
}

/* Parametros acima de ebp. Em long mode [ebp+0] e o rbp salvo (8) e
 * [ebp+8] e o endereco de volta (8), entao o 1o argumento fica em [ebp+16].
 * _start e DllMain recebem os argumentos em registradores: ficam abaixo. */
static int entry_fn(Obj* fn) {
  return fn->name && (strcmp(fn->name, "_start") == 0 || strcmp(fn->name, "DllMain") == 0);
}

static void assign_offsets(Obj* fn) {
  int off = fn->ret_struct ? 20 : 16;
  int bottom = 0;
  Obj* v;
  if (entry_fn(fn)) {
    for (v = fn->params; v; v = v->next) {
      bottom += align_to(v->ty->size, 4);
      v->offset = -bottom;
    }
  } else {
    for (v = fn->params; v; v = v->next) {
      v->offset = off;
      off += align_to(v->ty->size, 4);
    }
  }
  for (v = fn->locals; v; v = v->next) {
    int al = (v->ty->align >= 4 || v->ty->size >= 4) ? 4 : v->ty->align;
    bottom += v->ty->size > 0 ? v->ty->size : 4;
    bottom = align_to(bottom, al);
    v->offset = -bottom;
  }
  fn->stack_size = align_to(bottom, 4);
}

static Obj* declare_function(Type* ty, VarAttr* attr, Token* name_tok) {
  char* name = take_symbol(name_tok->name);
  Obj* fn = find_global(name);
  Scope* save;
  int weak = at_weak;
  at_weak = 0;
  if (fn && fn->is_function && opt_cpp && !fn->ty->no_proto && !ty->no_proto &&
      sig_of(fn->ty) != sig_of(ty)) {
    /* Mesmo nome, outros parametros: sobrecarga. A primeira declarada fica
     * com o nome puro (o do C); as outras levam a assinatura no simbolo.
     * Todos os arquivos tem que ver as declaracoes na mesma ordem, o que o
     * header comum garante. */
    char* sg = sig_of(ty);
    Obj* last = fn;
    Obj* o;
    for (o = fn->ovl_next; o; o = o->ovl_next) {
      if (sig_of(o->ty) == sg) break;
      last = o;
    }
    if (!o) {
      char* full = format("%s__%s", name, sg);
      save = scope;
      while (scope->next) scope = scope->next;
      o = new_gvar(intern(full, (int)strlen(full)), ty);
      scope = save;
      o->is_function = 1;
      o->is_weak = weak;
      o->is_static = attr->is_static || (attr->is_inline && !attr->is_extern);
      o->is_export = attr->is_export;
      o->tok = name_tok;
      last->ovl_next = o;
      return o;
    }
    fn = o;
  }
  if (fn) {
    if (weak) fn->is_weak = 1;
    if (!fn->is_function) error_tok(name_tok, "'%s' redeclarado como funcao", name);
    if (fn->ty->no_proto && !ty->no_proto) fn->ty = ty;
    if (attr->is_static) fn->is_static = 1;
    if (attr->is_export) fn->is_export = 1;
    return fn;
  }
  save = scope;
  while (scope->next) scope = scope->next;
  fn = new_gvar(name, ty);
  scope = save;
  fn->is_function = 1;
  fn->is_weak = weak;
  /* C99: "inline" sem extern (o caso dos headers) nao gera simbolo externo;
   * cada arquivo fica com sua copia. Antes virava global em todo .obj e o
   * link acusava simbolo duplicado (ilog2_32 do NASM). */
  fn->is_static = attr->is_static || (attr->is_inline && !attr->is_extern);
  fn->is_export = attr->is_export;
  fn->tok = name_tok;
  return fn;
}

static Obj* this_param_of(Obj* fn) {
  Obj* p;
  for (p = fn->params; p; p = p->next)
    if (p->name == k_this) return p;
  return NULL;
}

static Node* this_as(Obj* fn, Type* as, Token* tok) {
  Obj* p = this_param_of(fn);
  Node* n;
  if (!p) error_tok(tok, "'this' fora de um metodo");
  n = new_var_node(p, tok);
  if (as) n = new_cast(n, pointer_to(as));
  return n;
}

static void append_stmts(Node* block, Node* stmts) {
  Node* c;
  if (!stmts) return;
  if (!block->body) {
    block->body = stmts;
    return;
  }
  c = block->body;
  while (c->next) c = c->next;
  c->next = stmts;
}

static Token* parse_fn_body(Token* tok, Obj* fn) {
  Type* pt;
  Obj head;
  Obj* curp = &head;
  Type* save_cls = cur_class;
  Node* base_call = NULL;
  Node* self_call = NULL;   /* construtor delegante: o outro construtor faz tudo */
  Node* field_inits = NULL;
  Node* field_last = NULL;
  Member* inited[64];
  int ninit = 0;
  TempUse* save_temps = temps;
  Scope* save_scope = scope;
  Obj* save_fn = cur_fn;
  Obj* save_locals = locals;
  int save_using = using_n;
  int save_braces = brace_undo_n;
  Node* save_loop = cur_loop;
  Node* save_brk = cur_brk;
  Node* save_switch = cur_switch;
  DtorUse* save_dtors = dtor_stack;
  int save_cond = cond_depth;
  Obj* save_moved = ret_moved;
  int fn_depth;
  if (fn->body) error_tok(fn->tok ? fn->tok : tok, "funcao '%s' definida duas vezes", fn->name);
  fn->is_definition = 1;
  fn->ret_struct = is_struct(fn->ty->base);
  cur_fn = fn;
  cur_class = fn->method_cls;
  if (cur_class && class_root(cur_class)->cscope) {
    /* metodo definido fora da classe: o corpo ve o escopo dela */
    Scope* cs = (Scope*)class_root(cur_class)->cscope;
    Scope* x;
    for (x = scope; x && x != cs; x = x->next) {}
    if (!x) scope = cs;
  }
  locals = NULL;
  temps = NULL;
  cond_depth = 0;
  ret_moved = NULL;
  cur_loop = NULL;
  cur_brk = NULL;
  cur_switch = NULL;
  dtor_stack = NULL;
  enter_scope();
  fn_depth = scope_depth;
  head.next = NULL;
  for (pt = fn->ty->params; pt; pt = pt->next) {
    Obj* p;
    /* C++ aceita parametro sem nome na definicao (operator++(int)) */
    if (!pt->name && !opt_cpp)
      error_tok(fn->tok ? fn->tok : tok, "parametro sem nome na definicao de '%s'", fn->name);
    p = new_lvar(pt->name ? pt->name->name : format(".arg%d", uniq++), pt);
    p->tok = pt->name;
    curp->next = (Obj*)xalloc((int)sizeof(Obj));
    curp = curp->next;
    *curp = *p;
    curp->next = NULL;
    find_var_here(p->name)->var = curp;
    if (is_struct(pt) && pt->is_class && opt_cpp) {
      /* objeto recebido por valor: e desta funcao, que o destroi no fim */
      Member* pd = find_dtor_up(pt);
      if (pd) push_dtor(curp, pd->mangle);
    }
  }
  fn->params = head.next;
  {
    /* parametros de um pacote (a#0, a#1...): o nome a vale a lista deles */
    Type* q;
    Obj* po = head.next;
    NsName* en;
    for (en = (NsName*)fn->ty->epacks; en; en = en->next)
      if (!find_var_here(en->name)) push_scope(en->name)->is_pack = 1;
    for (q = fn->ty->params; q && po; q = q->next, po = po->next) {
      VarScope* v;
      TArg* e;
      TArg* last;
      if (!q->pack_base) continue;
      v = find_var_here(q->pack_base);
      if (!v) {
        v = push_scope(q->pack_base);
        v->is_pack = 1;
      }
      e = (TArg*)xalloc((int)sizeof(TArg));
      e->obj = po;
      e->ty = q;
      if (!v->pack) v->pack = e;
      else {
        for (last = (TArg*)v->pack; last->next; last = last->next) {}
        last->next = e;
      }
    }
  }
  locals = NULL;
  if (fn->method_kind == MK_DTOR && fn->method_cls && fn->method_cls->parent) {
    Member* bd = find_special(fn->method_cls->parent, MK_DTOR);
    if (bd) {
      DtorUse* u = (DtorUse*)xalloc((int)sizeof(DtorUse));
      u->self = this_param_of(fn);
      u->as_ty = fn->method_cls->parent;
      u->mangle = bd->mangle;
      u->depth = fn_depth;
      u->next = dtor_stack;
      dtor_stack = u;
    }
  }
  if (fn->method_kind == MK_DTOR && fn->method_cls) {
    /* depois do corpo: os objetos membro, do ultimo para o primeiro, e a base */
    Member* m;
    for (m = fn->method_cls->members; m; m = m->next) {
      Member* md;
      DtorUse* u;
      if (!mem_data(m) || !(m->name || is_xbase(fn->method_cls, m)) || !m->ty->is_class) continue;
      md = find_dtor_up(m->ty);
      if (!md) continue;
      u = (DtorUse*)xalloc((int)sizeof(DtorUse));
      u->self = this_param_of(fn);
      u->mem = m;
      u->mangle = md->mangle;
      u->depth = fn_depth;
      u->next = dtor_stack;
      dtor_stack = u;
    }
  }
  if (fn->method_kind == MK_CTOR && tok_punct(tok, ':')) fix_init_braces(tok);
  if (fn->method_kind == MK_CTOR && tok_punct(tok, ':')) {
    /* : Base(args), campo(valor), ...  -- a base primeiro, depois os campos */
    Type* parent = fn->method_cls ? fn->method_cls->parent : NULL;
    Token* pk_start = NULL;   /* Base<I, T>(args)... : o inicializador repetido para cada elemento */
    Token* pk_dots = NULL;
    int pk_i = 0;
    int pk_len = 0;
    tok = tok->next;
    for (;;) {
      Token* nm = (namespaces && tok->kind == TK_IDENT && tok_punct(tok->next, P_SCOPE)) ? skip_ns_qual(tok, NULL) : tok;   /* std::Base(...) */
      Node* raw[MAX_ARGS];
      int nraw = 0;
      TempUse* mark = temps;
      int is_base;
      Member* xbm = NULL;   /* base que nao e a primeira */
      /* De_fora::De_dentro(args): a base e uma classe de dentro de outra */
      while (opt_cpp && nm->kind == TK_IDENT && tok_punct(nm->next, P_SCOPE) && nm->next->next->kind == TK_IDENT &&
             class_type_of(nm) && scoped_type(class_type_of(nm), nm->next->next->name) &&
             is_struct(scoped_type(class_type_of(nm), nm->next->next->name)))
        nm = nm->next->next;
      if (nm->kind != TK_IDENT) error_tok(nm, "esperava o nome da base ou de um campo");
      if (!pk_dots && opt_cpp && have_tmpl) {
        Token* pe = nm->next;
        if (tok_punct(pe, '<')) pe = skip_angle(pe);
        if (tok_punct(pe, '(')) {
          pe = skip_balanced(pe);
          if (tok_punct(pe, P_ELLIPSIS)) {
            pk_len = pack_len_in(nm, pe);
            if (pk_len == 0) {
              tok = pe->next;
              if (!consume(&tok, tok, ',')) break;
              continue;
            }
            pk_start = nm;
            pk_dots = pe;
            pk_i = 0;
            enter_scope();
            bind_pack_elems(pk_start, pk_dots, 0);
          }
        }
      }
      tok = nm->next;
      is_base = parent && class_named(parent, nm->name);
      if (!is_base && opt_cpp && class_named(fn->method_cls, nm->name) && !get_member(fn->method_cls, nm) &&
          tok_punct(tok, '(')) {
        /* Classe(...) : Classe(outros) {}  -- construtor que passa a vez a outro da mesma classe */
        Node* dr[MAX_ARGS];
        int dn = 0;
        tok = tok->next;
        while (!tok_punct(tok, ')')) {
          if (dn) tok = skip(tok, ',');
          if (dn >= MAX_ARGS) error_tok(tok, "argumentos demais");
          dr[dn] = assign(&tok, tok);
          add_type(dr[dn]);
          dn++;
        }
        tok = tok->next;
        self_call = construct_from(fn->method_cls, this_as(fn, NULL, nm), dr, dn, nm);
        self_call = end_full(self_call, mark, 0);
        break;
      }
      if (!is_base) {
        Member* bm;
        for (bm = fn->method_cls->members; bm; bm = bm->next)
          if (is_xbase(fn->method_cls, bm) && class_named(bm->ty, nm->name)) xbm = bm;
      }
      if (!is_base && !xbm && !get_member(fn->method_cls, nm)) {
        /* a base chamada por um apelido (typedef Elem<T, 0> _Base1;) */
        Type* td = find_typedef(nm);
        if (td && is_struct(td)) {
          Member* bm;
          is_base = parent && class_root(td) == class_root(parent);
          for (bm = fn->method_cls->members; bm && !is_base; bm = bm->next)
            if (is_xbase(fn->method_cls, bm) && class_root(bm->ty) == class_root(td)) xbm = bm;
        }
      }
      if (tok_punct(tok, '<') && tmpls && find_tmpl_tok(nm, 1)) {
        Type* bt = tmpl_type(&tok, nm);   /* Base<T>(args) */
        Member* bm;
        is_base = parent && class_root(bt) == class_root(parent);
        xbm = NULL;
        for (bm = fn->method_cls->members; bm && !is_base; bm = bm->next)
          if (is_xbase(fn->method_cls, bm) && class_root(bm->ty) == class_root(bt)) xbm = bm;
      }
      if (!tok_punct(tok, '(')) error_tok(tok, "esperava '('");
      tok = tok->next;
      {
      int seen = 0;
      while (!tok_punct(tok, ')')) {
        Token* dots = NULL;
        if (seen) tok = skip(tok, ',');
        seen = 1;
        if (nraw >= MAX_ARGS) error_tok(tok, "argumentos demais");
        if (opt_cpp && have_tmpl) dots = arg_pack_dots(tok);
        if (dots) {
          /* Base(args...): um argumento por elemento do pacote */
          int len = pack_len_in(tok, dots);
          int pi;
          for (pi = 0; pi < len; pi++) {
            Token* dummy;
            if (nraw >= MAX_ARGS) error_tok(tok, "argumentos demais");
            enter_scope();
            bind_pack_elems(tok, dots, pi);
            raw[nraw] = assign(&dummy, tok);
            add_type(raw[nraw]);
            leave_scope();
            nraw++;
          }
          tok = dots->next;
          continue;
        }
        raw[nraw] = assign(&tok, tok);
        add_type(raw[nraw]);
        nraw++;
      }
      }
      tok = tok->next;
      if (is_base) {
        if (base_call) error_tok(nm, "base construida duas vezes");
        base_call = construct_from(parent, this_as(fn, parent, nm), raw, nraw, nm);
        base_call = end_full(base_call, mark, 0);
      } else {
        Member* m = xbm ? xbm : get_member(fn->method_cls, nm);
        Node* dst = NULL;
        Node* e;
        Node* st;
        if (m && !m->name && !xbm && !m->is_base && mem_data(m)) {
          /* campo de dentro de uma union/struct sem nome */
          dst = struct_ref(new_unary(ND_DEREF, this_as(fn, NULL, nm), nm), nm);
          add_type(dst);
          if (dst->kind == ND_MEMBER) m = dst->member;
        }
        if (!m || !(m->name || xbm) || !mem_data(m)) error_tok(nm, "'%s' nao e a base nem um campo", nm->name);
        if (ninit < 64) inited[ninit++] = m;
        if (!dst) {
          dst = new_unary(ND_MEMBER, new_unary(ND_DEREF, this_as(fn, NULL, nm), nm), nm);
          dst->member = m;
          add_type(dst);
        }
        if (m->ty->kind == TY_PTR && m->ty->is_ref) {
          if (nraw != 1) error_tok(nm, "referencia '%s' precisa de um valor", nm->name);
          e = new_binary(ND_ASSIGN, dst, bind_ref(raw[0], m->ty), nm);
        } else if (is_struct(m->ty)) {
          e = construct_from(m->ty, new_unary(ND_ADDR, dst, nm), raw, nraw, nm);
        } else if (m->ty->kind == TY_ARRAY && nraw == 0) {
          /* vetor() / vetor{}: comeca zerado */
          Obj* ms = ensure_fn((char*)"memset", pointer_to(ty_void));
          e = new_unary(ND_FUNCALL, new_var_node(ms, nm), nm);
          e->func_ty = ms->ty;
          e->ty = ms->ty->base;
          e->args = new_cast(new_unary(ND_ADDR, dst, nm), pointer_to(ty_void));
          e->args->next = new_typed_num(0, ty_int, nm);
          e->args->next->next = new_typed_num(m->ty->size, ty_uint, nm);
        } else if (m->ty->kind == TY_ARRAY) {
          error_tok(nm, "campo '%s' nao pode ser iniciado aqui", nm->name);
          e = NULL;
        } else {
          if (nraw > 1) error_tok(nm, "campo '%s' so recebe um valor", nm->name);
          e = new_binary(ND_ASSIGN, dst, nraw ? raw[0] : new_typed_num(0, ty_int, nm), nm);
        }
        add_type(e);
        e = end_full(e, mark, 0);
        st = new_unary(ND_EXPR_STMT, e, nm);
        if (!field_inits) field_inits = st;
        else field_last->next = st;
        field_last = st;
      }
      if (pk_dots) {
        leave_scope();
        if (++pk_i < pk_len) {
          enter_scope();
          bind_pack_elems(pk_start, pk_dots, pk_i);
          tok = pk_start;
          continue;
        }
        tok = pk_dots->next;
        pk_dots = NULL;
      }
      if (!consume(&tok, tok, ',')) break;
    }
  }
  if (fn->method_kind == MK_CTOR && fn->method_cls && !fn->is_copy_impl) {
    /* campos com valor inicial escrito na classe (int x = 5;) que a lista nao citou */
    Member* m;
    Node* first_st = NULL;
    Node* last_st = NULL;
    for (m = fn->method_cls->members; m; m = m->next) {
      int i, done = 0;
      Token* mt = m->name;
      Node* dst;
      Node* e;
      Node* st;
      TempUse* mark = temps;
      if (!m->init_tok || !mem_data(m) || !mt) continue;
      for (i = 0; i < ninit; i++)
        if (inited[i] == m) done = 1;
      if (done) continue;
      dst = new_unary(ND_MEMBER, new_unary(ND_DEREF, this_as(fn, NULL, mt), mt), mt);
      dst->member = m;
      add_type(dst);
      if (!m->init_zero && is_struct(m->ty) && m->ty->is_class && ctor_head(m->ty) && tok_punct(m->init_tok, '{'))
        brace_init_fix(m->init_tok, m->ty);   /* Classe campo{args}: os argumentos do construtor */
      if (is_struct(m->ty) && m->ty->is_class && ctor_head(m->ty) && tok_punct(m->init_tok, '(')) {
        Token* dummy;
        e = ctor_args_call(&dummy, m->init_tok->next, m->ty, new_unary(ND_ADDR, dst, mt), mt);
        if (ninit < 64) inited[ninit++] = m;
      } else if (m->init_zero || m->ty->kind == TY_ARRAY || (is_struct(m->ty) && tok_punct(m->init_tok, '{'))) {
        /* "{}" (e, por enquanto, qualquer lista entre chaves num array ou struct): zera o campo */
        Obj* ms;
        if (is_struct(m->ty) && m->ty->is_class && ctor_head(m->ty)) continue;   /* objeto: o construtor dele cuida */
        ms = ensure_fn((char*)"memset", pointer_to(ty_void));
        e = new_unary(ND_FUNCALL, new_var_node(ms, mt), mt);
        e->func_ty = ms->ty;
        e->ty = ms->ty->base;
        e->args = new_cast(new_unary(ND_ADDR, dst, mt), pointer_to(ty_void));
        e->args->next = new_typed_num(0, ty_int, mt);
        e->args->next->next = new_typed_num(m->ty->size, ty_uint, mt);
      } else {
        Token* dummy;
        Token* it = tok_punct(m->init_tok, '{') ? m->init_tok->next : m->init_tok;
        Node* v = assign(&dummy, it);
        add_type(v);
        if (m->ty->kind == TY_PTR && m->ty->is_ref) {
          e = new_binary(ND_ASSIGN, dst, bind_ref(v, m->ty), mt);
        } else if (is_struct(m->ty)) {
          Node* raw[1];
          raw[0] = v;
          e = construct_from(m->ty, new_unary(ND_ADDR, dst, mt), raw, 1, mt);
          if (ninit < 64) inited[ninit++] = m;   /* ja construido: nao chama o construtor vazio */
        } else {
          e = new_binary(ND_ASSIGN, dst, new_cast(user_conv(v, m->ty, mt), m->ty), mt);
        }
      }
      add_type(e);
      e = end_full(e, mark, 0);
      st = new_unary(ND_EXPR_STMT, e, mt);
      if (!first_st) first_st = st;
      else last_st->next = st;
      last_st = st;
    }
    if (last_st) {
      last_st->next = field_inits;
      field_inits = first_st;
      if (!field_last) field_last = last_st;
    }
  }
  if (fn->method_kind == MK_CTOR && fn->method_cls && !fn->is_copy_impl) {
    /* objetos membro que a lista nao citou: construtor sem argumentos, antes dos outros */
    Member* m;
    Node* first_st = NULL;
    Node* last_st = NULL;
    for (m = fn->method_cls->members; m; m = m->next) {
      int i, done = 0;
      Node* dst;
      Node* st;
      Token* mt = m->name ? m->name : (fn->tok ? fn->tok : tok);
      if (mem_data(m) && m->name && m->ty->kind == TY_ARRAY) {
        /* vetor de objetos: o construtor sem argumentos em cada elemento */
        for (i = 0; i < ninit; i++)
          if (inited[i] == m) done = 1;
        st = done ? NULL : arr_member_stmt(m, 0, mt);
        if (st) {
          if (!first_st) first_st = st;
          else last_st->next = st;
          last_st = st;
        }
        continue;
      }
      if (!mem_data(m) || !(m->name || is_xbase(fn->method_cls, m)) || !m->ty->is_class || !ctor_head(m->ty)) continue;
      for (i = 0; i < ninit; i++)
        if (inited[i] == m) done = 1;
      if (done) continue;
      if (!has_default_ctor(m->ty))
        error_tok(mt, "o campo ou a base '%s' precisa de valor no construtor",
                  m->name ? m->name->name : class_root(m->ty)->tag_name);
      dst = new_unary(ND_MEMBER, new_unary(ND_DEREF, this_as(fn, NULL, mt), mt), mt);
      dst->member = m;
      add_type(dst);
      st = new_unary(ND_EXPR_STMT, default_ctor_call(m->ty, new_unary(ND_ADDR, dst, mt), mt), mt);
      add_type(st->lhs);
      if (!first_st) first_st = st;
      else last_st->next = st;
      last_st = st;
    }
    if (last_st) {
      last_st->next = field_inits;
      field_inits = first_st;
      if (!field_last) field_last = last_st;
    }
  }
  if (fn->method_kind == MK_CTOR && !base_call && fn->method_cls && fn->method_cls->parent) {
    Type* parent = fn->method_cls->parent;
    if (ctor_head(parent)) {
      if (!has_default_ctor(parent))
        error_tok(tok, "construtor da base precisa de : %s(...)", parent->tag_name);
      base_call = default_ctor_call(parent, this_as(fn, parent, tok), tok);
    }
  }
  if (self_call) {
    field_inits = NULL;
    field_last = NULL;
    base_call = self_call;
  }
  tok = skip(tok, '{');
  fn->body = compound_stmt(&tok, tok);
  if (fn->method_kind == MK_CTOR && fn->method_cls && class_root(fn->method_cls)->xvuses && !self_call) {
    /* as bases extras com vtable passam a apontar para a tabela delas nesta classe */
    XvUse* xu;
    Token* at = fn->tok ? fn->tok : tok;
    for (xu = (XvUse*)class_root(fn->method_cls)->xvuses; xu; xu = xu->next) {
      Node* slot = new_cast(this_as(fn, NULL, at), pointer_to(ty_char));
      Node* st;
      slot = new_add(slot, new_typed_num(xu->off, ty_int, at), at);
      slot = new_unary(ND_DEREF, new_cast(slot, pointer_to(pointer_to(pointer_to(ty_void)))), at);
      add_type(slot);
      st = new_unary(ND_EXPR_STMT,
                     new_binary(ND_ASSIGN, slot, new_cast(new_var_node(xu->vt, at), pointer_to(pointer_to(ty_void))), at),
                     at);
      add_type(st->lhs);
      st->next = fn->body->body;
      fn->body->body = st;
    }
  }
  if (field_last) {
    field_last->next = fn->body->body;
    fn->body->body = field_inits;
  }
  if ((fn->method_kind == MK_CTOR || fn->method_kind == MK_DTOR) && fn->method_cls &&
      class_root(fn->method_cls)->has_vptr) {
    /* O objeto aponta para a vtable desta classe enquanto o corpo roda:
     * no construtor, depois que a base montou a dela; no destrutor, antes
     * de desfazer qualquer coisa. */
    Type* cls = class_root(fn->method_cls);
    Token* at = fn->tok ? fn->tok : tok;
    Node* slot = new_cast(this_as(fn, NULL, at), pointer_to(ty_char));
    Node* st;
    slot = new_add(slot, new_typed_num(cls->vptr_off, ty_int, at), at);
    slot = new_unary(ND_DEREF, new_cast(slot, pointer_to(pointer_to(pointer_to(ty_void)))), at);
    add_type(slot);
    st = new_unary(ND_EXPR_STMT,
                   new_binary(ND_ASSIGN, slot,
                              new_cast(new_var_node(ensure_vtbl(cls), at), pointer_to(pointer_to(ty_void))), at),
                   at);
    add_type(st->lhs);
    st->next = fn->body->body;
    fn->body->body = st;
  }
  if (base_call) {
    Node* st = new_unary(ND_EXPR_STMT, base_call, fn->tok ? fn->tok : tok);
    st->next = fn->body->body;
    fn->body->body = st;
  }
  if (fn->is_copy_impl && fn->params && fn->params->next) {
    /* *this = outro, byte a byte; a base e os objetos membro refazem a sua
     * parte logo depois, e o ponteiro da vtable volta a ser o desta classe */
    Token* at = fn->tok ? fn->tok : tok;
    Node* src = new_unary(ND_DEREF, new_var_node(fn->params->next, at), at);
    Node* dst = new_unary(ND_DEREF, this_as(fn, NULL, at), at);
    Node* st = new_unary(ND_EXPR_STMT, new_binary(ND_ASSIGN, dst, src, at), at);
    add_type(st->lhs);
    st->next = fn->body->body;
    fn->body->body = st;
  }
  if (fn->method_kind == MK_DTOR && fn->method_cls) {
    /* vetores de objetos da classe: desfaz os elementos depois do corpo */
    Member* am;
    for (am = fn->method_cls->members; am; am = am->next)
      if (mem_data(am) && am->ty->kind == TY_ARRAY) {
        Node* ds = arr_member_stmt(am, 1, fn->tok ? fn->tok : tok);
        if (ds) {
          ds->next = NULL;
          append_stmts(fn->body, ds);
        }
      }
  }
  append_stmts(fn->body, take_dtor_stmts(fn_depth, fn->tok ? fn->tok : tok));
  fn->locals = locals;
  leave_scope();
  assign_offsets(fn);
  scope = save_scope;
  cur_fn = save_fn;
  locals = save_locals;
  cur_loop = save_loop;
  cur_brk = save_brk;
  cur_switch = save_switch;
  dtor_stack = save_dtors;
  cur_class = save_cls;
  temps = save_temps;
  cond_depth = save_cond;
  ret_moved = save_moved;
  using_n = save_using;
  braces_restore(save_braces);
  if (opt_cpp && fn->ty->base == ty_auto) fn->ty->base = ty_void;   /* auto sem return com valor */
  return tok;
}

static Token* function(Token* tok, Type* base, VarAttr* attr) {
  Type* ty = declarator(&tok, tok, base);
  Obj* fn;
  Type* cls = pend_cls;
  int kind = pend_kind;
  pend_cls = NULL;
  pend_kind = 0;
  if (!ty->name) error_tok(tok, "funcao sem nome");
  if (ty->kind != TY_FUNC) error_tok(ty->name, "esperava uma funcao");
  if (inst_fn_name) {
    /* instancia de template de funcao: o simbolo leva os argumentos */
    ty->name = named_tok(ty->name, inst_fn_name);
    raw_symbol = 1;
    inst_fn_name = NULL;
  }
  fn = declare_function(ty, attr, ty->name);
  if (cls) {
    fn->method_cls = cls;
    fn->method_kind = kind;
  }
  if (opt_cpp && tok_punct(tok, '=') && is_kw(tok->next, k_delete)) return skip(tok->next->next, ';');   /* f(...) = delete; */
  if (consume(&tok, tok, ';')) return tok;
  /* static expr *a(void), *b(void);  -- mais declaradores depois do 1o */
  if (tok_punct(tok, ',') && !cls) return global_variable(tok, base, attr, 0);
  if (fn->is_definition) error_tok(ty->name, "funcao '%s' definida duas vezes", fn->name);
  if (inst_fn_key && fn->name == inst_fn_key) {
    /* instancia de template com corpo: se o corpo der erro numa tentativa, ela e desfeita */
    fn->try_next = fn_trying;
    fn_trying = fn;
    inst_fn_key = NULL;
  }
  {
    /* os valores padrao vem da declaracao; a definicao nao os repete */
    Type* op = fn->ty->params;
    Type* np = ty->params;
    for (; op && np; op = op->next, np = np->next)
      if (!np->def_tok) np->def_tok = op->def_tok;
  }
  fn->ty = ty;
  fn->tok = ty->name;
  if (opt_cpp && cls && tok_punct(tok, '=') && is_kw(tok->next, k_default)) {
    /* Classe::Classe() = default;  Classe::~Classe() = default;  -- corpo vazio
     * (o corpo de todo construtor/destrutor ja cuida dos membros e da base) */
    if (!(kind == MK_DTOR || (kind == MK_CTOR && ty->params && !ty->params->next)))
      error_tok(tok, "'= default' fora da classe: so construtor sem argumentos e destrutor, por enquanto");
    parse_fn_body(tokenize_string(xstrdup("{}"), tok->file, tok->line), fn);
    return skip(tok->next->next, ';');
  }
  return parse_fn_body(tok, fn);
}

static Token* global_variable(Token* tok, Type* base, VarAttr* attr, int first) {
  while (!consume(&tok, tok, ';')) {
    Type* ty;
    Obj* v;
    if (!first) tok = skip(tok, ',');
    first = 0;
    if (opt_cpp && is_struct(base) && base->is_class && ctor_head(base)) local_ctor_ok = 2;
    ty = declarator(&tok, tok, base);
    local_ctor_ok = 0;
    if (!ty->name) error_tok(tok, "variavel sem nome");
    if (ty->kind == TY_FUNC) {
      declare_function(ty, attr, ty->name);
      continue;
    }
    if (at_weak) {
      /* weak em variavel: marca depois de achar/criar */
    }
    {
      char* sym = take_symbol(ty->name->name);
      if (ty->is_class && find_special(ty, MK_CTOR) && !opt_cpp)
        error_tok(ty->name, "objeto global com construtor so em arquivo .cpp");
      v = find_global(sym);
      if (v) {
        if (v->is_function) error_tok(ty->name, "'%s' ja e uma funcao", v->name);
        if (ty->kind == TY_ARRAY && ty->array_len >= 0) v->ty = ty;
        if (attr->is_static) v->is_static = 1;
        if (attr->is_export) v->is_export = 1;
      } else {
        v = new_gvar(sym, ty);
        v->is_static = attr->is_static;
        v->is_export = attr->is_export;
        v->tok = ty->name;
      }
      if (at_weak) v->is_weak = 1;
      at_weak = 0;
      if (at_section) v->section = at_section;
      at_section = NULL;
    }
    /* extern com valor (extern const T x(args);) e definicao */
    if (is_struct(ty) && ty->is_class &&
        (!attr->is_extern || tok_punct(tok, '=') || tok_punct(tok, '(') || tok_punct(tok, '{')) &&
        (ctor_head(ty) || (opt_cpp && tok_punct(tok, '=') && is_typename(tok->next)) ||
         (opt_cpp && tok_punct(tok, '{') && tok_punct(tok->next, '}')))) {
      /* objeto global com construtor: a variavel nasce zerada e o
       * construtor roda antes do main (global_init) */
      Token* from = NULL;
      Token* to = NULL;
      int plain = 1;   /* sem valor, "= T()" ou "{}": nada alem do construtor sem argumentos */
      if (!v->is_definition) {
        v->is_definition = 1;
        v->is_extern = 0;
        v->is_tentative = 1;
      }
      if (tok_punct(tok, '=') || tok_punct(tok, '(') || tok_punct(tok, '{')) {
        int d = 0;
        Token* u;
        from = tok_punct(tok, '=') ? tok->next : tok;
        for (u = from;; u = u->next) {
          if (u->kind == TK_EOF) error_tok(u, "falta ';'");
          if (tok_punct(u, '(') || tok_punct(u, '{') || tok_punct(u, '[')) d++;
          else if (tok_punct(u, ')') || tok_punct(u, '}') || tok_punct(u, ']')) d--;
          else if (d == 0 && (tok_punct(u, ';') || tok_punct(u, ','))) break;
        }
        to = u;
        /* "= T()", "()" e "{}" valem como sem valor */
        u = from;
        if (tok_punct(tok, '=') && is_typename(u)) {
          Token* after;
          Type* it = declspec(&after, u, NULL);   /* = Tipo() ou = Tipo<args>() */
          if (is_struct(it) && class_root(it) == class_root(ty)) u = after;
        }
        plain = (tok_punct(u, '(') && tok_punct(u->next, ')') && u->next->next == to) ||
                (tok_punct(u, '{') && tok_punct(u->next, '}') && u->next->next == to);
        add_ginit(v, ty, plain ? NULL : from, to, tok_punct(tok, '='));
        tok = to;
      } else {
        add_ginit(v, ty, NULL, NULL, 0);
      }
      continue;
    }
    if (opt_cpp && tok_punct(tok, '{')) {
      /* T x{};  T x{a, b};  -- o mesmo que "= {...}" (sem classe com construtor, que ja saiu acima) */
      v->is_definition = 1;
      v->is_extern = 0;
      if (tok_punct(tok->next, '}') && !is_struct(v->ty) && v->ty->kind != TY_ARRAY) {
        v->is_tentative = 1;   /* numero ou ponteiro: zero */
        tok = tok->next->next;
      } else {
        v->is_tentative = 0;
        gvar_initializer(&tok, tok, v);
      }
    } else if (tok_punct(tok, '=')) {
      if (v->is_definition && v->init_data) error_tok(ty->name, "'%s' inicializado duas vezes", v->name);
      v->is_definition = 1;
      v->is_extern = 0;
      v->is_tentative = 0;
      if (opt_cpp && !is_struct(v->ty) && v->ty->kind != TY_ARRAY && !tok_punct(tok->next, '{')) {
        /* num .cpp o valor pode nao ser constante (constexpr que o cc nao
         * calcula, chamada de funcao): ai a variavel e iniciada antes do main */
        Token* t2;
        if (try_const_init(&t2, tok->next, v)) {
          tok = t2;
        } else {
          Token* u;
          int d = 0;
          for (u = tok->next;; u = u->next) {
            if (u->kind == TK_EOF) error_tok(tok, "falta ';'");
            if (tok_punct(u, '(') || tok_punct(u, '{') || tok_punct(u, '[')) d++;
            else if (tok_punct(u, ')') || tok_punct(u, '}') || tok_punct(u, ']')) d--;
            else if (d == 0 && (tok_punct(u, ';') || tok_punct(u, ','))) break;
          }
          v->is_tentative = 1;
          add_ginit(v, v->ty, tok->next, u, 1);
          tok = u;
        }
      } else
      gvar_initializer(&tok, tok->next, v);
    } else if (attr->is_extern) {
      if (!v->is_definition) v->is_extern = 1;
    } else if (!v->is_definition) {
      v->is_definition = 1;
      v->is_extern = 0;
      v->is_tentative = 1;
    }
  }
  return tok;
}

/* ---------- C++: perguntas sobre tipos (embutidos do gcc/clang) ---------- */
/* A libc++ pergunta ao compilador o que so ele sabe: __is_class(T),
 * __is_base_of(B, D), __is_constructible(T, Args...) e parecidos. */
static int is_type_builtin(Token* tok) {
  char name[64];
  if (tok->len < 7 || tok->len > 60 || tok->loc[0] != '_' || tok->loc[1] != '_') return 0;
  memcpy(name, tok->loc, (size_t)tok->len);
  name[tok->len] = 0;
  return cc_type_builtin(name);
}

#define MAX_BT 16

/* tipos separados por virgula ate o ')', abrindo "Pacote..."; devolve quantos */
static int type_list(Token** rest, Token* tok, Type** out) {
  int n = 0;
  while (!tok_punct(tok, ')')) {
    Token* end = tok;
    Token* dots = NULL;
    Token* u;
    int d = 0;
    if (n) tok = skip(tok, ',');
    for (end = tok;; end = end->next) {
      if (end->kind == TK_EOF) error_tok(end, "falta ')'");
      if (tok_punct(end, '(') || tok_punct(end, '<') || tok_punct(end, '[')) d++;
      else if (tok_punct(end, ')') || tok_punct(end, '>') || tok_punct(end, ']')) {
        if (d == 0) break;
        d--;
      } else if (tok_punct(end, P_SHR)) {
        split_shr(end);
        d--;
      } else if (tok_punct(end, ',') && d == 0) break;
      dots = end;
    }
    if (dots && tok_punct(dots, P_ELLIPSIS)) {
      int len = -1;
      int i;
      for (u = tok; u != dots; u = u->next)
        if (u->kind == TK_IDENT) {
          VarScope* v = find_var(u);
          if (v && v->is_pack && len < 0) len = targ_count((TArg*)v->pack);
        }
      if (len < 0) error_tok(dots, "'...' sem um pacote de parametros");
      for (i = 0; i < len; i++) {
        Token* dummy;
        enter_scope();
        for (u = tok; u != dots; u = u->next)
          if (u->kind == TK_IDENT) {
            VarScope* v = find_var(u);
            if (v && v->is_pack) {
              TArg* e = (TArg*)v->pack;
              int k;
              for (k = 0; k < i && e; k++) e = e->next;
              if (e) bind_one(u->name, e);
            }
          }
        if (n >= MAX_BT) error_tok(tok, "tipos demais");
        out[n++] = type_name(&dummy, tok);
        leave_scope();
      }
      tok = end;
    } else {
      if (n >= MAX_BT) error_tok(tok, "tipos demais");
      out[n++] = type_name(&tok, tok);
    }
  }
  *rest = tok->next;
  return n;
}

/* um valor do tipo ty, so para perguntar se ele serve de argumento */
static Node* fake_value(Type* ty, Token* tok) {
  Node* n = new_node(ND_NULL_EXPR, tok);
  if (ty->kind == TY_PTR && ty->is_ref) {
    n->ty = ty->base;
    n->kind = ND_DEREF;   /* referencia: conta como variavel */
    n->lhs = new_node(ND_NULL_EXPR, tok);
    n->lhs->ty = pointer_to(ty->base);
    if (ty->is_ref == 2) n->kind = ND_NULL_EXPR;   /* T&&: valor temporario */
  } else {
    n->ty = ty;
  }
  return n;
}

static int bt_trivial_class(Type* t) {
  t = class_root(t);
  return !(t->is_class && (ctor_head(t) || find_dtor_up(t) || t->has_vptr));
}

static int bt_empty(Type* t) {
  Member* m;
  t = class_root(t);
  if (t->has_vptr) return 0;
  for (m = t->members; m; m = m->next) {
    if (!mem_data(m)) continue;
    if (!m->name && is_struct(m->ty) && bt_empty(m->ty)) continue;   /* base vazia */
    return 0;
  }
  return 1;
}

static int bt_convertible(Type* from, Type* to, Token* tok) {
  if (to->kind == TY_VOID) return from->kind == TY_VOID;
  if (from->kind == TY_VOID) return 0;
  if (to->kind == TY_ARRAY || to->kind == TY_FUNC) return 0;
  return arg_rank(fake_value(from, tok), to) > 0;
}

static int bt_constructible(Type** t, int n, Token* tok) {
  Type* ty = t[0];
  if (ty->kind == TY_VOID || ty->kind == TY_FUNC) return 0;
  if (ty->kind == TY_PTR && ty->is_ref) return n == 2 && bt_convertible(t[1], ty, tok);
  if (ty->kind == TY_ARRAY) return n == 1 && ty->array_len >= 0;
  if (is_struct(ty)) {
    Type* cls = class_root(ty);
    Obj* h = cls->is_class ? ctor_head(cls) : NULL;
    Node* raw[MAX_BT];
    int i;
    if (cls->size < 0) return 0;
    for (i = 1; i < n; i++) raw[i - 1] = fake_value(t[i], tok);
    if (h && pick_fn(h, fake_value(pointer_to(cls), tok), raw, n - 1, tok)) return 1;
    if (n == 1) return !h;
    if (n == 2 && is_struct(raw[0]->ty) && derives_from(raw[0]->ty, cls)) return 1;   /* copia */
    return 0;
  }
  return n == 1 || (n == 2 && bt_convertible(t[1], ty, tok));
}

static Node* type_builtin(Token** rest, Token* tok) {
  Type* t[MAX_BT];
  char name[64];
  int n;
  int v = 0;
  Type* a;
  Type* r;
  int k = tok->len < 63 ? tok->len : 63;
  memcpy(name, tok->loc, (size_t)k);
  name[k] = 0;
  n = type_list(rest, tok->next->next, t);
  if (n < 1) error_tok(tok, "%s precisa de um tipo", name);
  {
    int wi;   /* as perguntas olham por dentro dos tipos */
    for (wi = 0; wi < n; wi++) {
      Type* wt = t[wi];
      while (wt && (wt->kind == TY_PTR || wt->kind == TY_ARRAY) && wt->base) wt = wt->base;
      if (wt && !ph_mode) want(wt, tok);
    }
  }
  a = t[0];
  r = is_struct(a) ? class_root(a) : a;
  if (!strcmp(name, "__is_integral"))
    v = (a->kind == TY_BOOL || a->kind == TY_CHAR || a->kind == TY_SHORT || a->kind == TY_INT || a->kind == TY_LONG ||
         a->kind == TY_LLONG) && !a->evals && !(a->tag_name && !is_struct(a));   /* enum nao e integral */
  else if (!strcmp(name, "__is_class")) v = a->kind == TY_STRUCT;
  else if (!strcmp(name, "__is_union")) v = a->kind == TY_UNION;
  else if (!strcmp(name, "__is_enum")) v = a->kind == TY_ENUM || (is_integer(a) && a->evals != NULL);
  else if (!strcmp(name, "__is_empty")) v = a->kind == TY_STRUCT && bt_empty(a);
  else if (!strcmp(name, "__is_polymorphic") || !strcmp(name, "__has_virtual_destructor"))
    v = is_struct(a) && r->has_vptr && (name[3] == 'i' || find_vslot(r, k_tilde, NULL) != NULL);
  else if (!strcmp(name, "__is_abstract")) {
    VSlot* s;
    if (is_struct(a))
      for (s = r->vslots; s; s = s->next)
        if (!s->fn) v = 1;
  } else if (!strcmp(name, "__is_final")) v = 0;
  else if (!strcmp(name, "__is_same") || !strcmp(name, "__is_same_as")) v = n == 2 && full_sig(t[0]) == full_sig(t[1]);
  else if (!strcmp(name, "__is_base_of"))
    v = n == 2 && a->kind == TY_STRUCT && t[1]->kind == TY_STRUCT && class_root(t[1])->size >= 0 &&
        derives_from(t[1], a) > 0;
  else if (!strcmp(name, "__is_convertible_to") || !strcmp(name, "__is_convertible"))
    v = n == 2 && bt_convertible(t[0], t[1], tok);
  else if (!strcmp(name, "__is_constructible") || !strcmp(name, "__is_nothrow_constructible"))
    v = bt_constructible(t, n, tok);
  else if (!strcmp(name, "__is_trivially_constructible"))
    v = bt_constructible(t, n, tok) && (!is_struct(a) || bt_trivial_class(a));
  else if (!strcmp(name, "__is_assignable") || !strcmp(name, "__is_nothrow_assignable") ||
           !strcmp(name, "__is_trivially_assignable")) {
    Type* dst = a->kind == TY_PTR && a->is_ref ? a->base : a;
    v = n == 2 && !dst->is_const && (a->kind == TY_PTR && a->is_ref ? 1 : is_struct(dst)) &&
        (is_struct(dst) ? (is_struct(t[1]) || (t[1]->kind == TY_PTR && t[1]->is_ref && is_struct(t[1]->base)) ||
                           bt_convertible(t[1], dst, tok))
                        : bt_convertible(t[1], dst, tok));
    if (v && name[5] == 't' && is_struct(dst) && has_copy_assign(dst)) v = 0;
  } else if (!strcmp(name, "__is_trivially_copyable") || !strcmp(name, "__is_trivial") ||
             !strcmp(name, "__is_pod") || !strcmp(name, "__is_standard_layout") ||
             !strcmp(name, "__is_literal_type") || !strcmp(name, "__is_literal") ||
             !strcmp(name, "__is_aggregate") || !strcmp(name, "__has_trivial_constructor") ||
             !strcmp(name, "__has_trivial_copy") || !strcmp(name, "__has_trivial_assign") ||
             !strcmp(name, "__has_trivial_destructor") || !strcmp(name, "__is_trivially_destructible") ||
             !strcmp(name, "__has_nothrow_constructor") || !strcmp(name, "__has_nothrow_copy") ||
             !strcmp(name, "__has_nothrow_assign") || !strcmp(name, "__is_nothrow_destructible") ||
             !strcmp(name, "__has_unique_object_representations"))
    v = a->kind != TY_VOID && a->kind != TY_FUNC && (!is_struct(a) || bt_trivial_class(a));
  else if (!strcmp(name, "__is_destructible")) v = a->kind != TY_VOID && a->kind != TY_FUNC;
  else if (!strcmp(name, "__is_function")) v = a->kind == TY_FUNC;
  else error_tok(tok, "pergunta de tipo que o cc nao conhece: %s", name);
  return new_typed_num(v != 0, ty_bool, tok);
}

/* ---------- C++: objetos globais com construtor ---------- */
typedef struct GInit GInit;
struct GInit {
  GInit* next;
  Obj* var;
  Type* ty;
  Token* from;   /* os argumentos: "(a, b)" ou a expressao depois do '=' ; NULL = sem */
  Token* to;
  int is_eq;
  char* ns;      /* namespace onde a variavel foi declarada: os argumentos sao lidos nele */
};
static GInit* ginits;
static GInit** ginit_tail;

/* A classe pode ficar so zerada? Sem vtable, sem base ou membro para
 * construir, e o construtor sem argumentos e "= default". */
static int trivial_default(Type* cls) {
  Obj* o;
  cls = class_root(cls);
  {
    Member* im;
    for (im = cls->members; im; im = im->next)
      if (im->init_tok) return 0;
  }
  if (cls->has_vptr || member_needs(cls, 0)) return 0;
  if (cls->parent && ctor_head(cls->parent) && !trivial_default(cls->parent)) return 0;
  if (cls->tctor) return 0;
  for (o = ctor_chain(cls); o; o = o->ovl_next)
    if (o->ty->params && !o->ty->params->next) return o->is_trivial;
  return 0;
}

static void add_ginit(Obj* v, Type* ty, Token* from, Token* to, int is_eq) {
  GInit* g;
  if (!from && (!is_struct(ty) || !ctor_head(ty) || trivial_default(ty))) return;
  g = (GInit*)xalloc((int)sizeof(GInit));
  g->var = v;
  g->ty = ty;
  g->from = from;
  g->to = to;
  g->is_eq = is_eq;
  g->ns = ns_name;
  if (!ginits) ginit_tail = &ginits;
  *ginit_tail = g;
  ginit_tail = &g->next;
}

/* junta listas de tokens: tira o EOF do fim da primeira */
static Token* tok_join(Token* a, Token* b) {
  Token* t;
  if (a->kind == TK_EOF) return b;
  for (t = a; t->next->kind != TK_EOF; t = t->next) {}
  t->next = b;
  return a;
}

static Token* txt_tokens(const char* s, Token* ref) {
  return tokenize_string(xstrdup(s), ref->file, ref->line);
}

/* Fim do arquivo: escreve "static void __cxx_ginit() { new (&x) T(args); ... }"
 * com os objetos globais na ordem em que apareceram, e chama essa funcao no
 * comeco do main. Sem main neste arquivo os objetos ficam zerados (aviso). */
static void global_init(void) {
  GInit* g;
  Token* all;
  Token* ref;
  Obj* fn;
  Obj* mainfn;
  VarAttr attr;
  Type* base;
  Token* tok;
  int n = 0;
  if (!ginits) return;
  ref = ginits->var->tok ? ginits->var->tok : new_eof(NULL);
  for (g = ginits; g; g = g->next, n++) {
    char* vn = format("__gv%d", n);
    char* tn = format("__gt%d", n);
    Token* piece;
    vn = intern(vn, (int)strlen(vn));
    tn = intern(tn, (int)strlen(tn));
    push_scope(vn)->var = g->var;
    push_scope(tn)->type_def = class_root(g->ty);
    /* uma funcao para cada objeto, lida no namespace dele */
    all = txt_tokens(format("static void __cxx_gi%d() {", n), ref);
    piece = txt_tokens(format("new (&%s) %s", vn, tn), ref);
    all = tok_join(all, piece);
    if (g->from) {
      /* copia os tokens do valor; "= expr" vira "(expr)" */
      Token head;
      Token* cur = &head;
      Token* u;
      head.next = NULL;
      if (g->is_eq) all = tok_join(all, txt_tokens("(", ref));
      for (u = g->from; u != g->to; u = u->next) {
        Token* c = (Token*)xalloc((int)sizeof(Token));
        *c = *u;
        cur = cur->next = c;
      }
      cur->next = new_eof(ref);
      all = tok_join(all, head.next);
      if (g->is_eq) all = tok_join(all, txt_tokens(")", ref));
    }
    all = tok_join(all, txt_tokens("; }", ref));
    {
      char* save_ns = ns_name;
      Obj* gf;
      char* fname = format("__cxx_gi%d", n);
      ns_name = g->ns;
      memset(&attr, 0, sizeof(attr));
      base = declspec(&tok, all, &attr);
      function(tok, base, &attr);
      gf = find_global(g->ns ? join_name(g->ns, intern(fname, (int)strlen(fname))) : intern(fname, (int)strlen(fname)));
      ns_name = save_ns;
      if (!gf) error_tok(ref, "nao consegui iniciar um objeto global");
      push_scope(intern(fname, (int)strlen(fname)))->var = gf;
    }
  }
  {
    Buf b;
    int i;
    char* t;
    memset(&b, 0, sizeof(b));
    t = "static void __cxx_ginit() {";
    buf_add(&b, t, (int)strlen(t));
    for (i = 0; i < n; i++) {
      t = format(" __cxx_gi%d();", i);
      buf_add(&b, t, (int)strlen(t));
    }
    buf_add(&b, " }", 2);
    buf_byte(&b, 0);
    all = txt_tokens(b.p, ref);
  }
  ginits = NULL;
  memset(&attr, 0, sizeof(attr));
  base = declspec(&tok, all, &attr);
  function(tok, base, &attr);
  fn = find_global(intern("__cxx_ginit", 11));
  mainfn = find_global(intern("main", 4));
  if (fn && mainfn && mainfn->body) {
    Node* call = new_unary(ND_FUNCALL, new_var_node(fn, ref), ref);
    Node* st;
    call->func_ty = fn->ty;
    call->ty = ty_void;
    st = new_unary(ND_EXPR_STMT, call, ref);
    st->next = mainfn->body->body;
    mainfn->body->body = st;
  } else {
    warn_tok(ref, "objeto global com construtor: so e iniciado se o main estiver neste arquivo");
  }
}

/* ---------- C++: templates ---------- */
/* Um template guarda os tokens da declaracao. Cada uso com argumentos novos
 * le esses tokens de novo, com os parametros valendo como typedefs (tipos)
 * ou constantes (valores) num escopo so da instancia. */
static int is_function_decl(Token* tok, Type* base);

/* Quanto o namespace do template serve para quem procura de dentro de ns_name:
 * 3 o mesmo, 2 um de fora (onde ns_name esta contido), 1 global ou trazido
 * por using namespace, 0 outro qualquer. */
static int ns_rank(char* tns) {
  NsName* u;
  int i;
  if (tns == ns_name) return 3;
  if (!tns) return 1;
  for (i = blk_n - 1; i >= 0; i--)
    if (blk_ns[i] == tns) return 2;
  if (ns_name && strncmp(ns_name, tns, strlen(tns)) == 0 && ns_name[strlen(tns)] == '_') return 2;
  for (u = used_ns; u; u = u->next)
    if (u->name == tns) return 1;
  return 0;
}

/* qual_tok: ultimo nome devolvido pelo skip_ns_qual com prefixo; qual_ns: o
 * namespace escrito na frente dele (declarados mais acima) */

/* o template escrito no token t: com "ns::" na frente vale o daquele namespace */
static Tmpl* find_tmpl_tok(Token* t, int is_class) {
  if (!have_tmpl || t->kind != TK_IDENT) return NULL;
  if (t == qual_tok && qual_ns) {
    Tmpl* x;
    for (x = tmpls; x; x = x->next)
      if (x->name == t->name && x->is_class == is_class && x->ns == qual_ns) return x;
  }
  return find_tmpl(t->name, is_class);
}

static Tmpl* find_tmpl(char* name, int is_class) {
  Tmpl* t;
  Scope* sc;
  Tmpl* best = NULL;
  int br = -1;
  if (!have_tmpl) return NULL;
  for (sc = scope; sc; sc = sc->next) {
    VarScope* v;
    for (v = sc->vars[shash(name)]; v; v = v->next)
      if (v->name == name && v->tmpl && ((Tmpl*)v->tmpl)->is_class == is_class) return (Tmpl*)v->tmpl;
  }
  /* templates de mesmo nome em namespaces diferentes: vale o mais proximo */
  for (t = tmpls; t; t = t->next)
    if (t->name == name && t->is_class == is_class) {
      int r = ns_rank(t->ns);
      if (r > br) {
        best = t;
        br = r;
      }
    }
  return best;
}

/* A classe se chama assim? Vale o nome do template para uma instancia. */
static int class_named(Type* cls, char* name) {
  if (!cls || !is_struct(cls)) return 0;
  cls = class_root(cls);
  if (cls->tag_name == name) return 1;
  return cls->tmpl && ((Tmpl*)cls->tmpl)->name == name;
}

static Type* scoped_type(Type* cls, char* name) {
  Type* c;
  if (!cls || !is_struct(cls)) return NULL;
  for (c = class_root(cls); c; c = c->parent ? class_root(c->parent) : NULL) {
    ScopedTy* st;
    Member* bm;
    for (st = (ScopedTy*)c->scoped; st; st = st->next)
      if (st->name == name) return st->ty;
    /* as outras bases (heranca multipla) */
    for (bm = c->members; bm; bm = bm->next)
      if (bm->is_base && !(c->parent && class_root(bm->ty) == class_root(c->parent))) {
        Type* r = scoped_type(bm->ty, name);
        if (r) return r;
      }
    if (c->nxbl && c->size < 0) {
      /* o corpo da classe ainda esta sendo lido: as bases ja sao conhecidas */
      int i;
      for (i = 0; i < c->nxbl; i++) {
        Type* r = scoped_type(c->xbl[i], name);
        if (r) return r;
      }
    }
  }
  return NULL;
}

static void add_scoped(Type* cls, char* name, Type* ty) {
  ScopedTy* st = (ScopedTy*)xalloc((int)sizeof(ScopedTy));
  st->name = name;
  st->ty = ty;
  st->next = (ScopedTy*)cls->scoped;
  cls->scoped = st;
}

static Token* skip_angle(Token* tok);

/* Vec<int> comeca um tipo; Vec<int>::membro e uma expressao, a nao ser que
 * seja o construtor/destrutor (Vec<T>::Vec) ou um tipo de dentro da classe. */
static int tmpl_id_is_type(Token* t) {
  Token* v = skip_angle(t->next);
  Token* n2;
  Token* n3;
  if (!tok_punct(v, P_SCOPE)) return 1;
  n2 = v->next;
  if (tok_punct(n2, '~')) return 1;
  if (n2->kind != TK_IDENT) return 0;
  if (n2->name == t->name || n2->name == k_operator) return 1;
  n3 = n2->next;
  if (is_kw(n2, k_template)) return 1;
  if (tok_punct(n3, '<')) return !tok_punct(skip_angle(n3), '(');   /* X<a>::Y<b>: tipo, a nao ser que seja chamada */
  if (tok_punct(n3, '*') || tok_punct(n3, '&') || tok_punct(n3, P_LAND)) {
    /* X<a>::t && y: declaracao (X<a>::t&& y) ou conta (X<a>::value && outro<b>::value)?
     * Depois do operador, um operando de expressao decide pela conta. */
    Token* n4 = n3->next;
    int operand;
    while (tok_punct(n4, '*') || tok_punct(n4, '&') || tok_punct(n4, P_LAND) || is_kw(n4, k_const)) n4 = n4->next;
    operand = n4->kind == TK_NUM || n4->kind == TK_STR || n4->kind == TK_CHAR || tok_punct(n4, '(') ||
              tok_punct(n4, '!') || tok_punct(n4, '~') || tok_punct(n4, '-') ||
              (n4->kind == TK_IDENT && (tok_punct(n4->next, '<') || tok_punct(n4->next, P_SCOPE) ||
                                        tok_punct(n4->next, '(') || tok_punct(n4->next, '.')));
    if (!operand) return 1;
    {
      Token* r;
      Type* ct = tmpl_type(&r, t);
      if (ph_mode && is_struct(ct) && (ct->tparam || has_ph(ct))) return 0;
      return scoped_type(ct, n2->name) != NULL;
    }
  }
  if (n3->kind == TK_IDENT) return 1;
  if (tok_punct(n3, '{')) return 1;   /* : public X<a>::Base {   ou   X<a>::Tipo{...} */
  if (tok_punct(n3, ')') || tok_punct(n3, '>') || tok_punct(n3, ',')) {
    /* (Vec<int>::x): so a classe sabe se x e um tipo */
    Token* r;
    Type* ct = tmpl_type(&r, t);
    if (ph_mode && is_struct(ct) && (ct->tparam || has_ph(ct))) return 1;   /* num molde: X<T>::tipo */
    return scoped_type(ct, n2->name) != NULL;
  }
  return 0;
}

/* ">>" fechando dois templates: vira dois ">" */
static void split_shr(Token* tok) {
  Token* nt = (Token*)xalloc((int)sizeof(Token));
  *nt = *tok;
  nt->punct = '>';
  nt->loc = tok->loc + 1;
  nt->len = 1;
  tok->punct = '>';
  tok->len = 1;
  tok->next = nt;
}

/* de um '<' ate depois do '>' que o fecha */
/* Um '<' depois de 'prev' abre uma lista de template? Depois de um numero ou
 * de um ')' e uma comparacao (enable_if<0 < N, T>); no comeco e depois de um
 * nome, abre. */
static int lt_opens(Token* prev) {
  if (!prev) return 1;
  if (prev->kind == TK_NUM || prev->kind == TK_CHAR || prev->kind == TK_STR) return 0;
  if (tok_punct(prev, ')') || tok_punct(prev, ']')) return 0;
  return 1;
}

static Token* skip_angle(Token* tok) {
  int d = 0;
  int par = 0;
  Token* prev = NULL;
  for (;; prev = tok, tok = tok->next) {
    if (tok->kind == TK_EOF) error_tok(tok, "falta '>'");
    if (tok_punct(tok, '(') || tok_punct(tok, '[')) par++;
    else if (tok_punct(tok, ')') || tok_punct(tok, ']')) par--;
    if (par) continue;
    if (tok_punct(tok, '<') && lt_opens(prev)) d++;
    else if (tok_punct(tok, P_SHR)) {
      split_shr(tok);
      if (--d == 0) return tok->next;
    } else if (tok_punct(tok, '>')) {
      if (--d == 0) return tok->next;
    }
  }
}

/* pula um valor padrao de parametro de template: ate ',' ou '>' do nivel */
static Token* skip_targ(Token* tok) {
  int d = 0;
  int par = 0;
  Token* prev = NULL;
  for (;; prev = tok, tok = tok->next) {
    if (tok->kind == TK_EOF) error_tok(tok, "falta '>'");
    if (tok_punct(tok, '(') || tok_punct(tok, '[')) par++;
    else if (tok_punct(tok, ')') || tok_punct(tok, ']')) par--;
    if (par) continue;
    if (tok_punct(tok, '<') && lt_opens(prev)) d++;
    else if (tok_punct(tok, P_SHR)) {
      split_shr(tok);
      if (d == 0) return tok;
      d--;
    } else if (tok_punct(tok, '>')) {
      if (d == 0) return tok;
      d--;
    } else if (tok_punct(tok, ',') && d == 0) return tok;
  }
}

/* para em ',' '>' ou '=' do nivel */
static Token* skip_tparam(Token* tok) {
  int d = 0;
  int par = 0;
  Token* prev = NULL;
  for (;; prev = tok, tok = tok->next) {
    if (tok->kind == TK_EOF) error_tok(tok, "falta '>'");
    if (tok_punct(tok, '(') || tok_punct(tok, '[')) par++;
    else if (tok_punct(tok, ')') || tok_punct(tok, ']')) par--;
    if (par) continue;
    if (tok_punct(tok, '<') && lt_opens(prev)) d++;
    else if (tok_punct(tok, P_SHR)) {
      split_shr(tok);
      if (d == 0) return tok;
      d--;
    } else if (tok_punct(tok, '>')) {
      if (d == 0) return tok;
      d--;
    } else if (d == 0 && (tok_punct(tok, ',') || tok_punct(tok, '='))) return tok;
  }
}

/* <typename T, class U = int, int N = 4, class... Ts, template <class> class F>;
 * tok depois do '<'. O tipo de um parametro de valor nao e lido aqui (pode
 * depender dos anteriores): so se acha o nome. */
static TParam* parse_tparams(Token** rest, Token* tok) {
  TParam head;
  TParam* cur = &head;
  head.next = NULL;
  while (!tok_punct(tok, '>')) {
    TParam* p = (TParam*)xalloc((int)sizeof(TParam));
    int simple = (is_kw(tok, k_typename) || is_kw(tok, k_class));
    if (simple) {
      /* typename T::x N  e um valor; typename T / class T / class... T e um tipo */
      Token* a = tok->next;
      if (tok_punct(a, P_ELLIPSIS)) a = a->next;
      if (a->kind == TK_IDENT && !is_keyword(a)) a = a->next;
      simple = tok_punct(a, ',') || tok_punct(a, '>') || tok_punct(a, '=') || tok_punct(a, P_SHR);
    }
    if (is_kw(tok, k_template)) {
      tok = skip_angle(tok->next);
      if (is_kw(tok, k_class) || is_kw(tok, k_typename)) tok = tok->next;
      p->is_type = 1;
      p->is_tt = 1;
      if (tok_punct(tok, P_ELLIPSIS)) {
        p->is_pack = 1;
        tok = tok->next;
      }
      if (tok->kind == TK_IDENT && !is_keyword(tok)) {
        p->name = tok->name;
        tok = tok->next;
      }
    } else if (simple) {
      p->is_type = 1;
      tok = tok->next;
      if (tok_punct(tok, P_ELLIPSIS)) {
        p->is_pack = 1;
        tok = tok->next;
      }
      if (tok->kind == TK_IDENT && !is_keyword(tok)) {
        p->name = tok->name;
        tok = tok->next;
      }
    } else {
      Token* end = skip_tparam(tok);
      Token* last = NULL;
      Token* prev = NULL;
      Token* u;
      int n = 0;
      for (u = tok; u != end; u = u->next) {
        if (tok_punct(u, P_ELLIPSIS)) p->is_pack = 1;
        prev = last;
        last = u;
        n++;
      }
      if (n > 1 && last->kind == TK_IDENT && !is_keyword(last) && !(prev && tok_punct(prev, P_SCOPE)))
        p->name = last->name;
      p->ty_tok = tok;
      tok = end;
    }
    if (tok_punct(tok, '=')) {
      p->def = tok->next;
      tok = skip_targ(tok->next);
    }
    cur = cur->next = p;
    if (!consume(&tok, tok, ',')) break;
  }
  if (tok_punct(tok, P_SHR)) split_shr(tok);
  *rest = skip(tok, '>');
  return head.next;
}

static void bind_one(char* name, TArg* a) {
  VarScope* v;
  if (!name) return;
  v = push_scope(name);
  if (a->obj) {
    v->var = a->obj;
  } else if (a->is_pack) {
    v->is_pack = 1;
    v->pack = a->pack;
  } else if (a->tt) {
    v->tmpl = a->tt;
  } else if (a->ty) {
    v->type_def = a->ty;
  } else {
    v->enum_ty = ty_int;
    v->enum_val = (int)a->val;
  }
}

static void bind_targs(TParam* p, TArg* a) {
  for (; p && a; p = p->next, a = a->next) {
    bind_one(p->name, a);
    if (p->alt && p->alt != p->name) bind_one(p->alt, a);
  }
}

/* Estado do parser que uma instanciacao (feita no meio de outra coisa) nao
 * pode estragar. */
typedef struct {
  Scope* scope;
  int depth;
  char* ns;
  int blk;
  int raw;
  Type* pcls;
  int pkind;
  int lctor;
  int apk, aal, awk, ams;
  char* asec;
  Type* ccls;
  Obj* cfn;
  Obj* locs;
  Node* loop;
  Node* brk;
  Node* sw;
  DtorUse* dtors;
  TempUse* tmps;
  int cond;
  char* alias;
  char* fname;
} PState;

static void st_enter(PState* s, char* ns) {
  s->scope = scope;
  s->depth = scope_depth;
  s->ns = ns_name;
  s->blk = blk_n;
  s->raw = raw_symbol;
  s->pcls = pend_cls;
  s->pkind = pend_kind;
  s->lctor = local_ctor_ok;
  s->apk = at_packed;
  s->aal = at_aligned;
  s->awk = at_weak;
  s->ams = at_msabi;
  s->asec = at_section;
  s->ccls = cur_class;
  s->cfn = cur_fn;
  s->locs = locals;
  s->loop = cur_loop;
  s->brk = cur_brk;
  s->sw = cur_switch;
  s->dtors = dtor_stack;
  s->tmps = temps;
  s->cond = cond_depth;
  s->alias = inst_alias;
  s->fname = inst_fn_name;
  while (scope->next) scope = scope->next;
  scope_depth = 0;
  ns_name = ns;
  blk_n = 0;
  raw_symbol = 0;
  pend_cls = NULL;
  pend_kind = 0;
  local_ctor_ok = 0;
  at_packed = at_aligned = at_weak = at_msabi = 0;
  at_section = NULL;
  cur_class = NULL;
  cur_fn = NULL;
  locals = NULL;
  cur_loop = cur_brk = cur_switch = NULL;
  dtor_stack = NULL;
  temps = NULL;
  cond_depth = 0;
  inst_alias = NULL;
  inst_fn_name = NULL;
}

static void st_leave(PState* s) {
  scope = s->scope;
  scope_depth = s->depth;
  ns_name = s->ns;
  blk_n = s->blk;
  raw_symbol = s->raw;
  pend_cls = s->pcls;
  pend_kind = s->pkind;
  local_ctor_ok = s->lctor;
  at_packed = s->apk;
  at_aligned = s->aal;
  at_weak = s->awk;
  at_msabi = s->ams;
  at_section = s->asec;
  cur_class = s->ccls;
  cur_fn = s->cfn;
  locals = s->locs;
  cur_loop = s->loop;
  cur_brk = s->brk;
  cur_switch = s->sw;
  dtor_stack = s->dtors;
  temps = s->tmps;
  cond_depth = s->cond;
  inst_alias = s->alias;
  inst_fn_name = s->fname;
}

/* (o tipo Soft e declarado mais acima, junto do PState) */
/* Uma tentativa que pode dar erro sem encerrar a compilacao:
 *   Soft sf; soft_in(&sf);
 *   if (SOFT_SET(&sf.jb)) { soft_fail(&sf); ...nao serviu... }
 *   else { ...tenta...; soft_out(&sf); }
 * O estado do parser volta ao que era no soft_in. */
typedef struct {
  SoftBuf jb;
  SoftBuf* old;
  PState ps;
  int idepth;
  int phm;
  int nogt;
  Inst* ilog;
  Obj* ftry;
  int busyn;
  int convb;
} Soft;

static void soft_in(Soft* sf) {
  char* ns = ns_name;
  Scope* sc = scope;
  int depth = scope_depth;
  int blk = blk_n;
  st_enter(&sf->ps, ns);   /* guarda tudo... */
  st_leave(&sf->ps);       /* ...e deixa como estava */
  scope = sc;
  scope_depth = depth;
  blk_n = blk;
  sf->idepth = inst_depth;
  sf->phm = ph_mode;
  sf->nogt = no_gt;
  sf->ilog = inst_log;
  sf->ftry = fn_trying;
  sf->busyn = busy_n;
  sf->convb = conv_busy;
  sf->old = err_soft;
  err_soft = &sf->jb;
}

static void soft_out(Soft* sf) { err_soft = sf->old; }

static void soft_fail(Soft* sf) {
  err_soft = sf->old;
  st_leave(&sf->ps);
  inst_depth = sf->idepth;
  ph_mode = sf->phm;
  no_gt = sf->nogt;
  while (busy_n > sf->busyn) busy_stack[--busy_n]->busy = 0;   /* instancias que estavam no meio */
  conv_busy = sf->convb;
  inst_defer = 0;
  inst_decl_only = 0;
  /* o que ficou pela metade nao existe: classes incompletas saem da lista
   * de instancias, funcoes voltam a nao ter corpo */
  while (inst_log && inst_log != sf->ilog) {
    Inst* in = inst_log;
    Tmpl* t = (Tmpl*)in->tm;
    inst_log = in->log_next;
    if (!in->ty->is_complete) {
      Inst** link = &t->insts;
      while (*link && *link != in) link = &(*link)->next;
      if (*link) *link = in->next;
    }
  }
  while (fn_trying && fn_trying != sf->ftry) {
    Obj* g = fn_trying;
    fn_trying = g->try_next;
    g->is_definition = 0;
    g->body = NULL;
    g->dead = 1;
  }
}

/* a condicao comeca com "tipo nome =" (tipo com namespace ou <...>)? */
static int cond_is_decl(Token* tok) {
  Soft sf;
  VarAttr attr;
  Token* t;
  Type* ty;
  int r;
  if (!is_typename(tok)) return 0;
  if (!tok_punct(tok->next, '(') && !tok_punct(tok->next, P_SCOPE) && !tok_punct(tok->next, '<')) return 1;
  soft_in(&sf);
  if (SOFT_SET(&sf.jb)) {
    soft_fail(&sf);
    return 0;
  }
  memset(&attr, 0, sizeof(attr));
  ty = declspec(&t, tok, &attr);
  t = pointers(t, &ty);
  r = t->kind == TK_IDENT && !is_keyword(t) && (tok_punct(t->next, '=') || tok_punct(t->next, '{'));
  soft_out(&sf);
  return r;
}

/* le uma expressao so para saber o tipo; NULL se nao compila */
static Node* soft_assign(Token* tok) {
  Soft sf;
  Token* dummy;
  Node* n;
  soft_in(&sf);
  if (SOFT_SET(&sf.jb)) {
    soft_fail(&sf);
    return NULL;
  }
  n = assign(&dummy, tok);
  add_type(n);
  soft_out(&sf);
  return n;
}


static Token* skip_targ(Token* tok);

/* valor constante de um argumento de template: a expressao vai ate a ',' ou o '>' */
static long long targ_value(Token** rest, Token* tok) {
  int save = no_gt;
  Node* e;
  if (ph_mode) {
    /* num molde o valor pode depender dos parametros (X<T>::value): se nao
     * der para calcular, fica marcado para conferir depois */
    Soft sf;
    long long v;
    soft_in(&sf);
    if (SOFT_SET(&sf.jb)) {
      soft_fail(&sf);
      no_gt = save;
      ph_dep = 1;
      *rest = skip_targ(tok);
      return PH_DEP_VAL;
    }
    no_gt = 1;
    e = conditional(rest, tok);
    no_gt = save;
    v = eval(e);
    soft_out(&sf);
    return v;
  }
  no_gt = 1;
  e = conditional(rest, tok);
  no_gt = save;
  return eval(e);
}

/* um argumento escrito; o tipo do parametro diz se e tipo, valor ou template */
static TArg* one_targ(Token** rest, Token* tok, TParam* p) {
  TArg* a = (TArg*)xalloc((int)sizeof(TArg));
  int kind = p ? (p->is_tt ? 2 : p->is_type ? 1 : 0)
               : ((is_typename(tok) || (tok_punct(tok, P_SCOPE) && is_typename(tok->next))) ? 1 : 0);
  if (kind == 2) {
    Token* nm = skip_ns_qual(tok, NULL);
    Tmpl* tt = nm->kind == TK_IDENT ? find_tmpl_tok(nm, 1) : NULL;
    if (!tt) error_tok(tok, "esperava o nome de um template");
    a->tt = tt;
    *rest = nm->next;
  } else if (kind == 1) {
    targ_defer = !ph_mode;   /* X<A> como argumento de template nao instancia X<A> */
    a->ty = type_name(rest, tok);
    targ_defer = 0;
  } else {
    a->val = targ_value(rest, tok);
  }
  return a;
}

static int targ_count(TArg* a) {
  int n = 0;
  for (; a; a = a->next) n++;
  return n;
}

static void tm_enter(PState* s, Tmpl* t);

/* Argumentos de um uso: Nome<int, 4, Ts...>. tok depois do '<'. Primeiro a
 * lista como foi escrita (com "X..." repetido para cada elemento do pacote),
 * depois a distribuicao pelos parametros: um para cada, o resto para o pacote,
 * e o valor padrao para os que faltam. Com partial, para nos escritos. */
static TArg* parse_targs(Token** rest, Token* tok, Tmpl* t, int partial) {
  TArg flat;
  TArg* fcur = &flat;
  TArg head;
  TArg* cur = &head;
  TArg* f;
  TParam* p = t->params;
  flat.next = NULL;
  head.next = NULL;
  if (tok_punct(tok, P_SHR)) split_shr(tok);
  while (!tok_punct(tok, '>')) {
    Token* end = skip_targ(tok);
    Token* dots = NULL;
    Token* u;
    for (u = tok; u != end; u = u->next) dots = u;
    if (!dots || !tok_punct(dots, P_ELLIPSIS)) dots = NULL;
    if (dots) {
      int len = -1;
      int ph = 0;
      int i;
      for (u = tok; u != dots; u = u->next)
        if (u->kind == TK_IDENT) {
          VarScope* v = find_var(u);
          if (v && v->is_pack && len < 0) len = targ_count((TArg*)v->pack);
        }
      if (len < 0) error_tok(dots, "'...' sem um pacote de parametros");
      for (i = 0; i < len; i++) {
        TArg* a;
        Token* dummy;
        enter_scope();
        for (u = tok; u != dots; u = u->next)
          if (u->kind == TK_IDENT) {
            VarScope* v = find_var(u);
            if (v && v->is_pack) {
              TArg* e = (TArg*)v->pack;
              int k;
              for (k = 0; k < i && e; k++) e = e->next;
              if (!e) error_tok(u, "pacotes de tamanhos diferentes");
              if (e->pack_ph) ph = 1;
              bind_one(u->name, e);
            }
          }
        a = one_targ(&dummy, tok, p);
        a->pack_ph = ph;
        leave_scope();
        fcur = fcur->next = a;
      }
      tok = end;
    } else {
      fcur = fcur->next = one_targ(&tok, tok, p);
    }
    if (p && !p->is_pack) p = p->next;
    if (tok_punct(tok, P_SHR)) split_shr(tok);
    if (!tok_punct(tok, '>')) tok = skip(tok, ',');
    if (tok_punct(tok, P_SHR)) split_shr(tok);
  }
  *rest = tok->next;
  f = flat.next;
  for (p = t->params; p; p = p->next) {
    TArg* a;
    if (p->is_pack) {
      a = (TArg*)xalloc((int)sizeof(TArg));
      a->is_pack = 1;
      a->pack = f;
      f = NULL;
    } else if (f) {
      a = (TArg*)xalloc((int)sizeof(TArg));
      *a = *f;
      a->next = NULL;
      f = f->next;
    } else {
      Token* dummy;
      PState dps;
      int save_ph = ph_mode;
      if (partial) break;
      if (!p->def) error_tok(tok, "faltam argumentos para o template '%s'", t->name);
      /* o valor padrao e lido no lugar do template (namespace e escopo dele) */
      tm_enter(&dps, t);
      ph_mode = save_ph;
      enter_scope();
      bind_targs(t->params, head.next);
      a = one_targ(&dummy, p->def, p);
      leave_scope();
      st_leave(&dps);
    }
    cur = cur->next = a;
  }
  if (f) error_tok(tok, "argumentos demais para o template '%s'", t->name);
  return head.next;
}

static void key_args(Buf* b, TArg* a) {
  char tmp[40];
  for (; a; a = a->next) {
    if (a->is_pack) {
      buf_add(b, "_P", 2);
      key_args(b, a->pack);
      buf_add(b, "_E", 2);
    } else if (a->tt) {
      Tmpl* tt = (Tmpl*)a->tt;
      buf_add(b, "_M", 2);
      if (tt->owner && tt->owner->tag_name) buf_add(b, tt->owner->tag_name, (int)strlen(tt->owner->tag_name));
      buf_add(b, tt->name, (int)strlen(tt->name));
    } else if (a->ty) {
      buf_add(b, "_T", 2);
      sig_type(b, a->ty);
    } else {
      if (a->val < 0) sprintf(tmp, "_Vn%lld", -a->val);
      else sprintf(tmp, "_V%lld", a->val);
      buf_add(b, tmp, (int)strlen(tmp));
    }
  }
}

static char* tmpl_key(Tmpl* t, TArg* a) {
  Buf b;
  memset(&b, 0, sizeof(b));
  if (t->owner && t->owner->tag_name) {   /* template de dentro de classe: Classe_Nome... */
    buf_add(&b, t->owner->tag_name, (int)strlen(t->owner->tag_name));
    buf_byte(&b, '_');
  }
  buf_add(&b, t->name, (int)strlen(t->name));
  if (t->ovl) {   /* dois templates de funcao com o mesmo nome dao simbolos diferentes */
    char tmp[24];
    sprintf(tmp, "_o%d", t->ovl);
    buf_add(&b, tmp, (int)strlen(tmp));
  }
  key_args(&b, a);
  return intern(b.p, b.len);
}

static int args_ph(TArg* a);

/* o tipo depende de um parametro ainda sem valor (deducao)? */
static int has_ph(Type* t) {
  if (!t) return 0;
  if (t->tparam) return 1;
  if (t->kind == TY_PTR || t->kind == TY_ARRAY) return has_ph(t->base);
  if (is_struct(t) && t->tmpl && ((Tmpl*)t->tmpl)->tt_ph) return 1;
  if (is_struct(t) && t->targs && t->size < 0 && !t->is_complete) return args_ph((TArg*)t->targs);
  return 0;
}

static int args_ph(TArg* a) {
  for (; a; a = a->next) {
    if (a->pack_ph) return 1;
    if (a->is_pack && args_ph(a->pack)) return 1;
    if (a->ty && has_ph(a->ty)) return 1;
    /* valor que depende dos parametros do molde */
    if (!a->ty && !a->tt && !a->is_pack && a->val >= PH_BASE && a->val <= PH_DEP_VAL) return 1;
  }
  return 0;
}

static void st_enter(PState* s, char* ns);
static void st_leave(PState* s);

/* como st_enter, mas um template de dentro de classe volta ao escopo dela */
static void tm_enter(PState* s, Tmpl* t) {
  st_enter(s, t->ns);
  if (t->sc) scope = t->sc;
}

static Tmpl* class_tmpl(Type* cls, char* name) {
  Type* c;
  if (!cls || !is_struct(cls)) return NULL;
  for (c = class_root(cls); c; c = c->parent ? class_root(c->parent) : NULL) {
    Tmpl* t;
    Member* bm;
    for (t = (Tmpl*)c->mtmpls; t; t = t->mnext)
      if (t->name == name) return t;
    /* as outras bases (heranca multipla) */
    for (bm = c->members; bm; bm = bm->next)
      if (bm->is_base && !(c->parent && class_root(bm->ty) == class_root(c->parent))) {
        t = class_tmpl(bm->ty, name);
        if (t) return t;
      }
  }
  return NULL;
}

/* Num molde, X<T>::tipo e decltype(expr com T) nao tem valor ainda: um tipo
 * que so diz "depende dos parametros". Nao serve para deduzir; quem casa o
 * molde confere essa parte depois, ja com os parametros valendo. */
static Type* dep_type(void) {
  Type* t = struct_type();
  t->kind = TY_STRUCT;
  t->size = -1;
  t->tparam = DEP_TPARAM;
  t->tag_name = intern("?dep", 4);
  ph_dep = 1;
  return t;
}

/* Depois de um tipo de classe: ::Tipo, ::Modelo<args> e ::template Modelo<args>,
 * quantas vezes vierem. Para no construtor (Classe::Classe) e no que nao e tipo. */
static Type* scope_suffix(Token** rest, Token* tok, Type* ty) {
  while (is_struct(ty) && tok_punct(tok, P_SCOPE)) {
    Token* nm = tok->next;
    Tmpl* mt;
    Type* st;
    if (!ph_mode) want(ty, tok);
    if (is_kw(nm, k_template)) nm = nm->next;
    if (ph_mode && nm->kind == TK_IDENT && (ty->tparam || has_ph(ty))) {
      /* T::tipo, X<T>::tipo, X<T>::Y<U>::tipo num molde */
      tok = nm->next;
      if (tok_punct(tok, '<')) tok = skip_angle(tok);
      ty = dep_type();
      continue;
    }
    if (nm->kind != TK_IDENT || class_named(ty, nm->name)) break;
    mt = tok_punct(nm->next, '<') ? class_tmpl(ty, nm->name) : NULL;
    if (mt && mt->is_class) {
      ty = tmpl_apply(mt, parse_targs(&tok, nm->next->next, mt, 0), nm);
      continue;
    }
    st = scoped_type(ty, nm->name);
    if (!st) break;
    ty = st;
    tok = nm->next;
  }
  *rest = tok;
  return ty;
}

static void add_lazy(Obj* fn, Type* ty, Token* at) {
  Lazy* l = (Lazy*)xalloc((int)sizeof(Lazy));
  l->fn = fn;
  l->ty = ty;
  l->at = at;
  l->sc = scope;
  l->ns = ns_name;
  l->next = lazies;
  lazies = l;
}

/* Fim do arquivo: compila os corpos de metodo de instancia que alguem usou
 * (ou que estao numa vtable), ate nao aparecer mais nenhum. */
static void run_lazy(Lazy* l) {
  PState ps;
  l->done = 1;
  if (l->fn->body) return;
  st_enter(&ps, l->ns);
  scope = l->sc;
  inst_depth++;
  if (l->ty) {
    Type* op = l->fn->ty->params;
    Type* np = l->ty->params;
    for (; op && np; op = op->next, np = np->next)
      if (!np->def_tok) np->def_tok = op->def_tok;
    l->fn->ty = l->ty;
  }
  parse_fn_body(l->at, l->fn);
  inst_depth--;
  st_leave(&ps);
}

/* Corpo de um metodo de instancia de template, compilado no fim do arquivo.
 * O cc marca como usado mais do que o C++ exige (o que aparece dentro de um
 * decltype, o que uma vtable cita); se um corpo desses nao compila -- o caso
 * tipico e unique_ptr<T> com T que este arquivo so declara -- ele fica sem
 * corpo, e so falta no link se alguem chamar de verdade. */
static void run_lazy_soft(Lazy* l) {
  Soft sf;
  soft_in(&sf);
  if (SOFT_SET(&sf.jb)) {
    soft_fail(&sf);
    l->fn->body = NULL;
    l->fn->is_definition = 0;
    if (opt_trace_soft) fprintf(stderr, "    corpo de %s nao compilou: fica sem definicao\n", l->fn->name);
    return;
  }
  run_lazy(l);
  soft_out(&sf);
}

static void run_lazies(void) {
  int again = 1;
  while (again) {
    Lazy* l;
    again = 0;
    for (l = lazies; l; l = l->next) {
      if (l->done || !(l->fn->used || l->fn->vslot)) continue;
      again = 1;
      if (opt_cpp && l->fn->method_cls && class_root(l->fn->method_cls)->tmpl) run_lazy_soft(l);
      else run_lazy(l);
    }
  }
}

/* o corpo desta funcao esta esperando uso? Compila agora (constexpr avaliado). */
static void force_body(Obj* fn) {
  Lazy* l;
  if (fn->body) return;
  for (l = lazies; l; l = l->next)
    if (l->fn == fn && !l->done) {
      run_lazy(l);
      return;
    }
}

/* Uma definicao de membro fora da classe, para a instancia de argumentos as:
 * declara a funcao (o corpo espera) ou define a variavel static. */
/* quantos parametros tem a funcao declarada a partir de start (Nome(...) ou
 * Classe<...>::Nome(...)); em *nm, o token do nome */
static int fn_arity(Token* start, Token** nm) {
  Token* u;
  Token* prev = NULL;
  int n = 0;
  int par = 0;
  int ang = 0;
  *nm = NULL;
  for (u = start;; prev = u, u = u->next) {
    if (u->kind == TK_EOF || tok_punct(u, ';') || tok_punct(u, '{')) return -1;
    if (is_kw(u, k_operator)) {
      Type* cv;
      Token* r;
      *nm = operator_name(&r, u, &cv);
      u = r;
      break;
    }
    if (tok_punct(u, '(')) {
      if (par == 0 && prev && prev->kind == TK_IDENT && !is_keyword(prev) && !tok_is(prev, "decltype") &&
          !tok_is(prev, "alignas")) {
        *nm = prev;
        break;
      }
      par++;   /* parenteses de decltype(...), __attribute__((...)) */
    } else if (tok_punct(u, ')')) {
      par--;
    }
  }
  par = 0;
  if (!tok_punct(u, '(')) return -1;
  u = u->next;
  if (tok_punct(u, ')') || (is_kw(u, k_void) && tok_punct(u->next, ')'))) return 0;
  n = 1;
  for (prev = NULL;; prev = u, u = u->next) {
    if (u->kind == TK_EOF) return -1;
    if (tok_punct(u, '(') || tok_punct(u, '[')) par++;
    else if (tok_punct(u, ')') || tok_punct(u, ']')) {
      if (par == 0) return n;
      par--;
    } else if (par == 0 && tok_punct(u, '<') && lt_opens(prev)) ang++;
    else if (par == 0 && tok_punct(u, '>') && ang > 0) ang--;
    else if (par == 0 && tok_punct(u, P_SHR) && ang > 0) ang -= ang > 1 ? 2 : 1;
    else if (par == 0 && ang == 0 && tok_punct(u, ',')) n++;
  }
}

static void inst_memdef(MemDef* d, TArg* as, Type* cls) {
  VarAttr attr;
  Type* base;
  Token* tok;
  Scope* save_scope = scope;
  Type* save_cc = cur_class;
  /* a definicao enxerga o corpo da classe (tipos e templates de dentro dela) */
  if (cls && cls->cscope) scope = (Scope*)cls->cscope;
  cur_class = cls;
  enter_scope();
  bind_targs(d->params, as);
  if (d->mparams) {
    /* O membro e um template: a definicao da o corpo (e os nomes dos
     * parametros) ao template declarado na classe com o mesmo nome, o mesmo
     * numero de parametros de template e de funcao. */
    Token* nm;
    int ar = fn_arity(d->start, &nm);
    Tmpl* mt;
    Tmpl* pick = NULL;
    int np = 0;
    TParam* q;
    for (q = d->mparams; q; q = q->next) np++;
    for (mt = nm ? (Tmpl*)cls->mtmpls : NULL; mt; mt = mt->mnext) {
      Token* dn;
      int n2 = 0;
      if (mt->is_class || mt->has_def) continue;
      if (mt->name != nm->name && !(mt->is_ctor && class_named(cls, nm->name))) continue;
      for (q = mt->params; q; q = q->next) n2++;
      if (n2 != np || fn_arity(mt->start, &dn) != ar) continue;
      pick = mt;   /* a lista esta de tras para frente: fica o declarado primeiro */
    }
    if (pick) {
      TParam* dp = d->mparams;
      for (q = pick->params; q && dp; q = q->next, dp = dp->next) q->alt = dp->name;
      pick->decl_start = pick->start;
      pick->start = d->start;
      pick->sc = scope;
      pick->has_def = 1;
    }
    scope = save_scope;
    scope_depth--;
    cur_class = save_cc;
    return;
  }
  memset(&attr, 0, sizeof(attr));
  base = declspec(&tok, d->start, &attr);
  if (is_function_decl(tok, base)) {
    Type* ty = declarator(&tok, tok, base);
    Type* cls = pend_cls;
    int kind = pend_kind;
    Obj* fn;
    pend_cls = NULL;
    pend_kind = 0;
    if (!ty->name) error_tok(tok, "funcao sem nome");
    fn = declare_function(ty, &attr, ty->name);
    fn->is_static = 1;
    if (cls) {
      fn->method_cls = cls;
      fn->method_kind = kind;
    }
    if (!tok_punct(tok, ';')) add_lazy(fn, ty, tok);
  } else {
    attr.is_static = 1;
    global_variable(tok, base, &attr, 1);
  }
  leave_scope();
  scope = save_scope;
  cur_class = save_cc;
}

#define MAX_TPARAMS 16

/* o que cada parametro do molde ficou valendo */
typedef struct {
  Type* ty[MAX_TPARAMS];
  Tmpl* tt[MAX_TPARAMS];   /* parametro que e um template: qual ficou valendo */
  long long val[MAX_TPARAMS];
  int vset[MAX_TPARAMS];
  TArg* pack[MAX_TPARAMS];
  int pset[MAX_TPARAMS];
} Bind;

/* a lista com os pacotes abertos, um argumento por no */
static TArg* flat_args(TArg* a) {
  TArg head;
  TArg* cur = &head;
  head.next = NULL;
  for (; a; a = a->next) {
    if (a->is_pack) {
      TArg* e = flat_args(a->pack);
      cur->next = e;
      while (cur->next) cur = cur->next;
    } else {
      TArg* c = (TArg*)xalloc((int)sizeof(TArg));
      *c = *a;
      c->next = NULL;
      cur = cur->next = c;
    }
  }
  return head.next;
}

static int unify_x(Type* p, Type* a, Bind* b);

/* lista de argumentos do molde contra a lista real */
static int unify_lists(TArg* x, TArg* y, Bind* b) {
  x = flat_args(x);
  y = flat_args(y);
  for (; x; x = x->next) {
    if (x->pack_ph) {
      /* Resto...: fica com tudo o que sobrou */
      int i;
      if (x->next) return 0;
      if (x->ty && x->ty->tparam) i = x->ty->tparam - 1;
      else if (!x->ty && !x->tt && x->val >= PH_BASE && x->val < PH_BASE + MAX_TPARAMS) i = (int)(x->val - PH_BASE);
      else return 0;
      b->pack[i] = y;
      b->pset[i] = 1;
      return 1;
    }
    if (!y) return 0;
    if (x->tt || y->tt) {
      if (x->tt != y->tt) return 0;
    } else if (x->ty) {
      if (!y->ty || !unify_x(x->ty, y->ty, b)) return 0;
    } else {
      if (y->ty) return 0;
      if (x->val == PH_DEP_VAL) {
        /* valor que depende dos parametros: segunda fase */
      } else if (x->val >= PH_BASE && x->val < PH_BASE + MAX_TPARAMS) {
        int i = (int)(x->val - PH_BASE);
        if (b->vset[i] && b->val[i] != y->val) return 0;
        b->vset[i] = 1;
        b->val[i] = y->val;
      } else if (x->val != y->val) {
        return 0;
      }
    }
    y = y->next;
  }
  return y == NULL;
}

/* Casa o molde p de uma especializacao com o argumento a, sem conversao:
 * const T so casa com const, T* so com ponteiro, e o mesmo T tem que dar o
 * mesmo tipo todas as vezes. */
static int unify_x(Type* p, Type* a, Bind* b) {
  if (p->tparam == DEP_TPARAM) return 1;   /* conferido na segunda fase */
  if (p->tparam) {
    int i = p->tparam - 1;
    if ((p->is_const && !a->is_const) || (p->is_volatile && !a->is_volatile)) return 0;
    if (p->is_const || p->is_volatile) {
      /* const T contra const volatile X: T fica volatile X */
      int kc = a->is_const && !p->is_const;
      int kv = a->is_volatile && !p->is_volatile;
      a = unqual(a);
      if (kc || kv) {
        a = copy_type(a);
        a->is_const = kc;
        a->is_volatile = kv;
      }
    }
    if (is_struct(a) && !a->is_const && !a->is_volatile) a = class_root(a);
    if (b->ty[i]) return full_sig(b->ty[i]) == full_sig(a);
    b->ty[i] = a;
    return 1;
  }
  if (p->kind == TY_PTR) {
    if (a->kind != TY_PTR || p->is_ref != a->is_ref) return 0;
    if (!p->is_ref && p->is_const != a->is_const) return 0;
    return unify_x(p->base, a->base, b);
  }
  if (p->kind == TY_ARRAY) {
    if (a->kind != TY_ARRAY) return 0;
    return unify_x(p->base, a->base, b);
  }
  if (is_struct(p) && p->tmpl && ((Tmpl*)p->tmpl)->tt_ph) {
    /* F<Ts...> com F parametro: F fica sendo o template do argumento */
    Type* c = is_struct(a) ? class_root(a) : NULL;
    int i = ((Tmpl*)p->tmpl)->tt_ph - 1;
    if (!c || !c->tmpl || p->is_const != a->is_const) return 0;
    if (b->tt[i] && b->tt[i] != (Tmpl*)c->tmpl) return 0;
    b->tt[i] = (Tmpl*)c->tmpl;
    return unify_lists((TArg*)p->targs, (TArg*)c->targs, b);
  }
  if (is_struct(p) && p->tmpl && has_ph(p)) {
    Type* c = is_struct(a) ? class_root(a) : NULL;
    if (!c || c->tmpl != p->tmpl || p->is_const != a->is_const) return 0;
    return unify_lists((TArg*)p->targs, (TArg*)c->targs, b);
  }
  return full_sig(p) == full_sig(a);
}

/* Liga os parametros de um molde a tipos-marca (deducao e especializacao):
 * tipo -> struct vazia com tparam; valor -> PH_BASE + indice; pacote -> um
 * pacote de um elemento so, marcado. */
static void bind_placeholders(TParam* p, Token* at) {
  int np = 0;
  for (; p; p = p->next, np++) {
    if (np >= MAX_TPARAMS) error_tok(at, "parametros de template demais");
    if (!p->name) continue;
    if (p->is_tt) {
      /* template como parametro (template <class...> class F): uma marca
       * que aceita qualquer lista de argumentos; F<Ts...> casa com X<a, b> */
      Tmpl* pt = (Tmpl*)xalloc((int)sizeof(Tmpl));
      TParam* pp = (TParam*)xalloc((int)sizeof(TParam));
      pp->is_type = 1;
      pp->is_pack = 1;
      pt->name = p->name;
      pt->is_class = 1;
      pt->params = pp;
      pt->tt_ph = np + 1;
      push_scope(p->name)->tmpl = pt;
      continue;
    }
    if (p->is_type) {
      Type* ph = struct_type();
      ph->kind = TY_STRUCT;
      ph->size = -1;
      ph->tparam = np + 1;
      ph->tag_name = p->name;
      if (p->is_pack) {
        VarScope* v = push_scope(p->name);
        TArg* e = (TArg*)xalloc((int)sizeof(TArg));
        e->ty = ph;
        e->pack_ph = 1;
        v->is_pack = 1;
        v->pack = e;
      } else {
        push_scope(p->name)->type_def = ph;
      }
    } else if (p->is_pack) {
      /* pacote de valores (size_t... I): um elemento-marca */
      VarScope* v = push_scope(p->name);
      TArg* e = (TArg*)xalloc((int)sizeof(TArg));
      e->val = PH_BASE + np;
      e->pack_ph = 1;
      v->is_pack = 1;
      v->pack = e;
    } else {
      VarScope* v = push_scope(p->name);
      v->enum_ty = ty_int;
      v->enum_val = PH_BASE + np;
    }
  }
}

/* A especializacao sp serve para os argumentos as? Em *out, o valor de cada
 * parametro dela. */
static int match_spec(Tmpl* t, Spec* sp, TArg* as, TArg** out) {
  PState ps;
  Bind b;
  int i;
  TParam* p;
  TArg* pat;
  TArg head;
  TArg* cur = &head;
  Token* dummy;
  Soft sf;
  volatile int dep = 0;
  memset(&b, 0, sizeof(b));
  soft_in(&sf);
  if (SOFT_SET(&sf.jb)) {
    soft_fail(&sf);
    return 0;
  }
  tm_enter(&ps, t);
  enter_scope();
  bind_placeholders(sp->params, sp->start);
  ph_mode++;
  ph_dep = 0;
  pat = parse_targs(&dummy, sp->args, t, 0);
  ph_mode--;
  dep = ph_dep;
  leave_scope();
  st_leave(&ps);
  soft_out(&sf);
  if (!unify_lists(pat, as, &b)) return 0;
  head.next = NULL;
  for (p = sp->params, i = 0; p; p = p->next, i++) {
    TArg* a = (TArg*)xalloc((int)sizeof(TArg));
    if (p->is_tt) {
      if (!b.tt[i]) return 0;
      a->tt = b.tt[i];
    } else if (p->is_pack) {
      if (!b.pset[i]) return 0;
      a->is_pack = 1;
      a->pack = b.pack[i];
    } else if (p->is_type) {
      if (!b.ty[i]) return 0;
      a->ty = b.ty[i];
    } else {
      if (!b.vset[i]) return 0;
      a->val = b.val[i];
    }
    cur = cur->next = a;
  }
  if (dep) {
    /* Segunda fase: o molde tinha parte que so se calcula com os parametros
     * valendo (decltype, X<T>::tipo, X<T>::value). Le o molde de novo, agora
     * de verdade; se der erro ou algum argumento nao bater, nao casa. */
    Soft s2;
    TArg* x;
    TArg* y;
    soft_in(&s2);
    if (SOFT_SET(&s2.jb)) {
      soft_fail(&s2);
      return 0;
    }
    tm_enter(&ps, t);
    enter_scope();
    bind_targs(sp->params, head.next);
    pat = parse_targs(&dummy, sp->args, t, 0);
    leave_scope();
    st_leave(&ps);
    soft_out(&s2);
    for (x = flat_args(pat), y = flat_args(as); x && y; x = x->next, y = y->next) {
      if (x->tt || y->tt) {
        if (x->tt != y->tt) return 0;
      } else if (x->ty || y->ty) {
        if (!x->ty || !y->ty || full_sig(x->ty) != full_sig(y->ty)) return 0;
      } else if (x->val != y->val) {
        return 0;
      }
    }
    if (x || y) return 0;
  }
  *out = head.next;
  return 1;
}

/* duas listas de argumentos escritas com os mesmos tokens, ate o '>' que fecha? */
static int same_targ_text(Token* a, Token* b) {
  int d = 0;
  for (;; a = a->next, b = b->next) {
    if (a->kind == TK_EOF || b->kind == TK_EOF) return 0;
    if (a->len != b->len || memcmp(a->loc, b->loc, (size_t)a->len) != 0) return 0;
    if (tok_punct(a, '<')) d++;
    else if (tok_punct(a, '>')) {
      if (d == 0) return 1;
      d--;
    }
  }
}

static Type* inst_class(Tmpl* t, TArg* as, Token* at) {
  char* key = tmpl_key(t, as);
  int decl_only = inst_decl_only;   /* typedef X<A> nome: so o tipo, o corpo fica para o primeiro uso */
  int save_convb = 0;
  Inst* in;
  PState ps;
  Type* ty;
  Token* tagtok;
  Token* mt;
  Token* rest;
  MemDef* d;
  Spec* best = NULL;
  TArg* bargs = NULL;
  inst_decl_only = 0;
  for (in = t->insts; in; in = in->next)
    if (in->key == key) break;
  if (in && decl_only) return in->ty;
  if (in) {
    /* ja pedida. Se na epoca o template so tinha a declaracao (template
     * <class T> class X;) e agora tem corpo, e a hora de preencher. */
    if (in->ty->is_complete || in->busy || (!t->has_body && !t->specs)) return in->ty;
    ty = in->ty;
  } else {
    if (inst_depth > 60) error_tok(at, "templates aninhados demais em '%s'", t->name);
    ty = struct_type();
    ty->kind = TY_STRUCT;
    ty->size = -1;
    ty->is_class = 1;
    ty->tag_name = key;
    ty->tmpl = t;
    ty->targs = as;
    in = (Inst*)xalloc((int)sizeof(Inst));
    in->key = key;
    in->ty = ty;
    in->next = t->insts;
    t->insts = in;
    in->tm = t;
    in->log_next = inst_log;
    inst_log = in;
    if ((!t->has_body && !t->specs) || decl_only) {
      /* so declarado ate aqui: o tipo existe, incompleto */
      PState ps0;
      tm_enter(&ps0, t);
      push_scope(key)->type_def = ty;
      st_leave(&ps0);
      return ty;
    }
  }
  in->busy = 1;
  save_convb = conv_busy;
  conv_busy = 0;   /* o corpo de uma classe (um traco de tipo, por exemplo) nao herda a trava de quem pediu */
  if (busy_n < 256) busy_stack[busy_n++] = in;
  {
    /* especializacao parcial que casa com os argumentos: a de menos
     * parametros (a mais especifica), senao o template geral */
    Spec* sp;
    int bn = 9999;
    for (sp = t->specs; sp; sp = sp->next) {
      TArg* o;
      TParam* q;
      int n = 0;
      if (!match_spec(t, sp, as, &o)) continue;
      for (q = sp->params; q; q = q->next) n++;
      if (n < bn) {
        best = sp;
        bargs = o;
        bn = n;
      }
    }
  }
  tm_enter(&ps, t);
  inst_depth++;
  /* o nome da instancia (Vetor_Ti) vale como tipo no arquivo todo: o texto
   * que o cc escreve para a copia e a atribuicao usa esse nome */
  push_scope(key)->type_def = ty;
  enter_scope();
  if (best) bind_targs(best->params, bargs);
  else bind_targs(t->params, as);
  tagtok = best ? best->start->next : t->start->next;
  mt = named_tok(tagtok, key);
  mt->next = best ? skip_angle(tagtok->next) : tagtok->next;
  push_tag(mt, ty);
  inst_alias = t->name;
  class_decl(&rest, mt, best ? best->is_st : t->is_st);
  inst_alias = NULL;
  /* membros definidos fora: os escritos para esta especializacao (mesma
   * lista entre < >), ou, no template geral, os que nao sao de nenhuma */
  for (d = t->defs; d; d = d->next) {
    Spec* sp;
    Spec* of = NULL;
    for (sp = t->specs; sp && !of; sp = sp->next)
      if (d->args && same_targ_text(d->args, sp->args)) of = sp;
    if (of == best) inst_memdef(d, best ? bargs : as, ty);
  }
  leave_scope();
  inst_depth--;
  st_leave(&ps);
  in->busy = 0;
  conv_busy = save_convb;
  if (busy_n > 0 && busy_stack[busy_n - 1] == in) busy_n--;
  return ty;
}

/* ty e uma instancia de template ainda incompleta: tenta preencher agora */
static void need_complete(Type* ty, Token* tok) {
  Type* r = class_root(ty);
  Soft sf;
  if (opt_trace_soft) fprintf(stderr, "    completar %s: tmpl=%d completo=%d ph=%d\n", r->tag_name ? r->tag_name : "?", r->tmpl != NULL, r->is_complete, has_ph(r));
  if (!r->tmpl || r->is_complete || has_ph(r)) return;
  /* e so uma tentativa: se ainda nao da (falta algo que o cc nao sabe), o
   * tipo continua incompleto e o erro aparece so se alguem precisar dele */
  soft_in(&sf);
  if (SOFT_SET(&sf.jb)) {
    soft_fail(&sf);
    return;
  }
  inst_class((Tmpl*)r->tmpl, (TArg*)r->targs, tok);
  soft_out(&sf);
  if (opt_trace_soft && !r->is_complete) {
    int i;
    fprintf(stderr, "    ...nao completou %.60s; em andamento:", r->tag_name);
    for (i = 0; i < busy_n; i++) fprintf(stderr, " %.40s", busy_stack[i]->key);
    fprintf(stderr, "\n");
  }
}

/* o tipo vai ser usado por dentro (tamanho, membros): se e uma instancia que
 * ficou so declarada, e a hora de preencher */
static void want(Type* ty, Token* tok) {
  if (opt_cpp && have_tmpl && ty && is_struct(ty) && ty->size < 0) need_complete(ty, tok);
}

/* Nome<args> onde Nome e um template de classe; tok no nome. */
static Type* tmpl_type(Token** rest, Token* tok) {
  Tmpl* t = find_tmpl_tok(tok, 1);
  return tmpl_apply(t, parse_targs(rest, tok->next->next, t, 0), tok);
}

/* template de classe (ou apelido) com os argumentos ja lidos */
static Type* tmpl_apply(Tmpl* t, TArg* as, Token* tok) {
  int defer = inst_defer;
  inst_defer = 0;
  if (t->alias) {
    /* apelido: le o tipo com os parametros valendo os argumentos */
    PState ps;
    Token* dummy;
    Type* r;
    tm_enter(&ps, t);
    enter_scope();
    bind_targs(t->params, as);
    r = type_name(&dummy, t->alias);
    leave_scope();
    st_leave(&ps);
    return r;
  }
  inst_decl_only = defer;
  if (args_ph(as) || t->tt_ph) {
    inst_decl_only = 0;
    /* dentro de uma deducao: so o molde, sem instanciar */
    Type* pt = struct_type();
    pt->kind = TY_STRUCT;
    pt->size = -1;
    pt->tag_name = t->name;
    pt->tmpl = t;
    pt->targs = as;
    return pt;
  }
  return inst_class(t, as, tok);
}

/* Casa o tipo de um parametro (com T, T*, Vec<T>...) com o do argumento e
 * anota em bound o valor de cada T. */
static int unify_lv;   /* o argumento que esta sendo casado e uma variavel (nao um temporario) */
static int deduce_noargs;   /* deduce para f<T> usado como valor (ponteiro de funcao) */
static long long* unify_vals;   /* T (&a)[N]: o N tirado do tamanho do array do argumento */
static TArg** unify_packs;      /* f(Lista<Ts...>): o pacote Ts tirado dos argumentos de Lista */

static int unify(Type* p, Type* a, Type** bound) {
  if (p->kind == TY_PTR && p->is_ref == 2 && p->base->tparam && p->base->tparam != DEP_TPARAM &&
      !p->base->is_const && unify_lv && a->kind != TY_ARRAY && a->kind != TY_FUNC) {
    /* T&& com uma variavel: T vira "X&" (a referencia de repasse do C++), e T&& colapsa em X& */
    int i = p->base->tparam - 1;
    if (!bound[i]) {
      Type* r = pointer_to(is_struct(a) ? class_root(a) : a);
      r->is_ref = 1;
      bound[i] = r;
    }
    return 1;
  }
  if (p->kind == TY_PTR && p->is_ref) p = p->base;
  if (p->tparam == DEP_TPARAM) return 1;
  if (p->mp_cls) {
    /* E T::* so casa com um ponteiro para membro da mesma classe; E sai do tipo do campo */
    if (a->kind == TY_PTR && a->is_ref) a = a->base;
    if (!a->mp_cls || class_root(a->mp_cls) != class_root(p->mp_cls)) return 0;
    return unify(p->mp_ty, a->mp_ty, bound);
  }
  if (p->kind == TY_ARRAY) {
    /* T (&a)[N] so casa com um array; N sai do tamanho dele */
    if (a->kind != TY_ARRAY) return 0;
    if (p->array_len >= PH_BASE && p->array_len < PH_BASE + MAX_TPARAMS) {
      if (unify_vals) unify_vals[p->array_len - PH_BASE] = a->array_len;
    } else if (p->array_len >= 0 && p->array_len != a->array_len) {
      return 0;
    }
    if (p->base->tparam && p->base->tparam != DEP_TPARAM) {
      int i = p->base->tparam - 1;
      if (!bound[i]) bound[i] = is_struct(a->base) ? class_root(a->base) : a->base;
      return 1;
    }
    return unify(p->base, a->base, bound);
  }
  if (p->tparam) {
    int i = p->tparam - 1;
    if (a->kind == TY_ARRAY) a = pointer_to(a->base);
    else if (a->kind == TY_FUNC) a = pointer_to(a);
    else if (is_struct(a) && !((a->is_const && !p->is_const) || (a->is_volatile && !p->is_volatile))) a = class_root(a);
    else if ((p->is_const && a->is_const) || (p->is_volatile && a->is_volatile)) {
      /* const T contra const X: T e X, sem o const que o molde ja traz */
      int kc = a->is_const && !p->is_const;
      int kv = a->is_volatile && !p->is_volatile;
      a = unqual(a);
      if (kc || kv) {
        a = copy_type(a);
        a->is_const = kc;
        a->is_volatile = kv;
      }
    }
    if (!bound[i]) bound[i] = a;
    return 1;
  }
  if (p->kind == TY_PTR) {
    if (a->kind != TY_PTR && a->kind != TY_ARRAY) return !has_ph(p);
    return unify(p->base, a->base, bound);
  }
  if (is_struct(p) && p->tmpl && has_ph(p)) {
    Type* c = is_struct(a) ? class_root(a) : NULL;
    TArg* x;
    TArg* y;
    while (c && c->tmpl != p->tmpl) c = c->parent ? class_root(c->parent) : NULL;
    if (!c) return 0;
    for (x = flat_args((TArg*)p->targs), y = flat_args((TArg*)c->targs); x; x = x->next) {
      if (x->pack_ph) {
        /* Ts... dentro de X<...>: fica com o resto dos argumentos */
        int i = x->ty && x->ty->tparam && x->ty->tparam != DEP_TPARAM ? x->ty->tparam - 1
              : (!x->ty && !x->tt && x->val >= PH_BASE && x->val < PH_BASE + MAX_TPARAMS) ? (int)(x->val - PH_BASE) : -1;
        if (i >= 0 && unify_packs && !unify_packs[i]) unify_packs[i] = y;
        break;
      }
      if (!y) break;
      if (x->ty && y->ty && !unify(x->ty, y->ty, bound)) return 0;
      if (!x->ty && !x->tt && !y->ty && !y->tt && unify_vals && x->val >= PH_BASE && x->val < PH_BASE + MAX_TPARAMS)
        unify_vals[x->val - PH_BASE] = y->val;   /* X<N> contra X<3> */
      y = y->next;
    }
    return 1;
  }
  return 1;
}

/* Os argumentos de template de uma chamada: os escritos (expl) e os tirados
 * dos tipos dos argumentos da chamada. NULL se o template nao serve. */
static Token* ctor_name_tok(Token* tok);

/* o indice do parametro de template que aparece dentro do tipo (ou -1) */
static int find_tparam(Type* t) {
  if (!t) return -1;
  if (t->tparam && t->tparam != DEP_TPARAM) return t->tparam - 1;
  if (t->mp_cls) return find_tparam(t->mp_ty);
  if (t->kind == TY_PTR || t->kind == TY_ARRAY) return find_tparam(t->base);
  return -1;
}

/* Template de metodo/construtor definido fora da classe: os valores padrao
 * dos parametros estao na declaracao de dentro. ft e o tipo lido da
 * definicao; copia para ele os padrao que faltam (os parametros casam pela
 * ordem, sem contar o this). */
static void merge_decl_defaults(Tmpl* t, Type* ft) {
  Type* dt;
  Type* a;
  Type* b;
  Token* tok;
  if (!t->decl_start || !ft || ft->kind != TY_FUNC) return;
  if (t->is_ctor) {
    tok = ctor_name_tok(t->decl_start);
    dt = func_params(&tok, tok->next->next, ty_void);
  } else {
    VarAttr attr;
    Type* base;
    memset(&attr, 0, sizeof(attr));
    base = declspec(&tok, t->decl_start, &attr);
    dt = declarator(&tok, tok, base);
  }
  if (!dt || dt->kind != TY_FUNC) return;
  a = ft->params;
  b = dt->params;
  for (;;) {
    while (a && a->name && a->name->name == k_this) a = a->next;
    while (b && b->name && b->name->name == k_this) b = b->next;
    if (!a || !b) break;
    if (!a->def_tok && b->def_tok) a->def_tok = b->def_tok;
    a = a->next;
    b = b->next;
  }
}

static TArg* deduce(Tmpl* t, TArg* expl, Node** raw, int n) {
  PState ps;
  TArg* packs[MAX_TPARAMS];
  Type* bound[MAX_TPARAMS];
  Tmpl* tts[MAX_TPARAMS];   /* parametro que e template: so com o argumento escrito */
  long long vals[MAX_TPARAMS];
  int np = 0;
  int i;
  TParam* p;
  TArg* e = expl;
  VarAttr attr;
  Type* base;
  Type* ty;
  Type* pt;
  Token* tok;
  TArg head;
  TArg* cur = &head;
  int skip_this = 0;
  tm_enter(&ps, t);
  enter_scope();
  bind_placeholders(t->params, t->start);
  for (p = t->params; p; p = p->next, np++) {
    bound[np] = NULL;
    packs[np] = NULL;
    vals[np] = 0;
    tts[np] = NULL;
    if (e && !p->is_pack) {
      bind_one(p->name, e);   /* o argumento escrito vale mais que a marca */
      bound[np] = e->ty;
      vals[np] = e->val;
      tts[np] = (Tmpl*)e->tt;
      e = e->next;
    } else if (e && p->is_pack && e->is_pack && e->pack) {
      /* f<A, B>() com template <class... T>: o pacote veio escrito */
      bind_one(p->name, e);
      packs[np] = e->pack;
      e = e->next;
    }
  }
  memset(&attr, 0, sizeof(attr));
  ph_mode++;
  if (t->is_ctor) {
    /* construtor: nao tem tipo de retorno; vai direto aos parametros */
    tok = ctor_name_tok(t->start);
    ty = func_params(&tok, tok->next->next, ty_void);
  } else {
    base = declspec(&tok, t->start, &attr);
    ty = declarator(&tok, tok, base);
    if (pend_cls) {
      /* definicao escrita fora da classe (Classe<...>::metodo): o declarador
       * ja pos o this na frente */
      pend_cls = NULL;
      pend_kind = 0;
      raw_symbol = 0;
      skip_this = 1;
    }
  }
  merge_decl_defaults(t, ty);
  ph_mode--;
  leave_scope();
  st_leave(&ps);
  if (ty->kind != TY_FUNC) return NULL;
  pt = ty->params;
  if (skip_this && pt) pt = pt->next;
  unify_vals = vals;
  unify_packs = packs;
  if (deduce_noargs) pt = NULL;   /* f<T> sem chamada: so os argumentos escritos e os padrao */
  for (i = 0; i < n; i++) {
    if (!pt) {
      if (ty->is_variadic) break;
      return NULL;
    }
    if (pt->is_ppack) {
      /* Args... : cada argumento que sobra da um elemento do pacote */
      int idx = find_tparam(pt);
      if (idx < 0) return NULL;
      for (; i < n; i++) {
        TArg* e = (TArg*)xalloc((int)sizeof(TArg));
        TArg* last;
        bound[idx] = NULL;
        unify_lv = is_lvalue(raw[i]);
        if (!unify(pt, raw[i]->ty, bound) || !bound[idx]) {
          unify_lv = 0;
          return NULL;
        }
        unify_lv = 0;
        e->ty = bound[idx];
        if (!packs[idx]) packs[idx] = e;
        else {
          for (last = packs[idx]; last->next; last = last->next) {}
          last->next = e;
        }
      }
      bound[idx] = NULL;
      pt = NULL;
      break;
    }
    if (is_brace_arg(raw[i]) && ilist_elem((pt->kind == TY_PTR && pt->is_ref) ? pt->base : pt)) {
      /* f({a, b, c}) com parametro initializer_list<T>: T e o tipo do primeiro
       * valor (ou ja veio escrito: min<size_t>({...})) */
      Type* pb = (pt->kind == TY_PTR && pt->is_ref) ? pt->base : pt;
      Type* el = ilist_elem(pb);
      int idx = find_tparam(el);
      Node* it;
      if (idx >= 0 && !bound[idx]) {
        if (tok_punct(raw[i]->tok->next, '}') || tok_punct(raw[i]->tok->next, '{')) return NULL;
        it = soft_assign(raw[i]->tok->next);
        if (!it || !it->ty) return NULL;
        bound[idx] = is_struct(it->ty) ? class_root(it->ty) : unqual(it->ty);
      }
      pt = pt->next;
      continue;
    }
    unify_lv = is_lvalue(raw[i]);
    if (!unify(pt, raw[i]->ty, bound)) {
      unify_lv = 0;
      return NULL;
    }
    unify_lv = 0;
    pt = pt->next;
  }
  if (pt && pt->is_ppack) pt = NULL;   /* pacote vazio */
  while (pt && pt->def_tok) pt = pt->next;
  if (pt) return NULL;
  head.next = NULL;
  tm_enter(&ps, t);   /* os valores padrao sao lidos no lugar do template */
  for (p = t->params, i = 0; p; p = p->next, i++) {
    TArg* a = (TArg*)xalloc((int)sizeof(TArg));
    if (p->is_tt) {
      if (!tts[i]) {
        st_leave(&ps);
        return NULL;
      }
      a->tt = tts[i];
    } else if (p->is_pack) {
      a->is_pack = 1;
      a->pack = packs[i];
    } else if (p->is_type) {
      if (bound[i]) a->ty = bound[i];
      else if (p->def) {
        Token* dummy;
        enter_scope();
        bind_targs(t->params, head.next);
        a->ty = type_name(&dummy, p->def);
        leave_scope();
      } else {
        st_leave(&ps);
        return NULL;
      }
    } else {
      a->val = vals[i];
      if (i >= 0 && !expl && p->def) {
        Token* dummy;
        enter_scope();
        bind_targs(t->params, head.next);
        a->val = targ_value(&dummy, p->def);
        leave_scope();
      }
    }
    cur = cur->next = a;
  }
  /* o tipo de um parametro de valor pode nao existir para estes argumentos
   * (enable_if<...>::type = 0): ai o erro descarta o template */
  enter_scope();
  bind_targs(t->params, head.next);
  for (p = t->params; p; p = p->next)
    if (!p->is_type && p->ty_tok) {
      Token* dummy;
      declspec(&dummy, p->ty_tok, NULL);
    }
  leave_scope();
  st_leave(&ps);
  return head.next;
}

/* num template de construtor: o token do nome da classe (depois de explicit, constexpr...) */
static Token* ctor_name_tok(Token* tok) {
  for (;;) {
    if (is_kw(tok, k_attribute)) tok = skip_balanced(tok->next);
    else if (is_kw(tok, k_constexpr) || is_kw(tok, k_inline) || (tok->kind == TK_IDENT && tok_is(tok, "explicit")))
      tok = tok->next;
    else break;
  }
  if (tok->kind == TK_IDENT && tok_punct(tok->next, '<') && find_tmpl_tok(tok, 1)) {
    Token* v = skip_angle(tok->next);   /* Classe<...>::Classe( */
    if (tok_punct(v, P_SCOPE)) tok = v->next;
  }
  if (tok->kind != TK_IDENT || !tok_punct(tok->next, '(')) error_tok(tok, "esperava um construtor");
  return tok;
}

/* Instancia de um template de construtor ou de metodo (com this): entra na
 * classe como mais uma sobrecarga, e o corpo espera o uso. */
static Obj* inst_method(Tmpl* t, TArg* as, Token* at) {
  PState ps;
  Token* tok;
  Token* nm;
  Type* ft;
  Obj* fn;
  Type* owner = class_root(t->owner);
  int pure = 0;
  Scope* isc;
  if (inst_depth > 60) error_tok(at, "templates aninhados demais em '%s'", t->name);
  tm_enter(&ps, t);
  inst_depth++;
  enter_scope();
  bind_targs(t->params, as);
  isc = scope;
  if (t->is_ctor) {
    nm = ctor_name_tok(t->start);
    ft = func_params(&tok, nm->next->next, ty_void);
    ft->no_proto = 0;
    merge_decl_defaults(t, ft);
    prepend_this(ft, owner);
    method_tag = format("_t%d", t->ovl);
    fn = start_method(owner, ft, nm, MK_CTOR, AC_PUBLIC);
    method_tag = NULL;
  } else {
    VarAttr attr;
    Type* base;
    memset(&attr, 0, sizeof(attr));
    base = declspec(&tok, t->start, &attr);
    ft = declarator(&tok, tok, base);
    nm = ft->name;
    if (!nm || ft->kind != TY_FUNC) error_tok(at, "esperava um metodo");
    ft->no_proto = 0;
    if (pend_cls) {
      /* definicao escrita fora (Classe<...>::metodo): o declarador ja pos o
       * this e o nome do simbolo; volta ao nome simples para o start_method */
      Token* plain;
      fn_arity(t->start, &plain);
      pend_cls = NULL;
      pend_kind = 0;
      raw_symbol = 0;
      if (plain) nm = plain;
    } else {
      prepend_this(ft, owner);
    }
    merge_decl_defaults(t, ft);
    /* cada conjunto de argumentos e outro metodo, mesmo com os mesmos
     * parametros (f<1>() e f<10>(), como<char>() e como<int>()) */
    nm = named_tok(nm, tmpl_key(t, as));
    fn = start_method(owner, ft, nm, MK_FN, AC_PUBLIC);
  }
  fn->is_static = 1;
  fn->tscope = isc;
  tok = method_quals(tok, &pure);
  if (!fn->body && !fn->has_lazy && (tok_punct(tok, ':') || tok_punct(tok, '{'))) {
    add_lazy(fn, NULL, tok);
    fn->has_lazy = 1;
  }
  leave_scope();
  inst_depth--;
  st_leave(&ps);
  if (owner->copies) sync_struct(owner);
  return fn;
}

static Obj* inst_fn(Tmpl* t, TArg* as, Token* at) {
  char* key = tmpl_key(t, as);
  Obj* g = find_global(key);
  PState ps;
  VarAttr attr;
  Type* base;
  Token* tok;
  Scope* isc;
  if (t->owner && (t->is_ctor || !t->is_static_fn)) return inst_method(t, as, at);
  if (g && !g->dead) return g;
  if (g) g->dead = 0;
  if (inst_depth > 60) error_tok(at, "templates aninhados demais em '%s'", t->name);
  {
    FnSpec* volatile fs;
    FnSpec* volatile hit = NULL;
    for (fs = fn_specs; fs && !hit; fs = fs->next) {
      Soft sf;
      if (fs->name != t->name || fs->ns != t->ns) continue;
      soft_in(&sf);
      if (SOFT_SET(&sf.jb)) {
        deduce_noargs = 0;
        soft_fail(&sf);
        continue;
      }
      {
        Token* td;
        TArg* expl = parse_targs(&td, fs->targs, t, 1);
        TArg* full;
        deduce_noargs = 1;
        full = deduce(t, expl, NULL, 0);
        deduce_noargs = 0;
        if (full && tmpl_key(t, full) == key) hit = fs;
      }
      soft_out(&sf);
    }
    if (hit) {
      /* especializacao escrita a mao: o corpo dela no lugar do template */
      tm_enter(&ps, t);
      inst_depth++;
      enter_scope();
      memset(&attr, 0, sizeof(attr));
      base = declspec(&tok, hit->start, &attr);
      attr.is_static = hit->has_body;
      inst_fn_name = key;
      inst_fn_key = key;
      function(tok, base, &attr);
      leave_scope();
      inst_depth--;
      st_leave(&ps);
      g = find_global(key);
      if (!g) error_tok(at, "nao consegui instanciar '%s'", t->name);
      if (fn_trying == g) fn_trying = g->try_next;
      return g;
    }
  }
  tm_enter(&ps, t);
  inst_depth++;
  enter_scope();
  bind_targs(t->params, as);
  isc = scope;
  memset(&attr, 0, sizeof(attr));
  base = declspec(&tok, t->start, &attr);
  attr.is_static = 1;
  inst_fn_name = key;
  inst_fn_key = key;
  function(tok, base, &attr);
  leave_scope();
  inst_depth--;
  st_leave(&ps);
  g = find_global(key);
  if (!g) error_tok(at, "nao consegui instanciar '%s'", t->name);
  g->tscope = isc;
  if (fn_trying == g) fn_trying = g->try_next;
  return g;
}

static int fn_has_body(Obj* g) { return g->body != NULL || g->has_lazy || g->is_definition; }

static int tparam_count(Tmpl* t) {
  TParam* p;
  int n = 0;
  for (p = t->params; p; p = p->next) n++;
  return n;
}

/* Chamada a um nome de template de funcao: tenta cada template desse nome
 * (os da mesma classe, se for de dentro de uma); o que nao da para deduzir
 * ou instanciar e descartado sem erro, e entre os que servem vale a nota da
 * chamada, como numa sobrecarga comum. */
static Obj* inst_fn_call(Obj* ph, Node* first, Node** raw, int n, Token* tok) {
  return inst_fn_call2(ph, first, raw, n, tok, 0);
}

/* friend tipo nome(params) { corpo } escrito dentro de uma classe: e uma
 * funcao de fora da classe, que enxerga os nomes dela. Se o corpo nao
 * compilar (numa instancia de template pode nao servir), fica sem a funcao. */
static void friend_define(Token* start) {
  Soft sf;
  Type* save_cc = cur_class;
  Obj* save_fn = cur_fn;
  VarAttr fa;
  Type* fb;
  Token* ft;
  soft_in(&sf);
  if (SOFT_SET(&sf.jb)) {
    soft_fail(&sf);
    cur_class = save_cc;
    cur_fn = save_fn;
    return;
  }
  memset(&fa, 0, sizeof(fa));
  cur_class = NULL;
  cur_fn = NULL;
  fb = declspec(&ft, start, &fa);
  fa.is_static = 1;
  function(ft, fb, &fa);
  soft_out(&sf);
  cur_class = save_cc;
  cur_fn = save_fn;
}

/* o metodo de cls (ou de uma base na linha principal) com esse nome e esses parametros */
static Obj* method_by_sig(Type* cls, char* name, char* sig) {
  Type* k;
  for (k = class_root(cls); k; k = k->parent ? class_root(k->parent) : NULL) {
    Member* m;
    for (m = k->members; m; m = m->next) {
      Obj* o;
      if (!m->is_method || m->is_static || !m->name || m->name->name != name) continue;
      for (o = find_global(m->mangle); o; o = o->ovl_next)
        if (sig_of(o->ty) == sig) return o;
    }
  }
  return NULL;
}

/* Base com metodos virtuais que nao e a primeira: o subobjeto dela tem o seu
 * proprio ponteiro de vtable. Dentro desta classe ele aponta para uma tabela
 * em que cada metodo que a classe redefine e atendido por uma funcao de
 * ajuste: recebe o ponteiro para a base, volta ao comeco do objeto e chama o
 * metodo da classe. As funcoes de ajuste sao escritas como texto e lidas aqui. */
static void xbase_vtables(Type* cls, Token* at) {
  static int nth;
  Type* c;
  cls = class_root(cls);
  for (c = cls; c; c = c->parent ? class_root(c->parent) : NULL) {
    Member* bm;
    for (bm = c->members; bm; bm = bm->next) {
      Type* xb;
      VSlot* s;
      Obj* vt;
      Reloc head;
      Reloc* cur = &head;
      XvUse* use;
      if (!bm->is_base || !is_xbase(c, bm)) continue;
      xb = class_root(bm->ty);
      if (!xb->has_vptr || xb->nvslots <= 0) continue;
      head.next = NULL;
      vt = new_anon_gvar(array_of(pointer_to(ty_void), xb->nvslots));
      vt->init_data = (char*)xalloc(vt->ty->size > 0 ? vt->ty->size : 1);
      for (s = xb->vslots; s; s = s->next) {
        Obj* target = s->fn;
        Obj* over = NULL;
        Reloc* r;
        if (s->name == k_tilde) {
          Member* dm = find_special(cls, MK_DTOR);
          over = dm ? find_global(dm->mangle) : NULL;
        } else {
          over = method_by_sig(cls, s->name, s->sig);
        }
        if (over && !s->fty->is_variadic) {
          Buf b;
          Type* p;
          char* txt;
          char* tn = format("__xth%d", nth);
          char* an;
          int i = 0;
          VarAttr fa;
          Type* fb;
          Token* ft;
          Type* save_cc = cur_class;
          Obj* save_fn = cur_fn;
          memset(&b, 0, sizeof(b));
          an = format("__xtr%d", nth);
          push_scope(intern(an, (int)strlen(an)))->type_def = s->fty->base;
          an = format("__xtb%d", nth);
          push_scope(intern(an, (int)strlen(an)))->type_def = xb;
          an = format("__xtd%d", nth);
          push_scope(intern(an, (int)strlen(an)))->type_def = cls;
          an = format("__xtf%d", nth);
          push_scope(intern(an, (int)strlen(an)))->var = over;
          txt = format("static __xtr%d %s(__xtb%d* __t", nth, tn, nth);
          buf_add(&b, txt, (int)strlen(txt));
          for (p = s->fty->params ? s->fty->params->next : NULL; p; p = p->next, i++) {
            an = format("__xtp%d_%d", nth, i);
            push_scope(intern(an, (int)strlen(an)))->type_def = p;
            txt = format(", __xtp%d_%d __a%d", nth, i, i);
            buf_add(&b, txt, (int)strlen(txt));
          }
          txt = format(") { %s __xtf%d((__xtd%d*)((char*)__t - %d)", s->fty->base->kind == TY_VOID ? "" : "return", nth,
                       nth, bm->offset);
          buf_add(&b, txt, (int)strlen(txt));
          for (p = s->fty->params ? s->fty->params->next : NULL, i = 0; p; p = p->next, i++) {
            int rv = p->kind == TY_PTR && p->is_ref == 2;
            txt = rv ? format(", static_cast<__xtp%d_%d>(__a%d)", nth, i, i) : format(", __a%d", i);
            buf_add(&b, txt, (int)strlen(txt));
          }
          buf_add(&b, "); }", 4);
          buf_byte(&b, 0);
          memset(&fa, 0, sizeof(fa));
          cur_class = NULL;
          cur_fn = NULL;
          fb = declspec(&ft, tokenize_string(b.p, at->file, at->line), &fa);
          fa.is_static = 1;
          {
            char* save_ns = ns_name;   /* o nome da funcao de ajuste nao leva o namespace */
            ns_name = NULL;
            function(ft, fb, &fa);
            ns_name = save_ns;
          }
          cur_class = save_cc;
          cur_fn = save_fn;
          target = find_global(intern(tn, (int)strlen(tn)));
          if (!target) error_tok(at, "nao consegui fazer o ajuste de '%s'", s->name);
          over->used = 1;
          nth++;
        }
        if (!target) continue;   /* virtual puro que a classe nao atende */
        r = (Reloc*)xalloc((int)sizeof(Reloc));
        r->offset = s->idx * ptr_size();
        r->target = target;
        target->used = 1;
        cur = cur->next = r;
      }
      vt->rel = head.next;
      use = (XvUse*)xalloc((int)sizeof(XvUse));
      use->off = bm->offset + xb->vptr_off;
      use->vt = vt;
      use->next = (XvUse*)cls->xvuses;
      cls->xvuses = use;
    }
  }
}

/* auto [a, b] = expr;  e  for (auto& [a, b] : lista)  (C++17): os nomes sao
 * apelidos dos campos de um objeto escondido. A declaracao e reescrita:
 *   auto& __sbN = expr;  auto& a = __builtin_member(__sbN, 0);  ...
 * No for, o cabecalho fica "auto& __sbN : lista" e as declaracoes dos nomes
 * ficam em sb_pending, para entrar no comeco do corpo. tok no comeco da
 * declaracao; devolve a lista nova, ou NULL se nao e o caso. */
static Token* sb_rewrite(Token* tok, int in_for) {
  static int nsb;
  Token* t = tok;
  Token* lb;
  Token* names[16];
  int nn = 0;
  int i;
  char* hid;
  Token* end;
  Token* out;
  Buf b;
  char* x;
  while (is_kw(t, k_const) || is_kw(t, k_static)) t = t->next;
  if (!is_kw(t, k_auto)) return NULL;
  t = t->next;
  while (tok_punct(t, '&') || tok_punct(t, P_LAND) || is_kw(t, k_const)) t = t->next;
  if (!tok_punct(t, '[')) return NULL;
  lb = t;
  for (t = t->next; !tok_punct(t, ']'); t = t->next) {
    if (tok_punct(t, ',')) continue;
    if (t->kind != TK_IDENT || nn >= 16) return NULL;
    names[nn++] = t;
  }
  t = t->next;
  if (in_for ? !tok_punct(t, ':') : !(tok_punct(t, '=') || tok_punct(t, '{') || tok_punct(t, '('))) return NULL;
  hid = format("__sb%d", nsb++);
  /* "auto &" + nome escondido + o resto como estava */
  out = copy_toks(tok, lb, tok);
  out = tok_join(out, txt_tokens(hid, tok));
  memset(&b, 0, sizeof(b));
  for (i = 0; i < nn; i++) {
    x = format(" auto& %s = __builtin_member(%s, %d);", names[i]->name, hid, i);
    buf_add(&b, x, (int)strlen(x));
  }
  buf_byte(&b, 0);
  if (in_for) {
    Token* last;
    sb_pending = txt_tokens(b.p, tok);
    for (last = out; last->next->kind != TK_EOF; last = last->next) {}
    last->next = t;   /* segue no ':' original */
    return out;
  }
  /* ate o ';' que fecha a declaracao */
  {
    int d = 0;
    for (end = t;; end = end->next) {
      if (end->kind == TK_EOF) error_tok(tok, "falta ';'");
      if (tok_punct(end, '(') || tok_punct(end, '{') || tok_punct(end, '[')) d++;
      else if (tok_punct(end, ')') || tok_punct(end, '}') || tok_punct(end, ']')) d--;
      else if (d == 0 && tok_punct(end, ';')) break;
    }
  }
  out = tok_join(out, copy_toks(t, end->next, tok));
  out = tok_join(out, txt_tokens(b.p, tok));
  {
    Token* last;
    for (last = out; last->next->kind != TK_EOF; last = last->next) {}
    last->next = end->next;
  }
  return out;
}

/* Expressao de dobra do C++17, entre parenteses:
 *   (E op ...)   (... op E)   (E op ... op I)   (I op ... op E)
 * E cita um pacote e e repetida para cada elemento. lp no '('. NULL se nao e. */
static Node* fold_expr(Token** rest, Token* lp) {
  Token* u;
  Token* prev = NULL;
  Token* dots = NULL;
  Token* before = NULL;   /* o token antes do "..." */
  Token* rp;
  Token* e_from;
  Token* e_to;
  Token* i_from = NULL;
  Token* i_to = NULL;
  Token* op;
  int d = 0;
  int len, i;
  int init_left = 0;
  Node* acc = NULL;
  for (u = lp->next;; prev = u, u = u->next) {
    if (u->kind == TK_EOF) return NULL;
    if (tok_punct(u, '(') || tok_punct(u, '[') || tok_punct(u, '{')) d++;
    else if (tok_punct(u, ')') || tok_punct(u, ']') || tok_punct(u, '}')) {
      if (d == 0) break;
      d--;
    } else if (d == 0 && tok_punct(u, P_ELLIPSIS) && !dots) {
      dots = u;
      before = prev;
    }
  }
  rp = u;
  if (!dots) return NULL;
  if (dots == lp->next) {
    /* (... op E) */
    op = dots->next;
    if (op->kind != TK_PUNCT || op->next == rp) return NULL;
    e_from = op->next;
    e_to = rp;
  } else {
    op = before;
    if (!op || op->kind != TK_PUNCT || op == lp->next) return NULL;
    if (dots->next == rp) {
      /* (E op ...) */
      e_from = lp->next;
      e_to = op;
    } else {
      /* (A op ... op B): o lado que cita um pacote e o E; o outro, o valor inicial */
      Token* op2 = dots->next;
      Token* w;
      int left_pack = 0;
      if (op2->kind != TK_PUNCT || op2->punct != op->punct) return NULL;
      for (w = lp->next; w != op; w = w->next)
        if (w->kind == TK_IDENT) {
          VarScope* v = find_var(w);
          if (v && v->is_pack) left_pack = 1;
        }
      if (left_pack) {
        e_from = lp->next;
        e_to = op;
        i_from = op2->next;
        i_to = rp;
      } else {
        i_from = lp->next;
        i_to = op;
        e_from = op2->next;
        e_to = rp;
        init_left = 1;
      }
    }
  }
  if (op->punct == P_ELLIPSIS || tok_punct(op, ')') || tok_punct(op, '(')) return NULL;
  len = pack_len_in(e_from, e_to);
  if (i_from) {
    Token* dummy;
    acc = expr(&dummy, copy_toks(i_from, i_to, lp));
    add_type(acc);
  }
  for (i = 0; i < len; i++) {
    Token* dummy;
    Node* e;
    enter_scope();
    bind_pack_elems(e_from, e_to, i);
    e = expr(&dummy, copy_toks(e_from, e_to, lp));
    add_type(e);
    leave_scope();
    if (!acc) acc = e;
    else if (op->punct == ',') acc = new_binary(ND_COMMA, init_left || 1 ? acc : e, e, op);
    else acc = bin_node(op->punct, acc, e, op);
    add_type(acc);
  }
  if (!acc) {
    /* pacote vazio: && vale verdadeiro, || falso, a virgula nada */
    if (op->punct == P_LAND) acc = new_typed_num(1, ty_bool, lp);
    else if (op->punct == P_LOR) acc = new_typed_num(0, ty_bool, lp);
    else if (op->punct == ',') acc = new_cast(new_typed_num(0, ty_int, lp), ty_void);
    else error_tok(lp, "dobra de um pacote vazio com esse operador");
  }
  *rest = rp->next;
  return acc;
}

/* ---------- C++: lambdas ----------
 * [capturas](parametros) -> tipo { corpo } vira uma classe escrita pelo cc:
 * cada variavel capturada e um campo (copia ou referencia), o corpo e o
 * operator() e a expressao vale um objeto dessa classe, construido com as
 * variaveis de fora. O tipo de retorno, sem "->", sai do primeiro return. */
typedef struct LCap LCap;
struct LCap {
  LCap* next;
  char* name;
  int by_ref;
  int is_this;
  Token* init;     /* [x = expr]: comeco da expressao */
  Token* init_end;
  Type* ty;
};

static Token* copy_toks(Token* from, Token* to, Token* ref) {
  Token head;
  Token* cur = &head;
  Token* u;
  head.next = NULL;
  for (u = from; u != to && u->kind != TK_EOF; u = u->next) {
    Token* c = (Token*)xalloc((int)sizeof(Token));
    *c = *u;
    cur = cur->next = c;
  }
  cur->next = new_eof(ref);
  return head.next;
}

static LCap* lcap_find(LCap* l, char* name) {
  for (; l; l = l->next)
    if (!l->is_this && l->name == name) return l;
  return NULL;
}

static Token* lam_tok;      /* a ultima lambda lida: "auto f = [..]{..};" le o valor duas vezes */
static Obj* lam_fn;
static char* lam_name;
static Token* lam_args;
static Token* lam_end;

static Node* lambda_expr(Token** rest, Token* tok) {
  static int nlam;
  Token* lb = tok;
  Token* t;
  Token* params = NULL;      /* depois do '(' */
  Token* params_end = NULL;  /* o ')' */
  Token* ret = NULL;
  Token* body;
  Token* body_end;
  LCap* caps = NULL;
  LCap** ctail = &caps;
  LCap* c;
  int def_mode = 0;          /* '=' ou '&' */
  int is_mutable = 0;
  int cap_this = 0;
  int nauto = 0;             /* lambda generica: cada 'auto' dos parametros vira um parametro de template */
  char* pnames[64];
  int np = 0;
  int id;
  char* cname;
  Type* outer = cur_class && cur_fn && this_param_of(cur_fn) ? class_root(cur_class) : NULL;
  Token* all;
  Token* args;
  Token* dummy;
  Node* n;
  if (tok == lam_tok && cur_fn == lam_fn) {
    /* ja definida (o valor foi lido uma vez para saber o tipo): so o objeto */
    *rest = lam_end;
    return postfix(&dummy, copy_toks(lam_args, NULL, lb));
  }
  /* --- capturas --- */
  t = tok->next;
  while (!tok_punct(t, ']')) {
    LCap* nc;
    if (t->kind == TK_EOF) error_tok(lb, "lambda sem ']'");
    if (tok_punct(t, ',')) {
      t = t->next;
      continue;
    }
    if (tok_punct(t, '=') && (tok_punct(t->next, ',') || tok_punct(t->next, ']'))) {
      def_mode = '=';
      t = t->next;
      continue;
    }
    if (tok_punct(t, '&') && (tok_punct(t->next, ',') || tok_punct(t->next, ']'))) {
      def_mode = '&';
      t = t->next;
      continue;
    }
    if (is_kw(t, k_this) || (tok_punct(t, '*') && is_kw(t->next, k_this))) {
      cap_this = 1;
      t = is_kw(t, k_this) ? t->next : t->next->next;
      continue;
    }
    nc = (LCap*)xalloc((int)sizeof(LCap));
    if (tok_punct(t, '&')) {
      nc->by_ref = 1;
      t = t->next;
    }
    if (t->kind != TK_IDENT) error_tok(t, "esperava o nome de uma variavel na captura");
    nc->name = t->name;
    t = t->next;
    if (tok_punct(t, '=') || tok_punct(t, '{')) {
      /* [x = expr]: um campo novo com esse valor */
      int d = 0;
      Token* u;
      nc->init = tok_punct(t, '=') ? t->next : t;
      for (u = nc->init;; u = u->next) {
        if (u->kind == TK_EOF) error_tok(lb, "lambda sem ']'");
        if (tok_punct(u, '(') || tok_punct(u, '[') || tok_punct(u, '{')) d++;
        else if (tok_punct(u, ')') || tok_punct(u, '}')) d--;
        else if (tok_punct(u, ']')) {
          if (d == 0) break;
          d--;
        } else if (d == 0 && tok_punct(u, ',')) break;
      }
      nc->init_end = u;
      t = u;
    }
    *ctail = nc;
    ctail = &nc->next;
  }
  t = t->next;
  /* --- parametros, mutable, noexcept, -> tipo --- */
  if (tok_punct(t, '(')) {
    Token* u;
    Token* prev = NULL;
    params = t->next;
    params_end = skip_balanced(t);
    for (u = t; u->next != params_end; u = u->next) {}
    params_end = u;
    for (u = params; u != params_end; prev = u, u = u->next) {
      if (is_kw(u, k_auto)) nauto++;
      if (u->kind == TK_IDENT && !is_keyword(u) && (tok_punct(u->next, ',') || u->next == params_end || tok_punct(u->next, '=')) &&
          prev && np < 64)
        pnames[np++] = u->name;
    }
    t = params_end->next;
  }
  for (;;) {
    if (t->kind == TK_IDENT && tok_is(t, "mutable")) {
      is_mutable = 1;
      t = t->next;
    } else if (is_kw(t, k_constexpr)) {
      t = t->next;
    } else if (t->kind == TK_IDENT && tok_is(t, "noexcept")) {
      t = t->next;
      if (tok_punct(t, '(')) t = skip_balanced(t);
    } else if (is_kw(t, k_attribute)) {
      t = skip_attribute(t);
    } else {
      break;
    }
  }
  if (tok_punct(t, P_ARROW)) {
    ret = t->next;
    while (!tok_punct(t, '{')) {
      if (t->kind == TK_EOF) error_tok(lb, "lambda sem corpo");
      t = t->next;
    }
  }
  if (!tok_punct(t, '{')) error_tok(t, "esperava o corpo da lambda");
  body = t;
  body_end = skip_braces(t);
  /* --- variaveis de fora usadas no corpo --- */
  {
    Token* u;
    Token* prev = NULL;
    for (u = body; u != body_end; prev = u, u = u->next) {
      VarScope* v;
      int i, is_p = 0;
      if (u->kind != TK_IDENT) continue;
      if (is_kw(u, k_this)) {
        if (outer && def_mode) cap_this = 1;
        continue;
      }
      if (is_keyword(u)) continue;
      if (prev && (tok_punct(prev, '.') || tok_punct(prev, P_ARROW) || tok_punct(prev, P_SCOPE))) continue;
      for (i = 0; i < np; i++)
        if (pnames[i] == u->name) is_p = 1;
      if (is_p || lcap_find(caps, u->name)) continue;
      v = find_var(u);
      if (v && v->var && v->var->is_local && v->var->name && v->var->name[0]) {
        LCap* nc = (LCap*)xalloc((int)sizeof(LCap));
        if (u->name == k_this) continue;
        nc->name = u->name;
        nc->by_ref = def_mode == '&';
        *ctail = nc;
        ctail = &nc->next;
      } else if (outer && def_mode && !v && find_member_deep(outer, u)) {
        cap_this = 1;
      }
    }
  }
  if (cap_this && !outer) error_tok(lb, "captura de this fora de um metodo");
  /* --- tipos das capturas --- */
  id = nlam++;
  for (c = caps; c; c = c->next) {
    if (c->init) {
      TempUse* mark = temps;
      Token* d2;
      Node* e = assign(&d2, tok_punct(c->init, '{') ? c->init->next : c->init);
      add_type(e);
      temps = mark;
      c->ty = e->ty;
    } else {
      Token* nt = named_tok(lb, c->name);
      VarScope* v = find_var(nt);
      if (!v || !v->var) error_tok(lb, "captura de '%s', que nao e uma variavel", c->name);
      c->ty = v->var->ty;
      if (c->ty->kind == TY_PTR && c->ty->is_ref) c->ty = c->ty->base;
    }
    if (c->ty->kind == TY_ARRAY && !c->init) c->by_ref = 1;   /* vetor: sempre por referencia */
    if (c->ty->kind == TY_ARRAY && c->init) c->ty = pointer_to(c->ty->base);
    if (!c->by_ref) c->ty = is_struct(c->ty) ? class_root(c->ty) : unqual(c->ty);
  }
  /* --- o texto da classe --- */
  cname = format("__lam%d", id);
  cname = intern(cname, (int)strlen(cname));
  {
    Buf b;
    char* x;
    int i;
    int first = 1;
    Token* btoks;
    memset(&b, 0, sizeof(b));
    x = format("struct %s {", cname);
    buf_add(&b, x, (int)strlen(x));
    for (c = caps, i = 0; c; c = c->next, i++) {
      x = format(" __lc%d_%d%s %s;", id, i, c->by_ref ? "&" : "", c->name);
      buf_add(&b, x, (int)strlen(x));
    }
    if (cap_this) {
      x = format(" __lct%d* __this;", id);
      buf_add(&b, x, (int)strlen(x));
    }
    x = format(" %s(", cname);
    buf_add(&b, x, (int)strlen(x));
    for (c = caps, i = 0; c; c = c->next, i++) {
      x = format("%s%s__lc%d_%d%s %s_", first ? "" : ", ", (c->by_ref || c->init) ? "" : "const ", id, i,
                 c->init && !c->by_ref ? "&&" : "&", c->name);
      buf_add(&b, x, (int)strlen(x));
      first = 0;
    }
    if (cap_this) {
      x = format("%s__lct%d* __t_", first ? "" : ", ", id);
      buf_add(&b, x, (int)strlen(x));
    }
    buf_add(&b, ")", 1);
    first = 1;
    for (c = caps, i = 0; c; c = c->next, i++) {
      if (c->init && !c->by_ref) x = format(" %s %s(static_cast<__lc%d_%d&&>(%s_))", first ? ":" : ",", c->name, id, i, c->name);
      else x = format(" %s %s(%s_)", first ? ":" : ",", c->name, c->name);
      buf_add(&b, x, (int)strlen(x));
      first = 0;
    }
    if (cap_this) {
      x = format(" %s __this(__t_)", first ? ":" : ",");
      buf_add(&b, x, (int)strlen(x));
    }
    buf_add(&b, " {}", 3);
    if (nauto) {
      /* [](auto x, const auto& y)  ->  template <class __la0, class __la1> auto operator()(__la0 x, const __la1& y) */
      for (i = 0; i < nauto; i++) {
        x = format("%s class __la%d_%d", i ? "," : " template <", id, i);
        buf_add(&b, x, (int)strlen(x));
      }
      buf_add(&b, " >", 2);
    }
    buf_add(&b, " auto operator()(", 17);
    buf_byte(&b, 0);
    all = txt_tokens(b.p, lb);
    if (params) {
      Token* pt = copy_toks(params, params_end, lb);
      Token* u;
      i = 0;
      for (u = pt; u->kind != TK_EOF; u = u->next)
        if (is_kw(u, k_auto)) {
          char* an = format("__la%d_%d", id, i++);
          Token* nx = u->next;
          *u = *named_tok(u, intern(an, (int)strlen(an)));
          u->next = nx;
        }
      all = tok_join(all, pt);
    }
    all = tok_join(all, txt_tokens(is_mutable ? ")" : ") const", lb));
    if (ret) {
      all = tok_join(all, txt_tokens("->", lb));
      all = tok_join(all, copy_toks(ret, body, lb));
    }
    /* o corpo: "this" e os membros da classe de fora passam pelo ponteiro guardado */
    btoks = copy_toks(body, body_end, lb);
    if (cap_this) {
      Token* u;
      Token* prev = NULL;
      for (u = btoks; u->kind != TK_EOF; prev = u, u = u->next) {
        int is_p = 0;
        VarScope* v;
        if (u->kind != TK_IDENT) continue;
        if (is_kw(u, k_this)) {
          u->name = intern("__this", 6);
          continue;
        }
        if (is_keyword(u)) continue;
        if (prev && (tok_punct(prev, '.') || tok_punct(prev, P_ARROW) || tok_punct(prev, P_SCOPE))) continue;
        for (i = 0; i < np; i++)
          if (pnames[i] == u->name) is_p = 1;
        if (is_p || lcap_find(caps, u->name)) continue;
        v = find_var(u);
        if (v) continue;
        if (find_member_deep(outer, u) && prev) {
          /* membro  ->  __this->membro */
          Token* ins = txt_tokens("__this ->", lb);
          Token* arrow = ins->next;
          prev->next = ins;
          arrow->next = u;
          prev = arrow;
        }
      }
    }
    all = tok_join(all, btoks);
    all = tok_join(all, txt_tokens("};", lb));
  }
  /* --- le a classe: no escopo daqui, com as variaveis capturadas escondidas --- */
  {
    PState ps;
    Scope* sc = scope;
    int sd = scope_depth;
    Type* save_cc = cur_class;
    int blk = blk_n;
    char* ns = ns_name;
    VarAttr attr;
    Type* lty;
    Token* after;
    int i;
    st_enter(&ps, ns);
    scope = sc;
    scope_depth = sd;
    blk_n = blk;
    cur_class = save_cc;
    enter_scope();
    for (c = caps, i = 0; c; c = c->next, i++) {
      char* an = format("__lc%d_%d", id, i);
      push_scope(intern(an, (int)strlen(an)))->type_def = c->ty;
      push_scope(c->name)->hidden = 1;
    }
    if (cap_this) {
      char* an = format("__lct%d", id);
      push_scope(intern(an, (int)strlen(an)))->type_def = outer;
    }
    memset(&attr, 0, sizeof(attr));
    lam_is_next = 1;
    lty = declspec(&after, all, &attr);
    lam_is_next = 0;
    leave_scope();
    st_leave(&ps);
    if (!is_struct(lty)) error_tok(lb, "nao consegui montar a lambda");
    push_scope(cname)->type_def = lty;
  }
  /* --- o objeto: __lamN(a, b, this) --- */
  {
    Token* at = txt_tokens(format("%s (", cname), lb);
    int first = 1;
    for (c = caps; c; c = c->next) {
      if (!first) at = tok_join(at, txt_tokens(",", lb));
      first = 0;
      if (c->init) {
        Token* from = c->init;
        Token* to = c->init_end;
        if (tok_punct(from, '{')) {   /* [x{expr}]: sem as chaves */
          Token* q = from;
          while (q->next != to) q = q->next;
          to = q;
          from = from->next;
        }
        at = tok_join(at, copy_toks(from, to, lb));
      } else {
        at = tok_join(at, txt_tokens(c->name, lb));
      }
    }
    if (cap_this) at = tok_join(at, txt_tokens(first ? "this" : ", this", lb));
    at = tok_join(at, txt_tokens(")", lb));
    args = at;
  }
  lam_tok = lb;
  lam_fn = cur_fn;
  lam_name = cname;
  lam_args = args;
  lam_end = body_end;
  *rest = body_end;
  n = postfix(&dummy, copy_toks(args, NULL, lb));
  return n;
}

/* tenta o inicializador constante de uma global; 0 se o valor nao e constante */
static int try_const_init(Token** rest, Token* tok, Obj* v) {
  Soft sf;
  soft_in(&sf);
  if (SOFT_SET(&sf.jb)) {
    soft_fail(&sf);
    v->init_data = NULL;
    v->rel = NULL;
    cev_n = 0;
    return 0;
  }
  gvar_initializer(rest, tok, v);
  soft_out(&sf);
  return 1;
}

/* x = {a, b}: um valor do tipo de x; se a classe de x nao se constroi com
 * esses valores mas guarda um value_type (optional<T>), o valor e um T. */
static Node* brace_assign_value(Token** rest, Token* lb, Type* ty) {
  Soft sf;
  Token* rb;
  Type* vt;
  int d = 0;
  Node* volatile r = NULL;
  if (!is_struct(ty) || !class_root(ty)->tmpl) return brace_value(rest, lb, ty);
  vt = scoped_type(ty, intern("value_type", 10));
  if (!vt) return brace_value(rest, lb, ty);
  for (rb = lb;; rb = rb->next) {
    if (rb->kind == TK_EOF) error_tok(lb, "falta '}'");
    if (tok_punct(rb, '{')) d++;
    else if (tok_punct(rb, '}') && --d == 0) break;
  }
  soft_in(&sf);
  if (SOFT_SET(&sf.jb)) {
    soft_fail(&sf);
    lb->punct = '{';   /* a tentativa pode ter trocado as chaves por parenteses */
    rb->punct = '}';
    return brace_value(rest, lb, vt);
  }
  r = brace_value(rest, lb, ty);
  soft_out(&sf);
  return r;
}

/* Escolhas ja feitas: mesmo nome, mesma classe e mesmos tipos de argumento
 * dao a mesma instancia (sem isso cada conversao para uma classe cheia de
 * construtores-template refaz todas as tentativas). */
typedef struct CallMemo CallMemo;
struct CallMemo {
  CallMemo* next;
  char* key;
  Obj* fn;
};
static CallMemo* call_memo[1024];

static char* call_memo_key(Obj* ph, Node* first, Node** raw, int n) {
  Tmpl* t0 = (Tmpl*)ph->tmpl;
  Buf b;
  char tmp[40];
  int i;
  if (ph->targs) return NULL;   /* argumentos escritos dependem de onde a chamada esta */
  memset(&b, 0, sizeof(b));
  sprintf(tmp, "%lx|", (unsigned long)(t0->owner ? (void*)class_root(t0->owner) : (void*)t0->ns));
  buf_add(&b, tmp, (int)strlen(tmp));
  buf_add(&b, ph->name, (int)strlen(ph->name));
  if (first && first->ty) {
    char* s = full_sig(first->ty);
    buf_byte(&b, '@');
    buf_add(&b, s, (int)strlen(s));
  }
  for (i = 0; i < n; i++) {
    char* s;
    if (!raw[i]->ty) return NULL;
    s = full_sig(raw[i]->ty);
    buf_byte(&b, is_lvalue(raw[i]) ? '&' : (raw[i]->kind == ND_NUM && raw[i]->val == 0 ? '0' : ','));
    buf_add(&b, s, (int)strlen(s));
  }
  return intern(b.p, b.len);
}

static Obj* inst_fn_call2(Obj* ph, Node* first, Node** raw, int n, Token* tok, int soft) {
  Tmpl* t0 = (Tmpl*)ph->tmpl;
  Tmpl* volatile c;
  Obj* volatile best = NULL;
  volatile int bs = -1;
  volatile int best_np = -1;
  char* mkey = call_memo_key(ph, first, raw, n);
  if (mkey) {
    CallMemo* cm;
    for (cm = call_memo[((unsigned long)mkey >> 4) & 1023]; cm; cm = cm->next)
      if (cm->key == mkey && !cm->fn->dead) return cm->fn;
  }
  for (c = t0->owner ? (Tmpl*)t0->owner->mtmpls : tmpls; c; c = t0->owner ? c->mnext : c->next) {
    Soft sf;
    if (c->is_class || c->name != ph->name) continue;
    soft_in(&sf);
    if (SOFT_SET(&sf.jb)) {
      soft_fail(&sf);
      continue;
    }
    {
      /* os argumentos escritos (f<0>, f<int>) sao lidos para cada candidato:
       * o mesmo nome pode ter templates com parametro de tipo e de valor */
      Token* tdummy;
      TArg* expl = ph->targs ? parse_targs(&tdummy, (Token*)ph->targs, c, 1) : NULL;
      TArg* as = deduce(c, expl, raw, n);
      Obj* g = as ? inst_fn(c, as, tok) : NULL;
      int with_this = c->owner && (c->is_ctor || !c->is_static_fn);
      int sc = g ? call_score(g, with_this ? first : NULL, raw, n) : -1;
      if (opt_trace_soft && sc < 0)
        fprintf(stderr, "    '%s': %s\n", c->name, !as ? "nao deu para deduzir os parametros do template"
                                               : !g ? "nao instanciou" : "os argumentos nao servem");
      if (opt_trace_soft && sc < 0 && g) {
        /* qual argumento nao serviu, e os dois tipos */
        Type* pp = g->ty->params;
        int k;
        if (with_this && pp) {
          if (!first) fprintf(stderr, "    sem objeto (this)\n");
          else fprintf(stderr, "    this: %s para %s -> nota %d\n", full_sig(first->ty), full_sig(pp), arg_rank(first, pp));
          pp = pp->next;
        }
        for (k = 0; k < n && pp; k++, pp = pp->next)
          fprintf(stderr, "    argumento %d: %s para %s -> nota %d\n", k + 1, full_sig(raw[k]->ty), full_sig(pp),
                  arg_rank(raw[k], pp));
        if (k < n) fprintf(stderr, "    argumentos demais (%d)\n", n);
        else if (pp) fprintf(stderr, "    faltam argumentos\n");
      }
      soft_out(&sf);
      /* no empate, a instancia que tem corpo (o template definido) ganha da
       * que so foi declarada (template <...> T f(...); num header, o corpo em outro) */
      if (sc > bs || (sc == bs && sc >= 0 && best && g && !fn_has_body(best) && fn_has_body(g)) ||
          (sc == bs && sc >= 0 && best && g && fn_has_body(best) == fn_has_body(g) && best_np >= 0 &&
           tparam_count(c) < best_np)) {
        /* no empate entre dois com corpo, o de menos parametros de template (o mais especifico) */
        best = g;
        bs = sc;
        best_np = tparam_count(c);
      }
    }
  }
  if (!best && opt_trace_soft) {
    int k = 0;
    for (c = t0->owner ? (Tmpl*)t0->owner->mtmpls : tmpls; c; c = t0->owner ? c->mnext : c->next)
      if (!c->is_class && c->name == ph->name) k++;
    fprintf(stderr, "    '%s': %d candidatos, dono %s%s; argumentos:", ph->name, k,
            t0->owner ? full_sig(t0->owner) : "-", ph->tplain ? ", com funcao comum" : "");
    for (k = 0; k < n; k++) fprintf(stderr, " %s%s", full_sig(raw[k]->ty), is_lvalue(raw[k]) ? "(var)" : "");
    fprintf(stderr, "\n");
  }
  if (!best && !soft) error_tok(tok, "nenhum template '%s' aceita esses argumentos", ph->name);
  if (best && mkey) {
    CallMemo* cm = (CallMemo*)xalloc((int)sizeof(CallMemo));
    cm->key = mkey;
    cm->fn = best;
    cm->next = call_memo[((unsigned long)mkey >> 4) & 1023];
    call_memo[((unsigned long)mkey >> 4) & 1023] = cm;
  }
  return best;
}

/* Um nome de template de funcao numa expressao: quem resolve e a chamada,
 * pelos argumentos. nm no nome; plain e a funcao comum de mesmo nome. */
static Node* tmpl_fn_ref(Token** rest, Token* nm, Tmpl* t, Obj* plain) {
  Obj* ph = (Obj*)xalloc((int)sizeof(Obj));
  Node* n;
  Token* tok = nm->next;
  ph->name = nm->name;
  ph->ty = func_type(ty_int);
  ph->ty->no_proto = 1;
  ph->is_function = 1;
  ph->sym = -1;
  ph->tmpl = t;
  ph->tplain = plain;
  n = new_node(ND_VAR, nm);
  n->var = ph;
  n->ty = ph->ty;
  if (tok_punct(tok, '<')) {
    ph->targs = tok->next;   /* lidos na chamada, para cada template candidato */
    tok = skip_angle(tok);
  }
  if (!tok_punct(tok, '(') && ph->targs) {
    /* f<T> usado como valor (passado como ponteiro de funcao): a instancia
     * que os argumentos escritos (mais os padrao) definem */
    Tmpl* volatile c;
    Obj* volatile got = NULL;
    for (c = t->owner ? (Tmpl*)t->owner->mtmpls : tmpls; c && !got; c = t->owner ? c->mnext : c->next) {
      Soft sf;
      if (c->is_class || c->is_var || c->name != ph->name) continue;
      soft_in(&sf);
      if (SOFT_SET(&sf.jb)) {
        deduce_noargs = 0;
        soft_fail(&sf);
        continue;
      }
      {
        Token* td;
        TArg* expl = parse_targs(&td, (Token*)ph->targs, c, 1);
        TArg* as;
        deduce_noargs = 1;
        as = deduce(c, expl, NULL, 0);
        deduce_noargs = 0;
        if (as) got = inst_fn(c, as, nm);
      }
      soft_out(&sf);
    }
    if (!got) error_tok(nm, "nenhum template '%s' serve com esses argumentos", nm->name);
    got->used = 1;
    *rest = tok;
    return new_var_node(got, nm);
  }
  if (!tok_punct(tok, '(')) error_tok(tok, "template de funcao precisa ser chamado");
  *rest = tok;
  return n;
}

/* Nome<args> de um template de variavel: a constante para esses argumentos */
static Node* tmpl_var_value(Token** rest, Token* tok) {
  Tmpl* vt = find_tmpl_tok(tok, 0);
  Token* at = tok;
  TArg* as = parse_targs(&tok, tok->next->next, vt, 0);
  PState ps;
  VarAttr attr;
  Type* base;
  Type* vty;
  Token* u;
  Node* init;
  long long val;
  *rest = tok;
  tm_enter(&ps, vt);
  enter_scope();
  bind_targs(vt->params, as);
  memset(&attr, 0, sizeof(attr));
  base = declspec(&u, vt->start, &attr);
  vty = declarator(&u, u, base);
  if (tok_punct(u, '{') && tok_punct(u->next, '}') && is_struct(vty)) {
    /* constexpr Tipo<T> nome{};  -- um objeto vazio desse tipo */
    Token* dummy;
    leave_scope();
    st_leave(&ps);
    return temp_object(&dummy, tokenize_string(xstrdup("()"), at->file, at->line), vty, at);
  }
  if (!tok_punct(u, '=')) error_tok(at, "template de variavel sem valor");
  init = conditional(&u, u->next);
  add_type(init);
  val = eval(init);
  leave_scope();
  st_leave(&ps);
  if (vty->kind == TY_FLOAT || vty->kind == TY_DOUBLE) error_tok(at, "template de variavel so com valor inteiro");
  return new_typed_num(val, is_struct(vty) ? ty_int : vty, at);
}

/* Classe(args): objeto temporario; lp no '(' */
static Node* temp_object(Token** rest, Token* lp, Type* cls, Token* tok) {
  Obj* tmp;
  Obj* ctor = cls->is_class ? ctor_head(cls) : NULL;
  Node* mk;
  Node* n;
  want(cls, tok);
  if (cls->size < 0) error_tok(tok, "tipo incompleto");
  if (!cur_fn) {
    /* fora de funcao (dentro de um decltype): so o tipo interessa */
    Node* tn = new_node(ND_NULL_EXPR, tok);
    tn->ty = cls;
    lp = skip_balanced(lp);
    *rest = lp;
    return tn;
  }
  tmp = new_lvar("", cls);
  if (ctor || !tok_punct(lp->next, ')')) {
    mk = ctor_args_call(&lp, lp->next, cls, addr_of_var(tmp, tok), tok);
  } else {
    mk = new_node(ND_MEMZERO, tok);
    mk->var = tmp;
    lp = skip(lp->next, ')');
  }
  *rest = lp;
  n = new_binary(ND_COMMA, mk, new_var_node(tmp, tok), tok);
  add_type(n);
  return temp_made(n, tmp, cls, tok);
}

/* template <...> declaracao: guarda os tokens e pula a declaracao. */
/* struct alignas(N) Nome / struct __attribute__((...)) Nome: o cc pula o
 * atributo; devolve um token "struct" de mentira que aponta direto para o
 * nome (ou o proprio t, se nao ha atributo). */
static Token* class_kw_clean(Token* t) {
  Token* tg;
  Token* t2;
  if (!(is_kw(t, k_class) || is_kw(t, k_struct))) return t;
  tg = t->next;
  if (!(is_kw(tg, k_attribute) || (tok_is(tg, "alignas") && tok_punct(tg->next, '(')))) return t;
  while (is_kw(tg, k_attribute) || (tok_is(tg, "alignas") && tok_punct(tg->next, '(')))
    tg = skip_balanced(tg->next);   /* sem avaliar: o valor pode depender do parametro */
  t2 = (Token*)xalloc((int)sizeof(Token));
  *t2 = *t;
  t2->next = tg;
  return t2;
}

static Token* template_decl(Token* tok) { return template_decl2(tok, NULL); }

/* owner: a classe em cujo corpo o template aparece (NULL no topo). O
 * template de dentro de classe fica ligado ao nome no escopo dela e na lista
 * da classe, e e lido de novo a cada instancia da classe. */
static void tmpl_register(Tmpl* tm, Type* owner) {
  have_tmpl = 1;
  if (owner && !tm->is_class && class_named(owner, tm->name)) {
    tm->is_ctor = 1;
    class_root(owner)->user_ctor = 1;
    if (!owner->tctor) {
      Obj* ph = (Obj*)xalloc((int)sizeof(Obj));
      ph->name = tm->name;
      ph->ty = func_type(ty_void);
      ph->ty->no_proto = 1;
      ph->is_function = 1;
      ph->sym = -1;
      ph->tmpl = tm;
      ph->tok = tm->start;
      owner->tctor = ph;
    }
  } else if (owner && !tm->is_class) {
    Token* u;
    for (u = tm->start; u && u->kind != TK_EOF && !tok_punct(u, '('); u = u->next) {
      if (is_kw(u, k_static)) tm->is_static_fn = 1;
      while (tok_is(u, "__attribute__") && tok_punct(u->next, '(')) {   /* __attribute__((...)) static ... */
        Token* e = skip_balanced(u->next);
        Token* b;
        for (b = u; b->next != e; b = b->next) {}
        u = b;
        break;
      }
    }
  }
  if (!tm->is_class) {
    Tmpl* o;
    for (o = owner ? (Tmpl*)owner->mtmpls : tmpls; o; o = owner ? o->mnext : o->next)
      if (!o->is_class && o->name == tm->name) tm->ovl++;
  }
  if (!owner) {
    tm->next = tmpls;
    tmpls = tm;
    return;
  }
  tm->owner = owner;
  tm->sc = scope;
  tm->mnext = (Tmpl*)owner->mtmpls;
  owner->mtmpls = tm;
  push_scope(tm->name)->tmpl = tm;
}

static Token* template_decl2(Token* tok, Type* owner) {
  TParam* ps;
  Token* start;
  Token* t;
  Token* u;
  Token* prev = NULL;
  Tmpl* tm;
  TParam* ps2 = NULL;   /* parametros do membro, quando ele mesmo e um template */
  Tmpl* mdown = NULL;   /* membro de qual template de classe (definicao fora dela) */
  Token* mdargs = NULL;
  char* name = NULL;
  char* var_nm = NULL;
  int par = 0;
  tok = skip(tok->next, '<');
  if (tok_punct(tok, '>')) {
    /* template <> struct Nome<args> { ... };  -- a classe para esses
     * argumentos, escrita a mao: entra pronta na lista de instancias */
    Token* c = class_kw_clean(tok->next);
    if ((is_kw(c, k_class) || is_kw(c, k_struct)) && c->next->kind == TK_IDENT &&
        tok_punct(c->next->next, '<') && find_tmpl_tok(c->next, 1)) {
      Tmpl* st = find_tmpl_tok(c->next, 1);
      Token* after;
      Token* mt;
      Token* rest;
      TArg* as = parse_targs(&after, c->next->next->next, st, 0);
      char* key = tmpl_key(st, as);
      Inst* in;
      Type* ty = NULL;
      for (in = st->insts; in; in = in->next)
        if (in->key == key) ty = in->ty;
      if (ty && ty->is_complete) error_tok(c->next, "'%s' com esses argumentos ja foi usado", st->name);
      if (!ty) {
        ty = struct_type();
        ty->kind = TY_STRUCT;
        ty->size = -1;
        ty->is_class = 1;
        ty->tag_name = key;
        ty->tmpl = st;
        ty->targs = as;
        in = (Inst*)xalloc((int)sizeof(Inst));
        in->key = key;
        in->ty = ty;
        in->next = st->insts;
        st->insts = in;
        push_scope(key)->type_def = ty;
      }
      if (tok_punct(after, ';')) return after->next;
      inst_depth++;
      enter_scope();
      mt = named_tok(c->next, key);
      mt->next = after;
      push_tag(mt, ty);
      inst_alias = st->name;
      class_decl(&rest, mt, is_kw(c, k_struct));
      inst_alias = NULL;
      leave_scope();
      inst_depth--;
      return skip(rest, ';');
    }
    if (!owner) {
      /* template <> R f<args>(params) { corpo }  -- a funcao para esses
       * argumentos, escrita a mao. Os tokens sao guardados sem o <args>
       * e lidos no lugar do template quando a instancia for essa. */
      int fpar = 0;
      Token* v;
      for (v = tok->next; v->kind != TK_EOF; v = v->next) {
        if (tok_punct(v, '(')) fpar++;
        else if (tok_punct(v, ')')) fpar--;
        else if (fpar == 0 && (tok_punct(v, ';') || tok_punct(v, '{') || tok_punct(v, '='))) break;
        if (fpar == 0 && v->kind == TK_IDENT && !is_keyword(v) && tok_punct(v->next, '<') && find_tmpl_tok(v, 0) &&
            tok_punct(skip_angle(v->next), '(')) {
          FnSpec* fs = (FnSpec*)xalloc((int)sizeof(FnSpec));
          Token head;
          Token* cur = &head;
          Token* w;
          Token* e;
          for (w = tok->next; w != v; w = w->next) {   /* copia o comeco (tipo de retorno) */
            cur->next = (Token*)xalloc((int)sizeof(Token));
            *cur->next = *w;
            cur = cur->next;
          }
          cur->next = named_tok(v, v->name);
          cur->next->next = skip_angle(v->next);
          fs->name = v->name;
          fs->ns = ns_name;
          fs->targs = v->next->next;
          fs->start = head.next;
          fs->next = fn_specs;
          fn_specs = fs;
          fpar = 0;
          for (e = fs->start;; e = e->next) {
            if (e->kind == TK_EOF) error_tok(e, "falta ';'");
            if (tok_punct(e, '(')) fpar++;
            else if (tok_punct(e, ')')) fpar--;
            else if (fpar == 0 && tok_punct(e, ';')) return e->next;
            else if (fpar == 0 && tok_punct(e, '{')) {
              fs->has_body = 1;
              return skip_braces(e);
            }
          }
        }
      }
    }
    return tok->next;   /* template <> funcao: segue como declaracao comum */
  }
  ps = parse_tparams(&tok, tok);
  if (is_kw(tok, k_template) && tok_punct(tok->next, '<') && !tok_punct(tok->next->next, '>')) {
    /* template <da classe> template <do membro> Classe<...>::membro ... */
    ps2 = parse_tparams(&tok, tok->next->next);
  }
  start = tok;
  t = tok;
  while (is_kw(t, k_inline) || is_kw(t, k_static) || is_kw(t, k_constexpr) || is_kw(t, k_extern)) t = t->next;
  if (is_kw(t, k_friend)) {
    /* template <...> friend ...: pula a declaracao; a classe passa a nao conferir o acesso de fora */
    int fpar = 0;
    if (owner) owner->has_friends = 1;
    for (u = t;; u = u->next) {
      if (u->kind == TK_EOF) error_tok(u, "falta ';'");
      if (tok_punct(u, '(')) fpar++;
      else if (tok_punct(u, ')')) fpar--;
      else if (fpar == 0 && tok_punct(u, ';')) return u->next;
      else if (fpar == 0 && tok_punct(u, '{')) return skip_braces(u);
    }
  }
  t = class_kw_clean(t);
  if ((is_kw(t, k_class) || is_kw(t, k_struct)) && t->next->kind == TK_IDENT && !is_keyword(t->next)) {
    Token* a = t->next->next;
    if (tok_punct(a, '<')) {
      Tmpl* pt = find_tmpl_tok(t->next, 1);
      Spec* sp;
      if (!pt) error_tok(t->next, "especializacao de um template que nao existe");
      sp = (Spec*)xalloc((int)sizeof(Spec));
      sp->params = ps;
      sp->args = a->next;
      sp->start = t;
      sp->is_st = is_kw(t, k_struct);
      sp->next = pt->specs;
      pt->specs = sp;
      u = skip_angle(a);
      while (!tok_punct(u, '{') && !tok_punct(u, ';')) {
        if (u->kind == TK_EOF) error_tok(u, "falta '{'");
        u = u->next;
      }
      if (tok_punct(u, ';')) return u->next;
      return skip(skip_braces(u), ';');
    }
    if (tok_punct(a, '{') || tok_punct(a, ':') || tok_punct(a, ';') || tok_is(a, "final")) {
      tm = owner ? class_tmpl(owner, t->next->name) : find_tmpl_tok(t->next, 1);
      if (tm && (tm->owner != owner || (!owner && tm->ns != ns_name))) tm = NULL;
      if (!tm) {
        tm = (Tmpl*)xalloc((int)sizeof(Tmpl));
        tm->name = t->next->name;
        tm->is_class = 1;
        tmpl_register(tm, owner);
      }
      {
        /* os valores padrao podem ter vindo de uma declaracao anterior (template <class T = int> class X;) */
        TParam* op = tm->params;
        TParam* np = ps;
        for (; op && np; op = op->next, np = np->next)
          if (!np->def) np->def = op->def;
        if (tok_punct(a, ';') && tm->start) {
          /* ...ou esta declaracao so traz os valores padrao de um template ja definido */
          for (op = tm->params, np = ps; op && np; op = op->next, np = np->next)
            if (!op->def) op->def = np->def;
        }
      }
      if (!tok_punct(a, ';')) tm->has_body = 1;
      if (!tok_punct(a, ';') || !tm->start) {
        tm->params = ps;
        tm->start = t;
        tm->is_st = is_kw(t, k_struct);
        tm->ns = ns_name;
      }
      u = a;
      while (!tok_punct(u, '{') && !tok_punct(u, ';')) {
        if (u->kind == TK_EOF) error_tok(u, "falta '{'");
        u = u->next;
      }
      if (tok_punct(u, ';')) return u->next;
      return skip(skip_braces(u), ';');
    }
  }
  if (is_using(t)) {
    /* template <...> using Nome = tipo;  -- um apelido com parametros */
    Token* nm = t->next;
    u = skip_attribute(nm->next);
    if (!tok_punct(u, '=')) error_tok(u, "esperava '='");
    tm = (Tmpl*)xalloc((int)sizeof(Tmpl));
    tm->name = nm->name;
    tm->ns = ns_name;
    tm->is_class = 1;
    tm->params = ps;
    tm->start = t;
    tm->alias = u->next;
    tmpl_register(tm, owner);
    while (!tok_punct(u, ';')) {
      if (u->kind == TK_EOF) error_tok(u, "falta ';'");
      u = u->next;
    }
    return u->next;
  }
  /* funcao, ou membro de um template de classe definido fora dela */
  for (u = t;; u = u->next) {
    if (u->kind == TK_EOF) error_tok(u, "template sem fim");
    if (par == 0 && u->kind == TK_IDENT && !is_keyword(u) && tok_punct(u->next, '<') && find_tmpl_tok(u, 1)) {
      Token* v = skip_angle(u->next);
      if (tok_punct(v, P_SCOPE)) {
        /* Nome<...>::membro( e a definicao de um membro; Nome<...>::tipo nome(
         * e so o tipo de retorno de uma funcao */
        Token* w = v->next;
        if (tok_punct(w, '~') || is_kw(w, k_operator) ||
            (w->kind == TK_IDENT && (tok_punct(w->next, '(') || tok_punct(w->next, '=') ||
                                     tok_punct(w->next, ';') || tok_punct(w->next, '[')))) {
          mdown = find_tmpl_tok(u, 1);
          mdargs = u->next->next;
          break;
        }
      }
      /* Nome<...> no tipo de retorno: continua depois dele */
      prev = NULL;
      for (; u->next != v; u = u->next) {}
      continue;
    }
    if (is_kw(u, k_operator)) {
      Type* cv;
      Token* r;
      name = operator_name(&r, u, &cv)->name;
      break;
    }
    if (tok_punct(u, '(')) {
      if (par == 0 && prev && prev->kind == TK_IDENT && !is_keyword(prev) && !tok_is(prev, "decltype") &&
          !tok_is(prev, "alignas") && !tok_is(prev, "__underlying_type")) {
        name = prev->name;
        break;
      }
      par++;
    } else if (tok_punct(u, ')')) {
      par--;
    } else if (par == 0 && (tok_punct(u, ';') || tok_punct(u, '=') || tok_punct(u, '{'))) {
      if ((tok_punct(u, '=') || (tok_punct(u, '{') && tok_punct(u->next, '}'))) && prev && prev->kind == TK_IDENT &&
          !is_keyword(prev))
        var_nm = prev->name;   /* x = valor;  ou  x{};  */
      break;
    }
    prev = u;
  }
  if (var_nm && !mdown && !name) {
    /* template de variavel: Nome<args> vale a constante calculada com esses argumentos */
    tm = (Tmpl*)xalloc((int)sizeof(Tmpl));
    tm->name = var_nm;
    tm->ns = ns_name;
    tm->params = ps;
    tm->start = start;
    tm->is_var = 1;
    tmpl_register(tm, owner);
  } else
  if (mdown) {
    MemDef* d = (MemDef*)xalloc((int)sizeof(MemDef));
    MemDef** link = &mdown->defs;
    d->params = ps;
    d->start = start;
    d->args = mdargs;
    d->mparams = ps2;
    while (*link) link = &(*link)->next;
    *link = d;
  } else if (name) {
    tm = (Tmpl*)xalloc((int)sizeof(Tmpl));
    tm->name = name;
    tm->ns = ns_name;
    tm->params = ps;
    tm->start = start;
    tmpl_register(tm, owner);
  } else {
    error_tok(start, "template que o cc nao entende");
  }
  par = 0;
  {
    int arrow = 0;   /* depois de "->" (tipo de retorno no fim): um { dentro de <...> nao e o corpo */
    int ang = 0;
    for (u = start;; u = u->next) {
      if (u->kind == TK_EOF) error_tok(u, "template sem fim");
      if (tok_punct(u, '(')) par++;
      else if (tok_punct(u, ')')) par--;
      else if (par == 0 && tok_punct(u, P_ARROW)) arrow = 1;
      else if (par == 0 && tok_punct(u, ':') && !arrow) fix_init_braces(u);   /* lista do construtor */
      else if (arrow && par == 0 && tok_punct(u, '<')) ang++;   /* dentro de (...) o '<' pode ser "menor que" */
      else if (arrow && par == 0 && tok_punct(u, '>')) ang--;
      else if (arrow && par == 0 && tok_punct(u, P_SHR)) ang -= 2;
      else if (par == 0 && tok_punct(u, ';')) return u->next;
      else if (par == 0 && ang <= 0 && tok_punct(u, '{')) return skip_braces(u);
    }
  }
}

static int is_function_decl(Token* tok, Type* base) {
  Type* ty;
  if (tok_punct(tok, ';')) return 0;
  if (opt_cpp && is_struct(base) && base->is_class && ctor_head(base) && !inst_depth) local_ctor_ok = 2;
  ty = declarator(&tok, tok, base);
  local_ctor_ok = 0;
  return ty->kind == TY_FUNC;
}

/* C++: [[nodiscard]], [[maybe_unused]]... nao mudam nada aqui; saem da
 * lista de tokens antes de comecar. */
static Token* strip_attrs(Token* tok) {
  Token head;
  Token* cur = &head;
  head.next = tok;
  while (cur->next && cur->next->kind != TK_EOF) {
    Token* t = cur->next;
    if (tok_punct(t, '[') && tok_punct(t->next, '[') && !t->next->space) {
      int d = 0;
      Token* u = t;
      for (;; u = u->next) {
        if (u->kind == TK_EOF) break;
        if (tok_punct(u, '[')) d++;
        else if (tok_punct(u, ']') && --d == 0) break;
      }
      if (u->kind != TK_EOF && d == 0) {
        cur->next = u->next;
        continue;
      }
    }
    cur = t;
  }
  return head.next;
}

/* C++: funcoes inline, metodos escritos na classe, instancias de template e
 * vtables so vao para o .OBJ quando alguem usa. Marca o que se alcanca a
 * partir do que o arquivo exporta e tira a definicao do resto. */
static int prune_off;
static Obj* live_from;   /* -vsoft: a funcao cujo corpo esta sendo percorrido */

static void mark_live(Obj* o);

static void mark_node(Node* n) {
  for (; n; n = n->next) {
    if (n->var && !n->var->is_local) mark_live(n->var);
    if (n->asmi) prune_off = 1;   /* asm pode citar simbolos pelo nome */
    mark_node(n->lhs);
    mark_node(n->rhs);
    mark_node(n->cond);
    mark_node(n->then);
    mark_node(n->els);
    mark_node(n->init);
    mark_node(n->inc);
    mark_node(n->body);
    mark_node(n->args);
  }
}

static void mark_live(Obj* o) {
  Reloc* r;
  if (!o || o->live) return;
  o->live = 1;
  if (opt_trace_soft && o->is_function && !o->body && !o->is_definition && live_from)
    fprintf(stderr, "    sem corpo: %s, usada por %s\n", o->name, live_from->name);
  if (o->is_function && o->body) {
    Obj* save = live_from;
    live_from = o;
    mark_node(o->body);
    live_from = save;
    for (r = o->rel; r; r = r->next) mark_live(r->target);
    return;
  }
  if (o->is_function) mark_node(o->body);
  for (r = o->rel; r; r = r->next) mark_live(r->target);
}

static void prune_unused(void) {
  Obj* o;
  prune_off = 0;
  for (o = globals; o; o = o->next)
    if (o->is_definition && (!o->is_static || o->is_export || o->section)) {
      if (opt_trace_soft) fprintf(stderr, "    raiz: %s%s\n", o->name, o->is_function ? "()" : "");
      mark_live(o);
    }
  if (prune_off) return;
  for (o = globals; o; o = o->next)
    if (o->is_definition && o->is_static && !o->live && !o->is_export && !o->section) {
      o->is_definition = 0;
      o->body = NULL;
    }
}

Obj* parse(Token* tok) {
  init_keywords();
  if (opt_cpp) tok = strip_attrs(tok);
  globals = NULL;
  scope = NULL;
  cur_fn = NULL;
  cur_loop = NULL;
  cur_brk = NULL;
  cur_switch = NULL;
  cur_class = NULL;
  ns_name = NULL;
  namespaces = NULL;
  used_ns = NULL;
  inline_ns = NULL;
  blk_n = 0;
  call_direct = 0;
  dtor_stack = NULL;
  pend_cls = NULL;
  pend_kind = 0;
  raw_symbol = 0;
  scope_depth = 0;
  have_ops = 0;
  last_member = NULL;
  tmpls = NULL;
  ginits = NULL;
  inst_log = NULL;
  fn_trying = NULL;
  inst_fn_key = NULL;
  have_tmpl = 0;
  fn_specs = NULL;
  lazies = NULL;
  inst_alias = NULL;
  inst_fn_name = NULL;
  inst_depth = 0;
  temps = NULL;
  cond_depth = 0;
  enter_scope();
  ty_schar = copy_type(ty_char);
  ty_schar->origin = NULL;
  ty_schar->sigc = 'a';
  ty_ldouble = copy_type(ty_double);
  ty_ldouble->origin = NULL;
  ty_ldouble->sigc = 'e';
  ty_wchar = copy_type(opt_lp64 ? ty_int : ty_ushort);
  ty_wchar->origin = NULL;
  ty_wchar->sigc = 'w';
  ty_c16 = copy_type(ty_ushort);
  ty_c16->origin = NULL;
  ty_c16->sigc = 'q';
  ty_c32 = copy_type(ty_uint);
  ty_c32->origin = NULL;
  ty_c32->sigc = 'Q';
  ty_nullptr = pointer_to(ty_void);
  ty_nullptr->sigc = 'n';
  ty_auto = copy_type(ty_int);
  ty_auto->origin = NULL;
  /* em C++ wchar_t, char16_t e char32_t sao tipos da linguagem */
  if (opt_cpp) {
    push_scope(K("wchar_t"))->type_def = ty_wchar;
    push_scope(K("char16_t"))->type_def = ty_c16;
    push_scope(K("char32_t"))->type_def = ty_c32;
  }
  while (tok->kind != TK_EOF) {
    VarAttr attr;
    Type* base;
    if (tok_punct(tok, ';')) {
      tok = tok->next;
      continue;
    }
    if (blk_n && tok_punct(tok, '}')) {
      ns_name = blk_ns[--blk_n];
      while (blk_mid_n && blk_mid_at[blk_mid_n - 1] >= blk_n) blk_mid_n--;
      tok = tok->next;
      continue;
    }
    if (is_kw(tok, k_extern) && tok->next->kind == TK_STR) {
      /* extern "C" { ... } e extern "C" declaracao; */
      if (tok_punct(tok->next->next, '{')) {
        if (blk_n >= 32) error_tok(tok, "blocos demais");
        blk_ns[blk_n++] = ns_name;
        tok = tok->next->next->next;
        continue;
      }
      tok = tok->next->next;
    }
    if (is_using(tok)) {
      tok = using_decl(tok);
      continue;
    }
    if (unsupported_kw(tok)) error_tok(tok, "'%s' ainda nao entra neste C++", tok->name);
    if (is_kw(tok, k_static_assert)) {
      tok = static_assert_decl(tok);
      continue;
    }
    if ((is_kw(tok, k_extern) && is_kw(tok->next, k_template)) ||
        (is_kw(tok, k_template) && !tok_punct(tok->next, '<'))) {
      /* extern template ...; e template class X<int>;  -- pedidos de
       * instancia: aqui cada arquivo instancia o que usa */
      while (!tok_punct(tok, ';')) {
        if (tok->kind == TK_EOF) error_tok(tok, "falta ';'");
        tok = tok->next;
      }
      tok = tok->next;
      continue;
    }
    if (is_kw(tok, k_template)) {
      tok = template_decl(tok);
      continue;
    }
    if (is_kw(tok, k_inline) && is_kw(tok->next, k_namespace) && tok->next->next->kind == TK_IDENT &&
        tok_punct(skip_attribute(tok->next->next->next), '{')) {
      /* inline namespace X { ... }: os nomes sao do namespace de fora */
      NsName* in = (NsName*)xalloc((int)sizeof(NsName));
      in->name = ns_name ? join_name(ns_name, tok->next->next->name) : tok->next->next->name;
      in->next = inline_ns;
      inline_ns = in;
      if (blk_n >= 32) error_tok(tok, "blocos demais");
      blk_ns[blk_n++] = ns_name;
      tok = skip_attribute(tok->next->next->next)->next;
      continue;
    }
    if (is_kw(tok, k_namespace)) {
      char* name;
      if (blk_n >= 32) error_tok(tok, "blocos demais");
      blk_ns[blk_n++] = ns_name;
      tok = tok->next;
      if (tok_punct(tok, '{')) {   /* namespace { ... }: os nomes ficam no de fora */
        tok = tok->next;
        continue;
      }
      name = get_ident(tok);
      if (ns_name) name = join_name(ns_name, name);
      while (opt_cpp && tok_punct(tok->next, P_SCOPE) && tok->next->next->kind == TK_IDENT) {
        /* namespace A::B { ... }  (C++17): B dentro de A, com um so '}' no fim */
        add_ns(name);
        if (blk_mid_n < 32) {
          blk_mid[blk_mid_n] = name;
          blk_mid_at[blk_mid_n++] = blk_n - 1;
        }
        tok = tok->next->next;
        name = join_name(name, get_ident(tok));
      }
      tok = skip(tok->next, '{');
      add_ns(name);
      ns_name = name;
      continue;
    }
    memset(&attr, 0, sizeof(attr));
    base = declspec(&tok, tok, &attr);
    if (attr.is_typedef) {
      tok = parse_typedef(tok, base);
      continue;
    }
    if (is_function_decl(tok, base)) {
      tok = function(tok, base, &attr);
      continue;
    }
    tok = global_variable(tok, base, &attr, 1);
  }
  global_init();
  run_lazies();
  if (opt_cpp) prune_unused();
  return globals;
}

/* -dump-layout: para cada struct/union do escopo do arquivo (tag ou typedef),
 * escreve _Static_assert de sizeof, _Alignof e offsetof com os valores do cc.
 * Colados depois do proprio fonte, o gcc confere se o layout bate. */
static void dump_one(FILE* f, const char* ref, const char* label, Type* ty) {
  Member* m;
  if (!ty->is_complete || ty->is_class || ty->size < 0) return;
  fprintf(f, "_Static_assert(sizeof(%s) == %d, \"sizeof %s\");\n", ref, ty->size, label);
  fprintf(f, "_Static_assert(_Alignof(%s) == %d, \"align %s\");\n", ref, ty->align, label);
  for (m = ty->members; m; m = m->next) {
    if (!mem_data(m) || !m->name || m->ty->kind == TY_FUNC) continue;
    fprintf(f, "_Static_assert(__builtin_offsetof(%s, %.*s) == %d, \"%s.%.*s\");\n", ref,
            m->name->len, m->name->loc, m->offset, label, m->name->len, m->name->loc);
  }
}

void dump_layouts(FILE* f) {
  Scope* sc = scope;
  TagScope* t;
  int i;
  char ref[300];
  while (sc->next) sc = sc->next;
  for (t = sc->tags; t; t = t->next) {
    if (!is_struct(t->ty)) continue;
    sprintf(ref, "%s %.250s", t->ty->kind == TY_UNION ? "union" : "struct", t->name);
    dump_one(f, ref, t->name, t->ty);
  }
  for (i = 0; i < SHASH; i++) {
    VarScope* v;
    for (v = sc->vars[i]; v; v = v->next)
      if (v->type_def && is_struct(v->type_def)) dump_one(f, v->name, v->name, v->type_def);
  }
}
