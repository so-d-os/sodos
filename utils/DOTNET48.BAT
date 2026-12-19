@ECHO OFF
REM DOTNET48.BAT - poe o .NET Framework 4.8 em D:\WINE\Microsoft.NET
REM O instalador da Microsoft nao roda no WINE: aqui o Linux da VM (SET WSL=1)
REM baixa o instalador offline, abre com o 7z, tira os arquivos do MSI com o
REM msiextract e copia para as pastas que o WINE.DLL procura (pe.c, reg.c):
REM   D:\WINE\Microsoft.NET\Framework\v4.0.30319    32 bits (ZLauncher, WPF)
REM   D:\WINE\Microsoft.NET\Framework64\v4.0.30319  64 bits
REM   D:\WINE\Microsoft.NET\assembly                o GAC
REM   D:\WINE\SYSWOW64 e D:\WINE\SYSTEM32           as *_clr0400.dll
REM Precisa de internet na VM, ~1 GB livres nela e ~450 MB no D:. Leva alguns
REM minutos. Sem ele um EXE do .NET sai com 0xC0000139 e a serial mostra
REM "funcao nao implementada: mscoree.dll!_CorExeMain".
ECHO DOTNET48: ferramentas da VM (7z, msiextract)...
WSL exec apt-get install -y -q p7zip-full msitools
WSL exec rm -rf /root/net48
WSL exec mkdir -p /root/net48
ECHO DOTNET48: baixando o instalador da Microsoft (121 MB)...
WSL exec wget -q -O /root/net48/ndp48.exe https://download.microsoft.com/download/f/3/a/f3a6af84-da23-40a5-8d1c-49cc10c8e76f/NDP48-x86-x64-AllOS-ENU.exe
ECHO DOTNET48: extraindo...
WSL exec 7z x -y -bso0 -o/root/net48/x /root/net48/ndp48.exe netfx_Full_x64.msi netfx_Full.mzz
WSL exec msiextract -C /root/net48/o /root/net48/x/netfx_Full_x64.msi
REM um mscoreei.dll que e pasta vazia (sobra de uma partida sem o .NET) sai
WSL exec rmdir /d/WINE/Microsoft.NET/Framework/v4.0.30319/mscoreei.dll /d/WINE/Microsoft.NET/Framework64/v4.0.30319/mscoreei.dll
WSL exec mkdir -p /d/WINE/Microsoft.NET/Framework/v4.0.30319 /d/WINE/Microsoft.NET/Framework64/v4.0.30319 /d/WINE/SYSWOW64 /d/WINE/SYSTEM32
ECHO DOTNET48: copiando para D:\WINE (32 bits, 64 bits, GAC)...
REM o msiextract cria a pasta como "v4.0.30319:v4": o * pega esse nome
WSL exec cp -r /root/net48/o/Windows/Microsoft.NET/Framework/v4.0.30319*/. /d/WINE/Microsoft.NET/Framework/v4.0.30319/
WSL exec cp -r /root/net48/o/Windows/Microsoft.NET/Framework64/v4.0.30319*/. /d/WINE/Microsoft.NET/Framework64/v4.0.30319/
WSL exec cp -r /root/net48/o/Windows/Microsoft.NET/assembly /d/WINE/Microsoft.NET/
REM DLLs de sistema: as de 32 bits no SYSWOW64, as de 64 no SYSTEM32 (-n: nao troca o que ja existe)
WSL exec cp -rn /root/net48/o/Windows/System/. /d/WINE/SYSWOW64/
WSL exec cp -rn /root/net48/o/Windows/System64/. /d/WINE/SYSTEM32/
WSL exec rm -rf /root/net48
WSL exec ls -l /d/WINE/Microsoft.NET/Framework/v4.0.30319/mscoreei.dll /d/WINE/Microsoft.NET/Framework/v4.0.30319/clr.dll
ECHO DOTNET48: pronto. Feche e abra de novo os programas do .NET.
