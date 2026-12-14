@ECHO OFF
REM RODACLAUDE.BAT - abre o Claude Desktop instalado (WINE.DLL, SET WINE=1)
REM Mesmos SET da bancada (wine/scripts/claude-run.sh). O CLAUDEW.BAT continua
REM como alternativa (com --in-process-gpu e o AppData no D:).
SET WINE=1
SET HIMEM=80
REM AppData do Claude no ramdisk Z: (cache sem gravar no D:); o login e o
REM perfil sao salvos em D:\WINEAPP.SAV e voltam no proximo boot
SET WINEAPPDATA=Z:\WINEAPP
SET WINEAPPSAVE=D:\WINEAPP.SAV
REM Login abre o navegador: LINKEXT.CFG (HTTP,HTTPS=...) ou WINEBROWSER
SET LINKEXT=1
SET WINEBROWSER=D:\FIREFOX\FIREFOX.EXE
REM Claude Code (aba Code e agente): sem bash nem PowerShell o claude.exe
REM sai com codigo 1 logo na partida e a resposta nunca chega. O bash dele
REM e o D:\WINE\BIN\BASH.EXE: o busybox-w32, um programa do Windows que roda
REM pelo WINE e enxerga o D: (wine/docs/09-bash.md), ou, sem ele, o WSL.EXE
REM com esse nome, que manda o comando ao Linux da VM (precisa do SET WSL=1);
REM o WINEENV leva a variavel ao ambiente dos programas do Windows.
REM O Claude Code 2.1.3xx so aceita como shell um caminho com "bash" em
REM minusculas, vindo do CLAUDE_CODE_SHELL (sem ele, todo comando dava
REM "No suitable shell found"). O PowerShell nao existe no SODOS: desligado.
SET CLAUDE_CODE_GIT_BASH_PATH=D:\WINE\BIN\bash.exe
SET CLAUDE_CODE_SHELL=D:\WINE\BIN\bash.exe
SET CLAUDE_CODE_USE_POWERSHELL_TOOL=0
SET WINEENV=CLAUDE_CODE_GIT_BASH_PATH;CLAUDE_CODE_SHELL;CLAUDE_CODE_USE_POWERSHELL_TOOL
SET WINE_ARGS_EXE=app\claude.exe
SET WINE_ARGS=--no-sandbox --disable-gpu --disable-software-rasterizer --use-gl=disabled --disable-3d-apis --disable-webgl --disable-webgpu --disable-accelerated-2d-canvas
SET WINE_ARGS2=--disable-gpu-rasterization --ipc-connection-timeout=300
SET WINE_ARGS3=
REM Diagnostico de lentidao: tire o REM da linha abaixo (grava D:\LOG\PROF*.BIN)
REM SMP PROF ON
WIN D:\WINE\APPS\Claude_19.9903.1.0_x64__pzs8sxrjxfjjc\app\Claude.exe
