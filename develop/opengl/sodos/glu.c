/* glu.c - GLU basica para o TinyGL no SODOS. */
#include <GL/glu.h>
#include <math.h>
#include <stdlib.h>

#define PI 3.14159265358979323846

void gluPerspective(GLdouble fovy, GLdouble aspect, GLdouble znear, GLdouble zfar) {
  GLdouble y = znear * tan(fovy * PI / 360.0);
  GLdouble x = y * aspect;
  glFrustum(-x, x, -y, y, znear, zfar);
}

void gluOrtho2D(GLdouble l, GLdouble r, GLdouble b, GLdouble t) { glOrtho(l, r, b, t, -1, 1); }

static void norm3(GLdouble* v) {
  GLdouble n = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (n > 0) { v[0] /= n; v[1] /= n; v[2] /= n; }
}

void gluLookAt(GLdouble ex, GLdouble ey, GLdouble ez, GLdouble cx, GLdouble cy, GLdouble cz,
               GLdouble ux, GLdouble uy, GLdouble uz) {
  GLdouble f[3], s[3], u[3];
  GLfloat m[16];
  f[0] = cx - ex; f[1] = cy - ey; f[2] = cz - ez;
  norm3(f);
  /* s = f x up */
  s[0] = f[1] * uz - f[2] * uy;
  s[1] = f[2] * ux - f[0] * uz;
  s[2] = f[0] * uy - f[1] * ux;
  norm3(s);
  /* u = s x f */
  u[0] = s[1] * f[2] - s[2] * f[1];
  u[1] = s[2] * f[0] - s[0] * f[2];
  u[2] = s[0] * f[1] - s[1] * f[0];
  m[0] = (GLfloat)s[0]; m[4] = (GLfloat)s[1]; m[8] = (GLfloat)s[2];  m[12] = 0;
  m[1] = (GLfloat)u[0]; m[5] = (GLfloat)u[1]; m[9] = (GLfloat)u[2];  m[13] = 0;
  m[2] = (GLfloat)-f[0]; m[6] = (GLfloat)-f[1]; m[10] = (GLfloat)-f[2]; m[14] = 0;
  m[3] = 0; m[7] = 0; m[11] = 0; m[15] = 1;
  glMultMatrixf(m);
  glTranslatef((GLfloat)-ex, (GLfloat)-ey, (GLfloat)-ez);
}

/* O TinyGL so tem um nivel e reescala a textura sozinho. */
int gluBuild2DMipmaps(GLenum target, GLint components, GLint w, GLint h, GLenum format,
                      GLenum type, const void* data) {
  glTexImage2D(target, 0, components, w, h, 0, format, type, (void*)data);
  return 0;
}

const GLubyte* gluErrorString(GLenum err) {
  (void)err;
  return (const GLubyte*)"erro do OpenGL";
}

struct GLUquadric {
  GLenum style, normals, orient;
  GLboolean tex;
};

GLUquadric* gluNewQuadric(void) {
  GLUquadric* q = (GLUquadric*)calloc(1, sizeof(GLUquadric));
  if (q) { q->style = GLU_FILL; q->normals = GLU_SMOOTH; q->orient = GLU_OUTSIDE; }
  return q;
}
void gluDeleteQuadric(GLUquadric* q) { free(q); }
void gluQuadricDrawStyle(GLUquadric* q, GLenum s) { q->style = s; }
void gluQuadricNormals(GLUquadric* q, GLenum n) { q->normals = n; }
void gluQuadricTexture(GLUquadric* q, GLboolean on) { q->tex = on; }
void gluQuadricOrientation(GLUquadric* q, GLenum o) { q->orient = o; }

static GLenum qmode(GLUquadric* q, GLenum fill) {
  if (q->style == GLU_LINE) return GL_LINE_LOOP;
  if (q->style == GLU_POINT) return GL_POINTS;
  return fill;
}

void gluSphere(GLUquadric* q, GLdouble r, GLint slices, GLint stacks) {
  int i, j;
  GLfloat sg = q->orient == GLU_INSIDE ? -1.0f : 1.0f;
  for (i = 0; i < stacks; i++) {
    double t0 = PI * i / stacks, t1 = PI * (i + 1) / stacks;
    glBegin(qmode(q, GL_QUAD_STRIP));
    for (j = 0; j <= slices; j++) {
      double p = 2 * PI * j / slices;
      double x0 = sin(t0) * sin(p), y0 = sin(t0) * cos(p), z0 = cos(t0);
      double x1 = sin(t1) * sin(p), y1 = sin(t1) * cos(p), z1 = cos(t1);
      /* anel de baixo primeiro: sentido anti-horario visto de fora
       * (com GL_INSIDE, o contrario) */
      int k;
      for (k = 0; k < 2; k++) {
        int lo = (k == 0) != (q->orient == GLU_INSIDE);
        double xx = lo ? x1 : x0, yy = lo ? y1 : y0, zz = lo ? z1 : z0;
        if (q->tex) glTexCoord2f((GLfloat)j / slices, 1.0f - (GLfloat)(lo ? i + 1 : i) / stacks);
        glNormal3f(sg * (GLfloat)xx, sg * (GLfloat)yy, sg * (GLfloat)zz);
        glVertex3f((GLfloat)(r * xx), (GLfloat)(r * yy), (GLfloat)(r * zz));
      }
    }
    glEnd();
  }
}

void gluCylinder(GLUquadric* q, GLdouble base, GLdouble top, GLdouble h, GLint slices, GLint stacks) {
  int i, j;
  GLfloat sg = q->orient == GLU_INSIDE ? -1.0f : 1.0f;
  double nz = (base - top) / h;
  for (i = 0; i < stacks; i++) {
    double z0 = h * i / stacks, z1 = h * (i + 1) / stacks;
    double r0 = base + (top - base) * i / stacks, r1 = base + (top - base) * (i + 1) / stacks;
    glBegin(qmode(q, GL_QUAD_STRIP));
    for (j = 0; j <= slices; j++) {
      double p = 2 * PI * j / slices, s = sin(p), c = cos(p);
      glNormal3f(sg * (GLfloat)s, sg * (GLfloat)c, sg * (GLfloat)nz);
      if (q->tex) glTexCoord2f((GLfloat)j / slices, (GLfloat)i / stacks);
      glVertex3f((GLfloat)(r0 * s), (GLfloat)(r0 * c), (GLfloat)z0);
      if (q->tex) glTexCoord2f((GLfloat)j / slices, (GLfloat)(i + 1) / stacks);
      glVertex3f((GLfloat)(r1 * s), (GLfloat)(r1 * c), (GLfloat)z1);
    }
    glEnd();
  }
}

void gluDisk(GLUquadric* q, GLdouble inner, GLdouble outer, GLint slices, GLint loops) {
  int i, j;
  glNormal3f(0, 0, q->orient == GLU_INSIDE ? -1.0f : 1.0f);
  for (i = 0; i < loops; i++) {
    double r0 = inner + (outer - inner) * i / loops, r1 = inner + (outer - inner) * (i + 1) / loops;
    glBegin(qmode(q, GL_QUAD_STRIP));
    for (j = 0; j <= slices; j++) {
      double p = 2 * PI * j / slices, s = sin(p), c = cos(p);
      int k;
      for (k = 0; k < 2; k++) {
        double rr = ((k == 0) != (q->orient == GLU_INSIDE)) ? r1 : r0;
        if (q->tex) glTexCoord2f((GLfloat)(0.5 + s * rr / outer / 2), (GLfloat)(0.5 + c * rr / outer / 2));
        glVertex3f((GLfloat)(rr * s), (GLfloat)(rr * c), 0);
      }
    }
    glEnd();
  }
}
