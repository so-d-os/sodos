@echo off
rem Instala no WSL o que o SODOS precisa (gcc, nasm, make, QEMU, mtools...)
rem e poe o usuario no grupo kvm. Pede so a confirmacao do Windows, nao a senha do sudo.
cd /d "%~dp0"
for /f "delims=" %%u in ('wsl -e whoami') do set WSLUSER=%%u
wsl -u root -e sh tools/wsl-setup.sh %WSLUSER% || exit /b 1
wsl --shutdown
echo.
echo Pronto. Na primeira vez rode: wsl make disk-files   (programas no D:)
echo Depois: run.bat
