@echo off
rem HBMK nome : compila nome.prg (Harbour) e gera nome.EXE na pasta atual
D:\SOURCE\SODOS\develop\clipper\bin\HARBOUR.EXE %1.prg -n -q0 -iD:\SOURCE\SODOS\develop\clipper\core\include
cc -std=c99 -w -DHB_OS_SODOS -DHB_OS_UNIX -DHB_USE_SHARELOCKS_OFF -I D:\ -I D:\SOURCE\SODOS\develop\clipper\core\include -L D:\ -o %1.EXE %1.c D:\SOURCE\SODOS\develop\clipper\lib\HARBOUR.LIB D:\POSIX.DLL
