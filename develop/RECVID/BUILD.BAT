@echo off
rem Compila o RECVID com o CC do proprio SODOS.
rem Rode dentro da pasta dos fontes:  cd \develop\recvid  e depois  build
rem Headers e LIBC.DLL vem de D:\; sem D: (notebook), de U:\INCLUDE e U:\.
rem (a checagem precisa do caminho DOS: "if not exist /d/STDIO.H" nunca acha
rem e caia sempre no U:, que no desktop nao existe)
set inc=D:\
set lib=D:\
if not exist D:\STDIO.H set inc=U:\INCLUDE\
if not exist D:\LIBC.DLL set lib=U:\
echo Compilando RECVID.EXE (headers em %inc%, DLLs em %lib%)
cc -I %inc% -L %lib% -o RECVID.EXE main.c controle.c grava.c rectela.c recwebcm.c recaudio.c recvideo.c jpeg.c faixas.c relogio.c
if errorlevel 1 goto erro
echo RECVID.EXE pronto. No WIN, num Command:  recvid /?
goto fim
:erro
echo Falhou a compilacao do RECVID
:fim
