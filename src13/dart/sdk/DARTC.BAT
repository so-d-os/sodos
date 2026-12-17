@ECHO OFF
REM DARTC.BAT - compila um programa Dart dentro do SODOS (o "dart compile
REM aot-snapshot"): fontes -> .dill (gen_kernel no DARTAOT) -> snapshot AOT
REM (GENSNAP). Fica em D:\DART, montado pelo dart/scripts/stage-sdk.sh.
REM
REM   DARTC prog.dart prog.aot
REM   D:\DART\DARTAOT.EXE prog.aot [argumentos]
REM
REM Caminhos relativos a pasta atual ou no estilo /d/X/Y: o Dart pensa que esta
REM no Linux e nao entende D:\X. Com pacotes, um terceiro argumento passa o
REM --packages (ex.: .dart_tool/package_config.json).
IF x%2==x GOTO USO
SET DARTPK=
IF NOT x%3==x SET DARTPK=--packages=%3
D:\DART\DARTAOT.EXE /d/DART/snapshots/gen_kernel_aot.dart.snapshot --platform=/d/DART/lib/_internal/vm_platform_product.dill -Ddart.vm.product=true --aot %DARTPK% --output=%2.dill %1
IF ERRORLEVEL 1 GOTO ERRO
D:\DART\GENSNAP.EXE --snapshot-kind=app-aot-elf --elf=%2 %2.dill
IF ERRORLEVEL 1 GOTO ERRO
DEL %2.dill
ECHO DARTC: %2 pronto. Rode com D:\DART\DARTAOT.EXE %2
EXIT 0
:ERRO
ECHO DARTC: falhou
EXIT 1
:USO
ECHO uso: DARTC prog.dart prog.aot [package_config.json]
EXIT 1
