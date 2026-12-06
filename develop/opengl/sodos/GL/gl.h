/* GL/gl.h do SODOS: o OpenGL 1.1 do TinyGL (tinygl.h, sem mudancas) mais
 * as funcoes que ele nao tem e que os jogos costumam chamar (glcompat.c).
 * Desenho por software; a janela vem do GL/glut.h. */
#ifndef SODOS_GL_H
#define SODOS_GL_H

#include "tinygl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* constantes que faltam no TinyGL */
#ifndef GL_NEVER
#define GL_NEVER    0x0200
#define GL_LESS     0x0201
#define GL_EQUAL    0x0202
#define GL_LEQUAL   0x0203
#define GL_GREATER  0x0204
#define GL_NOTEQUAL 0x0205
#define GL_GEQUAL   0x0206
#define GL_ALWAYS   0x0207
#endif
#ifndef GL_ALPHA_TEST
#define GL_ALPHA_TEST 0x0BC0
#endif
#ifndef GL_FOG
#define GL_FOG 0x0B60
#endif
#ifndef GL_FOG_MODE
#define GL_FOG_MODE    0x0B65
#define GL_FOG_DENSITY 0x0B62
#define GL_FOG_START   0x0B63
#define GL_FOG_END     0x0B64
#define GL_FOG_COLOR   0x0B66
#define GL_EXP         0x0800
#define GL_EXP2        0x0801
#endif
#ifndef GL_SCISSOR_TEST
#define GL_SCISSOR_TEST 0x0C11
#endif
#ifndef GL_LINE_SMOOTH
#define GL_LINE_SMOOTH 0x0B20
#endif
#ifndef GL_POINT_SMOOTH
#define GL_POINT_SMOOTH 0x0B10
#endif
#ifndef GL_TEXTURE_ENV
#define GL_TEXTURE_ENV      0x2300
#define GL_TEXTURE_ENV_MODE 0x2200
#endif
#ifndef GL_MODULATE
#define GL_MODULATE 0x2100
#endif
#ifndef GL_REPLACE
#define GL_REPLACE 0x1E01
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_LINEAR_MIPMAP_LINEAR
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#endif

/* glcompat.c */
void glOrtho(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f);
void glDepthFunc(GLenum func);          /* so GL_LESS/LEQUAL de verdade */
void glLineWidth(GLfloat w);            /* ignorado */
void glAlphaFunc(GLenum func, GLfloat ref); /* ignorado */
void glTexEnvf(GLenum target, GLenum pname, GLfloat param);
void glTexParameterf(GLenum target, GLenum pname, GLfloat param);
void glFogi(GLenum pname, GLint param);  /* nevoa ignorada */
void glFogf(GLenum pname, GLfloat param);
void glFogfv(GLenum pname, const GLfloat* params);
void glScissor(GLint x, GLint y, GLsizei w, GLsizei h); /* ignorado */
void glVertex2i(GLint x, GLint y);
void glVertex3i(GLint x, GLint y, GLint z);
void glColor3ub(GLubyte r, GLubyte g, GLubyte b);
void glColor4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a);
void glTranslated(GLdouble x, GLdouble y, GLdouble z);
void glRotated(GLdouble a, GLdouble x, GLdouble y, GLdouble z);
void glScaled(GLdouble x, GLdouble y, GLdouble z);
void glRecti(GLint x1, GLint y1, GLint x2, GLint y2);
void glClearDepthf(GLfloat d);
void glRasterPos2i(GLint x, GLint y);
void glRasterPos3i(GLint x, GLint y, GLint z);

#ifdef __cplusplus
}
#endif
#endif
