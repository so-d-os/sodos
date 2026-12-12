# SODOS

**Português** | [English](README.md)

Sistema operacional experimental de 64 bits (*long mode*), de pesquisa, freestanding, escrito em C e assembly — com raiz educacional; o lado didático é benefício, não o rótulo principal. Sobe pela BIOS (`os.img`) ou pelo GRUB por Multiboot2, em BIOS ou UEFI (é o caminho usado no PC real). Não depende de libc do Linux. Tem shell estilo DOS, desktop gráfico com janelas, FAT16/FAT32 com nomes longos, NVMe, rede (virtio-net, NE2000, RTL8125 e WiFi) com TCP/IP, servidor HTTP com API de controle remoto, navegador com TLS, compilador C/C++ próprio que roda dentro do sistema, som, webcam, visualizador de imagens, player de vídeo e rasterizador de fontes TrueType. Roda programas do Windows x64 pelo `WINE.DLL` e o Firefox portado.

O SODOS é projetado para ser um SO leve que pode ser comandado por uma API de inteligência artificial.

![Desktop do SODOS em 1920×1080, com o Navegador aberto na página inicial](docs/desktop.png)

O desktop em 1920×1080 com o Navegador aberto e o Gerenciador atrás. A captura foi feita pelo próprio SO, com `GET /win/printscreen` na porta 8797.

O código está em `src13/`; este README fica na raiz do repositório.

O prompt aparece como `C:\>`; `C:` é um disco em RAM e `D:` é o `disk.img` (FAT16). Programas de usuário são arquivos `.EXE` no formato **SOX** — não são ELF, e o `hello.bin` de 32 bits que o boot ainda carrega não é executado.

## Um SO comandado por IA

A API HTTP da porta 8797 é a superfície de controle: um agente executa comandos, abre e fecha janelas, move o ponteiro, consulta as janelas abertas e captura a tela — sem teclado, mouse ou sessão humana.

O objetivo do projeto é ser leve o bastante para **rodar LLMs dentro do próprio SO** e, ao mesmo tempo, fazer tudo o que um sistema operacional convencional faz — arquivos, discos, rede, janelas, compilador, programas — gastando o mínimo de recursos.

O kernel é enxuto por construção:

| Item | Consumo |
|---|---|
| Kernel (`kernel.bin`) | ~1 MB carregado, mais ~8,5 MB de BSS |
| Imagem de boot (`os.img`) | ~1 MB, com o `sodos.pak` |
| Heap do kernel | 2 MB fixos (`0xA80000`–`0xC7FFFF`) |
| Heap de programas | a maior região E820 abaixo de 4 GB (~3 GB com `-m 8192`) |
| RAM acima de 4 GB | `hmalloc`: ramdisk `Z:` (1023 MB) e programas de 64 bits |
| Dependências de runtime | nenhuma libc, nenhum POSIX; só o hardware |

É essa base — API de controle pronta, kernel de cerca de 1 MB e nenhuma camada POSIX — que torna viável embarcar o modelo no próprio sistema.

## Execute rápido

cd src13

run.bat

<img width="1093" height="184" alt="image" src="https://github.com/user-attachments/assets/17ab4d72-06ab-4494-9eb8-d06df9a92e9a" />

## Estrutura do repositório

| Caminho | Conteúdo |
|---|---|
| `src13/` | Código, `Makefile`, discos de trabalho e a documentação interna |
| `develop/` | Ferramentas que rodam em qualquer versão do SODOS (`make` e programas experimentais); veja [develop/README.md](develop/README.md) |
| `README.md` | README principal, em inglês |
| `README.pt-BR.md` | Este arquivo, em português |
| `LICENSE` | GNU GPLv3 |

Os comandos de shell abaixo assumem a raiz do repositório; quando precisam do código, começam com `cd src13` (ou `cd src13/c_compiler`). Os alvos do `make` rodam em `src13/`. Salvo indicação em contrário, os caminhos de arquivo são relativos a `src13/`.

## O que tem dentro

- **Kernel 64 bits** em long mode, identidade de 4 GB em páginas de 2 MB, heap de kernel, heap de programas e memória acima de 4 GB, memória virtual (`vmem.c`) para os EXEs do Windows, tratador de exceções com despejo de registradores e pilha, SMP com threads.
- **Boot BIOS em dois estágios**: `boot.asm` (stage 1 de 512 bytes) carrega `stage2.asm`, que usa E820, valida a RAM de destino, carrega o kernel em `0x01000000` e entrega um `BootInfo` versionado; o GRUB usa o mesmo contrato via Multiboot2 (`multiboot_header.asm`), também em UEFI (`efistub.c`).
- **Shell DOS** com 57 comandos internos, histórico, TAB, pipe, redirecionamento, subpastas e troca de unidade.
- **Discos**: FAT12 (leitura), FAT16 (leitura e escrita), FAT32 pelo `FAT32.DLL`, nomes longos (VFAT), NTFS só leitura (`NTFS.DLL`), discos ATA, SSD NVMe, pendrive USB e ramdisk `Z:`.
- **Desktop `win`**: janelas móveis, redimensionáveis e minimizáveis, barra de tarefas com os programas abertos, Alt+Tab, menu Iniciar e menu da tecla Win, ícones arrastáveis, temas, Bloco de notas, Explorer, Gerenciador de tarefas e Command.
- **Som e câmera**: HD Audio (`AUDIO.DLL`, `PLAY.EXE`), microfone USB e webcam UVC.
- **Programas do Windows** pelo `WINE.DLL` (`SET WINE=1`): EXEs x64 como o Claude Code, 7-Zip, WinRAR e Chrome (veja `src13/wine/README.md`).
- **Compatibilidade**: a tabela de programas testados (port, WINE ou nativo, percentuais de compatibilidade e uso, último teste) fica em [`src13/docs/COMPATIBILIDADE.md`](src13/docs/COMPATIBILIDADE.md).
- **Compilador C/C++** (`cc` + `link`) que roda no Linux e dentro do SO (`CC.EXE`, `LINK.EXE`), com libc própria, DLLs, realocação e *self-hosting* verificado.
- **Navegador** com HTTP/1.1, HTML, subconjunto de CSS e JavaScript, imagens, cache em disco, busca (DuckDuckGo/Google/Bing/Imagens) e TLS 1.3 com verificação de certificado.
- **Port do Firefox (início)**: `src13/firefox/` — camada de plataforma (`SODOS.DLL`) com pthreads cooperativos, `mmap` anônimo, `poll` e soquetes sobre TCP, port do **NSPR 4.35** (threads, locks, variáveis de condição, tempo e arquivos), runtime **C++ mínimo** (construtores globais/`.init_array`, `new/delete`, métodos virtuais) e um **núcleo da libc++** (containers, `string`, algoritmos, `chrono`, `std::thread`/`mutex`); 18 testes de plataforma, 16 do NSPR, 7 de C++ e 27 da libc++ passam no QEMU. Desde 12/11 o Firefox compila e roda numa janela do desktop (`FIREFOX.EXE`), com Google e captcha funcionando; o vídeo do YouTube ainda não toca (veja `src13/firefox/docs/`).
- **Rede**: virtio-net (padrão no QEMU), NE2000, RTL8125 2.5GbE e WiFi RTL8852BE, em polling; ARP, IPv4, ICMP, UDP (DNS, DHCP) e TCP; IP fixo `10.0.2.15` no SLIRP do QEMU.
- **Servidor HTTP na porta 8797** com rotas para executar comandos, abrir programas, listar/fechar janelas, mover o mouse, mandar teclas e tirar *printscreen* em PNG ou BMP — a interface que permite a uma IA comandar o SO. Os comandos `command`, `prtsc`, `janelas`, `tecla` e `mouse X Y click` completam o controle (veja [`src13/docs/CONTROLE.md`](src13/docs/CONTROLE.md)).
- **Mídia**: `IMG.DLL` (PNG, JPEG, GIF, ICO), `IMAGEVW.EXE`, `VIDPLAY.EXE` (MJPEG/RGB em AVI/MOV/MP4), `MPLAY` com FFmpeg e som (`VLC/`), gravação de tela (`REC.DLL`) e `FONTADV.EXE` com rasterizador TTF.
- **Ferramentas de host**: `soxrun` (executa `.EXE` SOX no Linux), `mkthumb`, `mkvid.py`, testes e comparação de *self-host*.
- **Depuração**: log serial em COM1, log do QEMU, `gdb`, anel de *trace*, despejo de exceção e comandos de diagnóstico (`free`, `df`, `dstat`, `dlls`).

## Novidades (16 de novembro a 5 de dezembro de 2026)

Até o build 357. Os detalhes estão nas seções de cada assunto e em `src13/docs/`.

**Hardware**
- **Som** HD Audio: `SET AUDIO=1` carrega o `AUDIO.DLL`; comando `audio`, `PLAY.EXE` (WAV), `HDAVERB.EXE` e saída cubeb no Firefox ([AUDIO.md](src13/docs/AUDIO.md)).
- **Microfone USB** (UAC 1/2 e o da webcam): `SET MIC=1`, comando `mic`, `k_mic_*` ([MIC.md](src13/docs/MIC.md)).
- **Webcam UVC**: comando `webcam` (foto em JPG ou janela ao vivo com `/SHOW`) e `WEBCAMV.EXE`; YUY2 ou MJPEG.
- **Teclado USB** e **touchpad I2C HID** (achado pelo ACPI, PNP0C50).
- **NVMe**: a partição SODOSHD do SSD vira `D:` no PC real (GPT lida); `mount nvme` monta partições de outros SSDs só para leitura ([DISCOS.md](src13/docs/DISCOS.md)).
- **Rede**: virtio-net é o padrão do `make run`; driver RTL8125 2.5GbE; TCP com SACK; soquetes até 1000.
- Temperatura da CPU na serial (`[temp]`) e em `D:\LOG\TEMP.LOG`; `Desligar` do WIN faz ACPI S5 de verdade.

**Sistema**
- **`WINE.DLL`**: EXEs do Windows x64 (`SET WINE=1`), com memória virtual (`kernel/vmem.c`) e espaço de endereços próprio para EXE de base fixa (`kernel/vspace.c`). Já rodam Claude Code, 7-Zip, WinRAR, Chrome, Firebird e um app Delphi.
- **`WSL.EXE`**: sobe o Ubuntu do WSL2, lido do SSD do Windows, numa VM AMD-V ou Intel VT-x (veja `src13/wsl/README.md`).
- **`TROCA.EXE`**: troca o kernel e os DLLs do sistema a quente, sem reiniciar ([TROCA.md](src13/docs/TROCA.md)).
- **`limpa`**: reinício leve que fecha os programas e roda de novo o fim do boot ([LIMPA.md](src13/docs/LIMPA.md)).
- **RIT**: thread de mouse e teclado numa CPU própria ([RIT.md](src13/docs/RIT.md)).
- `kill`, `killall`, `ver`, `relogio`, `reboot`, `move`/`mv`; `\LOG\BOOT.LOG` e `\LOG\SERIAL.LOG`.
- Compilador: `cc -m64` (SOX2, ABI LP64) compila o próprio kernel dentro do SODOS; `-std=c99`, `_Static_assert`, `inline`.

**Desktop**
- Minimizar, barra com um botão por programa (fixar no `BARRA.CFG`), Alt+Tab com miniaturas (`WINTAB.EXE`), menu da tecla Win (`WINMENU.EXE`), mostrar desktop, relógio e bandeja (`SET BANDEJA=1`).
- **Temas** Clássico, Moderno, Escuro, XP e Glasses (`TEMAS.EXE`), papel de parede e modo retro/avançado (`VIDEOCFG.EXE`), posição do menu (`MENUCFG.EXE`) ([UI.md](src13/docs/UI.md)).
- **`TASKMGR.EXE`**: processos e threads, CPU, prioridade e reserva de CPU.
- Arrastar e soltar entre Explorer, desktop e barra; ícones do desktop arrastáveis (`DESKPOS.CFG`).
- `Alt+PrtSc` (só a janela) e `Ctrl+Shift+S` (recorte); gravação de tela (`REC.DLL`).
- Controles prontos na `GUI.DLL` ([WIDGETS.md](src13/docs/WIDGETS.md)); dois monitores (`telas=estendida`).

## Novidades (8 a 15 de novembro de 2026)

O que mudou naquela semana, por área.

**Firefox e QEMU rodando no SODOS**
- **Firefox**: o port de `src13/firefox/` agora abre numa janela do desktop (`FIREFOX.EXE`, atalho `FFLAUNCH.EXE`) e navega no Google, inclusive com captcha. Funcionam popups, menus, `<select>`, segunda janela (vira aba), botão direito e roda do mouse. A saída de áudio é nula (o vídeo do YouTube ainda não toca). Falhas gravam a pilha em `\LOG\FIREFOX.LOG`, mais nova no topo (`firefox/sodos/scripts/crashlog.sh` traduz os endereços). O perfil e o cache ficam no ramdisk `Z:`.
- **QEMU 9.2 dentro do SODOS** (`qemu-system-i386`, com zlib e glib 2.76 portadas): boota FreeDOS 1.3 (a tela de texto do guest aparece no console do SODOS) e Tiny Core Linux com X numa janela do WIN. O `make disk-files` copia para `D:\UTILS\QEMU` e para `U:\UTILS\QEMU`.

**Kernel**
- **SMP de verdade**: filas por CPU, timer do APIC local nos APs e trava global do kernel (BKL). Programas criam threads (`k_thread_*`, `k_futex_*`) que rodam em qualquer CPU; o desktop e o shell ficam na CPU 0.
- **Preempção no WIN**: um programa de janela que não devolve a CPU é tirado dela pelo IRQ0 depois de 10 ms; mouse e teclado não travam mais com o Firefox carregando.
- **Teclado e mouse por interrupção** (IRQ1/IRQ12 em filas, `kernel/ps2in.c`).
- **Exceções da CPU viram sinais** (`k_fault_entry` + `sigaction` da libc): um trap de wasm no Firefox não derruba mais o SO.
- **CRASH.LOG**: numa exceção o kernel grava um relatório (registradores, módulo+deslocamento, pilha) em `X:\CRASH.LOG` antes de mostrar a tela de erro. `CRASHT pf|gp|ud|div` testa.
- **Memória**: alocador com listas livres por tamanho, `k_malloc_aligned`, memória acima de 1 GB corrigida (tabelas de página saíram de cima do trampolim do SMP) e encerramento de programa (`Ctrl+Backspace`, **Sair**) que devolve toda a memória do Firefox.
- **ELF64 e bibliotecas `.so`** (`kernel/elf.c`, `k_dl_*`): `libc.so.6`, `libm`, `libpthread`, `libdl`, `libc++.so.1` em `D:\LIB` (fontes em `src13/libs/dso`).

**Discos e arquivos**
- **Nomes longos (VFAT)** no FAT16: leitura, criação e exclusão. Programas recebem nomes de até 31 caracteres (ou o apelido 8.3).
- **FAT32 por `FAT32.DLL`**, carregado só quando aparece uma unidade FAT32 (o pendrive de fábrica): lê, cria pastas e, desde 15/11, **grava e apaga arquivos**.
- **`SODOS.PAK`**: pacote de boot que vai para `Z:\SODOS` (com o `FAT32.DLL` e o `DISKSYNC.EXE`), então o pendrive FAT32 funciona sem disco `D:`.
- **`Z:`, ramdisk de até 1 GB** formatado a cada boot (`Z:\TEMP`, `Z:\USER\DEFAULT`).
- **Variáveis de ambiente** (`set`, `k_getenv`/`k_setenv`) e **`AUTOEXEC.BAT`** de `D:` (ou `U:`) no fim do boot.

**Rede**
- TCP com janela deslizante, *slow start*, *fast retransmit*; cache de DNS pelo TTL; até 64 soquetes (`k_sock_*`); ARP com 8 entradas; anel maior no NE2000. Download de 2 MB no QEMU: 21,5 s → 0,37 s.
- `api start/stop/status` para o servidor HTTP; WiFi: canal do DS no scan, `WIFI.SIM` para testar no QEMU, vigia de queda e reconexão.

**Desktop**
- **Tecla PrintScreen**: a tela inteira vai em PNG para `Z:\SAVE\SCREENSHOT\printscreen-AAAAMMDD-HHMMSS.png`.
- **Serviço `DISKSYNC`** (`SET DISKSYNC=1`): leva o que está em `Z:\SAVE` há mais de 10 s para a mesma pasta no pendrive e apaga de `Z:` (veja [PrintScreen e DISKSYNC](#printscreen-e-disksync)).
- **Abrir com** (`SET LINKEXT=1`, `LINKEXT.CFG`, `LINKEXT.EXE` em Configurações): extensão → programa.
- Atalhos `.LNK` no desktop, **Nova pasta**, **Renomear** e **Excluir** no Explorer; pasta do desktop abre no Explorer.
- Botão de **maximizar** (e duplo clique no título), redimensionar por qualquer canto, janela pode sair parcialmente da tela.
- Títulos e nomes de ícones em **TrueType** (Inter de `\SODOS\FONTS`), sem faixa atrás do nome.
- **Área de transferência** única (DOS, Command, Bloco de notas, programas): `Ctrl+C`/`Ctrl+V`, duplo clique seleciona palavra.
- Programas de tela de texto (TOP, EDIT) funcionam dentro da janela Command.

**Shell e programas**
- `Ctrl+F1`..`Ctrl+F12` (telas), `Ctrl+Backspace`, `Ctrl+C` cancela comandos internos (`dir /s`, `type`, `find`...); `find`, `grep`, `tail`; o Command mostra a saída em rajada.
- `smp run`/`smp win`, aba **CPU** e **Video** no `TOP`.
- Vídeo: `AMDGOP.DLL` (Radeon do notebook) com cursor pela placa; `LLAMA.EXE` com AVX2/FMA escolhidos em tempo de execução.

## Requisitos

O `Makefile` fica em `src13/` e usa sintaxe de shell Unix (`bash`). No Windows, rode a partir do WSL (`src13/run.bat` chama `wsl make run`).

| Ferramenta | Para quê |
|---|---|
| `gcc`, `ld`, `nasm`, `make` | compilar kernel, apps de 32 bits e ferramentas |
| `qemu-system-x86_64` | executar (com `-vga std` e `-device usb-tablet`) |
| `mtools` (`mcopy`, `mdir`, `mmd`) | copiar arquivos para `disk.img` |
| `dosfstools` (`mkfs.fat`) e `util-linux` (`sfdisk`) | `make format-disk` |
| `genisoimage` ou `mkisofs` | `make iso` |
| `grub-mkrescue`, `xorriso` | `make iso-grub` (caminho Multiboot) |
| `gcc` no host | `mkthumb`, usado pelo `make disk-files` |

## Como compilar e executar

Na raiz do repositório, entre em `src13` (onde está o `Makefile`):

```bash
cd src13
make          # gera os.img
make run      # QEMU com os.img, disk.img e disk2.img
```

`make run` abre três discos IDE e encaminha a porta 8797 do host para o guest:

```text
qemu-system-x86_64 -accel kvm|tcg -cpu host|max -m 8192 -smp 4 -usb -device usb-tablet
  -vga std -netdev user,id=n0,hostfwd=tcp::8797-:8797 -device virtio-net-pci,netdev=n0
  -drive format=raw,file=os.img,if=ide,index=0
  -drive format=raw,file=disk.img,if=ide,index=1
  -drive format=raw,file=disk2.img,if=ide,index=2 -boot order=c
```

O KVM e o `-cpu host` são usados quando existem. `MEM=` muda a memória (padrão 8192 MB), `NIC=ne2k_pci` volta à placa NE2000 e `SMP=1` usa uma CPU só.

O tablet USB entrega a posição absoluta do ponteiro, usada pelo desktop. Num PC de verdade sem porta PS/2 de mouse (notebooks atuais), um mouse USB funciona pelo driver xHCI (`kernel/xhci.c`), numa porta do PC ou atrás de um hub USB 2; para testar no QEMU, acrescente `-device qemu-xhci -device usb-mouse`. Um pendrive vira `U:` ([Pendrive USB](#pendrive-usb-u)). Todos os alvos da tabela de `make` abaixo rodam em `src13/`.

### Alvos do `make`

| Alvo | Efeito |
|---|---|
| `make` / `make all` | Gera `os.img` (boot + kernel + `app.bin`) |
| `make run` | QEMU com os três discos e a porta 8797 encaminhada |
| `make run-fs` | Igual ao `run`, mas inicia em fullscreen com `zoom-to-fit=off` (evita o QEMU GTK esticar depois do `win`) |
| `make vbox` | Recompila o `os.img`, atualiza a VM `SODOS` no VirtualBox (`os.vdi`) e inicia a VM |
| `make vbox-update` | Igual ao `vbox`, mas não inicia a VM |
| `make vbox VBOX_DISKS=1` | Também recria `disk.vdi`/`disk2.vdi` a partir de `disk.img`/`disk2.img` (perde alterações feitas dentro da VM) |
| `make run-log` | Igual ao `run`, COM1 em `qemu_serial.log` e trace do QEMU em `qemu.log` |
| `make run-log-stdio` | COM1 no terminal **e** em `qemu_serial.log` (via `tee`) |
| `make run-console` | QEMU em curses |
| `make run-gdb` | QEMU parado em `:1234` (`-s -S`) |
| `make run-format` | Abre o QEMU e imprime os comandos de `fdisk`/`format`/`mount` |
| `make debug` | Recompila o kernel com `-O0 -g` (alvo antigo; liga só parte do kernel) |
| `make iso` | `so.iso` El Torito a partir de `os.img` |
| `make iso-grub` | ISO Multiboot2 (`so-grub.iso`) — o GRUB carrega o kernel atual |
| `make grub` | Recompila o kernel Multiboot2 e o copia para a entrada SODOS do GRUB desta máquina (`/boot/sodos`, via `sudo`); cria a entrada com `tools/grub-entry.sh` se ela não existir |
| `make install-usb` | Grava `os.img` num dispositivo com `dd` (**sobrescreve o dispositivo**) |
| `make format-disk` | Formata `disk.img` como FAT16 no Linux |
| `make disk-files` | Roda `install/install.sh` com as listas de `install/componentes`: compilador, libc, programas, fontes e `content/` vão para `D:`; também põe `README.MD` e `README.PT-BR.MD` em `\SODOS` do `D:` e do pendrive (rótulo `SODOS`, `U:`) quando ele está conectado (`tools/usb-docs.sh`, monta com `udisksctl`) |
| `make instalar` / `make install-gerados` | Instala só as listas de `install/` (aceitam `C=`, `DISK=`, `N=1`) |
| `make run2` | QEMU com a partição SODOSHD do PC como `D:` em FAT32 (`tools/run2.sh`) |
| `make run-virtio` | QEMU com `-device virtio-vga` e o `VIRTGPU.DLL` |
| `make grow-disk` | Aumenta um `disk.img` antigo para 3 GB |
| `make real-setup` / `real` / `send` / `sendpc` | Prepara e atualiza a partição SODOSHD do SSD do PC real |
| `make winboot*` | Entrada SODOS no Windows Boot Manager (`winboot`, `winboot-efi`, `winboot-install`, `winboot-update`, `winboot-next`, `winboot-remove`, `winboot-status`) |
| `make firefox*` | Build e testes do port do Firefox (veja `src13/firefox/README.md`) |
| `make clean` | Apaga objetos, `os.img` e `executables.c` |
| `make clean-all` | `clean` + `disk.img`, `disk2.img` e as ISOs |

`disk.img` (3 GB, FAT16 com clusters de 64 KB) e `disk2.img` (100 MB) são criados automaticamente na primeira execução.

Se o QEMU GTK mantiver o zoom antigo do fullscreen quando o guest passa do modo texto para o `win` em 1920×1080, use `make run-fs` (fullscreen 1:1) ou pressione `Ctrl+Alt+0` depois do `win` para restaurar a escala; `Ctrl+Alt+F` continua alternando o fullscreen.

### VirtualBox

No Windows/WSL, `make vbox` compila as imagens, cria/atualiza a VM `SODOS` (BIOS, 256 MB, VBoxSVGA, 1920×1080) e inicia. `make vbox-update` atualiza sem iniciar. O script preserva os VDI de `D:` e `disk2`; `VBOX_DISKS=1` recria esses VDI a partir das imagens do projeto e descarta alterações feitas dentro da VM. Se a VM estiver rodando, ela é desligada antes da atualização dos discos.

### Layout de `os.img`

| Setor | Conteúdo |
|---|---|
| 0 | `boot.bin` (stage 1 de 512 bytes: carga do stage 2 por LBA/CHS) |
| 1 … N | `stage2.bin` (E820, validação de memória, carga do kernel/app, BootInfo) |
| N+1 … | `kernel.bin`, carregado em `0x01000000` (16 MiB) |
| depois do kernel | `app.bin` (aplicativo legado de 32 bits; o kernel de 64 bits não o executa) |
| depois do `app.bin` | `sodos.pak` (vai para `Z:\SODOS` no boot) |

O kernel é linkado em `0x01000000`; o `stage2` confere o mapa E820 antes de carregá-lo e informa qual faixa falhou. `tools/validate_layout.sh` aborta o build em erros de tamanho/endereço/sobreposição (o kernel pode ter até `0x0E000000` bytes). O contrato completo do BootInfo está em [BOOT.md](src13/BOOT.md).

### Depurar com GDB

```bash
cd src13
make run-gdb
# noutro terminal
gdb -ex "target remote :1234" -ex "symbol-file kernel.elf" -ex "break kmain" -ex "c"
```

### ISO e VirtualBox

`make iso` gera `so.iso` com o `os.img` como imagem de boot El Torito. `make iso-grub` gera uma ISO cujo GRUB carrega `kernel_multiboot.elf` por Multiboot2 (o mesmo kernel de `kernel.elf`). Instruções de VM em [TESTAR_ISO.md](src13/TESTAR_ISO.md) e [VIRTUALBOX_SETUP.md](src13/VIRTUALBOX_SETUP.md).

## Como o sistema sobe

1. A BIOS carrega o setor 0 em `0x7C00`. O stage 1 (`boot.asm`) lê o stage 2 (`stage2.asm`) para `0x7E00` por `INT 13h` (LBA com queda para CHS), passa a unidade e o LBA do kernel em `0x4FF0` e salta para o stage 2.
2. O stage 2 habilita A20, coleta o mapa E820 em `0x5200`, valida as faixas do kernel/app contra RAM utilizável, carrega o kernel em `0x01000000` por um bounce buffer baixo + cópia em modo protegido, preenche o `BootInfo` em `0x5000` e chama `kernel_entry` com `EBX = BootInfo*`.
3. `kernel_entry.asm` confere long mode, monta as tabelas de página (identidade de 4 GB em páginas de 2 MB, mais o LFB onde ele estiver), ativa PAE + paging e chama `kmain(BootInfo*)`. Sem long mode escreve `N` na serial e para; BootInfo inválido escreve `B`.
4. `kmain` (`kernel/kernel.c`):
   1. valida o BootInfo e zera o BSS; guarda o `SODOS.PAK` que veio pelo Multiboot (`bootpak_early`);
   2. sobe a serial (COM1), o console de vídeo e a memória (`kmalloc`, `umalloc` abaixo de 4 GB e `hmalloc` acima);
   3. remapeia e mascara o PIC, monta a IDT, inicia o escalonador (BKL, GS por CPU) e liga as interrupções;
   4. teclado e mouse PS/2, fonte 8×16 da BIOS, modo texto e a versão na tela;
   5. a rede (que põe o PIT em 1000 Hz); no UEFI, o teclado USB;
   6. as outras CPUs (`smp_init`), o HTTP da porta 8797 e os comandos;
   7. as unidades: `D:` se houver FAT, o ramdisk `Z:` com o `SODOS.PAK`, de novo o automount (FAT32 pelo DLL) e o NVMe;
   8. `KEYB.CFG`, o `AUTOEXEC.BAT` de `D:` (ou `U:`) e o `HTTPD.EXE`, se existir;
   9. grava `\LOG\BOOT.LOG` e `\LOG\SERIAL.LOG`, liga a thread de temperatura, as telas de texto e abre o shell.

O **IRQ0 (PIT, 1000 Hz)** conta o tempo e preempta programas de janela; **IRQ1/IRQ12** enchem as filas de teclado e mouse PS/2. O xHCI acorda a RIT por MSI. Rede e discos continuam em *polling*. A IDT captura exceções e IRQs; as demais IRQs seguem mascaradas.

### Mapa de memória

| Endereço | Uso |
|---|---|
| `0x4FF0` | Parâmetros stage 1 → stage 2 (`boot_drive`, `kernel_lba`) |
| `0x5000` | `BootInfo` v1 (128 bytes) |
| `0x5200`–`0x57FF` | Mapa E820 (até 64 entradas) |
| `0x7C00` / `0x7E00` | Stage 1 / stage 2 |
| `0x58000`–`0x5FFFF` | Slot do `asm`/`run`, de programas de janela em assembly e do `app.bin` legado |
| `0x7C000` | Porta **NET1** para assembly (TCP) |
| `0x7E000` | Buffer de setor do FAT (*bounce*) |
| `0x80000`–`0x806FF` | Buffers de MBR/`fdisk` |
| `0x80800` | Buffer de formatação FAT (símbolo absoluto, fora do `kernel.bin`) |
| `0x9FC00` | Pilha inicial do kernel |
| `0xB8000` | Texto VGA 80×25 |
| `0x100000`–`0x9FFFFF` | Tela em RAM (back buffer do modo gráfico) |
| `0xA00000`–`0xA59000` | Boot sector, FAT, raiz e diretório aberto |
| `0xA80000`–`0xC7FFFF` | Heap do kernel (2 MB) |
| `0x01000000` | Kernel (código, dados, BSS) |
| depois do kernel | Heap de programas (`umalloc`): a maior região E820 abaixo de 4 GB |
| acima de 4 GB | `hmalloc`: ramdisk `Z:` e programas de 64 bits |
| a partir de 1 TB | Memória virtual dos EXEs do Windows (`vmem.c`) |

### Escalonamento

A CPU 0 roda o "mundo": shell, desktop, drivers e as tarefas do WIN (até 4096 tarefas, cada uma com a sua pilha de 48 KB). O mundo nunca é preemptado (empresta a CPU no máximo 10 ms), mas um programa de janela que fica mais de **10 ms** sem devolver a CPU é tirado dela pelo IRQ0 (com o estado SSE/AVX salvo) e o desktop continua respondendo; uma tarefa recém-acordada toma a vez depois de 2 ms.

As outras CPUs são acordadas pelo MADT do ACPI (INIT-SIPI pelo trampolim `kernel/ap_tramp.asm`) e têm fila própria, tarefa ociosa com `hlt` e timer do APIC local a cada 4 ms. Threads de programa (`k_thread_create/join/detach/exit`, `k_futex_wait/wake`) rodam em qualquer CPU com fatia de 8 ms (que cresce com a prioridade). Todo `k_*` passa por uma trava global do kernel (BKL), então o kernel em si roda numa CPU por vez. IPIs fazem reescalonamento, *shootdown* de TLB e param as outras CPUs numa exceção fatal. O `make run` usa `-smp 4` (`SMP=1` desliga). `smp` lista as CPUs; `smp run <cpu> <comando>` e `smp win <cpu>` mudam o mundo de CPU, `smp prof on|off|save` mede onde cada CPU passa o tempo; a aba **CPU** do `top` mostra o uso de cada uma. A RIT (mouse e teclado) fica presa à última CPU. O `TASKMGR.EXE` manda processos para uma CPU, muda a prioridade e reserva CPUs. Teste: `SMPT.EXE`.

As telas de texto (`Ctrl+F1`..`Ctrl+F12`) são tarefas cooperativas: uma tela ao fundo anda quando a visível espera tecla. É assim que roda o serviço `DISKSYNC`.

## Discos e FAT

| Unidade | O que é |
|---|---|
| `C:` | Disco RAM: 7 arquivos embutidos + até 16 arquivos criados (começam com 1 KB, crescem até 32 KB). Some ao desligar |
| `D:` | ATA 1 = `disk.img` (3 GB). Montado sozinho no boot se a partição 0 for FAT16 (tipos `0x04`, `0x06`, `0x0E`) ou FAT32 (`0x0B`, `0x0C`, pelo DLL). No PC real, sem ATA 1, é a partição SODOSHD do SSD NVMe (com ATA 1 ela vira `N:`) |
| `U:` | Pendrive USB (xHCI), FAT12/FAT16, FAT32 (pelo `FAT32.DLL`) ou NTFS (pelo `NTFS.DLL`, só leitura). Montado na primeira vez que `U:` é usado; `mount pendrive G:` troca a letra e `SET PENDRIVE=0` desliga; veja [Pendrive USB](#pendrive-usb-u) |
| `Z:` | Ramdisk FAT16 de 1023 MB (memória acima de 4 GB), formatado a cada boot com `TEMP` e `USER\DEFAULT`. Recebe o `SODOS.PAK` (`Z:\SODOS`), o perfil do Firefox, o cache do navegador e `Z:\SAVE` (prints) |
| outras letras | Criadas com `mount` a partir de qualquer ATA/partição (ou como disco RAM), ou de outro SSD NVMe com `mount nvme` (só leitura) |

Várias unidades FAT podem ficar montadas ao mesmo tempo (`D:`, `E:`, `U:`...). O kernel guarda uma FAT na memória e a relê do disco quando um comando passa para outra unidade. `C:` é sempre RAM.

`disk2.img` (ATA 2, 100 MB) não é montado sozinho.

### Sistema de arquivos

- FAT12 e FAT16 para leitura; escrita, `md` e `rd` em FAT16 (no kernel) e em FAT32 (pelo DLL).
- **FAT32** pelo `FAT32.DLL` (`src13/drivers/fat32`), carregado só quando aparece uma unidade FAT32. Ele é procurado em `%FAT32DLL%`, depois em `\SODOS\DRV` de `Z:` (vem no `SODOS.PAK`), `D:` e das outras letras montadas, e por fim em `U:`. Lê, cria e apaga pastas (`md`, `rd`), grava arquivos inteiros (`copy`, `k_fsave`) ou no meio (`write_at`), apaga (`del`) e renomeia/move sem copiar (`k_frename`, o `rename()` da libc).
- **NTFS** só leitura pelo `NTFS.DLL` (`src13/drivers/ntfs`). Sem exFAT.
- **Nomes longos (VFAT LFN)** em FAT16 e FAT32, até 255 caracteres. A interface antiga (`k_dir`) entrega até 31 caracteres ou o apelido 8.3 (`NOME~1.EXT`); `k_dir_long` entrega o nome inteiro.
- Caminhos de até 260 caracteres e 32 níveis, com `.` e `..`.
- Partições primárias MBR (4 entradas) em ATA e USB; sem partições estendidas ou lógicas. O NVMe lê a GPT.
- Escrita: a FAT e a raiz ficam em RAM e são gravadas no disco a cada alteração (só os setores da FAT que mudaram, em todas as cópias), sem cache adiado.

| Limite | Valor |
|---|---|
| Raiz do FAT | até 64 KB; o `format` cria 512 entradas |
| Diretório aberto | 2 MB (65536 entradas) |
| Caminho | 260 caracteres, 32 níveis (`dir /s` desce 8) |
| `copy` | sem limite de tamanho: copia em pedaços de 4 MB (FAT16 e `Z:` montam o arquivo inteiro na memória) |
| `edit` | sem limite fixo (o buffer cresce) |
| Pipe e redirecionamento | 256 KB de saída |
| `asm` | fonte de 16 KB, código de 32 KB, 64 rótulos |
| Clusters | vindos do BPB; `format` começa em 512 B, 2 KB ou 8 KB conforme o tamanho e dobra até 32 KB até caber em FAT16 |

`make format-disk` cria MBR + partição tipo `0x06` + FAT16 com rótulo `MYDISK` (clusters de 8 KB). Ele precisa de `sfdisk` e `mkfs.fat`; o `disk-files` formata sozinho se o disco ainda não tiver FAT.

### Comandos de disco

Formas de montar:

```text
mount                 status das unidades
mount D:              disco RAM em D: (apaga o FAT dessa letra)
mount 1 D:            ATA 1 inteiro em D:
mount 1 D: 0          partição 0 do ATA 1 em D:
mount 2 E: 0          partição 0 do ATA 2 (disk2.img) em E:
mount 0               atalho: partição 0 do ATA 1 em D:
mount pendrive G:     o pendrive em G: em vez de U:
mount nvme D P L:     partição P do SSD NVMe D em L: (NTFS ou FAT32, só leitura)
```

Criar do zero dentro do sistema:

```text
fdisk create 0 1 204799 6 1
format 0 MYDISK
mount 0
dir
```

> O tipo da partição é lido em hexadecimal **sem** prefixo `0x`: use `6` ou `06`. `0x06` é interpretado como `0` e o comando recusa o tipo. O `make run-format` imprime o exemplo com `0x06`; troque por `6`. O `format` sempre usa o ATA 1 e só aceita partições tipo `0x04`/`0x06`. Depois de `format`, monte de novo.

Preparar o disco no host (com `sfdisk`, `mkfs.fat` e `mtools`):

```bash
cd src13
make format-disk          # MBR + partição tipo 0x06 + FAT16, rótulo MYDISK
make -C c_compiler all    # cc, link, libc e os .EXE
make disk-files           # copia tudo para D:
make run
```

O `disk-files` exige o QEMU **fechado**: o sistema regrava a FAT ao desligar e apagaria o que o `mcopy` gravou. Para copiar um arquivo avulso:

```bash
mcopy -o -i src13/disk.img@@512 MEUAPP.C ::/MEUAPP.C
```

### Pendrive USB (`U:`)

Um pendrive no controlador xHCI vira `U:` na primeira vez que `U:` é usado (`dir U:`, `U:`, `copy U:\HELLO.EXE D:`), numa porta do PC ou atrás de um hub USB 2 (muitos notebooks têm um soldado na placa). Tirar, recolocar ou trocar o pendrive é percebido no acesso seguinte.

- `U:` é a primeira partição FAT do MBR, ou o pendrive inteiro quando o setor 0 já é um boot sector FAT. FAT32, o formato de fábrica da maioria dos pendrives, funciona pelo `FAT32.DLL` (leitura, `md`, gravação e exclusão de arquivos).
- Programas rodam direto de `U:`. As DLLs são procuradas na pasta atual e na raiz da unidade do programa, depois em `D:` e `C:`: num PC sem disco ATA, deixe-as em `U:\`.
- `usb` lista os controladores e dispositivos (hub, mouse, pendrive, com o caminho da porta como o Linux mostra, ex.: `4.1`) e procura o pendrive; `mount U:` monta de novo.
- A leitura vem em blocos de 16 KB (`READ(10)`); a escrita vai setor a setor, e só os setores da FAT que mudaram são gravados.

Preparar um pendrive no Linux: uma partição FAT16 de pouco menos de 2 GB (clusters de 32 KB). Isso **apaga** a tabela de partições do pendrive:

```bash
lsblk                                                     # ache o pendrive, ex.: /dev/sdX
echo 'start=2048, size=4096000, type=6' | sudo sfdisk /dev/sdX
sudo mkfs.fat -F 16 -s 64 -n SODOS /dev/sdX1
```

No QEMU (`usb.img` com o mesmo layout, feito com `sfdisk`, `mkfs.fat --offset 2048` e `mcopy -i usb.img@@1M`):

```bash
qemu-system-x86_64 ... -device qemu-xhci,id=xhci \
  -drive if=none,id=stick,format=raw,file=usb.img -device usb-storage,bus=xhci.0,drive=stick
```

Atrás de um hub: `-device usb-hub,bus=xhci.0,port=1` e `port=1.1` no `usb-storage`.

### Caminhos

`[X:][\][pasta\...]nome`, com `\` ou `/`, maiúsculas ou minúsculas. Um `X:` sozinho troca a unidade corrente. O prompt mostra o diretório atual (`D:\USER\DEFAULT> `).

## Shell

O laço principal lê uma linha e chama `shell_exec_line`. Se o primeiro token for um comando interno, ele roda; senão o kernel procura um `.EXE` (ou `.BAT`/`.CMD`, que rodam pelo `BAT.EXE`) — nome exato ou com a extensão, na unidade corrente, depois em `D:` e `C:`, em cada pasta do `PATH`, em `PATHSODOS` e em `PATHSODOS\BIN` — e chama `mod_exec`.

### Edição de linha

| Tecla | Efeito |
|---|---|
| `Tab` | Completa o último token (comandos, executáveis embutidos e arquivos da unidade) |
| `↑` / `PgUp` | Histórico para trás (32 linhas) |
| `↓` / `PgDn` | Histórico para frente; além do fim, limpa a linha |
| `←` / `→` | Move o cursor |
| `Home` / `End` | Início / fim da linha |
| `Backspace` / `Del` | Apaga antes / sob o cursor |
| `Esc` | Limpa a linha inteira |
| `Shift` + setas / `Home` / `End` | Marca texto; `Del`/`Backspace` apagam a marcação e uma letra a substitui |
| `Ctrl+C` / `Ctrl+X` / `Ctrl+V` / `Ctrl+A` | Copia, recorta, cola e marca tudo, pela área de transferência do sistema (a mesma do Command e do Bloco de notas) |
| `Enter` | Executa |

`Ctrl+C` também cancela um comando interno em andamento (`dir /s`, `type`, `find`...). As combinações do SO são `Ctrl+F1`..`Ctrl+F12` (telas; `Ctrl+F7` é o WIN), `Ctrl+Backspace` (fecha o WIN e libera a memória gráfica) e `Ctrl+Alt+Del` (fora da tela 1 leva ao `Ctrl+F1`, na tela 1 reinicia; se o sistema estava parado grava antes o `\LOG\HANG.LOG`, veja abaixo), no shell e no desktop. A linha tem no máximo 255 caracteres; o tokenizador separa por espaços, respeita aspas e aceita até 31 argumentos (um `.BAT` repassa até 16). Há pipe (`a | b`), redirecionamento (`>`, `>>`, `> nul`, para qualquer unidade, até 256 KB) e curingas `*`/`?` em `dir`, `del`, `type`, `find` e `tail`.

### Comandos internos

| Comando | Função |
|---|---|
| `help` | Lista os nomes dos comandos |
| `echo palavras...` | Imprime o resto da linha; `echo texto > ARQ` grava o arquivo em qualquer unidade e `>>` acrescenta |
| `ls` | Arquivos do disco RAM e embutidos (não é o disco FAT) |
| `dir [caminho][padrão] [/s] [/w] [/d]` | Lista a pasta: nome, tamanho (`1.234.567`) ou `<DIR>`, data e hora, totais e bytes livres. `*` e `?` no último nome (`dir *.exe`, `dir ???.txt`, `dir sub\*.asm`); `/s` inclui as subpastas, `/w` lista larga em 5 colunas (`[PASTA]`), `/d` só as pastas, `/a:d` e `/a-d` filtram pastas e arquivos, `/o:nsedg` ordena (`-` inverte; `/o` sozinho = `/ogn`), `/b` só os nomes e `/p` para a cada tela. As opções se combinam (`dir /d /w`, `dir /s *.txt`) |
| `cd [caminho]` | Entra numa pasta; sem argumento mostra o diretório atual |
| `md pasta` | Cria pasta, com as do meio (FAT16 e FAT32) |
| `rd pasta` | Remove pasta vazia (FAT16 e FAT32) |
| `move origem destino [/Y]` / `mv` | No mesmo disco renomeia ou move arquivo ou pasta sem copiar os dados; entre unidades chama `XCOPY /M`. `/Y` (ou `SET COPYCMD=/Y`) sobrescreve sem perguntar |
| `del arquivo` / `erase arquivo` | Apaga um arquivo (FAT16, FAT32, ou `D:` na RAM). `*` e `?` apagam todos que casam (`del *.tmp`, `del u:\temp\*.log`); `del *.*` pergunta antes |
| `type arquivo` / `cat arquivo` | Mostra o arquivo inteiro, de qualquer unidade. Texto UTF-8 (feito no Linux) aparece com acentos. Vários arquivos e `*`/`?` (`type a.txt *.bat`): cada um vem depois do nome, como o `TYPE` do cmd |
| `find [/V] [/C] [/N] [/I] "texto" [arquivo ...]` | `FIND` do MS-DOS: linhas com (ou, com `/V`, sem) o texto; `/C` conta, `/N` numera, `/I` ignora maiúsculas. Arquivos aceitam `*`/`?`; sem arquivo lê o pipe (`dir \| find "EXE"`). `find /c /v "" x.txt` conta as linhas. Código de saída 0 achou, 1 não achou, 2 erro |
| `grep ...` | O mesmo que `find`; também aceita `-v -c -n -i` |
| `tail [/n] [arquivo ...]` | Últimas `n` linhas (10 sem nada), como o `TAIL` do Resource Kit; também `-n`, `/N n`, `/N:n`. Sem arquivo lê o pipe (`dir \| tail /5`) |
| `more arquivo` | Mostra uma tela por vez: `Espaço` próxima tela, `Enter` próxima linha, `q`/`Esc`/`Ctrl+C` sai |
| `cmd \| more` | Pipe: a saída do comando da esquerda vai para o da direita (`type x.txt \| more`, `dir /s \| more`, `help \| more`). Um `\|` por linha; um `.EXE` à direita lê o pipe como entrada |
| `keyb [br\|us]` | Layout do teclado: `br` ABNT2 (padrão: `ç`, acentos ´, crase, ~, ^ e ¨, AltGr) ou `us`. Fica em `KEYB.CFG` no `D:` (ou `U:`) e vale no boot |
| `copy origem destino` | Copia entre unidades, de qualquer tamanho; `copy c:hello.asm d:`, `copy U:\HELLO.EXE D:`. `copy a+b[+c] destino` junta arquivos (até 16) e `copy a+b` acrescenta `b` ao fim de `a` |
| `clear` / `cls` | Limpa a tela |
| `history` | Histórico numerado (só da sessão) |
| `pause` | Espera uma tecla |
| `edit [arquivo]` | Editor de tela cheia; `Ctrl+W` grava, `Esc` sai sem gravar |
| `load nome` | Carrega um binário embutido antigo: `hello`, `testapp`, `editor`. São i386 e não executam no kernel de 64 bits |
| `asm arquivo.asm` | Monta um subconjunto de long mode em `0x58000` e grava `NOME.BIN` ao lado |
| `run` | Executa o código montado por `asm` nesta sessão |
| `mount` | Monta RAM, FAT ou o pendrive (`mount U:`), ou lista as unidades |
| `fdisk list [drive]` / `fdisk create ...` | Lista e cria partições |
| `format partição rótulo` | Formata FAT16 (sempre ATA 1) |
| `disks` | Lista os discos ATA 0–3 e o pendrive USB |
| `usb` | Controladores xHCI e dispositivos USB (hub, mouse, pendrive); procura o pendrive |
| `df` | Espaço total/usado/livre do FAT montado |
| `free` | Heaps do kernel e de usuário |
| `dstat` / `ata` | Último acesso ATA (drive, LBA, status, error) |
| `visual` | Demonstração gráfica 320×200 (ou VBE); `Esc` volta |
| `mouse` | Teste do mouse, PS/2 ou USB/xHCI (posição, botões, pacote cru); `Esc` sai |
| `mouse X Y [click\|direito\|duplo\|meio\|desce\|sobe]` | Move o ponteiro do WIN e clica (`mouse pos` mostra a posição) |
| `command [programa args]` | Abre um Command no WIN e roda a linha nele (com `\|`, `>` e `<`) |
| `prtsc [/T] [arquivo.png]` | Print da tela à vista em `Z:\SAVE\SCREENSHOT`, com cópia em `D:\TEMP` (`SET PRTSCRCOPY`); `/T` captura a tela de texto |
| `janelas` | Janelas do WIN: título, x, y, largura e altura; `*` marca o foco |
| `tecla texto{TECLA}` | Digita na janela com foco: `{ENTER} {TAB} {ESC} {BS} {DEL} {INS} {HOME} {END} {PGUP} {PGDN} {CIMA} {BAIXO} {ESQ} {DIR} {F1}..{F12} {ESPACO} {PRTSC} {WIN}`, combinações (`{CTRL+C}`), repetição (`{TAB 3}`) e literais (`{>} {\|} {<} {{} {}}`) |
| `kill <pid>\|<nome>` / `kill wine [/t]` / `kill win [/t]` | Encerra um programa e os que ele chamou (ou todos com o nome); `wine` encerra os EXEs do Windows e relê o `WINE.DLL`; `win` desmonta um WIN preso |
| `killall` | Encerra o que foi aberto depois do boot (ficam o AUTOEXEC, os serviços e o que o WIN abriu sozinho) |
| `limpa [/t]` | Reinício leve: fecha programas, WIN e serviços, volta as variáveis do boot e roda de novo o `AUTOEXEC.BAT`; `/t` só mostra |
| `audio` / `audio teste [hz] [ms]` / `audio vol [0..100]` | Som (com `SET AUDIO=1`): estado, tom de teste e volume |
| `mic` / `mic /L` / `mic teste [s]` / `mic vol [0..100]` | Microfone (com `SET MIC=1`): estado, lista, gravação de teste e volume |
| `webcam [arq] [/L] [/C:n] [/SHOW] [/W:larg\|/R:LxA] [/S:quadros]` | Foto da webcam UVC em JPG ou BMP (padrão `D:\TEMP\WEBCAM.JPG`); `/L` lista, `/SHOW` abre ao vivo no WIN |
| `rit` | Estado da thread RIT e histograma de latência |
| `ver` | Versão e build |
| `relogio [tsc\|irq0\|teste ms]` | Mostra e escolhe a fonte do relógio do kernel |
| `reboot` | Grava o registro da parada e reinicia |
| `win` / `win.exe` | Entra no desktop gráfico; `Esc` ou `Ctrl+Backspace` voltam ao texto |
| `ping host [-n nº] [-l bytes]` | ICMP; ex.: `ping 10.0.2.2`, `ping example.com -n 2` |
| `net [status]` / `net dhcp [renew]` / `net wifi ...` | Placa e endereço; DHCP; WiFi (ver [WiFi](#wifi-rtl8852be)) |
| `api [status]` / `api start` / `api stop` / `api restart` | Serviço HTTP da API: mostra On/Off, endereço e porta; sobe quando a rede ficou pronta depois do boot; para e reinicia (ver [Servidor HTTP](#servidor-http)) |
| `set [NOME=valor]` | Variáveis de ambiente do sistema (as mesmas do `AUTOEXEC.BAT` e de `k_getenv`). Sem argumento lista; `set NOME=` apaga. Algumas ligam recursos: `DISKSYNC`, `LINKEXT`, `FAT32DLL`, `PATHSODOS` |
| `smp` / `smp run <cpu> <cmd>` / `smp win <cpu>` | Lista as CPUs; roda um comando ou o WIN noutra CPU; também `smp wine`, `smp prof on\|off\|save` e `smp travar laco\|cli\|bkl [s]` |
| `dlls` | Módulos SOX carregados |
| `shutdown` | Desliga a máquina |

Aliases: `clear`/`cls`, `dstat`/`ata`, `win`/`win.exe`, `del`/`erase`, `type`/`cat`, `find`/`grep`, `move`/`mv`. `pendrive ...` não é interno: chama o `PENDRIVE.EXE` (`pendrive scan`, `pendrive mount G:`).

### Exemplos

```text
D:
dir
cd USER\DEFAULT\DESKTOP
dir
COPY C:\HELLO.ASM D:
```

```text
CC HELLO.C
HELLO um dois
```

## Desktop (`win`)

`win` entra no ambiente gráfico; `Esc` (só quando nenhuma janela tem o foco; com o foco num programa, o `Esc` vai para ele) ou `Ctrl+Backspace` voltam ao prompt de texto (salvando o Bloco de notas se houver alterações). O `Ctrl+Backspace` também devolve a memória do ambiente gráfico: janelas, papel de parede, tabelas do desktop, tarefas e a pilha do WIN.

As telas do SO são do kernel: `Ctrl+F1`..`Ctrl+F12` trocam de tela mesmo com um programa, o editor, o `visual` ou uma janela crua (emulador) em primeiro plano; nenhum programa recebe essas teclas. `Ctrl+F7` é o WIN; as outras dez são telas de texto (1..6 e 8..12).

### Tela

- Bochs VBE 32 bpp: `1920x1080`, `1600x1200`, `1280x1024`, `1024x768`, `800x600`, `640x480`. No UEFI a lista vem dos modos GOP da placa (até 12). O padrão é o maior modo que couber na memória de vídeo; sem VBE, cai para VGA 13h `320x200`.
- A interface foi desenhada em 1024×768 e é escalada; em telas altas a fonte e o cursor usam escala 2.
- O cursor é uma seta de 11×17 pixels (`cur_row` em `video/visual.c`), com contorno preto e miolo branco; a ponta, no canto de cima à esquerda, é o ponto do clique. O rabinho da seta é torto de propósito: desce na diagonal, diferente da seta do Windows. Não é defeito, e não deve ser "consertado".
- Para trocar: menu Iniciar → **Configurações** → **Tela**, ou a janela **Configurações de tela**. A troca reinicia o desktop e fecha as janelas abertas. **Padrão** volta ao modo automático.

### Driver de placa de vídeo (em construção)

O desenho por CPU continua sendo o padrão. Um driver de placa (o primeiro será o **virtio-gpu** do QEMU) vem como `.DLL` separado em `D:\SODOS\DRV\`, carregado só quando a placa existe, inicializa e passa num quadro de teste. Sem driver ativo, o sistema não gasta memória nem processamento a mais: o kernel ganha só um ponteiro (8 bytes), testado uma vez por quadro e uma vez na troca de modo. Qualquer erro do driver o desativa e devolve a tela ao caminho por CPU. `gpu=0` no `VIDEO.CFG` desliga a tentativa. O carregador (`video/gpu.c`) e o driver `VIRTGPU.DLL` já funcionam: `make run-virtio` sobe o QEMU com `-device virtio-vga` e o quadro sai pela placa. No notebook (Radeon Barcelo), o `U:\SODOS.CFG` diz qual placa usa qual driver (`AMDGOP.DLL`) e, com `telas=estendida` no `[video]`, liga o segundo monitor; o resultado fica em `\LOG\GPU.LOG` da mesma unidade (`U:\LOG\GPU.LOG`). A aba **Video** do `TOP` mostra a placa, a VRAM e o que o vídeo ocupa. O contrato, a interface e as etapas estão em [`src13/docs/GPU.md`](src13/docs/GPU.md).

### Barra e menu

A barra tem:

- o botão **S** (ou o rótulo do tema), que abre o menu Iniciar;
- um botão por programa aberto (até 16), com as janelas do mesmo programa juntas e um tracinho no que está aberto. Clicar no programa da frente minimiza; o botão direito fixa ou desafixa o programa na barra (`D:\SODOS\BARRA.CFG`);
- à direita, a bandeja (`SET BANDEJA=1`, para os ícones dos programas do WINE), a data, a hora e o botão **mostrar desktop**, que ganha um ponto vermelho durante a gravação de tela;
- com dois monitores, o relógio aparece no fim de cada tela.

A tecla **Win** (ou `Ctrl+Esc`) abre o `WINMENU.EXE`, um menu com busca de programas. O menu Iniciar tem 7 itens:

| Item | O que abre |
|---|---|
| Bloco de notas | `NOTEPAD.EXE` (veja **Bloco de notas** abaixo); sem ele no disco, o editor embutido do WIN |
| Gerenciador | Janela com a versão do kernel (build, data, commit) e as CPUs. O gerenciador de processos é o `TASKMGR.EXE`, que não está no menu |
| Explorer | `EXPLORER.EXE` (veja **Explorer** abaixo); sem ele no disco, o `explorer.asm` embutido |
| Configurações | Submenu **Tela**, **Fontes** (prévia das fontes VGA e 8×8), **Fontes avançadas**, **Design** (`VIDEOCFG.EXE`: papel de parede de `D:\SODOS\WALLS`, cor de fundo, modo retro ou avançado), **Menu** (`MENUCFG.EXE`: posição do botão S, painel de IA `AIPANEL.EXE`, menu translúcido), **Abrir com** (`LINKEXT.EXE`) e **Temas** (`TEMAS.EXE`) |
| Navegador | `D:\BROWSER.EXE` |
| Command | Prompt gráfico (várias janelas) |
| Sair | Submenu **Fechar ambiente** (volta ao DOS), **Reiniciar** e **Desligar** (ACPI S5) |

As escolhas de **Design** e **Menu** ficam em `VIDEO.CFG`. Linhas `run=` em `D:\SODOS\WIN.CFG` (até 8) abrem Commands quando o WIN sobe, uma vez por boot.

Clique com o botão direito no fundo abre um menu de contexto com **Nova pasta**, **Novo arquivo** (cria `arquivo.txt`, depois `arquivo2.txt`, `arquivo3.txt`... já com o nome em edição), **Console**, **Configurações de tela** e **Design**. Num ícone da pasta do desktop, o botão direito dá **Abrir** e **Renomear**; `F2` renomeia o ícone marcado. Como no Windows, ao renomear um arquivo só o nome fica marcado (a extensão continua) e as setas, `Home`, `End` e `Del` andam no nome.

### Ícones

Na coluna da esquerda ficam os atalhos fixos **DOS** (Gerenciador), **ARQ** (Bloco de notas), **WEB** (Navegador) e **CMD** (Command).

Os demais ícones vêm de `D:\USER\DEFAULT\DESKTOP` (ou `U:\USER\DEFAULT\DESKTOP`): aparecem quantos couberem na grade, sem rolagem. Os ícones podem ser arrastados e a posição fica em `D:\SODOS\DESKPOS.CFG`; com dois monitores ficam na primeira tela. Um clique esquerdo (ao soltar, se não virou arrasto) abre:

| Tipo | Ação |
|---|---|
| Pasta | Abre no Explorer (`EXPLORER.EXE /P pasta`) |
| `.LNK` | Atalho: abre o caminho gravado nele (o Explorer cria com **Criar atalho**) |
| `.EXE` / `.BIN` | Executa como programa SOX |
| `.PNG` `.JPG` `.JPE` `.GIF` `.ICO` `.BMP` | Abre no `IMAGEVW.EXE` (BMP não é decodificado; veja abaixo) |
| `.MP4` `.MOV` `.M4V` `.AVI` `.MPG` `.MPE` `.MJG` `.MJP` `.3GP` `.MKV` `.WMV` `.FLV` `.OGV` | Abre no `VIDPLAY.EXE` |
| `.TXT` `.MD` `.LOG` `.INI` `.CFG` `.C` `.H` `.CSV` | Abre no `NOTEPAD.EXE` (com `SET LINKEXT=1`, o que o `LINKEXT.CFG` mandar) |
| Outros | Com `SET LINKEXT=1`, o programa associado no `LINKEXT.CFG`; senão, janela de texto com o nome |

Com `SET LINKEXT=1`, o `LINKEXT.CFG` é consultado antes de tudo para qualquer arquivo que não seja programa (imagens, vídeos e texto inclusive).

Miniaturas: `make disk-files` gera `NOME.THM` (formato `THM1`, até 64×64 RGBA) para cada imagem em `content/`; o desktop desenha a miniatura com transparência. Arquivos de vídeo ganham um triângulo vermelho desenhado; pastas, um ícone amarelo.

### Janelas

- Até 64 janelas do WIN, 64 janelas canvas e 4096 tarefas.
- Arrastar a barra de título move (a janela pode sair em parte da tela; 40 px do título ficam visíveis); arrastar qualquer canto redimensiona (mínimo 180×100 em tela grande); o `x` fecha.
- O botão de maximizar, o duplo clique no título ou `Ctrl+Enter` maximizam e restauram; o programa recebe `GUI_EV_RESIZE`.
- O botão `_` minimiza, com animação até o botão da barra; clicar no botão da barra traz de volta.
- `Alt+Tab` troca de janela; com o `WINTAB.EXE` residente mostra as miniaturas, sem ele passa para a janela de trás.
- Clicar traz para a frente. Não há menu de sistema.
- Títulos e nomes de ícones usam TrueType (`INTER.TTF`, `ROBOTO.TTF` ou `NOTOSANS.TTF` em `X:\SODOS\FONTS`); sem a fonte, volta a fonte de bitmap.
- Área de transferência única: `Ctrl+C`/`Ctrl+V` no Command, Bloco de notas e programas de janela (o WIN digita o texto colado), duplo clique seleciona uma palavra.
- Se o programa abrir uma janela canvas (`gui.h`), a janela de texto dele fica escondida.
- Um `.EXE` digitado no Command escreve a saída ali e o Command fica sem prompt até ele terminar; o desktop e os outros programas seguem rodando. Sem o `win`, `k_gui_open` não tem onde desenhar.

### Bloco de notas

`NOTEPAD.EXE` (`src13/utils/notepad.c`, em `D:\SODOS` e na raiz do `D:`) é um programa próprio, no estilo do Notepad do Windows 10. O WIN o abre pelo menu Iniciar, pelo ícone **ARQ**, pelo clique num `.TXT` no desktop ou no Explorer e pelo **Abrir com** (`LINKEXT.CFG`: o de exemplo já traz `TXT,MD,LOG,INI,CFG,C,H,CSV=D:\SODOS\NOTEPAD.EXE`, e o `@NOTEPAD` antigo também cai nele; `NOTEPAD [arquivo]` também funciona). Cada pedido abre uma janela, como no Windows.

- Menus **Arquivo** (Novo, Nova janela, Abrir, Salvar, Salvar como, Sair), **Editar** (Desfazer/Refazer em vários níveis, Recortar, Copiar, Colar, Excluir, Localizar, Localizar próxima/anterior, Substituir, Ir para, Selecionar tudo, Hora/Data) e **Ferramentas** (Quebra automática de linha, Fonte, Zoom de 10% a 500%, Barra de status, Codificação, Fim de linha, MAIÚSCULAS/minúsculas, Estatísticas, Sobre). Botão direito no texto: menu de contexto.
- Abre e grava UTF-8, UTF-8 com BOM, UTF-16 LE/BE e ANSI (Windows-1252); fim de linha Windows (CRLF), Unix (LF) ou Macintosh (CR), detectados ao abrir e mostrados na barra de status junto com `Ln`, `Col` e o zoom.
- Texto em TrueType suavizado (Noto Mono, JetBrains Mono ou Fira Mono; menus em Noto Sans), o mesmo rasterizador dos títulos do WIN.
- Segue as cores do sistema (Configurações → **Temas**): no **Clássico**, o visual claro do Notepad do Windows 10; nos outros (Moderno, Escuro, XP claro/escuro e Glasses claro/escuro), as cores do tema (texto, menus, diálogos, barras de rolagem e de status). Trocar o tema com o bloco de notas aberto vale na hora.
- **Abrir**/**Salvar como** usam o diálogo do sistema (o `EXPLORER.EXE` em modo `/OPEN` e `/SAVE`, veja abaixo), com o filtro `*.txt`/`*.*` e a **Codificação**; pergunta antes de substituir um arquivo e antes de fechar com alterações. Sem o `EXPLORER.EXE`, um diálogo próprio.
- Teclas do Notepad: `Ctrl+N/O/S`, `Ctrl+Shift+S`, `Ctrl+Z/Y/X/C/V/A`, `Ctrl+F`, `Ctrl+H`, `Ctrl+G`, `F3`/`Shift+F3`, `F5`, `F10` (menus pelo teclado), `Ctrl`+setas, `Shift`+setas, duplo clique seleciona palavra e triplo a linha.
- Fonte, zoom, quebra de linha e barra de status ficam em `NOTEPAD.CFG` ao lado do `.EXE`.

Sem o `NOTEPAD.EXE` no disco, o WIN volta ao editor embutido antigo (abre `C:\readme.txt`, `F2` grava, até 1 KB).

### Explorer

`EXPLORER.EXE` (`src13/utils/explorer.c`) tem o mesmo visual do bloco de notas (camada comum `src13/utils/winui.c`: fonte TrueType e as cores do tema Clássico, Moderno ou Escuro, trocando na hora), no estilo do Explorador de Arquivos do Windows 10:

- barra de cima com Voltar, Avançar, Acima, Atualizar, o endereço e a caixa **Pesquisar** (digitar filtra a lista; Enter abre; Backspace com a caixa vazia sobe uma pasta);
- barra de comandos **Nova pasta**, **Novo arquivo**, **Abrir**, **Renomear**, **Excluir**; painel **Acesso rápido** (Área de Trabalho, Downloads, Documentos, Imagens, Usuário, Sistema (SODOS)) e **Este computador** (as unidades, como "Disco local", "Pendrive (U:)" e "Memória (Z:)");
- lista com **Nome**, **Data de modificação**, **Tipo** e **Tamanho** (clique no cabeçalho ordena), duplo clique abre, botão direito com Abrir, Renomear, Excluir, Copiar caminho e, num `.EXE`, **Criar atalho na Área de Trabalho**; sem item marcado, Nova pasta, Novo arquivo, Atualizar e Copiar caminho da pasta; `F2` renomeia (só o nome fica marcado), `F5` atualiza, `Del` exclui com confirmação;
- arrastar e soltar (`k_gui_dnd`): um item vai para outra pasta, outra janela do Explorer, o desktop ou a barra de tarefas (fixa o programa).

Também é o diálogo do sistema: `EXPLORER "/PICK|saída|pasta|título"` escolhe uma pasta (o **Escolher pasta** dos programas do WINE), `"/OPEN|saída|pasta|título|filtros|nome"` abre e `"/SAVE|saída|pasta|título|filtros|nome|extra"` salva (filtros `Rótulo=*.txt;Rótulo=*.*`; extra = uma caixa de escolha a mais, como a Codificação do bloco de notas). A resposta vai para o arquivo `saída`: `OK caminho` (com `FILTRO n` e `EXTRA n`) ou `CANCEL`. Como o WIN guarda só 192 bytes de argumentos por programa, `EXPLORER @arquivo` lê o pedido de um arquivo.

### Command

Janela preta com o mesmo interpretador do shell: 80 colunas e 400 linhas guardadas (roda e `PgUp`/`PgDn` rolam); abre com metade da largura do monitor. Um programa pode pedir `k_textsize` e seguir o tamanho da janela, e programas de tela de texto (TOP, MC, EDIT) rodam dentro dela. Várias podem ficar abertas; o comando `exit` (só existe ali) fecha a janela.

### Outros

- `visual` abre uma demonstração gráfica separada, sem janelas.
- `mouse` mostra o pacote PS/2 cru (ou o relatório USB) e os botões.
- A tecla **PrintScreen** grava a tela (veja abaixo); de fora, a captura também sai pelo HTTP (`/win/printscreen`).

### PrintScreen e DISKSYNC

- `PrintScreen` grava a tela inteira em PNG em `Z:\SAVE\SCREENSHOT\printscreen-AAAAMMDD-HHMMSS.png` e uma cópia em `D:\TEMP` (`SET PRTSCRCOPY=pasta` troca o destino da cópia, `=0` desliga). Nas telas de texto sai um PNG de 640×400.
- `Alt+PrtSc` grava só a janela com o foco em `D:\TEMP\printscreenwindow-*.png` e a põe na área de transferência.
- `Ctrl+Shift+S` (`RECORTE.EXE`) recorta um retângulo para `D:\TEMP\printscreenpartial-*.png` e para a área de transferência.

A hora é a do relógio da barra (o RTC). `Z:` é RAM: o arquivo de lá some ao desligar, a menos que o `DISKSYNC` o leve para o pendrive.

`DISKSYNC.EXE` (`src13/utils/disksync.c`) é um serviço ligado por variável:

```text
SET DISKSYNC=1      (no AUTOEXEC.BAT ou no prompt) liga
SET DISKSYNC=0      desliga em até 1 s
```

Sem a variável nada roda. Ligado, o kernel abre o programa numa tela ao fundo (`Ctrl+F12` mostra o log). A cada segundo ele varre `Z:\SAVE` e as subpastas; um arquivo que ficou **10 s sem mudar** é copiado para a mesma pasta no pendrive, sem o `SAVE` (`Z:\SAVE\SCREENSHOT\X.PNG` → `U:\SCREENSHOT\X.PNG`), lido de volta, comparado e só então apagado de `Z:`. As pastas ficam. Sem pendrive, os arquivos esperam; uma cópia que falha é tentada de novo com intervalo crescente (até 5 min). `Q` na tela `Ctrl+F12` também para o serviço. Ele roda quando a tela visível está ociosa, então a cópia de um arquivo grande pode segurar o WIN por um instante.

### Abrir com (LINKEXT)

Com `SET LINKEXT=1` o kernel carrega `LINKEXT.DLL` (de `PATHSODOS\DRV`, `D:\SODOS\DRV` ou `Z:\SODOS\DRV`) e o desktop e o Explorer abrem arquivos pelo programa associado. As associações ficam em `\SODOS\LINKEXT.CFG`, uma por linha: `EXT[,EXT]=programa` (sem unidade = relativo a `PATHSODOS`; `@NOTEPAD`, `@IMAGEM` e `@VIDEO` são os visualizadores do WIN). `LINKEXT.EXE` (menu Iniciar → Configurações → **Abrir com**) edita a lista e liga/desliga a variável no `AUTOEXEC.BAT`. `SET LINKEXT=0` descarrega o DLL e `TROCA LINKEXT.DLL` o recarrega.

### Temas

Vêm sete temas: Clássico, Moderno, Escuro, XP claro, XP escuro, Glasses claro e Glasses escuro (os quatro últimos descritos em `TEMA.SET`). O `TEMAS.EXE` (Configurações → **Temas**) escolhe e grava em `D:\SODOS\TEMA.CFG`; o `TEMAAPL` aplica sem gravar. Detalhes em [`src13/docs/UI.md`](src13/docs/UI.md).

## Aplicativos do sistema

`make disk-files` deixa na raiz de `D:`:

| Arquivo | O que é |
|---|---|
| `CC.EXE`, `LINK.EXE` | Compilador e ligador que rodam no próprio SO |
| `LIBC.DLL` | libc (stdio, stdlib, string, ctype) em long mode |
| `GUI.DLL` | Janela canvas sobre `k_gui_*` |
| `IMG.DLL` | Decodificador de PNG, JPEG, GIF e ICO |
| `TLS.DLL` | Cliente TLS 1.3 |
| `BROWSER.EXE` | Navegador |
| `COMMAND.EXE` | No `win` vira a janela Command; no texto só explica |
| `IMAGEVW.EXE` | Visualizador de imagens |
| `VIDPLAY.EXE` | Player de vídeo |
| `HTTPD.EXE` | Mostra as rotas do servidor; o kernel já sobe o serviço no boot |
| `HTTPS.EXE` | GET via TLS (`HTTPS example.com /`) |
| `WGET.EXE` | Baixa um arquivo por HTTP ou HTTPS (`WGET http://exemplo.com/a.txt`) |
| `UNTAR.EXE` | Extrai um `.tar` ou as partes `.000`, `.001`... (`UNTAR D:\APPS\FIREFOX D:\TEMP\FIREFOX.000`) |
| `BAT.EXE` | Arquivo de lote (`BAT DEMO.BAT` ou só `DEMO.BAT`) |
| `MC.EXE` | Gerenciador de arquivos de dois painéis no estilo do mc do Linux (fontes em `src13/mc`). Setas/Tab navegam, Enter entra na pasta ou roda `.EXE`/`.BAT`, Insert marca; F2 unidade, F3 ver (UTF-8 e hexa), F4 editar, F5 copiar, F6 mover/renomear, F7 criar pasta, F8 apagar (pastas com tudo dentro), F9 menu, F10 sair. Roda na tela de texto e, no WIN, dentro de uma janela Command; só recusa com a saída desviada |
| `GIT.EXE` | git próprio (fontes em `src13/git`): `git clone https://github.com/dono/projeto [pasta]` baixa só o último commit por HTTPS; `git pull`, `git status`, `git log`, `git add -u` / `-A` / arquivo, `git diff [--cached]`, `git commit [-a] -m msg` / `-F arq`, `git mv`, `git restore`, `git reset`, `git push`, `git login`/`logout`, `git config` e consultas como `rev-parse` e `branch` (precisa de `git config --global user.name/user.email` e de um token: `git login`, `git config --global token ...` ou `SET GIT_TOKEN=...`). Os nomes longos ficam como estão; só os caracteres que o FAT não aceita viram `_`, e a lista fica em `.git\sodos\NAMES.TXT`. O `pull` faz rebase dos commits locais (conflitos em diff3) |
| `HELLO.EXE`, `HELLO2.EXE` | Exemplos de `argc`/`argv` |
| `CRT0.OBJ`, `KERNEL.IMP` | Ponto de entrada e lista de exports do kernel |
| `*.H`, `*.C`, `*.CPP`, `*.BAT` | Headers, libc, exemplos, fontes do `cc`/`link` e `DEMO.BAT` |

O `make -C c_compiler all` gera muitos outros, entre eles `EXPLORER`, `NOTEPAD`, `TASKMGR`, `TOP`, `MAKE`, `CURL`, `XCOPY`, `PLAY`, `WINMENU`, `TEMAS`, `AGENT`, `LLAMA`, `TROCA` e `WEBCAMV`. O que vai para cada pasta é decidido pelas listas de `install/componentes` (o `make disk-files` roda `install/install.sh`).

Em `D:\SODOS\` ficam `FONTADV.EXE` e `FONTS\` com quatro TTF. `IMAGEVW.C` também vai para a raiz, como exemplo. Os fontes do MC vão para `D:\SRC\MC` com um `BUILD.BAT` que os compila com o `CC.EXE` do próprio SO. Os fontes do git vão para `D:\SRC\GIT`, também com `BUILD.BAT`.

`WGET` grava até 512 MB (`-m MB` sobe até 1536; o arquivo passa pela memória) e segue até 5 redirecionamentos, com URLs de até 2 KB. `UNTAR` extrai um `.tar` (ou as partes `.000`, `.001`...) numa pasta. Um D: sem utilitários volta com o `utils/STARTUP.BAT`: ele mantém o repositório em `D:\SOURCE\SODOS` (`git pull` se já é um clone, `git clone` se não, compilando antes um GIT.EXE quando não há) e dele compila WGET, CURL, UNTAR, GIT e MAKE e copia os arquivos de `install/componentes` (o resto roda do `utils\STARTUP.BAT` do próprio clone, da mesma versão dos fontes; o WSL.EXE, o kernel e o initrd instalador do Debian em `D:\APPS\VM` e o Firefox vêm da release `distribution` do `src13/tools/mkpacote.sh`, e o `WSL novo` cria o disco persistente onde o primeiro `WSL run` instala o Debian da `rust:1-trixie` do Docker Hub mais o apt; o Claude Desktop, do instalador oficial). Sem nome de saída, o arquivo fica em 8.3 a partir do caminho da URL (`INDEX.HTM` se for `/`). `BAT` entende `REM`, `#`, `::`, `@`, `ECHO ON`/`OFF`, `SET N=valor`, `%N%`, `%1` a `%9`, `%*`, `GOTO :rotulo`, `IF [NOT] EXIST`, `IF [NOT] ERRORLEVEL n`, `IF [NOT] a==b`, `CALL` e `EXIT`. O que não for disso roda como linha do prompt. Dentro do SO: `CC WGET.C TLS.DLL` e `CC BAT.C`.

Os exemplos `CALC`, `MATHX.DLL`, `USEMATH`, `DYNLOAD` e `VMAIN` não vão prontos; compile dentro do SO a partir dos fontes copiados.

## Escrever um programa

Um programa é C freestanding compilado pelo `cc` deste repositório. O ponto de entrada visível é `main`; o `CRT0.OBJ` fornece `_start`, que chama `main` e depois `exit`.

```c
#include <stdio.h>

int main(int argc, char** argv) {
  int i;
  printf("argc=%d\n", argc);
  for (i = 0; i < argc; i++)
    printf("  argv[%d]=%s\n", i, argv[i]);
  return 0;
}
```

Dentro do SO:

```text
D:
CC HELLO.C
HELLO um dois
CC -c HELLO.C -o HELLO.OBJ
LINK /out:HELLO.EXE CRT0.OBJ HELLO.OBJ LIBC.DLL KERNEL.IMP
```

`edit D:\HELLO.C`, `Esc` para gravar, `CC HELLO.C`.

### libc

`c_compiler/include/` traz `stdio.h`, `stdlib.h`, `string.h`, `stdint.h`, `stdarg.h`, `stdbool.h`, `stddef.h`, `limits.h`, `assert.h`, `errno.h`, `ctype.h`, `math.h`, `time.h`, `setjmp.h`, `signal.h`, `locale.h`, `wchar.h`, `wctype.h`, `inttypes.h`, `float.h`, `unistd.h`, `fcntl.h`, `dirent.h`, `dlfcn.h`, `termios.h`, `curses.h`, `glib.h`, `sys/` e `linux/`, além dos do SO: `so.h`, `gui.h`, `widgets.h`, `img.h`, `tls.h` e `ai_client.h`.

- `stdio`: `printf`/`fprintf`/`sprintf`/`snprintf` e variantes `v*`, `scanf`/`sscanf`/`fscanf`, `fopen`/`fclose`, `fread`/`fwrite`, `fgetc`/`fgets`/`fputc`/`fputs`/`puts`, `ungetc`, `fseek`/`ftell`/`rewind`, `fflush`, `setvbuf`, `tmpfile`, `feof`/`ferror`, `remove`, `rename`, `perror`.
- `stdlib`: `malloc`/`calloc`/`realloc`/`free`, `exit`/`abort`/`atexit`, `atoi`/`atof`/`strtol`/`strtoul`/`strtoll`/`strtoull`/`strtod`, `abs`, `rand`/`srand`, `qsort`, `bsearch`, `system`, `getenv`/`setenv`.
- `string`: `mem*`, `strlen`/`strnlen`, `strcpy`/`strncpy`, `strcat`/`strncat`, `strcmp`/`strncmp`/`strcasecmp`/`strncasecmp`, `strchr`/`strrchr`/`strstr`/`strpbrk`/`strspn`/`strcspn`/`strtok`/`strtok_r`, `strdup`/`strndup`, `strerror`.
- `ctype`: `is*` e `to*`.
- `math` (`sqrt`, `sin`, `pow`...), `time` (`time`, `localtime`, `strftime`...) e `setjmp`/`longjmp`.

`printf` sai no console do kernel (tela de texto, ou a janela do Command quando o programa foi aberto pelo `win`).

`fopen` em `"r"` lê o arquivo inteiro para a memória; `fclose` de um arquivo aberto em `"w"` ou `"a"` grava o arquivo inteiro de uma vez. `fopen_mem` lê de um buffer. Não há fluxo por *streaming* real.

### API do kernel (`so.h`)

Funções que a libc não embrulha são importadas da biblioteca `KERNEL`. A lista está em `kernel/kexports.c` (228 exports); os principais grupos:

| Grupo | Funções |
|---|---|
| Console | `k_putc`, `k_puts`, `k_write`, `k_dbg`, `k_getc`, `k_trygetc`, `k_readline`, `k_clear`, `k_yield`, `k_con_color`, `k_textsize` |
| Tela de texto | `k_vput`, `k_cursor`, `k_font_get`, `k_font_set`, `k_font_reset`, `k_blink`, `k_vt_bg` |
| Arquivos e pastas | `k_fsize`, `k_fload`, `k_fread`, `k_fsave`, `k_fwrite_at`, `k_flist`, `k_dirlist`, `k_dir`, `k_dir_long`, `k_dir_entry`, `k_pwd`, `k_chdir`, `k_mkdir`, `k_rmdir`, `k_fdelete`, `k_frename`, `k_dfree`, `k_drive_mask`, `k_drive`, `k_set_drive`, `k_exe_drive`, `k_open_file`, `k_pendrive` |
| Ambiente | `k_getenv`, `k_setenv` |
| Memória | `k_malloc`, `k_malloc_aligned`, `k_free`, `k_realloc`, `k_msize`, `k_meminfo`, `k_malloc_shared`; memória acima de 4 GB (`k_hmalloc*`, `k_hfree*`, `k_hminfo`); memória virtual (`k_vm_reserve/commit/decommit/release/protect/query/owns/alias`) |
| Processo | `k_exit`, `k_exec`, `k_exec_capture`, `k_shell`, `k_shell_capture`, `k_last_error`, `k_getpid`, `k_ps`, `k_kill`, `k_cpu_count`, `k_cpu_stat`, `k_hwstat`, `k_sched_ctl`, `k_fault_entry` |
| Threads | `k_thread_*` (9), `k_futex_wait`, `k_futex_wake` |
| DLL e `.so` | `k_dll_load`, `k_dll_sym`, `k_dll_free`; `k_dl_open/sym/info/iter/addr...` para ELF |
| Tempo | `k_rdtsc`, `k_ms`, `k_date`, `k_time`, `k_random` |
| Rede | `k_net_ready`, `k_net_addr`, `k_dns`, `k_tcp_connect/send/recv/close`, soquetes `k_sock_connect/poll/err/send/recv/close/info`, `k_net_tap_*` |
| Janela | `k_gui_*` (21: `open`, `close`, `title`, `size`, `font`, `fill`, `text`, `present`, `event`, `pixels`, `raw`, `hover`, `dnd`, `clip`, `quality`, `dock`, `open_pct`, `transp`, `max`, `menu`, `panel`), `k_gui_win_*` (várias janelas por programa), `k_win_*`, `k_clip_*`, `k_ui_*`, `k_alttab`, `k_winmenu`, `k_tray`, `k_rec` |
| Hardware | `k_audio_*` (7), `k_mic_*` (7), `k_cam_*` (6), `k_nvme_*` (10), `k_kbd_raw` |
| Sistema | `k_troca_*` (troca a quente), `k_svc_set/get`, `k_hang_text`, `k_memmap`, `k_vram`, `k_kheap` |

Uns 60 desses exports (`k_hmalloc*`, `k_nvme_*`, `k_vm_*`, `k_troca_*`, `k_net_tap_*`...) ainda não estão declarados em `so.h`.

`k_font_set(ch, glifo)` troca o desenho de um caractere (16 bytes, um por linha, bit 7 à esquerda) em toda a tela de texto, no BIOS e no UEFI; `k_font_get` lê o desenho atual e `k_font_reset` volta ao padrão. Numa janela Command a troca vale para a tela daquela janela; sem tela de texto (saída desviada, `k_vt_bg`), `k_font_set` devolve -1. O kernel restaura a fonte quando o programa que a mudou termina. `k_blink(0)` troca o piscar pelo fundo claro (cores 8 a 15), também até o programa terminar. Exemplo: `examples/special.cpp`.

`k_fload`/`k_fsave` leem/gravam o arquivo inteiro; `k_fread` lê um trecho a partir de um deslocamento (útil para arquivos grandes). `k_msize` devolve o tamanho alocado; `k_meminfo` devolve total e livre.

A convenção de chamada do kernel é a do próprio SO: argumentos inteiros em `edi`, `esi`, `edx`, `ecx`, `r8d`, `r9d`. Funções compiladas pelo `cc` (formato SOX1) usam a pilha, de 4 em 4 bytes. Quem passa os argumentos em registradores é o `cc`, para todo nome que começa com `k_`; o linker só gera o *thunk* (`jmp [slot]`). O programa em C chama `k_puts` como uma função normal. Com `cc -m64` o código segue a ABI SysV LP64 (veja [Compilador no host](#compilador-no-host)).

### Janela gráfica (`gui.h` + `GUI.DLL`)

Só funciona com o programa aberto pelo `win`.

```c
#include <gui.h>

int main(void) {
  gui_event_t ev;
  if (gui_open("Ola")) return 1;
  gui_fill(0, 0, gui_width(), gui_height(), 0xC0C0C0);
  gui_text(8, 8, "clique ou feche", -1, 0x000000, 0xC0C0C0, 0);
  gui_present();
  while (gui_wait(&ev, -1) != GUI_EV_CLOSE) {
    if (ev.type == GUI_EV_DOWN) {
      gui_fill(ev.x, ev.y, 4, 4, 0x000080);
      gui_present();
    }
  }
  gui_close();
  return 0;
}
```

```text
CC MEUWIN.C GUI.DLL
```

| Função | Uso |
|---|---|
| `gui_open` / `gui_close` / `gui_title` | Abre/fecha/renomeia a janela |
| `gui_open_pct` / `gui_dock_open` | Abre em porcentagem da tela / encaixada num lado |
| `gui_width` / `gui_height` / `gui_char_w` / `gui_char_h` | Tamanho do cliente em pixels e da célula de texto |
| `gui_fill`, `gui_frame`, `gui_text`, `gui_text_fit` | Desenho de retângulos, molduras e texto |
| `gui_pixels` | Bloco RGBA (`R,G,B,A`; alfa < 128 não desenha) |
| `gui_image` | Escala e recorta uma imagem RGBA |
| `gui_present` / `gui_wait` | Mostra o quadro / espera evento |
| `gui_hit` / `gui_button` | Teste de retângulo e botão prontos |
| `gui_edit_*` | Caixa de texto de uma linha (512 bytes, cursor, seleção) |

Eventos: `GUI_EV_DOWN`, `GUI_EV_UP`, `GUI_EV_DRAG`, `GUI_EV_KEY`, `GUI_EV_CLOSE`, `GUI_EV_WHEEL`, `GUI_EV_SCAN`, `GUI_EV_MOVE`, `GUI_EV_RESIZE` e `GUI_EV_DROP` (arquivo solto na janela). Teclas especiais: `GUI_KEY_UP`, `GUI_KEY_DOWN`, `GUI_KEY_LEFT`, `GUI_KEY_RIGHT`, `GUI_KEY_PGUP`, `GUI_KEY_PGDN`, `GUI_KEY_HOME`, `GUI_KEY_END`, `GUI_KEY_DEL`, `GUI_KEY_F1`..`GUI_KEY_F12` e `GUI_KEY_CTRL` + letra. `Enter` chega como `'\r'`. Cores são `0xRRGGBB`. Flags de texto: `GUI_TEXT_NOBG`, `GUI_TEXT_BOLD`, `GUI_TEXT_UNDERLINE`.

`GUI.DLL` fica sobre os `k_gui_*` do kernel (mais `k_gui_open_pct`, `k_gui_dock`, `k_clip_set` e `k_ui_theme`) e traz também a biblioteca de controles `wg_*` (`widgets.h`; veja [`src13/docs/WIDGETS.md`](src13/docs/WIDGETS.md)).

### Imagens (`IMG.DLL`)

```c
#include <img.h>
img_t im;
if (img_decode(data, len, &im) == 0) { /* im.rgba, im.w, im.h */ }
img_free(&im);
```

Decodifica PNG (não entrelaçado, até 8 bits), JPEG (baseline e progressivo), GIF (primeiro quadro, com transparência) e ICO (BMP ou PNG embutido). Não decodifica BMP avulso nem anima GIF. Reduz a saída para no máximo 800 px por lado (entrada até 3840 px). Usado pelo navegador e pelo `mkthumb`. O `IMAGEVW.EXE` e o `VIDPLAY.EXE` usam a `IMGBIG.DLL`, o mesmo código com limite de 1920 px.

### TLS (`TLS.DLL`)

```c
#include <tls.h>
if (tls_connect("example.com", 443) == 0) {
  tls_send(req, n);
  n = tls_recv(buf, cap);
  tls_close();
}
tls_cert_ok();   /* 1 se o certificado foi verificado */
tls_security();  /* "HTTPS" ou o aviso */
```

TLS 1.3 com `TLS_AES_128_GCM_SHA256`; quando o servidor não aceita 1.3, TLS 1.2 com `ECDHE-ECDSA/RSA-AES128-GCM-SHA256`. Grupos X25519 e P-256, SNI e ALPN `http/1.1`. Uma sessão por vez. A verificação cobre nome, validade, assinatura do servidor, cadeia de até 6 certificados e 121 raízes embutidas — mas **não bloqueia** a conexão: se falhar, o texto do aviso aparece no status.

### C++

O mesmo `cc` aceita um C++ pequeno, o bastante para partir um programa em classes e vários arquivos. Não é o C++ do g++: não há template, exceção, sobrecarga, `operator`, método `virtual`, `friend`, `constexpr`, membro `static`, membro que é objeto, STL nem objeto global com construtor (o `cc` avisa "ainda nao entra neste C++"). `private` e `protected` são aceitos e conferidos. Com `-std=c99` ou `-std=c11` as palavras de C++ ficam desligadas; do lado de C há `_Static_assert` e `inline` do C99.

| Recurso | Forma |
|---|---|
| Classe | `class Nome { public: ... };`. O nome vira um tipo. `struct` continua sendo C |
| Método | `void Nome::metodo(int x) { ... }` ou o corpo dentro da classe. Chamada: `obj.metodo(1)` e `p->metodo(1)`. Dentro do método, o campo pode aparecer sem `this->` |
| Construtor e destrutor | `Nome(int x)` e `~Nome()`. `Nome a(1);` e `Nome b;` (se o construtor não pede argumento) são locais. O destrutor roda no fim do bloco e antes do `return` |
| Herança | Uma base, `class B : public A`. O construtor chama a base com `: A(x)` ou, se ela não pede argumento, sozinho. O destrutor da base roda depois |
| `new` / `delete` | `new Nome(1)`, `new int[n]`, `delete p`, `delete[] a`. `new[]` não chama construtor |
| Referência | `void inc(int& x)`. O argumento tem de ser uma variável |
| `namespace` | Um nível. `namespace mathx { int dbl(int x); }` e, de fora, `mathx::dbl(2)` |
| `bool`, `nullptr` | `bool` é `_Bool`. `nullptr` é um ponteiro nulo |

Um método declarado na classe e definido em outro arquivo liga como uma função C. Passe objeto por ponteiro ou referência: cópia de classe com construtor não chama construtor de cópia. Os exemplos se chamam `VEC.CPP` e `VMAIN.CPP`.

```text
CC VMAIN.CPP VEC.CPP
VMAIN
```

No host:

```bash
cd src13/c_compiler
./build/cc -o out/VMAIN.EXE examples/vmain.cpp examples/vec.cpp
./build/soxrun -C out VMAIN.EXE
```

### Formato SOX

Definido em `c_compiler/sox.h`. Little-endian, magic `SOX1`, cabeçalho de 16 `u32` (64 bytes). O `SOX2` (`SOX_FLAG_64`) é a variante de 64 bits, ABI LP64 com realocações e slots de 8 bytes, gerada por `cc -m64` + `link64`.

Um `.EXE` ou `.DLL` contém cabeçalho, imagem (código + dados), realocações, imports, exports e a tabela de strings. O loader soma a base de carga a cada realocação e preenche o slot de cada import com o endereço da função (`KERNEL`, `LIBC.DLL`, outra DLL). A chamada passa por um `jmp [slot]` (`FF 25`).

| Arquivo | Papel |
|---|---|
| `.EXE` | Programa. Entry `_start(argc, argv)` |
| `.DLL` | Biblioteca. Entry opcional `DllMain(motivo)`; flag `SOX_FLAG_DLL` |
| `.OBJ` | Objeto COBJ (`COB1`) saído do `cc` |
| `.LIB` | Biblioteca estática (`CLB1`), vários `.OBJ` |
| `.IMP` | Lista de exports. `KERNEL.IMP` é gerado de `kernel/kexports.c` |
| `CRT0.OBJ` | `_start` de todo programa em C |

O loader está em `kernel/module.c`: carrega o EXE, resolve as DLLs (cada programa tem sua cópia, com contagem de referência), chama `_start` numa pilha própria (1 MB por padrão) e libera a memória ao voltar. O mesmo loader carrega ELF64 com `.so` (`kernel/elf.c`) e, pelo `WINE.DLL`, EXEs do Windows. Limites: 512 módulos carregados, 16 dependências por módulo, 8 cargas aninhadas, profundidade de programa 16.

Erros: `MOD_ERR_NOTFOUND` (-1000), `MOD_ERR_FORMAT` (-1001), `MOD_ERR_MEMORY` (-1002), `MOD_ERR_IMPORT` (-1003), `MOD_ERR_DEPTH` (-1004).

### DLL

Uma função ou variável global marcada com `__export` entra na tabela de exports. No gcc de bootstrap o atributo é vazio; use `link /export:nome` ou `/exportall`.

```c
/* mathx.c */
__export int mx_gcd(int a, int b) { /* ... */ }
```

No SO:

```text
CC -dll MATHX.C
CC USEMATH.C MATHX.DLL
USEMATH
```

Carga na hora de usar, sem ligar a DLL no EXE (`examples/dynload.c`):

```c
int h = k_dll_load("MATHX.DLL");
gcd_fn gcd = (gcd_fn)k_dll_sym(h, "mx_gcd");
k_dll_free(h);
```

DLLs prontas em `c_compiler/out/`: `LIBC.DLL`, `GUI.DLL`, `IMG.DLL`, `IMGBIG.DLL`, `TLS.DLL`, `POSIX.DLL`, `POSIXX.DLL`, `LIBCX.DLL` (libc de `gcc -mx32`, SysV), `TERM.DLL` e `GLIB.DLL`.

### Assembly solto

```text
asm PROG.ASM
run
```

O assembler em `shell/cmd_asm.c` aceita: `org`, `db`/`dw`/`dd`, `nop`, `ret`, `int`, `push`/`pop`, `inc`/`dec`, `mov`, `add`/`or`/`and`/`sub`/`xor`/`cmp`, `jmp`/`call`/`je`/`jz`/`jne`/`jnz` e rótulos. Grava os bytes em `0x58000` e o binário plano ao lado da fonte. `push`/`pop`/`call`/`ret` são de 64 bits; `org` tem de ser `0x58000`.

O código montado recebe `puts_k` no primeiro registrador de argumento (`rdi`). É um caminho separado dos `.EXE` SOX.

Exemplos embutidos no `C:` (veja com `type`):

- `hello.asm` — imprime uma frase com `puts_k`.
- `curl.asm` — faz um GET usando a porta **NET1** em `0x7C000` (quatro ponteiros de 4 bytes para `connect`/`send`/`recv`/`close`).
- `explorer.asm` — app de janela do `win`: recebe mensagem, tabela de API (título, limpar, item, nome, status, selecionar, unidade, abrir) e estado próprio.

## Compilador no host

O compilador que roda no Linux está em `c_compiler/build/cc`. Ele gera `.OBJ` no formato COBJ e o `link` produz `.EXE`/`.DLL` SOX. A libc padrão (`LIBC.DLL`) também sai desse `cc`, em long mode. `gcc -m32` não executa neste kernel.

```bash
cd src13/c_compiler
make              # build/cc, build/link, out/LIBC.DLL, out/CC.EXE, exemplos e apps
make test         # tests/t_*.c, rodados pelo soxrun
make examples     # calc em dois arquivos, MATHX.DLL, dynload e VMAIN
make selfhost     # CC.EXE recompila a si mesmo e o binário tem de sair idêntico
```

`make selfhost` compila cada módulo do `cc` com o `CC.EXE` rodando no `soxrun` e compara byte a byte com os objetos gerados pelo `cc` do host.

Opções do `cc`:

```text
cc [-c] [-o saida] [-dll|-shared] [-I dir] [-D nome[=valor]] [-L dir]
   [-E] [-S] [-w] [-v] [-nostdlib] [-m64] [-mno-sse] [-std=c99|c11]
   [-dump-layout] arquivos.c [.obj .lib .dll .imp]
```

Sem `-c`, o `cc` compila cada `.c` ou `.cpp` e liga com `CRT0.OBJ`, `LIBC.DLL` e `KERNEL.IMP`. `-dll` (ou `-shared`) gera uma DLL. `-E` só mostra o preprocessado. `-v` imprime cada fonte que virou `.OBJ`. `-O*` e `-g` são aceitos e ignorados. `.cc`, `.cpp` e `.cxx` são o mesmo idioma do `.c`. Limites: 32 `-I`, 64 `-D` e 256 arquivos.

`-m64` (exige `-c`) gera código de 64 bits: o `gen64` escreve NASM, sai um `.o` ELF64 e o `link64` (`c_compiler/link/link64.c`) liga um SOX2. É assim que o próprio kernel é compilado dentro do SODOS (`develop/kbuild`).

Opções do `link`:

```text
link [/out:ARQ.EXE | /o ARQ] [/dll|/shared] [/entry:nome] [/export:nome] [/exportall]
     [/stack:bytes] [/map] arquivos.obj .lib .dll .imp
link /lib /out:MINHA.LIB a.obj b.obj
```

Compilar um arquivo seu e gravá-lo no disco do SO:

```bash
cd src13/c_compiler
./build/cc -o out/MEUAPP.EXE examples/hello.c
cd ..
make disk-files
make run
```

`soxrun` executa um `.EXE` SOX no Linux, com a pasta `-C` no lugar da raiz de `D:`:

```bash
cd src13/c_compiler
./build/soxrun -C out HELLO.EXE um "dois tres"
```

Para um programa novo no host, coloque o fonte em `c_compiler/examples/` (o `disk-files` copia `*.c`, `*.h`, `*.cpp`) e rode `make disk-files`.

## Rede

A pilha está em `net/net.c`: virtio-net (`net/virtio_net.c`, padrão do `make run`), NE2000 (`ne2k_pci`), RTL8125 2.5GbE do PC real (`net/r8125.c`) ou WiFi (RTL8852BE), em polling; ARP, IPv4 com checksum, ICMP, UDP (DNS e DHCP) e TCP.

- No QEMU: IP fixo `10.0.2.15/24`, gateway `10.0.2.2`, DNS `10.0.2.3` (SLIRP). `net dhcp` pede um endereço por DHCP.
- DHCP: o aluguel é renovado sozinho na metade do prazo, pedindo o mesmo IP (*INIT-REBOOT*); vencido, pede um do zero. `net dhcp renew` renova na hora e `net status` mostra quanto falta.
- UDP: consultas DNS A com EDNS, até 4 respostas, seguindo CNAME.
- TCP: o cliente simples (`k_tcp_*`, navegador, `HTTPS.EXE`) é **uma conexão** por vez. Os soquetes não bloqueantes `k_sock_*` (100 fixos mais dinâmicos até 1000, usados pelo Firefox e pelo WINE) enviam com janela deslizante: MSS do par até 1400, *window scaling*, *slow start* com IW10, *fast retransmit* com 3 ACKs duplicados, SACK (anunciado no SYN, com blocos dos trechos fora de ordem) e go-back-N no estouro do relógio. O servidor HTTP usa uma conexão separada.
- DNS: cache de 64 nomes pelo TTL da resposta (30 s a 1 h). ARP: 8 entradas.
- Sem IPv6 nem fragmentação (fragmentos são descartados).

```text
ping 10.0.2.2
ping example.com -n 2 -l 64
```

`ping` usa ICMP com timeout de 2 s entre tentativas e mostra RTT e TTL. O navegador e o `HTTPS.EXE` usam `k_tcp_*`.

### WiFi (RTL8852BE)

Driver próprio da placa RTL8852BE do notebook (`net/rtw89.c`, port do `rtw89` do Linux) com WPA2-PSK em software (`net/wpa.c`) e a ligação com a pilha em `net/wifi.c`. O QEMU não emula a placa: só se testa no notebook. Os arquivos ficam em `PATHSODOS\NET` (com o `usb/START.BAT`, `U:\SODOS\NET`); `U:\NET` e `D:\NET` são a alternativa:

| Arquivo | Para quê |
|---|---|
| `U:\NET\WIFI.CFG` | As redes: `ssid=`, `psk=` (8 a 63 caracteres), `bssid=`, `channel=` (56 se omitido), `ip=dhcp` (padrão; `ip=`, `mask=`, `gateway=` e `dns=` fixos são lidos, mas ainda não são aplicados). Até 8 redes; cada `ssid=` ou linha `[nome]` começa uma nova. Vale a primeira, na ordem do arquivo, que estiver no ar |
| `U:\NET\RTW8852B.BIN` | Firmware (`/lib/firmware/rtw89/rtw8852b_fw-1.bin` do Linux) |
| `U:\NET\HOSTS.CFG` | Opcional: `dns=1.1.1.1` (até 3, antes do DNS do DHCP) e linhas `IP nome` |
| `U:\NET\WIFI.LOG` | Log de cada conexão, queda e reconexão |
| `U:\NET\REGS.BIN` | Registradores da placa, gravados quando o AP não responde à autenticação |

```text
net wifi start [cfg]     conecta (lê WIFI.CFG, firmware, escuta, autentica, associa, WPA2, DHCP)
net wifi scan [canal]    varre os canais (auto = 5 GHz todo) e lista os beacons no WIFI.LOG
net wifi status          etapa, rede, MAC, vigia, quedas e reconexões
net wifi watch [s]       pinga o gateway a cada 2 s e anota os contadores no log
net wifi drop [placa]    simula uma queda para testar a reconexão
net wifi stop            desliga a placa
net wifi test            autoteste do WPA2 (SHA1, HMAC, AES, CCMP, PBKDF2)
```

#### Tela do WiFi (WIFI.EXE)

`WIFI.EXE` (fontes em `src13/wifi`, copiados para `U:\SRC\WIFI` e compilados pelo `BUILD.BAT`) tem a cara do TOP e mexe no `WIFI.CFG` sem editor de texto:

- **Redes**: lista as redes na ordem do arquivo (a primeira no ar vence), com canal e BSSID. `Enter` edita SSID, senha, canal, BSSID e IP; `4` cria, `5` apaga, `7`/`8` mudam a prioridade e `3` grava o `WIFI.CFG`.
- **No ar**: os beacons e o canal que a última varredura gravou no `WIFI.LOG`. `Enter` traz a rede vista para o arquivo — é o jeito rápido de acertar o `ssid=`/`channel=` quando o AP muda de nome ou de canal.
- **Conectar** (`2`): roda `net wifi start` e mostra a saída na tela, sem sair do programa.

#### Rede falsa no QEMU (WIFI.SIM)

A RTL8852BE não existe no QEMU. Se `U:\NET\WIFI.SIM` (ou `D:\NET\WIFI.SIM`, que o `make disk-files` grava em `::/NET`) existir **e** a placa não estiver no barramento, o `net wifi scan` usa os APs desse arquivo em vez do rádio: cada linha é `BSSID CANAL SSID`. O log sai no mesmo formato (`quadros=`, `bssids=`, `ch`), então o `WIFI.EXE` e o caminho todo (canal do DS, `channel=` no cfg) são testados igual. Com a placa presente o arquivo é ignorado.

```text
wsl make disk-files
wsl make run
# no SODOS:
net wifi scan
wifi
```

#### Quedas e reconexão automática

Depois de conectar, um vigia (`wifi_tick`, chamado a cada `net_poll` fora das esperas da pilha) faz o papel do *mac80211* e do *wpa_supplicant* do Linux.

A queda é percebida por:

- **deauth/disassoc** do AP;
- **firmware em halt** (`HALT_C2H`): a placa parou o DMA esperando o driver;
- **fila de TX parada**: 10 envios seguidos recusados pela placa;
- **AP calado**: mais de 4 s sem beacons ou 16 envios seguidos sem ACK. Antes de declarar a queda, manda 3 *probe requests* ao AP; se ele responder, segue conectado. Isso só vale quando os beacons chegam depois de conectar (senão o silêncio não diz nada).

A recuperação tenta logo e depois espera 1, 2, 5, 10, 20 e 30 s entre as tentativas:

1. **Associar de novo** no mesmo AP, sem religar a placa (`NO_LINK` no firmware, autenticação, associação e handshake de 4 vias). Se o AP não aparece em 0,6 s, a tentativa acaba ali.
2. **Religar a placa** (firmware, MAC, rádio) e escutar de novo as redes do `WIFI.CFG` quando o firmware parou, a fila de TX travou, duas reassociações falharam com o AP no ar ou o AP ficou calado em três tentativas.
3. **IP**: pede o mesmo IP ao DHCP; se o servidor recusar, pede um novo. Sem resposta, o link fica de pé e o DHCP tenta de novo a cada 15 s. Com o mesmo IP, as conexões TCP abertas continuam.

A reconexão roda sem escrever na tela; cada passo sai no `WIFI.LOG` em linhas `[vigia]`. Enquanto uma tentativa roda (alguns segundos; religar a placa leva mais), o sistema não responde, porque tudo é por polling.

Limitações: tabelas de potência e de BB/RF do canal 56 (RFE 1, chip versão B); sem TSSI/IQK/DPK; só taxas 11a, TX fixo em OFDM 6 Mbps; sem verificação de *replay* no RX. O RX da placa ainda para sozinho alguns segundos depois de conectar (firmware em halt); o vigia religa a placa, mas a recuperação do próprio firmware (SER) ainda não foi portada.

## Servidor HTTP

O kernel **tenta** subir um servidor na porta **8797** no boot, em paralelo ao shell. Se a rede ainda não estava pronta (WiFi associado depois, DHCP sem resposta, cabo conectado depois), o serviço fica Off: rode `api start` quando a rede estiver de pé. O comando `api` mostra o estado, o endereço e a porta, e `api stop` desliga o serviço sem parar o SO.

Com `make run`, o host alcança o guest em `http://127.0.0.1:8797/`; o guest mostra o próprio endereço em `api` (ex.: `http://10.0.2.15:8797/`).

```text
api            # On/Off, endereço e porta
api start      # sobe o serviço quando a rede estiver pronta
api stop       # para o serviço
api restart    # para e sobe de novo
```

É por essa API que um agente de IA opera a máquina: `GET /exec` e `/win/execute` rodam comandos, `/win/launch` abre programas, `/win/mouse` e `/click` controlam o ponteiro, `/win/key` manda teclas, `/win/windows` e `/win/close` gerenciam as janelas e `/win/printscreen` devolve a tela em BMP ou PNG. Pelo `/exec` também valem os comandos de controle `command`, `prtsc`, `janelas`, `tecla` e `mouse X Y click` (veja [`src13/docs/CONTROLE.md`](src13/docs/CONTROLE.md)); o script `/d/WSL/SODOS` da VM do WSL usa esse caminho.

É HTTP/1.0, uma requisição por conexão (`Connection: close`), e aceita `GET`, `POST`, `PUT`, `DELETE` e `HEAD`.

| Pedido | Efeito |
|---|---|
| `GET /` | Lista as rotas |
| `GET /win` | Lista só as rotas do desktop |
| `GET /win/printscreen` | Tela do desktop em BMP 24 bits (padrão) |
| `GET /win/printscreen.png` | Tela do desktop em PNG RGB |
| `GET /win/mouse/coord` | Posição do cursor |
| `GET /win/mouse?x=10&y=20&click=1` | Move o cursor; `click=1` aperta e solta |
| `GET /win/windows` | Janelas: `titulo x y w h` |
| `GET /win/close?program=Gerenciador` | Fecha a janela (aceita `program` ou `title`); também por `POST` |
| `GET /win/launch?path=D:\X.EXE` | Abre um programa como janela do WIN |
| `GET /win/key?k=<código>` | Manda uma tecla à janela com foco (404 sem janela com foco) |
| `GET /win/execute?cmd=dir` | Roda uma linha do shell |
| `POST /win/execute` | O corpo é o comando, ou o campo `cmd` |
| `GET /exec?cmd=help` | Igual ao execute |
| `POST /exec` | O corpo é o comando |
| `POST /mouse` | `x`, `y`, `click` |
| `POST /click` | Clique |

### Print em PNG

O BMP continua sendo o padrão de `/win/printscreen` por compatibilidade. Para baixar rápido, use a rota `.png` ou `format=png`:

```text
GET /win/printscreen.png
GET /win/printscreen.png?scale=2&level=6
GET /win/printscreen?format=png&scale=2&level=1
```

- `scale=1..8`: reduz a imagem para 1/N (amostragem nearest). `scale=2` transforma 1920×1080 em 960×540.
- `level=1..9` (ou `quality=1..9`): esforço do deflate. Mais alto comprime mais e gasta mais CPU; o padrão é 6.
- A imagem é RGB de 8 bits, sem perda.

Numa tela 1920×1080 o BMP passa de 6 MB; o PNG completo fica em ~73 KB e o `scale=2` em ~21 KB.

O `cmd` é a mesma linha do prompt (`help`, `dir`, `ping 10.0.2.2`, `HELLO`, …). `win` e `visual` recusam uma segunda abertura enquanto outro comando da API ainda está em execução. A saída capturada é limitada a 32 KB e o comando a 239 caracteres. No `GET` o caminho inteiro (com a query) cabe em 80 bytes, o que corta o comando em uns 60 caracteres: linhas longas vão por `POST`. O pedido tem até 8 KB e é atendido no laço do WIN ou numa tela do DOS; o comando roda ali, e o desktop fica parado até ele terminar. O `cd` da API usa as unidades e pastas do sistema.

> **Atenção**: não há autenticação. Quem alcançar a porta 8797 pode executar comandos, fechar janelas e injetar mouse. O `make run` publica a porta só em `127.0.0.1`; não a exponha na rede.

## Navegador

`BROWSER.EXE` (aberto pelo menu Iniciar, pelo ícone WEB ou por `BROWSER [termo]` no prompt) junta HTTP, HTML, um pouco de CSS e JavaScript, TLS, GUI e imagens.

### Interface

- Uma janela, um documento: barra com **Voltar**, **Recarregar**, campo de endereço, **Ir** e **JS** (liga o JavaScript pelo `JS.EXE`); sem abas, sem avançar, sem favoritos, sem *find*, sem zoom.
- Opções: `-t`, `-j`, `SET BROWSERJS=1` e `SET BROWSERDUMP=arq`.
- Histórico de 32 URLs; nova navegação descarta o que havia à frente.
- Barra de status com progresso e mensagem; fica marrom quando o certificado não foi verificado.
- `Enter` navega; `Tab` alterna endereço/página; `Esc` sai do campo ou fecha; `Backspace` volta (na página) e apaga (em campo).
- Rolagem: roda (3 linhas por passo), `↑`/`↓`, `PgUp`/`PgDn`/`Espaço` (uma tela) e `Home`/`End`. A roda também rola enquanto a página seguinte carrega.
- Qualquer tecla ou clique durante a carga **interrompe** e mantém a página anterior.

### Endereços

- `https://`, `http://`, `about:` e `file:`. Um host sem esquema tenta HTTPS e cai para HTTP se falhar.
- Caminhos DOS (`D:ARQ.HTM`, `C:\...`) viram `file:`; `.htm`/`.html` renderizam, imagens abrem como figura e o resto aparece como texto.
- `javascript:`, `mailto:` e `tel:` não navegam; `data:` funciona em imagens.
- Redirecionamentos 3xx (com `Location`) até 8 saltos.
- HTTP/1.1 com *chunked* e `gzip`/`deflate`. Sem cookies, sem POST de formulário (só GET), sem *download* para disco, sem proxy, sem autenticação HTTP.

### Busca

Palavras na barra de endereço (ou depois de `BROWSER` no prompt) viram busca quando têm espaço ou são um termo solto sem ponto/dois-pontos/barra. Prefixos:

| Na barra | Busca |
|---|---|
| `gato preto` ou `d gato preto` | DuckDuckGo (`html.duckduckgo.com`, sem JavaScript) |
| `g google` | Google |
| `b gato preto` | Bing |
| `i gato preto` | Imagens: grade de miniaturas do Bing |

O Google só responde a navegadores que rodam JavaScript e o DuckDuckGo às vezes pede um desafio anti-robô, que este navegador não mostra. Quando um recusa, a busca passa para o seguinte (Google → DuckDuckGo → Bing), com um aviso no topo. Links de saída dos buscadores (`/l/?uddg=`, `/url?q=`, `/ck/a?u=`) vão direto ao destino. Na busca de imagens (24 resultados), a miniatura abre a imagem original (ou a cópia do Bing, se a original não abrir); o nome embaixo abre a página de origem. O YouTube vira uma página simples com busca, lista de vídeos e miniaturas; o vídeo não toca.

### HTML, CSS e JavaScript

Layout com caixas (`display` inline, block, flex e none) e quebra de linha. Tags suportadas incluem `p`, `br`, `hr`, `h1`–`h6`, `pre`, `blockquote`, listas (`ul`/`ol`/`li`/`dl`), `table`/`tr`/`td`, `form`, `a`, `b`/`strong`, `i`/`em`, `u`, `code`, `img`, `input`, `title` e blocos (`div`, `section`, `header`, `footer`, `nav`, `figure`, `center`…).

- Sem `float`, posicionamento, `iframe` (`frameset` não é tratado), `meta refresh` ou detecção de charset (UTF-8 com queda para Latin-1).
- Tabelas com colunas medidas, fundo, borda e alinhamento vertical.
- CSS: seletores de tag, `.classe`, `#id`, descendente e filho, listas por vírgula e especificidade; `var(--x)`, `@media`, cores `rgb()`/`hsl()`; `color`, `background(-color)`, `font-weight`, `text-decoration`, `display`, `width`/`height` e `style=""`. Até 24576 regras, 128 folhas, 512 KB por folha, 2 MB no total.
- JavaScript interno (`js.c`), pequeno: `var`/`let`/`const`, `if`/`else`, `while`, `return`, aritmética, strings, `alert()`, `document.getElementById()` e `el.style`/`innerHTML`/`innerText`, até 16 scripts. Com o botão **JS** (ou `SET BROWSERJS=1`) os scripts rodam no `JS.EXE` (SpiderMonkey) sobre um DOM simulado (`brdom.js`), com eventos de carga e timers, e o DOM resultante vira a página (até 48 scripts de 3 MB).
- Imagens: PNG, JPEG, GIF e ICO via `IMG.DLL`, no máximo 64 por página, reduzidas a 800 px por lado. Todas as imagens do documento são baixadas (sem *lazy loading*).
- Formulários: só `input` de texto e botão de envio, sempre por GET; até 4 formulários e 96 campos.

### Cache e conexão

Páginas e figuras vão para `Z:\temp\browser\<host>\HHHHHHHH_caminho.web` (nome longo; sem `Z:`, `D:\temp\browser`); não há validade nem limite total, e a entrada é conferida pelo URL para evitar colisão. **Recarregar** ignora e regrava o cache. O corpo máximo é 4 MB.

A conexão com o servidor fica aberta durante a página e é reaproveitada pelas figuras do mesmo host; é fechada no fim.

### TLS

TLS 1.3 com `TLS_AES_128_GCM_SHA256` (ou TLS 1.2 com ECDHE-AES128-GCM quando o servidor não aceita 1.3), X25519/P-256, SNI e ALPN `http/1.1`. A cadeia é validada contra 121 raízes embutidas, com nome, validade, assinatura do servidor (RSA-PSS ou ECDSA P-256) e assinatura de cada elo (RSA PKCS#1 ou ECDSA P-256/P-384). Se a validação falhar, a página ainda carrega e o status mostra `HTTPS, certificado NAO verificado: <motivo>`.

### Limitações

Sem `float`/posicionamento, sem cookies, sem POST, sem download, sem abas, sem `iframe`, sem animação; o JavaScript completo só pelo `JS.EXE`. O Google costuma recusar; o DuckDuckGo pode pedir captcha. Para a web moderna há o port do Firefox (`FIREFOX.EXE`, veja `src13/firefox/README.md`) e o Chrome pelo `WINE.DLL`.

## Fontes e imagens

### Fontes avançadas (`FONTADV.EXE`)

Abre pelo menu Iniciar → Configurações → **Fontes avançadas**, ou direto:

```text
D:
SODOS\FONTADV.EXE
```

A lista é fixa: quatro faces de `D:\SODOS\FONTS` (`NOTOSANS.TTF`, `NOTOSERF.TTF`, `NOTOMONO.TTF`, `SANSCOLL.TTF`). Mostra nome, nome completo, versão, copyright, marca e a licença (SIL OFL 1.1), e desenha a frase digitada.

- `↑`/`↓` troca a fonte; `PgUp`/`PgDn` (ou os botões `-`/`+`, de 2 em 2) mudam o tamanho de 8 a 64 px.
- O campo de texto aceita a frase a desenhar.

O rasterizador (`fonts/ttfrast.c`) lê `cmap` formato 4, `glyf`/`loca` (contornos simples e compostos), `hmtx` e o `head`, achata as curvas quadráticas e gera alfa de 8 bits em 2× com média 2×2. Não há *hinting* nem *kerning*; o preenchimento é par-ímpar.

O projeto WPF em `fonts/FontesAvancadas/` é o protótipo de desenho da janela, que roda no Windows, não no SO. `utils/getfonts.sh` baixa as fontes Noto e `utils/scan_font_lic.ps1` lê a licença do TTF.

### Imagens (`IMAGEVW.EXE`)

Abre pelo desktop (clique numa imagem ou miniatura) ou pela linha de comando:

```text
D:
IMAGEVW D:\USER\DEFAULT\DESKTOP\LOGO.PNG
```

Ajusta a imagem ao tamanho da janela, com transparência. Zoom pela roda, por `+`/`-`/`0`/`1` e pelos botões; pan arrastando ou pelas setas. `Esc`, `q` ou o `x` fecham. Formatos: PNG (não entrelaçado), JPEG (inclusive progressivo), GIF (primeiro quadro) e ICO, pela `IMGBIG.DLL` (até 3840 px de lado). Limite de 48 MB por arquivo; sem EXIF nem animação. **BMP não é decodificado** — o desktop lista `.BMP`, mas o visualizador mostra apenas "não foi possível abrir".

Miniaturas do desktop: `c_compiler/build/mkthumb` (host) gera `NOME.THM` = `"THM1"` + largura/altura em 16 bits + RGBA, lado maior 48 px.

## Vídeo

`VIDPLAY.EXE` (clique num vídeo do desktop) reproduz **MJPEG e RGB** dentro de **AVI**, **MOV** e **MP4**, além de uma sequência de JPEG. Não há som.

| Controle | Ação |
|---|---|
| `Espaço` | Pausa / continua |
| `←` / `→` | Quadro anterior / seguinte |
| `Home` | Primeiro quadro |
| `Esc` / `q` / `x` | Fecha |

Até 8000 quadros por arquivo, decodificados pela `IMGBIG.DLL`. Amostras em `content/`: `SAMPLE.AVI` (MJPEG 8×8, 3 quadros) e `SAMPLE.MP4` (JPEG, 3 quadros).

Não suportados pelo `VIDPLAY` (o player mostra o motivo na janela): H.264 (`avc1`/`avc3`), HEVC (`hvc1`/`hev1`), MPEG-1/2, MKV/WebM, WMV/ASF, FLV e áudio. Para esses existe o **MPLAY** (pasta `VLC/` na raiz, com FFmpeg): MP4, MKV, AVI, WebM, MOV, TS, FLV, OGG, MP3, FLAC e WAV, com som, volume e saltos. O decodificador H.264 em `utils/h264.c` (High 4:2:0, CABAC, I/P, *deblocking* apenas em luma) é um trabalho em andamento, testado no host por `utils/h264test.c` e **não integrado** ao player.

## Depuração e diagnóstico

### Serial e logs

O kernel escreve em COM1 (115200 8N1) com prefixos como `[kernel]`, `[net]`, `[mod]`, `[httpd]`, `[visual]`, `[mouse]`, `[xhci]`, `[exc]`, `[mm]`, `[smp]`, `[kt]`, `[vt]`, `[hang]`, `[wine]`, `[vmem]`, `[audio]`, `[mic]`, `[temp]`, `[troca]`, `[fsdrv]` e `[bootpak]`. Uma cópia vai para `\LOG\SERIAL.LOG` (os primeiros 192 KB do boot e o último 1 MB, em anel); o resumo do boot fica em `\LOG\BOOT.LOG`.

| Alvo | Onde fica |
|---|---|
| `make run-log` | `qemu_serial.log` + `qemu.log` (trace de `cpu_reset`, `guest_errors`, `int`) |
| `make run-log-stdio` | terminal + `qemu_serial.log` (linha a linha, via `tee`) |

O `make run-log` apaga os logs anteriores e usa `-no-reboot -no-shutdown`; feche o QEMU para o arquivo ser descarregado por completo.

### Exceções

Uma exceção imprime na serial e na tela: vetor, código de erro, `RIP`, `RSP`, `RBP`, `CS`, `SS`, `DS`, `EFLAGS`, `CR2`, seis palavras da pilha e um *backtrace* de até 8 quadros por `RBP`, seguido do anel de trace (64 eventos) e `hlt`. Antes da tela, o kernel grava o mesmo relatório (com o RIP como `MODULO+0xdeslocamento` e a lista de módulos) em `CRASH.LOG`: primeiro em `D:`, senão na unidade do `.EXE` que estava rodando, em `U:` e por último em `Z:`. Programas que registram `sigaction` (libc x64) recebem a falha como sinal em vez de parar o SO.

### Comandos úteis

```text
free      heaps e maior bloco livre
df        espaço do FAT
dstat     último acesso ATA
dlls      módulos carregados, base, tamanho e referências
```

### Pelo HTTP

`GET /win/printscreen` devolve a tela em BMP (útil para depurar o desktop sem teclado); `/win/windows`, `/win/mouse/coord` e `/win/execute?cmd=...` permitem inspecionar e operar a máquina de fora.

### Problemas comuns

| Sintoma | Causa provável |
|---|---|
| `Bad command or file name` | O `.EXE` não está em `D:`; rode `make disk-files` com o QEMU fechado |
| `D:` não monta no boot | `disk.img` sem partição FAT12/16; rode `make format-disk` |
| `fdisk create` recusa o tipo | Use `6`/`06`, não `0x06` |
| `dir` funciona e `HELLO` não | Faltam `LIBC.DLL`/`KERNEL.IMP` ou o `.EXE` é de outra pasta |
| Navegador sem rede | A placa (virtio-net, ou `NIC=ne2k_pci`) e o `hostfwd` só existem com `make run`; IP fixo `10.0.2.15` |
| `make disk-files` apaga arquivos | O QEMU estava aberto; feche e repita |
| Vídeo não abre | Codec não suportado (H.264/HEVC/MPEG-1/2) |
| Imagem BMP não abre | `IMG.DLL` não decodifica BMP |
| Tela preta no VirtualBox | Desmarque EFI e use BIOS; veja [TESTAR_ISO.md](src13/TESTAR_ISO.md) |
| `make debug` falha | Alvo antigo que liga um subconjunto do kernel; use `make` + `run-gdb` |

## Limitações conhecidas

- **Proteção de memória limitada**: tudo roda em ring 0, sobre a identidade de 4 GB. Há memória virtual com reserva, commit e proteção para os EXEs do Windows (a partir de 1 TB), espaço de endereços próprio (PML4) na janela baixa de 0 a 10 MB para EXE de base fixa e guarda do ponteiro nulo; fora disso um programa pode escrever na memória de outro. Programas de janela e threads sem o BKL são preemptados; um laço infinito num programa de texto, ou dentro do kernel com o BKL, trava a máquina. O kernel roda numa CPU por vez (BKL).
- Sem exFAT nem partições estendidas; GPT só no NVMe; NTFS só leitura; passar de uma unidade FAT16 para outra relê a FAT do disco.
- O cliente TCP antigo (`k_tcp_*`) é uma conexão por vez; os soquetes `k_sock_*` vão até 1000. Sem IPv6 ou soquetes UDP genéricos.
- O som precisa de `SET AUDIO=1` (sem ele o Firefox usa uma saída nula); sem disquete; discos sem DMA nem interrupção (NVMe por polling, um comando por vez).
- **USB**: mouse, teclado (boot), pendrive (mass storage bulk-only), webcam UVC e microfone num controlador xHCI, nas portas do PC ou atrás de hubs USB 2; sem hubs USB 3. O touchpad I2C HID (ELAN, achado pelo ACPI) funciona.
- A interface antiga de pastas (`k_dir`) entrega nomes de até **31 caracteres** (mais longos chegam como o apelido 8.3; `k_dir_long` dá o nome inteiro); arquivos de `make disk-files` são copiados em maiúsculas.
- **Sem controle de acesso**: o HTTP da porta 8797 executa comandos sem autenticação.
- **Ctrl+Alt+Del** (`kernel/hang.c`): fora da tela 1 vai para o `Ctrl+F1`; na tela 1 reinicia (pulso do 8042, porta `0xCF9` ou triple fault, nessa ordem). Se o mundo (CPU0: shell, WIN, telas) está há 1,5 s sem ler o teclado, uma thread em outra CPU antes tira fotos de todas as CPUs por NMI (RIP, registros, pilha), junta o dono do BKL, as threads, as telas, a trava do disco e o final do log serial e grava `D:\LOG\HANG.LOG`. Se a tela 1 não vier e responder em 5 s (ela é forçada pela interrupção do timer da CPU0 quando o teclado não basta; uma tela presa ao fundo fica parada até o `Ctrl+F` dela), as outras CPUs são congeladas, o log é gravado sem travas e o PC reinicia. Um segundo `Ctrl+Alt+Del` no meio disso reinicia na hora. `smp travar laco|cli|bkl [s]` trava de propósito para testar. O comando `reboot` também existe. `shutdown` usa só as portas do QEMU/Bochs (`0x604`, `0xB004`) e não desliga um PC real; **Desligar** no menu Sair do WIN faz ACPI S5 de verdade (lê a FADT e o `_S5_` do DSDT).
- `IMG.DLL` não decodifica BMP, embora o desktop aceite `.BMP`.
- `make debug` está defasado em relação ao kernel atual. `make iso-grub` carrega esse kernel por Multiboot2.
- O stage 2 ainda carrega `app.bin` em `0x58000` por compatibilidade, mas o kernel de 64 bits ignora esse aplicativo de 32 bits.

## Mapa das pastas

Caminhos relativos a `src13/`, exceto a primeira linha:

| Pasta ou arquivo | Conteúdo |
|---|---|
| raiz | `README.md`, `README.pt-BR.md`, `LICENSE` (GPLv3), `.git`; `develop/` (ferramentas que rodam em qualquer versão: AGENT2, CURL, PONTE, MAKE, PLAY, FFMPEG...), `install/` (listas por componente e `install.sh`), `setup/` (`SETUP.EXE`, o instalador gráfico), `VLC/` (MPLAY), `tools/` e `docs/` (imagens) |
| `kernel/` | `kmain`, boot (BIOS, Multiboot e `efistub`), linker, IDT/ISR/IRQ/PIC, memória (`mm`, `vmem`, `vspace`), escalonador e SMP (`sched`, `smp`, `kthread`), loader SOX e ELF, exports, `wine`, `troca`, `bootpak`, `hang`/`reboot`, `thermal`, `clip`, `vt`, `rec`, `audio`, `mic`, `i2chid` (touchpad), `nvme`, o USB pelo xHCI (`xhci.c`: mouse, teclado, pendrive, webcam, microfone) e o driver ATA (`disk.h`) |
| `fs/` | FAT12/16 com nomes longos, partições MBR, unidades, `Z:` e os drivers de sistema de arquivos em DLL (`fat`, `partition`, `drives`, `files`, `fsdrv`) |
| `net/` | virtio-net, NE2000, RTL8125, WiFi (RTL8852BE, WPA2), ARP/IPv4/ICMP/UDP/TCP/DNS/DHCP, o HTTP da porta 8797 e o PNG do printscreen |
| `video/` | Desktop, janelas, mouse, cursor, fonte VGA, o modo gráfico, drivers de placa (`gpu.c`), console (`fbcon.c`), PrintScreen (`prtscr.c`) e fontes TrueType do WIN (`wfont.c`) |
| `shell/` | Comandos do prompt (`cmd_*.c`) e `cmd_shutdown.asm` |
| `disks/` | `mount`, `dir`/`cd`/`md`/`rd`, `cat`, `fdisk`, `format`, `copy`, `move`, `disks`, `df`, `dstat` |
| `drivers/` | DLLs carregados pelo kernel: `fat32`, `ntfs` (só leitura), `audio` (HD Audio), `virtgpu`, `amdgop`, `gputest`, `linkext`, `rec` |
| `wine/` | `WINE.DLL`: loader e API do Windows para EXE x64 (`SET WINE=1`) |
| `wsl/` | `WSL.EXE`: Ubuntu do WSL2 lido do SSD numa VM AMD-V/VT-x |
| `firefox/` | Port do Firefox: camada de plataforma, patches, build e docs (o upstream vai para `vendor/`, fora do git) |
| `qemu/` | Port do QEMU (TCG) para rodar dentro do SODOS |
| `dart/` | Port do Dart 3.13 (e do Flutter web) |
| `git/` | `GIT.EXE` nativo |
| `mc/`, `top/`, `wifi/` | `MC.EXE`, `TOP.EXE` (CPU, processos, memória, vídeo, temperatura) e `WIFI.EXE` |
| `cmd/`, `cobra/`, `testris/` | `XCOPY.EXE`, o jogo da cobrinha e um Tetris com `GUI.DLL` |
| `libs/` | Libs do port híbrido: `posix-lite` (`POSIX.DLL`), `term` (`TERM.DLL`, curses), `glib`, `dso` (`.so`) |
| `usb/` | `START.BAT` do pendrive |
| `firmware/` | Firmware de terceiros (`amdgpu/`, com licença) |
| `tools/` | Ferramentas do host: `mkpak` (SODOS.PAK), `dirfs`, `qprof`, `mkfont16`, `mkicons`, `mkversion`, `grub-entry`, `real-setup` |
| `docs/` | Notas técnicas: AUDIO, MIC, CONTROLE, CLAUDE-SODOS, DISCOS, GPU, VIDEO, UI, WIDGETS, TROCA, RIT, LIMPA, RAIZ-D |
| `shell.h` | API do prompt, na raiz, para `shell/` e `disks/` |
| `c_compiler/cc/` | Compilador (`lex`, `pp`, `parse`, `gen`, `type`) |
| `c_compiler/link/` | Ligador SOX/COBJ |
| `c_compiler/lib/` | libc |
| `c_compiler/include/` | Headers (`so.h`, `stdio.h`, `gui.h`, `img.h`, `tls.h`) |
| `c_compiler/gui/`, `img/`, `tls/`, `browser/` | DLLs e o navegador |
| `c_compiler/agent/`, `llama/`, `tests64/`, `out/` | Agente de IA, `LLAMA.EXE`, testes do `-m64` e os binários gerados |
| `c_compiler/examples/` | `hello`, `calc`, `mathx`, `dynload`, `https`, `command`, `httpd`, `vmain`/`vec` |
| `c_compiler/tools/soxrun.c` | Executa SOX no Linux |
| `c_compiler/tests/` | `t_basic`, `t_io`, `t_pp`, `t_cpp`, `t_crypto` |
| `fonts/` | Rasterizador TTF, `FONTADV`, fontes de exemplo e o protótipo WPF |
| `utils/` | Programas do sistema: `explorer`, `notepad`, `taskmgr`, `winmenu`, `temas`, `play`, `hdaverb`, `webcamv`, `troca`, `pendrive`, `disksync`, `image_view`, `videoplay`, `mkthumb`, `h264*`, `getfonts.sh` e outros |
| `content/` | Arquivos que viram ícones do desktop (e as amostras de vídeo) |
| `DOCUMENTACAO.md` | Notas antigas de portas, IDT e mapa de memória do núcleo de 32 bits |
| `TESTAR_ISO.md`, `VIRTUALBOX_SETUP.md`, `CONFIGURACAO_VBOX.txt` | Como testar a ISO e configurar a VM |
| `readme.txt`, `exemplo.md`, `teste.txt`, `history.log` | Arquivos embutidos no `C:` (o `readme.txt` é o que o Bloco de notas abre) |

## Licença

O repositório traz a GNU GPLv3 em `LICENSE`, na raiz. As fontes em `src13/fonts/ship/` são SIL Open Font License 1.1 (veja `OFL.TXT`).

## Fluxo curto

1. `cd src13`
2. `make -C c_compiler all`
3. `make format-disk && make disk-files`
4. `make run`
5. No prompt: `D:` e depois `HELLO`, ou `win` e o menu Iniciar
6. Para um fonte novo já em `D:`: `CC MEUAPP.C` e `MEUAPP`
7. Para ver o desktop de fora: `http://127.0.0.1:8797/win` e `/win/printscreen`
