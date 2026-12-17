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

## Som, menu e mira (16/12)

- **Som:** o OpenAL Soft do jogo só toca pelo DirectSound. O `dsound.c`
  (WINE e WINE32) implementa `IDirectSound8`, `IDirectSoundBuffer8` e
  `IDirectSoundNotify` com uma thread de mistura por aparelho: lê cada buffer
  tocando a partir do cursor de reprodução, converte para 48 kHz, soma com
  volume e pan e manda ao `k_audio_write` (como o `wasapi.c`). O console do
  jogo mostra `Sound: DirectSound Software / OpenAL Soft`.
- **Rato no quadro escalado:** com a janela maior que a imagem do jogo
  (1024x768 esticado para 1920x1040) o `SwapBuffers` guarda a escala na
  `wgui` (`glm_*`), e o `user.c` converte as mensagens do rato, o
  `GetCursorPos` e o `SetCursorPos` para as coordenadas do jogo.
- **Seta do WIN por cima do jogo:** a SDL esconde o cursor
  (`SetCursor(NULL)`) e o recentraliza. O `SetCursor(NULL)`/`ShowCursor(FALSE)`
  pedem `SETA_NADA` ao WIN, e o `SetCursorPos` leva a seta de verdade de volta
  ao centro quando ela se afasta mais de 1/4 da janela (`k_gui_warp`). Os dois
  precisam do kernel 523; antes a seta continua aparecendo e, solta, chega à
  borda da tela (a mira para de virar).

- **Barra do menu:** o jogo a desenha escurecendo o fundo
  (`glBlendFunc(GL_ZERO, GL_ONE_MINUS_SRC_COLOR)`, cor 0,5). O TinyGL só
  conhecia esse fator na fonte e no lugar do valor; agora `tgl_bmul`
  (`libs/tinygl/include/zbuffer.h`) multiplica por canal os fatores de cor
  (`ZERO`, `ONE`, `SRC_COLOR`, `DST_COLOR` e os `ONE_MINUS_*`). Os de alfa
  continuam como `GL_ONE`: as texturas não guardam alfa.
- **WINE32:** o `k_dl_sym` de 32 bits só acha o que está na lista do
  `scripts/genwow.py`; `k_gui_cursor` e `k_gui_warp` entraram no `EXTRA`.

## Limites e pendências
- Profundidade de 16 bits: z-fighting em mapas grandes.
- Um contexto por vez por processo (o `wglShareLists` só diz que sim).
- Os programas de 32 bits que já rodavam (Lucrativo, IBOConsole) não foram
  testados de novo depois das mudanças no WINE32.

## Pela placa, 64 bits: plano (levantamento de 2026-12-07)

Objetivo: programas OpenGL do Windows de 64 bits desenharem na RX 570 pelo
radeonsi, o mesmo Mesa da G3/G4 (`docs/GPU.md`), e o TinyGL continuar
como está quando não houver placa. Os de 32 bits (o AssaultCube) ficam para
depois: o Mesa é de 64 bits e os BOs ficam acima de 4 GB.

### O nome continua opengl32

No Windows de 64 bits a DLL também se chama `opengl32.dll` (a de 64 bits
fica no `System32`), e é esse nome que os EXEs importam. As exportações
continuam no `WINE.DLL` (`"opengl32"` na lista do `tables.c`). O que é novo
é um módulo do SODOS com o Mesa, `OGLRSI.SO`, que o `WINE.DLL` só carrega
quando vai usar a placa.

| Peça | O que faz |
|---|---|
| `WINE.DLL` (`ogl.c`) | escolhe o caminho no `wglCreateContext`: placa ou TinyGL. As exportações `gl*` do GL 1.1 desviam para o módulo quando o contexto atual **do thread** é da placa |
| `OGLRSI.SO` | `.so` ELF do port (`SODOS_DYNAMIC`, `libs/dso`): o Mesa com radeonsi e llvmpipe (o objeto da G4a), a ponte `wgl_sodos.c` e os envelopes ms_abi -> SysV gerados do `gl.xml`. A ponte pega o EGL e o GL pelo `sodos_mesa_eglGetProcAddress`, o único símbolo global do objeto |
| `libc.so.6`, `libc++.so.1` | as de `D:\LIB`, que o kernel carrega junto |

O quadro: o programa desenha num pbuffer EGL do tamanho do cliente da
janela; o `SwapBuffers` lê o quadro (BGRA) para a superfície da janela do
WINE e chama `win_canvas_redraw`, como hoje; o WIN compõe e o `AMDGFX`
apresenta.

### Os pontos difíceis

1. **TLS num processo do WINE.** O Mesa usa `__thread` (despacho do GL,
   contexto atual) no modelo initial-exec (`%fs`). O kernel recusa `.so`
   com TLS num processo sem executável ELF (`tls_assign` em `kernel/elf.c`:
   "TLS exige executavel ELF"), e o processo do WINE é um PE. Os threads do
   WINE x64 não usam o FS (o TEB fica no GS), mas o FS deles não aponta para
   um bloco do módulo (o `mod_exec` aponta o FS para o `mod_tls_block` do
   kernel, compartilhado). Correção: o kernel dá ao processo sem ELF uma
   área de TLS estática (os 64 KB de `TLS_SURPLUS`); a `libc.so.6`
   (`sodos_tls.c`, variante dinâmica, que hoje tira o tamanho do
   `K_DL_EXE`) passa a usar esse tamanho; e o módulo instala o bloco do
   thread (`k_thread_tls`) na primeira vez que o thread fica com um contexto
   da placa. Thread sem bloco nunca entra no Mesa: a exportação do WINE
   confere antes.
2. **Protocolo de chamada.** O programa chama com o ms_abi e o Mesa espera
   o SysV. Cada função ganha um envelope (o gcc converte os argumentos,
   inclusive float e double). As 336 do GL 1.1 já têm envelope no
   `ogl_gen.c`; as extensões, pedidas pelo `wglGetProcAddress`, precisam de
   um envelope por comando do `gl.xml` (~3000), gerado como o
   `genogl.py`. Comando que o Mesa não tem: `wglGetProcAddress` devolve 0.
   Ponteiro de função do programa que o Mesa chama de volta
   (`glDebugMessageCallback`) precisa do caminho contrário (SysV ->
   ms_abi). Até isso estar coberto, `mesa_glthread=false`: tudo roda no
   thread do programa.
3. **Buffer de trás.** No `platform_surfaceless.c` do Mesa 25.0.7 o
   pbuffer só tem buffer da frente (o comentário perto da linha 80 explica),
   então o `glDrawBuffer(GL_BACK)` que muitos programas chamam daria erro.
   Um patch pequeno do port, como o `mesa-0003`, dá ao pbuffer um buffer de
   trás e uma config com double buffer.
4. **Limites do `AMDGFX`.** 512 BOs e 2.048 mapeamentos no sistema inteiro
   (`G3_MAX`, `G3_MAPS` no `drivers/amdgop/gfx8.c`). Um jogo com centenas de
   texturas passa disso.
5. **Tamanho.** O objeto do Mesa com o LLVM tem ~160 MB e cada programa GL
   carrega o seu. O Mesa 25.0.7 exige o LLVM para o radeonsi (`meson.build`),
   mesmo com os shaders no ACO.

### Etapas

| # | O que | Onde | Teste |
|---|---|---|---|
| O1 | TLS de `.so` em processo sem executável ELF: área estática no kernel, `sodos_tls.c` dinâmico sem `K_DL_EXE`, bloco por thread instalado pelo módulo | `kernel/elf.c`, `firefox/sodos/port/sodos_tls.c` | QEMU: `.so` de teste com `__thread`, `pthread_create`, `malloc` e construtor, aberta pelo `WINE.DLL` num processo PE x64 e usada por dois threads do Windows |
| O2 | `OGLRSI.SO`: o objeto da G4a ligado como `.so` (primeiro o não-PIC com `-z notext`, que o `gnu_link_dyn` já passa; recompilar o LLVM com PIC só se o carregador recusar), a ponte `wgl_sodos.c` (iniciar, contexto, pbuffer, quadro, thread), o gerador dos envelopes e o patch do pbuffer | `firefox/sodos/mesa/`, `build-mesa.sh` | QEMU com o llvmpipe: contexto, desenho e leitura do pbuffer |
| O3 | `ogl.c`: escolha do caminho (`SET WINEGL=auto\|placa\|mesa\|tinygl`; `auto` = placa só com o `AMDGFX` ativo pelo `k_gpu`, o mesmo teste do `GfxInfo`, e um `GL_RENDERER` que não seja o llvmpipe); contexto atual por thread; formatos de pixel de verdade; `wglGetProcAddress` pela tabela do módulo; `WGL_ARB_extensions_string`, `_pixel_format`, `_create_context` (+ `_profile`) e `WGL_EXT_swap_control`; `wglShareLists` na criação do contexto | `wine/dll/ogl.c`, `wine/scripts/genogl.py` | junto com a O5 |
| O4 | `SwapBuffers`: leitura do pbuffer direto para a superfície quando o tamanho bate; tela cheia com a escala de hoje; janela de outro tamanho = pbuffer novo. Sem mexer no estado do programa (contexto próprio para a leitura, ou salvar e voltar o estado de leitura) | `ogl.c`, `wgl_sodos.c` | junto com a O5 |
| O5 | `gltest64` (o `gltest32` em 64 bits) e um teste de GL 3.3 core (`wglCreateContextAttribsARB`, VAO, VBO, shader, pixels conferidos) | `wine/tests/` | QEMU com `SET WINEGL=mesa` (o caminho inteiro, no llvmpipe) e o PC com a RX 570 |
| O6 | Um programa de verdade de 64 bits, de preferência com SDL2 (que usa os `WGL_ARB_*`); subir `G3_MAX`/`G3_MAPS` se ele passar | `drivers/amdgop/gfx8.c` | PC |
| O7 | Depois: leitura assíncrona (PBO), cópia da VRAM pela SDMA (G4d), callbacks e `glthread`, 32 bits (ponte no WINE32 com `lcall`, como os `k_*`) | | |

Sem placa (ou com `SET WINEGL=tinygl`) o `OGLRSI.SO` nem é lido do disco: o
custo para quem não usa é zero, como no resto do WINE. Com
`SET WINEGL=mesa` o llvmpipe também serve sem placa; se ele for melhor que o
TinyGL para algum programa, vira opção, mas o padrão sem placa continua
sendo o TinyGL.
