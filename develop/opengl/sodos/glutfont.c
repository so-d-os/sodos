/* glutfont.c - texto do GLUT com a fonte 8x8 do TinyGL, na posicao de
 * glRasterPos (que vira a linha de base do caractere, como no GLUT). */
#include "zgl.h"
#include "font8x8_basic.h"

void glutBitmapCharacter(void* font, int c) {
  GLContext* ctx = gl_get_context();
  char s[2];
  int x, y, r, g, b;
  (void)font;
  if (!ctx->rasterposvalid) return;
  x = (int)ctx->rasterpos.v[0];
  y = (int)ctx->rasterpos.v[1];
  r = (int)(ctx->current_color.v[0] * 255);
  g = (int)(ctx->current_color.v[1] * 255);
  b = (int)(ctx->current_color.v[2] * 255);
  if (r < 0) r = 0; if (r > 255) r = 255;
  if (g < 0) g = 0; if (g > 255) g = 255;
  if (b < 0) b = 0; if (b > 255) b = 255;
  if (c > 32 && c < 128) {
    s[0] = (char)c;
    s[1] = 0;
    glDrawText((const GLubyte*)s, x, y - 8, (GLuint)((r << 16) | (g << 8) | b));
  }
  ctx->rasterpos.v[0] += 8;
}

int glutBitmapWidth(void* font, int c) {
  (void)font; (void)c;
  return 8;
}

void glutBitmapString(void* font, const unsigned char* s) {
  while (*s) glutBitmapCharacter(font, *s++);
}

int glutBitmapLength(void* font, const unsigned char* s) {
  int n = 0;
  (void)font;
  while (*s++) n += 8;
  return n;
}

/* Fonte de traco: desenha o caractere 8x8 como quadradinhos de 100/8
 * unidades (a altura do GLUT_STROKE_ROMAN e ~100). */
void glutStrokeCharacter(void* font, int c) {
  (void)font;
  if (c > 32 && c < 128) {
    int row, col;
    glBegin(GL_QUADS);
    for (row = 0; row < 8; row++)
      for (col = 0; col < 8; col++)
        if (font8x8_basic[c][row] & (1 << col)) {
          GLfloat x0 = col * 12.5f, y0 = (7 - row) * 12.5f;
          glVertex2f(x0, y0);
          glVertex2f(x0 + 12.5f, y0);
          glVertex2f(x0 + 12.5f, y0 + 12.5f);
          glVertex2f(x0, y0 + 12.5f);
        }
    glEnd();
  }
  glTranslatef(104.76f, 0, 0);
}

int glutStrokeWidth(void* font, int c) {
  (void)font; (void)c;
  return 105;
}
