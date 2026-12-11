# Interface: tema "vidro escuro"

Redesign do desktop no estilo do mockup aprovado (2026-11): fundo escuro,
cantos arredondados e texto claro sobre paineis. Primeira etapa concluida.

![Desktop com a barra nova](img/ui-desktop.png)

![Menu Iniciar e submenu](img/ui-submenu.png)

## Cores do tema (`video/visual.c`)

| Constante | Valor | Uso |
|---|---|---|
| `UI_BAR` | `0x0B1522` | barra de tarefas |
| `UI_PANEL` | `0x101C2B` | menu Iniciar, submenu, menu de contexto |
| `UI_TITLE_A` | `0x16283E` | barra de titulo da janela ativa |
| `UI_TITLE_I` | `0x1B2230` | janela sem foco |
| `UI_TEXT` | `0xE8F0FA` | texto principal |
| `UI_DIM` | `0x93A8C4` | texto secundario (data, setas) |
| `UI_ACCENT` | `0x2F80D0` | logo "S", item em destaque |
| `UI_BORDER` | `0x2E4A6C` | contornos de 1px |
| `UI_RADIUS` | `8` | raio dos cantos |

## TEMA.SET: temas XP e Glasses (2026-12-04)

Um tema pode trazer `TEMA.SET` em vez de `TEMA.CFG`, ou alem dele: o WIN le o
`.CFG` e depois o `.SET`, que manda no que repetir. Cada linha e
`SET CHAVE=VALOR`, como no AUTOEXEC; `REM`, `;` e `#` sao comentario, e o `_` da
chave e ignorado (`BARRA_TRANSPARENCIA` = `barratransparencia`). As cores
aceitam `RRGGBB`, `#RRGGBB` ou um nome: AZUL, AZULCLARO, AZULESCURO, VERDE,
VERDECLARO, VERDEESCURO, BRANCO, PRETO, CINZA, CINZACLARO, CINZAESCURO, PRATA,
GRAFITE, VERMELHO, LARANJA, AMARELO, BEGE, ROXO, VIDRO e VIDROESCURO. As
chaves antigas continuam valendo; estas sao as novas:

| Chave | Exemplo | O que faz |
|---|---|---|
| `BARRA_TRANSPARENCIA` | `10%` | transparencia da barra de tarefas (0% = opaca) |
| `BARRA2` | `1E52C8` | cor de baixo da barra, em degrade a partir de `BARRA` |
| `BARRA_TEXTO`, `BARRA_FRACO` | `BRANCO` | texto da barra (relogio, data), sem mudar o do menu |
| `INICIAR`, `INICIAR2` | `VERDE` | cor do botao Iniciar (com `INICIAR2`, em degrade) |
| `INICIAR_TEXTO` | `BRANCO` | fonte do botao Iniciar |
| `INICIAR_ROTULO` | `SODOS` | texto dentro do botao, no lugar do "S" (sai o "SODOS" ao lado) |
| `TITULO2`, `TITULOIN2` | `0050E0` | cor de baixo da barra de titulo (ativa / sem foco), em degrade |
| `TITULO_TRANSPARENCIA` | `15%` | barra de titulo translucida (`TITULOALFA` = o mesmo em 0..255) |
| `PAINEL_TRANSPARENCIA` | `5%` | o mesmo que `PAINELALFA`, em % |
| `ICONESDE` | `MODERNO` | usa os icones da pasta de outro tema |
| `PRATO=VIDRO` | | fundo dos icones de vidro: o que esta atras, borrado (caixa 2x nos dois eixos), cor mais viva, brilho em cima, fio de luz na borda e sombra macia |
| `PRATO_COR`, `PRATO_TRANSPARENCIA` | `BRANCO`, `65%` | veu do vidro do prato (sem eles: branco, 75%) |
| `BORDA_VIDRO` | `4` | moldura de vidro de N px (ate 12) em volta das janelas, na cor do fim do degrade do titulo e com a transparencia dele |

A moldura fica por fora do retangulo da janela: o titulo cresce N px para
cada lado e as laterais e a base ganham uma faixa, entao clique, tamanho e
coordenadas dos programas nao mudam. Maximizada, a janela fica sem moldura.
Enquanto a janela e arrastada, a moldura some (a foto do arrasto e so o
retangulo da janela) e volta ao soltar. Clique na moldura vai para o que esta
atras.

Temas que vem com o sistema: XPLIGHT, XPDARK, GLASSESLIGHT e GLASSESDARK.
Para testar um TEMA.SET editado sem abrir a janela: `TEMAAPL XPLIGHT` (ou so
`TEMAAPL` para reler o tema em uso). Ele nao grava a escolha no
`D:\SODOS\TEMA.CFG`; isso continua com o TEMAS.EXE.
Com o titulo translucido, o redesenho parcial de uma janela (`wm_present_win`)
so copia o corpo dela: a barra misturaria de novo sobre ela mesma e ficaria
mais opaca a cada tecla. Em 8bpp tudo fica opaco.

## Funcoes novas

- `fill_rect_a(x,y,w,h,cor,alfa)` — retangulo com mistura alfa sobre o que ja
  esta na tela (alfa 255 = opaco). Usa a mesma convencao de cor do `fill_rect`
  (palavra `PIXA`: `0xFF_BB_GG_RR`).
- `round_rect(x,y,w,h,raio,cor,alfa)` / `fill_round(...)` — cantos arredondados,
  raio em pixels (calculado por arcos de circunferencia, sem tabela).
- `round_frame(...)` — contorno de 1px (sem tocar no miolo).
- `draw_text_t(px,py,texto,cor,escala)` — texto **sem** pintar o fundo do glifo,
  para desenhar sobre vidro/papel de parede. O `draw_string_scaled` antigo pinta
  o fundo (necessario nos apps de console) e continua igual.

## O que ja esta no novo estilo

- **Barra de tarefas**: fundo escuro, botao "S" (abre o menu Iniciar), marca
  `SODOS` e **data/hora** a direita (`rtc_date`/`rtc_time`, mes em portugues).
- **Menu Iniciar**: painel escuro, itens com texto claro, destaque azul
  arredondado no item sob o mouse; submenu (Tela / Fontes / Fontes avancadas /
  Design) no mesmo estilo.
- **Menu de contexto do desktop**: mesmo painel escuro.
- **Barras de titulo**: vidro escuro com cantos de cima arredondados, botao de
  fechar vermelho arredondado, texto claro.

## Roadmap das proximas etapas

1. Icones do desktop (Este computador, Lixeira) com tiles escuros e rotulos
   claros; icones de atalho no padrao novo.
2. Apps no tema escuro por padrao: `wg_theme_use(1)` como padrao no GUI.DLL
   (Explorer, VIDEOCFG, WIDGETS) e `FONTADV` ja e escuro.
3. ~~Botoes minimizar/maximizar de verdade na barra de titulo~~: feito (ver
   "Minimizar e mostrar desktop" abaixo).
4. Botoes das janelas abertas na barra de tarefas (trocar foco pelo clique).
5. Painel lateral do assistente (como no mockup): por enquanto e so desenho;
   as acoes ("Buscar arquivos", "Abrir aplicativo") podem chamar o
   `k_win_*`/`wm_open_*` que ja existem.
6. ~~Papel de parede oficial do mockup~~: `PICO.PNG` ja esta em
   `content/wallpapers` e vem de fabrica como fundo (ver abaixo).

## Minimizar e mostrar desktop (build 72)

- **Botao "_"** na barra de titulo, a esquerda do maximizar (janelas do WIN e
  de programas). A janela some com uma animacao: a imagem dela encolhe ate o
  botao do programa na barra de tarefas, cada vez mais transparente (~180 ms,
  `MN_MS`/`MN_PASSOS`). Restaurar faz o caminho inverso.
- Minimizada (`min != 0` em `wm_win`/`gui_win`) fica fora da pintura, do
  clique e do teclado; o botao na barra continua, com o tracinho apagado. O
  foco passa para a janela visivel mais da frente (`mn_focus_top`).
- **Barra de tarefas**: clicar no programa da frente (uma janela so) minimiza;
  clicar num minimizado restaura. Alt+Tab e abrir de novo tambem restauram.
- **Mostrar desktop**: botao no canto direito da barra (telinha depois do
  relogio). Estado 0 -> 1 esconde todas as janelas visiveis (`min = 2`); com o
  botao aceso (1), clicar de novo devolve as que ele escondeu, na mesma ordem.
  Abrir ou restaurar uma janela no meio volta o estado para 0. Os paineis
  (IA, WINTAB) nao entram.
- Animacao: o proximo quadro inteiro guarda o fundo sem as janelas, tira a
  foto de cada uma desenhada sozinha (`mn_fotos`) e toca os passos
  (`mn_toca`), com tela em RAM, pagina dupla ou driver de placa. Sem tela em
  memoria (ou sem memoria) a janela so some.
- O campo `min` fica no fim de `wm_win` e de `gui_win`, no enchimento que ja
  existia (o `sizeof` continua 72 e 1200; o `kmalloc` do `gwins` zera tudo).
  Mesmo assim o botao, o clique e a animacao estao no laco do WIN, que so
  muda com boot: este kernel vai por boot, nao por `TROCA`.

## Tecla Win: WINMENU (build 73)

- A **tecla Win** (bandeirinha) sozinha, apertar e soltar sem outra tecla no
  meio, mostra o desktop (o mesmo `sd_alterna` do botao da barra) e abre o
  `D:\SODOS\WINMENU.EXE` (`utils/winmenu.c`): um painel **transparente** da
  metade da tela ate a barra, com a caixa de busca de vidro e a lupa embaixo.
- Onde o painel e invisivel o **clique passa** para o que esta atras: os
  icones do desktop continuam clicaveis com o menu aberto.
- Digitar procura programas (`.EXE` do desktop, de `D:\SODOS` e de `D:\`); a
  lista aparece num cartao de vidro acima da caixa (comeca com o texto
  primeiro), com o quadrado da inicial, o nome (8.3 em maiusculas vira
  "Explorer") e a pasta a direita.
- Texto em **TrueType**: o WINMENU inclui o `video/wfont.c` (o rasterizador do
  WIN, 4x4 amostras, Latin-1) e desenha com alfa no quadro do painel. Inter
  (`\SODOS\FONTS\INTER.TTF`, reserva Roboto/DejaVu). Tamanho base 3,7% da
  altura da tela (40 px em 1080): o texto digitado usa 80% dele (32 px), os
  nomes Inter Bold a 60% e as pastas e as teclas desenhadas (Enter, Esc) a
  45%. A caixa tem 2,4x o tamanho base (96 px em 1080, o dobro da primeira
  versao). Os glifos saem uma vez por tamanho de
  tela (o programa fica residente); sem os TTF volta a fonte de bitmap.
- Trocar o `WINMENU.EXE` em `D:\SODOS`: `kill winmenu` tira o residente e a
  proxima tecla Win carrega o novo (nao precisa de boot).
- **Fundo em preto e branco** (build 74), liga e desliga em
  `D:\SODOS\WINMENU.CFG`: `pb=1` (padrao, tambem sem o arquivo) ou `pb=0`,
  lido a cada abertura. Com 1 o WINMENU chama `k_gui_transp(1 |
  K_TRANSP_CINZA)`: ao pintar o quadro, logo antes do painel, o kernel passa
  para cinza tudo o que ja esta desenhado (papel de parede, icones, janelas
  de tras; `paint_cinza`, luminancia 0,30 R + 0,59 G + 0,11 B). O painel da
  busca e a barra de tarefas, desenhados depois, ficam coloridos. Como e a
  cada quadro, os icones continuam vivos e clicaveis. Setas escolhem,
  Enter ou clique abre (`k_win_launch`), Esc fecha e devolve as janelas. A
  tecla Win de novo tambem fecha e devolve. Uma janela que aparece (programa
  aberto pelo menu ou por um icone) fecha o menu e as outras ficam
  minimizadas.
- **Desenho rapido** (26/11): o `cc` nao otimiza, e redesenhar o painel
  pixel a pixel custava 83 ms ao abrir e 144 a 204 ms por tecla (medido no
  build 74, 1920x1200), tudo CPU do proprio WINMENU, nao espera pela vez.
  Agora: o quadro e so a coluna do menu; linhas retas dos retangulos vao em
  trechos (`span_over`, a conta so muda quando muda o que esta embaixo); as
  16 amostras do canto so onde a borda do circulo passa (`rr_cov`); as
  linhas do meio do cartao sao copiadas; o fundo da caixa (vidro, brilho,
  lupa, teclas) e guardado nos 3 jeitos (vazia, com texto, com Enter); so
  as linhas que mudam sao limpas e mandadas ao `k_gui_pixels`. Ficou em
  ~6 ms por tecla e ~4 ms ao abrir (primeira vez de cada jeito da caixa:
  ~20 ms), com a imagem identica pixel a pixel (hash de 11 estados igual ao
  do desenho antigo). A primeira tecla Win depois do boot ainda monta as
  fontes (~170 ms).
- **Residente**: a primeira tecla abre o EXE; ele fica na memoria parado em
  `k_winmenu(K_WM_ESPERA)` (sem CPU) e as teclas seguintes so o acordam
  (`wk_seq`), como o WINTAB do Alt+Tab. A janela de texto dele fica escondida
  (`run_hidden`). Morto ou fechado, a proxima tecla abre de novo.
- APIs novas (`so.h`): `k_winmenu(op, arg)` (espera, fechou, altura da barra)
  e `k_gui_transp(on)`: com ela o byte alto de cada pixel da janela e a
  transparencia; `k_gui_pixels` grava o alfa, o WIN mistura com o que esta
  atras a cada quadro (`gui_blit_win`) e `gw_pega` deixa o clique passar no
  pixel invisivel. `k_gui_fill`/`k_gui_text` continuam opacos.
- No kernel: `wk_toca` (tecla), `wk_vigia` (fecha quando aparece janela),
  `winmenu_api`; o campo `transp` fica no fim de `gui_win` (o `sizeof` muda:
  vai por boot).

## BOX: ambientes de janelas no desktop (Win+Enter)

`Win+Enter`, ou **Novo ambiente** (icone de quadrado) no botao direito do
desktop, arma o desenho: o primeiro clique fixa um canto, arrastar mostra o
retangulo (com o tamanho em pixels) e soltar cria a BOX, com no minimo 160x80. `Esc` cancela o desenho;
arrastando ou mudando o tamanho, devolve a caixa e as janelas ao que eram.

A BOX e uma placa de vidro escuro com um fio de borda de 1 px e um titulo mais
escuro, e tem lugar na ordem das janelas (`z`). Ao abrir o WIN fica atras de
todas. Um clique nela a traz para a frente como uma janela: as janelas dela sobem
junto, por cima e na ordem em que estavam (a mais da frente ganha o foco), e o
que ficou atras aparece escurecido pelo vidro. Sem janela atras, ela e pintada
com o papel de parede e os icones do desktop ficam por cima.

Titulo: arrasta a caixa; o duplo clique amplia. A direita dele:

- **minimizar**: a caixa e as janelas dela somem, e o numero da BOX fica na
  barra, ao lado da data. O clique no numero traz tudo de volta;
- **ampliar**: ocupa o monitor onde ela esta (acima da barra); de novo, volta;
- **X**: desfaz a caixa e todas as ligacoes. As janelas ficam onde estao.
  `Win+Shift+Enter` faz o mesmo com a BOX sob o rato.

A esquerda do titulo, as tres linhas abrem o **menu** da BOX (`bxm_*`):

- **Arquivo > Abrir BOX**: a lista das salvas (duplo clique ou Enter abre). Ela
  nasce como outra BOX, no lugar em que foi salva; a que ja esta aberta vem para
  a frente;
- **Arquivo > Salvar** e **Salvar como**: grava `D:\user\default\box\NOME.box`
  (texto: lugar, tamanho, atalhos e programas abertos nela) e poe o nome no
  titulo. Sem nome ainda, o Salvar pede um;
- **Excluir**: pede confirmacao, apaga o arquivo salvo e desfaz a BOX;
- **Sair**: o mesmo que o X. O arquivo salvo fica.

Programas (`bxr_*`): cada linha `janela x y w h ocupa PROGRAMA` do arquivo e um
programa que estava na BOX ao salvar: o caminho (de um `.BAT`, o dele) ou
`#Command` e os outros do WIN. Ao abrir a BOX o WIN pergunta se reabre; no Sim,
`bxr_passo` abre um a cada meio segundo, sem argumentos (a tela inicial), e poe
a janela no lugar e no tamanho de antes quando ela aparece (espera ate 2 min). O
que continua aberto no mesmo lugar volta a ser da BOX sem abrir de novo. De um
programa com varias janelas so conta a maior.

As setas, Enter e Esc andam no menu e nos dialogos (`bxd_*`). Enquanto um deles
esta aberto, o mouse e o teclado do usuario sao dele.

O canto de baixo a direita muda o tamanho. As janelas da caixa acompanham na
largura (`bx_marca`, `bx_aplica`), e o mesmo vale ao ampliar e ao voltar:

- a da esquerda mantem a margem esquerda e a largura;
- a da direita mantem a margem direita e a largura;
- a do meio (com outra de cada lado na mesma altura, ou sozinha no centro) mantem
  as duas margens, e a largura cresce ou encolhe com a caixa.

A altura das janelas nao muda. A janela de programa do meio so muda de largura ao
soltar o botao.

Atalhos: um arquivo do Explorer ou um icone do desktop solto numa parte livre da
caixa vira um atalho nela. O original fica onde estava, e o atalho e o arquivo
`D:\SODOS\BOX\boxN_NOME.lnk`, com o caminho do original na primeira linha (de um
`.LNK`, o alvo dele). O clique abre o original; arrastar muda de lugar, passa
para outra BOX ou, solto no desktop, tira da caixa. O botao direito tem Abrir e
Remover da BOX. Fechar a BOX apaga os `.lnk` dela.

Janelas da BOX (`bx_elo`): a janela arrastada e solta com o centro dentro da
caixa passa a ser dela (e e puxada para dentro, quando cabe); solta fora, deixa
de ser. O clique na caixa tambem adota as janelas soltas que estao por cima dela,
dentro (menos com a caixa ampliada). Nao entram os paineis (`k_gui_panel`), as
maximizadas na tela e as maiores que a caixa nos dois lados.

Maximizar uma janela da BOX a faz ocupar a caixa; maximizar de novo, a tela; e de
novo, ela volta para dentro da caixa (80% dela). A que ocupa a caixa acompanha o
tamanho dela.

Nada passa de uma abertura do WIN para a outra: ao abrir, `bx_inicio` comeca sem
nenhuma BOX e apaga os `boxN_*.lnk` de `D:\SODOS\BOX` e o `BOXES.CFG` dos kernels
ate o 440. O limite e de 8 BOX e de 64 atalhos. Como o recurso mexe no laco do
WIN (`video/visual.c`), ele so vale depois de um boot: nao ha `TROCA` para ele.

Para testar sem o teclado fisico, o `TECLA` ja aceita o Win como modificador:
`TECLA {WIN+ENTER}` arma o desenho, `MOUSE x y DESCE`, `MOUSE x y` e
`MOUSE x y SOBE` desenham o retangulo e `TECLA {WIN+SHIFT+ENTER}` apaga a BOX
que estiver sob o rato.

A BOX tambem e o espaco de trabalho do Claude e dos outros programas que estao
nela (comando `BOX`): ver `docs/BOX.md`.

## Areas de trabalho virtuais (Ctrl+Win+setas)

Quatro areas; `Win+1..4` troca, `Win+Shift+1..4` leva a janela. Ver `docs/AREAS.md`.

## Ctrl+Enter (build 76)

Antes o Ctrl+Enter era um Enter comum em todo lugar: o WIN mandava 13 aos
programas sem dizer do Ctrl, e no WINE o "Ctrl+Enter to queue" do Claude
enviava. Agora:

| Onde | O que faz |
|---|---|
| Bloco de notas | quebra de linha (como o Enter) |
| Outras janelas do WIN (Command no prompt, gerenciador, configuracoes) | amplia ou restaura (`wm_toggle_max`), como o botao ao lado do X |
| Programa rodando no Command | recebe a tecla, como antes |
| Programa grafico (`k_gui_event`) | recebe 10 (o Enter e 13); quem trata 10 como Enter (`gui.c`, Firefox) segue igual |
| WINE | o Ctrl+Enter do Windows: `WM_KEYDOWN` Ctrl, `VK_RETURN`, `WM_CHAR` 0x0A. EDIT multilinha quebra a linha; o que nenhum controle usa chega ao `DefWindowProc`, que chama `k_gui_max(2)` (amplia ou restaura) |

`k_gui_max(op)` (kexports, `so.h`): 1 amplia, 0 restaura, 2 troca, < 0
consulta. O pedido fica em `gui_max_req` e o laco do WIN aplica
(`gui_max_pump`), porque a troca de tamanho troca o buffer da janela e a
chamada pode vir de uma thread do programa. O WINE.DLL procura com
`k_dl_sym(0, "k_gui_max", 0)`: no kernel 75 so nao amplia.

## Notas de implementacao

- Os paineis hoje sao **opacos** (`fill_round`); a versao translucida depende de
  `fill_rect_a` sobre o papel de parede e ficou para depois — o caminho do alfa
  ja esta pronto e testado em `gui_pixels` (janelas canvas).
- Cores: `gui_col(0xRRGGBB)` converte para a palavra do framebuffer. Duas
  conversoes seguidas (`gui_col` + `rgb_to_pixa`) trocavam R/B — foi o bug que
  deixou os paineis marrons na primeira tentativa.

## Papel de parede PICO

O fundo do mockup (lago, montanhas, lua) esta em
`content/wallpapers/PICO.PNG` (1672x941) e entra em `D:\SODOS\WALLS` pelo
`make disk-files`. O `VIDEOCFG.EXE` linka o **IMGBIG.DLL** em vez do IMG.DLL:

- `IMG.DLL` limita a saida a 800 px de lado (bom para miniaturas e paginas);
- `IMGBIG.DLL` e o mesmo `img.c` compilado com `IMG_MAXS=1920`, entao o papel
  de parede sai em resolucao de tela em vez de borrado.

![Desktop com o papel de parede PICO](img/desktop-pico.png)

Como vem de fabrica: `D:\SODOS\VIDEO.CFG` com `mode=1`, `bg=000000` e
`wall=PICO.PNG`, e `D:\SODOS\WALL.RAW` ja escalado para 1920x1080 (o kernel
assim so copia, sem escalar). Escolher outra imagem em **Design** substitui os
dois arquivos.

Escala no kernel: `win_wall_set()` percorre a origem com passo fixo 16.16 (sem
divisao por pixel) — com 1920x1080 isso faz diferenca no boot.

## VIDEO.CFG: as tres opcoes de interface

![Painel de IA, menu a direita e menu translucido](img/ui-ia.png)

```
D:\SODOS\VIDEO.CFG
  mode=1          ; 0 retro, 1 avancado (alfa)
  bg=000000       ; cor de fundo quando nao ha imagem
  wall=PICO.PNG   ; imagem de D:\SODOS\WALLS (vazio = so a cor)
  menupos=0       ; posicao do botao "S": 0 esquerda, 1 centro, 2 direita
  glass=1         ; 1 = menu Iniciar translucido
  ia=0            ; 1 = abre o AIPANEL.EXE docado na lateral direita
```

Tudo isso se ajusta na hora em **Iniciar -> Configuracoes -> Menu** (tela
`MENUCFG.EXE`) e no botao **Aplicar**; o **Design** cuida de modelo, cor e
papel de parede. O kernel le os mesmos campos no boot
(`win_load_cfg`), entao a escolha sobrevive ao reinicio.

### Posicao do menu

`ui_logo_x()` decide o X do botao "S" e o menu Iniciar nasce logo acima dele
(`start_menu_geom` usa a mesma funcao), inclusive o teste de clique do botao.
Na posicao direita a marca "SODOS" passa para a esquerda do logo.

### Menu translucido

`menu_panel()` desenha o painel com `round_rect(..., alfa = ui_glass ? 215 : 255)`.
O alfa passa pelo `fill_rect_a`, que mistura com o que ja esta na tela (papel de
parede). O destaque azul dos itens tambem e misturado.

### Painel de IA

- `ia=1` faz o laco do WIN executar `D:\SODOS\AIPANEL.EXE` uma vez
  (`ui_ia_launch`, com `gui_raise_title` para nao duplicar).
- O painel usa `gui_dock_open(titulo, largura)` -> `k_gui_dock`: o kernel calcula
  x,y,w,h para encostar na lateral direita, acima da barra.
- Conteudo: cabecalho, historico em bolhas e campo de mensagem. A conversa de
  verdade (AGENT.CFG + stream da API) esta na secao "Painel de IA" mais abaixo.

### Tela Menu (`MENUCFG.EXE`)

![Configuracao do menu](img/ui-menu-cfg.png)

`Iniciar -> Configuracoes -> Menu` abre uma tela propria:

- **Posicao do botao do menu**: `1 - Esquerda` ou `2 - Junto ao painel`.
  "Junto ao painel" encosta o "S" na borda esquerda do painel de IA (ou na
  borda direita da tela, se o painel estiver fechado).
- **Painel (IA na lateral direita)**: liga/desliga o `AIPANEL.EXE`.
- **Transparencia do menu**: menu opaco ou translucido.
- **Previa**: mini barra mostrando onde o "S" fica, o painel e a amostra do menu.

Ao aplicar, grava `menupos`, `ia` e `glass` no `D:\SODOS\VIDEO.CFG` e chama
`k_ui_menu_pos` / `k_ui_ia` / `k_ui_glass`, que ja redesenham na hora.

Como o botao "junto ao painel" depende da janela do painel, `ui_logo_x()` consulta
`gui_panel_left()` (a borda esquerda do canvas "SODOS IA"); o mesmo X e usado
pelo desenho da barra, pelo menu Iniciar e pelo teste de clique.

## Painel de IA: configuracao do AGENT e chat convencional

![Chat do painel de IA](img/ui-ia-chat.png)

O `AIPANEL.EXE` **usa o mesmo `AGENT.CFG`** do `AGENT.EXE` (procura na pasta
atual, `D:\`, `U:\` e `C:\`):

```
key=sk-...                                   # ou deepseek=sk-...
url=https://api.deepseek.com/chat/completions
model=deepseek-chat
```

A leitura e o protocolo ficam em `c_compiler/agent/ai_client.c`: configuracao,
POST com TLS/HTTP, `chunked` e as linhas `data:` do stream SSE. O painel mostra
o nome do modelo no cabecalho e "sem key" na barra se o arquivo nao existir.

Chat no padrao convencional:

- mensagem do usuario a direita (azul), do SODOS a esquerda (painel escuro),
  com o nome de quem falou acima de cada bolha;
- **Enter envia**, **Esc fecha**, botao "novo" limpa a conversa;
- a resposta vai sendo escrita **enquanto chega** (streaming): o kernel avisa
  cada pedaco em `on_token`, o painel converte UTF-8 -> CP850 e redesenha;
- erro de rede/API aparece como linha do sistema em cinza (`[sem conexao...]`,
  `[API respondeu 401]`), sem derrubar a janela;
- quebra de linha por palavra (nao corta no meio da palavra).

Historico: as mensagens ficam em memoria (60 bolhas); o `system` fixo diz que o
assistente e do SODOS e responde em portugues curto.

### Teste automatizado

Para testar sem teclado fisico, o httpd do kernel ganhou:

```
GET /win/key?k=111      # injeta a tecla ASCII 111 ('o') na janela com foco
```

Com isso o roteiro de teste digita, manda Enter e confere a resposta. Neste
commit o teste foi feito com um servidor SSE local respondendo "Ola! Recebi: ...":
a bolha do usuario, a resposta em streaming e o status "ok" apareceram como
esperado.

## WIN.CFG: programas que sobem com o WIN (build 76)

`D:\SODOS\WIN.CFG` diz o que o WIN executa ao subir. Cada linha
`run=<linha do prompt>` abre um Command e roda a linha nele, a vista, como o
comando `COMMAND` (`win_command`). Ate 8 linhas de ate 199 caracteres, na
ordem; linhas com `;` ou sem `run=` sao ignoradas.

```
; a API (8797) e a PONTE, que antes dependiam de rodar o START.BAT a mao
run=D:\START.BAT
```

- Roda uma vez por boot: fechar o WIN (Ctrl+Backspace) e abrir de novo nao
  repete, para nao subir a API e a PONTE duas vezes.
- O arquivo e lido no primeiro quadro do laco do WIN (`winrun_load` e
  `winrun_service` em `video/visual.c`); cada linha lida vai para o log da
  serial como `[visual] WIN.CFG run=...`.
- Sem o arquivo nada muda.
