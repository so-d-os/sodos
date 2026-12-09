SET HIMEM=70
SET DISKSYNC=1
SET WINE_NOVERIFY=1
SET WINE=1
SET WINE_SODOS_SPAWN=0
SET FIREFOX_WORKSPACE=D:\USER\DEFAULT\FIREFOX
SET PATHSODOS=D:\SODOS
SET LINKEXT=1
SET PRODUCTION=1
REM Bandeja do WIN: icones do Shell_NotifyIconW (Chrome, Claude) ao lado da data
SET BANDEJA=1
REM --- Disco do Linux para a VM do WSL (-b) ------------------------------
REM Tirando o REM da linha SET WSLOPT abaixo, a VM do WSL (o bash do Claude
REM Code) sobe com a particao 4 do SSD 1 (o / do Linux Mint, ext4) como
REM /dev/vdb, e o que o Linux grava vai DIRETO para o SSD.
REM EXPERIMENTAL: a gravacao ainda nao foi validada sob carga, com o D:
REM ao mesmo tempo nem em quedas. Veja src13/docs/DISCOS.md. Antes de ligar:
REM  - confira com GPTLS 1 que o SSD e a particao sao estes (1 e 4) e que o
REM    swap do Mint NAO aparece como HIBERNADO;
REM  - na VM, monte com mount /dev/vdb /mnt/linux e trabalhe so em
REM    /mnt/linux/sodos-build (o resto e o sistema do Mint);
REM  - desmonte (umount /mnt/linux) antes de SET WSL=0 ou WSL restart:
REM    desligar a VM e como tirar da tomada;
REM  - mantenha backup do que importa no Mint.
REM Opcoes iguais as do D:\WSLREST.BAT (mude nos dois). Antes: SET WSLOPT=-b 1:4
SET WSLOPT=-b 1:4 -m 8192 -w 4096
SET WSL=1
SET AUDIO=1
AUDIO VOL 50 
D:
REM Partida simples do WIN, sem roteiro. Antes: AUTOEXEC.AC1 (AUTOCLIQ, abria
REM GUARDIAN e Claude e ligava o controle remoto) e AUTOEXEC.AC0 (WIN D:\GUARDIAN.EXE)
REM Etapa F da RX 570 (src13/docs/GPU.md): a chave GFXTESTE liga o motor GFX
REM no AMDGFX.DLL. Apagada aqui, um boot depois de um travamento volta sem ele.
IF EXIST D:\SODOS\FW\GFXTESTE DEL D:\SODOS\FW\GFXTESTE
REM Durante os testes da etapa F o WIN nao abre sozinho (07/12/2026). Antes a
REM ultima linha era WIN; copia em AUTOEXEC.GF1.
ECHO WINBASICO = WIN com o driver de sempre (AMDDUAL)
ECHO WINGFX    = WIN com o motor grafico da RX 570 (teste, pode reiniciar o PC)