/* blocos3d.c - Tetris em 3D para o OpenGL do SODOS (GLUT + TinyGL).
 *
 * As pecas (grupos de cubos) caem num poco de 5x5x12. Um andar inteiro
 * cheio some e os de cima descem. A sombra no fundo mostra onde a peca cai.
 *
 *   Setas        movem a peca (relativo a camera)
 *   A / S / D    giram em torno de X / Y / Z
 *   Espaco       derruba          Enter   desce um degrau
 *   Z / X        giram a camera 90 graus
 *   P pausa, R recomeca, Esc sai
 *
 * Compilar: sh build.sh jogo blocos3d   (develop/opengl) */
#include <GL/glut.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define W 5
#define D 5
#define H 12
#define MAXC 4

typedef struct { int x, y, z; } cell_t;
typedef struct { const char* nome; int n; cell_t c[MAXC]; } forma_t;

static const forma_t formas[] = {
  {"barra", 4, {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {-1, 0, 0}}},
  {"quadrado", 4, {{0, 0, 0}, {1, 0, 0}, {0, 0, 1}, {1, 0, 1}}},
  {"L", 4, {{0, 0, 0}, {1, 0, 0}, {-1, 0, 0}, {1, 0, 1}}},
  {"T", 4, {{0, 0, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}}},
  {"S", 4, {{0, 0, 0}, {1, 0, 0}, {0, 0, 1}, {-1, 0, 1}}},
  {"canto", 3, {{0, 0, 0}, {1, 0, 0}, {0, 0, 1}}},
  {"tripe", 4, {{0, 0, 0}, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}}},
  {"helice", 4, {{0, 0, 0}, {1, 0, 0}, {0, 0, 1}, {1, 1, 1}}},
  {"dupla", 2, {{0, 0, 0}, {1, 0, 0}}},
};
#define NFORMAS ((int)(sizeof formas / sizeof formas[0]))

/* cor por andar (o poco fica colorido de baixo para cima) */
static const float cores[H][3] = {
  {0.20f, 0.45f, 0.95f}, {0.10f, 0.75f, 0.85f}, {0.15f, 0.80f, 0.35f}, {0.65f, 0.85f, 0.15f},
  {0.95f, 0.80f, 0.15f}, {0.95f, 0.50f, 0.10f}, {0.90f, 0.20f, 0.20f}, {0.85f, 0.20f, 0.65f},
  {0.55f, 0.30f, 0.90f}, {0.35f, 0.35f, 0.95f}, {0.70f, 0.70f, 0.75f}, {0.95f, 0.95f, 0.95f},
};

static unsigned char poco[H][D][W]; /* 0 vazio, 1 ocupado */
static cell_t peca[MAXC];           /* relativos ao pivo */
static int pn, px, py, pz, forma_atual, proxima;
static int pontos, andares, nivel = 1;
static int fim, pausa, yaw;         /* yaw: 0..3, passos de 90 graus */
static int ultimo, acumulado, flash;
static unsigned semente = 1;

static int aleat(int n) {
  semente = semente * 1103515245u + 12345u;
  return (int)((semente >> 16) % (unsigned)n);
}

static int cabe(const cell_t* c, int n, int x, int y, int z) {
  int i;
  for (i = 0; i < n; i++) {
    int cx = x + c[i].x, cy = y + c[i].y, cz = z + c[i].z;
    if (cx < 0 || cx >= W || cz < 0 || cz >= D || cy < 0) return 0;
    if (cy < H && poco[cy][cz][cx]) return 0;
  }
  return 1;
}

static void nova_peca(void) {
  int i, miny = 0;
  forma_atual = proxima;
  proxima = aleat(NFORMAS);
  pn = formas[forma_atual].n;
  for (i = 0; i < pn; i++) {
    peca[i] = formas[forma_atual].c[i];
    if (peca[i].y < miny) miny = peca[i].y;
  }
  px = W / 2;
  pz = D / 2;
  py = H - 1 - miny;
  /* pecas com altura 2 nascem um andar abaixo do topo */
  for (i = 0; i < pn; i++)
    if (py + peca[i].y >= H) py = H - 1 - peca[i].y;
  if (!cabe(peca, pn, px, py, pz)) fim = 1;
}

static void reiniciar(void) {
  memset(poco, 0, sizeof poco);
  pontos = andares = 0;
  nivel = 1;
  fim = pausa = 0;
  acumulado = 0;
  proxima = aleat(NFORMAS);
  nova_peca();
}

static void limpar_andares(void) {
  int y, x, z, feitos = 0;
  for (y = 0; y < H; y++) {
    int cheio = 1;
    for (z = 0; z < D && cheio; z++)
      for (x = 0; x < W && cheio; x++)
        if (!poco[y][z][x]) cheio = 0;
    if (!cheio) continue;
    memmove(&poco[y], &poco[y + 1], sizeof(poco[0]) * (H - 1 - y));
    memset(&poco[H - 1], 0, sizeof(poco[0]));
    feitos++;
    y--;
  }
  if (feitos) {
    static const int tab[5] = {0, 100, 300, 700, 1500};
    pontos += tab[feitos > 4 ? 4 : feitos] * nivel;
    andares += feitos;
    nivel = 1 + andares / 4;
    flash = 250;
  }
}

static void fixar(void) {
  int i;
  for (i = 0; i < pn; i++) {
    int y = py + peca[i].y;
    if (y >= H) { fim = 1; return; }
    poco[y][pz + peca[i].z][px + peca[i].x] = 1;
  }
  pontos += 5;
  limpar_andares();
  nova_peca();
}

static int descer(void) {
  if (cabe(peca, pn, px, py - 1, pz)) { py--; return 1; }
  fixar();
  return 0;
}

static void mover(int dx, int dz) {
  if (cabe(peca, pn, px + dx, py, pz + dz)) { px += dx; pz += dz; }
}

/* gira 90 graus em torno de um eixo (0 x, 1 y, 2 z); tenta empurrar 1 casa */
static void girar(int eixo) {
  cell_t t[MAXC];
  int i, k;
  static const int emp[][3] = {{0, 0, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}, {2, 0, 0}, {-2, 0, 0}, {0, 0, 2}, {0, 0, -2}};
  for (i = 0; i < pn; i++) {
    cell_t c = peca[i];
    if (eixo == 0) { t[i].x = c.x; t[i].y = -c.z; t[i].z = c.y; }
    else if (eixo == 1) { t[i].x = c.z; t[i].y = c.y; t[i].z = -c.x; }
    else { t[i].x = -c.y; t[i].y = c.x; t[i].z = c.z; }
  }
  for (k = 0; k < (int)(sizeof emp / sizeof emp[0]); k++)
    if (cabe(t, pn, px + emp[k][0], py + emp[k][1], pz + emp[k][2])) {
      memcpy(peca, t, sizeof(cell_t) * pn);
      px += emp[k][0]; py += emp[k][1]; pz += emp[k][2];
      return;
    }
}

static int altura_queda(void) {
  int y = py;
  while (cabe(peca, pn, px, y - 1, pz)) y--;
  return y;
}

/* ---------- desenho ---------- */

static void material(float r, float g, float b, float brilho) {
  GLfloat dif[4], amb[4], spec[4] = {0.5f, 0.5f, 0.5f, 1};
  dif[0] = r; dif[1] = g; dif[2] = b; dif[3] = 1;
  amb[0] = r * 0.35f; amb[1] = g * 0.35f; amb[2] = b * 0.35f; amb[3] = 1;
  glMaterialfv(GL_FRONT, GL_DIFFUSE, dif);
  glMaterialfv(GL_FRONT, GL_AMBIENT, amb);
  glMaterialfv(GL_FRONT, GL_SPECULAR, spec);
  glMaterialf(GL_FRONT, GL_SHININESS, brilho);
}

static void cubo(int x, int y, int z, float tam) {
  glPushMatrix();
  glTranslatef(x - W / 2.0f + 0.5f, y + 0.5f, z - D / 2.0f + 0.5f);
  glutSolidCube(tam);
  glPopMatrix();
}

static void linha(float x0, float y0, float z0, float x1, float y1, float z1) {
  glVertex3f(x0, y0, z0);
  glVertex3f(x1, y1, z1);
}

static void desenha_poco(void) {
  float hx = W / 2.0f, hz = D / 2.0f;
  int i;
  glDisable(GL_LIGHTING);
  glBegin(GL_LINES);
  glColor3f(0.20f, 0.32f, 0.50f);
  for (i = 0; i <= W; i++) linha(i - hx, 0, -hz, i - hx, 0, hz);          /* fundo */
  for (i = 0; i <= D; i++) linha(-hx, 0, i - hz, hx, 0, i - hz);
  glColor3f(0.14f, 0.22f, 0.36f);
  for (i = 1; i <= H; i++) {                                              /* andares */
    linha(-hx, i, -hz, hx, i, -hz);
    linha(-hx, i, -hz, -hx, i, hz);
    linha(hx, i, -hz, hx, i, hz);
    linha(-hx, i, hz, hx, i, hz);
  }
  glColor3f(0.30f, 0.45f, 0.70f);
  linha(-hx, 0, -hz, -hx, H, -hz);                                        /* quinas */
  linha(hx, 0, -hz, hx, H, -hz);
  linha(-hx, 0, hz, -hx, H, hz);
  linha(hx, 0, hz, hx, H, hz);
  glEnd();
  glEnable(GL_LIGHTING);
}

static void desenha_sombra(void) {
  int i, y = altura_queda();
  glDisable(GL_LIGHTING);
  glBegin(GL_LINES);
  glColor3f(0.9f, 0.9f, 0.9f);
  for (i = 0; i < pn; i++) {
    float x0 = px + peca[i].x - W / 2.0f, z0 = pz + peca[i].z - D / 2.0f;
    float yy = y + peca[i].y + 0.02f;
    linha(x0, yy, z0, x0 + 1, yy, z0);
    linha(x0 + 1, yy, z0, x0 + 1, yy, z0 + 1);
    linha(x0 + 1, yy, z0 + 1, x0, yy, z0 + 1);
    linha(x0, yy, z0 + 1, x0, yy, z0);
  }
  glEnd();
  glEnable(GL_LIGHTING);
}

static void texto(int x, int y, const char* s, float r, float g, float b) {
  glColor3f(r, g, b);
  glRasterPos2i(x, y);
  glutBitmapString(GLUT_BITMAP_8_BY_13, (const unsigned char*)s);
}

static void desenha_hud(int w, int h) {
  char buf[64];
  glDisable(GL_LIGHTING);
  glDisable(GL_DEPTH_TEST);
  glMatrixMode(GL_PROJECTION);
  glPushMatrix();
  glLoadIdentity();
  gluOrtho2D(0, w, 0, h);
  glMatrixMode(GL_MODELVIEW);
  glPushMatrix();
  glLoadIdentity();

  texto(16, h - 24, "BLOCOS 3D", 1, 0.85f, 0.3f);
  snprintf(buf, sizeof buf, "Pontos  %d", pontos);
  texto(16, h - 48, buf, 1, 1, 1);
  snprintf(buf, sizeof buf, "Andares %d", andares);
  texto(16, h - 64, buf, 1, 1, 1);
  snprintf(buf, sizeof buf, "Nivel   %d", nivel);
  texto(16, h - 80, buf, 1, 1, 1);
  snprintf(buf, sizeof buf, "Proxima %s", formas[proxima].nome);
  texto(16, h - 104, buf, 0.6f, 0.9f, 1);

  texto(w - 200, h - 24, "Setas  mover", 0.6f, 0.7f, 0.8f);
  texto(w - 200, h - 40, "A S D  girar", 0.6f, 0.7f, 0.8f);
  texto(w - 200, h - 56, "Espaco derrubar", 0.6f, 0.7f, 0.8f);
  texto(w - 200, h - 72, "Z X    camera", 0.6f, 0.7f, 0.8f);
  texto(w - 200, h - 88, "P pausa R de novo", 0.6f, 0.7f, 0.8f);

  if (fim) {
    texto(w / 2 - 36, h / 2 + 10, "FIM DE JOGO", 1, 0.3f, 0.3f);
    texto(w / 2 - 92, h / 2 - 14, "R para jogar de novo", 1, 1, 1);
  } else if (pausa) {
    texto(w / 2 - 24, h / 2, "PAUSA", 1, 1, 0.4f);
  }

  glPopMatrix();
  glMatrixMode(GL_PROJECTION);
  glPopMatrix();
  glMatrixMode(GL_MODELVIEW);
  glEnable(GL_DEPTH_TEST);
  glEnable(GL_LIGHTING);
}

static void display(void) {
  int x, y, z, i, w = glutGet(GLUT_WINDOW_WIDTH), h = glutGet(GLUT_WINDOW_HEIGHT);
  float ang = yaw * 90.0f;
  GLfloat luz[4] = {4, 20, 9, 1};
  if (flash > 0) glClearColor(0.18f, 0.20f, 0.28f, 1);
  else glClearColor(0.03f, 0.04f, 0.08f, 1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  glMatrixMode(GL_PROJECTION);
  glLoadIdentity();
  gluPerspective(50, (double)w / h, 1, 60);
  glMatrixMode(GL_MODELVIEW);
  glLoadIdentity();
  gluLookAt(0, H + 8, 12.5, 0, H * 0.32, 0, 0, 1, 0);
  glLightfv(GL_LIGHT0, GL_POSITION, luz); /* luz presa a camera */
  glRotatef(ang, 0, 1, 0);

  desenha_poco();

  for (y = 0; y < H; y++)
    for (z = 0; z < D; z++)
      for (x = 0; x < W; x++)
        if (poco[y][z][x]) {
          material(cores[y][0], cores[y][1], cores[y][2], 20);
          cubo(x, y, z, 0.94f);
        }

  if (!fim) {
    desenha_sombra();
    material(1.0f, 1.0f, 1.0f, 60);
    for (i = 0; i < pn; i++) {
      int cy = py + peca[i].y;
      if (cy < H + 2) cubo(px + peca[i].x, cy, pz + peca[i].z, 0.94f);
    }
  }

  desenha_hud(w, h);
  glutSwapBuffers();
}

static void idle(void) {
  int agora = glutGet(GLUT_ELAPSED_TIME), dt = agora - ultimo;
  int passo = 900 - (nivel - 1) * 80;
  ultimo = agora;
  if (passo < 120) passo = 120;
  if (flash > 0) flash -= dt;
  if (!fim && !pausa) {
    acumulado += dt;
    while (acumulado >= passo) {
      acumulado -= passo;
      descer();
      if (fim) break;
    }
  }
  glutPostRedisplay();
}

/* setas relativas a camera: a direcao "frente" muda com o yaw */
static void seta(int dx, int dz) {
  int k;
  for (k = 0; k < yaw; k++) { int t = dx; dx = -dz; dz = t; }
  mover(dx, dz);
}

static void teclado(unsigned char k, int x, int y) {
  (void)x; (void)y;
  if (k == 27) glutLeaveMainLoop();
  if (k == 'r' || k == 'R') { reiniciar(); return; }
  if (k == 'p' || k == 'P') { if (!fim) pausa = !pausa; return; }
  if (k == 'z' || k == 'Z') { yaw = (yaw + 1) & 3; return; }
  if (k == 'x' || k == 'X') { yaw = (yaw + 3) & 3; return; }
  if (fim || pausa) return;
  switch (k) {
    case 'a': case 'A': girar(0); break;
    case 's': case 'S': girar(1); break;
    case 'd': case 'D': girar(2); break;
    case ' ': while (descer()) pontos += 1; acumulado = 0; break;
    case '\r': descer(); acumulado = 0; break;
  }
}

static void especial(int k, int x, int y) {
  (void)x; (void)y;
  if (fim || pausa) return;
  if (k == GLUT_KEY_LEFT) seta(-1, 0);
  else if (k == GLUT_KEY_RIGHT) seta(1, 0);
  else if (k == GLUT_KEY_UP) seta(0, -1);
  else if (k == GLUT_KEY_DOWN) seta(0, 1);
}

int main(int argc, char** argv) {
  glutInit(&argc, argv);
  glutInitDisplayMode(GLUT_RGB | GLUT_DOUBLE | GLUT_DEPTH);
  glutInitWindowSize(800, 600);
  glutCreateWindow("Blocos 3D");

  glEnable(GL_DEPTH_TEST);
  glEnable(GL_CULL_FACE);
  glEnable(GL_LIGHTING);
  glEnable(GL_LIGHT0);
  glEnable(GL_NORMALIZE);
  {
    GLfloat amb[4] = {0.35f, 0.35f, 0.40f, 1}, dif[4] = {0.9f, 0.9f, 0.85f, 1};
    glLightfv(GL_LIGHT0, GL_AMBIENT, amb);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, dif);
  }

  semente = (unsigned)time(NULL) * 2654435761u + 7;
  reiniciar();
  ultimo = glutGet(GLUT_ELAPSED_TIME);

  glutDisplayFunc(display);
  glutIdleFunc(idle);
  glutKeyboardFunc(teclado);
  glutSpecialFunc(especial);
  glutMainLoop();
  return 0;
}
