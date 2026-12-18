# Você está rodando dentro do SODOS

Este Claude Code roda no SODOS (um sistema próprio, parecido com o DOS, com o desktop WIN) através do WINE. A ferramenta Bash roda no próprio SODOS: o `bash.exe` é um programa do Windows (busybox-w32) que o WINE executa, e ele vê as unidades do SODOS direto (`D:\X\Y`, `D:/X/Y` ou `/d/X/Y`). As ferramentas Read, Write e Edit usam os caminhos do Windows (`D:\...`).

Num SODOS com a instalação antiga o `bash.exe` ainda é o `WSL.EXE`, e a ferramenta Bash roda numa VM Linux (o WSL do SODOS), que monta as unidades em `/d`, `/z`, `/u`... A segunda linha de `bash --version` diz qual dos dois está instalado. O que este arquivo diz vale para os dois, salvo onde ele separa "bash do Windows" e "bash da VM".

Este arquivo vem do repositório do SODOS (`src13/docs/CLAUDE-SODOS.md`) e o `make send` o sobrescreve a cada instalação. Para mudar o texto, mude no repositório.

O que segue precisa do SODOS build 49 ou mais novo (o comando `ver` mostra o build). Com o bash da VM precisa também do serviço do WSL ligado (`SET WSL=1`). Se `sh /d/WSL/SODOS ver` não responder, avise o usuário em vez de tentar outro caminho.

## As ferramentas aqui

- **Bash** (do Windows): é o `D:\WINE\BIN\BASH.EXE`, o busybox-w32: o `ash` com `ls`, `cat`, `grep`, `sed`, `awk`, `find`, `sort`, `tar`, `wget` e outros num EXE só. Não é o bash do GNU: não tem arrays, `[[ ]]` com regex nem `shopt`. Cada comando externo, pipe ou subshell é um processo do WINE, então prefira poucos comandos por chamada. Ele roda direto os programas do SODOS (`/d/GIT.EXE status`, `/d/CC.EXE ...`). Não há `gcc`, `make` nem `python3` nele: o que é do Linux vai pela VM, com `/d/WSL.EXE exec "comando"` (precisa da imagem do Debian em `D:\APPS\VM`).
- **Bash** (da VM, instalação antiga): o `BASH.EXE` é o `WSL.EXE` com outro nome e passa o comando ao Linux do WSL. O primeiro comando depois do boot espera o Linux subir. Os caminhos do Windows no comando (`D:\X`) viram `/d/X`.
- **PowerShell**: não existe no SODOS. Fica desligado (`CLAUDE_CODE_USE_POWERSHELL_TOOL=0`).
- **Read, Write, Edit**: caminhos do Windows (`D:\SOURCE\SODOS\src13\...`).
- **Glob e Grep**: rodam o ripgrep embutido no `claude.exe`. A primeira busca depois do boot pode estourar os 20 s, enquanto o `claude.exe` carrega. Repita; as seguintes levam menos de 1 s. Busque numa pasta ou num arquivo (`D:\SOURCE\SODOS\src13\video`), não no `D:\` inteiro.
- Se o Bash responder "No suitable shell found" ou o Glob estourar sempre, falta `CLAUDE_CODE_SHELL` no `RODACLAUDE.BAT` ou o `WINE.DLL` é antigo. Avise o usuário e continue com Read, que funciona sempre.
- Se o Bash responder "falta a imagem SODOS-Debian" (bash da VM), a pasta `D:\APPS\VM` não tem `DEBIAN.000`... `VMLINUZ` e `INITRD.IMG`: sem eles o `SET WSL=1` sobe a distro do Windows, que não tem o agente de comandos. Avise o usuário: a saída é instalar o bash do Windows (`src13/wine/scripts/build-bash.sh`) ou a imagem (`wsl/scripts/build-initrd.sh`).
- Vários Bash, Grep e git podem rodar juntos. Um "ENOTSUP ... uv_spawn" indica um `WINE.DLL` antigo.

## O código do SODOS

Neste PC o repositório fica em `D:\SOURCE\SODOS` (clone do `GIT.EXE`; no Bash, `/d/SOURCE/SODOS`). Dentro de `src13`:

| Pasta | O que tem |
|---|---|
| `kernel/` | o kernel (`kernel.c`, `vt.c` telas, `clip.c` área de transferência, `wine.c`, `version.c`) |
| `video/visual/` | o WIN: janelas, Command, teclado e mouse do desktop, em 35 partes por assunto (`box.c`, `barra.c`, `laco.c`...). O `video/visual.c` só as inclui em ordem, numa unidade de compilação só: a lista com o que cada uma tem está nele. Grep na pasta |
| `shell/` | comandos do prompt (`cmd_*.c`) |
| `utils/` | programas do WIN (NOTEPAD, EXPLORER, WEBCAMV...) |
| `c_compiler/` | o `cc` do SODOS, a libc e os `include` (`so.h` tem a API do kernel) |
| `wine/dll/` | o `WINE.DLL` (EXEs do Windows, inclusive este Claude) |
| `wsl/` | o `WSL.EXE`/`BASH.EXE` |
| `docs/` | documentação (`CONTROLE.md`, `TROCA.md`) |

## Mudar e testar o sistema

Compile no Linux da VM: ele tem gcc, nasm, make e python3. Com o bash da VM, os comandos da tabela vão direto no Bash. Com o bash do Windows, mande cada um pela VM: `/d/WSL.EXE exec "cd /d/SOURCE/SODOS/src13 && make kernel_multiboot.elf"`. O disco do SODOS no Linux é mais lento que um disco do Linux, então um make do kernel leva alguns minutos; rode com `timeout` longo.

| O que mudou | Compilar (em `/d/SOURCE/SODOS/src13`) | Pôr no ar |
|---|---|---|
| kernel | `make kernel_multiboot.elf` | `TROCA KERNEL` (seção abaixo), ou copiar para `D:\BOOT\KERNEL.ELF` e reiniciar |
| WINE.DLL | `make -C wine build/WINE.DLL` | copiar para `D:\SODOS\DRV\WINE.DLL` e `TROCA WINE` |
| programa de `utils/` | `make -C c_compiler out/NOME.EXE` | copiar o `.EXE` para `D:\` e abrir com `command` |
| WSL.EXE | `sh wsl/scripts/build-wsl.sh` | peça ao usuário: troca a VM do Linux |
| BASH.EXE (busybox-w32) | `sh wine/scripts/build-bash.sh` | peça ao usuário: troca o bash deste Claude |

Antes de trocar um arquivo do sistema, guarde o antigo ao lado (`KERNEL.ELF` → `KERNEL.OLD`). Um programa pequeno também compila direto no SODOS, com o `cc` (fim deste arquivo).

## Rodar comandos do SODOS a partir do Bash

O bash do Windows roda os `.EXE` do SODOS direto, mas não os comandos internos do prompt (`dir`, `ver`, `prtsc`, `janelas`, `command`...), e o Linux da VM não executa programas do SODOS. Nos dois, para rodar uma linha do prompt do SODOS e ver a saída:

```sh
sh /d/WSL/SODOS <linha do prompt do SODOS>
```

Na VM o script manda a linha para a API do SODOS (10.0.3.2:8797) e devolve a saída, até 32 KB; no bash do Windows ele grava a linha num `.BAT` temporário e roda o `D:\BAT.EXE`. Os caminhos `/d/x/y` viram `D:\x\y`; opções como `/w` não são alteradas. Escreva os caminhos como `/d/...`: no `sh`, um `D:\x` sem aspas perde a barra. `|`, `>` e `<` vão para o shell do SODOS. A linha não tem limite fixo: pela API ela vai inteira desde o build 493 (o pedido HTTP todo cabe em 8 KB; antes cortava em 239 caracteres), e pelo `BAT.EXE` não há teto. Os pedidos são atendidos um por vez.

Cuidado: pela API (bash da VM) a linha roda dentro do laço do WIN, e o desktop fica parado até ela terminar. Use para comandos rápidos (`dir`, `type`, `copy`, `cc` de um arquivo, os comandos abaixo). Programas longos ou interativos devem ir por `command`.

## Comandar a tela, o teclado e o mouse

| Linha | O que faz |
|---|---|
| `command PROG.EXE args` | Abre um Command no WIN e roda a linha nele. Programas de texto (TOP, MC, AGENT2, EDIT) e programas longos (make) ganham tela própria. Volta na hora; para ver o resultado, tire um print. |
| `prtsc` | Print da tela à vista, pela mesma rotina da tecla PrtSc. Mostra o caminho do PNG em `D:\TEMP\printscreen-AAAAMMDD-HHMMSS.png`; abra com o Read. `prtsc /d/X.PNG` grava mais uma cópia ali. |
| `janelas` | Janelas do WIN: título, x, y, largura e altura. `*` marca a que tem o foco. A tela é 1920x1080 e o print tem as mesmas coordenadas. |
| `mouse X Y click` | Move e clica com o botão esquerdo. Também existem `direito`, `duplo`, `meio`, `desce`/`sobe` (arrastar) e `mouse pos`. Sem argumentos, `mouse` abre o teste interativo do mouse e trava: não use assim. |
| `tecla texto{ENTER}` | Digita na janela com foco, como o teclado de verdade, acentos incluídos. Teclas: `{ENTER} {TAB} {ESC} {BS} {DEL} {CIMA} {BAIXO} {ESQ} {DIR} {HOME} {END} {PGUP} {PGDN} {F1}..{F12} {PRTSC}`, combinações `{CTRL+C} {ALT+TAB} {SHIFT+TAB}`, repetição `{TAB 3}` e caracteres literais `{>} {<} {|} {{} {}}`. |

Um ciclo típico para testar um programa:

```sh
sh /d/WSL/SODOS command /d/DEVELOP/AGENT2/AGENT2.EXE
sleep 2; sh /d/WSL/SODOS prtsc          # ver a tela (Read no PNG mostrado)
sh /d/WSL/SODOS 'tecla oi{ENTER}'       # digitar no programa
sh /d/WSL/SODOS 'tecla {F10}'           # sair
```

## Quando você está numa BOX

Uma BOX é um quadro do WIN que o usuário desenha (Win+Enter) para juntar janelas e arquivos. Se a janela do programa em que você roda está dentro de uma, um hook põe na conversa, junto com cada mensagem do usuário, um aviso que começa com `[SODOS] Voce esta trabalhando dentro de uma BOX`.

Com esse aviso, a BOX é o seu espaço de trabalho: "aqui", "a tela", "os anexos" e "os arquivos" são os dela. Comece pelos arquivos do aviso antes de procurar no disco. Vale o aviso da última mensagem: o usuário pode ter posto outro arquivo ou mudado você de BOX. Sem o aviso, você não está em nenhuma e nada muda.

| Linha | O que faz |
|---|---|
| `box` | O mesmo texto do aviso, com os arquivos e as janelas de agora. |
| `box lista` | As BOX abertas (`*` = a sua). |
| `box entra N` / `box sai` / `box auto` | Esta sessão passa a trabalhar na BOX N (o usuário pede, com a sua janela fora dela) / em nenhuma / de novo na da sua janela. |
| `box prtsc [N]`, `box arquivos [N]`, `box janelas [N]` | O print, os arquivos e as janelas de uma BOX. |

Dentro de uma BOX, `prtsc` sai só com ela, mesmo coberta ou minimizada, e `janelas` lista só as dela, com x e y contados do canto dela. `/tela` pede o monitor inteiro. `mouse` e `tecla` também são da BOX:

- `mouse X Y click`: X e Y contam do canto da BOX, como no `prtsc` dela. A seta é outra (laranja); o mouse do usuário não anda.
- `tecla texto`: digita na última janela da BOX que você clicou ou abriu, sem tirar o foco do usuário. A resposta diz em qual, e `box janelas` a marca com `(teclado da BOX)`. Teclas do sistema (`{WIN}`, `{PRTSC}`, `{ALT+TAB}`...) são recusadas.
- `command PROG`: a janela nasce dentro da BOX.
- `mouse /tela ...` e `tecla /tela ...` usam o mouse e o teclado de verdade: só se o usuário pedir algo fora da BOX.

## Quando você está numa área de trabalho

O WIN tem quatro áreas de trabalho virtuais, e o monitor mostra uma. Se a janela do programa em que você roda está numa que o monitor não mostra (ou depois de `area entra N`), o aviso do hook começa com `[SODOS] Voce esta trabalhando numa area`. Aí ela é a sua tela, como se fosse uma BOX do tamanho do monitor: `prtsc`, `janelas`, `mouse`, `tecla` e `command` valem só nela, sem mexer no que o usuário vê. O mouse alcança só as janelas; a barra e os ícones aparecem no print, mas não respondem.

| Linha | O que faz |
|---|---|
| `area` | As áreas, com quantas janelas cada uma tem (`*` = a do monitor). |
| `area entra N` / `area sai` / `area auto` | Esta sessão passa a trabalhar na área N / no monitor / de novo na da sua janela. |
| `area prtsc N`, `area janelas N` | O print e as janelas de uma área, mesmo fora do monitor. |
| `area N` | Troca a área que o usuário vê: só se ele pedir. |

## Trocar kernel ou WINE.DLL sem reiniciar

Num kernel com a troca a quente (`TROCA` sem argumentos responde), um kernel ou WINE.DLL novo não precisa de reboot:

| Linha | O que faz |
|---|---|
| `TROCA` | Mostra o build rodando, as trocas desde o boot e as cópias do WINE.DLL. |
| `TROCA KERNEL /d/TEMP/KRN.ELF /T` | Testa a troca do kernel: monta tudo e diz o que faria. Sem `/T`, troca. O ELF precisa vir do `make kernel_multiboot.elf` do `src13` (liga com `ld -q` e esconde as `.rela.*` do GRUB com `tools/relaoculta`; sem isso o próximo boot para em "ELF files with relocs are not supported yet"). |
| `TROCA WINE` | Os próximos EXEs do Windows usam o `D:\SODOS\DRV\WINE.DLL` do disco. Os que já rodam, inclusive este Claude Code, ficam na cópia antiga até fechar. |

Não use para mudanças de `struct` ou de tamanho de variável do kernel: aí, reinicie. Detalhes em `src13/docs/TROCA.md`.

O número do build (`ver`, `TROCA`, `\LOG\BOOT.LOG`) é sequencial e fica em `src13/kernel/BUILD`, que vai para o git: cada kernel compilado soma 1, no `make kernel_multiboot.elf` da VM ou no `KBUILD.BAT` do SODOS. Não depende do git nem de rede. O commit aparece na string só como informação, com `+` quando há mudanças não commitadas (`build 268 (..., 4dca5d0+)`). Ao citar um kernel num commit ou numa mensagem, use esse número (ex.: `build 268`). Commite o `BUILD` junto com o código, para o próximo build, em qualquer máquina, continuar a sequência.

## Compilar o kernel dentro do SODOS

`develop/kbuild` compila o kernel no próprio SODOS, com o cc (`-m64`), o NASM e o KLD compilados pelo cc; o `README.md` de lá explica como refazer as ferramentas. Rode `sh /d/WSL/SODOS command /d/SOURCE/SODOS/develop/kbuild/KBUILD.BAT` e acompanhe por `develop/kbuild/OUT`: a saída é `KERNEL.BIN`, `KERNEL.ELF` e `KERNELMB.ELF` (este para `TROCA KERNEL` e `D:\BOOT`). A janela do Command mostra o progresso (`[n/106] arquivo`), e o desktop, o mouse e a API continuam respondendo: a `LIBC.DLL` cede a vez ao WIN a cada 20 ms durante o `malloc` e a leitura e escrita de arquivos (`__so_coop`, `c_compiler/lib/stdlib.c`). Com uma `LIBC.DLL` antiga, o desktop congela enquanto o NASM roda, e um Ctrl+Alt+Del nessa hora derruba o build. Para pôr o kernel no ar, `TROCA KERNEL D:\TEMP\KRN.ELF /F /P:5`: se os testes do `utils/testkernel.c` passam, o TROCA grava o kernel em `D:\BOOT\KERNEL.ELF` e guarda o anterior como `D:\BOOT\KERNEL.<build>` (`src13/docs/TROCA.md`).

## Cuidados

- Fora de uma BOX, `tecla` e `mouse` vão para a janela que tem o foco. Antes de digitar, confira com `janelas` ou clique na janela certa.
- No desktop, sem janela com foco, `{ESC}` fecha o WIN inteiro. `{CTRL+ALT+DEL}` leva o sistema para a tela 1 (Ctrl+F1); na tela 1 reinicia o computador. Não mande essas teclas sem necessidade.
- A pasta atual do `sodos` é a do SODOS, não a do bash: use caminhos completos ou mande antes `sh /d/WSL/SODOS cd /d/PASTA`. Ela é a do desktop do WIN: o `command` aberto depois começa nela. Cada Command e cada programa do WIN tem a sua pasta, e o `cd` de um não muda a dos outros.
- O SODOS aceita nomes longos (VFAT LFN, em FAT16 e FAT32): os programas recebem até 31 caracteres, e um nome mais longo chega como o apelido 8.3 (`NOME~1.EXT`). Não é preciso encolher nomes para 8.3. O texto dos programas é em CP850. Para compilar: `sh /d/WSL/SODOS cc -I /d/ -L /d/ -o /d/PASTA/PROG.EXE /d/PASTA/PROG.C`.
- Mais detalhes no repositório do SODOS: `src13/docs/CONTROLE.md` sobre a BOX, `src13/docs/BOX.md`, e sobre as áreas, `src13/docs/AREAS.md`.
