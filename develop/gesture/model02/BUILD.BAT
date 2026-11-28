@echo off
rem Compila o MODEL02 (gestos + IA) e o LLMRUN com o CC do SODOS.
rem Rode dentro desta pasta:  cd \source\sodos\develop\gesture\model02  e depois  build
rem Usa os fontes do analisador da pasta de cima (..\*.C, sem o GESTURE.C).
set inc=D:\
set lib=D:\
if not exist D:\STDIO.H set inc=U:\INCLUDE\
if not exist D:\LIBC.DLL set lib=U:\
set g=..\
set big=%lib%IMGBIG.DLL
if not exist %big% set big=D:\SODOS\IMGBIG.DLL
echo Compilando LLMRUN.EXE
cc -I %inc% -L %lib% -o LLMRUN.EXE llmrun.c
if errorlevel 1 goto erro
echo Compilando MODEL02.EXE
cc -I %inc% -I %g% -L %lib% -o MODEL02.EXE model02.c %g%analyze.c %g%capture.c %g%image.c %g%skin.c %g%blobs.c %g%face.c %g%eyes.c %g%head.c %g%hands.c %g%track.c %g%events.c %g%draw.c %g%haar.c %lib%GUI.DLL %big%
if errorlevel 1 goto erro
echo Pronto. Rode pelo WIN:  command MODEL02.EXE   (modelo em D:\MODELS\QWEN05Q8.GGU)
goto fim
:erro
echo Falhou a compilacao
:fim
