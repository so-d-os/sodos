/*
 * oglu.c - glu32.dll sobre o TinyGL (ver ogl.c): camera e projecao,
 * gluProject/UnProject, mipmaps (o TinyGL so tem um nivel), gluScaleImage e
 * quadricas (esfera, cilindro, disco).
 */
#include <so.h>
#include <string.h>
#include <math.h>
#include "wine_int.h"
#include "zgl.h"

#define PI 3.14159265358979323846
#define W_GLU_FILL 100012
#define W_GLU_LINE 100011
#define W_GLU_POINT 100010
#define W_GLU_INSIDE 100021
#define W_GLU_OUTSIDE 100020

void ogl_tex_image(int w, int h, unsigned fmt, unsigned type, const void* px); /* ogl.c */
void glOrtho(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f); /* glcompat.c */

static WINAPI void gluPerspective(double fovy, double aspect, double zn, double zf) {
  double y = zn * tan(fovy * PI / 360.0), x = y * aspect;
  glFrustum(-x, x, -y, y, zn, zf);
}
static WINAPI void gluOrtho2D(double l, double r, double b, double t) { glOrtho(l, r, b, t, -1, 1); }

static void norm3(double* v) {
  double n = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (n > 0) { v[0] /= n; v[1] /= n; v[2] /= n; }
}
static WINAPI void gluLookAt(double ex, double ey, double ez, double cx, double cy, double cz, double ux, double uy,
                             double uz) {
  double f[3], s[3], u[3];
  float m[16];
  f[0] = cx - ex; f[1] = cy - ey; f[2] = cz - ez;
  norm3(f);
  s[0] = f[1] * uz - f[2] * uy; s[1] = f[2] * ux - f[0] * uz; s[2] = f[0] * uy - f[1] * ux;
  norm3(s);
  u[0] = s[1] * f[2] - s[2] * f[1]; u[1] = s[2] * f[0] - s[0] * f[2]; u[2] = s[0] * f[1] - s[1] * f[0];
  m[0] = (float)s[0]; m[4] = (float)s[1]; m[8] = (float)s[2]; m[12] = 0;
  m[1] = (float)u[0]; m[5] = (float)u[1]; m[9] = (float)u[2]; m[13] = 0;
  m[2] = (float)-f[0]; m[6] = (float)-f[1]; m[10] = (float)-f[2]; m[14] = 0;
  m[3] = 0; m[7] = 0; m[11] = 0; m[15] = 1;
  glMultMatrixf(m);
  glTranslatef((float)-ex, (float)-ey, (float)-ez);
}

static WINAPI void gluPickMatrix(double x, double y, double w, double h, int* vp) {
  if (w <= 0 || h <= 0 || !vp) return;
  glTranslatef((float)((vp[2] - 2 * (x - vp[0])) / w), (float)((vp[3] - 2 * (y - vp[1])) / h), 0);
  glScalef((float)(vp[2] / w), (float)(vp[3] / h), 1);
}

/* matrizes em coluna (como o GL) */
static void mul4(const double* m, const double* in, double* out) {
  int i;
  for (i = 0; i < 4; i++) out[i] = m[i] * in[0] + m[4 + i] * in[1] + m[8 + i] * in[2] + m[12 + i] * in[3];
}
static int inv4(const double* m, double* inv) {
  double t[16], det;
  int i;
  t[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
  t[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
  t[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
  t[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
  t[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
  t[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
  t[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
  t[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
  t[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
  t[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
  t[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
  t[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
  t[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
  t[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
  t[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
  t[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
  det = m[0] * t[0] + m[1] * t[4] + m[2] * t[8] + m[3] * t[12];
  if (det == 0) return 0;
  for (i = 0; i < 16; i++) inv[i] = t[i] / det;
  return 1;
}
static void mulm(const double* a, const double* b, double* r) { /* r = a * b */
  int i, j;
  for (i = 0; i < 4; i++)
    for (j = 0; j < 4; j++)
      r[j * 4 + i] = a[i] * b[j * 4] + a[4 + i] * b[j * 4 + 1] + a[8 + i] * b[j * 4 + 2] + a[12 + i] * b[j * 4 + 3];
}

static WINAPI int gluProject(double ox, double oy, double oz, const double* model, const double* proj,
                             const int* vp, double* wx, double* wy, double* wz) {
  double in[4] = {ox, oy, oz, 1}, t[4], o[4];
  mul4(model, in, t);
  mul4(proj, t, o);
  if (o[3] == 0) return 0;
  o[0] /= o[3]; o[1] /= o[3]; o[2] /= o[3];
  *wx = vp[0] + (1 + o[0]) * vp[2] / 2;
  *wy = vp[1] + (1 + o[1]) * vp[3] / 2;
  *wz = (1 + o[2]) / 2;
  return 1;
}
static WINAPI int gluUnProject(double wx, double wy, double wz, const double* model, const double* proj,
                               const int* vp, double* ox, double* oy, double* oz) {
  double m[16], inv[16], in[4], o[4];
  mulm(proj, model, m);
  if (!inv4(m, inv)) return 0;
  in[0] = (wx - vp[0]) * 2 / vp[2] - 1;
  in[1] = (wy - vp[1]) * 2 / vp[3] - 1;
  in[2] = 2 * wz - 1;
  in[3] = 1;
  mul4(inv, in, o);
  if (o[3] == 0) return 0;
  *ox = o[0] / o[3]; *oy = o[1] / o[3]; *oz = o[2] / o[3];
  return 1;
}

static WINAPI int gluBuild2DMipmaps(unsigned target, int comp, int w, int h, unsigned fmt, unsigned type,
                                    const void* px) {
  (void)target; (void)comp;
  ogl_tex_image(w, h, fmt, type, px);
  return 0;
}
static WINAPI int gluBuild1DMipmaps(unsigned target, int comp, int w, unsigned fmt, unsigned type, const void* px) {
  (void)target; (void)comp; (void)w; (void)fmt; (void)type; (void)px;
  return 0;
}

/* gluScaleImage: so 8 bits por componente, vizinho mais proximo */
static WINAPI int gluScaleImage(unsigned fmt, int wi, int hi, unsigned ti, const void* in, int wo, int ho,
                                unsigned to, void* out) {
  int comp = fmt == 0x1908 || fmt == 0x80E1 ? 4 : fmt == 0x1907 || fmt == 0x80E0 ? 3 : fmt == 0x190A ? 2 : 1;
  int x, y;
  if (ti != 0x1401 || to != 0x1401 || !in || !out || wi <= 0 || hi <= 0) return 100900; /* GLU_INVALID_ENUM */
  for (y = 0; y < ho; y++)
    for (x = 0; x < wo; x++)
      memcpy((uint8_t*)out + ((size_t)y * wo + x) * comp,
             (const uint8_t*)in + ((size_t)(y * hi / ho) * wi + (x * wi / wo)) * comp, comp);
  return 0;
}

static WINAPI const uint8_t* gluErrorString(unsigned e) {
  (void)e;
  return (const uint8_t*)"erro do OpenGL";
}
static WINAPI const uint8_t* gluGetString(unsigned name) {
  return (const uint8_t*)(name == 100800 ? "1.3" : "");
}

/* ---------- quadricas ---------- */
struct quad { unsigned style, normals, orient; int tex; };

static WINAPI void* gluNewQuadric(void) {
  struct quad* q = (struct quad*)k_malloc(sizeof(struct quad));
  if (q) { q->style = W_GLU_FILL; q->normals = 100000; q->orient = W_GLU_OUTSIDE; q->tex = 0; }
  return q;
}
static WINAPI void gluDeleteQuadric(struct quad* q) { k_free(q); }
static WINAPI void gluQuadricDrawStyle(struct quad* q, unsigned s) { if (q) q->style = s; }
static WINAPI void gluQuadricNormals(struct quad* q, unsigned n) { if (q) q->normals = n; }
static WINAPI void gluQuadricTexture(struct quad* q, uint8_t on) { if (q) q->tex = on; }
static WINAPI void gluQuadricOrientation(struct quad* q, unsigned o) { if (q) q->orient = o; }
static WINAPI void gluQuadricCallback(struct quad* q, unsigned w, void* f) { (void)q; (void)w; (void)f; }

static int qmode(struct quad* q, int fill) {
  if (q->style == W_GLU_LINE) return GL_LINE_LOOP;
  if (q->style == W_GLU_POINT) return GL_POINTS;
  return fill;
}

static WINAPI void gluSphere(struct quad* q, double r, int slices, int stacks) {
  int i, j, k;
  float sg;
  if (!q || slices < 3 || stacks < 2) return;
  sg = q->orient == W_GLU_INSIDE ? -1.0f : 1.0f;
  for (i = 0; i < stacks; i++) {
    double t0 = PI * i / stacks, t1 = PI * (i + 1) / stacks;
    glBegin(qmode(q, GL_QUAD_STRIP));
    for (j = 0; j <= slices; j++) {
      double p = 2 * PI * j / slices;
      double x0 = sin(t0) * sin(p), y0 = sin(t0) * cos(p), z0 = cos(t0);
      double x1 = sin(t1) * sin(p), y1 = sin(t1) * cos(p), z1 = cos(t1);
      for (k = 0; k < 2; k++) {
        int lo = (k == 0) != (q->orient == W_GLU_INSIDE);
        double xx = lo ? x1 : x0, yy = lo ? y1 : y0, zz = lo ? z1 : z0;
        if (q->tex) glTexCoord2f((float)j / slices, 1.0f - (float)(lo ? i + 1 : i) / stacks);
        glNormal3f(sg * (float)xx, sg * (float)yy, sg * (float)zz);
        glVertex3f((float)(r * xx), (float)(r * yy), (float)(r * zz));
      }
    }
    glEnd();
  }
}

static WINAPI void gluCylinder(struct quad* q, double base, double top, double h, int slices, int stacks) {
  int i, j;
  float sg;
  double nz;
  if (!q || slices < 3 || stacks < 1 || h == 0) return;
  sg = q->orient == W_GLU_INSIDE ? -1.0f : 1.0f;
  nz = (base - top) / h;
  for (i = 0; i < stacks; i++) {
    double z0 = h * i / stacks, z1 = h * (i + 1) / stacks;
    double r0 = base + (top - base) * i / stacks, r1 = base + (top - base) * (i + 1) / stacks;
    glBegin(qmode(q, GL_QUAD_STRIP));
    for (j = 0; j <= slices; j++) {
      double p = 2 * PI * j / slices, s = sin(p), c = cos(p);
      glNormal3f(sg * (float)s, sg * (float)c, sg * (float)nz);
      if (q->tex) glTexCoord2f((float)j / slices, (float)i / stacks);
      glVertex3f((float)(r0 * s), (float)(r0 * c), (float)z0);
      if (q->tex) glTexCoord2f((float)j / slices, (float)(i + 1) / stacks);
      glVertex3f((float)(r1 * s), (float)(r1 * c), (float)z1);
    }
    glEnd();
  }
}

static WINAPI void gluDisk(struct quad* q, double inner, double outer, int slices, int loops) {
  int i, j, k;
  if (!q || slices < 3 || loops < 1) return;
  glNormal3f(0, 0, q->orient == W_GLU_INSIDE ? -1.0f : 1.0f);
  for (i = 0; i < loops; i++) {
    double r0 = inner + (outer - inner) * i / loops, r1 = inner + (outer - inner) * (i + 1) / loops;
    glBegin(qmode(q, GL_QUAD_STRIP));
    for (j = 0; j <= slices; j++) {
      double p = 2 * PI * j / slices, s = sin(p), c = cos(p);
      for (k = 0; k < 2; k++) {
        double rr = ((k == 0) != (q->orient == W_GLU_INSIDE)) ? r1 : r0;
        if (q->tex) glTexCoord2f((float)(0.5 + s * rr / outer / 2), (float)(0.5 + c * rr / outer / 2));
        glVertex3f((float)(rr * s), (float)(rr * c), 0);
      }
    }
    glEnd();
  }
}
static WINAPI void gluPartialDisk(struct quad* q, double inner, double outer, int slices, int loops, double start,
                                  double sweep) {
  (void)start; (void)sweep;
  gluDisk(q, inner, outer, slices, loops);
}

#define S(n) {#n, (void*)n}
const struct wine_sym oglu_syms[] = {
    S(gluPerspective), S(gluOrtho2D), S(gluLookAt), S(gluPickMatrix), S(gluProject), S(gluUnProject),
    S(gluBuild2DMipmaps), S(gluBuild1DMipmaps), S(gluScaleImage), S(gluErrorString), S(gluGetString),
    S(gluNewQuadric), S(gluDeleteQuadric), S(gluQuadricDrawStyle), S(gluQuadricNormals), S(gluQuadricTexture),
    S(gluQuadricOrientation), S(gluQuadricCallback), S(gluSphere), S(gluCylinder), S(gluDisk), S(gluPartialDisk),
    {0, 0}};
