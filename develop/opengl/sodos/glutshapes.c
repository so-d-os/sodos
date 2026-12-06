/* glutshapes.c - solidos do GLUT (cubo, esfera, toro, cone). */
#include <GL/glut.h>
#include <math.h>

#define PI 3.14159265358979323846

static void cube(GLdouble size, GLenum mode) {
  static const GLfloat n[6][3] = {{-1, 0, 0}, {0, 1, 0}, {1, 0, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
  static const int f[6][4] = {{0, 1, 2, 3}, {3, 2, 6, 7}, {7, 6, 5, 4}, {4, 5, 1, 0}, {5, 6, 2, 1}, {7, 4, 0, 3}};
  GLfloat v[8][3];
  GLfloat s = (GLfloat)(size / 2);
  int i;
  v[0][0] = v[1][0] = v[2][0] = v[3][0] = -s;
  v[4][0] = v[5][0] = v[6][0] = v[7][0] = s;
  v[0][1] = v[1][1] = v[4][1] = v[5][1] = -s;
  v[2][1] = v[3][1] = v[6][1] = v[7][1] = s;
  v[0][2] = v[3][2] = v[4][2] = v[7][2] = -s;
  v[1][2] = v[2][2] = v[5][2] = v[6][2] = s;
  for (i = 5; i >= 0; i--) {
    glBegin(mode);
    glNormal3f(n[i][0], n[i][1], n[i][2]);
    glTexCoord2f(0, 0); glVertex3f(v[f[i][0]][0], v[f[i][0]][1], v[f[i][0]][2]);
    glTexCoord2f(1, 0); glVertex3f(v[f[i][1]][0], v[f[i][1]][1], v[f[i][1]][2]);
    glTexCoord2f(1, 1); glVertex3f(v[f[i][2]][0], v[f[i][2]][1], v[f[i][2]][2]);
    glTexCoord2f(0, 1); glVertex3f(v[f[i][3]][0], v[f[i][3]][1], v[f[i][3]][2]);
    glEnd();
  }
}

void glutSolidCube(GLdouble size) { cube(size, GL_QUADS); }
void glutWireCube(GLdouble size) { cube(size, GL_LINE_LOOP); }

static void sphere(GLdouble r, GLint slices, GLint stacks, GLenum style) {
  GLUquadric* q = gluNewQuadric();
  if (!q) return;
  gluQuadricDrawStyle(q, style);
  gluSphere(q, r, slices, stacks);
  gluDeleteQuadric(q);
}
void glutSolidSphere(GLdouble r, GLint slices, GLint stacks) { sphere(r, slices, stacks, GLU_FILL); }
void glutWireSphere(GLdouble r, GLint slices, GLint stacks) { sphere(r, slices, stacks, GLU_LINE); }

static void torus(GLdouble ri, GLdouble ro, GLint sides, GLint rings, GLenum mode) {
  int i, j;
  for (i = 0; i < rings; i++) {
    double a0 = 2 * PI * i / rings, a1 = 2 * PI * (i + 1) / rings;
    glBegin(mode);
    for (j = 0; j <= sides; j++) {
      double b = 2 * PI * j / sides, cb = cos(b), sb = sin(b);
      double c0 = cos(a0), s0 = sin(a0), c1 = cos(a1), s1 = sin(a1);
      glNormal3f((GLfloat)(c1 * cb), (GLfloat)(s1 * cb), (GLfloat)sb);
      glVertex3f((GLfloat)(c1 * (ro + ri * cb)), (GLfloat)(s1 * (ro + ri * cb)), (GLfloat)(ri * sb));
      glNormal3f((GLfloat)(c0 * cb), (GLfloat)(s0 * cb), (GLfloat)sb);
      glVertex3f((GLfloat)(c0 * (ro + ri * cb)), (GLfloat)(s0 * (ro + ri * cb)), (GLfloat)(ri * sb));
    }
    glEnd();
  }
}
void glutSolidTorus(GLdouble ri, GLdouble ro, GLint sides, GLint rings) { torus(ri, ro, sides, rings, GL_QUAD_STRIP); }
void glutWireTorus(GLdouble ri, GLdouble ro, GLint sides, GLint rings) { torus(ri, ro, sides, rings, GL_LINE_LOOP); }

static void cone(GLdouble base, GLdouble h, GLint slices, GLint stacks, GLenum style) {
  GLUquadric* q = gluNewQuadric();
  if (!q) return;
  gluQuadricDrawStyle(q, style);
  gluCylinder(q, base, 0, h, slices, stacks);
  gluQuadricOrientation(q, GLU_INSIDE);
  gluDisk(q, 0, base, slices, 1);
  gluDeleteQuadric(q);
}
void glutSolidCone(GLdouble base, GLdouble h, GLint slices, GLint stacks) { cone(base, h, slices, stacks, GLU_FILL); }
void glutWireCone(GLdouble base, GLdouble h, GLint slices, GLint stacks) { cone(base, h, slices, stacks, GLU_LINE); }
