@echo off
rem BOOT64.BAT imagem serial.log - boota um os.img do SODOS no QEMU64 (TCG),
rem tela numa janela do WIN e a COM1 do guest gravada no arquivo. Os nomes sao
rem da pasta OUT: com "D:\..." o QEMU le o "D:" como protocolo (Unknown protocol).
D:
cd \SOURCE\SODOS\develop\kbuild\OUT
D:\APPS\UTILS\QEMU\QEMU64.EXE -L D:\APPS\UTILS\QEMU -M pc -cpu max -m 1024 -accel tcg,tb-size=64 -nodefaults -vga std -display curses -drive format=raw,file=%1,if=ide,index=0 -serial file:%2
