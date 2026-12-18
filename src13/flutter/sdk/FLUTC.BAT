@ECHO OFF
REM FLUTC.BAT - compila um app Flutter dentro do SODOS, sem o flutter_tools:
REM main.dart -> app.dill (frontend_server no D:\DART\DARTAOT.EXE) -> app.so
REM (GENSNAP.EXE do engine, AOT ELF). Fica em D:\FLUTTER, montado pelo
REM flutter/scripts/stage-sdk.sh.
REM
REM   FLUTC main.dart PASTA [package_config.json [-DK=V ...]]   (ate 6 -D)
REM   D:\FLUTTER\BIN\FLUTTER.EXE PASTA      (abre o app numa janela)
REM
REM Caminhos relativos a pasta atual ou no estilo /d/X/Y: o Dart pensa que esta
REM no Linux e nao entende D:\X. O app usa os pacotes do SDK (flutter, as
REM dependencias dele e os plugins) pelo D:\FLUTTER\package_config.json; um
REM terceiro argumento troca o package_config.
REM
REM Plugins (F6): com o package_config do SDK, o app leva o registrant dos
REM plugins do SDK (package:sodos_plugins/registrant.dart: path_provider,
REM shared_preferences, url_launcher, file_selector), que o engine chama antes
REM do main(). Com outro package_config, vale o registrant da pasta atual
REM (pkg\sodos_plugins, do flutter/scripts/prepara-app.sh), se houver.
REM
REM App com pacotes do pub (prepara-app.sh na VM monta a pasta):
REM   cd D:\APPS\CLINICA
REM   FLUTC package:app_clinica/main.dart APP package_config.json
REM
REM Assets: o FLUTASSETS monta PASTA\flutter_assets com os icones do Material
REM e os assets e fontes do pubspec.yaml da pasta atual (sem pubspec, so os
REM icones). Precisa do D:\DART (F1) para compilar o FLUTASSETS.AOT.
IF x%2==x GOTO USO
MD %2
MD %2\flutter_assets
REM um app.dill que sobrou de outra compilacao: o frontend_server nao
REM consegue abri-lo para gravar por cima (FileSystemException, errno 5)
IF EXIST %2\app.dill DEL %2\app.dill
IF NOT x%3==x GOTO PROPRIO
D:\DART\DARTAOT.EXE /d/FLUTTER/BIN/snapshots/frontend_server_aot.dart.snapshot --sdk-root /d/FLUTTER/lib/flutter_patched_sdk/ --target=flutter --no-print-incremental-dependencies -Ddart.vm.profile=false -Ddart.vm.product=true --aot --tfa --target-os linux --packages /d/FLUTTER/package_config.json --source package:sodos_plugins/registrant.dart --source package:flutter/src/dart_plugin_registrant.dart -Dflutter.dart_plugin_registrant=package:sodos_plugins/registrant.dart %4 %5 %6 %7 %8 %9 --output-dill %2/app.dill %1
IF ERRORLEVEL 1 GOTO ERRO
GOTO SNAP
:PROPRIO
IF EXIST pkg\sodos_plugins\lib\registrant.dart GOTO PROPRIOREG
D:\DART\DARTAOT.EXE /d/FLUTTER/BIN/snapshots/frontend_server_aot.dart.snapshot --sdk-root /d/FLUTTER/lib/flutter_patched_sdk/ --target=flutter --no-print-incremental-dependencies -Ddart.vm.profile=false -Ddart.vm.product=true --aot --tfa --target-os linux --packages %3 %4 %5 %6 %7 %8 %9 --output-dill %2/app.dill %1
IF ERRORLEVEL 1 GOTO ERRO
GOTO SNAP
:PROPRIOREG
D:\DART\DARTAOT.EXE /d/FLUTTER/BIN/snapshots/frontend_server_aot.dart.snapshot --sdk-root /d/FLUTTER/lib/flutter_patched_sdk/ --target=flutter --no-print-incremental-dependencies -Ddart.vm.profile=false -Ddart.vm.product=true --aot --tfa --target-os linux --packages %3 --source package:sodos_plugins/registrant.dart --source package:flutter/src/dart_plugin_registrant.dart -Dflutter.dart_plugin_registrant=package:sodos_plugins/registrant.dart %4 %5 %6 %7 %8 %9 --output-dill %2/app.dill %1
IF ERRORLEVEL 1 GOTO ERRO
:SNAP
REM o DARTAOT pode sair com 0 sem gravar o app.dill quando falta memoria
REM (ele precisa de uns 2 GB); sem este teste so o GENSNAP reclamava
IF NOT EXIST %2\app.dill GOTO SEMDILL
D:\FLUTTER\BIN\GENSNAP.EXE --deterministic --snapshot_kind=app-aot-elf --elf=%2/app.so --strip %2/app.dill
IF ERRORLEVEL 1 GOTO ERRO
DEL %2\app.dill
REM flutter_assets: icones do Material e os assets/fontes do pubspec.yaml da
REM pasta atual (flutassets.dart, compilado aqui na primeira vez)
IF EXIST D:\FLUTTER\BIN\FLUTASSETS.AOT GOTO ASSETS
ECHO FLUTC: compilando o FLUTASSETS (so na primeira vez)
D:\DART\DARTAOT.EXE /d/DART/snapshots/gen_kernel_aot.dart.snapshot --platform=/d/DART/lib/_internal/vm_platform_product.dill -Ddart.vm.product=true --aot --packages=/d/FLUTTER/package_config.json --output=/d/FLUTTER/BIN/FLUTASSETS.dill /d/FLUTTER/BIN/flutassets.dart
IF ERRORLEVEL 1 GOTO ERRO
D:\DART\GENSNAP.EXE --snapshot-kind=app-aot-elf --elf=/d/FLUTTER/BIN/FLUTASSETS.AOT /d/FLUTTER/BIN/FLUTASSETS.dill
IF ERRORLEVEL 1 GOTO ERRO
DEL D:\FLUTTER\BIN\FLUTASSETS.dill
:ASSETS
D:\DART\DARTAOT.EXE /d/FLUTTER/BIN/FLUTASSETS.AOT %2
IF ERRORLEVEL 1 GOTO ERRO
ECHO FLUTC: %2\app.so pronto. Rode com: D:\FLUTTER\BIN\FLUTTER.EXE %2
EXIT 0
:SEMDILL
ECHO FLUTC: o DARTAOT nao gravou %2\app.dill e nao mostrou erro: falta de
ECHO memoria? (o TOP mostra a livre; uma VM do QEMU aberta tira a memoria alta)
:ERRO
ECHO FLUTC: falhou
EXIT 1
:USO
ECHO uso: FLUTC main.dart PASTA [package_config.json]
EXIT 1
