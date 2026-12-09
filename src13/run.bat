@echo off
rem Compila (se preciso) e roda o SODOS no QEMU do WSL. Dependencias: setup-wsl.bat
rem Parametros extras vao para o make, ex.: run.bat MEM=4096 SMP=2
cd /d "%~dp0"
rem GDK_BACKEND=x11: a janela GTK do QEMU no Wayland do WSLg cai com
rem "Error 71 (Protocol error) dispatching to Wayland display".
wsl env GDK_BACKEND=x11 make run %*
