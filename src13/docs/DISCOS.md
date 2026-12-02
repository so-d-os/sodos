# Outros discos no SODOS: listar, ligar e montar uma partição ext4 do Linux

Este documento descreve como o SODOS enxerga os SSDs NVMe que não são o do
`D:`, como lista as partições deles e como entrega uma partição ext4 do Linux
à VM do WSL, que monta e grava nela. O objetivo foi ter espaço de verdade, em
ext4, para baixar fontes grandes (o Firefox) e compilar dentro da VM.

> **Estado: experimental.** A leitura está testada. A gravação passou nos
> primeiros testes (seção [Testes feitos](#testes-feitos)), mas ainda **não
> está validada** para uso pesado. Leia [Riscos](#riscos) e
> [Testes que faltam](#testes-que-faltam) antes de pôr dados importantes
> numa partição ligada assim.

Fontes: `kernel/nvme.c` e `nvme.h` (driver e janelas), `kernel/kexports.c`
(exports `k_nvme_disk_*` e `k_nvme_part_*`), `wsl/vmm/dev.c` (o segundo
virtio-blk), `wsl/vmm/vmm.c` e `wsl/main.c` (opção `-b` e `WSL restart`),
`develop/DISCO` (`PCILS` e `GPTLS`). Kernel build 286 em diante; a janela
com dono (uma VM por partição gravável) é do build 287.

## Visão geral

```
PCI ── NVMe 02:00.0 (WD, o "nv") ─── SODOSHD = D:      (lê e grava, como sempre)
   ├── NVMe 0C:00.0 (SPCC, outros[0]) ── GPT ── part. 4 ext4 (Linux Mint "/")
   │                                         └─ janela nvme_part_* (lê/grava só nela)
   │                                              │
   │                       WSL.EXE -b 1:4 ── virtio-blk PCI 00:04, IRQ 9
   │                                              │
   │                                   VM Linux: /dev/vdb ── mount /mnt/linux
   └── SATA AHCI 0B:00.0  (sem driver: só aparece no PCILS)
```

Em resumo: o kernel do SODOS lê os SSDs de fora em modo cru e abre uma
**janela** presa a uma partição do Linux. O `WSL.EXE` liga essa janela a um
segundo disco virtio da VM. O ext4 quem entende é o Linux da VM: o SODOS
nunca interpreta nem grava estruturas do ext4, só setores dentro da janela.

## 1. Como o SODOS acha os SSDs

### O SSD do D: (`nv`)

No boot, `nvme_init` varre o PCI atrás de controladores de classe
`01 08 02` (NVMe). Liga cada um (`ctrl_up`: para o controlador, cria uma fila
de admin e uma de I/O com 16 entradas, por polling, sem interrupção) e procura
na GPT uma partição "basic data" com FAT rotulado `SODOSHD`. O primeiro SSD
que tem essa partição vira o `nv`, e o `D:` é essa partição: o
`nvme_read`/`nvme_write` soma o início dela e recusa o que passa do fim. Isso
não mudou.

### Os outros SSDs (`outros[]`)

Na primeira consulta (`nvme_disk_count`, `nvme_disk_read`, `nvme_disk_info`
ou `nvme_part_open`), `procura_outros` varre o PCI de novo e liga, com o mesmo
`ctrl_up`, cada controlador NVMe cujo BAR não é o do `nv` (até 3, em
`outros[]`). Ligar um controlador o **reinicia** (desliga e religa o `CC.EN`):
por isso só se faz com SSDs que o SODOS não está usando. Eles ficam com
`state = -1` (não têm partição do SODOS) e `raw = 1` (podem ser lidos crus).

Numeração usada em todo lugar: **disco 0** é o SSD do `D:`; **1, 2, 3** são
os outros, na ordem do PCI. Neste PC: 0 = WD SN850X (02:00.0), 1 = SPCC M.2
1 TB (0C:00.0).

### Um ponteiro, uma trava

O código de baixo do driver (`submit`, `raw_io`, `flush`) usa o SSD apontado
por `cn` (macro `N`). Normalmente `cn = &nv`. Para falar com um SSD de fora,
a função troca `cn` por um instante e devolve.

Como `cn` é um só para o sistema todo, duas CPUs ao mesmo tempo (o `D:` numa,
a VM gravando no Linux noutra) poderiam mandar os dados do `D:` para o SSD
errado. Por isso **toda entrada pública do driver pega a trava `nv_lk`**
(`lk_on`/`lk_off`): desliga as interrupções, gira até a trava ficar livre,
põe `cn = &nv` e, ao sair, devolve `cn = &nv` antes de soltar. Na tela azul
(`fs_panic`) a trava é pulada: a CPU que caiu pode ser a dona dela e as
outras estão paradas; o `CRASH.LOG` grava no `D:` com `cn = &nv`.

O `nv` manteve nome e layout (o `TROCA` casa variáveis pelo nome): por isso
o build 286 entrou com troca a quente.

## 2. Como listar: `PCILS` e `GPTLS`

Ficam em `develop/DISCO` (fontes em `D:\DEVELOP\DISCO`, os `.EXE` na raiz do
`D:`). Os dois só leem.

- **`PCILS`** lê a configuração PCI pelas portas CF8/CFC e mostra os
  controladores de armazenamento e USB: NVMe, SATA AHCI, IDE, RAID, xHCI.
  `PCILS TUDO` mostra todas as funções PCI. É o jeito de saber que discos o PC
  tem, inclusive os que ainda não têm driver (o SATA).
- **`GPTLS`** lista cada SSD NVMe (modelo, PCI, tamanho) e a tabela de
  partições dele (GPT, ou MBR). Para cada partição, lê o começo e diz o que
  tem: **ext2/3/4** (rótulo, tamanho, espaço livre e onde foi montada por
  último, tudo tirado do superbloco), NTFS, FAT, exFAT, swap do Linux (e se
  ele guarda uma hibernação), LUKS, btrfs, xfs. `GPTLS n` mostra só o SSD
  `n`.

O `GPTLS` usa `k_nvme_disk_count`, `k_nvme_disk_info` e `k_nvme_disk_read`,
procurados com `k_dl_sym`: num kernel mais velho ele cai no `k_nvme_raw_read`
e mostra só o SSD do `D:`. O `cc` do SODOS gera código x32 e passa só 32 bits
por argumento aos `k_*`: por isso o `k_nvme_disk_read` recebe o LBA em duas
metades (`lba_lo`, `lba_hi`).

Saída neste PC (resumida):

```
== NVMe 1: SPCC M.2 PCIe SSD  (PCI 0C:00.0)  2000409264 setores, 976762 MB
[2] basic data     ...  276225 MB   NTFS
[4] Linux dados    ...  688556 MB   ext4: livres 511261 MB, ultima montagem "/"
[5] Linux dados    ...    3338 MB   ext4, ultima montagem "/boot"
[6] Linux swap     ...    8106 MB   swap do Linux
```

O número entre colchetes é o número da partição na GPT, o mesmo que o `-b`
usa.

## 3. Como ligar: a janela no kernel

`nvme_part_open(disco, particao, rw)` (export `k_nvme_part_open`):

1. Recusa o disco 0: o SSD do `D:` **nunca** ganha janela.
2. Lê a GPT **do próprio SSD** (não confia no que o programa diz): cabeçalho
   `EFI PART`, a entrada `particao`, início e fim. Recusa se a entrada não
   existe ou passa do tamanho do SSD.
3. Para gravar (`rw = 1`), exige que o tipo GPT seja **Linux filesystem data**
   (`0FC63DAF-...`) ou **Linux swap** (`0657FD6D-...`). NTFS, EFI, Windows
   reservada etc. só abrem para leitura.
4. Confere as janelas já abertas: se a mesma partição já está aberta por
   outro programa e **um dos dois grava**, recusa com `-5` e escreve na
   serial `[nvme] janela recusada: particao em uso com gravacao, pid N` (o
   pid de quem a tem). Várias aberturas só de leitura da mesma partição
   convivem.
5. Guarda a janela (`janelas2[]`, até 4): disco, partição, início, tamanho,
   se pode gravar, o **pid do dono** e uma geração. Devolve
   `slot + 16 × geração`: se o slot for liberado e reaproveitado por outra
   VM, o número velho não vale mais (`-2`).
6. Escreve na serial `[nvme] janela de GRAVACAO, disco/particao ...`.

Cada VM tem a sua janela; uma nunca usa nem fecha a de outra.

Depois disso:

- `nvme_part_io(janela, gravar, lba, n, buf)` (`k_nvme_part_read`/`_write`):
  o LBA é **relativo à partição**. O kernel recusa (`-1`) qualquer acesso que
  passe do fim dela e recusa gravar numa janela só de leitura (`-4`). Os dados
  passam pelo buffer de 64 KB do driver, em comandos de até 64 KB.
- `nvme_part_flush` manda o comando FLUSH do NVMe, que obriga o SSD a pôr na
  mídia o que estava no cache dele. As gravações **não** fazem flush sozinhas:
  quem decide é o Linux da VM (veja abaixo).
- `nvme_part_close` faz o flush e fecha a janela, só se quem pede é o dono
  dela (`k_nvme_part_close` passa o `mod_current_pid`).
- Se o programa sai sem fechar (morto com `kill`, falha, `Ctrl+]` no meio),
  o `kexp_release_pid` do fim do processo chama `nvme_part_release_pid`,
  que faz o flush e fecha as janelas dele (`[nvme] janela fechada na saida
  do pid N`). Assim a partição não fica presa até o próximo boot.

## 4. Como a VM recebe o disco: `WSL.EXE -b`

`WSL run -b SSD:PARTICAO[r]`, ou no serviço `SET WSLOPT=-b 1:4`:

1. Antes de criar os dispositivos, `dev_blk2_open` procura os
   `k_nvme_part_*` com `k_dl_sym` (num kernel sem eles o `WSL.EXE` ainda
   carrega; só o `-b` falha) e abre a janela. Com `r` no fim, abre só para
   leitura.
2. A VM ganha um segundo **virtio-blk** em PCI 00:04, IRQ 9. O Linux o chama
   de `/dev/vdb` (o `/dev/vda` continua sendo a imagem SODOS-Debian). A
   capacidade é o tamanho da partição.
3. Cada pedido do Linux vira uma chamada ao kernel:
   - **IN** (ler) → `k_nvme_part_read`; **OUT** (gravar) → `k_nvme_part_write`;
   - **FLUSH** → `k_nvme_part_flush`. O dispositivo anuncia
     `VIRTIO_BLK_F_FLUSH`, então o ext4 manda FLUSH nas barreiras do journal
     e no `sync`;
   - com `r`, anuncia também `VIRTIO_BLK_F_RO`: o Linux marca o disco como
     só leitura (`/sys/block/vdb/ro = 1`) e o `WSL.EXE` recusa qualquer OUT.
4. Diferente do `/dev/vda`, **não há camada em RAM**: o que o Linux grava vai
   para o SSD. Não há TRIM/DISCARD.
5. Quando a VM termina normalmente, `dev_blk2_close` faz o flush e fecha a
   janela.

No serviço (`SET WSL=1`), um `-b` que falha não derruba a VM: ela sobe sem o
`/dev/vdb` e escreve `WSL: servico segue sem o /dev/vdb`. Sem isso, um
`WSLOPT` errado deixaria o Claude Code sem bash.

Para o serviço passar a usar um `WSLOPT` novo (ou um `WSL.EXE` novo):

```
SET WSLOPT=-b 1:4
command WSL restart
```

O `WSL restart` roda no SODOS, não no bash (o bash é a própria VM e cai
junto): faz `SET WSL=0`, espera o serviço parar, faz `SET WSL=1` e espera o
agente ficar pronto, tentando de novo se a tela antiga ainda não terminou.
O `SET WSLOPT` só vale até o próximo boot; para ficar, ele vai no
`AUTOEXEC.BAT`, **antes** do `SET WSL=1`.

## 5. Como montar (dentro da VM)

```sh
mkdir -p /mnt/linux
mount -t ext4 /dev/vdb /mnt/linux          # leitura e gravacao
mount -t ext4 -o ro,noload /dev/vdb /mnt/linux   # so leitura, sem tocar no journal
umount /mnt/linux                           # sempre antes de desligar a VM
```

- A montagem vive na camada em RAM da VM: some quando a VM desliga, e é
  preciso montar de novo depois de cada boot ou `WSL restart`.
- Para só olhar, use `-o ro,noload`: um `ro` sem `noload` ainda pode
  **reproduzir o journal**, o que grava no disco mesmo num mount "só leitura".
  Com `-b ...r` o disco recusa a gravação e o mount sem `noload` falha se o
  journal precisar ser reproduzido.
- Trabalhe numa pasta própria (`/mnt/linux/sodos-build`). O resto é o `/` do
  Linux Mint; a VM roda como root e pode apagar qualquer coisa dele.
- O `/d` (o `D:` pelo 9p) e o `/dev/vdb` são caminhos diferentes para o mesmo
  driver NVMe; a trava `nv_lk` os serializa.

## 6. Ler um NTFS do Windows direto no SODOS: `mount nvme` e o NTFS.DLL

Sem passar pela VM, o SODOS lê uma partição NTFS (ou FAT32) de outro SSD
NVMe e a mostra como uma unidade, **somente leitura**:

```
mount nvme 1 2 W:      partição 2 (GPT) do SSD 1 em W:
dir /w//Users
copy /w//Users//Fulano//Documents//nota.txt /d//
```

Os números são os do `GPTLS`. O caminho é este:

1. O `mount nvme` (`disks/cmd_mount.c` e `drives_mount_nvme_part` em
   `fs/drives.c`) abre uma janela `nvme_part_open(disco, part, rw = 0)` com o
   kernel como dono. Como em toda janela, o SSD do `D:` é recusado, os
   limites da partição vêm da GPT e uma NTFS nunca abre para gravação.
2. A janela vira o disco `DISK_NVMEP + n` (`kernel/disk.h`, de 0x90 a 0x97).
   O `disk_read_sectors` manda esse disco para o `nvme_part_io`, e o
   `disk_write_*` recusa com -4.
3. O `fsdrv_dll_for` (`fs/fsdrv.c`) escolhe o DLL pelo setor de boot:
   `"NTFS    "` dá `NTFS.DLL`, e um BPB FAT32 dá `FAT32.DLL`. O DLL é
   procurado como o FAT32.DLL (`SET NTFSDLL=`, depois `\SODOS\DRV` em Z:,
   D:...) e **só é lido na primeira montagem NTFS**.
4. O `NTFS.DLL` (`drivers/ntfs/ntfs.c`) não tem nenhuma função de gravação
   (`ops->abi` 6, mkdir/write/remove/rename/rmdir nulos). O `drives.c`
   recusa as gravações nessa unidade antes de chegar ao driver.

Remontar a letra (`mount W:` como RAM, ou outro `mount nvme ... W:`) fecha a
janela. `TROCA NTFS.DLL` aposenta o DLL carregado, e a próxima montagem lê o
arquivo de novo.

### O que o NTFS.DLL lê (fase 1)

- `$MFT` fragmentado e `$ATTRIBUTE_LIST`: arquivos e pastas cujos atributos
  ficam espalhados por vários registros.
- Pastas pelo índice `$I30` (B+ com `$INDEX_ROOT` e `$INDEX_ALLOCATION`),
  com nomes comparados pela `$UpCase`, sem diferença de maiúsculas. Os nomes
  só DOS (8.3) e os arquivos `$` do sistema na raiz não aparecem.
- `$DATA` residente e não residente. Os trechos esparsos e o que passa do
  tamanho válido saem como zeros.
- Datas do `$STANDARD_INFORMATION`, em UTC.
- Nomes: de UTF-16 para CP850. Um nome com mais de 31 caracteres (na
  listagem) ou com caractere fora do CP850 sai como o apelido
  `PREFIXO~HEX`, em que HEX é o número do registro no MFT. A busca entende
  o apelido.

O que ele não lê: arquivos comprimidos (LZNT1), criptografados (EFS) e com
ponto de reanálise (os comprimidos pelo WOF/CompactOS, comuns em
`/c//Windows`, e os symlinks). O `read` devolve erro, e a serial diz o
motivo. Junctions não são seguidas.

### Limites

- **4 GB**: o contrato `fsdrv` é de 32 bits. Um arquivo maior aparece com
  tamanho 4294967295, e só os primeiros 4 GB são lidos.
- **2 TB**: o `host->read` recebe um LBA de 32 bits, relativo à partição.
- **Windows hibernado ou com Inicialização Rápida**: o volume fica "sujo".
  A serial avisa (`[ntfs] volume montado (sujo...)`), e o que se vê pode
  estar atrasado em relação ao que o Windows tem em memória. Como nada é
  gravado, o volume não corre risco.

### Testar sem o PC

O `drivers/ntfs/ntfstest.c` compila o `ntfs.c` no Linux com um
`fsdrv_host` falso, que lê de uma imagem e aborta se o driver tentar
gravar:

```sh
gcc -O1 -g -fsanitize=address,undefined -I../../fs -o /tmp/ntfstest ntfstest.c
truncate -s 256M img && mkntfs -F -f -q img     # ntfs-3g: povoar com ntfs-3g img mnt
/tmp/ntfstest img tree        # ls, cat, stat, entry, long, df
```

## Testes feitos

Em 30/11/2026, kernel build 286, SSD SPCC partição 4 (o `/` de um Linux Mint
20.3, 688 GB, 466 GB livres). Os testes rodaram numa VM separada
(`D:\TEMP\WSLB.EXE run -b ... -n -p 6`), com os scripts em `D:\TEMP`:

| Teste | Script | Resultado |
|---|---|---|
| Só leitura (`-b 1:4r`) | `TESTEB` | `/dev/vdb` 672 GiB, ext4, `ro=1`; `mount -o ro,noload` mostrou o `/` do Mint; `touch` recusado ("Read-only file system"); leitura crua de 64 MB a ~620 MB/s |
| Gravação (`-b 1:4`) | `TESTEBW` | mount rw sem recuperação de journal; 64 MB aleatórios gravados em `/sodos-build`; após `sync` e `drop_caches`, o sha256 relido bateu; `umount` limpo |
| Conferência numa VM nova | `TESTEBV` | sha256 dos 64 MB bateu de novo (dados no SSD, não em cache); `e2fsck -fn` passou nas 5 etapas sem erros (só a sugestão "could be narrower", que não é erro) |
| Serviço com `WSLOPT=-b 1:4` | à mão | depois do `WSL restart`, `/dev/vdb` montado em `/mnt/linux`, sha256 bateu, gravação de um arquivo pequeno |
| D: durante tudo | `TROCA` | o teste do próprio `TROCA` (grava, lê e compara 64 KB no `D:`) passou com os builds 286 e 287 |
| 6. Segunda VM rw, mesma partição (build 287) | à mão | com o serviço gravando na partição 4, `WSLB.EXE run -b 1:4` recusado antes de subir a VM: "particao ja aberta por outra VM, e uma das duas grava" |
| 7. Segunda VM só leitura, mesma partição | à mão | `-b 1:4r` recusado do mesmo jeito (o serviço grava); a serial mostra as duas recusas com o pid do serviço |
| 8. Outra partição ao mesmo tempo | `TESTEB5` | `-b 1:5r` (o `/boot` do Mint) abriu e montou junto com o serviço; depois que a VM saiu, o serviço continuou lendo e gravando a partição 4 |
| 9. VM morta com a janela aberta | `TESTEB5` + `kill wslb` | a serial mostrou "janela fechada na saida do pid"; uma VM nova abriu a partição 5 de novo; o serviço seguiu normal |

Antes de montar rw, conferimos que o swap do Mint tinha a assinatura normal
(`SWAPSPACE2`, e não `S1SUSPEND`): o Mint não estava hibernado.

Isso mostra que o caminho funciona e que as proteções básicas (só leitura,
limites da partição) agem. **Não mostra** que a gravação é segura sob carga,
em concorrência com o `D:` ou numa queda.

## Riscos

### O que as proteções garantem

- O SSD do `D:` nunca recebe gravação por janela (disco 0 recusado).
- Uma janela nunca grava fora da sua partição (limite conferido no kernel a
  cada acesso, com o início e o tamanho lidos da GPT).
- Só partições do tipo Linux podem ser gravadas: NTFS do Windows, EFI e
  reservadas ficam só para leitura.
- Com `r`, o Linux e o `WSL.EXE` recusam gravar.

### O que elas não garantem

1. **A partição é o sistema de alguém.** Neste PC é o `/` do Linux Mint. Um
   `rm -rf` errado, um pacote instalado no lugar errado ou um bug do ext4 da
   VM estragam o Mint. Tudo o que o Linux da VM faz é de verdade.
2. **Desligar a VM é abrupto.** `SET WSL=0`, `WSL restart`, `Ctrl+]`, o
   `-t` e um travamento do SODOS param a VM sem desmontar nada. Para o ext4 é
   como tirar da tomada: o que estava só no cache da VM se perde; o journal
   deve deixar o sistema de arquivos consistente, mas isso ainda **não foi
   testado** aqui. Sempre `umount /mnt/linux` antes de religar o serviço.
3. **Duas VMs na mesma partição** (corrigido no build 287). Até o build 286
   as duas recebiam a mesma janela: duas montagens rw corromperiam o ext4, e
   quando uma VM terminava a outra perdia o disco. Agora cada VM tem a sua
   janela, com dono, e o kernel recusa abrir uma partição que outro já tem
   se um dos dois grava (testes 6 a 9 abaixo). O que sobra:
   - duas VMs **só de leitura** na mesma partição são permitidas, e isso é
     seguro para o disco;
   - o kernel só sabe de quem abre pela janela. Um programa que leia o SSD
     cru (`k_nvme_disk_read`) enquanto uma VM grava pode ver o ext4 pela
     metade; ele não estraga nada, porque não grava;
   - o Linux Mint, bootado no PC, não sabe das janelas: nunca boote o Mint
     com uma VM do SODOS montando o `/` dele (no mesmo PC não acontece, mas
     vale para um SSD levado a outra máquina com a VM caída no meio).
4. **O mesmo ext4 montado em dois lugares.** Nunca ligue rw uma partição de
   um Linux que esteja **hibernado** (o swap dele com `S1SUSPEND`) nem uma que
   outro sistema tenha montada. O kernel e o `WSL.EXE` não conferem a
   hibernação: confira com o `GPTLS`, que mostra "swap do Linux HIBERNADO"
   quando o swap tem a assinatura de hibernação (`S1SUSPEND`, `S2SUSPEND`,
   `ULSUSPEND`, `LINHIB0001`). Um Linux que hiberna num **arquivo** de swap
   não aparece assim; nesse caso, só sabendo como ele foi desligado.
5. **Cache do SSD e quedas de energia.** O SSD guarda gravações no cache
   dele até o FLUSH. O ext4 manda FLUSH nas barreiras, e o `WSL.EXE` o
   repassa; não há FUA. A ordem gravação → flush → próxima gravação depende
   de o caminho inteiro (virtio → kernel → NVMe) respeitar o FLUSH, o que
   **ainda não foi testado com quedas**.
6. **Reiniciar o controlador.** Ligar um SSD de fora (`ctrl_up`) o reinicia.
   Se algum dia um desses SSDs tiver um uso no SODOS (outro driver, outro
   programa lendo cru), os dois vão brigar pelo controlador.
7. **O `/dev/vdb` é a partição inteira, crua.** A VM não vê a GPT (o
   `/dev/vdb` começa no primeiro setor da partição), mas um `fdisk`, `mkfs`
   ou `dd` no `/dev/vdb` dentro da VM apaga o ext4 do Mint sem aviso. E a
   janela guarda início e tamanho lidos na abertura: se a GPT do SSD mudar
   por fora, os limites ficam velhos até a VM religar.
8. **A trava com interrupções desligadas.** A `nv_lk` fica presa durante um
   pedido inteiro (pode passar de 1 MB, em comandos de 64 KB). Nesse tempo a
   CPU que a tem não atende interrupções, e o `D:` das outras CPUs espera.
   Para um build grande isso pode aparecer como engasgos no desktop; ainda não
   foi medido.
9. **Troca a quente durante gravação.** Um `TROCA KERNEL` com a VM gravando
   troca o código do driver no meio do caminho. Não foi testado: desmonte
   antes.
10. **Sem TRIM.** O ext4 não consegue avisar o SSD dos blocos livres. Não
    estraga nada, mas o SSD pode ficar mais lento com o tempo; o Mint faz o
    `fstrim` quando bootar.

## Testes que faltam

Para considerar a gravação segura para uso normal (e não só para um build que
dá para refazer), faltam pelo menos:

- [ ] **Volume:** gravar e conferir dezenas de GB (`fio --verify=crc32c`, ou
      arquivos grandes com sha256), com `e2fsck -fn` no fim.
- [ ] **Concorrência com o D:** gravar no `/dev/vdb` e, ao mesmo tempo,
      gravar e reler arquivos grandes no `D:` (pela API ou pelo `/d`),
      conferindo as somas dos dois lados. É o teste que valida a `nv_lk`.
- [ ] **Desligamento abrupto:** `SET WSL=0` no meio de uma gravação grande,
      depois `e2fsck -fn` numa VM nova; repetir várias vezes.
- [ ] **Queda do SODOS:** um `CRASHT` (tela azul) ou reset durante a gravação,
      depois `e2fsck`.
- [ ] **Ordem do FLUSH:** um teste que grave, peça flush e confira que nada
      depois do flush passa à frente (ex.: o `xfstests generic/` com
      `dm-log-writes`, ou um script de journal próprio).
- [ ] **O Mint de verdade:** bootar o Linux Mint depois dos testes e ver se
      ele sobe limpo (`journalctl -b`, `dmesg | grep EXT4`, `fsck` forçado no
      boot).
- [x] **Duas aberturas:** a segunda VM é recusada quando uma das duas grava,
      e a janela de uma VM morta é liberada (build 287, testes 6 a 9).
- [ ] **TROCA com a VM montada** (ou documentar que é proibido).
- [ ] **Desempenho:** medir o engasgo do desktop com a `nv_lk` presa durante
      um build.

Até esses testes passarem: use a partição só para dados que dá para perder ou
refazer (fontes baixados, objetos de compilação), mantenha backup do que
importa no Mint, e desmonte antes de religar ou desligar a VM.
