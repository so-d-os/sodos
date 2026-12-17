@ECHO OFF
REM WEBSRV.BAT - o servidor do "flutter run -d chrome" (sdk/websrv.c): um EXE
REM do Windows, pelo WINE.DLL, porque o listen/accept so existe no WINE.
REM   WEBSRV.BAT D:\PASTA [PORTA]
REM O servidor so volta se nao abriu a porta (ja ha um nela, de um run
REM anterior, servindo a mesma pasta): ai a janela fecha sozinha, para nao
REM acumular janelas (o WIN tem 64).
SET WINE=1
D:\FLUTTER\BIN\WEBSRV.EXE %1 %2
EXIT
