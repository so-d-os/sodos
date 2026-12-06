/* gears.c - as engrenagens classicas do OpenGL (Brian Paul, dominio
 * publico), em GLUT, para testar o OpenGL do SODOS.
 * Setas giram a vista, z/Z gira o eixo, Esc sai. Mostra os FPS no titulo. */
#include <GL/glut.h>
#include <math.h>
#include <stdio.h>

#ifndef M_PI
#define M_PI 3.14159265
#endif

static GLfloat view_rotx = 20.0f, view_roty = 30.0f, view_rotz = 0.0f;
static GLint gear1, gear2, gear3;
static GLfloat angle = 0.0f;
static int frames, t0;
static char fps_text[64] = "";

static void gear(GLfloat inner, GLfloat outer, GLfloat width, GLint teeth, GLfloat depth) {
  GLint i;
  GLfloat r0 = inner, r1 = outer - depth / 2.0f, r2 = outer + depth / 2.0f;
  GLfloat a, da = 2.0f * (GLfloat)M_PI / teeth / 4.0f;
  GLfloat u, v, len;

  glShadeModel(GL_FLAT);
  glNormal3f(0.0f, 0.0f, 1.0f);
  /* frente */
  glBegin(GL_QUAD_STRIP);
  for (i = 0; i <= teeth; i++) {
    a = i * 2.0f * (GLfloat)M_PI / teeth;
    glVertex3f(r0 * cosf(a), r0 * sinf(a), width * 0.5f);
    glVertex3f(r1 * cosf(a), r1 * sinf(a), width * 0.5f);
    glVertex3f(r0 * cosf(a), r0 * sinf(a), width * 0.5f);
    glVertex3f(r1 * cosf(a + 3 * da), r1 * sinf(a + 3 * da), width * 0.5f);
  }
  glEnd();
  /* dentes da frente */
  glBegin(GL_QUADS);
  for (i = 0; i < teeth; i++) {
    a = i * 2.0f * (GLfloat)M_PI / teeth;
    glVertex3f(r1 * cosf(a), r1 * sinf(a), width * 0.5f);
    glVertex3f(r2 * cosf(a + da), r2 * sinf(a + da), width * 0.5f);
    glVertex3f(r2 * cosf(a + 2 * da), r2 * sinf(a + 2 * da), width * 0.5f);
    glVertex3f(r1 * cosf(a + 3 * da), r1 * sinf(a + 3 * da), width * 0.5f);
  }
  glEnd();
  glNormal3f(0.0f, 0.0f, -1.0f);
  /* tras */
  glBegin(GL_QUAD_STRIP);
  for (i = 0; i <= teeth; i++) {
    a = i * 2.0f * (GLfloat)M_PI / teeth;
    glVertex3f(r1 * cosf(a), r1 * sinf(a), -width * 0.5f);
    glVertex3f(r0 * cosf(a), r0 * sinf(a), -width * 0.5f);
    glVertex3f(r1 * cosf(a + 3 * da), r1 * sinf(a + 3 * da), -width * 0.5f);
    glVertex3f(r0 * cosf(a), r0 * sinf(a), -width * 0.5f);
  }
  glEnd();
  /* dentes de tras */
  glBegin(GL_QUADS);
  for (i = 0; i < teeth; i++) {
    a = i * 2.0f * (GLfloat)M_PI / teeth;
    glVertex3f(r1 * cosf(a + 3 * da), r1 * sinf(a + 3 * da), -width * 0.5f);
    glVertex3f(r2 * cosf(a + 2 * da), r2 * sinf(a + 2 * da), -width * 0.5f);
    glVertex3f(r2 * cosf(a + da), r2 * sinf(a + da), -width * 0.5f);
    glVertex3f(r1 * cosf(a), r1 * sinf(a), -width * 0.5f);
  }
  glEnd();
  /* faces de fora dos dentes */
  glBegin(GL_QUAD_STRIP);
  for (i = 0; i < teeth; i++) {
    a = i * 2.0f * (GLfloat)M_PI / teeth;
    glVertex3f(r1 * cosf(a), r1 * sinf(a), width * 0.5f);
    glVertex3f(r1 * cosf(a), r1 * sinf(a), -width * 0.5f);
    u = r2 * cosf(a + da) - r1 * cosf(a);
    v = r2 * sinf(a + da) - r1 * sinf(a);
    len = sqrtf(u * u + v * v);
    u /= len;
    v /= len;
    glNormal3f(v, -u, 0.0f);
    glVertex3f(r2 * cosf(a + da), r2 * sinf(a + da), width * 0.5f);
    glVertex3f(r2 * cosf(a + da), r2 * sinf(a + da), -width * 0.5f);
    glNormal3f(cosf(a), sinf(a), 0.0f);
    glVertex3f(r2 * cosf(a + 2 * da), r2 * sinf(a + 2 * da), width * 0.5f);
    glVertex3f(r2 * cosf(a + 2 * da), r2 * sinf(a + 2 * da), -width * 0.5f);
    u = r1 * cosf(a + 3 * da) - r2 * cosf(a + 2 * da);
    v = r1 * sinf(a + 3 * da) - r2 * sinf(a + 2 * da);
    glNormal3f(v, -u, 0.0f);
    glVertex3f(r1 * cosf(a + 3 * da), r1 * sinf(a + 3 * da), width * 0.5f);
    glVertex3f(r1 * cosf(a + 3 * da), r1 * sinf(a + 3 * da), -width * 0.5f);
    glNormal3f(cosf(a), sinf(a), 0.0f);
  }
  glVertex3f(r1 * cosf(0), r1 * sinf(0), width * 0.5f);
  glVertex3f(r1 * cosf(0), r1 * sinf(0), -width * 0.5f);
  glEnd();
  glShadeModel(GL_SMOOTH);
  /* cilindro de dentro */
  glBegin(GL_QUAD_STRIP);
  for (i = 0; i <= teeth; i++) {
    a = i * 2.0f * (GLfloat)M_PI / teeth;
    glNormal3f(-cosf(a), -sinf(a), 0.0f);
    glVertex3f(r0 * cosf(a), r0 * sinf(a), -width * 0.5f);
    glVertex3f(r0 * cosf(a), r0 * sinf(a), width * 0.5f);
  }
  glEnd();
}

static void draw(void) {
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glPushMatrix();
  glRotatef(view_rotx, 1.0f, 0.0f, 0.0f);
  glRotatef(view_roty, 0.0f, 1.0f, 0.0f);
  glRotatef(view_rotz, 0.0f, 0.0f, 1.0f);

  glPushMatrix();
  glTranslatef(-3.0f, -2.0f, 0.0f);
  glRotatef(angle, 0.0f, 0.0f, 1.0f);
  glCallList(gear1);
  glPopMatrix();

  glPushMatrix();
  glTranslatef(3.1f, -2.0f, 0.0f);
  glRotatef(-2.0f * angle - 9.0f, 0.0f, 0.0f, 1.0f);
  glCallList(gear2);
  glPopMatrix();

  glPushMatrix();
  glTranslatef(-3.1f, 4.2f, 0.0f);
  glRotatef(-2.0f * angle - 25.0f, 0.0f, 0.0f, 1.0f);
  glCallList(gear3);
  glPopMatrix();
  glPopMatrix();

  /* texto em coordenadas de tela */
  glDisable(GL_LIGHTING);
  glMatrixMode(GL_PROJECTION);
  glPushMatrix();
  glLoadIdentity();
  gluOrtho2D(0, glutGet(GLUT_WINDOW_WIDTH), 0, glutGet(GLUT_WINDOW_HEIGHT));
  glMatrixMode(GL_MODELVIEW);
  glPushMatrix();
  glLoadIdentity();
  glColor3f(1, 1, 0.3f);
  glRasterPos2f(10, glutGet(GLUT_WINDOW_HEIGHT) - 20);
  glutBitmapString(GLUT_BITMAP_8_BY_13, (const unsigned char*)"OpenGL no SODOS (TinyGL)");
  glRasterPos2f(10, 10);
  glutBitmapString(GLUT_BITMAP_8_BY_13, (const unsigned char*)fps_text);
  glPopMatrix();
  glMatrixMode(GL_PROJECTION);
  glPopMatrix();
  glMatrixMode(GL_MODELVIEW);
  glEnable(GL_LIGHTING);

  glutSwapBuffers();

  frames++;
  {
    int t = glutGet(GLUT_ELAPSED_TIME);
    if (t - t0 >= 2000) {
      float fps = frames * 1000.0f / (t - t0);
      snprintf(fps_text, sizeof fps_text, "%.1f FPS", fps);
      t0 = t;
      frames = 0;
    }
  }
}

static void idle(void) {
  angle = glutGet(GLUT_ELAPSED_TIME) * 0.07f; /* 70 graus por segundo */
  glutPostRedisplay();
}

static void key(unsigned char k, int x, int y) {
  (void)x; (void)y;
  if (k == 'z') view_rotz += 5.0f;
  else if (k == 'Z') view_rotz -= 5.0f;
  else if (k == 27) glutLeaveMainLoop();
}

static void special(int k, int x, int y) {
  (void)x; (void)y;
  if (k == GLUT_KEY_UP) view_rotx += 5.0f;
  else if (k == GLUT_KEY_DOWN) view_rotx -= 5.0f;
  else if (k == GLUT_KEY_LEFT) view_roty += 5.0f;
  else if (k == GLUT_KEY_RIGHT) view_roty -= 5.0f;
}

static void reshape(int w, int h) {
  GLfloat hh = (GLfloat)h / (GLfloat)w;
  glViewport(0, 0, w, h);
  glMatrixMode(GL_PROJECTION);
  glLoadIdentity();
  glFrustum(-1.0, 1.0, -hh, hh, 5.0, 60.0);
  glMatrixMode(GL_MODELVIEW);
  glLoadIdentity();
  glTranslatef(0.0f, 0.0f, -40.0f);
}

static void init(void) {
  static GLfloat pos[4] = {5.0f, 5.0f, 10.0f, 0.0f};
  static GLfloat red[4] = {0.8f, 0.1f, 0.0f, 1.0f};
  static GLfloat green[4] = {0.0f, 0.8f, 0.2f, 1.0f};
  static GLfloat blue[4] = {0.2f, 0.2f, 1.0f, 1.0f};

  glLightfv(GL_LIGHT0, GL_POSITION, pos);
  glEnable(GL_CULL_FACE);
  glEnable(GL_LIGHTING);
  glEnable(GL_LIGHT0);
  glEnable(GL_DEPTH_TEST);
  glClearColor(0.05f, 0.08f, 0.13f, 1.0f);

  gear1 = glGenLists(1);
  glNewList(gear1, GL_COMPILE);
  glMaterialfv(GL_FRONT, GL_AMBIENT_AND_DIFFUSE, red);
  gear(1.0f, 4.0f, 1.0f, 20, 0.7f);
  glEndList();

  gear2 = glGenLists(1);
  glNewList(gear2, GL_COMPILE);
  glMaterialfv(GL_FRONT, GL_AMBIENT_AND_DIFFUSE, green);
  gear(0.5f, 2.0f, 2.0f, 10, 0.7f);
  glEndList();

  gear3 = glGenLists(1);
  glNewList(gear3, GL_COMPILE);
  glMaterialfv(GL_FRONT, GL_AMBIENT_AND_DIFFUSE, blue);
  gear(1.3f, 2.0f, 0.5f, 10, 0.7f);
  glEndList();

  glEnable(GL_NORMALIZE);
}

int main(int argc, char** argv) {
  glutInit(&argc, argv);
  glutInitDisplayMode(GLUT_RGB | GLUT_DOUBLE | GLUT_DEPTH);
  glutInitWindowSize(640, 480);
  glutCreateWindow("Gears - OpenGL do SODOS");
  init();
  glutDisplayFunc(draw);
  glutReshapeFunc(reshape);
  glutKeyboardFunc(key);
  glutSpecialFunc(special);
  glutIdleFunc(idle);
  glutMainLoop();
  return 0;
}
