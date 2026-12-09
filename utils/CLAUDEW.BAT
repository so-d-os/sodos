SET WINE=1
SET WINE_ARGS_EXE=app\claude.exe
SET WINE_ARGS=--no-sandbox --in-process-gpu --disable-gpu --disable-software-rasterizer --disable-gpu-compositing --use-gl=disabled --disable-3d-apis --disable-webgl --disable-webgpu
SET WINE_ARGS2=--disable-accelerated-2d-canvas --disable-gpu-rasterization --ipc-connection-timeout=300
SET WINE_ARGS3=
REM Claude Code (aba Code): o bash dele e o WSL.EXE copiado como bash.exe
SET WSL=1
REM O Claude Code 2.1.3xx so aceita como shell um caminho com "bash" em
REM minusculas, vindo do CLAUDE_CODE_SHELL (sem ele, todo comando dava
REM "No suitable shell found"). O PowerShell nao existe no SODOS: desligado.
SET CLAUDE_CODE_GIT_BASH_PATH=D:\WINE\BIN\bash.exe
SET CLAUDE_CODE_SHELL=D:\WINE\BIN\bash.exe
SET CLAUDE_CODE_USE_POWERSHELL_TOOL=0
SET WINEENV=CLAUDE_CODE_GIT_BASH_PATH;CLAUDE_CODE_SHELL;CLAUDE_CODE_USE_POWERSHELL_TOOL
WIN D:\WINE\APPS\Claude_5.11492.5.0_x64__pzs8sxrjxfjjc\app\Claude.exe
