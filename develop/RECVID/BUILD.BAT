@echo off
rem Compila o RECVID com o CC do proprio SODOS.
rem Rode dentro da pasta dos fontes:  cd \develop\recvid  e depois  build
rem Headers e LIBC.DLL vem de /d/; sem D: (notebook), de /u/INCLUDE e /u/.
set inc=/d/
set lib=/d/
if not exist /d/STDIO.H set inc=/u/INCLUDE/
if not exist /d/LIBC.DLL set lib=/u/
echo Compilando RECVID.EXE (headers em %inc%, DLLs em %lib%)
cc -I %inc% -L %lib% -o RECVID.EXE main.c controle.c grava.c rectela.c recwebcm.c recaudio.c recvideo.c jpeg.c faixas.c relogio.c
if errorlevel 1 goto erro
echo RECVID.EXE pronto. No WIN, num Command:  recvid /?
goto fim
:erro
echo Falhou a compilacao do RECVID
:fim
