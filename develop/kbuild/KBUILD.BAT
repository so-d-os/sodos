D:
cd \SOURCE\SODOS\src13
echo KBUILD: kernel do SODOS compilado no SODOS (111 etapas; o visual.c leva uns 3 min)
..\develop\kbuild\BUILDNUM.EXE
..\develop\kbuild\NASM.EXE -f bin -o kernel\ap_tramp.bin kernel\ap_tramp.asm
echo [1/111] kernel/kernel_entry.asm
echo 1 111 kernel/kernel_entry.asm > Z:\SBUILD.DOS
..\develop\kbuild\NASM.EXE -f elf64 kernel/kernel_entry.asm -o ..\develop\kbuild\OUT\kernel_kernel_entry.o
echo [2/111] kernel/bootinfo.c
echo 2 111 kernel/bootinfo.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\bootinfo.c -o ..\develop\kbuild\OUT\kernel_bootinfo.o
echo [3/111] kernel/kernel.c
echo 3 111 kernel/kernel.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\kernel.c -o ..\develop\kbuild\OUT\kernel_kernel.o
echo [4/111] fs/files.c
echo 4 111 fs/files.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\files.c -o ..\develop\kbuild\OUT\fs_files.o
echo [5/111] executables.c
echo 5 111 executables.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c executables.c -o ..\develop\kbuild\OUT\executables.o
echo [6/111] fs/fat.c
echo 6 111 fs/fat.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\fat.c -o ..\develop\kbuild\OUT\fs_fat.o
echo [7/111] fs/partition.c
echo 7 111 fs/partition.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\partition.c -o ..\develop\kbuild\OUT\fs_partition.o
echo [8/111] fs/fat_format.c
echo 8 111 fs/fat_format.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\fat_format.c -o ..\develop\kbuild\OUT\fs_fat_format.o
echo [9/111] video/visual.c
echo 9 111 video/visual.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\visual.c -o ..\develop\kbuild\OUT\video_visual.o
echo [10/111] video/font8x8_data.c
echo 10 111 video/font8x8_data.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\font8x8_data.c -o ..\develop\kbuild\OUT\video_font8x8_data.o
echo [11/111] video/font8x16_data.c
echo 11 111 video/font8x16_data.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\font8x16_data.c -o ..\develop\kbuild\OUT\video_font8x16_data.o
echo [12/111] video/fbcon.c
echo 12 111 video/fbcon.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\fbcon.c -o ..\develop\kbuild\OUT\video_fbcon.o
echo [13/111] video/gpu.c
echo 13 111 video/gpu.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\gpu.c -o ..\develop\kbuild\OUT\video_gpu.o
echo [14/111] video/wfont.c
echo 14 111 video/wfont.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\wfont.c -o ..\develop\kbuild\OUT\video_wfont.o
echo [15/111] video/prtscr.c
echo 15 111 video/prtscr.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\prtscr.c -o ..\develop\kbuild\OUT\video_prtscr.o
echo [16/111] kernel/serial.c
echo 16 111 kernel/serial.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\serial.c -o ..\develop\kbuild\OUT\kernel_serial.o
echo [17/111] kernel/idt.c
echo 17 111 kernel/idt.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\idt.c -o ..\develop\kbuild\OUT\kernel_idt.o
echo [18/111] kernel/isr.c
echo 18 111 kernel/isr.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\isr.c -o ..\develop\kbuild\OUT\kernel_isr.o
echo [19/111] kernel/pic.c
echo 19 111 kernel/pic.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\pic.c -o ..\develop\kbuild\OUT\kernel_pic.o
echo [20/111] kernel/irq.c
echo 20 111 kernel/irq.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\irq.c -o ..\develop\kbuild\OUT\kernel_irq.o
echo [21/111] kernel/ps2in.c
echo 21 111 kernel/ps2in.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\ps2in.c -o ..\develop\kbuild\OUT\kernel_ps2in.o
echo [22/111] kernel/smp.c
echo 22 111 kernel/smp.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\smp.c -o ..\develop\kbuild\OUT\kernel_smp.o
echo [23/111] kernel/ap_blob.asm
echo 23 111 kernel/ap_blob.asm > Z:\SBUILD.DOS
..\develop\kbuild\NASM.EXE -f elf64 kernel/ap_blob.asm -o ..\develop\kbuild\OUT\kernel_ap_blob.o
echo [24/111] kernel/reboot.c
echo 24 111 kernel/reboot.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\reboot.c -o ..\develop\kbuild\OUT\kernel_reboot.o
echo [25/111] kernel/xhci.c
echo 25 111 kernel/xhci.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\xhci.c -o ..\develop\kbuild\OUT\kernel_xhci.o
echo [26/111] kernel/i2chid.c
echo 26 111 kernel/i2chid.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\i2chid.c -o ..\develop\kbuild\OUT\kernel_i2chid.o
echo [27/111] kernel/nvme.c
echo 27 111 kernel/nvme.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\nvme.c -o ..\develop\kbuild\OUT\kernel_nvme.o
echo [28/111] kernel/interrupt_stack.c
echo 28 111 kernel/interrupt_stack.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\interrupt_stack.c -o ..\develop\kbuild\OUT\kernel_interrupt_stack.o
echo [29/111] kernel/trace.c
echo 29 111 kernel/trace.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\trace.c -o ..\develop\kbuild\OUT\kernel_trace.o
echo [30/111] fs/drives.c
echo 30 111 fs/drives.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\drives.c -o ..\develop\kbuild\OUT\fs_drives.o
echo [31/111] fs/fsdrv.c
echo 31 111 fs/fsdrv.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\fsdrv.c -o ..\develop\kbuild\OUT\fs_fsdrv.o
echo [32/111] kernel/env.c
echo 32 111 kernel/env.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\env.c -o ..\develop\kbuild\OUT\kernel_env.o
echo [33/111] kernel/linkext.c
echo 33 111 kernel/linkext.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\linkext.c -o ..\develop\kbuild\OUT\kernel_linkext.o
echo [34/111] kernel/rec.c
echo 34 111 kernel/rec.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\rec.c -o ..\develop\kbuild\OUT\kernel_rec.o
echo [35/111] kernel/wine.c
echo 35 111 kernel/wine.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\wine.c -o ..\develop\kbuild\OUT\kernel_wine.o
echo [36/111] kernel/vmem.c
echo 36 111 kernel/vmem.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\vmem.c -o ..\develop\kbuild\OUT\kernel_vmem.o
echo [37/111] kernel/vspace.c
echo 37 111 kernel/vspace.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\vspace.c -o ..\develop\kbuild\OUT\kernel_vspace.o
echo [38/111] kernel/bootpak.c
echo 38 111 kernel/bootpak.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\bootpak.c -o ..\develop\kbuild\OUT\kernel_bootpak.o
echo [39/111] kernel/mm.c
echo 39 111 kernel/mm.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\mm.c -o ..\develop\kbuild\OUT\kernel_mm.o
echo [40/111] net/net.c
echo 40 111 net/net.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\net.c -o ..\develop\kbuild\OUT\net_net.o
echo [41/111] net/httpd.c
echo 41 111 net/httpd.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\httpd.c -o ..\develop\kbuild\OUT\net_httpd.o
echo [42/111] net/png.c
echo 42 111 net/png.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\png.c -o ..\develop\kbuild\OUT\net_png.o
echo [43/111] net/wpa.c
echo 43 111 net/wpa.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\wpa.c -o ..\develop\kbuild\OUT\net_wpa.o
echo [44/111] net/rtw89.c
echo 44 111 net/rtw89.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\rtw89.c -o ..\develop\kbuild\OUT\net_rtw89.o
echo [45/111] net/wifi.c
echo 45 111 net/wifi.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\wifi.c -o ..\develop\kbuild\OUT\net_wifi.o
echo [46/111] net/r8125.c
echo 46 111 net/r8125.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\r8125.c -o ..\develop\kbuild\OUT\net_r8125.o
echo [47/111] net/virtio_net.c
echo 47 111 net/virtio_net.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\virtio_net.c -o ..\develop\kbuild\OUT\net_virtio_net.o
echo [48/111] kernel/module.c
echo 48 111 kernel/module.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\module.c -o ..\develop\kbuild\OUT\kernel_module.o
echo [49/111] kernel/elf.c
echo 49 111 kernel/elf.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\elf.c -o ..\develop\kbuild\OUT\kernel_elf.o
echo [50/111] kernel/sched.c
echo 50 111 kernel/sched.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\sched.c -o ..\develop\kbuild\OUT\kernel_sched.o
echo [51/111] kernel/kthread.c
echo 51 111 kernel/kthread.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\kthread.c -o ..\develop\kbuild\OUT\kernel_kthread.o
echo [52/111] kernel/kexports.c
echo 52 111 kernel/kexports.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\kexports.c -o ..\develop\kbuild\OUT\kernel_kexports.o
echo [53/111] kernel/keymap.c
echo 53 111 kernel/keymap.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\keymap.c -o ..\develop\kbuild\OUT\kernel_keymap.o
echo [54/111] kernel/clip.c
echo 54 111 kernel/clip.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\clip.c -o ..\develop\kbuild\OUT\kernel_clip.o
echo [55/111] kernel/vt.c
echo 55 111 kernel/vt.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\vt.c -o ..\develop\kbuild\OUT\kernel_vt.o
echo [56/111] kernel/version.c
echo 56 111 kernel/version.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\version.c -o ..\develop\kbuild\OUT\kernel_version.o
echo [57/111] kernel/thermal.c
echo 57 111 kernel/thermal.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\thermal.c -o ..\develop\kbuild\OUT\kernel_thermal.o
echo [58/111] kernel/hang.c
echo 58 111 kernel/hang.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\hang.c -o ..\develop\kbuild\OUT\kernel_hang.o
echo [59/111] kernel/troca.c
echo 59 111 kernel/troca.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\troca.c -o ..\develop\kbuild\OUT\kernel_troca.o
echo [60/111] kernel/audio.c
echo 60 111 kernel/audio.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\audio.c -o ..\develop\kbuild\OUT\kernel_audio.o
echo [61/111] kernel/mic.c
echo 61 111 kernel/mic.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\mic.c -o ..\develop\kbuild\OUT\kernel_mic.o
echo [62/111] shell/cmd_help.c
echo 62 111 shell/cmd_help.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_help.c -o ..\develop\kbuild\OUT\shell_cmd_help.o
echo [63/111] shell/cmd_keyb.c
echo 63 111 shell/cmd_keyb.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_keyb.c -o ..\develop\kbuild\OUT\shell_cmd_keyb.o
echo [64/111] shell/cmd_more.c
echo 64 111 shell/cmd_more.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_more.c -o ..\develop\kbuild\OUT\shell_cmd_more.o
echo [65/111] shell/cmd_echo.c
echo 65 111 shell/cmd_echo.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_echo.c -o ..\develop\kbuild\OUT\shell_cmd_echo.o
echo [66/111] shell/cmd_ls.c
echo 66 111 shell/cmd_ls.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_ls.c -o ..\develop\kbuild\OUT\shell_cmd_ls.o
echo [67/111] shell/cmd_clear.c
echo 67 111 shell/cmd_clear.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_clear.c -o ..\develop\kbuild\OUT\shell_cmd_clear.o
echo [68/111] shell/cmd_cls.c
echo 68 111 shell/cmd_cls.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_cls.c -o ..\develop\kbuild\OUT\shell_cmd_cls.o
echo [69/111] shell/cmd_history.c
echo 69 111 shell/cmd_history.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_history.c -o ..\develop\kbuild\OUT\shell_cmd_history.o
echo [70/111] shell/cmd_type.c
echo 70 111 shell/cmd_type.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_type.c -o ..\develop\kbuild\OUT\shell_cmd_type.o
echo [71/111] shell/cmd_find.c
echo 71 111 shell/cmd_find.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_find.c -o ..\develop\kbuild\OUT\shell_cmd_find.o
echo [72/111] shell/cmd_tail.c
echo 72 111 shell/cmd_tail.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_tail.c -o ..\develop\kbuild\OUT\shell_cmd_tail.o
echo [73/111] shell/cmd_pause.c
echo 73 111 shell/cmd_pause.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_pause.c -o ..\develop\kbuild\OUT\shell_cmd_pause.o
echo [74/111] shell/cmd_load.c
echo 74 111 shell/cmd_load.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_load.c -o ..\develop\kbuild\OUT\shell_cmd_load.o
echo [75/111] shell/cmd_edit.c
echo 75 111 shell/cmd_edit.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_edit.c -o ..\develop\kbuild\OUT\shell_cmd_edit.o
echo [76/111] shell/cmd_asm.c
echo 76 111 shell/cmd_asm.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_asm.c -o ..\develop\kbuild\OUT\shell_cmd_asm.o
echo [77/111] shell/cmd_free.c
echo 77 111 shell/cmd_free.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_free.c -o ..\develop\kbuild\OUT\shell_cmd_free.o
echo [78/111] shell/cmd_smp.c
echo 78 111 shell/cmd_smp.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_smp.c -o ..\develop\kbuild\OUT\shell_cmd_smp.o
echo [79/111] shell/cmd_visual.c
echo 79 111 shell/cmd_visual.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_visual.c -o ..\develop\kbuild\OUT\shell_cmd_visual.o
echo [80/111] shell/cmd_mouse.c
echo 80 111 shell/cmd_mouse.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_mouse.c -o ..\develop\kbuild\OUT\shell_cmd_mouse.o
echo [81/111] shell/cmd_usb.c
echo 81 111 shell/cmd_usb.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_usb.c -o ..\develop\kbuild\OUT\shell_cmd_usb.o
echo [82/111] shell/cmd_audio.c
echo 82 111 shell/cmd_audio.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_audio.c -o ..\develop\kbuild\OUT\shell_cmd_audio.o
echo [83/111] shell/cmd_mic.c
echo 83 111 shell/cmd_mic.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_mic.c -o ..\develop\kbuild\OUT\shell_cmd_mic.o
echo [84/111] shell/cmd_win.c
echo 84 111 shell/cmd_win.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_win.c -o ..\develop\kbuild\OUT\shell_cmd_win.o
echo [85/111] shell/cmd_ping.c
echo 85 111 shell/cmd_ping.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_ping.c -o ..\develop\kbuild\OUT\shell_cmd_ping.o
echo [86/111] shell/cmd_dlls.c
echo 86 111 shell/cmd_dlls.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_dlls.c -o ..\develop\kbuild\OUT\shell_cmd_dlls.o
echo [87/111] shell/cmd_net.c
echo 87 111 shell/cmd_net.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_net.c -o ..\develop\kbuild\OUT\shell_cmd_net.o
echo [88/111] shell/cmd_api.c
echo 88 111 shell/cmd_api.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_api.c -o ..\develop\kbuild\OUT\shell_cmd_api.o
echo [89/111] shell/cmd_kill.c
echo 89 111 shell/cmd_kill.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_kill.c -o ..\develop\kbuild\OUT\shell_cmd_kill.o
echo [90/111] shell/cmd_limpa.c
echo 90 111 shell/cmd_limpa.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_limpa.c -o ..\develop\kbuild\OUT\shell_cmd_limpa.o
echo [91/111] shell/cmd_ctrl.c
echo 91 111 shell/cmd_ctrl.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_ctrl.c -o ..\develop\kbuild\OUT\shell_cmd_ctrl.o
echo [92/111] shell/cmd_date.c
echo 92 111 shell/cmd_date.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_date.c -o ..\develop\kbuild\OUT\shell_cmd_date.o
echo [93/111] disks/cmd_mount.c
echo 93 111 disks/cmd_mount.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_mount.c -o ..\develop\kbuild\OUT\disks_cmd_mount.o
echo [94/111] disks/cmd_dir.c
echo 94 111 disks/cmd_dir.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_dir.c -o ..\develop\kbuild\OUT\disks_cmd_dir.o
echo [95/111] disks/cmd_cat.c
echo 95 111 disks/cmd_cat.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_cat.c -o ..\develop\kbuild\OUT\disks_cmd_cat.o
echo [96/111] disks/cmd_fdisk.c
echo 96 111 disks/cmd_fdisk.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_fdisk.c -o ..\develop\kbuild\OUT\disks_cmd_fdisk.o
echo [97/111] disks/cmd_format.c
echo 97 111 disks/cmd_format.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_format.c -o ..\develop\kbuild\OUT\disks_cmd_format.o
echo [98/111] disks/cmd_copy.c
echo 98 111 disks/cmd_copy.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_copy.c -o ..\develop\kbuild\OUT\disks_cmd_copy.o
echo [99/111] disks/cmd_move.c
echo 99 111 disks/cmd_move.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_move.c -o ..\develop\kbuild\OUT\disks_cmd_move.o
echo [100/111] disks/cmd_disks.c
echo 100 111 disks/cmd_disks.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_disks.c -o ..\develop\kbuild\OUT\disks_cmd_disks.o
echo [101/111] disks/cmd_df.c
echo 101 111 disks/cmd_df.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_df.c -o ..\develop\kbuild\OUT\disks_cmd_df.o
echo [102/111] disks/cmd_dstat.c
echo 102 111 disks/cmd_dstat.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_dstat.c -o ..\develop\kbuild\OUT\disks_cmd_dstat.o
echo [103/111] shell/cmd_shutdown.asm
echo 103 111 shell/cmd_shutdown.asm > Z:\SBUILD.DOS
..\develop\kbuild\NASM.EXE -f elf64 shell/cmd_shutdown.asm -o ..\develop\kbuild\OUT\shell_cmd_shutdown.o
echo [104/111] kernel/isr_stubs.asm
echo 104 111 kernel/isr_stubs.asm > Z:\SBUILD.DOS
..\develop\kbuild\NASM.EXE -f elf64 kernel/isr_stubs.asm -o ..\develop\kbuild\OUT\kernel_isr_stubs.o
echo [105/111] kernel/irq_stubs.asm
echo 105 111 kernel/irq_stubs.asm > Z:\SBUILD.DOS
..\develop\kbuild\NASM.EXE -f elf64 kernel/irq_stubs.asm -o ..\develop\kbuild\OUT\kernel_irq_stubs.o
echo [106/111] kernel/modrun.asm
echo 106 111 kernel/modrun.asm > Z:\SBUILD.DOS
..\develop\kbuild\NASM.EXE -f elf64 kernel/modrun.asm -o ..\develop\kbuild\OUT\kernel_modrun.o
echo [107/111] kernel/mstk.c
echo 107 111 kernel/mstk.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\mstk.c -o ..\develop\kbuild\OUT\kernel_mstk.o
echo [108/111] kernel/multiboot_header.asm
echo 108 111 kernel/multiboot_header.asm > Z:\SBUILD.DOS
..\develop\kbuild\NASM.EXE -f elf64 kernel/multiboot_header.asm -o ..\develop\kbuild\OUT\kernel_multiboot_header.o
echo [109/111] kernel/efistub.c
echo 109 111 kernel/efistub.c > Z:\SBUILD.DOS
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\efistub.c -o ..\develop\kbuild\OUT\kernel_efistub.o
echo [110/111] KLD: kernel.elf e kernel.bin
echo 110 111 KLD: kernel.elf e kernel.bin > Z:\SBUILD.DOS
..\develop\kbuild\KLD.EXE @..\develop\kbuild\KLD1.TXT
echo [111/111] KLD: kernel multiboot (OUT\KERNELMB.ELF)
echo 111 111 KLD: kernel multiboot > Z:\SBUILD.DOS
..\develop\kbuild\KLD.EXE @..\develop\kbuild\KLD2.TXT
echo fim > Z:\SBUILD.DOS
echo KBUILD: pronto
