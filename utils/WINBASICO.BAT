@ECHO OFF
REM WINBASICO.BAT: abre o WIN com o driver de sempre da RX 570 (AMDDUAL.DLL:
REM SMU, SDMA, cursor e 2 telas), sem o motor grafico da etapa F.
REM O GPU.LOG da sessao anterior (inclusive de um WINGFX que travou) fica em
REM GPUANT.LOG: o WIN que abre agora grava um GPU.LOG novo por cima.
IF EXIST D:\LOG\GPU.LOG COPY D:\LOG\GPU.LOG D:\LOG\GPUANT.LOG
COPY D:\SODOS.DUA D:\SODOS.CFG
IF EXIST D:\SODOS\FW\GFXTESTE DEL D:\SODOS\FW\GFXTESTE
WIN
