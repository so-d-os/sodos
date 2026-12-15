# WSL no SODOS (`WSL.EXE`)

O "WSL2" do SODOS. Ele lê o Ubuntu do WSL2 direto do SSD do Windows e sobe
esse mesmo Ubuntu numa máquina virtual (AMD-V ou Intel VT-x), usando o kernel
do próprio WSL.

```
WSL list                    distros e kernel achados nas partições NTFS
WSL info                    detalhes da distro (vhdx, ext4, os-release)
WSL ls /home                lista uma pasta do Ubuntu
WSL cat /etc/os-release     mostra um arquivo
WSL cp /home/eu/a.txt D:\A.TXT   copia do Ubuntu para o SODOS
WSL run                     sobe o Ubuntu (bash como root no console)
WSL novo [GB]               disco persistente em D:\APPS\VM (o 1o run instala o Debian)
```

Use `-d NOME` para escolher a distro (prefixo do nome da pasta, por exemplo
`-d {b4b8`). `exit` no bash desliga a VM e volta ao prompt do SODOS;
**Ctrl+]** encerra na hora.

O console é um terminal `TERM=linux` (`wsl/vmm/term.c`): cores ANSI, cursor,
apagar e rolar, UTF-8 para CP850 e setas/F1-F12/Home/End/PgUp/PgDn. Enquanto a
VM roda, o teclado fica "cru" (`k_kbd_raw`): Ctrl+C e as outras Ctrl+letra vão
para o Linux em vez de parar o `WSL.EXE`. Com a saída desviada (WIN, API), as
sequências são retiradas e só o texto passa.

## Imagem própria (PC sem Windows)

Num PC só com Linux (sem NTFS) o WSL usa a distro **SODOS-Debian**, em
`D:\APPS\VM\`, a pasta da VM no disco do sistema (`SET WSLDIR` muda a pasta;
`D:\WSL\`, a antiga, vale se só ela tem a imagem), que vira a padrão quando existe.

### Disco persistente (o padrão do STARTUP.BAT)

```
D:\APPS\VM\DEBIAN.TAM     "SODOS-DISCO MB PARTE_MB": tamanho do disco (WSL novo)
D:\APPS\VM\DEBIAN.000...  o disco, em partes de 128 MB, criadas quando o Linux grava
D:\APPS\VM\VMLINUZ        kernel (o do WSL2)
D:\APPS\VM\INITRD.IMG     busybox, mke2fs e openssl: sobe o Debian do disco ou o instala
```

O `utils/STARTUP.BAT` baixa da release `distribution` só o `WSL.EXE`, o
`VMLINUZ` e o `INITRD.IMG` (uns 22 MB) e roda `WSL novo` (disco de 16 GB;
`WSL novo 24` para 24 GB). O Debian não vai na release: no primeiro `WSL run`
(ou `SET WSL=1`) o initrd vê o disco vazio e instala pela rede do NAT, uns
1,5 GB:

1. formata o ext4 (`SODOSWSL`);
2. baixa do Docker Hub a imagem pública `rust:1-trixie` (Debian 13 com gcc 14,
   make, git, curl e Rust) camada por camada, com os whiteouts do Docker. O
   `wget` do busybox vai pelo `openssl` do initrd, que confere o certificado
   (o TLS interno do busybox falha com o Docker Hub: "bad MAC"); o digest do
   manifesto fica fixo no initrd (`build-initrd.sh`) e cada camada confere
   pelo sha256;
3. instala o resto pelo `apt` (clang/lld, Node, cbindgen, nasm, cmake, meson,
   mtools, gcc-multilib, python3...; o apt confere as assinaturas) e o Rust
   nightly com `rust-src` pelo `rustup` da imagem;
4. põe o `sodos-init`, o `sodos-agent` e o busybox, e sobe o sistema.

Cada passo deixa marca em `/.sodos-instalacao`: se a rede ou a VM cair, o
próximo `WSL run` continua dali. `/etc/sodos-imagem` diz de quando é a
instalação e de que camadas.

O que o Linux grava fica: o `WSL.EXE` grava os blocos de 2 MB alterados nas
partes no FLUSH do virtio (o journal do ext4 pede a cada poucos segundos), a
cada 64 MB sujos e no fim da VM. Parte que falta lê zeros, então o disco só
ocupa no D: o que já foi gravado (o `WSL list` mostra quantas partes e quantos
MB). Com o D: cheio, o Linux vê erro de disco. Os blocos lidos ficam em RAM
até metade do `-w` (512 MB por padrão).

Gerar o initrd e o kernel (no WSL2 deste Windows):
`sh wsl/scripts/build-initrd.sh` (saída em `wsl/build/image`; `IMAGEM=` outra
imagem do Docker Hub, `PACOTES=` outra lista). Para testes, `-c
"sodos.imagem=debian:trixie sodos.pacotes=python3,iproute2"` no `WSL run`
troca a imagem e os pacotes de uma instalação nova.

### Imagem pronta (só leitura)

```
D:\APPS\VM\DEBIAN.000, .001...  ext4 em partes (sem DEBIAN.TAM), ou DEBIAN.IMG
```

A imagem do `build-image.sh` (abaixo) ou do `nova-imagem.sh`. O que a VM grava
fica na camada em RAM e some no fim.

**Partes.** O `k_fsize` do SODOS devolve `int` (arquivo < 2 GB) e o 9p grava
o arquivo inteiro de uma vez, então a imagem pode vir em partes `DEBIAN.000`,
`.001`... (até 1000; cada uma menos a última com tamanho múltiplo de 2 MB). O
`WSL list` mostra quantas são. `/etc/sodos-imagem` na VM diz de quando é a
imagem e o que ela tem.

**Imagem com as ferramentas de compilação** (gcc 12, binutils, libc6-dev,
make, nasm; feita em 26/11/2026). A camada de escrita some a cada boot, então
o que se instala na VM não fica. Para levar o que está na VM para uma imagem
nova, sem rede:

```
sh /d/SOURCE/SODOS/src13/wsl/scripts/nova-imagem.sh /d/WSL/NOVA
```

Ele extrai o `D:\WSL\FERRAM.TGZ` se faltar o gcc, congela o `/`
(`fsfreeze`), copia o `/dev/vda` em partes de 128 MB para a pasta, confere o
sha256 de cada parte relendo pelo 9p e copia `VMLINUZ` e `INITRD.IMG`. Uns
2 a 5 minutos. Para testar sem mexer no serviço, numa VM à parte (em outra
CPU, sem rede, desliga sozinha):

```
command D:\WSL.EXE run -D D:\WSL\NOVA -n -p 6 -t 180 -a "sodos-wsl:~#" -x "sh //d/TEMP/TESTE.SH\n"
```

O `TESTE.SH` grava o resultado num arquivo em `/d/TEMP` e termina com `sync`
e `/usr/local/bin/busybox poweroff -f`. Pelo `sh /d/WSL/SODOS`, escreva
`//d/...` dentro do `-x`: o script troca `/d/x` por `D:\x`, mas não `//d/x`.

Para usar: mover as partes para `D:\WSL` (o serviço com o `DEBIAN.IMG` não é
afetado) ou `SET WSLDIR=`, depois `SET WSL=0`, esperar o `WSL status` dizer
"servico parado" e `SET WSL=1`. O `SET WSL=1` só sobe o serviço quando o
valor muda, então ele não pode vir antes de o antigo parar. A PONTE faz essa
troca sem depender da VM. Para outros pacotes: `apt-get install` na VM (lista e cache em
`/tmp`, porque a camada é de 512 MB), depois `nova-imagem.sh` de novo.
Recriar do zero num Debian 12: `build-image.sh` (abaixo), que já inclui as
ferramentas e grava em partes.

Gerada sem root por `sh wsl/scripts/build-image.sh` (Linux Debian 12 com o
mesmo kernel; `MB=` tamanho; `OUT=` outra pasta; sai em partes de 128 MB,
ou `PARTS=0` para um `DEBIAN.IMG` só, menor que 2048 MB porque o `k_fsize`
do SODOS é `int`; já vem com gcc, binutils, libc6-dev, make, nasm e
e2fsprogs). No Ubuntu do WSL2 (sem `/boot`) use o kernel do próprio WSL:
`KIMG="/mnt/c/Program Files/WSL/tools/kernel" sh wsl/scripts/build-image.sh`
(virtio e 9p vêm embutidos nele; a chave do Debian, o busybox e o cpio vêm
por `apt-get download` em `~/wsltools`). O script desempacota os pacotes com
`mmdebstrap --mode=chrootless --variant=extract` dentro do `fakeroot`, grava
o ext4 com `mke2fs -d` num `unshare -r` e termina a instalação (`dpkg -i`)
num boot da própria imagem no QEMU. O init é `/sbin/sodos-init`: monta
`/proc` etc., carrega o `virtio_net`, configura a rede pelo `sodos.ip=` da
linha do kernel e roda o bash no console.

`WSL list/info/ls/cat/cp/run` usam a imagem; `-d NOME` escolhe uma distro do
Windows. `wsl --list [--verbose]` (sintaxe do `wsl.exe` do Windows) responde
em UTF-16LE, como o original. A imagem é lida em blocos de 2 MB guardados em
RAM alta; o que o Linux grava fica na camada em RAM, como no vhdx.

## Ao fundo: SET WSL=1, WSL exec e o bash do Claude Code

`SET WSL=1` sobe `WSL.EXE run --service` na tela **Ctrl+F10**: a VM fica
ligada, o console do Linux aparece no Ctrl+F10 (o `exit` do bash só abre
outro) e `SET WSL=0` desliga. Comandos de qualquer tela ou programa:

```
WSL exec uname -a          roda no Linux e devolve a saída e o código
WSL status                 serviço, agente e a serial de comandos
D:\WINE\BIN\BASH.EXE -c "cmd"   o mesmo WSL.EXE com o nome BASH.EXE: o bash
                           do Claude Code (-c, -l, -lc, --login)
```

Se o serviço não estiver ligado, o primeiro `WSL exec`/`BASH.EXE` faz o
`SET WSL=1` e espera o Linux subir (~8 s no QEMU). Por dentro: o kernel
guarda a caixa de comandos (`wslbox.h`, memória `k_malloc_shared`) no
registro de nomes (`k_svc_set "WSL"`); a thread da CPU da VM passa os
pedidos pela segunda serial (ttyS1, `vmm/chan.c`) ao
`/usr/local/sbin/sodos-agent` (Python) da imagem, que roda `bash -c` e
devolve stdout, stderr e o código. Ainda sem o D:/Z: dentro do Linux: o
comando roda em `/mnt/<unidade>/...` (a pasta atual do SODOS).

**Só a imagem SODOS-Debian tem o agente.** Sem `D:\APPS\VM\DEBIAN.000` (ou
`DEBIAN.IMG`), `VMLINUZ` e `INITRD.IMG`, o `SET WSL=1` sobe a distro do
Windows (NTFS) só como console: o agente nunca diz READY. O `WSL exec` e o
`BASH.EXE` agora dizem isso na hora (antes esperavam 120 s cada um). Num PC
com Windows a imagem também precisa estar na pasta: ela não sai do NTFS.

**O bash do Claude Code sem a VM**: o `D:\WINE\BIN\BASH.EXE` pode ser o
busybox-w32, um programa do Windows que o WINE.DLL roda no próprio SODOS e que
enxerga o `D:` direto (`wine/docs/09-bash.md`). Com ele, o que vem abaixo só
vale para o `D:/WSL.EXE exec "..."`, que continua sendo o caminho para o gcc,
o make e o python3 do Linux. `COPY D:\WSL.EXE D:\WINE\BIN\BASH.EXE` volta ao
bash da VM.

**O bash do Claude Code no WINE.DLL** (`wine/dll/bashbox.c`): quando um
programa do Windows abre o `bash.exe` (o WSL.EXE com esse nome) e o serviço
está ligado ou pedido (`SET WSL=1`), o WINE.DLL não roda o `BASH.EXE`: uma
thread do próprio processo faz o mesmo pedido à caixa e escreve a saída no
pipe enquanto o comando roda. Antes o `BASH.EXE` ocupava a tarefa principal
do processo (só ela faz `k_exec`) até o fim do comando; qualquer outro
`CreateProcess` (git, o `rg` do Grep, outro bash) esperava a vez e desistia em
60 s com `ERROR_NOT_SUPPORTED`, o "ENOTSUP ... uv_spawn" do Claude Code.
Agora até 8 comandos correm juntos (vagas da caixa) e o `TerminateProcess`
do pai (tempo esgotado, Esc) manda o agente matar o comando.
O agente das imagens até 27/11/2026 não matava nada no `K`: ele nasce com
`&` do `sodos-init`, o SIGINT fica ignorado e os filhos herdam; o de agora
volta o SIGINT ao padrão nos filhos e, se o comando não sair, manda SIGTERM
(2 s) e SIGKILL (mais 3 s). Imagens velhas: refazer com o `build-image.sh`.
`SET WINE_BASHBOX=0` volta ao `BASH.EXE` na tarefa principal. Teste:
`wine/tests/bashpar.c` (`BASHPAR.EXE`: um bash lento, um rápido que volta
antes dele e um morto pelo `TerminateProcess`).

### As unidades do SODOS no Linux (virtio-9p)

O `WSL.EXE` tem um servidor 9P2000.L (`vmm/p9.c`, virtio-9p, tag `sodos`):
o `sodos-init` monta em `/mnt/sodos` e cria `/mnt/d`, `/mnt/z`, `/mnt/u`...
(uma por unidade montada), como no WSL. Leitura, escrita (o arquivo aberto
fica em RAM e vai inteiro ao disco no close/fsync, porque o `k_fsave` grava
o arquivo todo), criar, apagar, renomear, `mkdir`/`rmdir`, `df` e `git`
funcionam. Datas são as do FAT (sem mudar mtime), dono root, sem links.
O FAT não guarda o bit x: arquivo sem extensão no nome (`link64`,
`relaoculta`, `build/cc`) aparece como 0755, o resto como 0644, e o `chmod`
não muda nada. Os repositórios usam `core.filemode=false`, então o git não vê
diferença de modo.
O `BASH.EXE` traduz caminhos do Windows no comando: `D:\WINE\TEMP` vira
`/d/WINE/TEMP`, como no Git Bash (o Claude Code passa caminhos assim).
`BASH.EXE --version` responde na hora, sem subir a VM: o Claude Code confere
o shell assim, com 1 s de prazo.

O Claude Code 2.1.3xx só aceita como shell um caminho com `bash` em
minúsculas, vindo de `CLAUDE_CODE_SHELL` ou `SHELL` (o `CLAUDE_CODE_GIT_BASH_PATH`
só passa a checagem da partida). Sem isso todo Bash dá "No suitable shell
found". O `RODACLAUDE.BAT` faz:

```
SET CLAUDE_CODE_GIT_BASH_PATH=D:\WINE\BIN\bash.exe
SET CLAUDE_CODE_SHELL=D:\WINE\BIN\bash.exe
SET CLAUDE_CODE_USE_POWERSHELL_TOOL=0
SET WINEENV=CLAUDE_CODE_GIT_BASH_PATH;CLAUDE_CODE_SHELL;CLAUDE_CODE_USE_POWERSHELL_TOOL
```

## Como funciona

```
SSD NVMe (cru, só leitura: k_nvme_raw_read)
  └─ GPT → partição NTFS (C:)                       wsl/ntfs.c
       ├─ Program Files\WSL\tools\kernel  (bzImage do WSL2)
       └─ Users\<u>\AppData\Local\wsl\{guid}\ext4.vhdx
            └─ VHDX dinâmico (BAT, blocos)          wsl/vhdx.c
                 └─ ext4 (o / do Ubuntu)            wsl/ext4.c
```

- **Leitura** (`list/info/ls/cat/cp`): NTFS com runlists esparsas e
  `$ATTRIBUTE_LIST`, VHDX v1 e ext4 (extents, 64bit, htree lido como pasta
  linear, dados inline, links). Nada disso grava no disco do Windows.
- **`run`** (`wsl/vmm/`): o SODOS roda em ring 0 com memória em identidade,
  então o próprio `WSL.EXE` executa `VMRUN` (AMD, `vmm/vmm.c` e `svm.S`) ou
  `VMLAUNCH` (Intel, `vmm/vmx.c` e `vmx.S`). A VM é um PC ISA simples, para não
  precisar de ACPI nem de APIC:
  - 8259 PIC, 8254 PIT (tick e calibração do TSC), 16550 em 0x3F8 (console
    `ttyS0`) e CMOS RTC;
  - PCI tipo 1 com uma ponte e um **virtio-blk moderno** (BAR0 MMIO, INTx na
    IRQ 5). O kernel do WSL não tem `VIRTIO_MMIO_CMDLINE_DEVICES`, mas tem
    `VIRTIO_PCI`. O MMIO cai em NPF (EPT violation no Intel) e um decodificador de `mov`
    trata o acesso;
  - paginação aninhada (NPT no AMD, EPT com VPID no Intel) com páginas de
    2 MB. A RAM da VM fica acima de 4 GB (`k_hmalloc`);
  - FPU/AVX trocada com XSAVE com as interrupções do host desligadas e XCR0 da
    VM emulado (XSETBV);
  - no Intel, o SODOS não tem TSS e o VMX exige um: na CPU da VM vai uma cópia
    da GDT com um TSS de 64 bits (a original volta no fim). O VMX fica ligado
    na CPU depois da VM, como o EFER.SVME no AMD.
  - O kernel sobe pelo protocolo de 64 bits (`boot_params`, e820) com
    `nolapic acpi=off nokaslr root=/dev/vda` (com `-s 1`; para `-s N`, veja
    "Várias vCPUs").
- **Rede** (`wsl/vmm/nat.c`): um virtio-net (00:02.0, IRQ 11) ligado a um NAT
  para o IP do SODOS, como o NAT do WSL2. Funciona também no WiFi, porque não
  faz ponte com outro MAC. A VM é 10.0.3.15/24 (pelo `ip=` do kernel, sem
  cliente DHCP); o "roteador" 10.0.3.2 responde ARP e ping; o DNS é o mesmo
  do SODOS (`/etc/resolv.conf` sai de `/proc/net/pnp`). Cada fluxo TCP/UDP, e
  cada eco ICMP, usa uma porta do SODOS entre 30000 e 39999. O kernel desvia
  as respostas para essas portas (`net_tap_*` em `net/net.c`, exportado como
  `k_net_tap_*`). Só IPv4; não aceita conexões de fora para a VM. `-n` sobe
  sem rede.
- **Disco da VM**: as leituras vêm do vhdx. **As escritas ficam numa camada em
  RAM e somem quando a VM termina** (`-w MB`, padrão 512). O `ext4.vhdx` do
  Windows nunca é alterado.
- **init**: o `/init` das distros WSL é o binário da Microsoft (precisa de
  Hyper-V). Por isso o padrão é `/bin/bash`, que antes monta `/proc`, `/sys`,
  `/dev/pts`, `/run` e `/tmp`. O shell PID 1 não é o seu bash: ele roda o bash
  como filho no `/dev/ttyS0` (`setsid -w -c`, com job control) e, quando o bash
  sai, faz `poweroff`. Se o init morresse, o Linux daria "Attempted to kill
  init"; `panic=-1` fica de rede de segurança (panic = reboot = a VM para). Um
  `/init` que seja script (`#!`) é usado como está, e `-i /sbin/init` sobe o
  systemd.

### Várias vCPUs (`-s N`)

`WSL run -s N` (ou `SET WSLOPT=-s N` no serviço) dá N vCPUs à VM, cada uma
numa thread presa a uma CPU do SODOS: a vCPU 0 na do `-p` (ou na última) e a
vCPU i na CPU `p-i`. A CPU0 é do WIN, então N vai até 7 num PC de 8 CPUs, e
o `run` recusa um N que chegaria à CPU0. `-s 1`, o padrão, é a VM de sempre,
com a mesma linha do kernel. Por enquanto só no AMD-V; o VT-x recusa N > 1.

Com N > 1 (`vmm/vmm.c`):

- **APIC local emulado** por vCPU, em xAPIC MMIO (0xFEE00000, decodificado no
  NPF): timer (one-shot, periódico e TSC-deadline, que o CPUID mostra para o
  Linux não calibrar o timer), IPIs fixos e de menor prioridade, físicos ou
  lógicos (flat e cluster), e INIT/SIPI. As APs começam paradas e o SIPI as
  põe em modo real (o SVM com NPT aceita) no vetor do Linux.
- **ACPI só para as tabelas**, em 0xF0000: RSDP, XSDT/RSDT, FADT (não
  "hardware reduced", que tiraria o 8259 e o PIT do Linux), FACS, DSDT com o
  `PCI0` e o `_S5` (desligar pelo PM1a_CNT em 0x604) e a MADT com um APIC
  local por vCPU e **sem IOAPIC**. O kernel do WSL não tem a tabela MP
  (`CONFIG_X86_MPPARSE` desligado), por isso o ACPI.
- O 8259 continua sendo o controlador dos dispositivos e entra só pela vCPU 0
  (LINT0 em ExtINT). A linha do kernel troca `nolapic acpi=off nosmp
  maxcpus=1` por `noapic nr_cpus=N pci=conf1,nomsi,nocrs`. Não dá para usar
  `acpi=noirq` nem `pci=noacpi`: sem a tabela MP, o `acpi_mps_check()` do
  Linux desliga o APIC com eles.
- Os dispositivos (8259, PIT, UART, virtio-blk, `-b`, 9p, rede, canal do
  serviço) ficam atrás de um mutex da VM (`dev_lock`). A vCPU 0 só tenta pegá-lo
  (`trylock`) para o `dev_poll`, e quem termina um acesso acorda a vCPU 0 se
  o 8259 ficou com algo pendente.
- Uma vCPU parada em `HLT` dorme num futex do SODOS. Para acordá-la dentro da
  VM, o `WSL.EXE` manda um IPI do host (vetor 0xF3, o mesmo do reschedule do
  SODOS) à CPU dela. O `svm.S` confere um pedido de "kick" depois do `CLGI`,
  então um pedido não se perde entre a checagem e o `VMRUN`.
- O `svm.S` regrava o `VM_HSAVE_PA` a cada entrada, se a CPU tiver outro, e
  pede um flush do TLB quando troca. Antes ele só mudava ao trocar de CPU,
  e duas VMs na mesma CPU podiam usar a área de outra.
- O CPUID mostra o APIC, o HTT e N processadores lógicos; esconde RDTSCP e
  RDPID (o `TSC_AUX` seria o do host).

Sem NRIP save (o SVM do QEMU TCG não tem), o tamanho das instruções
interceptadas é fixo (CPUID, HLT, RDMSR/WRMSR, XSETBV, MONITOR/MWAIT) e o IOIO
usa o EXITINFO2. O XCR0 da VM é relido do hardware a cada saída: o QEMU TCG
não intercepta o XSETBV.

### Opções do `run`

| opção | padrão | |
|---|---|---|
| `-m MB` | 1024 | RAM da VM (128..65536, acima de 4 GB no SODOS) |
| `-w MB` | 512 | teto da camada de escrita em RAM |
| `-i INIT` | `/bin/bash` | programa init (`/sbin/init` = systemd) |
| `-k CAMINHO` | o do WSL | kernel: caminho no NTFS ou arquivo `D:\...` |
| `-c "params"` | | parâmetros extras do kernel |
| `-p CPU` | a última | CPU do SODOS da vCPU 0 |
| `-s N` | 1 | vCPUs (1..7, só AMD): a vCPU i fica na CPU `p-i` do SODOS (veja abaixo) |
| `-t s` | sem limite | encerra depois de s segundos |
| `-x "texto"` | | digita no console (`\n` = Enter) |
| `-a "texto"` | | espera este texto na saída antes do `-x` |
| `-v` | | mostra portas/MMIO sem dispositivo e o total de saídas |
| `-n` | | sem rede (sem a placa virtio-net) |
| `-D PASTA` | `SET WSLDIR` ou `D:\APPS\VM` | pasta da imagem própria só nesta VM |
| `-b SSD:PART[r]` | | partição de outro SSD como `/dev/vdb`, gravando direto (veja abaixo); `r` no fim = só leitura |

### Disco de verdade para a VM (`-b`)

> **Experimental.** A leitura está testada; a gravação passou nos primeiros
> testes, mas ainda não está validada para uso pesado. O documento completo,
> com o caminho inteiro, os riscos e os testes que faltam, é o
> [`docs/DISCOS.md`](../docs/DISCOS.md).

A camada de escrita fica em RAM (512 MB por padrão) e o `/d` é FAT pelo 9p:
nenhum dos dois serve para um build grande. Com `-b SSD:PARTICAO` uma
partição do Linux de **outro** SSD NVMe vira o `/dev/vdb` da VM, e o que o
Linux grava vai direto para o SSD, sem camada.

**Listar.** Os números saem do `GPTLS` (`develop/DISCO`): o SSD 0 é o do
`D:` e nunca pode ser ligado; 1, 2... são os outros NVMe, na ordem do PCI. O
número da partição é o da GPT, entre colchetes na saída do `GPTLS`, que
também mostra o tipo, o rótulo, o espaço livre e onde o ext4 foi montado por
último. Discos SATA ainda não têm driver (aparecem só no `PCILS`).

**Ligar.**

```
WSL run -b 1:4r          so leitura (o virtio-blk avisa o Linux: ro)
WSL run -b 1:4           leitura e gravacao
SET WSLOPT=-b 1:4        o mesmo no servico (antes do SET WSL=1)
command WSL restart      religa o servico para valer o WSLOPT (ou um WSL.EXE novo)
```

O `WSL.EXE` procura os `k_nvme_part_*` com `k_dl_sym` (kernel build 286 em
diante; sem eles só o `-b` falha) e abre uma **janela** no kernel. O kernel
lê a GPT do próprio SSD, só aceita gravar em partição do tipo Linux (dados
ou swap), recusa o que passa do fim dela e nunca abre o SSD do `D:`. A VM
ganha um segundo virtio-blk (PCI 00:04, IRQ 9): leituras e gravações viram
`k_nvme_part_read`/`_write`, o FLUSH do ext4 vira flush no SSD, e com `r` o
dispositivo anuncia `VIRTIO_BLK_F_RO`. O driver NVMe tem uma trava própria
(`nv_lk`): o `D:` e o SSD de fora nunca usam a fila um do outro.

`WSL restart` roda no SODOS (por isso o `command`: o bash do Claude Code é a
própria VM e cai junto): faz `SET WSL=0`, espera o serviço parar, faz
`SET WSL=1` e espera o agente ficar pronto, tentando de novo se a tela velha
ainda não tinha terminado. No serviço, um `-b` que falha não derruba a VM:
ela sobe sem o `/dev/vdb`. O `SET WSLOPT` vale até o próximo boot; para
ficar, vai no `AUTOEXEC.BAT` antes do `SET WSL=1`.

**Montar** (na VM; some quando ela desliga, monte de novo a cada boot):

```
mkdir -p /mnt/linux && mount -t ext4 /dev/vdb /mnt/linux   # rw
mount -t ext4 -o ro,noload /dev/vdb /mnt/linux             # so olhar, sem journal
umount /mnt/linux                                          # antes de desligar a VM
```

**Riscos, em resumo** (detalhes no `docs/DISCOS.md`):

- É a partição de verdade: neste PC, o `/` do Linux Mint. A VM roda como
  root; trabalhe numa pasta própria (`/sodos-build`). Um `mkfs`/`fdisk`/`dd`
  no `/dev/vdb` apaga o Mint.
- `SET WSL=0`, `WSL restart`, `Ctrl+]`, `-t` e um travamento param a VM
  **sem desmontar**: é como tirar da tomada. Desmonte antes.
- **Uma VM por partição gravável.** Desde o build 287 cada VM tem a sua
  janela, com dono: o kernel recusa abrir uma partição que outra VM já tem
  quando uma das duas grava ("particao ja aberta por outra VM"), e fecha a
  janela de uma VM que morreu sem fechar. Várias VMs só de leitura podem
  dividir a partição.
- Nunca ligue rw a partição de um Linux hibernado (swap com `S1SUSPEND`)
  nem um ext4 montado em outro lugar.
- Ainda não foram testados: volume grande, gravação no `D:` ao mesmo tempo,
  quedas no meio da gravação, a ordem do FLUSH, `TROCA` com a VM montada e o
  Mint bootando depois. Até lá, só dados que dá para refazer.

Testado em 30/11/2026 com o `/` de um Linux Mint (SPCC 1 TB, partição 4):
leitura com `-b 1:4r`, 64 MB gravados em `/sodos-build`, sha256 conferido
numa VM nova e `e2fsck -fn` sem erros. Os scripts ficam em `D:\TEMP\TESTEB`
(`TESTEBW` grava, `TESTEBV` confere numa VM nova).

O serviço (`SET WSL=1`) sobe com a linha fixa `WSL.EXE run --service`; para
dar opções a ele, `SET WSLOPT=-m 2048 -w 1024` antes do `SET WSL=1` (vão
depois das da linha; aspas juntam um argumento: `-c "a b"`). A tela Ctrl+F10
mostra `WSL: SET WSLOPT=...` quando elas valem.

O `-m` vai até 65536 MB. Até 3 GB a RAM fica em 0-3 GB do espaço físico
da VM; o resto vai para 4 GB em diante (os BARs ficam em 0xE0000000). No
SODOS ela vem em pedaços de 1 GB, ou menores até 64 MB se o heap alto
estiver fragmentado, e conta no `SET HIMEM`. Testado com `-m 8192`.

## Requisitos e limites

- CPU AMD com SVM e NPT, ou Intel com VT-x, EPT e controles secundários
  (Core de 2010 em diante). Se o WSL2 roda no Windows, a virtualização já está
  ligada no BIOS.
- O texto do `-x` vai até 1023 caracteres (o buffer dele em `main.c`); para
  mais, use um script na imagem. A linha de comando do SODOS não tem limite
  (BAT.EXE, Command e `k_shell` desde o build 414; a API HTTP desde o 493).
- O Windows num SSD **NVMe**; o SODOS usa o mesmo SSD da partição SODOSHD, ou
  o primeiro NVMe se ela não existir. **BitLocker** não é suportado.
- Um Windows que hibernou ou usou o "Inicialização rápida" deixa o NTFS sujo.
  A leitura costuma funcionar, mas o que mudou depois do último desligamento
  completo pode não aparecer. Se o vhdx avisar "log pendente", o WSL não foi
  fechado direito (`wsl --shutdown` antes de reiniciar resolve).
- Até 7 vCPUs (`-s`), só no AMD; os dispositivos entram todos pela vCPU 0
  (8259, sem IOAPIC nem MSI). Rede só IPv4 de saída.

## Build e teste (no WSL)

```
sh wsl/scripts/build-wsl.sh        # wsl/build/WSL.EXE (+ KERNEL.IMP com os exports novos)
sh wsl/scripts/make-testdisk.sh    # wsl/build/windisk.img: GPT+NTFS com kernel e vhdx busybox
sh wsl/scripts/qemu-test.sh 'D:\WSL.EXE list' \
   'D:\WSL.EXE run -t 60 -m 512 -i /bin/sh -a "#" -x "uname -a; poweroff -f\n"'
```

O `make-testdisk.sh` baixa `ntfs-3g`, `ntfs-3g-dev` e `busybox-static` com
`apt-get download` (sem root) para `~/wsltools`. Também gera
`wsl/build/host_wsl`, que roda os comandos de leitura no Linux contra a imagem.

O teste no QEMU usa KVM com SVM ou VMX aninhado (`-cpu host,+svm` ou
`+vmx`, conforme o host; no Intel, `kvm_intel nested=Y`), o disco de teste
como NVMe e um `disk.img` copiado. A saída da VM vai para
`wsl/build/qemu-serial.log`.

Sem KVM (como na VM do serviço, que não tem `/dev/kvm`), o QEMU roda com
`-accel tcg -cpu max,+svm,+npt` e o SVM emulado, sem NRIP save. Basta para
testar o `-s N`: um `os.img` do `make`, o D: de teste com o `WSL.EXE`, e
`VMLINUZ`, `INITRD.IMG` (um init busybox de teste) e um `DEBIAN.IMG` qualquer
em `/d/\APPS\VM`. Rode `WSL.EXE run -s 3 ...` pela API do SODOS de teste.
Com o QEMU numa VM de uma vCPU, as vCPUs dele se revezam: o teste mostra se
funciona, não se fica mais rápido.

O kernel precisa ser o novo, porque `kernel/nvme.c` ganhou a leitura crua do
SSD inteiro (`nvme_raw_read`, exportada como `k_nvme_raw_read`).
