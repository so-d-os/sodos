@ECHO OFF
REM WINGFX.BAT: abre o WIN com o AMDGFX.DLL e o motor grafico da RX 570 ligado
REM (etapa F, src13/docs/GPU.md). Pode reiniciar o PC sozinho: depois do boot,
REM WINBASICO volta ao driver antigo. O log de cada passo fica em D:\LOG\GPU.LOG.
REM Para parar num passo, troque o 9 por 1..8 (9 = tudo, com a VM da etapa G1;
REM 8 = so o GFX, sem a VM).
IF EXIST D:\LOG\GPU.LOG COPY D:\LOG\GPU.LOG D:\LOG\GPUANT.LOG
COPY D:\SODOS.GFX D:\SODOS.CFG
ECHO 9 > D:\SODOS\FW\GFXTESTE
WIN
