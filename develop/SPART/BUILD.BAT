@echo off
rem Compila o SPART com o CC do proprio SODOS.
rem Rode dentro da pasta dos fontes:  cd \develop\spart  e depois  build
rem Headers e LIBC.DLL vem de D:\; sem D: (notebook), de U:\INCLUDE e U:\.
set inc=D:\
set lib=D:\
if not exist D:\STDIO.H set inc=U:\INCLUDE\
if not exist D:\LIBC.DLL set lib=U:\
echo Compilando SPART.EXE (headers em %inc%, DLLs em %lib%)
cc -I %inc% -L %lib% -o SPART.EXE spart.c tela.c disco.c grava.c partes.c monta.c
if errorlevel 1 goto erro
echo SPART.EXE pronto. Rode:  spart
goto fim
:erro
echo Falhou a compilacao do SPART
:fim
