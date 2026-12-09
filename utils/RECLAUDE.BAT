@ECHO OFF
REM RECLAUDE.BAT - fecha todos os EXEs do Windows (o Claude e o Claude Code
REM inclusive), solta o WINE.DLL e a memoria compartilhada, reabre o Claude e
REM liga o controle remoto da sessao pelo roteiro D:\SODOS\RECLAUDE.JSON.
REM Rode num Command do WIN (programa do SODOS: sobrevive ao KILL WINE):
REM   command D:\RECLAUDE.BAT
REM Log: D:\LOG\AUTOCLIQ.LOG; prints em D:\TEMP\printscreen-*.png
ECHO RECLAUDE: KILL WINE
KILL WINE
ECHO RECLAUDE: roteiro do Claude
D:\SODOS\AUTOCLIQ.EXE D:\SODOS\RECLAUDE.JSON
