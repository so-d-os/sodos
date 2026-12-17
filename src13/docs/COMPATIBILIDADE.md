# Compatibilidade de programas

Programas de terceiros que já foram testados no SODOS: como chegam ao sistema e até onde funcionam. Os programas escritos para o SODOS (NOTEPAD, EXPLORER, TOP, GIT.EXE, CURL...) não entram aqui.

Atualizado em 09/12/2026 (build 377 em diante).

## Legenda

| Coluna | O que diz |
|---|---|
| **Port** | O código-fonte foi compilado para o SODOS (EXE SOX, com a libc ou o `SODOS.DLL` do port). |
| **Wine** | O EXE original do Windows roda pelo `WINE.DLL` (`SET WINE=1`; 32 bits pelo WINE32). |
| **Nativo** | Roda como programa do SODOS, sem o WINE. Um port que já roda é nativo. |
| **Compat.** | Quanto do programa funciona: abre, faz as funções principais, não cai. |
| **Uso** | Quanto dá para usar no dia a dia: velocidade, estabilidade, telas completas. |
| **Último teste** | Data do último teste registrado (docs, commits ou notas de sessão). Sem registro, vale a data da última mudança no programa ou na doc dele. |

| Marca | Significado |
|---|---|
| ✅ | funciona |
| 🟡 | em andamento ou parcial |
| ❌ | ainda não roda |
| — | não se aplica |

Os percentuais são estimativas, não medições automáticas:

| Faixa | Compatibilidade | Usabilidade |
|---|---|---|
| 0–20% | não abre ou cai logo no começo | não dá para usar |
| 21–50% | abre, parte das funções responde | só para teste |
| 51–80% | funções principais funcionam, com falhas conhecidas | usável com cuidado |
| 81–100% | funciona como no Windows/Linux | uso diário |

## Tabela

| Programa | Versão | Port | Wine | Nativo | Compat. | Uso | Último teste |
|---|---|:-:|:-:|:-:|:-:|:-:|---|
| [Claude Desktop / Claude Code](#claude-desktop--claude-code) | 5.11492.5.0 | — | ✅ | — | 90% | 85% | 09/12/2026 |
| [Firefox](#firefox) | 161 | ✅ | — | ✅ | 80% | 65% | 07/12/2026 |
| [C8x_clinica (Flutter)](#c8x_clinica-flutter) | app da C8X | — | ✅ | — | 75% | 60% | 08/12/2026 |
| [Google Chrome](#google-chrome) | 158.0.8127.89 | — | ✅ | — | 70% | 50% | 30/11/2026 |
| [Firebird (fbserver)](#firebird-e-flamerobin) | 2.5 | — | ✅ | — | 70% | 60% | 08/12/2026 |
| [FlameRobin](#firebird-e-flamerobin) | portátil (cliente FB 5) | — | ✅ | — | 70% | 50% | 04/12/2026 |
| [7-Zip](#7-zip) | 26.06 x64 | — | ✅ | — | 60% | 60% | 18/11/2026 |
| [WinRAR](#winrar) | 7.23 | — | 🟡 | — | 60% | 40% | 18/11/2026 |
| [QEMU](#qemu) | 9.2 (`qemu-system-i386`) | ✅ | — | ✅ | 60% | 40% | 16/11/2026 |
| [MPLAY (FFmpeg)](#mplay-ffmpeg) | FFmpeg | ✅ | — | ✅ | 70% | 60% | 02/12/2026 |
| [pdpmake (`MAKE.EXE`)](#pdpmake) | pdpmake | ✅ | — | ✅ | 85% | 80% | 27/11/2026 |
| [Dart / Flutter web](#dart--flutter-web) | Dart 3.13.2 / Flutter 3.47.2 | 🟡 | — | 🟡 | 60% | 30% | 17/11/2026 |
| [Mesa (radeonsi)](#mesa-radeonsi) | GLES 3.2 | 🟡 | — | 🟡 | 40% | 10% | 07/12/2026 |
| [Lucrativo COMERCIAL (Delphi, 32 bits)](#lucrativo-comercial) | — | — | 🟡 | — | 50% | 20% | 01/12/2026 |
| [IBOConsole (Delphi 6, 32 bits)](#iboconsole) | — | — | 🟡 | — | 40% | 20% | 04/12/2026 |
| [WhatsApp Desktop](#whatsapp-desktop) | 2.2647.101.0 | — | 🟡 | — | 20% | 0% | 09/12/2026 |
| [Notepad++](#notepad) | fonte em `develop/npp` | 🟡 | — | ❌ | 5% | 0% | 07/12/2026 |

## Notas por programa

### Claude Desktop / Claude Code

Instalado pelo `Claude Setup.exe` (bootstrapper em Go 1.25) em `D:\WINE\APPS\Claude_5.11492.5.0_x64__pzs8sxrjxfjjc`; abre com `RODACLAUDE.BAT`. Chromium desenhado por software, Ctrl+V, conversa e o Claude Code (com Bash pelo `WSL.EXE`/`BASH.EXE`) funcionam. Este arquivo foi escrito por ele, rodando no SODOS. Falta: aceleração 3D. Detalhes em [`wine/docs/02-claude-setup.md`](../wine/docs/02-claude-setup.md) e [`wine/docs/05-plano-claude-desktop.md`](../wine/docs/05-plano-claude-desktop.md).

### Firefox

Port nativo em `src13/firefox/` (`FIREFOX.EXE`). Google, captcha, Vimeo e YouTube logado tocam; WebGL e áudio pelo cubeb. Sem login, o YouTube corta em ~1 min (anti-robô do site, não do SODOS). Perde ~16% dos quadros em vídeo (SWGL escalando YUV). Veja [`firefox/docs/`](../firefox/docs/).

### C8x_clinica (Flutter)

App Flutter para Windows (`C8x_clinica.exe` extrai e abre o `app_clinica.exe`). Abre, desenha e fala HTTPS com a API da C8X. O Impeller precisa estar desligado no runner (por enquanto vale um patch no `flutter_windows.dll`). Cai no `audioplayers_windows_plugin` ao fechar.

### Google Chrome

Baixado e instalado pelo `INSTCHRM.EXE`, aberto por `D:\RODACHROME.BAT`, sem GPU (desenho por software) e com o perfil salvo entre boots. O `setup.exe` do Google e a atualização automática não rodam. Veja [`wine/docs/06-chrome.md`](../wine/docs/06-chrome.md).

### Firebird e FlameRobin

`fbserver` 2.5 roda pelo WINE com espaço de endereços próprio (EXE de base fixa). O FlameRobin conecta e mostra a árvore da base; precisa de `AuthClient = Legacy_Auth` e `WireCrypt = Disabled` no `firebird.conf` do cliente. A caixa de senha (diálogo modal) não aparece e os ícones SVG viram caixas cinza.

### 7-Zip

Instalador só em modo silencioso (`/S`). O `7z.exe` comprime e extrai (SHA-256 igual ao do host). As interfaces gráficas `7zFM.exe` e `7zG.exe` não rodam (faltam diálogos). Veja [`wine/docs/03-7zip.md`](../wine/docs/03-7zip.md).

### WinRAR

Instalador gráfico, `Rar.exe` e a janela do `WinRAR.exe` com a lista de arquivos funcionam. Faltam a barra de menus, a toolbar e a barra de endereço. Veja [`wine/docs/04-winrar.md`](../wine/docs/04-winrar.md).

### QEMU

Port nativo com zlib e glib 2.76. Boota FreeDOS 1.3 (texto no console) e Tiny Core Linux com X numa janela do WIN. Só emulação (TCG), sem aceleração.

### MPLAY (FFmpeg)

Player da pasta `VLC/` da raiz, sobre FFmpeg: MP4, MKV, AVI, WebM, MOV, TS, FLV, OGG, MP3, FLAC e WAV, com som e saltos. Veja [`VLC/README.md`](../../VLC/README.md).

### pdpmake

`MAKE.EXE`, port do pdpmake (domínio público). As receitas rodam no prompt do SODOS. Veja [`develop/README.md`](../../develop/README.md).

### Dart / Flutter web

`DARTAOT.EXE` roda `hello.dart` AOT com isolates. Desde 15/12/2026 o Dart compila dentro do SODOS: `D:\DART\DARTC.BAT prog.dart prog.aot` (`gen_kernel` + `GENSNAP.EXE`, ~3 s para o `hello.dart`). `dart2js` e a compilação de um app Flutter web padrão geram o mesmo `main.dart.js` que o host, byte a byte. Falta montar o `build/web` e abrir no Firefox do SODOS, `dart run`/JIT e `flutter_tools`. Veja [`dart/README.md`](../dart/README.md).

Flutter nativo (3.47.2, engine como embedder, Skia em GLES 3 pelo radeonsi ou na CPU): desde 15/12/2026 um app compila dentro do SODOS com `D:\FLUTTER\FLUTC.BAT main.dart PASTA` (~5 s) e roda numa janela do WIN com `D:\FLUTTER\BIN\FLUTTER.EXE PASTA`: Material com mouse (cliques, roda, realce), teclado, campos de texto, área de transferência, redimensionar e as fontes de `D:\SODOS\FONTS`. Desenha pela RX 570 quando o WIN está com a placa (WINGFX; 33 quadros/s numa animação pesada em tela cheia, contra 7 por software) e por software sem ela. Plugins (F6): `path_provider`, `shared_preferences`, `url_launcher` (Firefox e duplo clique) e `file_selector` (diálogos do Explorer). O `FLUTC` monta o `flutter_assets`: ícones do Material e assets e fontes do `pubspec.yaml` e dos pacotes (com variantes 2.0x). Apps com pacotes do pub vêm pelo `prepara-app.sh` (VM); o C8x_clinica compila no SODOS (36 s) e abre nativo com HTTPS (15/12). Veja [`flutter/README.md`](../flutter/README.md).

### Mesa (radeonsi)

Driver GLES 3.2 do Mesa rodando na Radeon RX 570 (etapas G1 a G3). A etapa G4 (WebRender do Firefox pela placa) ainda não rodou. Veja [`GPU.md`](GPU.md).

### Lucrativo COMERCIAL

App Delphi de 32 bits pelo WINE32. Abre o banco, mostra o login e entra como ROOT. Ao criar `DADOS\ROOT_EMAIL.GDB` o banco saía com cabeçalho zerado; a correção ainda não foi testada. Veja [`wine/docs/07-32bits.md`](../wine/docs/07-32bits.md).

### IBOConsole

Delphi 6 com EurekaLog. O "Runtime error 217" (hook do EurekaLog no `ResumeThread`) foi corrigido no `VirtualQuery` do WINE32. Outros hooks ainda podem falhar pelo mesmo motivo (stubs de APIs ausentes respondem MEM_FREE).

### WhatsApp Desktop

Pacote MSIX da Microsoft Store (.NET + Windows App SDK/WinUI 3). Já chegou ao `Microsoft.UI.Xaml.Application.Start`, mas ainda não mostra janela: para no AppLifecycle (memória compartilhada) e depois vai precisar de D3D11/DirectComposition.

### Notepad++

Começo do port: a libc++ e os testes de base em `develop/nppdeps/sodos`. O editor ainda não compila para o SODOS.

## Como atualizar esta tabela

Ao testar um programa, mude a linha dele (ou crie uma) e a data em **Último teste**, no formato `dd/mm/aaaa`. Se a nota mudar, diga na seção do programa o que passou a funcionar ou o que quebrou. Se o teste foi num kernel específico, cite o build (`build 377+2`).
