# Áreas de trabalho virtuais do WIN (comando AREA)

Quatro áreas, e o monitor mostra uma. As janelas das outras ficam escondidas e os programas delas continuam rodando. Nome "área" porque "tela" são os Ctrl+F1..F12 (`kernel/vt.c`, que param o WIN) e "ambiente" é a BOX.

## Usar

| O quê | Como |
|---|---|
| Trocar de área | `Ctrl+Win+←/→`, `Win+1` a `Win+4`, ou os quadradinhos da barra, ao lado da data (cheio = a do monitor; com um traço dentro = tem janelas) |
| Levar a janela em foco | `Win+Shift+1` a `4`. Vai com os diálogos do programa; a que está numa BOX leva a BOX inteira. O monitor fica onde está |
| Ver as áreas | `AREA` (a lista), `JANELAS` (as de fora levam `(area N)`) |

- Uma janela nova nasce na área do programa que a abriu. Fora do monitor, ela não tira o foco do usuário.
- Uma janela de outra área que alguém traz para a frente leva o monitor até ela.
- O SODOS IA e os painéis aparecem em todas. A barra, o Alt+Tab e o "mostrar desktop" valem só para a área do monitor.
- Com o botão do mouse apertado (um arrasto) as teclas não trocam de área.
- Os limites de 64 janelas do WIN e 64 de programas são da soma das áreas. Ao sair do WIN, volta tudo à área 1.

## Dois monitores (tela estendida)

Com `telas=estendida`, a tela da esquerda é a principal: ela não troca de área. Só a da direita mostra as áreas 1 a 4, e só a barra dela tem os quadradinhos. Dá para continuar trabalhando na esquerda enquanto se olha as outras janelas na direita.

- Uma janela (ou BOX) com o centro na tela da esquerda é da principal e aparece sempre. Arrastada para a direita, passa a ser da área que a direita mostra; arrastada de volta, volta a ser da principal.
- Trocar de área (`Ctrl+Win+setas`, `Win+1..4`, os quadradinhos) não mexe na esquerda, e o foco fica na janela da esquerda em que o usuário está.
- `Win+Shift+n` numa janela da esquerda a leva para a tela da direita, na área n (se n é a área à vista, ela só muda de tela).
- Uma janela de área que estava na esquerda (um programa a pôs lá, escondida) vai para a direita quando a área dela aparece: a principal só recebe o que o usuário põe nela.
- Para uma IA, a área é a tela da direita: o `PRTSC`, o `MOUSE` e as coordenadas do `JANELAS` da área contam do canto dela.
- `areas=juntas` no `[video]` do `SODOS.CFG` volta ao jeito antigo: as duas telas trocam juntas.

No código: `av_x2()` (onde a tela das áreas começa; 0 = uma tela só ou `areas=juntas`), `AV_PRINC` (a área das janelas da principal), `av_reclassifica` (a cada volta do laço, pela posição), `av_ve(a)` (a área a está no monitor). Para testar no QEMU, que não tem duas telas, compile com `-DAV_TESTE_X2`: a metade direita da tela finge ser a segunda.

## Uma IA numa área

A área é uma BOX do tamanho da tela, sem moldura (`BOX.md`): `PRTSC`, `JANELAS`, `MOUSE` e `TECLA` valem só nela, mesmo fora do monitor. O `MOUSE` tem a seta própria, laranja, e o foco e o mouse do usuário não mudam. O que ela abre com `COMMAND` nasce ali. Quem trabalha numa área:

1. o programa que pediu: `AREA ENTRA n` (por pid; `AREA SAI` volta ao monitor e `AREA AUTO` desfaz os dois);
2. o programa cujas janelas estão só numa área fora do monitor. Na área do monitor nada muda: vale o teclado e o mouse de verdade.

Dentro de uma BOX vale a BOX. `AREA PRTSC n` tira o print de qualquer área sem entrar nela. O hook que avisa da BOX (`wsl/scripts/boxhook`) avisa também da área.

O mouse da IA alcança só as janelas: a barra, os ícones e as BOX aparecem no print, mas não respondem a ele.

## Por dentro (`video/visual/areas.c`, prefixo `av_`)

| O quê | Onde |
|---|---|
| A área de cada janela | `av_de[]` (`AV_TODAS` = em todas); a do monitor, `av_at`; a de cada BOX, `wmbox.av` |
| Esconder | `min = AV_MIN0` (32): a pintura, o clique, o foco e a placa já deixam de fora a janela com `min`. A minimizada pelo usuário continua com o `min` dela |
| Trocar | `av_vai`: põe e tira o `AV_MIN0`, e o foco vai para a da frente |
| Janela trazida para a frente | `av_vigia`, a cada volta do laço: `min` 0 numa janela de outra área |
| A área como BOX | `bx[BX_MAX + a]`, número `AV_NUM(a)` (9 a 12), que o `bx_de_num` preenche. `bv_da(k, i)` = a janela i é da caixa ou área k |
| O print | `win_box_rgb` com `bx_so = BX_MAX + a`, mais a barra de tarefas. `av_vista()` = a área que está sendo pintada |
| BOX de outra área | `hid` bit 1 (bit 0 = minimizada) |

Só com boot: os estáticos são novos e mexem no laço do WIN (sem `TROCA`).

## Falta

- Arrastar a janela até o quadradinho da barra.
- `Win+Tab` com as miniaturas das áreas.
- Os programas do Windows verem a área (`IVirtualDesktopManager`), e a etapa 3 da BOX.
