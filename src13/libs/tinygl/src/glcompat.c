/* glcompat.c - funcoes do OpenGL 1.1 que o TinyGL nao tem, para os jogos
 * ligarem sem mudar o fonte. As que nao fazem sentido no desenho por
 * software (nevoa, largura de linha, teste de alfa) sao aceitas e ignoradas. */
#include "../include/GL/gl.h"

void glOrtho(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f) {
  GLfloat m[16];
  int i;
  for (i = 0; i < 16; i++) m[i] = 0;
  m[0] = (GLfloat)(2.0 / (r - l));
  m[5] = (GLfloat)(2.0 / (t - b));
  m[10] = (GLfloat)(-2.0 / (f - n));
  m[12] = (GLfloat)(-(r + l) / (r - l));
  m[13] = (GLfloat)(-(t + b) / (t - b));
  m[14] = (GLfloat)(-(f + n) / (f - n));
  m[15] = 1;
  glMultMatrixf(m);
}

void glDepthFunc(GLenum func) { (void)func; }
void glLineWidth(GLfloat w) { (void)w; }
void glAlphaFunc(GLenum func, GLfloat ref) { (void)func; (void)ref; }
void glTexEnvf(GLenum target, GLenum pname, GLfloat param) { glTexEnvi(target, pname, (GLint)param); }
void glTexParameterf(GLenum target, GLenum pname, GLfloat param) { glTexParameteri(target, pname, (GLint)param); }
void glFogi(GLenum pname, GLint param) { (void)pname; (void)param; }
void glFogf(GLenum pname, GLfloat param) { (void)pname; (void)param; }
void glFogfv(GLenum pname, const GLfloat* params) { (void)pname; (void)params; }
void glScissor(GLint x, GLint y, GLsizei w, GLsizei h) { (void)x; (void)y; (void)w; (void)h; }

void glVertex2i(GLint x, GLint y) { glVertex2f((GLfloat)x, (GLfloat)y); }
void glVertex3i(GLint x, GLint y, GLint z) { glVertex3f((GLfloat)x, (GLfloat)y, (GLfloat)z); }
void glVertex2fv(GLfloat* v) { glVertex2f(v[0], v[1]); }
void glColor3ub(GLubyte r, GLubyte g, GLubyte b) { glColor3f(r / 255.0f, g / 255.0f, b / 255.0f); }
void glColor4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a) {
  glColor4f(r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f);
}
void glColor3d(GLdouble r, GLdouble g, GLdouble b) { glColor3f((GLfloat)r, (GLfloat)g, (GLfloat)b); }
void glTranslated(GLdouble x, GLdouble y, GLdouble z) { glTranslatef((GLfloat)x, (GLfloat)y, (GLfloat)z); }
void glRotated(GLdouble a, GLdouble x, GLdouble y, GLdouble z) {
  glRotatef((GLfloat)a, (GLfloat)x, (GLfloat)y, (GLfloat)z);
}
void glScaled(GLdouble x, GLdouble y, GLdouble z) { glScalef((GLfloat)x, (GLfloat)y, (GLfloat)z); }
void glRecti(GLint x1, GLint y1, GLint x2, GLint y2) {
  glRectf((GLfloat)x1, (GLfloat)y1, (GLfloat)x2, (GLfloat)y2);
}
void glClearDepthf(GLfloat d) { glClearDepth(d); }
void glRasterPos2i(GLint x, GLint y) { glRasterPos2f((GLfloat)x, (GLfloat)y); }
void glRasterPos3i(GLint x, GLint y, GLint z) { glRasterPos3f((GLfloat)x, (GLfloat)y, (GLfloat)z); }
