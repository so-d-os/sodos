@echo off
rem Compila o GUARDIAN.EXE com o CC do proprio SODOS.
rem Rode dentro da pasta dos fontes:  cd \develop\guardian  e depois  build
rem Headers e LIBC.DLL vem de D:\; sem D: (notebook), de U:\INCLUDE e U:\.
set inc=D:\
set lib=D:\
if not exist D:\STDIO.H set inc=U:\INCLUDE\
if not exist D:\LIBC.DLL set lib=U:\
echo Compilando GUARDIAN.EXE (headers em %inc%, DLLs em %lib%)
cc -I %inc% -L %lib% -o GUARDIAN.EXE guardian.c
if errorlevel 1 goto erro
echo GUARDIAN.EXE pronto. Copie para D:\ (o AUTOEXEC.BAT abre D:\GUARDIAN.EXE).
goto fim
:erro
echo Falhou a compilacao do GUARDIAN
:fim
