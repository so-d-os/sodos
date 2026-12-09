@echo off
rem Compila o MPLAY.EXE (o player de video da pasta VLC).
rem O build roda no Linux do WSL: o "WSL exec" manda o comando para la,
rem mostra a saida aqui e devolve o codigo (com o servico do WSL desligado,
rem ele mesmo liga e espera o Linux subir).
rem Rode num Command do WIN, de qualquer pasta:
rem   D:\SOURCE\sodos\VLC\BUILD.BAT
if not exist D:\SOURCE\sodos\VLC\BUILD.SH goto semfonte
if exist D:\SOURCE\sodos\develop\FFMPEG\SODOS64\OUT\lib\libavformat.a goto mplay

echo Falta o FFmpeg do SODOS: compilando (so na primeira vez, demora bastante)
rem FF_TMP em /tmp: o disco da VM (/root) nao tem espaco para os fontes
WSL exec env FF_TMP=/tmp/ffbuild64 sh /d/SOURCE/sodos/develop/FFMPEG/SODOS64/BUILD.SH
if errorlevel 1 goto erroff

:mplay
echo Compilando o MPLAY.EXE no Linux do WSL...
WSL exec sh /d/SOURCE/sodos/VLC/BUILD.SH
if errorlevel 1 goto erro
echo Pronto: D:\SOURCE\sodos\VLC\MPLAY.EXE
goto fim

:semfonte
echo Nao achei D:\SOURCE\sodos\VLC\BUILD.SH
exit 1

:erroff
echo Falhou a compilacao do FFmpeg
exit 1

:erro
echo Falhou a compilacao do MPLAY
exit 1

:fim
