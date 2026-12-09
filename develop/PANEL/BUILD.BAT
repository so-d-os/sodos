@echo off
rem Compila o PANEL do SODOS com o CC do proprio sistema.
rem Pode ser chamado de qualquer pasta (pelo prompt ou pela API 8797):
rem   D:\SOURCE\SODOS\DEVELOP\PANEL\BUILD.BAT
rem Headers e DLLs vem de D:\; sem D: (notebook), de U:\INCLUDE e U:\.
rem O AI_CLIENT.C (fonte unica do src13) e' copiado antes de compilar.
set inc=D:\
set lib=D:\
if not exist D:\STDIO.H set inc=U:\INCLUDE\
if not exist D:\LIBC.DLL set lib=U:\

if exist panel.c goto temcwd
if exist D:\SOURCE\SODOS\DEVELOP\PANEL\PANEL.C cd D:\SOURCE\SODOS\DEVELOP\PANEL
if exist panel.c goto temcwd
if exist D:\DEVELOP\PANEL\PANEL.C cd D:\DEVELOP\PANEL
:temcwd
if not exist panel.c goto semfonte

if not exist ..\..\src13\c_compiler\agent\ai_client.c goto temcli
echo Copiando o AI_CLIENT.C do src13...
copy ..\..\src13\c_compiler\agent\ai_client.c AI_CLIENT.C
:temcli
if not exist AI_CLIENT.C goto semcli
echo Compilando PANEL.EXE (headers em %inc%, DLLs em %lib%)
cc -I %inc% -L %lib% -o PANEL.EXE panel.c %lib%GUI.DLL %lib%IMG.DLL
if errorlevel 1 goto erro
echo PANEL.EXE pronto.
echo Para testar:  %CD%\PANEL.EXE  (aberto no WIN)
goto fim
:semfonte
echo Nao achei o PANEL.C (rode de dentro da pasta dos fontes).
goto fim
:semcli
echo Falta o AI_CLIENT.C nesta pasta.
echo Copie src13\c_compiler\agent\ai_client.c para ca como AI_CLIENT.C
goto fim
:erro
echo Falhou a compilacao do PANEL
:fim
