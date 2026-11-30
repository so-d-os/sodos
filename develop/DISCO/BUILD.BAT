@echo off
rem Compila os utilitarios de disco com o CC do proprio SODOS.
rem Rode dentro da pasta dos fontes:  cd \develop\disco  e depois  build
rem Headers e LIBC.DLL vem de D:\; sem D: (notebook), de U:\INCLUDE e U:\.
set inc=D:\
set lib=D:\
if not exist D:\STDIO.H set inc=U:\INCLUDE\
if not exist D:\LIBC.DLL set lib=U:\
echo Compilando PCILS.EXE e GPTLS.EXE (headers em %inc%, DLLs em %lib%)
cc -I %inc% -L %lib% -o PCILS.EXE pcils.c
if errorlevel 1 goto erro
cc -I %inc% -L %lib% -o GPTLS.EXE gptls.c
if errorlevel 1 goto erro
echo PCILS.EXE e GPTLS.EXE prontos.
goto fim
:erro
echo Falhou a compilacao dos utilitarios de disco
:fim
