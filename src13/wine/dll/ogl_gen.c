/* ogl_gen.c - GERADO por scripts/genogl.py: nao edite. */
#include "wine_int.h"
void ogl_falta(const char* nome); /* ogl.c: avisa uma vez */
void ogl_ctx_needed(void);
static WINAPI void w_glAccum(unsigned int a0, float a1) { ogl_falta("glAccum"); (void)a0; (void)a1; }
extern unsigned char glAreTexturesResident(int, unsigned int*, unsigned char*);
static WINAPI unsigned char w_glAreTexturesResident(int a0, unsigned int* a1, unsigned char* a2) { return (unsigned char)glAreTexturesResident((int)a0, (unsigned int*)a1, (unsigned char*)a2); }
extern void glBegin(int);
static WINAPI void w_glBegin(unsigned int a0) { glBegin((int)a0); }
static WINAPI void w_glBitmap(int a0, int a1, float a2, float a3, float a4, float a5, unsigned char* a6) { ogl_falta("glBitmap"); (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; }
extern void glCallList(unsigned int);
static WINAPI void w_glCallList(unsigned int a0) { glCallList((unsigned int)a0); }
extern void glCallLists(int, int, unsigned int*);
static WINAPI void w_glCallLists(int a0, unsigned int a1, void* a2) { glCallLists((int)a0, (int)a1, (unsigned int*)a2); }
static WINAPI void w_glClearAccum(float a0, float a1, float a2, float a3) { ogl_falta("glClearAccum"); (void)a0; (void)a1; (void)a2; (void)a3; }
extern void glClearDepth(double);
static WINAPI void w_glClearDepth(double a0) { glClearDepth((double)a0); }
static WINAPI void w_glClearIndex(float a0) { ogl_falta("glClearIndex"); (void)a0; }
extern void glColor3f(float, float, float);
static WINAPI void w_glColor3b(signed char a0, signed char a1, signed char a2) { glColor3f((float)a0 / 127.0f, (float)a1 / 127.0f, (float)a2 / 127.0f); }
static WINAPI void w_glColor3bv(signed char* a0) { glColor3f((float)a0[0] / 127.0f, (float)a0[1] / 127.0f, (float)a0[2] / 127.0f); }
extern void glColor3d(double, double, double);
static WINAPI void w_glColor3d(double a0, double a1, double a2) { glColor3d((double)a0, (double)a1, (double)a2); }
static WINAPI void w_glColor3dv(double* a0) { glColor3f((float)a0[0], (float)a0[1], (float)a0[2]); }
extern void glColor3f(float, float, float);
static WINAPI void w_glColor3f(float a0, float a1, float a2) { glColor3f((float)a0, (float)a1, (float)a2); }
extern void glColor3fv(float*);
static WINAPI void w_glColor3fv(float* a0) { glColor3fv((float*)a0); }
static WINAPI void w_glColor3i(int a0, int a1, int a2) { glColor3f((float)a0 / 2147483647.0f, (float)a1 / 2147483647.0f, (float)a2 / 2147483647.0f); }
static WINAPI void w_glColor3iv(int* a0) { glColor3f((float)a0[0] / 2147483647.0f, (float)a0[1] / 2147483647.0f, (float)a0[2] / 2147483647.0f); }
static WINAPI void w_glColor3s(short a0, short a1, short a2) { glColor3f((float)a0 / 32767.0f, (float)a1 / 32767.0f, (float)a2 / 32767.0f); }
static WINAPI void w_glColor3sv(short* a0) { glColor3f((float)a0[0] / 32767.0f, (float)a0[1] / 32767.0f, (float)a0[2] / 32767.0f); }
extern void glColor3ub(unsigned char, unsigned char, unsigned char);
static WINAPI void w_glColor3ub(unsigned char a0, unsigned char a1, unsigned char a2) { glColor3ub((unsigned char)a0, (unsigned char)a1, (unsigned char)a2); }
static WINAPI void w_glColor3ubv(unsigned char* a0) { glColor3f((float)a0[0] / 255.0f, (float)a0[1] / 255.0f, (float)a0[2] / 255.0f); }
static WINAPI void w_glColor3ui(unsigned int a0, unsigned int a1, unsigned int a2) { glColor3f((float)a0 / 4294967295.0f, (float)a1 / 4294967295.0f, (float)a2 / 4294967295.0f); }
static WINAPI void w_glColor3uiv(unsigned int* a0) { glColor3f((float)a0[0] / 4294967295.0f, (float)a0[1] / 4294967295.0f, (float)a0[2] / 4294967295.0f); }
static WINAPI void w_glColor3us(unsigned short a0, unsigned short a1, unsigned short a2) { glColor3f((float)a0 / 65535.0f, (float)a1 / 65535.0f, (float)a2 / 65535.0f); }
static WINAPI void w_glColor3usv(unsigned short* a0) { glColor3f((float)a0[0] / 65535.0f, (float)a0[1] / 65535.0f, (float)a0[2] / 65535.0f); }
extern void glColor4f(float, float, float, float);
static WINAPI void w_glColor4b(signed char a0, signed char a1, signed char a2, signed char a3) { glColor4f((float)a0 / 127.0f, (float)a1 / 127.0f, (float)a2 / 127.0f, (float)a3 / 127.0f); }
static WINAPI void w_glColor4bv(signed char* a0) { glColor4f((float)a0[0] / 127.0f, (float)a0[1] / 127.0f, (float)a0[2] / 127.0f, (float)a0[3] / 127.0f); }
static WINAPI void w_glColor4d(double a0, double a1, double a2, double a3) { glColor4f((float)a0, (float)a1, (float)a2, (float)a3); }
static WINAPI void w_glColor4dv(double* a0) { glColor4f((float)a0[0], (float)a0[1], (float)a0[2], (float)a0[3]); }
extern void glColor4f(float, float, float, float);
static WINAPI void w_glColor4f(float a0, float a1, float a2, float a3) { glColor4f((float)a0, (float)a1, (float)a2, (float)a3); }
extern void glColor4fv(float*);
static WINAPI void w_glColor4fv(float* a0) { glColor4fv((float*)a0); }
static WINAPI void w_glColor4i(int a0, int a1, int a2, int a3) { glColor4f((float)a0 / 2147483647.0f, (float)a1 / 2147483647.0f, (float)a2 / 2147483647.0f, (float)a3 / 2147483647.0f); }
static WINAPI void w_glColor4iv(int* a0) { glColor4f((float)a0[0] / 2147483647.0f, (float)a0[1] / 2147483647.0f, (float)a0[2] / 2147483647.0f, (float)a0[3] / 2147483647.0f); }
static WINAPI void w_glColor4s(short a0, short a1, short a2, short a3) { glColor4f((float)a0 / 32767.0f, (float)a1 / 32767.0f, (float)a2 / 32767.0f, (float)a3 / 32767.0f); }
static WINAPI void w_glColor4sv(short* a0) { glColor4f((float)a0[0] / 32767.0f, (float)a0[1] / 32767.0f, (float)a0[2] / 32767.0f, (float)a0[3] / 32767.0f); }
extern void glColor4ub(unsigned char, unsigned char, unsigned char, unsigned char);
static WINAPI void w_glColor4ub(unsigned char a0, unsigned char a1, unsigned char a2, unsigned char a3) { glColor4ub((unsigned char)a0, (unsigned char)a1, (unsigned char)a2, (unsigned char)a3); }
static WINAPI void w_glColor4ubv(unsigned char* a0) { glColor4f((float)a0[0] / 255.0f, (float)a0[1] / 255.0f, (float)a0[2] / 255.0f, (float)a0[3] / 255.0f); }
static WINAPI void w_glColor4ui(unsigned int a0, unsigned int a1, unsigned int a2, unsigned int a3) { glColor4f((float)a0 / 4294967295.0f, (float)a1 / 4294967295.0f, (float)a2 / 4294967295.0f, (float)a3 / 4294967295.0f); }
static WINAPI void w_glColor4uiv(unsigned int* a0) { glColor4f((float)a0[0] / 4294967295.0f, (float)a0[1] / 4294967295.0f, (float)a0[2] / 4294967295.0f, (float)a0[3] / 4294967295.0f); }
static WINAPI void w_glColor4us(unsigned short a0, unsigned short a1, unsigned short a2, unsigned short a3) { glColor4f((float)a0 / 65535.0f, (float)a1 / 65535.0f, (float)a2 / 65535.0f, (float)a3 / 65535.0f); }
static WINAPI void w_glColor4usv(unsigned short* a0) { glColor4f((float)a0[0] / 65535.0f, (float)a0[1] / 65535.0f, (float)a0[2] / 65535.0f, (float)a0[3] / 65535.0f); }
extern void glColorMaterial(int, int);
static WINAPI void w_glColorMaterial(unsigned int a0, unsigned int a1) { glColorMaterial((int)a0, (int)a1); }
static WINAPI void w_glCopyPixels(int a0, int a1, int a2, int a3, unsigned int a4) { ogl_falta("glCopyPixels"); (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; }
static WINAPI void w_glCopyTexImage1D(unsigned int a0, int a1, unsigned int a2, int a3, int a4, int a5, int a6) { ogl_falta("glCopyTexImage1D"); (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; }
static WINAPI void w_glCopyTexSubImage1D(unsigned int a0, int a1, int a2, int a3, int a4, int a5) { ogl_falta("glCopyTexSubImage1D"); (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; }
extern void glCullFace(int);
static WINAPI void w_glCullFace(unsigned int a0) { glCullFace((int)a0); }
extern void glDeleteLists(unsigned int, unsigned int);
static WINAPI void w_glDeleteLists(unsigned int a0, int a1) { glDeleteLists((unsigned int)a0, (unsigned int)a1); }
extern void glEdgeFlag(int);
static WINAPI void w_glEdgeFlag(unsigned char a0) { glEdgeFlag((int)a0); }
static WINAPI void w_glEdgeFlagPointer(int a0, void* a1) { ogl_falta("glEdgeFlagPointer"); (void)a0; (void)a1; }
static WINAPI void w_glEdgeFlagv(unsigned char* a0) { ogl_falta("glEdgeFlagv"); (void)a0; }
extern void glEnd(void);
static WINAPI void w_glEnd(void) { glEnd(); }
extern void glEndList(void);
static WINAPI void w_glEndList(void) { glEndList(); }
static WINAPI void w_glEvalCoord1d(double a0) { ogl_falta("glEvalCoord1d"); (void)a0; }
static WINAPI void w_glEvalCoord1dv(double* a0) { ogl_falta("glEvalCoord1dv"); (void)a0; }
static WINAPI void w_glEvalCoord1f(float a0) { ogl_falta("glEvalCoord1f"); (void)a0; }
static WINAPI void w_glEvalCoord1fv(float* a0) { ogl_falta("glEvalCoord1fv"); (void)a0; }
static WINAPI void w_glEvalCoord2d(double a0, double a1) { ogl_falta("glEvalCoord2d"); (void)a0; (void)a1; }
static WINAPI void w_glEvalCoord2dv(double* a0) { ogl_falta("glEvalCoord2dv"); (void)a0; }
static WINAPI void w_glEvalCoord2f(float a0, float a1) { ogl_falta("glEvalCoord2f"); (void)a0; (void)a1; }
static WINAPI void w_glEvalCoord2fv(float* a0) { ogl_falta("glEvalCoord2fv"); (void)a0; }
static WINAPI void w_glEvalMesh1(unsigned int a0, int a1, int a2) { ogl_falta("glEvalMesh1"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glEvalMesh2(unsigned int a0, int a1, int a2, int a3, int a4) { ogl_falta("glEvalMesh2"); (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; }
static WINAPI void w_glEvalPoint1(int a0) { ogl_falta("glEvalPoint1"); (void)a0; }
static WINAPI void w_glEvalPoint2(int a0, int a1) { ogl_falta("glEvalPoint2"); (void)a0; (void)a1; }
extern void glFeedbackBuffer(int, int, float*);
static WINAPI void w_glFeedbackBuffer(int a0, unsigned int a1, float* a2) { glFeedbackBuffer((int)a0, (int)a1, (float*)a2); }
extern void glFrontFace(int);
static WINAPI void w_glFrontFace(unsigned int a0) { glFrontFace((int)a0); }
extern void glFrustum(double, double, double, double, double, double);
static WINAPI void w_glFrustum(double a0, double a1, double a2, double a3, double a4, double a5) { glFrustum((double)a0, (double)a1, (double)a2, (double)a3, (double)a4, (double)a5); }
extern unsigned int glGenLists(int);
static WINAPI unsigned int w_glGenLists(int a0) { return (unsigned int)glGenLists((int)a0); }
static WINAPI void w_glGetClipPlane(unsigned int a0, double* a1) { ogl_falta("glGetClipPlane"); (void)a0; (void)a1; }
static WINAPI void w_glGetLightfv(unsigned int a0, unsigned int a1, float* a2) { ogl_falta("glGetLightfv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glGetLightiv(unsigned int a0, unsigned int a1, int* a2) { ogl_falta("glGetLightiv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glGetMapdv(unsigned int a0, unsigned int a1, double* a2) { ogl_falta("glGetMapdv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glGetMapfv(unsigned int a0, unsigned int a1, float* a2) { ogl_falta("glGetMapfv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glGetMapiv(unsigned int a0, unsigned int a1, int* a2) { ogl_falta("glGetMapiv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glGetMaterialfv(unsigned int a0, unsigned int a1, float* a2) { ogl_falta("glGetMaterialfv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glGetMaterialiv(unsigned int a0, unsigned int a1, int* a2) { ogl_falta("glGetMaterialiv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glGetPixelMapfv(unsigned int a0, float* a1) { ogl_falta("glGetPixelMapfv"); (void)a0; (void)a1; }
static WINAPI void w_glGetPixelMapuiv(unsigned int a0, unsigned int* a1) { ogl_falta("glGetPixelMapuiv"); (void)a0; (void)a1; }
static WINAPI void w_glGetPixelMapusv(unsigned int a0, unsigned short* a1) { ogl_falta("glGetPixelMapusv"); (void)a0; (void)a1; }
static WINAPI void w_glGetPointerv(unsigned int a0, void** a1) { ogl_falta("glGetPointerv"); (void)a0; (void)a1; }
static WINAPI void w_glGetPolygonStipple(unsigned char* a0) { ogl_falta("glGetPolygonStipple"); (void)a0; }
static WINAPI void w_glGetTexEnvfv(unsigned int a0, unsigned int a1, float* a2) { ogl_falta("glGetTexEnvfv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glGetTexEnviv(unsigned int a0, unsigned int a1, int* a2) { ogl_falta("glGetTexEnviv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glGetTexGendv(unsigned int a0, unsigned int a1, double* a2) { ogl_falta("glGetTexGendv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glGetTexGenfv(unsigned int a0, unsigned int a1, float* a2) { ogl_falta("glGetTexGenfv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glGetTexGeniv(unsigned int a0, unsigned int a1, int* a2) { ogl_falta("glGetTexGeniv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glGetTexImage(unsigned int a0, int a1, unsigned int a2, unsigned int a3, void* a4) { ogl_falta("glGetTexImage"); (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; }
static WINAPI void w_glGetTexLevelParameterfv(unsigned int a0, int a1, unsigned int a2, float* a3) { ogl_falta("glGetTexLevelParameterfv"); (void)a0; (void)a1; (void)a2; (void)a3; }
static WINAPI void w_glGetTexParameterfv(unsigned int a0, unsigned int a1, float* a2) { ogl_falta("glGetTexParameterfv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glGetTexParameteriv(unsigned int a0, unsigned int a1, int* a2) { ogl_falta("glGetTexParameteriv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glIndexMask(unsigned int a0) { ogl_falta("glIndexMask"); (void)a0; }
static WINAPI void w_glIndexPointer(unsigned int a0, int a1, void* a2) { ogl_falta("glIndexPointer"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glIndexd(double a0) { ogl_falta("glIndexd"); (void)a0; }
static WINAPI void w_glIndexdv(double* a0) { ogl_falta("glIndexdv"); (void)a0; }
static WINAPI void w_glIndexf(float a0) { ogl_falta("glIndexf"); (void)a0; }
static WINAPI void w_glIndexfv(float* a0) { ogl_falta("glIndexfv"); (void)a0; }
static WINAPI void w_glIndexi(int a0) { ogl_falta("glIndexi"); (void)a0; }
static WINAPI void w_glIndexiv(int* a0) { ogl_falta("glIndexiv"); (void)a0; }
static WINAPI void w_glIndexs(short a0) { ogl_falta("glIndexs"); (void)a0; }
static WINAPI void w_glIndexsv(short* a0) { ogl_falta("glIndexsv"); (void)a0; }
static WINAPI void w_glIndexub(unsigned char a0) { ogl_falta("glIndexub"); (void)a0; }
static WINAPI void w_glIndexubv(unsigned char* a0) { ogl_falta("glIndexubv"); (void)a0; }
extern void glInitNames(void);
static WINAPI void w_glInitNames(void) { glInitNames(); }
extern int glIsList(unsigned int);
static WINAPI unsigned char w_glIsList(unsigned int a0) { return (unsigned char)glIsList((unsigned int)a0); }
extern void glLightModelfv(int, float*);
static WINAPI void w_glLightModelfv(unsigned int a0, float* a1) { glLightModelfv((int)a0, (float*)a1); }
static WINAPI void w_glLightModeliv(unsigned int a0, int* a1) { ogl_falta("glLightModeliv"); (void)a0; (void)a1; }
extern void glLightf(int, int, float);
static WINAPI void w_glLightf(unsigned int a0, unsigned int a1, float a2) { glLightf((int)a0, (int)a1, (float)a2); }
extern void glLightfv(int, int, float*);
static WINAPI void w_glLightfv(unsigned int a0, unsigned int a1, float* a2) { glLightfv((int)a0, (int)a1, (float*)a2); }
static WINAPI void w_glLighti(unsigned int a0, unsigned int a1, int a2) { float v[4] = {(float)a2, 0, 0, 0}; glLightfv(a0, a1, v); }
static WINAPI void w_glLightiv(unsigned int a0, unsigned int a1, int* a2) { float v[4]; int i; for (i = 0; i < 4; i++) v[i] = (float)a2[i]; glLightfv(a0, a1, v); }
static WINAPI void w_glLineStipple(int a0, unsigned short a1) { ogl_falta("glLineStipple"); (void)a0; (void)a1; }
extern void glListBase(int);
static WINAPI void w_glListBase(unsigned int a0) { glListBase((int)a0); }
extern void glLoadIdentity(void);
static WINAPI void w_glLoadIdentity(void) { glLoadIdentity(); }
extern void glLoadMatrixf(float*);
static WINAPI void w_glLoadMatrixd(double* a0) { float m[16]; int i; for (i = 0; i < 16; i++) m[i] = (float)a0[i]; glLoadMatrixf(m); }
extern void glLoadMatrixf(float*);
static WINAPI void w_glLoadMatrixf(float* a0) { glLoadMatrixf((float*)a0); }
extern void glLoadName(unsigned int);
static WINAPI void w_glLoadName(unsigned int a0) { glLoadName((unsigned int)a0); }
static WINAPI void w_glLogicOp(unsigned int a0) { ogl_falta("glLogicOp"); (void)a0; }
static WINAPI void w_glMap1d(unsigned int a0, double a1, double a2, int a3, int a4, double* a5) { ogl_falta("glMap1d"); (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; }
static WINAPI void w_glMap1f(unsigned int a0, float a1, float a2, int a3, int a4, float* a5) { ogl_falta("glMap1f"); (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; }
static WINAPI void w_glMap2d(unsigned int a0, double a1, double a2, int a3, int a4, double a5, double a6, int a7, int a8, double* a9) { ogl_falta("glMap2d"); (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7; (void)a8; (void)a9; }
static WINAPI void w_glMap2f(unsigned int a0, float a1, float a2, int a3, int a4, float a5, float a6, int a7, int a8, float* a9) { ogl_falta("glMap2f"); (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7; (void)a8; (void)a9; }
static WINAPI void w_glMapGrid1d(int a0, double a1, double a2) { ogl_falta("glMapGrid1d"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glMapGrid1f(int a0, float a1, float a2) { ogl_falta("glMapGrid1f"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glMapGrid2d(int a0, double a1, double a2, int a3, double a4, double a5) { ogl_falta("glMapGrid2d"); (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; }
static WINAPI void w_glMapGrid2f(int a0, float a1, float a2, int a3, float a4, float a5) { ogl_falta("glMapGrid2f"); (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; }
extern void glMaterialf(int, int, float);
static WINAPI void w_glMaterialf(unsigned int a0, unsigned int a1, float a2) { glMaterialf((int)a0, (int)a1, (float)a2); }
extern void glMaterialfv(int, int, float*);
static WINAPI void w_glMaterialfv(unsigned int a0, unsigned int a1, float* a2) { glMaterialfv((int)a0, (int)a1, (float*)a2); }
static WINAPI void w_glMateriali(unsigned int a0, unsigned int a1, int a2) { float v[4] = {(float)a2, 0, 0, 0}; glMaterialfv(a0, a1, v); }
static WINAPI void w_glMaterialiv(unsigned int a0, unsigned int a1, int* a2) { float v[4]; int i; for (i = 0; i < 4; i++) v[i] = (float)a2[i]; glMaterialfv(a0, a1, v); }
extern void glMatrixMode(int);
static WINAPI void w_glMatrixMode(unsigned int a0) { glMatrixMode((int)a0); }
extern void glMultMatrixf(float*);
static WINAPI void w_glMultMatrixd(double* a0) { float m[16]; int i; for (i = 0; i < 16; i++) m[i] = (float)a0[i]; glMultMatrixf(m); }
extern void glMultMatrixf(float*);
static WINAPI void w_glMultMatrixf(float* a0) { glMultMatrixf((float*)a0); }
extern void glNewList(unsigned int, int);
static WINAPI void w_glNewList(unsigned int a0, unsigned int a1) { glNewList((unsigned int)a0, (int)a1); }
extern void glNormal3f(float, float, float);
static WINAPI void w_glNormal3b(signed char a0, signed char a1, signed char a2) { glNormal3f((float)a0, (float)a1, (float)a2); }
static WINAPI void w_glNormal3bv(signed char* a0) { glNormal3f((float)a0[0], (float)a0[1], (float)a0[2]); }
static WINAPI void w_glNormal3d(double a0, double a1, double a2) { glNormal3f((float)a0, (float)a1, (float)a2); }
static WINAPI void w_glNormal3dv(double* a0) { glNormal3f((float)a0[0], (float)a0[1], (float)a0[2]); }
extern void glNormal3f(float, float, float);
static WINAPI void w_glNormal3f(float a0, float a1, float a2) { glNormal3f((float)a0, (float)a1, (float)a2); }
extern void glNormal3fv(float*);
static WINAPI void w_glNormal3fv(float* a0) { glNormal3fv((float*)a0); }
static WINAPI void w_glNormal3i(int a0, int a1, int a2) { glNormal3f((float)a0, (float)a1, (float)a2); }
static WINAPI void w_glNormal3iv(int* a0) { glNormal3f((float)a0[0], (float)a0[1], (float)a0[2]); }
static WINAPI void w_glNormal3s(short a0, short a1, short a2) { glNormal3f((float)a0, (float)a1, (float)a2); }
static WINAPI void w_glNormal3sv(short* a0) { glNormal3f((float)a0[0], (float)a0[1], (float)a0[2]); }
extern void glOrtho(double, double, double, double, double, double);
static WINAPI void w_glOrtho(double a0, double a1, double a2, double a3, double a4, double a5) { glOrtho((double)a0, (double)a1, (double)a2, (double)a3, (double)a4, (double)a5); }
extern void glPassThrough(float);
static WINAPI void w_glPassThrough(float a0) { glPassThrough((float)a0); }
static WINAPI void w_glPixelMapfv(unsigned int a0, int a1, float* a2) { ogl_falta("glPixelMapfv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glPixelMapuiv(unsigned int a0, int a1, unsigned int* a2) { ogl_falta("glPixelMapuiv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glPixelMapusv(unsigned int a0, int a1, unsigned short* a2) { ogl_falta("glPixelMapusv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glPixelTransferf(unsigned int a0, float a1) { ogl_falta("glPixelTransferf"); (void)a0; (void)a1; }
static WINAPI void w_glPixelTransferi(unsigned int a0, int a1) { ogl_falta("glPixelTransferi"); (void)a0; (void)a1; }
extern void glPixelZoom(float, float);
static WINAPI void w_glPixelZoom(float a0, float a1) { glPixelZoom((float)a0, (float)a1); }
extern void glPolygonOffset(float, float);
static WINAPI void w_glPolygonOffset(float a0, float a1) { glPolygonOffset((float)a0, (float)a1); }
extern void glPolygonStipple(void*);
static WINAPI void w_glPolygonStipple(unsigned char* a0) { glPolygonStipple((void*)a0); }
extern void glPopMatrix(void);
static WINAPI void w_glPopMatrix(void) { glPopMatrix(); }
extern void glPopName(void);
static WINAPI void w_glPopName(void) { glPopName(); }
static WINAPI void w_glPrioritizeTextures(int a0, unsigned int* a1, float* a2) { ogl_falta("glPrioritizeTextures"); (void)a0; (void)a1; (void)a2; }
extern void glPushMatrix(void);
static WINAPI void w_glPushMatrix(void) { glPushMatrix(); }
extern void glPushName(unsigned int);
static WINAPI void w_glPushName(unsigned int a0) { glPushName((unsigned int)a0); }
extern void glRasterPos2f(float, float);
static WINAPI void w_glRasterPos2d(double a0, double a1) { glRasterPos2f((float)a0, (float)a1); }
static WINAPI void w_glRasterPos2dv(double* a0) { glRasterPos2f((float)a0[0], (float)a0[1]); }
extern void glRasterPos2f(float, float);
static WINAPI void w_glRasterPos2f(float a0, float a1) { glRasterPos2f((float)a0, (float)a1); }
extern void glRasterPos2fv(float*);
static WINAPI void w_glRasterPos2fv(float* a0) { glRasterPos2fv((float*)a0); }
extern void glRasterPos2i(int, int);
static WINAPI void w_glRasterPos2i(int a0, int a1) { glRasterPos2i((int)a0, (int)a1); }
static WINAPI void w_glRasterPos2iv(int* a0) { glRasterPos2f((float)a0[0], (float)a0[1]); }
static WINAPI void w_glRasterPos2s(short a0, short a1) { glRasterPos2f((float)a0, (float)a1); }
static WINAPI void w_glRasterPos2sv(short* a0) { glRasterPos2f((float)a0[0], (float)a0[1]); }
extern void glRasterPos3f(float, float, float);
static WINAPI void w_glRasterPos3d(double a0, double a1, double a2) { glRasterPos3f((float)a0, (float)a1, (float)a2); }
static WINAPI void w_glRasterPos3dv(double* a0) { glRasterPos3f((float)a0[0], (float)a0[1], (float)a0[2]); }
extern void glRasterPos3f(float, float, float);
static WINAPI void w_glRasterPos3f(float a0, float a1, float a2) { glRasterPos3f((float)a0, (float)a1, (float)a2); }
extern void glRasterPos3fv(float*);
static WINAPI void w_glRasterPos3fv(float* a0) { glRasterPos3fv((float*)a0); }
extern void glRasterPos3i(int, int, int);
static WINAPI void w_glRasterPos3i(int a0, int a1, int a2) { glRasterPos3i((int)a0, (int)a1, (int)a2); }
static WINAPI void w_glRasterPos3iv(int* a0) { glRasterPos3f((float)a0[0], (float)a0[1], (float)a0[2]); }
static WINAPI void w_glRasterPos3s(short a0, short a1, short a2) { glRasterPos3f((float)a0, (float)a1, (float)a2); }
static WINAPI void w_glRasterPos3sv(short* a0) { glRasterPos3f((float)a0[0], (float)a0[1], (float)a0[2]); }
extern void glRasterPos4f(float, float, float, float);
static WINAPI void w_glRasterPos4d(double a0, double a1, double a2, double a3) { glRasterPos4f((float)a0, (float)a1, (float)a2, (float)a3); }
static WINAPI void w_glRasterPos4dv(double* a0) { glRasterPos4f((float)a0[0], (float)a0[1], (float)a0[2], (float)a0[3]); }
extern void glRasterPos4f(float, float, float, float);
static WINAPI void w_glRasterPos4f(float a0, float a1, float a2, float a3) { glRasterPos4f((float)a0, (float)a1, (float)a2, (float)a3); }
extern void glRasterPos4fv(float*);
static WINAPI void w_glRasterPos4fv(float* a0) { glRasterPos4fv((float*)a0); }
static WINAPI void w_glRasterPos4i(int a0, int a1, int a2, int a3) { glRasterPos4f((float)a0, (float)a1, (float)a2, (float)a3); }
static WINAPI void w_glRasterPos4iv(int* a0) { glRasterPos4f((float)a0[0], (float)a0[1], (float)a0[2], (float)a0[3]); }
static WINAPI void w_glRasterPos4s(short a0, short a1, short a2, short a3) { glRasterPos4f((float)a0, (float)a1, (float)a2, (float)a3); }
static WINAPI void w_glRasterPos4sv(short* a0) { glRasterPos4f((float)a0[0], (float)a0[1], (float)a0[2], (float)a0[3]); }
extern void glRectf(float, float, float, float);
static WINAPI void w_glRectd(double a0, double a1, double a2, double a3) { glRectf((float)a0, (float)a1, (float)a2, (float)a3); }
static WINAPI void w_glRectdv(double* a0, double* a1) { glRectf((float)a0[0], (float)a0[1], (float)a1[0], (float)a1[1]); }
extern void glRectf(float, float, float, float);
static WINAPI void w_glRectf(float a0, float a1, float a2, float a3) { glRectf((float)a0, (float)a1, (float)a2, (float)a3); }
static WINAPI void w_glRectfv(float* a0, float* a1) { glRectf((float)a0[0], (float)a0[1], (float)a1[0], (float)a1[1]); }
extern void glRecti(int, int, int, int);
static WINAPI void w_glRecti(int a0, int a1, int a2, int a3) { glRecti((int)a0, (int)a1, (int)a2, (int)a3); }
static WINAPI void w_glRectiv(int* a0, int* a1) { glRectf((float)a0[0], (float)a0[1], (float)a1[0], (float)a1[1]); }
static WINAPI void w_glRects(short a0, short a1, short a2, short a3) { glRectf((float)a0, (float)a1, (float)a2, (float)a3); }
static WINAPI void w_glRectsv(short* a0, short* a1) { glRectf((float)a0[0], (float)a0[1], (float)a1[0], (float)a1[1]); }
extern int glRenderMode(int);
static WINAPI int w_glRenderMode(unsigned int a0) { return (int)glRenderMode((int)a0); }
extern void glRotated(double, double, double, double);
static WINAPI void w_glRotated(double a0, double a1, double a2, double a3) { glRotated((double)a0, (double)a1, (double)a2, (double)a3); }
extern void glRotatef(float, float, float, float);
static WINAPI void w_glRotatef(float a0, float a1, float a2, float a3) { glRotatef((float)a0, (float)a1, (float)a2, (float)a3); }
extern void glScaled(double, double, double);
static WINAPI void w_glScaled(double a0, double a1, double a2) { glScaled((double)a0, (double)a1, (double)a2); }
extern void glScalef(float, float, float);
static WINAPI void w_glScalef(float a0, float a1, float a2) { glScalef((float)a0, (float)a1, (float)a2); }
extern void glSelectBuffer(int, unsigned int*);
static WINAPI void w_glSelectBuffer(int a0, unsigned int* a1) { glSelectBuffer((int)a0, (unsigned int*)a1); }
extern void glShadeModel(int);
static WINAPI void w_glShadeModel(unsigned int a0) { glShadeModel((int)a0); }
extern void glTexCoord2f(float, float);
static WINAPI void w_glTexCoord1d(double a0) { glTexCoord2f((float)a0, 0.0f); }
static WINAPI void w_glTexCoord1dv(double* a0) { glTexCoord2f((float)a0[0], 0.0f); }
static WINAPI void w_glTexCoord1f(float a0) { glTexCoord2f((float)a0, 0.0f); }
static WINAPI void w_glTexCoord1fv(float* a0) { glTexCoord2f((float)a0[0], 0.0f); }
static WINAPI void w_glTexCoord1i(int a0) { glTexCoord2f((float)a0, 0.0f); }
static WINAPI void w_glTexCoord1iv(int* a0) { glTexCoord2f((float)a0[0], 0.0f); }
static WINAPI void w_glTexCoord1s(short a0) { glTexCoord2f((float)a0, 0.0f); }
static WINAPI void w_glTexCoord1sv(short* a0) { glTexCoord2f((float)a0[0], 0.0f); }
static WINAPI void w_glTexCoord2d(double a0, double a1) { glTexCoord2f((float)a0, (float)a1); }
static WINAPI void w_glTexCoord2dv(double* a0) { glTexCoord2f((float)a0[0], (float)a0[1]); }
extern void glTexCoord2f(float, float);
static WINAPI void w_glTexCoord2f(float a0, float a1) { glTexCoord2f((float)a0, (float)a1); }
extern void glTexCoord2fv(float*);
static WINAPI void w_glTexCoord2fv(float* a0) { glTexCoord2fv((float*)a0); }
static WINAPI void w_glTexCoord2i(int a0, int a1) { glTexCoord2f((float)a0, (float)a1); }
static WINAPI void w_glTexCoord2iv(int* a0) { glTexCoord2f((float)a0[0], (float)a0[1]); }
static WINAPI void w_glTexCoord2s(short a0, short a1) { glTexCoord2f((float)a0, (float)a1); }
static WINAPI void w_glTexCoord2sv(short* a0) { glTexCoord2f((float)a0[0], (float)a0[1]); }
extern void glTexCoord4f(float, float, float, float);
static WINAPI void w_glTexCoord3d(double a0, double a1, double a2) { glTexCoord4f((float)a0, (float)a1, (float)a2, 1.0f); }
static WINAPI void w_glTexCoord3dv(double* a0) { glTexCoord4f((float)a0[0], (float)a0[1], (float)a0[2], 1.0f); }
static WINAPI void w_glTexCoord3f(float a0, float a1, float a2) { glTexCoord4f((float)a0, (float)a1, (float)a2, 1.0f); }
static WINAPI void w_glTexCoord3fv(float* a0) { glTexCoord4f((float)a0[0], (float)a0[1], (float)a0[2], 1.0f); }
static WINAPI void w_glTexCoord3i(int a0, int a1, int a2) { glTexCoord4f((float)a0, (float)a1, (float)a2, 1.0f); }
static WINAPI void w_glTexCoord3iv(int* a0) { glTexCoord4f((float)a0[0], (float)a0[1], (float)a0[2], 1.0f); }
static WINAPI void w_glTexCoord3s(short a0, short a1, short a2) { glTexCoord4f((float)a0, (float)a1, (float)a2, 1.0f); }
static WINAPI void w_glTexCoord3sv(short* a0) { glTexCoord4f((float)a0[0], (float)a0[1], (float)a0[2], 1.0f); }
static WINAPI void w_glTexCoord4d(double a0, double a1, double a2, double a3) { glTexCoord4f((float)a0, (float)a1, (float)a2, (float)a3); }
static WINAPI void w_glTexCoord4dv(double* a0) { glTexCoord4f((float)a0[0], (float)a0[1], (float)a0[2], (float)a0[3]); }
extern void glTexCoord4f(float, float, float, float);
static WINAPI void w_glTexCoord4f(float a0, float a1, float a2, float a3) { glTexCoord4f((float)a0, (float)a1, (float)a2, (float)a3); }
static WINAPI void w_glTexCoord4fv(float* a0) { glTexCoord4f((float)a0[0], (float)a0[1], (float)a0[2], (float)a0[3]); }
static WINAPI void w_glTexCoord4i(int a0, int a1, int a2, int a3) { glTexCoord4f((float)a0, (float)a1, (float)a2, (float)a3); }
static WINAPI void w_glTexCoord4iv(int* a0) { glTexCoord4f((float)a0[0], (float)a0[1], (float)a0[2], (float)a0[3]); }
static WINAPI void w_glTexCoord4s(short a0, short a1, short a2, short a3) { glTexCoord4f((float)a0, (float)a1, (float)a2, (float)a3); }
static WINAPI void w_glTexCoord4sv(short* a0) { glTexCoord4f((float)a0[0], (float)a0[1], (float)a0[2], (float)a0[3]); }
static WINAPI void w_glTexGend(unsigned int a0, unsigned int a1, double a2) { ogl_falta("glTexGend"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glTexGendv(unsigned int a0, unsigned int a1, double* a2) { ogl_falta("glTexGendv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glTexGenf(unsigned int a0, unsigned int a1, float a2) { ogl_falta("glTexGenf"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glTexGenfv(unsigned int a0, unsigned int a1, float* a2) { ogl_falta("glTexGenfv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glTexGeni(unsigned int a0, unsigned int a1, int a2) { ogl_falta("glTexGeni"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glTexGeniv(unsigned int a0, unsigned int a1, int* a2) { ogl_falta("glTexGeniv"); (void)a0; (void)a1; (void)a2; }
static WINAPI void w_glTexSubImage1D(unsigned int a0, int a1, int a2, int a3, unsigned int a4, unsigned int a5, void* a6) { ogl_falta("glTexSubImage1D"); (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; }
extern void glTranslated(double, double, double);
static WINAPI void w_glTranslated(double a0, double a1, double a2) { glTranslated((double)a0, (double)a1, (double)a2); }
extern void glTranslatef(float, float, float);
static WINAPI void w_glTranslatef(float a0, float a1, float a2) { glTranslatef((float)a0, (float)a1, (float)a2); }
extern void glVertex2f(float, float);
static WINAPI void w_glVertex2d(double a0, double a1) { glVertex2f((float)a0, (float)a1); }
static WINAPI void w_glVertex2dv(double* a0) { glVertex2f((float)a0[0], (float)a0[1]); }
extern void glVertex2f(float, float);
static WINAPI void w_glVertex2f(float a0, float a1) { glVertex2f((float)a0, (float)a1); }
extern void glVertex2fv(float*);
static WINAPI void w_glVertex2fv(float* a0) { glVertex2fv((float*)a0); }
extern void glVertex2i(int, int);
static WINAPI void w_glVertex2i(int a0, int a1) { glVertex2i((int)a0, (int)a1); }
static WINAPI void w_glVertex2iv(int* a0) { glVertex2f((float)a0[0], (float)a0[1]); }
static WINAPI void w_glVertex2s(short a0, short a1) { glVertex2f((float)a0, (float)a1); }
static WINAPI void w_glVertex2sv(short* a0) { glVertex2f((float)a0[0], (float)a0[1]); }
extern void glVertex3f(float, float, float);
static WINAPI void w_glVertex3d(double a0, double a1, double a2) { glVertex3f((float)a0, (float)a1, (float)a2); }
static WINAPI void w_glVertex3dv(double* a0) { glVertex3f((float)a0[0], (float)a0[1], (float)a0[2]); }
extern void glVertex3f(float, float, float);
static WINAPI void w_glVertex3f(float a0, float a1, float a2) { glVertex3f((float)a0, (float)a1, (float)a2); }
extern void glVertex3fv(float*);
static WINAPI void w_glVertex3fv(float* a0) { glVertex3fv((float*)a0); }
extern void glVertex3i(int, int, int);
static WINAPI void w_glVertex3i(int a0, int a1, int a2) { glVertex3i((int)a0, (int)a1, (int)a2); }
static WINAPI void w_glVertex3iv(int* a0) { glVertex3f((float)a0[0], (float)a0[1], (float)a0[2]); }
static WINAPI void w_glVertex3s(short a0, short a1, short a2) { glVertex3f((float)a0, (float)a1, (float)a2); }
static WINAPI void w_glVertex3sv(short* a0) { glVertex3f((float)a0[0], (float)a0[1], (float)a0[2]); }
extern void glVertex4f(float, float, float, float);
static WINAPI void w_glVertex4d(double a0, double a1, double a2, double a3) { glVertex4f((float)a0, (float)a1, (float)a2, (float)a3); }
static WINAPI void w_glVertex4dv(double* a0) { glVertex4f((float)a0[0], (float)a0[1], (float)a0[2], (float)a0[3]); }
extern void glVertex4f(float, float, float, float);
static WINAPI void w_glVertex4f(float a0, float a1, float a2, float a3) { glVertex4f((float)a0, (float)a1, (float)a2, (float)a3); }
static WINAPI void w_glVertex4fv(float* a0) { glVertex4f((float)a0[0], (float)a0[1], (float)a0[2], (float)a0[3]); }
static WINAPI void w_glVertex4i(int a0, int a1, int a2, int a3) { glVertex4f((float)a0, (float)a1, (float)a2, (float)a3); }
static WINAPI void w_glVertex4iv(int* a0) { glVertex4f((float)a0[0], (float)a0[1], (float)a0[2], (float)a0[3]); }
static WINAPI void w_glVertex4s(short a0, short a1, short a2, short a3) { glVertex4f((float)a0, (float)a1, (float)a2, (float)a3); }
static WINAPI void w_glVertex4sv(short* a0) { glVertex4f((float)a0[0], (float)a0[1], (float)a0[2], (float)a0[3]); }
const struct wine_sym ogl_gen_syms[] = {
    {"glAccum", (void*)w_glAccum},
    {"glAreTexturesResident", (void*)w_glAreTexturesResident},
    {"glBegin", (void*)w_glBegin},
    {"glBitmap", (void*)w_glBitmap},
    {"glCallList", (void*)w_glCallList},
    {"glCallLists", (void*)w_glCallLists},
    {"glClearAccum", (void*)w_glClearAccum},
    {"glClearDepth", (void*)w_glClearDepth},
    {"glClearIndex", (void*)w_glClearIndex},
    {"glColor3b", (void*)w_glColor3b},
    {"glColor3bv", (void*)w_glColor3bv},
    {"glColor3d", (void*)w_glColor3d},
    {"glColor3dv", (void*)w_glColor3dv},
    {"glColor3f", (void*)w_glColor3f},
    {"glColor3fv", (void*)w_glColor3fv},
    {"glColor3i", (void*)w_glColor3i},
    {"glColor3iv", (void*)w_glColor3iv},
    {"glColor3s", (void*)w_glColor3s},
    {"glColor3sv", (void*)w_glColor3sv},
    {"glColor3ub", (void*)w_glColor3ub},
    {"glColor3ubv", (void*)w_glColor3ubv},
    {"glColor3ui", (void*)w_glColor3ui},
    {"glColor3uiv", (void*)w_glColor3uiv},
    {"glColor3us", (void*)w_glColor3us},
    {"glColor3usv", (void*)w_glColor3usv},
    {"glColor4b", (void*)w_glColor4b},
    {"glColor4bv", (void*)w_glColor4bv},
    {"glColor4d", (void*)w_glColor4d},
    {"glColor4dv", (void*)w_glColor4dv},
    {"glColor4f", (void*)w_glColor4f},
    {"glColor4fv", (void*)w_glColor4fv},
    {"glColor4i", (void*)w_glColor4i},
    {"glColor4iv", (void*)w_glColor4iv},
    {"glColor4s", (void*)w_glColor4s},
    {"glColor4sv", (void*)w_glColor4sv},
    {"glColor4ub", (void*)w_glColor4ub},
    {"glColor4ubv", (void*)w_glColor4ubv},
    {"glColor4ui", (void*)w_glColor4ui},
    {"glColor4uiv", (void*)w_glColor4uiv},
    {"glColor4us", (void*)w_glColor4us},
    {"glColor4usv", (void*)w_glColor4usv},
    {"glColorMaterial", (void*)w_glColorMaterial},
    {"glCopyPixels", (void*)w_glCopyPixels},
    {"glCopyTexImage1D", (void*)w_glCopyTexImage1D},
    {"glCopyTexSubImage1D", (void*)w_glCopyTexSubImage1D},
    {"glCullFace", (void*)w_glCullFace},
    {"glDeleteLists", (void*)w_glDeleteLists},
    {"glEdgeFlag", (void*)w_glEdgeFlag},
    {"glEdgeFlagPointer", (void*)w_glEdgeFlagPointer},
    {"glEdgeFlagv", (void*)w_glEdgeFlagv},
    {"glEnd", (void*)w_glEnd},
    {"glEndList", (void*)w_glEndList},
    {"glEvalCoord1d", (void*)w_glEvalCoord1d},
    {"glEvalCoord1dv", (void*)w_glEvalCoord1dv},
    {"glEvalCoord1f", (void*)w_glEvalCoord1f},
    {"glEvalCoord1fv", (void*)w_glEvalCoord1fv},
    {"glEvalCoord2d", (void*)w_glEvalCoord2d},
    {"glEvalCoord2dv", (void*)w_glEvalCoord2dv},
    {"glEvalCoord2f", (void*)w_glEvalCoord2f},
    {"glEvalCoord2fv", (void*)w_glEvalCoord2fv},
    {"glEvalMesh1", (void*)w_glEvalMesh1},
    {"glEvalMesh2", (void*)w_glEvalMesh2},
    {"glEvalPoint1", (void*)w_glEvalPoint1},
    {"glEvalPoint2", (void*)w_glEvalPoint2},
    {"glFeedbackBuffer", (void*)w_glFeedbackBuffer},
    {"glFrontFace", (void*)w_glFrontFace},
    {"glFrustum", (void*)w_glFrustum},
    {"glGenLists", (void*)w_glGenLists},
    {"glGetClipPlane", (void*)w_glGetClipPlane},
    {"glGetLightfv", (void*)w_glGetLightfv},
    {"glGetLightiv", (void*)w_glGetLightiv},
    {"glGetMapdv", (void*)w_glGetMapdv},
    {"glGetMapfv", (void*)w_glGetMapfv},
    {"glGetMapiv", (void*)w_glGetMapiv},
    {"glGetMaterialfv", (void*)w_glGetMaterialfv},
    {"glGetMaterialiv", (void*)w_glGetMaterialiv},
    {"glGetPixelMapfv", (void*)w_glGetPixelMapfv},
    {"glGetPixelMapuiv", (void*)w_glGetPixelMapuiv},
    {"glGetPixelMapusv", (void*)w_glGetPixelMapusv},
    {"glGetPointerv", (void*)w_glGetPointerv},
    {"glGetPolygonStipple", (void*)w_glGetPolygonStipple},
    {"glGetTexEnvfv", (void*)w_glGetTexEnvfv},
    {"glGetTexEnviv", (void*)w_glGetTexEnviv},
    {"glGetTexGendv", (void*)w_glGetTexGendv},
    {"glGetTexGenfv", (void*)w_glGetTexGenfv},
    {"glGetTexGeniv", (void*)w_glGetTexGeniv},
    {"glGetTexImage", (void*)w_glGetTexImage},
    {"glGetTexLevelParameterfv", (void*)w_glGetTexLevelParameterfv},
    {"glGetTexParameterfv", (void*)w_glGetTexParameterfv},
    {"glGetTexParameteriv", (void*)w_glGetTexParameteriv},
    {"glIndexMask", (void*)w_glIndexMask},
    {"glIndexPointer", (void*)w_glIndexPointer},
    {"glIndexd", (void*)w_glIndexd},
    {"glIndexdv", (void*)w_glIndexdv},
    {"glIndexf", (void*)w_glIndexf},
    {"glIndexfv", (void*)w_glIndexfv},
    {"glIndexi", (void*)w_glIndexi},
    {"glIndexiv", (void*)w_glIndexiv},
    {"glIndexs", (void*)w_glIndexs},
    {"glIndexsv", (void*)w_glIndexsv},
    {"glIndexub", (void*)w_glIndexub},
    {"glIndexubv", (void*)w_glIndexubv},
    {"glInitNames", (void*)w_glInitNames},
    {"glIsList", (void*)w_glIsList},
    {"glLightModelfv", (void*)w_glLightModelfv},
    {"glLightModeliv", (void*)w_glLightModeliv},
    {"glLightf", (void*)w_glLightf},
    {"glLightfv", (void*)w_glLightfv},
    {"glLighti", (void*)w_glLighti},
    {"glLightiv", (void*)w_glLightiv},
    {"glLineStipple", (void*)w_glLineStipple},
    {"glListBase", (void*)w_glListBase},
    {"glLoadIdentity", (void*)w_glLoadIdentity},
    {"glLoadMatrixd", (void*)w_glLoadMatrixd},
    {"glLoadMatrixf", (void*)w_glLoadMatrixf},
    {"glLoadName", (void*)w_glLoadName},
    {"glLogicOp", (void*)w_glLogicOp},
    {"glMap1d", (void*)w_glMap1d},
    {"glMap1f", (void*)w_glMap1f},
    {"glMap2d", (void*)w_glMap2d},
    {"glMap2f", (void*)w_glMap2f},
    {"glMapGrid1d", (void*)w_glMapGrid1d},
    {"glMapGrid1f", (void*)w_glMapGrid1f},
    {"glMapGrid2d", (void*)w_glMapGrid2d},
    {"glMapGrid2f", (void*)w_glMapGrid2f},
    {"glMaterialf", (void*)w_glMaterialf},
    {"glMaterialfv", (void*)w_glMaterialfv},
    {"glMateriali", (void*)w_glMateriali},
    {"glMaterialiv", (void*)w_glMaterialiv},
    {"glMatrixMode", (void*)w_glMatrixMode},
    {"glMultMatrixd", (void*)w_glMultMatrixd},
    {"glMultMatrixf", (void*)w_glMultMatrixf},
    {"glNewList", (void*)w_glNewList},
    {"glNormal3b", (void*)w_glNormal3b},
    {"glNormal3bv", (void*)w_glNormal3bv},
    {"glNormal3d", (void*)w_glNormal3d},
    {"glNormal3dv", (void*)w_glNormal3dv},
    {"glNormal3f", (void*)w_glNormal3f},
    {"glNormal3fv", (void*)w_glNormal3fv},
    {"glNormal3i", (void*)w_glNormal3i},
    {"glNormal3iv", (void*)w_glNormal3iv},
    {"glNormal3s", (void*)w_glNormal3s},
    {"glNormal3sv", (void*)w_glNormal3sv},
    {"glOrtho", (void*)w_glOrtho},
    {"glPassThrough", (void*)w_glPassThrough},
    {"glPixelMapfv", (void*)w_glPixelMapfv},
    {"glPixelMapuiv", (void*)w_glPixelMapuiv},
    {"glPixelMapusv", (void*)w_glPixelMapusv},
    {"glPixelTransferf", (void*)w_glPixelTransferf},
    {"glPixelTransferi", (void*)w_glPixelTransferi},
    {"glPixelZoom", (void*)w_glPixelZoom},
    {"glPolygonOffset", (void*)w_glPolygonOffset},
    {"glPolygonStipple", (void*)w_glPolygonStipple},
    {"glPopMatrix", (void*)w_glPopMatrix},
    {"glPopName", (void*)w_glPopName},
    {"glPrioritizeTextures", (void*)w_glPrioritizeTextures},
    {"glPushMatrix", (void*)w_glPushMatrix},
    {"glPushName", (void*)w_glPushName},
    {"glRasterPos2d", (void*)w_glRasterPos2d},
    {"glRasterPos2dv", (void*)w_glRasterPos2dv},
    {"glRasterPos2f", (void*)w_glRasterPos2f},
    {"glRasterPos2fv", (void*)w_glRasterPos2fv},
    {"glRasterPos2i", (void*)w_glRasterPos2i},
    {"glRasterPos2iv", (void*)w_glRasterPos2iv},
    {"glRasterPos2s", (void*)w_glRasterPos2s},
    {"glRasterPos2sv", (void*)w_glRasterPos2sv},
    {"glRasterPos3d", (void*)w_glRasterPos3d},
    {"glRasterPos3dv", (void*)w_glRasterPos3dv},
    {"glRasterPos3f", (void*)w_glRasterPos3f},
    {"glRasterPos3fv", (void*)w_glRasterPos3fv},
    {"glRasterPos3i", (void*)w_glRasterPos3i},
    {"glRasterPos3iv", (void*)w_glRasterPos3iv},
    {"glRasterPos3s", (void*)w_glRasterPos3s},
    {"glRasterPos3sv", (void*)w_glRasterPos3sv},
    {"glRasterPos4d", (void*)w_glRasterPos4d},
    {"glRasterPos4dv", (void*)w_glRasterPos4dv},
    {"glRasterPos4f", (void*)w_glRasterPos4f},
    {"glRasterPos4fv", (void*)w_glRasterPos4fv},
    {"glRasterPos4i", (void*)w_glRasterPos4i},
    {"glRasterPos4iv", (void*)w_glRasterPos4iv},
    {"glRasterPos4s", (void*)w_glRasterPos4s},
    {"glRasterPos4sv", (void*)w_glRasterPos4sv},
    {"glRectd", (void*)w_glRectd},
    {"glRectdv", (void*)w_glRectdv},
    {"glRectf", (void*)w_glRectf},
    {"glRectfv", (void*)w_glRectfv},
    {"glRecti", (void*)w_glRecti},
    {"glRectiv", (void*)w_glRectiv},
    {"glRects", (void*)w_glRects},
    {"glRectsv", (void*)w_glRectsv},
    {"glRenderMode", (void*)w_glRenderMode},
    {"glRotated", (void*)w_glRotated},
    {"glRotatef", (void*)w_glRotatef},
    {"glScaled", (void*)w_glScaled},
    {"glScalef", (void*)w_glScalef},
    {"glSelectBuffer", (void*)w_glSelectBuffer},
    {"glShadeModel", (void*)w_glShadeModel},
    {"glTexCoord1d", (void*)w_glTexCoord1d},
    {"glTexCoord1dv", (void*)w_glTexCoord1dv},
    {"glTexCoord1f", (void*)w_glTexCoord1f},
    {"glTexCoord1fv", (void*)w_glTexCoord1fv},
    {"glTexCoord1i", (void*)w_glTexCoord1i},
    {"glTexCoord1iv", (void*)w_glTexCoord1iv},
    {"glTexCoord1s", (void*)w_glTexCoord1s},
    {"glTexCoord1sv", (void*)w_glTexCoord1sv},
    {"glTexCoord2d", (void*)w_glTexCoord2d},
    {"glTexCoord2dv", (void*)w_glTexCoord2dv},
    {"glTexCoord2f", (void*)w_glTexCoord2f},
    {"glTexCoord2fv", (void*)w_glTexCoord2fv},
    {"glTexCoord2i", (void*)w_glTexCoord2i},
    {"glTexCoord2iv", (void*)w_glTexCoord2iv},
    {"glTexCoord2s", (void*)w_glTexCoord2s},
    {"glTexCoord2sv", (void*)w_glTexCoord2sv},
    {"glTexCoord3d", (void*)w_glTexCoord3d},
    {"glTexCoord3dv", (void*)w_glTexCoord3dv},
    {"glTexCoord3f", (void*)w_glTexCoord3f},
    {"glTexCoord3fv", (void*)w_glTexCoord3fv},
    {"glTexCoord3i", (void*)w_glTexCoord3i},
    {"glTexCoord3iv", (void*)w_glTexCoord3iv},
    {"glTexCoord3s", (void*)w_glTexCoord3s},
    {"glTexCoord3sv", (void*)w_glTexCoord3sv},
    {"glTexCoord4d", (void*)w_glTexCoord4d},
    {"glTexCoord4dv", (void*)w_glTexCoord4dv},
    {"glTexCoord4f", (void*)w_glTexCoord4f},
    {"glTexCoord4fv", (void*)w_glTexCoord4fv},
    {"glTexCoord4i", (void*)w_glTexCoord4i},
    {"glTexCoord4iv", (void*)w_glTexCoord4iv},
    {"glTexCoord4s", (void*)w_glTexCoord4s},
    {"glTexCoord4sv", (void*)w_glTexCoord4sv},
    {"glTexGend", (void*)w_glTexGend},
    {"glTexGendv", (void*)w_glTexGendv},
    {"glTexGenf", (void*)w_glTexGenf},
    {"glTexGenfv", (void*)w_glTexGenfv},
    {"glTexGeni", (void*)w_glTexGeni},
    {"glTexGeniv", (void*)w_glTexGeniv},
    {"glTexSubImage1D", (void*)w_glTexSubImage1D},
    {"glTranslated", (void*)w_glTranslated},
    {"glTranslatef", (void*)w_glTranslatef},
    {"glVertex2d", (void*)w_glVertex2d},
    {"glVertex2dv", (void*)w_glVertex2dv},
    {"glVertex2f", (void*)w_glVertex2f},
    {"glVertex2fv", (void*)w_glVertex2fv},
    {"glVertex2i", (void*)w_glVertex2i},
    {"glVertex2iv", (void*)w_glVertex2iv},
    {"glVertex2s", (void*)w_glVertex2s},
    {"glVertex2sv", (void*)w_glVertex2sv},
    {"glVertex3d", (void*)w_glVertex3d},
    {"glVertex3dv", (void*)w_glVertex3dv},
    {"glVertex3f", (void*)w_glVertex3f},
    {"glVertex3fv", (void*)w_glVertex3fv},
    {"glVertex3i", (void*)w_glVertex3i},
    {"glVertex3iv", (void*)w_glVertex3iv},
    {"glVertex3s", (void*)w_glVertex3s},
    {"glVertex3sv", (void*)w_glVertex3sv},
    {"glVertex4d", (void*)w_glVertex4d},
    {"glVertex4dv", (void*)w_glVertex4dv},
    {"glVertex4f", (void*)w_glVertex4f},
    {"glVertex4fv", (void*)w_glVertex4fv},
    {"glVertex4i", (void*)w_glVertex4i},
    {"glVertex4iv", (void*)w_glVertex4iv},
    {"glVertex4s", (void*)w_glVertex4s},
    {"glVertex4sv", (void*)w_glVertex4sv},
    {0, 0}};
