/* GL/glut.h do SODOS: o pedaco do GLUT que jogos simples usam, sobre a
 * janela canvas do WIN (GUI.DLL). Uma janela por programa. A imagem e
 * desenhada no tamanho de glutInitWindowSize (padrao 640x480) e escalada
 * para a janela; os callbacks recebem coordenadas nesse tamanho. */
#ifndef SODOS_GLUT_H
#define SODOS_GLUT_H

#include <GL/gl.h>
#include <GL/glu.h>

#ifdef __cplusplus
extern "C" {
#endif

/* modos (aceitos e ignorados: sempre RGB, buffer duplo e Z) */
#define GLUT_RGB    0
#define GLUT_RGBA   0
#define GLUT_SINGLE 0
#define GLUT_DOUBLE 2
#define GLUT_DEPTH  16
#define GLUT_ALPHA  8
#define GLUT_STENCIL 32
#define GLUT_MULTISAMPLE 128

/* botoes e estados do mouse */
#define GLUT_LEFT_BUTTON   0
#define GLUT_MIDDLE_BUTTON 1
#define GLUT_RIGHT_BUTTON  2
#define GLUT_DOWN 0
#define GLUT_UP   1

/* teclas especiais */
#define GLUT_KEY_F1  1
#define GLUT_KEY_F2  2
#define GLUT_KEY_F3  3
#define GLUT_KEY_F4  4
#define GLUT_KEY_F5  5
#define GLUT_KEY_F6  6
#define GLUT_KEY_F7  7
#define GLUT_KEY_F8  8
#define GLUT_KEY_F9  9
#define GLUT_KEY_F10 10
#define GLUT_KEY_F11 11
#define GLUT_KEY_F12 12
#define GLUT_KEY_LEFT      100
#define GLUT_KEY_UP        101
#define GLUT_KEY_RIGHT     102
#define GLUT_KEY_DOWN      103
#define GLUT_KEY_PAGE_UP   104
#define GLUT_KEY_PAGE_DOWN 105
#define GLUT_KEY_HOME      106
#define GLUT_KEY_END       107
#define GLUT_KEY_INSERT    108
/* freeglut */
#define GLUT_KEY_SHIFT_L   112
#define GLUT_KEY_SHIFT_R   113
#define GLUT_KEY_CTRL_L    114
#define GLUT_KEY_CTRL_R    115
#define GLUT_KEY_ALT_L     116
#define GLUT_KEY_ALT_R     117

#define GLUT_ACTIVE_SHIFT 1
#define GLUT_ACTIVE_CTRL  2
#define GLUT_ACTIVE_ALT   4

/* glutGet */
#define GLUT_WINDOW_X       100
#define GLUT_WINDOW_Y       101
#define GLUT_WINDOW_WIDTH   102
#define GLUT_WINDOW_HEIGHT  103
#define GLUT_SCREEN_WIDTH   200
#define GLUT_SCREEN_HEIGHT  201
#define GLUT_ELAPSED_TIME   700

/* glutSetCursor */
#define GLUT_CURSOR_INHERIT 100
#define GLUT_CURSOR_NONE    101
#define GLUT_CURSOR_LEFT_ARROW 1

#define GLUT_KEY_REPEAT_OFF 0
#define GLUT_KEY_REPEAT_ON  1

/* fontes: so uma de verdade (8x8 do TinyGL), as outras sao apelidos */
#define GLUT_BITMAP_8_BY_13        ((void*)3)
#define GLUT_BITMAP_9_BY_15        ((void*)2)
#define GLUT_BITMAP_TIMES_ROMAN_10 ((void*)4)
#define GLUT_BITMAP_TIMES_ROMAN_24 ((void*)5)
#define GLUT_BITMAP_HELVETICA_10   ((void*)6)
#define GLUT_BITMAP_HELVETICA_12   ((void*)7)
#define GLUT_BITMAP_HELVETICA_18   ((void*)8)
#define GLUT_STROKE_ROMAN          ((void*)0)

void glutInit(int* argc, char** argv);
void glutInitDisplayMode(unsigned mode);
void glutInitWindowSize(int w, int h);
void glutInitWindowPosition(int x, int y);
int glutCreateWindow(const char* title);
void glutDestroyWindow(int win);
void glutSetWindowTitle(const char* title);
void glutFullScreen(void);
void glutReshapeWindow(int w, int h);

void glutDisplayFunc(void (*f)(void));
void glutReshapeFunc(void (*f)(int w, int h));
void glutKeyboardFunc(void (*f)(unsigned char key, int x, int y));
void glutKeyboardUpFunc(void (*f)(unsigned char key, int x, int y));
void glutSpecialFunc(void (*f)(int key, int x, int y));
void glutSpecialUpFunc(void (*f)(int key, int x, int y));
void glutMouseFunc(void (*f)(int button, int state, int x, int y));
void glutMotionFunc(void (*f)(int x, int y));
void glutPassiveMotionFunc(void (*f)(int x, int y));
void glutIdleFunc(void (*f)(void));
void glutTimerFunc(unsigned ms, void (*f)(int value), int value);
void glutVisibilityFunc(void (*f)(int state));
void glutEntryFunc(void (*f)(int state));
void glutCloseFunc(void (*f)(void));

void glutMainLoop(void);
void glutLeaveMainLoop(void);
void glutPostRedisplay(void);
void glutSwapBuffers(void);
int glutGet(int what);
int glutGetModifiers(void);
void glutIgnoreKeyRepeat(int ignore);
void glutSetKeyRepeat(int mode);
void glutSetCursor(int cursor);
void glutWarpPointer(int x, int y);

void glutBitmapCharacter(void* font, int c);
int glutBitmapWidth(void* font, int c);
void glutBitmapString(void* font, const unsigned char* s);
int glutBitmapLength(void* font, const unsigned char* s);
void glutStrokeCharacter(void* font, int c);
int glutStrokeWidth(void* font, int c);

void glutSolidCube(GLdouble size);
void glutWireCube(GLdouble size);
void glutSolidSphere(GLdouble r, GLint slices, GLint stacks);
void glutWireSphere(GLdouble r, GLint slices, GLint stacks);
void glutSolidTorus(GLdouble inner, GLdouble outer, GLint sides, GLint rings);
void glutWireTorus(GLdouble inner, GLdouble outer, GLint sides, GLint rings);
void glutSolidCone(GLdouble base, GLdouble height, GLint slices, GLint stacks);
void glutWireCone(GLdouble base, GLdouble height, GLint slices, GLint stacks);

/* do SODOS: tamanho da imagem desenhada (quanto menor, mais rapido) */
void glutSodosRenderSize(int w, int h);

#ifdef __cplusplus
}
#endif
#endif
