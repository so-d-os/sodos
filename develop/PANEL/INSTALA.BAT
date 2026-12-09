@echo off
rem Instala o PANEL no disco, em D:\DEVELOP\PANEL (ao lado de MAKE e CURL),
rem e ja compila o PANEL.EXE na pasta instalada.
rem Rode de dentro do SODOS:
rem   D:\SOURCE\SODOS\DEVELOP\PANEL\INSTALA.BAT
rem ou, pela API 8797:
rem   curl "http://192.168.15.16:8797/exec?cmd=D:\SOURCE\SODOS\DEVELOP\PANEL\INSTALA.BAT"
set src=D:\SOURCE\SODOS\DEVELOP\PANEL
set dst=D:\DEVELOP\PANEL
set canon=D:\SOURCE\SODOS\src13\c_compiler\agent\ai_client.c
if not exist %src%\PANEL.C goto falta
if exist %dst% goto temdst
echo Criando %dst%
mkdir %dst%
:temdst
echo Instalando o PANEL em %dst%
copy %src%\PANEL.C   %dst%\PANEL.C
copy %src%\BUILD.BAT %dst%\BUILD.BAT
copy %src%\MAKEFILE  %dst%\MAKEFILE
copy %src%\LEIA.TXT  %dst%\LEIA.TXT
if exist %canon% goto copiacli
if exist %src%\ai_client.c copy %src%\ai_client.c %dst%\AI_CLIENT.C
goto temcli
:copiacli
copy %canon% %dst%\AI_CLIENT.C
:temcli
if exist %src%\PANEL.EXE copy %src%\PANEL.EXE %dst%\PANEL.EXE

cd %dst%
echo Compilando PANEL.EXE em %dst%
cc -I D:\ -L D:\ -o PANEL.EXE PANEL.C D:\GUI.DLL D:\IMG.DLL
if errorlevel 1 goto erro
echo PANEL.EXE pronto em %dst%
echo Para abrir no WIN:  %dst%\PANEL.EXE
goto fim
:falta
echo Nao achei %src%\PANEL.C
goto fim
:erro
echo Falhou a compilacao do PANEL
:fim
