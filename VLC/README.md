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
| `src/demux.c` | abre o arquivo lendo em pedaços (AVIO sobre `k_fread`), filas de pacotes, seek |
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
- O **arquivo é lido em pedaços**: o `open()` do POSIX.DLL e o `fopen` da libc
  guardam o arquivo inteiro na memória, e um vídeo de 200 MB pedia um bloco
  contíguo de 200 MB na arena baixa (~1,5 GB, dividida com o WIN e o WINE e
  picada em blocos de 64 KB) — quando não cabia, o player morria com "Memoria
  insuficiente" antes de abrir a janela. O `demux.c` dá ao FFmpeg um
  `AVIOContext` próprio: `io_ler` chama `k_fread` em blocos de 512 KB e
  `io_seek` só mexe num contador. A memória do player não cresce com o
  arquivo (o custo fixo é o buffer de 512 KB).

## Memória

O `MPLAY.EXE` é de 64 bits (`x86_64-sodos-gcc64`) e o carregador o abre acima
de 4 GB. O heap também vem de lá: o `main.c` define
`const unsigned long __so_malloc_high_min = 1;`, que faz o `lib/stdlib.c`
pegar os blocos grandes e os pedaços de 64 KB do `k_hmalloc` (RAM acima de
4 GB, cota do `SET HIMEM`) em vez da arena baixa — a mesma escolha do
`FIREFOX.EXE` (`src13/firefox/sodos/port/sodos_mmap.c`). Sem esse símbolo, o
malloc do port ficava só na arena baixa e um arquivo de 200 MB não cabia.

Com a leitura em pedaços, a maior parte da memória passou a ser dos
decodificadores, não do arquivo: as filas param em 16 MB de vídeo e 2 MB de
som, e o vídeo guarda 4 quadros decodificados.

Limites que continuam valendo: o `k_fsize` devolve `int`, então o arquivo tem
de ficar abaixo de 2 GB (o `k_fread` usa offset de 32 bits), e o AVI 1.0 que
o `RECVID` grava já para em 1,9 GB.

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
