@ECHO OFF
REM STARTUP.BAT [WIFI] - poe de pe um SODOS sem utilitarios a partir do git:
REM D:\SOURCE\SODOS (git pull se ja e um clone; senao git clone). Dele saem
REM os builds (WGET, UNTAR, CURL, GIT, MAKE, FFLAUNCH) e os arquivos de
REM install/componentes. De fora so vem o que o SODOS nao compila: WSL e
REM Firefox (pacote do src13/tools/mkpacote.sh) e o instalador do Claude.
REM Precisa do BAT.EXE e do kit do CC; o BAT.EXE antigo le so 256 linhas.
IF %SODOSREPO%.==. SET SODOSREPO=https://github.com/so-d-os/sodos
IF %SODOSRAW%.==. SET SODOSRAW=https://raw.githubusercontent.com/so-d-os/sodos/main
IF %SODOSPAK%.==. SET SODOSPAK=https://github.com/so-d-os/sodos/releases/download/pacote
SET SRC=D:\SOURCE\SODOS
SET CLAUDEDIR=D:\WINE\APPS\Claude_5.11492.5.0_x64__pzs8sxrjxfjjc
ECHO === STARTUP do SODOS ===
ECHO Repositorio: %SODOSREPO% em %SRC%
ECHO Pacote: %SODOSPAK%
IF NOT EXIST D:\CC.EXE GOTO SEMCC
IF NOT EXIST D:\LIBC.DLL GOTO SEMCC
IF NOT EXIST D:\TLS.DLL GOTO SEMCC
IF NOT EXIST D:\CRT0.OBJ GOTO SEMCC
IF NOT EXIST D:\KERNEL.IMP GOTO SEMCC
IF NOT EXIST D:\STDIO.H GOTO SEMCC
IF NOT EXIST D:\SO.H GOTO SEMCC
IF NOT EXIST D:\TLS.H GOTO SEMCC
MD D:\TEMP
MD D:\SOURCE
REM tls.h e dirall.h novos so para o GIT (o include todo nao casa com um kit velho)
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
ECHO --- 1/6 WGET e CURL
IF NOT EXIST D:\WGET.EXE IF EXIST D:\WGET.C D:\CC.EXE -I D:\ -L D:\ -o D:\WGET.EXE D:\WGET.C D:\TLS.DLL
IF NOT EXIST D:\CURL.EXE IF EXIST D:\DEVELOP\CURL\CURL.C D:\CC.EXE -I D:\ -L D:\ -o D:\CURL.EXE D:\DEVELOP\CURL\CURL.C D:\TLS.DLL
SET TEMBAIXA=0
IF EXIST D:\CURL.EXE SET BAIXA=D:\CURL.EXE -s -L -o
IF EXIST D:\WGET.EXE SET BAIXA=D:\WGET.EXE -O
IF EXIST D:\CURL.EXE SET TEMBAIXA=1
IF EXIST D:\WGET.EXE SET TEMBAIXA=1
REM ---- 3. o repositorio: pull no clone que existe, clone se nao existe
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
REM de dentro da pasta: o GIT.EXE ate 1.0.20, com "pull pasta", nao punha o .git em dia
CD %SRC%
D:\GIT.EXE pull
IF ERRORLEVEL 1 ECHO AVISO: o git pull falhou; segue com o que ja esta em %SRC%
GOTO REPOOK
:CLONEFALHA
IF %BOOT%==1 GOTO SEMREPO
ECHO O clone falhou: NET DHCP e um GIT.EXE novo dos fontes de %SODOSRAW%
NET DHCP
REM ---- 3a. sem GIT.EXE (ou o velho falhou): um GIT dos fontes de SODOSRAW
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
REM GIT com o TLS junto: o TLS.DLL de 8/12 nao tem o tls_random do ssh.c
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
REM o proximo STARTUP e o do repositorio (o BAT.EXE ja leu este inteiro)
COPY %SRC%\utils\STARTUP.BAT D:\STARTUP.BAT
IF NOT EXIST D:\RODACLAUDE.BAT COPY %SRC%\utils\RODACLAUDE.BAT D:\RODACLAUDE.BAT
IF NOT EXIST D:\RECLAUDE.BAT COPY %SRC%\utils\RECLAUDE.BAT D:\RECLAUDE.BAT
IF NOT EXIST D:\WSLREST.BAT COPY %SRC%\utils\WSLREST.BAT D:\WSLREST.BAT
ECHO --- 5/6 WSL
IF EXIST D:\WSL\PACOTE.OK GOTO WSLBASH
IF EXIST D:\WSL.EXE IF EXIST D:\WSL\DEBIAN.000 GOTO WSLBASH
IF EXIST D:\WSL.EXE IF EXIST D:\WSL\DEBIAN.IMG GOTO WSLBASH
D:\WGET.EXE %SODOSPAK%/PAKWSL.BAT D:\TEMP\PAKWSL.BAT
IF ERRORLEVEL 1 GOTO SEMPAKWSL
CALL D:\TEMP\PAKWSL.BAT
IF ERRORLEVEL 1 GOTO FIREFOX
:WSLBASH
IF EXIST D:\WSL.EXE COPY D:\WSL.EXE D:\WINE\BIN\BASH.EXE
ECHO WSL pronto: SET WSL=1 (ou no AUTOEXEC.BAT); console no Ctrl+F10
GOTO FIREFOX
:SEMPAKWSL
ECHO AVISO: sem o pacote do WSL em %SODOSPAK% (src13/tools/mkpacote.sh)
:FIREFOX
ECHO --- 6/6 Firefox e Claude
MD D:\USER
MD D:\USER\DEFAULT
MD D:\USER\DEFAULT\DESKTOP
IF EXIST D:\FFLAUNCH.EXE COPY D:\FFLAUNCH.EXE D:\USER\DEFAULT\DESKTOP\FIREFOX.EXE
IF EXIST D:\APPS\FIREFOX\FIREFOX.EXE GOTO RESUMO
IF NOT EXIST D:\UNTAR.EXE GOTO SEMUNTAR
D:\WGET.EXE %SODOSPAK%/PAKFF.BAT D:\TEMP\PAKFF.BAT
IF ERRORLEVEL 1 GOTO SEMPAKFF
CALL D:\TEMP\PAKFF.BAT
GOTO RESUMO
:SEMUNTAR
ECHO AVISO: sem D:\UNTAR.EXE o Firefox nao e extraido
GOTO RESUMO
:SEMPAKFF
ECHO AVISO: sem o pacote do Firefox em %SODOSPAK% (src13/tools/mkpacote.sh)
:RESUMO
ECHO
ECHO === Resumo ===
IF EXIST %SRC%\.git\sodos\STATE.TXT ECHO   ok  repositorio em %SRC%
IF EXIST D:\WGET.EXE ECHO   ok  WGET.EXE
IF EXIST D:\CURL.EXE ECHO   ok  CURL.EXE
IF EXIST D:\UNTAR.EXE ECHO   ok  UNTAR.EXE
IF EXIST D:\GIT.EXE ECHO   ok  GIT.EXE
IF EXIST D:\MAKE.EXE ECHO   ok  MAKE.EXE
IF EXIST D:\WSL.EXE ECHO   ok  WSL.EXE
IF NOT EXIST D:\WSL.EXE ECHO   --  WSL (sem pacote)
IF EXIST D:\APPS\FIREFOX\FIREFOX.EXE ECHO   ok  Firefox (D:\APPS\FIREFOX)
IF NOT EXIST D:\APPS\FIREFOX\FIREFOX.EXE ECHO   --  Firefox (sem pacote)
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
