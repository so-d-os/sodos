REM Recarrega a VM do WSL com o D:\WSL.EXE atual, sem trocar o EXE.
REM Opcoes iguais as do AUTOEXEC.BAT (mude nos dois).
SET WSLOPT=-b 1:4 -m 8192 -w 4096
WSL restart