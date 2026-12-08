# Microfone

O SODOS grava de microfones USB: headsets e microfones USB (USB Audio Class 1 e 2) e o microfone embutido das webcams. As entradas P2 da placa-mãe (HD Audio) ainda não gravam.

## Ligar e desligar

| Linha | O que faz |
|---|---|
| `SET MIC=1` | Liga o microfone 1 de `MIC /L` (`SET MIC=2` o segundo...). |
| `SET MIC=0` | Desliga. Quem estava gravando para na hora, e `k_mic_open` responde -4. |
| `MIC /L` | Lista os aparelhos de áudio USB: nome, VID:PID, porta, formatos. O `*` marca o de `SET MIC`. |
| `MIC` | Estado: o escolhido, se alguém grava, pacotes, perdas, nível de pico e volume. |
| `MIC TESTE [s]` | Grava s segundos (3) e mostra o nível a cada 1/4 s. Fale no microfone. |
| `MIC VOL [0..100]` | Lê ou muda o volume do microfone no aparelho (Feature Unit). Vale também para a próxima gravação. |

Depois de um `TROCA KERNEL` (que não registra comandos novos), use `AUDIO MIC ...` no lugar de `MIC ...`.

O aparelho só é ligado quando um programa abre o microfone, e é solto no `k_mic_close`, no fim do programa, ou depois de 5 s sem leitura.

## Programas do SODOS (`so.h`)

```c
int k_mic_open(int rate, int channels, int bits); /* 0 ok; -2 ocupado; -4 SET MIC=0; -5 sem microfone */
int k_mic_read(void* buf, int bytes, int timeout_ms); /* bytes lidos; 0 = nada no tempo */
int k_mic_avail(void);
int k_mic_close(void);
int k_mic_volume(int pct);
int k_mic_state(void);   /* 0 desligado; n escolhido; -n sem aparelho */
```

O kernel guarda 1 s do aparelho (16 bits, 1 ou 2 canais, na taxa dele) e converte para a taxa, os canais e os bits pedidos. Um programa que atrasa mais de 1 s perde o mais velho.

## Programas do Windows (WINE.DLL)

Com `SET MIC=n` e um aparelho ligado, o WASAPI mostra um segundo aparelho, "Microfone (SODOS)" (`eCapture`, 48 kHz estéreo float; aceita também 16 bits e de 1 a 8 canais). O Chrome usa esse aparelho no `getUserMedia`. Cada processo tem uma thread de captura que lê `k_mic_read` e entrega pacotes de 10 ms pelo `IAudioCaptureClient`. Sem microfone (outro programa com ele), entra silêncio no ritmo do relógio.

**Ainda não funciona no Chrome (01/12/2026):** o Chrome abre o "Microfone (SODOS)" e o processo de áudio dele (`audio.mojom.AudioService`) lê os pacotes com o som certo (cerca de 100 `GetBuffer` por segundo, nada perdido), mas nenhum quadro chega à página: a trilha do `getUserMedia` termina na hora e o WebAudio só lê zeros. A falha está na passagem do processo de áudio para o renderer (memória compartilhada só-leitura e sync socket do Chromium sobre o WINE.DLL), não no driver. Os testes também deixaram processos `chrome.exe` presos (`kill chrome.exe` antes de reabrir). Página de teste: `D:\TEMP\MICTEST.HTML` (o botão 3 conta os quadros que chegam à página).

A lista de aparelhos do WASAPI é montada quando o programa abre: mudar `SET MIC` com o programa aberto só vale depois de reabri-lo (não há aviso de troca de aparelho).

## Firefox (FIREFOX.EXE)

O `getUserMedia` do Firefox (Teams Web, Meet, páginas de teste) usa o microfone pelo backend `sodos` do cubeb (`firefox/sodos/cubeb/cubeb_sodos.c`) e a webcam pelo `k_cam_*` (`firefox/sodos/webrtc/video_capture_sodos.cc`, patch 0023). O microfone aparece com o nome de `MIC /L` (o marcado com `*`); a webcam, como "Webcam USB (SODOS)", nos modos MJPEG e YUY2 que ela anuncia. A janela de permissão do Firefox precisa do patch 0024: sem ele o pedido fica parado, sem janela (o Firefox do SODOS roda num processo só).

Testado em 08/12/2026 com `D:\TEMP\GUMTEST.HTML` (`file:///D/TEMP/GUMTEST.HTML`; o port escreve `D:\X` como `/D/X`): janela de permissão, Allow e o nível do microfone mexendo na página.

Para testar sem a janela de permissão: `media.navigator.permission.disabled = true` no `about:config` (libera tudo para qualquer site; volte para `false` depois).

A webcam é de um programa por vez: com o WEBCAMV aberto, o Firefox não consegue ligá-la. O mesmo vale para o microfone.

## Como funciona

- `kernel/xhci.c`, seção "microfone (USB Audio)": lê os descritores, escolhe a alternativa (48 kHz e 16 bits antes), configura o endpoint isócrono IN, acerta a taxa (UAC1 no endpoint, UAC2 no Clock Source) e tira o mudo das Feature Units do caminho até o microfone. Os eventos vão para o interruptor 2 do controlador (o 1 é da webcam); uma thread do kernel converte os pacotes para o anel.
- `kernel/mic.c`: `SET MIC`, dono (um programa por vez), conversão e os `k_mic_*`.
- `shell/cmd_mic.c`: o comando `MIC`.
- `wine/dll/wasapi.c`: o aparelho de captura do WASAPI.

Log: linhas `[xhci] microfone:` e `[mic]` no `D:\LOG\SERIAL.LOG`; no WINE, `som: ... captura`/`microfone`.
