# AUDIO — som do SODOS

Som opcional, ligado e desligado como o WINE e o LINKEXT:

```
SET AUDIO=1          liga: carrega o AUDIO.DLL (driver HD Audio) e acha a placa
SET AUDIO=0          desliga: para o som e tira o DLL da memoria (driver nulo)
SET AUDIO=X.DLL      outro driver da mesma pasta (testes, drivers futuros)
SET AUDIODESK=0      desliga o loopback ("som do PC"): k_audio_capture_open
                     responde -4 e o anel de 256 KB nem e alocado. Sem a
                     variavel (ou com 1) fica ligado; quem estiver gravando
                     para na hora, como no SET MIC=0.
```

Sem a variável (ou `AUDIO=0`) o driver atual é o **nulo**, que fica no kernel: nenhum DLL carregado, nenhuma memória reservada, nenhum acesso à placa, e no IRQ0 só o teste de uma variável. Os programas funcionam do mesmo jeito; o som vai para lugar nenhum, como o `NUL` do DOS.

O `AUDIO.DLL` é procurado em `PATHSODOS\DRV`, depois `D:\SODOS\DRV` e `Z:\SODOS\DRV`. Se a unidade ainda não está montada no `SET` (AUTOEXEC), ele tenta de novo no próximo som. Para ler um DLL novo do disco: `SET AUDIO=0` e `SET AUDIO=1`.

## Comandos

| Comando | O que faz |
|---|---|
| `AUDIO` | Estado: driver, placa, codec, saídas, taxas, volume, quem está tocando e o log do carregamento. |
| `AUDIO TESTE [hz] [ms]` | Tom de teste (padrão 440 Hz, 1 s). Volta na hora: o IRQ0 alimenta o tom. |
| `AUDIO VOL [0..100]` | Lê ou muda o volume da saída (amplificador do codec, nunca acima de 0 dB). |
| `PLAY arquivo.wav` | Toca um WAV PCM de 8 ou 16 bits, mono ou estéreo, de 8 a 192 kHz. |
| `PLAY /T` | Escala de teste (22050 Hz, mono, 8 bits), sem arquivo. |
| `HDAVERB no verbo [dado]` | Diagnóstico: manda um verbo cru ao codec em uso (hexadecimal) e mostra a resposta. `HDAVERB /T ms` espera sem prender o desktop. |

O `AUDIO.DLL` também grava no log (serial e comando `AUDIO`) o estado de todos os nós do codec ao carregar e no primeiro som.

Em `.BAT` de teste não use `PAUSE` dentro do WIN: ele lê o teclado em laço e congela o desktop até chegar uma tecla (foi o que pareceu um travamento em 25/11). Use `HDAVERB /T ms` ou um `PLAY` de um WAV de silêncio para esperar.

## Programas

Em `so.h` (exports do kernel a partir do build 61):

```c
int k_audio_open(int rate, int channels, int bits);  /* 0 ok; -1 parametros; -2 outro programa; -3 placa recusou */
int k_audio_write(const void* buf, int bytes);       /* espera lugar na fila (~200 ms); bytes aceitos ou <0 */
int k_audio_close(int wait);                         /* 1: espera tocar o resto; 0: corta */
int k_audio_pending(void);                           /* bytes ainda na fila (sincronizar video) */
int k_audio_volume(int pct);                         /* 0..100; pct < 0 so le; -1 sem placa */
int k_audio_beep(int hz, int ms);                    /* tom sem esperar */
int k_audio_info(char* out, int max);                /* texto do comando AUDIO */
```

## Som do PC (loopback)

O que a placa toca também pode ser lido por um programa — é o "som do PC" do
`RECVID /PC` (gravar o que está tocando: Firefox, WINE, o MPLAY; qualquer
programa). O desvio fica no `k_audio_write`, no que o driver aceitou, então é
o som já convertido, como sai pelas caixas. **Sempre 16 bits estéreo a
48000 Hz**: se a placa estiver em outra taxa, o `audio.c` converte por
interpolação linear, como o `mic.c` faz do microfone.

```c
int k_audio_capture_open(void);                       /* 0 ok; -2 outro programa; -3 sem memoria */
int k_audio_capture_read(void* buf, int bytes, int timeout_ms); /* como o k_mic_read */
int k_audio_capture_rate(void);                       /* 48000 */
int k_audio_capture_avail(void);
int k_audio_capture_perdidos(int zerar);              /* bytes descartados pelo anel */
int k_audio_capture_close(void);
```

Um programa por vez (quem abre é o dono; o fim do programa solta). O anel
guarda ~1,3 s (256 KB): quem não ler a tempo perde o mais antigo, e o que foi
perdido sai em `k_audio_capture_perdidos`. Enquanto nada toca não há escrita:
o leitor recebe 0 depois do timeout. Programa que toca com `AUDIO=0` (driver
nulo) não passa por aqui — não há som nenhum.

**Desligar sem custo.** `SET AUDIODESK=0` (ou `SET AUDIO=0`, que não tem som
nenhum) faz o `k_audio_capture_open` responder `-4` e o anel de 256 KB nem ser
alocado; quem estiver gravando para na hora, como no `SET MIC=0`. Sem a
variável o loopback fica ligado, e mesmo ligado ele só custa quando alguém
abre: no `k_audio_write` o desvio é o teste de uma variável.

Ainda não: gravar o som de um programa que usa um driver de som próprio, e
escolher a fonte (loopback da saída × entrada de linha) — hoje é só a saída.

Um programa por vez tem o som. Quando ele termina (ou é morto) sem `k_audio_close`, o kernel para a placa e libera o som. O `k_audio_write` dorme (futex) enquanto a fila está cheia: não gasta CPU.

O Firefox usa essas funções pelo backend do cubeb (`firefox/sodos/cubeb/cubeb_sodos.c`; como funciona e como recompilar em `firefox/docs/05-firefox-build.md`, seção "Som").

O kernel converte o que o programa manda para o que o driver recebe (sempre 16 bits estéreo): 8 bits sem sinal, mono, e taxas que a placa não tem (vai a 48 kHz por interpolação linear, sem filtro). No notebook (Conexant), a placa só tem 48, 96 e 192 kHz: WAV de 44,1 kHz passa pela conversão.

## Como funciona

- `kernel/audio.c`: driver nulo, carga do DLL (`SET AUDIO`, `env.c`), conversão de formato, o tom e os exports. O estado fica numa `struct` com guardas nas pontas (TROCA KERNEL).
- `drivers/audio/hda.c` (`AUDIO.DLL`): driver HD Audio. Roda no contexto do kernel (como FAT32.DLL e LINKEXT.DLL), sem libc e sem importar nada; tudo vem em `struct audio_host` (`kernel/audio.h`).
  - Acha os controladores HDA no PCI (classe 04:03). Tenta primeiro os que não são HDMI de placa de vídeo (NVIDIA, ou ATI ao lado da GPU); o HDMI só tem pinos digitais e o amdgop liga a tela em modo DVI, sem áudio.
  - Reseta o controlador e fala com o codec pela CORB/RIRB; se a CORB não responde, usa os comandos imediatos.
  - Fica com o primeiro codec que tem saída analógica (alto-falante, fone, linha), acha o caminho pino → mixer/seletor → DAC de cada uma, liga a energia, o EAPD (amplificador externo) e o volume. Todos os DACs ouvem o mesmo fluxo. Com fone ligado (presence detect, olhado a cada 500 ms enquanto toca) o alto-falante cala.
  - Toca um fluxo de saída por DMA num buffer circular de 128 KB (32 entradas de 4 KB, nenhuma cruza 4 KB), em polling, sem interrupção.
  - AMD/ATI: snoop ligado no byte 0x42 do PCI e o CORBRP que volta a 0 sozinho; Intel: TCSEL = 0 (como o `hda_intel.c` do Linux).
- O buffer é circular: se ninguém escrevesse, a placa tocaria de novo o que já tocou. Enquanto há som, o IRQ0 (`irq.c`, com o BKL do mundo, a cada ~8 ms) chama o `service` do driver, que zera o que a placa já passou. Um programa que para de mandar amostras fica em silêncio, e 1,5 s depois a placa para (DMA desligado) e o IRQ0 volta a só testar a variável. O próximo `k_audio_write` liga de novo.
- Falta de som (o programa atrasou): a escrita pula para logo à frente da placa; o trecho perdido sai como silêncio.

## Testado (25/11/2026, build 61)

Notebook com Ryzen: controlador AMD `1022:15E3` em 04:00.6, codec Conexant `14F1:20D1`, alto-falante no nó 17 e fone no nó 16, os dois no DAC 10.

- `SET AUDIO=1` acha a placa; `SET AUDIO=0` descarrega (o DLL some do `DLLS`) e o `AUDIO` volta ao nulo; `SET AUDIO=1` de novo carrega.
- `AUDIO TESTE`: a fila fica em ~100 ms e a placa para sozinha depois do fim.
- `PLAY /T` (22050 Hz mono 8 bits) leva 2,79 s para 2,67 s de som; `PLAY` de um WAV de 3 s em 44,1 kHz estéreo leva 3,08 s: a placa consome no ritmo certo.
- `KILL` no meio do `PLAY`: a placa para e o som fica livre na hora.
- A lógica da fila (ordem, nada de som velho repetido, silêncio no fim, falta de som, recomeço) foi conferida num simulador na VM com uma placa falsa.

### Alto-falante do notebook: só depois de um boot no Linux

No notebook Positivo VAIO VJFE69F11X (fabricante Emdoor, subsistema PCI `2782:12C2`, codec Conexant SN6180 `14F1:20D1`) a placa toca no ritmo certo, mas **o alto-falante só soa se o SODOS foi iniciado por um reboot quente vindo do Linux** (visto em 25/11 às 20:32, 21:57 e 22:17, e em 26/11 de manhã). Depois de desligar o notebook, fica mudo. No Linux o alto-falante funciona sempre, e continua funcionando mesmo depois de desligar e religar o driver de som dele (o mesmo reset que o SODOS faz ao carregar).

**Contorno:** ligar no Linux, reiniciar sem desligar e escolher o SODOS; daí `SET AUDIO=1`. O estado bom vale até cortar a energia.

**Causa: não achada (pausado em 26/11).** O estado que o Linux deixa nasce no boot dele, sobrevive a reset do áudio e a reboot quente, e some sem energia. Descartado, com `HDAVERB`, `.BAT`s e coletas em `D:\TEMP` (`SOMTEST*.BAT`, `COLETA*.SH`, `LINUX*`, `FOTOF.TXT`/`FOTOQ.TXT`):

- **codec:** caminho DAC → pino 17 com EAPD; bipe interno (nó 12); os 8 GPIOs do codec; pinos 1D/26 (o Linux liga o 1D nos "Sirius" `2782:12C3`/`12C5`); energia em todos os nós; reset do grupo (`7FF`) e D3 → D0; EAPD de 0 para 1; o estado idêntico ao do Linux tocando (alto-falante pelo DAC 11); os registradores-padrão e os dos nós próprios da Conexant (1C, 1B, 28) são iguais no frio e no quente;
- **comandos do Linux ao codec** (eventos `hda` do kernel numa religação do driver, `D:\TEMP\LINUX2\verbos_A.txt`): só verbos padrão, na mesma ordem do driver do SODOS;
- **plataforma:** ACPI da placa (`_PS0` do `AZAL` só age com `APGE`/`ACGE`, que são 0 nesta BIOS); GPIOs de saída da AMD (`0xFED81500`); ACP (`1022:15E2`, o init do `snd_rn_pci_acp3x`); ciclo PCI D0 → D3hot → D0 do HDA; PCI de todas as funções do dispositivo e da ponte; registradores do HDA; nenhum amplificador por I2C declarado no ACPI;
- **EC:** os bytes que diferem (`0x12` FF/00, `0x2D` 03/00) valem 00 no Linux com som saindo, e o `0x2D` é calculado pelo EC (recusa escrita); ligar o modo ACPI (`SMI_CMD` `B2` ← `A0`) e atender eventos do EC (`QR_EC`) não mudaram nada. Pista fraca: o bit 6 do byte `0x6D`, sem nome, vale 0 no frio e 1 nos casos que tocam (pela vizinhança, deve ser temperatura ou carga).

Os experimentos saíram do `AUDIO.DLL` (o driver só grava o estado do codec no log). O código deles ficou no commit `5c11a26` (`drivers/audio/hda.c`: `fch_gpio_dump`, `acp_on`, `hda_pm_cycle`, `snapshot_pre`, `acpi_enable_test`, `ec_*`, `codec_vendor_dump`, `codec_power_cycle`), para retomar.

**Para retomar**, os dois testes que faltam, cada um com o notebook desligado antes:

1. Linux com `trace_event=hda:* trace_buf_size=16M` na linha do kernel e o `D:\TEMP\COLETA4.SH`: os comandos do **primeiro** contato do Linux com o codec frio (o rastreio que temos é de uma religação);
2. Linux com `modprobe.blacklist=snd_hda_intel` e reboot quente para o SODOS: se tocar, o estado não vem do driver de som do Linux, e sim de outra parte do boot dele (ACPI, amdgpu...).

3. `D:\TEMP\SOMTEST7.BAT` (26/11, ainda não rodado a frio), sem teclas: toca um tom sem mudar nada (A), depois de gravar `00` no byte `0xA7` do EC (B), depois de refazer as escritas `SSD1`/`SSD2` do `_REG` do EC (C) e, por fim, no fone (D). Grava as fotos `FOTO2F.TXT` (antes) e `FOTO2G.TXT` (depois); num boot vindo do Linux, `SOMDIAG FOTO > D:\TEMP\FOTO2Q.TXT` dá a foto para comparar.

O `0xA7` entrou porque vale `09` na foto fria e `00` na quente de 25/11 (bit 0 = `WOLE`, bit 3 sem nome) e não tinha sido testado. Pista fraca: em 26/11, num boot com `0x12` e `0x2D` em `00` (como no frio), ele já valia `00`.

O `SOMDIAG.EXE` (`utils/somdiag.c`) lê e grava a RAM do EC (`SOMDIAG EC [aa [vv]]`) e fotografa o que as fotos antigas não tinham: SMI, PM, PM2, IOMUX, MISC, GPIO remoto e AOAC do FCH (`0xFED80000`), além dos 256 GPIOs (`SOMDIAG FCH`, `SOMDIAG FOTO`). Só o `EC aa vv` e o `REG` gravam. Ele mapeia a página do FCH se o kernel ainda não mapeou.

O fone (pino 16) é o passo D do `SOMTEST7.BAT`.

**Fotos de 26/11 à tarde** (`D:\TEMP\FOTO2A.TXT` e `FOTO2F.TXT` no boot frio, mudo; `FOTO2Q.TXT` no boot vindo do Linux, tocando): EC e FCH **descartados**. A única diferença firme é o byte `0xC2` do PM (`20` no frio, `08` no quente), que é a causa do último reset (`S5/Reset Status`), efeito e não causa. O resto que muda (EC `0x2B`, `0x2D`, `0x4B`, `0x6D`, `0x6F`–`0x77`; MISC `0xBB`; AOAC `0x30`–`0x33`; nível lido dos GPIOs `4A`, `4B` e `82`) muda também entre duas fotos do mesmo boot frio. O `0xA7` do EC valia `00` no frio: descartado.

A foto ganhou a configuração PCI (256 bytes) de todas as funções (`SOMDIAG PCI`). Comparando o frio (`D:\TEMP\FOTO3F.TXT`, `SOMFOTO.BAT`) com o quente (`FOTO3Q.TXT`): **nenhum byte de configuração PCI difere**, em nenhuma das 30 funções. PCI **descartado**. O nível do GPIO `82` (130) saiu 1 nas três fotos frias e 0 nas duas quentes de 26/11, mas vale 1 na foto quente de 25/11 e no Linux tocando: não acompanha o som.

**Teste 2 feito em 26/11 à noite:** Linux com `module_blacklist=snd_hda_intel` (o `modprobe.blacklist=` não segurou o módulo neste kernel), sem som no Linux, reboot quente para o SODOS: **o alto-falante tocou**. O estado não vem do driver HD Audio do Linux nem do primeiro contato dele com o codec; vem de outra parte do boot do Linux. Próximo corte: `module_blacklist=snd_hda_intel,amdgpu,snd_pci_acp3x,snd_rn_pci_acp3x,snd_pci_acp5x,snd_acp_config`. Falta também o controle SODOS frio → reboot quente → SODOS.

**ACP descartado (26/11 à noite):** com `module_blacklist=snd_hda_intel,snd_pci_acp3x,snd_rn_pci_acp3x,snd_pci_acp5x,snd_acp_config` o SODOS tocou depois do reboot quente. Com o `amdgpu` também na lista o Linux parou em "Loading initial ramdisk" (provavelmente só sem tela, por causa do `quiet splash`). Sobram o `amdgpu` e o kernel sem módulo (ACPI, EC, GPIO): o corte seguinte é `nomodeset module_blacklist=snd_hda_intel`, sem o `quiet splash=silent`.

**`amdgpu` descartado, com ressalva (26/11 à noite):** com `module_blacklist=snd_hda_intel,amdgpu` o Linux ficou sem tela em "Loading initial ramdisk", o Caps Lock não respondeu, o Ctrl+Alt+Del reiniciou a máquina e o SODOS **tocou**. Às cegas não deu para conferir o `lsmod` nem saber até onde o Linux chegou. O que sobra é o começo do kernel do Linux (ACPI, EC, GPIO) ou **o reboot quente em si**: o firmware pode ligar o amplificador só no caminho do reset, e o reset do Linux (`0xCF9`, PM `0xC2` = `08`) não é o do SODOS, que tenta antes o `0xFE` do 8042 (`kernel/reboot.c`). O controle SODOS frio → reboot → SODOS decide.

**Controle feito (26/11 à noite): SODOS frio → reboot → SODOS fica mudo.** O PM `0xC2` desse boot vale `08`, o mesmo do reboot vindo do Linux, então o tipo de reset é igual e não é ele. Sobra o começo do kernel do Linux, antes dos módulos; o primeiro suspeito é o ACPI (o SODOS não roda AML: `_INI`, `_PIC`, `_REG` do EC com `ALIB 0x0C`, `_PS0`/`_ON`). Próximo corte: Linux com `acpi=off module_blacklist=snd_hda_intel`.

**`acpi=off` deixa mudo (26/11 à noite):** Linux com `acpi=off module_blacklist=snd_hda_intel`, às cegas (Caps Lock sem resposta, Ctrl+Alt+Del reiniciou), e o SODOS ficou **mudo**. No teste anterior, igual mas com ACPI, tocou: o que liga o alto-falante é o ACPI do Linux (AML da BIOS), antes de qualquer módulo.

No DSDT, fora o `_REG`, quem age no começo: `_PIC` (`DSPI`, `NAPE`), `_INI` do `PCI0` (`OSTP`, `OSFL`, que só leem o `_OSI`) e os eventos do EC. Dois deles disparam SMI por software: `_Q40` (`APMD` = 2, `APMC` = `C0`) e `_Q41` (`APMD` = 1, `APMC` = `C0`), nas portas `B3`/`B2`. O teste de 26/11 de manhã leu os eventos (`QR_EC`) mas não rodou o `_Qxx`, então esse SMI nunca foi mandado pelo SODOS. `D:\TEMP\SOMTEST8.BAT` manda os dois (`SOMDIAG SMI C0 01` e `02`) com um tom depois de cada. `SOMDIAG Q` lista os eventos pendentes do EC (nenhum no boot mudo de 26/11).

Com isso, EC, FCH e PCI estão iguais no frio e no quente. O estado está dentro de algum dispositivo (parte analógica do codec, ACP, SMU, algo por I2C) ou no EC fora da RAM visível, e comparar fotos não acha mais nada: o que resta é dividir o boot do Linux (teste 2 acima e, conforme o resultado, a lista negra de `amdgpu` e dos `snd_*acp*`).

### Revisão de 29/11 e roteiro

Leitura das dez tabelas ACPI (`D:\TEMP\LINUX\acpi`), das coletas do Linux e do código, sem teste novo na máquina. Não existe manual de serviço público do VJFE69 nem datasheet do SN6180.

**O que as tabelas dizem.** Nenhuma declara amplificador por I2C, GPIO de áudio, `PowerResource`, `_DSM` ou `_AEI` de áudio; o único AML de áudio (`_PS0`/`_PS3` do `AZAL` e do `ACP`, SSDT9) é inerte com `APGE`/`ACGE` em 0. O AML não tem comando privado ao EC (a caixa `RCMD`/`RCST`, bytes `0x20`/`0x21`, existe mas nenhuma tabela a usa). O que liga o alto-falante não está descrito em lugar nenhum.

**A cerca "é o ACPI" é fraca.** Ela vem só do teste com `acpi=off`, feito às cegas. Sem ACPI o Linux pode reiniciar por outro reset (frio, pelo EFI), que apagaria o estado de qualquer jeito; o PM `0xC2` depois desse teste não foi anotado. Se a cerca cair, entra o que roda sem ACPI: os comandos de teclado ao 8042, que nesta máquina é o EC (o SODOS só lê e regrava o byte de configuração, `kernel/ps2in.c`; o Linux identifica, acende LEDs e habilita), e os drivers PCI.

**O que o Linux faz cedo e o SODOS nunca fez** (nenhum com relação declarada com áudio):

| # | O quê | Escritas |
|---|---|---|
| 1 | `_Q40`/`_Q41` do EC | `B3` ← `02` ou `01`, `B2` ← `C0` (`SOMTEST8.BAT`, pronto, sem resultado anotado) |
| 2 | `ALIB(0x0C)` no `_REG` e no `_PSR` do EC | mensagens `14`/`15`/`16` (e `11`/`12`) ao SMU pela caixa `0x03B10528`/`0564`/`0998`, com `3A98`, `7530`, `61A8`; mais o `BACC` (CMOS `55`/`56` → EC `95`/`96`) |
| 3 | `_PIC(1)` | `DSPI`: `C00`/`C01`, `1F` em 00–07, 13 (HDA), 30, 34, 41 e `10`..`17` em 80–87; `NAPE`: limpa o bit 4 do SMN `0x14300000` |
| 4 | `_PTS(5)` no reboot | SMI do TPM (`B2` ← `35`, área PPI com `FLAG` = 9); as três escritas no FCH já aparecem iguais nas fotos |
| 5 | 8042 | comandos de teclado `F2`, `ED 00`, `F4` (só se a cerca do ACPI cair) |

**Foto nova.** O `SOMDIAG EXTRA` (dentro do `SOMDIAG FOTO`, no fim) lê o que faltava, sem gravar nada além de trocar e repor índices: CMOS pelas portas `72`/`73`, a tabela `C00`/`C01`, o SMN (`0x14300000`, PGFSM do ACP `0x0900E784`/`8C`, caixa do SMU) pelo par `60`/`64` do `00:00.0` via ECAM, e os blocos BIOS RAM, CMOS RAM, ACPI, ASF, SMBus e WDT do FCH. `D:\TEMP\SOMFOTOF.BAT` (frio) e `SOMFOTOQ.BAT` (vindo do Linux) gravam `FOTO4F.TXT`/`FOTO4Q.TXT` e uma segunda leitura do EXTRA 2 s depois (`FOTO4F2.TXT`/`FOTO4Q2.TXT`), para separar o que muda sozinho (o relógio em `cmosram 000` e o contador em `acpi 008` mudam sempre). O SOMDIAG anterior ficou em `D:\TEMP\SOMDIAG.OLD`.

**Roteiro**, do mais barato ao mais invasivo. Nos testes com o Linux: sempre a frio, depois reboot para o SODOS, tom e leitura do PM `0xC2` (`SOMDIAG FCH`).

1. No SODOS, sem escrever nada:
   - fone a frio (passo D do `SOMTEST7.BAT`): se toca, falta só o amplificador do alto-falante; se não, é o lado analógico inteiro do codec;
   - vindo do Linux, tocando: reiniciar pelo SODOS e ver se ainda toca (o `0xFE` do `reboot.c` vai para o EC);
   - frio → SODOS sem `SET AUDIO` → reboot → `SET AUDIO=1` (o primeiro contato com o codec frio estraga algo?);
   - `SOMFOTOF.BAT` a frio e `SOMFOTOQ.BAT` vindo do Linux.
2. No Linux, sem boot novo: `journalctl -b -N` do boot com `acpi=off` de 26/11 (até onde chegou, como reiniciou); `cat /sys/firmware/acpi/interrupts/gpe03` (0 = nenhum evento do EC, a linha 1 da tabela cai); `/boot/config-*`; cópia de `/sys/firmware/acpi/tables/FACP`.
3. Cortes no Linux:
   - com ACPI, `module_blacklist=snd_hda_intel reboot=efi`: mudo com `C2` ≠ `08` prova que o reset frio apaga o estado;
   - **o que mais separa:** `acpi=off module_blacklist=snd_hda_intel reboot=warm,pci`, sem contar com tela, exigindo `C2` = `08`. Mudo: a cerca do ACPI vale. Tocando: caem todas as linhas de AML e sobra a 5;
   - com ACPI, `sync; echo b > /proc/sysrq-trigger`: se toca, o caminho de reboot (linha 4) sai;
   - `module_blacklist=snd_hda_intel rdinit=/nonexistent panic=10`: só código embutido.
4. Escritas no SODOS, uma por vez com um tom depois: `SOMTEST8.BAT` (linha 1; o tratador do SMI é código da BIOS que ninguém leu); depois, só no que a foto mostrar diferente, as linhas 3 e 2 (pedem comando novo no SOMDIAG). A sequência `0x0101` do `_PS3` no PGFSM, nunca.

**Reboot do SODOS preserva o estado (29/11 à noite).** Linux → reboot quente → SODOS tocando → `reboot` do SODOS (16:55) → SODOS: **tocou** (`AUDIO TESTE 440 2000`, ouvido pelo dono). PM `0xC2` = `08` nos dois boots. O `0xFE` ao 8042 e o `0xCF9` do `reboot.c` são inocentes, e o controle "SODOS frio → reboot → SODOS mudo" de 26/11 vale: o reboot quente em si não liga nem desliga nada. A foto desse boot (`FOTO4S.TXT`) só difere da `FOTO4Q.TXT` no que muda sozinho, no comando PCI do HDA (áudio ainda desligado na hora da foto) e nos bytes `0x97`–`0x99` do EC (`05 05 02` vindo do Linux, `00 00 00` depois do reboot do SODOS, com som nos dois): descartados. O `START.BAT` passou a ligar o WSL e abrir o Claude no boot, para esses testes poderem ser feitos de longe.

**Diagnóstico frio automático (29/11).** A primeira linha do `D:\START.BAT` chama `D:\TEMP\SOMFRIO.BAT`, que roda uma vez (no fim troca o próprio nome para `SOMFRIO.FEI`): `FOTO4F.TXT`, `FRIOQ.TXT` (eventos do EC), `FOTO4F2.TXT`, depois `SET AUDIO=1` e dois tons de 440 Hz, e o estado do driver em `FRIOAUD.TXT`. As leituras vêm antes dos tons porque, num BAT, depois de um `PLAY` ou `HDAVERB /T` a saída do `SOMDIAG` para arquivo sai cortada (defeito do sistema, não investigado). O `SOMFOTOF.BAT` e o `SOMFOTOQ.BAT` perderam a espera pelo mesmo motivo.

**Foto fria de 29/11 às 21:14 (`FOTO4F.TXT`, desligado antes, PM `0xC2` = `20`, dois tons mudos): a primeira diferença firme fora do que muda sozinho é o PM1 do ACPI**, que nenhuma foto antiga lia (bloco `acpi` do FCH, espelho das portas `0800`–`0805`):

| | PM1_EN (`0802`) | PM1_CNT (`0804`) |
|---|---|---|
| frio, mudo (`FOTO4F`, e `FOTO3F` regravada às 21:35 com o áudio ligado) | `4000` | `0000` |
| vindo do Linux, tocando (`FOTO4Q`) | `0000` | `0002` (BM_RLD) |
| SODOS reiniciado pelo SODOS, tocando (`FOTO4S`) | `0000` | `0002` |

São registradores que só o núcleo ACPI do sistema grava (com `acpi=off` o Linux não toca neles), atravessam o reset quente e zeram sem energia: batem com todos os fatos. Podem ser a causa ou só a marca de que o ACPI rodou. `SOMDIAG PM1` lê; `SOMDIAG PM1 EN vvvv` e `SOMDIAG PM1 CNT vvvv` gravam (o CNT recusa os bits 10–13, de dormir e desligar). O resto da comparação: CMOS, `C00`/`C01`, SMN, BIOS RAM, ASF, SMBus e WDT iguais; EC `0xA7` = `09` só na `FOTO4F` (já era `00` na `FOTO3F` 20 minutos depois, mudo); `00:14.0` `0xF0` = `82` no frio e `80` no quente hoje, mas `80` no frio em 26/11; GPIO `4B` é o ruído de sempre. Sem eventos pendentes no EC (`FRIOQ.TXT`). A `FOTO3F.TXT` de 26/11 foi sobrescrita pelo `SOMFOTO.BAT` antigo.

**PM1 descartado como causa (29/11 às 21:39).** No boot frio mudo: tom de controle, `SOMDIAG PM1 CNT 0002` e tom, `SOMDIAG PM1 EN 0000` e tom. Os registradores aceitaram os valores do boot quente e **nenhum tom saiu**. O PM1 é só a marca de que um sistema com ACPI rodou; serve para conferir, num teste às cegas, se o ACPI do Linux chegou a subir (ler `SOMDIAG PM1` no SODOS depois do reboot). Com a tabela `C00`/`C01` e o SMN `0x14300000` iguais no frio e no quente, o `_PIC` (linha 3 da tabela acima) também sai.

**SMI `C0` descartado (29/11, ~21:50).** `SOMTEST8.BAT` no boot frio mudo, rodado pelo dono: nenhum dos três tons saiu (linha 1 da tabela acima).

**Pista nova: o reset do ACPI desta máquina é um SMI.** A FADT (`D:\TEMP\ACPI\FACP0.BIN`) confirma `SMI_CMD` = `B2` e `ACPI_ENABLE` = `A0`, e diz que o registrador de reset é a porta `B2` com o valor `BE` (não o `0xCF9`). O Linux com ACPI reinicia por aí (`acpi_reboot`, o padrão); com `acpi=off` não, e o `reboot.c` do SODOS usa `0xFE` no 8042 e `0xCF9`. Isso explica os fatos sem precisar de nada do boot do Linux: quem liga o alto-falante pode ser o tratador SMM do reset `BE` (ou o POST que vem depois dele), e o reboot do SODOS só preserva o que já estava ligado. Ponto contra: o Linux toca no boot frio, sem reboot nenhum. Teste: no SODOS frio e mudo, `SOMDIAG SMI BE 00` (a máquina reinicia) e tom no boot seguinte; o `D:\TEMP\SOMFRIO.BAT` foi refeito para isso (`FOTO4B.TXT`, `BEPM1.TXT`, dois tons, vira `SOMFRIO.BE`).

**Reset pelo ACPI descartado (29/11 às 21:46).** SODOS frio e mudo → `SOMDIAG SMI BE 00` → a máquina reiniciou (PM `0xC2` = `08`) → dois tons no boot: **mudo** (`FOTO4B.TXT`). O PM1 que eu tinha gravado (`0000`/`0002`) atravessou o reset: a marca só vale se ninguém escrever nela no SODOS. Sobra o boot do Linux com ACPI. A partir daqui o `START.BAT` chama `D:\TEMP\SOMBOOT.BAT` em todo boot (`BOOTPM1.TXT`, `BOOTFOTO.TXT`, `SET AUDIO=1` e um tom), para os cortes no Linux não dependerem de ninguém digitar nada no SODOS.

Foto quente feita em 29/11 às 15:34 (`FOTO4Q.TXT`, boot vindo do Linux, PM `0xC2` = `08`); falta a fria (`SOMFOTOF.BAT`). O `D:\TEMP\HDAVERB.EXE` era de 25/11, sem o `/T` (mandava o verbo `2000` ao nó 0 e não esperava): recompilado em 29/11, o antigo em `HDAVERB.OLD`. Valores do EXTRA nessa foto, iguais aos de uma leitura 10 minutos antes: `pirq` 00–07 = `1F`, 13 = `00`, 80–83 = `10`..`13`, 84–87 = `1F`; SMN `14300000` = `00000214`, `0900E784` = `00000106`, `0900E78C` = `00003100`.

## Limites

- Só saída: o codec não grava (sem microfone e sem entrada de linha; no Ryzen os microfones internos ficam no ACP, outro dispositivo). O som que sai pode ser lido pelo loopback ("som do PC", acima) — é gravação do que toca, não de uma entrada.
- Sem HDMI/DisplayPort.
- Codecs que precisam de ajustes específicos (coeficientes da Realtek, GPIO de amplificador, amplificadores inteligentes por I2C) podem ficar mudos: o `AUDIO` mostra o caminho escolhido para comparar com o `hda-analyzer`/`codec#` do Linux.
- A conversão de taxa não tem filtro: boa para voz, avisos e jogos; música fica melhor em 48 kHz.
