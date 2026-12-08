/*
 * ttf.c - Leitura de fontes TrueType/OpenType para o DirectWrite (dwrite.c):
 * tabelas, nomes, metricas, cmap (formatos 4 e 12), contornos do glyf
 * (simples e compostos) e rasterizacao com antialiasing (4x4 amostras).
 *
 * Fontes CFF (OpenType "OTTO", contornos PostScript): a tabela 'CFF ' e lida
 * (INDEX, DICT, subrotinas, fontes CID com FDSelect) e os charstrings Type 2
 * viram curvas cubicas. Antes os glifos CFF saiam vazios: no app_clinica.exe
 * (Flutter) sumiam os icones do MaterialIcons-Regular.otf e do Font Awesome 7.
 * CFF2 (fontes variaveis) nao.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"
#include "ttf.h"

static uint32_t u16(const uint8_t* p) { return (uint32_t)((p[0] << 8) | p[1]); }
static int s16(const uint8_t* p) { return (int)(int16_t)u16(p); }
static uint32_t u32(const uint8_t* p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

const uint8_t* ttf_table(const struct ttfont* f, uint32_t tag, uint32_t* len) {
  const uint8_t* d = f->data + f->dir;
  uint32_t n, i;
  if (f->dir + 12 > f->len) return 0;
  n = u16(d + 4);
  for (i = 0; i < n && f->dir + 12 + (i + 1) * 16 <= f->len; i++) {
    const uint8_t* r = d + 12 + i * 16;
    if (u32(r) == tag) {
      uint32_t off = u32(r + 8), l = u32(r + 12);
      if (off > f->len || l > f->len - off) return 0;
      if (len) *len = l;
      return f->data + off;
    }
  }
  return 0;
}
#define TAG(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

/* nome (Windows, Unicode; ingles de preferencia) -> wchar16 */
static int read_name(const struct ttfont* f, int id, wchar16* out, int max) {
  uint32_t len, n, i, sto;
  const uint8_t* t = ttf_table(f, TAG('n', 'a', 'm', 'e'), &len);
  int best = -1, best_score = -1;
  out[0] = 0;
  if (!t || len < 6) return 0;
  n = u16(t + 2);
  sto = u16(t + 4);
  for (i = 0; i < n && 6 + (i + 1) * 12 <= len; i++) {
    const uint8_t* r = t + 6 + i * 12;
    uint32_t plat = u16(r), enc = u16(r + 2), lang = u16(r + 4), nid = u16(r + 6);
    int score;
    if ((int)nid != id) continue;
    if (plat == 3 && (enc == 1 || enc == 10)) score = lang == 0x409 ? 3 : 2;
    else if (plat == 0) score = 1;
    else continue;
    if (score > best_score) {
      best_score = score;
      best = (int)i;
    }
  }
  if (best < 0) return 0;
  {
    const uint8_t* r = t + 6 + best * 12;
    uint32_t l = u16(r + 8), off = u16(r + 10), k, o = 0;
    if (sto + off + l > len) return 0;
    for (k = 0; k + 1 < l && (int)o < max - 1; k += 2) out[o++] = (wchar16)u16(t + sto + off + k);
    out[o] = 0;
    return (int)o;
  }
}

static void pick_cmap(struct ttfont* f) {
  uint32_t len, n, i;
  const uint8_t* t = ttf_table(f, TAG('c', 'm', 'a', 'p'), &len);
  f->cmap = 0;
  if (!t || len < 4) return;
  n = u16(t + 2);
  for (i = 0; i < n && 4 + (i + 1) * 8 <= len; i++) {
    const uint8_t* r = t + 4 + i * 8;
    uint32_t plat = u16(r), enc = u16(r + 2), off = u32(r + 4), fmt;
    if (off + 4 > len) continue;
    fmt = u16(t + off);
    if (fmt == 12 && ((plat == 3 && enc == 10) || plat == 0)) {
      f->cmap = t + off;
      f->cmap_fmt = 12;
      f->cmap_len = len - off;
      return; /* o mais completo */
    }
    if (fmt == 4 && ((plat == 3 && (enc == 1 || enc == 0)) || plat == 0) && !f->cmap) {
      f->cmap = t + off;
      f->cmap_fmt = 4;
      f->cmap_len = len - off;
    }
  }
}

/* ---------- CFF: INDEX e DICT ---------- */
static uint32_t offn(const uint8_t* p, uint32_t sz) {
  uint32_t v = 0;
  while (sz--) v = (v << 8) | *p++;
  return v;
}
/* elemento i do INDEX que comeca em 'o' (posicao na tabela CFF) */
static int cidx_get(const struct ttfont* f, uint32_t o, uint32_t i, const uint8_t** p, uint32_t* len) {
  const uint8_t* t = f->cff_tab;
  uint32_t L = f->cff_len, n, os, a, b, base;
  if (!t || o + 3 > L) return 0;
  n = u16(t + o);
  if (i >= n) return 0;
  os = t[o + 2];
  if (os < 1 || os > 4 || o + 3 + (n + 1) * os > L) return 0;
  a = offn(t + o + 3 + i * os, os);
  b = offn(t + o + 3 + (i + 1) * os, os);
  base = o + 3 + (n + 1) * os - 1;
  if (a < 1 || b < a || base + b > L) return 0;
  *p = t + base + a;
  *len = b - a;
  return 1;
}
static uint32_t cidx_count(const struct ttfont* f, uint32_t o) {
  return f->cff_tab && o && o + 2 <= f->cff_len ? u16(f->cff_tab + o) : 0;
}
/* posicao logo depois do INDEX em 'o' */
static uint32_t cidx_end(const struct ttfont* f, uint32_t o) {
  const uint8_t* t = f->cff_tab;
  uint32_t n, os;
  if (o + 2 > f->cff_len) return f->cff_len;
  n = u16(t + o);
  if (!n) return o + 2;
  if (o + 3 > f->cff_len) return f->cff_len;
  os = t[o + 2];
  if (os < 1 || os > 4 || o + 3 + (n + 1) * os > f->cff_len) return f->cff_len;
  return o + 3 + (n + 1) * os - 1 + offn(t + o + 3 + n * os, os);
}
/* operandos do operador 'op' (12 xx = 1200 + xx) num DICT; -1 se nao tem */
static int cdict(const uint8_t* p, uint32_t len, int op, int32_t* v, int max) {
  const uint8_t* e = p + len;
  int32_t st[48];
  int n = 0, i;
  while (p < e) {
    int b = *p;
    int32_t val;
    if (b <= 21) {
      int o = b;
      p++;
      if (b == 12) {
        if (p >= e) break;
        o = 1200 + *p++;
      }
      if (o == op) {
        for (i = 0; i < n && i < max; i++) v[i] = st[i];
        return n;
      }
      n = 0;
      continue;
    }
    if (b == 28) {
      if (p + 3 > e) break;
      val = (int16_t)((p[1] << 8) | p[2]);
      p += 3;
    } else if (b == 29) {
      if (p + 5 > e) break;
      val = (int32_t)offn(p + 1, 4);
      p += 5;
    } else if (b == 30) { /* real: so pula */
      p++;
      while (p < e) {
        int c = *p++;
        if ((c & 15) == 15 || (c >> 4) == 15) break;
      }
      val = 0;
    } else if (b >= 32 && b <= 246) {
      val = b - 139;
      p++;
    } else if (b >= 247 && b <= 250) {
      if (p + 2 > e) break;
      val = (b - 247) * 256 + p[1] + 108;
      p += 2;
    } else if (b >= 251 && b <= 254) {
      if (p + 2 > e) break;
      val = -(b - 251) * 256 - p[1] - 108;
      p += 2;
    } else {
      p++;
      continue;
    }
    if (n < 48) st[n++] = val;
  }
  return -1;
}
/* subrotinas locais de um Private DICT (size, off) */
static uint32_t private_subrs(const struct ttfont* f, int32_t size, int32_t off) {
  int32_t s;
  if (size <= 0 || off <= 0 || (uint32_t)off + (uint32_t)size > f->cff_len) return 0;
  if (cdict(f->cff_tab + off, (uint32_t)size, 19, &s, 1) >= 1 && s > 0 && (uint32_t)(off + s) < f->cff_len)
    return (uint32_t)(off + s);
  return 0;
}
static void cff_open(struct ttfont* f) {
  uint32_t l, o, top;
  const uint8_t* t = ttf_table(f, TAG('C', 'F', 'F', ' '), &l);
  const uint8_t* td;
  uint32_t tdl;
  int32_t v[2];
  if (!t || l < 4 || t[0] != 1) return; /* CFF versao 1 (CFF2 nao) */
  f->cff_tab = t;
  f->cff_len = l;
  o = cidx_end(f, t[2]); /* depois do Name INDEX */
  top = o;
  o = cidx_end(f, o);    /* Top DICT INDEX */
  o = cidx_end(f, o);    /* String INDEX */
  f->gsub_idx = o < l ? o : 0;
  if (!cidx_get(f, top, 0, &td, &tdl)) return;
  if (cdict(td, tdl, 17, v, 1) >= 1 && v[0] > 0) f->cs_idx = (uint32_t)v[0];
  if (cdict(td, tdl, 1236, v, 1) >= 1 && v[0] > 0) f->fdarr = (uint32_t)v[0];
  if (cdict(td, tdl, 1237, v, 1) >= 1 && v[0] > 0) f->fdsel = (uint32_t)v[0];
  if (cdict(td, tdl, 18, v, 2) >= 2) f->lsub_idx = private_subrs(f, v[0], v[1]);
}
/* subrotinas locais do glifo g (fonte CID: as do FD dele) */
static uint32_t cff_local_subrs(const struct ttfont* f, uint32_t g) {
  const uint8_t *s, *fd;
  uint32_t fdl, k = 0;
  int32_t v[2];
  if (!f->fdarr || !f->fdsel || f->fdsel >= f->cff_len) return f->lsub_idx;
  s = f->cff_tab + f->fdsel;
  if (s[0] == 0) {
    if (f->fdsel + 1 + g >= f->cff_len) return 0;
    k = s[1 + g];
  } else if (s[0] == 3) {
    uint32_t nr = u16(s + 1), i;
    if (f->fdsel + 5 + nr * 3 > f->cff_len) return 0;
    for (i = 0; i < nr; i++) {
      uint32_t first = u16(s + 3 + i * 3), next = u16(s + 3 + (i + 1) * 3);
      if (g >= first && g < next) {
        k = s[5 + i * 3];
        break;
      }
    }
  }
  if (!cidx_get(f, f->fdarr, k, &fd, &fdl)) return 0;
  if (cdict(fd, fdl, 18, v, 2) >= 2) return private_subrs(f, v[0], v[1]);
  return 0;
}

/* ---------- CFF: charstrings Type 2 ---------- */
struct cs_run {
  const struct ttfont* f;
  const struct ttf_sink* s;
  float st[48];
  int n, nstems, width_done, open, done;
  float x, y;
  uint32_t lsub;
  int lbias, gbias;
};
static int cs_bias(uint32_t n) { return n < 1240 ? 107 : n < 33900 ? 1131 : 32768; }
static void cs_close(struct cs_run* r) {
  if (r->open) r->s->close(r->s->ctx);
  r->open = 0;
}
static void cs_move(struct cs_run* r, float dx, float dy) {
  cs_close(r);
  r->x += dx;
  r->y += dy;
  r->s->move(r->s->ctx, r->x, r->y);
  r->open = 1;
}
static void cs_line(struct cs_run* r, float dx, float dy) {
  if (!r->open) cs_move(r, 0, 0);
  r->x += dx;
  r->y += dy;
  r->s->line(r->s->ctx, r->x, r->y);
}
static void cs_curve(struct cs_run* r, float dx1, float dy1, float dx2, float dy2, float dx3, float dy3) {
  float x1, y1, x2, y2;
  if (!r->open) cs_move(r, 0, 0);
  x1 = r->x + dx1;
  y1 = r->y + dy1;
  x2 = x1 + dx2;
  y2 = y1 + dy2;
  r->x = x2 + dx3;
  r->y = y2 + dy3;
  if (r->s->cubic) r->s->cubic(r->s->ctx, x1, y1, x2, y2, r->x, r->y);
  else r->s->line(r->s->ctx, r->x, r->y);
}
/* o primeiro operador que limpa a pilha pode trazer a largura antes dos argumentos */
static int cs_width(struct cs_run* r, int odd_means_width) {
  int skip = 0;
  if (!r->width_done && odd_means_width) skip = 1;
  r->width_done = 1;
  return skip;
}
static int cs_exec(struct cs_run* r, const uint8_t* p, uint32_t len, int depth) {
  const uint8_t* e = p + len;
  float* s = r->st;
  int i;
  if (depth > 10) return -1;
  while (p < e && !r->done) {
    int b = *p++;
    if (b >= 32 || b == 28) { /* numero */
      float v;
      if (b == 28) {
        if (p + 2 > e) return -1;
        v = (float)(int16_t)((p[0] << 8) | p[1]);
        p += 2;
      } else if (b <= 246) {
        v = (float)(b - 139);
      } else if (b <= 250) {
        if (p >= e) return -1;
        v = (float)((b - 247) * 256 + *p++ + 108);
      } else if (b <= 254) {
        if (p >= e) return -1;
        v = (float)(-(b - 251) * 256 - *p++ - 108);
      } else {
        if (p + 4 > e) return -1;
        v = (float)(int32_t)offn(p, 4) / 65536.0f;
        p += 4;
      }
      if (r->n < 48) s[r->n++] = v;
      continue;
    }
    switch (b) {
    case 1: case 3: case 18: case 23: /* hstem vstem hstemhm vstemhm */
      i = cs_width(r, r->n & 1);
      r->nstems += (r->n - i) / 2;
      r->n = 0;
      break;
    case 19: case 20: /* hintmask cntrmask: a pilha sao vstem implicitos */
      i = cs_width(r, r->n & 1);
      r->nstems += (r->n - i) / 2;
      r->n = 0;
      p += (r->nstems + 7) / 8;
      break;
    case 21: /* rmoveto */
      i = cs_width(r, r->n > 2);
      if (r->n - i < 2) return -1;
      cs_move(r, s[i], s[i + 1]);
      r->n = 0;
      break;
    case 22: /* hmoveto */
      i = cs_width(r, r->n > 1);
      if (r->n - i < 1) return -1;
      cs_move(r, s[i], 0);
      r->n = 0;
      break;
    case 4: /* vmoveto */
      i = cs_width(r, r->n > 1);
      if (r->n - i < 1) return -1;
      cs_move(r, 0, s[i]);
      r->n = 0;
      break;
    case 5: /* rlineto */
      for (i = 0; i + 1 < r->n; i += 2) cs_line(r, s[i], s[i + 1]);
      r->n = 0;
      break;
    case 6: case 7: { /* hlineto vlineto: alternados */
      int h = b == 6;
      for (i = 0; i < r->n; i++, h = !h) cs_line(r, h ? s[i] : 0, h ? 0 : s[i]);
      r->n = 0;
      break;
    }
    case 8: /* rrcurveto */
      for (i = 0; i + 5 < r->n; i += 6) cs_curve(r, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
      r->n = 0;
      break;
    case 27: { /* hhcurveto */
      float d = 0;
      i = 0;
      if (r->n & 1) d = s[i++];
      for (; i + 3 < r->n; i += 4) {
        cs_curve(r, s[i], d, s[i + 1], s[i + 2], s[i + 3], 0);
        d = 0;
      }
      r->n = 0;
      break;
    }
    case 26: { /* vvcurveto */
      float d = 0;
      i = 0;
      if (r->n & 1) d = s[i++];
      for (; i + 3 < r->n; i += 4) {
        cs_curve(r, d, s[i], s[i + 1], s[i + 2], 0, s[i + 3]);
        d = 0;
      }
      r->n = 0;
      break;
    }
    case 30: case 31: { /* vhcurveto hvcurveto */
      int h = b == 31;
      for (i = 0; i + 3 < r->n; i += 4, h = !h) {
        float last = (r->n - i == 5) ? s[i + 4] : 0;
        if (h) cs_curve(r, s[i], 0, s[i + 1], s[i + 2], last, s[i + 3]);
        else cs_curve(r, 0, s[i], s[i + 1], s[i + 2], s[i + 3], last);
      }
      r->n = 0;
      break;
    }
    case 24: /* rcurveline */
      for (i = 0; i + 5 < r->n - 2; i += 6) cs_curve(r, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
      if (i + 1 < r->n) cs_line(r, s[i], s[i + 1]);
      r->n = 0;
      break;
    case 25: /* rlinecurve */
      for (i = 0; i + 1 < r->n - 6; i += 2) cs_line(r, s[i], s[i + 1]);
      if (i + 5 < r->n) cs_curve(r, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
      r->n = 0;
      break;
    case 10: case 29: { /* callsubr callgsubr */
      const uint8_t* sp;
      uint32_t sl, idx = b == 10 ? r->lsub : r->f->gsub_idx;
      int k;
      if (!r->n || !idx) return -1;
      k = (int)s[--r->n] + (b == 10 ? r->lbias : r->gbias);
      if (k < 0 || !cidx_get(r->f, idx, (uint32_t)k, &sp, &sl)) return -1;
      if (cs_exec(r, sp, sl, depth + 1) < 0) return -1;
      break;
    }
    case 11: /* return */
      return 0;
    case 14: /* endchar (o seac de 4 argumentos fica de fora) */
      cs_width(r, r->n == 1 || r->n == 5);
      cs_close(r);
      r->done = 1;
      return 0;
    case 12: {
      int x;
      if (p >= e) return -1;
      x = *p++;
      switch (x) {
      case 35: /* flex */
        if (r->n >= 12) {
          cs_curve(r, s[0], s[1], s[2], s[3], s[4], s[5]);
          cs_curve(r, s[6], s[7], s[8], s[9], s[10], s[11]);
        }
        break;
      case 34: /* hflex */
        if (r->n >= 7) {
          cs_curve(r, s[0], 0, s[1], s[2], s[3], 0);
          cs_curve(r, s[4], 0, s[5], -s[2], s[6], 0);
        }
        break;
      case 36: /* hflex1 */
        if (r->n >= 9) {
          cs_curve(r, s[0], s[1], s[2], s[3], s[4], 0);
          cs_curve(r, s[5], 0, s[6], s[7], s[8], -(s[1] + s[3] + s[7]));
        }
        break;
      case 37: /* flex1 */
        if (r->n >= 11) {
          float dx = s[0] + s[2] + s[4] + s[6] + s[8], dy = s[1] + s[3] + s[5] + s[7] + s[9];
          float dx6 = s[10], dy6 = s[10];
          if ((dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy)) dy6 = -dy;
          else dx6 = -dx;
          cs_curve(r, s[0], s[1], s[2], s[3], s[4], s[5]);
          cs_curve(r, s[6], s[7], s[8], s[9], dx6, dy6);
        }
        break;
      case 9: /* abs */
        if (r->n) s[r->n - 1] = s[r->n - 1] < 0 ? -s[r->n - 1] : s[r->n - 1];
        continue;
      case 10: /* add */
        if (r->n >= 2) { s[r->n - 2] += s[r->n - 1]; r->n--; }
        continue;
      case 11: /* sub */
        if (r->n >= 2) { s[r->n - 2] -= s[r->n - 1]; r->n--; }
        continue;
      case 12: /* div */
        if (r->n >= 2) { s[r->n - 2] = s[r->n - 1] ? s[r->n - 2] / s[r->n - 1] : 0; r->n--; }
        continue;
      case 14: /* neg */
        if (r->n) s[r->n - 1] = -s[r->n - 1];
        continue;
      case 24: /* mul */
        if (r->n >= 2) { s[r->n - 2] *= s[r->n - 1]; r->n--; }
        continue;
      case 18: /* drop */
        if (r->n) r->n--;
        continue;
      case 27: /* dup */
        if (r->n && r->n < 48) { s[r->n] = s[r->n - 1]; r->n++; }
        continue;
      case 28: /* exch */
        if (r->n >= 2) { float t = s[r->n - 1]; s[r->n - 1] = s[r->n - 2]; s[r->n - 2] = t; }
        continue;
      default:
        break;
      }
      r->n = 0;
      break;
    }
    default: /* reservado */
      r->n = 0;
      break;
    }
  }
  return 0;
}
static int cff_outline(const struct ttfont* f, uint32_t g, const struct ttf_sink* s) {
  struct cs_run r;
  const uint8_t* cs;
  uint32_t csl;
  if (!f->cs_idx || !cidx_get(f, f->cs_idx, g, &cs, &csl)) return 1; /* vazio */
  memset(&r, 0, sizeof(r));
  r.f = f;
  r.s = s;
  r.lsub = cff_local_subrs(f, g);
  r.lbias = cs_bias(cidx_count(f, r.lsub));
  r.gbias = cs_bias(cidx_count(f, f->gsub_idx));
  if (cs_exec(&r, cs, csl, 0) < 0) {
    cs_close(&r);
    return 0;
  }
  cs_close(&r);
  return 1;
}

/* caixa de um glifo CFF pelo contorno (pontos de controle inclusive) */
struct bbox_ctx {
  float x0, y0, x1, y1;
  int any;
};
static void bb_pt(void* c, float x, float y) {
  struct bbox_ctx* b = (struct bbox_ctx*)c;
  if (!b->any || x < b->x0) b->x0 = x;
  if (!b->any || x > b->x1) b->x1 = x;
  if (!b->any || y < b->y0) b->y0 = y;
  if (!b->any || y > b->y1) b->y1 = y;
  b->any = 1;
}
static void bb_quad(void* c, float qx, float qy, float x, float y) {
  bb_pt(c, qx, qy);
  bb_pt(c, x, y);
}
static void bb_cubic(void* c, float ax, float ay, float bx, float by, float x, float y) {
  bb_pt(c, ax, ay);
  bb_pt(c, bx, by);
  bb_pt(c, x, y);
}
static void bb_close(void* c) { (void)c; }
static int ifloor_(float v) {
  int i = (int)v;
  return (float)i > v ? i - 1 : i;
}

int ttf_open(struct ttfont* f, const uint8_t* data, uint32_t len, uint32_t index) {
  const uint8_t* t;
  uint32_t l;
  memset(f, 0, sizeof(*f));
  f->data = data;
  f->len = len;
  if (len < 12) return 0;
  if (u32(data) == TAG('t', 't', 'c', 'f')) {
    uint32_t n = u32(data + 8);
    if (index >= n || 12 + (index + 1) * 4 > len) return 0;
    f->dir = u32(data + 12 + index * 4);
    f->nfaces = n;
  } else {
    f->nfaces = 1;
    if (index) return 0;
  }
  f->index = index;
  if (f->dir + 12 > len) return 0;
  f->cff = u32(data + f->dir) == TAG('O', 'T', 'T', 'O');
  t = ttf_table(f, TAG('h', 'e', 'a', 'd'), &l);
  if (!t || l < 54) return 0;
  f->upem = u16(t + 18);
  f->xmin = s16(t + 36);
  f->ymin = s16(t + 38);
  f->xmax = s16(t + 40);
  f->ymax = s16(t + 42);
  f->mac_style = u16(t + 44);
  f->loca_long = s16(t + 50) != 0;
  if (!f->upem) f->upem = 1000;
  t = ttf_table(f, TAG('m', 'a', 'x', 'p'), &l);
  f->nglyphs = t && l >= 6 ? u16(t + 4) : 0;
  t = ttf_table(f, TAG('h', 'h', 'e', 'a'), &l);
  if (t && l >= 36) {
    f->asc = s16(t + 4);
    f->desc = -s16(t + 6);
    f->gap = s16(t + 8);
    f->nhmtx = u16(t + 34);
  }
  f->hmtx = ttf_table(f, TAG('h', 'm', 't', 'x'), &f->hmtx_len);
  f->glyf = ttf_table(f, TAG('g', 'l', 'y', 'f'), &f->glyf_len);
  f->loca = ttf_table(f, TAG('l', 'o', 'c', 'a'), &f->loca_len);
  f->weight = 400;
  f->width = 5;
  t = ttf_table(f, TAG('O', 'S', '/', '2'), &l);
  if (t && l >= 78) {
    uint32_t sel = u16(t + 62);
    f->weight = (int)u16(t + 4);
    f->width = (int)u16(t + 6);
    f->strike_size = s16(t + 26);
    f->strike_pos = s16(t + 28);
    f->italic = (sel & 1) || (sel & 0x200);
    if (sel & 0x80) { /* USE_TYPO_METRICS */
      f->asc = s16(t + 68);
      f->desc = -s16(t + 70);
      f->gap = s16(t + 72);
    } else if (u16(t + 74) || u16(t + 76)) {
      f->asc = (int)u16(t + 74);  /* usWinAscent */
      f->desc = (int)u16(t + 76); /* usWinDescent */
      f->gap = 0;
    }
    if (l >= 90 && u16(t) >= 2) {
      f->x_height = s16(t + 86);
      f->cap_height = s16(t + 88);
    }
  } else {
    f->italic = (f->mac_style & 2) != 0;
    if (f->mac_style & 1) f->weight = 700;
  }
  if (f->weight < 1 || f->weight > 1000) f->weight = 400;
  if (f->width < 1 || f->width > 9) f->width = 5;
  if (!f->cap_height) f->cap_height = f->asc * 7 / 10;
  if (!f->x_height) f->x_height = f->asc / 2;
  if (!f->strike_size) f->strike_size = f->upem / 20;
  if (!f->strike_pos) f->strike_pos = f->x_height / 2;
  t = ttf_table(f, TAG('p', 'o', 's', 't'), &l);
  if (t && l >= 12) {
    f->ul_pos = s16(t + 8);
    f->ul_size = s16(t + 10);
  }
  if (!f->ul_size) f->ul_size = f->upem / 20;
  if (!f->ul_pos) f->ul_pos = -(f->upem / 10);
  pick_cmap(f);
  if (f->cff) cff_open(f);
  if (!read_name(f, 16, f->family, TTF_NAME)) read_name(f, 1, f->family, TTF_NAME);
  if (!read_name(f, 17, f->style, TTF_NAME)) read_name(f, 2, f->style, TTF_NAME);
  read_name(f, 1, f->win_family, TTF_NAME);
  read_name(f, 2, f->win_style, TTF_NAME);
  read_name(f, 4, f->full, TTF_NAME);
  read_name(f, 6, f->postscript, TTF_NAME);
  return f->family[0] != 0;
}

uint32_t ttf_glyph(const struct ttfont* f, uint32_t c) {
  const uint8_t* t = f->cmap;
  if (!t) return 0;
  if (f->cmap_fmt == 12) {
    uint32_t n = u32(t + 12), lo = 0, hi = n;
    if (16 + n * 12 > f->cmap_len) return 0;
    while (lo < hi) { /* grupos em ordem */
      uint32_t mid = (lo + hi) / 2;
      const uint8_t* g = t + 16 + mid * 12;
      uint32_t s = u32(g), e = u32(g + 4);
      if (c < s) hi = mid;
      else if (c > e) lo = mid + 1;
      else return u32(g + 8) + (c - s);
    }
    return 0;
  }
  {
    uint32_t segx2 = u16(t + 6), seg = segx2 / 2, i;
    const uint8_t *endc, *startc, *delta, *roff;
    if (c > 0xFFFF || 16 + segx2 * 4 > f->cmap_len) return 0;
    endc = t + 14;
    startc = endc + segx2 + 2;
    delta = startc + segx2;
    roff = delta + segx2;
    for (i = 0; i < seg; i++) {
      uint32_t end = u16(endc + i * 2), start, r;
      int d;
      if (c > end) continue;
      start = u16(startc + i * 2);
      if (c < start) return 0;
      d = s16(delta + i * 2);
      r = u16(roff + i * 2);
      if (!r) return (c + (uint32_t)d) & 0xFFFF;
      {
        const uint8_t* p = roff + i * 2 + r + (c - start) * 2;
        uint32_t g;
        if (p + 2 > t + f->cmap_len) return 0;
        g = u16(p);
        return g ? ((g + (uint32_t)d) & 0xFFFF) : 0;
      }
    }
  }
  return 0;
}

int ttf_advance(const struct ttfont* f, uint32_t g) {
  uint32_t k;
  if (!f->hmtx || !f->nhmtx) return (int)f->upem / 2;
  k = g < f->nhmtx ? g : f->nhmtx - 1;
  if (k * 4 + 4 > f->hmtx_len) return 0;
  return (int)u16(f->hmtx + k * 4);
}
int ttf_lsb(const struct ttfont* f, uint32_t g) {
  if (!f->hmtx || !f->nhmtx) return 0;
  if (g < f->nhmtx) return g * 4 + 4 <= f->hmtx_len ? s16(f->hmtx + g * 4 + 2) : 0;
  {
    uint32_t o = f->nhmtx * 4 + (g - f->nhmtx) * 2;
    return o + 2 <= f->hmtx_len ? s16(f->hmtx + o) : 0;
  }
}

static int glyph_span(const struct ttfont* f, uint32_t g, uint32_t* off, uint32_t* end) {
  uint32_t a, b;
  if (!f->loca || !f->glyf) return 0;
  if (f->loca_long) {
    if ((g + 2) * 4 > f->loca_len) return 0;
    a = u32(f->loca + g * 4);
    b = u32(f->loca + g * 4 + 4);
  } else {
    if ((g + 2) * 2 > f->loca_len) return 0;
    a = u16(f->loca + g * 2) * 2;
    b = u16(f->loca + g * 2 + 2) * 2;
  }
  if (b <= a || b > f->glyf_len) return 0;
  *off = a;
  *end = b;
  return 1;
}

int ttf_bbox(const struct ttfont* f, uint32_t g, int* x0, int* y0, int* x1, int* y1) {
  uint32_t off, end;
  *x0 = *y0 = *x1 = *y1 = 0;
  if (f->cff) {
    struct bbox_ctx b;
    struct ttf_sink s;
    memset(&b, 0, sizeof(b));
    s.ctx = &b;
    s.move = bb_pt;
    s.line = bb_pt;
    s.quad = bb_quad;
    s.close = bb_close;
    s.cubic = bb_cubic;
    if (!cff_outline(f, g, &s) || !b.any) return 0;
    *x0 = ifloor_(b.x0);
    *y0 = ifloor_(b.y0);
    *x1 = -ifloor_(-b.x1);
    *y1 = -ifloor_(-b.y1);
    return 1;
  }
  if (!glyph_span(f, g, &off, &end) || end - off < 10) return 0;
  *x0 = s16(f->glyf + off + 2);
  *y0 = s16(f->glyf + off + 4);
  *x1 = s16(f->glyf + off + 6);
  *y1 = s16(f->glyf + off + 8);
  return 1;
}

/* ---------- contornos ---------- */
struct outline_work {
  float* x;
  float* y;
  uint8_t* on;
  int* cend;
  int np, nc, maxp, maxc;
};

static int load_simple(struct outline_work* w, const uint8_t* g, int glen, const float* m) {
  int ncont = s16(g), i, npts, inst, base = w->np, rep = 0, fr = 0;
  int xx = 0, yy = 0;
  const uint8_t* ends = g + 10;
  const uint8_t* p;
  const uint8_t* lim = g + glen;
  int* xs;
  if (ncont <= 0) return 1;
  if (w->nc + ncont > w->maxc || 10 + ncont * 2 + 2 > glen) return 0;
  npts = (int)u16(ends + (ncont - 1) * 2) + 1;
  if (npts <= 0 || base + npts > w->maxp) return 0;
  for (i = 0; i < ncont; i++) {
    int e = (int)u16(ends + i * 2);
    if (e >= npts) return 0;
    w->cend[w->nc + i] = base + e;
  }
  p = ends + ncont * 2;
  inst = (int)u16(p);
  p += 2 + inst;
  for (i = 0; i < npts; i++) { /* bandeiras */
    if (rep) {
      w->on[base + i] = (uint8_t)fr;
      rep--;
      continue;
    }
    if (p >= lim) return 0;
    w->on[base + i] = *p++;
    if (w->on[base + i] & 8) {
      if (p >= lim) return 0;
      rep = *p++;
      fr = w->on[base + i];
    }
  }
  xs = (int*)w->cend + w->maxc; /* rascunho: logo depois de cend */
  for (i = 0; i < npts; i++) {
    int fl = w->on[base + i];
    if (fl & 2) {
      if (p >= lim) return 0;
      xx += (fl & 16) ? *p : -*p;
      p++;
    } else if (!(fl & 16)) {
      if (p + 2 > lim) return 0;
      xx += s16(p);
      p += 2;
    }
    xs[i] = xx;
  }
  for (i = 0; i < npts; i++) {
    int fl = w->on[base + i];
    if (fl & 4) {
      if (p >= lim) return 0;
      yy += (fl & 32) ? *p : -*p;
      p++;
    } else if (!(fl & 32)) {
      if (p + 2 > lim) return 0;
      yy += s16(p);
      p += 2;
    }
    /* m = [a b c d dx dy]: x' = a*x + c*y + dx; y' = b*x + d*y + dy */
    w->x[base + i] = m[0] * (float)xs[i] + m[2] * (float)yy + m[4];
    w->y[base + i] = m[1] * (float)xs[i] + m[3] * (float)yy + m[5];
    w->on[base + i] = (uint8_t)(fl & 1);
  }
  w->np = base + npts;
  w->nc += ncont;
  return 1;
}

static float f2dot14(const uint8_t* p) { return (float)s16(p) / 16384.0f; }

static int load_glyph(const struct ttfont* f, struct outline_work* w, uint32_t g, const float* m, int depth) {
  uint32_t off, end;
  const uint8_t* gp;
  int glen;
  if (depth > 8) return 0;
  if (!glyph_span(f, g, &off, &end)) return 1; /* vazio */
  gp = f->glyf + off;
  glen = (int)(end - off);
  if (glen < 10) return 1;
  if (s16(gp) >= 0) return load_simple(w, gp, glen, m);
  {
    const uint8_t* p = gp + 10;
    const uint8_t* lim = gp + glen;
    int more = 1;
    while (more) {
      int flags;
      uint32_t comp;
      float a1, a2, sa = 1, sb = 0, sc = 0, sd = 1, cm[6];
      if (p + 4 > lim) return 0;
      flags = (int)u16(p);
      comp = u16(p + 2);
      p += 4;
      if (flags & 1) {
        if (p + 4 > lim) return 0;
        a1 = (float)s16(p);
        a2 = (float)s16(p + 2);
        p += 4;
      } else {
        if (p + 2 > lim) return 0;
        a1 = (float)(int8_t)p[0];
        a2 = (float)(int8_t)p[1];
        p += 2;
      }
      if (flags & 8) {
        if (p + 2 > lim) return 0;
        sa = sd = f2dot14(p);
        p += 2;
      } else if (flags & 64) {
        if (p + 4 > lim) return 0;
        sa = f2dot14(p);
        sd = f2dot14(p + 2);
        p += 4;
      } else if (flags & 128) {
        if (p + 8 > lim) return 0;
        sa = f2dot14(p);
        sb = f2dot14(p + 2);
        sc = f2dot14(p + 4);
        sd = f2dot14(p + 6);
        p += 8;
      }
      if (!(flags & 2)) a1 = a2 = 0; /* pontos casados: raro, ignorado */
      /* composicao: primeiro o do componente, depois o do pai */
      cm[0] = m[0] * sa + m[2] * sb;
      cm[1] = m[1] * sa + m[3] * sb;
      cm[2] = m[0] * sc + m[2] * sd;
      cm[3] = m[1] * sc + m[3] * sd;
      cm[4] = m[0] * a1 + m[2] * a2 + m[4];
      cm[5] = m[1] * a1 + m[3] * a2 + m[5];
      if (!load_glyph(f, w, comp, cm, depth + 1)) return 0;
      more = flags & 32;
    }
  }
  return 1;
}

/* Contorno do glifo em unidades da fonte (y para cima), em segmentos. */
int ttf_outline(const struct ttfont* f, uint32_t g, const struct ttf_sink* s) {
  struct outline_work w;
  static const float ident[6] = {1, 0, 0, 1, 0, 0};
  int c, start = 0;
  if (f->cff) return cff_outline(f, g, s);
  memset(&w, 0, sizeof(w));
  w.maxp = 4096;
  w.maxc = 512;
  w.x = (float*)wzalloc(sizeof(float) * (size_t)w.maxp);
  w.y = (float*)wzalloc(sizeof(float) * (size_t)w.maxp);
  w.on = (uint8_t*)wzalloc((size_t)w.maxp);
  w.cend = (int*)wzalloc(sizeof(int) * (size_t)(w.maxc + w.maxp));
  if (!w.x || !w.y || !w.on || !w.cend || !load_glyph(f, &w, g, ident, 0)) {
    k_free(w.x);
    k_free(w.y);
    k_free(w.on);
    k_free(w.cend);
    return 0;
  }
  for (c = 0; c < w.nc; c++) {
    int e = w.cend[c], n = e - start + 1, i, k0 = -1;
    float sx, sy, ox = 0, oy = 0;
    int have_off = 0;
    if (n < 2) {
      start = e + 1;
      continue;
    }
    for (i = 0; i < n; i++)
      if (w.on[start + i]) {
        k0 = i;
        break;
      }
    if (k0 < 0) { /* so pontos fora: comeca no meio dos dois primeiros */
      sx = (w.x[start] + w.x[start + 1]) / 2;
      sy = (w.y[start] + w.y[start + 1]) / 2;
      s->move(s->ctx, sx, sy);
      for (i = 1; i <= n + 1; i++) {
        int k = start + (i % n);
        if (have_off) {
          float mx = (ox + w.x[k]) / 2, my = (oy + w.y[k]) / 2;
          if (i == n + 1) {
            mx = sx;
            my = sy;
          }
          s->quad(s->ctx, ox, oy, mx, my);
        }
        ox = w.x[k];
        oy = w.y[k];
        have_off = 1;
      }
      s->close(s->ctx);
      start = e + 1;
      continue;
    }
    sx = w.x[start + k0];
    sy = w.y[start + k0];
    s->move(s->ctx, sx, sy);
    for (i = 1; i <= n; i++) {
      int k = start + ((k0 + i) % n);
      float x = w.x[k], y = w.y[k];
      int on = w.on[k];
      if (i == n) {
        x = sx;
        y = sy;
        on = 1;
      }
      if (on) {
        if (have_off) s->quad(s->ctx, ox, oy, x, y);
        else s->line(s->ctx, x, y);
        have_off = 0;
      } else if (have_off) {
        float mx = (ox + x) / 2, my = (oy + y) / 2;
        s->quad(s->ctx, ox, oy, mx, my);
        ox = x;
        oy = y;
      } else {
        have_off = 1;
        ox = x;
        oy = y;
      }
    }
    s->close(s->ctx);
    start = e + 1;
  }
  k_free(w.x);
  k_free(w.y);
  k_free(w.on);
  k_free(w.cend);
  return 1;
}

/* ---------- rasterizacao (arestas em pixels, y para baixo) ---------- */
#define SS 4
struct edge {
  float x0, y0, x1, y1;
};
struct raster {
  struct edge* e;
  int n, cap;
  float cx, cy, sx, sy;
  const float* m; /* unidades -> pixels: x' = m0*x + m2*y + m4 ... */
};
static void r_add(struct raster* r, float x0, float y0, float x1, float y1) {
  if (y0 == y1) return;
  if (r->n >= r->cap) {
    int nc = r->cap ? r->cap * 2 : 256;
    struct edge* ne = (struct edge*)wzalloc(sizeof(struct edge) * (size_t)nc);
    if (!ne) return;
    if (r->e) {
      memcpy(ne, r->e, sizeof(struct edge) * (size_t)r->n);
      k_free(r->e);
    }
    r->e = ne;
    r->cap = nc;
  }
  r->e[r->n].x0 = x0;
  r->e[r->n].y0 = y0;
  r->e[r->n].x1 = x1;
  r->e[r->n].y1 = y1;
  r->n++;
}
static void r_xf(const struct raster* r, float x, float y, float* ox, float* oy) {
  *ox = r->m[0] * x + r->m[2] * y + r->m[4];
  *oy = r->m[1] * x + r->m[3] * y + r->m[5];
}
static void r_move(void* c, float x, float y) {
  struct raster* r = (struct raster*)c;
  r_xf(r, x, y, &r->cx, &r->cy);
  r->sx = r->cx;
  r->sy = r->cy;
}
static void r_line(void* c, float x, float y) {
  struct raster* r = (struct raster*)c;
  float nx, ny;
  r_xf(r, x, y, &nx, &ny);
  r_add(r, r->cx, r->cy, nx, ny);
  r->cx = nx;
  r->cy = ny;
}
static void r_quad(void* c, float qx, float qy, float x, float y) {
  struct raster* r = (struct raster*)c;
  float cx, cy, ex, ey, lx = r->cx, ly = r->cy, dx, dy, dev;
  int n, i;
  r_xf(r, qx, qy, &cx, &cy);
  r_xf(r, x, y, &ex, &ey);
  dx = r->cx - 2 * cx + ex;
  dy = r->cy - 2 * cy + ey;
  if (dx < 0) dx = -dx;
  if (dy < 0) dy = -dy;
  dev = dx > dy ? dx : dy;
  n = 2;
  while (n < 24 && (float)(n * n) < dev * 4) n++;
  for (i = 1; i <= n; i++) {
    float t = (float)i / (float)n, u = 1 - t;
    float px = u * u * r->cx + 2 * u * t * cx + t * t * ex;
    float py = u * u * r->cy + 2 * u * t * cy + t * t * ey;
    r_add(r, lx, ly, px, py);
    lx = px;
    ly = py;
  }
  r->cx = ex;
  r->cy = ey;
}
static void r_cubic(void* c, float ax, float ay, float bx, float by, float x, float y) {
  struct raster* r = (struct raster*)c;
  float p1x, p1y, p2x, p2y, ex, ey, lx = r->cx, ly = r->cy, d1, d2, dev;
  int n, i;
  r_xf(r, ax, ay, &p1x, &p1y);
  r_xf(r, bx, by, &p2x, &p2y);
  r_xf(r, x, y, &ex, &ey);
  /* desvio da reta: maior segunda diferenca */
  d1 = r->cx - 2 * p1x + p2x;
  d2 = p1x - 2 * p2x + ex;
  if (d1 < 0) d1 = -d1;
  if (d2 < 0) d2 = -d2;
  dev = d1 > d2 ? d1 : d2;
  d1 = r->cy - 2 * p1y + p2y;
  d2 = p1y - 2 * p2y + ey;
  if (d1 < 0) d1 = -d1;
  if (d2 < 0) d2 = -d2;
  if (d1 > dev) dev = d1;
  if (d2 > dev) dev = d2;
  n = 2;
  while (n < 32 && (float)(n * n) < dev * 6) n++;
  for (i = 1; i <= n; i++) {
    float t = (float)i / (float)n, u = 1 - t;
    float a = u * u * u, b = 3 * u * u * t, cc = 3 * u * t * t, d = t * t * t;
    float px = a * r->cx + b * p1x + cc * p2x + d * ex;
    float py = a * r->cy + b * p1y + cc * p2y + d * ey;
    r_add(r, lx, ly, px, py);
    lx = px;
    ly = py;
  }
  r->cx = ex;
  r->cy = ey;
}
static void r_close(void* c) {
  struct raster* r = (struct raster*)c;
  r_add(r, r->cx, r->cy, r->sx, r->sy);
  r->cx = r->sx;
  r->cy = r->sy;
}

void ttf_raster_begin(struct ttf_raster* rs) { memset(rs, 0, sizeof(*rs)); }

/* acrescenta o glifo g com a matriz m (unidades da fonte -> pixels, y para baixo) */
void ttf_raster_add(struct ttf_raster* rs, const struct ttfont* f, uint32_t g, const float* m) {
  struct raster r;
  struct ttf_sink s;
  memset(&r, 0, sizeof(r));
  r.e = (struct edge*)rs->edges;
  r.n = rs->n;
  r.cap = rs->cap;
  r.m = m;
  s.ctx = &r;
  s.move = r_move;
  s.line = r_line;
  s.quad = r_quad;
  s.close = r_close;
  s.cubic = r_cubic;
  ttf_outline(f, g, &s);
  rs->edges = r.e;
  rs->n = r.n;
  rs->cap = r.cap;
}

static int ifloor(float v) {
  int i = (int)v;
  return (float)i > v ? i - 1 : i;
}
void ttf_raster_bounds(const struct ttf_raster* rs, int* l, int* t, int* r, int* b) {
  const struct edge* e = (const struct edge*)rs->edges;
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  int i;
  for (i = 0; i < rs->n; i++) {
    float ax = e[i].x0 < e[i].x1 ? e[i].x0 : e[i].x1, bx = e[i].x0 < e[i].x1 ? e[i].x1 : e[i].x0;
    float ay = e[i].y0 < e[i].y1 ? e[i].y0 : e[i].y1, by = e[i].y0 < e[i].y1 ? e[i].y1 : e[i].y0;
    if (!i || ax < x0) x0 = ax;
    if (!i || bx > x1) x1 = bx;
    if (!i || ay < y0) y0 = ay;
    if (!i || by > y1) y1 = by;
  }
  if (!rs->n) {
    *l = *t = *r = *b = 0;
    return;
  }
  *l = ifloor(x0);
  *t = ifloor(y0);
  *r = ifloor(x1) + 1;
  *b = ifloor(y1) + 1;
}

/* cobertura 0..255 no retangulo [l,t)-(r,b), uma linha de w bytes por pixel */
void ttf_raster_fill(const struct ttf_raster* rs, int l, int t, int r, int b, uint8_t* out, int stride, int bpp) {
  const struct edge* e = (const struct edge*)rs->edges;
  int w = r - l, h = b - t, row, i;
  float* xs;
  int* dir;
  uint16_t* acc;
  if (w <= 0 || h <= 0 || !rs->n) return;
  xs = (float*)wzalloc(sizeof(float) * (size_t)rs->n);
  dir = (int*)wzalloc(sizeof(int) * (size_t)rs->n);
  acc = (uint16_t*)wzalloc(sizeof(uint16_t) * (size_t)w);
  if (!xs || !dir || !acc) {
    k_free(xs);
    k_free(dir);
    k_free(acc);
    return;
  }
  for (row = 0; row < h; row++) {
    int sub;
    memset(acc, 0, sizeof(uint16_t) * (size_t)w);
    for (sub = 0; sub < SS; sub++) {
      float yc = (float)(t + row) + ((float)sub + 0.5f) / SS;
      int nx = 0, wind = 0, j;
      for (i = 0; i < rs->n; i++) {
        float y0 = e[i].y0, y1 = e[i].y1, lo = y0 < y1 ? y0 : y1, hi = y0 < y1 ? y1 : y0;
        if (yc < lo || yc >= hi) continue;
        xs[nx] = e[i].x0 + (e[i].x1 - e[i].x0) * (yc - y0) / (y1 - y0);
        dir[nx] = y1 > y0 ? 1 : -1;
        nx++;
      }
      for (i = 1; i < nx; i++) { /* insercao: poucos cruzamentos */
        float v = xs[i];
        int d = dir[i];
        j = i;
        while (j > 0 && xs[j - 1] > v) {
          xs[j] = xs[j - 1];
          dir[j] = dir[j - 1];
          j--;
        }
        xs[j] = v;
        dir[j] = d;
      }
      for (i = 0; i + 1 < nx; i++) {
        wind += dir[i];
        if (!wind) continue;
        { /* amostras horizontais com centro dentro de [xs[i], xs[i+1]) */
          float a = (xs[i] - (float)l) * SS - 0.5f, z = (xs[i + 1] - (float)l) * SS - 0.5f;
          int c0 = ifloor(a) + 1, c1 = ifloor(z) + 1, k;
          if (c0 < 0) c0 = 0;
          if (c1 > w * SS) c1 = w * SS;
          for (k = c0; k < c1; k++) acc[k / SS]++;
        }
      }
    }
    for (i = 0; i < w; i++) {
      int v = acc[i] * 255 / (SS * SS), k;
      uint8_t* px = out + (size_t)row * (size_t)stride + (size_t)i * (size_t)bpp;
      if (v > 255) v = 255;
      for (k = 0; k < bpp; k++) px[k] = (uint8_t)v;
    }
  }
  k_free(xs);
  k_free(dir);
  k_free(acc);
}
void ttf_raster_end(struct ttf_raster* rs) {
  k_free(rs->edges);
  rs->edges = 0;
  rs->n = rs->cap = 0;
}
