# Flutter nativo no SODOS

Port do engine do Flutter como *custom embedder* LP64, compilado com o
toolchain do port (libc do SODOS, libc++ 18, pthreads da libsodos) e o clang
do próprio engine. O Dart é o mesmo do port de `dart/` (3.13.2).

| Etapa | O que é | Situação |
|---|---|---|
| F1 | Dart compila dentro do SODOS (`D:\DART\DARTC.BAT`) | feita 15/12 (`dart/README.md`) |
| F2 | `libflutter_engine` (embedder, release, Skia na CPU) | feita 15/12 |
| F3 | `FLUTTER.EXE`: janela do WIN, mouse, teclado, texto, área de transferência | feita 15/12 |
| F4 | app sem o `flutter_tools`: `main.dart` → `app.dill` → `app.so`, dentro do SODOS (`D:\FLUTTER\FLUTC.BAT`) | feita 15/12 |
| F5 | GLES pelo Mesa (radeonsi da RX 570), software sem a placa | feita 15/12 |
| F6 | plugins: path_provider, shared_preferences, url_launcher, file_selector | feita 15/12 |

## Arquivos

| Arquivo | O que faz |
|---|---|
| `scripts/fetch-engine.sh` | Clona o Flutter 3.47.2 (repositório único) em `~/fluttersrc` e roda o `gclient sync` (~25 GB). O checkout é a raiz do gclient: o `engine/scripts/standard.gclient` tem `"name": "."`. |
| `scripts/toolchain.sh` | Monta o toolchain custom do GN em `~/fluttersrc/sodos-toolchain`: `bin/clang`, `clang++`, `x86_64-sodos-ar/nm/readelf/strip` e um `sysroot` vazio. |
| `toolchain/sodos-clang.py` | O "clang" do alvo: compila com o clang do engine e os headers do port (`-nostdinc`, `-mno-red-zone`, sem canário, `sodos_dart_compat.h`); liga pelo `firefox/toolchain/sodos-gcc.py` com os objetos de `dart/build/port`. |
| `patches/engine-0001-sodos.patch` | `BUILDCONFIG.gn`: o alvo `x86_64-sodos` usa a libc++ do port (a do engine pede locale); os toolchains do host marcam `sodos_host_tools` e ficam com a do engine. `txt/platform_linux.cc`: as fontes do sistema vêm de `D:\SODOS\FONTS` (Roboto primeiro). |
| `patches/skia-0001-sodos.patch` | `SkOSFile_posix.cpp`: lê arquivos por `fseek`+`fread` (a libc do SODOS não tem `fileno` de arquivo comum, e o `pread` falhava) e compara a extensão sem maiúsculas (o FAT devolve `ROBOTO.TTF`). |
| `scripts/build-engine.sh` | Aplica os patches (engine, Skia e `dart/patches`), monta o toolchain, compila e liga o `FLUTTER.EXE` (com o Mesa radeonsi: `MESA_OBJ`, `LIBDRM`) e o `FLUTMIN.EXE`. `instala` copia o teste para `D:\TEMP\FLUT`. |
| `runner/flutter_sodos.cc` | `FLUTTER.EXE` (F3 e F5): o app numa janela do WIN, desenhado pela placa ou por software (veja "O runner" e "GPU", abaixo). |
| `runner/plugins_sodos.cc` | A parte nativa dos plugins (F6): StandardMessageCodec, url_launcher e file_selector pelo WIN, e o `environ` do Dart (veja "Plugins", abaixo). |
| `scripts/stage-sdk.sh` | Monta o `D:\FLUTTER` (F4): `GENSNAP.EXE` do engine para o SODOS, o `frontend_server`, o SDK patched, os pacotes (`flutter`, `sky_engine`, os plugins e as dependências do pub, com os remendos e o registrant do F6), o `FLUTTER.EXE` e o `FLUTC.BAT`. `instala` copia para `D:\FLUTTER` (197 MB, 106 do `FLUTTER.EXE`). |
| `sdk/FLUTC.BAT` | Compila um app dentro do SODOS: `FLUTC main.dart PASTA` → `PASTA\app.so` + `PASTA\flutter_assets`. |
| `scripts/prepara-app.sh`, `scripts/pacotes.py` | Prepara um app com pacotes do pub para o `FLUTC` (veja "App de verdade"); o `pacotes.py` também monta os pacotes do `stage-sdk.sh`. |
| `sdk/flutcli.c` | O comando `flutter` do SODOS (`D:\FLUTTER\FLUTTER.EXE pub get / build / run`; veja "O comando flutter"). |
| `sdk/websrv.c`, `sdk/WEBSRV.BAT` | O servidor do `flutter run -d chrome`: EXE do Windows (gcc + ld pelo `wine/tests/build-pe.sh`), pelo TCP local do WINE. |
| `scripts/flutter-web.sh` | Monta na VM o Flutter oficial que compila para a web (`prepara-app.sh --web`). |
| `test/wsget.c` | `WSGET.EXE`: cliente HTTP pelo `ws2_32`, para testar o `WEBSRV`. |
| `apps/<nome>/` | Remendos por app para o comando `flutter`: `overrides.yaml` e `hook.sh` (hoje o `app_clinica`). |
| `sdk/flutassets.dart` | O `FLUTASSETS`: monta o `flutter_assets` (ícones do Material, assets e fontes do `pubspec.yaml`; veja "Ícones e assets"). |
| `test/embedder_min.cc` | `FLUTMIN.EXE`: roda o `app.so` de uma pasta com o renderizador por software e grava o primeiro quadro em `QUADRO.BMP` e o log em `FLUTMIN.LOG`. |
| `test/futuro.cc` | `FUTURO.EXE`: `std::promise`/`std::future` e `condition_variable` entre threads (o teste que achou o `exception_ptr`, abaixo). |
| `test/fontes.cc` | `FONTES.EXE`: lista `D:\SODOS\FONTS` pela libc do port e as famílias que a Skia carrega (`D:\TEMP\FONTES.LOG`). |
| `exemplo/` | `lib/main.dart` (`ola_sodos`): fundo azul, faixa verde de 40 px e um quadrado laranja de 200x200, para o `FLUTMIN`. `lib/contador.dart`: Material com botões, campo de texto, lista rolável e SnackBar, para o `FLUTTER.EXE`. `lib/plugins.dart`: os quatro plugins (contador de aberturas, pastas, Firefox, abrir/salvar/pasta). `lib/animacao.dart`: 96 caixas girando com gradiente e sombra e os quadros/s na tela, para medir GL contra software. `lib/icones.dart`: ícones do Material, imagens e uma fonte do `pubspec.yaml`. |

## Compilar o engine (VM do WSL)

```sh
bash /d/SOURCE/SODOS/src13/flutter/scripts/fetch-engine.sh        # uma vez
bash /d/SOURCE/SODOS/src13/flutter/scripts/build-engine.sh instala
bash /d/SOURCE/SODOS/src13/flutter/scripts/stage-sdk.sh instala
```

O GN do engine sai com `--enable-minimal-linux` (sem freetype/X11 do
sistema), `--embedder-for-target`, `--runtime-mode release`. São 5.615 passos;
com 6 vCPUs e os headers no ext4 (`BIND=1`, padrão) leva uns 20 minutos. Os
utilitários do host (`impellerc`, `flatc`, `gen_snapshot` do host) saem em
`out/sodos_release/clang_x64`.

Precisa do `vpython3` do depot_tools no PATH, mas do `/usr/bin/ninja`
(`apt-get install ninja-build`; a raiz da VM volta ao original no reboot): o
`ninja` do depot_tools pede bootstrap.

A saída é `out/sodos_release/libflutter_engine.so` (121 MB): o `-shared` do
port vira um objeto relocável (`ld -r`), ligado inteiro no EXE; o
`--gc-sections` deixa o `FLUTMIN.EXE` em 17 MB.

## Compilar e rodar um app dentro do SODOS (F4 e F3)

```
cd D:\TEMP\FCONT                           (a pasta com o .dart)
D:\FLUTTER\FLUTC.BAT contador.dart APP     (~5 s)
D:\FLUTTER\BIN\FLUTTER.EXE APP             (abre a janela do app)
```

O `FLUTC` roda o `frontend_server` (AOT, `--tfa`) no `D:\DART\DARTAOT.EXE` do
F1 e o `GENSNAP.EXE` do engine (`app-aot-elf --strip`), os mesmos passos do
`flutter build` de release. Os caminhos vão relativos à pasta atual ou no
estilo `/d/X/Y`: o Dart acha que está no Linux. O app usa os pacotes do
`D:\FLUTTER\package_config.json` (o `flutter` e as dependências dele); um app
com pacotes próprios passa o seu `package_config.json` como terceiro argumento.

O `FLUTTER.EXE` abre o app numa janela (o título é o nome da pasta) e grava o
log em `APP\FLUTTER.LOG`, inclusive o `print` do Dart. O `FLUTMIN.EXE APP` não
abre janela: grava o primeiro quadro (800x600) em `APP\QUADRO.BMP` e o log em
`APP\FLUTMIN.LOG`; o `ola_sodos` leva ~50 ms até o primeiro quadro. Um vigia
encerra o `FLUTMIN` depois de 60 s e diz no log em que etapa estava.

**Rode pelo prompt de um Command ou pelo `command`**, nunca pela API do SODOS
(`sh /d/WSL/SODOS FLUTTER.EXE`): por ela a linha roda dentro do laço do WIN,
e uma espera do engine congela o desktop (aconteceu em 15/12).

Na VM, o mesmo app sai com as ferramentas do host:

```sh
O=~/fluttersrc/engine/src/out/sodos_release
dartaotruntime $O/frontend_server_aot_product.dart.snapshot --sdk-root $O/flutter_patched_sdk/ \
  --target=flutter -Ddart.vm.product=true --aot --tfa --target-os linux \
  --packages .dart_tool/package_config.json --output-dill app.dill package:ola_sodos/main.dart
$O/clang_x64/gen_snapshot --deterministic --snapshot_kind=app-aot-elf --elf=app.so --strip app.dill
```

(o `pub get` precisa do `FLUTTER_ROOT` com `bin/cache/pkg/sky_engine` e
`bin/cache/flutter.version.json`, que o `stage-sdk.sh` cria).

## O runner (`FLUTTER.EXE`, F3)

- Desenho: pela placa (GL, seção "GPU") ou por software (Skia na CPU, quadro em BGRA na thread de raster). Nos dois casos a thread principal copia o quadro para a janela com `k_gui_pixels` (RGBA) e `k_gui_present` (~3 ms em 1572x853). O app da janela toda mostra o primeiro quadro logo depois do `main()`.
- Laço: a thread principal é a plataforma do engine (task runner próprio). No mesmo laço ela roda as tarefas da plataforma, as mensagens dos canais e os eventos do WIN, como o `nsAppShell` do Firefox: `k_gui_event` sem espera e uma espera de até 8 ms na condição. O vsync é uma thread do runner a 60 Hz (`vsync_callback`), numa fase fixa. `FLUTTER_VSYNC=0` volta ao temporizador do engine.
- Mouse: `GUI_EV_DOWN/UP/DRAG/WHEEL` e `GUI_EV_MOVE` (com `k_gui_hover`, para o realce sob a seta) viram `FlutterPointerEvent`. Um passo da roda rola 48 px.
- Teclado: o WIN manda só o caractere, sem a tecla solta. Cada `GUI_EV_KEY` vira apertar e soltar (`FlutterEngineSendKeyEvent`, com chave lógica e física USB), com Ctrl/Shift/Alt apertados em volta. Os acentos chegam em CP850 e são convertidos. Backspace, setas, Home/End, Ctrl+A/C/X/V/Z e Tab são os atalhos do próprio framework. O Flutter 3.47 (modo `keyDataThenRawKeyData`) só entrega o `KeyEvent` aos atalhos quando chega a mensagem crua da mesma tecla, então cada tecla também vai em `flutter/keyevent`, no formato do GTK (keyval, código X, máscara de Ctrl/Shift/Alt). Sem essa mensagem só as letras funcionavam (pelo `textinput`), e Backspace, setas e Enter não faziam nada.
- Saída: o X desligava o engine ("Shutdown: kSuccess"), mas o processo ficava, porque o `exit` do main só encerra a thread que o chama e as threads do Dart e de E/S seguiam vivas. A janela ficava na tela, parada. Agora o runner guarda o próprio pid (`k_getpid`) e no fim se encerra com `k_kill(pid, 0)` ("fim: encerrando o processo"). Se o desligamento do engine passar de 5 s (app com a UI presa), ele se encerra assim mesmo.
- Texto (`flutter/textinput`): o runner guarda o texto e a seleção do campo ativo, insere os caracteres e manda `updateEditingState`. Enter faz `performAction` (o `onSubmitted`), ou quebra a linha num campo multilinha.
- `flutter/platform`: área de transferência (`k_clip_get`/`k_clip_set`, com `k_gui_clip(1)` para o Ctrl+V chegar como tecla) e `SystemNavigator.pop`. `flutter/mousecursor`: a forma da seta (`k_gui_cursor`: texto, setas de redimensionar, mover). `flutter/keyboard`: estado vazio. Os outros canais respondem "não implementado".
- Janela: mudar o tamanho (borda, maximizar) manda as métricas novas. O X fecha o engine (`FlutterEngineShutdown`).
- Fontes: as do sistema vêm de `D:\SODOS\FONTS` (Roboto, DejaVu Sans, Noto, Inter...), pelo patch do engine e da Skia. Os ícones do Material e as fontes e imagens do `pubspec.yaml` vêm do `flutter_assets` (seção "Ícones e assets").

Testado em 15/12 com o `contador.dart`: cliques nos botões, rolar a lista, tocar num item (SnackBar), digitar no campo com Enter (`onSubmitted`), mudar o tamanho e fechar pelo X. Ainda sem teste: Ctrl+C/Ctrl+V e a forma da seta (os acentos foram testados no F5: "ação").

## GPU (`FLUTTER.EXE`, F5)

Mipmaps: no Mesa radeonsi do port, os níveis menores saem corrompidos. Uma imagem reduzida (um `CircleAvatar`, por exemplo) virava blocos, enquanto a imagem inteira, ou com `/SW`, saía certa. O patch do engine (`dl_sk_conversions.h`) desenha o `kMipmapLinear` como bilinear sem mipmap. Gerar os níveis pela Skia (`fDoManualMipmapping`) não mudou nada, e o `fSuppressMipmapSupport` travava o raster do app_clinica (0,1 quadro/s).

`FLUTTER.EXE [/SW] PASTA`. O EXE leva ligado o Mesa radeonsi do port (o mesmo
objeto do Firefox, `docs/GPU.md`; o EXE passa de 17 MB para 106 MB) e tenta a
placa primeiro:

- EGL *surfaceless* (`sodos_mesa_eglGetProcAddress`), GLES 3, três contextos
  compartilhados: o do raster (Skia), o de recursos (texturas da thread de IO)
  e o da thread leitora. A Skia desenha num FBO RGBA8 com profundidade e
  stencil, do tamanho da janela.
- Entrega por PBO: no `present` o `glReadPixels` vai para um de três PBOs
  (memória do sistema com cache) com uma cerca, e o raster volta logo. A
  thread leitora espera a cerca, mapeia o PBO e copia as linhas (de baixo para
  cima) para o quadro da janela. A placa desenha o quadro N+1 enquanto a CPU
  copia o N. `FLUTTER_PBO=0` faz a leitura direta (síncrona).
- Volta ao software se o `eglInitialize` falhar (o WIN sem o WINGFX/AMDGFX, ou
  um PC sem a RX 570), se o renderer for llvmpipe/softpipe, com `/SW` ou com
  `FLUTTER_GL=0`. O log diz qual: `renderizador: GL (...)` ou `software`.
- O `FLUTTER.LOG` mostra a cada 5 s os quadros/s, a cópia, o vsync e a espera
  da cerca (o tempo da placa por quadro).

Medido em 15/12 com o `animacao.dart` (96 sombras com blur, um passo da placa
por sombra) na RX 570:

| | 1572x853 | 1920x1040 (maximizada) |
|---|---|---|
| software | 26-32 quadros/s | 7 quadros/s |
| GL, leitura direta | 30 quadros/s (raster 33 ms, 11 ms no `glReadPixels`) | |
| GL, PBO e vsync próprio | 35 quadros/s (raster ~22 ms, cópia 0,4 ms) | 33 quadros/s |

Com GL o tamanho da janela quase não pesa. O que falta para os 60: o raster
gasta ~22 ms de CPU (a Skia montando os comandos e o Mesa entregando à placa
pelo `k_gpu`), e a placa ~11 ms. O caminho sem cópia (um BO na VRAM mostrado
pelo WIN com `k_gui_win_gpu`, como o J4 do Firefox) tiraria também os ~3 ms
da entrega à janela.

O `contador.dart` no GL: texto, cliques e digitação com acentos funcionam, e
um app parado desenha 0,1 quadro/s (só quando muda).

## Plugins (F6)

O SDK (`D:\FLUTTER`) traz quatro plugins com as dependências deles, e o
`FLUTC` os liga a qualquer app que use o `package_config` do SDK:

| Plugin | Como funciona no SODOS |
|---|---|
| `path_provider` | Só Dart (`path_provider_linux`). As pastas vêm do ambiente que o `FLUTTER.EXE` monta: dados em `D:\USER\DEFAULT\.local\share\<app>`, cache em `.cache\<app>`, temporária em `D:\TEMP`, Documentos/Downloads/Imagens/Vídeos/Área de trabalho nas pastas do `D:\USER\DEFAULT`. |
| `shared_preferences` | Só Dart (`shared_preferences_linux`): um JSON na pasta de dados do app. |
| `url_launcher` | `http`/`https` abrem no Firefox do SODOS (`D:\APPS\FIREFOX\FIREFOX.EXE`, ou `SET FLUTTER_NAVEGADOR=...`); `file:` abre como o duplo clique (`k_win_open_doc`: LINKEXT, imagem, vídeo, texto ou Explorer). |
| `file_selector` | Abrir, abrir vários, salvar e escolher pasta pelo `EXPLORER.EXE`, com o mesmo protocolo do "Escolher arquivo" do Firefox (`firefox/sodos/widget/SodosFilePicker.cpp`). Os filtros viram os do Explorer (até 8); tipos só MIME não filtram. |
| `file_picker` | O do pub roda `which`/`zenity` por `Process.run`, mas um app do SODOS não roda processos ("ProcessException ... which zenity"). O `pacotes.py` remenda o `lib/src/utils.dart`: no Linux, os argumentos do zenity viram um pedido ao canal `sodos/file_picker` do runner, que abre o mesmo seletor do `file_selector`, e a resposta volta no formato do zenity. |

Como as peças se encaixam:

- **Registrant**: um plugin com parte em Dart (`dartPluginClass`) é registrado
  pelo `_PluginRegistrant.register()`, que o `flutter_tools` gera por app e o
  engine chama antes do `main()`. Aqui o `stage-sdk.sh` gera um só para os
  plugins do SDK, `package:sodos_plugins/registrant.dart`, e o `FLUTC` o
  compila junto (`--source` e `-Dflutter.dart_plugin_registrant=`). Com um
  `package_config` próprio (terceiro argumento do `FLUTC`) ele fica de fora.
- **Parte nativa** (`runner/plugins_sodos.cc`): no Linux é C++ com GTK,
  falando com o Dart por canais do Pigeon (`dev.flutter.pigeon.<pacote>.<Api>.<método>`,
  StandardMessageCodec). O runner decodifica a mensagem (os tipos ≥ 128 do
  Pigeon viram uma marca com o valor de dentro), atende e responde
  `[resultado]` ou `[código, mensagem, detalhes]`. Um plugin novo é uma função
  e uma linha na tabela `kPlugins`.
- **Abrir no WIN**: `k_win_launch_arg` e `k_win_open_doc` recusam chamadas de
  thread, e o WIN atende um pedido por vez. Os pedidos entram numa fila que a
  thread principal tenta a cada volta do laço (por até 5 s). Só a espera da
  resposta do Explorer (um arquivo em `Z:`) roda numa thread.
- **Ambiente**: o Dart lê o `Platform.environment` do `environ`, que a libc do
  port deixa vazio (o `setenv` guarda noutra tabela). O runner monta o
  `environ` antes do engine: `HOME` (o do sistema, senão `D:\USER\DEFAULT`),
  `TMPDIR`, `XDG_*_DIR`, `LANG` e `FLUTTER_APP_ID` (o nome da pasta do app, que
  separa os dados de cada app). O log mostra `ambiente: HOME=..., app ...`.
- **Remendos no SDK** (`stage-sdk.sh`): o `path_provider_linux` tira o nome do
  app de `FLUTTER_APP_ID` (no Linux viria do `/proc/self/exe`, que o SODOS não
  tem), e o `xdg_directories` lê `XDG_<NOME>_DIR` antes de chamar o programa
  `xdg-user-dir`.

Testado em 15/12 com o `plugins.dart`: o contador do `shared_preferences`
passou de 1 para 2 ao reabrir; as pastas certas; o Firefox abriu o
flutter.dev; o `file:` abriu o `D:\TEMP` no Explorer; abrir arquivo (leu o
`LISTAGEM.TXT`), cancelar (lista vazia), salvar (`FLUTTER.TXT` gravado) e
escolher pasta.

Outros plugins: os que são só Dart para Linux funcionam se o pacote estiver
no SDK (acrescente ao `exemplo/pubspec.yaml` e rode o `stage-sdk.sh`; o
registrant os pega sozinho). Os que dependem de C++ com GTK precisam da parte
nativa no `plugins_sodos.cc`. Plugins por FFI (`sqflite_common_ffi`, por
exemplo) precisam da biblioteca nativa compilada para o SODOS.

## Ícones e assets

O `FLUTC` monta o `PASTA\flutter_assets` como o `flutter build`, com o
`FLUTASSETS` (`sdk/flutassets.dart`, que o `FLUTC` compila no próprio SODOS
na primeira vez, em `D:\FLUTTER\BIN\FLUTASSETS.AOT`). Ele lê o `pubspec.yaml`
da pasta atual:

```yaml
flutter:
  uses-material-design: true      # a fonte MaterialIcons (Icons.*)
  assets:
    - imagens/                    # a pasta toda; 2.0x/ e 3.0x/ ao lado viram variantes
    - dados/tabela.json
  fonts:
    - family: Titulo
      fonts:
        - asset: fontes/Montserrat.ttf
          weight: 700
```

Sem `pubspec.yaml`, só os ícones do Material. O resultado:
`AssetManifest.bin` (StandardMessageCodec, o que o `rootBundle` e o
`AssetImage` leem), `FontManifest.json` (o engine carrega as fontes dele),
`NOTICES.Z` e os arquivos. O resultado sai também em `PASTA\FLUTASSETS.LOG`,
porque a saída do `DARTAOT` nem sempre aparece no Command. A fonte dos
ícones vem do `D:\FLUTTER\fonts` (o `stage-sdk.sh` a tira do `fonts.zip` da
versão do Flutter). Os pacotes que declaram assets ou fontes no pubspec
deles (`cupertino_icons`, `font_awesome_flutter`...) entram como
`packages/<pacote>/...`, lidos do `package_config.json` da pasta (o do
`prepara-app.sh`), do `.dart_tool` ou do SDK. Ainda não: o corte da fonte de
ícones (vai inteira, 1,6 MB; o `flutter_tools` deixa só os ícones usados).

Dois problemas do port apareceram aqui:

- **`fstat` de pasta**: o port do Dart abre pasta como um fd falso
  (`sodos_dirfd_new`), que o `fstat` da libc não conhece. O
  `fml::IsDirectory` do engine faz `fstat` no fd do `flutter_assets`, e sem
  conserto nenhum asset carregava ("Unable to load asset:
  AssetManifest.bin", ícones como quadrados). O `build-engine.sh` troca o
  `fstat` do engine por `sodos_flutter_fstat` (`objcopy --redefine-sym`), que
  o `plugins_sodos.cc` atende com `stat` no caminho da pasta. O `--wrap` do
  `ld` não serve: o `fstat` vem da libc do SODOS pelo nome.
- **Caminho relativo numa thread erra a pasta**: o Dart roda o `main()` numa
  thread, e no SODOS a thread de um programa às vezes resolve caminho
  relativo pela pasta de outro Command (~5% das chamadas: ENOENT num arquivo
  que existe, EIO, e uma vez o `pubspec.yaml` de outra pasta). Caminho
  absoluto não erra (teste `D:\TEMP\CWDTEST`: 0 em 500). A causa é o
  `gui_thread_drv` (`video/visual.c`): com a tarefa do programa em
  `task_cur`, ele só olha o `mod_current_pid()`, que não é o do programa
  quando o WIN volta ao laço dele, e aí a thread cai nas pastas do mundo. O
  `FLUTASSETS` trabalha só com caminhos absolutos (a pasta atual lida 9
  vezes, fica a que mais vem) e ainda tenta de novo cada operação de arquivo.
  O conserto no kernel está por fazer.

Testado em 15/12 com o `exemplo/lib/icones.dart` (projeto com o
`pubspec.yaml` acima, uma imagem com variante 2.0x e a Montserrat): 20 ícones,
a AppBar, a NavigationBar e o botão `+` com os ícones certos, o título na
Montserrat, as duas imagens, e o `AssetManifest` com as variantes `[1.0, 2.0]`
do `logo.png`.

## O comando `flutter` (`D:\FLUTTER\FLUTTER.EXE`)

No SODOS, na pasta do projeto (a do `pubspec.yaml`), como no Windows:

```
cd D:\DEV\FLUTTERAPP\cloud_health\APP_CLINICA
flutter pub get
flutter build [-t lib/outro.dart]
flutter run -d sodos [-t lib/outro.dart] [/SW] [--verbose]
flutter devices
flutter doctor
```

**O que falta, antes de falhar.** Cada comando confere antes de começar as
partes do SDK de que precisa (a tabela `g_partes` do `flutcli.c`: `WSL.EXE`,
os scripts, o `FLUTC.BAT`, o `GENSNAP`, o `frontend_server`, o Dart do
SODOS, o runner, o `WEBSRV`...) e, se falta alguma, diz qual e como repor,
em vez de parar no meio com um erro de arquivo. Na VM, o `prepara-app.sh`
chama primeiro o `scripts/ambiente.sh`, que refaz o que a VM perde a cada
boot: monta o disco do Linux em `/mnt/linux` (com `e2fsck -p` antes),
`/dev/shm`, o swap, os links `/root/fluttersrc` e `/root/dartsrc`, e instala
o PyYAML pelo apt (cache em `/mnt/linux/sodos-build/aptcache`). O que não dá
para consertar sai numa linha `FALTA` com o que fazer. `flutter doctor`
mostra tudo isso (SDK, VM, rede até o pub.dev, Flutter da web) e, na pasta de
um projeto, os remendos achados, se o `pub get` já foi feito e se o app já
foi compilado. `build` e `run` sem `pub get` antes (ou com a cópia da VM
perdida) fazem o `pub get` completo sozinhos.

**`--verbose` (`-v`)**, com `pub get`, `build` ou `run`, faz três coisas:
- o `prepara-app.sh` mostra cada comando (`set -x`, com `SODOS_VERBOSE=1`) e a saída inteira do `dart pub get --verbose`;
- o `run` abre o runner com `/V`, que põe na tela e no `APP\FLUTTER.LOG` cada mensagem dos canais (`canal <-` vem do app, `canal ->` vai do runner) com o método e as respostas vazias, que no app viram `MissingPluginException` ou `null`;
- os erros do Dart sem `catch` ("Unhandled Exception") continuam saindo só na janela do `flutter run`.

Para um app que para num carregamento, as últimas linhas `canal <-` mostram o último plugin chamado.

**`--dart-define=K=V`**, com `build` ou `run` (até 6), vira `-DK=V` no frontend (argumentos 4 a 9 do `FLUTC.BAT`), para o `bool.fromEnvironment`/`String.fromEnvironment` do app. O app é sempre release, então `kDebugMode` é falso, e um app que desliga o `debugPrint` em release (o app_clinica faz isso) não mostra os próprios traces, nem com `--verbose`.

É o `sdk/flutcli.c` (o `stage-sdk.sh` o compila com o cc do host e o
instala em `D:\FLUTTER\FLUTTER.EXE` e em `D:\FLUTTER.EXE`: a raiz do `D:`
entra na busca de comandos, então `flutter` vale em qualquer pasta, sem
PATH). O `D:\FLUTTER\BIN\FLUTTER.EXE` continua sendo o runner. O único
dispositivo é `sodos` (`-d linux` etc. dão erro); `--release` e outras opções
do `flutter_tools` são ignoradas (o app é sempre AOT).

- `pub get` vai para a VM do WSL (`D:\WSL.EXE exec`, precisa de `SET
  WSL=1`): roda o `D:\FLUTTER\scripts\prepara-app.sh` (abaixo) com saída em
  `D:\FLUTTER\BUILD\<nome do pubspec>`. Leva ~1 min no C8x_clinica.
- `build` copia de novo só o código do app e dos pacotes `path:`
  (`prepara-app.sh --fontes`, sem o `pub get`) e roda o `FLUTC.BAT` no
  SODOS: `D:\FLUTTER\BUILD\<nome>\APP\app.so`. Sem `pub get` antes (no
  SODOS ou na VM), faz o completo. Mudou o `pubspec.yaml`: `pub get` de novo.
- `run` faz o `build` e abre o `APP` com o runner (`/SW`: por software).
- Remendos do app (o projeto não muda): `overrides.yaml` e `hook.sh` em
  `<projeto>\sodos\` ou em `D:\FLUTTER\apps\<nome>\` (o `stage-sdk.sh` copia o
  `flutter/apps` do repositório).
- **Web** (`flutter build web`, `flutter run -d chrome`, `flutter run -d
  web-server`; `-d web` vale `web-server`, por prefixo, como no
  `flutter_tools`): o site é compilado na VM pelo Flutter 3.47.2 **oficial**
  (`scripts/flutter-web.sh` monta uma cópia em
  `/mnt/linux/sodos-build/flutter-web`, um `git worktree` do checkout sem o
  `engine/`, com as estatísticas desligadas), pelo `prepara-app.sh --web`,
  em `D:\FLUTTER\BUILD\<nome>\WEB` (`--no-web-resources-cdn`: o CanvasKit vem
  do próprio site). Os remendos do `pacotes.py` vão direto nos pacotes de um
  `PUB_CACHE` só da web (`pacotes.py remenda`); os overrides vêm do
  `overrides-web.yaml` do app, se houver. O site é servido pelo
  `D:\FLUTTER\BIN\WEBSRV.EXE` (`sdk/websrv.c`) numa janela própria, em
  `http://127.0.0.1:8080/` (`--web-port N`). Ele é um EXE do **Windows**: o
  kernel só tem soquete cliente, e o `listen`/`accept` existe só no
  `WINE.DLL` (a tabela `WINELB` do `net.c`), visível só para programas do
  WINE. O Chrome alcança; o Firefox nativo e o WinHTTP do WINE (que vai
  direto ao kernel) não. O `-d chrome` abre o `D:\RODACHROME.BAT` com o
  endereço no fim do `WINE_ARGS3` (num `D:\TEMP\FLUTCHRM.BAT`).
- C8x_clinica na web (15/12): compila (75 MB) com o `overrides-web.yaml`
  (`firebase_auth` 4.20 e `firebase_auth_web` 5.12, que usa `js_interop`: o
  5.8 do `pubspec.lock` usa o `PromiseJsImpl` que o `firebase_core_web` 2.15+
  tirou; `web` 1.x, pelo `emoji_picker_flutter`). O `WEBSRV` serve (testado
  com `test/wsget.c` pelo `ws2_32`). `flutter run -d chrome` testado às
  22h29, na pasta do projeto: o app abre no Chrome do SODOS em
  `http://127.0.0.1:8080/` ("Boas vindas!", botão Iniciar). Se o Chrome cair
  no `chrome_elf` (rva 0x4450f), até pelo ícone do desktop, o registro do
  WINE perdeu a política `ThirdPartyBlockingEnabled=0`: o
  `wine/tests/chromepol.c` (CHROMEPOL64.EXE, com `SET WINE=1`) grava de novo.
- app_mgr_workspace (15/12, 23h): `flutter run -d sodos` na pasta do projeto
  abre o "Workspace Manager" (246 pacotes, `app.so` de 12 MB). Usa
  `apps/app_mgr_workspace` com os mesmos overrides e o mesmo hook do
  app_clinica (o `package_core` é comum; sem o override de intl o pub get
  falha). A primeira execução terminou o DARTAOT sem gravar o `app.dill` e
  sem mensagem; a mesma compilação depois passou (causa não achada). Um
  `app.dill` que sobra na pasta dá `FileSystemException ... errno = 5` ao
  gravar por cima: o `FLUTC.BAT` agora apaga antes de compilar.
- O WIN abre no máximo 64 Commands (`[visual] janelas do WIN: as 64 estao em
  uso` no `SERIAL.LOG`): o `command` responde "abrindo" e nada abre.
- Testado em 15/12 pelo `command`, no C8x_clinica: `pub get` (243 pacotes) e
  `build` (`app.so` de 18 MB, 407 assets) e `flutter run -d sodos` (abre o
  app pela RX 570).

## App de verdade (pacotes do pub): `prepara-app.sh`

Um app com dependências do pub e pacotes `path:` (como o C8x_clinica) é
preparado na VM e compilado no SODOS (o comando `flutter`, acima, faz isto):

```sh
# na VM: copia o app e as dependencias path:, "pub get", pacotes e remendos
PREP_HOOK=$PWD/flutter/apps/app_clinica/hook.sh bash flutter/scripts/prepara-app.sh \
  /d/DEV/FLUTTERAPP/cloud_health/APP_CLINICA /d/APPS/CLINICA flutter/apps/app_clinica/overrides.yaml
```
```
cd D:\APPS\CLINICA
D:\FLUTTER\FLUTC.BAT package:app_clinica/main.dart APP package_config.json
D:\FLUTTER\BIN\FLUTTER.EXE D:\APPS\CLINICA\APP
```

O projeto original não muda: a cópia fica em `/mnt/linux/sodos-build/apps`.
O `scripts/pacotes.py` (o mesmo do `stage-sdk.sh`) copia cada pacote (o
`lib/`, o `pubspec.yaml` e os assets e fontes que ele declara) para
`SAIDA/pkg`, aponta `flutter` e `sky_engine` para o `D:\FLUTTER`, gera o
registrant dos plugins do app e aplica os remendos:

- os do F6 (`path_provider_linux`, `xdg_directories`);
- **Flutter 3.47**: o `IconData` virou `final class`, e o
  `font_awesome_flutter` 10 o estende (`IconDataSolid`...): os ícones viram
  `IconData(codigo, fontFamily: 'FontAwesomeSolid', fontPackage: ...)`. O
  `TextInputClient` ganhou `onFocusReceived`, que o `appflowy_editor` 2.x não
  tem.

O `OVERRIDES` vira o `pubspec_overrides.yaml` (versões que não resolvem com
o Flutter 3.47). `PREP_HOOK=script` roda um remendo do próprio app na cópia.

### C8x_clinica (15/12)

- Overrides: `intl ^0.20.2` (o `flutter_localizations` pede), `google_fonts
  ^6.2.1` (o 4 usa `FontWeight` como chave de mapa `const`), `html
  0.15.4` (o `flutter_html` 3.0.0 usa o `query_selector.matches`),
  `translator ^1.0.0` e `http ^1.2.0`.
- Hook: o `package_core/.../sign_in_page_with_google.dart` importa
  `dart:html`, que só existe na web. Na cópia ele vira import condicional
  (`import 'html_fora_da_web.dart' if (dart.library.html) 'dart:html'`), com
  um substituto que abre a página pelo `url_launcher`. O mesmo conserto serve
  no repositório do app, para o desktop.
- 243 pacotes, 264 MB na `SAIDA` (89 MB são as imagens do
  `flutter_gallery_assets`). O `FLUTC` compila em 36 s no SODOS (`app.so` de
  18 MB); o `flutter_assets` tem 408 arquivos (32 MB) e 37 famílias de fontes
  (KaTeX, Font Awesome, fluttericon...).
- Roda no WIN pela RX 570: tela inicial (foto, textos), "Acessar o sistema",
  "Boas vindas!" com a ilustração SVG, HTTPS para `criativa.app` e as fontes
  do Google. A API respondeu 404 para `https://criativa.app//tables/data/tblclients/0/50`
  (a barra dupla vem do app). A política (HTML da API pelo `flutter_html`)
  abre e o "Li e Aceito" leva à tela do CPF. Não testado: o CPF, o login e
  as telas depois dele.
- Plugins sem parte para o SODOS: `flutter_local_notifications_linux`
  (FFI na `libc.so.6`, falha ao registrar e segue), câmera, webview,
  `receive_sharing_intent`, `uni_links` (só Android/iOS).

### HTTPS

O F2 compilou o engine com `--no-dart-secure-socket`: o `dart:io` respondia
"Secure Sockets unsupported on this platform" a todo HTTPS (`dio`, `http`,
`google_fonts`). O `build-engine.sh` agora liga o `SecureSocket` (BoringSSL,
`dart_disable_secure_socket = false`). Os certificados raiz: no Linux o Dart
procura `/etc/ssl/certs/...` e depois os compilados dentro, que este engine
não tem. O runner aponta o `SSLCertContext` para o `D:\SODOS\CACERT.PEM`
(`SET FLUTTER_CERTS=arquivo` troca), e o log mostra `certificados: ...`.

## O que o port pediu fora do engine

- libc (`c_compiler/lib`): `malloc_usable_size` (Skia), `erf`/`erfc`/`erff`/
  `erfcf`, `ilogbf`, `llroundf`, `wmemchr`.
- libc++ 18 do port (`firefox/sodos/libcxx64/build.sh`): `charconv.cpp` com o
  `ryu` (`to_chars` de ponto flutuante) e `filesystem/path.cpp`.
- libc++ 18 do port: `exception_sodos.cpp` no lugar do `src/exception.cpp`.
  Sem biblioteca de ABI, o libc++ usava o `exception_pointer_unimplemented.ipp`,
  que chama `abort()` no destrutor de `std::exception_ptr`, e todo
  `std::promise`/`std::future` guarda um. O engine travava no
  `Shell::CreateShellOnPlatformThread`, porque o `abort()` numa thread de
  trabalho não encerrava o processo. Sem exceções no port, o ponteiro é
  sempre nulo, e o `uncaught_exceptions()` devolve 0.
- port do Dart: `close_range` (`dart:io` desta versão); o patch do
  `os_thread_linux.cc` usa casts que servem para o `pthread_t` ponteiro do
  SODOS e o inteiro do Linux (o `gen_snapshot` do host compila o mesmo fonte).
- Skia: `sk_qread` sem `pread` e extensões sem maiúsculas (`skia-0001-sodos.patch`). Sem isso nenhuma fonte carregava e todo texto saía em branco.
- os três `OPENSSL_memory_*` ficam sem definição: o BoringSSL os declara
  fracos.

## Teste só da API (F2)

Sem `app.so` na pasta, o `FLUTMIN` só chama `FlutterEngineInitialize`
(software) e `FlutterEngineShutdown`: os construtores globais (Skia, ICU,
Dart) rodam e as chamadas voltam `kSuccess`.
