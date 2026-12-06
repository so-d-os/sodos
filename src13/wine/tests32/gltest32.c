/* gltest32.c - teste da opengl32/glu32 do WINE do SODOS (ogl.c, oglu.c).
 * i686-w64-mingw32-gcc -O2 -o GLTEST32.EXE gltest32.c -lopengl32 -lglu32 -lgdi32 -mwindows
 * Um cubo com luz e textura (com furos de alfa) desenhado por vertex arrays,
 * um chao em glBegin/glEnd e o FPS no titulo. Esc fecha. */
#include <windows.h>
#include <GL/gl.h>
#include <GL/glu.h>
#include <stdio.h>

static HDC dc;
static int win_w = 640, win_h = 480, running = 1;

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_SIZE:
      win_w = LOWORD(l);
      win_h = HIWORD(l);
      if (win_h < 1) win_h = 1;
      glViewport(0, 0, win_w, win_h);
      return 0;
    case WM_KEYDOWN:
      if (w == VK_ESCAPE) PostQuitMessage(0);
      return 0;
    case WM_CLOSE:
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcA(h, m, w, l);
}

static const float cube_v[] = {
    -1, -1, 1, 1, -1, 1, 1, 1, 1, -1, 1, 1,     /* frente */
    1, -1, -1, -1, -1, -1, -1, 1, -1, 1, 1, -1, /* tras */
    -1, -1, -1, -1, -1, 1, -1, 1, 1, -1, 1, -1, /* esquerda */
    1, -1, 1, 1, -1, -1, 1, 1, -1, 1, 1, 1,     /* direita */
    -1, 1, 1, 1, 1, 1, 1, 1, -1, -1, 1, -1,     /* cima */
    -1, -1, -1, 1, -1, -1, 1, -1, 1, -1, -1, 1, /* baixo */
};
static const float cube_n[] = {
    0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0, 0, -1,
    -1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0,
    0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0,
};
static float cube_t[48];
static unsigned char cube_c[96];

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
  WNDCLASSA wc;
  HWND hw;
  HGLRC rc;
  PIXELFORMATDESCRIPTOR pfd;
  GLuint tex;
  unsigned char img[64 * 64 * 4];
  int x, y, i, frames = 0;
  DWORD t0, tl;
  MSG msg;
  float ang = 0;
  (void)prev; (void)cmd;

  memset(&wc, 0, sizeof wc);
  wc.style = CS_OWNDC;
  wc.lpfnWndProc = wndproc;
  wc.hInstance = inst;
  wc.lpszClassName = "GLTEST32";
  wc.hCursor = LoadCursor(0, IDC_ARROW);
  RegisterClassA(&wc);
  hw = CreateWindowA("GLTEST32", "GLTEST32 - opengl32 do SODOS", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 656,
                     519, 0, 0, inst, 0);
  dc = GetDC(hw);
  memset(&pfd, 0, sizeof pfd);
  pfd.nSize = sizeof pfd;
  pfd.nVersion = 1;
  pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
  pfd.cColorBits = 32;
  pfd.cDepthBits = 24;
  SetPixelFormat(dc, ChoosePixelFormat(dc, &pfd), &pfd);
  rc = wglCreateContext(dc);
  if (!rc || !wglMakeCurrent(dc, rc)) {
    MessageBoxA(hw, "wglCreateContext/wglMakeCurrent falhou", "GLTEST32", 0);
    return 1;
  }
  ShowWindow(hw, show);

  /* textura xadrez com um furo transparente no meio de cada casa */
  for (y = 0; y < 64; y++)
    for (x = 0; x < 64; x++) {
      unsigned char* p = img + (y * 64 + x) * 4;
      int on = ((x / 16) + (y / 16)) & 1, dx = x % 16 - 8, dy = y % 16 - 8;
      p[0] = on ? 240 : 40;
      p[1] = on ? 200 : 90;
      p[2] = on ? 60 : 200;
      p[3] = dx * dx + dy * dy < 9 ? 0 : 255;
    }
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  gluBuild2DMipmaps(GL_TEXTURE_2D, GL_RGBA, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, img);

  for (i = 0; i < 24; i++) {
    cube_t[i * 2] = (i % 4 == 1 || i % 4 == 2) ? 1.0f : 0.0f;
    cube_t[i * 2 + 1] = (i % 4 >= 2) ? 1.0f : 0.0f;
    cube_c[i * 4] = (unsigned char)(128 + (i * 37) % 128);
    cube_c[i * 4 + 1] = (unsigned char)(128 + (i * 71) % 128);
    cube_c[i * 4 + 2] = (unsigned char)(128 + (i * 13) % 128);
    cube_c[i * 4 + 3] = 255;
  }

  glEnable(GL_DEPTH_TEST);
  glEnable(GL_CULL_FACE);
  glEnable(GL_LIGHTING);
  glEnable(GL_LIGHT0);
  glEnable(GL_COLOR_MATERIAL);
  glClearColor(0.08f, 0.10f, 0.16f, 1);
  {
    GLfloat lp[4] = {3, 4, 5, 1};
    glLightfv(GL_LIGHT0, GL_POSITION, lp);
  }

  t0 = tl = GetTickCount();
  while (running) {
    while (PeekMessageA(&msg, 0, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) running = 0;
      TranslateMessage(&msg);
      DispatchMessageA(&msg);
    }
    if (!running) break;
    ang = (GetTickCount() - t0) * 0.05f;

    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(55, (double)win_w / win_h, 0.5, 100);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    gluLookAt(0, 2.5, 6, 0, 0, 0, 0, 1, 0);

    /* chao */
    glDisable(GL_TEXTURE_2D);
    glBegin(GL_QUADS);
    glNormal3f(0, 1, 0);
    glColor3ub(40, 120, 60);
    glVertex3f(-5, -1.5f, 5);
    glVertex3f(5, -1.5f, 5);
    glVertex3f(5, -1.5f, -5);
    glVertex3f(-5, -1.5f, -5);
    glEnd();

    /* cubo por vertex arrays */
    glPushMatrix();
    glRotated(ang, 0.3, 1, 0.2);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, tex);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, cube_v);
    glNormalPointer(GL_FLOAT, 0, cube_n);
    glTexCoordPointer(2, GL_FLOAT, 0, cube_t);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, cube_c);
    glDrawArrays(GL_QUADS, 0, 24);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    glPopMatrix();

    SwapBuffers(dc);
    frames++;
    if (GetTickCount() - tl >= 1000) {
      char t[128];
      sprintf(t, "GLTEST32 - %d FPS - %s", frames, (const char*)glGetString(GL_RENDERER));
      SetWindowTextA(hw, t);
      frames = 0;
      tl = GetTickCount();
    }
  }
  wglMakeCurrent(0, 0);
  wglDeleteContext(rc);
  ReleaseDC(hw, dc);
  return 0;
}
