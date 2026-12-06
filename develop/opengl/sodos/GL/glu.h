/* GL/glu.h do SODOS: o basico da GLU (camera, projecao, quadricas, mipmaps). */
#ifndef SODOS_GLU_H
#define SODOS_GLU_H

#include <GL/gl.h>

#ifdef __cplusplus
extern "C" {
#endif

void gluPerspective(GLdouble fovy, GLdouble aspect, GLdouble znear, GLdouble zfar);
void gluLookAt(GLdouble ex, GLdouble ey, GLdouble ez, GLdouble cx, GLdouble cy, GLdouble cz,
               GLdouble ux, GLdouble uy, GLdouble uz);
void gluOrtho2D(GLdouble l, GLdouble r, GLdouble b, GLdouble t);
int gluBuild2DMipmaps(GLenum target, GLint components, GLint w, GLint h, GLenum format,
                      GLenum type, const void* data);
const GLubyte* gluErrorString(GLenum err);

#define GLU_FILL   100012
#define GLU_LINE   100011
#define GLU_POINT  100010
#define GLU_SMOOTH 100000
#define GLU_FLAT   100001
#define GLU_NONE   100002
#define GLU_OUTSIDE 100020
#define GLU_INSIDE  100021

typedef struct GLUquadric GLUquadric;
typedef GLUquadric GLUquadricObj;
GLUquadric* gluNewQuadric(void);
void gluDeleteQuadric(GLUquadric* q);
void gluQuadricDrawStyle(GLUquadric* q, GLenum style);
void gluQuadricNormals(GLUquadric* q, GLenum normals);
void gluQuadricTexture(GLUquadric* q, GLboolean on);
void gluQuadricOrientation(GLUquadric* q, GLenum orient);
void gluSphere(GLUquadric* q, GLdouble r, GLint slices, GLint stacks);
void gluCylinder(GLUquadric* q, GLdouble base, GLdouble top, GLdouble h, GLint slices, GLint stacks);
void gluDisk(GLUquadric* q, GLdouble inner, GLdouble outer, GLint slices, GLint loops);

#ifdef __cplusplus
}
#endif
#endif
