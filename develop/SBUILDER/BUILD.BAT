@echo off
rem Compila o SBUILDER (acompanhamento de compilacao) com o CC do SODOS.
rem Rode dentro desta pasta:  build
cc -I /d//SOURCE//SODOS//src13//c_compiler//include// -L /d// -o SBUILDER.EXE SBUILDER.C TELA.C
if errorlevel 1 goto erro
echo SBUILDER.EXE pronto. Rode:  SBUILDER
goto fim
:erro
echo Falhou a compilacao do SBUILDER
:fim
