@ECHO OFF
REM STARTUP.BAT [WIFI] - poe de pe um SODOS sem utilitarios a partir do git. Fase 1: WGET (compila se falta), clone ou pull em D:\SOURCE\SODOS.
REM Fase 2: o STARTUP.BAT do clone (utils), da mesma versao dos fontes: builds, arquivos e a distribuicao (release do src13/tools/mkpacote.sh:
REM WSL.EXE, kernel e instalador do Debian em D:\APPS\VM, Firefox). O BAT.EXE antigo le so 256 linhas de 240 caracteres.
IF %SODOSREPO%.==. SET SODOSREPO=https://github.com/so-d-os/sodos
IF %SODOSRAW%.==. SET SODOSRAW=https://raw.githubusercontent.com/so-d-os/sodos/main
IF %SODOSDIST%.==. SET SODOSDIST=https://github.com/so-d-os/sodos/releases/download/distribution
SET SRC=D:\SOURCE\SODOS
SET VM=D:\APPS\VM
SET CLAUDEDIR=D:\WINE\APPS\Claude_5.11492.5.0_x64__pzs8sxrjxfjjc
IF NOT EXIST D:\CC.EXE GOTO SEMCC
IF NOT EXIST D:\LIBC.DLL GOTO SEMCC
IF NOT EXIST D:\TLS.DLL GOTO SEMCC
IF NOT EXIST D:\CRT0.OBJ GOTO SEMCC
IF NOT EXIST D:\KERNEL.IMP GOTO SEMCC
IF NOT EXIST D:\STDIO.H GOTO SEMCC
IF NOT EXIST D:\SO.H GOTO SEMCC
IF NOT EXIST D:\TLS.H GOTO SEMCC
IF %1.==FASE2. GOTO FASE2
ECHO === STARTUP do SODOS ===
ECHO Repositorio: %SODOSREPO% em %SRC%
MD D:\TEMP
MD D:\SOURCE
SET GINC=D:\TEMP\GITINC
MD %GINC%
IF %1.==WIFI. GOTO WIFI
IF %1.==wifi. GOTO WIFI
GOTO PASSO1
:WIFI
ECHO --- Wi-Fi: NET WIFI START
NET WIFI START
NET DHCP
:PASSO1
ECHO --- 1/6 WGET (e CURL) para baixar
IF NOT EXIST D:\WGET.EXE IF EXIST %SRC%\src13\c_compiler\examples\wget.c D:\CC.EXE -I D:\ -L D:\ -o D:\WGET.EXE %SRC%\src13\c_compiler\examples\wget.c D:\TLS.DLL
IF NOT EXIST D:\WGET.EXE IF EXIST D:\WGET.C D:\CC.EXE -I D:\ -L D:\ -o D:\WGET.EXE D:\WGET.C D:\TLS.DLL
IF NOT EXIST D:\WGET.EXE IF NOT EXIST D:\CURL.EXE IF EXIST D:\DEVELOP\CURL\CURL.C D:\CC.EXE -I D:\ -L D:\ -o D:\CURL.EXE D:\DEVELOP\CURL\CURL.C D:\TLS.DLL
SET TEMBAIXA=0
IF EXIST D:\CURL.EXE SET BAIXA=D:\CURL.EXE -s -L -o
IF EXIST D:\WGET.EXE SET BAIXA=D:\WGET.EXE -O
IF EXIST D:\CURL.EXE SET TEMBAIXA=1
IF EXIST D:\WGET.EXE SET TEMBAIXA=1
ECHO --- 2/6 repositorio git em %SRC%
SET BOOT=0
IF NOT EXIST D:\GIT.EXE GOTO GITBOOT
:REPO
IF EXIST %SRC%\.git\sodos\STATE.TXT GOTO PULL
IF EXIST %SRC%\_GIT\STATE.TXT GOTO PULL
ECHO git clone %SODOSREPO% %SRC%
D:\GIT.EXE clone %SODOSREPO% %SRC%
IF ERRORLEVEL 1 GOTO CLONEFALHA
GOTO REPOOK
:PULL
ECHO git pull em %SRC%
CD %SRC%
D:\GIT.EXE pull
IF ERRORLEVEL 1 ECHO AVISO: o git pull falhou; segue com o que ja esta em %SRC%
GOTO REPOOK
:CLONEFALHA
IF %BOOT%==1 GOTO SEMREPO
ECHO O clone falhou: NET DHCP e um GIT.EXE novo dos fontes de %SODOSRAW%
NET DHCP
:GITBOOT
IF %TEMBAIXA%==0 GOTO SEMBAIXAR
SET BOOT=1
SET B=D:\TEMP\GITBOOT
MD %B%
MD %B%\git
MD %B%\c_compiler
MD %B%\c_compiler\tls
SET G=%SODOSRAW%/src13/git
%BAIXA% %B%\git\git.c %G%/git.c
IF ERRORLEVEL 1 GOTO SEMREDE
%BAIXA% %B%\git\git.h %G%/git.h
%BAIXA% %B%\git\http.c %G%/http.c
%BAIXA% %B%\git\pack.c %G%/pack.c
%BAIXA% %B%\git\sha1.c %G%/sha1.c
%BAIXA% %B%\git\ssh.c %G%/ssh.c
%BAIXA% %B%\git\sshcrypt.c %G%/sshcrypt.c
%BAIXA% %B%\git\sshcrypt.h %G%/sshcrypt.h
%BAIXA% %B%\git\zinf.c %G%/zinf.c
SET G=%SODOSRAW%/src13/c_compiler
%BAIXA% %GINC%\tls.h %G%/include/tls.h
%BAIXA% %GINC%\dirall.h %G%/include/dirall.h
SET T=%B%\c_compiler\tls
SET G=%SODOSRAW%/src13/c_compiler/tls
%BAIXA% %T%\crypto.c %G%/crypto.c
%BAIXA% %T%\crypto.h %G%/crypto.h
%BAIXA% %T%\tls.c %G%/tls.c
%BAIXA% %T%\tlsport.h %G%/tlsport.h
%BAIXA% %T%\x509.c %G%/x509.c
%BAIXA% %T%\x509.h %G%/x509.h
%BAIXA% %T%\roots.c %G%/roots.c
%BAIXA% %T%\roots.h %G%/roots.h
%BAIXA% %T%\p256-m.c %G%/p256-m.c
%BAIXA% %T%\p256-m.h %G%/p256-m.h
%BAIXA% %T%\p384.c %G%/p384.c
%BAIXA% %T%\p384.h %G%/p384.h
IF ERRORLEVEL 1 GOTO SEMREDE
ECHO Compilando um GIT.EXE para o clone
CD %T%
SET G=..\..\git\
D:\CC.EXE -I %GINC% -I D:\ -L D:\ -o D:\GIT.EXE tls.c crypto.c x509.c roots.c p256-m.c p384.c %G%git.c %G%http.c %G%ssh.c %G%sshcrypt.c %G%pack.c %G%sha1.c %G%zinf.c
IF ERRORLEVEL 1 GOTO SEMGIT
CD \
GOTO REPO
:REPOOK
CD \
IF NOT EXIST %SRC%\utils\STARTUP.BAT GOTO SEMREPO
ECHO --- o resto vem do STARTUP.BAT do repositorio (%SRC%\utils)
CALL %SRC%\utils\STARTUP.BAT FASE2
GOTO FIM
:FASE2
SET GINC=D:\TEMP\GITINC
IF NOT EXIST %SRC%\src13\git\git.c GOTO SEMREPO
ECHO --- 3/6 compilando com os fontes de %SRC%
CD %SRC%\src13\c_compiler\examples
D:\CC.EXE -I D:\ -L D:\ -o D:\WGET.EXE wget.c D:\TLS.DLL
IF ERRORLEVEL 1 ECHO AVISO: o WGET nao compilou
D:\CC.EXE -I D:\ -L D:\ -o D:\UNTAR.EXE untar.c
IF ERRORLEVEL 1 ECHO AVISO: o UNTAR nao compilou (o Firefox precisa dele)
CD %SRC%\develop\CURL
D:\CC.EXE -I D:\ -L D:\ -o D:\CURL.EXE CURL.C D:\TLS.DLL
IF ERRORLEVEL 1 ECHO AVISO: o CURL nao compilou
CD %SRC%\src13\utils
D:\CC.EXE -I D:\ -L D:\ -o D:\FFLAUNCH.EXE fflaunch.c
IF ERRORLEVEL 1 ECHO AVISO: o FFLAUNCH (atalho do Firefox) nao compilou
COPY %SRC%\src13\c_compiler\include\tls.h %GINC%\tls.h
COPY %SRC%\src13\c_compiler\include\dirall.h %GINC%\dirall.h
CD %SRC%\src13\c_compiler\tls
SET G=..\..\git\
D:\CC.EXE -I %GINC% -I D:\ -L D:\ -o D:\GIT.EXE tls.c crypto.c x509.c roots.c p256-m.c p384.c %G%git.c %G%http.c %G%ssh.c %G%sshcrypt.c %G%pack.c %G%sha1.c %G%zinf.c
IF ERRORLEVEL 1 ECHO AVISO: o GIT do repositorio nao compilou
IF NOT EXIST D:\POSIX.DLL GOTO SEMMAKE
CD %SRC%\develop\MAKE
D:\CC.EXE -I D:\ -L D:\ -o D:\MAKE.EXE main.c input.c macro.c make.c modtime.c rules.c target.c utils.c check.c sodos.c D:\POSIX.DLL
IF ERRORLEVEL 1 ECHO AVISO: o MAKE nao compilou
GOTO COPIAS
:SEMMAKE
ECHO AVISO: sem D:\POSIX.DLL o MAKE nao compila
:COPIAS
CD \
IF NOT EXIST D:\WGET.EXE GOTO SEMWGET
ECHO --- 4/6 arquivos do repositorio
MD D:\WINE
MD D:\WINE\BIN
IF EXIST D:\GIT.EXE COPY D:\GIT.EXE D:\WINE\BIN\GIT.EXE
MD D:\WSL
COPY %SRC%\src13\wsl\scripts\sodos D:\WSL\SODOS
MD D:\WINE\USERS
MD D:\WINE\USERS\SODOS
MD D:\WINE\USERS\SODOS\.claude
COPY %SRC%\src13\docs\CLAUDE-SODOS.md D:\WINE\USERS\SODOS\.claude\CLAUDE.md
COPY %SRC%\utils\STARTUP.BAT D:\STARTUP.BAT
IF NOT EXIST D:\RODACLAUDE.BAT COPY %SRC%\utils\RODACLAUDE.BAT D:\RODACLAUDE.BAT
IF NOT EXIST D:\RECLAUDE.BAT COPY %SRC%\utils\RECLAUDE.BAT D:\RECLAUDE.BAT
IF NOT EXIST D:\WSLREST.BAT COPY %SRC%\utils\WSLREST.BAT D:\WSLREST.BAT
ECHO --- 5/6 WSL: WSL.EXE, kernel e instalador do Debian em %VM%
ECHO Distribuicao: %SODOSDIST%
MD D:\APPS
MD %VM%
D:\WGET.EXE %SODOSDIST%/WSL.EXE D:\WSL.EXE
IF ERRORLEVEL 1 GOTO SEMWSLD
D:\WGET.EXE %SODOSDIST%/VMLINUZ %VM%\VMLINUZ
IF ERRORLEVEL 1 GOTO SEMWSLD
D:\WGET.EXE %SODOSDIST%/INITRD.IMG %VM%\INITRD.IMG
IF ERRORLEVEL 1 GOTO SEMWSLD
IF NOT EXIST %VM%\DEBIAN.TAM IF NOT EXIST %VM%\DEBIAN.000 D:\WSL.EXE novo
IF EXIST D:\WSL.EXE COPY D:\WSL.EXE D:\WINE\BIN\BASH.EXE
ECHO WSL: o 1o WSL run (ou SET WSL=1) instala o Debian pela rede, ~1,5 GB
GOTO FIREFOX
:SEMWSLD
ECHO AVISO: sem o WSL em %SODOSDIST% (src13/tools/mkpacote.sh)
:FIREFOX
ECHO --- 6/6 Firefox e Claude (o bash dele: BASH.EXE do Windows pelo WINE; sem ele na distribuicao fica o da VM, WSL.EXE)
D:\WGET.EXE %SODOSDIST%/BASH.EXE D:\TEMP\BASHW.EXE
IF NOT ERRORLEVEL 1 COPY D:\TEMP\BASHW.EXE D:\WINE\BIN\BASH.EXE
MD D:\USER
MD D:\USER\DEFAULT
MD D:\USER\DEFAULT\DESKTOP
IF EXIST D:\FFLAUNCH.EXE COPY D:\FFLAUNCH.EXE D:\USER\DEFAULT\DESKTOP\FIREFOX.EXE
IF EXIST D:\APPS\FIREFOX\FIREFOX.EXE GOTO RESUMO
IF NOT EXIST D:\UNTAR.EXE GOTO SEMUNTAR
D:\WGET.EXE %SODOSDIST%/PAKFF.BAT D:\TEMP\PAKFF.BAT
IF ERRORLEVEL 1 GOTO SEMPAKFF
CALL D:\TEMP\PAKFF.BAT
GOTO RESUMO
:SEMUNTAR
ECHO AVISO: sem D:\UNTAR.EXE o Firefox nao e extraido
GOTO RESUMO
:SEMPAKFF
ECHO AVISO: sem o Firefox em %SODOSDIST% (src13/tools/mkpacote.sh)
:RESUMO
ECHO
ECHO === Resumo ===
IF EXIST %SRC%\.git\sodos\STATE.TXT ECHO   ok  repositorio em %SRC%
IF EXIST D:\WGET.EXE ECHO   ok  WGET.EXE
IF EXIST D:\CURL.EXE ECHO   ok  CURL.EXE
IF EXIST D:\UNTAR.EXE ECHO   ok  UNTAR.EXE
IF EXIST D:\GIT.EXE ECHO   ok  GIT.EXE
IF EXIST D:\MAKE.EXE ECHO   ok  MAKE.EXE
IF EXIST %VM%\INITRD.IMG ECHO   ok  WSL.EXE e o disco do Debian em %VM% (WSL list)
IF NOT EXIST %VM%\INITRD.IMG ECHO   --  WSL (sem a distribuicao)
IF EXIST D:\APPS\FIREFOX\FIREFOX.EXE ECHO   ok  Firefox (D:\APPS\FIREFOX)
IF NOT EXIST D:\APPS\FIREFOX\FIREFOX.EXE ECHO   --  Firefox (sem a distribuicao)
IF EXIST %CLAUDEDIR%\app\Claude.exe GOTO CLAUDEOK
IF NOT EXIST D:\SODOS\DRV\WINE.DLL GOTO SEMWINE
ECHO Claude: baixando o instalador oficial
SET G=https://downloads.claude.ai/releases/win32/ClaudeSetup.exe
IF NOT EXIST D:\TEMP\CLSETUP.EXE D:\WGET.EXE %G% D:\TEMP\CLSETUP.EXE
IF NOT EXIST D:\TEMP\CLSETUP.EXE D:\WGET.EXE %G% D:\TEMP\CLSETUP.EXE
IF NOT EXIST D:\TEMP\CLSETUP.EXE GOTO SEMCLAUDE
ECHO Abrindo o instalador do Claude no WIN (baixa ~300 MB para D:\WINE\APPS).
ECHO Depois: RODACLAUDE. Se a versao for outra, troque o caminho no fim do
ECHO RODACLAUDE.BAT pela pasta nova em D:\WINE\APPS.
SET WINE=1
SET WINE_NOVERIFY=1
SET HIMEM=80
WIN D:\TEMP\CLSETUP.EXE
GOTO FIM
:CLAUDEOK
ECHO   ok  Claude Desktop: RODACLAUDE
GOTO FIM
:SEMWINE
ECHO   --  Claude: falta D:\SODOS\DRV\WINE.DLL (make send / make sendpc)
GOTO FIM
:SEMCLAUDE
ECHO   --  Claude: o instalador nao baixou (rode o STARTUP de novo)
GOTO FIM
:SEMCC
ECHO ERRO: falta o kit do compilador na raiz do D: (CC.EXE, LIBC.DLL,
ECHO TLS.DLL, CRT0.OBJ, KERNEL.IMP, STDIO.H, SO.H, TLS.H). Copie do build
ECHO (make send / make sendpc) ou de um pendrive com o U:\ do SODOS.
EXIT 1
:SEMBAIXAR
ECHO ERRO: sem GIT.EXE e sem WGET.EXE/CURL.EXE (nem D:\WGET.C ou
ECHO D:\DEVELOP\CURL\CURL.C) para baixar os fontes do git. Copie
ECHO src13/c_compiler/examples/wget.c para D:\WGET.C
EXIT 1
:SEMREDE
CD \
ECHO ERRO: sem rede. Confira com NET; cabo: NET DHCP; Wi-Fi: STARTUP WIFI
EXIT 1
:SEMGIT
CD \
ECHO ERRO: o GIT.EXE nao compilou (fontes em D:\TEMP\GITBOOT)
EXIT 1
:SEMREPO
CD \
ECHO ERRO: o repositorio nao ficou em %SRC%. Se a pasta tem arquivos mas
ECHO nao e um clone, renomeie-a (o git clone so grava numa pasta vazia).
EXIT 1
:SEMWGET
ECHO ERRO: sem D:\WGET.EXE depois de compilar (veja as mensagens do CC)
EXIT 1
:FIM
