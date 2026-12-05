@echo off
rem Compila o CHKDISK com o CC do proprio SODOS.
rem Rode dentro da pasta dos fontes:  cd \develop\chkdisk  e depois  build
rem Headers e LIBC.DLL vem de D:\; sem D: (notebook), de U:\INCLUDE e U:\.
set inc=D:\
set lib=D:\
if not exist D:\STDIO.H set inc=U:\INCLUDE\
if not exist D:\LIBC.DLL set lib=U:\
echo Compilando CHKDISK.EXE (headers em %inc%, DLLs em %lib%)
cc -I %inc% -L %lib% -o CHKDISK.EXE chkdisk.c fonte.c verifica.c
if errorlevel 1 goto erro
echo CHKDISK.EXE pronto. Rode:  chkdisk /?
goto fim
:erro
echo Falhou a compilacao do CHKDISK
:fim
