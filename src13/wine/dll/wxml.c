/*
 * wxml.c - MSXML minimo: DOMDocument (3.0 e 6.0) com parser, arvore, escrita
 * e XPath.
 *
 * Quem usa: o OfficeSetup.exe (Click-to-Run), que le o VersionDescriptor.xml.
 *
 * Cada no da arvore e o proprio objeto COM: o mesmo no devolve sempre o mesmo
 * ponteiro. Quem segura a memoria e o documento: toda referencia a um no, lista
 * ou mapa conta tambem no documento, e a arvore inteira sai quando a ultima
 * referencia sai (como no MSXML, soltar o documento nao derruba os nos em uso).
 *
 * As vtables sao funcoes WINAPI com a assinatura exata: no WINE32 (stdcall) a
 * funcao tira os argumentos da pilha, e um VARIANT por valor ocupa 16 bytes.
 *
 * Fora: DTD (pulado), esquemas, XSLT, eventos e IDispatch (E_NOTIMPL). O texto
 * fica em UTF-8 por dentro.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

typedef int hr;
#define X_OK 0
#define X_FALSE 1
#define X_NOTIMPL ((hr)0x80004001)
#define X_NOINTERFACE ((hr)0x80004002)
#define X_POINTER ((hr)0x80004003)
#define X_FAIL ((hr)0x80004005)
#define X_NOMEM ((hr)0x8007000E)
#define X_INVALID ((hr)0x80070057)

#define T_ELEM 1
#define T_ATTR 2
#define T_TEXT 3
#define T_CDATA 4
#define T_ENTREF 5
#define T_PI 7
#define T_COMMENT 8
#define T_DOC 9
#define T_FRAG 11

const uint8_t* wfile_map(const char* path, uint64_t* size, void** tofree); /* file.c */

/* VARIANT: 16 bytes no x86, 24 no x64 */
struct xvar {
  uint16_t vt, r1, r2, r3;
  union {
    void* p;
    int i;
    short s;
    wchar16* b;
    void* rec[2];
  } u;
};
#define VT_NULL_ 1
#define VT_I2_ 2
#define VT_I4_ 3
#define VT_BSTR_ 8
#define VT_DISPATCH_ 9
#define VT_BOOL_ 11
#define VT_VARIANT_ 12
#define VT_UNKNOWN_ 13
#define VT_BYREF_ 0x4000
#define VT_ARRAY_UI1_ 0x2011

struct xdoc;
struct xnode {
  const void* const* vt;
  volatile int refs;
  int type;
  struct xdoc* doc;
  char* name;
  char* value;
  struct xnode *parent, *first, *last, *prev, *next;
  struct xnode* attrs; /* elemento: o primeiro atributo (ligados por next/prev) */
  struct xnode* all;   /* todos os nos do documento, para soltar */
  int ord;             /* ordem no documento (so durante o XPath) */
};
struct xdoc {
  struct xnode n; /* primeiro: o documento tambem e um no */
  volatile int total;
  struct xnode* all;
  char* selns; /* setProperty SelectionNamespaces */
  short xslpat; /* SelectionLanguage XSLPattern (padrao do 3.0): nome sem prefixo casa pelo nome qualificado */
  char* url;
  short async_, validate, resolve, preserve;
  int err, line, col, pos; /* parseError */
  char reason[160];
};
/* NodeList (selectNodes, childNodes) e NamedNodeMap (attributes) */
struct xlist {
  const void* const* vt;
  volatile int refs;
  struct xdoc* doc;
  struct xnode* owner; /* lista viva: filhos ou atributos de owner */
  struct xnode** a;    /* lista fixa */
  int n, at;
};
struct xerrobj {
  const void* const* vt;
  volatile int refs;
  int err, line, col, pos;
  char reason[160];
  char* url;
};

static const void* const doc_vt[84];
static const void* const elem_vt[52];
static const void* const attr_vt[46];
static const void* const text_vt[52];
static const void* const pi_vt[46];
static const void* const node_vt[43];
static const void* const list_vt[12];
static const void* const map_vt[17];
static const void* const err_vt[14];

/* ---------- texto ---------- */
struct sbuf {
  char* s;
  int n, cap, bad;
};
static void sb_put(struct sbuf* b, const char* s, int n) {
  if (b->bad) return;
  if (n < 0) n = (int)strlen(s);
  if (b->n + n + 1 > b->cap) {
    int cap = (b->n + n + 1) * 2 + 64;
    char* p = (char*)k_malloc((unsigned)cap);
    if (!p) {
      b->bad = 1;
      return;
    }
    if (b->s) {
      memcpy(p, b->s, (size_t)b->n);
      k_free(b->s);
    }
    b->s = p;
    b->cap = cap;
  }
  memcpy(b->s + b->n, s, (size_t)n);
  b->n += n;
  b->s[b->n] = 0;
}
static char* xdupn(const char* s, int n) {
  char* d = (char*)k_malloc((unsigned)n + 1);
  if (!d) return 0;
  memcpy(d, s, (size_t)n);
  d[n] = 0;
  return d;
}
static char* xdup(const char* s) { return xdupn(s ? s : "", s ? (int)strlen(s) : 0); }
static const char* xs(const char* s) { return s ? s : ""; }

static wchar16* xbstr(const char* s) {
  wchar16*(WINAPI * alloc)(const wchar16*, DWORD);
  wchar16* w;
  int n;
  alloc = (wchar16 * (WINAPI*)(const wchar16*, DWORD)) builtin_lookup("SysAllocStringLen");
  if (!alloc) return 0;
  n = wutf8_to_16(xs(s), -1, 0, 0);
  w = alloc(0, (DWORD)n);
  if (w) wutf8_to_16(xs(s), -1, w, n);
  return w;
}
static hr out_bstr(wchar16** out, const char* s) {
  if (!out) return X_INVALID;
  *out = xbstr(s);
  return *out ? X_OK : X_NOMEM;
}
static char* xfromw(const wchar16* w) { return w ? wdup16to8(w) : xdup(""); }
static void xitoa(char* d, int v) {
  char t[16];
  int n = 0, neg = v < 0;
  unsigned u = neg ? 0u - (unsigned)v : (unsigned)v;
  do t[n++] = (char)('0' + u % 10);
  while ((u /= 10) != 0);
  if (neg) *d++ = '-';
  while (n) *d++ = t[--n];
  *d = 0;
}
/* VARIANT -> texto novo (0 = tipo que nao vira texto) */
static char* xvar_text(const struct xvar* v) {
  char t[16];
  if (v->vt == (VT_BYREF_ | VT_VARIANT_) && v->u.p) v = (const struct xvar*)v->u.p;
  switch (v->vt) {
    case VT_BSTR_: return xfromw(v->u.b);
    case VT_BYREF_ | VT_BSTR_: return v->u.p ? xfromw(*(wchar16**)v->u.p) : 0;
    case VT_I4_: xitoa(t, v->u.i); return xdup(t);
    case VT_I2_: xitoa(t, v->u.s); return xdup(t);
    case VT_BOOL_: return xdup(v->u.s ? "true" : "false");
    case 0:
    case VT_NULL_: return xdup("");
    default: return 0;
  }
}

/* ---------- referencias ---------- */
static int xinc(volatile int* p) { return __sync_add_and_fetch(p, 1); }
static int xdec(volatile int* p) { return __sync_sub_and_fetch(p, 1); }
static void free_nodes(struct xdoc* d) {
  struct xnode *n = d->all, *nx;
  for (; n; n = nx) {
    nx = n->all;
    if (n->name) k_free(n->name);
    if (n->value) k_free(n->value);
    k_free(n);
  }
  d->all = 0;
}
static void doc_hold(struct xdoc* d) { xinc(&d->total); }
static void doc_drop(struct xdoc* d) {
  if (xdec(&d->total) > 0) return;
  free_nodes(d);
  if (d->selns) k_free(d->selns);
  if (d->url) k_free(d->url);
  k_free(d);
}
static struct xnode* nref(struct xnode* n) {
  if (n) {
    xinc(&n->refs);
    doc_hold(n->doc);
  }
  return n;
}
static hr out_node(void** out, struct xnode* n) {
  if (!out) return X_INVALID;
  *out = nref(n);
  return n ? X_OK : X_FALSE;
}

/* ---------- arvore ---------- */
static struct xnode* xnew(struct xdoc* d, int type, char* name, char* value) {
  struct xnode* n = (struct xnode*)wzalloc(sizeof(*n));
  if (!n) {
    if (name) k_free(name);
    if (value) k_free(value);
    return 0;
  }
  n->vt = type == T_ELEM   ? elem_vt
          : type == T_ATTR ? attr_vt
          : type == T_PI   ? pi_vt
          : type == T_TEXT || type == T_CDATA || type == T_COMMENT ? text_vt
                                                                   : node_vt;
  n->type = type;
  n->doc = d;
  n->name = name;
  n->value = value;
  n->all = d->all;
  d->all = n;
  return n;
}
static void detach(struct xnode* n) {
  struct xnode* p = n->parent;
  if (!p) return;
  if (n->prev) n->prev->next = n->next;
  else if (n->type == T_ATTR) p->attrs = n->next;
  else p->first = n->next;
  if (n->next) n->next->prev = n->prev;
  else if (n->type != T_ATTR) p->last = n->prev;
  n->parent = n->prev = n->next = 0;
}
static void attach(struct xnode* p, struct xnode* n, struct xnode* before) {
  n->parent = p;
  n->next = before;
  n->prev = before ? before->prev : p->last;
  if (n->prev) n->prev->next = n;
  else p->first = n;
  if (before) before->prev = n;
  else p->last = n;
}
static void attach_attr(struct xnode* e, struct xnode* a) {
  struct xnode* l = e->attrs;
  a->parent = e;
  a->next = 0;
  if (!l) {
    a->prev = 0;
    e->attrs = a;
    return;
  }
  while (l->next) l = l->next;
  l->next = a;
  a->prev = l;
}
static struct xnode* find_attr(struct xnode* e, const char* name) {
  struct xnode* a;
  if (e->type != T_ELEM) return 0;
  for (a = e->attrs; a; a = a->next)
    if (!strcmp(a->name, name)) return a;
  return 0;
}
/* o proximo na ordem do documento, sem sair de top */
static struct xnode* next_in(struct xnode* n, struct xnode* top) {
  if (n->first) return n->first;
  while (n && n != top) {
    if (n->next) return n->next;
    n = n->parent;
  }
  return 0;
}
static const char* local_name(const struct xnode* n) {
  const char* c = strchr(xs(n->name), ':');
  return c ? c + 1 : xs(n->name);
}
static int prefix_len(const struct xnode* n) {
  const char* c = strchr(xs(n->name), ':');
  return c ? (int)(c - n->name) : 0;
}
static int is_xmlns(const struct xnode* a) {
  return !strncmp(a->name, "xmlns", 5) && (!a->name[5] || a->name[5] == ':');
}
static const char* ns_of(const struct xnode* n) {
  int pl = prefix_len(n);
  const struct xnode *e, *a;
  if (n->type != T_ELEM && n->type != T_ATTR) return "";
  if (n->type == T_ATTR && is_xmlns(n)) return "http://www.w3.org/2000/xmlns/";
  if (pl == 3 && !strncmp(n->name, "xml", 3)) return "http://www.w3.org/XML/1998/namespace";
  if (n->type == T_ATTR && !pl) return "";
  for (e = n->type == T_ATTR ? n->parent : n; e; e = e->parent)
    if (e->type == T_ELEM)
      for (a = e->attrs; a; a = a->next) {
        if (!is_xmlns(a)) continue;
        if (!pl && !a->name[5]) return xs(a->value);
        if (pl && a->name[5] && (int)strlen(a->name + 6) == pl && !strncmp(a->name + 6, n->name, (size_t)pl))
          return xs(a->value);
      }
  return "";
}
static void text_into(struct sbuf* b, struct xnode* n) {
  struct xnode* c;
  if (n->type != T_ELEM && n->type != T_DOC && n->type != T_FRAG) {
    if (n->value) sb_put(b, n->value, -1);
    return;
  }
  for (c = n->first; c; c = next_in(c, n))
    if (c->type == T_TEXT || c->type == T_CDATA) sb_put(b, xs(c->value), -1);
}
/* texto do no, novo; trim = como o get_text do MSXML sem preserveWhiteSpace */
static char* node_text(struct xnode* n, int trim) {
  struct sbuf b = {0, 0, 0, 0};
  int i = 0;
  sb_put(&b, "", 0);
  text_into(&b, n);
  if (b.bad || !b.s) return 0;
  if (trim && (n->type == T_ELEM || n->type == T_DOC) && !n->doc->preserve) {
    while (b.n && (uint8_t)b.s[b.n - 1] <= ' ') b.s[--b.n] = 0;
    while (b.s[i] && (uint8_t)b.s[i] <= ' ') i++;
    if (i) memmove(b.s, b.s + i, (size_t)(b.n - i + 1));
  }
  return b.s;
}
static int set_attr(struct xnode* e, const char* name, const char* value) {
  struct xnode* a = find_attr(e, name);
  char* v = xdup(value);
  if (!v) return 0;
  if (a) {
    if (a->value) k_free(a->value);
    a->value = v;
    return 1;
  }
  a = xnew(e->doc, T_ATTR, xdup(name), v);
  if (!a || !a->name) return 0;
  attach_attr(e, a);
  return 1;
}
static void set_text(struct xnode* n, const char* s) {
  struct xnode* c;
  if (n->type == T_ELEM || n->type == T_FRAG) {
    while (n->first) detach(n->first);
    if (*s && (c = xnew(n->doc, T_TEXT, 0, xdup(s))) != 0) attach(n, c, 0);
  } else if (n->type != T_DOC) {
    char* v = xdup(s);
    if (!v) return;
    if (n->value) k_free(n->value);
    n->value = v;
  }
}
static struct xnode* clone(struct xnode* n, int deep) {
  struct xnode *r, *c, *k;
  r = xnew(n->doc, n->type == T_DOC ? T_FRAG : n->type, n->name ? xdup(n->name) : 0, n->value ? xdup(n->value) : 0);
  if (!r) return 0;
  if (n->type == T_ELEM)
    for (c = n->attrs; c; c = c->next) set_attr(r, c->name, xs(c->value));
  if (deep)
    for (c = n->first; c; c = c->next)
      if ((k = clone(c, 1)) != 0) attach(r, k, 0);
  return r;
}

/* ---------- escrita (get_xml, save) ---------- */
static void put_esc(struct sbuf* b, const char* s, int attr) {
  int i = 0, st = 0;
  for (; s[i]; i++) {
    const char* e = s[i] == '&' ? "&amp;" : s[i] == '<' ? "&lt;" : s[i] == '>' ? "&gt;"
                    : attr && s[i] == '"' ? "&quot;" : attr && s[i] == '\n' ? "&#10;" : 0;
    if (!e) continue;
    sb_put(b, s + st, i - st);
    sb_put(b, e, -1);
    st = i + 1;
  }
  sb_put(b, s + st, i - st);
}
static void put_xml(struct sbuf* b, struct xnode* n) {
  struct xnode* c;
  switch (n->type) {
    case T_ELEM:
      sb_put(b, "<", 1);
      sb_put(b, n->name, -1);
      for (c = n->attrs; c; c = c->next) {
        sb_put(b, " ", 1);
        put_xml(b, c);
      }
      if (!n->first) {
        sb_put(b, "/>", 2);
        return;
      }
      sb_put(b, ">", 1);
      for (c = n->first; c; c = c->next) put_xml(b, c);
      sb_put(b, "</", 2);
      sb_put(b, n->name, -1);
      sb_put(b, ">", 1);
      return;
    case T_ATTR:
      sb_put(b, n->name, -1);
      sb_put(b, "=\"", 2);
      put_esc(b, xs(n->value), 1);
      sb_put(b, "\"", 1);
      return;
    case T_TEXT: put_esc(b, xs(n->value), 0); return;
    case T_CDATA:
      sb_put(b, "<![CDATA[", -1);
      sb_put(b, xs(n->value), -1);
      sb_put(b, "]]>", 3);
      return;
    case T_COMMENT:
      sb_put(b, "<!--", 4);
      sb_put(b, xs(n->value), -1);
      sb_put(b, "-->", 3);
      return;
    case T_PI:
      sb_put(b, "<?", 2);
      sb_put(b, n->name, -1);
      if (n->value && *n->value) {
        sb_put(b, " ", 1);
        sb_put(b, n->value, -1);
      }
      sb_put(b, "?>", 2);
      return;
    default:
      for (c = n->first; c; c = c->next) {
        put_xml(b, c);
        if (n->type == T_DOC) sb_put(b, "\r\n", 2);
      }
  }
}

/* ---------- parser ---------- */
struct xparse {
  const char *s, *p;
  const char* why;
  int code;
};
static int is_ws(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static int name_ch(int c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
         c == '.' || c == ':' || (c & 0x80);
}
static int name_len(const char* p) {
  int n = 0;
  if ((*p >= '0' && *p <= '9') || *p == '-' || *p == '.') return 0;
  while (name_ch((uint8_t)p[n])) n++;
  return n;
}
static int px_fail(struct xparse* x, int code, const char* why) {
  if (!x->why) {
    x->code = code;
    x->why = why;
  }
  return 0;
}
static void put_cp(struct sbuf* b, uint32_t c) {
  char t[4];
  if (c < 0x80) {
    t[0] = (char)c;
    sb_put(b, t, 1);
  } else if (c < 0x800) {
    t[0] = (char)(0xC0 | (c >> 6));
    t[1] = (char)(0x80 | (c & 63));
    sb_put(b, t, 2);
  } else if (c < 0x10000) {
    t[0] = (char)(0xE0 | (c >> 12));
    t[1] = (char)(0x80 | ((c >> 6) & 63));
    t[2] = (char)(0x80 | (c & 63));
    sb_put(b, t, 3);
  } else {
    t[0] = (char)(0xF0 | (c >> 18));
    t[1] = (char)(0x80 | ((c >> 12) & 63));
    t[2] = (char)(0x80 | ((c >> 6) & 63));
    t[3] = (char)(0x80 | (c & 63));
    sb_put(b, t, 4);
  }
}
/* texto com entidades ate parar em um de stop; attr: branco vira espaco */
static char* px_text(struct xparse* x, int stop, int attr) {
  struct sbuf b = {0, 0, 0, 0};
  sb_put(&b, "", 0);
  while (*x->p && *x->p != stop) {
    const char* p = x->p;
    if (*p == '&') {
      static const struct {
        const char* n;
        char c;
      } ent[] = {{"amp;", '&'}, {"lt;", '<'}, {"gt;", '>'}, {"quot;", '"'}, {"apos;", '\''}};
      unsigned i;
      if (p[1] == '#') {
        uint32_t c = 0;
        int hex = p[2] == 'x', dig = 0;
        for (p += hex ? 3 : 2; *p && *p != ';'; p++, dig++) {
          int d = *p >= '0' && *p <= '9' ? *p - '0'
                  : hex && (*p | 32) >= 'a' && (*p | 32) <= 'f' ? (*p | 32) - 'a' + 10
                                                                : -1;
          if (d < 0 || c > 0x10FFFF) break;
          c = c * (hex ? 16u : 10u) + (uint32_t)d;
        }
        if (*p != ';' || !dig || !c || c > 0x10FFFF) {
          px_fail(x, (int)0xC00CE557, "Caractere numerico invalido.");
          break;
        }
        put_cp(&b, c);
        x->p = p + 1;
        continue;
      }
      for (i = 0; i < sizeof(ent) / sizeof(ent[0]); i++)
        if (!strncmp(p + 1, ent[i].n, strlen(ent[i].n))) break;
      if (i == sizeof(ent) / sizeof(ent[0])) {
        px_fail(x, (int)0xC00CE002, "Referencia a entidade nao definida.");
        break;
      }
      sb_put(&b, &ent[i].c, 1);
      x->p = p + 1 + strlen(ent[i].n);
    } else if (*p == '\r') {
      if (p[1] != '\n') sb_put(&b, attr ? " " : "\n", 1);
      x->p++;
    } else if (attr && (*p == '\n' || *p == '\t')) {
      sb_put(&b, " ", 1);
      x->p++;
    } else if (attr && *p == '<') {
      px_fail(x, (int)0xC00CE563, "O caractere '<' nao pode ser usado em um valor de atributo.");
      break;
    } else {
      const char* q = p + 1;
      while (*q && *q != stop && *q != '&' && *q != '\r' && !(attr && (*q == '\n' || *q == '\t' || *q == '<'))) q++;
      sb_put(&b, p, (int)(q - p));
      x->p = q;
    }
  }
  if (b.bad) px_fail(x, X_NOMEM, "Sem memoria.");
  if (x->why && b.s) {
    k_free(b.s);
    b.s = 0;
  }
  return b.s;
}
static void px_ws(struct xparse* x) {
  while (is_ws((uint8_t)*x->p)) x->p++;
}
/* copia ate end (que fica para tras); 0 = nao achou */
static char* px_until(struct xparse* x, const char* end) {
  const char* e = strstr(x->p, end);
  char* r;
  if (!e) {
    px_fail(x, (int)0xC00CE55F, "Comentario, CDATA ou instrucao sem fim.");
    return 0;
  }
  r = xdupn(x->p, (int)(e - x->p));
  x->p = e + strlen(end);
  return r;
}
static int px_doctype(struct xparse* x) {
  int depth = 0, q = 0;
  for (; *x->p; x->p++) {
    char c = *x->p;
    if (q) {
      if (c == q) q = 0;
    } else if (c == '"' || c == '\'') q = c;
    else if (c == '[') depth++;
    else if (c == ']') depth--;
    else if (c == '>' && depth <= 0) {
      x->p++;
      return 1;
    } else if (!strncmp(x->p, "<!--", 4)) {
      char* t;
      x->p += 4;
      t = px_until(x, "-->");
      if (!t) return 0;
      k_free(t);
      x->p--;
    }
  }
  return px_fail(x, (int)0xC00CE55F, "DOCTYPE sem fim.");
}
static int px_attrs(struct xparse* x, struct xnode* e) {
  for (;;) {
    const char* p = x->p;
    struct xnode* a;
    char *name, *v;
    int n, q;
    px_ws(x);
    if (*x->p == '>' || *x->p == '/') return 1;
    if (x->p == p) return px_fail(x, (int)0xC00CE508, "Falta espaco em branco.");
    n = name_len(x->p);
    if (!n) return px_fail(x, (int)0xC00CE504, "Nome com caractere invalido.");
    name = xdupn(x->p, n);
    x->p += n;
    px_ws(x);
    if (!name || *x->p != '=') {
      if (name) k_free(name);
      return px_fail(x, (int)0xC00CE501, "Falta o sinal de igual entre o atributo e o valor.");
    }
    x->p++;
    px_ws(x);
    q = *x->p;
    if (q != '"' && q != '\'') {
      k_free(name);
      return px_fail(x, (int)0xC00CE502, "Falta a aspa do valor do atributo.");
    }
    x->p++;
    v = px_text(x, q, 1);
    if (!v || *x->p != q) {
      k_free(name);
      if (v) k_free(v);
      return px_fail(x, (int)0xC00CE55F, "Valor de atributo sem fim.");
    }
    x->p++;
    if (find_attr(e, name)) {
      k_free(name);
      k_free(v);
      return px_fail(x, (int)0xC00CE578, "Atributo repetido.");
    }
    a = xnew(e->doc, T_ATTR, name, v);
    if (!a) return px_fail(x, X_NOMEM, "Sem memoria.");
    attach_attr(e, a);
  }
}
static int px_doc(struct xparse* x, struct xdoc* d) {
  struct xnode *cur = &d->n, *n;
  int root = 0;
  for (;;) {
    char* t;
    if (!*x->p) break;
    if (*x->p != '<') {
      const char *st = x->p, *q = st;
      while (is_ws((uint8_t)*q)) q++;
      if (!*q || *q == '<') { /* so espacos */
        if (cur == &d->n || !d->preserve) {
          x->p = q;
          continue;
        }
      } else if (cur == &d->n) {
        x->p = q;
        return px_fail(x, (int)0xC00CE556, "Texto fora do elemento raiz.");
      }
      t = px_text(x, '<', 0);
      if (!t) return 0;
      n = xnew(d, T_TEXT, 0, t);
      if (!n) return px_fail(x, X_NOMEM, "Sem memoria.");
      attach(cur, n, 0);
      continue;
    }
    if (!strncmp(x->p, "<!--", 4) || !strncmp(x->p, "<![CDATA[", 9)) {
      int cd = x->p[2] == '[';
      if (cd && cur == &d->n) return px_fail(x, (int)0xC00CE556, "CDATA fora do elemento raiz.");
      x->p += cd ? 9 : 4;
      t = px_until(x, cd ? "]]>" : "-->");
      if (!t) return 0;
      n = xnew(d, cd ? T_CDATA : T_COMMENT, 0, t);
      if (!n) return px_fail(x, X_NOMEM, "Sem memoria.");
      attach(cur, n, 0);
      continue;
    }
    if (!strncmp(x->p, "<!DOCTYPE", 9)) {
      x->p += 9;
      if (root || cur != &d->n) return px_fail(x, (int)0xC00CE55E, "DOCTYPE fora do lugar.");
      if (!px_doctype(x)) return 0;
      continue;
    }
    if (x->p[1] == '?') {
      int len = name_len(x->p + 2);
      char* name;
      if (!len) return px_fail(x, (int)0xC00CE504, "Nome com caractere invalido.");
      name = xdupn(x->p + 2, len);
      x->p += 2 + len;
      px_ws(x);
      t = px_until(x, "?>");
      if (!t || !name) {
        if (name) k_free(name);
        if (t) k_free(t);
        return px_fail(x, X_NOMEM, "Sem memoria.");
      }
      n = xnew(d, T_PI, name, t);
      if (!n) return px_fail(x, X_NOMEM, "Sem memoria.");
      attach(cur, n, 0);
      continue;
    }
    if (x->p[1] == '/') {
      int len = name_len(x->p + 2);
      if (cur == &d->n || (int)strlen(cur->name) != len || strncmp(cur->name, x->p + 2, (size_t)len))
        return px_fail(x, (int)0xC00CE56D, "A marca de fim nao corresponde a marca de inicio.");
      x->p += 2 + len;
      px_ws(x);
      if (*x->p != '>') return px_fail(x, (int)0xC00CE507, "Falta o '>' da marca de fim.");
      x->p++;
      cur = cur->parent;
      continue;
    }
    {
      int len = name_len(x->p + 1);
      if (!len) return px_fail(x, (int)0xC00CE504, "Nome com caractere invalido.");
      if (cur == &d->n && root) return px_fail(x, (int)0xC00CE555, "So pode haver um elemento raiz.");
      n = xnew(d, T_ELEM, xdupn(x->p + 1, len), 0);
      if (!n || !n->name) return px_fail(x, X_NOMEM, "Sem memoria.");
      x->p += 1 + len;
      attach(cur, n, 0);
      if (cur == &d->n) root = 1;
      if (!px_attrs(x, n)) return 0;
      if (*x->p == '/') {
        if (x->p[1] != '>') return px_fail(x, (int)0xC00CE507, "Falta o '>' da marca.");
        x->p += 2;
      } else {
        x->p++;
        cur = n;
      }
    }
  }
  if (cur != &d->n) return px_fail(x, (int)0xC00CE559, "Elemento sem marca de fim.");
  if (!root) return px_fail(x, (int)0xC00CE558, "O documento precisa de um elemento raiz.");
  return 1;
}
static void doc_reset(struct xdoc* d) {
  while (d->n.first) detach(d->n.first);
  /* ninguem segura um no antigo: solta a arvore de uma vez */
  if (d->total == d->n.refs) free_nodes(d);
  d->err = d->line = d->col = d->pos = 0;
  d->reason[0] = 0;
}
static void doc_error(struct xdoc* d, int code, const char* why) {
  size_t n = strlen(why);
  if (n > sizeof(d->reason) - 3) n = sizeof(d->reason) - 3;
  d->err = code;
  memcpy(d->reason, why, n);
  memcpy(d->reason + n, "\r\n", 3);
}
/* analisa um texto UTF-8 terminado em 0 */
static int doc_parse(struct xdoc* d, const char* s) {
  struct xparse x = {s, s, 0, 0};
  doc_reset(d);
  if (px_doc(&x, d)) return 1;
  {
    const char *p = s, *ls = s;
    int line = 1;
    for (; p < x.p; p++)
      if (*p == '\n') {
        line++;
        ls = p + 1;
      }
    while (d->n.first) detach(d->n.first);
    doc_error(d, x.code ? x.code : X_FAIL, x.why ? x.why : "Erro de sintaxe.");
    d->line = line;
    d->col = (int)(x.p - ls) + 1;
    d->pos = (int)(x.p - s);
  }
  if (wine_debug) wlog("msxml: ", d->reason);
  return 0;
}
/* bytes de um arquivo, na codificacao que vier -> UTF-8 terminado em 0 */
static char* to_utf8(const uint8_t* b, int n) {
  if (n >= 2 && ((b[0] == 0xFF && b[1] == 0xFE) || (b[0] == 0xFE && b[1] == 0xFF) || (b[0] == '<' && !b[1]))) {
    int be = b[0] == 0xFE, st = b[0] == '<' ? 0 : 2, c = (n - st) / 2, i, u;
    wchar16* w = (wchar16*)k_malloc((unsigned)c * 2 + 2);
    char* r;
    if (!w) return 0;
    for (i = 0; i < c; i++) {
      const uint8_t* q = b + st + i * 2;
      w[i] = (wchar16)(be ? q[0] << 8 | q[1] : q[1] << 8 | q[0]);
    }
    w[c] = 0;
    u = wutf16_to_8(w, c, 0, 0);
    r = (char*)k_malloc((unsigned)u + 1);
    if (r) {
      wutf16_to_8(w, c, r, u);
      r[u] = 0;
    }
    k_free(w);
    return r;
  }
  if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) return xdupn((const char*)b + 3, n - 3);
  {
    char head[128];
    int i, h = n < 127 ? n : 127;
    for (i = 0; i < h; i++) head[i] = (char)(b[i] >= 'A' && b[i] <= 'Z' ? b[i] + 32 : b[i]);
    head[h] = 0;
    if (strchr(head, '>')) *strchr(head, '>') = 0;
    if (strstr(head, "iso-8859-1") || strstr(head, "windows-1252")) {
      struct sbuf o = {0, 0, 0, 0};
      for (i = 0; i < n; i++) put_cp(&o, b[i]);
      if (o.bad) return 0;
      return o.s;
    }
  }
  return xdupn((const char*)b, n);
}
static int doc_bytes(struct xdoc* d, const uint8_t* b, int n) {
  char* t = to_utf8(b, n);
  int ok;
  if (!t) {
    doc_reset(d);
    doc_error(d, X_NOMEM, "Sem memoria.");
    return 0;
  }
  ok = doc_parse(d, t);
  k_free(t);
  return ok;
}
static int doc_file(struct xdoc* d, const char* url) {
  char tmp[400], path[400];
  const uint8_t* m;
  uint64_t size = 0;
  void* tofree = 0;
  wchar16* w;
  int ok, i;
  if (!strncmp(url, "file://", 7)) {
    url += 7;
    while (*url == '/') url++;
  }
  for (i = 0; url[i] && i < (int)sizeof(tmp) - 1; i++) tmp[i] = url[i] == '/' ? '\\' : url[i];
  tmp[i] = 0;
  w = wdup8to16(tmp);
  if (!w) return 0;
  wpath16(w, path, (int)sizeof(path));
  k_free(w);
  if (wine_debug) wlog("msxml: load ", path);
  m = wfile_map(path, &size, &tofree);
  if (!m) {
    doc_reset(d);
    doc_error(d, (int)0x800C0006, "O sistema nao pode encontrar o arquivo especificado.");
    return 0;
  }
  ok = doc_bytes(d, m, (int)size);
  if (tofree) k_free(tofree);
  return ok;
}

/* ---------- XPath ---------- */
#define V_SET 0
#define V_STR 1
#define V_NUM 2
#define V_BOOL 3
struct xval {
  int t, n, cap, b;
  struct xnode** a;
  char* s;
  double d;
};
struct xctx {
  struct xnode* node;
  int pos, size;
};
struct xpe {
  const char* p;
  struct xdoc* doc;
  int bad, depth, nsort;
};
static struct xval xp_or(struct xpe* e, const struct xctx* c);
static void sort_doc(struct xdoc* d, struct xval* v);
static void xv_free(struct xval* v) {
  if (v->a) k_free(v->a);
  if (v->s) k_free(v->s);
  memset(v, 0, sizeof(*v));
}
static int xv_add(struct xval* v, struct xnode* n) {
  if (v->n == v->cap) {
    int cap = v->cap ? v->cap * 2 : 16;
    struct xnode** a = (struct xnode**)k_malloc((unsigned)((size_t)cap * sizeof(*a)));
    if (!a) return 0;
    if (v->a) {
      memcpy(a, v->a, (size_t)v->n * sizeof(*a));
      k_free(v->a);
    }
    v->a = a;
    v->cap = cap;
  }
  v->a[v->n++] = n;
  return 1;
}
static void xv_add_once(struct xval* v, struct xnode* n) {
  int i;
  for (i = 0; i < v->n; i++)
    if (v->a[i] == n) return;
  xv_add(v, n);
}
static struct xval xv_num(double d) {
  struct xval v;
  memset(&v, 0, sizeof(v));
  v.t = V_NUM;
  v.d = d;
  return v;
}
static struct xval xv_bool(int b) {
  struct xval v;
  memset(&v, 0, sizeof(v));
  v.t = V_BOOL;
  v.b = b != 0;
  return v;
}
static struct xval xv_str(char* s) {
  struct xval v;
  memset(&v, 0, sizeof(v));
  v.t = V_STR;
  v.s = s ? s : xdup("");
  return v;
}
static double xnan(void) {
  volatile double z = 0;
  return z / z;
}
static double str_num(const char* s) {
  double v = 0, f = 1;
  int neg = 0, dig = 0;
  while (is_ws((uint8_t)*s)) s++;
  if (*s == '-') neg = 1, s++;
  for (; *s >= '0' && *s <= '9'; s++, dig = 1) v = v * 10 + (*s - '0');
  if (*s == '.')
    for (s++; *s >= '0' && *s <= '9'; s++, dig = 1) v += (*s - '0') * (f /= 10);
  while (is_ws((uint8_t)*s)) s++;
  if (*s || !dig) return xnan();
  return neg ? -v : v;
}
static char* val_str(const struct xval* v) {
  char t[40];
  if (v->t == V_STR) return xdup(v->s);
  if (v->t == V_BOOL) return xdup(v->b ? "true" : "false");
  if (v->t == V_SET) return v->n ? node_text(v->a[0], 0) : xdup("");
  if (v->d != v->d) return xdup("NaN");
  xitoa(t, (int)v->d);
  if (v->d != (double)(int)v->d) { /* ate 6 casas */
    int f = (int)((v->d - (int)v->d) * 1000000.0), n = (int)strlen(t), k;
    if (f < 0) f = -f;
    t[n++] = '.';
    for (k = 100000; k && f; k /= 10) {
      t[n++] = (char)('0' + f / k);
      f %= k;
    }
    t[n] = 0;
  }
  return xdup(t);
}
static double val_num(const struct xval* v) {
  double d;
  char* s;
  if (v->t == V_NUM) return v->d;
  if (v->t == V_BOOL) return v->b;
  s = val_str(v);
  d = s ? str_num(s) : xnan();
  if (s) k_free(s);
  return d;
}
static int val_bool(const struct xval* v) {
  if (v->t == V_SET) return v->n > 0;
  if (v->t == V_STR) return v->s && *v->s;
  if (v->t == V_BOOL) return v->b;
  return v->d != 0 && v->d == v->d;
}
static void xp_ws(struct xpe* e) {
  while (is_ws((uint8_t)*e->p)) e->p++;
}
static int xp_take(struct xpe* e, const char* s) {
  size_t n = strlen(s);
  xp_ws(e);
  if (strncmp(e->p, s, n)) return 0;
  if (name_ch((uint8_t)s[0]) && name_ch((uint8_t)e->p[n]) && e->p[n] != ':') return 0;
  e->p += n;
  return 1;
}
static int xname_len(const char* p) { /* nome sem ':' */
  int n = name_len(p), i;
  for (i = 0; i < n; i++)
    if (p[i] == ':') return i;
  return n;
}
/* URI do prefixo na propriedade SelectionNamespaces; 0 = nao tem */
static char* sel_ns(struct xdoc* d, const char* pre, int pl) {
  const char* s = xs(d->selns);
  while ((s = strstr(s, "xmlns:")) != 0) {
    s += 6;
    if (!strncmp(s, pre, (size_t)pl) && (s[pl] == '=' || is_ws((uint8_t)s[pl]))) {
      const char *q = s + pl, *f;
      while (*q && *q != '"' && *q != '\'') q++;
      if (!*q) return 0;
      f = strchr(q + 1, *q);
      return f ? xdupn(q + 1, (int)(f - q - 1)) : 0;
    }
  }
  return 0;
}
struct xtest {
  int kind; /* 0 nome, 1 '*', 2 node(), 3 text(), 4 comment(), 5 pi */
  char* name;
  char* uri; /* 0 = qualquer (prefixo:* ou sem prefixo usam "") */
  int any_ns;
  int qname; /* XSLPattern: compara o nome qualificado, sem olhar o namespace */
};
static int test_node(const struct xtest* t, const struct xnode* n, int attr_axis) {
  if (t->kind == 2) return 1;
  if (t->kind == 3) return n->type == T_TEXT || n->type == T_CDATA;
  if (t->kind == 4) return n->type == T_COMMENT;
  if (t->kind == 5) return n->type == T_PI;
  if (n->type != (attr_axis ? T_ATTR : T_ELEM)) return 0;
  if (t->kind == 0 && t->qname) return !strcmp(xs(n->name), t->name);
  if (t->kind == 0 && strcmp(local_name(n), t->name)) return 0;
  if (t->any_ns) return 1;
  return !strcmp(ns_of(n), xs(t->uri));
}
/* o ']' que fecha o predicado que comeca em p */
static const char* skip_pred(const char* p) {
  int depth = 0;
  for (; *p; p++) {
    if (*p == '"' || *p == '\'') {
      const char* q = strchr(p + 1, *p);
      if (!q) return 0;
      p = q;
    } else if (*p == '[') depth++;
    else if (*p == ']' && depth-- == 0) return p;
  }
  return 0;
}
/* aplica os [predicados] que estiverem em e->p a set (posicoes: 1..n) */
static void xp_preds(struct xpe* e, struct xval* set) {
  for (;;) {
    const char *st, *end;
    struct xval keep;
    int i;
    xp_ws(e);
    if (*e->p != '[') return;
    st = e->p + 1;
    end = skip_pred(st);
    if (!end) {
      e->bad = 1;
      return;
    }
    memset(&keep, 0, sizeof(keep));
    for (i = 0; i < set->n && !e->bad; i++) {
      struct xctx c;
      struct xval v;
      c.node = set->a[i];
      c.pos = i + 1;
      c.size = set->n;
      e->p = st;
      v = xp_or(e, &c);
      xp_ws(e);
      if (e->p != end) e->bad = 1;
      if (v.t == V_NUM ? v.d == c.pos : val_bool(&v)) xv_add(&keep, c.node);
      xv_free(&v);
    }
    e->p = end + 1;
    xv_free(set);
    *set = keep;
  }
}
enum { AX_CHILD, AX_ATTR, AX_SELF, AX_PARENT, AX_DESC, AX_DESCSELF, AX_ANC, AX_ANCSELF, AX_FOLLOW, AX_PRECED };
/* um passo do caminho: set (entrada) vira a saida */
static void xp_step(struct xpe* e, struct xval* set, int deep) {
  struct xval out;
  struct xtest t;
  int axis = AX_CHILD, i, n;
  const char* after;
  memset(&out, 0, sizeof(out));
  memset(&t, 0, sizeof(t));
  xp_ws(e);
  if (e->p[0] == '.' && e->p[1] == '.') {
    e->p += 2;
    axis = AX_PARENT;
    t.kind = 2;
  } else if (e->p[0] == '.') {
    e->p++;
    axis = AX_SELF;
    t.kind = 2;
  } else {
    static const struct {
      const char* n;
      int ax;
    } names[] = {{"child::", AX_CHILD}, {"attribute::", AX_ATTR}, {"self::", AX_SELF}, {"parent::", AX_PARENT},
                 {"descendant-or-self::", AX_DESCSELF}, {"descendant::", AX_DESC}, {"ancestor-or-self::", AX_ANCSELF},
                 {"ancestor::", AX_ANC}, {"following-sibling::", AX_FOLLOW}, {"preceding-sibling::", AX_PRECED}};
    if (*e->p == '@') {
      e->p++;
      axis = AX_ATTR;
    } else {
      for (i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++)
        if (!strncmp(e->p, names[i].n, strlen(names[i].n))) {
          axis = names[i].ax;
          e->p += strlen(names[i].n);
          break;
        }
    }
    xp_ws(e);
    if (*e->p == '*') {
      e->p++;
      t.kind = 1;
      t.any_ns = 1;
    } else {
      n = xname_len(e->p);
      if (!n) {
        e->bad = 1;
        return;
      }
      if (e->p[n] == '(') {
        t.kind = !strncmp(e->p, "node", 4) ? 2 : !strncmp(e->p, "text", 4) ? 3 : !strncmp(e->p, "comment", 7) ? 4
                 : !strncmp(e->p, "processing-instruction", 22) ? 5 : -1;
        after = strchr(e->p, ')');
        if (t.kind < 0 || !after) {
          e->bad = 1;
          return;
        }
        e->p = after + 1;
      } else if (e->p[n] == ':' && e->p[n + 1] != ':') {
        t.uri = sel_ns(e->doc, e->p, n);
        if (!t.uri) { /* prefixo nao declarado: erro, como no MSXML 6 */
          e->bad = 1;
          return;
        }
        e->p += n + 1;
        if (*e->p == '*') {
          e->p++;
          t.kind = 1;
        } else {
          n = xname_len(e->p);
          t.name = xdupn(e->p, n);
          e->p += n;
        }
      } else {
        t.name = xdupn(e->p, n);
        e->p += n;
        /* MSXML 3 (XSLPattern): "Language" acha <Language xmlns="...">; o
         * Setup do .NET 4.6.2 consulta //Setup/LocalizedData/Language assim */
        if (e->doc && e->doc->xslpat) t.qname = 1;
      }
    }
  }
  if (deep) { /* '//': cada no e os seus descendentes */
    struct xval all;
    memset(&all, 0, sizeof(all));
    for (i = 0; i < set->n; i++) {
      struct xnode* c;
      for (c = set->a[i]; c; c = next_in(c, set->a[i])) xv_add(&all, c);
    }
    xv_free(set);
    *set = all;
    e->nsort = 1;
  }
  after = e->p;
  for (i = 0; i < set->n && !e->bad; i++) {
    struct xnode *c = set->a[i], *k;
    struct xval got;
    int j;
    memset(&got, 0, sizeof(got));
    switch (axis) {
      case AX_CHILD:
        for (k = c->first; k; k = k->next)
          if (test_node(&t, k, 0)) xv_add(&got, k);
        break;
      case AX_ATTR:
        if (c->type == T_ELEM)
          for (k = c->attrs; k; k = k->next)
            if (!is_xmlns(k) && test_node(&t, k, 1)) xv_add(&got, k);
        break;
      case AX_SELF:
        if (test_node(&t, c, 0)) xv_add(&got, c);
        break;
      case AX_PARENT:
        if (c->parent && test_node(&t, c->parent, 0)) xv_add(&got, c->parent);
        break;
      case AX_DESC:
      case AX_DESCSELF:
        for (k = axis == AX_DESC ? next_in(c, c) : c; k; k = next_in(k, c))
          if (test_node(&t, k, 0)) xv_add(&got, k);
        break;
      case AX_ANC:
      case AX_ANCSELF:
        for (k = axis == AX_ANC ? c->parent : c; k; k = k->parent)
          if (test_node(&t, k, 0)) xv_add(&got, k);
        break;
      case AX_FOLLOW:
        for (k = c->type == T_ATTR ? 0 : c->next; k; k = k->next)
          if (test_node(&t, k, 0)) xv_add(&got, k);
        break;
      case AX_PRECED:
        for (k = c->type == T_ATTR ? 0 : c->prev; k; k = k->prev)
          if (test_node(&t, k, 0)) xv_add(&got, k);
        break;
    }
    e->p = after;
    xp_preds(e, &got);
    for (j = 0; j < got.n; j++)
      if (axis == AX_CHILD || axis == AX_ATTR || axis == AX_SELF) xv_add(&out, got.a[j]);
      else xv_add_once(&out, got.a[j]);
    xv_free(&got);
  }
  if (!set->n) { /* nada para testar: so passa pelos predicados */
    struct xval none;
    memset(&none, 0, sizeof(none));
    e->p = after;
    xp_preds(e, &none);
  }
  if (axis >= AX_PARENT) e->nsort = 1;
  if (t.name) k_free(t.name);
  if (t.uri) k_free(t.uri);
  xv_free(set);
  *set = out;
}
static void xp_rel(struct xpe* e, struct xval* set, int deep) {
  for (;;) {
    xp_step(e, set, deep);
    if (e->bad) return;
    xp_ws(e);
    if (e->p[0] != '/') return;
    deep = e->p[1] == '/';
    e->p += deep ? 2 : 1;
  }
}
/* UTF-8 por caractere (translate, substring) */
static int u8_get(const char** p) {
  const uint8_t* s = (const uint8_t*)*p;
  int c = *s, n;
  if (!c) return 0;
  if (c < 0x80) n = 0;
  else if ((c & 0xE0) == 0xC0) c &= 0x1F, n = 1;
  else if ((c & 0xF0) == 0xE0) c &= 0x0F, n = 2;
  else c &= 0x07, n = 3;
  s++;
  while (n-- > 0 && (*s & 0xC0) == 0x80) c = (c << 6) | (*s++ & 0x3F);
  *p = (const char*)s;
  return c;
}
static void u8_put(struct sbuf* b, int c) {
  char t[4];
  int n;
  if (c < 0x80) t[0] = (char)c, n = 1;
  else if (c < 0x800) t[0] = (char)(0xC0 | (c >> 6)), t[1] = (char)(0x80 | (c & 0x3F)), n = 2;
  else if (c < 0x10000)
    t[0] = (char)(0xE0 | (c >> 12)), t[1] = (char)(0x80 | ((c >> 6) & 0x3F)), t[2] = (char)(0x80 | (c & 0x3F)), n = 3;
  else
    t[0] = (char)(0xF0 | (c >> 18)), t[1] = (char)(0x80 | ((c >> 12) & 0x3F)), t[2] = (char)(0x80 | ((c >> 6) & 0x3F)),
    t[3] = (char)(0x80 | (c & 0x3F)), n = 4;
  sb_put(b, t, n);
}
/* round() do XPath: metade para cima; NaN fica NaN */
static double xp_round(double d) {
  double f;
  if (d != d || d > 9e15 || d < -9e15) return d;
  f = (double)(int64_t)d;
  if (f > d) f -= 1; /* floor */
  return d - f >= 0.5 ? f + 1 : f;
}
static char* sb_take(struct sbuf* b) { return b->s ? b->s : xdup(""); }
static struct xval xp_func(struct xpe* e, const struct xctx* c, const char* fn, int fl) {
  struct xval arg[4], r;
  int n = 0, i;
  memset(arg, 0, sizeof(arg));
  memset(&r, 0, sizeof(r));
  xp_ws(e);
  if (*e->p != ')')
    for (;;) {
      if (n == 4) {
        e->bad = 1;
        break;
      }
      arg[n++] = xp_or(e, c);
      xp_ws(e);
      if (e->bad || *e->p != ',') break;
      e->p++;
    }
  if (e->bad || *e->p != ')') {
    e->bad = 1;
    goto end;
  }
  e->p++;
#define FN(s) (fl == (int)sizeof(s) - 1 && !strncmp(fn, s, sizeof(s) - 1))
  if (FN("last") && !n) r = xv_num(c->size);
  else if (FN("position") && !n) r = xv_num(c->pos);
  else if (FN("true") && !n) r = xv_bool(1);
  else if (FN("false") && !n) r = xv_bool(0);
  else if (FN("count") && n == 1 && arg[0].t == V_SET) r = xv_num(arg[0].n);
  else if (FN("not") && n == 1) r = xv_bool(!val_bool(&arg[0]));
  else if (FN("boolean") && n == 1) r = xv_bool(val_bool(&arg[0]));
  else if (FN("number") && n == 1) r = xv_num(val_num(&arg[0]));
  else if (FN("string") && n == 1) r = xv_str(val_str(&arg[0]));
  else if (FN("string") && !n) r = xv_str(node_text(c->node, 0));
  else if ((FN("contains") || FN("starts-with")) && n == 2) {
    char *a = val_str(&arg[0]), *b = val_str(&arg[1]);
    if (a && b) r = xv_bool(FN("contains") ? strstr(a, b) != 0 : !strncmp(a, b, strlen(b)));
    if (a) k_free(a);
    if (b) k_free(b);
  } else if (FN("concat") && n >= 2) {
    struct sbuf b = {0, 0, 0, 0};
    for (i = 0; i < n; i++) {
      char* a = val_str(&arg[i]);
      if (a) sb_put(&b, a, -1), k_free(a);
    }
    r = xv_str(b.s);
  } else if (FN("string-length") && n <= 1) {
    char* a = n ? val_str(&arg[0]) : node_text(c->node, 0);
    r = xv_num(a ? wutf8_to_16(a, -1, 0, 0) : 0);
    if (a) k_free(a);
  } else if (FN("normalize-space") && n <= 1) {
    char *a = n ? val_str(&arg[0]) : node_text(c->node, 0), *w = a, *q = a;
    for (; a && *q; q++) {
      if (!is_ws((uint8_t)*q)) *w++ = *q;
      else if (w > a && w[-1] != ' ') *w++ = ' ';
    }
    if (a) {
      while (w > a && w[-1] == ' ') w--;
      *w = 0;
    }
    r = xv_str(a);
  } else if (FN("translate") && n == 3) {
    /* o Office: translate(@ID, 'ABC...', 'abc...') para comparar sem caixa */
    char *a = val_str(&arg[0]), *f = val_str(&arg[1]), *t = val_str(&arg[2]);
    struct sbuf b = {0, 0, 0, 0};
    const char* q = a;
    int ch;
    while (a && f && t && (ch = u8_get(&q)) != 0) {
      const char *fp = f, *tp = t;
      int k = 0, fc, idx = -1;
      while ((fc = u8_get(&fp)) != 0) {
        if (fc == ch) {
          idx = k;
          break;
        }
        k++;
      }
      if (idx < 0) u8_put(&b, ch);
      else {
        int tc = 0;
        for (k = 0; k <= idx && (tc = u8_get(&tp)) != 0; k++) {
        }
        if (tc && k > idx) u8_put(&b, tc); /* sem par no terceiro argumento: some */
      }
    }
    if (a) k_free(a);
    if (f) k_free(f);
    if (t) k_free(t);
    r = xv_str(sb_take(&b));
  } else if (FN("substring") && (n == 2 || n == 3)) {
    char* a = val_str(&arg[0]);
    double st = xp_round(val_num(&arg[1])), en = n == 3 ? st + xp_round(val_num(&arg[2])) : 1e300;
    struct sbuf b = {0, 0, 0, 0};
    const char* q = a;
    int ch, pos = 1;
    while (a && (ch = u8_get(&q)) != 0) {
      if ((double)pos >= st && (double)pos < en) u8_put(&b, ch);
      pos++;
    }
    if (a) k_free(a);
    r = xv_str(sb_take(&b));
  } else if ((FN("substring-before") || FN("substring-after")) && n == 2) {
    char *a = val_str(&arg[0]), *b = val_str(&arg[1]), *hit = a && b ? strstr(a, b) : 0;
    r = xv_str(!hit ? xdup("") : FN("substring-before") ? xdupn(a, (int)(hit - a)) : xdup(hit + strlen(b)));
    if (a) k_free(a);
    if (b) k_free(b);
  } else if ((FN("floor") || FN("ceiling") || FN("round")) && n == 1) {
    double d = val_num(&arg[0]), f = d;
    if (d == d && d < 9e15 && d > -9e15) {
      f = (double)(int64_t)d;
      if (FN("floor") && f > d) f -= 1;
      if (FN("ceiling") && f < d) f += 1;
      if (FN("round")) f = xp_round(d);
    }
    r = xv_num(f);
  } else if (FN("sum") && n == 1 && arg[0].t == V_SET) {
    double t = 0;
    for (i = 0; i < arg[0].n; i++) {
      char* a = node_text(arg[0].a[i], 0);
      struct xval sv = xv_str(a);
      t += val_num(&sv);
      xv_free(&sv);
    }
    r = xv_num(t);
  } else if ((FN("name") || FN("local-name") || FN("namespace-uri")) && (!n || (n == 1 && arg[0].t == V_SET))) {
    struct xnode* k = !n ? c->node : arg[0].n ? arg[0].a[0] : 0;
    r = xv_str(xdup(!k ? "" : FN("name") ? xs(k->name) : FN("local-name") ? local_name(k) : ns_of(k)));
  } else e->bad = 1;
#undef FN
end:
  for (i = 0; i < n; i++) xv_free(&arg[i]);
  return r;
}
static struct xval xp_path(struct xpe* e, const struct xctx* c) {
  struct xval set;
  int n;
  memset(&set, 0, sizeof(set));
  if (++e->depth > 64) e->bad = 1;
  if (e->bad) goto end;
  xp_ws(e);
  if (*e->p == '/') {
    int deep = e->p[1] == '/';
    xv_add(&set, &e->doc->n);
    e->p += deep ? 2 : 1;
    xp_ws(e);
    if (deep || (*e->p && (name_ch((uint8_t)*e->p) || *e->p == '*' || *e->p == '@'))) xp_rel(e, &set, deep);
    goto end;
  }
  if (*e->p == '"' || *e->p == '\'') {
    const char* q = strchr(e->p + 1, *e->p);
    if (!q) e->bad = 1;
    else {
      set = xv_str(xdupn(e->p + 1, (int)(q - e->p - 1)));
      e->p = q + 1;
    }
    goto end;
  }
  if ((*e->p >= '0' && *e->p <= '9') || (*e->p == '.' && e->p[1] >= '0' && e->p[1] <= '9')) {
    char t[40];
    int k = 0;
    while (((*e->p >= '0' && *e->p <= '9') || *e->p == '.') && k < 39) t[k++] = *e->p++;
    t[k] = 0;
    set = xv_num(str_num(t));
    goto end;
  }
  n = *e->p == '(' ? 0 : xname_len(e->p);
  if (*e->p == '(' ||
      (n && e->p[n] == '(' && strncmp(e->p, "node(", 5) && strncmp(e->p, "text(", 5) && strncmp(e->p, "comment(", 8) &&
       strncmp(e->p, "processing-instruction(", 23))) {
    const char* fn = e->p;
    e->p += n + 1;
    if (n) set = xp_func(e, c, fn, n);
    else {
      set = xp_or(e, c);
      xp_ws(e);
      if (*e->p == ')') e->p++;
      else e->bad = 1;
    }
    if (!e->bad && set.t == V_SET) {
      if (e->nsort) sort_doc(e->doc, &set);
      xp_preds(e, &set);
      xp_ws(e);
      if (*e->p == '/') {
        int deep = e->p[1] == '/';
        e->p += deep ? 2 : 1;
        xp_rel(e, &set, deep);
      }
    }
    goto end;
  }
  xv_add(&set, c->node);
  xp_rel(e, &set, 0);
end:
  e->depth--;
  return set;
}
static struct xval xp_union(struct xpe* e, const struct xctx* c) {
  struct xval v = xp_path(e, c);
  xp_ws(e);
  while (!e->bad && *e->p == '|') {
    struct xval w;
    int i;
    e->p++;
    w = xp_path(e, c);
    if (v.t != V_SET || w.t != V_SET) e->bad = 1;
    else
      for (i = 0; i < w.n; i++) xv_add_once(&v, w.a[i]);
    xv_free(&w);
    e->nsort = 1;
    xp_ws(e);
  }
  return v;
}
static struct xval xp_add(struct xpe* e, const struct xctx* c) {
  struct xval v;
  xp_ws(e);
  if (*e->p == '-') {
    double d;
    e->p++;
    v = xp_union(e, c);
    d = -val_num(&v);
    xv_free(&v);
    v = xv_num(d);
  } else v = xp_union(e, c);
  for (;;) {
    struct xval w;
    double a, b;
    char op;
    xp_ws(e);
    op = *e->p;
    if (e->bad || (op != '+' && op != '-')) return v;
    e->p++;
    w = xp_union(e, c);
    a = val_num(&v);
    b = val_num(&w);
    xv_free(&v);
    xv_free(&w);
    v = xv_num(op == '+' ? a + b : a - b);
  }
}
static int cmp_num(int op, double a, double b) {
  return op == 0 ? a == b : op == 1 ? a != b : op == 2 ? a < b : op == 3 ? a <= b : op == 4 ? a > b : a >= b;
}
/* op: 0 =, 1 !=, 2 <, 3 <=, 4 >, 5 >=; conjunto: vale se algum no satisfaz */
static int val_cmp(const struct xval* a, const struct xval* b, int op) {
  int i;
  if (a->t == V_SET && b->t != V_BOOL) {
    for (i = 0; i < a->n; i++) {
      struct xval s = xv_str(node_text(a->a[i], 0));
      int r = val_cmp(&s, b, op);
      xv_free(&s);
      if (r) return 1;
    }
    return 0;
  }
  if (b->t == V_SET && a->t != V_BOOL) {
    for (i = 0; i < b->n; i++) {
      struct xval s = xv_str(node_text(b->a[i], 0));
      int r = val_cmp(a, &s, op);
      xv_free(&s);
      if (r) return 1;
    }
    return 0;
  }
  if (op > 1) return cmp_num(op, val_num(a), val_num(b));
  if (a->t == V_BOOL || b->t == V_BOOL) return (val_bool(a) == val_bool(b)) == (op == 0);
  if (a->t == V_NUM || b->t == V_NUM) return cmp_num(op, val_num(a), val_num(b));
  return (strcmp(xs(a->s), xs(b->s)) == 0) == (op == 0);
}
static struct xval xp_rel_op(struct xpe* e, const struct xctx* c) {
  struct xval v = xp_add(e, c);
  for (;;) {
    struct xval w;
    int op, r;
    xp_ws(e);
    if (e->bad) return v;
    if (e->p[0] == '<' || e->p[0] == '>') {
      op = (e->p[0] == '<' ? 2 : 4) + (e->p[1] == '=');
      e->p += e->p[1] == '=' ? 2 : 1;
    } else return v;
    w = xp_add(e, c);
    r = val_cmp(&v, &w, op);
    xv_free(&v);
    xv_free(&w);
    v = xv_bool(r);
  }
}
static struct xval xp_eq(struct xpe* e, const struct xctx* c) {
  struct xval v = xp_rel_op(e, c);
  for (;;) {
    struct xval w;
    int op, r;
    xp_ws(e);
    if (e->bad) return v;
    if (e->p[0] == '=') op = 0, e->p++;
    else if (e->p[0] == '!' && e->p[1] == '=') op = 1, e->p += 2;
    else return v;
    w = xp_rel_op(e, c);
    r = val_cmp(&v, &w, op);
    xv_free(&v);
    xv_free(&w);
    v = xv_bool(r);
  }
}
static struct xval xp_and(struct xpe* e, const struct xctx* c) {
  struct xval v = xp_eq(e, c);
  while (!e->bad && xp_take(e, "and")) {
    struct xval w = xp_eq(e, c);
    int r = val_bool(&v) && val_bool(&w);
    xv_free(&v);
    xv_free(&w);
    v = xv_bool(r);
  }
  return v;
}
static struct xval xp_or(struct xpe* e, const struct xctx* c) {
  struct xval v;
  if (++e->depth > 64) e->bad = 1;
  v = xp_and(e, c);
  while (!e->bad && xp_take(e, "or")) {
    struct xval w = xp_and(e, c);
    int r = val_bool(&v) || val_bool(&w);
    xv_free(&v);
    xv_free(&w);
    v = xv_bool(r);
  }
  e->depth--;
  return v;
}
static void sort_doc(struct xdoc* d, struct xval* v) {
  struct xnode *k, *a;
  int o = 0, gap, i, j;
  for (k = &d->n; k; k = next_in(k, &d->n)) {
    k->ord = ++o;
    if (k->type == T_ELEM)
      for (a = k->attrs; a; a = a->next) a->ord = ++o;
  }
  for (gap = v->n / 2; gap > 0; gap /= 2)
    for (i = gap; i < v->n; i++) {
      struct xnode* t = v->a[i];
      for (j = i; j >= gap && v->a[j - gap]->ord > t->ord; j -= gap) v->a[j] = v->a[j - gap];
      v->a[j] = t;
    }
}
/* seleciona nos a partir de n; 0 = expressao invalida */
static int xp_select(struct xnode* n, const char* expr, struct xval* out) {
  struct xpe e;
  struct xctx c;
  memset(&e, 0, sizeof(e));
  e.p = expr;
  e.doc = n->doc;
  c.node = n;
  c.pos = c.size = 1;
  *out = xp_or(&e, &c);
  xp_ws(&e);
  if (e.bad || *e.p || out->t != V_SET) {
    wlog("msxml: XPath nao entendido: ", expr); /* sempre: e raro e e o que falta implementar */
    xv_free(out);
    return 0;
  }
  if (e.nsort) sort_doc(n->doc, out);
  return 1;
}

/* ---------- COM: IUnknown e IDispatch ---------- */
/* 2933BFxx-7B36-11D2-B20E-00C04F983E60 */
static const uint8_t iid_xml_tail[15] = {0xBF, 0x33, 0x29, 0x36, 0x7B, 0xD2, 0x11, 0xB2, 0x0E, 0x00, 0xC0, 0x4F, 0x98, 0x3E, 0x60};
static const uint8_t iid_ole_tail[12] = {0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
/* xx do IXMLDOM*, 0 = IUnknown, 1 = IDispatch, -1 = outra */
static int iid_kind(const uint8_t* g) {
  DWORD a;
  if (!memcmp(g + 1, iid_xml_tail, 15)) return g[0];
  memcpy(&a, g, 4);
  if (!memcmp(g + 4, iid_ole_tail, 12) && (a == 0 || a == 0x20400)) return a ? 1 : 0;
  return -1;
}
static WINAPI DWORD n_addref(struct xnode* n) {
  doc_hold(n->doc);
  return (DWORD)xinc(&n->refs);
}
static WINAPI DWORD n_release(struct xnode* n) {
  struct xdoc* d = n->doc;
  int r = xdec(&n->refs);
  doc_drop(d);
  return (DWORD)r;
}
static WINAPI hr n_qi(struct xnode* n, const uint8_t* iid, void** out) {
  int k, ok;
  if (!out) return X_POINTER;
  *out = 0;
  k = iid_kind(iid);
  ok = k == 0 || k == 1 || k == 0x80;
  switch (n->type) {
    case T_DOC: ok |= k == 0x81 || k == 0x95 || k == 0x96; break;
    case T_ELEM: ok |= k == 0x86; break;
    case T_ATTR: ok |= k == 0x85; break;
    case T_TEXT: ok |= k == 0x84 || k == 0x87; break;
    case T_CDATA: ok |= k == 0x84 || k == 0x87 || k == 0x8A; break;
    case T_COMMENT: ok |= k == 0x84 || k == 0x88; break;
    case T_PI: ok |= k == 0x89; break;
  }
  if (!ok) {
    if (wine_debug) wlogx("msxml: interface que o no nao tem ", *(const DWORD*)iid);
    return X_NOINTERFACE;
  }
  n_addref(n);
  *out = n;
  return X_OK;
}
static WINAPI hr d_typeinfocount(void* o, DWORD* n) {
  (void)o;
  if (n) *n = 0;
  return X_OK;
}
static WINAPI hr d_typeinfo(void* o, DWORD i, DWORD lcid, void** out) {
  (void)o; (void)i; (void)lcid;
  if (out) *out = 0;
  return X_NOTIMPL;
}
static WINAPI hr d_names(void* o, const void* iid, void* names, DWORD n, DWORD lcid, int* ids) {
  (void)o; (void)iid; (void)names; (void)lcid;
  while (ids && n) ids[--n] = -1;
  return (hr)0x80020006; /* DISP_E_UNKNOWNNAME */
}
static WINAPI hr d_invoke(void* o, int id, const void* iid, DWORD lcid, DWORD flags, void* params, void* res, void* exc,
                          DWORD* arg) {
  (void)o; (void)id; (void)iid; (void)lcid; (void)flags; (void)params; (void)res; (void)exc; (void)arg;
  return (hr)0x80020003; /* DISP_E_MEMBERNOTFOUND */
}
#define DISPATCH_VT (void*)d_typeinfocount, (void*)d_typeinfo, (void*)d_names, (void*)d_invoke

/* ---------- IXMLDOMNodeList / IXMLDOMNamedNodeMap ---------- */
static hr new_list(struct xdoc* d, struct xnode* owner, struct xval* v, const void* const* vt, void** out) {
  struct xlist* l;
  if (!out) {
    if (v) xv_free(v);
    return X_INVALID;
  }
  *out = 0;
  l = (struct xlist*)wzalloc(sizeof(*l));
  if (!l) {
    if (v) xv_free(v);
    return X_NOMEM;
  }
  l->vt = vt;
  l->refs = 1;
  l->doc = d;
  l->owner = owner;
  if (v) {
    l->a = v->a;
    l->n = v->n;
  }
  doc_hold(d);
  *out = l;
  return X_OK;
}
static struct xnode* list_at(struct xlist* l, int i) {
  struct xnode* n;
  if (i < 0) return 0;
  if (!l->owner) return i < l->n ? l->a[i] : 0;
  n = l->vt == map_vt ? l->owner->attrs : l->owner->first;
  while (n && i--) n = n->next;
  return n;
}
static WINAPI DWORD l_addref(struct xlist* l) { return (DWORD)xinc(&l->refs); }
static WINAPI DWORD l_release(struct xlist* l) {
  int r = xdec(&l->refs);
  if (!r) {
    struct xdoc* d = l->doc;
    if (l->a) k_free(l->a);
    k_free(l);
    doc_drop(d);
  }
  return (DWORD)r;
}
static WINAPI hr l_qi(struct xlist* l, const uint8_t* iid, void** out) {
  int k;
  if (!out) return X_POINTER;
  *out = 0;
  k = iid_kind(iid);
  if (k != 0 && k != 1 && k != (l->vt == map_vt ? 0x83 : 0x82)) return X_NOINTERFACE;
  xinc(&l->refs);
  *out = l;
  return X_OK;
}
static WINAPI hr l_item(struct xlist* l, int i, void** out) { return out_node(out, list_at(l, i)); }
static WINAPI hr l_length(struct xlist* l, int* n) {
  int c = 0;
  if (!n) return X_INVALID;
  if (!l->owner) c = l->n;
  else
    while (list_at(l, c)) c++;
  *n = c;
  return X_OK;
}
static WINAPI hr l_next(struct xlist* l, void** out) {
  struct xnode* n = list_at(l, l->at);
  if (n) l->at++;
  return out_node(out, n);
}
static WINAPI hr l_reset(struct xlist* l) {
  l->at = 0;
  return X_OK;
}
static WINAPI hr l_enum(struct xlist* l, void** out) {
  (void)l;
  if (out) *out = 0;
  return X_NOTIMPL;
}
static struct xnode* map_find(struct xlist* l, const wchar16* name) {
  char* s = xfromw(name);
  struct xnode* a = s ? find_attr(l->owner, s) : 0;
  if (s) k_free(s);
  return a;
}
static WINAPI hr m_get(struct xlist* l, const wchar16* name, void** out) { return out_node(out, map_find(l, name)); }
static struct xnode* as_node(void* p) {
  struct xnode* n = (struct xnode*)p;
  if (!n || (n->vt != elem_vt && n->vt != attr_vt && n->vt != text_vt && n->vt != pi_vt && n->vt != node_vt &&
             n->vt != doc_vt))
    return 0;
  return n;
}
static hr put_attr_node(struct xnode* e, void* p, void** out) {
  struct xnode *a = as_node(p), *old;
  if (out) *out = 0;
  if (!a || a->type != T_ATTR || a->doc != e->doc) return X_INVALID;
  old = find_attr(e, a->name);
  if (old == a) return X_OK;
  if (a->parent) return X_FAIL;
  if (old) {
    detach(old);
    if (out) *out = nref(old);
  }
  attach_attr(e, a);
  return X_OK;
}
static WINAPI hr m_set(struct xlist* l, void* node, void** out) {
  hr r = put_attr_node(l->owner, node, 0);
  if (out) *out = r == X_OK ? nref((struct xnode*)node) : 0;
  return r;
}
static WINAPI hr m_remove(struct xlist* l, const wchar16* name, void** out) {
  struct xnode* a = map_find(l, name);
  if (out) *out = nref(a);
  if (!a) return X_FALSE;
  detach(a);
  return X_OK;
}
static struct xnode* map_find_ns(struct xlist* l, const wchar16* base, const wchar16* uri) {
  char *b = xfromw(base), *u = xfromw(uri);
  struct xnode* a = 0;
  if (b && u)
    for (a = l->owner->attrs; a; a = a->next)
      if (!strcmp(local_name(a), b) && !strcmp(ns_of(a), u)) break;
  if (b) k_free(b);
  if (u) k_free(u);
  return a;
}
static WINAPI hr m_getq(struct xlist* l, const wchar16* base, const wchar16* uri, void** out) {
  return out_node(out, map_find_ns(l, base, uri));
}
static WINAPI hr m_removeq(struct xlist* l, const wchar16* base, const wchar16* uri, void** out) {
  struct xnode* a = map_find_ns(l, base, uri);
  if (out) *out = nref(a);
  if (!a) return X_FALSE;
  detach(a);
  return X_OK;
}
static const void* const list_vt[] = {(void*)l_qi, (void*)l_addref, (void*)l_release, DISPATCH_VT,
                                      (void*)l_item, (void*)l_length, (void*)l_next, (void*)l_reset, (void*)l_enum};
static const void* const map_vt[] = {(void*)l_qi,     (void*)l_addref, (void*)l_release, DISPATCH_VT,
                                     (void*)m_get,    (void*)m_set,    (void*)m_remove,  (void*)l_item,
                                     (void*)l_length, (void*)m_getq,   (void*)m_removeq, (void*)l_next,
                                     (void*)l_reset,  (void*)l_enum};

/* ---------- IXMLDOMParseError ---------- */
static WINAPI DWORD e_addref(struct xerrobj* o) { return (DWORD)xinc(&o->refs); }
static WINAPI DWORD e_release(struct xerrobj* o) {
  int r = xdec(&o->refs);
  if (!r) {
    if (o->url) k_free(o->url);
    k_free(o);
  }
  return (DWORD)r;
}
static WINAPI hr e_qi(struct xerrobj* o, const uint8_t* iid, void** out) {
  /* 3EFAA426-272F-11D2-836F-0000F87A7782 */
  static const uint8_t id[16] = {0x26, 0xA4, 0xFA, 0x3E, 0x2F, 0x27, 0xD2, 0x11, 0x83, 0x6F, 0, 0, 0xF8, 0x7A, 0x77, 0x82};
  int k;
  if (!out) return X_POINTER;
  *out = 0;
  k = iid_kind(iid);
  if (k != 0 && k != 1 && memcmp(iid, id, 16)) return X_NOINTERFACE;
  xinc(&o->refs);
  *out = o;
  return X_OK;
}
static hr e_long(int* out, int v) {
  if (!out) return X_INVALID;
  *out = v;
  return v ? X_OK : X_FALSE;
}
static hr e_text(wchar16** out, const char* s) {
  if (!out) return X_INVALID;
  *out = 0;
  return s && *s ? out_bstr(out, s) : X_FALSE;
}
static WINAPI hr e_code(struct xerrobj* o, int* out) { return e_long(out, o->err); }
static WINAPI hr e_url(struct xerrobj* o, wchar16** out) { return e_text(out, o->url); }
static WINAPI hr e_reason(struct xerrobj* o, wchar16** out) { return e_text(out, o->reason); }
static WINAPI hr e_src(struct xerrobj* o, wchar16** out) {
  (void)o;
  return e_text(out, 0);
}
static WINAPI hr e_line(struct xerrobj* o, int* out) { return e_long(out, o->line); }
static WINAPI hr e_col(struct xerrobj* o, int* out) { return e_long(out, o->col); }
static WINAPI hr e_pos(struct xerrobj* o, int* out) { return e_long(out, o->pos); }
static const void* const err_vt[] = {(void*)e_qi,  (void*)e_addref, (void*)e_release, DISPATCH_VT,
                                     (void*)e_code, (void*)e_url,   (void*)e_reason,  (void*)e_src,
                                     (void*)e_line, (void*)e_col,   (void*)e_pos};
static hr new_err(struct xdoc* d, void** out) {
  struct xerrobj* o;
  if (!out) return X_INVALID;
  *out = 0;
  o = (struct xerrobj*)wzalloc(sizeof(*o));
  if (!o) return X_NOMEM;
  o->vt = err_vt;
  o->refs = 1;
  o->err = d->err;
  o->line = d->line;
  o->col = d->col;
  o->pos = d->pos;
  memcpy(o->reason, d->reason, sizeof(o->reason));
  if (d->url) o->url = xdup(d->url);
  *out = o;
  return X_OK;
}

/* ---------- IXMLDOMNode ---------- */
static hr out_text(wchar16** out, char* s) { /* solta s */
  hr r = s ? out_bstr(out, s) : X_NOMEM;
  if (s) k_free(s);
  return r;
}
static hr out_var(struct xvar* v, const char* s) {
  if (!v) return X_INVALID;
  memset(v, 0, sizeof(*v));
  if (!s) {
    v->vt = VT_NULL_;
    return X_FALSE;
  }
  v->vt = VT_BSTR_;
  v->u.b = xbstr(s);
  return v->u.b ? X_OK : X_NOMEM;
}
static const char* node_name(const struct xnode* n) {
  switch (n->type) {
    case T_TEXT: return "#text";
    case T_CDATA: return "#cdata-section";
    case T_COMMENT: return "#comment";
    case T_DOC: return "#document";
    case T_FRAG: return "#document-fragment";
    default: return xs(n->name);
  }
}
static int has_value(const struct xnode* n) { return n->type != T_ELEM && n->type != T_DOC && n->type != T_FRAG; }
static WINAPI hr n_name(struct xnode* n, wchar16** out) { return out_bstr(out, node_name(n)); }
static WINAPI hr n_getvalue(struct xnode* n, struct xvar* v) { return out_var(v, has_value(n) ? xs(n->value) : 0); }
static WINAPI hr n_putvalue(struct xnode* n, struct xvar v) {
  char* s;
  if (!has_value(n)) return X_FAIL;
  s = xvar_text(&v);
  if (!s) return X_INVALID;
  set_text(n, s);
  k_free(s);
  return X_OK;
}
static WINAPI hr n_type(struct xnode* n, int* out) {
  if (!out) return X_INVALID;
  *out = n->type;
  return X_OK;
}
static WINAPI hr n_parent(struct xnode* n, void** out) { return out_node(out, n->type == T_ATTR ? 0 : n->parent); }
static WINAPI hr n_children(struct xnode* n, void** out) { return new_list(n->doc, n, 0, list_vt, out); }
static WINAPI hr n_first(struct xnode* n, void** out) { return out_node(out, n->first); }
static WINAPI hr n_last(struct xnode* n, void** out) { return out_node(out, n->last); }
static WINAPI hr n_prev(struct xnode* n, void** out) { return out_node(out, n->type == T_ATTR ? 0 : n->prev); }
static WINAPI hr n_next(struct xnode* n, void** out) { return out_node(out, n->type == T_ATTR ? 0 : n->next); }
static WINAPI hr n_attrs(struct xnode* n, void** out) {
  if (n->type == T_ELEM) return new_list(n->doc, n, 0, map_vt, out);
  if (out) *out = 0;
  return X_FALSE;
}
static int is_above(const struct xnode* a, const struct xnode* n) { /* a e n ou um ancestral de n */
  for (; n; n = n->parent)
    if (n == a) return 1;
  return 0;
}
static hr insert(struct xnode* p, void* np, struct xnode* before, void** out) {
  struct xnode* n = as_node(np);
  if (out) *out = 0;
  if (!n || n->type == T_DOC || n->type == T_ATTR || (p->type != T_ELEM && p->type != T_DOC && p->type != T_FRAG))
    return X_INVALID;
  if (n->doc != p->doc) return X_INVALID; /* de outro documento: sem importNode */
  if ((before && before->parent != p) || is_above(n, p) || before == n) return X_FAIL;
  if (n->type == T_FRAG) {
    while (n->first) {
      struct xnode* c = n->first;
      detach(c);
      attach(p, c, before);
    }
  } else {
    detach(n);
    attach(p, n, before);
  }
  if (out) *out = nref(n);
  return X_OK;
}
static WINAPI hr n_insert(struct xnode* n, void* node, struct xvar ref, void** out) {
  struct xnode* b = 0;
  if (ref.vt == VT_UNKNOWN_ || ref.vt == VT_DISPATCH_) b = as_node(ref.u.p);
  return insert(n, node, b, out);
}
static WINAPI hr n_replace(struct xnode* n, void* node, void* oldp, void** out) {
  struct xnode* old = as_node(oldp);
  hr r;
  if (out) *out = 0;
  if (!old || old->parent != n || old->type == T_ATTR) return X_INVALID;
  r = insert(n, node, old, 0);
  if (r != X_OK) return r;
  detach(old);
  if (out) *out = nref(old);
  return X_OK;
}
static WINAPI hr n_remove(struct xnode* n, void* node, void** out) {
  struct xnode* c = as_node(node);
  if (out) *out = 0;
  if (!c || c->parent != n || c->type == T_ATTR) return X_INVALID;
  detach(c);
  if (out) *out = nref(c);
  return X_OK;
}
static WINAPI hr n_append(struct xnode* n, void* node, void** out) { return insert(n, node, 0, out); }
static WINAPI hr n_haschild(struct xnode* n, short* out) {
  if (!out) return X_INVALID;
  *out = n->first ? -1 : 0;
  return n->first ? X_OK : X_FALSE;
}
static WINAPI hr n_owner(struct xnode* n, void** out) { return out_node(out, n->type == T_DOC ? 0 : &n->doc->n); }
static WINAPI hr n_clone(struct xnode* n, short deep, void** out) {
  struct xnode* c;
  if (!out) return X_INVALID;
  *out = 0;
  if (n->type == T_DOC) return X_NOTIMPL;
  c = clone(n, deep != 0);
  if (!c) return X_NOMEM;
  *out = nref(c);
  return X_OK;
}
static WINAPI hr n_typestr(struct xnode* n, wchar16** out) {
  static const char* const names[] = {"", "element", "attribute", "text", "cdatasection", "entityreference", "entity",
                                      "processinginstruction", "comment", "document", "documenttype",
                                      "documentfragment"};
  return out_bstr(out, n->type <= 11 ? names[n->type] : "");
}
static WINAPI hr n_gettext(struct xnode* n, wchar16** out) { return out_text(out, node_text(n, 1)); }
static WINAPI hr n_puttext(struct xnode* n, const wchar16* w) {
  char* s = xfromw(w);
  if (!s) return X_NOMEM;
  set_text(n, s);
  k_free(s);
  return X_OK;
}
static hr out_true(short* out) {
  if (!out) return X_INVALID;
  *out = -1;
  return X_OK;
}
static WINAPI hr n_specified(struct xnode* n, short* out) {
  (void)n;
  return out_true(out);
}
static WINAPI hr n_definition(struct xnode* n, void** out) {
  (void)n;
  return out_node(out, 0);
}
static WINAPI hr n_gettyped(struct xnode* n, struct xvar* v) {
  char* s = node_text(n, 1);
  hr r = out_var(v, s);
  if (s) k_free(s);
  return r;
}
static WINAPI hr n_puttyped(struct xnode* n, struct xvar v) {
  char* s = xvar_text(&v);
  if (!s) return X_INVALID;
  set_text(n, s);
  k_free(s);
  return X_OK;
}
static WINAPI hr n_getdtype(struct xnode* n, struct xvar* v) {
  (void)n;
  return out_var(v, 0);
}
static WINAPI hr n_putdtype(struct xnode* n, const wchar16* t) {
  (void)n; (void)t;
  return X_OK;
}
static WINAPI hr n_xml(struct xnode* n, wchar16** out) {
  struct sbuf b = {0, 0, 0, 0};
  sb_put(&b, "", 0);
  put_xml(&b, n);
  if (b.bad) {
    if (b.s) k_free(b.s);
    return X_NOMEM;
  }
  return out_text(out, b.s);
}
static WINAPI hr n_transform(struct xnode* n, void* style, wchar16** out) {
  (void)n; (void)style;
  if (out) *out = 0;
  return X_NOTIMPL;
}
static hr do_select(struct xnode* n, const wchar16* expr, struct xval* v) {
  char* s = xfromw(expr);
  int ok;
  if (!s) return X_NOMEM;
  ok = xp_select(n, s, v);
  if (wine_debug) {
    wlog("msxml: select ", s);
    wlogx("msxml:   nos achados ", ok ? (uint64_t)v->n : (uint64_t)-1);
  }
  k_free(s);
  return ok ? X_OK : X_FAIL;
}
static WINAPI hr n_select(struct xnode* n, const wchar16* expr, void** out) {
  struct xval v;
  hr r;
  if (!out) return X_INVALID;
  *out = 0;
  r = do_select(n, expr, &v);
  return r == X_OK ? new_list(n->doc, 0, &v, list_vt, out) : r;
}
static WINAPI hr n_select1(struct xnode* n, const wchar16* expr, void** out) {
  struct xval v;
  hr r;
  if (!out) return X_INVALID;
  *out = 0;
  r = do_select(n, expr, &v);
  if (r != X_OK) return r;
  r = out_node(out, v.n ? v.a[0] : 0);
  xv_free(&v);
  return r;
}
static WINAPI hr n_parsed(struct xnode* n, short* out) {
  (void)n;
  return out_true(out);
}
static WINAPI hr n_nsuri(struct xnode* n, wchar16** out) { return e_text(out, ns_of(n)); }
static WINAPI hr n_prefix(struct xnode* n, wchar16** out) {
  int l = n->type == T_ELEM || n->type == T_ATTR ? prefix_len(n) : 0;
  if (!out) return X_INVALID;
  *out = 0;
  return l ? out_text(out, xdupn(n->name, l)) : X_FALSE;
}
static WINAPI hr n_base(struct xnode* n, wchar16** out) { return e_text(out, n->name ? local_name(n) : 0); }
static WINAPI hr n_transformto(struct xnode* n, void* style, struct xvar to) {
  (void)n; (void)style; (void)to;
  return X_NOTIMPL;
}
#define NODE_VT                                                                                                  \
  (void*)n_qi, (void*)n_addref, (void*)n_release, DISPATCH_VT, (void*)n_name, (void*)n_getvalue, (void*)n_putvalue, \
      (void*)n_type, (void*)n_parent, (void*)n_children, (void*)n_first, (void*)n_last, (void*)n_prev,           \
      (void*)n_next, (void*)n_attrs, (void*)n_insert, (void*)n_replace, (void*)n_remove, (void*)n_append,        \
      (void*)n_haschild, (void*)n_owner, (void*)n_clone, (void*)n_typestr, (void*)n_gettext, (void*)n_puttext,   \
      (void*)n_specified, (void*)n_definition, (void*)n_gettyped, (void*)n_puttyped, (void*)n_getdtype,          \
      (void*)n_putdtype, (void*)n_xml, (void*)n_transform, (void*)n_select, (void*)n_select1, (void*)n_parsed,   \
      (void*)n_nsuri, (void*)n_prefix, (void*)n_base, (void*)n_transformto
static const void* const node_vt[] = {NODE_VT};

/* ---------- IXMLDOMElement ---------- */
static hr by_tag(struct xnode* n, const wchar16* tag, void** out) {
  struct xval v;
  struct xnode* k;
  char* s = xfromw(tag);
  if (!s) return X_NOMEM;
  memset(&v, 0, sizeof(v));
  for (k = next_in(n, n); k; k = next_in(k, n))
    if (k->type == T_ELEM && (!strcmp(s, "*") || !strcmp(s, k->name))) xv_add(&v, k);
  k_free(s);
  return new_list(n->doc, 0, &v, list_vt, out);
}
static WINAPI hr el_getattr(struct xnode* n, const wchar16* name, struct xvar* v) {
  char* s = xfromw(name);
  struct xnode* a = s ? find_attr(n, s) : 0;
  if (s) k_free(s);
  return out_var(v, a ? xs(a->value) : 0);
}
static WINAPI hr el_setattr(struct xnode* n, const wchar16* name, struct xvar v) {
  char *s = xfromw(name), *t = xvar_text(&v);
  hr r = !s ? X_NOMEM : !t || !*s ? X_INVALID : set_attr(n, s, t) ? X_OK : X_NOMEM;
  if (s) k_free(s);
  if (t) k_free(t);
  return r;
}
static WINAPI hr el_remattr(struct xnode* n, const wchar16* name) {
  char* s = xfromw(name);
  struct xnode* a = s ? find_attr(n, s) : 0;
  if (s) k_free(s);
  if (!a) return X_FALSE;
  detach(a);
  return X_OK;
}
static WINAPI hr el_getattrnode(struct xnode* n, const wchar16* name, void** out) {
  char* s = xfromw(name);
  struct xnode* a = s ? find_attr(n, s) : 0;
  if (s) k_free(s);
  return out_node(out, a);
}
static WINAPI hr el_setattrnode(struct xnode* n, void* a, void** out) { return put_attr_node(n, a, out); }
static WINAPI hr el_remattrnode(struct xnode* n, void* p, void** out) {
  struct xnode* a = as_node(p);
  if (out) *out = 0;
  if (!a || a->type != T_ATTR || a->parent != n) return X_INVALID;
  detach(a);
  if (out) *out = nref(a);
  return X_OK;
}
static WINAPI hr el_bytag(struct xnode* n, const wchar16* tag, void** out) { return by_tag(n, tag, out); }
static WINAPI hr el_normalize(struct xnode* n) {
  (void)n;
  return X_OK;
}
static const void* const elem_vt[] = {NODE_VT, (void*)n_name, (void*)el_getattr, (void*)el_setattr, (void*)el_remattr,
                                      (void*)el_getattrnode, (void*)el_setattrnode, (void*)el_remattrnode,
                                      (void*)el_bytag, (void*)el_normalize};

/* ---------- IXMLDOMAttribute, IXMLDOMProcessingInstruction ---------- */
static const void* const attr_vt[] = {NODE_VT, (void*)n_name, (void*)n_getvalue, (void*)n_putvalue};
static WINAPI hr pi_data(struct xnode* n, wchar16** out) { return out_bstr(out, xs(n->value)); }
static const void* const pi_vt[] = {NODE_VT, (void*)n_name, (void*)pi_data, (void*)n_puttext};

/* ---------- IXMLDOMCharacterData / Text / CDATASection / Comment ----------
 * As posicoes contam em UTF-16; como o texto fica em UTF-8, edita numa copia. */
static hr edit_text(struct xnode* n, int at, int del, const wchar16* ins) {
  wchar16 *w = wdup8to16(xs(n->value)), *t;
  int len = w ? (int)wstrlen16(w) : 0, il = ins ? (int)wstrlen16(ins) : 0;
  hr r = X_INVALID;
  if (!w) return X_NOMEM;
  if (at >= 0 && at <= len && del >= 0) {
    if (del > len - at) del = len - at;
    t = (wchar16*)wzalloc(((size_t)(len - del + il) + 1) * 2);
    if (t) {
      char* s;
      memcpy(t, w, (size_t)at * 2);
      if (il) memcpy(t + at, ins, (size_t)il * 2);
      memcpy(t + at + il, w + at + del, (size_t)(len - at - del) * 2);
      s = wdup16to8(t);
      k_free(t);
      if (s) {
        if (n->value) k_free(n->value);
        n->value = s;
      }
      r = s ? X_OK : X_NOMEM;
    }
  }
  k_free(w);
  return r;
}
static WINAPI hr cd_length(struct xnode* n, int* out) {
  if (!out) return X_INVALID;
  *out = wutf8_to_16(xs(n->value), -1, 0, 0);
  return X_OK;
}
static WINAPI hr cd_substring(struct xnode* n, int at, int count, wchar16** out) {
  wchar16* w = wdup8to16(xs(n->value));
  int len = w ? (int)wstrlen16(w) : 0;
  hr r = X_INVALID;
  if (out) *out = 0;
  if (w && out && at >= 0 && at <= len && count >= 0) {
    if (count < len - at) w[at + count] = 0;
    r = out_text(out, wdup16to8(w + at));
  }
  if (w) k_free(w);
  return r;
}
static WINAPI hr cd_append(struct xnode* n, const wchar16* s) {
  return edit_text(n, wutf8_to_16(xs(n->value), -1, 0, 0), 0, s);
}
static WINAPI hr cd_insert(struct xnode* n, int at, const wchar16* s) { return edit_text(n, at, 0, s); }
static WINAPI hr cd_delete(struct xnode* n, int at, int count) { return edit_text(n, at, count, 0); }
static WINAPI hr cd_replace(struct xnode* n, int at, int count, const wchar16* s) { return edit_text(n, at, count, s); }
static WINAPI hr tx_split(struct xnode* n, int at, void** out) {
  (void)n; (void)at;
  if (out) *out = 0;
  return X_NOTIMPL;
}
static const void* const text_vt[] = {NODE_VT, (void*)pi_data, (void*)n_puttext, (void*)cd_length, (void*)cd_substring,
                                      (void*)cd_append, (void*)cd_insert, (void*)cd_delete, (void*)cd_replace,
                                      (void*)tx_split};

/* ---------- IXMLDOMDocument / 2 / 3 ---------- */
static WINAPI hr dc_none(struct xdoc* d, void** out) { /* doctype, implementation, namespaces... */
  (void)d;
  return out_node(out, 0);
}
static WINAPI hr dc_root(struct xdoc* d, void** out) {
  struct xnode* n = d->n.first;
  while (n && n->type != T_ELEM) n = n->next;
  return out_node(out, n);
}
static WINAPI hr dc_putroot(struct xdoc* d, void* e) {
  struct xnode *n = as_node(e), *old = d->n.first;
  if (!n || n->type != T_ELEM) return X_INVALID;
  while (old && old->type != T_ELEM) old = old->next;
  if (old == n) return X_OK;
  if (old) return n_replace(&d->n, n, old, 0);
  return insert(&d->n, n, 0, 0);
}
static hr make(struct xdoc* d, int type, const wchar16* name, const wchar16* value, void** out) {
  struct xnode* n;
  if (!out) return X_INVALID;
  *out = 0;
  if (type != T_TEXT && type != T_CDATA && type != T_COMMENT && type != T_FRAG && (!name || !*name)) return X_INVALID;
  n = xnew(d, type, name ? xfromw(name) : 0, has_value(&(struct xnode){.type = type}) ? xfromw(value) : 0);
  return n ? out_node(out, n) : X_NOMEM;
}
static WINAPI hr dc_element(struct xdoc* d, const wchar16* name, void** out) { return make(d, T_ELEM, name, 0, out); }
static WINAPI hr dc_fragment(struct xdoc* d, void** out) { return make(d, T_FRAG, 0, 0, out); }
static WINAPI hr dc_text(struct xdoc* d, const wchar16* s, void** out) { return make(d, T_TEXT, 0, s, out); }
static WINAPI hr dc_comment(struct xdoc* d, const wchar16* s, void** out) { return make(d, T_COMMENT, 0, s, out); }
static WINAPI hr dc_cdata(struct xdoc* d, const wchar16* s, void** out) { return make(d, T_CDATA, 0, s, out); }
static WINAPI hr dc_pi(struct xdoc* d, const wchar16* name, const wchar16* s, void** out) {
  return make(d, T_PI, name, s, out);
}
static WINAPI hr dc_attr(struct xdoc* d, const wchar16* name, void** out) { return make(d, T_ATTR, name, 0, out); }
static WINAPI hr dc_entref(struct xdoc* d, const wchar16* name, void** out) { return make(d, T_ENTREF, name, 0, out); }
static WINAPI hr dc_bytag(struct xdoc* d, const wchar16* tag, void** out) { return by_tag(&d->n, tag, out); }
static WINAPI hr dc_node(struct xdoc* d, struct xvar type, const wchar16* name, const wchar16* ns, void** out) {
  int t = type.vt == VT_I4_ ? type.u.i : type.vt == VT_I2_ ? type.u.s : 0;
  hr r;
  if (out) *out = 0;
  if (type.vt == VT_BSTR_) {
    char* s = xvar_text(&type);
    t = !s ? 0 : !strcmp(s, "element") ? T_ELEM : !strcmp(s, "attribute") ? T_ATTR : !strcmp(s, "text") ? T_TEXT
        : !strcmp(s, "cdatasection") ? T_CDATA : !strcmp(s, "processinginstruction") ? T_PI
        : !strcmp(s, "comment") ? T_COMMENT : !strcmp(s, "documentfragment") ? T_FRAG : 0;
    if (s) k_free(s);
  }
  if (t != T_ELEM && t != T_ATTR && t != T_TEXT && t != T_CDATA && t != T_PI && t != T_COMMENT && t != T_FRAG)
    return X_INVALID;
  r = make(d, t, name, 0, out);
  if (r == X_OK && t == T_ELEM && ns && *ns) { /* o xmlns que a escrita vai precisar */
    struct xnode* n = (struct xnode*)*out;
    struct sbuf b = {0, 0, 0, 0};
    char* u = xfromw(ns);
    int pl = prefix_len(n);
    sb_put(&b, "xmlns", 5);
    if (pl) {
      sb_put(&b, ":", 1);
      sb_put(&b, n->name, pl);
    }
    if (u && b.s) set_attr(n, b.s, u);
    if (u) k_free(u);
    if (b.s) k_free(b.s);
  }
  return r;
}
static WINAPI hr dc_fromid(struct xdoc* d, const wchar16* id, void** out) {
  (void)d; (void)id;
  return out_node(out, 0);
}
/* um IStream no VARIANT: le ate o fim */
static int doc_stream(struct xdoc* d, void* unk) {
  static const uint8_t iid_seq[16] = {0x30, 0x3A, 0x73, 0x0C, 0x1C, 0x2A, 0xCE, 0x11, 0xAD, 0xE5, 0, 0xAA, 0, 0x44, 0x77, 0x3D};
  struct sbuf b = {0, 0, 0, 0};
  void* st = 0;
  char tmp[1024];
  int ok;
  hr r = ((hr(WINAPI*)(void*, const void*, void**))(*(void***)unk)[0])(unk, iid_seq, &st);
  if (r < 0 || !st) {
    doc_reset(d);
    doc_error(d, X_NOINTERFACE, "Origem do documento nao suportada.");
    return 0;
  }
  sb_put(&b, "", 0);
  for (;;) {
    DWORD got = 0;
    r = ((hr(WINAPI*)(void*, void*, DWORD, DWORD*))(*(void***)st)[3])(st, tmp, sizeof(tmp), &got);
    if (r < 0 || !got || got > sizeof(tmp)) break;
    sb_put(&b, tmp, (int)got);
  }
  ((DWORD(WINAPI*)(void*))(*(void***)st)[2])(st);
  ok = !b.bad && b.s && doc_bytes(d, (const uint8_t*)b.s, b.n);
  if (b.s) k_free(b.s);
  return ok;
}
/* VT_ARRAY|VT_UI1 */
static int doc_array(struct xdoc* d, void* sa) {
  hr(WINAPI * access)(void*, void**) = (hr(WINAPI*)(void*, void**))builtin_lookup("SafeArrayAccessData");
  hr(WINAPI * unaccess)(void*) = (hr(WINAPI*)(void*))builtin_lookup("SafeArrayUnaccessData");
  hr(WINAPI * lb)(void*, DWORD, int*) = (hr(WINAPI*)(void*, DWORD, int*))builtin_lookup("SafeArrayGetLBound");
  hr(WINAPI * ub)(void*, DWORD, int*) = (hr(WINAPI*)(void*, DWORD, int*))builtin_lookup("SafeArrayGetUBound");
  void* p = 0;
  int l = 0, u = -1, ok = 0;
  if (!sa || !access || !unaccess || !lb || !ub) return 0;
  if (lb(sa, 1, &l) < 0 || ub(sa, 1, &u) < 0 || u < l || access(sa, &p) < 0) return 0;
  ok = doc_bytes(d, (const uint8_t*)p, u - l + 1);
  unaccess(sa);
  return ok;
}
static void set_url(struct xdoc* d, const char* s) {
  if (d->url) k_free(d->url);
  d->url = s ? xdup(s) : 0;
}
static hr loaded(int ok, short* out) {
  if (out) *out = ok ? -1 : 0;
  return ok ? X_OK : X_FALSE;
}
static WINAPI hr dc_load(struct xdoc* d, struct xvar src, short* out) {
  const struct xvar* v = &src;
  char* s;
  int ok;
  if (out) *out = 0;
  if (v->vt == (VT_BYREF_ | VT_VARIANT_) && v->u.p) v = (const struct xvar*)v->u.p;
  if (v->vt == VT_ARRAY_UI1_) return loaded(doc_array(d, v->u.p), out);
  if (v->vt == VT_UNKNOWN_ || v->vt == VT_DISPATCH_) {
    if (!v->u.p) return X_INVALID;
    set_url(d, 0);
    return loaded(doc_stream(d, v->u.p), out);
  }
  if (v->vt != VT_BSTR_ && v->vt != (VT_BYREF_ | VT_BSTR_)) return X_INVALID;
  s = xvar_text(v);
  if (!s) return X_NOMEM;
  set_url(d, s);
  ok = doc_file(d, s);
  k_free(s);
  return loaded(ok, out);
}
static WINAPI hr dc_ready(struct xdoc* d, int* out) {
  (void)d;
  if (!out) return X_INVALID;
  *out = 4; /* completo */
  return X_OK;
}
static WINAPI hr dc_parseerror(struct xdoc* d, void** out) { return new_err(d, out); }
static WINAPI hr dc_url(struct xdoc* d, wchar16** out) { return e_text(out, d->url); }
static hr get_flag(short v, short* out) {
  if (!out) return X_INVALID;
  *out = v;
  return X_OK;
}
static WINAPI hr dc_getasync(struct xdoc* d, short* v) { return get_flag(d->async_, v); }
static WINAPI hr dc_putasync(struct xdoc* d, short v) { d->async_ = v ? -1 : 0; return X_OK; }
static WINAPI hr dc_abort(struct xdoc* d) { (void)d; return X_OK; }
static WINAPI hr dc_loadxml(struct xdoc* d, const wchar16* w, short* out) {
  char* s = xfromw(w);
  const char* t = s;
  int ok;
  if (!s) return X_NOMEM;
  set_url(d, 0);
  if (!strncmp(s, "\xEF\xBB\xBF", 3)) t += 3;
  ok = doc_parse(d, t);
  k_free(s);
  return loaded(ok, out);
}
static WINAPI hr dc_save(struct xdoc* d, struct xvar to) {
  struct sbuf b = {0, 0, 0, 0};
  hr r = X_INVALID;
  if (to.vt == (VT_BYREF_ | VT_VARIANT_) && to.u.p) to = *(const struct xvar*)to.u.p;
  sb_put(&b, "", 0);
  put_xml(&b, &d->n);
  if (b.bad || !b.s) r = X_NOMEM;
  else if (to.vt == VT_BSTR_ || to.vt == (VT_BYREF_ | VT_BSTR_)) {
    char *s = xvar_text(&to), path[400];
    wchar16* w = s ? wdup8to16(s) : 0;
    if (w) {
      wpath16(w, path, (int)sizeof(path));
      r = k_fsave(path, b.s, b.n) < 0 ? (hr)0x80070005 : X_OK;
      k_free(w);
    }
    if (s) k_free(s);
  } else if ((to.vt == VT_UNKNOWN_ || to.vt == VT_DISPATCH_) && to.u.p) {
    static const uint8_t iid_seq[16] = {0x30, 0x3A, 0x73, 0x0C, 0x1C, 0x2A, 0xCE, 0x11, 0xAD, 0xE5, 0, 0xAA, 0, 0x44, 0x77, 0x3D};
    void* st = 0;
    r = ((hr(WINAPI*)(void*, const void*, void**))(*(void***)to.u.p)[0])(to.u.p, iid_seq, &st);
    if (r >= 0 && st) {
      DWORD done = 0;
      r = ((hr(WINAPI*)(void*, const void*, DWORD, DWORD*))(*(void***)st)[4])(st, b.s, (DWORD)b.n, &done);
      ((DWORD(WINAPI*)(void*))(*(void***)st)[2])(st);
    }
  }
  if (b.s) k_free(b.s);
  return r;
}
static WINAPI hr dc_getvalid(struct xdoc* d, short* v) { return get_flag(d->validate, v); }
static WINAPI hr dc_putvalid(struct xdoc* d, short v) { d->validate = v ? -1 : 0; return X_OK; }
static WINAPI hr dc_getresolve(struct xdoc* d, short* v) { return get_flag(d->resolve, v); }
static WINAPI hr dc_putresolve(struct xdoc* d, short v) { d->resolve = v ? -1 : 0; return X_OK; }
static WINAPI hr dc_getpreserve(struct xdoc* d, short* v) { return get_flag(d->preserve, v); }
static WINAPI hr dc_putpreserve(struct xdoc* d, short v) { d->preserve = v ? -1 : 0; return X_OK; }
static WINAPI hr dc_puthandler(struct xdoc* d, struct xvar v) { (void)d; (void)v; return X_OK; }
static WINAPI hr dc_getschemas(struct xdoc* d, struct xvar* v) { (void)d; return out_var(v, 0); }
static WINAPI hr dc_setproperty(struct xdoc* d, const wchar16* name, struct xvar v) {
  char *n = xfromw(name), *s;
  if (n && !strcmp(n, "SelectionNamespaces") && (s = xvar_text(&v)) != 0) {
    if (d->selns) k_free(d->selns);
    d->selns = s;
  } else if (n && !strcmp(n, "SelectionLanguage") && (s = xvar_text(&v)) != 0) {
    d->xslpat = !strcmp(s, "XSLPattern");
    k_free(s);
  } else if (n && wine_debug) wlog("msxml: setProperty ", n);
  if (n) k_free(n);
  return X_OK;
}
static WINAPI hr dc_getproperty(struct xdoc* d, const wchar16* name, struct xvar* v) {
  char* n = xfromw(name);
  const char* s = !n ? 0 : !strcmp(n, "SelectionNamespaces") ? xs(d->selns) : !strcmp(n, "SelectionLanguage") ? (d->xslpat ? "XSLPattern" : "XPath") : 0;
  hr r = s ? out_var(v, s) : X_FAIL;
  if (n) k_free(n);
  return r;
}
static WINAPI hr dc_validatenode(struct xdoc* d, void* node, void** out) { (void)node; return new_err(d, out); }
static WINAPI hr dc_import(struct xdoc* d, void* node, short deep, void** out) {
  (void)d; (void)node; (void)deep;
  if (out) *out = 0;
  return X_NOTIMPL;
}
static const void* const doc_vt[] = {
    NODE_VT, (void*)dc_none, (void*)dc_none, (void*)dc_root, (void*)dc_putroot, (void*)dc_element, (void*)dc_fragment,
    (void*)dc_text, (void*)dc_comment, (void*)dc_cdata, (void*)dc_pi, (void*)dc_attr, (void*)dc_entref,
    (void*)dc_bytag, (void*)dc_node, (void*)dc_fromid, (void*)dc_load, (void*)dc_ready, (void*)dc_parseerror,
    (void*)dc_url, (void*)dc_getasync, (void*)dc_putasync, (void*)dc_abort, (void*)dc_loadxml, (void*)dc_save,
    (void*)dc_getvalid, (void*)dc_putvalid, (void*)dc_getresolve, (void*)dc_putresolve, (void*)dc_getpreserve,
    (void*)dc_putpreserve, (void*)dc_puthandler, (void*)dc_puthandler, (void*)dc_puthandler,
    /* IXMLDOMDocument2 */
    (void*)dc_none, (void*)dc_getschemas, (void*)dc_puthandler, (void*)dc_parseerror, (void*)dc_setproperty,
    (void*)dc_getproperty,
    /* IXMLDOMDocument3 */
    (void*)dc_validatenode, (void*)dc_import};

/* as posicoes que os programas chamam: se mudar a conta acima, nao compila */
_Static_assert(sizeof(node_vt) == 43 * sizeof(void*), "IXMLDOMNode");
_Static_assert(sizeof(elem_vt) == 52 * sizeof(void*), "IXMLDOMElement");
_Static_assert(sizeof(text_vt) == 52 * sizeof(void*), "IXMLDOMText");
_Static_assert(sizeof(doc_vt) == 84 * sizeof(void*), "IXMLDOMDocument3");
_Static_assert(sizeof(list_vt) == 12 * sizeof(void*), "IXMLDOMNodeList");
_Static_assert(sizeof(map_vt) == 17 * sizeof(void*), "IXMLDOMNamedNodeMap");
_Static_assert(sizeof(err_vt) == 14 * sizeof(void*), "IXMLDOMParseError");
_Static_assert(sizeof(struct xvar) == 8 + 2 * sizeof(void*), "VARIANT");

/* ---------- CoCreateInstance (sys.c) ---------- */
static int is_dom_class(const uint8_t* g) {
  /* 88D96A05/06-F192-11D4-A65F-0040963251E5: DOMDocument60 e FreeThreaded */
  static const uint8_t t60[12] = {0x92, 0xF1, 0xD4, 0x11, 0xA6, 0x5F, 0, 0x40, 0x96, 0x32, 0x51, 0xE5};
  /* F5078F32/33-C551-11D3-89B9-0000F81FE221: 3.0 */
  static const uint8_t t30[12] = {0x51, 0xC5, 0xD3, 0x11, 0x89, 0xB9, 0, 0, 0xF8, 0x1F, 0xE2, 0x21};
  /* F6D90F11/12-9C73-11D3-B32E-00C04F990BB4: Msxml2.DOMDocument */
  static const uint8_t t26[12] = {0x73, 0x9C, 0xD3, 0x11, 0xB3, 0x2E, 0, 0xC0, 0x4F, 0x99, 0x0B, 0xB4};
  DWORD a;
  memcpy(&a, g, 4);
  if (!memcmp(g + 4, t60, 12)) return a == 0x88D96A05u || a == 0x88D96A06u;
  if (!memcmp(g + 4, t30, 12)) return a == 0xF5078F32u || a == 0xF5078F33u;
  if (!memcmp(g + 4, t26, 12)) return a == 0xF6D90F11u || a == 0xF6D90F12u;
  return iid_kind(g) == 0x90; /* Microsoft.XMLDOM */
}
/* 0 = nao e daqui; senao, *res e o resultado */
int wxml_cocreate(const void* clsid, const void* iid, void** out, int* res) {
  struct xdoc* d;
  if (!is_dom_class((const uint8_t*)clsid)) return 0;
  *out = 0;
  *res = X_NOMEM;
  d = (struct xdoc*)wzalloc(sizeof(*d));
  if (!d) return 1;
  d->n.vt = doc_vt;
  d->n.type = T_DOC;
  d->n.doc = d;
  d->n.refs = 1;
  d->total = 1;
  d->async_ = -1;
  {
    DWORD a;
    memcpy(&a, clsid, 4);
    d->xslpat = !(a == 0x88D96A05u || a == 0x88D96A06u);
  }
  *res = n_qi(&d->n, (const uint8_t*)iid, out);
  n_release(&d->n);
  return 1;
}
