# OpenGL do SODOS

OpenGL 1.1 desenhado por software para jogos e programas 3D no WIN. A base é o
[TinyGL](https://github.com/C-Chads/tinygl) (Fabrice Bellard, Gek, C-Chads; licença
no estilo zlib). Por cima dele há um GLUT e uma GLU nossos, sobre a janela canvas
do WIN (`k_gui_*`).

| Pasta/arquivo | O que é |
|---|---|
| `tinygl/` | clone do TinyGL (fora do git do SODOS) |
| `sodos/tinygl.patch` | nossas mudanças no TinyGL: `zmath.c` (literal composto, o cc não aceita) e `zraster.c` (o `glRasterPos` usava uma matriz velha) |
| `sodos/GL/gl.h` | `tinygl.h` (o `gl.h` original) mais o que falta: `glOrtho`, `glDepthFunc`, `glColor3ub`, `glRasterPos2i`... (`glcompat.c`) |
| `sodos/GL/glu.h`, `glu.c` | `gluPerspective`, `gluLookAt`, `gluOrtho2D`, quádricas (esfera, cilindro, disco), `gluBuild2DMipmaps` |
| `sodos/GL/glut.h`, `glut.c` | janela, laço de eventos, timers, teclado (com soltar tecla), mouse, `glutGet`, `glutSwapBuffers` |
| `sodos/glutfont.c` | `glutBitmapCharacter` com a fonte 8x8 do TinyGL |
| `sodos/glutshapes.c` | cubo, esfera, toro e cone do GLUT |
| `demos/gears.c` | as engrenagens clássicas |
| `jogos/cosmic/` | Cosmic Defender, o jogo de naves do capítulo 22 do [opengl-1-tutorial](https://github.com/jameslaydigital/opengl-1-tutorial) (domínio público). Mudança nossa: as estrelas usam um gerador próprio (o original fazia `srand` a cada quadro e todo inimigo nascia no mesmo lugar) |

| `jogos/blocos3d/` | Blocos 3D, nosso Tetris em 3D: peças de cubos caem num poço de 5x5x12, e um andar cheio some. Setas movem, A/S/D giram, Espaço derruba, Z/X giram a câmera |

## Compilar (na VM)

```sh
TINYGL clonado em tinygl/ e o patch aplicado:
  git clone --depth 1 https://github.com/C-Chads/tinygl.git tinygl
  (cd tinygl && git apply ../sodos/tinygl.patch)

sh build.sh x              # GLX.LIB (gcc -mx32 -O2) + demos/GEARSX.EXE   <- rápida
sh build.sh jogo cosmic    # GLX.LIB + jogos/cosmic/COSMIC.EXE
sh build.sh                # GL.LIB pelo cc do SODOS + demos/GEARS.EXE      <- lenta
sh build.sh install        # GL.LIB e os .H em D:\GL
```

Ou, na VM, `make` (o `GNUmakefile` chama o `build.sh`): `make demos`, `make jogos`,
`make cosmic`, `make lento`, `make install`, `make clean`.

## Compilar dentro do SODOS

Com o `tinygl/` já clonado e com o patch, o `MAKE.EXE` do SODOS usa o `MAKEFILE` e o `cc`:

```
cd \source\sodos\develop\opengl
make                  biblioteca, demos\GEARS.EXE, COSMIC-C.EXE e BLOCOS-C.EXE
make gears            (ou cosmic, blocos, clean)
```

É a versão lenta, a do `cc`. Os jogos saem com `-C` no nome para não apagar os da
VM. A biblioteca sai em quatro partes (`GL1.LIB`, `GL2.LIB`, `GL3.LIB`, `GLUT.LIB`),
porque o prompt aceita no máximo 255 caracteres e 31 palavras por linha e o `LINK`
não lê lista de arquivos. O programa liga com as quatro. Os nomes `GNUmakefile` e
`MAKEFILE` são diferentes porque a FAT não distingue `Makefile` de `makefile`.

São duas versões porque o `cc` não otimiza e usa uma convenção de chamada
própria. A `GL.LIB` serve para programas do `cc` (`#include <GL/glut.h>` com
`-I D:\`), e o gears roda a uns 10 FPS em 640x480. A `GLX.LIB` é a mesma lib
feita com `gcc -mx32 -O2 -msse2`: o gears passa de 50 FPS. Ela exige que o
programa inteiro seja `gcc -mx32` e ligado com `x_crt0.o`, `LIBCX.DLL` e
`KERNEL.IMP` (veja `xjogo` no `build.sh`). Como a `LIBCX` não tem ponto
flutuante, a `GLX.LIB` leva junto `math.c`, `printf.c` e `fpconv.c` da libc,
compilados com SSE2.

## Rodar

Pelo WIN (Explorer, menu ou `command`):

```
COSMIC.EXE              janela do tamanho que o jogo pede
COSMIC.EXE -fps         mostra os quadros por segundo no título
COSMIC.EXE -res 800x533 desenha em 800x533 e escala para a janela (mais rápido)
```

A imagem é desenhada no tamanho de `glutInitWindowSize` (ou de `-res`) e
escalada para a janela, mantendo a proporção. Maximizar funciona. O teclado
vem cru (`k_gui_raw(1)`), então o jogo recebe também o soltar das teclas
(`glutKeyboardUpFunc`, `glutSpecialUpFunc`).

## Limites conhecidos (do TinyGL)

- texturas sempre reescaladas para 256x256;
- Z-buffer de 16 bits, sempre `GL_LESS` (`glDepthFunc` é ignorado);
- sem névoa, teste de alfa, scissor nem largura de linha (aceitos e ignorados);
- `glutWarpPointer` não faz nada: jogos que prendem o mouse giram, mas param na borda da janela.
