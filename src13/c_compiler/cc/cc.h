/* cc.h - Compilador C do SO: pre-processador, parser e gerador i386 (COBJ).
 * Escrito em C simples para compilar no Linux (gcc) e em si mesmo. */
#ifndef CC_H
#define CC_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdarg.h>
#include <setjmp.h>

typedef struct Token Token;
typedef struct Hideset Hideset;
typedef struct Type Type;
typedef struct Member Member;
typedef struct Obj Obj;
typedef struct Node Node;
typedef struct Reloc Reloc;
typedef struct VSlot VSlot;
typedef struct EnumVal EnumVal;

/* ---------- util.c ---------- */
void* xalloc(int n);
char* xstrndup(const char* s, int n);
char* xstrdup(const char* s);
char* intern(const char* s, int n);
char* format(const char* fmt, ...);
/* Erro que nao encerra: com err_soft apontando para um ponto de volta, error
 * e error_tok pulam para la sem escrever nada (uma tentativa de instanciar um
 * template que nao serve). O buffer e maior que qualquer jmp_buf. */
typedef struct {
  long long w[40];
} SoftBuf;
extern SoftBuf* err_soft;
extern int opt_trace_soft;
/* nomes como __is_class e __is_base_of: 1 se o cc responde a pergunta */
int cc_type_builtin(const char* name);
/* recurso de C++ pelo nome que o clang da (cxx_decltype, is_constructible...) */
int cc_has_feature(const char* name);
#define SOFT_SET(b) setjmp((void*)(b)->w)
void error(const char* fmt, ...);
void error_tok(Token* t, const char* fmt, ...);
void warn_tok(Token* t, const char* fmt, ...);
char* read_file(const char* path, int* len);

typedef struct {
  char* p;
  int len;
  int cap;
} Buf;
void buf_add(Buf* b, const void* p, int n);
void buf_byte(Buf* b, int c);
void buf_u32(Buf* b, unsigned v);

/* ---------- lex.c ---------- */
enum {
  TK_IDENT, TK_PUNCT, TK_NUM, TK_CHAR, TK_STR, TK_EOF
};

/* pontuacao de mais de um caractere (os simples usam o proprio char) */
enum {
  P_ARROW = 256, P_INC, P_DEC, P_SHL, P_SHR, P_LE, P_GE, P_EQ, P_NE, P_LAND, P_LOR,
  P_ADD_EQ, P_SUB_EQ, P_MUL_EQ, P_DIV_EQ, P_MOD_EQ, P_AND_EQ, P_OR_EQ, P_XOR_EQ,
  P_SHL_EQ, P_SHR_EQ, P_ELLIPSIS, P_HASHHASH, P_SCOPE
};

typedef struct {
  char* name;
  char* text;
  int len;
} SrcFile;

struct Token {
  int kind;
  int punct;
  Token* next;
  char* loc;   /* texto original */
  int len;
  char* name;  /* TK_IDENT: nome internado */
  SrcFile* file;
  int line;
  int bol;     /* primeiro do linha */
  int space;   /* espaco antes */
  Hideset* hs;
  Token* origin; /* token da macro que gerou este (para mensagens) */
  /* literais */
  long long ival;
  double fval; /* numero float/double */
  Type* ty;    /* tipo do numero/char/string */
  char* str;   /* string decodificada (com NUL) */
  int slen;    /* bytes incluindo o NUL */
};

Token* tokenize(SrcFile* f);
Token* tokenize_string(char* text, SrcFile* f, int line);
SrcFile* new_file(char* name, char* text, int len);
Token* new_eof(Token* ref);
int tok_is(Token* t, const char* s);
int tok_punct(Token* t, int p);
char* tok_text(Token* t);
void convert_number(Token* t);

/* ---------- pp.c ---------- */
void pp_add_include(char* dir);
void pp_define(char* def);
void pp_init(void);
void pp_reset(void);
Token* preprocess(Token* tok);
Token* pp_file(char* path);
extern char* pp_main_file;

/* ---------- type.c ---------- */
enum {
  TY_VOID, TY_BOOL, TY_CHAR, TY_SHORT, TY_INT, TY_LONG, TY_LLONG, TY_ENUM,
  TY_PTR, TY_ARRAY, TY_FUNC, TY_STRUCT, TY_UNION, TY_FLOAT, TY_DOUBLE
};

struct Type {
  int kind;
  int size;
  int align;
  int is_unsigned;
  Type* base;        /* ponteiro/array: elemento; funcao: retorno */
  int array_len;     /* -1: sem tamanho */
  Token* name;       /* declarador */
  /* struct/union */
  Member* members;
  int is_complete;
  /* funcao */
  Type* params;      /* lista ligada por next */
  Type* next;
  int is_variadic;
  int no_proto;      /* int f() */
  Type* origin;      /* copia de onde veio */
  int is_class;      /* struct declarado com class */
  int is_ref;        /* ponteiro que e uma referencia T& */
  Type* parent;      /* classe base; subobjeto no offset 0 */
  char* tag_name;    /* nome internado da classe */
  int is_msabi;      /* funcao __attribute__((ms_abi)): rcx, rdx, r8, r9 (UEFI) */
  Token* def_tok;    /* parametro: comeco do valor padrao (C++), ou NULL */
  int is_ppack;      /* parametro "Args... a" num molde: casa com todos os argumentos que sobram */
  char* pack_base;   /* parametro a#i de um pacote ja aberto: o nome do pacote (a) */
  Type* outer;       /* classe declarada dentro de outra: a de fora (ve os membros dela) */
  void* xvuses;      /* vtables das bases extras dentro desta classe (o construtor poe os ponteiros) */
  char* cns;         /* namespace onde a classe foi declarada (entra no nome dos simbolos) */
  int is_lambda;     /* classe gerada para uma lambda: os corpos sao compilados na hora */
  int user_ctor;     /* a classe tem construtor escrito pelo usuario (nao e um agregado) */
  int has_friends;   /* a classe declarou algum friend: o acesso de fora nao e conferido */
  char* link_tag;    /* nome para simbolos e assinaturas: Fora_Dentro (feito por link_name) */
  void* epacks;      /* funcao: nomes dos pacotes de parametros que ficaram vazios */
  int is_const_fn;   /* funcao: metodo "const" (C++); entra na assinatura */
  /* classe com metodo virtual */
  VSlot* vslots;     /* entradas da vtable, as da base primeiro */
  int nvslots;
  int has_vptr;      /* tem o ponteiro da vtable (proprio ou herdado) */
  int vptr_off;      /* onde ele fica no objeto */
  Obj* vtbl;         /* a tabela neste arquivo, criada quando um construtor precisa */
  EnumVal* evals;    /* enum: os nomes, para Tipo::NOME (C++) */
  /* templates (as estruturas ficam no parse.c) */
  void* tmpl;        /* classe: o template de onde saiu */
  void* targs;       /* e com quais argumentos */
  int tparam;        /* parametro de template ainda sem valor (deducao): indice + 1 */
  void* scoped;      /* classe: tipos declarados dentro dela (Classe::Tipo) */
  void* mtmpls;      /* classe: templates declarados dentro dela */
  void* cscope;      /* classe: o escopo do corpo dela (tipos, static e enums de dentro) */
  Obj* tctor;        /* classe com construtor que e template: o nome pendente para as chamadas */
  /* C++: qualificadores e tipos que so diferem no nome (so em .cpp) */
  int is_const;      /* copia const do tipo em origin */
  int is_volatile;
  int sigc;          /* letra propria na assinatura: signed char, wchar_t, long double... */
  Type** xbl;        /* classe: as bases alem da primeira, ja durante a leitura do corpo */
  int nxbl;
  Type* mp_cls;      /* ponteiro para membro (M T::*): a classe T; o valor e o deslocamento + 1 */
  Type* mp_ty;       /* ...e o tipo M do campo */
  Type* copies;      /* struct/classe: as copias (const, alinhadas, parametros)... */
  Type* copy_next;   /* ...que o sync_struct poe em dia quando a classe fica completa */
  int keep_align;    /* copia com alinhamento proprio: o sync nao mexe */
};

struct EnumVal {
  EnumVal* next;
  char* name;
  int val;
};

/* Uma entrada da vtable: metodo virtual pelo nome e pela assinatura. */
struct VSlot {
  VSlot* next;
  char* name;        /* nome internado; "~" e o destrutor */
  char* sig;         /* assinatura dos parametros (sem o this) */
  Obj* fn;           /* quem atende nesta classe; NULL = virtual puro */
  Type* fty;         /* tipo da funcao como foi declarada */
  int idx;
};

struct Member {
  Member* next;
  Type* ty;
  Token* name;
  int offset;
  int is_method;
  int is_ctor;
  int is_dtor;
  int is_static;     /* membro static: funcao sem this, ou variavel global Classe_nome */
  int is_base;       /* subobjeto de uma classe base (sem nome); a primeira base fica no offset 0 */
  Token* init_tok;   /* C++: valor inicial escrito no campo (int x = 5; / int x{5};): comeco da expressao */
  int init_zero;     /* idem, quando o valor e "{}": o campo comeca zerado */
  int access;        /* 0 public, 1 private, 2 protected */
  char* mangle;      /* funcao global do metodo */
  Type* owner;
};

extern Type* ty_void;
extern Type* ty_bool;
extern Type* ty_char;
extern Type* ty_uchar;
extern Type* ty_short;
extern Type* ty_ushort;
extern Type* ty_int;
extern Type* ty_uint;
extern Type* ty_long;
extern Type* ty_ulong;
extern Type* ty_llong;
extern Type* ty_ullong;
extern Type* ty_float;
extern Type* ty_double;

int is_integer(Type* t);
int is_ptr_like(Type* t);   /* ponteiro ou array */
int is_scalar(Type* t);
int is_64(Type* t);
int is_flonum(Type* t);     /* float ou double */
int is_numeric(Type* t);    /* inteiro ou flonum */
int is_struct(Type* t);
Type* copy_type(Type* t);
void sync_struct(Type* root);   /* a struct mudou: atualiza as copias dela */
Type* pointer_to(Type* base);
Type* array_of(Type* base, int len);
Type* func_type(Type* ret);
Type* enum_type(void);
Type* struct_type(void);
void add_type(Node* n);
int type_compatible(Type* a, Type* b);

/* ---------- parse.c ---------- */
enum {
  ND_NULL_EXPR, ND_ADD, ND_SUB, ND_MUL, ND_DIV, ND_MOD, ND_BAND, ND_BOR, ND_BXOR,
  ND_SHL, ND_SHR, ND_EQ, ND_NE, ND_LT, ND_LE, ND_ASSIGN, ND_COND, ND_COMMA,
  ND_MEMBER, ND_ADDR, ND_DEREF, ND_NOT, ND_BNOT, ND_NEG, ND_LOGAND, ND_LOGOR,
  ND_RETURN, ND_IF, ND_FOR, ND_DO, ND_SWITCH, ND_CASE, ND_BLOCK, ND_GOTO, ND_LABEL,
  ND_FUNCALL, ND_EXPR_STMT, ND_VAR, ND_NUM, ND_CAST, ND_MEMZERO, ND_BREAK, ND_CONTINUE,
  ND_ASM, ND_BUILTIN /* __atomic_*, __sync_*, __builtin_*: nome em label */
};

/* asm inline do GNU C: __asm__ volatile("tpl" : saidas : entradas : clobbers) */
typedef struct {
  char* cons;        /* restricao, ex. "=a", "Nd", "+r", "m", "0" */
  char* name;        /* %[nome], ou NULL */
  Node* expr;        /* lvalue (saida) ou valor (entrada) */
  int is_const;      /* entrada constante (para "i", "n", "N") */
  long long cval;
} AsmOp;

typedef struct {
  char* tpl;         /* template AT&T, com as escapes ja decodificadas */
  AsmOp* outs;
  int nout;
  AsmOp* ins;
  int nin;
  char** clob;
  int nclob;
} AsmInfo;

struct Node {
  int kind;
  Type* ty;
  Token* tok;
  Node* next;
  Node* lhs;
  Node* rhs;
  Node* cond;
  Node* then;
  Node* els;
  Node* init;
  Node* inc;
  Node* body;
  Member* member;
  Type* func_ty;
  Node* args;
  Obj* ret_buf;   /* struct devolvida por valor */
  Obj* var;
  long long val;
  double fval;    /* ND_NUM de tipo float/double */
  /* rotulos */
  int brk;
  int cont;
  char* label;
  int label_id;
  int sdepth;        /* laco/switch: a profundidade do escopo na entrada (destrutores no break/continue) */
  Node* goto_next;
  Node* label_next;
  Node* case_next;
  Node* default_case;
  Node* target;   /* break/continue: laco ou switch (fora da arvore) */
  AsmInfo* asmi;  /* ND_ASM */
};

typedef struct InitData InitData;
struct Reloc {
  Reloc* next;
  int offset;
  Obj* target;
  long long addend;
};

struct Obj {
  Obj* next;
  char* name;
  Type* ty;
  Token* tok;
  int is_local;
  int has_lconst;      /* C++: const inteiro local com valor constante (serve de tamanho de array) */
  long long lconst;
  int offset;          /* local: relativo a ebp */
  int is_function;
  int is_definition;
  int is_static;
  int is_extern;
  int is_export;
  int is_tentative;
  int is_string;
  int is_weak;         /* __attribute__((weak)) */
  char* section;       /* __attribute__((section("..."))) */
  int vreg;            /* gen64: local num registrador (indice + 1); 0 = memoria */
  int noreg;           /* gen64: endereco tomado (&x, asm) */
  int uses;            /* gen64: usos ponderados (laco pesa mais) */
  /* global */
  char* init_data;
  Reloc* rel;
  int sym;             /* indice no .OBJ, -1 se ainda nao tem */
  int sect;            /* onde ficou: COB_SECT_* */
  int value;           /* offset na secao */
  /* funcao */
  Obj* params;
  Node* body;
  Obj* locals;
  int stack_size;
  int ret_struct;      /* devolve struct: ponteiro escondido em [ebp+16] */
  Node* gotos;
  Node* labels;
  int used;
  int method_kind;   /* 0 funcao, 1 metodo, 2 construtor, 3 destrutor */
  Type* method_cls;
  Obj* ovl_next;     /* C++: outra funcao com o mesmo nome e outros parametros */
  int is_copy_impl;  /* construtor de copia escrito pelo cc: copia os bytes e refaz os membros */
  void* tmpl;        /* nome de template de funcao numa chamada: resolvido pelos argumentos */
  void* targs;       /* argumentos dados entre < > */
  Obj* tplain;       /* funcao comum de mesmo nome, que tem a preferencia */
  Obj* try_next;     /* instancia de template sendo compilada (pilha) */
  int dead;          /* a tentativa de instanciar deu erro: e como se nao existisse */
  int is_trivial;    /* construtor sem argumentos que nao faz nada (= default) */
  int has_lazy;      /* o corpo ja esta na fila dos que esperam uso */
  void* tscope;      /* instancia de template de funcao: o escopo com os argumentos (valores padrao sao lidos nele) */
  int vslot;         /* metodo virtual: indice na vtable + 1; 0 = chamada direta */
  int cstr_len;      /* constexpr Tipo x("texto"): tamanho do texto + 1 (x.size() vira constante) */
  int live;          /* C++: alcancado a partir do que o arquivo exporta (o resto nao e emitido) */
};

Obj* parse(Token* tok);
void dump_layouts(FILE* f);   /* -dump-layout: _Static_assert para o gcc conferir */
long long const_expr_value(Node* n);

/* ---------- gen.c ---------- */
void codegen(Obj* globals, const char* out_path);
/* ---------- gen64.c ---------- */
void codegen64(Obj* globals, FILE* out);

/* ---------- main.c ---------- */
extern int opt_warn;
extern int opt_c_only;
extern int opt_cpp;     /* arquivo .cpp/.cc/.cxx: sobrecarga de funcoes ligada */
extern int opt_lp64;    /* -m64: LP64, gen64.c (texto NASM -> ELF64) */
extern int opt_no_sse;  /* -mno-sse: sem xmm (kernel); float vira erro */
extern Type* ty_size_t; /* unsigned int (x32) / unsigned long (LP64) */
extern Type* ty_intptr; /* int (x32) / long (LP64): ptrdiff_t e indices */
void type_init(void);
int ptr_size(void);

#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
int align_to(int n, int a);

#endif
