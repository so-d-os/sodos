@ECHO OFF
REM RODACHROME.BAT - abre o Google Chrome pelo WINE.DLL (SET WINE=1).
REM Gravado pelo INSTCHRM.EXE com a versao instalada (instalar de novo
REM regrava). Se a pasta falta, o INSTCHRM baixa do Google e instala.
IF NOT EXIST D:\APPS\CHROME\158.0.8127.89\chrome.exe GOTO INSTALA
SET WINE=1
SET HIMEM=80
REM 4 CPUs para o Chromium (WINE.DLL, wcpu_count): com as 8 ele cria mais
REM threads, e cada uma gasta a arena abaixo de 4 GB
SET WINECPUS=4
REM Perfil no ramdisk Z: (rapido, sem gravar no D:); o login e o perfil
REM sao salvos em D:\CHROME.SAV e voltam no proximo boot (profsave.c)
SET WINEUDSAVE=D:\CHROME.SAV
REM Opcoes do Chromium so no chrome.exe de cima (os filhos recebem dele)
SET WINE_ARGS_EXE=chrome.exe
SET WINE_ARGS=--no-sandbox --user-data-dir=Z:\CHROMEUD --no-first-run --no-default-browser-check --disable-gpu --disable-software-rasterizer --use-gl=disabled
SET WINE_ARGS2=--disable-3d-apis --disable-webgl --disable-webgpu --disable-accelerated-2d-canvas --disable-gpu-rasterization --ipc-connection-timeout=300
SET WINE_ARGS3=
WIN D:\APPS\CHROME\158.0.8127.89\chrome.exe
GOTO FIM
:INSTALA
D:\INSTCHRM.EXE
IF ERRORLEVEL 1 GOTO FIM
REM o INSTCHRM regravou este BAT com a versao nova
CALL D:\RODACHROME.BAT
:FIM
