# A BOX como espaço de trabalho (comando BOX)

A BOX em si (desenhar, mover, atalhos) está em `UI.md`. Aqui: como um programa sabe que está numa BOX e trabalha só nela. Etapa 1: build 443; etapa 2 (teclado, mouse e programas dela): build 445.

## Em que BOX está um programa

`win_box_minha` (`video/visual/box_espaco.c`) responde, nesta ordem:

1. a BOX em que ele entrou com `BOX ENTRA n` (`bv_liga`, por pid). `BOX SAI` = nenhuma, até o usuário arrastar a janela dele para uma BOX (`bv_arrastou`); `BOX AUTO` desfaz os dois, e fechar a BOX desfaz o ENTRA;
2. a BOX em que está a janela dele, a do programa que o abriu ou a do Command em que ele roda. Uma janela solta por cima da BOX conta como dela (`bx_adota`).

Quem pergunta é o programa que roda no momento. Um pedido pela API (o Bash do Claude Code roda no Linux) não tem programa, então leva os pids:

- `wine/dll/bashbox.c` põe `export SODOS_PIDS=filho,pai,avô` no começo de cada comando do bash (`wspawn_kpids`);
- `wsl/scripts/sodos` manda `pids=` junto com o `cmd=` no `/exec`;
- `net/httpd.c` guarda a lista enquanto a linha roda (`win_box_quem`).

Cada sessão do Claude Code é um `claude.exe` próprio, filho do Claude Desktop. Por isso `BOX ENTRA` liga só a sessão que pediu, e a janela do Desktop dentro de uma BOX vale para todas as sessões dele.

## Como o Claude fica sabendo

| O quê | Onde |
|---|---|
| As regras | `docs/CLAUDE-SODOS.md`, que vira o `CLAUDE.md` dele |
| A situação a cada mensagem | hook `UserPromptSubmit` no `settings.json`: `sh /d/WSL/BOXHOOK msg` (`wsl/scripts/boxhook`), que roda `BOX INFO /H`. Fora de BOX não imprime nada |
| O que vale mesmo sem ler nada | `PRTSC`, `JANELAS`, `TECLA` e `MOUSE` valem só na BOX (`/TELA`: o monitor inteiro) |

O SODOS IA (`utils/ai_panel.c`) roda `box info /h` a cada pergunta e põe o texto nas instruções do modelo.

Para ver as chamadas do hook, crie `D:\TEMP\HOOK.LOG`.

## O print da BOX

`win_box_rgb` pinta o desktop num quadro só do print (`gfx_alvo`), com aquela BOX e as janelas dela (`bx_so`, `bx_some`), e copia os pixels. Por isso sai inteira mesmo coberta ou minimizada, e o quadro do monitor (`gfx_back`) não muda. Sem memória para o quadro, sai o que o monitor mostra ali.

Com a BOX minimizada o print continua vivo (build 456; antes saía a imagem de quando ela sumiu):

- o `k_gui_present` de uma janela minimizada guarda o quadro (`gui_front_save`) e só não o mostra. Serve também para a janela voltar com o conteúdo de agora;
- a janela que a placa desenha (Firefox) sai do BO, que o programa continua atualizando (`sup_no_print`, `sup_viva`). O `sup_ativa` segue valendo só para o que a placa copia para o monitor. Um menu do WIN aberto também não atrapalha mais.

A tela da BOX começa abaixo do título dela, em 0,0.

## O teclado e o mouse da BOX

`TECLA` e `MOUSE` de quem está numa BOX não passam pelo teclado e pelo mouse de verdade: viram eventos numa fila (`bv_q`) e o laço do WIN os entrega direto na fila da janela (`bv_bomba`). O foco e o cursor do usuário (`gui_focus`, `sys_mx`) não mudam: ele digita fora enquanto a IA digita dentro.

- **Janela do teclado:** a última clicada por `MOUSE` ou aberta por `COMMAND`; sem isso, a da frente na BOX que não é de quem pede. Com um diálogo por cima, o diálogo. `BOX JANELAS` a marca com `(teclado da BOX)`.
- **Mouse:** `x y` contam do canto da BOX, e a seta dela é laranja. Ela some depois de 30 s parada e volta ao mover ou clicar; some também enquanto o mouse do usuário está na BOX e volta quando ele sai (`bv_rato`). Sobre uma janela que a placa desenha (Firefox), a cópia da VRAM deixa de fora o lugar da seta (`bv_seta_vista` no `sup_visiveis`; build 447). Vale para as janelas e os atalhos da BOX: clicar, arrastar (o título leva a janela, sem sair da caixa), fechar, ampliar. Minimizar e mudar o tamanho pelo canto, não. Ampliar ocupa a caixa, e de novo volta a 80% dela: só o clique do usuário leva ao monitor inteiro (build 446).
- **Ordem das janelas:** a clicada sobe só entre as da BOX (`bv_sobe`); as do usuário que estão na frente continuam na frente.
- **Teclas do sistema** (Win, PrtSc, Alt+Tab, Ctrl+F1..F12, Ctrl+Esc, Ctrl+Backspace, Ctrl+Alt+Del) são recusadas, e nada é digitado. Um `{ESC}` na BOX não fecha o WIN.
- Um programa que não lê a fila em 5 s perde o que faltava.

## O que nasce na BOX

Programa, Command ou arquivo aberto por quem está na BOX (`COMMAND`, um atalho dela, outro programa dela) nasce dentro dela, com no máximo 90% do tamanho (`bv_abre`, `bv_nova`, `bv_lugar`). O que a IA abre é "quieto": aparece, mas não tira o foco do usuário.

## Falta

- **Etapa 3:** os programas do Windows verem a BOX como o monitor (`GetSystemMetrics`, `GetCursorPos`...).
- A BOX orienta, não cerca: o programa ainda alcança o disco inteiro.
