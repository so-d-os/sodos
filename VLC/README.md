# VLC/ — MPLAY, o player de vídeo do SODOS

Um player no estilo do VLC: abre os formatos comuns, toca com som, pausa, pula
e muda o volume, numa janela do WIN.

```
mplay ARQUIVO        toca (MP4, MKV, AVI, WebM, MOV, TS, FLV, OGG, MP3, FLAC, WAV...)
mplay -i ARQUIVO     mostra as trilhas e os codecs
```

| Tecla / rato | Faz |
|---|---|
| Espaço, clique no vídeo, botão ▶ | pausa / continua; no fim do arquivo, recomeça do início |
| ← → | volta / avança 10 s |
| PgUp PgDn | volta / avança 60 s |
| ↑ ↓, roda do rato | volume |
| M | tira / põe o som |
| F, clique duplo | amplia / restaura a janela |
| Home | volta ao começo |
| Esc, Q | fecha |
| barra de progresso | clique ou arraste para pular |

## Por que não é o VLC portado

O VLC é o libvlccore mais centenas de módulos carregados por `dlopen`, e a
interface é em Qt. Portar isso significa portar o Qt e o sistema de módulos.
A parte que importa para tocar vídeo, os decodificadores, o VLC pega do
FFmpeg (o módulo `avcodec`). O MPLAY usa o mesmo FFmpeg direto, compilado
para o SODOS 64 bits, com uma interface pequena feita com `k_gui_*`.

## Como é feito

```
arquivo ─► leitor (demux.c) ─┬─► fila de áudio ─► audio.c ─► k_audio_write (relógio)
          libavformat        └─► fila de vídeo ─► video.c ─► fila de quadros
                                                              │
                              main.c: no tempo do relógio ◄───┘
                              swscale → RGBA → k_gui_pixels;  ui.c: barra de controle
```

| Arquivo | O que faz |
|---|---|
| `src/player.h` | o estado comum e as interfaces entre as partes |
| `src/main.c` | abre tudo, o relógio, o laço de mostrar quadros, teclado e rato |
| `src/demux.c` | abre o arquivo (libavformat), filas de pacotes, seek |
| `src/audio.c` | decodifica, converte para 48 kHz estéreo 16 bits (swresample), volume, `k_audio_*` |
| `src/video.c` | decodifica em várias threads e guarda até 4 quadros |
| `src/ui.c` | a barra de controle, desenhada com `k_gui_fill`/`k_gui_text` |

- O **relógio** é o som: posição = pts do que já foi entregue à placa menos o
  que ainda está na fila do kernel (`k_audio_pending`). Sem som, ou depois que
  o som acaba, vale o relógio do sistema.
- Quadro **atrasado** mais de 150 ms é pulado, e o vídeo alcança o som.
- O decodificador de vídeo usa 4 threads. Os pthreads do port viram
  `k_threads` e rodam em outras CPUs.
- O **seek** é feito pelo leitor: esvazia as filas, manda uma marca de flush
  aos decodificadores e corta o som que estava na fila do kernel.

## Compilar

No Linux do WSL:

```bash
sh /d/SOURCE/SODOS/develop/FFMPEG/SODOS64/BUILD.SH
```

```bash
sh /d/SOURCE/SODOS/VLC/BUILD.SH
```

O primeiro compila o FFmpeg para o SODOS (uma vez; leva bastante tempo numa
CPU), e o segundo compila o `MPLAY.EXE` em segundos. O FFmpeg fica em
`develop/FFMPEG/SODOS64/OUT` (fora do git), para outros programas usarem.

Se o kernel em uso for mais velho que o `KERNEL.IMP` do `c_compiler`, o
`.EXE` é recusado com "falta k_...". Nesse caso, defina `SODOS_KERNEL_IMP`
com a lista do kernel que vai rodar o player (veja
`src13/firefox/toolchain/sodos-gcc.py`).

## Formatos

Estão em `develop/FFMPEG/SODOS64/BUILD.SH` (`SEL=`):

- **containers:** MP4/MOV, MKV/WebM, AVI, MPEG-TS/PS, FLV, OGG, ASF/WMV, WAV,
  MP3, AAC, FLAC, AC3;
- **vídeo:** H.264, HEVC, VP8, VP9, MPEG-1/2/4, DivX/Xvid, H.263, MJPEG,
  Theora, WMV 1/2/3, VC-1, FLV;
- **som:** AAC, MP3, MP2, AC3/E-AC3, Opus, Vorbis, FLAC, ALAC, WMA, DTS, PCM.

Ainda não: AV1 (o FFmpeg só tem decodificador de AV1 com o dav1d, que é
outra biblioteca), legendas, listas de reprodução, rede (http, YouTube) e a
abertura de arquivos pela própria janela.
