# opengl32.dll no WINE do SODOS

Programas OpenGL de Windows (32 e 64 bits) rodam no WINE do SODOS com
desenho por software. O primeiro alvo foi o AssaultCube 1.2.0.2 (Windows,
32 bits): em 06/12/2026 ele abriu, carregou mapas e rodou uma partida contra
bots a 37–110 FPS em 800x600.

![AssaultCube no WINE](../../develop/opengl/assaultcube-wine.png)

## Peças

| Arquivo | O que faz |
|---|---|
| `src13/libs/tinygl/` | TinyGL (C-Chads, licença estilo zlib), copiado de `develop/opengl/tinygl` com as mudanças do SODOS: `zmath.c` (o cc não aceita literal composto), `zraster.c` (glRasterPos calcula a matriz na hora), `init.c`/`zgl.h` (`TGL_SODOS_CTX`: o contexto vem de `ogl_ctx()`) e `glcompat.c` (glOrtho, glColor3ub...) |
| `wine/dll/ogl.c` | `wgl*`, formato de pixel do gdi32 (`ChoosePixelFormat`, `SetPixelFormat`, `DescribePixelFormat`), `SwapBuffers`, `WindowFromDC` e as `gl*` que precisam de tradução: texturas, vertex arrays, `glGet*`, estados aceitos e ignorados |
| `wine/dll/ogl_gen.c` | gerado por `wine/scripts/genogl.py`: um envelope `WINAPI` por função do gl.h do Windows (183 chamam o TinyGL, inclusive as variantes `glVertex3d`, `glColor4ubv`...; 79 são stubs que avisam uma vez no log) |
| `wine/dll/oglu.c` | glu32: perspectiva, `gluLookAt`, `gluProject`/`UnProject`, `gluBuild2DMipmaps`, `gluScaleImage`, quádricas |
| `wine/tests32/gltest32.c` | teste: cubo com luz, textura com furos de alfa, vertex arrays com cor em bytes |

## Como funciona

- **Contexto por processo.** Os dados do WINE.DLL são compartilhados entre os
  processos. O contexto atual fica em `wp()->ogl` (campo novo no fim da
  `struct wproc`), e a memória do TinyGL vem do heap do processo
  (`-Dmalloc=ogl_malloc` no Makefile).
- **Quadro.** O TinyGL desenha num ZBuffer do tamanho do cliente da janela.
  O `SwapBuffers` copia esse quadro para a superfície da janela do WINE e
  chama `win_canvas_redraw`; o laço de mensagens do programa manda o quadro
  ao WIN. Quando a janela muda de tamanho, o ZBuffer acompanha no quadro
  seguinte (e sai zerado: um jogo que só desenha na viewport deixava lixo
  na borda).
- **Texturas.** O TinyGL só aceita RGB de 8 bits e reescala tudo para
  256x256. O `ogl.c` converte RGBA, BGRA, BGR, luminância e alfa. O pixel
  com alfa < 128 vira a cor `0xFF00FF`, que o TinyGL não desenha
  (`TGL_FEATURE_NO_DRAW_COLOR`): é o teste de alfa das grades e da
  vegetação. Uma cópia em tamanho original fica guardada para o
  `glTexSubImage2D`.
- **Vertex arrays.** Os do TinyGL só aceitam float. O `ogl.c` guarda os
  ponteiros e desenha em modo imediato (`glDrawArrays`, `glDrawElements`,
  `glArrayElement`), aceitando cor em `GL_UNSIGNED_BYTE`.
- **O que é ignorado.** Névoa, stencil, scissor, `glDepthFunc` (o Z é sempre
  `GL_LESS` de 16 bits), largura de linha, multitextura e extensões (o
  `wglGetProcAddress` devolve 0 e o programa usa o caminho do GL 1.1).

## O que o AssaultCube pediu além do OpenGL

Tudo isso entrou no WINE.DLL junto com a opengl32:

- `timeSetEvent`/`timeKillEvent`/`timeGetDevCaps` (sys.c): sem eles a SDL 1.2
  não inicia. Uma thread por timer; a tabela é compartilhada, então cada
  timer guarda o pid do dono.
- `WSAStartup` devolve a versão pedida (até 2.2): a ENet pede 1.1 e recusava
  o 2.2 fixo.
- dsound mínima (sys.c + ordinais em compat.c): diz "sem placa". O OpenAL
  Soft desiste do som e o jogo segue mudo.
- No WINE32: `ucrt.c` também compilado em i386 e posto por último na lista
  de tabelas (só completa o que falta: `fopen`/`fread`/`fseek` do msvcrt
  que a SDL e a libpng usam), com `_setjmp`/`longjmp` de x86; átomos locais
  por processo (`AddAtomA`/`FindAtomA`/`GetAtomNameA`, para o runtime antigo
  do mingw); `ToAsciiEx`, `ToUnicode`, `MapVirtualKeyExA`; `_pctype`,
  `_isctype` e `gmtime` de 32 bits.

## Instalação do AssaultCube

O instalador oficial (NSIS, 47 MB, `D:\TEMP\assaultcube`) foi extraído com o
7z em `D:\WINE\APPS\AssaultCube`. O `bin_win32\OpenAL32.dll` é a cópia do
OpenAL Soft que vem junto (`openal32_RemoveThisPart...dll`).

```
D:\WINE\APPS\AssaultCube\RODAAC.BAT    joga (log em D:\TEMP\AC.LOG)
D:\WINE\APPS\AssaultCube\RODAACT.BAT   com WINE32TRACE=1 (lento)
D:\WINE\APPS\AssaultCube\RODAACD.BAT   com WINEDEBUG=2
```

O `SET` do SODOS vale para o sistema todo: os `.BAT` deixam
`WINE32TRACE=0` e `WINEDEBUG=0` de volta.

## Entrada e tela cheia (06/12, noite)

- **Travava ao clicar/atirar:** a SDL 1.2 com o rato preso (mira) lê o
  cursor, gera movimento e centraliza com `SetCursorPos`. Com o
  `SetCursorPos` vazio, cada `SDL_PollEvent` gerava outro evento e o jogo
  nunca saía do laço de eventos. Agora o `SetCursorPos` guarda a diferença
  por processo e o `GetCursorPos` responde a posição pedida (user.c).
- **Teclas:** sem modo cru o WIN só manda "tecla digitada" e o WINE fazia
  KEYDOWN+KEYUP no mesmo instante (segurar W não andava). Quem faz
  `wglMakeCurrent` ganha `k_gui_raw(1)`: scancodes com apertar e soltar
  viram `WM_KEYDOWN`/`WM_KEYUP`/`WM_CHAR` e os botões do rato vêm no MOVE.
  Nesse modo o PrtSc vai para o jogo (use o `prtsc` da API).
- **Tela cheia:** `ChangeDisplaySettings` com `CDS_FULLSCREEN` maximiza a
  janela do WIN (`k_gui_max`); `EnumDisplaySettingsA` lista modos. O
  `SwapBuffers` escala a viewport do jogo para o tamanho da janela
  (vizinho mais próximo, proporção mantida). `RODAACTC.BAT` abre com `-t1`.
- **Perfil:** só o processo que grava no `WINEAPPDATA` salva o
  `WINEAPPSAVE` (antes o jogo regravava os 48 MB do perfil do Claude a cada
  minuto).

## Limites e pendências

- Sem som (falta um backend de áudio no winmm/dsound).
- O mouse "preso" do jogo (mira) não funciona bem: a SDL centraliza o cursor
  com `SetCursorPos` e lê o deslocamento. Nos menus, use o teclado (setas e
  Enter).
- Profundidade de 16 bits: z-fighting em mapas grandes.
- Um contexto por vez por processo (o `wglShareLists` só diz que sim).
- Os programas de 32 bits que já rodavam (Lucrativo, IBOConsole) não foram
  testados de novo depois das mudanças no WINE32.
