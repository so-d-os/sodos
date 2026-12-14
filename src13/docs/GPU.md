# Driver de placa de video (aceleracao grafica)

Estado (2026-11): **etapas 1 a 4 feitas**. O kernel acha, carrega, testa,
suspende e desliga um driver de placa; o `VIRTGPU.DLL` acelera o QEMU com
`-device virtio-vga` (`make run-virtio`); o kernel diz ao driver quais
areas mudaram, entao so elas vao para a placa; e a placa desenha o cursor,
que sai do quadro (medidas abaixo). Para o notebook (Radeon Barcelo) ha o
`AMDGOP.DLL`, configurado pelo `U:\SODOS.CFG`, que ja rodou no hardware
(2026-11-08): copia por quadro 8 vezes menor que a do quadro inteiro.

## Regra principal

> Sem um driver da placa **existente, operacional e ativo**, o SODOS roda
> exatamente como hoje: nenhum byte de memoria a mais para graficos e nenhuma
> instrucao a mais por pixel.

Na pratica:

- O driver **nao fica dentro do kernel**. Ele e um `.DLL` separado em
  `D:\SODOS\DRV\`, carregado so quando a placa dele e encontrada no PCI.
  Sem a placa, o arquivo nem e lido do disco.
- O caminho atual por CPU (`fill_rect`, `gui_blit_win`, `gfx_copy_back`,
  `gfx_clear`, `gfx_desk_clear` em `video/visual.c`) **nao e reescrito** e
  **nao passa a ser chamado por tabela de funcoes**. Sem driver, executa as
  mesmas instrucoes de hoje.
- Superficies, filas de comandos, listas de areas alteradas e qualquer
  estrutura do renderizador vivem **dentro do DLL**, alocadas por ele so
  depois que a placa respondeu.

## O que o kernel ganha (opcao A)

Esta e a escolha feita: um ponteiro testado uma vez por quadro. Todo custo
fixo fica listado aqui, medido, para nao crescer sem ninguem ver.

| Item | Custo sem driver | Onde |
|---|---|---|
| Teste `if (gpu_drv)` | 1 comparacao por quadro, so quando o quadro foi montado em RAM | `gfx_frame_end` |
| Teste `!gfx_for_gpu` | 1 comparacao por troca de modo | `gfx_buf_init` |
| `gfx_gpu_try()` | por troca de modo do WIN: `gpu_wanted()` le o PCI (ate 64 leituras de configuracao) e compara com a tabela | `gfx_session_run`, volta do Ctrl+F7 |
| `gpu_suspend()` / `gpu_close()` | 1 chamada que volta na hora, ao sair do WIN ou ir para uma tela do DOS | `win_vt_away`, fim do WIN |
| `gpu_cfg_line()` | as linhas `gpu...` do `VIDEO.CFG`, que o WIN ja le | `win_load_cfg` |
| Codigo e textos de `gpu.c` + chamadas (etapas 1 e 2) | **3.552 bytes** no `kernel.bin` (402.472 -> 406.024) | `video/gpu.c` |
| Variaveis (etapas 1 e 2) | 72 bytes de BSS (`gpu_drv`, estado do carregador, `gfx_for_gpu`); couberam no alinhamento | `video/gpu.c`, `video/visual.c` |
| **Etapa 3 (areas):** `if (gpu_drv)` | 1 teste por `gui_present` de programa, 1 por movimento do cursor fora de quadro, 2 por passo de arrasto | `gui_present`, `cursor_draw`, `dc_present` |
| Etapa 3: `need_draw` 2 | `win_api_dirty |= 2` no lugar de `= 1` (mesmo custo); 2 comparacoes quando ha `win_api_dirty`; 1 atribuicao por quadro (`gfx_frame_dmg`) | laco do WIN |
| Etapa 3: codigo | **1.088 bytes** no `kernel.bin` (406.024 -> 407.112) | `video/visual.c` |
| Etapa 3: variaveis | 192 bytes de BSS (lista de 10 areas, cursor mostrado) | `video/visual.c` |
| **Etapa 4 (cursor):** `if (gpu_hwcur)` | 1 teste por desenho do cursor (`cursor_redraw_at`, uma vez por quadro; `cursor_draw`, uma vez por movimento) e 1 por passo de arrasto | `video/visual.c` |
| Etapa 4: codigo | **928 bytes** no `kernel.bin` (407.112 -> 408.040) | `video/visual.c`, `video/gpu.c` |
| Etapa 4: variaveis | 16 bytes de BSS (`gpu_hwcur` e alinhamento) | `video/gpu.c` |
| **Notebook:** `gpu_wanted()` | segue as pontes PCI (no QEMU: so o barramento 0; no notebook: ate o 4); por troca de modo do WIN | `video/gpu.c` |
| Notebook: `SODOS.CFG` | uma leitura por abertura do WIN (D: e depois U:; o U: so e montado para isso uma vez por boot) | `video/gpu.c` |
| Notebook: codigo | **7.872 bytes** no `kernel.bin` (408.040 -> 415.912): leitura do `SODOS.CFG`, busca nas pontes e `GPU.LOG` | `video/gpu.c` |
| Notebook: variaveis | 352 bytes de BSS (ate 4 placas do `SODOS.CFG`); o buffer do `GPU.LOG` (8 KB) so existe com driver para tentar | `video/gpu.c` |

O teste nunca entra em funcoes chamadas por pixel ou por glifo (`put_pixel`,
`gui_glyph`, `gui_pixels`). Se uma etapa futura quiser acelerar
`fill_rect` ou `blit` com a placa, isso adiciona um teste por **chamada**
(nao por pixel) e precisa ser decidido e registrado nesta tabela antes de
entrar no codigo.

A alternativa recusada (opcao B) era o driver reescrever a primeira
instrucao das funcoes de desenho com um salto, como o ftrace do Linux: custo
zero absoluto, mas fragil (patch com interrupcoes desligadas, enderecos das
funcoes expostos ao driver). Fica registrada caso a opcao A um dia pese.

## Ciclo de vida

```
WIN abre (ou volta com Ctrl+F7)
  |
  win_load_cfg(): gpu=0? gpudrv=?
  gfx_gpu_try()
  |
  gpu_wanted(): placa de video no PCI esta na tabela (ou gpudrv=)?
  |-- nao, ou gpu=0, ou ja falhou neste WIN -> fim. gpu_drv = 0.
  |
  quadro em pagina dupla? remonta em RAM (gfx_for_gpu)
  |
  mod_dll_load("D:\SODOS\DRV\<nome>.DLL"), simbolo gpu_driver
  |-- falhou (arquivo, formato, ABI) -> log, quadro como antes, fim.
  |
  drv->init(&kapi, &modo)            driver liga a placa, aloca o que precisa
  drv->selftest()                    prova que a placa responde
  |-- erro -> drv->fini(), mod_dll_free(), quadro como antes, fim.
  |
  gpu_drv = drv                      so aqui o kernel passa a usar o driver
```

| Evento | O que acontece |
|---|---|
| Cada quadro | `gfx_frame_end` chama `gpu_present()` em vez de `gfx_copy_back()` |
| `present` devolve erro | `gpu_drv = 0` primeiro, o mesmo quadro sai por `gfx_copy_back()`, `fini` + `mod_dll_free` |
| Ctrl+F1..F12 (WIN ao fundo) | `suspend()`: o driver devolve a tela ao modo texto e guarda o que reservou. Sem `suspend`, e descarregado |
| Ctrl+F7 (WIN volta) | `resume(modo)` com o modo reprogramado; se falhar, descarrega e fica na CPU |
| Fim do WIN | `fini` + `mod_dll_free` |

Um driver que falhou nao e tentado de novo ate o WIN abrir outra vez
(evita ler o disco a cada Ctrl+F7 com um driver quebrado).

O DLL e carregado no contexto do kernel (`cur_pid == 0`), entao nao e
liberado quando um programa termina (`module.c` so libera DLLs ligadas a um
pid).

## Interface kernel <-> driver

Em `video/gpu.h`, usado pelo kernel e pelo fonte do driver.
`abi` permite ao kernel recusar um driver compilado para outra versao.

```c
#define GPU_ABI 1

struct gpu_kapi {              /* o que o kernel oferece; nada de libc */
  int abi;
  void (*log)(const char* s);
  void (*log_hex)(uint32_t v);
  uint32_t (*pci_read32)(uint32_t bus, uint32_t dev, uint32_t fun, uint32_t off);
  void (*pci_write32)(uint32_t bus, uint32_t dev, uint32_t fun, uint32_t off, uint32_t v);
  void* (*alloc)(uint32_t bytes, uint32_t align);   /* fisico = virtual */
  void (*free)(void* p);
  uint32_t (*ms)(void);                             /* relogio para timeouts */
};

struct gpu_mode {              /* placa achada e quadro que o kernel usa */
  uint32_t w, h, pitch;
  void* back;                  /* back buffer em RAM (gfx_back), 32 bpp */
  volatile uint8_t* fb;        /* framebuffer linear */
  uint32_t fb_pitch;
  uint32_t pci_id, pci_bus, pci_dev, pci_fun;
};

struct gpu_drv {
  int abi;
  const char* name;
  uint32_t caps;               /* GPU_CAP_PRESENT obrigatorio */
  int (*init)(const struct gpu_kapi* k, const struct gpu_mode* m);
  int (*selftest)(void);
  int (*present)(const struct gpu_rect* rects, int n);   /* rects = 0: tela toda; areas so com GPU_CAP_DAMAGE */
  void (*fini)(void);
  int (*suspend)(void);                       /* opcional */
  int (*resume)(const struct gpu_mode* m);    /* opcional */
  int (*cursor_set)(const uint32_t* argb, int w, int h, int hot_x, int hot_y);  /* GPU_CAP_CURSOR */
  int (*cursor_move)(int x, int y);                                            /* GPU_CAP_CURSOR */
};

const struct gpu_drv* gpu_driver(void);   /* unico simbolo exportado */
```

Tudo que o driver pede por `kapi.alloc` e contado e aparece no TOP.

Regras para o DLL, porque ele roda no contexto do kernel:

- formato SOX2 (ABI LP64, a mesma do kernel), ligado com
  `link64 /dll /export:gpu_driver`;
- compilado com `gcc -m64 -mno-sse -mno-mmx -mno-red-zone -mcmodel=large
  -ffreestanding` (o kernel nao salva SSE e as interrupcoes usam a mesma
  pilha); regra `DRVCC` em `c_compiler/Makefile`;
- sem libc e sem `k_*` de programa: so o que vem em `gpu_kapi`;
- nao pode bloquear sem timeout. Toda espera usa `k->ms()` e devolve erro.

## Como o driver se encaixa no quadro

`gfx_buf_init()` escolhe entre dois jeitos de montar o quadro:

- **pagina dupla Bochs** (`gfx_dbuf`): desenha direto na outra metade da VRAM
  e troca o `Y_OFFSET`, quando a VRAM tem altura virtual 2*h;
- **back buffer em RAM** (`gfx_back`, em `GFX_BACK_PHYS`): desenha na RAM e
  `gfx_copy_back()` copia o quadro inteiro para o framebuffer.

O driver usa o back buffer em RAM, entao `gfx_gpu_try()` remonta o quadro em
RAM (`gfx_for_gpu`) antes de chamar o driver, e volta a escolha de sempre se
o driver nao entrar. Sem back buffer em RAM (`gfx_ram_ok()` falhou), o driver
nao e carregado. `gfx_frame_begin` nao muda.

No **virtio-gpu 2D** (QEMU `-device virtio-vga`, `drivers/virtgpu/virtgpu.c`):

| Plano do renderizador | Comando virtio-gpu |
|---|---|
| criar superficie | `RESOURCE_CREATE_2D` (B8G8R8X8) |
| ligar a memoria | `RESOURCE_ATTACH_BACKING` com as paginas de `gfx_back` |
| escolher a tela | `SET_SCANOUT` |
| `upload` + `present` | `TRANSFER_TO_HOST_2D` + `RESOURCE_FLUSH` com o retangulo |
| `submit/fence` | fila de controle virtio com `VIRTIO_GPU_FLAG_FENCE` |
| cursor | fila de cursor (`UPDATE_CURSOR`/`MOVE_CURSOR`) |

Como o back buffer ja e a memoria do recurso, o guest **nao copia** os
8 MB do quadro (1920x1080x4): quem le e o QEMU. A CPU do SODOS faz menos
trabalho que no caminho atual.

O `virtio-vga` tambem responde ao Bochs VBE, entao, se o driver falhar, o
caminho atual continua funcionando na mesma VM.

Detalhes do `VIRTGPU.DLL`:

- virtio 1.0 moderno: acha as capabilities PCI `0x09` (comum e notificacao)
  no BAR2 (no QEMU, `0xFE800000`, abaixo de 4 GB; BAR acima de 4 GB e
  recusado porque o kernel so mapeia ate 4 GB);
- negocia so `VIRTIO_F_VERSION_1` (sem virgl, sem EDID); uma fila (controlq)
  de 16 entradas, em polling, timeout de 1 s;
- `init`: recurso 2D `B8G8R8X8` do tamanho da tela, `ATTACH_BACKING` com o
  `gfx_back` (contiguo) e `SET_SCANOUT`; `selftest`: `GET_DISPLAY_INFO`;
- `suspend`: reset do dispositivo (a parte VGA volta a mostrar o texto);
  `resume`: liga de novo e remonta a tela, reaproveitando a memoria;
- `present`: um `TRANSFER_TO_HOST_2D` por area (com o `offset` da area no
  back buffer) e um `RESOURCE_FLUSH` com a uniao; fila de 64 entradas;
- cursor: segunda fila (cursorq, indice 1); `cursor_set` cria o recurso 2
  (64x64 `B8G8R8A8`, uma vez por reset), copia a imagem e manda
  `UPDATE_CURSOR`; `cursor_move` manda `MOVE_CURSOR`. Sem a segunda fila o
  driver funciona e o cursor fica com a CPU;
- reserva cerca de 29 KB (duas filas, pedidos e a imagem do cursor), que o
  TOP mostra;
- `-DVG_MEDIR` liga a medida (ciclos e pixels por apresentacao no log).

Medida (QEMU 1920x1080 com KVM, contador de ciclos em volta do fim do
quadro, instrumentacao temporaria fora do commit):

| Caminho | Ciclos por quadro |
|---|---|
| CPU: `gfx_copy_back()` para o LFB Bochs | ~400 milhoes |
| `VIRTGPU.DLL`: `present` | ~1,8 milhao |

O caminho por CPU e tao caro no QEMU porque copia 8 MB para o LFB, e no
boot BIOS o `kernel_entry.asm` mapeia o LFB em `0xE0000000`/`0xFD000000`
com `0x9B` (PWT|PCD): sem cache, cada escrita vai sozinha. Mapear como
write-combining aceleraria o caminho por CPU, mas e mudanca no caminho por
CPU e fica de fora daqui.

## Areas alteradas (etapa 3)

O WIN redesenha o quadro inteiro (`need_draw`) e nao guarda o que mudou.
Por isso as areas so vem de onde o kernel ja sabe exatamente o retangulo; o
resto continua sendo a tela inteira:

| De onde | Area | Como |
|---|---|---|
| Cursor movido fora de quadro (`cursor_draw`) | caixa velha + caixa nova | apresenta na hora |
| Arrasto de janela (`dc_present`) | o retangulo que ele ja calcula | apresenta na hora |
| Programa atualizando a propria janela (`gui_present` vindo de um programa) | a janela (titulo + conteudo) | `win_api_dirty = 2` vira `need_draw = 2`; o quadro inteiro e redesenhado na RAM, mas so a janela (mais as duas posicoes do cursor) vai para a placa |
| Qualquer outro pedido de redesenho (`need_draw = 1`, 52 lugares) | tela inteira | como antes |

Regras que mantem isso certo:

- qualquer `win_api_dirty = 1` ou `need_draw = 1` no mesmo quadro vence o 2:
  na duvida, vai a tela inteira;
- mais de 10 areas num quadro tambem vira a tela inteira; o driver junta
  mais de 12 numa so;
- com driver, `gfx_offscreen` fica 1 entre os quadros: o back buffer e a
  tela, e o que se desenha fora de quadro vai para ele. Sem isso o cursor e o
  arrasto escreviam no LFB, que o virtio nao mostra (o cursor ficava parado
  na tela ate o proximo quadro inteiro; defeito da etapa 2, corrigido aqui).

Sem driver nada disso roda: `gfx_dmg_add` so e chamado depois de
`if (gpu_drv)`, e o LFB continua sendo escrito como antes.

Medida (QEMU 1920x1080 com KVM, driver compilado com `-DVG_MEDIR`, media de
64 apresentacoes movendo o cursor, digitando no painel de IA e com alguns
quadros inteiros no meio):

| Etapa | Ciclos por apresentacao | Pixels por apresentacao |
|---|---|---|
| 2: tela inteira | ~1,7 milhao | 2.073.600 |
| 3: areas do kernel | ~213 mil a ~318 mil | ~112 mil a ~204 mil |

Antes disso foi tentado descobrir as areas **dentro do driver**, comparando
cada quadro com uma copia do anterior (8 MB a mais, blocos de 64x32). Mandou
40 vezes menos pixels, mas custou **mais** que a tela inteira (~1,95 a
2,4 milhoes de ciclos), porque comparar le 16 MB por quadro. Foi descartado.

## Cursor pela placa (etapa 4)

Com `GPU_CAP_CURSOR`, logo depois de o driver entrar (e de novo depois de
cada `resume`), o kernel monta a seta (`cur_row`, na escala da tela: 22x34 em
1920x1080) em ARGB e chama `cursor_set`. Se o driver aceitar, `gpu_hwcur`
vira 1 e:

- `cursor_redraw_at` e `cursor_draw` so mandam a posicao (`cursor_move`) e
  nao desenham nada no quadro; `cursor_saved` fica 0, entao nao ha o que
  restaurar;
- o arrasto (`dc_present`) monta a imagem sem a seta e move o cursor da placa;
- as areas da etapa 3 deixam de incluir as caixas do cursor: mover o mouse
  nao manda pixel nenhum, so um comando de 56 bytes.

Se `cursor_move` falhar, o driver e desligado como em qualquer erro, o quadro
volta pela CPU e o proximo quadro inteiro ja desenha a seta por software.

O `/win/printscreen` (e o `screendump` do QEMU) le o quadro, entao **nao
mostra o cursor** quando ele esta na placa.

## Ver no TOP (aba Video)

O `TOP.EXE` tem a aba **Video** (F3 ou Tab ate ela), que le `k_vram`
(`struct k_vram` em `so.h`; no kernel, `win_vram_info()` em `video/visual.c`):

- placa (Bochs VBE, GOP ou VGA), id PCI e endereco do framebuffer;
- driver: "nenhum: a CPU desenha tudo", "X (ativo)" ou
  "X (parado com o WIN ao fundo)";
- modo e estado: texto, WIN na tela ou WIN ao fundo;
- a VRAM num quadro, como o mapa da RAM: tela visivel, segunda pagina
  (pagina dupla Bochs), texto e fonte, livre;
- a RAM comum gasta por causa do video: back buffer, papel de parede,
  superficies das janelas e memoria do driver da placa.

`k_vram` so le o estado que ja existe; nao reprograma a placa. No GOP a placa
so informa o quadro visivel, entao o total da VRAM e o tamanho desse quadro.

O TOP roda numa tela de texto, entao ve o driver suspenso (WIN ao fundo),
com a memoria que ele reservou. Sem driver, a linha "Driver da placa" mostra
"sem driver: nada reservado", que e a prova visivel da regra principal.

## SODOS.CFG (placas e drivers)

Arquivo do computador, procurado em `D:\SODOS.CFG` e depois em
`U:\SODOS.CFG` (o notebook nao tem D:). A secao `[video]` tem uma entrada
por placa, cada uma comecando em `placa=`:

```
[video]
placa=1002:15E7
nome=AMD Radeon Graphics (Barcelo, Ryzen 7 5825U)
driver=AMDGOP.DLL
ativo=1
```

- `placa=` vendor:device do PCI (no Linux, `lspci -nn`);
- `nome=` aparece no TOP (aba Video) e no `GPU.LOG`;
- `driver=` DLL em `X:\SODOS\DRV`, na mesma unidade do `SODOS.CFG`;
- `ativo=0` deixa a placa com a CPU, mesmo que ela tenha driver.

Uma entrada do `SODOS.CFG` vence a tabela embutida (`VIRTGPU.DLL` para o
virtio). O kernel le o arquivo a cada abertura do WIN; o TOP o le uma vez.

## GPU.LOG

O notebook nao tem COM1. Sempre que ha driver para tentar, o kernel grava
`X:\LOG\GPU.LOG` (na unidade do `SODOS.CFG`, ou `D:\LOG`, junto do `SERIAL.LOG` e do `BOOT.LOG`; antes de 2026-11-17 era `X:\SODOS\GPU.LOG`) com a placa achada
(id, barramento:dispositivo:funcao, nome), o modo e o framebuffer, o caminho
do DLL, o que o driver escreveu e cada evento (ativo, suspenso, ativo de
novo, desativado e o motivo). O arquivo e regravado ao ativar, ao suspender
(Ctrl+F1, para poder le-lo numa tela do DOS), ao voltar e ao descarregar.
O buffer (8 KB) so existe enquanto ha driver para tentar.

## AMDGOP.DLL (notebook)

A placa do notebook e a Radeon integrada do Ryzen 7 5825U: **AMD Barcelo,
PCI 1002:15E7**, no barramento 4 (`04:00.0`), atras de uma ponte. Por isso a
busca PCI agora segue as pontes.

Ligar o motor da GPU (copia pela SDMA, desenho 2D) exige carregar firmware
pelo PSP/SMU, que e o grosso do amdgpu do Linux. O `AMDGOP.DLL` nao faz
isso: e um driver de exibicao sobre o framebuffer que o UEFI (GOP) ja deixou
na tela (mapeado com write-combining pelo `kernel_entry.asm`). O ganho e
copiar para a tela so as areas que o kernel diz que mudaram (etapa 3), em vez
do quadro inteiro. Sem cursor pela placa por enquanto: os registradores do
cursor do DCN sao o proximo passo possivel, mas um erro ali pode travar a
tela num hardware real.

O que ele escreve no `GPU.LOG`:

- id, classe/revisao e os seis BARs da placa;
- tela, endereco e pitch do framebuffer;
- no `selftest`: escreve e le de volta um padrao no framebuffer, e mede os
  ciclos de **uma copia do quadro inteiro** (o custo do caminho por CPU);
- no fim (Esc do WIN): quadros, ciclos por quadro e pixels por quadro, para
  comparar com a copia inteira.

Teste no QEMU (o QEMU nao emula a Radeon; o `SODOS.CFG` de teste aponta a
placa Bochs `1234:1111` para o `AMDGOP.DLL`):

| Caminho | Copia do quadro inteiro |
|---|---|
| BIOS, `-vga std` (LFB em `0xFD000000`, sem cache) | ~404 milhoes de ciclos (1920x1080) |
| UEFI (OVMF), `-vga none -device bochs-display`: GOP de verdade, como no notebook | ~2,1 milhoes de ciclos (1280x800) |

No caminho GOP (o do notebook) o driver entrou pelo `SODOS.CFG`, o TOP
mostrou o nome da placa e "(GOP (UEFI))", e Ctrl+F1/Ctrl+F7 suspendeu e
retomou o driver (antes so o caminho Bochs retomava o driver na volta).

Para testar no notebook:

1. `make grub` (kernel novo em `/boot/sodos/kernel.elf`; pede sudo);
2. no pendrive: `U:\SODOS.CFG`, `U:\SODOS\DRV\AMDGOP.DLL`, `U:\TOP.EXE`;
3. iniciar o SODOS, `win`, usar um pouco, Ctrl+F1 e `top` (aba Video);
4. sair do WIN com Esc e trazer o `U:\LOG\GPU.LOG`.

### Primeiro boot no notebook (2026-11-08)

O `GPU.LOG` do primeiro boot:

```
[gpu] placa 100215E7 em 00040000 (AMD Radeon Graphics (Barcelo, Ryzen 7 5825U)), SODOS.CFG em U:
[gpu] modo 00000780x000004B0 fb D0000000 pitch 00001E00
[gpu] -> U:\SODOS\DRV\AMDGOP.DLL
[amdgop] pci 100215E7 classe/rev 030000C1
[amdgop] BARs D000000C 00000000 E000000C 00000000 0000D001 FCC00000
[amdgop] copia do quadro inteiro: ciclos 002F34C4
[gpu] ativo: amdgop (Radeon, GOP)
[gpu] suspenso / ativo de novo  (10 vezes)
[gpu] desativado: fim do WIN
[amdgop] fim: quadros 00001934 ciclos/quadro 0005D829 pixels/quadro 0003BFFB
```

O que ele diz:

- a busca pelas pontes achou a placa em `04:00.0`, e o `SODOS.CFG` do U:
  escolheu o driver;
- tela de 1920x1200; o framebuffer GOP (`0xD0000000`) e o BAR0 da placa
  (abertura da VRAM, 64 bits, prefetch); BAR2 `0xE0000000` (doorbells),
  BAR4 portas `0xD000`, BAR5 `0xFCC00000` (registradores, onde ficaria o
  cursor do DCN);
- **copia do quadro inteiro: 3.093.700 ciclos** (~1,5 ms a 2 GHz, ~6 GB/s
  com write-combining), que e o custo de cada quadro pelo caminho por CPU;
- **com o driver: 383.017 ciclos por quadro** (~0,19 ms) e 245.755 pixels
  por quadro (10,7% da tela), na media de 6.452 quadros, contando os quadros
  inteiros: **8,1 vezes menos** que o caminho por CPU;
- 10 idas e voltas com Ctrl+F1/Ctrl+F7 sem erro, e saida limpa no Esc.

### Cursor pelo DCN (AMDCUR.DLL)

A Barcelo usa o DCN 2.1 (o mesmo da Renoir no Linux, `CHIP_RENOIR`).
Registradores no BAR5 (`0xFCC00000`), em `(0x34C0 + registrador) * 4`,
offsets de `dcn_2_1_0_offset.h` do Linux 6.12.

**Etapa A (so leitura, 2026-11-08).** O `AMDGOP.DLL` le e registra o estado
que o firmware deixou:

```
[amdgop] dcn fb_base 0000F400 fb_top 0000F41F fb_offset 00000810
[amdgop] pipe 00000000 hubp_cntl 000E0000 surf 000000F4:00000000 pitch 00000780
[amdgop]   cur_ctl 01000000 cur_addr 00000000:00000000 size 00000000 ...
[amdgop]   cnvc_cur 00000084
[amdgop] pipe 00000001..3 surf 00000000:00000000 pitch 00000000
```

- o DCN ve a VRAM em `0xF4_0000_0000`..`0xF4_1FFF_FFFF` (512 MB);
- o **pipe 0** mostra a tela: superficie em `0xF4_0000_0000` (o inicio da
  VRAM, que a CPU ve em `0xD0000000`), pitch 1920; os pipes 1-3 estao vazios;
- o cursor esta desligado em todos os pipes.

**Etapa B (`AMDCUR.DLL`, `-DAMD_CURSOR`).** O mesmo fonte do `AMDGOP.DLL`
com `GPU_CAP_CURSOR`, seguindo `hubp2_cursor_set_attributes`,
`hubp1_cursor_set_position` e `dpp2_set_cursor_attributes`:

- so usa o pipe cuja superficie nao e 0 e cujo pitch e a largura da tela;
  sem ele, recusa o cursor e a CPU continua desenhando (testado no QEMU);
- imagem 64x64 ARGB pre-multiplicado 16 MB adiante do inicio da VRAM (CPU
  `fb + 0x01000000`, GPU `superficie + 0x01000000`, conferido dentro de
  `fb_base`..`fb_top`); os 16 KB que estavam la sao guardados e devolvidos
  no fim;
- HUBP: endereco, `CURSOR_SIZE` 64x64, `CURSOR_CONTROL` modo 2, pitch 64,
  8 linhas por bloco; `CURSOR_SETTINGS` ajuste 3; DPP: `CUR0_MODE` 2; liga
  os dois; `cursor_move` so escreve `CURSOR_POSITION`;
- suspender (Ctrl+F1) e sair desligam o cursor;
- escolhido pelo `SODOS.CFG` (`driver=AMDCUR.DLL`); voltar para
  `driver=AMDGOP.DLL` tira o cursor da placa sem mexer em mais nada.

**Primeiro boot com o `AMDCUR.DLL` (2026-11-08): o cursor apareceu e segue
o mouse.** O `GPU.LOG`:

```
[amdcur] pipe 00000000 imagem gpu 000000F4:01000000 cur_ctl 03000201 cnvc 000100A5 size 00400040
[gpu] cursor pela placa: amdcur (Radeon, GOP, cursor DCN)
[gpu] desativado: fim do WIN
[amdgop] fim: quadros 00000004 ...
```

- `cur_ctl 03000201`: ligado, modo 2, pitch 64, 8 linhas por bloco, como
  programado; `cnvc 000100A5`: ligado, modo 2 (o bit 16 e o
  `CUR0_UPDATE_PENDING`, a troca acontece no proximo quadro da tela);
- so 4 quadros na sessao inteira: mover o mouse ja nao gera quadro nenhum
  (so escreve `CURSOR_POSITION`), e os 4 sao os redesenhos completos;
- falta exercitar Ctrl+F1/Ctrl+F7 com o cursor da placa (nao houve nesta
  sessao).

## Radeon RX 570 (desktop, Polaris 10)

A placa do desktop e uma **Radeon RX 570 (Polaris 10, GCN 4 / GFX8),
PCI 1002:67DF**, no barramento 1 (`01:00.0`). O mesmo PC tem a Radeon
integrada do Ryzen 7000 (`1002:164E`, RDNA2), sem uso no SODOS. O
`D:\SODOS.CFG` aponta a RX 570 para o `AMDGOP.DLL`:

```
[video]
placa=1002:67DF
nome=AMD Radeon RX 570 (Polaris)
driver=AMDGOP.DLL
ativo=1
```

### Primeiro boot com o AMDGOP.DLL (2026-11-17)

```
[gpu] placa 100267DF em 00010000 (AMD Radeon RX 570 (Polaris)), SODOS.CFG em D:
[gpu] modo 00000780x00000438 fb 00000000 pitch 00001E00
[amdgop] pci 100267DF classe/rev 030000EF
[amdgop] BARs 0000000C 000000FB 0000000C 000000FC 0000F001 F6F00000
[amdgop] copia do quadro inteiro: ciclos 004F6376
[gpu] ativo: amdgop (Radeon, GOP)
```

- tela 1920x1080; o `fb 00000000` era o log cortando o endereco em 32 bits:
  o framebuffer e o **BAR0 de 64 bits em `0xFB_0000_0000`** (acima de 4 GB,
  BAR grande/Resizable BAR); BAR2 `0xFC_0000_0000` (doorbells), BAR4 portas
  `0xF000`, **BAR5 `0xF6F00000` (registradores, 32 bits)**;
- **copia do quadro inteiro: 5.203.830 ciclos** (o caminho por CPU);
- o log termina em "ativo": a sessao nao saiu do WIN com Esc, entao nao ha
  a linha `fim` com ciclos por quadro. Falta essa medida.

Desde esta data o `gpu.c` e o `AMDGOP.DLL` escrevem o `fb` com 64 bits
(`000000FB:00000000`).

### Por que a RX 570 e o melhor alvo de 3D

Comparada a Barcelo (notebook) e a integrada RDNA2 deste PC:

- **firmware sem PSP**: no VI (Polaris) o amdgpu carrega os microcodigos
  pelo SMU7 (`AMDGPU_FW_LOAD_SMU`), nao pelo PSP fechado das placas novas;
- **codigo de referencia estavel**: `gmc_v8_0.c`, `gfx_v8_0.c`,
  `sdma_v3_0.c`, `dce_v11_0.c`, `smu7_*` no Linux; registradores em
  `asic_reg/{dce/dce_11_2,gmc/gmc_8_1,gca/gfx_8_0,bif/bif_5_0}_d.h`;
- **Mesa**: radeonsi (GL) e RADV (Vulkan) suportam GFX8.

### Etapa A: diagnostico so leitura (`AMDGOP.DLL`, 2026-11-17)

Com `pci_id == 1002:67DF`, o `a_init` chama `polaris_diag()`, que **so le**
o BAR5 (registrador `r` em `BAR5 + r * 4`, sem segmentos) e registra:

- `CONFIG_MEMSIZE` (VRAM em MB). Se der 0 ou `FFFFFFFF`, para ai (BAR5
  errado ou placa desligada) e nao le mais nada;
- BAR0 de 64 bits e `fb - BAR0` (onde o GOP pos a tela dentro da VRAM);
- MC: `MC_VM_FB_LOCATION` (base/topo da VRAM vista pela GPU, em 16 MB),
  `FB_OFFSET`, AGP, abertura de sistema, `L1_TLB`, `VM_CONTEXT0_CNTL`,
  `MC_ARB_RAMCFG`, `MC_SEQ_MISC0` (bits 31:28 = tipo de memoria, 5 = GDDR5);
- GFX: `GRBM_STATUS`/`2`, `CP_ME_CNTL` (bits 24/26/28 = CE/PFP/ME parados),
  `CP_MEC_CNTL`, `CP_RB0_CNTL`, `RLC_CNTL`, `GB_ADDR_CONFIG`; SMC:
  `SMC_MESSAGE_0`/`SMC_RESP_0`;
- DCE 11.2, os 6 CRTCs (passo `0, 0x200, 0x400, 0x2600, 0x2800, 0x2A00`):
  `CRTC_CONTROL`, `GRPH_ENABLE`/`CONTROL`, superficie, pitch, fim X/Y,
  posicao do feixe, e os `CUR_*` (controle, superficie, tamanho, posicao,
  hot spot);
- o **CRTC da tela** (CRTC e GRPH ligados, superficie != 0, pitch = largura)
  e se a superficie cai dentro da VRAM do MC.

Para testar: iniciar o SODOS, `win`, usar um pouco, **sair com Esc** (para
a linha `fim`) e trazer o `D:\LOG\GPU.LOG` (no Windows: `E:\LOG\GPU.LOG`).

**Primeiro boot com a etapa A (2026-11-17):**

```
[amdgop] polaris vram MB 00001000 bar0 000000FB:00000000 fb-bar0 00000000
[amdgop] mc fb_location F4FFF400 fb_offset 00000000 agp_bot 00000000 agp_top 00000000 agp_base 00000000
[amdgop] mc sys_low 00000000 sys_high 00000000 l1_tlb 00000503 vm_ctx0 00FFFED8 ramcfg 00006062 seq_misc0 506091F2
[amdgop] gfx grbm 00003028 grbm2 00000008 cp_me 15000000 cp_mec 50000000 rb0 00418000 rlc 00000000 gb_addr 22011003
[amdgop] smc msg 00000000 resp 00000001
[amdgop] crtc 00000000 ctl 80410311 grph_en 00000001 grph_ctl 0A10800A surf 000000F4:00000000 pitch 00000780 fim 00000780x00000438 pos 077B0085
[amdgop]   cur_ctl 04000010 cur_surf 00000000:00000000 size 00000000 pos 00000000 hot 00000000
[amdgop] crtc 00000001 ctl 80400310 grph_en 00000001 grph_ctl 0A10800A surf 000000F4:00000000 pitch 00000780 ...
[amdgop] crtc 00000002..5 ctl 80400310 surf 00000000:00000000 pitch 00000000
[amdgop] crtc da tela 00000000 surf-mc_base 00000000 (dentro da VRAM do MC)
[amdgop] copia do quadro inteiro: ciclos 004F81F0
```

Os offsets conferem: o `GB_ADDR_CONFIG` lido (`22011003`) e o valor
"golden" da Polaris 10 no `gfx_v8_0.c`, e o CRTC 0 mostra o feixe andando
(`pos`). O que a placa diz:

- **VRAM: 4096 MB GDDR5** (`seq_misc0` bits 31:28 = 5). A CPU ve a VRAM no
  BAR0 em `0xFB_0000_0000`, e a tela comeca no inicio dela (`fb-bar0 0`);
- **a GPU ve a VRAM em `0xF4_0000_0000`..`0xF4_FFFF_FFFF`** (`fb_location`
  base `F400`, topo `F4FF`), a mesma base da Barcelo. AGP e abertura de
  sistema zeradas e `VM_CONTEXT0_CNTL` bit 0 = 0: **nao ha GART nem VM**
  ligados (etapa D comeca do zero);
- **motores parados**: `GRBM_STATUS` bit 31 (GUI_ACTIVE) = 0; `CP_ME_CNTL`
  `15000000` = CE, PFP e ME em halt; `CP_MEC_CNTL` `50000000` = MEC1 e MEC2
  em halt; `RLC_CNTL` 0 = RLC desligado. Nenhum microcodigo de GFX rodando:
  as etapas E e F carregam tudo;
- **SMC**: `SMC_RESP_0` = 1 (`PPSMC_Result_OK` da ultima mensagem). Indica
  um firmware do SMU respondendo, mas so a etapa C confirma;
- **tela no CRTC 0**: ligado (`CRTC_MASTER_EN`), superficie
  `0xF4_0000_0000` (inicio da VRAM), pitch 1920, 1920x1080;
  `GRPH_CONTROL` `0A10800A` = 32 bpp, ARGB8888, `ARRAY_LINEAR_ALIGNED`
  (linear: por isso a CPU escreve direto). O CRTC 1 tem a mesma superficie,
  mas esta desligado (sobra do GOP); os CRTCs 2 a 5 estao vazios;
- **cursor desligado** em todos os CRTCs (`CUR_CONTROL` bit 0 = 0,
  endereco 0): a etapa B parte de um estado limpo;
- copia do quadro inteiro: 5.210.608 ciclos (igual ao boot anterior).

Faltou de novo a linha `fim` (ciclos por quadro): o log termina em "ativo
de novo" (uma ida e volta com Ctrl+F1), entao a sessao nao saiu do WIN com
Esc.

### Etapa B: cursor pelo DCE 11.2 (`AMDCUR.DLL`, 2026-11-17)

O `AMDCUR.DLL` (o mesmo fonte com `-DAMD_CURSOR`) ganhou um caminho Polaris,
escolhido por `pci_id == 1002:67DF`. Ele segue `dce_v11_0_lock_cursor`,
`show_cursor`, `hide_cursor` e `cursor_move_locked` do amdgpu (Linux 6.12),
sempre no CRTC da tela achado na etapa A:

- toda escrita fica entre `CUR_UPDATE.CURSOR_UPDATE_LOCK` = 1 e 0 (a placa
  aplica tudo junto no proximo quadro);
- imagem 64x64 ARGB pre-multiplicado 16 MB adiante do inicio da VRAM, como
  na Barcelo: CPU `fb + 0x01000000` (`0xFB_0100_0000`), GPU
  `0xF4_0100_0000`, conferido dentro de `MC_VM_FB_LOCATION`; os 16 KB que
  estavam la sao guardados e devolvidos no fim;
- `CUR_SURFACE_ADDRESS(_HIGH)`, `CUR_SIZE` = 63/63 (64x64: a placa le com
  pitch 64), `CUR_CONTROL`: `CURSOR_EN` 1, `CURSOR_MODE` 2 (24.8
  pre-multiplicado), sem `2X_MAGNIFY`; os outros campos ficam como o GOP
  deixou;
- diferenca do DCN: no DCE o `CUR_POSITION` e o **canto de cima** da imagem
  (a placa nao subtrai o hot spot). O driver faz `ponta - hot`, e o que passa
  da borda esquerda/de cima vai para `CUR_HOT_SPOT` (recorte), como o Linux;
- `cursor_move` so escreve `CUR_POSITION`/`CUR_HOT_SPOT` (com o lock);
  suspender (Ctrl+F1) e sair desligam `CURSOR_EN`;
- sem CRTC da tela ou com imagem invalida, recusa e a CPU continua
  desenhando a seta.

No log, a ativacao escreve `[amdcur] polaris crtc ... cur_ctl ... size ...
update ...`. Esperado: `cur_ctl` com o bit 0 e `0x200` ligados, `size
003F003F`, e `update` sem o bit 16 (lock solto).

Instalado em `E:` (2026-11-17): `D:\SODOS\DRV\AMDCUR.DLL` (o anterior em
`AMDCUR.OLD`) e `D:\SODOS.CFG` com `driver=AMDCUR.DLL` (o anterior em
`D:\SODOS.BAK`). **Para desfazer**, basta voltar para `driver=AMDGOP.DLL`.

Teste: entrar no `win`, mover o mouse (a seta deve seguir sem rastro e sem
redesenhar a tela), Ctrl+F1 e Ctrl+F7 (a seta some e volta), sair com Esc e
trazer o `E:\LOG\GPU.LOG`.

**Primeiro boot com o cursor (2026-11-17): a seta da placa apareceu e segue
o mouse, mas com metade da altura e um bloco de ruido logo abaixo dela.**
Causa: o DCE 11 le a imagem do cursor com **pitch fixo de 128 pixels** (o
tamanho maximo), nao com a largura do `CUR_SIZE`. Com a imagem em 64x64, a
linha `r` da tela vinha da linha `2r` da imagem (seta achatada) e as linhas
32..63 liam os 16 KB seguintes da VRAM, fora da imagem (o ruido). O Linux
nunca ve isso porque sempre usa 128x128 (`max_cursor_width`).

Correcao: no caminho Polaris a imagem passou a 128x128 (64 KB, guardados e
devolvidos como antes) e `CUR_SIZE` = 127/127, igual ao amdgpu. A Barcelo
(DCN, com pitch programavel) continua em 64x64. O nome no TOP virou "amdcur
(Radeon, GOP, cursor da placa)".

O `GPU.LOG` desse boot nao tem a linha `[amdcur] polaris ...`: o log so e
regravado ao suspender, voltar e sair, e a sessao nao passou por nenhum
deles depois de o cursor ligar.

**Segundo boot, imagem 128x128 (2026-11-17):**

```
[gpu] ativo: amdcur (Radeon, GOP, cursor da placa)
[amdcur] polaris crtc 00000000 imagem gpu 000000F4:01000000 cur_ctl 04000211 size 007F007F update 00000000
[gpu] cursor pela placa: amdcur (Radeon, GOP, cursor da placa)
[gpu] desativado: fim do WIN
[amdgop] fim: quadros 000003B9 ciclos/quadro 00378695 pixels/quadro 0016899E (quadro inteiro: ciclos 004F6A70 pixels 001FA400)
```

- **na tela: a seta tem o tamanho certo e o ruido sumiu** (conferido pelo
  usuario); a correcao do pitch 128 esta confirmada;
- `cur_ctl 04000211`: `CURSOR_EN`, `CURSOR_MODE` 2, o resto como o GOP
  deixou; `size 007F007F` (128x128); `update 00000000` (lock solto, nada
  pendente): o cursor foi aceito pelo kernel ("cursor pela placa");
- saida limpa com Esc ("desativado: fim do WIN"), com a imagem devolvida;
- 953 quadros, **3.638.933 ciclos por quadro** contra 5.204.592 da copia
  inteira (1,4 vez menos) e 1.476.766 pixels por quadro (71% da tela). Na
  Barcelo foram 10,7% da tela: aqui a sessao redesenhou areas grandes (a
  pagina do C8X no Firefox), entao o ganho das areas e pequeno. Mover o
  mouse ja nao entra nessa conta: so escreve `CUR_POSITION`;
- falta exercitar Ctrl+F1/Ctrl+F7 com o cursor da placa (nao houve nesta
  sessao).

### Etapa C: estado do SMC (`AMDGOP.DLL`, 2026-11-17)

O SMC e o processador do SMU7 (energia, clocks, tensoes). No VI o amdgpu
carrega os microcodigos de SDMA e GFX **pelo SMU** (`AMDGPU_FW_LOAD_SMU`),
entao o que fazer nas etapas E e F depende de o firmware do SMU ja estar
rodando ou nao. O `polaris_smc_diag()` (dentro da etapa A) le pela porta
indireta, como `vi_smc_rreg`: endereco em `SMC_IND_INDEX_11` (`0x1AC`),
valor em `SMC_IND_DATA_11` (`0x1AD`), offsets de `smu_7_1_3_d.h`. A unica
escrita e o indice, devolvido ao valor de antes no fim.

| Endereco SMC | Registrador | O que diz |
|---|---|---|
| `0x80000000` | `SMC_SYSCON_RESET_CNTL` | bit 0 `rst_reg`: SMC em reset |
| `0x80000004` | `SMC_SYSCON_CLOCK_CNTL_0` | bit 0 `ck_disable`: clock do SMC parado |
| `0x80000370` | `SMC_PC_C` | contador de programa do SMC |
| `0xE0003088` | `SMU_STATUS` | bit 0 `SMU_DONE` |
| `0xE00030A4` | `SMU_FIRMWARE` | bit 16 `SMU_MODE` (modo protegido), bit 17 `SMU_SEL` |
| `0x3F000` | `FIRMWARE_FLAGS` | bit 0 `INTERRUPTS_ENABLED` (o firmware terminou de iniciar) |
| `0x3F010` | `FEATURE_STATUS` | bit 13 `VOLTAGE_CONTROLLER_ON` (`polaris10_is_dpm_running`) |
| `0x20000` | `SMU7_Firmware_Header` | versao, tamanho, flags, entrada e tamanho do codigo |

O log termina com o veredito de `smu7_is_smc_ram_running`: **RODANDO** se
`ck_disable` = 0 e `SMC_PC_C >= 0x20100`, senao **PARADO**, e se o SMU esta
em modo protegido. Se estiver rodando, o `polaris10_start_smu` do Linux nao
recarrega o firmware: as etapas seguintes so mandam mensagens ao SMU. Se
estiver parado, a proxima etapa e carregar o `polaris10_smc.bin` (modo
protegido ou nao, conforme `SMU_MODE`).

**Primeiro boot com a etapa C (2026-11-17):**

```
[amdgop] smc msg 00000000 resp 00000001
[amdgop] smc rst 00000000 ck 01000000 pc 00002B4C smu_status 00000000 smu_fw 00030006
[amdgop] smc fw_flags 8791F2F6 feature_status 6DFE4798 hdr versao 55B3F277 tam CFDEA551 flags 7FEBFFB5 entrada F118A16C codigo 08483B6E
[amdgop] smc PARADO (sem firmware rodando), modo protegido
```

- **O SMC esta ligado, mas so na ROM de boot**: fora de reset (`rst` 0) e
  com clock (`ck_disable` = 0), mas o contador de programa esta em
  `0x2B4C`, abaixo de `0x20100` (onde fica o firmware na RAM do SMC). E o
  estado que o amdgpu chama de "SMC RAM not running": o GOP/VBIOS nao
  carregou o firmware do SMU;
- a RAM do SMC so tem lixo: `FIRMWARE_FLAGS`, `FEATURE_STATUS` e o
  cabecalho em `0x20000` sao valores aleatorios (memoria nunca escrita).
  Sem firmware, o `SMC_RESP_0` = 1 da etapa A nao quer dizer nada;
- **`SMU_FIRMWARE` = `00030006`**: `SMU_MODE` (bit 16) = 1, **modo
  protegido**, e `SMU_SEL` (bit 17) = 1 (chave de producao). O Linux iria
  por `polaris10_start_smu_in_protection_mode`: o firmware tem de ser a
  imagem **assinada** da AMD, e o SMC confere a assinatura;
- qual imagem: a RX 570 e `1002:67DF` revisao `EF`, que o amdgpu marca como
  "kicker" (`ASICID_IS_P20` em `amdgpu.h`), entao o arquivo e
  **`amdgpu/polaris10_k_smc.bin`** do linux-firmware (`amdgpu_cgs.c`);
- consequencia para as etapas seguintes: no VI os microcodigos de SDMA e GFX
  sao carregados **pelo SMU** (`AMDGPU_FW_LOAD_SMU`), entao antes de ligar
  qualquer motor o SODOS tem de carregar e iniciar esse firmware. Isso vira
  a etapa C2 (abaixo).

Nessa sessao tambem: 469 quadros, 2.563.120 ciclos por quadro contra
5.204.493 da copia inteira (2,0 vezes menos, 50% da tela por quadro), e o
cursor da placa ligou de novo sem ruido.

### Etapa C2: firmware do SMU (`AMDSMC.DLL`, 2026-11-17)

O `AMDSMC.DLL` e o mesmo `amdgop.c` com `-DAMD_SMC` (que inclui o
`AMD_CURSOR`): tela, areas, cursor do DCE e, no `init`, a carga do firmware
do SMU. Segue `polaris10_start_smu_in_protection_mode`,
`smu7_upload_smu_firmware_image` e `smu7_send_msg_to_smc_offset` (Linux
6.12, `pm/powerplay/smumgr`):

1. se o SMC ja roda firmware (`ck_disable` 0 e `SMC_PC_C >= 0x20100`, por
   exemplo numa segunda entrada no WIN), so registra e nao mexe em nada;
2. exige `SMU_FIRMWARE` com modo protegido (bit 16) e chave de producao
   (bit 17); outro caso usaria outra imagem e outra sequencia, entao nao
   carrega;
3. le `\SODOS\FW\P10KSMC.BIN` (o `amdgpu/polaris10_k_smc.bin` do
   linux-firmware, em `firmware/amdgpu/` com a licenca) e confere o
   `smc_firmware_header_v1_0`: tamanho total, versao 1, ucode multiplo de
   4 dentro do arquivo, ate 128 KB, inicio em `0x20000`;
4. reset do SMC (`SYSCON_RESET_CNTL.rst_reg` 1), ucode na RAM do SMC a partir
   de `0x20000` por `SMC_IND_INDEX_11`/`DATA_11` com `AUTO_INCREMENT_IND_11`
   (`SMC_IND_ACCESS_CNTL` bit 11), auto-incremento desligado no fim;
5. `SMU_STATUS` 0, clock ligado, reset solto; espera `RCU_UC_EVENTS`
   `INTERRUPTS_ENABLED` (a ROM de boot pronta);
6. mensagem `PPSMC_MSG_Test` (`0x100`) com argumento `0x20000`
   (`SMC_MSG_ARG_0` `0xA4`, `SMC_RESP_0`, `SMC_MESSAGE_0`): a ROM confere a
   assinatura e responde em `SMU_STATUS` (`SMU_DONE`, `SMU_PASS`);
7. com `SMU_PASS`, zera `FIRMWARE_FLAGS`, pulsa o reset e espera
   `FIRMWARE_FLAGS.INTERRUPTS_ENABLED` (o firmware iniciou).

Toda espera tem limite (1 a 2 s pelo `k->ms` e um teto de voltas), o indice
do SMC volta ao valor de antes, e qualquer falha so vai para o log: a tela e
o cursor nao dependem do SMU. Codigos no log: `-1` nao tentou (arquivo,
modo, kernel antigo), `-2` a ROM nao ligou as interrupcoes, `-3` sem
`SMU_DONE`, `-4` assinatura recusada (`SMU_PASS` 0), `-5` aceito mas nao
iniciou.

**Leitura de arquivo pelos drivers.** A `gpu_kapi` ganhou, no fim, `ext`
(`GPU_KAPI_EXT`, "FWRD"), `fw_size` e `fw_read`, que leem
`X:\SODOS\FW\<nome>` (X = unidade do `SODOS.CFG`, ou D:; nome sem pastas).
O `GPU_ABI` continua 1: os DLLs antigos nao olham os campos novos, e um DLL
novo num kernel antigo ve `ext` diferente e passa sem eles. O
`make disk-files`/`make sendpc` copia o firmware para `\SODOS\FW\P10KSMC.BIN`
(e a licenca em `LICAMDGP.TXT`).

**Testes sem a placa (2026-11-17):**

- `make test-amdsmc`: o `amdgop.c` com `AMD_SMC` contra um SMC simulado no
  host (`drivers/amdgop/smcsim.c`): porta indireta com auto-incremento, RAM
  do SMC, reset/clock, a ROM que liga as interrupcoes, confere a imagem na
  mensagem Test e inicia o firmware no reset seguinte. 9 cenarios, 0
  falhas: carga normal (RAM = ucode, Test com `0x20000`, `FIRMWARE_FLAGS`,
  SMC rodando, cursor ainda funciona), firmware ja rodando (nenhuma
  escrita), imagem adulterada (`-4`, nao fica rodando), sem arquivo,
  modo nao protegido, ROM travada (`-2` dentro do limite), cabecalho
  invalido, `gpu_kapi` antiga, indice devolvido;
- QEMU, `-vga std` com o `SODOS.CFG` apontando a Bochs (`1234:1111`) para o
  `AMDSMC.DLL`: o kernel leu os 130.244 bytes pelo `fw_read`, o cabecalho
  conferiu, "placa nao e a RX 570: nada carregado", driver ativo, cursor da
  placa recusado (sem DCE), desktop normal;
- QEMU, `-device virtio-vga`: o `VIRTGPU.DLL` (sem mudanca) continua ativo
  com a `gpu_kapi` nova, cursor pela placa.

O que a simulacao nao cobre: o comportamento real da ROM do SMC (a
assinatura, os tempos) e o efeito do firmware rodando sobre clocks e
ventoinha. Isso so a placa responde: o `D:\SODOS.CFG` do desktop passa a
`driver=AMDSMC.DLL` (o anterior em `D:\SODOS.BK2`). Para voltar, basta
`driver=AMDCUR.DLL`. O firmware fica carregado ate desligar o PC (um
reinicio a quente para o Windows encontra o SMC ja rodando, como depois do
amdgpu do Linux).

**Primeiro boot com o `AMDSMC.DLL` (2026-11-18): o firmware do SMU
carregou e iniciou na RX 570.** Do `\LOG\SERIAL.LOG` (a primeira entrada no
WIN; o `GPU.LOG` so guarda a ultima):

```
[amdgop] smc rst 00000000 ck 01000000 pc 000028DC smu_status 00000000 smu_fw 00030006
[amdgop] smc fw_flags 00000001 feature_status 0001E083 hdr versao 02171113 tam 000000B4 flags 00000000 entrada 00020100 codigo 0001D2B8
[amdgop] smc PARADO (sem firmware rodando), modo protegido
[amdsmc] P10KSMC.BIN bytes 0001FCC4 cabecalho 00000024 v00000001 ucode_versao 00171100 ucode 0001FBC4 em 00000100 inicio 00020000
[amdsmc] firmware do SMU RODANDO: versao 00171100 pc 00024220 flags 00000001 resp_test 00000001
[gpu] ativo: amdsmc (Radeon, GOP, cursor, SMU)
[gpu] cursor pela placa: amdsmc (Radeon, GOP, cursor, SMU)
```

E a segunda entrada no WIN, no mesmo boot (`GPU.LOG`):

```
[amdgop] smc msg 00000100 resp 00000001
[amdgop] smc rst 40000000 ck 01000000 pc 0002421C smu_status 00000003 smu_fw 0003001E
[amdgop] smc fw_flags 00000001 feature_status 00000000 hdr versao 02171100 tam 000000B4 flags 00000000 entrada 00020100 codigo 0001D250
[amdgop] smc RODANDO (firmware do SMU na RAM do SMC), modo protegido
[amdsmc] firmware do SMU ja roda: pc 0002055C flags 00000001 (nada a carregar)
```

- antes da carga, o SMC estava na ROM (`pc 28DC`), mas a RAM dele ainda
  tinha o firmware que o **driver do Windows** carregou na sessao anterior
  (cabecalho com versao `02171113`, entrada `0x20100`): o reinicio a quente
  reinicia o SMC, mas nao apaga a RAM. Por isso o diagnostico decide por
  `SMC_PC_C`, nao pelo conteudo da RAM;
- a ROM aceitou a assinatura (`resp_test 1`, `SMU_STATUS` = 3:
  `SMU_DONE` e `SMU_PASS`) e o firmware iniciou (`FIRMWARE_FLAGS` bit 0,
  `pc 0x24220`, dentro do firmware). O cabecalho na RAM passou a ser o do
  linux-firmware (`02171100`, codigo `0x1D250`);
- na segunda entrada o driver so conferiu e nao mexeu em nada;
  `FEATURE_STATUS` = 0: nenhum recurso de energia (DPM) ligado, como
  esperado: o Linux so liga o DPM depois de mandar as tabelas ao SMU;
- a tela e o cursor da placa seguiram normais; nessa sessao 96 quadros,
  1.169.736 ciclos por quadro (4,4 vezes menos que a copia inteira).

### Etapa E: motor de copia SDMA0 (`AMDSDMA.DLL`, 2026-11-18)

**Ordem trocada com a D.** Para ligar a SDMA nao e preciso GART: o anel, o
rptr, o fence, a tabela do SMU e o microcodigo ficam todos na **VRAM**, que a
CPU escreve pela abertura do BAR0 e a placa le pelo endereco do MC
(`0xF4_xxxx_xxxx`, VMID 0, VM desligada). A GART (etapa D) so e preciso
quando a SDMA tiver de ler a RAM do PC (o back buffer do kernel), para o
`present` pela placa.

O `AMDSDMA.DLL` e o `amdgop.c` com `-DAMD_SDMA` (que inclui `AMD_SMC` e
`AMD_CURSOR`). Depois de o firmware do SMU estar rodando (etapa C2):

1. **microcodigo pelo SMU**, como `smu7_request_smu_load_fw` (o Linux 6.12
   nao tem mais carga direta para a Polaris): le `\SODOS\FW\P10SDMA.BIN`
   (`amdgpu/polaris10_sdma.bin`), poe o ucode na VRAM (32 MB + 4 KB), monta
   uma `SMU_DRAMData_TOC` com uma `SMU_Entry` (id 1 = SDMA0, versao, endereco
   MC, tamanho), manda `SMU_DRAM_ADDR_HI/LO` (`0x252/0x253`, 800 KB de VRAM
   para o SMU), `DRV_DRAM_ADDR_HI/LO` (`0x250/0x251`, a TOC) e
   `LoadUcodes` (`0x254`) com a mascara `0x2`, e espera o bit em
   `SMU74_SoftRegisters.UcodeLoadStatus` (ponteiro em `0x20030` do cabecalho
   do firmware do SMU; no `polaris10_k_smc.bin` os SoftRegisters ficam em
   `0x3FA24`, o campo em `+108`);
2. **anel** (`sdma_v3_0_gfx_resume`, so a SDMA0): golden settings da
   Polaris 10, F32 em HALT, anel de 4 KB (`RB_SIZE` 10), rptr com writeback,
   sem doorbell e sem polling de wptr (o wptr vai pelo registrador,
   `GFX_RB_WPTR` em bytes), `RB_ENABLE`, `IB_ENABLE`, F32 solto,
   `AUTO_CTXSW`;
3. **testes**, cada um terminado por um `FENCE` na VRAM que a CPU espera
   (com `sfence` + `HDP_MEM_COHERENCY_FLUSH_CNTL` antes de a placa ler e
   `HDP_DEBUG0` antes de a CPU ler): escrita de uma palavra
   (`sdma_v3_0_ring_test_ring`), `CONST_FILL` de 4 MB (2 pacotes de 2 MB),
   `COPY` linear de 4 MB (4 pacotes de 1 MB, limite do Linux `0x1FFFFF`),
   conferidos pela CPU uma pagina por vez; e, para comparar, a CPU
   preenchendo os mesmos 4 MB.

Mapa da VRAM usado (todo dentro dos 64 MB que o kernel mapeia; a tela GOP
ocupa os primeiros 8 MB e o cursor fica em 16 MB):

| Deslocamento | O que |
|---|---|
| `0x02000000` | TOC do SMU |
| `0x02001000` | ucode da SDMA0 |
| `0x02100000` | 800 KB do SMU (`SMU_DRAM_ADDR`) |
| `0x02200000` | anel (4 KB) |
| `0x02201000` | rptr; `+0x80` teste de escrita; `+0xC0` fence |
| `0x02400000`, `0x02800000` | areas A e B dos testes (4 MB cada) |

Falhas so vao para o log e deixam a SDMA em HALT; a tela e o cursor nao
dependem dela. Codigos (`sd_res`): `-1` nao tentou (tela fora da VRAM do MC,
SoftRegisters invalido, sem arquivo), `-3` o SMU nao carregou
(`UcodeLoadStatus`), `-11` sem fence no teste de escrita, `-12` palavra
errada, `-13`/`-14` preenchimento, `-15`/`-16` copia. No fim do WIN
(`fini`) a SDMA volta ao HALT.

**Testes sem a placa (2026-11-18):**

- `make test-amdsmc` agora roda tambem o `smcsim.c` com `-DAMD_SDMA`: o
  SMU simulado responde `0xFE` sem firmware, guarda os enderecos das
  mensagens, le a TOC da VRAM simulada e confere o ucode contra o arquivo; a
  SDMA simulada executa o anel (WRITE, FENCE, CONST_FILL, COPY, NOP) a cada
  escrita do wptr e escreve o rptr. Cenarios novos, 0 falhas: tudo ligado
  (TOC e SMU_DRAM nos enderecos certos, `UcodeLoadStatus`, `RB_BASE` e
  tamanho, F32 solto, rptr = wptr, os tres testes certos, `fini` em HALT),
  SMU que nao carrega (`-3`, anel desligado), SDMA que nao anda (`-11`
  dentro do limite, deixada em HALT) e sem `P10SDMA.BIN` (`-1`). A
  simulacao com o firmware real achou um erro: o limite que eu tinha posto
  para os SoftRegisters (`<= 0x3F000`) recusaria o `0x3FA24` de verdade;
- QEMU, Bochs apontada para o `AMDSDMA.DLL`: o kernel leu os dois firmwares,
  "placa nao e a RX 570: SDMA nao liga", driver ativo, desktop normal.

O que a simulacao nao cobre: se o SMU aceita uma TOC so com a SDMA0 (o
Linux pede os sete microcodigos de uma vez), os tempos reais e o formato do
`CONST_FILL` (o Linux manda so o OP no cabecalho; se o padrao de 32 bits
nao vier certo, o log mostra a primeira palavra lida). O `D:\SODOS.CFG` do
desktop passa a `driver=AMDSDMA.DLL` (o anterior em `D:\SODOS.BK3`); para
voltar, `driver=AMDSMC.DLL`.

**Primeiro boot com o `AMDSDMA.DLL` (2026-11-18): a SDMA0 anda na RX
570.** Do `\LOG\SERIAL.LOG`:

```
[amdsmc] firmware do SMU RODANDO: versao 00171100 pc 00020550 flags 00000001 resp_test 00000001
[amdsdma] P10SDMA.BIN bytes 00003194 v00000001 ucode_versao 0000003A ucode 00003094 em 00000100
[amdsdma] soft_regs 0003FA24 status antes 00000000 toc 000000F4:02000000
[amdsdma] ucode da SDMA0 carregado pelo SMU: versao 0000003A bytes 00003094 status 00000002
[amdsdma] anel 000000F4:02200000 rb_cntl 00001015 f32 00000000 status 46DEE557
[amdsdma] escrita pela SDMA ok
[amdsdma] preenchimento de 4 MB: ciclos 002A02BD paginas erradas 00000400 (primeira palavra 3C3C3C3C)
[amdsdma] testes falharam: 00000004 (SDMA parada)
```

- o SMU aceitou a TOC so com a SDMA0 e carregou o microcodigo
  (`UcodeLoadStatus` = 2): a duvida principal da etapa ficou respondida;
- o anel ligou (`RB_SIZE` 10, rptr com writeback, F32 solto) e a SDMA
  **executou** a escrita e os fences: o motor de copia funciona;
- o preenchimento rodou nos 4 MB (todas as 1.024 paginas escritas, em
  2.753.213 ciclos), mas com `3C3C3C3C`: o `CONST_FILL` so com o OP no
  cabecalho (como o Linux manda) tem `fillsize` 0, e a RX 570 repete o
  **byte** baixo do dado. O Linux nao percebe porque so usa o fill para
  zerar. Corrigido: o cabecalho leva `fillsize` 2 (palavra de 32 bits), e o
  `smcsim.c` passou a imitar a placa (`fillsize` 0 = byte), entao este erro
  agora quebra a simulacao;
- a copia nao rodou nesse boot (os testes param no primeiro erro).

So o `AMDSDMA.DLL` mudou (copiado direto para `E:\SODOS\DRV`, sem kernel
novo). Falta o boot que confirme preenchimento e copia.

**Segundo boot, `fillsize` 2 (2026-11-18): SDMA0 funcionando na RX 570.**

```
[amdsdma] escrita pela SDMA ok
[amdsdma] preenchimento de 4 MB: ciclos 0029E4D0 paginas erradas 00000000 (primeira palavra 5AA5C33C)
[amdsdma] copia de 4 MB: ciclos 002A2137 paginas erradas 00000000
[amdsdma] (CPU preenchendo os mesmos 4 MB: ciclos 00270380)
[amdsdma] SDMA0 FUNCIONANDO
...
[amdsdma] SDMA0 parada (fim)
```

- escrita, preenchimento de 4 MB (padrao de 32 bits certo) e copia de 4 MB
  VRAM -> VRAM conferidos pagina por pagina, sem erro; a SDMA parou no Esc;
- tempos medidos de ponta a ponta (do pacote ao fence visto pela CPU):
  preenchimento 2.745.552 ciclos, copia 2.761.015, a CPU preenchendo pela
  abertura 2.556.800. A placa ainda nao e mais rapida que a CPU nisso: os
  dois tempos da SDMA sao quase iguais, sinal de que o custo nao e a
  memoria (a copia le e escreve o dobro). Suspeitos: o clock da SDMA/memoria
  (o firmware do SMU roda sem DPM, provavelmente no nivel mais baixo) e a
  espera pela CPU (cada volta invalida o HDP e le a VRAM pelo PCIe). A
  vantagem que ja existe: enquanto a SDMA trabalha a CPU fica livre;
- quadros dessa sessao: 2.334, 4.111.419 ciclos por quadro (80% da tela,
  com o Firefox aberto).

### Etapa D, primeira parte: a SDMA le a RAM e copia a tela (`AMDSDMA.DLL`, 2026-11-18)

**Sem GART, de proposito.** O MC esta como o GOP deixou (etapa A):
`VM_CONTEXT0` desligado e `MC_VM_MX_L1_TLB_CNTL.SYSTEM_ACCESS_MODE` = 0
("PA only"). Nesse modo um endereco fora de `MC_VM_FB_LOCATION` deveria ir
direto para a RAM pelo endereco fisico. O back buffer do kernel fica em
`0x100000` (`GFX_BACK_PHYS`, fisico = virtual, abaixo de 4 GB) e o `k->alloc`
tambem devolve fisico = virtual. Se a placa ler a RAM assim, o `present` pela
placa nao precisa de tabela de paginas; a GART (a segunda parte da D) so
volta a ser preciso se esse modo nao funcionar ou para memoria acima do que o
modo alcanca.

Depois de a SDMA0 passar nos testes da etapa E, o `sd_teste_ram()`:

1. enche 64 KB de RAM (`k->alloc`) com um padrao e copia para a VRAM (COPY
   linear, endereco = fisico da RAM); a CPU confere;
2. zera a area B pela SDMA e copia um retangulo 64x32 de uma imagem
   256x64 na RAM para (100,10) de uma imagem de 1920 de largura na VRAM com
   **COPY sub-janela** (`sub_op` 4, `elementsize` 2 = 4 bytes, pitch e
   tamanhos - 1, como o `cik_sdma` do Mesa para GFX8); a CPU confere o
   retangulo e que em volta dele continua zero.

**So leitura da RAM:** nenhum pacote manda a placa escrever na RAM.

Se passar, o `present` vira a placa (`sd_present`): uma sub-janela por area
alterada (back buffer na RAM -> framebuffer na VRAM, pitch de cada lado), um
fence no fim e espera de ate 200 ms; acima de 40 areas, um quadro inteiro.
Qualquer falha (fence que nao vem) para a SDMA, desliga o caminho e a CPU
copia o quadro, como antes. Se o teste da RAM falhar, a SDMA continua ligada
mas o `present` segue pela CPU. No fim, o log diz quantos quadros a SDMA
copiou (`[amdsdma] quadros pela SDMA ... falhas ...`).

**Testes sem a placa (2026-11-18):** o `smcsim.c` (com `AMD_SDMA`) trata o
endereco fora da VRAM como ponteiro do host (modo PA) e executa a sub-janela.
Cenarios novos, 0 falhas: teste da RAM passa e liga o present; duas areas
(uma passando da borda, recortada) copiadas da RAM para a tela e nada fora
delas; quadro inteiro; a SDMA para no meio da sessao e a CPU copia o quadro
(caminho desligado, SDMA em HALT); placa que le lixo da RAM (o present fica
na CPU, a SDMA continua ligada). QEMU (Bochs com `AMDSDMA.DLL`): desktop
normal.

O que so a placa responde: se o modo PA realmente leva a SDMA a RAM (com o
endereco fisico e coerente com a cache da CPU) e se a sub-janela tem o
formato certo na Polaris. O teste para antes de usar; nada escreve na RAM.

**Primeiro boot com o present pela SDMA (2026-11-18): a placa copiou a
tela, mas a parte de cima saiu errada.**

```
[amdsdma] RAM -> VRAM linear 64 KB: ciclos 00018A8B erradas 00000000 (palavra 0: A5000000 esperado A5000000)
[amdsdma] RAM -> VRAM sub-janela 64x32: erradas 00000000 fora do retangulo 00000000 (pixel 0: 3A452310 esperado 3A452310)
[amdsdma] a SDMA le a RAM (modo PA, sem GART): o present passa a ser pela placa
...
[amdsdma] quadros pela SDMA 000000F3 falhas 00000000
[amdgop] fim: quadros 000000F3 ciclos/quadro 002F5A20 pixels/quadro 000DFE32
```

- o modo PA funciona: a SDMA leu a RAM (linear e sub-janela conferidas) e
  copiou 243 quadros sem nenhum fence perdido, com 3.103.264 ciclos por
  quadro e 917.042 pixels por quadro: ~3,4 ciclos por pixel, contra ~2,5 da
  CPU (5,2 milhoes de ciclos pela tela inteira de 2.073.600 pixels). A
  comparacao com os 4.111.419 de outra sessao, feita no primeiro momento,
  era injusta (quadros maiores la): por pixel, a SDMA sozinha perde;
- mas na tela a parte de cima comecou **preta** e, mexendo, ganhou **riscos
  horizontais curtos** (foto do usuario); a janela de baixo (Command) saiu
  certa;
- causa: o GOP deixa a **abertura AGP** do MC ligada (`MC_VM_AGP_BOT` =
  `TOP` = `BASE` = 0 na etapa A: enderecos fisicos 0 a 4 MB). O back buffer
  comeca em 1 MB, entao as primeiras ~400 linhas da tela eram lidas por esse
  caminho, que nao ve o que esta na cache da CPU (os riscos tem o tamanho de
  uma linha de cache). O teste nao pegou porque o buffer dele (`k->alloc`)
  fica acima de 4 MB;
- correcao: antes de usar a RAM, o `sd_agp_desliga()` desliga a abertura
  como o Linux (`amdgpu_gmc_set_agp_default`: `BOT` = `0x3FFFF` > `TOP` = 0;
  o BOT e escrito primeiro) e o `fini` devolve o valor do GOP; e o teste da
  RAM ganhou um terceiro passo, `sd_teste_back()`, no **proprio back
  buffer**: a CPU escreve um padrao nos primeiros 64 KB (que ficam na
  cache), a SDMA copia na hora, a CPU confere e o conteudo antigo volta;
- o `smcsim.c` passou a imitar a placa: com a abertura ligada, ler o back
  buffer devolve zeros. Com a correcao, 0 falhas; tirando a linha que
  desliga a abertura (copia temporaria), o teste do back buffer recusa o
  present pela placa (6 falhas nos cenarios), ou seja, o erro do boot agora
  aparece na simulacao.

**Terceiro boot (abertura AGP desligada, 2026-11-18): tudo conferido.**

```
[amdsdma] abertura AGP ligada: bot 00000000 top 00000000 base 00000000 (fisico 00000000 a 00000003 MB): desligada, como no Linux
[amdsdma] back buffer (fisico 00100000) -> VRAM 64 KB: erradas 00000000 (palavra 0: 3C000000 esperado 3C000000)
[amdsdma] a SDMA le a RAM (modo PA, sem GART): o present passa a ser pela placa
...
[amdsdma] quadros pela SDMA 00000485 falhas 00000000
[amdgop] fim: quadros 00000485 ciclos/quadro 00521B62 pixels/quadro 001890AE
```

1.157 quadros pela SDMA sem falha, 5.380.962 ciclos e 1.609.902 pixels por
quadro: **3,34 ciclos por pixel**, de novo pior que os ~2,5 da CPU. Provavel
causa: o firmware do SMU roda sem DPM (`FEATURE_STATUS` 0), entao os clocks
da SDMA e da memoria devem estar no nivel mais baixo; e a CPU ficava parada
esperando cada copia.

### Present dividido entre a SDMA e a CPU (`AMDSDMA.DLL`, 2026-11-18)

Ligar o DPM (as tabelas de energia do VBIOS inteiras) e um projeto grande.
O que ja da para ganhar sem ele: as duas copiam **ao mesmo tempo**. O
`sd_present` corta cada area na horizontal; a SDMA recebe as linhas de baixo
(uma sub-janela por area, um fence no fim) e, enquanto ela trabalha, a CPU
copia as de cima pela abertura. Depois espera o fence. Pela conta (~0,30
pixel por ciclo da SDMA + ~0,40 da CPU) sai ~1,4 ciclo por pixel, ~40%
melhor que a CPU sozinha.

- A fatia da SDMA (`sd_parte`, em 1/1024) comeca em 440 (0,30 / 0,70) e se
  ajusta a cada quadro: se o fence ja tinha chegado quando a CPU acabou
  (folga), +16; se a espera passou de 1/8 do tempo da CPU (atraso), -16;
  fica entre 64 e 960.
- Quadros com menos de 65.536 pixels ficam so com a CPU: o fence e o HDP
  custam mais que a copia ali.
- Falha (fence que nao vem em 200 ms): SDMA parada, caminho desligado, e a
  CPU refaz o quadro inteiro.
- No fim, o log diz a fatia final, os pixels de cada lado e as folgas e os
  atrasos: `[amdsdma] quadros pela SDMA ... fatia da SDMA /1024 ... pixels
  SDMA ... CPU ... folgas ... atrasos ...`.

Testes (2026-11-18): `make test-amdsmc` com cenarios novos, 0 falhas: o
quadro e dividido (pixels dos dois lados) e sai certo; area pequena so pela
CPU; a SDMA parando no meio faz a CPU refazer o quadro inteiro. QEMU (Bochs
com `AMDSDMA.DLL`): normal. Na simulacao a SDMA trabalha na hora, entao o
paralelismo e o ajuste da fatia so a placa mede.

**Primeiro boot com o present dividido (2026-11-18): 1,56 vez mais rapido
que a CPU sozinha.**

```
[amdsdma] quadros pela SDMA 000012FB falhas 00000000 fatia da SDMA /1024 000001D8 pixels SDMA CA077FAD CPU DFFE73E2 folgas 0000000D atrasos 0000000B
[amdgop] fim: quadros 000012FB ciclos/quadro 0024223F pixels/quadro 00167202 (quadro inteiro: ciclos 004F622D pixels 001FA400)
```

| Caminho | Ciclos por pixel |
|---|---|
| CPU sozinha (copia da tela inteira) | 2,51 |
| SDMA sozinha (sessoes anteriores) | ~3,35 |
| **SDMA + CPU ao mesmo tempo** | **1,61** |

- 4.859 quadros, todos pelo caminho dividido, sem nenhuma falha; 2.368.063
  ciclos e 1.470.978 pixels por quadro;
- a fatia da SDMA terminou em 472/1024 (46%), perto da conta inicial (43%):
  so 13 folgas e 11 atrasos, entao ela ficou estavel;
- a conta previa ~1,4; deu 1,61. A diferenca e o custo fixo de cada quadro
  (montar os pacotes, o HDP flush, o fence) e alguma disputa no PCIe (a
  escrita da CPU e as respostas das leituras da SDMA descem pelo mesmo
  link);
- os contadores de pixels de cada lado estouraram 32 bits (7,1 G pixels na
  sessao); o log agora mostra milhares de pixels (`kpixels SDMA ... CPU`).

O proximo ganho de verdade vem do DPM (clocks da SDMA e da memoria acima do
minimo), que tambem deixaria a fatia da SDMA crescer.

### Ajustes do present dividido (2026-11-18)

- **Fatia pela velocidade medida.** A CPU copia a parte dela em blocos de
  64 linhas e, entre um bloco e outro, olha o fence; assim cada quadro mede
  quanto a SDMA levou (do envio ao fence) e quanto a CPU levou. A fatia
  ideal sai das duas velocidades: `pxs * Tcpu / (pxs * Tcpu + pxcpu * Tsdma)`
  (em 1/1024), media 3:1 com a anterior e entre 64 e 960. Antes eram passos
  fixos de 16; `folgas` agora conta os quadros em que a SDMA acabou antes da
  CPU e `atrasos` os em que a CPU esperou.
- **Copia pela CPU em 8 bytes** (`rep movsq`, mais o pixel impar no fim com
  `rep movsl`): metade das escritas pela abertura write-combining. Vale para
  todos os DLLs da AMD (`copia()` e a mesma).
- Testes: `make test-amdsmc` sem falhas, com um cenario novo de largura
  impar (o ultimo pixel e o vizinho fora da area); QEMU (Bochs, caminho da
  CPU) com a tela certa. Publicados so os DLLs (`AMDGOP`, `AMDCUR`, `AMDSMC`
  e `AMDSDMA`), sem kernel novo.

**Fora destes ajustes: o DPM.** Os clocks da SDMA e da memoria so sobem com
o DPM do SMU, que no Linux e o `smu7_hwmgr` + `polaris10_smumgr`: ler as
tabelas de energia do VBIOS (ATOM PowerPlay) e mandar ao SMU as tabelas de
tensao, clock, ventoinha e temperatura antes de ligar os niveis. Erro ali
nao e tela errada: e tensao ou refrigeracao erradas na placa. Fica como etapa
propria, feita com alguem acompanhando o PC (temperatura e ventoinha), nao
so com simulacao.

### Etapa M: dois monitores, parte 1 (`AMDSMC`/`AMDSDMA.DLL`, 2026-11-18)

O PC tem dois monitores na RX 570. O GPU.LOG mostra que o GOP so liga o
CRTC 0: o CRTC 1 tem a mesma imagem 1920x1080 configurada (`surf
F4:00000000`, pitch 1920), mas `CRTC_CONTROL` 0x80400310, com o
`CRTC_MASTER_EN` em 0. Acender a segunda saida e programar o PLL do pixel,
o codificador DIG e o transmissor (UNIPHY: DP com treino do link, ou
HDMI/DVI) e o CRTC 1. O Linux faz isso rodando as tabelas do AtomBIOS da
propria placa (`amdgpu_atombios_crtc.c`, `amdgpu_atombios_encoders.c`),
porque os valores dependem da placa (qual UNIPHY vai a qual conector,
espalhamento, tensao do PHY). Fazer isso as cegas pode travar a maquina,
e os logs se perdem.

Por isso a parte 1 so le, e copia o VBIOS para o log
(`drivers/amdgop/vbios.c`):

- VBIOS pela interface de ROM do SMC, como `vi_read_bios_from_rom`:
  `ixROM_INDEX` (0xC0600010) = 0 e leituras seguidas de `ixROM_DATA`
  (0xC0600014). So aceita a imagem com 0xAA55, " 761295520" em 0x30 e
  "ATOM" no cabecalho;
- tabela de objetos do AtomBIOS (`Object_Header`): cada conector (tipo,
  linha I2C do DDC, GPIO do HPD) e cada caminho conector -> codificadores;
- o nivel do pino de HPD de cada conector (`GPIO_Pin_LUT` -> `DC_GPIO_HPD_Y`,
  0x488F), ou seja, quais portas tem monitor (`MONITOR` no log);
- a temporizacao dos CRTCs 0 e 1 (`CRTC_H_TOTAL` 0x1B80 e seguintes);
- a copia do VBIOS (ate 64 KB) no log: `[vbios] OOOOO <64 bytes>`, linhas
  so de FF ou de 00 resumidas, e o FNV-1a no fim.
  `drivers/amdgop/vbios-extrai.py SERIAL.LOG vbios.rom` remonta e confere.

A copia tem cerca de 140 KB: cabe no `SERIAL.LOG` (192 KB), mas enche o
GPU.LOG (8 KB), e as linhas do `fim` do driver (quadros, fatia da SDMA)
ficam so no SERIAL.LOG. O SERIAL.LOG e gravado ao entrar no WIN e ao rodar
um programa ou o comando `USB`: depois de sair do WIN com Esc, rodar `USB`
grava o log com o `fim` do driver.

Simulacao (`make test-amdsmc`, cenario 16): ROM falsa com um conector DP e
um HDMI, HPD de um e dos dois, ROM que nao responde, copia remontada pelo
extrator igual a ROM.

**Primeiro log da parte 1 (2026-11-18).** VBIOS lido pelo par 0xC0600010/14:
59.904 bytes, fnv1a A98AC119 (remontado pelo extrator, confere). A placa tem
quatro saidas:

| Conector | Id | Codificador | Pino HPD (`DC_GPIO_HPD_Y`) | Monitor |
|---|---|---|---|---|
| 0 DisplayPort 1 | 0x3113 | UNIPHY2 link A (0x2121) | bit 28 = 0 | nao |
| 1 DisplayPort 2 | 0x3213 | UNIPHY2 link B (0x2221) | bit 24 = 0 | nao |
| 2 DisplayPort 3 | 0x3313 | UNIPHY1 link A (0x2120) | bit 0 = 1 | sim |
| 3 HDMI | 0x310C | UNIPHY1 link B (0x2220) | bit 26 = 1 | sim |

- O HPD e ativo em 1. O `ucPlugged_PinState` desta placa e 0 em todos os
  conectores e nao serve: a primeira versao marcou `MONITOR` nos dois DP
  vazios. Corrigido (vale o nivel 1).
- CRTC 0: 2080 x 1100 no total (1920x1080 com blanking reduzido, ~137 MHz).
  CRTC 1: temporizacao toda em 0, ou seja, o GOP nunca o programou; a
  segunda tela fica sem sinal ate o driver acende-la.
- Tabelas do AtomBIOS que o Linux usa para isso, todas presentes:
  `SetPixelClock` (v1.7), `DIGxEncoderControl` (v1.5),
  `UNIPHYTransmitterControl` (v1.6), `SetCRTC_UsingDTDTiming`,
  `EnableCRTC`, `BlankCRTC`, `SelectCRTC_Source`, `EnableGraphSurfaces`,
  `ProcessAuxChannelTransaction`, `DPEncoderService` e
  `ProcessI2cChannelTransaction` (EDID).
- A copia no log enchia o SERIAL.LOG (192 KB): agora so com
  `-DAMD_VBIOS_COPIA`; sem ela o log da so o tamanho e o fnv1a.

Parte 2, depois do log: interpretador do AtomBIOS (o `atom.c` do Linux, MIT)
testado no PC de desenvolvimento com a ROM desta placa; EDID do segundo
monitor pelo DDC; e entao acender o CRTC 1 com a mesma imagem (espelho).
A tela estendida (area de trabalho maior) precisa do kernel (`visual.c`
com duas telas), que fica para quando o kernel puder ser publicado sem
misturar o trabalho do WINE.

### Etapa M, parte 2: a segunda tela em espelho (`AMDDUAL.DLL`, 2026-11-18)

`AMDDUAL.DLL` = `AMDSDMA.DLL` + `-DAMD_TELA2`. O `SODOS.CFG` passa a usar
`driver=AMDDUAL.DLL`; para voltar, `driver=AMDSDMA.DLL`.

- **Interpretador do AtomBIOS** (`drivers/amdgop/atom.c`): o `atom.c` do
  Linux v6.6 (MIT, aviso de copyright mantido), copiado por um script que so
  troca o que e do kernel. As leituras da ROM tem limite (fora da imagem a
  tabela aborta), um laco preso no mesmo salto aborta em 2 s (no Linux,
  20 s), cada chamada tem um teto de 2 milhoes de instrucoes e de 3 s, o WS
  vem de uma pilha propria e o PS e um buffer de 2048 palavras (o Linux nao
  limita o indice).
- **Sequencia** (`drivers/amdgop/tela2.c`), a mesma ordem do modeset do
  `dce_v11_0` (crtc_prepare, encoder_prepare, crtc_mode_set, crtc_commit,
  encoder_commit):
  1. Acha a tela principal: o DIG ligado (`DIG_BE_EN_CNTL`) com a entrada
     no CRTC 0 (`DIG_FE_CNTL`).
  2. Escolhe a segunda: outro conector com monitor no HPD.
  3. `EnableDispPowerGating`, `UpdateCRTC_DoubleBufferRegisters` (trava),
     `EnableCRTC` (desliga), `SelectCRTC_Source` v1.3 (CRTC 1 -> DIGn).
  4. `SetPixelClock` v1.7 (148,5 MHz no PLL do PHY: COMBOPHY_PLL0..5, como
     o `dce_v11_0_pick_pll` da Polaris), `SetCRTC_UsingDTDTiming`
     (1920x1080 da CEA-861, que todo monitor HDMI/DVI aceita).
  5. A mesma superficie do CRTC 0 no CRTC 1, com o viewport, o buffer de
     linha, o DMIF e as marcas d'agua copiadas do CRTC 0;
     `SetCRTC_OverScan`, `EnableScaler`.
  6. `EnableCRTC` (liga), `BlankCRTC` (mostra), LUT identidade, destrava.
  7. `DIGxEncoderControl` v1.5 (STREAM_SETUP, SETUP_PANEL_MODE),
     `UNIPHYTransmitterControl` v1.6 (INIT e ENABLE) em modo DVI, ou seja,
     TMDS sem infoframes nem audio.
  8. O cursor da placa passa a ir nos dois CRTCs.
- Se uma tabela abortar, o driver desliga o transmissor e o CRTC 1. O `fini`
  tambem desliga a segunda tela.
- Se a segunda tela for DisplayPort, o driver so registra no log: ainda
  falta o treino do link (`atombios_dp.c`: AUX, padroes 1/2/3, tensao e
  pre-enfase).
- O driver so mexe no CRTC 1, no DIG, no PHY e no PLL da segunda saida.

**Simulacao com o VBIOS real** (`make test-amdsmc`, cenario 17, com
`RX570_ROM`, por padrao `/mnt/e/LOG/RX570.ROM`):

- O simulador recebe a ROM desta placa. A tela principal fica no DIG2
  (DP 3, UNIPHY1 link A) e a segunda tela no HDMI (DIG3, PHY D).
- Todas as tabelas rodam ate o fim, sem abortar.
- O simulador imita tres respostas do PHY, lidas no codigo do VBIOS com
  um desmontador:
  - `CMD_BUS_GLOBAL_FOR_TX_LANEn`: o VBIOS pede pelo bit 12 e espera o
    bit 13;
  - `PLL_WRAP_CNTRL`: liga pelo bit 14 e espera o PLL travar no bit 13;
  - `CMD_BUS_TX_CONTROL_LANEn`: espera a pista pronta no bit 8.
- Conferido: o CRTC 1 sai com a superficie do CRTC 0, o cursor vai nas
  duas telas e o `fini` desliga a segunda tela.
- Em todo o modeset, as escritas da sequencia vao so para o CRTC 1, o
  pipe 1, o DIG3, o PHY D (0x9AA1 a 0x9B3F, `UNIPHYD_*`, `SYMCLKD`) e o
  PLL dele. Do bloco do CRTC 0 so muda o `DPG_WATERMARK_MASK_CONTROL`,
  que a copia das marcas d'agua troca e devolve.
- O DIG3 termina com a entrada no CRTC 1, a saida em modo DVI e o HPD5.

Na placa, o log diz qual DIG e a tela principal. Se for o HDMI, a segunda
tela e o DP 3 e fica para o treino do link.

**Primeiro boot com o `AMDDUAL.DLL` (2026-11-18): a segunda tela acendeu em
espelho.**

```
[amdtela2] DIG 00000002 fe 01000000 be 00020400 be_en 00000101 <- tela principal (CRTC 0)
[amdtela2] TSC por ms 00479211 segunda tela: conector 00000003 dig 00000003 phy 00000003
[amdtela2] UNIPHYTransmitterControl v6 ENABLE v00000106 ok, instrucoes 0000011D
[amdtela2] CRTC 1: ctl 80410311 quadros 00000003 -> 00000004 DIG fe 01000001 be 40020800 be_en 00000101
[amdtela2] segunda tela LIGADA em espelho (CRTC 1)
```

- A tela principal era mesmo o DIG2: DP 3, modo DP (`be` 0x00020400).
- A segunda tela e o HDMI: DIG3, PHY D, modo DVI e HPD5.
- As 15 tabelas rodaram sem abortar, com o mesmo caminho da simulacao.
- O CRTC 1 varre a imagem: `CRTC_CONTROL` igual ao do CRTC 0 e o contador
  de quadros andando. O DIG3 recebe o CRTC 1 com o clock ligado.
- TSC calibrado: 4.690.449 ciclos por ms (4,69 GHz).

### Etapa M, parte 3: tela estendida e o `TELAS.EXE` (2026-11-18)

- **Escolha:** `telas=estendida` ou `telas=espelho` (o padrao) na secao
  `[video]` do `SODOS.CFG`. Fica nesse arquivo, e nao no `VIDEO.CFG`,
  porque o `VIDEOCFG.EXE` reescreve o `VIDEO.CFG` inteiro. Vale ao entrar
  no WIN.
- **`TELAS.EXE`** (`utils/telas_cfg.c`): janela com "Duplicado" e
  "Estendido" e um desenho das duas telas. Grava so a linha `telas=` e
  deixa o resto do arquivo como esta.
- **Contrato do driver** (`video/gpu.h`): o bit `GPU_CAP_TELAS` e o campo
  `telas` no fim do `struct gpu_drv`. Um DLL antigo nao tem o bit, entao o
  kernel nao le o campo. O `GPU_ABI` continua 1. As operacoes sao:
  - `CONSULTA`: quantas telas ha, a area larga e onde ela fica;
  - `ESTENDE`: mostra a imagem larga e adota o modo largo;
  - `UMA`: volta ao fb do GOP.
- **Driver** (`tela2.c`):
  - A imagem larga fica na VRAM a partir do endereco do GOP: 3840x1080
    com pitch de 3840 pixels, 16,6 MB, abaixo do cursor em 16 MB.
  - O CRTC 0 mostra a metade esquerda e o CRTC 1 a direita
    (`VIEWPORT_START` em x 1920).
  - O cursor usa coordenadas da imagem, entao a mesma posicao nos dois
    CRTCs funciona.
  - O `suspend` (Ctrl+F1..F12) e o `fini` voltam o pitch do GOP, para a
    tela de texto.
- **Kernel** (`visual.c`):
  - Depois de ligar ou religar o driver, `gfx_tela_estende` pede a
    imagem larga e passa a desenhar num quadro de 3840x1080 no heap alto
    (a faixa de 1 MB so tem ~9 MB).
  - `gfx_tela_uma` volta a uma tela ao suspender, ao sair do WIN, se o
    driver cair e sempre que o quadro e remontado.
  - A `gfx_back_move` do WINE nao devolve o quadro largo a faixa baixa.
  - Maximizar e restaurar usam o monitor onde esta o centro da janela.
  - Janela nova (`gui_open`) e as janelas do proprio WIN (`wm_clamp_rect`):
    tamanho e posicao padrao pela largura da primeira tela, para nao nascer
    cortada na segunda (2026-11-19).
  - Icones do desktop: a grade usa so a largura da primeira tela
    (`desk_place`).
  - Arrastar icone (2026-11-19): apertar e mover mais de 6 pixels arrasta;
    soltar grava a posicao em `D:\SODOS\DESKPOS.CFG` (`NOME x y`), inclusive
    na segunda tela. Clique simples continua abrindo (ao soltar). Um icone
    com posicao fora da area de agora (segunda tela sem a tela estendida)
    volta para a grade; os outros ocupam as vagas da grade. Testado no QEMU
    pela API e pelo monitor (arrasto, gravacao, clique abrindo).
  - Barra de tarefas com programas (2026-11-19, `tb_*` no `visual.c`): um
    botao por programa aberto, as janelas do mesmo programa empilhadas no
    mesmo botao (o clique passa de uma para a outra), tracinho embaixo dos
    abertos (comprido no da frente). Botao direito fixa/desafixa; os fixados
    ficam em `D:\SODOS\BARRA.CFG` e abrem com um clique quando fechados.
- **Testes:**
  - Simulador, cenario 17: consulta, estende, quadro largo inteiro e uma
    area so na segunda tela copiados (SDMA + CPU), suspend/resume e
    UMA/fini voltando o pitch, tudo OK.
  - QEMU (Bochs, `AMDDUAL.DLL`, `telas=estendida`): o WIN sobe numa tela
    so, porque la nao ha segunda tela, e o `TELAS.EXE` abre lendo
    `estendida`.
  - Publicado com `make sendpc`, que levou junto o WINE em andamento.

**Primeiro boot com a tela estendida (2026-11-18): funcionou.** Quatro
sessoes do WIN, todas com `tela ESTENDIDA: 3840x1080, segunda tela em x
1920`. A volta a uma tela no fim de cada uma tambem funcionou. Nenhuma
falha da SDMA. Ciclos por pixel no present: 1,61, 1,64 e 1,64, iguais aos
de uma tela. A SDMA terminou antes da CPU em quase todos os quadros (2.944
de 2.950 na primeira sessao) e a fatia dela ficou em 0,42 a 0,45: a conta
da fatia mede a SDMA so entre um bloco e outro da CPU e a subestima (a
corrigir). A troca da tela em memoria pelo WINE nao aconteceu neste teste:
os EXEs abertos eram relocaveis.

### Etapa F, primeira parte: o motor grafico (`AMDGFX.DLL`, 2026-12-07)

`drivers/amdgop/gfx8.c`, incluido pelo `amdgop.c` com `-DAMD_GFX` (que liga
`AMD_SDMA`). O `AMDGFX.DLL` e o `AMDDUAL.DLL` mais o GFX 8, na sequencia do
`gfx_v8_0.c` do Linux 6.12:

1. **Microcodigos pelo SMU**, como a SDMA: `\SODOS\FW\P10RLC.BIN`,
   `P10CE.BIN`, `P10PFP.BIN` e `P10ME.BIN` (`polaris10_rlc/ce/pfp/me.bin`)
   vao para a VRAM, uma TOC propria com quatro entradas (RLC_G com
   `flags = 1`) e `LoadUcodes` com a mascara `0x438`; quem diz se carregou e o
   `UcodeLoadStatus`. O MEC (computacao) fica parado e fora da carga. Antes,
   o CP (ME, PFP, CE e MEC) e o RLC param.
2. **RLC**: na Polaris 10 o `rlc_resume` e so parar, reset pelo
   `GRBM_SOFT_RESET` e ligar (o CSB e as listas de save/restore do
   `init_pg` sao da Polaris 11/12). A interrupcao de GUI idle fica
   desligada: nao ha anel de IH, e sem clock gating o RLC nao precisa dela.
3. **Anel GFX 0** de 16 KB na VRAM (`RB_BUFSZ` 11, MTYPE UC), VMID 0 com a VM
   desligada (enderecos do MC), sem doorbell, rptr escrito pelo CP na VRAM; o
   CP sai do halt e recebe o preambulo de clear state (`vi_cs_data`, copiado
   do Linux em `clearstate_vi.h`), o `PA_SC_RASTER_CONFIG` da Polaris 10
   (`0x16000012`/`0x2A`), `CLEAR_STATE` e as particoes do CE.
4. **Testes**: `SET_UCONFIG_REG` no `SCRATCH_REG0` (`ring_test_ring`),
   fence por `EVENT_WRITE_EOP` duplo na VRAM (`emit_fence_gfx`), um IB na
   VRAM com `WRITE_DATA` para a memoria (`ring_test_ib`) e o tempo de ida e
   volta de 16 fences vazios. Falhou algo: CP e RLC param, o log ganha os
   registradores do CP (`CP_STAT`, `CP_BUSY_STAT`, `CP_STALLED_STAT1`,
   cabecalhos do ME/PFP, rptr) e a tela, o cursor e a SDMA seguem iguais.

VRAM usada: 44 a 45 MB (a SDMA vai ate 44 MB). O fim do WIN para o CP e o
RLC antes da SDMA.

**Chave de teste.** Enquanto a etapa e nova, o GFX so liga com o arquivo
`\SODOS\FW\GFXTESTE`; sem ele o `AMDGFX.DLL` e igual ao `AMDDUAL.DLL`. O
`AUTOEXEC.BAT` apaga a chave antes do `WIN`
(`IF EXIST D:\SODOS\FW\GFXTESTE DEL D:\SODOS\FW\GFXTESTE`), entao um boot
depois de um travamento volta sem o GFX. Para testar: criar a chave, sair do
WIN (Esc no desktop) e digitar `WIN`. O driver so e carregado na partida do
WIN; o Ctrl+F1/Ctrl+F7 suspende e volta sem recarregar.

O que esperar no `GPU.LOG`:

```
[amdgfx] antes: grbm ... me_cntl ...
[amdgfx] P10RLC.BIN bytes 00005BC0 v00000002 ucode_versao 0000011E ucode 00004014 em 00000100
[amdgfx] P10CE.BIN ... P10PFP.BIN ... P10ME.BIN ...
[amdgfx] RLC, CE, PFP e ME carregados pelo SMU: UcodeLoadStatus ...
[amdgfx] anel 000000F4:02C80000 rb_cntl ... clear state em palavras ...
[amdgfx] teste do anel ok ...
[amdgfx] fence EOP ok
[amdgfx] teste do IB ok (WRITE_DATA pela VRAM)
[amdgfx] fence vazio: ciclos da CPU ...
[amdgfx] GFX FUNCIONANDO (anel 0, fence EOP, IB)
```

**Primeira tentativa (2026-12-07, kernel build 374):** ao abrir o WIN com a
chave, o PC reiniciou sozinho, sem `CRASH.LOG`, e o `GPU.LOG` (so em RAM ate o
fim do init) se perdeu; o `SERIAL.LOG` termina em `[visual] enter`. Um reset
sem travar aponta para um sync flood do PCIe (no Ryzen, uma leitura de MMIO
sem resposta reinicia a maquina), nao para um erro da CPU: a VRAM usada esta
dentro dos 64 MB mapeados.

Mudancas para a segunda tentativa:

- `gpu_kapi` ganhou `log_save` (marca `GPU_KAPI_EXT2`, kernel build 375): o
  driver grava o `GPU.LOG` no disco antes de cada passo arriscado, e o log
  sobrevive ao reset.
- O init foi dividido em passos numerados (1 estado, 2 para CP/MEC/RLC,
  3 microcodigos pelo SMU, 4 RLC, 5 anel e clear state, 6 testes). O 1o byte
  da chave `GFXTESTE` (`1`..`9`) diz o ultimo passo a rodar; o log diz onde
  parou.
- Antes de ligar o RLC, clock gating (`RLC_CGCG_CGLS_CTRL` e `_3D`, bits
  CGCG/CGLS) e power gating (`RLC_PG_CNTL`) do GFX ficam desligados, e o
  estado mostra esses registradores: com gating, uma leitura de registrador
  do GFX ocioso pode ficar sem resposta.

**Segunda tentativa (2026-12-07, kernel build 375, `WINGFX`):** travou (sem
reiniciar sozinho). O `GPU.LOG` gravado pelos marcos foi sobrescrito pelo
`WINBASICO` seguinte, antes de ser lido; por isso os dois BATs passaram a
guardar o `GPU.LOG` anterior em `D:\LOG\GPUANT.LOG`. E desde o kernel build
376 o `gpu.c` grava, alem do `GPU.LOG`, uma copia por sessao em
`\LOG\GPU\AAAAMMDD-HHMMSS.LOG` (hora UTC do inicio da carga do driver), que
nao e sobrescrita; o limite do log subiu de 8 para 32 KB (so o AMDDUAL ja
escrevia 7,8 KB, e o fim do log, onde fica a etapa F, era cortado).

**Terceira tentativa (kernel build 376, log `\LOG\GPU\20261207-093541.LOG`):**
o log com data mostrou o ponto exato.

- Antes: `rlc 0`, `rlc_gpm 00080016`, **`cgcg 0001003F` e `cgcg3d 0001003F`**:
  o VBIOS deixa o clock gating do GFX (CGCG/CGLS) ligado.
- Parar o RLC no passo 2: limpo. O SMU carregou os quatro microcodigos
  (`UcodeLoadStatus 00000438`).
- Parar o RLC de novo, depois da carga: `RLC serdes ocupado` nos quatro
  SEs. O RLC parece ter comecado a fazer o clock gating assim que ganhou
  firmware.
- Reset pelo `GRBM_SOFT_RESET` e RLC ligado: **todo registrador e a VRAM
  passam a ler `FFFFFFFF`**. A placa saiu do barramento, e o passo seguinte
  (escrever o anel) travou a maquina.

O Linux aplica os golden registers antes de tocar no RLC, e um deles
(`RLC_CGCG_CGLS_CTRL`, mascara 3, valor `0x1003C`) desliga o clock gating;
o driver so fazia isso depois do reset. Quarta versao, com oito passos:

| Passo | O que faz |
|---|---|
| 1 | estado (so leitura) |
| 2 | `golden_settings_polaris10_a11` + `polaris10_golden_common_all` (menos o `CG_ACLK_CNTL` do SMC), `GRBM_CNTL.READ_TIMEOUT` e power gating desligado |
| 3 | para CP, MEC e RLC; se os serdes nao ficam livres, para aqui |
| 4 | microcodigos pelo SMU, estado logo depois |
| 5 | reset do RLC, so com os serdes livres |
| 6 | liga o RLC |
| 7 | anel GFX 0 e clear state |
| 8 | testes |

Depois dos passos 2, 4, 5, 6 e 7 o driver confere se a placa responde
(`GRBM_STATUS` e `CONFIG_MEMSIZE` diferentes de `FFFFFFFF`). Se nao responde,
nada mais e escrito nela: o `a_init` devolve erro sem ler o VBIOS nem ligar a
segunda tela, e o `a_fini` so escreve no log.

**Quarta tentativa: FUNCIONOU (2026-12-07, kernel build 376,
`\LOG\GPU\20261207-094037.LOG`).** Os oito passos rodaram e o WIN abriu com
o `amdgfx`:

- os golden registers levaram `cgcg`/`cgcg3d` de `0001003F` a `0001003C`
  (CGCG e CGLS desligados);
- **o SMU liga o RLC sozinho ao carregar o microcodigo** (`rlc 00000001`
  logo depois da carga): por isso, com o clock gating ligado, o RLC ja
  trabalhava quando o driver o parou na terceira tentativa. Agora ele para
  com os serdes livres, e o reset e a partida passam limpos;
- o clear state tem 916 palavras (`0x394`) e o CP as consome todas;
- `SCRATCH_REG0` escrito pelo anel antes do primeiro ms, fence EOP na VRAM,
  `WRITE_DATA` por um IB, tudo certo;
- ida e volta de um fence vazio: 55.236 ciclos (~11,8 us a 4,69 GHz);
- depois: `me_cntl 00000000` (ME, PFP e CE rodando), `rptr = wptr = rptr_wb
  = 0x473`, `me_hdr`/`pfp_hdr C0044700` (o ultimo pacote foi o
  `EVENT_WRITE_EOP`), GRBM ocioso.

Para testar: durante a etapa F o `AUTOEXEC.BAT` para no prompt, sem abrir o
WIN. `D:\WINGFX.BAT` copia `D:\SODOS.GFX` (driver `AMDGFX.DLL`) para o
`SODOS.CFG`, cria a chave com `9` e abre o WIN; `D:\WINBASICO.BAT` copia
`D:\SODOS.DUA` (driver `AMDDUAL.DLL`), apaga a chave e abre o WIN.

### Etapa G1, primeira parte: a VM do GMC 8 (`AMDGFX.DLL`, passo 9, 2026-12-07)

Objetivo da etapa G: o Firefox (WebRender por GL) e outros programas
desenharem pela placa, com o Mesa radeonsi falando com o SODOS. Caminho:

| # | O que | Onde |
|---|---|---|
| G1 | VM da placa (contextos 1..15), buffers (BOs) na VRAM e na RAM, mapear no processo, mandar IBs com VMID e esperar o fence | `AMDGFX.DLL` + API `k_gpu_*` no kernel |
| G2 | uma camada no lugar da `libdrm_amdgpu`, sobre essa API | port |
| G3 | Mesa radeonsi + LLVM com o alvo AMDGPU (hoje o LLVM do build so tem X86 e o Mesa so o llvmpipe) | build na VM |
| G4 | EGL do Firefox: WebRender pela placa quando o driver esta ativo; sem placa, o SWGL de hoje | widget do port |

Por que: o perfil de 07/12 (YouTube 720p em tela cheia) mostrou ~95% do tempo
do Firefox no SWGL (`linear_row_yuv`, `blendTextureLinear*`, `scale_blit`) e
44% dos quadros perdidos; o `Compose` do port era 1,2%.

**Primeira parte (este passo):** `gfx8.c`, `polaris_vm()`, roda depois do
"GFX FUNCIONANDO", com a chave `GFXTESTE` em `9` (o `WINGFX.BAT` ja grava
9; `8` para antes da VM). Segue o `gmc_v8_0_gart_enable` do Linux 6.12, com
duas diferencas:

- o **VMID 0 fica como o GOP deixou**: contexto 0 desligado e
  `SYSTEM_ACCESS_MODE` sem mudar (0, "PA only"). O present pela SDMA e o anel
  GFX usam enderecos fisicos e dependem disso; no Linux o VMID 0 passa pelo
  GART (modo 3);
- o **contexto 1 usa tabela plana** (`PAGE_TABLE_DEPTH` 0, como o GART), de
  4 GB: 1M entradas de 8 bytes = 8 MB na VRAM, de 48 a 56 MB. Os contextos
  2..15 apontam para a mesma tabela. Falhas vao para uma pagina "dummy" da
  RAM cheia de NOP tipo 2.

Registradores: `MC_VM_MX_L1_TLB_CNTL` (L1 TLB, fragmentos, advanced driver
model), `VM_L2_CNTL/2/3/4` como o Linux, `VM_CONTEXT1_PAGE_TABLE_START/END/BASE`,
`VM_CONTEXT1_CNTL` (liga, profundidade 0, falhas para a pagina padrao),
`VM_INVALIDATE_REQUEST`. Os valores antigos voltam no fim do WIN e se o
teste falhar. PTE de pagina da RAM: `VALID | SYSTEM | SNOOPED | EXEC | READ |
WRITE` + endereco fisico (bits 12..39).

Teste, feito para nao estragar nada se o VMID 1 nao traduzir:

1. `WRITE_DATA` pelo anel (VMID 0) numa pagina da RAM: o caminho fisico de
   sempre continua de pe depois da L1/L2 ligadas;
2. um IB numa pagina da RAM mapeada nela mesma (VA = fisico: o CP le o mesmo
   IB com ou sem traducao) faz `WRITE_DATA` no VA da pagina A, que a tabela
   mapeia na pagina B. **B mudou = o VMID 1 traduz**; A mudou = a placa tratou
   o VA como fisico; nenhuma = falha (o log traz
   `VM_CONTEXT1_PROTECTION_FAULT_STATUS/ADDR` e a pagina dummy).

O que esperar no `GPU.LOG`:

```
[amdgfx] passo 9: G1: VM do GMC 8 no contexto 1 ...
[amdvm] antes: l1 ... l2 ... ctx1 ...
[amdvm] ligada: ...
[amdvm] VMID 0 continua escrevendo na RAM pelo fisico
[amdvm] depois do IB no VMID 1: pagina A 11111111 pagina B 51515151 ...
[amdvm] VMID 1 TRADUZ: o VA da pagina A foi para a pagina B
[amdvm] VM FUNCIONANDO (contexto 1, tabela plana, IB no VMID 1)
```

**Resultado na placa (2026-12-07, `D:\LOG\GPU\20261207-122222.LOG`):** VMID 0
continuou escrevendo pelo fisico; depois do IB no VMID 1, pagina A
`11111111` (intacta) e pagina B `51515151`, sem falha
(`PROTECTION_FAULT_STATUS` 0): **o VMID 1 traduz** com o `SYSTEM_ACCESS_MODE`
0, entao o GART no VMID 0 nao e preciso. Tabela em `0F403000`, `ctx1`
`00492491`.

### Etapa G1, segunda parte: BOs e IBs dos programas (`k_gpu`, 2026-12-07)

Kernel build 378 + `AMDGFX.DLL` (`gfx8.c`, bloco `g3_*`). O programa chama
`k_gpu(op, arg)` (`so.h`); o kernel (`video/gpu.c`, `gpu_3d`) repassa ao
campo novo `g3d` do `gpu_drv`, so se o driver tiver `GPU_CAP_3D`. As
estruturas estao no `video/gpu.h` (`GPU3D_*`) e no `so.h` (`KG_*`), iguais.

| op | O que faz |
|---|---|
| `KG_INFO` | VRAM, faixa de VA, livre, fences enviados/feitos, BOs |
| `KG_VRAM` | BO na VRAM: so da placa (64 MB ate o fim da VRAM) ou, com `KG_CPU`, nos 8 MB de 56 a 64 MB que a CPU ve pelo BAR0 (o kernel mapeia so 64 MB) |
| `KG_RAM` | mapeia paginas do proprio programa (alinhadas em 4 KB, acima de 16 MB), como o userptr do Linux |
| `KG_SOLTA` | desmapeia e devolve o BO |
| `KG_ENVIA` | `INDIRECT_BUFFER` no VMID 1 no anel GFX 0 + fence EOP; devolve o seq na hora |
| `KG_FEITO` | ultimo seq que a placa escreveu (o programa espera com `k_yield`, sem prender o kernel) |

Decisoes:

- **Uma tabela so** (a do contexto 1) em vez de uma por processo: no SODOS os
  programas ja dividem a memoria da CPU (endereco = fisico); o VA e
  distribuido sem sobrepor, e uma tabela por processo so serviria para VAs
  iguais em programas diferentes. Fica para quando o Mesa pedir.
- **PTE da VRAM = deslocamento na VRAM**, sem `SYSTEM` (o `vram_base_offset`
  do Linux e 0 numa placa dedicada). A tabela em si continua no endereco do
  MC (`0xF4...`), como na primeira parte.
- **Fim do programa**: o `exec_release` chama `gpu_pid_gone` antes do
  `ufree_owner`; o driver espera o ultimo fence (ate 500 ms) e desmapeia os
  BOs do pid (`[amdg3] fim do pid` no log). A RAM do `KG_RAM` e do programa e
  sai com ele.
- O anel agora confere espaco (`rptr` escrito pelo CP) antes de cada envio.

Teste no init (passo 9, depois de "VM FUNCIONANDO"), pelos mesmos caminhos do
`k_gpu`: um IB na RAM escreve na VRAM vista, copia dela para a RAM
(`COPY_DATA`), escreve e le 64 KB de VRAM so da placa e escreve na RAM.
Exigidas: as escritas na VRAM e na RAM. Esperado no log:

```
[amdg3] VAs: ib ... ram ... vram vista ... vram ...
[amdg3] depois do IB: vram vista 52525252 copia dela 44444444 copia da vram 53535353 ram 55555555 ...
[amdg3] k_gpu PRONTO (BOs na VRAM e na RAM, IB no VMID 1)
```

Depois, com o WIN aberto, `D:\GPUTESTE.EXE` (`utils/gputeste.c`) faz o mesmo
como programa, mede 1000 envios com espera e deixa 16 MB de VRAM sem soltar
para o fim do programa soltar.

**Resultado na placa (2026-12-07, build 378, `D:\LOG\GPU\20261207-131523.LOG`):**
o teste do init deu `vram vista 52525252 copia dela 44444444 copia da vram
53535353 ram 55555555`, sem falha, e "k_gpu PRONTO". O `GPUTESTE.EXE`
acertou tudo: escrita na VRAM vista lida pela CPU, `COPY_DATA` da VRAM para
a RAM, VRAM so da placa, RAM, e 1000 envios com espera em 27 a 63 ms (16 a
37 mil por segundo). Os 16 MB deixados de proposito sairam no fim do programa
(a rodada seguinte comecou com `BOs 0`).

Cuidado: o `cc` do SODOS faz ponteiros de **32 bits**. O BAR0 da RX 570 fica
em `0xF9_0000_0000`, entao o `cpu` de um BO com `KG_CPU` so serve a um
programa de 64 bits (gcc `-m64` + libc64, como o `GPUTESTE` e o `TROCA`).
A primeira versao, feita com o `cc`, cortou o endereco para `0x03800000` e
escreveu numa pagina da RAM.

Proximo: G2, a camada no lugar da `libdrm_amdgpu` sobre o `k_gpu`.

### Etapa G2: plano (levantamento de 2026-12-07)

Levantado no Mesa 25.0.7 do port (`~/ffsrc/mesa-src`, o mesmo do
`build-mesa.sh`) e na libdrm 2.4.124.

**A costura e a `ac_linux_drm`.** Desde o Mesa 24.3 o radeonsi e o winsys
`amdgpu` falam com o kernel quase so por `src/amd/common/ac_linux_drm.c`
(~60 funcoes `ac_drm_*`, que ja tem versao para Windows e para virtio). A G2
e um `ac_linux_drm` do SODOS sobre o `k_gpu`, e nao uma `libdrm_amdgpu`
inteira. Fora dela sobram so:

| Chamada | Onde | No SODOS |
|---|---|---|
| `amdgpu_va_get_start_addr` | winsys (bo, cs) | gerenciador de VA proprio (abaixo) |
| `drmGetVersion` | `si_pipe.c` | nome "amdgpu", versao 3.x |
| `drmGetCap`, `drmGetDevice2`, `drmFreeDevice`, `drmGetFormatModifierName` | `ac_gpu_info.c` (ja tem versoes de mentira para o Windows) | dados da placa no PCI |
| `drmPrimeFDToHandle` | importar BO de outro processo | -1 (o Firefox do SODOS roda num processo so) |

Chamadas `ac_drm_*` mais usadas: `query_firmware_version` (25), `query_info`
(20), `bo_free`, `bo_export`, `read_mm_registers` (9), `va_range_alloc/free`,
`bo_alloc`, `bo_cpu_map`, `query_gpu_info`, `bo_va_op_raw`, `cs_ctx_create2`,
`cs_submit_raw2`, syncobjs. Fila de usuario (`userq`) e video (UVD/VCE) ficam
de fora: so existem em placas novas ou nao sao usados pelo WebRender.

**O que o Mesa le da placa** (`amdgpu_query_gpu_info_init` da libdrm, GFX8):
`AMDGPU_INFO_DEV_INFO` (familia VI, device 0x67DF, revisoes, SEs, SHs, CUs e
bitmap, RBs, VRAM, relogios), `AMDGPU_INFO_MEMORY`, versoes de firmware
(ME/PFP/CE/MEC), contagem e info dos IPs (GFX, SDMA, compute), e os
registradores `CC_RB_BACKEND_DISABLE` e `PA_SC_RASTER_CONFIG(_1)` por SE,
`GB_ADDR_CONFIG` (0x22011003 na placa), `GB_TILE_MODE0..31`,
`GB_MACROTILE_MODE0..15` e `MC_ARB_RAMCFG` (0x6062).

**Descobertas que mudam o driver:**

- **A VRAM inteira e visivel pela CPU.** BAR0 em `F9_0000_0000` e BAR2 em
  `FA_0000_0000`: o BAR0 tem 4 GB (Resizable BAR ligado). O kernel so mapeia
  64 MB dele (`kernel_entry.asm`). Mapeando tudo, todo BO de VRAM tem
  ponteiro da CPU, as tabelas de paginas cabem em qualquer lugar da VRAM, e
  acaba o aperto dos 8 MB de "VRAM vista".
- **4 GB de VA nao bastam.** O gerenciador de VA da libdrm (`amdgpu_vamgr.c`,
  que roda no programa e da para reaproveitar) separa uma faixa de 32 bits
  (abaixo de 4 GB) e uma faixa comum acima dela; com a tabela plana de 4 GB
  a faixa comum fica vazia.
- **O VA e escolhido pelo programa** (`va_range_alloc` no programa e depois
  `bo_va_op` MAP no endereco escolhido). Com uma tabela so, dois programas
  escolheriam o mesmo VA: agora e preciso **um VMID e uma tabela por
  processo**, o que a G1 tinha deixado para depois.
- **O Linux programa a placa e o AMDGFX ainda nao:** tabela de tiling
  (`gfx_v8_0_tiling_mode_table_init`: `GB_TILE_MODE*`/`GB_MACROTILE_MODE*`,
  que o CB e o DB usam), `gfx_v8_0_constants_init` (`SH_MEM_CONFIG`/`BASES`
  por VMID) e `PA_SC_RASTER_CONFIG` por SE (`gfx_v8_0_setup_rb`). Sem isso o
  Mesa calcularia layouts que a placa nao usa.

**Passos da G2:**

| # | Onde | O que |
|---|---|---|
| G2a | kernel + driver | mapear o BAR0 inteiro (4 GB, WC); BOs de VRAM todos com ponteiro da CPU |
| G2b | driver | VMID e tabela por processo (VMIDs 1..7), VA de 64 GB por processo (tabela plana de 128 MB na VRAM, ou dois niveis); `k_gpu` ganha mapear um BO num VA escolhido, com deslocamento e flags |
| G2c | driver | init que falta: tabela de tiling da Polaris 10, `SH_MEM_*` por VMID, raster config por SE; `k_gpu` ganha ler a lista de registradores acima e devolver a info da placa |
| G2d | driver | envio no formato do `amdgpu_cs`: varios IBs (GFX e CE, preambulo), VMID do processo, fence por contexto, consulta de fence por seq |
| G2e | port (programa) | `ac_linux_drm` do SODOS sobre o `k_gpu`, `amdgpu_vamgr.c` da libdrm, syncobjs como numeros de fence, os `drm*` de mentira e um fd falso para `/dev/dri/renderD128` |
| G2f | teste | um programa que abre o winsys `amdgpu` do Mesa, le a info (`ac_query_gpu_info`), cria BOs e manda um IB pelo caminho do radeonsi, sem desenhar ainda |

A G3 (compilar o radeonsi e o LLVM com o alvo AMDGPU) comeca quando a G2f
passar; o desenho de verdade so aparece nela.

### Etapa G2a: o BAR0 inteiro (kernel build 379, 2026-12-07)

- Kernel: `mm_map_bar_wc(phys, size)` (`kernel/mm.c`) mapeia na identidade,
  write-combining, o resto de um BAR acima de 512 GB. Completa o diretorio
  de 2 MB que o boot ja montou para o framebuffer (`pd_fb`) e poe paginas de
  1 GB nos GBs vazios (sem memoria nova). So mexe embaixo de entradas do
  PML4 global que ja existem (o PDPT e o mesmo nos espacos dos EXEs de base
  fixa). Chega ao driver pela extensao 3 da `gpu_kapi` (`map_bar`,
  `GPU_KAPI_EXT3`).
- Driver (`g3_bar`, no inicio do teste dos BOs): tamanho = VRAM, limitado
  pelo BAR2 (que na RX 570 comeca 4 GB depois do BAR0); so se o quadro do GOP
  comecar no BAR0. Depois `g3_bar_teste`: a CPU escreve no fim da VRAM pelo
  BAR e a placa copia para a RAM; a placa escreve e a CPU le. Se nao bater,
  os BOs voltam a usar so os 64 MB do boot.
- `k_gpu`: todo BO de VRAM dentro da parte mapeada tem `cpu`; `KG_CPU` pede
  essa parte; `k_gpu_info.vram_cpu_mb` diz quanto e. Sem o BAR inteiro (kernel
  antigo, BAR de 256 MB) fica tudo como na G1.
- `GPUTESTE.EXE`: com `vram_cpu_mb` > 64, pede um BO de 1 GB com `KG_CPU` e
  confere o fim dele pelos dois lados.

Esperado no log: `[amdg3] BAR0 000000F9:00000000 MB pedidos 00001000
mapeados 00001000`, depois `[amdg3] fim da VRAM ...: a placa leu 77777777 a
CPU leu 57575757` e `[amdg3] BAR0 inteiro: CPU e placa enxergam a VRAM toda`.

**Resultado na placa (2026-12-07, build 379, `D:\LOG\GPU\20261207-135556.LOG`):**
exatamente o esperado (4096 MB mapeados; fim da VRAM no deslocamento de
4095 MB lido pelos dois lados). O `GPUTESTE.EXE` deu "TUDO CERTO": BO de
1 GB com `cpu` `F905010000`, fim dele `B1B1B1B1` da CPU para a placa e
`B2B2B2B2` da placa para a CPU; 1000 envios em 26 ms. G2a feita.

### Etapa G2b: contextos (VMID e tabela por processo, 2026-12-07)

So o `AMDGFX.DLL` muda (o kernel so repassa as operacoes).

- **Contexto = VMID 2..15** com tabela plana propria de 4 GB (8 MB, um BO
  `G3_TAB` na VRAM, zerado pela CPU). O VMID 1 continua sendo a tabela
  compartilhada da G1. Os registradores `VM_CONTEXT1_*` (fim da tabela,
  falhas, profundidade) valem para os contextos 1..15, entao todos tem 4 GB.
  Com 4 GB de VA a libdrm tira a faixa HIGH e, sem a faixa "low" acima de
  4 GB, usa a de 32 bits (`amdgpu_va_range_alloc2`): o `amdgpu_vamgr.c` serve
  sem mudanca. Precisa do BAR inteiro (G2a): a tabela e escrita pela CPU.
- **`k_gpu` novo:** `KG_CTX` / `KG_CTX_SOLTA`; `KG_MAPEIA` (contexto, BO,
  deslocamento, VA escolhido pelo programa, tamanho, `KG_LE`/`KG_ESCREVE`/
  `KG_EXEC`; nenhum = os tres), como o `amdgpu_bo_va_op`; `KG_DESMAPEIA`
  (tira os mapeamentos que cruzam a faixa, devolve quantos); `KG_ENVIA` com
  `ctx` roda o IB no VMID do contexto. `KG_SEM_VA` cria o BO sem VA no
  VMID 1. A `struct k_gpu` ganhou `ctx` e `desloc` (mesmo tamanho) e a info
  `ctx_livres` (versao 2).
- **Mapeamentos registrados** (`g3_map`, 2048): soltar um BO tira os
  mapeamentos dele de todos os contextos; soltar o contexto devolve o VMID a
  tabela da G1; o fim do processo solta contextos, mapeamentos e BOs.
- **Teste no init** (`g3_ctx_teste`, depois do teste do BAR): no contexto, o
  VA que no VMID 1 e a pagina da RAM aponta para a VRAM; o IB escreve nele e
  num VA so do contexto. Tem de cair na VRAM e na RAM pelo VA do contexto,
  deixando a RAM do VMID 1 intacta. Se falhar, `KG_CTX` responde -1 e o
  resto segue.
- **`GPUTESTE.EXE`:** dois contextos com o mesmo VA (`0x30000000`) em BOs
  diferentes, copia e escrita pelo VA do contexto, desmapear (a escrita vai
  para a pagina dummy e o BO nao muda) e um contexto deixado para o fim do
  programa soltar.

Esperado no log: `[amdg3] contexto VMID 00000002: ram pelo VA dele 62626262
vram pelo VA que no VMID 1 e a ram 61616161 ram intacta 11111111` e
`[amdg3] contexto proprio: VMID e tabela separados, VA escolhido ok`.

**Resultado na placa (2026-12-07, `D:\LOG\GPU\20261207-140234.LOG`):** o teste
do init deu exatamente o esperado (VMID 2, sem falha). O `GPUTESTE.EXE` deu
"TUDO CERTO": contextos 2 e 3 com o mesmo VA `0x30000000` em BOs diferentes
(`C1C1C1C1` num, `C3C3C3C3` no outro, sem um mexer no outro), copia e
escrita pelo VA do contexto, e depois de `KG_DESMAPEIA` a escrita foi para a
pagina dummy sem mudar o BO. G2b feita. (Os 1000 envios levaram 115 ms nesta
rodada, contra 26 ms antes, com o desktop em uso; nao mudou nada no envio.)

### Etapa G2c: o init que faltava e a info da placa (2026-12-07)

So o `AMDGFX.DLL` muda. `gx_constantes` roda no passo 2, logo depois dos
golden registers e com o CP parado, como o `gfx_v8_0_hw_init` do Linux
(constants_init antes do RLC e do CP). Os numeros sairam do proprio
`gfx_v8_0.c` do Linux 6.12, compilado na VM com `gfx_8_0_enum.h`,
`gfx_8_0_sh_mask.h` e `vid.h` (em `D:\WINE\TEMP\linuxref`), em vez de
copiados a mao:

| O que | Valor na Polaris 10 |
|---|---|
| `GB_ADDR_CONFIG`, `HDP_ADDR_CONFIG`, `DMIF_ADDR_CALC` | golden Tonga `0x22011003` com `ROW_SIZE` da `MC_ARB_RAMCFG` (`NOOFCOLS` 1 = linha de 2 KB: `0x12011003`; o VBIOS deixa `0x22011003`) |
| `GB_TILE_MODE0..31`, `GB_MACROTILE_MODE0..15` (menos o 7) | tabela do `gfx_v8_0_tiling_mode_table_init` (ex.: tile 0 `0x00800310`, macro 0 `0xE8`) |
| RBs | `CC_RB_BACKEND_DISABLE` / `GC_USER_RB_BACKEND_DISABLE` por SE; com os 8 RBs, `PA_SC_RASTER_CONFIG` `0x16000012` e `_1` `0x2A` (placa com RB desligado: ainda nao) |
| CUs | `CC_GC_SHADER_ARRAY_CONFIG` por SE (9 CUs no maximo); "always on" = todos (placa dedicada) |
| `SH_MEM_*` por VMID (`SRBM_GFX_CNTL`) | VMID 0: `0x378`, bases 0; 1..15: `0x338` (MTYPE_NC), bases `0x2000`; APE1 desligado; `SH_STATIC_MEM_CONFIG` `0x1B` |
| GDS/GWS/OA | zerados nos VMIDs 1..15 |
| `PA_SC_FIFO_SIZE`, `SPI_ARB_PRIORITY` | `0x98184020`; `PIPE_ORDER_TS0..3` = 2 |

O compute (MEC) e os VMIDs do KFD ficam de fora: todos os VMIDs 1..15 sao de
grafico.

`k_gpu` (info versao 3):

- `KG_REG` (`struct k_gpu_reg`): le de 1 a 64 registradores seguidos, de um
  SE/SH ou de todos, so da lista que o Linux deixa ler (`GB_*`, tiling, RBs,
  raster, `MC_ARB_RAMCFG`, `GRBM_STATUS*`, `SRBM_STATUS*`, `CP_*` de status,
  `SDMA0_STATUS_REG`). Fora da lista: -2. E o `amdgpu_read_mm_registers`.
- `KG_PLACA` (`struct k_gpu_placa`): o que o `AMDGPU_INFO_DEV_INFO` traz e o
  Mesa usa: PCI, revisao do `PCIE_EFUSE4` e externa (+`0x50`), familia VI
  (130), SEs, SHs, CUs e bitmaps, RBs, `GB_ADDR_CONFIG`, VRAM, CE RAM,
  contextos, e versao e "feature" de cada firmware (do
  `gfx_firmware_header_v1_0`, que o radeonsi usa para ligar recursos).

`GPUTESTE.EXE` mostra a placa, compara a tabela de tiling lida com a do Linux,
le o raster de cada SE e confere que um registrador fora da lista e recusado.

Esperado no log, logo depois de "golden": `[amdg2c] ramcfg 00006062 linha KB
00000002 gb_addr 22011003 -> 12011003 tile0 ... -> 00800310` e `[amdg2c] RBs
000000FF (00000008) CUs 00000020 ...` (RX 570: 32 CUs).

**Resultado na placa (2026-12-07, `D:\LOG\GPU\20261207-141254.LOG`):**
`gb_addr 22011003 -> 12011003`; a tabela de tiling ja estava igual a do
Linux antes da escrita (o VBIOS grava a mesma: `tile0 00800310 ->
00800310`); RBs `FF` (8), 32 CUs (`1FE` em cada SE: 8 de 9, o CU 0 de cada
SE desligado), revisao 1 (externa `0x51`), PCI `100267DF` rev `EF`. O
`GPUTESTE.EXE` deu "TUDO CERTO": tiling e macrotiling lidos iguais aos do
Linux, raster `16000012`/`2A` nos 4 SEs, registrador fora da lista
recusado; firmwares CE 134/46, PFP 235/46, ME 161 (versao/feature). G2c
feita.

### Etapa G2d: envio no formato do amdgpu_cs (2026-12-07)

O winsys `amdgpu` do Mesa 25 (`amdgpu_cs_submit_ib`) manda: lista de BOs,
syncobjs de entrada e de saida, o "user fence", um IB de preambulo opcional
e o IB principal. O CE nao e mais usado. A lista de BOs nao serve aqui (tudo
fica residente), e com uma fila so os syncobjs viram numeros de fence na
camada do programa (G2e). Sobra para o driver:

- `KG_ENVIA_CS` (`struct k_gpu_cs`): de 1 a 4 IBs, na ordem, no VMID do
  contexto, e o user fence: BO e deslocamento onde a placa escreve o seq em
  64 bits (o Mesa le esse valor direto da memoria para saber se terminou,
  sem chamar o kernel). Devolve o seq.
- No anel, como o `amdgpu_ib_schedule` do gfx8: `CONTEXT_CONTROL` (com
  `VS_PARTIAL_FLUSH` + `VGT_FLUSH` e os bits de troca de contexto quando o
  VMID muda, como o `gfx_v8_ring_emit_cntxcntl`), os `INDIRECT_BUFFER` com o
  VMID, o EOP do user fence (`DATA_SEL` 64 bits, endereco fisico da RAM ou do
  MC na VRAM, porque o anel roda no VMID 0) e o fence do anel.
- O seq e o mesmo contador global para todos (um anel so); o Mesa so compara
  o seq do envio com o do user fence e com o `KG_FEITO`.
- Info versao 4.

`GPUTESTE.EXE`: um envio com preambulo e IB principal (o principal copia o
que o preambulo escreveu: ordem), o user fence conferido nos 64 bits, e 1000
envios esperando pelo user fence na memoria, como o Mesa.

**Resultado na placa (2026-12-07, `D:\LOG\GPU\20261207-141959.LOG`):**
`GPUTESTE.EXE` "TUDO CERTO": no contexto 2, o preambulo escreveu `D1D1D1D1`,
o principal escreveu `D2D2D2D2` e viu o `D1D1D1D1` do preambulo; o user
fence trouxe o seq (`0x405` = 1029) com a parte alta 0; os 1000 envios
esperando pelo user fence levaram 160 ms, todos chegaram. G2d feita.

### Etapa G2e: a ac_linux_drm do SODOS (2026-12-07)

`firefox/sodos/mesa/ac_linux_drm_sodos.c` implementa as ~60 funcoes do
`src/amd/common/ac_linux_drm.h` do Mesa 25.0.7 sobre o `k_gpu`; o
`build-mesa.sh` copia o arquivo por cima do `ac_linux_drm.c` do Linux e
aplica o `patches/mesa-0002-amdgpu-sodos.patch` (o `ac_gpu_info.c` chama
`drmGetCap`, `drmGetDevice2` e `drmFreeDevice` direto; o patch os redireciona
para funcoes da camada, como o Mesa ja faz no Windows). Com
`MESA_DRIVER=radeonsi` a libdrm e compilada com o amdgpu, pelo `amdgpu.h` e
pelo gerenciador de VA.

| Linux (ioctl do amdgpu) | SODOS |
|---|---|
| fd aberto (VM do processo) | `ac_drm_device` = um `KG_CTX` (VMID e tabela de 4 GB) |
| `cs_ctx_create2` | so um numero (no Linux o VM tambem e do fd) |
| handle "kms" de BO | id do `k_gpu` |
| BO de VRAM | `KG_VRAM` sem VA e com ponteiro da CPU (BAR inteiro, G2a); `VRAM_CLEARED` zera pela CPU |
| BO de GTT | RAM do programa (malloc alinhado, zerada) + `KG_RAM` sem VA |
| userptr | `KG_RAM` na memoria dada |
| `va_range_alloc` | `amdgpu_vamgr.c` da libdrm, faixa de 1 MB a 4 GB |
| `bo_va_op` MAP / UNMAP / REPLACE / CLEAR | `KG_MAPEIA` / `KG_DESMAPEIA` (R/W/X do `AMDGPU_VM_PAGE_*`; PRT recusado) |
| `cs_submit_raw2` | chunks IB (so GFX, ate 4) e FENCE viram um `KG_ENVIA_CS`; SYNCOBJ_OUT e TIMELINE_SIGNAL recebem o seq; BO_HANDLES, dependencias e SYNCOBJ_IN nao servem (tudo residente, uma fila so) |
| `cs_query_fence_status`, `bo_wait_for_idle` | `KG_FEITO` em laco com `sched_yield`, ate o prazo |
| syncobjs | tabela no programa: cada um guarda o seq do envio que o sinaliza; sem sync_file entre processos |
| `query_info` DEV_INFO / MEMORY / MAX_IBS | `KG_PLACA` + constantes do Linux para a Polaris 10 (256 VGPRs, 9 CUs por SH, 8 TCCs, 32 ondas de GS, GDDR5 de 256 bits, xclk 25 MHz, relogios maximos da RX 570) |
| `query_gpu_info` | como o `amdgpu_query_gpu_info_init` da libdrm: `KG_PLACA` + `KG_REG` (RB disable e raster por SE, `GB_ADDR_CONFIG`, tiling, `MC_ARB_RAMCFG`) |
| IPs, firmwares | so o anel GFX (8.0, 1 anel, alinhamento 32); CE/PFP/ME com versao e feature; MEC 0 |
| `drmGetCap` | SYNCOBJ = 1; TIMELINE e ADDFB2_MODIFIERS = 0 |

Versao do DRM informada: 3.42 (o minimo do Mesa e 3.27; nao subir sem ver o
que ele liga por versao). Fora: fila de usuario (gfx11+), video, sensores,
sparse, importar/exportar BO entre processos.

Estado: compila limpo com o `x86_64-sodos-gcc64` contra os cabecalhos do
Mesa 25.0.7 e da libdrm 2.4.124 (`-Wall -Wextra`). Depende so da libc, do
`k_gpu` e de cinco funcoes do `amdgpu_vamgr.c`. Ainda nao rodou: o teste e a
G2f. Limites do driver que o Mesa vai sentir: 512 BOs e 2048 mapeamentos no
sistema inteiro (`G3_MAX`, `G3_MAPS` no `gfx8.c`).

### Etapa G2f: a camada na placa, sem o resto do Mesa (2026-12-07)

`firefox/sodos/mesa/teste_ac_drm.c` vira `D:\GPUACDRM.EXE` pelo
`sodos/scripts/build-teste-acdrm.sh` (o `x86_64-sodos-gcc64` liga o teste, o
`ac_linux_drm_sodos.c` e o `amdgpu_vamgr.c` da libdrm, com
`-DHAVE_LIBDRM_ATOMIC_PRIMITIVES=1` como o meson dela). Chama a camada na
ordem do winsys `amdgpu`: `device_initialize`, o que o `ac_query_gpu_info`
le, BOs com VA pelo gerenciador da libdrm e `bo_va_op` MAP, `cs_ctx_create2`,
syncobj, `cs_submit_raw2` com BO_HANDLES + FENCE + IB + SYNCOBJ_OUT (como o
`amdgpu_cs_submit_ib`), `query_fence_status`, `syncobj_wait`, user fence, e
desfaz tudo. A saida tambem vai para `D:\TEMP\GPUACDRM.TXT`.

**Resultado na placa (2026-12-07):** "TUDO CERTO". DRM 3.42; familia 130,
externa `0x51` (Polaris 10), device `67DF`, 32 CUs, 8 RBs, `gb_addr`
`12011003`, tiling e raster lidos da placa, VA `100000..100000000`, contador
de 25000 kHz, VRAM 4096 MB toda visivel, GTT 2048 MB, ME 161/46,
`address32_hi` 0. Os BOs de VRAM ficaram no BAR (`F9_0480_0000`) e o de
GTT na RAM alta do programa (`8_2EDA_C000`): a placa le e escreve RAM acima
de 4 GB pelo VMID do contexto. O IB (32 palavras, com padding de NOP como o
Mesa) escreveu na VRAM, copiou da VRAM para a GTT, usou o meio de um BO de
1 MB e escreveu na GTT; fence, syncobj e user fence (seq 2031) chegaram.

Com isso a G2 esta feita: o caminho que o radeonsi usa para falar com a
placa (`ac_drm_*`) roda no SODOS. A proxima e a G3: compilar o LLVM com o
alvo AMDGPU e o Mesa com o radeonsi (`MESA_DRIVER=radeonsi`), e depois o
radeonsi de verdade criando um contexto GL na placa.

Nota: `VM_CONTEXT1_PROTECTION_FAULT_STATUS` fica com a ultima falha (ex.: a
escrita de proposito numa pagina desmapeada do GPUTESTE) ate alguem zerar;
o teste do contexto da sessao seguinte mostra `falha 05048014` sem que nada
tenha falhado nela.

### Etapa G3: o Mesa com o radeonsi e o GPURSI.EXE (2026-12-07)

**Build** (na WSL do PC, ~/ffsrc; o LLVM com AMDGPU leva uns 30 min):

```
MESA_DRIVER=radeonsi MESA_OUT=~/ffsrc/mesa-build/mesa_sodos_radeonsi.o sh firefox/sodos/scripts/build-mesa.sh
sh firefox/sodos/scripts/build-teste-radeonsi.sh /d/GPURSI.EXE
```

O `MESA_OUT` separado deixa o `mesa_sodos.o` (llvmpipe) para o FIREFOX.EXE.
Saiu um objeto de 158 MB (Mesa so com o radeonsi + LLVM X86/AMDGPU) e um
GPURSI.EXE de 87 MB, ligado sem nenhum simbolo indefinido. O que faltava
para o radeonsi compilar e achar a placa:

- **libelf**: o `ac_rtld.c` le o codigo dos shaders (ELF64 na memoria) com a
  libelf, e o `ac_rgp_elf_object_pack.c` usa os tipos. Nao ha libelf no
  SODOS: `firefox/sodos/mesa/include/libelf.h`/`gelf.h` e
  `firefox/sodos/mesa/libelf_sodos.c` fazem so o que ele chama (14 funcoes,
  so leitura); o `build-mesa.sh` compila e junta ao objeto.
- **Prototipos**: o Mesa compila com `-Werror=missing-prototypes`; o
  `ac_linux_drm_sodos.c` declara agora os `ac_sodos_drm_*` (a G2f o
  compilava fora do Mesa, sem essa opcao).
- **O render node**: o EGL surfaceless acha a placa como no Linux:
  `drmGetDevices2` lista os nos, `loader_open_device("/dev/dri/renderD128")`,
  `loader_get_driver_for_fd` le o PCI (`drmGetDevice2`, 1002:67DF -> radeonsi)
  e o `radeonsi_screen_create` pede o `drmGetVersion` ("amdgpu" 3.x) antes
  do `amdgpu_winsys_create`. O `patches/libdrm-0001-sodos.patch` e o
  `patches/mesa-0003-sodos-render-node.patch` chamam ganchos fracos que o
  `ac_linux_drm_sodos.c` define (`sodos_drm_versao`, `sodos_drm_aparelho2`,
  `sodos_drm_aparelhos2`, `sodos_drm_abre`). Sem a placa com 3D (o mesmo
  teste do `ac_drm_device_initialize`) nenhum no aparece. O fd e a ponta de
  leitura de um pipe do port (o `fcntl(F_DUPFD)`, que chama o `dup` da
  posix-lite e dali o `sodos_pipe_dup`, e o `close` o tratam). No
  build do llvmpipe o arquivo nao entra, os ganchos ficam nulos e a libdrm
  segue como antes.

**Teste** (`firefox/sodos/mesa/teste_radeonsi.c` = `D:\GPURSI.EXE`): com o
WIN pelo `WINGFX.BAT`, como o GPUACDRM. Cada passo vai para a tela e para
`D:\TEMP\GPURSI.TXT` antes de rodar (se travar, o ultimo passo do arquivo diz
onde) e uma thread avisa a cada 5 s quando um passo demora:

1. `k_gpu(KG_INFO)`: AMDGFX com contextos e o BAR inteiro;
2. `eglGetPlatformDisplay(SURFACELESS_MESA)` e `eglInitialize` (o
   radeonsi_screen_create, o winsys e os primeiros IBs do proprio Mesa); o
   aparelho EGL tem de ser o `/dev/dri/renderD128`;
3. contexto GLES 3 sem superficie; o `GL_RENDERER` tem de ser o radeonsi;
4. FBO 256x256 RGBA8: `glClear` + `glFinish` + `glReadPixels`, todos os pixels;
5. triangulo com shader (GLSL -> NIR -> codigo da placa) num VBO, todos os
   pixels conferidos (a diagonal fica de fora);
6. 100 quadros de clear + triangulo, com `glFinish` em cada um e so no fim.

`GPURSI /V` liga `EGL_LOG_LEVEL=debug` e `AMD_DEBUG=info` (o Mesa escreve no
stderr). Para guardar o log, num Command: `GPURSI /V > D:\TEMP\RSIV.TXT`.

**Na placa (2026-12-07 17:43, kernel build 379): TUDO CERTO.** A primeira
rodada (17:14) parou no `eglInitialize` (`EGL_NOT_INITIALIZED`, "failed to
create dri2 screen"): o loader achava o radeonsi, mas o `os_dupfd_cloexec` do
pipe-loader (`fcntl(F_DUPFD)` -> `dup`) dava `EBADF`, porque o `dup` da
posix-lite nao conhecia os fds de pipe. Com o `sodos_pipe_dup` (commit
f61f894) e o GPURSI religado:

- `GL_RENDERER`: AMD Radeon RX 570 (SODOS) (radeonsi, polaris10, ACO, DRM
  3.42), OpenGL ES 3.2 Mesa 25.0.7, GLSL ES 3.20, textura maxima 16384;
- EGL 1.5 no `/dev/dri/renderD128`;
- clear 256x256: 0 de 65536 pixels errados; triangulo com shader (compilado
  pelo ACO): 0 pixels fora do lugar;
- 100 quadros: 0,74 ms por quadro com `glFinish` em cada um e 0,03 ms
  enfileirados.

Proximo: a G4 (o EGL do Firefox na placa).

### Etapa G4: o Firefox desenhando pela placa (plano, 2026-12-07)

Hoje o WebRender roda no SWGL (`RenderCompositorSWGL`, thread "Renderer")
e pinta nos buffers do widget pelo `StartDrawing`/`EndDrawing` do
`SodosWindow.cpp`; o Mesa (llvmpipe) so serve ao WebGL. Tres coisas impediam
o WebRender por hardware no SODOS: o `gfxPlatform::AccelerateLayersByDefault`
so libera o HW compositing com `MOZ_GL_PROVIDER` (o SODOS nao define), o
`GfxInfo` dizia "software", e o `RenderCompositorOGL` (o que sobra para um
toolkit que nao e GTK/Android/Mac/Windows) desenha no framebuffer de uma
janela EGL e chama `SwapBuffers`, e aqui nao ha janela.

| # | O que | Onde |
|---|---|---|
| G4a | Um objeto so do Mesa com radeonsi **e** llvmpipe: com o WIN pelo WINGFX o EGL acha a RX 570 (render node da G3), sem ele cai no llvmpipe. O WebGL ja passa a rodar na placa. | `build-mesa.sh` com `MESA_DRIVER=radeonsi,llvmpipe` (lista como o `-Dgallium-drivers`; pasta `mesa-build/radeonsi-llvmpipe`) |
| G4b | `RenderCompositorSodos`: o contexto e o `SingletonGL` do `RenderThread` (EGL sem janela, `CreateHeadless` com `PREFER_ES3`); o WebRender desenha num FBO nosso (RGBA8 + DEPTH24_STENCIL8; o `begin_frame` dele toma o FBO ligado como "padrao"), com `SurfaceOriginIsTopLeft` (o `glReadPixels` sai na ordem das linhas da janela) e partial present (o FBO guarda o quadro: idade 1). No `EndFrame` so as areas sujas voltam por `glReadPixels` (BGRA) para o buffer do `StartRemoteDrawingInRegion` e o `EndRemoteDrawingInRegion` compoe para o WIN como no SWGL. Lista vazia = nada mudou, nada e lido. Recusa GL de software (llvmpipe): o Gecko volta ao SWGL. | `firefox/sodos/widget/RenderCompositorSodos.*` (compilado pelo `gfx/webrender_bindings`) e `patches/0021-firefox-sodos-webrender-placa.patch` (escolha do compositor, GL do `RenderThread`, HW compositing) |
| G4b | `GfxInfo`: `FEATURE_WEBRENDER` liberado so com a placa 3D ativa (`k_gpu` pelo `k_dl_sym`: versao 4, contextos livres, BAR inteiro, o mesmo teste do `ac_drm_device_initialize`); canvas 2D acelerado bloqueado (fica no Skia). | `firefox/sodos/widget/GfxInfo.*` |
| G4c | Medir: YouTube 720p em tela cheia, quadros perdidos e perfil (o de 07/12 tinha ~95% no SWGL e 44% de quadros perdidos). | |
| G4d | Depois: tirar a copia pela CPU (PBO assincrono, ou o WIN copiando o quadro da VRAM pela SDMA). | |

Compilacao no Windows (onde estao o LLVM com AMDGPU e o build do Firefox):
`E:\TEMP\G4.BAT` chama o `G4.SH`, que acha o clone na WSL, faz `git pull` e
roda `firefox/sodos/scripts/g4-windows.sh` (patch 0021, Mesa, export,
compile, link, copia para `E:\FIREFOX`, o anterior em `FIREFOX.G3`; log em
`E:\TEMP\G4.LOG`). Os quatro arquivos C++ novos ou alterados compilam com os
flags do `obj-browser64` da VM (sem link). O FIREFOX.EXE com o radeonsi chama
o `k_gpu` e precisa do kernel build 378 ou mais novo. Para voltar ao software
sem trocar o EXE: `SET LIBGL_ALWAYS_SOFTWARE=1` (o Mesa ignora a placa e o
compositor recusa o llvmpipe).

**Primeira rodada (2026-12-07 19:00, FIREFOX.EXE de 337 MB, kernel 379):** o
Firefox abre e desenha certo, mas o WebRender ficou no SWGL. Medido pelo
`seq` do `k_gpu` (o GPURSI mostra na primeira linha): 20 rolagens do
`about:support` (pagina sem WebGL) deram ~9 envios a placa, quando o WebRender
GL daria um ou mais por quadro. Os ~9.700 envios da sessao anterior vieram do
WebGL (pagina do Google), que pela G4a ja roda no radeonsi; o contexto do
Firefox some quando ele sai (14 livres de novo). O stderr do Firefox se perde
(o `_exit` do fechamento rapido nao descarrega o buffer), e o `about:support`
do port nao preenche nenhuma tabela, entao o motivo do SWGL nao aparece. O
Firefox tambem leva 3 a 4 minutos para sair depois de fechado (antes do
radeonsi nao foi medido).

Segunda rodada: cada decisao vai para o `D:\LOG\FIREFOX.LOG` pelo
`sodos_log` do port (nivel aviso, gravado na hora), com o prefixo `gfx:`:
`GfxInfo placa 3D sim|nao (k_gpu ..., rc, versao, contextos, VRAM)`, o estado
de `HW_COMPOSITING` e `WEBRENDER` com o failure id no `InitWebRenderConfig`,
qualquer `FallbackFromAcceleration`, `RenderThread sem contexto EGL`,
`WebRender pela placa: <renderer>` ou o motivo da recusa e os tres primeiros
quadros. O `g4-windows.sh` troca o 0021 antigo pelo novo sozinho (copia do
aplicado em `firefox-153.6.0esr/.sodos-0021.aplicado`).

**Segunda rodada, compilada na VM (2026-12-07 19:50, Mesa so com o radeonsi
da G3): o WebRender desenha pela placa.** O `FIREFOX.LOG` mostrou `GfxInfo
placa 3D sim`, `HW_COMPOSITING available, WEBRENDER available -> WebRender
pela placa`, `WebRender pela placa: AMD Radeon RX 570 (SODOS) (radeonsi,
polaris10, ACO) (4.6 Core Profile Mesa 25.0.7)` e os quadros lidos em BGRA
(o terceiro so a parte suja). Paginas, popups (cada um com o seu compositor)
e o fundo branco saem certos. YouTube 720p30 com o viewport em 1769x995:
**~12% de quadros perdidos, contra 44% no SWGL** (07/12, 1634x919). O que
sobra deve ser a copia pela CPU (o `glReadPixels` do quadro do video, o
`Compose` para o WIN e o envio das texturas YUV): a G4d. O fechamento levou
30 s.

**Ritmo dos quadros (2026-12-08, kernel 381):** o compositor ganhou um resumo
de tempos a cada ~3 s no `FIREFOX.LOG` (render, `glReadPixels`, entrega e
intervalo), e o patch 0022 (diagnostico, `sodos/widget/SodosDiag.h`) mede o
vsync e o `nsRefreshDriver::Tick` (ticks, pulos por "esperando a pintura",
atraso vsync -> tick, vsync -> transacao composta). Resultados:

- vsync de software: 60,0/s no horario; o tick chega a thread principal 2 a
  8 ms depois do vsync (a principal e uma tarefa do laco do WIN: acordada por
  uma k_thread em 0,12 ms na mediana, mas 19% das vezes entre 10 e 20 ms;
  `TIMERP.EXE`). Nas k_threads uma espera de 16 ms dura 16,0 ms
  (`TIMERK.EXE`); na principal, 24 ms em media.
- Os ~11 quadros/s medidos antes eram o ritmo do conteudo (o doodle do Google
  e uma imagem animada a ~10 quadros/s), nao um limite do SODOS.
- Animacao CSS de 60 fps: 45 a 50 quadros/s; render 7 a 9 ms em media.
- YouTube 720p30 em tela cheia (1920x1080): **~5% de quadros perdidos**
  (55 de 1010), contra 44% no SWGL; compositor a 30-34 quadros/s, render 2-7
  ms, `glReadPixels` da janela inteira 4-7 ms, entrega 3,5-4,5 ms.

O `Compose` do `SodosWindow` ganhou um caminho rapido (uma camada opaca
cobrindo a faixa: `SwizzleData` SSE2 em vez da conversao pixel a pixel) e
faixas de 256 linhas (4 `k_gui_pixels` por quadro de 1080, eram 16).

### G4d: o quadro do Firefox sem passar pela RAM (plano, 2026-12-08)

G4d-1 (feita, sem ganho): `glReadPixels` pela `GL_AMD_pinned_memory` direto no
buffer do widget (alinhado a 4 KB). Funciona, mas
a leitura em tela cheia ficou em 7-8 ms (era 4-7): o custo e o quadro sair da
VRAM para a RAM e a espera, nao a copia da CPU dentro do Mesa.

**Desligado por padrao desde 2026-12-14** (`SODOS_PINO=1` no
`D:\SODOS\ENV.TXT` liga; o `SET` do prompt nao chega ao Firefox). Com a
janela na VRAM (J4), a RAM so recebe o que mudou a cada 0,5 s, e e ela que o
WIN mostra com um menu aberto (`gui_win_gpu_present` da -4). Pelo pino a CPU
lia linhas velhas da cache: a RAM ficava minutos atrasada e aos pedacos (a
pagina rolada voltava ao topo com a foto em blocos; no video
`D:\TEMP\RC110829.MKV` a aba do GitHub virava a "New Tab" velha a cada
clique no botao SODOS). Com `SODOS_PINO=0` a copia com o menu aberto saiu
atual. Para religar, falta tirar as linhas da cache (`clflush`, como o
`g3_le_limpa` do `gfx8.c`) antes do `Compose` ler. Hoje o quadro
faz VRAM -> RAM (leitura) -> RAM (`Compose`) -> RAM (`k_gui_pixels`, buffer
da janela) -> back buffer do WIN -> VRAM (`sd_present`).

Caminho escolhido: o WIN apresenta a janela do Firefox direto de um BO na
VRAM. Os BOs do Mesa daqui ja sao BOs do `k_gpu` (o export KMS devolve o id).

| # | O que | Onde | Para por no ar |
|---|---|---|---|
| J1 | `GPU3D_COPIA_TELA`: copiar retangulos de um BO do programa (VRAM, linear BGRX) para a tela, pela SDMA (`sd_subjanela` com origem na VRAM), e esperar o fence | AMDGFX.DLL | reabrir o WIN |
| J2 | janela com superficie na VRAM (`k_gui_win_gpu(janela, bo, pitch)`); no present o WIN copia as partes visiveis dela (o retangulo do conteudo menos as janelas por cima, a barra e os menus) depois do back buffer; o aviso de quadro novo marca a janela suja. Programa de teste `GPUJAN.EXE` | `visual.c`, `kexports.c` | reboot |
| J3 | o Mesa importa um BO criado pelo programa: `GL_EXT_memory_object_fd` com um "fd" que carrega o id do `k_gpu` (`ac_drm_bo_import` aceita `dma_buf_fd` e monta a `amdgpu_bo` a partir do id) | `ac_linux_drm_sodos.c` | recompilar o Mesa (Windows: o LLVM com AMDGPU esta la) |
| J4 | o `RenderCompositorSodos` cria o BO (`KG_VRAM`), importa como memory object, faz um PBO nele e le o quadro (tiled) para la: copia dentro da VRAM. Depois `k_gui_win_gpu` + aviso. Sem a superficie, o caminho de hoje | widget do Firefox | trocar o FIREFOX.EXE |

Estado (2026-12-08): J1 e J2 testadas na RX 570 com o `GPUJAN.EXE` (kernel
385): a janela anima pela VRAM e o arrasto por cima nao treme. J3 e J4
funcionando (kernel 386, FIREFOX.EXE de 12:12): o Mesa importou o BO pelo
fd 7000+id e a janela foi para a VRAM no primeiro quadro. YouTube 720p30 em
tela cheia (1920x1080): 30-41 quadros/s, todos pela VRAM; leitura ~2 ms
(era 4-7 pela RAM) e entrega ~1,1 ms (era 3,5-4,5). "Estatisticas para
nerds", video 1080p30 em tela cheia: **24 quadros perdidos de 1634 (1,5%)**,
contra ~5% do 720p30 pela RAM (G4) e 44% no SWGL. O `prtsc` (kernel 387)
le as partes na VRAM direto do BO; antes o print mostrava a RAM velha.

J2 no `visual.c`: `gui_win_gpu`/`gui_win_gpu_present` (bloco "G4d, etapa
J2", antes do `paint_stacked`). As partes visiveis sao o conteudo menos as
janelas de z maior (2 px de folga; a sombra de quem esta por cima nao sai
sobre a janela na VRAM), a barra e os furos. Com menu do WIN, popup,
dialogo do Notepad, item levado ou ajuste de tamanho a placa nao copia (o
WIN mostra a RAM ate fechar); o arrasto de janela copia, porque o
`dc_present` passa pelo `gfx_gpu_show`. O `gfx_gpu_show` tira dos
retangulos do present as partes que a placa vai copiar (`sup_corta`: o
conteudo velho da RAM nao chega a tela) e recopia o BO depois. Teste:
`GPUJAN.EXE` (r alterna VRAM/RAM, p pausa); o cinza com o aviso so aparece
onde a placa nao copiou.

Quando a placa nao esta (kernel 389): `sup_gpu_ok` (o `gpu_drv` com
`GPU_CAP_3D`) entra no `sup_ativa`, entao sem o AMDGFX (WIN ao fundo,
driver trocado, WINBASICO) a janela com BO e uma janela comum da RAM. O
`k_gui_win_gpu_present` devolve -3 sem a placa, -4 com menu do WIN aberto
(a placa nao copia) e -1 se o kernel largou o BO (uma copia deu -1/-2: o
WIN volta a RAM sozinho em vez de deixar a area sem nada). O Firefox, com
-4, manda o que mudou tambem para a RAM; com -3/-1 volta a RAM inteira e
tenta a VRAM de novo em 5 s (tambem se o `KG_VRAM` falhar). A RAM da
janela e o Firefox que mantem: o que mudou no BO vai tambem para a RAM a
cada 0,5 s (pela placa, rapido) e, com o present dando -4, a cada quadro;
o menu aberto mostra um quadro de no maximo 0,5 s atras. O kernel 389 lia o
BO para o `gui.pix` pela CPU ao abrir menu ou arrastar (`sup_para_ram`):
a janela da CPU na VRAM nao e cacheada, ~1 us por palavra, ~2 s por quadro
de 1080 com o laco do WIN parado. Saiu no 390. O `prtsc` ainda le assim
(uns 2-3 s por print com o Firefox em tela cheia).

Superficies de todas as janelas na VRAM (passo intermediario estudado e
descartado, 2026-12-08): o custo de um programa comum e o `gui_pixels`
(conversao pixel a pixel, com mistura que le o destino) e os pixels nascem
na RAM; com a superficie na VRAM eles cruzam a PCIe do mesmo jeito (hoje no
present), e o ganho seria so a copia `gui.pix` -> back buffer, perdendo o
vidro fosco e a translucidez sobre a janela. Vale para o que a placa
desenha (GL, WebRender): o caminho e o BO da J2.

Furos (`k_gui_win_gpu_furos`, ate 8 retangulos do conteudo): onde a janela
mostra a RAM. O `SodosWindow` manda como furos as camadas acima da janela
de topo dona do BO (menus, listas do `<select>`, dicas, dialogos) a cada
`Compose`, antes dos pixels; o compositor le para a RAM so o que mudou nos
furos (ou os furos inteiros quando mudam) e, uma vez, o quadro inteiro.

J3 sem recompilar o Mesa: o `build-mesa.sh` liga tudo com `ld -r` e so
depois localiza os simbolos, entao as chamadas seguem pelo simbolo. O
objeto com a camada nova sai de `objcopy --globalize-symbols` (os 63
simbolos do `ac_linux_drm_sodos.o` e os `amdgpu_va_*` que ele usa) e
`--weaken-symbols` (os 63), mais `ld -r` com o objeto novo:
`/d/TEMP/mesa_sodos_radeonsi_j3.o`. Grave o resultado no ext4 e copie
depois: no `/d` o `ld -r` levou 15 min.

J4 no `RenderCompositorSodos`: `KG_VRAM` do tamanho da janela (pitch
multiplo de 64), `glImportMemoryFdEXT` com o "fd" 7000+id e
`glBufferStorageMemEXT` num PBO; o `glReadPixels` le em BGRA para o PBO o
que mudou, espera a cerca e chama `k_gui_win_gpu_present`. Sem a API do
kernel, sem `GL_EXT_memory_object_fd` ou com `SET SODOS_VRAM=0`, fica o
caminho da RAM. O resumo do FIREFOX.LOG conta os quadros "pela VRAM".

Pendencias conhecidas: o `prtsc` le o back buffer (a janela do Firefox sairia
velha: ler a area da VRAM pelo BAR no print); efeitos que leem o que esta
atras (vidro fosco) veem o back buffer; sem a placa (WINBASICO) tudo segue
pela RAM.

Na VM, depois de mudar um `moz.build`, rode o `config.status` do objdir antes
do compile: os alvos `export`/`compile` do `build-browser64.sh` nao refazem o
backend, e o `RenderCompositorSodos.o` ficava fora do `libxul_so.list`. Este
FIREFOX.EXE leva so o radeonsi (`/d/TEMP/mesa_sodos_radeonsi.o`): sem o
WINGFX o WebGL fica sem driver (o WebRender cai no SWGL pelo `GfxInfo`). O
objeto com os dois drivers sai do Windows (`g4-windows.sh`).

### Etapas da RX 570

| # | Etapa | Estado |
|---|---|---|
| A | Diagnostico so leitura: VRAM, MC, motores, DCE (`polaris_diag`) | feito, rodou na placa (2026-11-17) |
| B | Cursor pelo DCE 11.2 (`CUR_CONTROL`, `CUR_SURFACE_ADDRESS`, `CUR_SIZE`, `CUR_POSITION`, `CUR_UPDATE` com lock), imagem 64x64 na VRAM: `AMDCUR.DLL` passa a ter caminho Polaris | feito, rodou na placa (128x128); falta Ctrl+F1/F7 |
| C | Estado do SMC: leitura indireta (`SMC_IND_INDEX_11`/`DATA_11`) de `SMC_SYSCON_CLOCK_CNTL_0` e `SMC_PC_C`, para saber se o firmware do SMU esta rodando | feito: SMC so na ROM, firmware a carregar, modo protegido |
| C2 | Carregar o `polaris10_k_smc.bin` (assinado) na RAM do SMC em modo protegido, como `polaris10_start_smu_in_protection_mode` + `smu7_upload_smu_firmware_image`, e esperar `SMU_DONE`/`SMU_PASS` | feito: firmware do SMU rodando na placa (2026-11-18) |
| D | A SDMA lendo a RAM do PC para o `present` pela placa: primeiro pelo modo PA (sem GART), testado antes de usar (`AMDSDMA.DLL`); GART (GMC 8, VM contexto 0) so se o modo PA nao servir | feito: present pela placa em modo PA (abertura AGP desligada), dividido com a CPU: 1,61 ciclo por pixel contra 2,51 da CPU (2026-11-18). GART so se precisar |
| E | SDMA 3.0: microcodigo `polaris10_sdma.bin` pelo SMU, anel e fence na VRAM, escrita, preenchimento e copia pela placa (`AMDSDMA.DLL`) | feito: SDMA0 funcionando na placa (escrita, preenchimento e copia de 4 MB, 2026-11-18) |
| F | GFX 8: microcodigos PFP/ME/CE/MEC/RLC, anel GFX, IH (interrupcoes), fences | primeira parte feita, rodou na placa (`AMDGFX.DLL`, 2026-12-07): golden registers, RLC/CE/PFP/ME pelo SMU, anel GFX 0, clear state, fence EOP e IB. MEC (computacao) e IH em aberto |
| M | Dois monitores: VBIOS, conectores e HPD (parte 1); interpretador do AtomBIOS e o CRTC 1 em espelho (parte 2); tela estendida no kernel (parte 3) | parte 1 rodou na placa (VBIOS, 4 saidas, monitores no DP 3 e no HDMI); parte 2 (`AMDDUAL.DLL`): segunda tela em espelho no HDMI funcionando na placa (2026-11-18); DisplayPort como segunda tela e a tela estendida em aberto |
| G | Interface estilo DRM no kernel (BOs, mapear no processo, submeter, esperar) e Mesa radeonsi/RADV com um winsys do SODOS | G1, primeira parte feita, rodou na placa: VM do contexto 1 traduz (passo 9 do `AMDGFX.DLL`, 2026-12-07). Segunda parte (BOs, `k_gpu`, `GPUTESTE.EXE`) rodou na placa com o kernel build 378: G1 feito. G2 feita (2026-12-07): BAR inteiro, contextos, init e info, envio do `amdgpu_cs`, `ac_linux_drm` do SODOS rodando na placa (`GPUACDRM.EXE`). G3 compilada (2026-12-07): LLVM com AMDGPU, Mesa com o radeonsi, libelf e render node do SODOS, `GPURSI.EXE`. G3 feita: o GPURSI rodou na placa (GLES 3.2 do radeonsi, clear e triangulo certos, 2026-12-07). G4 escrita (2026-12-07): Mesa com radeonsi + llvmpipe, `RenderCompositorSodos`, patch 0021 e `GfxInfo`; falta compilar no Windows e rodar |

As etapas D a G escrevem na placa e podem travar a maquina: cada uma entra
como DLL separado ou com `-D`, como o `AMDCUR.DLL`, e o `AMDGOP.DLL` continua
sendo o caminho seguro.

## Configuracao (`D:\SODOS\VIDEO.CFG`)

```
gpu=0              nunca carrega driver (diagnostico, driver que se comporta mal)
gpudrv=GPUTEST.DLL forca este driver de D:\SODOS\DRV, com ou sem placa na tabela
```

`gpudrv=` existe para testar o carregador; uso normal nao precisa dele.

## Drivers

| Placa (vendor:device) | DLL | Estado |
|---|---|---|
| `1AF4:1050` virtio-gpu | `VIRTGPU.DLL` | funciona no QEMU (`-device virtio-vga`): 2D, tela inteira por quadro |
| `1002:15E7` AMD Barcelo (pelo `SODOS.CFG`) | `AMDGOP.DLL` | funciona no notebook (1920x1200, GOP): 8,1x menos ciclos por quadro |
| `1002:67DF` Radeon RX 570 (pelo `SODOS.CFG`) | `AMDGOP.DLL` | funciona no desktop (1920x1080, GOP acima de 4 GB); diagnostico Polaris (etapa A) rodou: tela no CRTC 0, motores parados |
| `1002:67DF` Radeon RX 570 (pelo `SODOS.CFG`) | `AMDSMC.DLL` | funciona no desktop: tela, cursor da placa e firmware do SMU carregado (etapa C2) |
| `1002:67DF` Radeon RX 570 (pelo `SODOS.CFG`) | `AMDSDMA.DLL` | funciona no desktop: tela, cursor da placa, firmware do SMU e present pela SDMA dividido com a CPU (1,56x mais rapido) |
| `1002:67DF` Radeon RX 570 (pelo `SODOS.CFG`) | `AMDDUAL.DLL` | funciona no desktop: o `AMDSDMA` mais a segunda tela em espelho no HDMI (CRTC 1 pelo AtomBIOS) |
| `1002:67DF` Radeon RX 570 (pelo `SODOS.CFG`) | `AMDGFX.DLL` | o `AMDDUAL` mais o motor grafico (etapa F), so com a chave `\SODOS\FW\GFXTESTE`; funciona no desktop: anel GFX 0, fence EOP e IB (2026-12-07) |
| nenhuma (so `gpudrv=`) | `GPUTEST.DLL` | teste: copia o back buffer para o LFB pela CPU, reserva 64 KB para aparecer no TOP |
| nenhuma (so `gpudrv=`) | `GPUFAIL.DLL` | o mesmo, mas `present` falha no 20o quadro |

Fontes em `drivers/<nome>/`; `make -C c_compiler drivers` gera
`c_compiler/out/DRV/*.DLL` e `make disk-files` copia para `D:\SODOS\DRV`.

## Etapas

| # | Etapa | Estado |
|---|---|---|
| 0 | Este documento | feito |
| 1 | `video/gpu.h` + `video/gpu.c`: tabela PCI, carga, `selftest`, suspender/voltar, desativacao segura, `gpu=0`/`gpudrv=`; `link64 /dll /export:`; `GPUTEST`/`GPUFAIL` | feito |
| 2 | `VIRTGPU.DLL`: virtio PCI moderno, fila de controle, `present` da tela inteira | feito |
| 3 | `present` so das areas alteradas (`GPU_CAP_DAMAGE`), areas vindas do kernel | feito |
| 4 | Cursor por hardware (`GPU_CAP_CURSOR`) | feito |
| 5 | Operacoes na placa (`FILL`/`BLIT`), so se medido e registrado na tabela de custo | em aberto |

Fora do escopo por enquanto: virtio-gpu 3D (virgl), VMware SVGA, amdgpu
(o notebook segue no framebuffer GOP pelo caminho atual). Excecao: a RX 570
do desktop, com etapas proprias na secao "Radeon RX 570".

O redesenho so das areas alteradas **no caminho por CPU** (sem driver) e
outra mudanca, separada desta: ela mexeria no caminho atual e por isso so
entra se for pedida.

## Testar

Testes feitos no QEMU (KVM, 1920x1080), entrando no WIN, indo a uma tela do
DOS com Ctrl+F1, abrindo o TOP na aba Video e voltando com Ctrl+F7:

| Cenario | Log serial (`[gpu]`) | Resultado |
|---|---|---|
| `-vga std`, sem chave | nenhuma linha | igual a antes |
| `gpudrv=GPUTEST.DLL` | ativo, suspenso, ativo de novo | desktop normal; TOP: driver parado, 64 KB |
| `gpudrv=GPUFAIL.DLL` | ativo, `desativado: present falhou` | desktop segue pela CPU; nao tenta de novo no Ctrl+F7 |
| `-device virtio-vga`, sem `VIRTGPU.DLL` | `1AF41050 -> ...VIRTGPU.DLL`, `nao carregou` | desktop pelo Bochs VBE, como antes |
| `-device virtio-vga` com `VIRTGPU.DLL` | ativo, suspenso, ativo de novo; `fim do WIN` no Esc | desktop pela placa; TOP: "virtio-gpu (parado com o WIN ao fundo)", 6 KB; texto volta no Ctrl+F1 e no Esc; reabre no Ctrl+F7 |
| virtio x `-vga std`, mouse PS/2: mover o cursor, digitar no painel de IA, arrastar o Gerenciador | (etapa 3) | as duas telas iguais (so muda onde o cursor parou e o relogio); sem rastro do cursor; a janela arrastada fica no lugar |
| virtio com cursor pela placa, `-trace virtio_gpu_update_cursor` | `cursor pela placa`; de novo depois do Ctrl+F7 | o trace segue o caminho do mouse (0,0 -> ~400,240 -> ~720,320 -> barra de titulo -> arrasto ate ~630,194); o quadro nao tem a seta; o arrasto funciona; com `-vga std` a seta continua no quadro |
| `gpudrv=` + `gpu=0` | nenhuma linha | igual a antes |

Para repetir, ponha a chave no `VIDEO.CFG` do `disk.img` (com `mcopy`) e:

```
make run                        # sem placa na tabela: tudo pela CPU
make run-virtio                 # virtio-gpu: VIRTGPU.DLL entra sozinho
make run2                       # o SODOS do PC (E:) como D:, numa copia (tools/run2.sh)
```

## Arquivos

- `video/gpu.h` — contrato com o driver e o que `visual.c` chama.
- `video/gpu.c` — tabela PCI, carregador, `kapi`, suspender/voltar, desligar.
- `video/visual.c` — `gfx_gpu_try()`, o teste em `gfx_frame_end`, `gfx_for_gpu`
  em `gfx_buf_init`, chaves `gpu` no `win_load_cfg`, `k_vram`; areas
  alteradas (`gfx_dmg_add`, `gfx_gpu_frame`, `cursor_draw`, `dc_present`).
- `drivers/gputest/gputest.c` — `GPUTEST.DLL` e `GPUFAIL.DLL`.
- `drivers/virtgpu/virtgpu.c` — `VIRTGPU.DLL`.
- `drivers/amdgop/amdgop.c` — `AMDGOP.DLL` (notebook).
- `c_compiler/link/link64.c` — `/dll` e `/export:`.
- `docs/VIDEO.md` — os modelos de renderizacao por CPU (retro/avancado),
  que continuam valendo com ou sem driver.
